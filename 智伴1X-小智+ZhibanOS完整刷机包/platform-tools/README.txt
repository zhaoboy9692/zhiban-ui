本目录已完整内置 Windows 与 macOS 官方 ADB 工具（Android platform-tools），开箱即用，无需自行下载或配置系统环境变量！

【已内置文件清单】
- Windows：`adb.exe`、`AdbWinApi.dll`、`AdbWinUsbApi.dll`
- macOS：`adb`（Universal 通用架构，同时原生支持 Apple Silicon M 系列与 Intel Mac）

【使用说明】
1. 保持本目录文件完整，直接回到上一级目录双击「一键刷机-Windows.bat」或「一键刷机-Mac.command」，工具会自动优先调用本目录内置的 ADB。
2. macOS 提示：如通过浏览器下载刷机包后系统拦截内置 adb，`.command` 脚本会自动尝试移除隔离属性；如仍被系统提示，请在「系统设置 → 隐私与安全性」中点击「仍要允许」。
3. Windows 7 用户注意：本目录内置为新版 platform-tools（适配 Win10 / Win11）；若在 Windows 7 上无法启动 `adb.exe`，请自行下载 platform-tools 34.0.4 及以下版本覆盖本目录，并优先使用电脑主板后置 USB 2.0 接口。
4. 若本目录文件被杀毒软件误删，可重新解压刷机包，或从 Google 官方重新下载放回本目录：
   - Windows：https://dl.google.com/android/repository/platform-tools-latest-windows.zip
   - macOS：  https://dl.google.com/android/repository/platform-tools-latest-darwin.zip
