@echo off
setlocal
set "REDIST=%~dp0vc_redist.x64.exe"
if not exist "%REDIST%" (
    echo vc_redist.x64.exe not found. Using the Visual C++ runtime DLLs bundled with the server.
    exit /b 0
)
"%REDIST%" /install /quiet /norestart
set "RC=%ERRORLEVEL%"
if "%RC%"=="0" exit /b 0
if "%RC%"=="1638" exit /b 0
if "%RC%"=="3010" exit /b 0
echo vc_redist.x64.exe failed with exit code %RC%.
exit /b %RC%
