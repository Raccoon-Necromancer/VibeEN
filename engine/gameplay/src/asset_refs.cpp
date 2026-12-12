#include <rccfrg/gameplay/asset_refs.hpp>

#include <rccfrg/audio/decode.hpp>
#include <rccfrg/audio/midi.hpp>
#include <rccfrg/core/file.hpp>
#include <rccfrg/core/message.hpp>
#include <rccfrg/data/character_sheet.hpp>
#include <rccfrg/data/json_writer.hpp>
#include <rccfrg/data/plugin.hpp>
#include <rccfrg/data/sound_meta.hpp>
#include <rccfrg/data/window_skin.hpp>

#include <SDL3/SDL.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <map>
#include <set>
#include <string_view>
#include <tuple>
#include <utility>

namespace rccfrg::gameplay {

namespace {

std::string at(std::string_view path, std::size_t index) {
    return std::string(path) + "[" + std::to_string(index) + "]";
}

std::string childPath(const std::string& path, std::string_view key) {
    return path.empty() ? std::string(key) : path + "." + std::string(key);
}

// Вид файла по расширению — для аргументов плагинов (у них в манифесте только папка).
AssetKind kindByExtension(std::string_view path) {
    const std::size_t dot = path.rfind('.');
    std::string ext = dot == std::string_view::npos ? std::string() : std::string(path.substr(dot + 1));
    std::transform(ext.begin(), ext.end(), ext.begin(), [](char c) { return static_cast<char>(SDL_tolower(c)); });
    if (ext == "png") {
        return AssetKind::Image;
    }
    if (ext == "ogg" || ext == "wav" || ext == "mp3" || ext == "flac" || ext == "mid" || ext == "midi") {
        return AssetKind::Audio;
    }
    if (ext == "sf2") {
        return AssetKind::SoundFont;
    }
    if (ext == "ttf" || ext == "otf") {
        return AssetKind::Font;
    }
    return AssetKind::Any;
}

class Collector {
public:
    Collector(const GameData& game, const ProjectFiles& files, std::vector<AssetRef>& out)
        : m_game(game), m_files(files), m_out(out) {}

    void add(const std::string& path, AssetKind kind, const std::string& file, const std::string& field) {
        if (path.empty()) {
            return;
        }
        m_out.push_back({path, kind, file, field, m_feature, {}});
        // Метаданные звука (M15b): если файл есть — ссылка с тем же местом.
        if (kind == AssetKind::Audio && validAssetPath(path)) {
            const std::string meta = data::soundMetaPath(path);
            auto known = m_soundMeta.find(meta);
            if (known == m_soundMeta.end()) {
                known = m_soundMeta.emplace(meta, m_files(meta).has_value()).first;
            }
            if (known->second) {
                m_out.push_back({meta, AssetKind::SoundMeta, file, field, m_feature, path});
            }
        }
    }

    // Возможность следующих ссылок (M14b); пусто — нужны всегда.
    void setFeature(std::string_view feature) { m_feature = feature; }

    void sheet(const std::string& sheet, const std::string& file, const std::string& field) {
        if (sheet.empty()) {
            return;
        }
        add("assets/characters/" + sheet + ".png", AssetKind::Image, file, field);
        add("assets/characters/" + sheet + ".meta.json", AssetKind::CharacterMeta, file, field);
    }

    // Значения параметров или аргументов плагина вида file (с подстановкой значений по умолчанию).
    void pluginFiles(const std::vector<data::PluginField>& fields, const data::JsonDocument& values,
                     const std::string& file, const std::string& field) {
        for (const data::PluginField& def : fields) {
            if (def.type != data::PluginValueType::File) {
                continue;
            }
            const auto it = values.is_object() ? values.find(def.id) : values.end();
            const data::JsonDocument value = it != values.end() ? *it : data::defaultPluginValue(def);
            if (value.is_string()) {
                const std::string path = value.get<std::string>();
                add(path, kindByExtension(path), file, childPath(field, def.id));
            }
        }
    }

