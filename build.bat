@echo off
setlocal enabledelayedexpansion
pushd "%~dp0"

if "%GXX%"=="" set GXX=C:\Program Files (x86)\Dev-Cpp\MinGW64\bin\g++.exe
if "%GCC%"=="" set GCC=C:\Program Files (x86)\Dev-Cpp\MinGW64\bin\gcc.exe
if "%WINDRES%"=="" set WINDRES=C:\Program Files (x86)\Dev-Cpp\MinGW64\bin\windres.exe

if not exist build mkdir build
if not exist dist mkdir dist

if not exist res\claude-logo.png (
  echo Missing res\claude-logo.png
  echo Run: powershell -File tools\extract-logo.ps1 -MsixPath ^<official Claude MSIX^>
  exit /b 1
)
if not exist res\app.ico (
  powershell -NoProfile -ExecutionPolicy Bypass -File tools\make-icon.ps1 || exit /b 1
)

echo [1/4] Compiling resources...
"%WINDRES%" --preprocessor "%~dp0tools\rc-cpp-wrap.bat" -Ires -O coff -o build\app.res res\app.rc || exit /b 1

echo [2/4] Compiling miniz...
"%GCC%" -O2 -DMINIZ_STATIC_DEFINE -Isrc\vendor -c src\vendor\miniz.c -o build\miniz.o || exit /b 1
"%GCC%" -O2 -DMINIZ_STATIC_DEFINE -Isrc\vendor -c src\vendor\miniz_tdef.c -o build\miniz_tdef.o || exit /b 1
"%GCC%" -O2 -DMINIZ_STATIC_DEFINE -Isrc\vendor -c src\vendor\miniz_tinfl.c -o build\miniz_tinfl.o || exit /b 1
"%GCC%" -O2 -DMINIZ_STATIC_DEFINE -Isrc\vendor -c src\vendor\miniz_zip.c -o build\miniz_zip.o || exit /b 1

set CFLAGS=-std=c++11 -O2 -DWIN32_LEAN_AND_MEAN -DUNICODE -D_UNICODE -D_WIN32_WINNT=0x0601 -Isrc -Isrc\vendor
set LDFLAGS=-static -static-libgcc -static-libstdc++ -ld2d1 -ldwrite -ldwmapi -lwinhttp -lbcrypt -lcrypt32 -lwindowscodecs -lshlwapi -lshell32 -lole32 -loleaut32 -luuid -ladvapi32 -luser32 -lgdi32 -lwinpthread
set MINIZ=build\miniz.o build\miniz_tdef.o build\miniz_tinfl.o build\miniz_zip.o

echo [3/4] Linking GUI installer...
"%GXX%" %CFLAGS% -municode -mwindows -s src\common.cpp src\hash.cpp src\net.cpp src\archive.cpp src\appx.cpp src\agent.cpp src\installer.cpp src\ui.cpp src\main.cpp %MINIZ% build\app.res %LDFLAGS% -o dist\ClaudeDesktopInstaller.exe || exit /b 1

echo [4/4] Linking console test harness...
"%GXX%" %CFLAGS% -municode -mconsole -s src\common.cpp src\hash.cpp src\net.cpp src\archive.cpp src\appx.cpp src\agent.cpp src\installer.cpp tools\cli.cpp %MINIZ% -static -static-libgcc -static-libstdc++ -lwinhttp -lbcrypt -lcrypt32 -lshlwapi -lshell32 -lole32 -loleaut32 -luuid -ladvapi32 -luser32 -lgdi32 -lwinpthread -o build\cli.exe || exit /b 1

echo.
echo Build OK:
echo   dist\ClaudeDesktopInstaller.exe
echo   build\cli.exe
popd
endlocal
