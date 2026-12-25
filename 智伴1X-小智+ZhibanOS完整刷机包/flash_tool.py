#!/usr/bin/env python3
"""
智伴机器人 1X (GS705B) 一键刷机与管理工具（小智语音助手 + ZhibanOS 第三方桌面）
支持 Windows / macOS，无第三方 Python 依赖，小白双击启动脚本即可使用。
"""

import argparse
import os
import platform
import re
import shutil
import subprocess
import sys
import tarfile
import tempfile
import time

BASE_DIR = os.path.dirname(os.path.abspath(__file__))
UPGRADE = "/var/upgrade"

BINARIES = {
    "xwebd": os.path.join(BASE_DIR, "xiaozhi-zhiban", "device", "xwebd", "prebuilt", "xwebd"),
    "sair": os.path.join(BASE_DIR, "xiaozhi-zhiban", "device", "assistant", "prebuilt", "sair"),
    "use_limit_exhausted.mp3": os.path.join(
        BASE_DIR, "xiaozhi-zhiban", "device", "assistant", "resources", "use_limit_exhausted.mp3"
    ),
    "zhiban_ui": os.path.join(BASE_DIR, "firmware", "zhiban_ui"),
    "mp_cli": os.path.join(BASE_DIR, "firmware", "mp_cli"),
}
WEBAPP_DIR = os.path.join(BASE_DIR, "firmware", "webapp")
DEFAULTS_DIR = os.path.join(BASE_DIR, "defaults")

_ADB_BIN = None


def log(msg=""):
    print(msg, flush=True)


def _probe_adb(path):
    try:
        r = subprocess.run([path, "version"], capture_output=True, text=True, timeout=8, errors="replace")
        return r.returncode == 0
    except Exception:
        return False


def find_adb():
    global _ADB_BIN
    if _ADB_BIN:
        return _ADB_BIN
    is_win = platform.system().lower().startswith("win")
    exe = "adb.exe" if is_win else "adb"
    candidates = [
        os.path.join(BASE_DIR, "platform-tools", exe),
        os.path.join(BASE_DIR, "xiaozhi-zhiban", "platform-tools", exe),
    ]
    in_path = shutil.which("adb")
    if in_path:
        candidates.append(in_path)
    if not is_win:
        candidates += ["/opt/homebrew/bin/adb", "/usr/local/bin/adb"]
    for c in candidates:
        if c and os.path.isfile(c) and _probe_adb(c):
            _ADB_BIN = c
            return c
    return None


def require_adb():
    adb_bin = find_adb()
    if adb_bin:
        return adb_bin
    log("\n[×] 未检测到可用的 ADB 工具！")
    log("提示：本刷机包已内置 Windows + macOS 全套 platform-tools，正常情况下会自动识别。")
    log("若 platform-tools 目录内文件缺失或被杀毒软件误删，请按以下任一方式恢复：")
    log("  1. 重新解压刷机包，或下载 Android platform-tools 放入本刷机包的 platform-tools 文件夹")
    log("     Windows 下载: https://dl.google.com/android/repository/platform-tools-latest-windows.zip")
    log("     macOS   下载: https://dl.google.com/android/repository/platform-tools-latest-darwin.zip")
    log("  2. 或将 adb 安装到系统环境变量 PATH（macOS 可执行: brew install android-platform-tools）")
    log("  提示：Windows 7 用户请使用 platform-tools 34.0.4 及以下版本。\n")
    return None


def adb(args, serial=None, timeout=45):
    adb_bin = require_adb()
    if not adb_bin:
        return -1, "adb not found"
    cmd = [adb_bin]
    if serial:
        cmd += ["-s", serial]
    cmd += args
    try:
        r = subprocess.run(cmd, capture_output=True, text=True, timeout=timeout, errors="replace")
        return r.returncode, (r.stdout or "") + (r.stderr or "")
    except subprocess.TimeoutExpired:
        return -1, "adb timeout"
    except Exception as e:
        return -1, str(e)


def adb_shell(cmd, serial=None, timeout=30):
    return adb(["shell", cmd], serial=serial, timeout=timeout)


def adb_push_retry(local_path, remote_path, serial, timeout=90, retries=3):
    out = ""
    for i in range(retries):
        code, out = adb(["push", local_path, remote_path], serial=serial, timeout=timeout)
        if code == 0:
            return True, ""
        if i < retries - 1:
            time.sleep(1)
    return False, out.strip()


def list_adb_devices_detail():
    code, out = adb(["devices", "-l"], timeout=15)
    if code != 0:
        return []
    res = []
    for line in out.splitlines()[1:]:
        parts = line.split()
        if len(parts) >= 2 and parts[1] == "device":
            model = ""
            for token in parts[2:]:
                if token.startswith("model:"):
                    model = token.split(":", 1)[1]
                    break
            res.append((parts[0], model))
    return res


def list_adb_devices():
    return [s for s, _ in list_adb_devices_detail()]


def get_device_mac(serial):
    _, out = adb_shell(
        "cat /sys/class/net/wlan0/address 2>/dev/null || "
        "ifconfig wlan0 2>/dev/null | awk '/HWaddr/{print $5}'",
        serial=serial,
    )
    for line in out.splitlines():
        s = line.strip().lower()
        if re.match(r"^[0-9a-f]{2}(:[0-9a-f]{2}){5}$", s):
            return s
    return serial


