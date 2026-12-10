// ShengSound 均衡器 DSP 核心（header-only，C++17，无第三方依赖）
//
// 设计要点：
//  * 10 段图示均衡（31.5Hz ~ 16kHz，Q≈1.1，peaking）
//  * 低音 / 高音搁架（shelf）
//  * 扬声器保护高通（默认 70Hz 2 阶），保护 6 颗 CS35L43 小喇叭
//  * 前级增益 + 峰值限制器 + 末端硬限幅，避免 EQ 提升后削波
//  * 参数在非实时线程构建，实时线程只在缓冲区边界做"系数交换 + 5ms 淡出/淡入"，
//    交换用 SRWLOCK 的 TryAcquire 完成，实时线程永不阻塞、永不分配内存。
#pragma once

#include <cmath>
#include <cstdint>
#include <cstddef>
#include <cstring>

#ifdef _WIN32
#include <windows.h>
#endif

namespace shengsound {

constexpr int      kNumBands    = 10;
constexpr int      kMaxFilters  = 16;  // 10 段 + 低音 + 高音 + 保护高通，留余量
constexpr int      kMaxChannels = 8;
constexpr double   kPi          = 3.14159265358979323846;

constexpr double kBandQ = 1.10;
constexpr double kBandFreqs[kNumBands] = {
    31.5, 63.0, 125.0, 250.0, 500.0, 1000.0, 2000.0, 4000.0, 8000.0, 16000.0
};

// 低音/高音搁架与保护高通的默认参数
constexpr double kBassFreq     = 110.0;
constexpr double kBassQ        = 0.70;
constexpr double kTrebleFreq   = 7000.0;
constexpr double kTrebleQ      = 0.70;
constexpr double kProtectFreq  = 50.0;
constexpr double kProtectQ     = 0.707;

// 限制器：阈值 -3 dBFS，1ms 起动 / 120ms 释放
constexpr double kLimiterThresholdDb = -3.0;
constexpr double kLimiterAttackMs    = 1.0;
constexpr double kLimiterReleaseMs   = 120.0;
// 参数切换时的静音斜坡
constexpr double kFadeMs             = 5.0;

struct EqParams {
    double bandGainDb[kNumBands] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    double bassDb        = 0.0;
    double trebleDb      = 0.0;
    double preampDb      = 0.0;
    bool   limiter       = true;
    bool   speakerProtect = true;
    bool   bypass        = false;
};

struct BiquadCoeffs {
    double b0 = 1.0, b1 = 0.0, b2 = 0.0, a1 = 0.0, a2 = 0.0;
};

struct BiquadState {
    double z1 = 0.0, z2 = 0.0;
};

inline double ClampFreq(double fs, double f) {
    const double lo = 10.0;
    const double hi = fs * 0.45;
    if (f < lo) f = lo;
    if (f > hi) f = hi;
    return f;
}

inline BiquadCoeffs NormalizeBiquad(double b0, double b1, double b2,
                                    double a0, double a1, double a2) {
    BiquadCoeffs c;
    if (std::fabs(a0) < 1e-12) return c;  // 退化 -> 直通
    const double inv = 1.0 / a0;
    c.b0 = b0 * inv;
    c.b1 = b1 * inv;
    c.b2 = b2 * inv;
    c.a1 = a1 * inv;
    c.a2 = a2 * inv;
    return c;
}

// RBJ Audio EQ Cookbook：peaking / shelving / highpass
inline BiquadCoeffs DesignPeaking(double fs, double f0, double q, double gainDb) {
    f0 = ClampFreq(fs, f0);
    const double A     = std::pow(10.0, gainDb / 40.0);
    const double w0    = 2.0 * kPi * f0 / fs;
    const double cw    = std::cos(w0);
    const double sw    = std::sin(w0);
    const double alpha = sw / (2.0 * q);
    return NormalizeBiquad(1.0 + alpha * A, -2.0 * cw, 1.0 - alpha * A,
                           1.0 + alpha / A, -2.0 * cw, 1.0 - alpha / A);
}

inline BiquadCoeffs DesignLowShelf(double fs, double f0, double q, double gainDb) {
    f0 = ClampFreq(fs, f0);
    const double A     = std::pow(10.0, gainDb / 40.0);
    const double w0    = 2.0 * kPi * f0 / fs;
    const double cw    = std::cos(w0);
    const double sw    = std::sin(w0);
    const double alpha = sw / (2.0 * q);
    const double sqA   = std::sqrt(A);
    const double t     = 2.0 * sqA * alpha;

    const double b0 = A * ((A + 1.0) - (A - 1.0) * cw + t);
    const double b1 = 2.0 * A * ((A - 1.0) - (A + 1.0) * cw);
    const double b2 = A * ((A + 1.0) - (A - 1.0) * cw - t);
    const double a0 = (A + 1.0) + (A - 1.0) * cw + t;
    const double a1 = -2.0 * ((A - 1.0) + (A + 1.0) * cw);
    const double a2 = (A + 1.0) + (A - 1.0) * cw - t;
    return NormalizeBiquad(b0, b1, b2, a0, a1, a2);
}

inline BiquadCoeffs DesignHighShelf(double fs, double f0, double q, double gainDb) {
    f0 = ClampFreq(fs, f0);
    const double A     = std::pow(10.0, gainDb / 40.0);
    const double w0    = 2.0 * kPi * f0 / fs;
    const double cw    = std::cos(w0);
    const double sw    = std::sin(w0);
    const double alpha = sw / (2.0 * q);
    const double sqA   = std::sqrt(A);
    const double t     = 2.0 * sqA * alpha;

    const double b0 = A * ((A + 1.0) + (A - 1.0) * cw + t);
    const double b1 = -2.0 * A * ((A - 1.0) + (A + 1.0) * cw);
    const double b2 = A * ((A + 1.0) + (A - 1.0) * cw - t);
    const double a0 = (A + 1.0) - (A - 1.0) * cw + t;
    const double a1 = 2.0 * ((A - 1.0) - (A + 1.0) * cw);
    const double a2 = (A + 1.0) - (A - 1.0) * cw - t;
    return NormalizeBiquad(b0, b1, b2, a0, a1, a2);
}

inline BiquadCoeffs DesignHighPass(double fs, double f0, double q) {
    f0 = ClampFreq(fs, f0);
    const double w0    = 2.0 * kPi * f0 / fs;
    const double cw    = std::cos(w0);
    const double sw    = std::sin(w0);
    const double alpha = sw / (2.0 * q);
    const double b0 = (1.0 + cw) * 0.5;
    const double b1 = -(1.0 + cw);
    const double b2 = (1.0 + cw) * 0.5;
    const double a0 = 1.0 + alpha;
    const double a1 = -2.0 * cw;
    const double a2 = 1.0 - alpha;
    return NormalizeBiquad(b0, b1, b2, a0, a1, a2);
}

// 一条完整的处理链（与采样率绑定）。由非实时线程构建，实时线程只读。
struct Chain {
    BiquadCoeffs filters[kMaxFilters];
    int          count   = 0;
    double       preamp  = 1.0;      // 线性增益
    bool         limiter = true;
    double       threshold = 1.0;    // 线性阈值
    double       attack   = 0.5;     // 平滑系数 (0..1]
    double       release  = 0.002;
    bool         bypass   = false;
};

inline double DbToLinear(double db) { return std::pow(10.0, db / 20.0); }

inline double SmoothingCoeff(double ms, double fs) {
    if (ms <= 0.0 || fs <= 0.0) return 1.0;
    const double c = 1.0 - std::exp(-1.0 / (ms * 0.001 * fs));
    if (c < 0.0) return 0.0;
    if (c > 1.0) return 1.0;
    return c;
}

// 由参数 + 采样率构建系数链（非实时）
inline Chain BuildChain(double fs, const EqParams& p) {
    Chain ch;
    ch.bypass  = p.bypass || fs <= 0.0;
    ch.preamp  = DbToLinear(p.preampDb);
    ch.limiter = p.limiter;
    ch.threshold = DbToLinear(kLimiterThresholdDb);
    ch.attack    = SmoothingCoeff(kLimiterAttackMs, fs);
    ch.release   = SmoothingCoeff(kLimiterReleaseMs, fs);
    if (ch.bypass) return ch;

    if (p.speakerProtect) {
        ch.filters[ch.count++] = DesignHighPass(fs, kProtectFreq, kProtectQ);
    }
    for (int i = 0; i < kNumBands; ++i) {
        if (std::fabs(p.bandGainDb[i]) < 0.01) continue;
        ch.filters[ch.count++] = DesignPeaking(fs, kBandFreqs[i], kBandQ, p.bandGainDb[i]);
    }
    if (std::fabs(p.bassDb) > 0.01) {
        ch.filters[ch.count++] = DesignLowShelf(fs, kBassFreq, kBassQ, p.bassDb);
    }
    if (std::fabs(p.trebleDb) > 0.01) {
        ch.filters[ch.count++] = DesignHighShelf(fs, kTrebleFreq, kTrebleQ, p.trebleDb);
    }
    return ch;
}

// 幅频响应（dB），用于界面画曲线 / 单元测试校核
inline double ChainMagnitudeDb(const Chain& ch, double fs, double f) {
    const double w = 2.0 * kPi * f / fs;
    const double cw = std::cos(w), sw = std::sin(w);
    const double c2w = std::cos(2.0 * w), s2w = std::sin(2.0 * w);
    double mag2 = 1.0;
    for (int i = 0; i < ch.count; ++i) {
        const BiquadCoeffs& c = ch.filters[i];
        const double nr = c.b0 + c.b1 * cw + c.b2 * c2w;
        const double ni = -(c.b1 * sw + c.b2 * s2w);
        const double dr = 1.0 + c.a1 * cw + c.a2 * c2w;
        const double di = -(c.a1 * sw + c.a2 * s2w);
        const double num = nr * nr + ni * ni;
        const double den = dr * dr + di * di;
        mag2 *= (den > 1e-30) ? (num / den) : 0.0;
    }
    return 20.0 * std::log10(std::sqrt(mag2) * ch.preamp + 1e-30);
}

// 实时处理器：每个实例持有自己的滤波器状态，处理交错 float PCM
class EqProcessor {
public:
    EqProcessor() {
#ifdef _WIN32
        InitializeSRWLock(&lock_);
#endif
        Reset();
    }

