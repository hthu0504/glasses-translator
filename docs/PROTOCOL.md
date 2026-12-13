# LinguaGlass – Glasses ↔ Server Protocol (v0.1)
 
Connection: **WebSocket** `ws://<server-ip>:8000/ws`
 
## Audio
- Glasses → server: **binary frames**, 16-bit little-endian PCM, **mono, 16 kHz**. Recommended frame size is 320 ms = **10,240 bytes** (other sizes also work; the server re-buffers).
- Server → glasses: **binary frames** in the same format (PCM16 LE, mono, 16 kHz) containing the translated speech. Play them directly over I2S.
- **Binary frames are always audio**; **text frames are always JSON**.
 
## JSON messages
| Direction | Message | Meaning |
|---|---|---|
| server → glasses | `{"type":"ready","sample_rate":16000,"chunk_ms":320,"tgt_lang":"vie","mock":false}` | Sent immediately after connecting |
| glasses → server | `{"type":"start","tgt_lang":"vie"}` | Button pressed: start a new utterance |
| server → glasses | `{"type":"started","tgt_lang":"vie"}` | Acknowledgement |
| glasses → server | *(continuous binary audio)* | While the button is held |
| server → glasses | `{"type":"text","text":"..."}` + *(binary audio)* | Translation arrives incrementally while the user is speaking |
| glasses → server | `{"type":"stop"}` | Button released |
| server → glasses | `{"type":"end"}` | Remaining audio has been translated |
| glasses → server | `{"type":"ping"}` → `{"type":"pong"}` | Keep-alive (optional) |
| server → glasses | `{"type":"error","message":"..."}` | Error |
 
## Push-to-talk flow
```
connect → receive ready
[press]    send start → send audio every 320 ms ...  (send, receive and play translated audio at the same time)
[release]  send stop  → keep receiving and playing until end arrives
```
 
## Testing without a GPU (for the hardware team)
On a laptop on the same Wi-Fi as the ESP32:
```bash
pip install -r software/server/requirements.txt
LG_MOCK=1 python software/server/lg_server.py        # server echoes back the received audio + fake text
python software/server/lg_client.py --wav test.wav   # (optional) check the server from the computer
```
Point the ESP32 to `ws://<laptop-ip>:8000/ws`. If you hear your own voice back through the speaker, the microphone, Wi-Fi, WebSocket and speaker all work. Once the GPU server is ready, only the IP address changes.
 
Notes: bandwidth is about 32 KB/s in each direction. Use a playback ring buffer of at least 1 second.
 