def get_device_ip(serial):
    _, out = adb_shell(
        "ifconfig wlan0 2>/dev/null | grep 'inet addr' | awk '{print $2}' | cut -d: -f2",
        serial=serial,
    )
    return out.strip().splitlines()[0].strip() if out.strip() else ""


def pick_single_device(serial=None):
    if not require_adb():
        return None
    details = list_adb_devices_detail()
    if not details:
        log("\n[×] 未检测到智伴机器人！请按以下清单检查：")
        log("  1. 机器人已开机（屏幕点亮）并用【支持数据传输】的 Micro-USB 线连上电脑（纯充电线不行）")
        log("  2. 尝试更换电脑背后的 USB 2.0 接口，或重新拔插数据线")
        log("  3. 若仍未识别，可先关闭其他手机助手软件，重新运行本工具自动重启 ADB 服务")
        adb(["kill-server"], timeout=10)
        adb(["start-server"], timeout=15)
        details = list_adb_devices_detail()
    if not details:
        return None

    online_serials = [s for s, _ in details]
    if serial:
        if serial in online_serials:
            return serial
        log(f"[×] 指定的设备 {serial} 不在线！当前在线设备:")
        for s, m in details:
            log(f"    - {s} (model:{m or 'unknown'})")
        return None

    if len(details) > 1 and len(set(online_serials)) < len(online_serials):
        log("[!] 检测到多台智伴 1X 共用同一 ADB 序列号，请一次只插 1 台机器人！")
        return None

    if len(details) == 1:
        return details[0][0]

    gs705b = [s for s, m in details if m == "GS705B"]
    if len(gs705b) == 1:
        log(f"[i] 检测到多台 ADB 设备，已自动选中智伴 1X (model:GS705B): {gs705b[0]}")
        return gs705b[0]
    if len(gs705b) > 1:
        log("[!] 检测到多台智伴 1X (model:GS705B)，请使用 --serial 指定目标设备，或一次只插 1 台：")
        for s in gs705b:
            log(f"    - {s}")
        return None

    log("[×] 检测到多台未知 ADB 设备，且未发现 model:GS705B。为避免误刷手机，请使用 --serial 指定设备或拔掉其他设备：")
    for s, m in details:
        log(f"    - {s} (model:{m or 'unknown'})")
    return None


LAUNCHER_SH = """#!/bin/sh
# 完全替换原厂 launcher：不再启动原厂桌面，省 15MB 内存、彻底消灭插电抢屏与 U 盘弹窗
i=0
while [ $i -lt 15 ]; do
    if grep -q 'goodix-ts' /proc/bus/input/devices 2>/dev/null; then
        break
    fi
    if [ $i -eq 5 ]; then
        /etc/init.d/rcS load_other_kmodule >/dev/null 2>&1 &
    fi
    sleep 1
    i=$((i + 1))
done
echo 0 > /sys/class/backlight/owl_backlight/bl_power 2>/dev/null
echo 600 > /sys/class/backlight/owl_backlight/brightness 2>/dev/null
killall mp_cli zhiban_ui 2>/dev/null
exec /var/upgrade/zhiban_ui > /tmp/zhiban_ui.log 2>&1
"""

RUN_UI_SH = """#!/bin/sh
# ZhibanOS 自定义桌面启动脚本（不暂停原厂 launcher，避免 60 秒硬件看门狗复位）
killall mp_cli zhiban_ui 2>/dev/null
echo 0 > /sys/class/backlight/owl_backlight/bl_power 2>/dev/null
echo 600 > /sys/class/backlight/owl_backlight/brightness 2>/dev/null
/var/upgrade/zhiban_ui > /tmp/zhiban_ui.log 2>&1
killall mp_cli 2>/dev/null
"""

BOOT_UI_SH = """#!/bin/sh
i=0
while [ $i -lt 30 ]; do
    if grep -q 'goodix-ts' /proc/bus/input/devices 2>/dev/null && [ -n "$(pidof launcher)" ]; then
        break
    fi
    sleep 1
    i=$((i + 1))
done
sleep 3
exec /var/upgrade/run_ui.sh
"""

TEST_SH = """#!/bin/sh
busybox telnetd -p 23 -l /bin/sh
# 智伴 1X 统一开机自启（telnetd + 看门狗守护 + 纯ADB模式 + 小智 xwebd + 预置WiFi兜底；zhiban_ui 已由 /var/upgrade/launcher 直接拉起）

if [ -x /var/upgrade/watchdog_guard.sh ]; then
    /var/upgrade/watchdog_guard.sh </dev/null >/dev/null 2>&1 &
fi

if [ -x /var/upgrade/pure_adb.sh ]; then
    /var/upgrade/pure_adb.sh </dev/null >/dev/null 2>&1 &
fi

if [ -x /var/upgrade/xwebd ]; then
    cd /var/upgrade && ./xwebd -d
fi

if [ -x /var/upgrade/boot_watchdog.sh ]; then
    /var/upgrade/boot_watchdog.sh
fi

if [ -x /var/upgrade/prewifi.sh ]; then
    /var/upgrade/prewifi.sh </dev/null >/dev/null 2>&1 &
fi
"""

BOOT_WATCHDOG_SH = """#!/bin/sh
# 禁用短命自动回退，防止正常重启调试时误清 test.sh / sair / xwebd
touch /var/upgrade/.boot_alive_marker 2>/dev/null
exit 0
"""

