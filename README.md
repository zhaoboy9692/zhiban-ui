# ZhibanOS Kids Edition — 智伴 1X（GS705B）儿童全能 AI 学习机 & 卡通桌面系统

> 基于博主「李明殊」开源作品 **[howill-tech/zhiban-ui](https://github.com/howill-tech/zhiban-ui)** 与 `xiaozhi-zhiban` 深度二次重构。  
> 让吃灰停服的智伴 1X 机器人彻底告别原厂停服桌面与 74 秒重启，变身为 **3~8 岁儿童专属 3D 卡通 AI 学习机 + 电子宠物养成机**，全程运行于 56 MB 内存（实测开机可用内存仍余 `23 MB+`），支持无损备份与一键还原。

[![Release](https://img.shields.io/github/v/release/zhaoboy9692/zhiban-ui?label=完整刷机包下载&color=29B6F6)](https://github.com/zhaoboy9692/zhiban-ui/releases/latest)
[![Platform](https://img.shields.io/badge/硬件平台-智伴1X%20(GS705B%20ATS3605)-00B8D4)](#硬件与底层修复)
[![Memory](https://img.shields.io/badge/运行内存-56MB%20RAM%20(余23MB+)-4CAF50)](#硬件与底层修复)

---

## 一、界面实机渲染预览（800×480）

### 1. 男宝蓝天 / 女宝粉甜 · 100% 全站双套卡通皮肤 + 全局可拖动「桌面悬浮宠物」
| 男宝蓝天首页（含可拖动互动悬浮宠物） | 女宝粉甜首页（彩虹云朵小兔公主） |
| :---: | :---: |
| ![男宝首页](docs/screenshots/01_home_boy_float_pet.png) | ![女宝首页](docs/screenshots/02_home_girl.png) |

### 2. 4 套电影级 3D 宠物组合（奶糖犬 / 大熊猫 × 蓝 / 粉）+ 大熊猫 3 大真实互动场景
> 点宠物页顶栏 `奶糖犬 Lv.X ›` 一键在 4 套组合间切换；支持摸头飘爱心、开饭/洗澡（泡泡动画）/玩耍/睡觉、5 场景像素级校准装扮衣橱（皇冠/墨镜/星星发卡/围巾）、自动升级撒花弹窗、成长档案、一键重置等级与**真实中文互动语音（本地离线缓存）**。

| 蓝色 · 飞行员奶糖犬 | 粉色 · 公主房奶糖犬 |
| :---: | :---: |
| ![蓝色奶糖犬](docs/screenshots/03_pet_boy_dog.png) | ![粉色奶糖犬](docs/screenshots/04_pet_girl_dog.png) |

| 大熊猫 · 竹林啃竹（开饭） | 大熊猫 · 丛林荡秋千（玩耍） |
| :---: | :---: |
| ![大熊猫竹林](docs/screenshots/05_pet_panda_eat.png) | ![大熊猫秋千](docs/screenshots/06_pet_panda_play.png) |

| 大熊猫 · 泳池玩水（洗澡） | 4 套宠物组合一键切换弹窗 |
| :---: | :---: |
| ![大熊猫泳池](docs/screenshots/07_pet_panda_bath.png) | ![4套宠物选择](docs/screenshots/08_pet_picker_4.png) |

| 宠物 5 场景精准装扮（暖暖围巾/墨镜/皇冠） | 宠物自动升级撒花庆祝弹窗 |
| :---: | :---: |
| ![大熊猫围巾装扮](docs/screenshots/19_pet_panda_scarf.png) | ![升级撒花弹窗](docs/screenshots/20_pet_levelup.png) |

### 3. 全能学习乐园（识字 / 凑十法数学 / 古诗接龙 / 绘本 / 英语 / 学习报告）
| 4×2 八大入口学习乐园 + 今日打卡 | 趣味识字（120 核心汉字米字格 + 听音选字） |
| :---: | :---: |
| ![学习乐园](docs/screenshots/09_learn_hub.png) | ![趣味识字](docs/screenshots/10_study_hanzi.png) |

| 趣味数学（10 以内点数 + 20 以内凑十法图解） | 古诗跟背与接龙（36 首必背古诗，女宝粉甜皮肤） |
| :---: | :---: |
| ![趣味数学凑十法](docs/screenshots/11_study_math_ten.png) | ![古诗接龙](docs/screenshots/12_study_poem_girl.png) |

### 4. 游戏岛防沉迷 + 固定 8 萌名语音唤醒 + 卡通 Wi-Fi + 真二维码工作台 + 双色萌眼屏保
| 游戏岛（6 款内置儿童游戏 + 经典/体感） | 游戏岛护眼防沉迷弹窗 + 家长算术解锁 |
| :---: | :---: |
| ![游戏岛](docs/screenshots/13_game_island.png) | ![防沉迷弹窗](docs/screenshots/21_game_limit_modal.png) |

| 语音唤醒（8 固定响亮萌名 + 三档灵敏度） | 双套主题一键切换 & 悬浮宠物设置 |
| :---: | :---: |
| ![语音唤醒](docs/screenshots/14_wakeup_fixed.png) | ![双主题切换](docs/screenshots/22_theme_panel.png) |

| 卡通 Wi-Fi 网络（支持翻页与全键盘） | 手机直连真二维码（直达 `:9002` 学习工作台） |
| :---: | :---: |
| ![卡通WiFi](docs/screenshots/15_wifi_girl.png) | ![手机直连二维码](docs/screenshots/16_mobile_qr.png) |

| 男宝青蓝大眼屏保（带天气 & 等待时间自定义） | 女宝粉紫小睫毛大眼屏保 |
| :---: | :---: |
| ![男宝屏保](docs/screenshots/17_screensaver_boy.png) | ![女宝屏保](docs/screenshots/18_screensaver_girl.png) |

---

## 二、核心功能一览

### 1. 专为儿童打造的 3D 卡通界面与双主题换肤
- **单屏极简 6 大入口**：精简移除成人杂项入口（智能家居/电脑副屏/电子书/相册/视频/消息通知），收敛为 **宠物、学习、游戏、听读、工具、设置**。
- **100% 全站男宝蓝天 / 女宝粉甜一键换肤**：打通底层 `ui_theme.c` 全局调色板与全部自定义页面，从首页、宠物房、学习内页、游戏岛、语音唤醒、Wi-Fi 到萌眼屏保（女宝专属带睫毛粉紫大眼）全站联动变身。
- **全局可拖动「桌面悬浮宠物」**：在任意页面角落浮着圆润小萌宠（随当前宠物自动切换奶糖犬/大熊猫），轻点冒泡飘爱心说中文语音，再点直达宠物小窝，按住可拖到屏幕任意位置，设置页可随时开关。

### 2. 科学防沉迷 & 家长算术锁 & 正向学习激励
- **游戏岛防沉迷**：默认每日限玩 **5 局**（家长算术锁内可调 `3 / 5 / 10 / 不限`）；**每个小游戏每天最多只能拿 1 颗星星**，玩满今日局数弹出护眼休息提醒（家长答对随机两位数加减题可临时解锁）。
- **学习乐园大方激励（不限次数）**：**趣味识字（120 核心汉字米字格 + 听音选字）、趣味数学（10 以内糖豆点数 + 20 以内凑十法动画拆解）、古诗跟背接龙（36 首经典必背古诗）、绘本故事（24 册中英双语绘本与睡前童话，264 段离线朗读音频）、英语学堂/闪卡** 每次答对或打卡均奖励 **`+3` 颗星星币且不限次**，激励孩子通过学习赚星星装扮宠物；**听读乐园** 内置 **100 首经典儿歌/童谣故事（含 `01~35` 首带同步 LRC 歌词经典曲目与童谣故事 + `36~100` 首贝瓦/亲宝/巧虎真人童声原唱，自然数字排序、无重号清爽展示）** + 79 个网络 FM 电台。
- **宠物防无限刷经验**：饱腹/清洁/活力 ≥ 98% 不再无限刷经验，每日互动经验上限 15 次、宝箱每日 3 次；「家长与电源」中**修改游戏上限、重置今日局数、重置宠物等级**全部受随机算术锁保护，退出页面自动上锁。

### 3. 语音唤醒改名 & 真二维码 `:9002` 手机工作台
- **自定义唤醒词（免重编 `sair`）**：扩展 uClibc 桥接工具 `mp_cli`，直接通过原厂 `libapconfig.so` 的 `get_config` / `set_config(key, val, len)` + `sync_config()` 持久化写入 `MAIN_WAKE_WORD` 与 `MAIN_WAKE_THRESH`；内置 8 个高识别率固定萌名（智伴智伴 / 你好小智 / 小智小智 / 你好胖墩 / 你好豆豆 / 你好乐乐 / 你好宝宝 / 你好糖糖）与三档灵敏度（儿童 `0.16` / 标准 `0.22` / 防误唤醒 `0.30`），点击右上「重启生效」安全整机重启生效，杜绝热杀进程导致的死锁。
- **手机扫码学习工作台**：内置纯 C 标准 ISO/IEC 18004 二维码生成器（`qr_mini.c`），「设置 → 手机直连」直接扫码打开 `http://<设备IP>:9002` 专属「智伴宝宝学习工作台」（零外链纯局域网秒开，支持查看今日/累计学习打卡、切换男/女宝皮肤、开关悬浮宠、设置防沉迷上限、重置宠物等级及给宝宝上传 MP3 儿歌）。

---

## 三、硬件与底层修复亮点

> 📖 深度逆向分析、GPT 分区表与无损全盘备份教程详见 **[GS705B-固件分析与避坑修复指南.md](./GS705B-固件分析与避坑修复指南.md)**。

1. **彻底顶掉原厂停服桌面（无损不动 SquashFS）**：利用 `/etc/init.d/rcS` 将 `/var/upgrade` 置于 `PATH` 最前方的机制，用 `/var/upgrade/launcher` 直接拉起 `zhiban_ui`，原厂桌面全程零启动，彻底解决插电骑车充电动画抢屏、白屏及 U 盘数据传输锁屏弹窗，且随时可一键还原原厂。
2. **共享内存看门狗守护（`watchdog_guard.sh`）**：通过 `/dev/shm/app_running_list` 精准置位 `sair` / `smart_player` / `launcher` 的 `soft_watchdog_forbid=1`，彻底根治未联网或待机 74 秒循环重启。
3. **开机单次纯 ADB 模式（`pure_adb.sh`）+ 免密 Telnet**：开机单次将 USB 切为纯 ADB（`10d6:0c01`），根治 macOS 下 `mass_storage,adb` 掉线且不循环弹窗；`/var/upgrade/test.sh` 首行自带 `busybox telnetd -p 23 -l /bin/sh` 方便局域网无线维护。
4. **原生按键提示音与极致内存控制**：保留 `grab=0` 维持原厂零延迟按键音；单槽位背景内存缓存（切换壁纸/大熊猫场景立即 `free()` 旧图），全套 33 个 3D 素材仅占 `780 KB` Flash，开机运行后可支配内存仍达 **`23.8 MB / 56.3 MB`**。
5. **天气定位与时间同步修复**：自动定位改用国内稳定接口 `myip.ipip.net` + 65 城经纬度表，HTTP `Date` 自动校准北京时间（误差 `0~1s`）。
6. **专业「LCD 去残影洗屏模式」与真熄屏护屏**：针对老款 LCD 易出现极化残影的问题，默认开启 **5 分钟自动彻底关背光全黑休眠**（`brightness=0` + `bl_power=4`，支持语音唤醒词直接亮屏），萌眼屏保自动压暗背光；并在「系统设置 → 主题与屏幕」内置 **「LCD 洗屏护屏」**，支持 32 秒 4 阶段循环（纯白/纯黑反相翻转 → RGB 补色轮换 → 2px 细竖纹/棋盘格互换 → 滚动彩虹/雪花噪点），全程零静态元素防二次烧屏，洗完自动彻底息屏。

---

## 四、一键下载与刷机（推荐）

1. 前往本仓库 **[Releases](https://github.com/zhaoboy9692/zhiban-ui/releases/latest)** 下载最新完整刷机包压缩包（`Zhiban1X-KidsOS-v2.0.0-flash-package.zip`）。
2. 解压后先阅读包内 `00-请先看我-刷机与使用全攻略.md`。
3. 机器人开机连接电脑（首次建议连 USB 线并点选「数据传输」），双击对应系统脚本一键刷入：
   - **macOS**：双击 `一键刷机-Mac.command`（或在终端运行 `python3 flash_tool.py`）
   - **Windows**：双击 `一键刷机-Windows.bat`
4. 刷机重启后：
   - 点首页 **「设置 → 无线网络」** 连上家中 **2.4G Wi-Fi**（芯片 `RTL8189FS` 仅支持 2.4G）；
   - 喊「智伴智伴」获取 6 位激活码并在 `xiaozhi.me` 控制台绑定，即可开启 AI 语音对话；
   - 点 **「设置 → 手机直连」** 扫码即可进入手机端宝宝学习工作台！

---

## 五、目录结构与自行编译

| 目录 | 说明 |
| --- | --- |
| `zhiban-ui/` | KidsOS 桌面 C 源码（`src/`、`mp_cli/`、`third_party/`、`tools/`） |
| `智伴1X-小智+ZhibanOS完整刷机包/` | 完整一键刷机包（含 `flash_tool.py`、`firmware/` 最新二进制与新版 `webapp/`、33 个 3D 卡通素材、24 册离线双语绘本与 100 首经典儿歌/真人童声原唱） |
| `docs/screenshots/` | 800×480 实渲染展示截图 |
| `xiaozhi-zhiban/` | 小智语音助手与 `xwebd` 设备侧集成组件 |
| `zhiban-studio/` | 电脑端 Studio 内容管理平台（可选） |

### 使用 Zig 交叉编译 `zhiban_ui`（ARM32 静态链接）

```bash
cd zhiban-ui
zig cc -target arm-linux-musleabihf -static -Os -s \
  -std=gnu11 -ffunction-sections -fdata-sections -Isrc -Ithird_party \
  -o build/zhiban_ui src/*.c -lm -lpthread -Wl,--gc-sections
```

### 使用 Zig 交叉编译 uClibc 桥接工具 `mp_cli`

```bash
cd zhiban-ui/mp_cli
mkdir -p /tmp/mp_cli_build ../build
zig cc -target arm-linux-gnueabihf -mcpu=cortex_a5 -Os -fno-unwind-tables -fno-asynchronous-unwind-tables -fno-exceptions \
  -shared -nostdlib -Wl,-soname,libc.so.0 -o /tmp/mp_cli_build/libc.so.0 stub_libc.c
zig cc -target arm-linux-gnueabihf -mcpu=cortex_a5 -Os -fno-unwind-tables -fno-asynchronous-unwind-tables -fno-exceptions \
  -shared -nostdlib -Wl,-soname,libdl.so.0 -o /tmp/mp_cli_build/libdl.so.0 stub_dl.c
zig cc -target arm-linux-gnueabihf -mcpu=cortex_a5 -Os -fno-unwind-tables -fno-asynchronous-unwind-tables -fno-exceptions \
  -nostdlib -fno-builtin -fno-stack-protector \
  -Wl,--dynamic-linker=/lib/ld-uClibc.so.0 -Wl,--no-as-needed -Wl,--allow-shlib-undefined -s \
  -o ../build/mp_cli crt_uclibc.S mp_cli.c /tmp/mp_cli_build/libc.so.0 /tmp/mp_cli_build/libdl.so.0
```

### 在 Mac 本地 1:1 渲染 800×480 预览图（免刷真机调试 UI）

```bash
cd zhiban-ui
bash tools/build_preview.sh
ZB_ASSETS_DIR="../智伴1X-小智+ZhibanOS完整刷机包/defaults/udisk/assets" /tmp/pvobj/preview v6
```

---

## 致谢

- 原项目作者：**李明殊**（[howill-tech/zhiban-ui](https://github.com/howill-tech/zhiban-ui)）
- 小智语音集成组件：`xiaozhi-zhiban`（许可说明见 `xiaozhi-zhiban/LICENSE`）
