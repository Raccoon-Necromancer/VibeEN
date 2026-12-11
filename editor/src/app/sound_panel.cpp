// Звук в окне «Ресурсы» (шаг M15b, решение 8 плана M15): длина и формат, волна с петлёй и перетаскиванием её меток,
// «Слушать стык», «Взять из файла» (теги петли) и громкость по умолчанию. Петля и громкость — в метаданных звука
// <звук>.meta.json (data/sound_meta.hpp), сам файл звука не переписывается.
//
// Мелодия MIDI (M15d): волна — синтез по SoundFont проекта, петля — в тиках, «Взять из файла» — метка CC111. У файла
// SoundFont — сводка в «Ресурсах» и поле «Технологии → Звук → SoundFont» с прослушиванием мелодий проекта.

#include "db_widgets.hpp"
#include "editor_app.hpp"

#include <rccfrg/audio/decode.hpp>
#include <rccfrg/audio/midi.hpp>
#include <rccfrg/core/async.hpp>
#include <rccfrg/core/file.hpp>
#include <rccfrg/editor/terms.hpp>
#include <rccfrg/gameplay/asset_refs.hpp>

#include <SDL3/SDL.h>
#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace rccfrg::editor {

namespace {

const ImVec4 kErrorColor(1.0f, 0.51f, 0.45f, 1.0f);
const ImVec4 kWarningColor(1.0f, 0.82f, 0.4f, 1.0f);
constexpr int kWaveColumns = 1024; // столбцов волны: окно шире — столбцы растягиваются, уже — сводятся
constexpr double kSeamSeconds = 2.0; // «Слушать стык»: столько до конца петли и столько же после её начала
constexpr float kMarkerGrab = 6.0f; // метку петли берут в пределах стольких пикселей
constexpr std::uint64_t kMegabyte = std::uint64_t{1024} * 1024;

// 65.34 с → "1:05.3".
std::string clockText(double seconds) {
    const int whole = static_cast<int>(seconds);
    char text[32];
    std::snprintf(text, sizeof text, "%d:%02d.%d", whole / 60, whole % 60, static_cast<int>(seconds * 10.0) % 10);
    return text;
}

std::string secondsText(std::int64_t frames, double rate) {
    char text[32];
    std::snprintf(text, sizeof text, "%.3f", static_cast<double>(frames) / rate);
    return trf("sound.seconds", std::string(text));
}

// Фоновая задача: звук целиком — волна и теги петли; мелодия MIDI — разбор, синтез волны по SoundFont (путь soundFont;
// пусто или не разобран — без волны) и метка CC111.
std::shared_ptr<SoundPreview> readSoundPreview(const std::vector<std::uint8_t>& bytes, const std::string& soundFont) {
    auto preview = std::make_shared<SoundPreview>();
    if (audio::isMidi(bytes)) {
        preview->midi = audio::MidiSong::parse(bytes);
        if (!preview->midi) {
            return preview;
        }
        preview->ok = true;
        const std::optional<std::vector<std::uint8_t>> font =
            soundFont.empty() ? std::nullopt : core::readFile(soundFont);
        if (std::optional<audio::Waveform> wave =
                font ? audio::readMidiWaveform(bytes, *font, kWaveColumns) : std::nullopt) {
            preview->wave = std::move(*wave);
        } else {
            preview->silent = true;
            preview->wave.info = {2, audio::kMidiSampleRate, preview->midi->length()};
            preview->wave.low.assign(kWaveColumns, 0.0f);
            preview->wave.high.assign(kWaveColumns, 0.0f);
        }
        const audio::MidiInfo& info = preview->midi->info();
        if (info.loopTick && *info.loopTick < info.ticks) {
            preview->tags = audio::LoopPoints{*info.loopTick, info.ticks - *info.loopTick};
        }
        return preview;
    }
    preview->wav = audio::readWavFormat(bytes);
    preview->aac = gameplay::looksLikeAac(bytes);
    preview->bytes = bytes.size();
    if (std::optional<audio::Waveform> wave = audio::readWaveform(bytes, kWaveColumns)) {
        preview->ok = true;
        preview->wave = std::move(*wave);
        preview->tags = audio::readLoopTags(bytes);
    }
    return preview;
}

// Вид WAV (M15e): «IMA ADPCM, 4 бит», «PCM, 24 бит, EXTENSIBLE».
std::string wavKindText(const audio::WavFormat& wav) {
    std::string text = audio::wavCodecName(wav);
    if (wav.bits > 0) {
        text = trf("sound.wavBits", text, wav.bits);
    }
    return wav.extensible ? text + ", EXTENSIBLE" : text;
}

// Перевод мест петли: у мелодии MIDI метаданные — в тиках, волна и время — в отсчётах.
struct LoopUnits {
    const audio::MidiSong* song = nullptr;
    std::int64_t frames = 0; // длина звука в отсчётах

