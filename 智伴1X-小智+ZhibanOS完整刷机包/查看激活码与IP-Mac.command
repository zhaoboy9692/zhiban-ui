#!/bin/bash
cd "$(dirname "$0")"
xattr -d com.apple.quarantine "$PWD/platform-tools/adb" 2>/dev/null || true
export PATH="$PWD/platform-tools:/opt/homebrew/bin:/usr/local/bin:$PATH"

if command -v python3 >/dev/null 2>&1; then
    python3 flash_tool.py codes
else
    echo "[错误] 未检测到 python3，请先安装 Python 3（https://www.python.org/downloads/）。"
fi
echo ""
read -n 1 -s -r -p "按任意键关闭窗口..."
echo ""
