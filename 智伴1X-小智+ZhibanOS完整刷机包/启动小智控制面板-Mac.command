#!/bin/bash
ROOT_DIR="$(cd "$(dirname "$0")" && pwd)"
xattr -d com.apple.quarantine "$ROOT_DIR/platform-tools/adb" 2>/dev/null || true
export PATH="$ROOT_DIR/platform-tools:/opt/homebrew/bin:/usr/local/bin:$PATH"
cd "$ROOT_DIR/xiaozhi-zhiban/panel"

echo "正在启动小智控制面板（浏览器将自动打开 http://localhost:3000）..."
echo "提示：按 Ctrl+C 或直接关闭窗口即可退出。"
if command -v python3 >/dev/null 2>&1; then
    python3 control_panel.py
else
    echo "[错误] 未检测到 python3，请先安装 Python 3（https://www.python.org/downloads/）。"
fi
echo ""
read -n 1 -s -r -p "按任意键关闭窗口..."
echo ""
