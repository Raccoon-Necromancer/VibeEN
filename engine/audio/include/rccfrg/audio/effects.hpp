#pragma once

// Эффекты на шинах мира (шаг M15c, решение 9 плана M15): эхо, реверберация, фильтры и полоса эквалайзера.
//
// Цепочка одной шины (EffectChain): вход x → фильтр высоких частот → фильтр низких частот → полоса эквалайзера = f;
// эхо e — задержка f с обратной связью (каждый повтор чуть глуше); реверберация r — Freeverb (общественное достояние:
// восемь гребенчатых и четыре всепропускающих фильтра на канал) от f. Пресет: processed = dry·f + echo·e + reverb·r;
// доля смешивает его с исходным: out = x + доля·(processed − x). Доля 0 — эффекта нет: звук идёт как есть, цепочка
// ничего не считает.
//
// Фильтры — miniaudio (ma_hpf2, ma_lpf2, ma_peak2), но не узлами графа: их параметры меняет только поток звука, а
// setter узла miniaudio из главного потока — гонка с ним. Смена пресета плавная: громкости — по отсчётам, частоты
// (по логарифму), обратная связь и размер — блоками по 64 отсчёта; включаемый фильтр нарастает от сухого звука, эхо
// и реверберация — от нуля с чистыми буферами. Пока на входе тишина и хвост затих, цепочка тоже ничего не считает.

#include <cstdint>
#include <memory>

namespace rccfrg::audio {

// Шины с эффектами (решение 6 плана M15): музыка, фон и звуки мира. Звуки интерфейса и джинглы идут мимо эффектов.
enum class EffectBus : std::uint8_t { Music, Ambience, World };
inline constexpr int kEffectBusCount = 3;

// Наибольшая задержка эха, с: буфер эха выделяется заранее (на шину — секунда звука).
inline constexpr float kMaxEchoDelay = 1.0f;

// Параметры пресета. Нули фильтров, усиления полосы, громкостей эха и реверберации — «узла нет».
struct EffectPreset {
    float highpass = 0.0f; // срез фильтра высоких частот, Гц (0 — нет)
    float lowpass = 0.0f; // срез фильтра низких частот, Гц (0 — нет)
    float eqFrequency = 1000.0f; // середина полосы эквалайзера, Гц
    float eqGain = 0.0f; // усиление полосы, дБ (0 — нет)
    float eqQ = 1.0f; // добротность полосы (больше — уже)
    float echoDelay = 0.0f; // задержка эха, с (до kMaxEchoDelay; 0 — эха нет)
    float echoFeedback = 0.0f; // обратная связь 0–0,9: сколько повторов слышно
    float echoLevel = 0.0f; // громкость эха 0–1
    float reverbSize = 0.5f; // размер помещения 0–1 (длина хвоста)
    float reverbDamping = 0.5f; // глушение высоких в хвосте 0–1
    float reverbWidth = 1.0f; // ширина стерео 0–1
    float reverbLevel = 0.0f; // громкость реверберации 0–1 (0 — нет)
    float dry = 1.0f; // прямой звук после фильтров 0–1

    friend bool operator==(const EffectPreset&, const EffectPreset&) = default;
};

// Цепочка эффектов одной шины. Создаётся и меняется (set) одним потоком — потоком звука после подключения к графу;
// создаётся в главном (выделяет буферы).
class EffectChain {
public:
    EffectChain(std::uint32_t sampleRate, std::uint32_t channels);
    ~EffectChain();
    EffectChain(const EffectChain&) = delete;
    EffectChain& operator=(const EffectChain&) = delete;

    // Новая цель: пресет и доля 0–1; переход — за seconds (не короче 20 мс: без щелчка).
    void set(const EffectPreset& preset, float share, float seconds);
    // in и out — отсчёты по каналам подряд; in == nullptr — тишина. in и out не пересекаются.
    void process(const float* in, float* out, std::uint32_t frames);
    // Доля 0 и переход окончен: звук идёт как есть.
    [[nodiscard]] bool bypassed() const noexcept;
    // На входе долго тишина, хвост затих: цепочка не считает.
    [[nodiscard]] bool quiet() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace rccfrg::audio
