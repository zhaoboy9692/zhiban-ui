#!/usr/bin/env python3
"""
ZhibanOS Studio - Local Xiaozhi WebSocket v1 AI Voice Server
Supports:
- Real-time 16kHz Opus decode & 24kHz Opus encode via /usr/local/lib/libopus.dylib
- Configurable ASR (SiliconFlow SenseVoiceSmall / Groq / OpenAI Whisper / custom)
- Configurable LLM (DeepSeek / Qwen / OpenAI / custom) + Free/Tavily Web Search tool
- Configurable TTS (macOS offline Tingting / Youdao free online / OpenAI TTS API)
"""

import asyncio
import ctypes
import ctypes.util
import datetime
import html
import io
import json
import math
import os
import re
import struct
import subprocess
import sys
import tempfile
import threading
import time
import urllib.error
import urllib.parse
import urllib.request
import uuid
import wave

import websockets

BASE_DIR = os.path.dirname(os.path.abspath(__file__))
CONF_PATH = os.path.join(BASE_DIR, "voice_config.json")

DEFAULT_VOICE_CONFIG = {
    "llm_provider": "deepseek",
    "llm_base_url": "https://api.deepseek.com/v1",
    "llm_api_key": "",
    "llm_model": "deepseek-chat",
    "system_prompt": (
        "你是智伴桌面机器人小智，一个聪明、热情、风趣的 AI 伙伴。"
        "回答要口语化、简洁清晰，控制在 2 到 4 句话内，不要使用 Markdown 符号、星号或列表编号，"
        "适合直接语音朗读。遇到时效性问题（如新闻、天气、最新数据、价格）主动调用 web_search 工具。"
    ),
    "enable_web_search": True,
    "search_api_key": "",
    "asr_provider": "siliconflow",
    "asr_base_url": "https://api.siliconflow.cn/v1",
    "asr_api_key": "",
    "asr_model": "FunAudioLLM/SenseVoiceSmall",
    "tts_provider": "macos",
    "tts_voice": "Tingting",
    "tts_base_url": "https://api.openai.com/v1",
    "tts_api_key": "",
    "tts_model": "tts-1",
    "history_turns": 8,
}

# In-memory recent voice session logs for Web Studio
VOICE_LOGS = []
VOICE_LOGS_LOCK = threading.Lock()
SAY_TTS_LOCK = threading.Lock()


def add_voice_log(kind, text):
    ts = datetime.datetime.now().strftime("%H:%M:%S")
    entry = {"time": ts, "kind": kind, "text": text}
    with VOICE_LOGS_LOCK:
        VOICE_LOGS.insert(0, entry)
        del VOICE_LOGS[40:]
    print(f"[VOICE {ts}] [{kind}] {text}", flush=True)


def load_voice_config():
    cfg = dict(DEFAULT_VOICE_CONFIG)
    if os.path.isfile(CONF_PATH):
        try:
            with open(CONF_PATH, "r", encoding="utf-8") as f:
                data = json.load(f)
            if isinstance(data, dict):
                cfg.update(data)
        except Exception as e:
            add_voice_log("WARN", f"读取 voice_config.json 失败: {e}")
    return cfg


def save_voice_config(new_cfg):
    cfg = load_voice_config()
    cfg.update(new_cfg)
    tmp = CONF_PATH + ".tmp"
    with open(tmp, "w", encoding="utf-8") as f:
        json.dump(cfg, f, ensure_ascii=False, indent=2)
    os.replace(tmp, CONF_PATH)
    return cfg


