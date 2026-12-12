#include <rccfrg/audio/effects.hpp>

#include <miniaudio.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <vector>

namespace rccfrg::audio {

namespace {

constexpr std::uint32_t kBlock = 64; // отсчётов: частоты, обратная связь и размер меняются раз в блок
constexpr float kMinChange = 0.02f; // с: «сразу» — тоже плавно, без щелчка
constexpr float kQuietLevel = 1e-5f; // ниже — хвост затих
constexpr float kQuietSeconds = 0.25f; // столько тишины на входе и выходе — цепочка спит
constexpr double kFilterQ = 0.70710678; // фильтры среза — Баттерворт

// Freeverb (Jezar at Dreampoint, общественное достояние): длины фильтров для 44,1 кГц, у правого канала — длиннее на
// kStereoSpread; масштабы громкости, размера и глушения.
constexpr std::array<std::uint32_t, 8> kCombTuning = {1116, 1188, 1277, 1356, 1422, 1491, 1557, 1617};
constexpr std::array<std::uint32_t, 4> kAllpassTuning = {556, 441, 341, 225};
constexpr std::uint32_t kStereoSpread = 23;
constexpr float kFixedGain = 0.015f;
constexpr float kScaleWet = 3.0f;
constexpr float kScaleDamp = 0.4f;
constexpr float kScaleRoom = 0.28f;
constexpr float kOffsetRoom = 0.7f;
constexpr float kAllpassFeedback = 0.5f;

// Значение, которое за заданное число отсчётов линейно доходит до цели.
struct Ramp {
    float value = 0.0f;
    float target = 0.0f;
    float step = 0.0f;

    void jump(float v) noexcept {
        value = v;
        target = v;
        step = 0.0f;
    }
    void to(float t, float frames) noexcept {
        target = t;
        step = frames >= 1.0f ? (t - value) / frames : 0.0f;
        if (step == 0.0f) {
            value = t;
        }
    }
    [[nodiscard]] bool moving() const noexcept { return value != target; }
    // Сдвинуть на n отсчётов; новое значение.
    float advance(std::uint32_t n) noexcept {
        if (value != target) {
            value += step * static_cast<float>(n);
            if ((step > 0.0f && value >= target) || (step < 0.0f && value <= target)) {
                value = target;
            }
        }
        return value;
    }
    // «Узла нет»: и сейчас, и в цели — ноль.
    [[nodiscard]] bool off() const noexcept { return value == 0.0f && target == 0.0f; }
};

float flushDenormal(float value) noexcept {
    return std::abs(value) < 1e-15f ? 0.0f : value;
}

struct Comb {
    std::vector<float> buffer;
    std::uint32_t index = 0;
    float store = 0.0f;

    float process(float input, float feedback, float damp) noexcept {
        const float output = buffer[index];
        store = flushDenormal(output * (1.0f - damp) + store * damp);
        buffer[index] = input + store * feedback;
        if (++index == buffer.size()) {
            index = 0;
        }
        return output;
    }
    void clear() noexcept {
        std::fill(buffer.begin(), buffer.end(), 0.0f);
        store = 0.0f;
        index = 0;
    }
};

struct Allpass {
    std::vector<float> buffer;
    std::uint32_t index = 0;

    float process(float input) noexcept {
        const float stored = buffer[index];
        const float output = stored - input;
        buffer[index] = flushDenormal(input + stored * kAllpassFeedback);
        if (++index == buffer.size()) {
            index = 0;
        }
        return output;
    }
    void clear() noexcept {
        std::fill(buffer.begin(), buffer.end(), 0.0f);
        index = 0;
    }
};

std::uint32_t scaled(std::uint32_t frames44k, std::uint32_t sampleRate) noexcept {
    return std::max<std::uint32_t>(
        1, static_cast<std::uint32_t>(std::lround(static_cast<double>(frames44k) * sampleRate / 44100.0)));
}

} // namespace

struct EffectChain::Impl {
    std::uint32_t rate = 48000;
    std::uint32_t channels = 2;

