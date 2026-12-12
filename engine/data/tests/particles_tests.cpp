#include <rccfrg/data/particles.hpp>
#include <rccfrg/data/reflect_json.hpp>

#include <doctest/doctest.h>

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

using namespace rccfrg::data;

namespace {

std::span<const std::uint8_t> bytes(std::string_view text) {
    return {reinterpret_cast<const std::uint8_t*>(text.data()), text.size()};
}

} // namespace

TEST_CASE("particles.json: чтение, значения по умолчанию и запись") {
    const std::string text = R"({ "format": "rccfrg.particles", "version": 1, "particles": [
        { "id": 3, "name": "Искры", "emitter": { "rate": 18, "life": { "min": 0.6, "max": 1.2 }, "angle": 270,
          "blend": "add", "texture": "spark", "start": { "size": 4, "color": "#ffd070" },
          "key1": { "enabled": true, "at": 0.3, "size": 5, "color": "#ffa040ff" } } },
        { "id": 4, "name": "Пусто" } ] })";
    const auto parsed = parseParticles(bytes(text), "particles.json");
    REQUIRE_MESSAGE(parsed.ok(), parsed.error);
    const std::vector<ParticleEffectDef>& effects = *parsed.value;
    REQUIRE(effects.size() == 2);
    CHECK(effects[0].id == 3);
    CHECK(effects[0].name == "Искры");
    const ParticleEmitter& sparks = effects[0].emitter;
    CHECK(sparks.rate == 18.0);
    CHECK(sparks.life.min == 0.6);
    CHECK(sparks.texture == ParticleTexture::Spark);
    CHECK(sparks.start.color == "#ffd070");
    CHECK(sparks.key1.enabled);
    CHECK_FALSE(sparks.key2.enabled);
    CHECK(sparks.end == ParticleEmitter{}.end); // поля нет — по умолчанию
    CHECK(effects[1].emitter == ParticleEmitter{});

    // Запись → чтение: то же; выключенный ключ и нулевой поворот не пишутся.
    const std::string written = serializeParticles(effects);
    CHECK(written.find("key2") == std::string::npos);
    CHECK(written.find("rotation") == std::string::npos);
    const auto again = parseParticles(bytes(written), "particles.json");
    REQUIRE_MESSAGE(again.ok(), again.error);
    CHECK(again.value->at(0).emitter == sparks);
    CHECK(again.value->at(1).emitter == ParticleEmitter{});
}

TEST_CASE("particles.json: ошибки с путём до поля") {
    const auto check = [](std::string_view text, std::string_view field) {
        const auto parsed = parseParticles(bytes(text), "particles.json");
        REQUIRE_FALSE(parsed.ok());
        CHECK_MESSAGE(parsed.field == field, parsed.error);
    };
    check(R"({ "format": "rccfrg.particles", "version": 1, "particles": [
        { "id": 1, "emitter": { "start": { "color": "red" } } } ] })",
          "particles[0].emitter.start");
    check(R"({ "format": "rccfrg.particles", "version": 1, "particles": [
        { "id": 1, "emitter": { "speed": { "min": 5, "max": 1 } } } ] })",
          "particles[0].emitter.speed");
    check(R"({ "format": "rccfrg.particles", "version": 1, "particles": [
        { "id": 1, "emitter": { "life": { "min": 0, "max": 1 } } } ] })",
          "particles[0].emitter");
    check(R"({ "format": "rccfrg.particles", "version": 1, "particles": [
        { "id": 1, "emitter": { "texture": "image" } } ] })",
          "particles[0].emitter");
    check(R"({ "format": "rccfrg.particles", "version": 1, "particles": [
        { "id": 1, "emitter": { "blend": "max" } } ] })",
          "particles[0].emitter.blend");
    check(R"({ "format": "rccfrg.particles", "version": 1, "particles": [ { "id": 1 }, { "id": 1 } ] })",
          "particles[1].id");
}
