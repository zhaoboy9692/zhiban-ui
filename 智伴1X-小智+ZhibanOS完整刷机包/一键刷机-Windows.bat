@echo off
chcp 65001 >nul
cd /d "%~dp0"
set "PATH=%~dp0platform-tools;%PATH%"
set "EMBED_PY=%~dp0runtime\python-win\python.exe"

if exist "%EMBED_PY%" (
    "%EMBED_PY%" flash_tool.py
    goto :done
)
py -3 -c "import sys" >nul 2>nul
if %errorlevel%==0 (
    py -3 flash_tool.py
    goto :done
)
python -c "import sys; raise SystemExit(0 if sys.version_info[0]>=3 else 1)" >nul 2>nul
if %errorlevel%==0 (
    python flash_tool.py
    goto :done
)
echo [错误] 未检测到可用的 Python 3 运行环境！
echo 请确认解压完整（包含 runtime\python-win 文件夹），或安装 Python 3。
:done
echo.
pause