    Ramp share;
    Ramp dry;
    // Фильтры среза: доля фильтрованного (0 — фильтра нет) и частота (log2 Гц).
    struct Cut {
        Ramp amount;
        Ramp logHz;
        float applied = 0.0f; // частота, на которую настроены коэффициенты
        bool live = false; // состояние фильтра — от недавнего звука
    };
    Cut highpass;
    Cut lowpass;
    ma_hpf2 hpf{};
    ma_lpf2 lpf{};
    bool hpfReady = false;
    bool lpfReady = false;
    // Полоса эквалайзера: усиление 0 дБ — фильтр не меняет звук.
    Ramp eqGain;
    Ramp eqLogHz;
    Ramp eqQ;
    std::array<float, 3> eqApplied{0.0f, 0.0f, 0.0f};
    bool eqLive = false;
    ma_peak2 peak{};
    bool peakReady = false;
    // Эхо: кольцевой буфер на каналы, задержка в отсчётах (дробная), в обратной связи — мягкий фильтр низких.
    std::vector<float> echoBuffer;
    std::uint32_t echoSize = 0;
    std::uint32_t echoWrite = 0;
    std::vector<float> echoDamp;
    float echoDampCoeff = 0.5f;
    Ramp echoDelay; // отсчёты
    Ramp echoFeedback;
    Ramp echoLevel;
    bool echoLive = false;
    // Реверберация.
    std::array<Comb, 8> combL;
    std::array<Comb, 8> combR;
    std::array<Allpass, 4> allpassL;
    std::array<Allpass, 4> allpassR;
    Ramp roomFeedback;
    Ramp roomDamp;
    Ramp reverbWidth;
    Ramp reverbLevel;
    bool reverbLive = false;
    // Тишина.
    std::uint32_t silentFrames = 0;
    bool asleep = false;
    // Буферы блока.
    std::vector<float> zeros;
    std::vector<float> filtered;
    std::vector<float> scratch;
    std::vector<float> echoOut;
    std::vector<float> reverbOut;

    Impl(std::uint32_t sampleRate, std::uint32_t channelCount)
        : rate(std::max<std::uint32_t>(8000, sampleRate)), channels(std::max<std::uint32_t>(1, channelCount)) {
        const std::size_t block = static_cast<std::size_t>(kBlock) * channels;
        zeros.assign(block, 0.0f);
        filtered.assign(block, 0.0f);
        scratch.assign(block, 0.0f);
        echoOut.assign(block, 0.0f);
        reverbOut.assign(block, 0.0f);
        const ma_hpf2_config hpfConfig = ma_hpf2_config_init(ma_format_f32, channels, rate, 100.0, kFilterQ);
        hpfReady = ma_hpf2_init(&hpfConfig, nullptr, &hpf) == MA_SUCCESS;
        const ma_lpf2_config lpfConfig = ma_lpf2_config_init(ma_format_f32, channels, rate, 5000.0, kFilterQ);
        lpfReady = ma_lpf2_init(&lpfConfig, nullptr, &lpf) == MA_SUCCESS;
        const ma_peak2_config peakConfig = ma_peak2_config_init(ma_format_f32, channels, rate, 0.0, 1.0, 1000.0);
        peakReady = ma_peak2_init(&peakConfig, nullptr, &peak) == MA_SUCCESS;
        echoSize = static_cast<std::uint32_t>(std::ceil(kMaxEchoDelay * static_cast<float>(rate))) + 2;
        echoBuffer.assign(static_cast<std::size_t>(echoSize) * channels, 0.0f);
        echoDamp.assign(channels, 0.0f);
        // Повторы эха глуше: срез около 5 кГц в обратной связи.
        echoDampCoeff = 1.0f - std::exp(-2.0f * 3.14159265f * 5000.0f / static_cast<float>(rate));
        for (std::size_t i = 0; i < combL.size(); ++i) {
            combL[i].buffer.assign(scaled(kCombTuning[i], rate), 0.0f);
            combR[i].buffer.assign(scaled(kCombTuning[i] + kStereoSpread, rate), 0.0f);
        }
        for (std::size_t i = 0; i < allpassL.size(); ++i) {
            allpassL[i].buffer.assign(scaled(kAllpassTuning[i], rate), 0.0f);
            allpassR[i].buffer.assign(scaled(kAllpassTuning[i] + kStereoSpread, rate), 0.0f);
        }
        dry.jump(1.0f);
        eqQ.jump(1.0f);
        eqLogHz.jump(std::log2(1000.0f));
        reverbWidth.jump(1.0f);
        roomFeedback.jump(kOffsetRoom + kScaleRoom * 0.5f);
        roomDamp.jump(kScaleDamp * 0.5f);
    }

