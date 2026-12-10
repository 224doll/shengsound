@echo off
chcp 936 >nul
setlocal EnableExtensions
cd /d "%~dp0"
title ShengSound 安装

net session >nul 2>&1
if not "%errorlevel%"=="0" (
    echo [提示] 需要管理员权限，正在请求提升...
    powershell -NoProfile -ExecutionPolicy Bypass -Command "Start-Process -FilePath '%~f0' -Verb RunAs"
    exit /b
)

if not exist "out\ShengSoundApo.dll" (
    echo [1/2] 没找到编译产物 out\ShengSoundApo.dll，先自动构建...
    powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0build.ps1"
    if errorlevel 1 (
        echo.
        echo [失败] 构建没有成功。
        echo        请确认已安装 Visual Studio 2022（使用 C++ 的桌面开发 + ARM64 生成工具）和 CMake，
        echo        装好后再双击本文件；或手动运行：
        echo            powershell -ExecutionPolicy Bypass -File build.ps1
        echo.
        pause
        exit /b 1
    )
)

echo.
echo [2/2] 安装 ShengSound 到音频端点...
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0installer\Install-ShengSound.ps1" %*
echo.
echo 安装结束。按任意键关闭窗口。
pause >nul
