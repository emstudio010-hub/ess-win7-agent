@echo off
setlocal
set "ROOT=%~dp0"
if "%ROOT:~-1%"=="\" set "ROOT=%ROOT:~0,-1%"

set "VCVARS="
for %%P in (
  "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat"
  "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat"
  "C:\Program Files\Microsoft Visual Studio\2022\Professional\VC\Auxiliary\Build\vcvars64.bat"
  "C:\Program Files (x86)\Microsoft Visual Studio\2019\Community\VC\Auxiliary\Build\vcvars64.bat"
) do if exist %%P set "VCVARS=%%~P"
if "%VCVARS%"=="" (echo [build] ??? vcvars64.bat & exit /b 1)

call "%VCVARS%" >nul
if errorlevel 1 exit /b 1

set "CFLAGS=/nologo /O2 /MT /GS- /utf-8 /EHsc /W3 /D_CRT_SECURE_NO_WARNINGS"
set "LFLAGS=/nologo /SUBSYSTEM:CONSOLE,6.01 /DYNAMICBASE /NXCOMPAT"

echo [build] ess-elevator.exe
cl %CFLAGS% /Fe:"%ROOT%\ess-elevator.exe" "%ROOT%\elevator\main.cpp" /link %LFLAGS%
if errorlevel 1 exit /b 1

echo [build] ess-agent.exe
cl %CFLAGS% /Fe:"%ROOT%\ess-agent.exe" "%ROOT%\src\main.cpp" "%ROOT%\src\elevator_client.cpp" "%ROOT%\src\http.cpp" "%ROOT%\src\agent.cpp" /link %LFLAGS%
if errorlevel 1 exit /b 1

echo [build] done
dir /b "%ROOT%\*.exe"
endlocal