    ~Impl() {
        if (peakReady) {
            ma_peak2_uninit(&peak, nullptr);
        }
        if (lpfReady) {
            ma_lpf2_uninit(&lpf, nullptr);
        }
        if (hpfReady) {
            ma_hpf2_uninit(&hpf, nullptr);
        }
    }

    Impl(const Impl&) = delete;
    Impl& operator=(const Impl&) = delete;

    [[nodiscard]] float clampHz(float hz) const noexcept {
        return std::clamp(hz, 10.0f, 0.45f * static_cast<float>(rate));
    }

    // Фильтр среза: hz 0 — выключить (доля к нулю), иначе — включить или сдвинуть частоту.
    void setCut(Cut& cut, float hz, float frames) noexcept {
        if (hz <= 0.0f) {
            cut.amount.to(0.0f, frames);
            return;
        }
        const float logHz = std::log2(clampHz(hz));
        if (cut.amount.off()) {
            cut.logHz.jump(logHz); // фильтра не слышно — частота сразу
        } else {
            cut.logHz.to(logHz, frames);
        }
        cut.amount.to(1.0f, frames);
    }

    void set(const EffectPreset& preset, float newShare, float seconds) noexcept {
        const float frames = std::max(seconds, kMinChange) * static_cast<float>(rate);
        share.to(std::clamp(newShare, 0.0f, 1.0f), frames);
        dry.to(std::clamp(preset.dry, 0.0f, 1.0f), frames);
        setCut(highpass, preset.highpass, frames);
        setCut(lowpass, preset.lowpass, frames);
        const float gain = std::clamp(preset.eqGain, -24.0f, 24.0f);
        const float eqHz = std::log2(clampHz(preset.eqFrequency));
        const float q = std::clamp(preset.eqQ, 0.1f, 10.0f);
        if (eqGain.off()) {
            eqLogHz.jump(eqHz); // при 0 дБ полоса не меняет звук — частота и ширина сразу
            eqQ.jump(q);
        } else {
            eqLogHz.to(eqHz, frames);
            eqQ.to(q, frames);
        }
        eqGain.to(gain, frames);
        const float delay = std::clamp(preset.echoDelay, 0.0f, kMaxEchoDelay) * static_cast<float>(rate);
        const float echo = delay >= 1.0f ? std::clamp(preset.echoLevel, 0.0f, 1.0f) : 0.0f;
        if (echo > 0.0f) {
            if (echoLevel.off()) {
                echoDelay.jump(delay);
            } else {
                echoDelay.to(delay, frames);
            }
        }
        echoLevel.to(echo, frames);
        echoFeedback.to(std::clamp(preset.echoFeedback, 0.0f, 0.9f), frames);
        roomFeedback.to(kOffsetRoom + kScaleRoom * std::clamp(preset.reverbSize, 0.0f, 1.0f), frames);
        roomDamp.to(kScaleDamp * std::clamp(preset.reverbDamping, 0.0f, 1.0f), frames);
        reverbWidth.to(std::clamp(preset.reverbWidth, 0.0f, 1.0f), frames);
        reverbLevel.to(std::clamp(preset.reverbLevel, 0.0f, 1.0f), frames);
    }

    [[nodiscard]] bool bypassed() const noexcept { return share.off(); }

