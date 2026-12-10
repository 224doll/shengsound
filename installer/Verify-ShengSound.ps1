#Requires -RunAsAdministrator
<#
  检查 ShengSound 是否真的被音频引擎加载了。
  播放任意声音后再运行，结果才有意义（audiodg 只在有音频流时加载 APO）。
#>
[CmdletBinding()]
param()

$ApoClsid   = '{7C3F9B21-4D5E-4F6A-9B21-5C7E113A4401}'
$PkeyStream = '{d04e05a6-594b-4fb6-a80d-01af5eed7d1d},5'
$PkeyEndpt  = '{d04e05a6-594b-4fb6-a80d-01af5eed7d1d},7'
$RenderRoot = 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\MMDevices\Audio\Render'

function Ok($t)   { Write-Host "  [OK]   $t" -ForegroundColor Green }
function Bad($t)  { Write-Host "  [FAIL] $t" -ForegroundColor Red }
function Warn($t) { Write-Host "  [WARN] $t" -ForegroundColor Yellow }

Write-Host "ShengSound 状态检查`n" -ForegroundColor White

# 1. DLL
$dll = Join-Path $env:WINDIR 'System32\ShengSoundApo.dll'
if (Test-Path $dll) {
    $arch = 'unknown'
    try {
        $bytes = [IO.File]::ReadAllBytes($dll)
        $pe = [BitConverter]::ToInt32($bytes, 0x3C)
        $machine = [BitConverter]::ToUInt16($bytes, $pe + 4)
        $arch = switch ($machine) { 0xAA64 {'ARM64'} 0x8664 {'x64'} 0x014C {'x86'} default {'0x{0:X}' -f $machine} }
    } catch {}
    Ok "DLL 已安装：$dll ($arch)"
    if ($arch -ne 'ARM64' -and $env:PROCESSOR_ARCHITECTURE -eq 'ARM64') {
        Bad 'DLL 不是 ARM64，audiodg 加载会失败'
    }
} else {
    Bad "找不到 $dll"
}

# 2. CLSID
$clsidKey = "HKLM:\SOFTWARE\Classes\CLSID\$ApoClsid\InProcServer32"
if (Test-Path $clsidKey) { Ok "COM 已注册：$((Get-ItemProperty $clsidKey).'(default)')" }
else { Bad 'COM 未注册' }

# 3. 端点挂载
$found = @()
if (Test-Path $RenderRoot) {
    foreach ($key in Get-ChildItem $RenderRoot) {
        foreach ($pkey in @($PkeyStream, $PkeyEndpt)) {
            $fx = Join-Path $key.PSPath 'FxProperties'
            if (-not (Test-Path $fx)) { continue }
            $v = (Get-ItemProperty -Path $fx -Name $pkey -ErrorAction SilentlyContinue).$pkey
            if ($v -eq $ApoClsid) { $found += "$($key.PSChildName) <- $pkey" }
        }
    }
}
if ($found.Count -gt 0) { $found | ForEach-Object { Ok "端点已挂载：$_" } }
else { Bad '没有任何端点挂载本 APO' }

# 4. audiodg 是否加载了 DLL
$procs = Get-Process audiodg -ErrorAction SilentlyContinue
if (-not $procs) {
    Warn 'audiodg 没在运行（当前没有音频流），播放一段声音再检查'
} else {
    $loaded = $false
    foreach ($p in $procs) {
        try {
            if ($p.Modules | Where-Object { $_.ModuleName -eq 'ShengSoundApo.dll' }) { $loaded = $true }
        } catch {
            Warn '读取 audiodg 模块列表需要更高权限（请用管理员 PowerShell 运行）'
        }
    }
    if ($loaded) { Ok 'audiodg 已加载 ShengSoundApo.dll' }
    else { Bad 'audiodg 没有加载 DLL —— 检查"音频增强"是否开启、端点是否选对' }
}

# 5. 配置文件
$profile = Join-Path $env:ProgramData 'ShengSound\profile.ini'
if (Test-Path $profile) { Ok "配置存在：$profile" } else { Warn '还没有配置文件（打开一次界面程序即可生成）' }

Write-Host ''
