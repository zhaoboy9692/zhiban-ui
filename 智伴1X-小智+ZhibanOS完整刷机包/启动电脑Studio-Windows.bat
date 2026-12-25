@echo off
chcp 65001 >nul
set "ROOT_DIR=%~dp0"
set "EMBED_PY=%ROOT_DIR%runtime\python-win\python.exe"
cd /d "%ROOT_DIR%zhiban-studio"

set /p ROBOT_IP=请输入机器人的局域网 IP（可在机器人「系统设置-手机直连」查看，例如 192.168.1.50）: 
if "%ROBOT_IP%"=="" (
    echo 未输入 IP，已取消。
    pause
    exit /b 1
)
echo 正在启动 ZhibanOS Studio（打开浏览器访问 http://localhost:3001）...
if exist "%EMBED_PY%" (
    "%EMBED_PY%" studio_server.py --robot "%ROBOT_IP%" --port 3001 --ws-port 8765
    goto :done
)
py -3 -c "import sys" >nul 2>nul
if %errorlevel%==0 (
    py -3 studio_server.py --robot "%ROBOT_IP%" --port 3001 --ws-port 8765
    goto :done
)
python -c "import sys; raise SystemExit(0 if sys.version_info[0]>=3 else 1)" >nul 2>nul
if %errorlevel%==0 (
    python studio_server.py --robot "%ROBOT_IP%" --port 3001 --ws-port 8765
    goto :done
)
echo [错误] 未检测到可用的 Python 3 运行环境！
:done
echo.
pause
