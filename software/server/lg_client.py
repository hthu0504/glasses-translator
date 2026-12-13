"""
LinguaGlass glasses simulator: streams a WAV file (16 kHz, mono, 16-bit) to the server in 320 ms chunks
at real-time pace, receives the translated text + audio, saves the audio and measures latency.

    python lg_client.py --wav test_en.wav --url ws://localhost:8000/ws --tgt vie --out out_client.wav
"""
import argparse
import asyncio
import json
import time
import wave

import websockets

SR = 16000
CHUNK_MS = 320
CHUNK_BYTES = SR * CHUNK_MS // 1000 * 2   # PCM16 -> 2 byte/sample


def read_pcm16(path):
    with wave.open(path, "rb") as w:
        assert w.getnchannels() == 1 and w.getsampwidth() == 2 and w.getframerate() == SR, \
            "WAV must be 16 kHz, mono, 16-bit"
        return w.readframes(w.getnframes())


async def main(a):
    pcm = read_pcm16(a.wav)
    dur = len(pcm) / 2 / SR
    texts, audio = [], bytearray()
    stat = {"first_text": None, "first_audio": None}

    async with websockets.connect(a.url, max_size=None) as ws:
        print("server:", await ws.recv())
        await ws.send(json.dumps({"type": "start", "tgt_lang": a.tgt}))
        t0 = time.time()

        async def sender():
            for i in range(0, len(pcm), CHUNK_BYTES):
                await ws.send(pcm[i:i + CHUNK_BYTES])
                if not a.fast:
                    await asyncio.sleep(CHUNK_MS / 1000)     # simulate real microphone pacing
            await ws.send(json.dumps({"type": "stop"}))      # user released the button

        async def receiver():
            async for msg in ws:
                now = time.time() - t0
                if isinstance(msg, bytes):
                    stat["first_audio"] = stat["first_audio"] or now
                    audio.extend(msg)
                else:
                    d = json.loads(msg)
                    if d["type"] == "text":
                        stat["first_text"] = stat["first_text"] or now
                        texts.append(d["text"])
                        print(f"[{now:6.2f}s] {d['text']}")
                    elif d["type"] == "end":
                        return
                    elif d["type"] == "error":
                        print("ERROR:", d)

        await asyncio.gather(sender(), receiver())
        total = time.time() - t0

    with wave.open(a.out, "wb") as w:
        w.setnchannels(1); w.setsampwidth(2); w.setframerate(SR); w.writeframes(bytes(audio))

    print("\n===== CLIENT =====")
    print("Translation:", " ".join(texts))
    print(f"Input audio: {dur:.1f}s | Total time until 'end': {total:.1f}s "
          f"(delay after speaker stopped: {total - dur:.1f}s)" if not a.fast else f"Total: {total:.1f}s")
    print(f"First text: {stat['first_text']}s | First translated audio: {stat['first_audio']}s (from start of speech)")
    print(f"Translated audio received: {len(audio) / 2 / SR:.1f}s -> {a.out}")


if __name__ == "__main__":
    p = argparse.ArgumentParser()
    p.add_argument("--wav", required=True)
    p.add_argument("--url", default="ws://localhost:8000/ws")
    p.add_argument("--tgt", default="vie")
    p.add_argument("--out", default="out_client.wav")
    p.add_argument("--fast", action="store_true", help="send as fast as possible instead of at real-time pace")
    asyncio.run(main(p.parse_args()))
