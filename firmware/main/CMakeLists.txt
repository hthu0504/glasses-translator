idf_component_register(
    SRCS "main.c" "camera.c"
    INCLUDE_DIRS "."
    REQUIRES
        esp_driver_i2s
        esp_driver_gpio
        esp_wifi
        esp_event
        esp_netif
        nvs_flash
        esp_websocket_client
        json
)

target_compile_options(
    ${COMPONENT_LIB} PRIVATE -Wno-unused-function
)