class OpusCodec:
    """Thin ctypes wrapper around libopus.dylib (16kHz decode / 24kHz encode, mono 60ms)."""

    OPUS_APPLICATION_VOIP = 2048

    def __init__(self):
        lib_path = None
        for p in (
            "/usr/local/lib/libopus.dylib",
            "/opt/homebrew/lib/libopus.dylib",
        ):
            if os.path.exists(p):
                lib_path = p
                break
        if not lib_path:
            lib_path = ctypes.util.find_library("opus")
        if not lib_path:
            raise RuntimeError("libopus.dylib not found on macOS")

        self.lib = ctypes.CDLL(lib_path)

        self.lib.opus_decoder_create.argtypes = [ctypes.c_int32, ctypes.c_int, ctypes.POINTER(ctypes.c_int)]
        self.lib.opus_decoder_create.restype = ctypes.c_void_p

        self.lib.opus_decode.argtypes = [
            ctypes.c_void_p,
            ctypes.POINTER(ctypes.c_ubyte),
            ctypes.c_int32,
            ctypes.POINTER(ctypes.c_int16),
            ctypes.c_int,
            ctypes.c_int,
        ]
        self.lib.opus_decode.restype = ctypes.c_int

        self.lib.opus_decoder_destroy.argtypes = [ctypes.c_void_p]

        self.lib.opus_encoder_create.argtypes = [
            ctypes.c_int32,
            ctypes.c_int,
            ctypes.c_int,
            ctypes.POINTER(ctypes.c_int),
        ]
        self.lib.opus_encoder_create.restype = ctypes.c_void_p

        self.lib.opus_encode.argtypes = [
            ctypes.c_void_p,
            ctypes.POINTER(ctypes.c_int16),
            ctypes.c_int,
            ctypes.POINTER(ctypes.c_ubyte),
            ctypes.c_int32,
        ]
        self.lib.opus_encode.restype = ctypes.c_int32

        self.lib.opus_encoder_destroy.argtypes = [ctypes.c_void_p]

        err = ctypes.c_int(0)
        self.dec16 = self.lib.opus_decoder_create(16000, 1, ctypes.byref(err))
        if err.value != 0 or not self.dec16:
            raise RuntimeError(f"opus_decoder_create(16k) failed: {err.value}")

        self.enc24 = self.lib.opus_encoder_create(24000, 1, self.OPUS_APPLICATION_VOIP, ctypes.byref(err))
        if err.value != 0 or not self.enc24:
            self.lib.opus_decoder_destroy(self.dec16)
            raise RuntimeError(f"opus_encoder_create(24k) failed: {err.value}")

        # Optional 16kHz encoder for self-test
        self.enc16 = self.lib.opus_encoder_create(16000, 1, self.OPUS_APPLICATION_VOIP, ctypes.byref(err))
        self.dec24 = self.lib.opus_decoder_create(24000, 1, ctypes.byref(err))

    def decode_16k(self, opus_bytes: bytes) -> bytes:
        in_arr = (ctypes.c_ubyte * len(opus_bytes)).from_buffer_copy(opus_bytes)
        out_arr = (ctypes.c_int16 * 1920)()
        samples = self.lib.opus_decode(self.dec16, in_arr, len(opus_bytes), out_arr, 1920, 0)
        if samples <= 0:
            return b""
        return ctypes.string_at(out_arr, samples * 2)

    def encode_24k_60ms(self, pcm_bytes: bytes) -> bytes:
        """Encode exactly 1440 int16 mono samples (2880 bytes) at 24kHz."""
        if len(pcm_bytes) < 2880:
            pcm_bytes = pcm_bytes + b"\x00" * (2880 - len(pcm_bytes))
        in_arr = (ctypes.c_int16 * 1440).from_buffer_copy(pcm_bytes[:2880])
        out_arr = (ctypes.c_ubyte * 4000)()
        n = self.lib.opus_encode(self.enc24, in_arr, 1440, out_arr, 4000)
        if n <= 0:
            return b""
        return bytes(out_arr[:n])

    def encode_16k_60ms(self, pcm_bytes: bytes) -> bytes:
        if len(pcm_bytes) < 1920:
            pcm_bytes = pcm_bytes + b"\x00" * (1920 - len(pcm_bytes))
        in_arr = (ctypes.c_int16 * 960).from_buffer_copy(pcm_bytes[:1920])
        out_arr = (ctypes.c_ubyte * 4000)()
        n = self.lib.opus_encode(self.enc16, in_arr, 960, out_arr, 4000)
        return bytes(out_arr[:n]) if n > 0 else b""

    def close(self):
        for fn, ptr in (
            (self.lib.opus_decoder_destroy, getattr(self, "dec16", None)),
            (self.lib.opus_encoder_destroy, getattr(self, "enc24", None)),
            (self.lib.opus_encoder_destroy, getattr(self, "enc16", None)),
            (self.lib.opus_decoder_destroy, getattr(self, "dec24", None)),
        ):
            if ptr:
                fn(ptr)


def pcm16_rms(pcm_bytes: bytes) -> float:
    n = len(pcm_bytes) // 2
    if n <= 0:
        return 0.0
    vals = struct.unpack(f"<{n}h", pcm_bytes[: n * 2])
    acc = sum(v * v for v in vals)
    return math.sqrt(acc / n)


