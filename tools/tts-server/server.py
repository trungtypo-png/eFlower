#!/usr/bin/env python3
"""Lightweight Edge-TTS -> IMA ADPCM / PCM WAV server for Metalio E-Ink4 Plus (WitchHunt)."""

import asyncio
import hashlib
import logging
import os
from pathlib import Path
import re
import tempfile
import time

from aiohttp import web
import edge_tts

logging.basicConfig(
    level=os.environ.get("TTS_LOG_LEVEL", "INFO"),
    format="%(asctime)s [%(levelname)s] %(message)s",
)
log = logging.getLogger("witchhunt-tts")

PORT = int(os.environ.get("TTS_PORT", "8765"))
API_KEY = os.environ.get("TTS_API_KEY", "").strip()
DEFAULT_VOICE = os.environ.get("TTS_DEFAULT_VOICE", "vi-VN-HoaiMyNeural")
CACHE_DIR = Path(os.environ.get("TTS_CACHE_DIR", "/var/cache/witchhunt-tts"))
CACHE_MAX_BYTES = int(os.environ.get("TTS_CACHE_MAX_MB", "500")) * 1024 * 1024
MAX_TEXT_CHARS = 80000
CHUNK_MAX_CHARS = 3500
MAX_CONCURRENT = int(os.environ.get("TTS_MAX_CONCURRENT", "4"))
SAMPLE_TEXT = "Xin chào, đây là giọng đọc thử trên Metalio."

CURATED_VOICES = [
    {"id": "vi-VN-HoaiMyNeural", "name": "Vietnamese (Hoai My)", "lang": "vi-VN"},
    {"id": "vi-VN-NamMinhNeural", "name": "Vietnamese (Nam Minh)", "lang": "vi-VN"},
    {"id": "en-US-AriaNeural", "name": "English US (Aria)", "lang": "en-US"},
    {"id": "en-US-GuyNeural", "name": "English US (Guy)", "lang": "en-US"},
    {"id": "en-GB-SoniaNeural", "name": "English UK (Sonia)", "lang": "en-GB"},
    {"id": "ja-JP-NanamiNeural", "name": "Japanese (Nanami)", "lang": "ja-JP"},
    {"id": "zh-CN-XiaoxiaoNeural", "name": "Chinese (Xiaoxiao)", "lang": "zh-CN"},
]

QREADER_EDGE_FALLBACK = {
    "Phạm Tuyên": "vi-VN-NamMinhNeural",
    "Thái Sơn": "vi-VN-NamMinhNeural",
    "Xuân Vĩnh": "vi-VN-NamMinhNeural",
    "Thanh Bình": "vi-VN-NamMinhNeural",
    "Trúc Ly": "vi-VN-HoaiMyNeural",
    "Ngọc Linh": "vi-VN-HoaiMyNeural",
    "Đoan Trang": "vi-VN-HoaiMyNeural",
    "Thục Đoan": "vi-VN-HoaiMyNeural",
    "Quang Sơn": "vi-VN-NamMinhNeural",
    "Ngọc Trân": "vi-VN-HoaiMyNeural",
    "Mỹ Duyên": "vi-VN-HoaiMyNeural",
    "Quỳnh Anh": "vi-VN-HoaiMyNeural",
    "Đức Trí": "vi-VN-NamMinhNeural",
    "Kim Thanh": "vi-VN-HoaiMyNeural",
    "Ngọc Huyền": "vi-VN-HoaiMyNeural",
    "Adam": "vi-VN-NamMinhNeural",
}

DEVICE_LINKS: dict[str, dict] = {}

SYNTH_SEM = asyncio.Semaphore(MAX_CONCURRENT)
INFLIGHT: dict[str, asyncio.Future] = {}
RATE_RE = re.compile(r"^[+-]\d{1,3}%$")


def normalize_text(text: str) -> str:
    return re.sub(r"\s+", " ", text).strip()


