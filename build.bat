@echo off
rem Build Bitcoin Wallet Watcher (native C++/Win32).
rem
rem Usage:
rem   build.bat                 Build dist\BtcWalletWatcher.exe
rem   build.bat tests           Also compile build\test_core.exe
rem   build.bat tests run       Compile and run the core tests
rem   build.bat tests run live  Also run read-only live API checks
rem   build.bat clean           Remove object files and executables first
rem
rem PowerShell-style switches (-Tests, -RunTests, -Live, -Clean) also work.
setlocal EnableExtensions

set "PS_ARGS="
:parse
if "%~1"=="" goto run
set "ARG=%~1"
if /I "%ARG%"=="clean" (
    set "PS_ARGS=%PS_ARGS% -Clean"
) else if /I "%ARG%"=="tests" (
    set "PS_ARGS=%PS_ARGS% -Tests"
) else if /I "%ARG%"=="test" (
    set "PS_ARGS=%PS_ARGS% -Tests"
) else if /I "%ARG%"=="run" (
    set "PS_ARGS=%PS_ARGS% -RunTests"
) else if /I "%ARG%"=="runtests" (
    set "PS_ARGS=%PS_ARGS% -RunTests"
) else if /I "%ARG%"=="live" (
    set "PS_ARGS=%PS_ARGS% -Live"
) else if /I "%ARG%"=="release" (
    rem default target; nothing to add
) else (
    set "PS_ARGS=%PS_ARGS% %ARG%"
)
shift
goto parse

:run
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0build.ps1"%PS_ARGS%
exit /b %ERRORLEVEL%
