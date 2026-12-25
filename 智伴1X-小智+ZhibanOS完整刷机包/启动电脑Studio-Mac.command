#!/bin/bash
ROOT_DIR="$(cd "$(dirname "$0")" && pwd)"
xattr -d com.apple.quarantine "$ROOT_DIR/platform-tools/adb" 2>/dev/null || true
export PATH="$ROOT_DIR/platform-tools:/opt/homebrew/bin:/usr/local/bin:$PATH"
cd "$ROOT_DIR/zhiban-studio"

if ! command -v python3 >/dev/null 2>&1; then
    echo "[错误] 未检测到 python3，请先安装 Python 3（https://www.python.org/downloads/）。"
    echo ""
    read -n 1 -s -r -p "按任意键关闭窗口..."
    echo ""
    exit 1
fi

read -r -p "请输入机器人的局域网 IP（可在机器人「系统设置-手机直连」查看，如 192.168.1.50）: " ROBOT_IP
if [ -z "$ROBOT_IP" ]; then
    echo "未输入 IP，已取消。"
    echo ""
    read -n 1 -s -r -p "按任意键关闭窗口..."
    echo ""
    exit 1
fi
echo "正在启动 ZhibanOS Studio（打开浏览器访问 http://localhost:3001）..."
python3 studio_server.py --robot "$ROBOT_IP" --port 3001 --ws-port 8765
echo ""
read -n 1 -s -r -p "按任意键关闭窗口..."
echo ""
