# 构建 ShengSound（默认 ARM64）
#
# 用法：
#   powershell -ExecutionPolicy Bypass -File build.ps1
#   powershell -ExecutionPolicy Bypass -File build.ps1 -Arch x64
#   powershell -ExecutionPolicy Bypass -File build.ps1 -Configuration Debug
#
# 需要：Visual Studio（含"使用 C++ 的桌面开发" + ARM64 生成工具）与 CMake。
param(
    [ValidateSet('ARM64', 'x64')]
    [string]$Arch = 'ARM64',
    [ValidateSet('Release', 'Debug')]
    [string]$Configuration = 'Release'
)

$ErrorActionPreference = 'Stop'

# 不依赖 $PSScriptRoot（双击/右键运行 ps1 时它可能是空的）
$ScriptRoot = if ($PSScriptRoot) { $PSScriptRoot }
              elseif ($MyInvocation.MyCommand.Path) { Split-Path -Parent $MyInvocation.MyCommand.Path }
              else { (Get-Location).Path }

trap {
    Write-Host ''
    Write-Host '================ 构建失败 ================' -ForegroundColor Red
    Write-Host ("错误：{0}" -f $_.Exception.Message) -ForegroundColor Red
    if ($_.InvocationInfo) {
        Write-Host ("位置：{0}" -f $_.InvocationInfo.PositionMessage) -ForegroundColor DarkYellow
    }
    Write-Host '==========================================' -ForegroundColor Red
    Write-Host ''
    Write-Host '常见原因：' -ForegroundColor Yellow
    Write-Host '  1. 没有安装 Visual Studio 的「使用 C++ 的桌面开发」工作负载'
    Write-Host '  2. 没有勾选「单个组件 → MSVC v143/v145 C++ ARM64/ARM64EC 生成工具」'
    Write-Host '  3. 装完 VS 后没有重开命令行窗口（PATH 还是旧的）'
    Write-Host '  4. 没有装 CMake'
    Write-Host ''
    Write-Host '自检命令（把输出发我即可）：' -ForegroundColor Yellow
    Write-Host '  Get-ChildItem "C:\Program Files\Microsoft Visual Studio","C:\Program Files (x86)\Microsoft Visual Studio" -ErrorAction SilentlyContinue | Select FullName'
    Write-Host '  Get-Command cmake.exe -ErrorAction SilentlyContinue | Select Source'
    Write-Host ''
    exit 1
}

# ---------------------------------------------------------------------------
# 找 CMake：PATH -> VS 自带 -> 常见安装位置
# ---------------------------------------------------------------------------
function Find-CMake {
    $cmd = Get-Command cmake.exe -ErrorAction SilentlyContinue
    if ($cmd -and $cmd.Source) { return $cmd.Source }

    $vswhereCandidates = @()
    foreach ($base in @($env:ProgramFiles, ${env:ProgramFiles(x86)})) {
        if ($base) { $vswhereCandidates += (Join-Path $base 'Microsoft Visual Studio\Installer\vswhere.exe') }
    }
    $vswhere = $vswhereCandidates | Where-Object { $_ -and (Test-Path $_) } | Select-Object -First 1
    if ($vswhere) {
        $installs = & $vswhere -latest -products * -property installationPath 2>$null
        foreach ($vs in @($installs)) {
            if (-not $vs) { continue }
            $p = Join-Path $vs 'Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe'
            if (Test-Path $p) { return $p }
        }
    }

    foreach ($base in @($env:ProgramFiles, ${env:ProgramFiles(x86)})) {
        if (-not $base) { continue }
        $p = Join-Path $base 'CMake\bin\cmake.exe'
        if (Test-Path $p) { return $p }
    }
    throw '找不到 cmake.exe：请安装 CMake，或在 VS Installer 里勾选「适用于 Windows 的 C++ CMake 工具」'
}

function Get-PeArch([string]$path) {
    $bytes = [IO.File]::ReadAllBytes($path)
    $pe = [BitConverter]::ToInt32($bytes, 0x3C)
    $machine = [BitConverter]::ToUInt16($bytes, $pe + 4)
    switch ($machine) {
        0xAA64 { 'ARM64' }
        0x8664 { 'x64' }
        0x014C { 'x86' }
        default { '0x{0:X}' -f $machine }
    }
}

$cmake = Find-CMake
Write-Host "CMake : $cmake"
Write-Host "源码  : $ScriptRoot"
Write-Host "目标  : $Arch / $Configuration"

$buildDir = Join-Path $ScriptRoot "build-$Arch"

Write-Host "`n==> 配置" -ForegroundColor Cyan
& $cmake -S $ScriptRoot -B $buildDir -A $Arch -DCMAKE_BUILD_TYPE=$Configuration
if ($LASTEXITCODE -ne 0) { throw 'CMake 配置失败（多半是缺少 ARM64 生成工具或 Windows SDK）' }

Write-Host "`n==> 构建" -ForegroundColor Cyan
& $cmake --build $buildDir --config $Configuration --parallel
if ($LASTEXITCODE -ne 0) { throw '编译或链接失败（看上面的报错行）' }

$out = Join-Path $ScriptRoot 'out'
New-Item -ItemType Directory -Force -Path $out | Out-Null
$src = Join-Path $buildDir $Configuration
foreach ($name in @('ShengSoundApo.dll', 'ShengSoundUI.exe', 'ShengSoundSelfTest.exe')) {
    $p = Join-Path $src $name
    if (Test-Path $p) {
        Copy-Item $p (Join-Path $out $name) -Force
        if ($name -like '*.dll') {
            $arch = Get-PeArch (Join-Path $out $name)
            $color = if ($arch -eq $Arch) { 'Green' } else { 'Red' }
            Write-Host ("    {0}  {1}" -f $name, $arch) -ForegroundColor $color
            if ($arch -ne $Arch) { throw "产物架构是 $arch，不是 $Arch，装上去 audiodg 会加载失败" }
        } else {
            Write-Host "    $name"
        }
    } else {
        Write-Host "    [跳过] $name 未生成" -ForegroundColor Yellow
    }
}

Write-Host "`n产物目录: $out" -ForegroundColor Green
Write-Host '下一步: 双击「安装.bat」'