def pcm16_to_wav_bytes(pcm_bytes: bytes, sample_rate: int = 16000) -> bytes:
    bio = io.BytesIO()
    with wave.open(bio, "wb") as wf:
        wf.setnchannels(1)
        wf.setsampwidth(2)
        wf.setframerate(sample_rate)
        wf.writeframes(pcm_bytes)
    return bio.getvalue()


def clean_speech_text(text: str) -> str:
    text = re.sub(r"[*#`>_~]+", "", text or "")
    text = re.sub(r"\[([^\]]+)\]\([^)]+\)", r"\1", text)
    text = re.sub(r"\s+", " ", text).strip()
    return text


def web_search(query: str, search_api_key: str = "") -> str:
    """Real-time web search: uses Tavily if key provided, else free DuckDuckGo/Bing/Baidu fallback."""
    query = (query or "").strip()
    if not query:
        return "空搜索词"

    if search_api_key:
        try:
            body = json.dumps({
                "api_key": search_api_key,
                "query": query,
                "max_results": 4,
                "include_answer": True,
            }).encode("utf-8")
            req = urllib.request.Request(
                "https://api.tavily.com/search",
                data=body,
                headers={"Content-Type": "application/json"},
                method="POST",
            )
            with urllib.request.urlopen(req, timeout=8) as r:
                d = json.loads(r.read().decode("utf-8"))
                parts = []
                if d.get("answer"):
                    parts.append("摘要: " + d["answer"])
                for item in d.get("results", [])[:4]:
                    parts.append(f"- {item.get('title','')}: {item.get('content','')[:160]}")
                if parts:
                    return "\n".join(parts)
        except Exception as e:
            add_voice_log("SEARCH", f"Tavily 失败转免费引擎: {e}")

    # Free DuckDuckGo HTML fallback
    try:
        qenc = urllib.parse.quote(query)
        req = urllib.request.Request(
            f"https://html.duckduckgo.com/html/?q={qenc}",
            headers={"User-Agent": "Mozilla/5.0 (Macintosh; Intel Mac OS X 10_15_7) AppleWebKit/537.36"},
        )
        with urllib.request.urlopen(req, timeout=8) as r:
            raw = r.read().decode("utf-8", errors="ignore")
        snippets = re.findall(r'class="result__snippet"[^>]*>(.*?)</a>', raw, re.S)
        titles = re.findall(r'class="result__a"[^>]*>(.*?)</a>', raw, re.S)
        out = []
        for i in range(min(4, max(len(titles), len(snippets)))):
            t = html.unescape(re.sub(r"<[^>]+>", "", titles[i])) if i < len(titles) else ""
            s = html.unescape(re.sub(r"<[^>]+>", "", snippets[i])) if i < len(snippets) else ""
            if t or s:
                out.append(f"- {t.strip()}: {s.strip()}")
        if out:
            return "\n".join(out)
    except Exception as e:
        add_voice_log("SEARCH", f"DDG 失败转 Bing: {e}")

    # Free Bing CN fallback
    try:
        qenc = urllib.parse.quote(query)
        req = urllib.request.Request(
            f"https://cn.bing.com/search?q={qenc}",
            headers={"User-Agent": "Mozilla/5.0 (Macintosh; Intel Mac OS X 10_15_7) AppleWebKit/537.36", "Accept-Language": "zh-CN,zh;q=0.9"},
        )
        with urllib.request.urlopen(req, timeout=8) as r:
            raw = r.read().decode("utf-8", errors="ignore")
        blocks = re.findall(r'<li class="b_algo".*?</li>', raw, re.S)
        out = []
        for b in blocks[:4]:
            txt = html.unescape(re.sub(r"<[^>]+>", " ", b))
            txt = re.sub(r"\s+", " ", txt).strip()
            if txt:
                out.append("- " + txt[:200])
        if out:
            return "\n".join(out)
    except Exception as e:
        return f"联网搜索暂不可用: {e}"

    return "未搜索到相关最新结果"


