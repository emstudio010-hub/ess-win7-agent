@echo off
setlocal
rem usage: build.bat [x86|x64|all]
set "WHAT=x64"
if /i "%~1"=="x86" set "WHAT=x86"
if /i "%~1"=="x64" set "WHAT=x64"
if /i "%~1"=="all" set "WHAT=all"

if /i "%WHAT%"=="all" (
  call "%~f0" x64
  if errorlevel 1 exit /b 1
  call "%~f0" x86
  exit /b %errorlevel%
)

set "ARCH=%WHAT%"
set "ROOT=%~dp0"
if "%ROOT:~-1%"=="\" set "ROOT=%ROOT:~0,-1%"

set "VCVARS="
set "VCBASE=C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build"
if /i "%ARCH%"=="x86" (
  for %%P in (
    "%VCBASE%\vcvars32.bat"
    "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars32.bat"
    "C:\Program Files\Microsoft Visual Studio\2022\Professional\VC\Auxiliary\Build\vcvars32.bat"
    "C:\Program Files (x86)\Microsoft Visual Studio\2019\Community\VC\Auxiliary\Build\vcvars32.bat"
  ) do if exist %%P set "VCVARS=%%~P"
) else (
  for %%P in (
    "%VCBASE%\vcvars64.bat"
    "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat"
    "C:\Program Files\Microsoft Visual Studio\2022\Professional\VC\Auxiliary\Build\vcvars64.bat"
    "C:\Program Files (x86)\Microsoft Visual Studio\2019\Community\VC\Auxiliary\Build\vcvars64.bat"
  ) do if exist %%P set "VCVARS=%%~P"
)
if "%VCVARS%"=="" (echo [build] no vcvars for %ARCH% & exit /b 1)

call "%VCVARS%" >nul
if errorlevel 1 exit /b 1

set "OUT=%ROOT%"
if /i "%ARCH%"=="x86" set "OUT=%ROOT%\dist\x86"

set "CFLAGS=/nologo /O2 /MT /GS- /utf-8 /EHsc /W3 /D_CRT_SECURE_NO_WARNINGS"
set "LFLAGS=/nologo /SUBSYSTEM:CONSOLE,6.01 /DYNAMICBASE /NXCOMPAT"

echo [build:%ARCH%] ess-elevator.exe
cl %CFLAGS% /Fe:"%OUT%\ess-elevator.exe" "%ROOT%\elevator\main.cpp" /link %LFLAGS%
if errorlevel 1 exit /b 1

echo [build:%ARCH%] ess-agent.exe
cl %CFLAGS% /Fe:"%OUT%\ess-agent.exe" "%ROOT%\src\main.cpp" "%ROOT%\src\elevator_client.cpp" "%ROOT%\src\http.cpp" "%ROOT%\src\agent.cpp" /link %LFLAGS%
if errorlevel 1 exit /b 1

echo [build:%ARCH%] done -> %OUT%
dir /b "%OUT%\*.exe"
endlocal
