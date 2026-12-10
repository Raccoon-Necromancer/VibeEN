// Звук в окне «Ресурсы» (шаг M15b, решение 8 плана M15): длина и формат, волна с петлёй и перетаскиванием её меток,
// «Слушать стык», «Взять из файла» (теги петли) и громкость по умолчанию. Петля и громкость — в метаданных звука
// <звук>.meta.json (data/sound_meta.hpp), сам файл звука не переписывается.

#include "db_widgets.hpp"
#include "editor_app.hpp"

#include <rccfrg/audio/decode.hpp>
#include <rccfrg/core/async.hpp>
#include <rccfrg/core/file.hpp>
#include <rccfrg/editor/terms.hpp>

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

} // namespace

void EditorApp::drawSoundPreview(const std::string& path) {
    using Preview = std::shared_ptr<const SoundPreview>;
    const std::string full = m_project->paths().resolve(path);
    if (!m_assets.sounds.contains(path)) {
        // Файл декодируется в фоне целиком (волна): окно пишет «Чтение файла…» и не ждёт.
        auto read = m_assets.soundReads.find(path);
        if (read == m_assets.soundReads.end()) {
            read = m_assets.soundReads
                       .emplace(path, core::readFileAsync(full, core::ReadPriority::Prefetch)
                                          .then([](core::Future<core::Bytes>& done) {
                                              if (done.failed()) {
                                                  return core::Future<Preview>::resolved(
                                                      std::make_shared<const SoundPreview>());
                                              }
                                              return core::runInBackground([bytes = done.take()] {
                                                  auto preview = std::make_shared<SoundPreview>();
                                                  if (std::optional<audio::Waveform> wave =
                                                          audio::readWaveform(bytes, kWaveColumns)) {
                                                      preview->ok = true;
                                                      preview->wave = std::move(*wave);
                                                      preview->tags = audio::readLoopTags(bytes);
                                                  }
                                                  return Preview(std::move(preview));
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
        ImGui::TextColored(kWarningColor, "%s", tr("assets.audioUnknown"));
        return;
    }
    const audio::SoundInfo& info = preview->wave.info;
    ImGui::Text("%s", trf("assets.duration", clockText(info.seconds())).c_str());
    ImGui::SameLine();
    ImGui::TextDisabled("%s", trf("sound.format", info.sampleRate, info.channels).c_str());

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

    const auto frames = static_cast<std::int64_t>(info.frames);
    const double rate = std::max(1, info.sampleRate);
    const float field = ImGui::GetFontSize() * 7.0f;
    bool loop = meta.loop.has_value();
    if (ImGui::Checkbox(tr("sound.loop"), &loop)) {
        meta.loop = loop ? std::optional(data::SoundLoop{0, frames}) : std::nullopt;
    }
    ImGui::SameLine();
    helpMarker(tr("sound.loopHint"));
    if (meta.loop) {
        // Начало двигается при неподвижном конце (как метка на волне), длина — при неподвижном начале.
        std::int64_t start = meta.loop->start;
        ImGui::SetNextItemWidth(field);
        if (ImGui::InputScalar(tr("sound.loopStart"), ImGuiDataType_S64, &start)) {
            const std::int64_t end = std::min(meta.loop->end(), frames);
            start = std::clamp<std::int64_t>(start, 0, std::max<std::int64_t>(0, end - 1));
            meta.loop = data::SoundLoop{start, std::max<std::int64_t>(1, end - start)};
            series = "sound/" + path + "/start";
        }
        ImGui::SameLine();
        ImGui::TextDisabled("%s", secondsText(meta.loop->start, rate).c_str());
        std::int64_t length = meta.loop->length;
        ImGui::SetNextItemWidth(field);
        if (ImGui::InputScalar(tr("sound.loopLength"), ImGuiDataType_S64, &length)) {
            meta.loop->length =
                std::clamp<std::int64_t>(length, 1, std::max<std::int64_t>(1, frames - meta.loop->start));
            series = "sound/" + path + "/length";
        }
        ImGui::SameLine();
        ImGui::TextDisabled("%s", secondsText(meta.loop->length, rate).c_str());
        if (const std::string problem = data::validateSoundLoop(*meta.loop, info.frames); !problem.empty()) {
            ImGui::TextColored(kErrorColor, "%s", problem.c_str());
        }
    }

    if (ImGui::Button(tr("sound.listenSeam"))) {
        // Последние секунды петли и первые после стыка — так, как их сыграет игра (метаданные — с несохранёнными
        // правками: поставщик редактора читает документ проекта).
        const data::SoundLoop seam = meta.loop.value_or(data::SoundLoop{0, frames});
        const double end = static_cast<double>(std::min(seam.end(), frames)) / rate;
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
        ImGui::SetTooltip(
            "%s",
            preview->tags
                ? trf("sound.fromFileHint", preview->tags->start, preview->tags->start + preview->tags->length).c_str()
                : tr("sound.noTags"));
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
        draw.AddRectFilled(ImVec2(xOf(meta.loop->start), origin.y), ImVec2(xOf(meta.loop->end()), origin.y + height),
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
        const float startX = xOf(meta.loop->start);
        const float endX = xOf(meta.loop->end());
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
            const std::int64_t end = std::min(meta.loop->end(), frames);
            const std::int64_t frame = frameOf(mouseX);
            data::SoundLoop loop = *meta.loop;
            if (m_assets.waveMarker == 1) {
                loop.start = std::clamp<std::int64_t>(frame, 0, std::max<std::int64_t>(0, end - 1));
                loop.length = std::max<std::int64_t>(1, end - loop.start);
            } else {
                loop.length =
                    std::clamp<std::int64_t>(frame - loop.start, 1, std::max<std::int64_t>(1, frames - loop.start));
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
        marker(xOf(meta.loop->start), IM_COL32(110, 220, 120, 255));
        marker(xOf(meta.loop->end()), IM_COL32(255, 160, 70, 255));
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
        ImGui::SetTooltip("%s", trf("sound.waveAt", clockText(static_cast<double>(frame) / rate), frame).c_str());
    }
    return changed;
}

} // namespace rccfrg::editor
