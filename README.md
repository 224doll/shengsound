# ShengSound —— 小米平板 6S Pro（sheng）的米音风格系统级均衡器

给 `SharkyWoA/QcomAudio` 这套 WoA 音频驱动补上一个**系统级、全局生效、带图形界面**的均衡器，
观感对齐 MIUI/HyperOS 里的「声音效果 / 米音」：预设胶囊 + 10 段图示 EQ + 频响曲线 + 低音/高音/前级。

> 本项目不修改、不链接 QcomAudio 的任何代码，也不替代它的驱动。
> 它只是往音频端点挂一个**独立的 APO（Audio Processing Object）**，在 Windows 音频引擎里做 DSP。

## 界面预览

![界面预览](docs/ui-preview.png)

（`tools/preview_ui.py` 按同一套布局/配色渲染的静态预览；实际程序是 C++/GDI+ 实时绘制，拖动滑块曲线即时变化。）

## 最快安装方式（双击就行）

仓库里**没有预编译二进制**（ARM64 APO 必须在你的环境编出来），所以第一次是"构建 + 安装"两步，脚本会自动串起来：

| 步骤 | 操作 |
|---|---|
| 1 | 解压整个 `shengsound` 文件夹到任意位置（路径带中文也行，但别放压缩包里直接运行） |
| 2 | **双击 `安装.bat`** → 弹 UAC 点"是" → 它会先自动构建 `out\ShengSoundApo.dll`，再安装 |
| 3 | 装完双击 `检查.bat`（先放点声音）确认 `audiodg` 真加载了 DLL |
| 4 | 开始菜单里打开 **ShengSound 均衡器** 调音 |

其它两个：

- `构建.bat` —— 只构建不安装（想先看看编译能不能过就用它）
- `卸载.bat` —— 卸载并还原音频设置（加参数 `-Purge` 连配置一起删）

> 首次构建需要：**Visual Studio 2022**（“使用 C++ 的桌面开发” + **ARM64 生成工具**）和 CMake。
> 没装的话 `安装.bat` 会卡在构建这一步并给出提示，装完再双击一次即可。
> 如果你只想在 x64 电脑上试界面：`构建.bat -Arch x64`。

命令行等价写法（不想要 bat 时）：

```powershell
powershell -ExecutionPolicy Bypass -File build.ps1
powershell -ExecutionPolicy Bypass -File installer\Install-ShengSound.ps1
```

## 方案 B：不想装 VS，用 GitHub Actions 免费编译

仓库里已经带了 `.github/workflows/build-arm64.yml`。不需要本地装任何东西：

1. 注册一个 GitHub 账号（免费，只要邮箱）
2. **New repository** → 名字随意 → Public / Private 都行（公开仓库的 Actions 不计分钟数）
3. 在仓库页点 **Add file → Upload files**，把解压出来的 `shengsound` 里的**全部内容**拖进去（含 `.github` 目录），Commit
4. 进 **Actions** 标签页 → 允许 workflow → 它自动跑，约 5–8 分钟
5. 打开那次运行，页面最下方 **Artifacts** 里下载 `ShengSound-arm64.zip`（下载需要登录，免费）
6. 解压出 `ShengSoundApo.dll / ShengSoundUI.exe / ShengSoundSelfTest.exe`，放进 `shengsound\out\`，再双击 `安装.bat`（此时不会再触发构建）

工作流会校验产物确实是 **ARM64**（PE machine = 0xAA64），不对就直接失败，不会给你一个装不上的 DLL。

---

## 1. 为什么必须走 APO

对 `SharkyWoA/QcomAudio` 源码与 INF 的实际核查结论：

| 事实 | 影响 |
|---|---|
| INF 只注册 KS 接口（`WaveSpeaker/WaveTopo` 等），**没有** `FX\0`、**没有** `{d04e05a6-…}` 的 PKEY_FX_*、没有任何 APO CLSID | 驱动自带的效果面是零，系统不会自动挂任何效果 |
| 驱动是 PortCls + WaveRT，端点格式固定 **48000 Hz / 16-bit / 2ch** | APO 必须同时支持 PCM16 与 float32，且按 48k 建系数 |
| ADSP 侧是写死的 `WR_SHARED_MEM_EP → PCM_DEC → PCM_CNV → I2S_SINK` 直通链，没有 IIR/EQ 模块 | 想在 ADSP 里做 EQ 得自己实现 AudioReach 模块 + 闭源校准数据，不现实 |
| CS35L43 只有数字音量（上限 0 dB）、+18.5 dB 模拟增益、`BST_IPK=4000 mA` 等电气保护，**没有 DRC/限幅** | EQ 一旦带正增益，必须自己在 APO 里做峰值限制器，否则会硬削顶 |

所以本项目的做法是：**在 `audiodg.exe` 里插一个 SFX APO**，对所有走该端点的应用全局生效，
不碰驱动、不需要重新签名驱动包、不需要改分区。

---

## 2. 架构

```
应用 (任意) ──WASAPI──> 音频引擎 (AudioEngine)
                          │
                          ├─ SFX APO  ← ShengSoundApo.dll（本项目，在 audiodg.exe 内）
                          │     10 段 peaking EQ → 低/高架 → 保护高通 → 前级 → 峰值限制器
                          │
                          └─ QcomAudio.sys (WaveRT) ──> ADSP ──> CS35L43 ×6
