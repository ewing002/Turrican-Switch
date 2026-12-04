@echo off
rem Starts the recompiled Turrican Flashback (build\turrican.exe + build\turgame.dll, made with `make gen` + `make`).
rem Game files: exefs\ and romfs\ next to this file. Saves, settings and caches go to user\.
setlocal
rem The OpenGL renderer (runtime/nvn/gl) instead of Vulkan
set "LARECOMP_RENDERER=opengl"
set "ROOT=%~dp0"
if "%ROOT:~-1%"=="\" set "ROOT=%ROOT:~0,-1%"
rem SDL3, shaderc, the C++ runtime: MSYS2 CLANG64's DLLs
set "PATH=C:\msys64\clang64\bin;%PATH%"
set "LARECOMP_DATA_ROOT=%ROOT%\user"
if not exist "%LARECOMP_DATA_ROOT%" mkdir "%LARECOMP_DATA_ROOT%"
if not exist "%ROOT%\build\turrican.exe" (
    echo build\turrican.exe is missing: build it first ^(see README.md^).
    pause
    exit /b 1
)
"%ROOT%\build\turrican.exe" "%ROOT%" 2> "%LARECOMP_DATA_ROOT%\turrican.log"
if errorlevel 1 (
    echo The game stopped with an error. Log: %LARECOMP_DATA_ROOT%\turrican.log
    pause
)