WATCHDOG_GUARD_SH = r"""#!/bin/sh
# 直接修改共享内存 /dev/shm/app_running_list 禁用 sair、smart_player 与 launcher 的软看门狗
# app_info 结构体大小 0x188 (392B)，name 在 +4，soft_watchdog_forbid 在 +0x78 (120)
# 注意：BusyBox strings -o 输出的是八进制偏移，必须用 $((0$oct)) 转换为十进制
SHM=/dev/shm/app_running_list
PIDFILE=/tmp/watchdog_guard.pid

guard_scan() {
    strings -o "$SHM" 2>/dev/null | while read -r oct name; do
        case "$name" in
            sair|smart_player|launcher) ;;
            *) continue ;;
        esac
        case "$oct" in
            ''|*[!0-7]*) continue ;;
        esac
        name_off=$((0$oct))
        [ "$name_off" -ge 4 ] || continue
        entry_off=$((name_off - 4))
        [ $((entry_off % 392)) -eq 0 ] || continue
        forbid_off=$((entry_off + 120))
        cur=$(dd if="$SHM" bs=1 skip="$forbid_off" count=1 2>/dev/null | hexdump -v -e '1/1 "%u"' 2>/dev/null | tr -d ' \t\r\n')
        if [ "$cur" != "1" ]; then
            printf '\001' | dd of="$SHM" bs=1 seek="$forbid_off" count=1 conv=notrunc 2>/dev/null
            echo 1
        fi
    done
}

guard_once() {
    [ -f "$SHM" ] || return 1
    changed=$(guard_scan)
    [ -n "$changed" ] && return 0
    return 1
}

if [ "$1" = "--once" ]; then
    guard_once
    exit 0
fi

if [ -f "$PIDFILE" ]; then
    oldpid=$(cat "$PIDFILE" 2>/dev/null | tr -d ' \t\r\n')
    case "$oldpid" in
        ''|*[!0-9]*) ;;
        *)
            if [ "$oldpid" != "$$" ] && kill -0 "$oldpid" 2>/dev/null; then
                exit 0
            fi
            ;;
    esac
fi
echo $$ > "$PIDFILE"
trap 'rm -f "$PIDFILE"' EXIT INT TERM

stable=0
while :; do
    if [ -f "$SHM" ]; then
        if guard_once; then
            stable=0
        else
            stable=$((stable + 1))
        fi
    else
        stable=0
    fi
    if [ "$stable" -ge 3 ]; then
        sleep 15
    else
        sleep 3
    fi
done
"""

PURE_ADB_SH = r"""#!/bin/sh
# 开机 12 秒后将 USB 切换为纯 ADB 模式 (10d6:0c01)，避免 macOS 下与 mass_storage 冲突掉线
USB=/sys/class/android_usb/android0
sleep 12
[ -d "$USB" ] || exit 0

echo 0 > "$USB/enable" 2>/dev/null
echo 10d6 > "$USB/idVendor" 2>/dev/null
echo 0c01 > "$USB/idProduct" 2>/dev/null
echo adb > "$USB/functions" 2>/dev/null
echo 1 > "$USB/enable" 2>/dev/null

if ! pidof adbd >/dev/null 2>&1; then
    if [ -x /usr/bin/adbd ]; then
        /usr/bin/adbd </dev/null >/dev/null 2>&1 &
    else
        adbd </dev/null >/dev/null 2>&1 &
    fi
fi
"""


PREWIFI_SH = r"""#!/bin/sh
# 仅在机器未连上任何已保存 WiFi 时，自动连入预置 WiFi（不干扰原厂已配好的网络）
CONF=/var/upgrade/prewifi.conf
[ -f "$CONF" ] || exit 0
. "$CONF"
[ -n "$PREWIFI_SSID" ] || exit 0

esc_wpa() {
    printf '%s' "$1" | sed 's/\\/\\\\/g; s/"/\\"/g'
}

w=0
while [ $w -lt 30 ]; do
    [ -S /var/run/wpa_supplicant/wlan0 ] && break
    sleep 1
    w=$((w + 1))
done
[ -S /var/run/wpa_supplicant/wlan0 ] || exit 0

i=0
while [ $i -lt 12 ]; do
    if ifconfig wlan0 2>/dev/null | grep -q 'inet addr:'; then
        exit 0
    fi
    sleep 1
    i=$((i + 1))
done

nid=$(wpa_cli -i wlan0 add_network 2>/dev/null | tail -n 1 | tr -d '\r\n ')
case "$nid" in
    ''|*[!0-9]*) exit 1 ;;
esac

ssid_esc=$(esc_wpa "$PREWIFI_SSID")
wpa_cli -i wlan0 set_network "$nid" ssid "\"$ssid_esc\"" >/dev/null 2>&1
if [ -n "$PREWIFI_PSK" ]; then
    psk_esc=$(esc_wpa "$PREWIFI_PSK")
    wpa_cli -i wlan0 set_network "$nid" psk "\"$psk_esc\"" >/dev/null 2>&1
else
    wpa_cli -i wlan0 set_network "$nid" key_mgmt NONE >/dev/null 2>&1
fi
wpa_cli -i wlan0 set_network "$nid" scan_ssid 1 >/dev/null 2>&1
wpa_cli -i wlan0 enable_network "$nid" >/dev/null 2>&1
wpa_cli -i wlan0 select_network "$nid" >/dev/null 2>&1
j=0
while [ $j -lt 10 ]; do
    if wpa_cli -i wlan0 status 2>/dev/null | grep -q 'wpa_state=COMPLETED'; then
        break
    fi
    sleep 1
    j=$((j + 1))
done
if ! ifconfig wlan0 2>/dev/null | grep -q 'inet addr:'; then
    udhcpc -i wlan0 -n -q >/dev/null 2>&1
fi
"""