    [[nodiscard]] std::int64_t length() const {
        return song != nullptr ? static_cast<std::int64_t>(song->info().ticks) : frames;
    }
    [[nodiscard]] std::int64_t toFrames(std::int64_t value) const {
        return song != nullptr ? static_cast<std::int64_t>(
                                     song->ticksToFrames(static_cast<std::uint64_t>(std::max<std::int64_t>(0, value))))
                               : value;
    }
    [[nodiscard]] std::int64_t fromFrames(std::int64_t frame) const {
        return song != nullptr ? static_cast<std::int64_t>(
                                     song->framesToTicks(static_cast<std::uint64_t>(std::max<std::int64_t>(0, frame))))
                               : frame;
    }
};

} // namespace

void EditorApp::drawSoundPreview(const std::string& path) {
    using Preview = std::shared_ptr<const SoundPreview>;
    const std::string full = m_project->paths().resolve(path);
    if (!m_assets.sounds.contains(path)) {
        // Файл декодируется в фоне целиком (волна): окно пишет «Чтение файла…» и не ждёт.
        auto read = m_assets.soundReads.find(path);
        if (read == m_assets.soundReads.end()) {
            // Мелодия MIDI рисуется SoundFont проекта (M15d): путь — сейчас, файл читает фоновая задача.
            const std::string& font = m_project->game().database.system.audio.soundFont;
            const std::string soundFont = font.empty() ? std::string() : m_project->paths().resolve(font);
            read = m_assets.soundReads
                       .emplace(path, core::readFileAsync(full, core::ReadPriority::Prefetch)
                                          .then([soundFont](core::Future<core::Bytes>& done) {
                                              if (done.failed()) {
                                                  return core::Future<Preview>::resolved(
                                                      std::make_shared<const SoundPreview>());
                                              }
                                              return core::runInBackground([bytes = done.take(), soundFont] {
                                                  return Preview(readSoundPreview(bytes, soundFont));
                                              });
                                          }))
                       .first;
        }
        if (read->second.ready()) {
            m_assets.sounds[path] = read->second.ok() ? read->second.get() : std::make_shared<const SoundPreview>();
            m_assets.soundReads.erase(read);
        }
    }
    const auto found = m_assets.sounds.find(path);
    const SoundPreview* preview = found != m_assets.sounds.end() ? found->second.get() : nullptr;

    const bool music = path.find("/music/") != std::string::npos;
    const bool playing = m_audio && m_audio->currentMusic() == full;
    if (ImGui::Button(playing ? "■" : "▶", ImVec2(ImGui::GetFrameHeight() * 1.5f, 0.0f))) {
        if (playing) {
            m_audio->stopMusic(0.2f);
        } else {
            playAudio(path, music);
        }
    }
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("%s", tr(playing ? "asset.stop" : "asset.play"));
    }
    ImGui::SameLine();
    if (ImGui::Button("■##stop") && m_audio) {
        m_audio->stopMusic(0.2f);
        m_assets.seamPath.clear();
    }
    ImGui::SameLine();
    if (preview == nullptr) {
        ImGui::TextDisabled("%s", tr("assets.reading"));
        return;
    }
    if (!preview->ok) {
        // WAV с кодеком, которого движок не декодирует, и AAC (M15e): игра их не сыграет — перевести в Ogg.
        if (preview->wav && !preview->wav->playable()) {
            ImGui::TextColored(kErrorColor, "%s", trf("sound.wavUnplayable", wavKindText(*preview->wav)).c_str());
        } else if (preview->aac) {
            ImGui::TextColored(kErrorColor, "%s", tr("sound.aacInProject"));
        } else {
            ImGui::TextColored(kWarningColor, "%s", tr("assets.audioUnknown"));
        }
        drawConvertToOgg(path, *preview);
        return;
    }
    const audio::SoundInfo& info = preview->wave.info;
    ImGui::Text("%s", trf("assets.duration", clockText(info.seconds())).c_str());
    ImGui::SameLine();
    if (preview->midi) {
        const audio::MidiInfo& midi = preview->midi->info();
        ImGui::TextDisabled("%s", trf("sound.midiFormat", midi.notes, midi.channels, midi.division).c_str());
        if (preview->silent) {
            ImGui::TextColored(kWarningColor, "%s", tr("sound.midiSilent"));
        }
    } else {
        ImGui::TextDisabled("%s", trf("sound.format", info.sampleRate, info.channels).c_str());
        if (preview->wav) {
            ImGui::SameLine();
            ImGui::TextDisabled("%s", trf("sound.wav", wavKindText(*preview->wav)).c_str());
        }
    }
    drawConvertToOgg(path, *preview);

    // Метаданные с ошибкой JSON (правка вручную) — не «метаданных нет»: новые затёрли бы их при сохранении.
    const std::string metaPath = data::soundMetaPath(path);
    if (drawBrokenFile(metaPath)) {
        return;
    }
    std::string metaError;
    data::SoundMeta meta = soundMetaOf(path, &metaError);
    const data::SoundMeta before = meta;
    std::string series;
    if (drawSoundWave(path, *preview, meta)) {
        series = "sound/" + path + "/marker";
    }

    // Места петли — в единицах метаданных: отсчёты файла или тики мелодии MIDI.
    const LoopUnits units{preview->midi.get(), static_cast<std::int64_t>(info.frames)};
    const std::int64_t frames = units.length();
    const double rate = std::max(1, info.sampleRate);
    const auto seconds = [&](std::int64_t from, std::int64_t to) {
        return secondsText(units.toFrames(to) - units.toFrames(from), rate);
    };
    const float field = ImGui::GetFontSize() * 7.0f;
    bool loop = meta.loop.has_value();
    if (ImGui::Checkbox(tr("sound.loop"), &loop)) {
        meta.loop = loop ? std::optional(data::SoundLoop{0, frames}) : std::nullopt;
    }
    ImGui::SameLine();
    helpMarker(tr(preview->midi ? "sound.loopHintMidi" : "sound.loopHint"));
    if (meta.loop) {
        // Начало двигается при неподвижном конце (как метка на волне), длина — при неподвижном начале.
        std::int64_t start = meta.loop->start;
        ImGui::SetNextItemWidth(field);
        if (ImGui::InputScalar(tr(preview->midi ? "sound.loopStartTicks" : "sound.loopStart"), ImGuiDataType_S64,
                               &start)) {
            const std::int64_t end = std::min(meta.loop->end(), frames);
            start = std::clamp<std::int64_t>(start, 0, std::max<std::int64_t>(0, end - 1));
            meta.loop = data::SoundLoop{start, std::max<std::int64_t>(1, end - start)};
            series = "sound/" + path + "/start";
        }
        ImGui::SameLine();
        ImGui::TextDisabled("%s", seconds(0, meta.loop->start).c_str());
        std::int64_t length = meta.loop->length;
        ImGui::SetNextItemWidth(field);
        if (ImGui::InputScalar(tr(preview->midi ? "sound.loopLengthTicks" : "sound.loopLength"), ImGuiDataType_S64,
                               &length)) {
            meta.loop->length =
                std::clamp<std::int64_t>(length, 1, std::max<std::int64_t>(1, frames - meta.loop->start));
            series = "sound/" + path + "/length";
        }
        ImGui::SameLine();
        ImGui::TextDisabled("%s", seconds(meta.loop->start, meta.loop->end()).c_str());
        if (const std::string problem =
                data::validateSoundLoop(*meta.loop, static_cast<std::uint64_t>(frames), preview->midi != nullptr);
            !problem.empty()) {
            ImGui::TextColored(kErrorColor, "%s", problem.c_str());
        }
    }

    if (ImGui::Button(tr("sound.listenSeam"))) {
        // Последние секунды петли и первые после стыка — так, как их сыграет игра (метаданные — с несохранёнными
        // правками: поставщик редактора читает документ проекта).
        const data::SoundLoop seam = meta.loop.value_or(data::SoundLoop{0, frames});
        const double end = static_cast<double>(units.toFrames(std::min(seam.end(), frames))) / rate;
        const double from = std::max(0.0, end - kSeamSeconds);
        audio::AudioSystem& audio = editorAudio();
        audio.stopMusic(0.0f);
        audio.resumeMusic({full, 1.0f, from}, 0.05f);
        m_assets.seamPath = full;
        m_assets.seamUntil = SDL_GetTicks() + static_cast<std::uint64_t>((end - from + kSeamSeconds) * 1000.0);
    }
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("%s", tr("sound.listenSeamHint"));
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(!preview->tags);
    if (ImGui::Button(tr("sound.fromFile")) && preview->tags) {
        meta.loop = data::SoundLoop{static_cast<std::int64_t>(preview->tags->start),
                                    static_cast<std::int64_t>(preview->tags->length)};
    }
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
        const char* hint = preview->midi ? "sound.fromFileMidiHint" : "sound.fromFileHint";
        ImGui::SetTooltip(
            "%s", preview->tags ? trf(hint, preview->tags->start, preview->tags->start + preview->tags->length).c_str()
                                : tr(preview->midi ? "sound.noCc111" : "sound.noTags"));
    }

    int volume = meta.volume;
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 10.0f);
    if (ImGui::SliderInt(tr("sound.volume"), &volume, 0, 100, "%d%%")) {
        meta.volume = std::clamp(volume, 0, 100);
        series = "sound/" + path + "/volume";
    }
    ImGui::SameLine();
    helpMarker(tr("sound.volumeHint"));
    if (!metaError.empty()) {
        ImGui::TextColored(kErrorColor, "%s", metaError.c_str());
    }
    if (meta != before) {
        setSoundMeta(path, meta, std::move(series));
    }
}