    // Команды событий в документе (карта, общее событие, группы): «Музыка», «Звук», «Фон», «Джингл», «Параллакс»,
    // команды плагинов, графика страниц.
    void walkEvents(const data::JsonDocument& value, const std::string& path, const std::string& file) {
        if (value.is_object()) {
            const auto cmd = value.find("cmd");
            if (cmd != value.end() && cmd->is_string()) {
                const std::string name = cmd->get<std::string>();
                if (name == "play-music" || name == "play-sound" || name == "play-ambience" || name == "play-jingle") {
                    const auto target = value.find("file");
                    if (target != value.end() && target->is_string()) {
                        add(target->get<std::string>(), AssetKind::Audio, file, childPath(path, "file"));
                    }
                } else if (name == "parallax") {
                    const auto image = value.find("image");
                    if (image != value.end() && image->is_string()) {
                        withFeature("parallax", [&] {
                            add(image->get<std::string>(), AssetKind::Image, file, childPath(path, "image"));
                        });
                    }
                } else if (name == "plugin") {
                    withFeature("plugins", [&] { pluginCommand(value, path, file); });
                }
            }
            // Источник звука страницы (M15b) — звук позиционного звука.
            if (const auto sound = value.find("sound"); sound != value.end() && sound->is_object()) {
                if (const auto target = sound->find("file"); target != sound->end() && target->is_string()) {
                    withFeature("positionalSound", [&] {
                        add(target->get<std::string>(), AssetKind::Audio, file,
                            childPath(childPath(path, "sound"), "file"));
                    });
                }
            }
            const auto graphic = value.find("graphic");
            if (graphic != value.end() && graphic->is_object()) {
                const auto sheetName = graphic->find("sheet");
                if (sheetName != graphic->end() && sheetName->is_string()) {
                    sheet(sheetName->get<std::string>(), file, childPath(childPath(path, "graphic"), "sheet"));
                }
            }
            for (const auto& [key, member] : value.items()) {
                if (member.is_structured()) {
                    walkEvents(member, childPath(path, key), file);
                }
            }
        } else if (value.is_array()) {
            for (std::size_t i = 0; i < value.size(); ++i) {
                if (value[i].is_structured()) {
                    walkEvents(value[i], at(path, i), file);
                }
            }
        }
    }

    std::optional<data::JsonDocument> document(const std::string& path) {
        const std::optional<std::vector<std::uint8_t>> bytes = m_files(path);
        if (!bytes) {
            return std::nullopt;
        }
        std::string error;
        return data::parseJsonDocument(*bytes, error);
    }

    // Ссылки fn — возможности feature, если у документа своей нет (команда «Параллакс» в боевом событии — бой).
    template <class Fn> void withFeature(std::string_view feature, Fn&& fn) {
        const std::string_view previous = m_feature;
        if (m_feature.empty()) {
            m_feature = feature;
        }
        fn();
        m_feature = previous;
    }

private:
    void pluginCommand(const data::JsonDocument& command, const std::string& path, const std::string& file) {
        const auto id = command.find("id");
        if (id == command.end() || !id->is_string()) {
            return;
        }
        const std::string commandId = id->get<std::string>();
        const std::string owner = data::pluginOfCommand(commandId);
        const auto& list = m_game.project.plugins;
        const auto entry =
            std::find_if(list.begin(), list.end(), [&](const data::ProjectPlugin& p) { return p.id == owner; });
        const data::PluginDef* plugin = m_game.plugin(owner);
        if (entry == list.end() || !entry->enabled || plugin == nullptr) {
            return;
        }
        const data::PluginCommandDef* def = plugin->command(commandId);
        if (def == nullptr) {
            return;
        }
        const auto args = command.find("args");
        pluginFiles(def->args, args != command.end() ? *args : data::JsonDocument::object(), file,
                    childPath(path, "args"));
    }