用户态界面 ShengSoundUI.exe ──写──> C:\ProgramData\ShengSound\profile.ini
                                        ↑ 文件监听（400ms 轮询）
                                  APO 内 GlobalConfig，系数热切换（5ms 淡出/淡入）
```

* **实时线程零分配、零文件 IO**：APO 只在缓冲区边界读一个原子版本号，参数变化才重建系数并做 5 ms 淡出淡入，切换用 `SRWLOCK::TryAcquire`，实时线程永不阻塞。
* **配置**：`profile.ini`（纯文本，可手改）；`audiodg` 里所有 APO 实例共用一条监视线程。
* **限制器**：跨声道共享增益（保持声像）、阈值 -3 dBFS、1 ms 起动 / 120 ms 释放、末端硬限幅 0.999。

---

## 3. 目录

```
shengsound/
├─ 安装.bat / 卸载.bat / 检查.bat / 构建.bat    双击即用的入口
├─ CMakeLists.txt
├─ build.ps1                       一键构建（默认 ARM64）
├─ src/
│  ├─ apo/eq_engine.h              DSP 核心：biquad 设计、系数链、限制器、无锁切换
│  ├─ apo/presets.h                7 个米音风格预设
│  ├─ apo/config.h                 profile.ini 读/写 + 进程级配置监听
│  ├─ apo/apo.cpp                  COM APO（IAudioProcessingObject / RT / Config / SystemEffects2）
│  ├─ apo/ShengSoundApo.def        导出表
│  ├─ ui/main.cpp                  GDI+ 全自绘深色界面
│  └─ selftest/main.cpp            离线自检（不需要音频引擎）
├─ installer/
│  ├─ Install-ShengSound.ps1       一键安装（DLL→System32、COM 注册、FxProperties、重启音频服务）
│  ├─ Verify-ShengSound.ps1        检查是否真的被 audiodg 加载
│  └─ Uninstall-ShengSound.ps1     卸载并还原
├─ tools/verify_presets.py         用 Python 复算系数、生成频响图
└─ docs/presets-response.svg       7 条预设曲线
```

---

## 4. 构建

需要 **Visual Studio 2022**（"使用 C++ 的桌面开发" + **ARM64 生成工具**）和 CMake。

```powershell
powershell -ExecutionPolicy Bypass -File build.ps1
# 产物在 out\：ShengSoundApo.dll / ShengSoundUI.exe / ShengSoundSelfTest.exe
```

`build.ps1` 会打印每个二进制的 PE 架构，ARM64 机器上必须是 `ARM64`（`audiodg.exe` 是 ARM64，位数不一致会静默不加载）。

想先在 x64 桌面机上调试界面：`build.ps1 -Arch x64`（APO 在 x64 上也能加载，但请勿在真机上混用）。

---

## 5. 安装 / 验证 / 卸载

```powershell
# 安装（管理员）
powershell -ExecutionPolicy Bypass -File installer\Install-ShengSound.ps1

# 只列出播放端点
... -ListOnly

# 指定端点 / 改用端点级 APO
... -EndpointId {GUID} -Mode EFX

# 播放一点声音后，检查是否生效
powershell -ExecutionPolicy Bypass -File installer\Verify-ShengSound.ps1

