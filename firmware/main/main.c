#include <stdio.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <stdatomic.h>
#include "sdkconfig.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/event_groups.h"
#include "freertos/stream_buffer.h"
#include "driver/gpio.h"
#include "driver/i2s_pdm.h"
#include "driver/i2s_std.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_websocket_client.h"
#include "nvs_flash.h"
#include "cJSON.h"

#define SR 16000
#define CHUNK_BYTES 10240
#define BLOCK_BYTES 640
#define PTT GPIO_NUM_5
#define LANG GPIO_NUM_6 // D5 reserved for camera in final version; toggles target in audio prototype
#define MIC_CLK GPIO_NUM_42
#define MIC_DATA GPIO_NUM_41
#define SPK_BCLK GPIO_NUM_1
#define SPK_WS GPIO_NUM_2
#define SPK_DOUT GPIO_NUM_4
#define PLAY_BYTES (64 * 1024)
#define WIFI_OK BIT0
static const char *TAG = "LinguaGlass";
static i2s_chan_handle_t rx, tx;
static esp_websocket_client_handle_t ws;
static EventGroupHandle_t wifi_bits;
static StreamBufferHandle_t playback;
static atomic_bool ready, ended, failed, busy;
static char target[4] = "vie";
static uint8_t capture[CHUNK_BYTES];