    // Все громкости и частоты — на n отсчётов вперёд (цепочка спит или обойдена).
    void skip(std::uint32_t n) noexcept {
        for (Ramp* ramp :
             {&share, &dry, &highpass.amount, &highpass.logHz, &lowpass.amount, &lowpass.logHz, &eqGain, &eqLogHz, &eqQ,
              &echoDelay, &echoFeedback, &echoLevel, &roomFeedback, &roomDamp, &reverbWidth, &reverbLevel}) {
            ramp->advance(n);
        }
    }

    // Узлы засыпают: следующий звук начнёт их с чистых буферов (их содержимое давно не слышно).
    void sleepNodes() noexcept {
        highpass.live = false;
        lowpass.live = false;
        eqLive = false;
        echoLive = false;
        reverbLive = false;
    }

    // Фильтр среза на блоке filtered (n отсчётов): y = x + доля·(фильтр(x) − x).
    template <class Filter, class Reinit, class Run>
    void runCut(Cut& cut, Filter& filter, Reinit reinit, Run run, std::uint32_t n) noexcept {
        const float a0 = cut.amount.value;
        const float a1 = cut.amount.advance(n);
        const float logHz = cut.logHz.advance(n);
        if (a0 == 0.0f && a1 == 0.0f) {
            cut.live = false;
            return;
        }
        const float hz = std::exp2(logHz);
        if (!cut.live || std::abs(hz - cut.applied) > cut.applied * 0.001f) {
            reinit(filter, hz);
            cut.applied = hz;
        }
        if (!cut.live) {
            ma_biquad_clear_cache(&filter.bq);
            cut.live = true;
        }
        run(filter, scratch.data(), filtered.data(), n);
        const float step = (a1 - a0) / static_cast<float>(n);
        for (std::uint32_t i = 0; i < n; ++i) {
            const float a = a0 + step * static_cast<float>(i + 1);
            for (std::uint32_t c = 0; c < channels; ++c) {
                const std::size_t k = static_cast<std::size_t>(i) * channels + c;
                filtered[k] += a * (scratch[k] - filtered[k]);
            }
        }
    }

    void runEq(std::uint32_t n) noexcept {
        const float g0 = eqGain.value;
        const float gain = eqGain.advance(n);
        const float logHz = eqLogHz.advance(n);
        const float q = eqQ.advance(n);
        if (g0 == 0.0f && gain == 0.0f) {
            eqLive = false;
            return;
        }
        const float hz = std::exp2(logHz);
        if (!eqLive || gain != eqApplied[0] || hz != eqApplied[1] || q != eqApplied[2]) {
            const ma_peak2_config config = ma_peak2_config_init(ma_format_f32, channels, rate, gain, q, hz);
            ma_peak2_reinit(&config, &peak);
            eqApplied = {gain, hz, q};
        }
        if (!eqLive) {
            ma_biquad_clear_cache(&peak.bq);
            eqLive = true;
        }
        ma_peak2_process_pcm_frames(&peak, scratch.data(), filtered.data(), n);
        std::copy_n(scratch.begin(), static_cast<std::size_t>(n) * channels, filtered.begin());
    }

