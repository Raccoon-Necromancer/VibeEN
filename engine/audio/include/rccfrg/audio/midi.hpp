#pragma once

// MIDI (шаг M15d, решение 10 плана M15): мелодия из файла MIDI (TinyMidiLoader) звучит синтезатором по SoundFont
// (TinySoundFont) в потоке звука — как любой голос музыки, фона или джингла.
//
// Мелодия (MidiSong) разбирается один раз и не меняется: события — по отсчётам частоты синтеза kMidiSampleRate (часы
// синтезатора), темп файла уже учтён. Петля — с метки CC111 (как в RPG Maker) до конца дорожек или из метаданных
// звука (<звук>.meta.json, "loop" — в тиках MIDI). Синтезатор (MidiSynth) у каждого голоса свой: память — при создании
// в главном потоке (копия SoundFont, голоса синтезатора заранее, 16 каналов), в потоке звука он её не выделяет.
// Перемотка (продолжение после боя, стык петли) «догоняет» программы, громкости, панораму, высоту каналов и снова
// берёт ноты, которые на этом месте звучат.

#include <rccfrg/audio/decode.hpp>

#include <array>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

struct tsf;

namespace rccfrg::audio {

// Частота синтеза MIDI: места в мелодии (петля, продолжение после боя) — в её отсчётах.
inline constexpr int kMidiSampleRate = 44100;
// Голосов синтезатора у одной мелодии: больше — новая нота занимает голос, который дольше всех затихает.
inline constexpr int kMidiVoices = 48;
// После конца дорожек мелодия без петли (джингл) доигрывает затухание нот, но не дольше стольких секунд.
inline constexpr double kMidiTailSeconds = 3.0;

// Файл MIDI ("MThd" в начале).
[[nodiscard]] bool isMidi(std::span<const std::uint8_t> bytes) noexcept;

// Инструмент мелодии: банк (128 — ударные, канал 10) и номер программы 0–127.
struct MidiProgram {
    int bank = 0;
    int program = 0;

    friend auto operator<=>(const MidiProgram&, const MidiProgram&) = default;
};

// Что в файле MIDI: для «Ресурсов», «Проверки» и метаданных.
struct MidiInfo {
    int division = 0; // тиков на четверть
    std::uint64_t ticks = 0; // длина в тиках (до конца дорожек)
    std::uint64_t frames = 0; // длина в отсчётах kMidiSampleRate
    std::optional<std::uint64_t> loopTick; // метка петли CC111
    int notes = 0;
    int channels = 0; // каналов с нотами
    std::vector<MidiProgram> programs; // инструменты, которыми играют ноты, по возрастанию

    [[nodiscard]] double seconds() const noexcept {
        return static_cast<double>(frames) / static_cast<double>(kMidiSampleRate);
    }
};

class MidiSong {
public:
    // Событие канала: тип — как в MIDI (0x80 — отпускание, 0x90 — нажатие, 0xB0 — контроллер, 0xC0 — программа,
    // 0xE0 — высота), a и b — его байты (нота и сила, контроллер и значение, программа); bend — высота 0–16383.
    struct Event {
        std::uint64_t frame = 0;
        std::uint8_t type = 0;
        std::uint8_t channel = 0;
        std::uint8_t a = 0;
        std::uint8_t b = 0;
        std::uint16_t bend = 0;
    };

    // nullptr — не MIDI или файл испорчен (error — что не так).
    [[nodiscard]] static std::shared_ptr<const MidiSong> parse(std::span<const std::uint8_t> bytes,
                                                               std::string* error = nullptr);

    [[nodiscard]] const MidiInfo& info() const noexcept { return m_info; }
    [[nodiscard]] std::span<const Event> events() const noexcept { return m_events; }
    // Длина в отсчётах (конец дорожек).
    [[nodiscard]] std::uint64_t length() const noexcept { return m_info.frames; }
    // Метка CC111 в отсчётах.
    [[nodiscard]] std::optional<std::uint64_t> loopFrame() const noexcept;
    // Тики ↔ отсчёты по темпу файла.
    [[nodiscard]] std::uint64_t ticksToFrames(std::uint64_t tick) const noexcept;
    [[nodiscard]] std::uint64_t framesToTicks(std::uint64_t frame) const noexcept;

private:
    struct Tempo {
        std::uint64_t tick = 0;
        double frame = 0.0;
        double framesPerTick = 0.0;
    };

