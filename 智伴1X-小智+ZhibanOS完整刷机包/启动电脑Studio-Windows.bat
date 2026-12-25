@echo off
chcp 65001 >nul
cd /d "%~dp0zhiban-studio"
set /p ROBOT_IP=请输入机器人的局域网 IP（可在机器人「系统设置-手机直连」查看，例如 192.168.1.50）: 
if "%ROBOT_IP%"=="" (
    echo 未输入 IP，已取消。
    pause
    exit /b 1
)
echo 正在启动 ZhibanOS Studio（打开浏览器访问 http://localhost:3001）...
where python >nul 2>nul
if %errorlevel%==0 (
    python studio_server.py --robot %ROBOT_IP% --port 3001 --ws-port 8765
) else (
    py -3 studio_server.py --robot %ROBOT_IP% --port 3001 --ws-port 8765
)
echo.
pause