    void runEcho(std::uint32_t n) noexcept {
        const float l0 = echoLevel.value;
        const float l1 = echoLevel.advance(n);
        const float d0 = echoDelay.value;
        const float d1 = echoDelay.advance(n);
        const float feedback = echoFeedback.advance(n);
        if (l0 == 0.0f && l1 == 0.0f) {
            echoLive = false;
            std::fill_n(echoOut.begin(), static_cast<std::size_t>(n) * channels, 0.0f);
            return;
        }
        if (!echoLive) {
            std::fill(echoBuffer.begin(), echoBuffer.end(), 0.0f);
            std::fill(echoDamp.begin(), echoDamp.end(), 0.0f);
            echoLive = true;
        }
        const float levelStep = (l1 - l0) / static_cast<float>(n);
        const float delayStep = (d1 - d0) / static_cast<float>(n);
        for (std::uint32_t i = 0; i < n; ++i) {
            const float level = l0 + levelStep * static_cast<float>(i + 1);
            const float delay =
                std::clamp(d0 + delayStep * static_cast<float>(i + 1), 1.0f, static_cast<float>(echoSize - 2));
            float position = static_cast<float>(echoWrite) - delay;
            if (position < 0.0f) {
                position += static_cast<float>(echoSize);
            }
            const auto index = static_cast<std::uint32_t>(position);
            const float fraction = position - static_cast<float>(index);
            const std::uint32_t next = index + 1 == echoSize ? 0 : index + 1;
            for (std::uint32_t c = 0; c < channels; ++c) {
                const float a = echoBuffer[static_cast<std::size_t>(index) * channels + c];
                const float b = echoBuffer[static_cast<std::size_t>(next) * channels + c];
                const float echo = a + fraction * (b - a);
                float& damp = echoDamp[c];
                damp = flushDenormal(damp + echoDampCoeff * (echo - damp));
                const std::size_t k = static_cast<std::size_t>(i) * channels + c;
                echoBuffer[static_cast<std::size_t>(echoWrite) * channels + c] = filtered[k] + feedback * damp;
                echoOut[k] = echo * level;
            }
            if (++echoWrite == echoSize) {
                echoWrite = 0;
            }
        }
    }

    void runReverb(std::uint32_t n) noexcept {
        const float l0 = reverbLevel.value;
        const float l1 = reverbLevel.advance(n);
        const float feedback = roomFeedback.advance(n);
        const float damp = roomDamp.advance(n);
        const float width = reverbWidth.advance(n);
        if (l0 == 0.0f && l1 == 0.0f) {
            reverbLive = false;
            std::fill_n(reverbOut.begin(), static_cast<std::size_t>(n) * channels, 0.0f);
            return;
        }
        if (!reverbLive) {
            for (std::size_t i = 0; i < combL.size(); ++i) {
                combL[i].clear();
                combR[i].clear();
            }
            for (std::size_t i = 0; i < allpassL.size(); ++i) {
                allpassL[i].clear();
                allpassR[i].clear();
            }
            reverbLive = true;
        }
        const float inputGain = kFixedGain * 2.0f / static_cast<float>(channels);
        const float levelStep = (l1 - l0) / static_cast<float>(n);
        for (std::uint32_t i = 0; i < n; ++i) {
            const float level = (l0 + levelStep * static_cast<float>(i + 1)) * kScaleWet;
            const float wet1 = level * (width * 0.5f + 0.5f);
            const float wet2 = level * ((1.0f - width) * 0.5f);
            const std::size_t frame = static_cast<std::size_t>(i) * channels;
            float input = 0.0f;
            for (std::uint32_t c = 0; c < channels; ++c) {
                input += filtered[frame + c];
            }
            input *= inputGain;
            float left = 0.0f;
            float right = 0.0f;
            for (std::size_t k = 0; k < combL.size(); ++k) {
                left += combL[k].process(input, feedback, damp);
                right += combR[k].process(input, feedback, damp);
            }
            for (std::size_t k = 0; k < allpassL.size(); ++k) {
                left = allpassL[k].process(left);
                right = allpassR[k].process(right);
            }
            const float outLeft = left * wet1 + right * wet2;
            const float outRight = right * wet1 + left * wet2;
            if (channels == 1) {
                reverbOut[frame] = 0.5f * (outLeft + outRight);
            } else {
                for (std::uint32_t c = 0; c < channels; ++c) {
                    reverbOut[frame + c] = c % 2 == 0 ? outLeft : outRight;
                }
            }
        }
    }