def normalize_rate(rate: str | int | float | None) -> str:
    if rate is None or rate == "":
        return "+0%"
    if isinstance(rate, (int, float)):
        v = max(-50, min(100, int(rate)))
        return f"{v:+d}%"
    s = str(rate).strip()
    if RATE_RE.match(s):
        return s
    return "+0%"


def authorized(request: web.Request) -> bool:
    if not API_KEY:
        return True
    auth = request.headers.get("Authorization", "")
    if auth.startswith("Bearer ") and auth[7:].strip() == API_KEY:
        return True
    if request.query.get("key", "").strip() == API_KEY:
        return True
    return False


def cache_key(voice: str, rate: str, fmt: str, text: str, emotion_level: int = 0, scene_tone: str = "1.0", voice_variance: str = "0.7") -> str:
    h = hashlib.sha256()
    h.update(f"{voice}|{rate}|{fmt}|e{emotion_level}|s{scene_tone}|v{voice_variance}|{text}".encode("utf-8"))
    return h.hexdigest()


def prune_cache_if_needed() -> None:
    try:
        files = [p for p in CACHE_DIR.glob("*.wav") if p.is_file()]
        total = sum(p.stat().st_size for p in files)
        if total <= CACHE_MAX_BYTES:
            return
        files.sort(key=lambda p: p.stat().st_atime)
        for p in files:
            if total <= CACHE_MAX_BYTES * 0.85:
                break
            sz = p.stat().st_size
            p.unlink(missing_ok=True)
            total -= sz
    except Exception as exc:
        log.warning("Cache prune error: %s", exc)


def split_chunks(text: str, max_chars: int = CHUNK_MAX_CHARS) -> list[str]:
    if len(text) <= max_chars:
        return [text]
    chunks: list[str] = []
    pos = 0
    n = len(text)
    while pos < n:
        end = min(n, pos + max_chars)
        if end < n:
            split_at = -1
            for sep in (". ", "! ", "? ", "; ", "\n", ", ", " "):
                idx = text.rfind(sep, pos + max_chars // 2, end)
                if idx > split_at:
                    split_at = idx + len(sep)
            if split_at > pos:
                end = split_at
        part = text[pos:end].strip()
        if part:
            chunks.append(part)
        pos = end
    return chunks or [text]


async def synthesize_wav(text: str, voice: str, rate: str, fmt: str, dest_path: Path) -> bytes:
    CACHE_DIR.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=CACHE_DIR) as tmpdir:
        tmp = Path(tmpdir)
        chunks = split_chunks(text)
        mp3_parts: list[Path] = []
        for idx, chunk in enumerate(chunks):
            part = tmp / f"part_{idx:03d}.mp3"
            last_err: Exception | None = None
            for attempt in range(3):
                try:
                    part.unlink(missing_ok=True)
                    communicate = edge_tts.Communicate(text=chunk, voice=voice, rate=rate)
                    await asyncio.wait_for(communicate.save(str(part)), timeout=20.0)
                    if part.exists() and part.stat().st_size > 0:
                        last_err = None
                        break
                except Exception as exc:
                    last_err = exc
                    log.warning("edge-tts attempt %d/3 failed (%s)", attempt + 1, exc)
                    await asyncio.sleep(0.8)
            if last_err is not None:
                raise last_err
            mp3_parts.append(part)

        wav_tmp = CACHE_DIR / f".{dest_path.name}.{os.getpid()}.tmp"
        if fmt == "pcm":
            codec_args = ["-c:a", "pcm_s16le"]
        else:
            codec_args = ["-c:a", "adpcm_ima_wav", "-block_size", "256"]

        if len(mp3_parts) == 1:
            input_args = ["-i", str(mp3_parts[0])]
        else:
            concat_list = tmp / "concat.txt"
            concat_list.write_text("".join(f"file '{p}'\n" for p in mp3_parts), encoding="utf-8")
            input_args = ["-f", "concat", "-safe", "0", "-i", str(concat_list)]

        proc = await asyncio.create_subprocess_exec(
            "ffmpeg",
            "-y",
            "-loglevel",
            "error",
            *input_args,
            "-ac",
            "1",
            "-ar",
            "16000",
            *codec_args,
            "-f",
            "wav",
            str(wav_tmp),
            stdout=asyncio.subprocess.PIPE,
            stderr=asyncio.subprocess.PIPE,
        )
        _, stderr = await proc.communicate()
        if proc.returncode != 0 or not wav_tmp.exists():
            wav_tmp.unlink(missing_ok=True)
            raise RuntimeError(f"ffmpeg failed ({proc.returncode}): {stderr.decode('utf-8', 'ignore')}")

        data = wav_tmp.read_bytes()
        os.replace(wav_tmp, dest_path)
        prune_cache_if_needed()
        return data


