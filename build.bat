@echo off
setlocal EnableExtensions
if /i "%~1"=="all" (
  call "%~f0" x86 || exit /b 1
  call "%~f0" x64 || exit /b 1
  exit /b 0
)
set "ARCH=x86"
if /i "%~1"=="x64" set "ARCH=x64"
set "ROOT=%~dp0"
set "OUT=%ROOT%build\%ARCH%"
for /f "usebackq tokens=*" %%I in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS=%%I"
if not defined VS (echo Visual C++ not found & exit /b 1)
call "%VS%\VC\Auxiliary\Build\vcvarsall.bat" %ARCH% >nul || exit /b 1
if not exist "%OUT%" mkdir "%OUT%"
pushd "%OUT%" || exit /b 1
set "CF=/nologo /std:c++17 /utf-8 /O2 /MT /GS /EHsc /W4 /DUNICODE /D_UNICODE /DNOMINMAX /D_WIN32_WINNT=0x0601 /DWINVER=0x0601 /D_CRT_SECURE_NO_WARNINGS"
cl %CF% /c "%ROOT%src\agent.cpp" "%ROOT%src\tools.cpp" "%ROOT%src\http.cpp" || exit /b 1
cl %CF% /Fe:ess-agent.exe "%ROOT%src\main.cpp" agent.obj tools.obj http.obj /link /SUBSYSTEM:WINDOWS,6.01 /DYNAMICBASE /NXCOMPAT || exit /b 1
cl %CF% /DESS_CLI /Fe:ess-cli.exe "%ROOT%src\main.cpp" agent.obj tools.obj http.obj /link /SUBSYSTEM:CONSOLE,6.01 /DYNAMICBASE /NXCOMPAT || exit /b 1
if /i "%ESS_TESTS%"=="1" (
  cl %CF% /Fe:tools-test.exe "%ROOT%tests\tools_test.cpp" tools.obj /link /SUBSYSTEM:CONSOLE,6.01 /DYNAMICBASE /NXCOMPAT || exit /b 1
  tools-test.exe || exit /b 1
)
if not exist config.toml copy /y "%ROOT%config.toml.example" config.toml >nul
popd
echo [OK] %OUT%
exit /b 0
