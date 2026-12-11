@echo off
setlocal
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0ASSEMBLE_PORTABLE_EXE.ps1" %*
set "RESULT=%ERRORLEVEL%"
exit /b %RESULT%
