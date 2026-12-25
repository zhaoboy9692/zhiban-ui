@echo off
chcp 65001 >nul
cd /d "%~dp0xiaozhi-zhiban\panel"
set "PATH=%~dp0platform-tools;%PATH%"

echo 正在启动小智控制面板（浏览器将自动打开 http://localhost:3000）...
echo 提示：配置完成后直接关闭此窗口即可退出。

set "PY_CMD="
py -3 -c "import sys" >nul 2>nul
if not errorlevel 1 set "PY_CMD=py -3"
if defined PY_CMD goto :run

python -c "import sys; raise SystemExit(0 if sys.version_info[0]>=3 else 1)" >nul 2>nul
if not errorlevel 1 set "PY_CMD=python"
if defined PY_CMD goto :run

echo [错误] 未检测到可用的 Python 3！
echo 请先从 https://www.python.org/downloads/ 下载安装 Python 3（安装时务必勾选 Add Python to PATH）。
echo.
pause
exit /b 1

:run
%PY_CMD% control_panel.py
echo.
pause
