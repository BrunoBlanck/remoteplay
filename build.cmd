@echo off
rem Compila o remoteplay com o MSYS2 MinGW-w64 (gcc + cmake + ninja).
rem Uso: build.cmd            (Release)
rem      build.cmd debug      (Debug)
setlocal
set "MSYS2_MINGW=C:\msys64\mingw64\bin"
if not exist "%MSYS2_MINGW%\gcc.exe" (
  echo [ERRO] Nao achei o gcc em %MSYS2_MINGW%. Instale o MSYS2 + pacote mingw-w64-x86_64-toolchain.
  exit /b 1
)
rem O mingw64\bin precisa vir PRIMEIRO no PATH (senao o gcc pega DLLs erradas e falha).
set "PATH=%MSYS2_MINGW%;%PATH%"

set "TYPE=Release"
if /I "%1"=="debug" set "TYPE=Debug"

cmake -S "%~dp0." -B "%~dp0build" -G Ninja -DCMAKE_BUILD_TYPE=%TYPE% || exit /b 1
cmake --build "%~dp0build" || exit /b 1
echo.
echo OK: %~dp0build\remoteplay.exe