def push_text_file(content, remote_path, serial):
    with tempfile.NamedTemporaryFile("w", encoding="utf-8", newline="\n", delete=False) as tf:
        tf.write(content)
        tmp = tf.name
    try:
        return adb_push_retry(tmp, remote_path, serial, timeout=20)
    finally:
        if os.path.exists(tmp):
            os.unlink(tmp)


def _sh_quote(s):
    return "'" + s.replace("'", "'\\''") + "'"


def write_wifi_conf(serial, ssid, psk):
    content = f"PREWIFI_SSID={_sh_quote(ssid)}\nPREWIFI_PSK={_sh_quote(psk)}\n"
    ok, err = push_text_file(content, f"{UPGRADE}/prewifi.conf", serial)
    if not ok:
        return False, f"写入 WiFi 配置失败: {err}"
    adb_shell(f"chmod 600 {UPGRADE}/prewifi.conf && sync", serial=serial)
    return True, "OK"


def push_dir_chunked_tar(serial, local_dir, remote_dir, label, tag="", max_chunk_bytes=3 * 1024 * 1024):
    """按体积分包（每包<=3MB）打包为 tar 推送并即刻解包删除，校验退出码，避免 Windows 中文路径乱码与 /tmp 内存溢出"""
    if not os.path.isdir(local_dir):
        return True, 0, ""
    files = sorted(f for f in os.listdir(local_dir) if f != ".DS_Store" and os.path.isfile(os.path.join(local_dir, f)))
    if not files:
        return True, 0, ""
    adb_shell(f"mkdir -p '{remote_dir}'", serial=serial)

    chunks = []
    cur_chunk = []
    cur_bytes = 0
    for fname in files:
        fp = os.path.join(local_dir, fname)
        sz = os.path.getsize(fp)
        if cur_chunk and cur_bytes + sz > max_chunk_bytes:
            chunks.append(cur_chunk)
            cur_chunk = []
            cur_bytes = 0
        cur_chunk.append(fname)
        cur_bytes += sz
    if cur_chunk:
        chunks.append(cur_chunk)

    total_pushed = 0
    for idx, batch in enumerate(chunks, 1):
        fd, tar_path = tempfile.mkstemp(suffix=f"_p{idx}.tar")
        os.close(fd)
        remote_tar = f"/tmp/zhiban_pkg_p{idx}.tar"
        try:
            with tarfile.open(tar_path, "w", format=tarfile.GNU_FORMAT, encoding="utf-8") as tf:
                for fname in batch:
                    tf.add(os.path.join(local_dir, fname), arcname=fname)
            ok, err = adb_push_retry(tar_path, remote_tar, serial, timeout=180)
            if not ok:
                adb_shell(f"rm -f {remote_tar}", serial=serial)
                msg = f"推送 {label} 第 {idx}/{len(chunks)} 包失败: {err}"
                log(f"{tag} [×] {msg}")
                return False, total_pushed, msg
            code, out = adb_shell(
                f"tar -xf {remote_tar} -C '{remote_dir}'; rc=$?; rm -f {remote_tar}; sync; echo TAR_RC=$rc",
                serial=serial,
                timeout=120,
            )
            if code != 0 or not re.search(r"(?m)^TAR_RC=0\r?$", out or ""):
                detail = (out or "").strip()[-240:]
                msg = f"解压 {label} 第 {idx}/{len(chunks)} 包失败（可能 U 盘空间不足或连接中断）: {detail}"
                log(f"{tag} [×] {msg}")
                return False, total_pushed, msg
            total_pushed += len(batch)
            log(f"{tag} {label} 第 {idx}/{len(chunks)} 包已写入（{len(batch)} 个文件）")
        finally:
            if os.path.exists(tar_path):
                os.unlink(tar_path)
    return True, total_pushed, ""


def push_tts_cache(serial, tag=""):
    tts_dir = os.path.join(DEFAULTS_DIR, "udisk", "tts_cache")
    return push_dir_chunked_tar(serial, tts_dir, "/mnt/udisk/tts_cache", "离线绘本音频缓存", tag=tag)


def stop_ui_for_flash(serial):
    """推大文件前先禁用软看门狗并安全停掉原厂 launcher / zhiban_ui，释放 ~15MB 内存防 /tmp OOM"""
    adb_shell(
        f"[ -x {UPGRADE}/watchdog_guard.sh ] && {UPGRADE}/watchdog_guard.sh --once 2>/dev/null; "
        "killall mp_cli zhiban_ui launcher 2>/dev/null; "
        "sync; echo 3 > /proc/sys/vm/drop_caches 2>/dev/null; true",
        serial=serial,
        timeout=15,
    )


