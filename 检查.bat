@echo off
chcp 936 >nul
setlocal EnableExtensions
cd /d "%~dp0"
title ShengSound 状态检查

net session >nul 2>&1
if not "%errorlevel%"=="0" (
    echo [提示] 需要管理员权限，正在请求提升...
    powershell -NoProfile -ExecutionPolicy Bypass -Command "Start-Process -FilePath '%~f0' -Verb RunAs"
    exit /b
)

echo 请先播放一段声音，再按任意键开始检查...
pause >nul
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0installer\Verify-ShengSound.ps1"
echo.
echo 检查结束。按任意键关闭窗口。
pause >nul