async def handle_health(_request: web.Request) -> web.Response:
    return web.json_response(
        {
            "status": "ok",
            "engine": "edge-tts",
            "default_voice": DEFAULT_VOICE,
            "formats": ["adpcm", "pcm"],
        }
    )


async def handle_voices(_request: web.Request) -> web.Response:
    return web.json_response({"voices": CURATED_VOICES})


async def handle_tts(request: web.Request) -> web.Response:
    if not authorized(request):
        return web.json_response({"error": "unauthorized"}, status=401)

    try:
        payload = await request.json()
    except Exception:
        return web.json_response({"error": "invalid json"}, status=400)

    text = normalize_text(str(payload.get("text", "")))
    if not text:
        return web.json_response({"error": "empty text"}, status=400)
    if len(text) > MAX_TEXT_CHARS:
        text = text[:MAX_TEXT_CHARS]

    voice = str(payload.get("voice") or DEFAULT_VOICE).strip()
    edge_voice = QREADER_EDGE_FALLBACK.get(voice, voice)
    rate = normalize_rate(payload.get("rate"))
    if payload.get("speed") is not None:
        try:
            spd = max(0.5, min(2.0, float(payload["speed"])))
            rate = normalize_rate(int(round((spd - 1.0) * 100)))
        except (TypeError, ValueError):
            pass
    emotion_level = int(payload.get("emotion_level") or 0)
    scene_tone = str(payload.get("scene_tone") or "1.0").strip()
    voice_variance = str(payload.get("voice_variance") or "0.7").strip()
    fmt = str(payload.get("format") or "adpcm").strip().lower()
    if fmt not in ("adpcm", "pcm"):
        fmt = "adpcm"

    key = cache_key(voice, rate, fmt, text, emotion_level, scene_tone, voice_variance)
    cached_path = CACHE_DIR / f"{key}.wav"
    if cached_path.exists():
        os.utime(cached_path, None)
        data = cached_path.read_bytes()
        return web.Response(
            body=data,
            status=200,
            content_type="audio/wav",
            headers={"X-TTS-Cache": "HIT"},
        )

    t0 = time.monotonic()
    fut = INFLIGHT.get(key)
    if fut is None:
        loop = asyncio.get_running_loop()
        fut = loop.create_future()
        INFLIGHT[key] = fut
        try:
            async with SYNTH_SEM:
                if cached_path.exists():
                    data = cached_path.read_bytes()
                else:
                    data = await synthesize_wav(text, edge_voice, rate, fmt, cached_path)
            fut.set_result(data)
        except Exception as exc:
            fut.set_exception(exc)
            log.exception("TTS synthesis failed")
            return web.json_response({"error": str(exc)}, status=500)
        finally:
            INFLIGHT.pop(key, None)
    else:
        data = await fut

    dt = int((time.monotonic() - t0) * 1000)
    log.info("TTS voice=%s rate=%s fmt=%s chars=%d bytes=%d ms=%d", voice, rate, fmt, len(text), len(data), dt)
    return web.Response(
        body=data,
        status=200,
        content_type="audio/wav",
        headers={"X-TTS-Cache": "MISS"},
    )