def call_asr(wav_bytes: bytes, cfg: dict) -> str:
    api_key = (cfg.get("asr_api_key") or "").strip()
    if not api_key:
        return "__NO_ASR_KEY__"
    base = (cfg.get("asr_base_url") or "https://api.siliconflow.cn/v1").rstrip("/")
    model = (cfg.get("asr_model") or "FunAudioLLM/SenseVoiceSmall").strip()
    url = f"{base}/audio/transcriptions"

    boundary = "----ZhibanBoundary" + uuid.uuid4().hex
    parts = [
        f"--{boundary}\r\nContent-Disposition: form-data; name=\"model\"\r\n\r\n{model}\r\n".encode("utf-8"),
        f"--{boundary}\r\nContent-Disposition: form-data; name=\"file\"; filename=\"speech.wav\"\r\nContent-Type: audio/wav\r\n\r\n".encode("utf-8"),
        wav_bytes,
        f"\r\n--{boundary}--\r\n".encode("utf-8"),
    ]
    body = b"".join(parts)
    req = urllib.request.Request(
        url,
        data=body,
        headers={
            "Authorization": f"Bearer {api_key}",
            "Content-Type": f"multipart/form-data; boundary={boundary}",
        },
        method="POST",
    )
    with urllib.request.urlopen(req, timeout=15) as r:
        data = json.loads(r.read().decode("utf-8"))
        return (data.get("text") or "").strip()


def call_llm_with_tools(user_text: str, history: list, cfg: dict) -> str:
    api_key = (cfg.get("llm_api_key") or "").strip()
    if not api_key:
        return "你还没有在电脑后台填入 DeepSeek 或大模型的 API Key，请打开控制面板配置后再试。"

    base = (cfg.get("llm_base_url") or "https://api.deepseek.com/v1").rstrip("/")
    model = (cfg.get("llm_model") or "deepseek-chat").strip()
    now_str = datetime.datetime.now().strftime("%Y年%m月%d日 %H:%M")
    sys_prompt = (cfg.get("system_prompt") or DEFAULT_VOICE_CONFIG["system_prompt"]).strip()
    sys_prompt = f"{sys_prompt}\n当前真实时间是 {now_str}。"

    messages = [{"role": "system", "content": sys_prompt}]
    max_hist = max(0, int(cfg.get("history_turns", 8))) * 2
    if max_hist > 0 and history:
        messages.extend(history[-max_hist:])
    messages.append({"role": "user", "content": user_text})

    tools = None
    if cfg.get("enable_web_search", True):
        tools = [
            {
                "type": "function",
                "function": {
                    "name": "web_search",
                    "description": "实时联网搜索最新新闻、天气、百科知识或实时信息。",
                    "parameters": {
                        "type": "object",
                        "properties": {
                            "query": {"type": "string", "description": "搜索关键词"}
                        },
                        "required": ["query"],
                    },
                },
            }
        ]

    def post_chat(msgs, use_tools):
        payload = {"model": model, "messages": msgs, "temperature": 0.7, "max_tokens": 350}
        if use_tools and tools:
            payload["tools"] = tools
            payload["tool_choice"] = "auto"
        req = urllib.request.Request(
            f"{base}/chat/completions",
            data=json.dumps(payload).encode("utf-8"),
            headers={
                "Authorization": f"Bearer {api_key}",
                "Content-Type": "application/json",
            },
            method="POST",
        )
        with urllib.request.urlopen(req, timeout=25) as r:
            return json.loads(r.read().decode("utf-8"))

    res = post_chat(messages, use_tools=True)
    msg = res["choices"][0]["message"]

    if msg.get("tool_calls"):
        messages.append(msg)
        for tc in msg["tool_calls"]:
            fn = tc.get("function", {})
            if fn.get("name") == "web_search":
                try:
                    args = json.loads(fn.get("arguments") or "{}")
                    q = args.get("query", user_text)
                except Exception:
                    q = user_text
                add_voice_log("SEARCH", f"DeepSeek 触发联网搜索: {q}")
                search_res = web_search(q, (cfg.get("search_api_key") or "").strip())
                messages.append({
                    "role": "tool",
                    "tool_call_id": tc["id"],
                    "content": search_res,
                })
        res = post_chat(messages, use_tools=False)
        msg = res["choices"][0]["message"]

    reply = clean_speech_text(msg.get("content") or "")
    return reply or "抱歉，我没有生成有效回答。"