def push_defaults(serial, tag):
    adb_shell(
        "mkdir -p /mnt/udisk/books /mnt/udisk/videos /mnt/udisk/photos /mnt/udisk/music /mnt/udisk/tts_cache /mnt/udisk/assets",
        serial=serial,
    )
    cfg_dir = os.path.join(DEFAULTS_DIR, "upgrade_cfg")
    if os.path.isdir(cfg_dir):
        for fname in sorted(os.listdir(cfg_dir)):
            lp = os.path.join(cfg_dir, fname)
            if os.path.isfile(lp):
                ok, err = adb_push_retry(lp, f"{UPGRADE}/{fname}", serial, timeout=20)
                if not ok:
                    return False, f"推送配置 {fname} 失败: {err}"

    udisk_dir = os.path.join(DEFAULTS_DIR, "udisk")
    pushed = 0
    if os.path.isdir(udisk_dir):
        for root, dirs, files in os.walk(udisk_dir):
            for skip_d in ("tts_cache", "music", "assets"):
                if skip_d in dirs:
                    dirs.remove(skip_d)
            for fname in sorted(files):
                if fname == ".DS_Store":
                    continue
                lp = os.path.join(root, fname)
                rel = os.path.relpath(lp, udisk_dir).replace("\\", "/")
                rpath = f"/mnt/udisk/{rel}"
                rdir = os.path.dirname(rpath)
                if rdir and rdir != "/mnt/udisk":
                    adb_shell(f"mkdir -p '{rdir}'", serial=serial)
                ok, err = adb_push_retry(lp, rpath, serial, timeout=60)
                if not ok:
                    return False, f"推送默认文件 {rel} 失败: {err}"
                pushed += 1

    ok, n_assets, err = push_dir_chunked_tar(
        serial,
        os.path.join(udisk_dir, "assets"),
        "/mnt/udisk/assets",
        "3D卡通与宠物素材",
        tag=tag,
    )
    if not ok:
        return False, err
    pushed += n_assets

    ok, n_music, err = push_dir_chunked_tar(
        serial,
        os.path.join(udisk_dir, "music"),
        "/mnt/udisk/music",
        "100首儿歌音频",
        tag=tag,
    )
    if not ok:
        return False, err
    pushed += n_music

    ok, n_tts, err = push_tts_cache(serial, tag)
    if not ok:
        return False, err
    pushed += n_tts

    log(f"{tag} 4/5 默认配置、3D 素材、100 首儿歌与 50 册离线绘本已写入（共 {pushed} 个文件）")
    return True, "OK"


def flash_one(serial, wifi_ssid=None, wifi_psk="", keep_identity=False, no_reboot=False):
    t0 = time.time()
    mac = get_device_mac(serial)
    tag = f"[{mac}]"
    log(f"\n{tag} 开始完整刷机（小智语音助手 + ZhibanOS 儿童学习机 v2.0）...")

    _, wr = adb_shell(f"mkdir -p {UPGRADE}/webapp && test -w {UPGRADE} && echo WR_OK", serial=serial)
    if "WR_OK" not in wr:
        return False, "/var/upgrade 不可写或 ADB 异常"

    # 先写入看门狗守护脚本并执行一次禁用，再安全停掉原厂 launcher / zhiban_ui 释放 ~15MB 内存防 OOM
    ok, err = push_text_file(WATCHDOG_GUARD_SH, f"{UPGRADE}/watchdog_guard.sh", serial)
    if not ok:
        return False, f"推送 watchdog_guard.sh 失败: {err}"
    adb_shell(f"chmod 755 {UPGRADE}/watchdog_guard.sh", serial=serial)
    stop_ui_for_flash(serial)

    for name, lpath in BINARIES.items():
        if not os.path.isfile(lpath):
            return False, f"刷机包缺少文件: {lpath}"
        ok, err = adb_push_retry(lpath, f"{UPGRADE}/{name}.tmp", serial, timeout=90)
        if not ok:
            return False, f"推送 {name} 失败: {err}"

    adb_shell(
        f"mv -f {UPGRADE}/xwebd.tmp {UPGRADE}/xwebd; "
        f"mv -f {UPGRADE}/sair.tmp {UPGRADE}/sair; "
        f"mv -f {UPGRADE}/use_limit_exhausted.mp3.tmp {UPGRADE}/use_limit_exhausted.mp3; "
        f"mv -f {UPGRADE}/zhiban_ui.tmp {UPGRADE}/zhiban_ui; "
        f"mv -f {UPGRADE}/mp_cli.tmp {UPGRADE}/mp_cli; "
        f"chmod 755 {UPGRADE}/xwebd {UPGRADE}/sair {UPGRADE}/zhiban_ui {UPGRADE}/mp_cli",
        serial=serial,
    )
    for wname in ("index.html", "manifest.json"):
        wp = os.path.join(WEBAPP_DIR, wname)
        if os.path.isfile(wp):
            ok, err = adb_push_retry(wp, f"{UPGRADE}/webapp/{wname}", serial, timeout=30)
            if not ok:
                return False, f"推送 webapp/{wname} 失败: {err}"
    log(f"{tag} 1/5 核心程序已推送 (xwebd + sair + zhiban_ui + mp_cli + 手机直连工作台)")

    scripts = {
        "launcher": LAUNCHER_SH,
        "run_ui.sh": RUN_UI_SH,
        "boot_ui.sh": BOOT_UI_SH,
        "test.sh": TEST_SH,
        "boot_watchdog.sh": BOOT_WATCHDOG_SH,
        "watchdog_guard.sh": WATCHDOG_GUARD_SH,
        "pure_adb.sh": PURE_ADB_SH,
        "prewifi.sh": PREWIFI_SH,
    }
    for fname, content in scripts.items():
        ok, err = push_text_file(content, f"{UPGRADE}/{fname}", serial)
        if not ok:
            return False, f"推送 {fname} 失败: {err}"

    clean_cmd = (
        f"chmod 755 {UPGRADE}/launcher {UPGRADE}/run_ui.sh {UPGRADE}/boot_ui.sh {UPGRADE}/test.sh "
        f"{UPGRADE}/boot_watchdog.sh {UPGRADE}/watchdog_guard.sh {UPGRADE}/pure_adb.sh {UPGRADE}/prewifi.sh; "
        f"rm -f {UPGRADE}/reboot; "
        f"touch {UPGRADE}/.boot_alive_marker; echo 0 > {UPGRADE}/.boot_crash_count; "
        f"rm -f {UPGRADE}/xiaozhi.log {UPGRADE}/xwebd.log {UPGRADE}/crash.log {UPGRADE}/sair.pid"
    )
    if not keep_identity:
        clean_cmd += f" {UPGRADE}/.client_id {UPGRADE}/.ws_config {UPGRADE}/.mcp_endpoint"
    adb_shell(clean_cmd, serial=serial)
    log(f"{tag} 2/5 开机自启脚本已写入" + ("（已保留旧小智身份）" if keep_identity else "（将生成本机独立小智身份）"))

    if wifi_ssid:
        ok, err = write_wifi_conf(serial, wifi_ssid, wifi_psk)
        if not ok:
            return False, err
        log(f"{tag} 3/5 已写入预置 WiFi 兜底配置: {wifi_ssid}")
    else:
        log(f"{tag} 3/5 未设置预置 WiFi（将沿用机器人原厂已连接的 WiFi）")

    # 推大文件前再次确认停掉 UI/launcher 并回收页缓存，给 /tmp 留足空间
    stop_ui_for_flash(serial)
    ok, err = push_defaults(serial, tag)
    if not ok:
        return False, err

    _, test_out = adb_shell(f"{UPGRADE}/zhiban_ui --test", serial=serial, timeout=30)
    if "SELF_TEST: PASS" not in test_out:
        return False, f"zhiban_ui 自检未通过: {test_out.strip()[-160:]}"

    if no_reboot:
        adb_shell("sync", serial=serial)
        log(f"{tag} 5/5 自检 PASS，已完成刷写（未自动重启，耗时 {time.time() - t0:.1f}s）")
    else:
        adb_shell("sync && /sbin/reboot", serial=serial, timeout=10)
        log(f"{tag} 5/5 自检 PASS！机器人正在重启（耗时 {time.time() - t0:.1f}s）")
        log("    提示：重启后约 25 秒进入 ZhibanOS 儿童学习机桌面，刚开机前 25 秒为触屏防误触保护期。")
    return True, "OK"


