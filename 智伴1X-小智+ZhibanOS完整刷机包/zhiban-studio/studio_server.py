#!/usr/bin/env python3
"""
ZhibanOS Studio - Unified PC Content & AI Control Panel (:3001) + Local Voice Server (:8765)
Usage:
  python3 studio_server.py --robot 192.168.1.50 --port 3001 --ws-port 8765
"""

import argparse
import base64
import http.server
import json
import os
import re
import socketserver
import tempfile
import threading
import time
import urllib.parse
import urllib.request

import robot_sync
import voice_server
import k12_store

BASE_DIR = os.path.dirname(os.path.abspath(__file__))
STATIC_DIR = os.path.join(BASE_DIR, "static")

BRIDGE = robot_sync.RobotBridge("192.168.1.50")
WS_PORT = 8765
HTTP_PORT = 3001
TR_SEQ = 0
TR_LOCK = threading.Lock()

# 机器人端电子书朗读用的合成缓存（句子级，够用且省掉重复合成）
TTS_CACHE = {}
TTS_CACHE_LOCK = threading.Lock()


def next_tr_mp3_path():
    global TR_SEQ
    with TR_LOCK:
        TR_SEQ += 1
        seq = TR_SEQ
    fname = f"zhiban_tr_tts_{seq}.mp3"
    old_seq = seq - 15
    if old_seq > 0:
        old_p = f"/tmp/zhiban_tr_tts_{old_seq}.mp3"
        if os.path.exists(old_p):
            try:
                os.unlink(old_p)
            except Exception:
                pass
    return fname, f"/tmp/{fname}"


def _clean_song_query(raw_q: str) -> str:
    q = os.path.splitext((raw_q or "").strip())[0]
    q = re.sub(r"[_\-]+", " ", q)
    q = re.sub(r"\[[^\]]*\]", " ", q)
    q = re.sub(r"\s+", " ", q).strip()
    return q


def search_online_lyrics(raw_q: str):
    """Search NetEase Cloud Music first, then LRCLIB fallback. Returns (lrc_text, source) or (None, None)."""
    q = _clean_song_query(raw_q)
    if not q or "内置" in q or "use_limit" in q:
        return None, None

    # 1. NetEase Cloud Music (best Simplified Chinese match)
    try:
        q_enc = urllib.parse.quote(q)
        req = urllib.request.Request(
            f"https://music.163.com/api/search/get/web?s={q_enc}&type=1&limit=6",
            headers={"User-Agent": "Mozilla/5.0", "Referer": "https://music.163.com/"},
        )
        with urllib.request.urlopen(req, timeout=5) as r:
            d = json.loads(r.read().decode("utf-8"))
        songs = (d.get("result") or {}).get("songs") or []
        for s in songs[:5]:
            sid = s.get("id")
            if not sid:
                continue
            req2 = urllib.request.Request(
                f"https://music.163.com/api/song/lyric?id={sid}&lv=1&tv=-1",
                headers={"User-Agent": "Mozilla/5.0", "Referer": "https://music.163.com/"},
            )
            with urllib.request.urlopen(req2, timeout=5) as r2:
                d2 = json.loads(r2.read().decode("utf-8"))
            lrc = ((d2.get("lrc") or {}).get("lyric") or "").strip()
            if lrc and "[0" in lrc:
                return lrc + "\n", f"netease:{s.get('name', '')}"
    except Exception as e:
        voice_server.add_voice_log("LRC_163_ERR", str(e))

    # 2. LRCLIB fallback (great for English & wide Chinese/global catalog)
    try:
        q_enc = urllib.parse.quote(q)
        req3 = urllib.request.Request(
            f"https://lrclib.net/api/search?q={q_enc}",
            headers={"User-Agent": "ZhibanOS/3.3"},
        )
        with urllib.request.urlopen(req3, timeout=6) as r3:
            arr = json.loads(r3.read().decode("utf-8"))
        if isinstance(arr, list):
            for item in arr:
                lrc = (item.get("syncedLyrics") or "").strip()
                if lrc and "[0" in lrc:
                    return lrc + "\n", f"lrclib:{item.get('trackName', '')}"
    except Exception as e:
        voice_server.add_voice_log("LRC_LRCLIB_ERR", str(e))

    return None, None