static void mic_init(void) {
    i2s_chan_config_t ch = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    ESP_ERROR_CHECK(i2s_new_channel(&ch, NULL, &rx));
    i2s_pdm_rx_config_t cfg = {
        .clk_cfg = I2S_PDM_RX_CLK_DEFAULT_CONFIG(SR),
        .slot_cfg = I2S_PDM_RX_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_MONO),
        .gpio_cfg = {.clk=MIC_CLK, .din=MIC_DATA, .invert_flags={.clk_inv=false}}
    };
    ESP_ERROR_CHECK(i2s_channel_init_pdm_rx_mode(rx, &cfg));
    ESP_ERROR_CHECK(i2s_channel_enable(rx));
}
static void speaker_init(void) {
    i2s_chan_config_t ch = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_1, I2S_ROLE_MASTER);
    ESP_ERROR_CHECK(i2s_new_channel(&ch, &tx, NULL));
    i2s_std_config_t cfg = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(SR),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT,I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {.mclk=I2S_GPIO_UNUSED,.bclk=SPK_BCLK,.ws=SPK_WS,.dout=SPK_DOUT,.din=I2S_GPIO_UNUSED}
    };
    ESP_ERROR_CHECK(i2s_channel_init_std_mode(tx,&cfg));
    ESP_ERROR_CHECK(i2s_channel_enable(tx));
}
// Duplicate mono into both I2S slots; start with attenuated output.
static void play_pcm(const uint8_t *bytes, size_t n) {
    int16_t stereo[BLOCK_BYTES];
    size_t samples=n/2;
    for(size_t i=0;i<samples;i++) {
        int16_t x=(int16_t)((uint16_t)bytes[2*i] | ((uint16_t)bytes[2*i+1]<<8));
        x /= CONFIG_LG_PLAYBACK_DIVISOR;
        stereo[2*i]=stereo[2*i+1]=x;
    }
    size_t written=0;
    esp_err_t err=i2s_channel_write(tx,stereo,samples*4,&written,1000);
    if(err!=ESP_OK || written!=samples*4) atomic_store(&failed,true);
}
static void playback_task(void *arg) {
    uint8_t block[BLOCK_BYTES+1]; size_t pending=0;
    for (;;) {
        size_t n=xStreamBufferReceive(playback,block+pending,BLOCK_BYTES-pending,pdMS_TO_TICKS(20));
        n+=pending;
        if(n>=2) {
            atomic_store(&busy,true);
            play_pcm(block,n&~(size_t)1);
            atomic_store(&busy,false);
        }
        pending=n&1;
        if(pending) block[0]=block[n-1];
        // Write silence on underrun, avoiding repeated old audio in DMA.
        if(n==0) { memset(block,0,BLOCK_BYTES); play_pcm(block,BLOCK_BYTES); }
    }
}
static void wifi_event(void *arg, esp_event_base_t base,int32_t id,void *data) {
    if(base==WIFI_EVENT && id==WIFI_EVENT_STA_START) esp_wifi_connect();
    if(base==WIFI_EVENT && id==WIFI_EVENT_STA_DISCONNECTED) {
        xEventGroupClearBits(wifi_bits,WIFI_OK);
        atomic_store(&ready,false); esp_wifi_connect();
    }
    if(base==IP_EVENT && id==IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *e=data;
        ESP_LOGI(TAG,"IP: " IPSTR,IP2STR(&e->ip_info.ip));
        xEventGroupSetBits(wifi_bits,WIFI_OK);
    }
}
static void wifi_init(void) {
    wifi_bits=xEventGroupCreate();
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_create_default_wifi_sta();
    wifi_init_config_t init=WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&init));
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT,ESP_EVENT_ANY_ID,wifi_event,NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT,IP_EVENT_STA_GOT_IP,wifi_event,NULL));
    wifi_config_t cfg={0};
    snprintf((char*)cfg.sta.ssid,sizeof cfg.sta.ssid,"%s",CONFIG_LG_WIFI_SSID);
    snprintf((char*)cfg.sta.password,sizeof cfg.sta.password,"%s",CONFIG_LG_WIFI_PASSWORD);
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA,&cfg));
    ESP_ERROR_CHECK(esp_wifi_start());
    ESP_ERROR_CHECK(esp_wifi_set_ps(WIFI_PS_NONE));
    ESP_LOGI(TAG,"Waiting for Wi-Fi...");
    xEventGroupWaitBits(wifi_bits,WIFI_OK,pdFALSE,pdTRUE,portMAX_DELAY);
}
static char text_buf[8192];
static int frame_opcode;
static void parse_text(void) {
    cJSON *j=cJSON_Parse(text_buf);
    if(!j) { atomic_store(&failed,true); return; }
    const cJSON *t=cJSON_GetObjectItemCaseSensitive(j,"type");
    if(cJSON_IsString(t)) {
        if(!strcmp(t->valuestring,"ready")) {
            const cJSON *sr=cJSON_GetObjectItemCaseSensitive(j,"sample_rate");
            if(cJSON_IsNumber(sr) && sr->valueint==SR) {
                atomic_store(&ready,true); ESP_LOGI(TAG,"Server ready: %s",text_buf);
            } else atomic_store(&failed,true);
        } else if(!strcmp(t->valuestring,"end")) {
            atomic_store(&ended,true);
        } else if(!strcmp(t->valuestring,"error")) {
            ESP_LOGE(TAG,"Server: %s",text_buf); atomic_store(&failed,true);
        } else ESP_LOGI(TAG,"Server: %s",text_buf);
    }
    cJSON_Delete(j);
}
static void ws_event(void *arg,esp_event_base_t base,int32_t id,void *event) {
    if(id==WEBSOCKET_EVENT_DISCONNECTED || id==WEBSOCKET_EVENT_ERROR) {
        atomic_store(&ready,false); return;
    }
    if(id!=WEBSOCKET_EVENT_DATA) return;
    esp_websocket_event_data_t *d=event;
    // Server emits unfragmented application frames; IDF may deliver them in pieces.
    if(d->op_code>=8) return; // WebSocket control frame
    if(d->payload_offset==0) frame_opcode=d->op_code;
    if(frame_opcode==2 && d->data_len>0) {
        size_t n=xStreamBufferSend(playback,d->data_ptr,d->data_len,0);
        if(n!=(size_t)d->data_len) {ESP_LOGE(TAG,"Playback buffer overflow"); atomic_store(&failed,true);}
    } else if(frame_opcode==1) {
        if(d->payload_offset<0 || d->data_len<0 || d->payload_offset+d->data_len>=(int)sizeof text_buf) {
            atomic_store(&failed,true); return;
        }
        if(d->data_len) memcpy(text_buf+d->payload_offset,d->data_ptr,d->data_len);
        if(d->payload_offset+d->data_len==d->payload_len) {
            text_buf[d->payload_len]=0; parse_text();
        }
    }
}
static void ws_init(void) {
    esp_websocket_client_config_t cfg={.uri=CONFIG_LG_SERVER_URI,.buffer_size=4096,.network_timeout_ms=5000,.reconnect_timeout_ms=2000,.task_stack=8192};
    ws=esp_websocket_client_init(&cfg);
    if(!ws) {ESP_LOGE(TAG,"WebSocket init failed");esp_restart();}
    ESP_ERROR_CHECK(esp_websocket_register_events(ws,WEBSOCKET_EVENT_ANY,ws_event,NULL));
    ESP_ERROR_CHECK(esp_websocket_client_start(ws));
}
static bool send_text(const char *s) {
    return esp_websocket_client_send_text(ws,s,strlen(s),pdMS_TO_TICKS(1500))==(int)strlen(s);
}
static bool send_audio(size_t n) {
    return n==0 || esp_websocket_client_send_bin(ws,(const char*)capture,n,pdMS_TO_TICKS(1500))==(int)n;
}
static size_t read_mic(uint8_t *b) {
    size_t n=0;
    esp_err_t e=i2s_channel_read(rx,b,BLOCK_BYTES,&n,200);
    if(e!=ESP_OK && e!=ESP_ERR_TIMEOUT) atomic_store(&failed,true);
    return n&~(size_t)1;
}
static void mic_test(void) {
    uint8_t block[BLOCK_BYTES];
    for(;;) {
        int peak=0; unsigned total=0; uint64_t sum=0;
        for(int j=0;j<10;j++) {
            size_t n=read_mic(block);
            for(size_t i=0;i<n;i+=2) {
                int v=(int16_t)((uint16_t)block[i]|((uint16_t)block[i+1]<<8));
                int a=v<0?-v:v; if(a>peak) peak=a; sum+=a; total++;
            }
        }
        ESP_LOGI(TAG,"MIC samples=%u peak=%d mean_abs=%u",total,peak,total?(unsigned)(sum/total):0);
        if(!total) vTaskDelay(pdMS_TO_TICKS(50));
    }
}
static void speaker_test(void) {
    uint8_t block[BLOCK_BYTES];
    // quiet 500 Hz square wave, further attenuated in play_pcm()
    for(int i=0;i<BLOCK_BYTES/2;i++) {
        int16_t s=(i%32<16)?1000:-1000;
        block[2*i]=(uint8_t)s;block[2*i+1]=(uint8_t)((uint16_t)s>>8);
    }
    for(;;) {
        for(int i=0;i<20;i++) play_pcm(block,sizeof block);
        memset(block,0,sizeof block);
        for(int i=0;i<50;i++) play_pcm(block,sizeof block);
        for(int i=0;i<BLOCK_BYTES/2;i++) {int16_t s=(i%32<16)?1000:-1000; block[2*i]=(uint8_t)s; block[2*i+1]=(uint8_t)((uint16_t)s>>8);}
    }
}
static void stream_loop(void) {
    enum {IDLE,RECORD,DRAIN} state=IDLE;
    uint8_t block[BLOCK_BYTES]; size_t used=0;
    bool stable=false, last_raw=false, last_lang=false; int same=0;
    TickType_t stop_time=0, empty_since=0;
    ESP_LOGI(TAG,"Hold D4 to talk. D5 toggles target vie/eng (audio prototype).");
    for(;;) {
        size_t n=read_mic(block);
        bool raw=!gpio_get_level(PTT);
        if(raw==last_raw) {if(same<2)same++;} else same=0;
        last_raw=raw;
        bool pressed=false,released=false;
        if(same>=1 && raw!=stable) {stable=raw; pressed=stable; released=!stable;}
        bool lang=!gpio_get_level(LANG);
        if(lang && !last_lang && state==IDLE) {strcpy(target,!strcmp(target,"vie")?"eng":"vie"); ESP_LOGI(TAG,"Target %s",target);}
        last_lang=lang;
        if(atomic_load(&failed) || (state!=IDLE && !atomic_load(&ready))) {
            ESP_LOGE(TAG,"Session fault; rebooting to clear audio/session state"); vTaskDelay(pdMS_TO_TICKS(500)); esp_restart();
        }
        if(state==IDLE && pressed && atomic_load(&ready)) {
            atomic_store(&ended,false); used=0;
            char cmd[64]; snprintf(cmd,sizeof cmd,"{\"type\":\"start\",\"tgt_lang\":\"%s\"}",target);
            if(!send_text(cmd)) {atomic_store(&failed,true);continue;}
            state=RECORD; ESP_LOGI(TAG,"Recording started"); continue;
        }
        if(state==RECORD) {
            if(n) {
                size_t off=0;
                while(off<n) {
                    size_t k=CHUNK_BYTES-used; if(k>n-off)k=n-off;
                    memcpy(capture+used,block+off,k);used+=k;off+=k;
                    if(used==CHUNK_BYTES) {if(!send_audio(used))atomic_store(&failed,true);used=0;}
                }
            }
            if(released) {
                if(!send_audio(used)||!send_text("{\"type\":\"stop\"}")) atomic_store(&failed,true);
                used=0;state=DRAIN;stop_time=xTaskGetTickCount();empty_since=0;
                ESP_LOGI(TAG,"Recording stopped; waiting for remaining speech");
            }
        } else if(state==DRAIN) {
            TickType_t now=xTaskGetTickCount();
            if(atomic_load(&ended) && xStreamBufferBytesAvailable(playback)==0 && !atomic_load(&busy)) {
                if(!empty_since)empty_since=now;
                if(now-empty_since>=pdMS_TO_TICKS(150)) {state=IDLE;ESP_LOGI(TAG,"Ready for next utterance");}
            } else empty_since=0;
            if(now-stop_time>pdMS_TO_TICKS(60000)) atomic_store(&failed,true);
        }
        if(!n) vTaskDelay(pdMS_TO_TICKS(5));
    }
}
esp_err_t lg_camera_test(void);