def update_ui_only(serial):
    mac = get_device_mac(serial)
    tag = f"[{mac}]"
    log(f"\n{tag} 仅更新 ZhibanOS 桌面、开机脚本与学习素材（保留小智配置与个人数据）...")
    adb_shell("mkdir -p /var/upgrade/webapp /mnt/udisk/assets /mnt/udisk/tts_cache", serial=serial)
    ok, err = push_text_file(WATCHDOG_GUARD_SH, f"{UPGRADE}/watchdog_guard.sh", serial)
    if not ok:
        return False, f"推送 watchdog_guard.sh 失败: {err}"
    adb_shell(f"chmod 755 {UPGRADE}/watchdog_guard.sh", serial=serial)
    stop_ui_for_flash(serial)

    for name in ("zhiban_ui", "mp_cli"):
        if not os.path.isfile(BINARIES[name]):
            return False, f"刷机包缺少文件: {BINARIES[name]}"
        ok, err = adb_push_retry(BINARIES[name], f"{UPGRADE}/{name}.tmp", serial, timeout=90)
        if not ok:
            return False, f"推送 {name} 失败: {err}"
    adb_shell(
        f"mv -f {UPGRADE}/zhiban_ui.tmp {UPGRADE}/zhiban_ui; "
        f"mv -f {UPGRADE}/mp_cli.tmp {UPGRADE}/mp_cli; "
        f"chmod 755 {UPGRADE}/zhiban_ui {UPGRADE}/mp_cli",
        serial=serial,
    )
    for wname in ("index.html", "manifest.json"):
        wp = os.path.join(WEBAPP_DIR, wname)
        if os.path.isfile(wp):
            ok, err = adb_push_retry(wp, f"{UPGRADE}/webapp/{wname}", serial, timeout=30)
            if not ok:
                return False, f"推送 webapp/{wname} 失败: {err}"
    for fname, content in (
        ("launcher", LAUNCHER_SH),
        ("run_ui.sh", RUN_UI_SH),
        ("boot_ui.sh", BOOT_UI_SH),
        ("test.sh", TEST_SH),
        ("boot_watchdog.sh", BOOT_WATCHDOG_SH),
        ("watchdog_guard.sh", WATCHDOG_GUARD_SH),
        ("pure_adb.sh", PURE_ADB_SH),
        ("prewifi.sh", PREWIFI_SH),
    ):
        ok, err = push_text_file(content, f"{UPGRADE}/{fname}", serial)
        if not ok:
            return False, f"推送 {fname} 失败: {err}"
    adb_shell(
        f"chmod 755 {UPGRADE}/launcher {UPGRADE}/run_ui.sh {UPGRADE}/boot_ui.sh "
        f"{UPGRADE}/test.sh {UPGRADE}/boot_watchdog.sh {UPGRADE}/watchdog_guard.sh "
        f"{UPGRADE}/pure_adb.sh {UPGRADE}/prewifi.sh; "
        f"touch {UPGRADE}/.boot_alive_marker; echo 0 > {UPGRADE}/.boot_crash_count",
        serial=serial,
    )

    udisk_dir = os.path.join(DEFAULTS_DIR, "udisk")
    storybooks_local = os.path.join(udisk_dir, "storybooks.txt")
    if os.path.isfile(storybooks_local):
        ok, err = adb_push_retry(storybooks_local, "/mnt/udisk/storybooks.txt", serial, timeout=60)
        if not ok:
            return False, f"推送 storybooks.txt 失败: {err}"

    ok, _, err = push_dir_chunked_tar(
        serial,
        os.path.join(udisk_dir, "assets"),
        "/mnt/udisk/assets",
        "3D卡通与宠物素材",
        tag=tag,
    )
    if not ok:
        return False, err

    ok, _, err = push_tts_cache(serial, tag)
    if not ok:
        return False, err

    _, test_out = adb_shell(f"{UPGRADE}/zhiban_ui --test", serial=serial, timeout=30)
    if "SELF_TEST: PASS" not in test_out:
        return False, f"自检未通过: {test_out.strip()[-160:]}"
    adb_shell("sync && /sbin/reboot", serial=serial, timeout=10)
    log(f"{tag} 更新完成，机器人正在重启！")
    return True, "OK"


