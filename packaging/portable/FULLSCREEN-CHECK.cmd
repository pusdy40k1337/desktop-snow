@echo off
setlocal
if not exist "%~dp0DesktopSnow.exe" (
  >&2 echo DesktopSnow.exe is missing. Extract the complete portable ZIP first.
  exit /b 1
)
echo Open and close a fullscreen window while Desktop Snow is running.
echo Output will be saved next to this script as FULLSCREEN-CHECK-log.txt.
start "" /wait /D "%~dp0." "%~dp0DesktopSnow.exe" --instance portable-fullscreen-check --no-persist --diagnostics --quit-after 30 --log "%~dp0FULLSCREEN-CHECK-log.txt" %*
exit /b %errorlevel%
