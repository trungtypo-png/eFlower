#!/usr/bin/env python3
"""Lightweight Edge-TTS -> IMA ADPCM / PCM WAV server for Metalio E-Ink4 Plus (WitchHunt)."""

import asyncio
from datetime import datetime, timedelta, timezone
import hashlib
import json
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
KEYS_FILE = Path(os.environ.get("TTS_KEYS_FILE", "/etc/qreader-tts/keys.json"))
DEFAULT_VOICE = os.environ.get("TTS_DEFAULT_VOICE", "vi-VN-HoaiMyNeural")
CACHE_DIR = Path(os.environ.get("TTS_CACHE_DIR", "/var/cache/witchhunt-tts"))
QUOTA_FILE = CACHE_DIR / "quota_state.json"
CACHE_MAX_BYTES = int(os.environ.get("TTS_CACHE_MAX_MB", "500")) * 1024 * 1024
MAX_TEXT_CHARS = 80000
CHUNK_MAX_CHARS = 3500
MAX_CONCURRENT = int(os.environ.get("TTS_MAX_CONCURRENT", "4"))
OPEN_FREE_CHAPTERS_PER_DAY = int(os.environ.get("TTS_FREE_OPEN_CHAPTERS", "3"))
SAMPLE_TEXT = "Xin chào, đây là giọng đọc thử trên Metalio."
VN_TZ = timezone(timedelta(hours=7))

FREE_VOICES = {
    v.strip()
    for v in os.environ.get("TTS_FREE_VOICES", "vi-VN-HoaiMyNeural,vi-VN-NamMinhNeural").split(",")
    if v.strip()
}