    void Reset() {
        for (int c = 0; c < kMaxChannels; ++c) {
            for (int i = 0; i < kMaxFilters; ++i) {
                state_[c][i].z1 = 0.0;
                state_[c][i].z2 = 0.0;
            }
        }
        envGain_  = 1.0;
        fadeGain_ = 1.0;
        fadeStep_ = 1.0;
        pending_  = false;
        hasChain_ = false;
        active_ = Chain();
        staging_ = Chain();
    }

    // 非实时线程调用：登记新系数，实时线程在下一个处理边界淡出/淡入切换
    void SetChain(const Chain& c, double fs) {
        double step = (fs > 0.0 && kFadeMs > 0.0) ? (1.0 / (kFadeMs * 0.001 * fs)) : 1.0;
        if (step > 1.0) step = 1.0;
#ifdef _WIN32
        AcquireSRWLockExclusive(&lock_);
        staging_ = c;
        pending_ = true;
        pendingStep_ = step;
        ReleaseSRWLockExclusive(&lock_);
#else
        staging_ = c;
        pending_ = true;
        pendingStep_ = step;
#endif
    }

    bool HasChain() const { return hasChain_; }

    // 处理交错 float 缓冲（就地）
    void Process(float* buf, int channels, int frames) {
        if (!buf || channels <= 0 || frames <= 0) return;
        if (channels > kMaxChannels) channels = kMaxChannels;
        if (!hasChain_ && !pending_) return;  // 还没装过参数：完全直通

        for (int f = 0; f < frames; ++f) {
            // ---- 需要切换系数时（只在淡出到 0 之后）----
            if (fadeGain_ <= 0.0 && pending_) {
                TrySwapChain();
            }

            const bool active = hasChain_ && !active_.bypass;
            float* frame = buf + static_cast<size_t>(f) * channels;
            double peak = 0.0;

            for (int c = 0; c < channels; ++c) {
                double x = static_cast<double>(frame[c]);
                if (active) {
                    x *= active_.preamp;
                    for (int i = 0; i < active_.count; ++i) {
                        const BiquadCoeffs& cf = active_.filters[i];
                        BiquadState& st = state_[c][i];
                        const double y = cf.b0 * x + st.z1;
                        st.z1 = cf.b1 * x - cf.a1 * y + st.z2;
                        st.z2 = cf.b2 * x - cf.a2 * y;
                        x = y;
                    }
                }
                if (std::fabs(x) < 1e-20) x = 0.0;  // 防 denormal 拖慢实时线程
                frame[c] = static_cast<float>(x);
                const double ax = (x < 0.0) ? -x : x;
                if (ax > peak) peak = ax;
            }

            if (active && active_.limiter) {
                // 峰值包络，跨声道共享增益，保持声像
                const double coeff  = (peak > envGain_) ? active_.attack : active_.release;
                const double target = (peak > active_.threshold) ? (active_.threshold / peak) : 1.0;
                envGain_ += (target - envGain_) * coeff;
                if (envGain_ > 1.0) envGain_ = 1.0;
                if (envGain_ < 0.0) envGain_ = 0.0;
                for (int c = 0; c < channels; ++c) {
                    double y = static_cast<double>(frame[c]) * envGain_;
                    if (y > 0.999) y = 0.999;
                    if (y < -0.999) y = -0.999;
                    frame[c] = static_cast<float>(y);
                }
            } else {
                envGain_ = 1.0;
            }

            // ---- 淡出 / 淡入 ----
            if (pending_) {
                if (fadeGain_ > 0.0) {
                    fadeGain_ -= fadeStep_;
                    if (fadeGain_ < 0.0) fadeGain_ = 0.0;
                }
                ScaleFrame(frame, channels, fadeGain_);
            } else if (fadeGain_ < 1.0) {
                fadeGain_ += fadeStep_;
                if (fadeGain_ > 1.0) fadeGain_ = 1.0;
                ScaleFrame(frame, channels, fadeGain_);
            }
        }
    }

private:
    static void ScaleFrame(float* frame, int channels, double g) {
        for (int c = 0; c < channels; ++c) {
            frame[c] = static_cast<float>(static_cast<double>(frame[c]) * g);
        }
    }

