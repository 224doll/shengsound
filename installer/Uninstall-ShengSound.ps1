#Requires -RunAsAdministrator
<#
  卸载 ShengSound：移除端点的 FxProperties、删除 COM 注册与 System32 里的 DLL。
  默认保留 C:\ProgramData\ShengSound\profile.ini；加 -Purge 一并删除。

  用法：
    powershell -ExecutionPolicy Bypass -File installer\Uninstall-ShengSound.ps1
    ... -Purge -NoRestart
#>
[CmdletBinding()]
param(
    [switch]$Purge,
    [switch]$NoRestart
)

$ErrorActionPreference = 'Stop'

$ApoClsid    = '{7C3F9B21-4D5E-4F6A-9B21-5C7E113A4401}'
$PkeyStream  = '{d04e05a6-594b-4fb6-a80d-01af5eed7d1d},5'
$PkeyMode    = '{d04e05a6-594b-4fb6-a80d-01af5eed7d1d},6'
$PkeyEndpt   = '{d04e05a6-594b-4fb6-a80d-01af5eed7d1d},7'
$RenderRoot  = 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\MMDevices\Audio\Render'
$DataDir     = Join-Path $env:ProgramData 'ShengSound'
$InstallDir  = Join-Path $env:ProgramFiles 'ShengSound'

function Write-Step($t) { Write-Host "`n==> $t" -ForegroundColor Cyan }
function Write-Ok($t)   { Write-Host "    [OK] $t" -ForegroundColor Green }
function Write-Warn($t) { Write-Host "    [!] $t" -ForegroundColor Yellow }

Write-Step '移除端点上的 APO 挂载'
if (Test-Path $RenderRoot) {
    foreach ($key in Get-ChildItem $RenderRoot) {
        $fx = Join-Path $key.PSPath 'FxProperties'
        if (-not (Test-Path $fx)) { continue }
        $removed = $false
        foreach ($pkey in @($PkeyStream, $PkeyMode, $PkeyEndpt)) {
            $v = (Get-ItemProperty -Path $fx -Name $pkey -ErrorAction SilentlyContinue).$pkey
            if ($v -eq $ApoClsid) {
                Remove-ItemProperty -Path $fx -Name $pkey -ErrorAction SilentlyContinue
                $removed = $true
            }
        }
        if ($removed) { Write-Ok "已清理端点 $($key.PSChildName)" }
    }
}

Write-Step '删除 COM 注册'
$clsidKey = "HKLM:\SOFTWARE\Classes\CLSID\$ApoClsid"
if (Test-Path $clsidKey) {
    Remove-Item -Path $clsidKey -Recurse -Force
    Write-Ok 'CLSID 已删除'
} else {
    Write-Ok 'CLSID 本来就不存在'
}

Write-Step '删除 DLL 与界面程序'
$dll = Join-Path $env:WINDIR 'System32\ShengSoundApo.dll'
if (Test-Path $dll) {
    try { Remove-Item $dll -Force; Write-Ok 'System32 里的 DLL 已删除' }
    catch { Write-Warn "DLL 正被占用，重启后再删：$dll" }
}
if (Test-Path $InstallDir) {
    Remove-Item $InstallDir -Recurse -Force -ErrorAction SilentlyContinue
    Write-Ok '界面程序目录已删除'
}
$lnk = Join-Path $env:ProgramData 'Microsoft\Windows\Start Menu\Programs\ShengSound 均衡器.lnk'
if (Test-Path $lnk) { Remove-Item $lnk -Force }

if ($Purge -and (Test-Path $DataDir)) {
    Remove-Item $DataDir -Recurse -Force -ErrorAction SilentlyContinue
    Write-Ok '配置目录已删除'
}

if (-not $NoRestart) {
    Write-Step '重启音频服务'
    foreach ($svc in @('AudioEndpointBuilder', 'Audiosrv')) {
        try {
            Stop-Service -Name $svc -Force -ErrorAction Stop
            Start-Service -Name $svc -ErrorAction Stop
            Write-Ok "已重启 $svc"
        } catch {
            Write-Warn "重启 $svc 失败：$($_.Exception.Message)"
        }
    }
}

Write-Host "`n卸载完成。" -ForegroundColor Green
