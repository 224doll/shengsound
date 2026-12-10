#Requires -RunAsAdministrator
<#
  ShengSound 一键安装脚本

  做四件事：
    1. 把 ShengSoundApo.dll 安装到 System32 并注册 COM 类
    2. 在目标音频端点的 FxProperties 上挂 SFX（或 EFX）APO
    3. 打开该端点的"音频增强"（Disable_SysFx=0）
    4. 复制界面程序、写默认配置、重启音频服务

  用法：
    powershell -ExecutionPolicy Bypass -File installer\Install-ShengSound.ps1
    ... -ListOnly                 只列出可用的音频端点
    ... -EndpointId {GUID}        指定端点（默认自动匹配"扬声器/Speakers"）
    ... -Mode EFX                 改用端点级 APO（默认 SFX，按流处理）
    ... -NoRestart                不自动重启音频服务
#>
[CmdletBinding()]
param(
    [ValidateSet('SFX', 'EFX')]
    [string]$Mode = 'SFX',
    [string]$EndpointId = '',
    [switch]$ListOnly,
    [switch]$NoRestart,
    [string]$SourceDir = ''
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

$ScriptRoot = if ($PSScriptRoot) { $PSScriptRoot }
              elseif ($MyInvocation.MyCommand.Path) { Split-Path -Parent $MyInvocation.MyCommand.Path }
              else { (Get-Location).Path }

trap {
    Write-Host ''
    Write-Host '================ 安装失败 ================' -ForegroundColor Red
    Write-Host ("错误：{0}" -f $_.Exception.Message) -ForegroundColor Red
    if ($_.InvocationInfo) { Write-Host ("位置：{0}" -f $_.InvocationInfo.PositionMessage) -ForegroundColor DarkYellow }
    Write-Host '==========================================' -ForegroundColor Red
    Write-Host '把上面这段红字连同「位置」那行发我，可以直接定位问题。' -ForegroundColor Yellow
    exit 1
}

$ApoClsid   = '{7C3F9B21-4D5E-4F6A-9B21-5C7E113A4401}'
$PkeyStream = '{d04e05a6-594b-4fb6-a80d-01af5eed7d1d},5'   # SFX
$PkeyMode   = '{d04e05a6-594b-4fb6-a80d-01af5eed7d1d},6'   # MFX
$PkeyEndpt  = '{d04e05a6-594b-4fb6-a80d-01af5eed7d1d},7'   # EFX
$PkeyNoSysFx = '{1da5d803-d492-4edd-8c23-e0c0ffee7f0e},5'  # PKEY_AudioEndpoint_Disable_SysFx

$RenderRoot  = 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\MMDevices\Audio\Render'
$DataDir     = Join-Path $env:ProgramData 'ShengSound'
$ProfilePath = Join-Path $DataDir 'profile.ini'
$InstallDir  = Join-Path $env:ProgramFiles 'ShengSound'

function Write-Step($text) { Write-Host "`n==> $text" -ForegroundColor Cyan }
function Write-Ok($text)   { Write-Host "    [OK] $text" -ForegroundColor Green }
function Write-Warn($text) { Write-Host "    [!] $text" -ForegroundColor Yellow }

# ---------------------------------------------------------------------------
# 读取端点属性（MMDevices 里的属性是序列化的 PROPVARIANT 二进制）
# ---------------------------------------------------------------------------
function Get-PropString($props, $name) {
    if (-not $props) { return $null }
    $raw = $props.PSObject.Properties[$name]
    if (-not $raw) { return $null }
    $value = $raw.Value
    if ($null -eq $value) { return $null }
    # 新版系统里这些属性直接是 REG_SZ 字符串；旧格式是 PROPVARIANT 二进制
    if ($value -is [string]) { if ($value) { return $value } else { return $null } }
    if ($value -isnot [byte[]] -or $value.Length -lt 9) { return $null }
    $vt = [BitConverter]::ToUInt16($value, 0)
    if ($vt -ne 31) { return $null }        # VT_LPWSTR
    $text = [Text.Encoding]::Unicode.GetString($value, 8, $value.Length - 8)
    return $text.TrimEnd([char]0)
}

# 安全读注册表值（StrictMode 下访问不存在的属性会抛异常）
function Get-RegValue([string]$path, [string]$name) {
    if (-not (Test-Path $path)) { return $null }
    $item = Get-ItemProperty -Path $path -ErrorAction SilentlyContinue
    if (-not $item) { return $null }
    $prop = $item.PSObject.Properties[$name]
    if (-not $prop) { return $null }
    return $prop.Value
}

function Set-RegValue([string]$path, [string]$name, $value, [string]$type) {
    if (-not (Test-Path $path)) { New-Item -Path $path | Out-Null }
    New-ItemProperty -Path $path -Name $name -Value $value -PropertyType $type -Force | Out-Null
}

# Windows 11 26H2 上 MMDevices 的键 owner 是 SYSTEM，Administrators 只有
# SetValue/ReadKey，建不了子键。这里用一次性 SYSTEM 计划任务去写，写完即删。
function Write-ApoFxAsSystem([string]$RenderId, [string]$Mode, [string]$Clsid) {
    $payloadSrc = Join-Path $ScriptRoot 'Write-ApoFx.ps1'
    if (-not (Test-Path $payloadSrc)) {
        $payloadSrc = Join-Path $ScriptRoot 'installer\Write-ApoFx.ps1'
    }
    if (-not (Test-Path $payloadSrc)) { throw "找不到 Write-ApoFx.ps1（应和本脚本在同一目录）" }

    New-Item -ItemType Directory -Force -Path $DataDir | Out-Null
    $payload = Join-Path $DataDir 'Write-ApoFx.ps1'
    Copy-Item $payloadSrc $payload -Force

    $logPath = Join-Path $DataDir 'write-fx.log'
    Remove-Item $logPath -Force -ErrorAction SilentlyContinue

    $ps = Join-Path $env:WINDIR 'System32\WindowsPowerShell\v1.0\powershell.exe'
    # schtasks 的 /tr 有长度限制，用 .cmd 包一层（路径无空格，/tr 不用加引号）
    $cmdFile = Join-Path $DataDir 'write-fx.cmd'
    $cmdText = "@echo off`r`n`"$ps`" -NoProfile -ExecutionPolicy Bypass -File `"$payload`" " +
               "-RenderId $RenderId -Mode $Mode -Clsid $Clsid -LogPath `"$logPath`"`r`n"
    Set-Content -Path $cmdFile -Value $cmdText -Encoding ASCII
    $taskName = 'ShengSoundWriteFx'

    # 注意：schtasks 在任务不存在时会往 stderr 打「找不到指定的文件」，
    # 而 $ErrorActionPreference='Stop' 会把原生命令的 stderr 当终止错误，所以统一走 cmd /c 吞掉。
    $null = cmd /c "schtasks /delete /tn $taskName /f >nul 2>&1"
    $createOut = cmd /c "schtasks /create /tn $taskName /tr $cmdFile /sc once /st 23:59 /ru SYSTEM /rl HIGHEST /f 2>&1"
    if ($LASTEXITCODE -ne 0) { throw "创建 SYSTEM 计划任务失败：$createOut" }
    $null = cmd /c "schtasks /run /tn $taskName >nul 2>&1"

    for ($i = 0; $i -lt 40; $i++) {
        Start-Sleep -Milliseconds 500
        if (Test-Path $logPath) { break }
    }
    $null = cmd /c "schtasks /delete /tn $taskName /f >nul 2>&1"

    if (-not (Test-Path $logPath)) {
        throw 'SYSTEM 计划任务没有产生结果，请检查「任务计划程序」里 ShengSoundWriteFx 的报错'
    }
    $result = (Get-Content $logPath -Raw).Trim()
    if ($result -notmatch '^OK') { throw "以 SYSTEM 身份写注册表失败：$result" }
    Write-Ok "SYSTEM 写入成功（$result）"
}

function Get-RenderEndpoints {
    $result = @()
    if (-not (Test-Path $RenderRoot)) { return $result }
    foreach ($key in Get-ChildItem $RenderRoot) {
        $id = $key.PSChildName
        $propsPath = Join-Path $key.PSPath 'Properties'
        $props = $null
        if (Test-Path $propsPath) { $props = Get-ItemProperty $propsPath }
        $name = Get-PropString $props '{b3f8fa53-0004-438e-9003-51a46e139bfc},14'
        if (-not $name) { $name = Get-PropString $props '{a45c254e-df1c-4efd-8020-67d146a850e0},2' }
        if (-not $name) { $name = '(未知端点)' }
        $device = Get-PropString $props '{b3f8fa53-0004-438e-9003-51a46e139bfc},6'
        $state = Get-RegValue $key.PSPath 'DeviceState'
        $result += [pscustomobject]@{
            Id     = $id
            Name   = $name
            Device = $device
            State  = $state
            Path   = $key.PSPath
        }
    }
    return $result
}

# ---------------------------------------------------------------------------
# 找构建产物
# ---------------------------------------------------------------------------
function Find-Artifact([string]$fileName) {
    if ($SourceDir) {
        $p = Join-Path $SourceDir $fileName
        if (Test-Path $p) { return $p }
    }
    $candidates = @(
        (Join-Path $ScriptRoot "..\out\$fileName"),
        (Join-Path $ScriptRoot "..\build\Release\$fileName"),
        (Join-Path $ScriptRoot "..\build-arm64\Release\$fileName"),
        (Join-Path $ScriptRoot "..\build-x64\Release\$fileName"),
        (Join-Path $ScriptRoot "..\..\$fileName")
    )
    foreach ($c in $candidates) { if ($c -and (Test-Path $c)) { return (Resolve-Path $c).Path } }

    $repo = (Resolve-Path (Join-Path $ScriptRoot '..')).Path
    $hit = Get-ChildItem -Path $repo -Filter $fileName -Recurse -File -ErrorAction SilentlyContinue |
           Sort-Object LastWriteTime -Descending | Select-Object -First 1
    if ($hit) { return $hit.FullName }
    return $null
}

# ---------------------------------------------------------------------------
# 默认配置
# ---------------------------------------------------------------------------
function Write-DefaultProfile {
    if (Test-Path $ProfilePath) { return }
    New-Item -ItemType Directory -Force -Path $DataDir | Out-Null
    $lines = @(
        '; ShengSound 配置文件（由界面程序写入，audiodg 内的 APO 只读）',
        '[general]',
        'preset=music',
        'bypass=0',
        'limiter=1',
        'protect=1',
        'preamp=-3.00',
        'bass=1.50',
        'treble=1.00',
        '',
        '[bands]',
        'b0=2.00', 'b1=1.50', 'b2=0.50', 'b3=-0.50', 'b4=-0.50',
        'b5=0.00', 'b6=1.00', 'b7=1.50', 'b8=1.00', 'b9=0.50'
    )
    $utf8NoBom = New-Object System.Text.UTF8Encoding($false)
    [System.IO.File]::WriteAllLines($ProfilePath, $lines, $utf8NoBom)
    Write-Ok "已写入默认配置 $ProfilePath"
}

function Restart-AudioServices {
    if ($NoRestart) { Write-Warn '按 -NoRestart 跳过服务重启，改动要重启音频服务后生效'; return }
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

# ---------------------------------------------------------------------------
# 主流程
# ---------------------------------------------------------------------------
Write-Host 'ShengSound 安装程序' -ForegroundColor White
Write-Host "APO CLSID : $ApoClsid"
Write-Host "模式      : $Mode"

$endpoints = Get-RenderEndpoints
if ($endpoints.Count -eq 0) { throw '没有找到任何播放端点，音频驱动装好了吗？' }

if ($ListOnly) {
    Write-Step '可用播放端点（State=1 表示当前激活）'
    foreach ($e in $endpoints) { Write-Host ("  {0}  state={1}  {2}" -f $e.Id, $e.State, $e.Name) }
    return
}

# 选端点：优先"名字匹配 + 激活"，其次"名字匹配"，再退到第一个激活端点
$target = $null
if ($EndpointId) {
    $target = $endpoints | Where-Object { $_.Id -eq $EndpointId } | Select-Object -First 1
    if (-not $target) { throw "找不到端点 $EndpointId" }
} else {
    $byName = $endpoints | Where-Object {
        ("$($_.Name) $($_.Device)") -match 'QcomAudio|AudioReach|Sheng|Xiaomi|扬声器|Speakers'
    }
    # 优先匹配 QcomAudio 端点（平板内置扬声器），再退到通用扬声器
    $target = $byName | Where-Object { "$($_.Device)" -match 'QcomAudio|AudioReach|Sheng|Xiaomi' -and $_.State -eq 1 } |
              Select-Object -First 1
    if (-not $target) { $target = $byName | Where-Object { $_.State -eq 1 } | Select-Object -First 1 }
    if (-not $target) { $target = $byName | Select-Object -First 1 }
    if (-not $target) {
        Write-Warn '没能按名字匹配到扬声器端点，退回到第一个激活的播放端点'
        $target = $endpoints | Where-Object { $_.State -eq 1 } | Select-Object -First 1
    }
    if (-not $target) { throw '没有处于激活状态的播放端点，先把音频设备启用' }
}
Write-Ok ("目标端点: {0} ({1}) state={2}" -f $target.Name, $target.Id, $target.State)

# 1. 安装 DLL
Write-Step '安装 APO DLL'
$dllSrc = Find-Artifact 'ShengSoundApo.dll'
if (-not $dllSrc) { throw '找不到 ShengSoundApo.dll，请先运行 build.ps1 构建' }
$dllDst = Join-Path $env:WINDIR 'System32\ShengSoundApo.dll'
$needCopy = -not (Test-Path $dllDst)
if (-not $needCopy) {
    $needCopy = (Get-Item $dllSrc).LastWriteTime -gt (Get-Item $dllDst).LastWriteTime
}
if ($needCopy) { Copy-Item -Path $dllSrc -Destination $dllDst -Force }
Write-Ok "已复制到 $dllDst"

# 2. 注册 COM（直接写注册表：比 regsvr32 更可控，也不依赖 DLL 自注册）
Write-Step '注册 COM 类'
$clsidKey = "HKLM:\SOFTWARE\Classes\CLSID\$ApoClsid"
New-Item -Path $clsidKey -Force | Out-Null
Set-ItemProperty -Path $clsidKey -Name '(default)' -Value 'ShengSound 均衡器 APO'
New-Item -Path "$clsidKey\InProcServer32" -Force | Out-Null
Set-ItemProperty -Path "$clsidKey\InProcServer32" -Name '(default)' -Value $dllDst
Set-ItemProperty -Path "$clsidKey\InProcServer32" -Name 'ThreadingModel' -Value 'Both'
Write-Ok 'CLSID 注册完成'

# 3. 备份并挂载 FxProperties
Write-Step '挂载 APO 到音频端点'
New-Item -ItemType Directory -Force -Path $DataDir | Out-Null
$fxPath = Join-Path $target.Path 'FxProperties'

$backupFile = Join-Path $DataDir ("backup-" + $target.Id + ".json")
$backup = [ordered]@{ EndpointId = $target.Id; Mode = $Mode }
foreach ($pkey in @($PkeyStream, $PkeyMode, $PkeyEndpt)) {
    $existing = Get-RegValue $fxPath $pkey
    $backup[$pkey] = if ($null -ne $existing) { $existing } else { $null }
}
$backup | ConvertTo-Json | Set-Content -Path $backupFile -Encoding UTF8

# 先清掉可能残留的三种挂载，避免重复处理
$useKey = if ($Mode -eq 'EFX') { $PkeyEndpt } else { $PkeyStream }
$propsPath = Join-Path $target.Path 'Properties'

$directOk = $false
try {
    if (-not (Test-Path $fxPath)) { New-Item -Path $fxPath -Force | Out-Null }
    foreach ($pkey in @($PkeyStream, $PkeyMode, $PkeyEndpt)) {
        Remove-ItemProperty -Path $fxPath -Name $pkey -ErrorAction SilentlyContinue
    }
    Set-RegValue $fxPath $useKey $ApoClsid 'String'
    if (Test-Path $propsPath) { Set-RegValue $propsPath $PkeyNoSysFx 0 'DWord' }
    $directOk = $true
} catch {
    Write-Warn "直接写注册表被系统拒绝（$($_.Exception.Message)）"
    Write-Warn '改为以 SYSTEM 身份通过一次性计划任务写入（不改动 ACL）'
}

if (-not $directOk) {
    Write-ApoFxAsSystem -RenderId $target.Id -Mode $Mode -Clsid $ApoClsid
}

Write-Ok "已挂载 APO：$useKey = $ApoClsid"
Write-Ok '已打开该端点的音频增强（Disable_SysFx=0）'

# 5. 安装界面程序
Write-Step '安装界面程序'
New-Item -ItemType Directory -Force -Path $InstallDir | Out-Null
foreach ($exe in @('ShengSoundUI.exe', 'ShengSoundSelfTest.exe')) {
    $src = Find-Artifact $exe
    if ($src) {
        Copy-Item $src (Join-Path $InstallDir $exe) -Force
        Write-Ok "已安装 $exe"
    } else {
        Write-Warn "没找到 $exe（可选组件）"
    }
}

$startMenu = Join-Path $env:ProgramData 'Microsoft\Windows\Start Menu\Programs'
$lnk = Join-Path $startMenu 'ShengSound 均衡器.lnk'
if (Test-Path (Join-Path $InstallDir 'ShengSoundUI.exe')) {
    $shell = New-Object -ComObject WScript.Shell
    $shortcut = $shell.CreateShortcut($lnk)
    $shortcut.TargetPath = Join-Path $InstallDir 'ShengSoundUI.exe'
    $shortcut.WorkingDirectory = $InstallDir
    $shortcut.Description = 'ShengSound 米音风格均衡器'
    $shortcut.Save()
    Write-Ok '已创建开始菜单快捷方式'
}

# 6. 默认配置
Write-DefaultProfile

# 7. 重启服务
Restart-AudioServices

Write-Host "`n安装完成。" -ForegroundColor Green
Write-Host @"
接下来的确认步骤：
  1. 打开 设置 → 系统 → 声音 → 你的扬声器 → 应能看到"增强/音频增强"是开启状态
  2. 播放音乐，任务管理器里应有 audiodg.exe 加载了 ShengSoundApo.dll
     （Process Explorer 里看 audiodg 的 Modules，或者运行 installer\Verify-ShengSound.ps1）
  3. 运行开始菜单里的"ShengSound 均衡器"调整曲线，改动约 0.5 秒生效
  4. 如果没声音/有爆音：先点界面右上角"旁通"，再运行
     installer\Uninstall-ShengSound.ps1 卸载
"@ -ForegroundColor Gray
