# LinguaGlass

Translation glasses built on an ESP32-S3 (Seeed XIAO ESP32S3 Sense). The glasses capture and
play audio; translation runs on a GPU server using Meta SeamlessStreaming.

## Repository layout

| Path | Contents |
|---|---|
| `firmware/` | Microcontroller firmware |
| `core/` | Core translation pipeline (Python) |
| `software/` | Translation server, glasses simulator and Colab notebook |
| `app/` | Mobile application (future phase) |
| `docs/` | Design decisions, validation notes and protocol |

## Software

- [software/server/](software/server/): WebSocket translation server (`lg_server.py`) and glasses
  simulator (`lg_client.py`). See [software/server/README.md](software/server/README.md) for how to
  run mock mode on a laptop and the real server on Colab.
- [software/notebooks/LinguaGlass_Seamless_EN_VI_test.ipynb](software/notebooks/LinguaGlass_Seamless_EN_VI_test.ipynb):
  Colab notebook that installs SeamlessStreaming, tests English → Vietnamese and runs the server.
- [docs/PROTOCOL.md](docs/PROTOCOL.md): glasses ↔ server WebSocket protocol.