CURATED_VOICES = [
    {"id": "vi-VN-HoaiMyNeural", "name": "Vietnamese (Hoai My)", "lang": "vi-VN", "tier": "free"},
    {"id": "vi-VN-NamMinhNeural", "name": "Vietnamese (Nam Minh)", "lang": "vi-VN", "tier": "free"},
    {"id": "Phạm Tuyên", "name": "Phạm Tuyên (Nam · Bắc · Tự nhiên)", "lang": "vi-VN", "tier": "open"},
    {"id": "Thái Sơn", "name": "Thái Sơn (Nam · Nam · Kể chuyện)", "lang": "vi-VN", "tier": "open"},
    {"id": "Xuân Vĩnh", "name": "Xuân Vĩnh (Nam · Nam · Tự nhiên)", "lang": "vi-VN", "tier": "open"},
    {"id": "Thanh Bình", "name": "Thanh Bình (Nam · Bắc · Kể chuyện)", "lang": "vi-VN", "tier": "open"},
    {"id": "Trúc Ly", "name": "Trúc Ly (Nữ · Bắc · Tự nhiên)", "lang": "vi-VN", "tier": "open"},
    {"id": "Ngọc Linh", "name": "Ngọc Linh (Nữ · Bắc · Kể chuyện)", "lang": "vi-VN", "tier": "open"},
    {"id": "Đoan Trang", "name": "Đoan Trang (Nữ · Bắc · Tự nhiên)", "lang": "vi-VN", "tier": "open"},
    {"id": "Thục Đoan", "name": "Thục Đoan (Nữ · Nam · Kể chuyện)", "lang": "vi-VN", "tier": "open"},
    {"id": "Quang Sơn", "name": "Quang Sơn (Nam · Trung · Tự nhiên)", "lang": "vi-VN", "tier": "open"},
    {"id": "Ngọc Trân", "name": "Ngọc Trân (Nữ · Trung · Tự nhiên)", "lang": "vi-VN", "tier": "open"},
    {"id": "Mỹ Duyên", "name": "Mỹ Duyên (Nữ · Nam · Đọc truyện)", "lang": "vi-VN", "tier": "open"},
    {"id": "Quỳnh Anh", "name": "Quỳnh Anh (Nữ · Bắc · Đọc truyện)", "lang": "vi-VN", "tier": "open"},
    {"id": "Đức Trí", "name": "Đức Trí (Nam · Nam · Đọc truyện)", "lang": "vi-VN", "tier": "open"},
    {"id": "Kim Thanh", "name": "Kim Thanh (Nữ · Nam · Đọc truyện)", "lang": "vi-VN", "tier": "open"},
    {"id": "Ngọc Huyền", "name": "Ngọc Huyền (Nữ · Bắc · Tự nhiên)", "lang": "vi-VN", "tier": "open"},
    {"id": "Adam", "name": "Adam (Nam · Nam · Tự nhiên)", "lang": "vi-VN", "tier": "open"},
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
_KEYS_CACHE: dict = {"mtime": -1.0, "keys": {}}
_QUOTA_STATE: dict | None = None

SYNTH_SEM = asyncio.Semaphore(MAX_CONCURRENT)
INFLIGHT: dict[str, asyncio.Future] = {}
RATE_RE = re.compile(r"^[+-]\d{1,3}%$")


def today_vn() -> str:
    return datetime.now(VN_TZ).strftime("%Y-%m-%d")


def load_keys_hot() -> dict[str, dict]:
    if KEYS_FILE.exists():
        try:
            mtime = KEYS_FILE.stat().st_mtime
            if mtime != _KEYS_CACHE["mtime"]:
                raw = json.loads(KEYS_FILE.read_text(encoding="utf-8"))
                entries = raw.get("keys", raw) if isinstance(raw, dict) else {}
                parsed: dict[str, dict] = {}
                for k, meta in entries.items():
                    if not isinstance(k, str) or not k.strip():
                        continue
                    if isinstance(meta, dict):
                        tier = str(meta.get("tier") or "free").strip().lower()
                        parsed[k.strip()] = {
                            "label": str(meta.get("label") or ""),
                            "tier": "open" if tier in ("open", "pro") else "free",
                            "max_devices": int(meta.get("max_devices") or 0),
                        }
                    else:
                        parsed[k.strip()] = {"label": str(meta), "tier": "open", "max_devices": 0}
                _KEYS_CACHE["mtime"] = mtime
                _KEYS_CACHE["keys"] = parsed
                log.info("Hot-reloaded %d API keys from %s", len(parsed), KEYS_FILE)
        except Exception as exc:
            log.warning("Failed to reload keys file %s: %s", KEYS_FILE, exc)
        return _KEYS_CACHE["keys"]
    if API_KEY:
        return {API_KEY: {"label": "default", "tier": "open", "max_devices": 0}}
    return {}


def load_quota_state() -> dict:
    global _QUOTA_STATE
    if _QUOTA_STATE is not None:
        return _QUOTA_STATE
    if QUOTA_FILE.exists():
        try:
            _QUOTA_STATE = json.loads(QUOTA_FILE.read_text(encoding="utf-8"))
            if isinstance(_QUOTA_STATE, dict):
                return _QUOTA_STATE
        except Exception:
            pass
    _QUOTA_STATE = {"devices": {}, "daily": {}}
    return _QUOTA_STATE


def save_quota_state() -> None:
    try:
        CACHE_DIR.mkdir(parents=True, exist_ok=True)
        tmp = CACHE_DIR / f".quota_{os.getpid()}.tmp"
        tmp.write_text(json.dumps(load_quota_state(), ensure_ascii=False), encoding="utf-8")
        os.replace(tmp, QUOTA_FILE)
    except Exception as exc:
        log.warning("Failed to save quota state: %s", exc)


def extract_api_key(request: web.Request) -> str:
    auth = request.headers.get("Authorization", "")
    if auth.startswith("Bearer "):
        return auth[7:].strip()
    return request.query.get("key", "").strip()


def resolve_account(request: web.Request) -> tuple[bool, str, dict]:
    keys = load_keys_hot()
    req_key = extract_api_key(request)
    if not keys:
        dev = request.headers.get("X-Device-Id", "").strip() or "anon"
        return True, f"dev:{dev}", {"label": dev, "tier": "free", "max_devices": 0}
    if req_key in keys:
        return True, f"key:{req_key}", keys[req_key]
    return False, "", {}


def get_open_usage(subject: str) -> tuple[int, int]:
    state = load_quota_state()
    today = today_vn()
    day_map = state.setdefault("daily", {}).get(today, {})
    used_list = day_map.get(subject, [])
    return len(used_list), OPEN_FREE_CHAPTERS_PER_DAY


def check_and_record_open_quota(
    subject: str, account: dict, device_id: str, voice: str, book_id: str, chapter_id: str
) -> tuple[bool, str, int, int]:
    state = load_quota_state()
    max_dev = int(account.get("max_devices") or 0)
    if max_dev > 0 and device_id:
        devs = state.setdefault("devices", {}).setdefault(subject, [])
        if device_id not in devs:
            if len(devs) >= max_dev:
                return False, "device_limit", *get_open_usage(subject)
            devs.append(device_id)
            save_quota_state()

    tier = account.get("tier", "free")
    used, limit = get_open_usage(subject)
    if tier == "open" or voice in FREE_VOICES:
        return True, "", used, limit

    today = today_vn()
    daily = state.setdefault("daily", {})
    for old_day in [d for d in list(daily.keys()) if d != today]:
        daily.pop(old_day, None)
    used_list: list[str] = daily.setdefault(today, {}).setdefault(subject, [])
    chap_key = f"{book_id}:{chapter_id}" if (book_id or chapter_id) else f"_adhoc_{len(used_list)}"
    if chap_key not in used_list:
        if len(used_list) >= limit:
            return False, "daily_chapter_limit", len(used_list), limit
        used_list.append(chap_key)
        save_quota_state()
    return True, "", len(used_list), limit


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
    ok, _, _ = resolve_account(request)
    return ok


def cache_key(
    voice: str,
    rate: str,
    fmt: str,
    text: str,
    emotion_level: int = 0,
    scene_tone: str = "1.0",
    voice_variance: str = "0.7",
) -> str:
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
            "free_open_chapters_per_day": OPEN_FREE_CHAPTERS_PER_DAY,
        }
    )


