@echo off
chcp 65001 >nul
set "ROOT_DIR=%~dp0"
set "PATH=%ROOT_DIR%platform-tools;%PATH%"
set "EMBED_PY=%ROOT_DIR%runtime\python-win\python.exe"
cd /d "%ROOT_DIR%xiaozhi-zhiban\panel"

echo 正在启动小智控制面板（浏览器将自动打开 http://localhost:3000）...
echo 提示：配置完成后直接关闭此窗口即可退出。
if exist "%EMBED_PY%" (
    "%EMBED_PY%" control_panel.py
    goto :done
)
py -3 -c "import sys" >nul 2>nul
if %errorlevel%==0 (
    py -3 control_panel.py
    goto :done
)
python -c "import sys; raise SystemExit(0 if sys.version_info[0]>=3 else 1)" >nul 2>nul
if %errorlevel%==0 (
    python control_panel.py
    goto :done
)
echo [错误] 未检测到可用的 Python 3 运行环境！
:done
echo.
pause