bool EditorApp::drawSoundWave(const std::string& path, const SoundPreview& preview, data::SoundMeta& meta) {
    const audio::Waveform& wave = preview.wave;
    const auto frames = static_cast<std::int64_t>(wave.info.frames);
    const double rate = std::max(1, wave.info.sampleRate);
    // Метки петли — в единицах метаданных (тики у MIDI), волна — в отсчётах.
    const LoopUnits units{preview.midi.get(), frames};
    const std::int64_t length = units.length();
    const float width = std::max(64.0f, ImGui::GetContentRegionAvail().x - 8.0f);
    const float height = ImGui::GetFontSize() * 5.0f;
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    ImGui::PushID(path.c_str());
    ImGui::InvisibleButton("wave", ImVec2(width, height));
    ImGui::PopID();
    const bool hovered = ImGui::IsItemHovered();
    const bool active = ImGui::IsItemActive();
    const bool activated = ImGui::IsItemActivated();
    ImDrawList& draw = *ImGui::GetWindowDrawList();
    const auto xOf = [&](std::int64_t frame) {
        return origin.x + width * static_cast<float>(static_cast<double>(std::clamp<std::int64_t>(frame, 0, frames)) /
                                                     static_cast<double>(std::max<std::int64_t>(1, frames)));
    };
    const auto frameOf = [&](float x) {
        return std::clamp<std::int64_t>(
            std::llround(static_cast<double>((x - origin.x) / width) * static_cast<double>(frames)), 0, frames);
    };
    draw.AddRectFilled(origin, ImVec2(origin.x + width, origin.y + height), IM_COL32(30, 32, 38, 255));
    // Петля — подсвечена; вступление перед ней — без подсветки.
    if (meta.loop) {
        draw.AddRectFilled(ImVec2(xOf(units.toFrames(meta.loop->start)), origin.y),
                           ImVec2(xOf(units.toFrames(meta.loop->end())), origin.y + height),
                           IM_COL32(70, 110, 170, 90));
    }
    const float middle = origin.y + height * 0.5f;
    draw.AddLine(ImVec2(origin.x, middle), ImVec2(origin.x + width, middle), IM_COL32(80, 84, 96, 255));
    const auto columns = static_cast<int>(wave.high.size());
    const int pixels = std::max(1, static_cast<int>(width));
    for (int x = 0; x < pixels && columns > 0; ++x) {
        const int from = x * columns / pixels;
        const int to = std::max(from + 1, (x + 1) * columns / pixels);
        float low = 0.0f;
        float high = 0.0f;
        for (int c = from; c < std::min(to, columns); ++c) {
            low = std::min(low, wave.low[static_cast<std::size_t>(c)]);
            high = std::max(high, wave.high[static_cast<std::size_t>(c)]);
        }
        const float px = origin.x + static_cast<float>(x) + 0.5f;
        draw.AddLine(ImVec2(px, middle - high * height * 0.5f), ImVec2(px, middle - low * height * 0.5f + 1.0f),
                     IM_COL32(150, 200, 140, 255));
    }
    bool changed = false;
    if (meta.loop) {
        const float startX = xOf(units.toFrames(meta.loop->start));
        const float endX = xOf(units.toFrames(meta.loop->end()));
        const float mouseX = ImGui::GetIO().MousePos.x;
        const float toStart = std::abs(mouseX - startX);
        const float toEnd = std::abs(mouseX - endX);
        const int near = std::min(toStart, toEnd) <= kMarkerGrab ? (toStart <= toEnd ? 1 : 2) : 0;
        if (activated) {
            m_assets.waveMarker = near;
        }
        if (hovered && near != 0) {
            ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
        }
        if (active && m_assets.waveMarker != 0) {
            ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
            const std::int64_t end = std::min(meta.loop->end(), length);
            const std::int64_t frame = units.fromFrames(frameOf(mouseX));
            data::SoundLoop loop = *meta.loop;
            if (m_assets.waveMarker == 1) {
                loop.start = std::clamp<std::int64_t>(frame, 0, std::max<std::int64_t>(0, end - 1));
                loop.length = std::max<std::int64_t>(1, end - loop.start);
            } else {
                loop.length =
                    std::clamp<std::int64_t>(frame - loop.start, 1, std::max<std::int64_t>(1, length - loop.start));
            }
            changed = loop != *meta.loop;
            meta.loop = loop;
        }
        // Метки: начало — зелёная, конец — оранжевая, с ручками сверху.
        const auto marker = [&](float x, ImU32 color) {
            draw.AddLine(ImVec2(x, origin.y), ImVec2(x, origin.y + height), color, 2.0f);
            draw.AddTriangleFilled(ImVec2(x - 5.0f, origin.y), ImVec2(x + 5.0f, origin.y), ImVec2(x, origin.y + 7.0f),
                                   color);
        };
        marker(xOf(units.toFrames(meta.loop->start)), IM_COL32(110, 220, 120, 255));
        marker(xOf(units.toFrames(meta.loop->end())), IM_COL32(255, 160, 70, 255));
    }
    if (!active) {
        m_assets.waveMarker = 0;
    }
    // Играющая музыка этого файла — место воспроизведения.
    if (m_audio && m_audio->currentMusic() == m_project->paths().resolve(path)) {
        const audio::MusicState state = m_audio->musicState();
        const float x = xOf(static_cast<std::int64_t>(state.seconds * rate));
        draw.AddLine(ImVec2(x, origin.y), ImVec2(x, origin.y + height), IM_COL32(255, 255, 255, 200));
    }
    if (hovered) {
        const std::int64_t frame = frameOf(ImGui::GetIO().MousePos.x);
        ImGui::SetTooltip("%s", trf(preview.midi ? "sound.waveAtTick" : "sound.waveAt",
                                    clockText(static_cast<double>(frame) / rate), units.fromFrames(frame))
                                    .c_str());
    }
    return changed;
}