class ThreadingHTTPServer(socketserver.ThreadingMixIn, http.server.HTTPServer):
    daemon_threads = True


def safe_filename(name: str, default_ext: str = "") -> str:
    base = os.path.basename((name or "file").strip())
    # Keep CJK + ASCII safe chars, strip quotes/slashes
    cleaned = "".join(ch for ch in base if ch not in '\\/:*?"<>|\r\n')
    if not cleaned:
        cleaned = "upload" + default_ext
    return cleaned


class StudioHandler(http.server.BaseHTTPRequestHandler):
    def log_message(self, format, *args):
        pass

    def _send_json(self, obj, status=200):
        raw = json.dumps(obj, ensure_ascii=False).encode("utf-8")
        self.send_response(status)
        self.send_header("Content-Type", "application/json; charset=utf-8")
        self.send_header("Content-Length", str(len(raw)))
        self.send_header("Access-Control-Allow-Origin", "*")
        self.end_headers()
        self.wfile.write(raw)

    def _read_json(self):
        cl = int(self.headers.get("Content-Length", "0"))
        if cl <= 0:
            return {}
        raw = self.rfile.read(cl)
        return json.loads(raw.decode("utf-8"))

    def do_OPTIONS(self):
        self.send_response(204)
        self.send_header("Access-Control-Allow-Origin", "*")
        self.send_header("Access-Control-Allow-Methods", "GET,POST,PUT,DELETE,OPTIONS")
        self.send_header("Access-Control-Allow-Headers", "Content-Type")
        self.end_headers()

    def do_GET(self):
        parsed = urllib.parse.urlparse(self.path)
        path = parsed.path
        qs = urllib.parse.parse_qs(parsed.query)

        if path == "/" or path == "/index.html":
            idx = os.path.join(STATIC_DIR, "index.html")
            with open(idx, "rb") as f:
                data = f.read()
            self.send_response(200)
            self.send_header("Content-Type", "text/html; charset=utf-8")
            self.send_header("Content-Length", str(len(data)))
            self.end_headers()
            self.wfile.write(data)
            return

        if path == "/api/lyrics":
            q = (qs.get("q", [""])[0] or "").strip()
            lrc_text, src = search_online_lyrics(q)
            if not lrc_text:
                self._send_json({"ok": False, "error": "未找到同步歌词"}, status=404)
                return
            data = lrc_text.encode("utf-8")
            self.send_response(200)
            self.send_header("Content-Type", "text/plain; charset=utf-8")
            self.send_header("Content-Length", str(len(data)))
            self.send_header("X-Lyrics-Source", urllib.parse.quote(src or ""))
            self.end_headers()
            self.wfile.write(data)
            return

        if path == "/api/tts":
            text = (qs.get("text", [""])[0] or "").strip()
            lang = (qs.get("lang", ["zh"])[0] or "zh").strip()
            rate = (qs.get("rate", ["normal"])[0] or "normal").strip()
            if not text:
                self._send_json({"ok": False, "error": "text 不能为空"}, status=400)
                return
            text = text[:200]
            key = f"{lang}|{rate}|{text}"
            with TTS_CACHE_LOCK:
                data = TTS_CACHE.get(key)
            if data is None:
                cfg = voice_server.load_voice_config()
                fd, out_path = tempfile.mkstemp(prefix="zhiban_ebook_", suffix=".mp3")
                os.close(fd)
                try:
                    voice_server.synthesize_tts_mp3_file(text, lang, out_path, cfg, rate=rate)
                    with open(out_path, "rb") as af:
                        data = af.read()
                except Exception as e:
                    self._send_json({"ok": False, "error": "合成失败: " + str(e)}, status=500)
                    return
                finally:
                    if os.path.exists(out_path):
                        os.unlink(out_path)
                if not data:
                    self._send_json({"ok": False, "error": "合成结果为空"}, status=500)
                    return
                with TTS_CACHE_LOCK:
                    if len(TTS_CACHE) > 300:
                        TTS_CACHE.clear()
                    TTS_CACHE[key] = data
            self.send_response(200)
            self.send_header("Content-Type", "audio/mpeg")
            self.send_header("Content-Length", str(len(data)))
            self.send_header("Cache-Control", "max-age=86400")
            self.end_headers()
            self.wfile.write(data)
            return

        if path.startswith("/api/tr_tts/"):
            fname = os.path.basename(path)
            if not re.match(r"^zhiban_tr_tts_\d+\.mp3$", fname):
                self._send_json({"error": "Invalid audio id"}, status=400)
                return
            fpath = os.path.join("/tmp", fname)
            if not os.path.isfile(fpath):
                self._send_json({"error": "Audio expired"}, status=404)
                return
            with open(fpath, "rb") as af:
                adata = af.read()
            self.send_response(200)
            self.send_header("Content-Type", "audio/mpeg")
            self.send_header("Content-Length", str(len(adata)))
            self.end_headers()
            self.wfile.write(adata)
            return

        try:
            if path == "/api/overview":
                ov = BRIDGE.get_overview()
                ov["ws_port"] = WS_PORT
                ov["local_ws_url"] = f"ws://{ov['mac_ip']}:{WS_PORT}/ws"
                self._send_json(ov)
                return

            if path == "/api/files":
                d = qs.get("dir", ["/mnt/udisk"])[0]
                self._send_json({"dir": d, "items": BRIDGE.list_dir(d)})
                return

            if path == "/api/logs":
                txt = BRIDGE.telnet_run("tail -n 60 /var/upgrade/xiaozhi.log 2>/dev/null", timeout=8)
                with voice_server.VOICE_LOGS_LOCK:
                    vlogs = list(voice_server.VOICE_LOGS)
                self._send_json({"xiaozhi_log": txt, "voice_logs": vlogs})
                return

            if path == "/api/flashcards":
                en_raw = BRIDGE.read_remote_text("/mnt/udisk/flashcards_en.txt")
                pm_raw = BRIDGE.read_remote_text("/mnt/udisk/flashcards_poem.txt")
                en_list = []
                for ln in en_raw.splitlines():
                    if not ln.strip() or ln.startswith("#"):
                        continue
                    p = ln.split("|")
                    if len(p) >= 2:
                        en_list.append({
                            "word": p[0],
                            "phonetic": p[1] if len(p) > 2 else "",
                            "meaning": p[2] if len(p) > 2 else p[1],
                            "example": p[3] if len(p) > 3 else "",
                        })
                poem_list = []
                for ln in pm_raw.splitlines():
                    if not ln.strip() or ln.startswith("#"):
                        continue
                    p = ln.split("|")
                    if len(p) >= 3:
                        poem_list.append({
                            "title": p[0],
                            "author": p[1],
                            "lines": p[2],
                            "meaning": p[3] if len(p) > 3 else "",
                        })
                self._send_json({"english": en_list, "poems": poem_list})
                return

            if path == "/api/k12/english":
                if qs.get("defaults", ["0"])[0] == "1":
                    self._send_json({"items": k12_store.default_k12_english(), "source": "default"})
                    return
                raw = BRIDGE.read_remote_text("/mnt/udisk/k12_english.txt")
                items = k12_store.parse_k12_english(raw)
                src = "robot" if items else "default"
                if not items:
                    items = k12_store.default_k12_english()
                self._send_json({"items": items, "source": src})
                return

            if path == "/api/k12/classical":
                if qs.get("defaults", ["0"])[0] == "1":
                    self._send_json({"items": k12_store.default_k12_classical(), "source": "default"})
                    return
                raw = BRIDGE.read_remote_text("/mnt/udisk/k12_classical_full.txt")
                items = k12_store.parse_k12_classical(raw)
                src = "robot" if items else "default"
                if not items:
                    items = k12_store.default_k12_classical()
                self._send_json({"items": items, "source": src})
                return

            if path == "/api/storybooks":
                if qs.get("defaults", ["0"])[0] == "1":
                    self._send_json({"books": k12_store.default_storybooks(), "source": "default"})
                    return
                raw = BRIDGE.read_remote_text("/mnt/udisk/storybooks.txt")
                books = k12_store.parse_storybooks(raw)
                src = "robot" if books else "default"
                if not books:
                    books = k12_store.default_storybooks()
                self._send_json({"books": books, "source": src})
                return

            if path == "/api/fm":
                raw = BRIDGE.read_remote_text("/mnt/udisk/fm_stations.txt")
                stations = []
                for ln in raw.splitlines():
                    if not ln.strip() or ln.startswith("#") or "|" not in ln:
                        continue
                    name, url = ln.split("|", 1)
                    stations.append({"name": name, "url": url})
                self._send_json({"stations": stations})
                return

            if path == "/api/todos":
                raw = BRIDGE.read_remote_text("/mnt/udisk/todos.txt")
                todos = []
                for ln in raw.splitlines():
                    if len(ln) >= 3 and ln[1] == "|":
                        todos.append({"done": ln[0] == "1", "text": ln[2:]})
                self._send_json({"todos": todos})
                return

            if path == "/api/smarthome":
                raw = BRIDGE.read_remote_text("/mnt/udisk/smarthome.conf")
                ha_url, ha_token = "", ""
                devs = [
                    {"name": "客厅主灯", "entity": "light.living_room"},
                    {"name": "书房台灯", "entity": "light.study_lamp"},
                    {"name": "客厅空调", "entity": "climate.living_room"},
                    {"name": "智能窗帘", "entity": "cover.curtain"},
                    {"name": "影院模式", "entity": "scene.cinema"},
                    {"name": "睡眠模式", "entity": "scene.sleep"},
                ]
                for ln in raw.splitlines():
                    if ln.startswith("HA_URL="):
                        ha_url = ln[7:]
                    elif ln.startswith("HA_TOKEN="):
                        ha_token = ln[9:]
                    elif ln.startswith("DEV") and len(ln) > 5 and ln[4] == "=":
                        try:
                            idx = int(ln[3])
                            if 0 <= idx < 6 and "|" in ln[5:]:
                                nm, ent = ln[5:].split("|", 1)
                                devs[idx] = {"name": nm, "entity": ent}
                        except Exception:
                            pass
                self._send_json({"ha_url": ha_url, "ha_token": ha_token, "devices": devs})
                return

            if path == "/api/voice_config":
                self._send_json(voice_server.load_voice_config())
                return

            self._send_json({"error": "Not found"}, status=404)
        except Exception as e:
            self._send_json({"error": str(e)}, status=500)

    def do_POST(self):
        parsed = urllib.parse.urlparse(self.path)
        path = parsed.path
        qs = urllib.parse.parse_qs(parsed.query)
        try:
            if path == "/api/translate_audio":
                cl = int(self.headers.get("Content-Length", "0"))
                if cl <= 0 or cl > 2 * 1024 * 1024:
                    self._send_json({"ok": False, "error": "录音长度无效"})
                    return
                pcm_16k = self.rfile.read(cl)
                if len(pcm_16k) < 4000:
                    self._send_json({"ok": False, "error": "说话时间太短，请再试一次"})
                    return
                direction = (qs.get("dir", ["auto"])[0] or "auto").strip()
                cfg = voice_server.load_voice_config()
                wav = voice_server.pcm16_to_wav_bytes(pcm_16k, 16000)
                try:
                    orig = voice_server.call_asr(wav, cfg)
                except Exception as e:
                    self._send_json({"ok": False, "error": f"语音识别失败: {e}"})
                    return
                if orig == "__NO_ASR_KEY__":
                    self._send_json({"ok": False, "error": "请先在电脑后台(3001)第5页填写 ASR 识别密钥"})
                    return
                if not orig:
                    self._send_json({"ok": False, "error": "未听清语音内容，请再试一次"})
                    return
                src, dst, translated = voice_server.translate_text_sync(orig, direction, cfg)
                fname, fpath = next_tr_mp3_path()
                voice_server.synthesize_tts_mp3_file(translated, dst, fpath, cfg)
                tts_url = f"http://{BRIDGE.get_lan_ip()}:{HTTP_PORT}/api/tr_tts/{fname}"
                voice_server.add_voice_log("TRANS", f"{src}->{dst}: {orig} => {translated}")
                self._send_json({
                    "ok": True,
                    "src_lang": src,
                    "dst_lang": dst,
                    "original": orig,
                    "translated": translated,
                    "tts_url": tts_url,
                })
                return

            body = self._read_json()

            if path == "/api/assistant/tune":
                payload = {}
                if "listening_mode" in body and body["listening_mode"] in ("realtime", "autostop"):
                    payload["listening_mode"] = body["listening_mode"]
                    if body["listening_mode"] == "realtime":
                        payload["aec_mode"] = "local"
                if "aec_mode" in body and body["aec_mode"] in ("local", "cloud", "off"):
                    payload["aec_mode"] = body["aec_mode"]
                if "wakeup_cooldown" in body:
                    cd = max(1000, min(15000, int(body["wakeup_cooldown"])))
                    payload["wakeup_cooldown"] = cd
                res = BRIDGE.xwebd_request("PUT", "/api/assistant/config", payload)
                self._send_json({"ok": "error" not in res, "applied": payload, "xwebd": res})
                return

            if path == "/api/translate_text":
                text = (body.get("text") or "").strip()
                direction = (body.get("dir") or "auto").strip()
                if not text:
                    self._send_json({"ok": False, "error": "输入不能为空"})
                    return
                cfg = voice_server.load_voice_config()
                src, dst, translated = voice_server.translate_text_sync(text, direction, cfg)
                fname, fpath = next_tr_mp3_path()
                voice_server.synthesize_tts_mp3_file(translated, dst, fpath, cfg)
                tts_url = f"http://{BRIDGE.get_lan_ip()}:{HTTP_PORT}/api/tr_tts/{fname}"
                self._send_json({
                    "ok": True,
                    "src_lang": src,
                    "dst_lang": dst,
                    "original": text,
                    "translated": translated,
                    "tts_url": tts_url,
                })
                return

            if path == "/api/device/control":
                if "volume" in body:
                    BRIDGE.xwebd_request("PUT", "/api/assistant/config", {"volume": int(body["volume"])})
                if "brightness" in body:
                    b = max(50, min(900, int(body["brightness"])))
                    BRIDGE.telnet_run(f"echo 0 > /sys/class/backlight/owl_backlight/bl_power; echo {b} > /sys/class/backlight/owl_backlight/brightness")
                if body.get("action") == "wakeup":
                    BRIDGE.xwebd_request("POST", "/api/assistant/wakeup")
                elif body.get("action") == "abort":
                    BRIDGE.xwebd_request("POST", "/api/assistant/abort")
                elif body.get("action") == "reboot":
                    BRIDGE.xwebd_request("POST", "/api/reboot", {})
                elif body.get("action") in ("shutdown", "poweroff"):
                    BRIDGE.xwebd_request("POST", "/api/poweroff", {})
                elif body.get("action") == "sleep":
                    BRIDGE.telnet_run("echo 0 > /sys/class/backlight/owl_backlight/brightness; echo 4 > /sys/class/backlight/owl_backlight/bl_power")
                elif body.get("action") == "wake":
                    BRIDGE.telnet_run("echo 0 > /sys/class/backlight/owl_backlight/bl_power; echo 500 > /sys/class/backlight/owl_backlight/brightness")
                self._send_json({"ok": True})
                return

            if path == "/api/notify":
                res = BRIDGE.send_notify(body.get("title", "电脑通知"), body.get("body", ""))
                self._send_json({"ok": True, "resp": res})
                return

            if path == "/api/upload":
                kind = body.get("kind", "ebook")
                raw = base64.b64decode(body.get("b64", ""))
                fname = safe_filename(body.get("filename", "upload"))

                extra = {}
                if kind == "ebook":
                    if not fname.lower().endswith(".txt"):
                        fname += ".txt"
                    txt = robot_sync.normalize_txt_to_utf8(raw)
                    dst = f"/mnt/udisk/books/{fname}"
                    BRIDGE.write_remote_text(dst, txt)
                elif kind == "photo":
                    stem = os.path.splitext(fname)[0]
                    dst = f"/mnt/udisk/photos/{stem}.jpg"
                    jpg = robot_sync.optimize_photo_for_robot(raw)
                    BRIDGE.upload_bytes(jpg, dst)
                elif kind == "storyimg":
                    stem = os.path.splitext(fname)[0]
                    dst = f"/mnt/udisk/storybooks/img/{stem}.jpg"
                    jpg = k12_store.optimize_story_image(raw)
                    BRIDGE.upload_bytes(jpg, dst)
                    extra["filename"] = f"{stem}.jpg"
                elif kind == "music":
                    dst = f"/mnt/udisk/music/{fname}"
                    if fname.lower().endswith(".lrc"):
                        BRIDGE.write_remote_text(dst, robot_sync.normalize_txt_to_utf8(raw))
                    else:
                        BRIDGE.upload_bytes(raw, dst)
                        if fname.lower().endswith(".mp3"):
                            stem = os.path.splitext(fname)[0]
                            lrc_text, src = search_online_lyrics(stem)
                            if lrc_text:
                                lrc_dst = f"/mnt/udisk/music/{stem}.lrc"
                                BRIDGE.write_remote_text(lrc_dst, lrc_text)
                                extra["lrc_auto"] = True
                                extra["lrc_path"] = lrc_dst
                                extra["lrc_source"] = src
                elif kind == "video":
                    stem = os.path.splitext(fname)[0]
                    dst = f"/mnt/udisk/videos/{stem}.mpg"
                    with tempfile.TemporaryDirectory() as tmpdir:
                        in_p = os.path.join(tmpdir, "in" + (os.path.splitext(fname)[1] or ".mp4"))
                        out_p = os.path.join(tmpdir, stem + ".mpg")
                        with open(in_p, "wb") as wf:
                            wf.write(raw)
                        robot_sync.transcode_video_to_mpg(in_p, out_p)
                        BRIDGE.upload_file(out_p, dst, timeout=120)
                else:
                    raise ValueError(f"Unknown upload kind: {kind}")

                self._send_json({"ok": True, "path": dst, **extra})
                return

            if path == "/api/video/convert_remote":
                rpath = (body.get("path") or "").strip()
                res = robot_sync.convert_remote_video(BRIDGE, rpath)
                self._send_json(res)
                return

            if path == "/api/video/convert_tf_all":
                raw_list = BRIDGE.telnet_run(
                    "for d in /mnt/card/Movies /mnt/card/videos /mnt/card/DCIM /mnt/card; do "
                    "[ -d \"$d\" ] && find \"$d\" -maxdepth 1 -type f 2>/dev/null; done",
                    timeout=10,
                )
                targets = []
                for ln in raw_list.splitlines():
                    p = ln.strip()
                    bn = os.path.basename(p)
                    low = p.lower()
                    if not bn.startswith(".") and low.endswith((".mp4", ".mov", ".mkv", ".avi")) and p not in targets:
                        targets.append(p)
                converted = []
                for p in targets:
                    try:
                        r = robot_sync.convert_remote_video(BRIDGE, p)
                        converted.append({"src": p, **r})
                    except Exception as ex:
                        converted.append({"src": p, "ok": False, "error": str(ex)})
                self._send_json({"ok": True, "count": len(converted), "converted": converted})
                return

            if path == "/api/files/delete":
                BRIDGE.delete_remote_file(body.get("path", ""))
                self._send_json({"ok": True})
                return

            if path == "/api/flashcards":
                en = body.get("english", [])
                poems = body.get("poems", [])
                en_lines = [
                    f"{x.get('word','').replace('|','')}|{x.get('phonetic','').replace('|','')}|{x.get('meaning','').replace('|','')}|{x.get('example','').replace('|','')}"
                    for x in en if x.get("word") and x.get("meaning")
                ]
                poem_lines = [
                    f"{x.get('title','').replace('|','')}|{x.get('author','').replace('|','')}|{x.get('lines','').replace('|','')}|{x.get('meaning','').replace('|','')}"
                    for x in poems if x.get("title") and x.get("lines")
                ]
                BRIDGE.write_remote_text("/mnt/udisk/flashcards_en.txt", "\n".join(en_lines) + ("\n" if en_lines else ""))
                BRIDGE.write_remote_text("/mnt/udisk/flashcards_poem.txt", "\n".join(poem_lines) + ("\n" if poem_lines else ""))
                self._send_json({"ok": True, "en_count": len(en_lines), "poem_count": len(poem_lines)})
                return

            if path == "/api/k12/english":
                items = body.get("items", [])
                txt = k12_store.dump_k12_english(items)
                via = k12_store.push_config_hot(BRIDGE, "k12_en", "/mnt/udisk/k12_english.txt", txt)
                self._send_json({"ok": True, "count": len(items), "via": via})
                return

            if path == "/api/k12/classical":
                items = body.get("items", [])
                txt = k12_store.dump_k12_classical(items)
                via = k12_store.push_config_hot(BRIDGE, "k12_cl", "/mnt/udisk/k12_classical_full.txt", txt)
                self._send_json({"ok": True, "count": len(items), "via": via})
                return

            if path == "/api/storybooks":
                books = body.get("books", [])
                txt = k12_store.dump_storybooks(books)
                via = k12_store.push_config_hot(BRIDGE, "storybooks", "/mnt/udisk/storybooks.txt", txt)
                self._send_json({"ok": True, "count": len(books), "via": via})
                return

            if path == "/api/fm":
                stations = body.get("stations", [])
                lines = [
                    f"{s.get('name','').replace('|','')}|{s.get('url','').replace('|','')}"
                    for s in stations if s.get("name") and s.get("url")
                ]
                BRIDGE.write_remote_text("/mnt/udisk/fm_stations.txt", "\n".join(lines) + ("\n" if lines else ""))
                self._send_json({"ok": True, "count": len(lines)})
                return

            if path == "/api/todos":
                todos = body.get("todos", [])
                lines = [f"{1 if t.get('done') else 0}|{t.get('text','').replace('|',' ')}" for t in todos if t.get("text")]
                BRIDGE.write_remote_text("/mnt/udisk/todos.txt", "\n".join(lines) + ("\n" if lines else ""))
                self._send_json({"ok": True, "count": len(lines)})
                return

            if path == "/api/smarthome":
                ha_url = (body.get("ha_url") or "").strip()
                ha_token = (body.get("ha_token") or "").strip()
                devs = body.get("devices", [])
                lines = [f"HA_URL={ha_url}", f"HA_TOKEN={ha_token}"]
                for i, d in enumerate(devs[:6]):
                    lines.append(f"DEV{i}={d.get('name','')}|{d.get('entity','')}")
                BRIDGE.write_remote_text("/mnt/udisk/smarthome.conf", "\n".join(lines) + "\n")
                self._send_json({"ok": True})
                return

            if path == "/api/voice_config":
                cfg = voice_server.save_voice_config(body)
                self._send_json({"ok": True, "config": cfg})
                return

            if path == "/api/voice_switch":
                mode = body.get("mode", "local")
                if mode == "local":
                    ws_url = f"ws://{BRIDGE.get_lan_ip()}:{WS_PORT}/ws"
                    res = BRIDGE.xwebd_request("PUT", "/api/assistant/config", {"ws_url": ws_url, "ws_token": "local-token"})
                else:
                    ws_url = "wss://api.tenclass.net/xiaozhi/v1/"
                    res = BRIDGE.xwebd_request("PUT", "/api/assistant/config", {"ws_url": ws_url, "ws_token": "test-token"})
                self._send_json({"ok": "error" not in res, "ws_url": ws_url, "xwebd": res})
                return

            if path == "/api/voice_test":
                text = (body.get("text") or "今天深圳天气怎么样？").strip()
                res = voice_server.test_chat_sync(text)
                self._send_json({"ok": True, **res})
                return

            self._send_json({"error": "Not found"}, status=404)
        except Exception as e:
            self._send_json({"error": str(e)}, status=500)


def sync_studio_conf_bg():
    try:
        lan_ip = BRIDGE.get_lan_ip()
        BRIDGE.write_remote_text("/mnt/udisk/studio.conf", f"STUDIO_URL=http://{lan_ip}:{HTTP_PORT}\n")
    except Exception:
        pass


def main():
    global BRIDGE, WS_PORT, HTTP_PORT
    ap = argparse.ArgumentParser()
    ap.add_argument("--robot", default="192.168.1.50")
    ap.add_argument("--port", type=int, default=3001)
    ap.add_argument("--ws-port", type=int, default=8765)
    args = ap.parse_args()

    BRIDGE = robot_sync.RobotBridge(args.robot)
    WS_PORT = args.ws_port
    HTTP_PORT = args.port

    threading.Thread(target=sync_studio_conf_bg, daemon=True).start()
    voice_server.start_ws_in_thread("0.0.0.0", WS_PORT)
    server = ThreadingHTTPServer(("0.0.0.0", args.port), StudioHandler)
    print(f"ZhibanOS Studio Web Panel running on http://localhost:{args.port}/ (robot={args.robot}, ws=:{WS_PORT})", flush=True)
    server.serve_forever()


if __name__ == "__main__":
    main()