def synthesize_tts_pcm24k(text: str, cfg: dict) -> bytes:
    """Returns signed 16-bit LE 24kHz mono PCM bytes for outgoing speech."""
    provider = (cfg.get("tts_provider") or "macos").strip()
    text = clean_speech_text(text)
    if not text:
        return b""

    if provider == "macos":
        voice = (cfg.get("tts_voice") or "Tingting").strip()
        cmd = ["say", "-v", voice]
        with tempfile.NamedTemporaryFile(suffix=".aiff", delete=False) as tf:
            aiff_path = tf.name
        try:
            subprocess.run([*cmd, "-o", aiff_path, text], check=True, timeout=15)
            p = subprocess.run(
                ["ffmpeg", "-y", "-i", aiff_path, "-ar", "24000", "-ac", "1", "-f", "s16le", "-"],
                capture_output=True,
                check=True,
                timeout=15,
            )
            return p.stdout
        finally:
            if os.path.exists(aiff_path):
                os.unlink(aiff_path)

    if provider == "youdao":
        chunks = [text[i : i + 120] for i in range(0, len(text), 120)]
        pcm_all = []
        for ch in chunks:
            q = urllib.parse.quote(ch)
            url = f"http://dict.youdao.com/dictvoice?audio={q}&le=zh"
            with urllib.request.urlopen(urllib.request.Request(url), timeout=8) as r:
                mp3 = r.read()
            p = subprocess.run(
                ["ffmpeg", "-y", "-i", "pipe:0", "-ar", "24000", "-ac", "1", "-f", "s16le", "-"],
                input=mp3,
                capture_output=True,
                check=True,
                timeout=10,
            )
            pcm_all.append(p.stdout)
        return b"".join(pcm_all)

    if provider == "openai_tts":
        base = (cfg.get("tts_base_url") or "https://api.openai.com/v1").rstrip("/")
        key = (cfg.get("tts_api_key") or cfg.get("llm_api_key") or "").strip()
        model = (cfg.get("tts_model") or "tts-1").strip()
        voice = (cfg.get("tts_voice") or "alloy").strip()
        payload = json.dumps({"model": model, "input": text, "voice": voice, "response_format": "mp3"}).encode("utf-8")
        req = urllib.request.Request(
            f"{base}/audio/speech",
            data=payload,
            headers={"Authorization": f"Bearer {key}", "Content-Type": "application/json"},
            method="POST",
        )
        with urllib.request.urlopen(req, timeout=15) as r:
            mp3 = r.read()
        p = subprocess.run(
            ["ffmpeg", "-y", "-i", "pipe:0", "-ar", "24000", "-ac", "1", "-f", "s16le", "-"],
            input=mp3,
            capture_output=True,
            check=True,
            timeout=10,
        )
        return p.stdout

    return b""


def test_chat_sync(text: str):
    """Synchronous text test callable from studio_server.py."""
    cfg = load_voice_config()
    reply = call_llm_with_tools(text, [], cfg)
    pcm = synthesize_tts_pcm24k(reply, cfg)
    return {"reply": reply, "pcm_bytes": len(pcm), "duration_sec": round(len(pcm) / 48000.0, 2)}


def _detect_lang_pair(text: str, direction: str):
    d = (direction or "auto").strip().lower()
    if d == "zh2en":
        return "zh", "en"
    if d == "en2zh":
        return "en", "zh"
    if d == "zh2ja":
        return "zh", "ja"
    if d == "ja2zh":
        return "ja", "zh"
    # auto detect CJK vs Latin
    has_kana = any("\u3040" <= ch <= "\u30ff" for ch in text)
    if has_kana:
        return "ja", "zh"
    has_han = any("\u4e00" <= ch <= "\u9fff" for ch in text)
    return ("zh", "en") if has_han else ("en", "zh")


