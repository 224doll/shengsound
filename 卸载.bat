@echo off
chcp 936 >nul
setlocal EnableExtensions
cd /d "%~dp0"
title ShengSound 卸载

net session >nul 2>&1
if not "%errorlevel%"=="0" (
    echo [提示] 需要管理员权限，正在请求提升...
    powershell -NoProfile -ExecutionPolicy Bypass -Command "Start-Process -FilePath '%~f0' -Verb RunAs"
    exit /b
)

powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0installer\Uninstall-ShengSound.ps1" %*
echo.
echo 卸载结束。按任意键关闭窗口。
pause >nul
