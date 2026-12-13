# Translation server

WebSocket server that receives 16 kHz mono PCM16 audio from the glasses and streams back
translated speech and text, using Meta SeamlessStreaming (`facebook/seamless-streaming`).
Default direction: English → Vietnamese.

| File | Purpose |
|---|---|
| `lg_server.py` | FastAPI WebSocket server (`/ws`, `/health`) wrapping the SeamlessStreaming agent |
| `lg_client.py` | Glasses simulator: streams a WAV file in 320 ms chunks and reports latency |
| `requirements.txt` | Dependencies for mock mode and the client |

Protocol: [docs/PROTOCOL.md](../../docs/PROTOCOL.md)

## Mock mode (laptop, no GPU)

Mock mode echoes the received audio back with placeholder text. Use it to test the ESP32,
Wi-Fi and WebSocket path without the model.

```bash
pip install -r software/server/requirements.txt
LG_MOCK=1 python software/server/lg_server.py      # listens on ws://0.0.0.0:8000/ws
```

PowerShell: `$env:LG_MOCK="1"; python software/server/lg_server.py`

Check it with the simulator (WAV must be 16 kHz, mono, 16-bit):

```bash
python software/server/lg_client.py --wav test.wav --url ws://localhost:8000/ws --out out_client.wav
```

To test from the glasses, point the ESP32 at `ws://<laptop-ip>:8000/ws` (same network).

## Real mode (Google Colab, T4 GPU)

Open [software/notebooks/LinguaGlass_Seamless_EN_VI_test.ipynb](../notebooks/LinguaGlass_Seamless_EN_VI_test.ipynb)
in Colab, select a T4 GPU runtime and run the cells in order. The notebook installs the
dependencies (Python 3.10, PyTorch 2.2.2, fairseq2 0.2.1, seamless_communication), runs offline
and streaming tests, then starts the server in section 6 and runs the client against it.
The notebook contains its own copy of `lg_server.py` and `lg_client.py`; keep them in sync
when editing either.

## Configuration

| Variable | Default | Meaning |
|---|---|---|
| `LG_MOCK` | unset | `1` enables mock mode |
| `LG_TGT` | `vie` | Default target language |
| `LG_PORT` | `8000` | Port |
| `LG_DECISION_THRESHOLD` | `0.5` | Lower translates earlier (less latency, possibly less accurate) |
| `LG_MIN_START_WAIT` | `192` | w2v-BERT frames to wait before translating; lower means less latency |