const SoundFontSummary* EditorApp::soundFontSummary(const std::string& path) {
    using Summary = std::shared_ptr<const SoundFontSummary>;
    if (const auto found = m_assets.soundFonts.find(path); found != m_assets.soundFonts.end()) {
        return found->second.get();
    }
    // Файл разбирается в фоне (SoundFont бывает в десятки мегабайт): пока — «Чтение файла…».
    auto read = m_assets.soundFontReads.find(path);
    if (read == m_assets.soundFontReads.end()) {
        read = m_assets.soundFontReads
                   .emplace(path, core::readFileAsync(m_project->paths().resolve(path), core::ReadPriority::Prefetch)
                                      .then([](core::Future<core::Bytes>& done) {
                                          if (done.failed()) {
                                              auto failed = std::make_shared<SoundFontSummary>();
                                              failed->error = tr("soundFont.readFailed");
                                              return core::Future<Summary>::resolved(Summary(std::move(failed)));
                                          }
                                          return core::runInBackground([bytes = done.take()] {
                                              auto summary = std::make_shared<SoundFontSummary>();
                                              const std::shared_ptr<const audio::SoundFont> font =
                                                  audio::SoundFont::load(bytes, &summary->error);
                                              if (font) {
                                                  summary->ok = true;
                                                  summary->presets = font->presetCount();
                                                  for (const audio::MidiProgram& preset : font->presets()) {
                                                      summary->drumKits += preset.bank == 128 ? 1 : 0;
                                                      summary->names.push_back(std::to_string(preset.bank) + ":" +
                                                                               std::to_string(preset.program) + " — " +
                                                                               font->presetName(preset));
                                                  }
                                              }
                                              return Summary(std::move(summary));
                                          });
                                      }))
                   .first;
    }
    if (!read->second.ready()) {
        return nullptr;
    }
    const Summary summary = read->second.ok() ? read->second.get() : std::make_shared<const SoundFontSummary>();
    m_assets.soundFontReads.erase(read);
    return m_assets.soundFonts.emplace(path, summary).first->second.get();
}

