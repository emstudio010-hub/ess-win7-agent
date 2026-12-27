@echo off
setlocal
set "ROOT=%~dp0"
if "%ROOT:~-1%"=="\" set "ROOT=%ROOT:~0,-1%"

echo ==== ess-win7-agent (x86) deploy check ====
echo.

if not exist "%ROOT%\ess-agent.exe" goto :no_agent
if not exist "%ROOT%\ess-elevator.exe" goto :no_elev

if exist "%ROOT%\vendor\NSudo\NSudoLC_x86.exe" goto :nsudo_ok
if exist "%ROOT%\vendor\NSudo\NSudoLC.exe" goto :nsudo_ok
echo [x] NSudo not found. Put NSudoLC_x86.exe into:
echo     %ROOT%\vendor\NSudo\
echo     Download: https://github.com/M2TeamArchived/NSudo/releases
goto :fail

:nsudo_ok
echo [ok] NSudo present

if not exist "%ROOT%\config.toml" if exist "%ROOT%\config.toml.example" copy "%ROOT%\config.toml.example" "%ROOT%\config.toml" >nul
if not exist "%ROOT%\config.toml" goto :no_cfg

findstr /c:"sk-REPLACE-ME" "%ROOT%\config.toml" >nul 2>&1
if not errorlevel 1 goto :placeholder_key

echo [ok] config present
echo.
echo ALL GOOD. Run ess-agent.exe to start.
exit /b 0

:no_agent
echo [x] missing ess-agent.exe
goto :fail
:no_elev
echo [x] missing ess-elevator.exe
goto :fail
:no_cfg
echo [x] missing config.toml
goto :fail
:placeholder_key
echo [x] config.toml api_key is still placeholder, edit it first
goto :fail
:fail
echo.
echo deploy check FAILED
pause
exit /b 1