async def handle_voices(request: web.Request) -> web.Response:
    ok, subject, account = resolve_account(request)
    if not ok:
        return web.json_response({"error": "unauthorized"}, status=401)
    tier = account.get("tier", "free")
    used, limit = get_open_usage(subject)
    out = []
    for v in CURATED_VOICES:
        v_tier = v.get("tier", "open")
        locked = (v_tier == "open") and (tier != "open") and (used >= limit)
        out.append({**v, "locked": locked})
    return web.json_response({"tier": tier, "open_used": used, "open_limit": limit, "voices": out})


async def handle_tts(request: web.Request) -> web.Response:
    ok, subject, account = resolve_account(request)
    if not ok:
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
    book_id = str(payload.get("book_id") or "").strip()
    chapter_id = str(payload.get("chapter_id") if payload.get("chapter_id") is not None else "").strip()
    device_id = request.headers.get("X-Device-Id", "").strip()

    allowed, err_code, used, limit = check_and_record_open_quota(
        subject, account, device_id, voice, book_id, chapter_id
    )
    tier = account.get("tier", "free")
    quota_headers = {
        "X-TTS-Tier": tier,
        "X-TTS-Open-Used": str(used),
        "X-TTS-Open-Limit": str(limit),
    }
    if not allowed:
        return web.json_response(
            {"error": err_code, "tier": tier, "used": used, "limit": limit},
            status=403,
            headers=quota_headers,
        )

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
            headers={**quota_headers, "X-TTS-Cache": "HIT"},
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
    log.info(
        "TTS voice=%s tier=%s used=%d/%d rate=%s fmt=%s chars=%d bytes=%d ms=%d",
        voice,
        tier,
        used,
        limit,
        rate,
        fmt,
        len(text),
        len(data),
        dt,
    )
    return web.Response(
        body=data,
        status=200,
        content_type="audio/wav",
        headers={**quota_headers, "X-TTS-Cache": "MISS"},
    )


async def handle_sample(request: web.Request) -> web.Response:
    if not authorized(request):
        return web.json_response({"error": "unauthorized"}, status=401)
    voice = str(request.query.get("voice") or DEFAULT_VOICE).strip()
    edge_voice = QREADER_EDGE_FALLBACK.get(voice, voice)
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
    data = await synthesize_wav(SAMPLE_TEXT, edge_voice, rate, fmt, cached_path)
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
        keys = load_keys_hot()
        meta = keys.get(key, {"tier": "open" if key else "free"})
        tier = meta.get("tier", "free")
        used, limit = get_open_usage(f"key:{key}" if key else f"dev:{code}")
        host = request.headers.get("Host", f"127.0.0.1:{PORT}")
        scheme = "https" if request.secure else "http"
        DEVICE_LINKS[code] = {
            "status": "linked",
            "api_key": key,
            "server_url": f"{scheme}://{host}",
            "voice": DEFAULT_VOICE,
            "tier": tier,
            "open_used": used,
            "open_limit": limit,
        }
        return web.Response(
            text=f"<h2>Da lien ket thiet bi {code} ({tier.upper()}) thanh cong!</h2>",
            content_type="text/html",
        )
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
