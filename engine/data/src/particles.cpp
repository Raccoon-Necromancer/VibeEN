#include <rccfrg/data/particles.hpp>

#include <rccfrg/core/message.hpp>
#include <rccfrg/data/json_writer.hpp>
#include <rccfrg/data/reflect_json.hpp>
#include <rccfrg/data/window_skin.hpp>

#include "json_reader.hpp"

#include <algorithm>

namespace rccfrg::data {

namespace {

std::string colorError(const std::string& color) {
    return parseHexColor(color)
               ? std::string()
               : core::msg("particles.badColor", "цвет «{0}» — не \"#rrggbb\" и не \"#rrggbbaa\"", color);
}

} // namespace

std::string rccfrgValidate(const ParticleRange& range) {
    if (range.min > range.max) {
        return core::msg("particles.badRange", "наименьшее значение («min») больше наибольшего («max»)");
    }
    return {};
}

std::string rccfrgValidate(const ParticleLook& look) {
    return colorError(look.color);
}

std::string rccfrgValidate(const ParticleKey& key) {
    return colorError(key.color);
}

std::string rccfrgValidate(const ParticleEmitter& emitter) {
    if (emitter.life.min <= 0.0) {
        return core::msg("particles.badLife", "время жизни частицы должно быть больше нуля");
    }
    if (emitter.texture == ParticleTexture::Image && emitter.image.empty()) {
        return core::msg("particles.noImage", "у текстуры «image» не выбрана картинка (поле «image»)");
    }
    if (emitter.key1.enabled && emitter.key2.enabled && emitter.key2.at < emitter.key1.at) {
        return core::msg("particles.keyOrder", "второй ключ («key2.at») раньше первого («key1.at»)");
    }
    return {};
}

LoadResult<std::vector<ParticleEffectDef>> parseParticles(std::span<const std::uint8_t> bytes,
                                                          std::string_view sourceName) {
    using namespace detail;
    return guard<std::vector<ParticleEffectDef>>(sourceName, [&] {
        const Json document = parseDocument(bytes, "rccfrg.particles");
        const Json& list = requireArray(field(document, "particles", {}), "particles");
        std::vector<ParticleEffectDef> effects;
        effects.reserve(list.size());
        for (std::size_t i = 0; i < list.size(); ++i) {
            const std::string path = element("particles", i);
            const Json& object = requireObject(list[i], path);
            ParticleEffectDef def;
            def.id = asIntInRange(field(object, "id", path), child(path, "id"), 1, 999999);
            def.name = stringField(object, "name", path, "");
            if (const Json* emitter = optionalField(object, "emitter")) {
                readJson(*emitter, def.emitter, child(path, "emitter"));
            }
            const bool duplicate = std::any_of(effects.begin(), effects.end(),
                                               [&](const ParticleEffectDef& other) { return other.id == def.id; });
            if (duplicate) {
                fail(child(path, "id"), core::msg("db.duplicateId", "запись с ID {0} уже есть", def.id));
            }
            effects.push_back(std::move(def));
        }
        return effects;
    });
}

std::string serializeParticles(std::span<const ParticleEffectDef> effects) {
    JsonDocument document = JsonDocument::object();
    document["format"] = "rccfrg.particles";
    document["version"] = 1;
    JsonDocument list = JsonDocument::array();
    for (const ParticleEffectDef& effect : effects) {
        JsonDocument entry = JsonDocument::object();
        entry["id"] = effect.id;
        entry["name"] = effect.name;
        entry["emitter"] = JsonDocument::parse(toJson(effect.emitter).dump());
        list.push_back(std::move(entry));
    }
    document["particles"] = std::move(list);
    return writeJson(document, JsonStyle::Expanded);
}

void registerParticleTypes() {
    core::types().add<ParticleEmitter>();
    core::types().add<ParticleRange>();
    core::types().add<ParticleLook>();
    core::types().add<ParticleKey>();
}

} // namespace rccfrg::data
