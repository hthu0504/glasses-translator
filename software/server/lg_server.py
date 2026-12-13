"""
LinguaGlass translation server (WebSocket).

The glasses (ESP32) or lg_client.py connect to ws://<host>:8000/ws
Protocol: see docs/PROTOCOL.md

Real mode (needs an NVIDIA GPU + seamless_communication):
    python lg_server.py
Mock mode (no GPU; for the hardware team to test the ESP32 - the server echoes back the audio it receives):
    LG_MOCK=1 python lg_server.py

Environment variables:
    LG_MOCK=1                  enable mock mode
    LG_TGT=vie                 default target language
    LG_PORT=8000               port
    LG_DECISION_THRESHOLD=0.5  lower -> translates earlier (less latency) but may be less accurate
    LG_MIN_START_WAIT=192      w2v-BERT frames to wait before translating starts; lower -> less latency
"""
import asyncio
import json
import logging
import os
import time
from concurrent.futures import ThreadPoolExecutor

import numpy as np
import uvicorn
from fastapi import FastAPI, WebSocket, WebSocketDisconnect

SR = 16000                       # input/output sample rate
CHUNK_MS = 320
CHUNK_SAMPLES = SR * CHUNK_MS // 1000
MOCK = os.environ.get("LG_MOCK") == "1"
DEFAULT_TGT = os.environ.get("LG_TGT", "vie")
PORT = int(os.environ.get("LG_PORT", "8000"))

logging.basicConfig(level=logging.INFO, format="%(asctime)s %(levelname)s %(message)s")
log = logging.getLogger("lg")


def _resample(x: np.ndarray, sr_in: int, sr_out: int) -> np.ndarray:
    if sr_in == sr_out or len(x) == 0:
        return x
    n = int(round(len(x) * sr_out / sr_in))
    return np.interp(np.linspace(0, len(x) - 1, n), np.arange(len(x)), x).astype(np.float32)


# ----------------------------------------------------------------------------- engines
class SeamlessEngine:
    """Wraps the SeamlessStreaming agent. The model is loaded once; each connection has its own states."""

    def __init__(self):
        from simuleval import options
        from simuleval.utils.arguments import cli_argument_list
        from simuleval.agents import TreeAgentPipeline
        from simuleval.data.segments import SpeechSegment, TextSegment
        from seamless_communication.streaming.agents.seamless_streaming_s2st import (
            SeamlessStreamingS2STJointVADAgent,
        )
        self.SpeechSegment, self.TextSegment = SpeechSegment, TextSegment
        self.TreeAgentPipeline = TreeAgentPipeline

        cfg = dict(
            source_segment_size=CHUNK_MS, device="cuda:0", dtype="fp16",
            min_starting_wait_w2vbert=int(os.environ.get("LG_MIN_START_WAIT", "192")),
            decision_threshold=float(os.environ.get("LG_DECISION_THRESHOLD", "0.5")),
            min_unit_chunk_size=50, no_early_stop=True, max_len_a=0, max_len_b=100,
            task="s2st", tgt_lang=DEFAULT_TGT, block_ngrams=True, detokenize_units=True,
            vocoder_name="vocoder_v2", upstream_idx=1,
        )
        parser = options.general_parser()
        parser.add_argument("-f", "--f", default="1")
        SeamlessStreamingS2STJointVADAgent.add_args(parser)
        args, _ = parser.parse_known_args(cli_argument_list(cfg))
        t0 = time.time()
        self.system = SeamlessStreamingS2STJointVADAgent.from_args(args)
        log.info("Seamless agent loaded in %.1fs (cfg: threshold=%s, min_start_wait=%s)",
                 time.time() - t0, cfg["decision_threshold"], cfg["min_starting_wait_w2vbert"])

    def new_session(self):
        return self.system.build_states()

    def _root(self, states):
        if isinstance(self.system, self.TreeAgentPipeline):
            return states[self.system.source_module]
        return self.system.states[0]

    def reset(self, states):
        it = states.values() if isinstance(self.system, self.TreeAgentPipeline) else states
        for s in it:
            s.reset()

    def push(self, states, chunk: np.ndarray, tgt: str, last: bool):
        seg = self.SpeechSegment(content=chunk, sample_rate=SR, finished=last, tgt_lang=tgt)
        if last:
            self._root(states).source_finished = True
        out = self.system.pushpop(seg, states)
        segs = out if isinstance(out, list) else [out]
        texts, audio, sr = [], [], SR
        for s in segs:
            if s.is_empty:
                continue
            if isinstance(s, self.TextSegment) and s.content:
                texts.append(s.content)
            elif isinstance(s, self.SpeechSegment) and len(s.content):
                audio.extend(s.content)
                sr = s.sample_rate
        if last or all(s.finished for s in segs):
            self.reset(states)          # end of a sentence (VAD) or the user released the button
        return texts, _resample(np.asarray(audio, dtype=np.float32), sr, SR)