    void TrySwapChain() {
        bool swapped = false;
#ifdef _WIN32
        if (TryAcquireSRWLockExclusive(&lock_)) {
            if (pending_) {
                active_ = staging_;
                pending_ = false;
                fadeStep_ = pendingStep_;
                pendingStep_ = 1.0;
                swapped = true;
            }
            ReleaseSRWLockExclusive(&lock_);
        }
#else
        active_ = staging_;
        pending_ = false;
        fadeStep_ = pendingStep_;
        swapped = true;
#endif
        if (swapped) {
            for (int c = 0; c < kMaxChannels; ++c)
                for (int i = 0; i < kMaxFilters; ++i) {
                    state_[c][i].z1 = 0.0;
                    state_[c][i].z2 = 0.0;
                }
            envGain_ = 1.0;
            hasChain_ = true;
        }
    }

    BiquadState state_[kMaxChannels][kMaxFilters];
    Chain       active_{};
    Chain       staging_{};
    double      envGain_     = 1.0;
    double      fadeGain_    = 1.0;
    double      fadeStep_    = 1.0;
    double      pendingStep_ = 1.0;
    bool        pending_     = false;
    bool        hasChain_    = false;
#ifdef _WIN32
    SRWLOCK     lock_{};
#endif
};

}  // namespace shengsound
