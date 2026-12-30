@echo off
setlocal
set "DESTDIR=%LOCALAPPDATA%\DxfDwgThumb"
set "DEST=%DESTDIR%\DxfDwgThumb.dll"

taskkill /f /im prevhost.exe >nul 2>&1
ping -n 2 127.0.0.1 >nul

if exist "%DEST%" (
  "%SystemRoot%\System32\regsvr32.exe" /s /u "%DEST%"
  if errorlevel 1 (
    echo [ERROR] regsvr32 /u failed.
    goto :fail
  )
) else (
  echo [WARN] Installed DLL not found; removing per-user registry entries.
  reg delete "HKCU\Software\Classes\CLSID\{5DA52D20-C3B3-4BB5-8B04-AFF5C17FE315}" /f >nul 2>&1
  reg delete "HKCU\Software\Classes\.dxf\ShellEx\{E357FCCD-A995-4576-B01F-234630154E96}" /f >nul 2>&1
  reg delete "HKCU\Software\Classes\.dwg\ShellEx\{E357FCCD-A995-4576-B01F-234630154E96}" /f >nul 2>&1
  reg delete "HKCU\Software\Classes\.stl\ShellEx\{E357FCCD-A995-4576-B01F-234630154E96}" /f >nul 2>&1
  reg delete "HKCU\Software\Classes\.step\ShellEx\{E357FCCD-A995-4576-B01F-234630154E96}" /f >nul 2>&1
  reg delete "HKCU\Software\Classes\.stp\ShellEx\{E357FCCD-A995-4576-B01F-234630154E96}" /f >nul 2>&1
  reg delete "HKCU\Software\DxfDwgThumb" /f >nul 2>&1
)

ping -n 2 127.0.0.1 >nul
rmdir /s /q "%DESTDIR%" >nul 2>&1
echo Uninstalled. Press F5 in open folder windows to refresh.
if /i not "%~1"=="--quiet" pause
exit /b 0

:fail
if /i not "%~1"=="--quiet" pause
exit /b 1