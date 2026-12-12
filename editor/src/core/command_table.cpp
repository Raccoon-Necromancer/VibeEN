#include <rccfrg/editor/command_table.hpp>

#include <rccfrg/data/database.hpp>
#include <rccfrg/data/event.hpp>
#include <rccfrg/data/parallax.hpp>
#include <rccfrg/data/plugin.hpp>
#include <rccfrg/editor/plugin_documents.hpp>
#include <rccfrg/gameplay/game_data.hpp>

#include <algorithm>
#include <array>
#include <cstdio>

namespace rccfrg::editor {

namespace {

using K = FieldKind;

constexpr FieldDesc field(std::string_view key, FieldKind kind, std::string_view label) {
    return {key, kind, label, 0, 0, {}, false, {}};
}
// Необязательное поле: пустое значение убирается из данных.
constexpr FieldDesc optional(std::string_view key, FieldKind kind, std::string_view label) {
    return {key, kind, label, 0, 0, {}, true, {}};
}
constexpr FieldDesc number(std::string_view key, std::string_view label, int min, int max) {
    return {key, K::Int, label, min, max, {}, false, {}};
}
// Дробное число: пределы — в сотых.
constexpr FieldDesc decimal(std::string_view key, std::string_view label, int min, int max) {
    return {key, K::Number, label, min, max, {}, false, {}};
}
constexpr FieldDesc choice(std::string_view key, std::string_view label, std::string_view values) {
    return {key, K::Choice, label, 0, 0, values, false, {}};
}
// Поле, которое видно только при значениях поля-выбора (FieldDesc::visibleWhen).
constexpr FieldDesc when(FieldDesc desc, std::string_view condition) {
    desc.visibleWhen = condition;
    return desc;
}

constexpr std::string_view kTextKeys[] = {"cmd", "speaker", "text"};
constexpr FieldDesc kTextFields[] = {optional("speaker", K::Text, "speaker"), field("text", K::Markup, "text")};

constexpr std::string_view kChoiceKeys[] = {"cmd", "options", "cancel", "branches"};

constexpr std::string_view kIfKeys[] = {"cmd", "cond", "then", "else"};

constexpr std::string_view kSetSwitchKeys[] = {"cmd", "id", "value"};
constexpr FieldDesc kSetSwitchFields[] = {field("id", K::Switch, "switch"), field("value", K::Bool, "switchValue")};

constexpr std::string_view kSetVarKeys[] = {"cmd", "id", "op", "value"};
constexpr FieldDesc kSetVarFields[] = {field("id", K::Variable, "variable"),
                                       choice("op", "assignOp", "=|+=|-=|*=|/=|%="),
                                       number("value", "value", -99'999'999, 99'999'999)};

constexpr std::string_view kSelfSwitchKeys[] = {"cmd", "id", "value"};
constexpr FieldDesc kSelfSwitchFields[] = {field("id", K::SelfSwitch, "selfSwitch"),
                                           field("value", K::Bool, "switchValue")};

constexpr std::string_view kWaitKeys[] = {"cmd", "frames"};
constexpr FieldDesc kWaitFields[] = {number("frames", "frames", 1, 60 * 60 * 10)};

constexpr std::string_view kCommentKeys[] = {"cmd", "text"};
constexpr FieldDesc kCommentFields[] = {field("text", K::Multiline, "comment")};

constexpr std::string_view kTransferKeys[] = {"cmd", "map", "x", "y", "direction", "transition"};
constexpr FieldDesc kTransferFields[] = {field("map", K::Map, "map"), number("x", "x", 0, 1023),
                                         number("y", "y", 0, 1023), optional("direction", K::Direction, "direction"),
                                         choice("transition", "transition", "fade|dissolve|none")};

constexpr std::string_view kMoveRouteKeys[] = {"cmd", "target", "route", "repeat", "skip", "wait"};

constexpr std::string_view kCallCommonKeys[] = {"cmd", "id"};
constexpr FieldDesc kCallCommonFields[] = {field("id", K::CommonEvent, "commonEvent")};

constexpr std::string_view kLoopKeys[] = {"cmd", "commands"};

constexpr std::string_view kNameInputKeys[] = {"cmd", "actor", "maxLength"};
constexpr FieldDesc kNameInputFields[] = {field("actor", K::Actor, "actor"),
                                          number("maxLength", "maxLength", 1, data::kMaxNameLength)};
constexpr std::string_view kCmdOnly[] = {"cmd"};

// Высота (проценты, по умолчанию 100) и панорама (−100…100, по умолчанию 0) звука (M15a).
constexpr FieldDesc pitch(int min, int max) {
    return {"pitch", K::Pitch, "pitch", min, max, {}, true, {}};
}
constexpr FieldDesc kPan = {"pan", K::Pan, "pan", data::kMinSoundPan, data::kMaxSoundPan, {}, true, {}};
constexpr FieldDesc kVolume = number("volume", "volume", 0, 100);
constexpr FieldDesc kFade = number("fade", "fadeFrames", 0, 60 * 60);

constexpr std::string_view kMusicKeys[] = {"cmd", "file", "volume", "fade", "pitch", "pan"};
constexpr FieldDesc kMusicFields[] = {optional("file", K::Music, "music"), kVolume, kFade,
                                      pitch(data::kMinSoundPitch, data::kMaxSoundPitch), kPan};

constexpr std::string_view kSoundKeys[] = {"cmd", "file", "volume", "pitch", "pan", "target", "x", "y", "radius"};
constexpr FieldDesc kSoundFields[] = {field("file", K::Sound, "sound"), kVolume, pitch(50, 200), kPan,
                                      field("target", K::SoundTarget, "soundTarget")};

// Команды звука M15a.
constexpr std::string_view kAmbienceKeys[] = {"cmd", "track", "file", "volume", "pitch", "pan", "fade"};
constexpr FieldDesc kAmbienceFields[] = {number("track", "ambienceTrack", 1, data::kAmbienceTracks),
                                         optional("file", K::Ambience, "ambience"),
                                         kVolume,
                                         pitch(data::kMinSoundPitch, data::kMaxSoundPitch),
                                         kPan,
                                         kFade};
constexpr std::string_view kStopAmbienceKeys[] = {"cmd", "track", "fade"};
constexpr FieldDesc kStopAmbienceFields[] = {number("track", "ambienceTrackAll", 0, data::kAmbienceTracks), kFade};
constexpr std::string_view kJingleKeys[] = {"cmd", "file", "volume", "pitch", "pan", "duck", "wait"};
constexpr FieldDesc kJingleFields[] = {field("file", K::Jingle, "jingle"),
                                       kVolume,
                                       pitch(data::kMinSoundPitch, data::kMaxSoundPitch),
                                       kPan,
                                       field("duck", K::Bool, "jingleDuck"),
                                       field("wait", K::Bool, "waitEnd")};
constexpr std::string_view kFadeKeys[] = {"cmd", "fade"};
constexpr FieldDesc kFadeFields[] = {kFade};
// Эффект звука (M15c).
constexpr std::string_view kAudioEffectKeys[] = {"cmd", "bus", "preset", "share", "frames", "wait"};
constexpr FieldDesc kAudioEffectFields[] = {
    choice("bus", "effectBus", "all|music|ambience|world"), field("preset", K::EffectPreset, "effectPreset"),
    number("share", "effectShare", 0, 100), number("frames", "frames", 0, 3600), field("wait", K::Bool, "waitEnd")};

constexpr std::string_view kPluginKeys[] = {"cmd", "id", "args", "speaker"};
constexpr FieldDesc kPluginFields[] = {field("id", K::Text, "pluginCommand"), optional("args", K::Json, "pluginArgs"),
                                       optional("speaker", K::Text, "speaker")};

constexpr std::string_view kScriptKeys[] = {"cmd", "code"};
constexpr FieldDesc kScriptFields[] = {field("code", K::Code, "code")};

constexpr std::string_view kGoldKeys[] = {"cmd", "op", "amount"};
constexpr FieldDesc kGoldFields[] = {choice("op", "sign", "+|-"), number("amount", "amount", 0, data::kMaxGold)};

constexpr std::string_view kItemsKeys[] = {"cmd", "item", "weapon", "armor", "accessory", "op", "amount"};
constexpr FieldDesc kItemsFields[] = {field("item", K::ItemOrEquipment, "item"), choice("op", "sign", "+|-"),
                                      number("amount", "amount", 0, data::kMaxItemCount)};

constexpr std::string_view kPartyKeys[] = {"cmd", "actor", "op", "initialize"};
constexpr FieldDesc kPartyFields[] = {field("actor", K::Actor, "actor"), choice("op", "partyOp", "add|remove"),
                                      field("initialize", K::Bool, "initialize")};

constexpr std::string_view kExpKeys[] = {"cmd", "actor", "op", "amount"};
constexpr FieldDesc kExpFields[] = {field("actor", K::ActorOrParty, "actor"), choice("op", "sign", "+|-"),
                                    number("amount", "amount", 0, 9'999'999)};
constexpr FieldDesc kLevelFields[] = {field("actor", K::ActorOrParty, "actor"), choice("op", "sign", "+|-"),
                                      number("amount", "amount", 0, data::kMaxLevel)};

constexpr std::string_view kRecoverKeys[] = {"cmd", "actor"};
constexpr FieldDesc kRecoverFields[] = {field("actor", K::ActorOrParty, "actor")};

constexpr std::string_view kShopKeys[] = {"cmd", "goods", "purchaseOnly"};
constexpr FieldDesc kShopFields[] = {field("purchaseOnly", K::Bool, "purchaseOnly")};

constexpr std::string_view kAccessKeys[] = {"cmd", "enabled"};
constexpr FieldDesc kAccessFields[] = {field("enabled", K::Bool, "enabled")};

constexpr std::string_view kBattleKeys[] = {"cmd", "troop", "canEscape", "canLose", "win", "escape", "lose"};
constexpr FieldDesc kBattleFields[] = {field("troop", K::Troop, "troop"), field("canEscape", K::Bool, "canEscape"),
                                       field("canLose", K::Bool, "canLose")};

constexpr std::string_view kHpKeys[] = {"cmd", "actor", "enemy", "op", "amount", "canKnockOut"};
constexpr FieldDesc kHpFields[] = {field("actor", K::BattlerTarget, "target"), choice("op", "sign", "+|-"),
                                   number("amount", "amount", 0, 999'999),
                                   field("canKnockOut", K::Bool, "canKnockOut")};

constexpr std::string_view kStateKeys[] = {"cmd", "actor", "enemy", "op", "state"};
constexpr FieldDesc kStateFields[] = {field("actor", K::BattlerTarget, "target"), choice("op", "stateOp", "add|remove"),
                                      field("state", K::State, "state")};

constexpr std::string_view kEscapeKeys[] = {"cmd", "enemy"};
constexpr FieldDesc kEscapeFields[] = {field("enemy", K::Enemy, "enemy")};

constexpr std::string_view kScreenToneKeys[] = {"cmd", "red", "green", "blue", "gray", "frames", "wait"};
constexpr FieldDesc kScreenToneFields[] = {number("red", "red", -255, 255),     number("green", "green", -255, 255),
                                           number("blue", "blue", -255, 255),   number("gray", "gray", 0, 255),
                                           number("frames", "frames", 0, 3600), field("wait", K::Bool, "waitEnd")};

constexpr std::string_view kScreenFlashKeys[] = {"cmd", "color", "strength", "frames", "wait"};
constexpr FieldDesc kScreenFlashFields[] = {field("color", K::Color, "color"), number("strength", "strength", 0, 255),
                                            number("frames", "frames", 1, 3600), field("wait", K::Bool, "waitEnd")};

constexpr std::string_view kScreenEffectKeys[] = {"cmd", "effect", "strength", "frames", "wait"};
constexpr FieldDesc kScreenEffectFields[] = {choice("effect", "screenEffect", "blur|wave"),
                                             number("strength", "strength", 0, data::kMaxScreenEffectStrength),
                                             number("frames", "frames", 0, 3600), field("wait", K::Bool, "waitEnd")};

constexpr std::string_view kParticlesKeys[] = {"cmd", "effect", "target", "x", "y", "mode"};
constexpr FieldDesc kParticlesFields[] = {choice("mode", "particlesMode", "once|loop|stop"),
                                          field("effect", K::ParticleEffect, "particleEffect"),
                                          field("target", K::ParticleTarget, "particleTarget")};

constexpr std::string_view kWeatherKeys[] = {"cmd", "kind", "power", "effect", "frames", "wait"};
constexpr FieldDesc kWeatherFields[] = {choice("kind", "weatherKind", "none|rain|storm|snow|effect"),
                                        number("power", "weatherPower", data::kMinWeatherPower, data::kMaxWeatherPower),
                                        field("effect", K::WeatherEffect, "weatherEffect"),
                                        number("frames", "frames", 0, 3600), field("wait", K::Bool, "waitEnd")};

// Камера (M13c).
constexpr std::string_view kScrollMapKeys[] = {"cmd", "mode", "direction", "distance", "x", "y", "speed", "wait"};
constexpr FieldDesc kScrollMapFields[] = {choice("mode", "scrollMode", "by|to|back"),
                                          when(choice("direction", "direction", "right|left|up|down"), "mode=by"),
                                          when(number("distance", "distance", 1, data::kMaxScrollDistance), "mode=by"),
                                          when(number("x", "x", 0, 1023), "mode=to"),
                                          when(number("y", "y", 0, 1023), "mode=to"),
                                          number("speed", "moveSpeed", 1, 6),
                                          field("wait", K::Bool, "waitEnd")};

constexpr std::string_view kCameraKeys[] = {"cmd", "target"};
constexpr FieldDesc kCameraFields[] = {field("target", K::CameraTarget, "cameraTarget")};

constexpr std::string_view kCameraZoomKeys[] = {"cmd", "zoom", "frames", "wait"};
constexpr FieldDesc kCameraZoomFields[] = {decimal("zoom", "zoom", 50, 400), number("frames", "frames", 0, 3600),
                                           field("wait", K::Bool, "waitEnd")};

constexpr std::string_view kScreenShakeKeys[] = {"cmd", "power", "speed", "frames", "wait"};
constexpr FieldDesc kScreenShakeFields[] = {number("power", "shakePower", 1, 9), number("speed", "shakeSpeed", 1, 9),
                                            number("frames", "frames", 0, 3600), field("wait", K::Bool, "waitEnd")};

// Вибрация (M16e): сила в процентах и время в шагах; событие не ждёт.
constexpr std::string_view kRumbleKeys[] = {"cmd", "power", "frames"};
constexpr FieldDesc kRumbleFields[] = {number("power", "rumblePower", 1, 100),
                                       number("frames", "frames", 1, data::kMaxRumbleFrames)};

constexpr std::string_view kParallaxKeys[] = {"cmd", "layer", "image", "scrollX", "scrollY", "autoX", "autoY"};
constexpr FieldDesc kParallaxFields[] = {
    number("layer", "parallaxLayer", 1, static_cast<int>(data::kMaxParallaxLayers)),
    field("image", K::ParallaxImage, "parallaxImage"),
    decimal("scrollX", "parallaxScrollX", -400, 400),
    decimal("scrollY", "parallaxScrollY", -400, 400),
    decimal("autoX", "parallaxAutoX", -200000, 200000),
    decimal("autoY", "parallaxAutoY", -200000, 200000)};

// Время суток и свет (M13d).
constexpr std::string_view kTimeKeys[] = {"cmd", "mode", "hour", "minute", "speed"};
constexpr FieldDesc kTimeFields[] = {choice("mode", "timeMode", "set|run|stop|speed"),
                                     when(number("hour", "hour", 0, 23), "mode=set"),
                                     when(number("minute", "minute", 0, 59), "mode=set"),
                                     when(number("speed", "clockSpeed", 0, data::kMaxClockSpeed), "mode=speed")};

constexpr std::string_view kLightKeys[] = {"cmd",       "target",  "mode",    "radius", "color",
                                           "intensity", "flicker", "offsetX", "offsetY"};
constexpr FieldDesc kLightFields[] = {
    field("target", K::CharacterTarget, "lightTarget"),
    choice("mode", "lightMode", "on|off"),
    when(number("radius", "lightRadius", data::kMinLightRadius, data::kMaxLightRadius), "mode=on"),
    when(field("color", K::Color, "lightColor"), "mode=on"),
    when(decimal("intensity", "lightIntensity", 0, 200), "mode=on"),
    when(decimal("flicker", "lightFlicker", 0, 100), "mode=on"),
    when(number("offsetX", "offsetX", -data::kMaxLightOffset, data::kMaxLightOffset), "mode=on"),
    when(number("offsetY", "offsetY", -data::kMaxLightOffset, data::kMaxLightOffset), "mode=on")};

// Шейдеры плагинов (M13e).
constexpr std::string_view kScreenFilterKeys[] = {"cmd", "shader", "mode", "params", "frames", "wait"};
constexpr FieldDesc kScreenFilterFields[] = {field("shader", K::FilterShader, "filterShader"),
                                             choice("mode", "filterMode", "on|off|set"),
                                             when(optional("params", K::ShaderParams, "shaderParams"), "mode=on|set"),
                                             number("frames", "frames", 0, 3600), field("wait", K::Bool, "waitEnd")};

using G = CommandGroup;
using F = CustomForm;

// Порядок — как в палитре внутри группы.
const CommandDesc kTable[] = {
    {"text", G::Message, kTextFields, F::Text, false, kTextKeys},
    {"choice", G::Message, {}, F::Choice, false, kChoiceKeys},
    {"comment", G::Message, kCommentFields, F::None, false, kCommentKeys},
    {"if", G::Flow, {}, F::If, false, kIfKeys},
    {"loop", G::Flow, {}, F::None, false, kLoopKeys},
    {"break", G::Flow, {}, F::None, true, kCmdOnly},
    {"wait", G::Flow, kWaitFields, F::None, false, kWaitKeys},
    {"call-common", G::Flow, kCallCommonFields, F::None, false, kCallCommonKeys},
    {"set-switch", G::Variables, kSetSwitchFields, F::None, false, kSetSwitchKeys},
    {"set-var", G::Variables, kSetVarFields, F::None, false, kSetVarKeys},
    {"self-switch", G::Variables, kSelfSwitchFields, F::None, false, kSelfSwitchKeys},
    {"change-gold", G::Party, kGoldFields, F::None, false, kGoldKeys},
    {"change-items", G::Party, kItemsFields, F::None, false, kItemsKeys},
    {"change-party", G::Party, kPartyFields, F::None, false, kPartyKeys},
    {"change-exp", G::Party, kExpFields, F::None, false, kExpKeys},
    {"change-level", G::Party, kLevelFields, F::None, false, kExpKeys},
    {"recover-all", G::Party, kRecoverFields, F::None, false, kRecoverKeys},
    {"change-hp", G::Party, kHpFields, F::None, false, kHpKeys},
    {"change-state", G::Party, kStateFields, F::None, false, kStateKeys},
    {"transfer", G::Map, kTransferFields, F::Transfer, false, kTransferKeys},
    {"move-route", G::Map, {}, F::MoveRoute, false, kMoveRouteKeys},
    {"screen-tone", G::Map, kScreenToneFields, F::None, false, kScreenToneKeys},
    {"screen-flash", G::Map, kScreenFlashFields, F::None, false, kScreenFlashKeys},
    {"screen-effect", G::Map, kScreenEffectFields, F::None, false, kScreenEffectKeys},
    {"particles", G::Map, kParticlesFields, F::None, false, kParticlesKeys},
    {"weather", G::Map, kWeatherFields, F::None, false, kWeatherKeys},
    {"scroll-map", G::Map, kScrollMapFields, F::None, false, kScrollMapKeys},
    {"camera", G::Map, kCameraFields, F::None, false, kCameraKeys},
    {"camera-zoom", G::Map, kCameraZoomFields, F::None, false, kCameraZoomKeys},
    {"screen-shake", G::Map, kScreenShakeFields, F::None, false, kScreenShakeKeys},
    {"rumble", G::Map, kRumbleFields, F::None, false, kRumbleKeys},
    {"parallax", G::Map, kParallaxFields, F::None, false, kParallaxKeys},
    {"time", G::Map, kTimeFields, F::None, false, kTimeKeys},
    {"light", G::Map, kLightFields, F::None, false, kLightKeys},
    {"screen-filter", G::Map, kScreenFilterFields, F::None, false, kScreenFilterKeys},
    {"shop", G::Screens, kShopFields, F::Shop, false, kShopKeys},
    {"open-menu", G::Screens, {}, F::None, false, kCmdOnly},
    {"menu-access", G::Screens, kAccessFields, F::None, false, kAccessKeys},
    {"save-menu", G::Screens, {}, F::None, false, kCmdOnly},
    {"save-access", G::Screens, kAccessFields, F::None, false, kAccessKeys},
    {"name-input", G::Screens, kNameInputFields, F::NameInput, false, kNameInputKeys},
    {"battle", G::Battle, kBattleFields, F::None, false, kBattleKeys},
    {"enemy-escape", G::Battle, kEscapeFields, F::None, false, kEscapeKeys},
    {"play-music", G::Audio, kMusicFields, F::None, false, kMusicKeys},
    {"play-sound", G::Audio, kSoundFields, F::None, false, kSoundKeys},
    {"play-ambience", G::Audio, kAmbienceFields, F::None, false, kAmbienceKeys},
    {"stop-ambience", G::Audio, kStopAmbienceFields, F::None, false, kStopAmbienceKeys},
    {"play-jingle", G::Audio, kJingleFields, F::None, false, kJingleKeys},
    {"fade-music", G::Audio, kFadeFields, F::None, false, kFadeKeys},
    {"save-music", G::Audio, {}, F::None, false, kCmdOnly},
    {"restore-music", G::Audio, kFadeFields, F::None, false, kFadeKeys},
    {"audio-effect", G::Audio, kAudioEffectFields, F::None, false, kAudioEffectKeys},
    {"stop-sounds", G::Audio, {}, F::None, false, kCmdOnly},
    {"plugin", G::Advanced, kPluginFields, F::None, false, kPluginKeys},
    {"script", G::Advanced, kScriptFields, F::None, false, kScriptKeys},
};

std::string term(const SummaryContext& context, std::string_view key) {
    return context.term ? context.term(key) : std::string(key);
}

std::string text(const SummaryContext& context, std::string_view value) {
    return context.text ? context.text(value) : std::string(value);
}

std::string format(const SummaryContext& context, std::string_view key, std::initializer_list<std::string> args) {
    const std::vector<std::string> list(args);
    return formatTerm(term(context, key), list);
}

// Первая строка текста; дальше — «…».
std::string firstLine(const std::string& value, std::size_t limit = 60) {
    std::string line = value.substr(0, value.find('\n'));
    bool cut = line.size() != value.size();
    if (line.size() > limit) {
        std::size_t end = limit;
        while (end > 0 && (static_cast<unsigned char>(line[end]) & 0xC0U) == 0x80U) {
            --end; // не резать символ UTF-8 пополам
        }
        line.resize(end);
        cut = true;
    }
    return cut ? line + "…" : line;
}

std::string signed_(const JsonDocument& command, int fallback = 0) {
    const std::string op = stringOr(command, "op", "+");
    return (op == "-" ? "−" : "+") + std::to_string(intOr(command, "amount", fallback));
}

std::string actorTarget(const JsonDocument& command, const SummaryContext& context) {
    const JsonDocument* actor = fieldOf(command, "actor");
    if (actor == nullptr || (actor->is_string() && actor->get<std::string>() == "party")) {
        return term(context, "value.party");
    }
    return recordLabel(K::Actor, actor->is_number_integer() ? actor->get<int>() : 0, context);
}

std::string battlerTarget(const JsonDocument& command, const SummaryContext& context) {
    if (const JsonDocument* enemy = fieldOf(command, "enemy")) {
        if (enemy->is_number_integer()) {
            return format(context, "value.enemyNumber", {std::to_string(enemy->get<int>() + 1)});
        }
        return term(context, "value.allEnemies");
    }
    return actorTarget(command, context);
}

std::string onOff(bool value, const SummaryContext& context) {
    return term(context, value ? "value.on" : "value.off");
}

std::string directionName(std::string_view direction, const SummaryContext& context) {
    return term(context, "value.direction." + std::string(direction));
}

// «60 кадров, ждать».
std::string framesWait(const JsonDocument& command, int fallback, const SummaryContext& context) {
    std::string result = format(context, "summary.frames", {std::to_string(intOr(command, "frames", fallback))});
    if (boolOr(command, "wait", false)) {
        result += ", " + term(context, "summary.wait");
    }
    return result;
}

std::string particleLabel(int id, const SummaryContext& context) {
    std::string label = "#" + std::to_string(id);
    if (context.game != nullptr) {
        if (const data::ParticleEffectDef* effect = context.game->database.particleEffect(id)) {
            label += " " + text(context, effect->name);
        }
    }
    return label;
}

std::string particleTargetLabel(const JsonDocument& command, const SummaryContext& context) {
    const JsonDocument* target = fieldOf(command, "target");
    if (target == nullptr || !target->is_string()) {
        return target != nullptr && target->is_number_integer()
                   ? format(context, "value.target.event", {std::to_string(target->get<int>())})
                   : term(context, "value.target.this");
    }
    const std::string name = target->get<std::string>();
    if (name == "cell") {
        return format(context, "value.target.cell",
                      {std::to_string(intOr(command, "x", 0)), std::to_string(intOr(command, "y", 0))});
    }
    return term(context, name == "player" ? "value.target.player" : "value.target.this");
}

std::string cameraTargetLabel(const JsonDocument& command, const SummaryContext& context) {
    const JsonDocument* target = fieldOf(command, "target");
    if (target != nullptr && target->is_number_integer()) {
        return format(context, "value.target.event", {std::to_string(target->get<int>())});
    }
    const std::string name = target != nullptr && target->is_string() ? target->get<std::string>() : "player";
    return term(context, name == "this"   ? "value.target.this"
                         : name == "stay" ? "value.target.stay"
                                          : "value.target.player");
}

double numberOr(const JsonDocument& object, std::string_view key, double fallback) {
    const JsonDocument* value = fieldOf(object, key);
    return value != nullptr && value->is_number() ? value->get<double>() : fallback;
}

// Дробное число без лишних нулей: 2, 0.5, 1.25.
std::string decimalText(double value) {
    std::array<char, 32> buffer{};
    (void)std::snprintf(buffer.data(), buffer.size(), "%.2f", value);
    std::string result = buffer.data();
    while (result.ends_with('0')) {
        result.pop_back();
    }
    if (result.ends_with('.')) {
        result.pop_back();
    }
    return result == "-0" ? "0" : result;
}

} // namespace

bool fieldVisible(const FieldDesc& field, const JsonDocument& command) {
    if (field.visibleWhen.empty()) {
        return true;
    }
    const std::size_t equals = field.visibleWhen.find('=');
    const std::string_view key = field.visibleWhen.substr(0, equals);
    const std::string_view values =
        equals == std::string_view::npos ? std::string_view() : field.visibleWhen.substr(equals + 1);
    // Значение поля-выбора — как его показывает форма: нет поля — первое значение выбора.
    std::string value = stringOr(command, key);
    if (value.empty()) {
        if (const CommandDesc* desc = findCommand(stringOr(command, "cmd"))) {
            for (const FieldDesc& other : desc->fields) {
                if (other.key == key && other.kind == FieldKind::Choice) {
                    const std::vector<std::string_view> choices = choiceValues(other);
                    value = choices.empty() ? std::string() : std::string(choices.front());
                }
            }
        }
    }
    std::size_t start = 0;
    while (start <= values.size()) {
        const std::size_t end = std::min(values.find('|', start), values.size());
        if (values.substr(start, end - start) == value) {
            return true;
        }
        start = end + 1;
    }
    return false;
}

std::span<const CommandDesc> commandTable() {
    return kTable;
}

const CommandDesc* findCommand(std::string_view id) {
    for (const CommandDesc& desc : kTable) {
        if (desc.id == id) {
            return &desc;
        }
    }
    return nullptr;
}

std::vector<std::string_view> choiceValues(const FieldDesc& field) {
    std::vector<std::string_view> values;
    std::string_view rest = field.values;
    while (!rest.empty()) {
        const std::size_t bar = rest.find('|');
        values.push_back(rest.substr(0, bar));
        rest = bar == std::string_view::npos ? std::string_view() : rest.substr(bar + 1);
    }
    return values;
}

std::vector<BranchDesc> commandBranches(const JsonDocument& command, bool& headerBranch) {
    headerBranch = false;
    const std::string id = stringOr(command, "cmd");
    std::vector<BranchDesc> branches;
    if (id == "if") {
        headerBranch = true;
        branches.push_back({"then", {}, true, {}});
        branches.push_back({"else", "branch.else", false, {}});
    } else if (id == "loop") {
        headerBranch = true;
        branches.push_back({"commands", {}, true, {}});
    } else if (id == "choice") {
        const JsonDocument* options = fieldOf(command, "options");
        const std::size_t count = options != nullptr && options->is_array() ? options->size() : 0;
        for (std::size_t i = 0; i < count; ++i) {
            const JsonDocument& option = (*options)[i];
            branches.push_back({"branches/" + std::to_string(i), "branch.choice", true,
                                option.is_string() ? option.get<std::string>() : std::string()});
        }
    } else if (id == "battle") {
        branches.push_back({"win", "branch.win", true, {}});
        const bool escape = boolOr(command, "canEscape", true) || fieldOf(command, "escape") != nullptr;
        const bool lose = boolOr(command, "canLose", false) || fieldOf(command, "lose") != nullptr;
        if (escape) {
            branches.push_back({"escape", "branch.escape", true, {}});
        }
        if (lose) {
            branches.push_back({"lose", "branch.lose", true, {}});
        }
    }
    return branches;
}

std::string_view blockEndTerm(std::string_view id) {
    if (id == "if") {
        return "end.if";
    }
    if (id == "choice") {
        return "end.choice";
    }
    if (id == "loop") {
        return "end.loop";
    }
    if (id == "battle") {
        return "end.battle";
    }
    return {};
}

const char* audioFolder(FieldKind kind) noexcept {
    switch (kind) {
    case K::Music:
        return "assets/audio/music";
    case K::Ambience:
        return "assets/audio/ambience";
    case K::Jingle:
        return "assets/audio/jingles";
    default:
        return "assets/audio/sounds";
    }
}

CommandDefaults commandDefaults(const gameplay::GameData& game, std::string map,
                                std::function<std::string(std::string_view)> term) {
    CommandDefaults defaults;
    defaults.map = std::move(map);
    const data::Database& db = game.database;
    if (!db.actors.empty()) {
        defaults.actor = db.actors.front().id;
    }
    if (!db.items.empty()) {
        defaults.item = db.items.front().id;
    }
    if (!db.troops.empty()) {
        defaults.troop = db.troops.front().id;
    }
    if (!db.states.empty()) {
        defaults.state = db.states.front().id;
    }
    if (!game.commonEvents.empty()) {
        defaults.commonEvent = game.commonEvents.begin()->first;
    }
    if (!db.system.audio.jingles.victory.empty()) {
        defaults.jingle = db.system.audio.jingles.victory;
    } else if (!db.system.audio.jingles.levelUp.empty()) {
        defaults.jingle = db.system.audio.jingles.levelUp;
    }
    if (!game.project.sounds.ok.empty()) {
        defaults.sound = game.project.sounds.ok;
    }
    if (!db.particles.empty()) {
        defaults.particleEffect = db.particles.front().id;
    }
    for (const data::ProjectPlugin& entry : game.project.plugins) {
        const data::PluginDef* plugin = entry.enabled ? game.plugin(entry.id) : nullptr;
        const auto filter = plugin == nullptr
                                ? std::vector<data::PluginShaderDef>::const_iterator{}
                                : std::find_if(plugin->shaders.begin(), plugin->shaders.end(), [](const auto& shader) {
                                      return shader.kind == data::PluginShaderKind::Filter;
                                  });
        if (plugin != nullptr && filter != plugin->shaders.end()) {
            defaults.filterShader = filter->id;
            break;
        }
    }
    defaults.term = std::move(term);
    return defaults;
}

namespace {

// Команда со всеми полями, и с теми, что видны только в другом режиме (FieldDesc::visibleWhen).
JsonDocument fullDefaultCommand(std::string_view id, const CommandDefaults& defaults) {
    const auto label = [&](std::string_view key) { return defaults.term ? defaults.term(key) : std::string(key); };
    JsonDocument c = JsonDocument::object();
    c["cmd"] = std::string(id);
    if (id == "text" || id == "comment") {
        c["text"] = "";
    } else if (id == "choice") {
        c["options"] = JsonDocument::array({label("default.yes"), label("default.no")});
        c["cancel"] = 1;
        c["branches"] = JsonDocument::array({JsonDocument::array(), JsonDocument::array()});
    } else if (id == "if") {
        c["cond"] = JsonDocument::object({{"switch", 1}});
        c["then"] = JsonDocument::array();
    } else if (id == "set-switch") {
        c["id"] = 1;
        c["value"] = true;
    } else if (id == "set-var") {
        c["id"] = 1;
        c["op"] = "=";
        c["value"] = 0;
    } else if (id == "self-switch") {
        c["id"] = "A";
        c["value"] = true;
    } else if (id == "wait") {
        c["frames"] = 30;
    } else if (id == "transfer") {
        c["map"] = defaults.map;
        c["x"] = 0;
        c["y"] = 0;
        c["transition"] = "fade";
    } else if (id == "move-route") {
        c["target"] = "player";
        c["route"] = JsonDocument::array({JsonDocument::object({{"move", "down"}})});
        c["wait"] = true;
    } else if (id == "call-common") {
        c["id"] = defaults.commonEvent;
    } else if (id == "loop") {
        // Пустой цикл движок не принимает (он никогда бы не закончился).
        c["commands"] = JsonDocument::array({JsonDocument::object({{"cmd", "break"}})});
    } else if (id == "play-music") {
        c["file"] = "";
        c["volume"] = 100;
        c["fade"] = 60;
    } else if (id == "play-sound") {
        c["file"] = defaults.sound;
        c["volume"] = 100;
        c["pitch"] = 100;
    } else if (id == "play-ambience") {
        c["track"] = 1;
        c["file"] = "";
        c["volume"] = 100;
        c["fade"] = 60;
    } else if (id == "stop-ambience") {
        c["track"] = 0;
        c["fade"] = 60;
    } else if (id == "play-jingle") {
        c["file"] = defaults.jingle;
        c["volume"] = 100;
        c["wait"] = false;
    } else if (id == "fade-music") {
        c["fade"] = 60;
    } else if (id == "restore-music") {
        c["fade"] = 30;
    } else if (id == "audio-effect") {
        c["bus"] = "all";
        c["preset"] = "cave";
        c["share"] = 100;
        c["frames"] = 60;
        c["wait"] = false;
    } else if (id == "plugin") {
        c["id"] = "plugin.command";
        c["args"] = JsonDocument::object();
    } else if (id == "script") {
        c["code"] = "// JavaScript: rccfrg.state…";
    } else if (id == "change-gold") {
        c["op"] = "+";
        c["amount"] = 10;
    } else if (id == "change-items") {
        c["item"] = defaults.item;
        c["op"] = "+";
        c["amount"] = 1;
    } else if (id == "change-party") {
        c["actor"] = defaults.actor;
        c["op"] = "add";
        c["initialize"] = false;
    } else if (id == "change-exp") {
        c["actor"] = "party";
        c["op"] = "+";
        c["amount"] = 10;
    } else if (id == "change-level") {
        c["actor"] = "party";
        c["op"] = "+";
        c["amount"] = 1;
    } else if (id == "recover-all") {
        c["actor"] = "party";
    } else if (id == "shop") {
        c["goods"] = JsonDocument::array({JsonDocument::object({{"item", defaults.item}})});
    } else if (id == "name-input") {
        c["actor"] = defaults.actor;
        c["maxLength"] = data::kDefaultNameLength;
        c["purchaseOnly"] = false;
    } else if (id == "menu-access" || id == "save-access") {
        c["enabled"] = false;
    } else if (id == "battle") {
        c["troop"] = defaults.troop;
        c["canEscape"] = true;
        c["canLose"] = false;
    } else if (id == "change-hp") {
        c["actor"] = "party";
        c["op"] = "+";
        c["amount"] = 10;
        c["canKnockOut"] = false;
    } else if (id == "change-state") {
        c["actor"] = "party";
        c["op"] = "add";
        c["state"] = defaults.state;
    } else if (id == "enemy-escape") {
        c["enemy"] = "all";
    } else if (id == "screen-tone") {
        // Вечер: теплее и темнее.
        c["red"] = 30;
        c["green"] = -10;
        c["blue"] = -60;
        c["gray"] = 0;
        c["frames"] = 60;
        c["wait"] = false;
    } else if (id == "screen-flash") {
        c["color"] = "#ffffff";
        c["strength"] = 170;
        c["frames"] = 30;
        c["wait"] = false;
    } else if (id == "screen-effect") {
        c["effect"] = "blur";
        c["strength"] = 4;
        c["frames"] = 60;
        c["wait"] = false;
    } else if (id == "particles") {
        c["effect"] = defaults.particleEffect;
        c["target"] = "this";
        c["mode"] = "once";
    } else if (id == "weather") {
        c["kind"] = "rain";
        c["power"] = data::kDefaultWeatherPower;
        c["frames"] = 120;
        c["wait"] = false;
    } else if (id == "scroll-map") {
        c["mode"] = "by";
        c["direction"] = "right";
        c["distance"] = 5;
        c["speed"] = 4;
        c["wait"] = true;
    } else if (id == "camera") {
        c["target"] = "this";
    } else if (id == "camera-zoom") {
        c["zoom"] = 2.0;
        c["frames"] = 60;
        c["wait"] = false;
    } else if (id == "screen-shake") {
        c["power"] = 5;
        c["speed"] = 5;
        c["frames"] = 60;
        c["wait"] = false;
    } else if (id == "rumble") {
        c["power"] = 60;
        c["frames"] = 20;
    } else if (id == "time") {
        c["mode"] = "set";
        c["hour"] = 7;
        c["minute"] = 0;
        c["speed"] = 100; // только в режиме "speed": появляется в форме с этим значением
    } else if (id == "light") {
        const data::LightSource light;
        c["target"] = "player";
        c["mode"] = "on";
        c["radius"] = light.radius;
        c["color"] = light.color;
        c["intensity"] = light.intensity;
        c["flicker"] = light.flicker;
        c["offsetX"] = light.offsetX;
        c["offsetY"] = light.offsetY;
    } else if (id == "parallax") {
        c["layer"] = 1;
        c["image"] = "";
        c["scrollX"] = 0.5;
        c["scrollY"] = 0.5;
    } else if (id == "screen-filter") {
        c["shader"] = defaults.filterShader;
        c["mode"] = "on";
        c["frames"] = 30;
        c["wait"] = false;
    }
    return c;
}

} // namespace

JsonDocument defaultCommand(std::string_view id, const CommandDefaults& defaults) {
    JsonDocument command = fullDefaultCommand(id, defaults);
    if (const CommandDesc* desc = findCommand(id)) {
        for (const FieldDesc& field : desc->fields) {
            if (!fieldVisible(field, command)) {
                command.erase(std::string(field.key));
            }
        }
    }
    return command;
}

JsonDocument defaultField(std::string_view id, std::string_view key) {
    const JsonDocument command = fullDefaultCommand(id, CommandDefaults{});
    const JsonDocument* value = fieldOf(command, key);
    return value != nullptr ? *value : JsonDocument();
}

std::string effectPresetName(const data::EffectPresetDef& preset,
                             const std::function<std::string(std::string_view)>& term) {
    if (!preset.name.empty()) {
        return preset.name;
    }
    if (data::defaultEffectPreset(preset.id) != nullptr && term) {
        const std::string key = "fxPreset." + preset.id;
        if (std::string name = term(key); name != key) {
            return name;
        }
    }
    return preset.id;
}

std::string formatTerm(std::string_view pattern, std::span<const std::string> args) {
    std::string result;
    for (std::size_t i = 0; i < pattern.size(); ++i) {
        if (pattern[i] == '{' && i + 2 < pattern.size() && pattern[i + 2] == '}' && pattern[i + 1] >= '0' &&
            pattern[i + 1] <= '9') {
            const auto index = static_cast<std::size_t>(pattern[i + 1] - '0');
            if (index < args.size()) {
                result += args[index];
            }
            i += 2;
            continue;
        }
        result += pattern[i];
    }
    return result;
}

std::string switchLabel(const JsonDocument& id, const SummaryContext& context) {
    if (id.is_string()) {
        std::string name = id.get<std::string>();
        if (context.game != nullptr) {
            if (const std::optional<int> number = context.game->database.names.switchId(name)) {
                return "#" + std::to_string(*number) + " " + name;
            }
        }
        return name;
    }
    const int number = id.is_number_integer() ? id.get<int>() : 0;
    std::string label = "#" + std::to_string(number);
    if (context.game != nullptr) {
        const auto& names = context.game->database.names.switches;
        if (const auto it = names.find(number); it != names.end()) {
            label += " " + it->second;
        }
    }
    return label;
}

std::string variableLabel(const JsonDocument& id, const SummaryContext& context) {
    if (id.is_string()) {
        std::string name = id.get<std::string>();
        if (context.game != nullptr) {
            if (const std::optional<int> number = context.game->database.names.variableId(name)) {
                return "#" + std::to_string(*number) + " " + name;
            }
        }
        return name;
    }
    const int number = id.is_number_integer() ? id.get<int>() : 0;
    std::string label = "#" + std::to_string(number);
    if (context.game != nullptr) {
        const auto& names = context.game->database.names.variables;
        if (const auto it = names.find(number); it != names.end()) {
            label += " " + it->second;
        }
    }
    return label;
}

std::string recordLabel(FieldKind kind, int id, const SummaryContext& context) {
    std::string label = "#" + std::to_string(id);
    if (context.game == nullptr) {
        return label;
    }
    const data::Database& db = context.game->database;
    std::string name;
    switch (kind) {
    case K::Actor:
    case K::ActorOrParty:
        if (const data::ActorDef* actor = db.actor(id)) {
            name = actor->name;
        }
        break;
    case K::ItemOrEquipment:
        if (const data::ItemDef* item = db.item(id)) {
            name = item->name;
        }
        break;
    case K::Troop:
        if (const data::TroopDef* troop = db.troop(id)) {
            name = troop->name;
        }
        break;
    case K::State:
        if (const data::StateDef* state = db.state(id)) {
            name = state->name;
        }
        break;
    case K::CommonEvent:
        if (const auto it = context.game->commonEvents.find(id); it != context.game->commonEvents.end()) {
            name = it->second.name;
        }
        break;
    default:
        break;
    }
    return name.empty() ? label : label + " " + text(context, name);
}

namespace {

// "item": 3 | { "id": 3, "count": 2 } в условии (так же "weapon", "armor", "accessory").
std::string itemConditionPart(const JsonDocument& value, data::ItemKind kind, const SummaryContext& context) {
    const int id = value.is_object() ? intOr(value, "id", 0) : (value.is_number_integer() ? value.get<int>() : 0);
    const int count = value.is_object() ? intOr(value, "count", 1) : 1;
    return format(context, "cond." + std::string(data::itemKindKey(kind)),
                  {itemLabel(kind, id, context), std::to_string(count)});
}

} // namespace

std::string transitionOf(const JsonDocument& command) {
    if (const JsonDocument* transition = fieldOf(command, "transition");
        transition != nullptr && transition->is_string()) {
        return transition->get<std::string>();
    }
    return boolOr(command, "fade", true) ? "fade" : "none";
}

bool skippedInBattle(std::string_view id) noexcept {
    // BattleManager::EventHostImpl: переноса, маршрутов, экранов, эффектов карты и плагинов в бою нет.
    constexpr std::string_view kSkipped[] = {
        "transfer",   "move-route", "shop",        "open-menu",    "save-menu",     "name-input", "battle",
        "plugin",     "script",     "screen-tone", "screen-flash", "screen-effect", "particles",  "weather",
        "scroll-map", "camera",     "camera-zoom", "screen-shake", "parallax",      "light",      "screen-filter"};
    return std::find(std::begin(kSkipped), std::end(kSkipped), id) != std::end(kSkipped);
}

data::ItemKind itemKindOf(const JsonDocument& object) {
    for (std::size_t k = 0; k < data::kItemKindCount; ++k) {
        const auto kind = static_cast<data::ItemKind>(k);
        if (fieldOf(object, data::itemKindKey(kind)) != nullptr) {
            return kind;
        }
    }
    return data::ItemKind::Item;
}

std::string itemLabel(data::ItemKind kind, int id, const SummaryContext& context) {
    std::string label = "#" + std::to_string(id);
    if (context.game != nullptr) {
        const data::Database& db = context.game->database;
        const std::string* name = nullptr;
        if (kind == data::ItemKind::Item) {
            if (const data::ItemDef* item = db.item(id)) {
                name = &item->name;
            }
        } else if (const data::EquipmentDef* equipment = db.equipmentDef(kind, id)) {
            name = &equipment->name;
        }
        if (name != nullptr) {
            label += " " + text(context, *name);
        }
    }
    return label;
}

std::string conditionSummary(const JsonDocument& condition, const SummaryContext& context) {
    std::vector<std::string> parts;
    if (const JsonDocument* value = fieldOf(condition, "switch")) {
        const JsonDocument id = value->is_object() ? value->value("id", JsonDocument(0)) : *value;
        const bool on = value->is_object() ? boolOr(*value, "value", true) : true;
        parts.push_back(format(context, "cond.switch", {switchLabel(id, context), onOff(on, context)}));
    }
    if (const JsonDocument* value = fieldOf(condition, "variable")) {
        const JsonDocument id = value->is_object() ? value->value("id", JsonDocument(0)) : JsonDocument(0);
        parts.push_back(format(
            context, "cond.variable",
            {variableLabel(id, context), stringOr(*value, "op", ">="), std::to_string(intOr(*value, "value", 0))}));
    }
    if (const JsonDocument* value = fieldOf(condition, "selfSwitch")) {
        const std::string letter =
            value->is_object() ? stringOr(*value, "id", "A") : (value->is_string() ? value->get<std::string>() : "A");
        const bool on = value->is_object() ? boolOr(*value, "value", true) : true;
        parts.push_back(format(context, "cond.selfSwitch", {letter, onOff(on, context)}));
    }
    for (std::size_t k = 0; k < data::kItemKindCount; ++k) {
        const auto kind = static_cast<data::ItemKind>(k);
        if (const JsonDocument* value = fieldOf(condition, data::itemKindKey(kind))) {
            parts.push_back(itemConditionPart(*value, kind, context));
        }
    }
    if (const JsonDocument* value = fieldOf(condition, "gold")) {
        const std::string op = value->is_object() ? stringOr(*value, "op", ">=") : ">=";
        const int amount =
            value->is_object() ? intOr(*value, "value", 0) : (value->is_number_integer() ? value->get<int>() : 0);
        parts.push_back(format(context, "cond.gold", {op, std::to_string(amount)}));
    }
    if (const JsonDocument* value = fieldOf(condition, "actor")) {
        const int id =
            value->is_object() ? intOr(*value, "id", 0) : (value->is_number_integer() ? value->get<int>() : 0);
        const bool inParty = value->is_object() ? boolOr(*value, "inParty", true) : true;
        parts.push_back(
            format(context, inParty ? "cond.actorIn" : "cond.actorOut", {recordLabel(K::Actor, id, context)}));
    }
    if (parts.empty()) {
        return term(context, "cond.none");
    }
    std::string result;
    for (const std::string& part : parts) {
        result += (result.empty() ? "" : term(context, "cond.and")) + part;
    }
    return result;
}

std::string routeStepSummary(const JsonDocument& step, const SummaryContext& context) {
    if (const JsonDocument* move = fieldOf(step, "move"); move != nullptr && move->is_string()) {
        return format(context, "route.step.move", {term(context, "value.route." + move->get<std::string>())});
    }
    if (const JsonDocument* turn = fieldOf(step, "turn"); turn != nullptr && turn->is_string()) {
        return format(context, "route.step.turn", {term(context, "value.route." + turn->get<std::string>())});
    }
    if (const JsonDocument* wait = fieldOf(step, "wait"); wait != nullptr && wait->is_number_integer()) {
        return format(context, "route.step.wait", {std::to_string(wait->get<int>())});
    }
    if (const JsonDocument* speed = fieldOf(step, "speed"); speed != nullptr && speed->is_number_integer()) {
        return format(context, "route.step.speed", {std::to_string(speed->get<int>())});
    }
    if (const JsonDocument* through = fieldOf(step, "through"); through != nullptr && through->is_boolean()) {
        return format(context, "route.step.through", {onOff(through->get<bool>(), context)});
    }
    return data::writeJsonLine(step);
}

std::string commandSummary(const JsonDocument& command, const SummaryContext& context) {
    if (!command.is_object()) {
        return data::writeJsonLine(command);
    }
    const std::string id = stringOr(command, "cmd");
    const CommandDesc* desc = findCommand(id);
    const std::string name = desc != nullptr ? term(context, "cmd." + id) : id;
    // Команда плагина, описанная в манифесте (M6c): «Болтовня: Фраза · Тема: пруд».
    if (id == "plugin" && context.game != nullptr) {
        const std::string commandId = stringOr(command, "id");
        const data::PluginDef* plugin = context.game->plugin(data::pluginOfCommand(commandId));
        if (const data::PluginCommandDef* def = plugin != nullptr ? plugin->command(commandId) : nullptr) {
            const PluginValueName names = [&context](const data::PluginField& field, const JsonDocument& value) {
                const int number = value.is_number_integer() ? value.get<int>() : 0;
                const data::Database& db = context.game->database;
                switch (field.type) {
                case data::PluginValueType::Switch:
                    return switchLabel(value, context);
                case data::PluginValueType::Variable:
                    return variableLabel(value, context);
                case data::PluginValueType::Text:
                case data::PluginValueType::StringKey:
                    return value.is_string() ? firstLine(text(context, value.get<std::string>())) : std::string();
                case data::PluginValueType::Record:
                    switch (field.record) {
                    case data::PluginRecord::Actor:
                        return recordLabel(K::Actor, number, context);
                    case data::PluginRecord::Troop:
                        return recordLabel(K::Troop, number, context);
                    case data::PluginRecord::State:
                        return recordLabel(K::State, number, context);
                    case data::PluginRecord::CommonEvent:
                        return recordLabel(K::CommonEvent, number, context);
                    case data::PluginRecord::Item:
                        return itemLabel(data::ItemKind::Item, number, context);
                    case data::PluginRecord::Weapon:
                        return itemLabel(data::ItemKind::Weapon, number, context);
                    case data::PluginRecord::Armor:
                        return itemLabel(data::ItemKind::Armor, number, context);
                    case data::PluginRecord::Accessory:
                        return itemLabel(data::ItemKind::Accessory, number, context);
                    case data::PluginRecord::Skill: {
                        const data::SkillDef* skill = db.skill(number);
                        return "#" + std::to_string(number) +
                               (skill != nullptr ? " " + text(context, skill->name) : "");
                    }
                    case data::PluginRecord::Enemy: {
                        const data::EnemyDef* enemy = db.enemy(number);
                        return "#" + std::to_string(number) +
                               (enemy != nullptr ? " " + text(context, enemy->name) : "");
                    }
                    }
                    break;
                default:
                    break;
                }
                return "#" + std::to_string(number);
            };
            return pluginCommandSummary(*plugin, *def, valueOr(command, "args", JsonDocument()), names);
        }
    }
    std::string details;
    if (id == "text") {
        const std::string speaker = stringOr(command, "speaker");
        details = firstLine(text(context, stringOr(command, "text")));
        if (!speaker.empty()) {
            details = text(context, speaker) + ": " + details;
        }
    } else if (id == "choice") {
        if (const JsonDocument* options = fieldOf(command, "options"); options != nullptr && options->is_array()) {
            for (const JsonDocument& option : *options) {
                details += (details.empty() ? "" : " / ") +
                           (option.is_string() ? text(context, option.get<std::string>()) : "?");
            }
        }
    } else if (id == "if") {
        details = conditionSummary(valueOr(command, "cond", JsonDocument::object()), context);
    } else if (id == "set-switch") {
        details = switchLabel(valueOr(command, "id", JsonDocument(0)), context) + " = " +
                  onOff(boolOr(command, "value", true), context);
    } else if (id == "set-var") {
        details = variableLabel(valueOr(command, "id", JsonDocument(0)), context) + " " + stringOr(command, "op", "=") +
                  " " + std::to_string(intOr(command, "value", 0));
    } else if (id == "self-switch") {
        details = stringOr(command, "id", "A") + " = " + onOff(boolOr(command, "value", true), context);
    } else if (id == "wait") {
        details = format(context, "summary.frames", {std::to_string(intOr(command, "frames", 0))});
    } else if (id == "comment") {
        details = firstLine(stringOr(command, "text"));
    } else if (id == "transfer") {
        const std::string map = stringOr(command, "map");
        details = (context.mapName ? context.mapName(map) : map) + " (" + std::to_string(intOr(command, "x", 0)) +
                  ", " + std::to_string(intOr(command, "y", 0)) + ")";
        if (const std::string direction = stringOr(command, "direction"); !direction.empty()) {
            details += ", " + directionName(direction, context);
        }
        if (const std::string transition = transitionOf(command); transition != "fade") {
            details += ", " + term(context, "value.transition." + transition);
        }
    } else if (id == "move-route") {
        const JsonDocument* target = fieldOf(command, "target");
        if (target == nullptr || (target->is_string() && target->get<std::string>() == "this")) {
            details = term(context, "value.target.this");
        } else if (target->is_string()) {
            details = term(context, "value.target.player");
        } else {
            details = format(context, "value.target.event",
                             {std::to_string(target->is_number_integer() ? target->get<int>() : 0)});
        }
        const JsonDocument* route = fieldOf(command, "route");
        details += ": " + format(context, "summary.steps",
                                 {std::to_string(route != nullptr && route->is_array() ? route->size() : 0)});
        if (boolOr(command, "repeat", false)) {
            details += ", " + term(context, "summary.repeat");
        }
        if (boolOr(command, "wait", true)) {
            details += ", " + term(context, "summary.wait");
        }
    } else if (id == "call-common") {
        details = recordLabel(K::CommonEvent, intOr(command, "id", 0), context);
    } else if (id == "play-music") {
        const std::string file = stringOr(command, "file");
        details = file.empty() ? term(context, "summary.silence") : file;
    } else if (id == "play-sound") {
        details = stringOr(command, "file");
        if (fieldOf(command, "target") != nullptr) {
            // С позицией (M15b): где и радиус.
            details += " — " + format(context, "summary.soundAt",
                                      {particleTargetLabel(command, context),
                                       std::to_string(intOr(command, "radius", data::kDefaultSoundRadius))});
        }
    } else if (id == "play-ambience") {
        const std::string file = stringOr(command, "file");
        details = format(context, "summary.ambienceTrack", {std::to_string(intOr(command, "track", 1))}) + ": " +
                  (file.empty() ? term(context, "summary.silence") : file);
    } else if (id == "stop-ambience") {
        const int track = intOr(command, "track", 0);
        details = track == 0 ? term(context, "summary.ambienceAll")
                             : format(context, "summary.ambienceTrack", {std::to_string(track)});
        details += ", " + format(context, "summary.frames", {std::to_string(intOr(command, "fade", 60))});
    } else if (id == "play-jingle") {
        details = stringOr(command, "file");
        if (boolOr(command, "duck", false)) {
            details += ", " + term(context, "summary.jingleDuck");
        }
        if (boolOr(command, "wait", false)) {
            details += ", " + term(context, "summary.wait");
        }
    } else if (id == "fade-music" || id == "restore-music") {
        details =
            format(context, "summary.frames", {std::to_string(intOr(command, "fade", id == "fade-music" ? 60 : 30))});
    } else if (id == "audio-effect") {
        // «Пещера 100 % — все шины мира, 60 шагов» или «Снять — музыка».
        const std::string preset = stringOr(command, "preset");
        const std::string bus = stringOr(command, "bus", "all");
        if (preset.empty()) {
            details = term(context, "summary.audioEffectOff");
        } else {
            const data::EffectPresetDef* def =
                context.game != nullptr ? context.game->database.system.audio.effectPreset(preset) : nullptr;
            details = (def != nullptr ? effectPresetName(*def, context.term) : preset) + " " +
                      std::to_string(intOr(command, "share", 100)) + " %";
        }
        details += " — " + term(context, "value.effectBus." + bus) + ", " +
                   format(context, "summary.frames", {std::to_string(intOr(command, "frames", 60))});
        if (boolOr(command, "wait", false)) {
            details += ", " + term(context, "summary.wait");
        }
    } else if (id == "plugin") {
        details = stringOr(command, "id");
    } else if (id == "script") {
        details = firstLine(stringOr(command, "code"));
    } else if (id == "change-gold") {
        details = signed_(command);
    } else if (id == "change-items") {
        const data::ItemKind kind = itemKindOf(command);
        details = itemLabel(kind, intOr(command, data::itemKindKey(kind), 0), context);
        details += " " + signed_(command, 1);
    } else if (id == "change-party") {
        details = recordLabel(K::Actor, intOr(command, "actor", 0), context) + " — " +
                  term(context, "value.partyOp." + stringOr(command, "op", "add"));
    } else if (id == "change-exp" || id == "change-level") {
        details = actorTarget(command, context) + " " + signed_(command, id == "change-level" ? 1 : 0);
    } else if (id == "name-input") {
        details = recordLabel(K::Actor, intOr(command, "actor", 0), context) + ", " +
                  format(context, "summary.nameLength",
                         {std::to_string(intOr(command, "maxLength", data::kDefaultNameLength))});
    } else if (id == "recover-all") {
        details = actorTarget(command, context);
    } else if (id == "shop") {
        if (const JsonDocument* goods = fieldOf(command, "goods"); goods != nullptr && goods->is_array()) {
            for (const JsonDocument& good : *goods) {
                const data::ItemKind kind = itemKindOf(good);
                std::string label = itemLabel(kind, intOr(good, data::itemKindKey(kind), 0), context);
                details += (details.empty() ? "" : ", ") + label;
            }
        }
    } else if (id == "menu-access" || id == "save-access") {
        details = term(context, boolOr(command, "enabled", true) ? "summary.allow" : "summary.forbid");
    } else if (id == "battle") {
        details = recordLabel(K::Troop, intOr(command, "troop", 0), context);
        if (!boolOr(command, "canEscape", true)) {
            details += ", " + term(context, "summary.noEscape");
        }
        if (boolOr(command, "canLose", false)) {
            details += ", " + term(context, "summary.canLose");
        }
    } else if (id == "change-hp") {
        details = battlerTarget(command, context) + " " + signed_(command);
    } else if (id == "change-state") {
        details = battlerTarget(command, context) + " " + (stringOr(command, "op", "add") == "remove" ? "−" : "+") +
                  " " + recordLabel(K::State, intOr(command, "state", 0), context);
    } else if (id == "enemy-escape") {
        details =
            battlerTarget(JsonDocument::object({{"enemy", valueOr(command, "enemy", JsonDocument("all"))}}), context);
    } else if (id == "screen-tone") {
        details = format(context, "summary.tone",
                         {std::to_string(intOr(command, "red", 0)), std::to_string(intOr(command, "green", 0)),
                          std::to_string(intOr(command, "blue", 0)), std::to_string(intOr(command, "gray", 0))}) +
                  ", " + framesWait(command, 60, context);
    } else if (id == "screen-flash") {
        details = stringOr(command, "color", "#ffffff") + " · " + std::to_string(intOr(command, "strength", 170)) +
                  ", " + framesWait(command, 30, context);
    } else if (id == "screen-effect") {
        const int strength = intOr(command, "strength", 4);
        details = term(context, "value.screenEffect." + stringOr(command, "effect", "blur")) + " " +
                  (strength == 0 ? term(context, "summary.effectOff") : std::to_string(strength)) + ", " +
                  framesWait(command, 60, context);
    } else if (id == "particles") {
        const std::string mode = stringOr(command, "mode", "once");
        const int effect = intOr(command, "effect", 0);
        details = term(context, "value.particlesMode." + mode);
        if (mode != "stop" || effect != 0) {
            details += " " + particleLabel(effect, context);
        }
        details += " — " + particleTargetLabel(command, context);
    } else if (id == "weather") {
        const std::string kind = stringOr(command, "kind", "none");
        details = term(context, "value.weatherKind." + kind);
        if (kind == "effect") {
            details += " " + particleLabel(intOr(command, "effect", 0), context);
        }
        if (kind != "none") {
            details += " · " + std::to_string(intOr(command, "power", data::kDefaultWeatherPower));
        }
        details += ", " + framesWait(command, 60, context);
    } else if (id == "scroll-map") {
        const std::string mode = stringOr(command, "mode", "by");
        if (mode == "by") {
            details = format(context, "summary.scrollBy",
                             {term(context, "value.direction." + stringOr(command, "direction", "right")),
                              std::to_string(intOr(command, "distance", 5))});
        } else if (mode == "to") {
            details = format(context, "value.target.cell",
                             {std::to_string(intOr(command, "x", 0)), std::to_string(intOr(command, "y", 0))});
        } else {
            details = term(context, "summary.scrollBack");
        }
        details += " · " + format(context, "summary.speed", {std::to_string(intOr(command, "speed", 4))});
        if (boolOr(command, "wait", true)) {
            details += ", " + term(context, "summary.wait");
        }
    } else if (id == "camera") {
        details = cameraTargetLabel(command, context);
    } else if (id == "camera-zoom") {
        details = "×" + decimalText(numberOr(command, "zoom", 1.0)) + ", " + framesWait(command, 60, context);
    } else if (id == "screen-shake") {
        details = format(context, "summary.shake",
                         {std::to_string(intOr(command, "power", 5)), std::to_string(intOr(command, "speed", 5))}) +
                  ", " + framesWait(command, 60, context);
    } else if (id == "rumble") {
        details = format(context, "summary.rumble", {std::to_string(intOr(command, "power", 60))}) + ", " +
                  format(context, "summary.frames", {std::to_string(intOr(command, "frames", 20))});
    } else if (id == "parallax") {
        const std::string image = stringOr(command, "image");
        details = format(context, "summary.parallaxLayer", {std::to_string(intOr(command, "layer", 1))}) + " ";
        if (image.empty()) {
            details += term(context, "summary.parallaxHidden");
        } else {
            details += image.substr(image.find_last_of('/') + 1) + " · " +
                       decimalText(numberOr(command, "scrollX", 0.5)) + " × " +
                       decimalText(numberOr(command, "scrollY", 0.5));
        }
    } else if (id == "time") {
        const std::string mode = stringOr(command, "mode", "set");
        if (mode == "set") {
            std::array<char, 16> clock{};
            (void)std::snprintf(clock.data(), clock.size(), "%d:%02d", intOr(command, "hour", 7),
                                intOr(command, "minute", 0));
            details = format(context, "summary.timeSet", {clock.data()});
        } else if (mode == "speed") {
            details = format(context, "summary.clockSpeed", {std::to_string(intOr(command, "speed", 100))});
        } else {
            details = term(context, "value.timeMode." + mode);
        }
    } else if (id == "light") {
        const JsonDocument* target = fieldOf(command, "target");
        if (target != nullptr && target->is_number_integer()) {
            details = format(context, "value.target.event", {std::to_string(target->get<int>())});
        } else {
            const std::string who = target != nullptr && target->is_string() ? target->get<std::string>() : "player";
            details = term(context, who == "this" ? "value.target.this" : "value.target.player");
        }
        if (stringOr(command, "mode", "on") == "off") {
            details += ", " + term(context, "value.lightMode.off");
        } else {
            details += ", " + format(context, "summary.lightRadius", {std::to_string(intOr(command, "radius", 144))}) +
                       " " + stringOr(command, "color", "#ffd890");
            if (const double flicker = numberOr(command, "flicker", 0.0); flicker > 0.0) {
                details += ", " + format(context, "summary.lightFlicker", {decimalText(flicker)});
            }
        }
    } else if (id == "screen-filter") {
        // «Фильтр экрана: Краски суток, включить, 30 шагов» — название шейдера из манифеста, иначе ID.
        const std::string shader = stringOr(command, "shader");
        details = shader;
        if (context.game != nullptr) {
            if (const data::PluginDef* plugin = context.game->plugin(data::pluginOfShader(shader))) {
                if (const data::PluginShaderDef* def = plugin->shader(shader); def != nullptr && !def->label.empty()) {
                    details = text(context, def->label);
                }
            }
        }
        details += ", " + term(context, "value.filterMode." + stringOr(command, "mode", "on")) + ", " +
                   framesWait(command, 30, context);
    } else if (desc == nullptr) {
        return data::writeJsonLine(command);
    }
    return details.empty() ? name : name + ": " + details;
}

} // namespace rccfrg::editor