    const GameData& m_game;
    const ProjectFiles& m_files;
    std::vector<AssetRef>& m_out;
    std::string_view m_feature;
    std::map<std::string, bool, std::less<>> m_soundMeta; // есть ли метаданные у звука (файл читается один раз)
};

// Сигнатура файла по его первым байтам.
bool hasSignature(const std::vector<std::uint8_t>& head, std::size_t offset, std::string_view signature) {
    return head.size() >= offset + signature.size() &&
           std::memcmp(head.data() + offset, signature.data(), signature.size()) == 0;
}

std::string kindProblem(AssetKind kind, const std::vector<std::uint8_t>& head) {
    using namespace std::string_view_literals;
    switch (kind) {
    case AssetKind::Image:
        return hasSignature(head, 0, "\x89PNG\r\n\x1a\n"sv) ? std::string()
                                                            : core::msg("assets.notPng", "не картинка PNG");
    case AssetKind::Audio:
        if (looksLikeAudio(head)) {
            return {};
        }
        // AAC (M15e, решение 12 плана M15): игра его не декодирует — редактор переводит его в Ogg при импорте.
        return looksLikeAac(head)
                   ? core::msg("assets.aac", "звук AAC игра не играет: добавьте файл через «Ресурсы» — редактор "
                                             "переведёт его в Ogg Vorbis")
                   : core::msg("assets.notAudio", "не звук Ogg Vorbis, WAV, MP3, FLAC или MIDI");
    case AssetKind::SoundFont:
        return hasSignature(head, 0, "RIFF"sv) && hasSignature(head, 8, "sfbk"sv)
                   ? std::string()
                   : core::msg("assets.notSoundFont", "не SoundFont 2 (.sf2)");
    case AssetKind::Font:
        return hasSignature(head, 0, "\x00\x01\x00\x00"sv) || hasSignature(head, 0, "OTTO"sv) ||
                       hasSignature(head, 0, "true"sv) || hasSignature(head, 0, "ttcf"sv)
                   ? std::string()
                   : core::msg("assets.notFont", "не шрифт TTF или OTF");
    case AssetKind::CharacterMeta:
    case AssetKind::WindowSkinMeta:
    case AssetKind::SoundMeta:
    case AssetKind::Any:
        return {};
    }
    return {};
}

bool sameIgnoringCase(const std::string& a, const std::string& b) {
    return SDL_strcasecmp(a.c_str(), b.c_str()) == 0;
}

// Файлы на диске: имена в папках (с точным регистром), чтобы не перечитывать одну папку много раз.
class DiskIndex {
public:
    explicit DiskIndex(std::string root) : m_root(std::move(root)) {}

    // Нет файла — пусто и в actual — путь с настоящим регистром, если файл есть в другом регистре.
    bool exists(const std::string& path, std::string& actual) {
        std::string real;
        std::size_t start = 0;
        bool exact = true;
        while (start < path.size()) {
            const std::size_t slash = path.find('/', start);
            const std::string part = path.substr(start, slash == std::string::npos ? std::string::npos : slash - start);
            const std::vector<std::string>& names = list(real);
            if (std::binary_search(names.begin(), names.end(), part)) {
                real += (real.empty() ? "" : "/") + part;
            } else {
                const auto other = std::find_if(names.begin(), names.end(),
                                                [&](const std::string& name) { return sameIgnoringCase(name, part); });
                if (other == names.end()) {
                    actual.clear();
                    return false;
                }
                exact = false;
                real += (real.empty() ? "" : "/") + *other;
            }
            if (slash == std::string::npos) {
                break;
            }
            start = slash + 1;
        }
        actual = exact ? std::string() : real;
        return exact;
    }

    [[nodiscard]] std::string full(const std::string& path) const { return m_root + path; }

private:
    const std::vector<std::string>& list(const std::string& relative) {
        const auto it = m_dirs.find(relative);
        if (it != m_dirs.end()) {
            return it->second;
        }
        const std::string full = relative.empty() ? (m_root.empty() ? std::string(".") : m_root) : m_root + relative;
        return m_dirs.emplace(relative, core::listDirectory(full)).first->second;
    }

