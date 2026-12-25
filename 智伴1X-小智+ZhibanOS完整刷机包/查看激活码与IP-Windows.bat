@echo off
chcp 65001 >nul
cd /d "%~dp0"
set "PATH=%~dp0platform-tools;%PATH%"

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
%PY_CMD% flash_tool.py codes
echo.
pause