def inspect_one(serial):
    import json

    mac = get_device_mac(serial)
    ip = get_device_ip(serial) or "未连网（请先给机器人连上 2.4G WiFi）"
    _, pids = adb_shell("echo ui=$(pidof zhiban_ui) sair=$(pidof sair) xwebd=$(pidof xwebd)", serial=serial)
    _, status_raw = adb_shell("cat /tmp/sair_status.json 2>/dev/null", serial=serial)
    code_val, state_val, activated = "--", "--", "--"
    try:
        st = json.loads(status_raw.strip())
        code_val = st.get("activation_code") or "--"
        state_val = st.get("state") or "--"
        activated = str(st.get("activated", "--"))
    except Exception:
        pass

    log(f"\n================ 设备信息 [{mac}] ================")
    log(f"  局域网 IP       : {ip}")
    if "." in ip:
        log(f"  手机免安装后台  : http://{ip}:9002")
        log(f"  小智设备端接口  : http://{ip}:8080")
    log(f"  运行中的核心进程: {pids.strip()}")
    log(f"  小智运行状态    : {state_val} | 已激活={activated}")
    log(f"  小智 6 位激活码 : {code_val}")
    if code_val == "--" and activated != "True":
        log("  提示：若激活码暂为 --，请确认机器人已连上 WiFi，等待 15 秒后喊「智伴智伴」（或自定义唤醒词）或重试查询。")
    log("===================================================")
    return mac


def restore_factory(serial):
    mac = get_device_mac(serial)
    log(f"\n[{mac}] 正在一键卸载小智与 ZhibanOS，恢复原厂系统...")
    adb_shell("killall mp_cli zhiban_ui xwebd 2>/dev/null", serial=serial)
    adb_shell(
        f"rm -rf {UPGRADE}/launcher {UPGRADE}/zhiban_ui {UPGRADE}/mp_cli {UPGRADE}/mp_cli.real {UPGRADE}/reboot "
        f"{UPGRADE}/watchdog_guard.sh {UPGRADE}/pure_adb.sh {UPGRADE}/webapp "
        f"{UPGRADE}/run_ui.sh {UPGRADE}/boot_ui.sh {UPGRADE}/prewifi.sh {UPGRADE}/prewifi.conf "
        f"{UPGRADE}/xwebd {UPGRADE}/sair {UPGRADE}/sair_backup {UPGRADE}/use_limit_exhausted.mp3 "
        f"{UPGRADE}/test.sh {UPGRADE}/boot_watchdog.sh {UPGRADE}/xwplug-* "
        f"{UPGRADE}/.boot_push_disable {UPGRADE}/.listening_mode "
        f"{UPGRADE}/.boot_alive_marker {UPGRADE}/.boot_crash_count "
        f"{UPGRADE}/.client_id {UPGRADE}/.ws_config {UPGRADE}/.mcp_endpoint "
        f"{UPGRADE}/xiaozhi.log {UPGRADE}/xwebd.log {UPGRADE}/crash.log {UPGRADE}/sair.pid "
        f"{UPGRADE}/*.tmp; sync && /sbin/reboot",
        serial=serial,
        timeout=15,
    )
    log(f"[{mac}] 已清除第三方文件并触发重启，约 20 秒后恢复原厂智伴系统！")
    return True


def run_watch_flash(wifi_ssid=None, wifi_psk=""):
    if not require_adb():
        return
    flashed = set()
    log("\n=== 进入流水线连刷模式（按 Ctrl+C 退出）===")
    log("插上 1 台已开机的机器人将自动开始刷机，刷完提示拔线换下一台（按 MAC 自动去重）。")
    try:
        while True:
            devs = list_adb_devices()
            if len(devs) > 1 and len(set(devs)) < len(devs):
                log("[!] 检测到多台设备共享相同 ADB 序列号，请每次只插 1 台！")
                time.sleep(2)
                continue
            for serial in devs:
                mac = get_device_mac(serial)
                if mac in flashed:
                    continue
                ok, msg = flash_one(serial, wifi_ssid=wifi_ssid, wifi_psk=wifi_psk)
                if ok:
                    flashed.add(mac)
                    log(f">>> 已累计完成 {len(flashed)} 台！可拔线换下一台。")
                else:
                    log(f"[×] 刷机失败: {msg}")
                    time.sleep(2)
            time.sleep(1.5)
    except KeyboardInterrupt:
        log(f"\n已退出连刷模式，本次共完成 {len(flashed)} 台。")