void app_main(void) {
#if defined(CONFIG_LG_MIC_TEST)
    mic_init(); mic_test();

#elif defined(CONFIG_LG_SPEAKER_TEST)
    speaker_init(); speaker_test();

#elif defined(CONFIG_LG_CAMERA_TEST)
    esp_err_t err = lg_camera_test();

    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Camera test failed: %d", (int)err);
    }

#else
    if(!strlen(CONFIG_LG_WIFI_SSID)) {ESP_LOGE(TAG,"Set Wi-Fi SSID in menuconfig first");return;}
    esp_err_t e=nvs_flash_init();
    if(e==ESP_ERR_NVS_NO_FREE_PAGES||e==ESP_ERR_NVS_NEW_VERSION_FOUND) {ESP_ERROR_CHECK(nvs_flash_erase());e=nvs_flash_init();}
    ESP_ERROR_CHECK(e);
    gpio_config_t btn={.pin_bit_mask=(1ULL<<PTT)|(1ULL<<LANG),.mode=GPIO_MODE_INPUT,.pull_up_en=GPIO_PULLUP_ENABLE,.pull_down_en=GPIO_PULLDOWN_DISABLE,.intr_type=GPIO_INTR_DISABLE};
    ESP_ERROR_CHECK(gpio_config(&btn));
    mic_init();speaker_init();
    playback=xStreamBufferCreate(PLAY_BYTES,1);
    if(!playback) {ESP_LOGE(TAG,"Playback allocation failed");return;}
    if(xTaskCreate(playback_task,"playback",4096,NULL,6,NULL)!=pdPASS) {ESP_LOGE(TAG,"Playback task failed");return;}
    wifi_init();ws_init();stream_loop();
#endif
}