def translate_text_sync(text: str, direction: str, cfg: dict):
    """Translate text cleanly using LLM when configured, or free HTTP translation fallback."""
    text = (text or "").strip()
    src_lang, dst_lang = _detect_lang_pair(text, direction)
    if not text:
        return src_lang, dst_lang, ""

    lang_names = {"zh": "简体中文", "en": "地道自然的英文", "ja": "自然口语的日语"}
    api_key = (cfg.get("llm_api_key") or "").strip()
    if api_key:
        base = (cfg.get("llm_base_url") or "https://api.deepseek.com/v1").rstrip("/")
        model = (cfg.get("llm_model") or "deepseek-chat").strip()
        target_name = lang_names.get(dst_lang, dst_lang)
        payload = {
            "model": model,
            "temperature": 0.2,
            "max_tokens": 256,
            "messages": [
                {
                    "role": "system",
                    "content": (
                        f"你是专业实时同声传译。把用户输入准确、自然、口语化地翻译成{target_name}。"
                        "只输出译文本身，不要任何解释、音标、拼音或额外引号。"
                    ),
                },
                {"role": "user", "content": text},
            ],
        }
        try:
            req = urllib.request.Request(
                f"{base}/chat/completions",
                data=json.dumps(payload).encode("utf-8"),
                headers={"Authorization": f"Bearer {api_key}", "Content-Type": "application/json"},
                method="POST",
            )
            with urllib.request.urlopen(req, timeout=12) as r:
                d = json.loads(r.read().decode("utf-8"))
                out = clean_speech_text(d["choices"][0]["message"].get("content") or "")
                if out:
                    return src_lang, dst_lang, out
        except Exception as e:
            add_voice_log("TR_LLM_ERR", str(e))

    # Free fallback 1: Youdao Web Translate (fast in CN for zh<->en/ja)
    if (src_lang, dst_lang) in (("zh", "en"), ("en", "zh"), ("zh", "ja"), ("ja", "zh")):
        yd_map = {
            ("zh", "en"): "ZH_CN2EN",
            ("en", "zh"): "EN2ZH_CN",
            ("zh", "ja"): "ZH_CN2JA",
            ("ja", "zh"): "JA2ZH_CN",
        }
        try:
            q = urllib.parse.quote(text)
            tp = yd_map[(src_lang, dst_lang)]
            url = f"http://fanyi.youdao.com/translate?&doctype=json&type={tp}&i={q}"
            req = urllib.request.Request(url, headers={"User-Agent": "Mozilla/5.0"})
            with urllib.request.urlopen(req, timeout=8) as r:
                d = json.loads(r.read().decode("utf-8"))
            segs = []
            for row in d.get("translateResult") or []:
                for item in row:
                    if item.get("tgt"):
                        segs.append(item["tgt"])
            out = "".join(segs).strip()
            if out and out != text:
                return src_lang, dst_lang, out
        except Exception as e:
            add_voice_log("TR_YD_ERR", str(e))

    # Free fallback 2: MyMemory API
    try:
        q = urllib.parse.quote(text)
        lp = urllib.parse.quote(f"{src_lang}|{dst_lang}")
        url = f"https://api.mymemory.translated.net/get?q={q}&langpair={lp}"
        req = urllib.request.Request(url, headers={"User-Agent": "Mozilla/5.0"})
        with urllib.request.urlopen(req, timeout=8) as r:
            d = json.loads(r.read().decode("utf-8"))
        out = ((d.get("responseData") or {}).get("translatedText") or "").strip()
        if out:
            return src_lang, dst_lang, html.unescape(out)
    except Exception as e:
        add_voice_log("TR_MM_ERR", str(e))

    raise RuntimeError("翻译请求失败（无可用大模型密钥且免费翻译服务超时）")


def synthesize_tts_mp3_file(text: str, lang: str, out_mp3_path: str, cfg: dict, rate: str = "normal"):
    """Render short speech as 24kHz mono MP3 for robot sound_fx_play_mp3_url()."""
    text = clean_speech_text(text)
    if not text:
        raise RuntimeError("空文本无法合成语音")

    voice_map = {"zh": "Tingting", "en": "Samantha", "ja": "Kyoko"}
    voice = voice_map.get(lang, "Samantha")
    if (cfg.get("tts_provider") or "macos") == "macos":
        cmd = ["say", "-v", voice]
        r_mode = (rate or "normal").strip().lower()
        if r_mode == "bedtime":
            cmd.extend(["-r", "122" if lang == "en" else "138"])
        elif r_mode == "slow":
            cmd.extend(["-r", "130" if lang == "en" else "152"])
        elif lang == "en":
            cmd.extend(["-r", "168"])
        with tempfile.NamedTemporaryFile(suffix=".aiff", delete=False) as tf:
            aiff_path = tf.name
        try:
            with SAY_TTS_LOCK:
                subprocess.run([*cmd, "-o", aiff_path, text], check=True, timeout=15)
            subprocess.run(
                ["ffmpeg", "-y", "-i", aiff_path, "-ar", "24000", "-ac", "1", "-b:a", "48k", out_mp3_path],
                capture_output=True,
                check=True,
                timeout=15,
            )
            return
        except Exception as e:
            add_voice_log("TR_SAY_WARN", f"{voice} 失败转在线语音: {e}")
        finally:
            if os.path.exists(aiff_path):
                os.unlink(aiff_path)

    q = urllib.parse.quote(text[:180])
    if lang == "zh":
        url = f"http://dict.youdao.com/dictvoice?audio={q}&le=zh"
    elif lang == "ja":
        url = f"http://dict.youdao.com/dictvoice?audio={q}&le=jap"
    else:
        url = f"http://dict.youdao.com/dictvoice?audio={q}&type=2"
    with urllib.request.urlopen(urllib.request.Request(url), timeout=8) as r:
        mp3 = r.read()
    with open(out_mp3_path, "wb") as wf:
        wf.write(mp3)


