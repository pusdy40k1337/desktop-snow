@echo off
setlocal
if not exist "%~dp0DesktopSnow.exe" (
  >&2 echo DesktopSnow.exe is missing. Extract the complete portable ZIP first.
  exit /b 1
)
start "" /D "%~dp0." "%~dp0DesktopSnow.exe" %*
exit /b %errorlevel%
