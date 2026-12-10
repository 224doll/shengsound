@echo off
chcp 936 >nul
setlocal EnableExtensions
cd /d "%~dp0"
title ShengSound 构建

echo 正在构建 ARM64 版本（如果只是想在 x64 上调试界面，用 -Arch x64）...
echo.
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0build.ps1" %*
echo.
if errorlevel 1 (
    echo [失败] 构建没有成功，请检查上面的报错。
) else (
    echo [成功] 产物在 out\ 目录：ShengSoundApo.dll / ShengSoundUI.exe / ShengSoundSelfTest.exe
    echo        接下来双击「安装.bat」即可。
)
echo.
pause >nul