class MockEngine:
    """No GPU needed: echoes the received audio + fake text. For testing the ESP32/network."""

    def new_session(self):
        return {"n": 0}

    def reset(self, states):
        states["n"] = 0

    def push(self, states, chunk, tgt, last):
        states["n"] += 1
        texts = [f"[mock {tgt}] {states['n'] * CHUNK_MS / 1000:.2f}s"] if states["n"] % 5 == 0 or last else []
        if last:
            self.reset(states)
        return texts, chunk.astype(np.float32)


engine = MockEngine() if MOCK else SeamlessEngine()
gpu = ThreadPoolExecutor(max_workers=1)   # GPU work runs sequentially to avoid contention between connections
app = FastAPI()


@app.get("/health")
def health():
    return {"ok": True, "mock": MOCK, "sample_rate": SR, "chunk_ms": CHUNK_MS, "default_tgt": DEFAULT_TGT}


class Session:
    def __init__(self):
        self.states = engine.new_session()
        self.buf = np.zeros(0, dtype=np.float32)
        self.tgt = DEFAULT_TGT
        self.t_start = time.time()
        self.first_out_logged = False


async def _process(ws: WebSocket, sess: Session, chunk: np.ndarray, last: bool):
    loop = asyncio.get_running_loop()
    texts, audio = await loop.run_in_executor(gpu, engine.push, sess.states, chunk, sess.tgt, last)
    for t in texts:
        await ws.send_text(json.dumps({"type": "text", "text": t}, ensure_ascii=False))
    if len(audio):
        pcm = (np.clip(audio, -1, 1) * 32767).astype("<i2").tobytes()
        await ws.send_bytes(pcm)
    if (texts or len(audio)) and not sess.first_out_logged:
        sess.first_out_logged = True
        log.info("first output after %.2fs", time.time() - sess.t_start)


@app.websocket("/ws")
async def ws_endpoint(ws: WebSocket):
    await ws.accept()
    sess = Session()
    log.info("client connected: %s", ws.client)
    await ws.send_text(json.dumps({"type": "ready", "sample_rate": SR, "chunk_ms": CHUNK_MS,
                                   "tgt_lang": sess.tgt, "mock": MOCK}))
    try:
        while True:
            msg = await ws.receive()
            if msg["type"] == "websocket.disconnect":
                break
            if msg.get("bytes") is not None:                       # audio PCM16LE mono 16 kHz
                pcm = np.frombuffer(msg["bytes"], dtype="<i2").astype(np.float32) / 32768.0
                sess.buf = np.concatenate([sess.buf, pcm])
                while len(sess.buf) >= CHUNK_SAMPLES:
                    chunk, sess.buf = sess.buf[:CHUNK_SAMPLES], sess.buf[CHUNK_SAMPLES:]
                    await _process(ws, sess, chunk, last=False)
            elif msg.get("text") is not None:                      # JSON command
                try:
                    data = json.loads(msg["text"])
                except json.JSONDecodeError:
                    await ws.send_text(json.dumps({"type": "error", "message": "invalid json"}))
                    continue
                kind = data.get("type")
                if kind == "start":
                    sess.tgt = data.get("tgt_lang", sess.tgt)
                    engine.reset(sess.states)
                    sess.buf = np.zeros(0, dtype=np.float32)
                    sess.t_start, sess.first_out_logged = time.time(), False
                    await ws.send_text(json.dumps({"type": "started", "tgt_lang": sess.tgt}))
                elif kind == "stop":
                    # flush the remainder + 0.5 s of silence so the model finishes the last sentence
                    tail = np.concatenate([sess.buf, np.zeros(SR // 2, dtype=np.float32)])
                    sess.buf = np.zeros(0, dtype=np.float32)
                    for i in range(0, len(tail), CHUNK_SAMPLES):
                        await _process(ws, sess, tail[i:i + CHUNK_SAMPLES],
                                       last=i + CHUNK_SAMPLES >= len(tail))
                    await ws.send_text(json.dumps({"type": "end"}))
                elif kind == "ping":
                    await ws.send_text(json.dumps({"type": "pong"}))
                else:
                    await ws.send_text(json.dumps({"type": "error", "message": f"unknown type {kind}"}))
    except WebSocketDisconnect:
        pass
    finally:
        log.info("client disconnected: %s", ws.client)


if __name__ == "__main__":
    uvicorn.run(app, host="0.0.0.0", port=PORT, ws_max_size=16 * 1024 * 1024, log_level="warning")
