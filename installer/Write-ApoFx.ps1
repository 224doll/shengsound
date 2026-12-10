# ShengSound —— 以 SYSTEM 身份写端点 FxProperties 的载荷脚本
# 由 Install-ShengSound.ps1 通过一次性计划任务调用（/ru SYSTEM），
# 用于绕过 Windows 11 26H2 上 MMDevices 键对 Administrators 的建子键限制。
param(
    [Parameter(Mandatory = $true)][string]$RenderId,
    [string]$Mode = 'SFX',
    [Parameter(Mandatory = $true)][string]$Clsid,
    [Parameter(Mandatory = $true)][string]$LogPath
)

$ErrorActionPreference = 'Stop'

function Log([string]$text) {
    try { $text | Set-Content -Path $LogPath -Encoding UTF8 } catch { }
}

try {
    $base = "HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\MMDevices\Audio\Render\$RenderId"
    if (-not (Test-Path $base)) { throw "端点键不存在: $base" }

    $fx = Join-Path $base 'FxProperties'
    if (-not (Test-Path $fx)) { New-Item -Path $fx -Force | Out-Null }

    $kSfx = '{d04e05a6-594b-4fb6-a80d-01af5eed7d1d},5'
    $kMfx = '{d04e05a6-594b-4fb6-a80d-01af5eed7d1d},6'
    $kEfx = '{d04e05a6-594b-4fb6-a80d-01af5eed7d1d},7'

    foreach ($k in @($kSfx, $kMfx, $kEfx)) {
        Remove-ItemProperty -Path $fx -Name $k -ErrorAction SilentlyContinue
    }
    $useKey = if ($Mode -eq 'EFX') { $kEfx } else { $kSfx }
    New-ItemProperty -Path $fx -Name $useKey -Value $Clsid -PropertyType String -Force | Out-Null

    # 打开该端点的"音频增强"
    $props = Join-Path $base 'Properties'
    if (-not (Test-Path $props)) { New-Item -Path $props -Force | Out-Null }
    New-ItemProperty -Path $props -Name '{1da5d803-d492-4edd-8c23-e0c0ffee7f0e},5' `
                     -Value 0 -PropertyType DWord -Force | Out-Null

    # 让普通用户/audiodg 能读到这两个键（audiodg 以 LocalService 运行）
    try {
        $acl = Get-Acl $fx
        foreach ($who in @('NT AUTHORITY\LOCAL SERVICE', 'BUILTIN\Users')) {
            $rule = New-Object System.Security.AccessControl.RegistryAccessRule(
                $who, 'ReadKey', 'ContainerInherit', 'None', 'Allow')
            $acl.SetAccessRule($rule)
        }
        Set-Acl -Path $fx -AclObject $acl
    } catch { }

    Log "OK $useKey=$Clsid"
} catch {
    Log "FAIL $($_.Exception.Message)"
}
