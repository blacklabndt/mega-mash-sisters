@echo off
rem The bundle has its own Python beside the project. It does not use the packages of another Python.
set "OWN=%~dp0..\..\..\python\pythonw.exe"
if exist "%OWN%" (
  set PYTHONNOUSERSITE=1
  start "" "%OWN%" "%~dp0app.py"
  exit /b 0
)
where pythonw >nul 2>nul
if errorlevel 1 (
  echo Python was not found. Install Python 3.12 or later and try again.
  pause
  exit /b 1
)
start "" pythonw "%~dp0app.py"
