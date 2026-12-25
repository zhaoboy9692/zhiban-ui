@echo off
chcp 65001 >nul
cd /d "%~dp0zhiban-studio"
set "PATH=%~dp0platform-tools;%PATH%"

set "PY_CMD="
py -3 -c "import sys" >nul 2>nul
if not errorlevel 1 set "PY_CMD=py -3"
if defined PY_CMD goto :ask_ip

python -c "import sys; raise SystemExit(0 if sys.version_info[0]>=3 else 1)" >nul 2>nul
if not errorlevel 1 set "PY_CMD=python"
if defined PY_CMD goto :ask_ip

echo [错误] 未检测到可用的 Python 3！
echo 请先从 https://www.python.org/downloads/ 下载安装 Python 3（安装时务必勾选 Add Python to PATH）。
echo.
pause
exit /b 1

:ask_ip
set /p ROBOT_IP=请输入机器人的局域网 IP（可在机器人「系统设置-手机直连」查看，例如 192.168.1.50）: 
if "%ROBOT_IP%"=="" (
    echo 未输入 IP，已取消。
    echo.
    pause
    exit /b 1
)
echo 正在启动 ZhibanOS Studio（打开浏览器访问 http://localhost:3001）...
%PY_CMD% studio_server.py --robot "%ROBOT_IP%" --port 3001 --ws-port 8765
echo.
pause
