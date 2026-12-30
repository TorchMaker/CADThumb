@echo off
setlocal
set "SRC=%~dp0DxfDwgThumb.dll"
set "DESTDIR=%LOCALAPPDATA%\DxfDwgThumb"
set "DEST=%DESTDIR%\DxfDwgThumb.dll"

if not exist "%SRC%" (
  echo [ERROR] DxfDwgThumb.dll not found next to install.bat.
  goto :fail
)

taskkill /f /im prevhost.exe >nul 2>&1
ping -n 2 127.0.0.1 >nul

if not exist "%DESTDIR%" mkdir "%DESTDIR%" >nul 2>&1
copy /y "%SRC%" "%DEST%" >nul
if errorlevel 1 (
  echo [ERROR] Could not copy DxfDwgThumb.dll to "%DEST%".
  echo Close any open thumbnail process and run install.bat again.
  goto :fail
)

"%SystemRoot%\System32\regsvr32.exe" /s "%DEST%"
if errorlevel 1 (
  echo [ERROR] regsvr32 failed. The thumbnail handler was not registered.
  goto :fail
)

rem The shell reloads .dxf/.dwg/.stl/.step/.stp associations via SHChangeNotify from the DLL.
ping -n 2 127.0.0.1 >nul
echo Installed: %DEST%
echo Open a folder with .dxf/.dwg/.stl/.step/.stp files. If a folder was already open, press F5.
if /i not "%~1"=="--quiet" pause
exit /b 0

:fail
if /i not "%~1"=="--quiet" pause
exit /b 1