    // Блок до kBlock отсчётов.
    void processBlock(const float* in, float* out, std::uint32_t n) noexcept {
        const std::size_t count = static_cast<std::size_t>(n) * channels;
        std::copy_n(in, count, filtered.begin());
        runCut(
            highpass, hpf,
            [this](ma_hpf2& filter, float hz) {
                const ma_hpf2_config config = ma_hpf2_config_init(ma_format_f32, channels, rate, hz, kFilterQ);
                ma_hpf2_reinit(&config, &filter);
            },
            [](ma_hpf2& filter, float* to, const float* from, std::uint32_t frames) {
                ma_hpf2_process_pcm_frames(&filter, to, from, frames);
            },
            n);
        runCut(
            lowpass, lpf,
            [this](ma_lpf2& filter, float hz) {
                const ma_lpf2_config config = ma_lpf2_config_init(ma_format_f32, channels, rate, hz, kFilterQ);
                ma_lpf2_reinit(&config, &filter);
            },
            [](ma_lpf2& filter, float* to, const float* from, std::uint32_t frames) {
                ma_lpf2_process_pcm_frames(&filter, to, from, frames);
            },
            n);
        runEq(n);
        runEcho(n);
        runReverb(n);
        const float s0 = share.value;
        const float s1 = share.advance(n);
        const float dry0 = dry.value;
        const float dry1 = dry.advance(n);
        const float shareStep = (s1 - s0) / static_cast<float>(n);
        const float dryStep = (dry1 - dry0) / static_cast<float>(n);
        for (std::uint32_t i = 0; i < n; ++i) {
            const float s = s0 + shareStep * static_cast<float>(i + 1);
            const float d = dry0 + dryStep * static_cast<float>(i + 1);
            for (std::uint32_t c = 0; c < channels; ++c) {
                const std::size_t k = static_cast<std::size_t>(i) * channels + c;
                const float processed = d * filtered[k] + echoOut[k] + reverbOut[k];
                out[k] = in[k] + s * (processed - in[k]);
            }
        }
    }

    void process(const float* in, float* out, std::uint32_t frames) noexcept {
        const std::size_t count = static_cast<std::size_t>(frames) * channels;
        if (share.off()) {
            // Без эффекта — звук как есть; узлы начнут с чистых буферов, когда эффект вернётся.
            if (in != nullptr) {
                std::memcpy(out, in, count * sizeof(float));
            } else {
                std::fill_n(out, count, 0.0f);
            }
            skip(frames);
            sleepNodes();
            silentFrames = 0;
            asleep = false;
            return;
        }
        const bool silentIn = in == nullptr || std::all_of(in, in + count, [](float v) { return v == 0.0f; });
        if (silentIn && asleep) {
            std::fill_n(out, count, 0.0f);
            skip(frames);
            return;
        }
        if (asleep) {
            asleep = false;
            sleepNodes();
        }
        std::uint32_t done = 0;
        while (done < frames) {
            const std::uint32_t n = std::min(kBlock, frames - done);
            const std::size_t offset = static_cast<std::size_t>(done) * channels;
            processBlock(in != nullptr ? in + offset : zeros.data(), out + offset, n);
            done += n;
        }
        // Тишина на входе и выходе дольше kQuietSeconds — засыпаем до следующего звука.
        const bool silentOut = std::all_of(out, out + count, [](float v) { return std::abs(v) < kQuietLevel; });
        if (silentIn && silentOut) {
            silentFrames += frames;
            if (static_cast<float>(silentFrames) >= kQuietSeconds * static_cast<float>(rate)) {
                asleep = true;
            }
        } else {
            silentFrames = 0;
        }
    }
};

EffectChain::EffectChain(std::uint32_t sampleRate, std::uint32_t channels)
    : m_impl(std::make_unique<Impl>(sampleRate, channels)) {}

EffectChain::~EffectChain() = default;

void EffectChain::set(const EffectPreset& preset, float share, float seconds) {
    m_impl->set(preset, share, seconds);
}

void EffectChain::process(const float* in, float* out, std::uint32_t frames) {
    m_impl->process(in, out, frames);
}

bool EffectChain::bypassed() const noexcept {
    return m_impl->bypassed();
}

bool EffectChain::quiet() const noexcept {
    return m_impl->asleep;
}

} // namespace rccfrg::audio
