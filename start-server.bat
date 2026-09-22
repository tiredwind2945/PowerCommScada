@echo off
setlocal

cd /d "%~dp0"

powershell.exe -NoLogo -NoProfile -ExecutionPolicy Bypass -File "%~dp0packaging\start-local-server.ps1"
set "POWERCOMMSCADA_EXIT_CODE=%ERRORLEVEL%"

if not "%POWERCOMMSCADA_EXIT_CODE%"=="0" (
    echo.
    echo [PowerCommSCADA] Server failed to start or stopped unexpectedly. Exit code: %POWERCOMMSCADA_EXIT_CODE%
)

echo.
echo Press any key to close this window...
pause >nul
exit /b %POWERCOMMSCADA_EXIT_CODE%