class XiaozhiSession:
    def __init__(self, ws, codec: OpusCodec):
        self.ws = ws
        self.codec = codec
        self.session_id = uuid.uuid4().hex[:8]
        self.listening = False
        self.aborted = False
        self.audio_chunks = []
        self.speech_started = False
        self.speech_frames = 0
        self.silence_frames = 0
        self.history = []
        self.turn_task = None
        self.turn_seq = 0
        self._send_lock = asyncio.Lock()

    async def send_json(self, obj):
        async with self._send_lock:
            await self.ws.send(json.dumps(obj, ensure_ascii=False))

    async def send_bytes(self, pkt: bytes):
        async with self._send_lock:
            await self.ws.send(pkt)

    async def _cancel_turn(self):
        self.aborted = True
        t = self.turn_task
        if t and not t.done():
            t.cancel()
            try:
                await t
            except asyncio.CancelledError:
                pass
            except Exception:
                pass
        self.turn_task = None

    async def speak_text(self, text: str, seq: int):
        cfg = load_voice_config()
        await self.send_json({"session_id": self.session_id, "type": "tts", "state": "start"})
        await self.send_json({
            "session_id": self.session_id,
            "type": "tts",
            "state": "sentence_start",
            "text": text,
        })
        try:
            pcm = await asyncio.to_thread(synthesize_tts_pcm24k, text, cfg)
            frame_bytes = 2880  # 1440 samples @ 24kHz (60ms)
            for off in range(0, len(pcm), frame_bytes):
                if self.aborted or seq != self.turn_seq:
                    break
                pkt = await asyncio.to_thread(self.codec.encode_24k_60ms, pcm[off : off + frame_bytes])
                if pkt and not self.aborted and seq == self.turn_seq:
                    await self.send_bytes(pkt)
                await asyncio.sleep(0.056)
        except asyncio.CancelledError:
            raise
        except Exception as e:
            add_voice_log("TTS_ERR", str(e))
        finally:
            try:
                await self.send_json({"session_id": self.session_id, "type": "tts", "state": "stop"})
            except Exception:
                pass

    async def finish_utterance(self, chunks, seq: int):
        try:
            if not chunks or self.aborted or seq != self.turn_seq:
                return

            pcm_16k = b"".join(chunks)
            dur = len(pcm_16k) / 32000.0
            if dur < 0.25:
                add_voice_log("VAD", f"忽略过短录音 ({dur:.2f}s)")
                return

            cfg = load_voice_config()
            wav_bytes = pcm16_to_wav_bytes(pcm_16k, 16000)
            try:
                user_text = await asyncio.to_thread(call_asr, wav_bytes, cfg)
            except Exception as e:
                add_voice_log("ASR_ERR", str(e))
                await self.speak_text("语音识别请求失败，请检查 ASR 接口配置或网络连接。", seq)
                return

            if self.aborted or seq != self.turn_seq:
                return

            if user_text == "__NO_ASR_KEY__":
                await self.speak_text("本机已连通 DeepSeek 语音网关，请先在后台填写 ASR 语音识别密钥，再和我说话。", seq)
                return

            if not user_text:
                add_voice_log("ASR", "未识别出清晰语音")
                await self.speak_text("抱歉，没听清楚你说什么，可以再说一遍吗？", seq)
                return

            add_voice_log("USER", user_text)
            await self.send_json({"session_id": self.session_id, "type": "stt", "text": user_text})

            try:
                reply = await asyncio.to_thread(call_llm_with_tools, user_text, self.history, cfg)
            except Exception as e:
                add_voice_log("LLM_ERR", str(e))
                reply = "大模型接口调用出错，请检查 API Key 或网络配置。"

            if self.aborted or seq != self.turn_seq:
                return

            add_voice_log("AI", reply)
            self.history.append({"role": "user", "content": user_text})
            self.history.append({"role": "assistant", "content": reply})
            if not self.aborted and seq == self.turn_seq:
                await self.speak_text(reply, seq)
        except asyncio.CancelledError:
            add_voice_log("BARGE", f"用户打断了本轮回复 (seq={seq})")
            raise

    def _spawn_finish_utterance(self):
        self.listening = False
        chunks = self.audio_chunks
        self.audio_chunks = []
        if not chunks:
            return
        self.turn_seq += 1
        seq = self.turn_seq
        self.turn_task = asyncio.create_task(self.finish_utterance(chunks, seq))

    async def handle_ws(self):
        add_voice_log("CONN", f"设备接入 WebSocket session={self.session_id}")
        try:
            async for msg in self.ws:
                if isinstance(msg, bytes):
                    if not self.listening or self.aborted:
                        continue
                    pcm = self.codec.decode_16k(msg)
                    if not pcm:
                        continue
                    self.audio_chunks.append(pcm)
                    rms = pcm16_rms(pcm)
                    if rms > 350.0:
                        self.speech_started = True
                        self.speech_frames += 1
                        self.silence_frames = 0
                    elif self.speech_started:
                        self.silence_frames += 1
                        # ~1.0s silence (16 * 60ms) after >= 5 speech frames auto-submits
                        if self.silence_frames >= 16 and self.speech_frames >= 5:
                            self._spawn_finish_utterance()
                    elif len(self.audio_chunks) > 160:
                        self.listening = False
                        self.audio_chunks = []
                        self.turn_seq += 1
                        self.turn_task = asyncio.create_task(
                            self.speak_text("我没有听到声音，先休息啦。", self.turn_seq)
                        )
                else:
                    data = json.loads(msg)
                    mtype = data.get("type")
                    if mtype == "hello":
                        await self.send_json({
                            "type": "hello",
                            "transport": "websocket",
                            "session_id": self.session_id,
                            "audio_params": {
                                "format": "opus",
                                "sample_rate": 24000,
                                "channels": 1,
                                "frame_duration": 60,
                            },
                        })
                    elif mtype == "listen":
                        state = data.get("state")
                        if state == "start":
                            await self._cancel_turn()
                            self.turn_seq += 1
                            self.aborted = False
                            self.listening = True
                            self.audio_chunks = []
                            self.speech_started = False
                            self.speech_frames = 0
                            self.silence_frames = 0
                        elif state == "stop":
                            self._spawn_finish_utterance()
                    elif mtype == "abort":
                        add_voice_log("ABORT", f"收到设备打断/中止信号 session={self.session_id}")
                        self.listening = False
                        self.audio_chunks = []
                        self.turn_seq += 1
                        await self._cancel_turn()
        except websockets.exceptions.ConnectionClosed:
            pass
        finally:
            await self._cancel_turn()
            add_voice_log("CONN", f"会话断开 session={self.session_id}")