// Сводка SoundFont в «Ресурсах»: пресетов, наборов ударных и их список «банк:номер — название».
void EditorApp::drawConvertToOgg(const std::string& path, const SoundPreview& preview) {
    const std::string lower = [&] {
        std::string text = path;
        std::transform(text.begin(), text.end(), text.begin(),
                       [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; });
        return text;
    }();
    const bool convertible = lower.ends_with(".wav") || lower.ends_with(".flac") || isAacFile(lower);
    if (!convertible) {
        return;
    }
    if (const SoundConversion* job = soundConversion(path)) {
        const float done = job->progress ? job->progress->load(std::memory_order_relaxed) : 0.0f;
        ImGui::ProgressBar(done, ImVec2(ImGui::GetFontSize() * 16.0f, 0.0f),
                           done > 0.0f ? nullptr : tr("convert.decoding"));
        return;
    }
    const std::string target = oggPathFor(path);
    if (ImGui::Button(tr("sound.convert"))) {
        startSoundConversion(path);
    }
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip(
            "%s", trf("sound.convertHint", target, std::to_string(m_project->game().database.system.audio.oggQuality))
                      .c_str());
    }
    // Большой WAV (как в «Проверке»): в игре он целиком в памяти.
    if (preview.wav && preview.bytes > gameplay::kLargeWavBytes) {
        ImGui::SameLine();
        ImGui::TextColored(kWarningColor, "%s",
                           trf("sound.largeWav", std::to_string((preview.bytes + kMegabyte / 2) / kMegabyte)).c_str());
    }
}