    MidiInfo m_info;
    std::vector<Event> m_events;
    std::vector<Tempo> m_tempo; // смены темпа по порядку, первая — с тика 0
};

class SoundFont {
public:
    // nullptr — файл не SoundFont 2 или испорчен (error — что не так). Сэмплы переводятся во float: в памяти — вдвое
    // больше файла.
    [[nodiscard]] static std::shared_ptr<const SoundFont> load(std::span<const std::uint8_t> bytes,
                                                               std::string* error = nullptr);
    ~SoundFont();
    SoundFont(const SoundFont&) = delete;
    SoundFont& operator=(const SoundFont&) = delete;

    [[nodiscard]] int presetCount() const noexcept;
    // Есть свой пресет у инструмента.
    [[nodiscard]] bool has(MidiProgram program) const noexcept;
    // Номер пресета, которым звучит инструмент: свой; нет — тот же номер в банке 0; нет и его — ближайший номер того же
    // семейства General MIDI (по 8 номеров), затем ближайший вообще. Ударные (банк 128): свой набор, нет — набор 0,
    // нет и его — первый набор банка 128. −1 — пресетов нет.
    [[nodiscard]] int preset(MidiProgram program) const noexcept;
    // Название пресета, которым звучит инструмент (пусто — пресетов нет).
    [[nodiscard]] std::string presetName(MidiProgram program) const;
    // Пресеты файла: банк и номер.
    [[nodiscard]] std::vector<MidiProgram> presets() const;

    // Для синтезатора: исходник копий (каждая мелодия — своя копия, сэмплы общие).
    [[nodiscard]] tsf* handle() const noexcept { return m_font; }

private:
    explicit SoundFont(tsf* font);

    tsf* m_font = nullptr;
    std::array<int, 128> m_melodic{}; // пресет по номеру программы для банка 0 (с заменой ближайшим)
};

// Инструменты мелодии, которых нет в SoundFont (звучат ближайшими) — для «Проверки».
[[nodiscard]] std::vector<MidiProgram> missingPrograms(const MidiInfo& info, const SoundFont& font);

// Синтезатор одной мелодии. Создаётся в главном потоке (выделяет память), дальше render и seek — только в потоке звука.
class MidiSynth {
public:
    MidiSynth(std::shared_ptr<const SoundFont> font, std::shared_ptr<const MidiSong> song);
    ~MidiSynth();
    MidiSynth(const MidiSynth&) = delete;
    MidiSynth& operator=(const MidiSynth&) = delete;

    [[nodiscard]] bool ready() const noexcept { return m_synth != nullptr; }
    [[nodiscard]] const MidiSong& song() const noexcept { return *m_song; }
    [[nodiscard]] std::uint64_t position() const noexcept { return m_position; }
    [[nodiscard]] std::uint64_t length() const noexcept { return m_song->length(); }

    // frames отсчётов стерео (f32, каналы подряд) с текущего места. Меньше — мелодия кончилась: после конца дорожек
    // звучит затухание нот (не дольше kMidiTailSeconds), потом — 0.
    std::uint64_t render(float* out, std::uint64_t frames) noexcept;
    // Перейти на отсчёт frame: каналы — как в мелодии на этом месте, звучащие там ноты берутся заново. soft — прежние
    // ноты затихают сами (стык петли), иначе обрываются.
    void seek(std::uint64_t frame, bool soft) noexcept;
    // Голосов синтезатора звучит (тесты, отладка).
    [[nodiscard]] int activeVoices() const noexcept;

private:
    void resetChannels(bool soft) noexcept;
    void apply(const MidiSong::Event& event) noexcept;
    void program(int channel, int number) noexcept;

    std::shared_ptr<const SoundFont> m_font;
    std::shared_ptr<const MidiSong> m_song;
    tsf* m_synth = nullptr;
    std::size_t m_next = 0; // следующее событие
    std::uint64_t m_position = 0;
    std::array<std::uint8_t, std::size_t{16} * 128> m_held{}; // нажатые ноты при перемотке: сила по каналу и ноте
};

// Сколько раз синтезатор и разбор MIDI выделяли память с начала программы (тесты: синтез память не выделяет).
[[nodiscard]] std::size_t midiAllocations() noexcept;

// Волна мелодии для «Ресурсов» редактора (как readWaveform): мелодия синтезируется по SoundFont целиком, без затухания
// после конца дорожек; info — стерео, kMidiSampleRate, длина мелодии. nullopt — не MIDI или SoundFont не разобран.
[[nodiscard]] std::optional<Waveform> readMidiWaveform(std::span<const std::uint8_t> midi,
                                                       std::span<const std::uint8_t> soundFont, int columns);

} // namespace rccfrg::audio