async def run_ws_server(host="0.0.0.0", port=8765):
    codec = OpusCodec()
    add_voice_log("SYS", f"本地 Xiaozhi AI 语音服务已启动: ws://{host}:{port}/ws")

    async def handler(ws):
        sess = XiaozhiSession(ws, codec)
        await sess.handle_ws()

    async with websockets.serve(handler, host, port, ping_interval=20, ping_timeout=20):
        await asyncio.Future()


def start_ws_in_thread(host="0.0.0.0", port=8765):
    def runner():
        asyncio.run(run_ws_server(host, port))

    th = threading.Thread(target=runner, daemon=True)
    th.start()
    return th


def self_test():
    print("=== voice_server.py self-test ===")
    codec = OpusCodec()
    # 16kHz encode/decode check
    silence16 = b"\x00" * 1920
    pkt16 = codec.encode_16k_60ms(silence16)
    dec16 = codec.decode_16k(pkt16)
    print(f"OPUS_16K_ROUNDTRIP: pkt={len(pkt16)}B decoded={len(dec16)}B")
    assert len(pkt16) > 0 and len(dec16) == 1920

    # 24kHz TTS + Opus check
    cfg = load_voice_config()
    pcm24 = synthesize_tts_pcm24k("你好，我是接入了 DeepSeek 的小智语音助手。", cfg)
    pkt24 = codec.encode_24k_60ms(pcm24[:2880])
    print(f"TTS_MACOS_OPUS24K: pcm={len(pcm24)}B first_frame={len(pkt24)}B")
    assert len(pcm24) > 2880 and len(pkt24) > 0

    # Free web_search check
    sr = web_search("今天北京天气")
    print(f"WEB_SEARCH: len={len(sr)} sample={sr[:120]!r}")
    assert len(sr) > 20

    codec.close()
    print("VOICE_SERVER_SELF_TEST: PASS")


if __name__ == "__main__":
    if "--self-test" in sys.argv:
        self_test()
    else:
        asyncio.run(run_ws_server("0.0.0.0", 8765))