void EditorApp::drawSoundFontPreview(const std::string& path) {
    const SoundFontSummary* summary = soundFontSummary(path);
    if (summary == nullptr) {
        ImGui::TextDisabled("%s", tr("assets.reading"));
        return;
    }
    if (!summary->ok) {
        ImGui::TextColored(kErrorColor, "%s", trf("soundFont.broken", summary->error).c_str());
        return;
    }
    ImGui::Text("%s", trf("soundFont.presets", summary->presets, summary->drumKits).c_str());
    if (ImGui::BeginChild("presets", ImVec2(-1.0f, -1.0f), ImGuiChildFlags_Borders)) {
        for (const std::string& name : summary->names) {
            ImGui::TextUnformatted(name.c_str());
        }
    }
    ImGui::EndChild();
}

// «Технологии → Звук → SoundFont» (M15d): файл .sf2 из assets/audio/soundfonts («+» — добавить в проект), сводка
// файла и «Прослушать» — мелодия MIDI проекта через этот SoundFont. Серое — при выключенной возможности «MIDI».
bool EditorApp::drawSoundFontField(const char* label, JsonDocument& audio, const std::string& key,
                                   std::span<const std::string_view> order) {
    static constexpr std::string_view kFolder = "assets/audio/soundfonts";
    static constexpr std::string_view kSoundFonts[] = {".sf2"};
    static constexpr std::string_view kMelodies[] = {".mid", ".midi"};
    const bool off = beginFeatureBlock("midi");
    std::string file = stringOr(audio, key);
    bool changed = false;
    ImGui::PushID(label);
    const float buttons = ImGui::GetFrameHeight() + ImGui::GetStyle().ItemSpacing.x * 0.5f;
    ImGui::SetNextItemWidth(std::max(ImGui::GetFontSize() * 6.0f, ImGui::CalcItemWidth() - buttons));
    if (ImGui::BeginCombo("##file", file.empty() ? tr("form.noFile") : file.c_str())) {
        if (ImGui::Selectable(tr("form.noFile"), file.empty()) && !file.empty()) {
            file.clear();
            changed = true;
        }
        for (const std::string& candidate : listFolderFiles(*m_project, std::string(kFolder), kSoundFonts, true)) {
            if (ImGui::Selectable(candidate.c_str(), candidate == file) && candidate != file) {
                file = candidate;
                changed = true;
            }
        }
        ImGui::EndCombo();
    }
    ImGui::SameLine(0.0f, ImGui::GetStyle().ItemSpacing.x * 0.5f);
    const bool add = ImGui::Button("+", ImVec2(ImGui::GetFrameHeight(), 0.0f));
    const ImGuiID addId = ImGui::GetItemID();
    if (add) {
        requestAddAsset(addId, std::string(kFolder), AssetFilter::SoundFont);
    }
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("%s", trf("asset.add", std::string(kFolder)).c_str());
    }
    if (takeAddedAsset(addId, file)) {
        changed = true;
    }
    ImGui::SameLine();
    ImGui::TextUnformatted(tr("soundFont.file"));
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("%s", tr("soundFont.fileHint"));
    }
    if (file.empty()) {
        ImGui::TextDisabled("%s", tr("soundFont.none"));
    } else if (const SoundFontSummary* summary = soundFontSummary(file); summary == nullptr) {
        ImGui::TextDisabled("%s", tr("assets.reading"));
    } else if (!summary->ok) {
        ImGui::TextColored(kErrorColor, "%s", trf("soundFont.broken", summary->error).c_str());
    } else {
        ImGui::TextDisabled("%s", trf("soundFont.presets", summary->presets, summary->drumKits).c_str());
    }

    // «Прослушать»: мелодия проекта через выбранный SoundFont (и ещё не записанный).
    const std::vector<std::string> melodies = listFolderFiles(*m_project, "assets/audio", kMelodies, true);
    if (m_assets.midiListen.empty() && !melodies.empty()) {
        m_assets.midiListen = melodies.front();
    }
    ImGui::BeginDisabled(file.empty() || melodies.empty());
    const std::string listen = m_assets.midiListen.empty() ? std::string(tr("form.noFile")) : m_assets.midiListen;
    const bool playing = m_audio && !m_assets.midiListen.empty() &&
                         m_audio->currentMusic() == m_project->paths().resolve(m_assets.midiListen);
    if (ImGui::Button(playing ? "■" : "▶", ImVec2(ImGui::GetFrameHeight(), 0.0f))) {
        audio::AudioSystem& player = editorAudio();
        if (playing) {
            player.stopMusic(0.2f);
        } else {
            player.setSoundFont(m_project->paths().resolve(file));
            player.stopMusic(0.0f);
            player.playMusic(m_project->paths().resolve(m_assets.midiListen), 1.0f, 0.0f);
        }
    }
    ImGui::SameLine(0.0f, ImGui::GetStyle().ItemSpacing.x * 0.5f);
    ImGui::SetNextItemWidth(std::max(ImGui::GetFontSize() * 6.0f, ImGui::CalcItemWidth() - buttons));
    if (ImGui::BeginCombo("##listen", listen.c_str())) {
        for (const std::string& melody : melodies) {
            if (ImGui::Selectable(melody.c_str(), melody == m_assets.midiListen)) {
                m_assets.midiListen = melody;
            }
        }
        ImGui::EndCombo();
    }
    ImGui::SameLine();
    ImGui::TextUnformatted(tr("soundFont.listen"));
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
        ImGui::SetTooltip("%s", tr(melodies.empty() ? "soundFont.noMelodies" : "soundFont.listenHint"));
    }
    ImGui::PopID();
    endFeatureBlock(off);
    if (!changed) {
        return false;
    }
    if (file.empty()) {
        audio.erase(key);
    } else {
        setOrdered(audio, key, JsonDocument(file), order);
    }
    return true;
}

} // namespace rccfrg::editor
