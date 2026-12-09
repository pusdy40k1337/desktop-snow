@echo off
setlocal
if not exist "%~dp0DesktopSnow.exe" (
  >&2 echo DesktopSnow.exe is missing. Extract the complete portable ZIP first.
  exit /b 1
)
echo Running a short offline Desktop Snow smoke test...
start "" /wait /D "%~dp0." "%~dp0DesktopSnow.exe" --instance portable-test --no-persist --quit-after 5 --log "%~dp0TEST-log.txt"
set "SNOW_RESULT=%errorlevel%"
if not "%SNOW_RESULT%"=="0" >&2 echo Desktop Snow failed to launch or close. See TEST-log.txt.
exit /b %SNOW_RESULT%