async def handle_sample(request: web.Request) -> web.Response:
    if not authorized(request):
        return web.json_response({"error": "unauthorized"}, status=401)
    voice = str(request.query.get("voice") or DEFAULT_VOICE).strip()
    rate = normalize_rate(request.query.get("rate"))
    fmt = str(request.query.get("format") or "adpcm").strip().lower()
    if fmt not in ("adpcm", "pcm"):
        fmt = "adpcm"
    key = cache_key(voice, rate, fmt, SAMPLE_TEXT)
    cached_path = CACHE_DIR / f"{key}.wav"
    if cached_path.exists():
        os.utime(cached_path, None)
        return web.Response(
            body=cached_path.read_bytes(),
            status=200,
            content_type="audio/wav",
            headers={"X-TTS-Cache": "HIT"},
        )
    data = await synthesize_wav(SAMPLE_TEXT, voice, rate, fmt, cached_path)
    return web.Response(
        body=data,
        status=200,
        content_type="audio/wav",
        headers={"X-TTS-Cache": "MISS"},
    )


async def prewarm_sample(_app: web.Application) -> None:
    try:
        key = cache_key(DEFAULT_VOICE, "+0%", "adpcm", SAMPLE_TEXT)
        cached_path = CACHE_DIR / f"{key}.wav"
        if not cached_path.exists():
            await synthesize_wav(SAMPLE_TEXT, DEFAULT_VOICE, "+0%", "adpcm", cached_path)
            log.info("Pre-warmed sample TTS cache: %s", cached_path.name)
    except Exception as exc:
        log.warning("Sample pre-warm skipped: %s", exc)


async def handle_auth_device(request: web.Request) -> web.Response:
    try:
        payload = await request.json()
    except Exception:
        payload = {}
    code = str(payload.get("device_id") or "").strip() or os.urandom(3).hex().upper()
    DEVICE_LINKS[code] = {"status": "pending", "created": time.time()}
    host = request.headers.get("Host", f"127.0.0.1:{PORT}")
    scheme = "https" if request.secure else "http"
    return web.json_response({"code": code, "url": f"{scheme}://{host}/link?code={code}"})


async def handle_auth_poll(request: web.Request) -> web.Response:
    code = request.query.get("code", "").strip()
    entry = DEVICE_LINKS.get(code)
    if not entry:
        return web.json_response({"status": "pending"})
    return web.json_response(entry)


async def handle_link_page(request: web.Request) -> web.Response:
    code = request.query.get("code") or request.query.get("device") or ""
    if request.method == "POST":
        form = await request.post()
        code = str(form.get("code") or code).strip()
        key = str(form.get("api_key") or API_KEY).strip()
        host = request.headers.get("Host", f"127.0.0.1:{PORT}")
        scheme = "https" if request.secure else "http"
        DEVICE_LINKS[code] = {
            "status": "linked",
            "api_key": key,
            "server_url": f"{scheme}://{host}",
            "voice": DEFAULT_VOICE,
        }
        return web.Response(text=f"<h2>Da lien ket thiet bi {code} thanh cong!</h2>", content_type="text/html")
    html = (
        f"<h3>Lien ket may doc sach ({code})</h3>"
        f"<form method='post'><input type='hidden' name='code' value='{code}'/>"
        f"API Key: <input name='api_key' value='{API_KEY}'/><br><br>"
        f"<button type='submit'>Lien ket thiet bi nay</button></form>"
    )
    return web.Response(text=html, content_type="text/html")


def create_app() -> web.Application:
    app = web.Application(client_max_size=1024 * 1024)
    app.router.add_get("/health", handle_health)
    app.router.add_get("/voices", handle_voices)
    app.router.add_get("/sample", handle_sample)
    app.router.add_post("/tts", handle_tts)
    app.router.add_post("/auth/device", handle_auth_device)
    app.router.add_get("/auth/poll", handle_auth_poll)
    app.router.add_get("/link", handle_link_page)
    app.router.add_post("/link", handle_link_page)
    app.on_startup.append(prewarm_sample)
    return app


if __name__ == "__main__":
    CACHE_DIR.mkdir(parents=True, exist_ok=True)
    log.info("Starting WitchHunt TTS server on 0.0.0.0:%d (cache=%s)", PORT, CACHE_DIR)
    web.run_app(create_app(), host="0.0.0.0", port=PORT, access_log=None)