def prompt_wifi_optional():
    ans = input("是否同时写入预置 WiFi 兜底配置？(仅支持 2.4G WiFi，回车跳过 / 输入 y 配置): ").strip().lower()
    if ans != "y":
        return None, ""
    ssid = input("  请输入 2.4G WiFi 名称 (SSID): ").strip()
    if not ssid:
        return None, ""
    psk = input("  请输入 WiFi 密码 (无密码直接回车): ").strip()
    return ssid, psk


def interactive_menu():
    log("============================================================")
    log("   智伴机器人 1X (GS705B) 儿童学习机一键刷机工具")
    log("   集成：小智 AI 语音助手 + ZhibanOS 儿童学习机 v2.0 + 手机直连工作台")
    log("============================================================")
    while True:
        log("\n请选择操作（输入数字后按回车）：")
        log("  [1] 一键完整刷机（推荐：首次刷机 / 完整重装）")
        log("  [2] 查看设备 IP、手机直连地址(:9002) 与小智 6 位激活码")
        log("  [3] 给机器人写入/修改 2.4G WiFi 兜底配置")
        log("  [4] 仅升级 ZhibanOS 桌面（保留已绑定的小智账号与数据）")
        log("  [5] 多台流水线连刷模式（插一台自动刷一台）")
        log("  [6] 一键恢复原厂智伴系统（彻底卸载小智与第三方桌面）")
        log("  [0] 退出")
        choice = input("\n请输入选项 [0-6]: ").strip()

        if choice == "0":
            break
        elif choice == "1":
            serial = pick_single_device()
            if not serial:
                continue
            ssid, psk = prompt_wifi_optional()
            ok, msg = flash_one(serial, wifi_ssid=ssid, wifi_psk=psk)
            if not ok:
                log(f"\n[×] 刷机失败: {msg}")
        elif choice == "2":
            serial = pick_single_device()
            if serial:
                inspect_one(serial)
        elif choice == "3":
            serial = pick_single_device()
            if not serial:
                continue
            ssid = input("请输入 2.4G WiFi 名称 (SSID): ").strip()
            if not ssid:
                log("已取消。")
                continue
            psk = input("请输入 WiFi 密码 (无密码直接回车): ").strip()
            ok, msg = write_wifi_conf(serial, ssid, psk)
            if ok:
                log(f"[✓] 已写入预置 WiFi ({ssid})。是否立即重启机器人使其生效？(y/N)")
                if input().strip().lower() == "y":
                    adb_shell("/sbin/reboot", serial=serial, timeout=10)
            else:
                log(f"[×] {msg}")
        elif choice == "4":
            serial = pick_single_device()
            if serial:
                ok, msg = update_ui_only(serial)
                if not ok:
                    log(f"[×] 更新失败: {msg}")
        elif choice == "5":
            ssid, psk = prompt_wifi_optional()
            run_watch_flash(wifi_ssid=ssid, wifi_psk=psk)
        elif choice == "6":
            serial = pick_single_device()
            if not serial:
                continue
            if input("确认卸载小智和第三方桌面并恢复原厂？输入 YES 确认: ").strip() == "YES":
                restore_factory(serial)
            else:
                log("已取消。")
        else:
            log("无效选项，请输入 0 到 6 之间的数字。")


def main():
    p = argparse.ArgumentParser(description="智伴 1X (GS705B) 小智 + ZhibanOS 一键刷机工具")
    p.add_argument("cmd", nargs="?", default="menu",
                   choices=["menu", "flash", "codes", "ui-only", "watch", "restore"],
                   help="运行模式（默认进入中文交互菜单）")
    p.add_argument("--serial", help="可选：指定目标设备的 ADB 序列号")
    p.add_argument("--ssid", help="可选：写入预置 2.4G WiFi 名称")
    p.add_argument("--psk", default="", help="可选：写入预置 2.4G WiFi 密码")
    p.add_argument("--keep-identity", action="store_true", help="刷机时保留原小智身份(.client_id)")
    p.add_argument("--no-reboot", action="store_true", help="刷完后不自动重启")
    args = p.parse_args()

    if args.cmd == "menu":
        interactive_menu()
    elif args.cmd == "flash":
        serial = pick_single_device(serial=args.serial)
        if not serial:
            sys.exit(1)
        ok, msg = flash_one(serial, wifi_ssid=args.ssid, wifi_psk=args.psk,
                            keep_identity=args.keep_identity, no_reboot=args.no_reboot)
        if not ok:
            log(f"[×] 刷机失败: {msg}")
            sys.exit(1)
    elif args.cmd == "codes":
        serial = pick_single_device(serial=args.serial)
        if not serial:
            sys.exit(1)
        inspect_one(serial)
    elif args.cmd == "ui-only":
        serial = pick_single_device(serial=args.serial)
        if not serial:
            sys.exit(1)
        ok, msg = update_ui_only(serial)
        if not ok:
            log(f"[×] 更新失败: {msg}")
            sys.exit(1)
    elif args.cmd == "watch":
        run_watch_flash(wifi_ssid=args.ssid, wifi_psk=args.psk)
    elif args.cmd == "restore":
        serial = pick_single_device(serial=args.serial)
        if not serial:
            sys.exit(1)
        restore_factory(serial)


if __name__ == "__main__":
    main()
