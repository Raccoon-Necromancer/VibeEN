#include <rccfrg/audio/midi.hpp>

#include <tsf_impl.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <set>
#include <utility>

namespace rccfrg::audio {

namespace {

constexpr int kDrumChannel = 9; // канал 10 General MIDI — ударные
constexpr int kDrumBank = 128;
constexpr int kLoopController = 111; // метка петли RPG Maker
constexpr int kChannels = 16;
constexpr double kFramesPerMs = static_cast<double>(kMidiSampleRate) / 1000.0;

// Список сообщений TinyMidiLoader: освобождается одним free (он выделяет их одним массивом).
struct MessagesDeleter {
    void operator()(tml_message* messages) const noexcept { std::free(messages); } // NOLINT(*-no-malloc)
};
using Messages = std::unique_ptr<tml_message, MessagesDeleter>;

} // namespace

bool isMidi(std::span<const std::uint8_t> bytes) noexcept {
    return bytes.size() >= 14 && std::memcmp(bytes.data(), "MThd", 4) == 0;
}

std::size_t midiAllocations() noexcept {
    return rccfrg_tsf_allocations();
}

// ---------------------------------------------------------------------------------------------------- мелодия

std::shared_ptr<const MidiSong> MidiSong::parse(std::span<const std::uint8_t> bytes, std::string* error) {
    const auto fail = [&](const char* what) -> std::shared_ptr<const MidiSong> {
        if (error != nullptr) {
            *error = what;
        }
        return nullptr;
    };
    if (!isMidi(bytes)) {
        return fail("не файл MIDI (нет заголовка MThd)");
    }
    if ((bytes[12] & 0x80) != 0) {
        return fail("время в кадрах SMPTE не поддерживается");
    }
    const int division = (bytes[12] << 8) | bytes[13];
    if (division <= 0 || bytes.size() > static_cast<std::size_t>(std::numeric_limits<int>::max())) {
        return fail("испорчен заголовок MThd");
    }
    const Messages messages(tml_load_memory(bytes.data(), static_cast<int>(bytes.size())));
    if (!messages) {
        return fail("файл MIDI испорчен");
    }

    auto song = std::make_shared<MidiSong>();
    song->m_info.division = division;
    // Темп: TinyMidiLoader даёт время в мс; тики смен темпа восстанавливаются по прежнему темпу (по умолчанию —
    // 120 ударов в минуту).
    double msPerTick = 500.0 / division;
    double tempoMs = 0.0;
    std::uint64_t tempoTick = 0;
    song->m_tempo.push_back({0, 0.0, msPerTick * kFramesPerMs});
    std::uint32_t lastMs = 0;
    std::optional<std::uint32_t> loopMs;
    std::array<int, kChannels> programs{};
    std::array<int, kChannels> banks{};
    std::array<bool, kChannels> sounding{};
    std::set<MidiProgram> used;
    for (const tml_message* m = messages.get(); m != nullptr; m = m->next) {
        lastMs = std::max(lastMs, m->time);
        const auto channel = static_cast<std::uint8_t>(m->channel & 0x0f);
        const auto a = static_cast<std::uint8_t>(m->key & 0x7f);
        const auto b = static_cast<std::uint8_t>(m->velocity & 0x7f);
        Event event{static_cast<std::uint64_t>(std::llround(m->time * kFramesPerMs)), m->type, channel, a, b, 0};
        switch (m->type) {
        case TML_SET_TEMPO: {
            const double ms = m->time;
            tempoTick += static_cast<std::uint64_t>(std::llround(std::max(0.0, ms - tempoMs) / msPerTick));
            tempoMs = ms;
            msPerTick = static_cast<double>(tml_get_tempo_value(const_cast<tml_message*>(m))) / 1000.0 / division;
            if (msPerTick <= 0.0) {
                msPerTick = 500.0 / division;
            }
            Tempo& last = song->m_tempo.back();
            if (last.tick == tempoTick) {
                last.framesPerTick = msPerTick * kFramesPerMs; // смена на том же тике — последняя важнее
            } else {
                song->m_tempo.push_back({tempoTick, ms * kFramesPerMs, msPerTick * kFramesPerMs});
            }
            continue;
        }
        case TML_NOTE_ON:
            if (b > 0) {
                ++song->m_info.notes;
                sounding[channel] = true;
                used.insert(channel == kDrumChannel ? MidiProgram{kDrumBank, programs[channel]}
                                                    : MidiProgram{banks[channel], programs[channel]});
            }
            break;
        case TML_NOTE_OFF:
            break;
        case TML_CONTROL_CHANGE:
            if (a == kLoopController && !loopMs) {
                loopMs = m->time;
            }
            if (a == 0) {
                banks[channel] = b; // выбор банка (старший байт)
            }
            break;
        case TML_PROGRAM_CHANGE:
            programs[channel] = a;
            break;
        case TML_PITCH_BEND:
            event.bend = m->pitch_bend;
            break;
        default:
            continue; // нажим клавиши и канала, конец дорожки — не нужны синтезатору
        }
        song->m_events.push_back(event);
    }
    song->m_info.frames = static_cast<std::uint64_t>(std::llround(lastMs * kFramesPerMs));
    song->m_info.ticks = song->framesToTicks(song->m_info.frames);
    if (loopMs) {
        song->m_info.loopTick = song->framesToTicks(static_cast<std::uint64_t>(std::llround(*loopMs * kFramesPerMs)));
    }
    song->m_info.channels = static_cast<int>(std::count(sounding.begin(), sounding.end(), true));
    song->m_info.programs.assign(used.begin(), used.end());
    return song;
}

std::optional<std::uint64_t> MidiSong::loopFrame() const noexcept {
    if (!m_info.loopTick) {
        return std::nullopt;
    }
    return ticksToFrames(*m_info.loopTick);
}

std::uint64_t MidiSong::ticksToFrames(std::uint64_t tick) const noexcept {
    auto it = std::upper_bound(m_tempo.begin(), m_tempo.end(), tick,
                               [](std::uint64_t value, const Tempo& tempo) { return value < tempo.tick; });
    const Tempo& tempo = *std::prev(it);
    return static_cast<std::uint64_t>(
        std::llround(tempo.frame + static_cast<double>(tick - tempo.tick) * tempo.framesPerTick));
}

std::uint64_t MidiSong::framesToTicks(std::uint64_t frame) const noexcept {
    auto it = std::upper_bound(m_tempo.begin(), m_tempo.end(), static_cast<double>(frame),
                               [](double value, const Tempo& tempo) { return value < tempo.frame; });
    const Tempo& tempo = it == m_tempo.begin() ? m_tempo.front() : *std::prev(it);
    const double ticks = (static_cast<double>(frame) - tempo.frame) / std::max(tempo.framesPerTick, 1e-9);
    return tempo.tick + static_cast<std::uint64_t>(std::llround(std::max(0.0, ticks)));
}

// ---------------------------------------------------------------------------------------------------- SoundFont

SoundFont::SoundFont(tsf* font) : m_font(font) {
    m_melodic.fill(-1);
    std::set<int> numbers; // номера банка 0
    for (int i = 0; i < tsf_get_presetcount(font); ++i) {
        int bank = 0;
        int number = 0;
        if (rccfrg_tsf_preset_number(font, i, &bank, &number) != 0 && bank == 0) {
            numbers.insert(number);
        }
    }
    for (int program = 0; program < 128; ++program) {
        int best = -1;
        int bestDistance = std::numeric_limits<int>::max();
        for (const int number : numbers) {
            // То же семейство General MIDI (8 номеров) ближе любого другого.
            const int distance = std::abs(number - program) + (number / 8 == program / 8 ? 0 : 1000);
            if (distance < bestDistance) {
                best = number;
                bestDistance = distance;
            }
        }
        m_melodic[static_cast<std::size_t>(program)] = best >= 0 ? tsf_get_presetindex(font, 0, best) : -1;
    }
}

SoundFont::~SoundFont() {
    tsf_close(m_font);
}

std::shared_ptr<const SoundFont> SoundFont::load(std::span<const std::uint8_t> bytes, std::string* error) {
    if (bytes.size() < 12 || std::memcmp(bytes.data(), "RIFF", 4) != 0 ||
        std::memcmp(bytes.data() + 8, "sfbk", 4) != 0 ||
        bytes.size() > static_cast<std::size_t>(std::numeric_limits<int>::max())) {
        if (error != nullptr) {
            *error = "не SoundFont 2 (нет заголовка RIFF sfbk)";
        }
        return nullptr;
    }
    tsf* font = tsf_load_memory(bytes.data(), static_cast<int>(bytes.size()));
    if (font == nullptr || tsf_get_presetcount(font) == 0) {
        if (font != nullptr) {
            tsf_close(font);
        }
        if (error != nullptr) {
            *error = "SoundFont испорчен или в нём нет пресетов";
        }
        return nullptr;
    }
    return std::shared_ptr<const SoundFont>(new SoundFont(font));
}

int SoundFont::presetCount() const noexcept {
    return tsf_get_presetcount(m_font);
}

bool SoundFont::has(MidiProgram program) const noexcept {
    return tsf_get_presetindex(m_font, program.bank, program.program) >= 0;
}

int SoundFont::preset(MidiProgram program) const noexcept {
    if (const int own = tsf_get_presetindex(m_font, program.bank, program.program); own >= 0) {
        return own;
    }
    if (program.bank == kDrumBank) {
        if (const int standard = tsf_get_presetindex(m_font, kDrumBank, 0); standard >= 0) {
            return standard;
        }
        for (int i = 0; i < presetCount(); ++i) {
            int bank = 0;
            int number = 0;
            if (rccfrg_tsf_preset_number(m_font, i, &bank, &number) != 0 && bank == kDrumBank) {
                return i;
            }
        }
        return -1;
    }
    const auto number = static_cast<std::size_t>(std::clamp(program.program, 0, 127));
    return m_melodic[number] >= 0 ? m_melodic[number] : (presetCount() > 0 ? 0 : -1);
}

std::string SoundFont::presetName(MidiProgram program) const {
    const char* name = tsf_get_presetname(m_font, preset(program));
    return name != nullptr ? name : std::string();
}

std::vector<MidiProgram> SoundFont::presets() const {
    std::vector<MidiProgram> list;
    for (int i = 0; i < presetCount(); ++i) {
        MidiProgram program;
        if (rccfrg_tsf_preset_number(m_font, i, &program.bank, &program.program) != 0) {
            list.push_back(program);
        }
    }
    std::sort(list.begin(), list.end());
    return list;
}

std::vector<MidiProgram> missingPrograms(const MidiInfo& info, const SoundFont& font) {
    std::vector<MidiProgram> missing;
    for (const MidiProgram& program : info.programs) {
        if (!font.has(program)) {
            missing.push_back(program);
        }
    }
    return missing;
}

// ---------------------------------------------------------------------------------------------------- синтезатор

MidiSynth::MidiSynth(std::shared_ptr<const SoundFont> font, std::shared_ptr<const MidiSong> song)
    : m_font(std::move(font)), m_song(std::move(song)) {
    if (!m_font || !m_song) {
        return;
    }
    m_synth = tsf_copy(m_font->handle());
    if (m_synth == nullptr) {
        return;
    }
    tsf_set_output(m_synth, TSF_STEREO_INTERLEAVED, kMidiSampleRate, 0.0f);
    // Голоса и каналы — заранее: в потоке звука синтезатор память не выделяет.
    if (tsf_set_max_voices(m_synth, kMidiVoices) == 0 || tsf_channel_set_presetindex(m_synth, kChannels - 1, 0) == 0) {
        tsf_close(m_synth);
        m_synth = nullptr;
        return;
    }
    resetChannels(false);
}

MidiSynth::~MidiSynth() {
    if (m_synth != nullptr) {
        tsf_close(m_synth);
    }
}

int MidiSynth::activeVoices() const noexcept {
    return m_synth != nullptr ? tsf_active_voice_count(m_synth) : 0;
}

void MidiSynth::program(int channel, int number) noexcept {
    const MidiProgram wanted = channel == kDrumChannel
                                   ? MidiProgram{kDrumBank, number}
                                   : MidiProgram{tsf_channel_get_preset_bank(m_synth, channel), number};
    if (const int preset = m_font->preset(wanted); preset >= 0) {
        tsf_channel_set_presetindex(m_synth, channel, preset);
    }
}

void MidiSynth::resetChannels(bool soft) noexcept {
    for (int channel = 0; channel < kChannels; ++channel) {
        if (soft) {
            tsf_channel_note_off_all(m_synth, channel);
        } else {
            tsf_channel_sounds_off_all(m_synth, channel);
        }
        tsf_channel_midi_control(m_synth, channel, 121, 0); // контроллеры — по умолчанию (банк 0)
        tsf_channel_set_pitchwheel(m_synth, channel, 8192);
        tsf_channel_set_sustain(m_synth, channel, 0);
        program(channel, 0);
    }
}

void MidiSynth::apply(const MidiSong::Event& event) noexcept {
    const int channel = event.channel;
    switch (event.type) {
    case TML_NOTE_ON:
        if (event.b > 0) {
            tsf_channel_note_on(m_synth, channel, event.a, static_cast<float>(event.b) / 127.0f);
        } else {
            tsf_channel_note_off(m_synth, channel, event.a);
        }
        break;
    case TML_NOTE_OFF:
        tsf_channel_note_off(m_synth, channel, event.a);
        break;
    case TML_CONTROL_CHANGE:
        if (event.a != kLoopController) {
            tsf_channel_midi_control(m_synth, channel, event.a, event.b);
        }
        break;
    case TML_PROGRAM_CHANGE:
        program(channel, event.a);
        break;
    case TML_PITCH_BEND:
        tsf_channel_set_pitchwheel(m_synth, channel, event.bend);
        break;
    default:
        break;
    }
}

std::uint64_t MidiSynth::render(float* out, std::uint64_t frames) noexcept {
    if (m_synth == nullptr) {
        return 0;
    }
    const std::span<const MidiSong::Event> events = m_song->events();
    const std::uint64_t end = m_song->length();
    const auto tailEnd = end + static_cast<std::uint64_t>(kMidiTailSeconds * kMidiSampleRate);
    std::uint64_t done = 0;
    while (done < frames) {
        while (m_next < events.size() && events[m_next].frame <= m_position) {
            apply(events[m_next++]);
        }
        std::uint64_t step = frames - done;
        if (m_next < events.size()) {
            step = std::min(step, events[m_next].frame - m_position);
        }
        if (m_position < end) {
            step = std::min(step, end - m_position);
        } else if (m_next >= events.size() && (tsf_active_voice_count(m_synth) == 0 || m_position >= tailEnd)) {
            break; // мелодия и затухание нот кончились
        } else {
            step = std::min(step, tailEnd - m_position);
        }
        // Куски не длиннее int (TinySoundFont считает отсчёты в int).
        step = std::min<std::uint64_t>(step, 1 << 16);
        tsf_render_float(m_synth, out + done * 2, static_cast<int>(step), 0);
        m_position += step;
        done += step;
    }
    return done;
}

void MidiSynth::seek(std::uint64_t frame, bool soft) noexcept {
    if (m_synth == nullptr) {
        return;
    }
    resetChannels(soft);
    m_held.fill(0);
    const std::span<const MidiSong::Event> events = m_song->events();
    m_next = 0;
    // «Догон»: программы, контроллеры и высота — как на этом месте; ноты только запоминаются.
    while (m_next < events.size() && events[m_next].frame < frame) {
        const MidiSong::Event& event = events[m_next++];
        const auto note = static_cast<std::size_t>(event.channel) * 128 + event.a;
        if (event.type == TML_NOTE_ON) {
            m_held[note] = event.b;
        } else if (event.type == TML_NOTE_OFF) {
            m_held[note] = 0;
        } else if (event.type != TML_CONTROL_CHANGE || (event.a != 120 && event.a != 123)) {
            apply(event);
        }
    }
    // Ноты, которые на этом месте звучат, берутся заново (кроме ударных — их удар уже прошёл).
    for (int channel = 0; channel < kChannels; ++channel) {
        if (channel == kDrumChannel) {
            continue;
        }
        for (int key = 0; key < 128; ++key) {
            if (const std::uint8_t velocity =
                    m_held[(static_cast<std::size_t>(channel) * 128) + static_cast<std::size_t>(key)];
                velocity > 0) {
                tsf_channel_note_on(m_synth, channel, key, static_cast<float>(velocity) / 127.0f);
            }
        }
    }
    m_position = frame;
}

// ---------------------------------------------------------------------------------------------------- волна

std::optional<Waveform> readMidiWaveform(std::span<const std::uint8_t> midi, std::span<const std::uint8_t> soundFont,
                                         int columns) {
    const std::shared_ptr<const MidiSong> song = MidiSong::parse(midi);
    const std::shared_ptr<const SoundFont> font = song ? SoundFont::load(soundFont) : nullptr;
    if (!font || columns <= 0 || song->length() == 0) {
        return std::nullopt;
    }
    MidiSynth synth(font, song);
    if (!synth.ready()) {
        return std::nullopt;
    }
    Waveform wave;
    wave.info = {2, kMidiSampleRate, song->length()};
    const auto count = static_cast<std::size_t>(columns);
    wave.low.assign(count, 0.0f);
    wave.high.assign(count, 0.0f);
    std::vector<float> buffer(std::size_t{4096} * 2);
    std::uint64_t frame = 0;
    while (frame < song->length()) {
        const std::uint64_t want = std::min<std::uint64_t>(4096, song->length() - frame);
        const std::uint64_t got = synth.render(buffer.data(), want);
        if (got == 0) {
            break;
        }
        for (std::uint64_t i = 0; i < got; ++i, ++frame) {
            const float value = 0.5f * (buffer[i * 2] + buffer[i * 2 + 1]);
            const std::size_t column = std::min<std::size_t>(count - 1, frame * count / song->length());
            wave.low[column] = std::min(wave.low[column], value);
            wave.high[column] = std::max(wave.high[column], value);
        }
    }
    return wave;
}

} // namespace rccfrg::audio