# 卸载
powershell -ExecutionPolicy Bypass -File installer\Uninstall-ShengSound.ps1
```

安装脚本做的事：

1. `ShengSoundApo.dll` → `C:\Windows\System32\`
2. 写 `HKLM\SOFTWARE\Classes\CLSID\{7C3F9B21-…}\InProcServer32`（`ThreadingModel=Both`）
3. 在端点 `…\MMDevices\Audio\Render\{端点}\FxProperties` 写
   `{d04e05a6-594b-4fb6-a80d-01af5eed7d1d},5`（SFX）或 `,7`（EFX）= 本项目 CLSID
4. 把 `…\Properties` 的 `{1da5d803-…},5`（`PKEY_AudioEndpoint_Disable_SysFx`）置 0，即打开"音频增强"
5. 备份原值到 `C:\ProgramData\ShengSound\backup-{端点}.json`
6. 安装界面程序 + 开始菜单快捷方式 + 默认 `profile.ini`
7. 重启 `AudioEndpointBuilder` 与 `Audiosrv`

---

## 6. 自检（不依赖音频引擎）

```powershell
out\ShengSoundSelfTest.exe
```

它会用和 APO **同一份 DSP 代码**：打印当前配置、逐个频点实测增益并与理论值对比（误差应 < 1 dB）、
测限制器峰值、导出 `shengsound-sweep-before.wav` / `-after.wav` 供耳朵对比。

系数公式另有 Python 侧独立复算：

```powershell
python tools\verify_presets.py     # 断言 + 生成 docs\presets-response.svg
```

当前已通过：peaking 中心增益 12.0 dB、保护高通 -3 dB @50 Hz、高架渐近 +12 dB、
7 个预设峰值总增益均 ≤ 0 dBFS。

---

## 7. 调音建议（真机）

这些曲线是**启发式**的，不是实测校准——这台机器没有原厂 EQ/校准数据。建议：

1. 先跑 `ShengSoundSelfTest.exe` 确认 DSP 正常，再装 APO。
2. 用粉噪/扫频 + 手机或麦克风粗测，找出 6 颗喇叭的共振点（常见 300–600 Hz 发闷、2–4 kHz 发尖）。
3. 用「原声」做基线，等响度下对比；每次只动 ±2 dB。
4. **前级**留足余量：任何 +N dB 的提升都建议配 -N~-N-1 dB 前级，限制器常开。
5. 保护高通默认 50 Hz（2 阶），如果听到底噪/破音可以提高到 60–70 Hz。
6. 改完后把 `profile.ini` 备份，重装系统直接丢回 `C:\ProgramData\ShengSound\`。

---

## 8. 已知限制与风险

* **未签名**：APO 是用户态 DLL，不做驱动签名即可被 `audiodg` 加载；但若你的系统开了 HVCI/更严格的策略、
  或用了第三方"音频增强"拦截工具，可能加载失败——用 `Verify-ShengSound.ps1` 确认。
* **"音频增强"开关**：端点上必须先打开增强（脚本已置 `Disable_SysFx=0`），否则 APO 不会实例化。
* **SFX vs EFX**：默认 SFX（按流处理，每个应用一条链）。若该端点不跑 SFX，可 `-Mode EFX` 改用端点级处理；
  **不要同时挂**，会双重处理。
* **格式**：驱动端点固定 48k/16bit/2ch；APO 也支持 float32 / 多声道，但 48k 以外不会有实际意义。
* **延迟**：0（无前瞻限制器），实际仅增加 biquad 的相位延迟。
* **DSP 副作用**：EQ 提升会推高功放电流，6 颗 CS35L43 只有 4000 mA 峰值保护；长时间大音量请留余量。
* 界面是 96 DPI 布局 + 系统 DPI 缩放；如果要像素级清晰度，`WM_PAINT` 里所有坐标已经走 `S()` 缩放，可直接启用 Per-Monitor V2。
* 本项目代码 MIT；`SharkyWoA/QcomAudio` 为 AGPL-3.0，二者互不链接、互不修改。

---

## 9. 卸载干净

```powershell
powershell -ExecutionPolicy Bypass -File installer\Uninstall-ShengSound.ps1 -Purge
```

`-Purge` 会连 `C:\ProgramData\ShengSound\` 一起删。卸载后音频恢复原样（`audiodg` 不再加载本 DLL）。