    std::string m_root;
    std::map<std::string, std::vector<std::string>> m_dirs;
};

// Метаданные звука (M15b): разбираются, петля — внутри звука (его длина — audio::probeSound). Звука нет или он не
// звук — об этом скажет ссылка на сам звук.
data::DataIssue soundMetaProblem(DiskIndex& disk, const AssetRef& ref) {
    const std::optional<std::vector<std::uint8_t>> bytes = core::readFile(disk.full(ref.path));
    if (!bytes) {
        return {core::msg("assets.readFailed", "не удалось прочитать файл {0}", ref.path), {}, {}};
    }
    const data::LoadResult<data::SoundMeta> meta = data::parseSoundMeta(*bytes, ref.path);
    if (!meta) {
        return meta.issue();
    }
    if (!meta.value->loop || ref.sound.empty()) {
        return {};
    }
    std::string actual;
    if (!disk.exists(ref.sound, actual)) {
        return {};
    }
    const std::optional<std::vector<std::uint8_t>> sound = core::readFile(disk.full(ref.sound));
    // Петля мелодии MIDI (M15d) — в тиках.
    if (sound && audio::isMidi(*sound)) {
        const std::shared_ptr<const audio::MidiSong> song = audio::MidiSong::parse(*sound);
        if (!song) {
            return {};
        }
        if (std::string problem = data::validateSoundLoop(*meta.value->loop, song->info().ticks, true);
            !problem.empty()) {
            return data::fieldIssue(ref.path, "loop", core::msg("assets.soundLoop", "{0}: {1}", ref.sound, problem));
        }
        return {};
    }
    const std::optional<audio::SoundInfo> info = sound ? audio::probeSound(*sound) : std::nullopt;
    if (!info) {
        return {};
    }
    if (std::string problem = data::validateSoundLoop(*meta.value->loop, info->frames); !problem.empty()) {
        return data::fieldIssue(ref.path, "loop", core::msg("assets.soundLoop", "{0}: {1}", ref.sound, problem));
    }
    return {};
}

} // namespace

bool looksLikeAudio(std::span<const std::uint8_t> head) noexcept {
    const auto at = [&](std::size_t offset, std::string_view signature) {
        return head.size() >= offset + signature.size() &&
               std::memcmp(head.data() + offset, signature.data(), signature.size()) == 0;
    };
    if (at(0, "OggS") || at(0, "fLaC") || at(0, "ID3") || (at(0, "RIFF") && at(8, "WAVE")) || at(0, "MThd")) {
        return true;
    }
    // Кадр MPEG без тега: синхрослово — 11 единиц, слой не «00» (зарезервирован).
    return head.size() >= 2 && head[0] == 0xff && (head[1] & 0xe0) == 0xe0 && (head[1] & 0x06) != 0;
}

bool looksLikeAac(std::span<const std::uint8_t> head) noexcept {
    // Контейнер MP4 (.m4a): блок ftyp первым. Поток ADTS (.aac): синхрослово 12 единиц, слой «00».
    return (head.size() >= 8 && std::memcmp(head.data() + 4, "ftyp", 4) == 0) ||
           (head.size() >= 2 && head[0] == 0xff && (head[1] & 0xf6) == 0xf0);
}

bool validAssetPath(std::string_view path) noexcept {
    if (path.empty() || path.front() == '/' || path.find('\\') != std::string_view::npos ||
        path.find(':') != std::string_view::npos || path.back() == '/') {
        return false;
    }
    std::size_t start = 0;
    while (start <= path.size()) {
        const std::size_t slash = path.find('/', start);
        const std::string_view part =
            path.substr(start, slash == std::string_view::npos ? std::string_view::npos : slash - start);
        if (part.empty() || part == "." || part == "..") {
            return false;
        }
        if (slash == std::string_view::npos) {
            break;
        }
        start = slash + 1;
    }
    return true;
}

std::vector<AssetRef> collectAssetRefs(const GameData& game, const ProjectFiles& files,
                                       std::string_view projectFileName) {
    std::vector<AssetRef> refs;
    Collector c(game, files, refs);

    // Файл проекта.
    const data::ProjectDef& project = game.project;
    const std::string pf(projectFileName);
    c.add(project.font, AssetKind::Font, pf, "font");
    c.add(project.windowSkin, AssetKind::WindowSkinMeta, pf, "windowSkin");
    if (!project.windowSkin.empty()) {
        if (const std::optional<std::vector<std::uint8_t>> bytes = files(project.windowSkin)) {
            if (const data::LoadResult<data::WindowSkinDef> skin = data::parseWindowSkin(*bytes, project.windowSkin)) {
                c.add(skin.value->image, AssetKind::Image, project.windowSkin, "image");
            }
        }
    }
    c.add(project.titleScreen.image, AssetKind::Image, pf, "titleScreen.image");
    c.add(project.titleScreen.music, AssetKind::Audio, pf, "titleScreen.music");
    c.add(project.buttonPrompts.image, AssetKind::Image, pf, "buttonPrompts.image"); // свой лист подсказок (M16e)
    c.add(project.sounds.cursor, AssetKind::Audio, pf, "sounds.cursor");
    c.add(project.sounds.ok, AssetKind::Audio, pf, "sounds.ok");
    c.add(project.sounds.cancel, AssetKind::Audio, pf, "sounds.cancel");
    c.sheet(project.playerSheet, pf, "player.sheet");
    c.add(project.icon, AssetKind::Image, pf, "icon");
    c.setFeature("plugins");
    for (std::size_t i = 0; i < project.plugins.size(); ++i) {
        const data::ProjectPlugin& entry = project.plugins[i];
        const data::PluginDef* plugin = game.plugin(entry.id);
        if (!entry.enabled || plugin == nullptr) {
            continue;
        }
        const data::JsonDocument values = data::JsonDocument::parse(entry.paramsJson, nullptr, false);
        c.pluginFiles(plugin->params, values, pf, at("plugins", i) + ".params");
    }

    c.setFeature({});

    // База данных.
    const data::Database& db = game.database;
    const std::string system = "data/database/system.json";
    c.add(db.system.sounds.buy, AssetKind::Audio, system, "sounds.buy");
    c.add(db.system.sounds.use, AssetKind::Audio, system, "sounds.use");
    c.add(db.system.sounds.equip, AssetKind::Audio, system, "sounds.equip");
    c.add(db.system.sounds.error, AssetKind::Audio, system, "sounds.error");
    c.setFeature("weather");
    c.add(db.system.sounds.thunder, AssetKind::Audio, system, "sounds.thunder");
    // SoundFont мелодий MIDI (M15d).
    c.setFeature("midi");
    c.add(db.system.audio.soundFont, AssetKind::SoundFont, system, "audio.soundFont");
    c.setFeature({});
    c.add(db.system.icons.image, AssetKind::Image, system, "icons.image");
    // Бой: фоны, музыка и звуки, враги, группы и их события, анимации (их показывает только бой).
    c.setFeature("battle");
    const data::BattleSystemDef& battle = db.system.battle;
    c.add(battle.background, AssetKind::Image, system, "battle.background");
    c.add(battle.music, AssetKind::Audio, system, "battle.music");
    // Джинглы победы и нового уровня (M15a) — только после боя.
    c.add(db.system.audio.jingles.victory, AssetKind::Audio, system, "audio.jingles.victory");
    for (std::size_t i = 0; i < db.system.footsteps.size(); ++i) {
        c.add(db.system.footsteps[i].file, AssetKind::Audio, system, at("footsteps", i) + ".file"); // M15b
    }
    c.add(db.system.audio.jingles.levelUp, AssetKind::Audio, system, "audio.jingles.levelUp");
    c.add(battle.defeatMusic, AssetKind::Audio, system, "battle.defeatMusic");
    const std::pair<const std::string*, const char*> battleSounds[] = {
        {&battle.sounds.start, "start"},
        {&battle.sounds.enemyDamage, "enemyDamage"},
        {&battle.sounds.enemyCollapse, "enemyCollapse"},
        {&battle.sounds.actorDamage, "actorDamage"},
        {&battle.sounds.actorCollapse, "actorCollapse"},
        {&battle.sounds.recovery, "recovery"},
        {&battle.sounds.miss, "miss"},
        {&battle.sounds.evade, "evade"},
        {&battle.sounds.escape, "escape"},
    };
    for (const auto& [value, key] : battleSounds) {
        c.add(*value, AssetKind::Audio, system, std::string("battle.sounds.") + key);
    }
    c.setFeature({});
    const std::string actors = "data/database/actors.json";
    for (std::size_t i = 0; i < db.actors.size(); ++i) {
        c.sheet(db.actors[i].sheet, actors, at("actors", i) + ".sheet");
        c.add(db.actors[i].portrait, AssetKind::Image, actors, at("actors", i) + ".portrait");
    }
    c.setFeature("battle");
    const std::string enemies = "data/database/enemies.json";
    for (std::size_t i = 0; i < db.enemies.size(); ++i) {
        c.add(db.enemies[i].image, AssetKind::Image, enemies, at("enemies", i) + ".image");
    }
    const std::string troops = "data/database/troops.json";
    for (std::size_t i = 0; i < db.troops.size(); ++i) {
        c.add(db.troops[i].background, AssetKind::Image, troops, at("troops", i) + ".background");
        c.add(db.troops[i].music, AssetKind::Audio, troops, at("troops", i) + ".music");
    }
    if (const std::optional<data::JsonDocument> document = c.document(troops)) {
        c.walkEvents(*document, {}, troops);
    }
    const std::string animations = "data/database/animations.json";
    for (std::size_t i = 0; i < db.animations.size(); ++i) {
        const data::AnimationDef& animation = db.animations[i];
        c.add(animation.image, AssetKind::Image, animations, at("animations", i) + ".image");
        for (std::size_t e = 0; e < animation.events.size(); ++e) {
            if (animation.events[e].type == data::AnimationEventType::Sound) {
                c.add(animation.events[e].file, AssetKind::Audio, animations,
                      at(at("animations", i) + ".events", e) + ".file");
            }
        }
    }
    c.setFeature("particles");
    const std::string particles = "data/database/particles.json";
    for (std::size_t i = 0; i < db.particles.size(); ++i) {
        const data::ParticleEmitter& emitter = db.particles[i].emitter;
        if (emitter.texture == data::ParticleTexture::Image) {
            c.add(emitter.image, AssetKind::Image, particles, at("particles", i) + ".emitter.image");
        }
    }
    c.setFeature({});
    for (const data::TilemapDef& tilemap : game.tilemaps.tilemaps) {
        const std::string path = "data/tilemaps/" + tilemap.id + ".json";
        for (std::size_t i = 0; i < tilemap.images.size(); ++i) {
            c.add(tilemap.images[i].path, AssetKind::Image, path, at("images", i) + ".path");
        }
    }

    // Карты и общие события.
    for (const data::MapIndexEntry& entry : game.maps.maps) {
        const std::string path = "data/maps/" + entry.file;
        const std::optional<data::JsonDocument> document = c.document(path);
        if (!document || !document->is_object()) {
            continue;
        }
        for (const auto& [key, kind, feature] :
             {std::tuple{"music", AssetKind::Audio, std::string_view{}},
              std::tuple{"battleBackground", AssetKind::Image, std::string_view("battle")}}) {
            const auto value = document->find(key);
            if (value != document->end() && value->is_string()) {
                c.setFeature(feature);
                c.add(value->get<std::string>(), kind, path, key);
            }
        }
        // Фон карты (M15a).
        c.setFeature({});
        if (const auto ambience = document->find("ambience"); ambience != document->end() && ambience->is_array()) {
            for (std::size_t i = 0; i < ambience->size(); ++i) {
                const data::JsonDocument& track = (*ambience)[i];
                const auto file = track.is_object() ? track.find("file") : track.end();
                if (file != track.end() && file->is_string()) {
                    c.add(file->get<std::string>(), AssetKind::Audio, path, at("ambience", i) + ".file");
                }
            }
        }
        // Слои параллакса (M13c).
        c.setFeature("parallax");
        if (const auto parallax = document->find("parallax"); parallax != document->end() && parallax->is_array()) {
            for (std::size_t i = 0; i < parallax->size(); ++i) {
                const data::JsonDocument& layer = (*parallax)[i];
                const auto image = layer.is_object() ? layer.find("image") : layer.end();
                if (image != layer.end() && image->is_string()) {
                    c.add(image->get<std::string>(), AssetKind::Image, path, at("parallax", i) + ".image");
                }
            }
        }
        c.setFeature({});
        c.walkEvents(*document, {}, path);
    }
    for (const auto& [id, event] : game.commonEvents) {
        const std::string path = "data/common-events/" + std::to_string(id) + ".json";
        if (const std::optional<data::JsonDocument> document = c.document(path)) {
            c.walkEvents(*document, {}, path);
        }
    }
    return refs;
}

void checkAssetRefs(const GameData& game, const std::vector<AssetRef>& refs, std::vector<ProjectIssue>& issues) {
    DiskIndex disk(game.paths.root());
    std::set<std::pair<std::string, std::string>> reported; // файл данных — путь ресурса
    std::set<std::pair<std::string, std::string>> fields; // файл данных — поле с ошибкой
    for (const AssetRef& ref : refs) {
        if (reported.contains({ref.file, ref.path}) || (!ref.field.empty() && fields.contains({ref.file, ref.field}))) {
            continue;
        }
        reported.insert({ref.file, ref.path});
        std::string problem;
        std::string actual;
        if (!validAssetPath(ref.path)) {
            problem = core::msg("assets.badPath",
                                "путь «{0}» — не от корня проекта: нужен путь через «/» без «..» и «\\», например "
                                "assets/system/icon.png",
                                ref.path);
        } else if (!disk.exists(ref.path, actual)) {
            problem = actual.empty()
                          ? core::msg("assets.noFile", "файла {0} нет", ref.path)
                          : core::msg("assets.fileCase",
                                      "файла {0} нет, есть {1} — регистр букв отличается: Windows его не различает, а "
                                      "собранная игра, Linux и Android различают",
                                      ref.path, actual);
        } else if (ref.kind == AssetKind::SoundMeta) {
            if (data::DataIssue error = soundMetaProblem(disk, ref); !error.empty()) {
                // Ошибка — в самом файле метаданных: показываем её у него.
                if (reported.insert({ref.path, ref.path}).second) {
                    issues.push_back({ref.path, std::move(error.field), std::move(error.message)});
                }
            }
            continue;
        } else if (ref.kind == AssetKind::CharacterMeta || ref.kind == AssetKind::WindowSkinMeta) {
            const std::optional<std::vector<std::uint8_t>> bytes = core::readFile(disk.full(ref.path));
            if (!bytes) {
                problem = core::msg("assets.readFailed", "не удалось прочитать файл {0}", ref.path);
            } else {
                data::DataIssue error = ref.kind == AssetKind::CharacterMeta
                                            ? data::parseCharacterSheet(*bytes, ref.path).issue()
                                            : data::parseWindowSkin(*bytes, ref.path).issue();
                if (!error.empty()) {
                    // Ошибка — в самом файле метаданных: показываем её у него.
                    if (reported.insert({ref.path, ref.path}).second) {
                        issues.push_back({ref.path, std::move(error.field), std::move(error.message)});
                    }
                    continue;
                }
            }
        } else if (ref.kind != AssetKind::Any) {
            const std::optional<std::vector<std::uint8_t>> head = core::readFileHead(disk.full(ref.path), 16);
            if (std::string kind = kindProblem(ref.kind, head.value_or(std::vector<std::uint8_t>{})); !kind.empty()) {
                problem = core::msg("assets.wrongKind", "{0} — {1}", ref.path, kind);
            } else if (ref.kind == AssetKind::SoundFont) {
                // SoundFont (M15d) разбирается целиком: заголовок верный, а пресеты испорчены — тоже ошибка.
                const std::optional<std::vector<std::uint8_t>> bytes = core::readFile(disk.full(ref.path));
                std::string error = "файл не прочитан";
                if (!bytes || !audio::SoundFont::load(*bytes, &error)) {
                    problem = core::msg("assets.wrongKind", "{0} — {1}", ref.path, error);
                }
            }
        }
        if (problem.empty()) {
            continue;
        }
        fields.insert({ref.file, ref.field});
        data::DataIssue issue = data::fieldIssue(ref.file, ref.field, problem);
        issues.push_back({ref.file, std::move(issue.field), std::move(issue.message)});
    }
}

void checkMidi(const GameData& game, const std::vector<AssetRef>& refs, std::vector<ProjectIssue>& issues,
               std::vector<ProjectIssue>& warnings) {
    DiskIndex disk(game.paths.root());
    const data::Features& features = game.project.features;
    const std::string& soundFontPath = game.database.system.audio.soundFont;
    std::shared_ptr<const audio::SoundFont> font; // разбирается при первой мелодии
    bool fontRead = false;
    std::map<std::string, std::shared_ptr<const audio::MidiSong>> songs; // путь — мелодия (nullptr — не MIDI)
    std::set<std::pair<std::string, std::string>> reported; // файл данных — путь
    const auto report = [](std::vector<ProjectIssue>& list, const AssetRef& ref, const std::string& message) {
        data::DataIssue issue = data::fieldIssue(ref.file, ref.field, message);
        list.push_back({ref.file, std::move(issue.field), std::move(issue.message)});
    };
    for (const AssetRef& ref : refs) {
        std::string actual;
        if (ref.kind != AssetKind::Audio || !validAssetPath(ref.path) || !disk.exists(ref.path, actual) ||
            !reported.insert({ref.file, ref.path}).second) {
            continue;
        }
        auto known = songs.find(ref.path);
        if (known == songs.end()) {
            std::shared_ptr<const audio::MidiSong> song;
            const std::optional<std::vector<std::uint8_t>> head = core::readFileHead(disk.full(ref.path), 16);
            if (head && audio::isMidi(*head)) {
                const std::optional<std::vector<std::uint8_t>> bytes = core::readFile(disk.full(ref.path));
                std::string error = "файл не прочитан";
                song = bytes ? audio::MidiSong::parse(*bytes, &error) : nullptr;
                if (!song) {
                    report(issues, ref,
                           core::msg("assets.midiBroken", "{0} — файл MIDI не разбирается: {1}", ref.path, error));
                    songs.emplace(ref.path, nullptr);
                    continue;
                }
            }
            known = songs.emplace(ref.path, std::move(song)).first;
        }
        if (!known->second) {
            continue; // не MIDI
        }
        const audio::MidiSong& song = *known->second;
        if (!features.midi) {
            const data::FeatureInfo* feature = data::findFeature("midi");
            report(warnings, ref,
                   core::msg("check.featureField", "использует выключенную возможность «{0}» ({1} → Возможности)",
                             data::featureTitle(*feature), data::featureAreaTitle(feature->area)));
            continue;
        }
        if (soundFontPath.empty()) {
            report(issues, ref,
                   core::msg("assets.midiNoSoundFont",
                             "{0} — MIDI без SoundFont не звучит: задайте SoundFont в «Технологии → Звук» (поле "
                             "audio.soundFont файла system.json)",
                             ref.path));
            continue;
        }
        if (!std::exchange(fontRead, true) && validAssetPath(soundFontPath) && disk.exists(soundFontPath, actual)) {
            if (const std::optional<std::vector<std::uint8_t>> bytes = core::readFile(disk.full(soundFontPath))) {
                font = audio::SoundFont::load(*bytes); // испорченный — ошибка у самого поля SoundFont
            }
        }
        if (!font) {
            continue;
        }
        if (const std::vector<audio::MidiProgram> missing = audio::missingPrograms(song.info(), *font);
            !missing.empty()) {
            std::string list;
            for (const audio::MidiProgram& program : missing) {
                list += list.empty() ? "" : ", ";
                list += program.bank == 128
                            ? core::msg("assets.midiDrums", "ударные {0}", program.program)
                            : core::msg("assets.midiProgram", "{0} (банк {1})", program.program, program.bank);
            }
            report(warnings, ref,
                   core::msg("assets.midiMissing", "{0}: в SoundFont {1} нет инструментов {2} — звучат ближайшие",
                             ref.path, soundFontPath, list));
        }
    }
}

void checkWav(const GameData& game, const std::vector<AssetRef>& refs, std::vector<ProjectIssue>& issues,
              std::vector<ProjectIssue>& warnings) {
    constexpr std::uint64_t kMegabyte = std::uint64_t{1024} * 1024;
    DiskIndex disk(game.paths.root());
    struct Wav {
        std::optional<audio::WavFormat> format; // nullopt — не WAV
        std::uint64_t size = 0;
    };
    std::map<std::string, Wav> files; // путь — вид файла (читается один раз)
    std::set<std::pair<std::string, std::string>> reported; // файл данных — путь
    const auto report = [](std::vector<ProjectIssue>& list, const AssetRef& ref, const std::string& message) {
        data::DataIssue issue = data::fieldIssue(ref.file, ref.field, message);
        list.push_back({ref.file, std::move(issue.field), std::move(issue.message)});
    };
    for (const AssetRef& ref : refs) {
        std::string actual;
        if (ref.kind != AssetKind::Audio || !validAssetPath(ref.path) || !disk.exists(ref.path, actual) ||
            !reported.insert({ref.file, ref.path}).second) {
            continue;
        }
        auto known = files.find(ref.path);
        if (known == files.end()) {
            Wav wav;
            if (const std::optional<std::vector<std::uint8_t>> head =
                    core::readFileHead(disk.full(ref.path), kWavHead)) {
                wav.format = audio::readWavFormat(*head);
            }
            if (wav.format) {
                wav.size = core::fileSize(disk.full(ref.path)).value_or(0);
            }
            known = files.emplace(ref.path, wav).first;
        }
        const Wav& wav = known->second;
        if (!wav.format) {
            continue; // не WAV или блока fmt нет в начале файла — такой файл не разберёт и игра
        }
        if (!wav.format->playable()) {
            const std::string codec =
                wav.format->bits > 0
                    ? core::msg("assets.wavBits", "{0}, {1} бит", audio::wavCodecName(*wav.format), wav.format->bits)
                    : audio::wavCodecName(*wav.format);
            report(issues, ref,
                   core::msg("assets.wavCodec",
                             "{0} — WAV ({1}) игра не играет: она играет WAV PCM 8–32 бита, float, A-law, µ-law и "
                             "ADPCM; переведите файл в Ogg Vorbis («Ресурсы» → «Перевести в Ogg»)",
                             ref.path, codec));
            continue;
        }
        if (wav.size > kLargeWavBytes) {
            report(warnings, ref,
                   core::msg("assets.wavLarge",
                             "{0} — WAV {1} МБ: большой файл (в игре он целиком лежит в памяти) — переведите его в "
                             "Ogg Vorbis («Ресурсы» → «Перевести в Ogg»)",
                             ref.path, (wav.size + kMegabyte / 2) / kMegabyte));
        }
    }
}

} // namespace rccfrg::gameplay
