// ShengSound 离线自检工具
//
// 不经过 audio engine，直接用和 APO 相同的 DSP 代码跑一遍，用来：
//   1) 确认配置文件解析、预设、系数构建都正常
//   2) 用正弦波实测每个频段的增益，与理论值对比，验证 biquad/限制器实现
//   3) 导出扫频 WAV，方便用耳朵对比"加 EQ 前 / 后"
#include <windows.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "config.h"
#include "eq_engine.h"
#include "presets.h"

using namespace shengsound;

namespace {

constexpr int    kSampleRate = 48000;
constexpr int    kChannels   = 2;
constexpr double kPi         = 3.14159265358979323846;

bool WriteWav16(const wchar_t* path, const std::vector<float>& mono) {
    HANDLE h = CreateFileW(path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;

    const UINT32 frames = static_cast<UINT32>(mono.size());
    const UINT32 dataBytes = frames * kChannels * sizeof(INT16);
    const UINT32 riffSize = 36 + dataBytes;

    BYTE header[44] = {};
    memcpy(header + 0, "RIFF", 4);
    memcpy(header + 4, &riffSize, 4);
    memcpy(header + 8, "WAVEfmt ", 8);
    UINT32 fmtSize = 16;      memcpy(header + 16, &fmtSize, 4);
    UINT16 audioFmt = 1;      memcpy(header + 20, &audioFmt, 2);
    UINT16 channels = kChannels; memcpy(header + 22, &channels, 2);
    UINT32 rate = kSampleRate;   memcpy(header + 24, &rate, 4);
    UINT32 byteRate = kSampleRate * kChannels * 2; memcpy(header + 28, &byteRate, 4);
    UINT16 blockAlign = kChannels * 2; memcpy(header + 32, &blockAlign, 2);
    UINT16 bits = 16;         memcpy(header + 34, &bits, 2);
    memcpy(header + 36, "data", 4);
    memcpy(header + 40, &dataBytes, 4);

    DWORD written = 0;
    WriteFile(h, header, 44, &written, nullptr);

    std::vector<INT16> pcm(static_cast<size_t>(frames) * kChannels);
    for (UINT32 i = 0; i < frames; ++i) {
        float v = mono[i];
        if (v > 1.0f) v = 1.0f;
        if (v < -1.0f) v = -1.0f;
        const INT16 s = static_cast<INT16>(v * 32767.0f);
        pcm[static_cast<size_t>(i) * 2 + 0] = s;  // 左右相同
        pcm[static_cast<size_t>(i) * 2 + 1] = s;
    }
    WriteFile(h, pcm.data(), dataBytes, &written, nullptr);
    CloseHandle(h);
    return true;
}

// 用 EqProcessor 处理一段单声道信号（交错成双声道）
std::vector<float> ProcessMono(const Chain& chain, const std::vector<float>& mono) {
    std::vector<float> interleaved(mono.size() * kChannels);
    for (size_t i = 0; i < mono.size(); ++i) {
        interleaved[i * 2 + 0] = mono[i];
        interleaved[i * 2 + 1] = mono[i];
    }
    EqProcessor proc;
    proc.SetChain(chain, static_cast<double>(kSampleRate));
    proc.Process(interleaved.data(), kChannels, static_cast<int>(mono.size()));
    std::vector<float> out(mono.size());
    for (size_t i = 0; i < mono.size(); ++i) out[i] = interleaved[i * 2];
    return out;
}

double MeasureGainDb(const Chain& chain, double freq) {
    const int warmup = kSampleRate / 10;
    const int measure = kSampleRate / 2;
    const int total = warmup + measure;

    std::vector<float> in(total);
    const double amp = 0.1;  // -20 dBFS
    for (int i = 0; i < total; ++i) {
        in[i] = static_cast<float>(amp * std::sin(2.0 * kPi * freq * i / kSampleRate));
    }
    const std::vector<float> out = ProcessMono(chain, in);

    double sumIn = 0.0, sumOut = 0.0;
    for (int i = warmup; i < total; ++i) {
        sumIn  += static_cast<double>(in[i]) * in[i];
        sumOut += static_cast<double>(out[i]) * out[i];
    }
    if (sumIn <= 0.0 || sumOut <= 0.0) return -999.0;
    return 10.0 * std::log10(sumOut / sumIn);
}

void PrintParams(const RuntimeConfig& cfg) {
    int preset = FindPresetById(cfg.presetId);
    if (preset >= 0) {
        wprintf(L"当前预设: %s (%hs)\n", kPresets[preset].name, kPresets[preset].id);
    } else {
        printf("当前预设: 自定义 (%s)\n", cfg.presetId);
    }
    printf("前级: %+.1f dB | 低音: %+.1f dB | 高音: %+.1f dB | 限制器: %s | 保护高通: %s | 直通: %s\n",
           cfg.params.preampDb, cfg.params.bassDb, cfg.params.trebleDb,
           cfg.params.limiter ? "开" : "关",
           cfg.params.speakerProtect ? "开" : "关",
           cfg.params.bypass ? "是" : "否");
    printf("10 段增益(dB):");
    for (int i = 0; i < kNumBands; ++i) printf(" %+.1f", cfg.params.bandGainDb[i]);
    printf("\n");
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
    SetConsoleOutputCP(CP_UTF8);

    wprintf(L"=== ShengSound 离线自检 ===\n");
    wprintf(L"配置文件: %s\n", ConfigPath().c_str());

    RuntimeConfig cfg = ConfigExists() ? LoadConfig() : DefaultConfig();
    if (!ConfigExists()) {
        wprintf(L"（未找到配置文件，使用默认预设；界面程序首次保存后会生成）\n");
    }
    PrintParams(cfg);

    const Chain chain = BuildChain(static_cast<double>(kSampleRate), cfg.params);
    printf("\n滤波器级数: %d\n", chain.count);

    // ---- 1. 频响实测 vs 理论 ----
    const double freqs[] = {20, 31.5, 50, 63, 100, 125, 250, 500, 1000,
                            2000, 4000, 8000, 12000, 16000, 19000};
    printf("\n  频率(Hz)   理论(dB)   实测(dB)   误差(dB)\n");
    printf("  --------------------------------------------\n");
    double maxErr = 0.0;
    for (double f : freqs) {
        const double expected = ChainMagnitudeDb(chain, kSampleRate, f);
        const double measured = MeasureGainDb(chain, f);
        const double err = measured - expected;
        if (std::fabs(err) > maxErr) maxErr = std::fabs(err);
        printf("  %8.1f   %+7.2f   %+7.2f   %+7.2f\n", f, expected, measured, err);
    }
    printf("\n最大误差: %.2f dB  %s\n", maxErr, (maxErr < 1.0) ? "[通过]" : "[复查]");

    // ---- 2. 分析限制器 ----
    {
        std::vector<float> loud(kSampleRate / 2);
        for (size_t i = 0; i < loud.size(); ++i) {
            loud[i] = static_cast<float>(0.9 * std::sin(2.0 * kPi * 1000.0 * i / kSampleRate));
        }
        const std::vector<float> out = ProcessMono(chain, loud);
        float peak = 0.0f;
        for (size_t i = kSampleRate / 10; i < out.size(); ++i) {
            const float a = (out[i] < 0) ? -out[i] : out[i];
            if (a > peak) peak = a;
        }
        printf("限制器: 0.9 满幅 1kHz 输入 -> 输出峰值 %.4f (%.2f dBFS)\n",
               peak, 20.0 * std::log10(peak + 1e-9));
    }

    // ---- 3. 导出扫频 WAV ----
    {
        const int seconds = 5;
        const int total = kSampleRate * seconds;
        std::vector<float> sweep(total);
        const double f0 = 20.0, f1 = 20000.0;
        const double T = static_cast<double>(seconds);
        for (int i = 0; i < total; ++i) {
            const double t = static_cast<double>(i) / kSampleRate;
            const double phase = 2.0 * kPi * f0 * T / std::log(f1 / f0) *
                                 (std::exp(t / T * std::log(f1 / f0)) - 1.0);
            sweep[i] = static_cast<float>(0.25 * std::sin(phase));
        }
        const std::vector<float> processed = ProcessMono(chain, sweep);
        wchar_t dir[MAX_PATH] = {};
        GetCurrentDirectoryW(MAX_PATH, dir);
        wchar_t pathA[MAX_PATH], pathB[MAX_PATH];
        swprintf_s(pathA, L"%s\\shengsound-sweep-before.wav", dir);
        swprintf_s(pathB, L"%s\\shengsound-sweep-after.wav", dir);
        if (WriteWav16(pathA, sweep)) wprintf(L"已写出: %s\n", pathA);
        if (WriteWav16(pathB, processed)) wprintf(L"已写出: %s\n", pathB);
    }

    wprintf(L"\n完成。\n");
    return 0;
}
