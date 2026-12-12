#include <rccfrg/core/reflect.hpp>

#include <doctest/doctest.h>

#include <string>
#include <vector>

namespace sample {

enum class Mood : std::uint8_t { Calm, Angry };
RCCFRG_ENUM(Mood, {Mood::Calm, "calm"}, {Mood::Angry, "angry"})

struct Inner {
    int depth = 1;
};
RCCFRG_REFLECT(Inner, RCCFRG_FIELD(depth, rccfrg::core::range(0, 9)))

class Counter {
public:
    [[nodiscard]] int value() const noexcept { return m_value; }
    void add(int delta) { m_value += delta; }
    [[nodiscard]] bool above(int limit, bool inclusive) const { return inclusive ? m_value >= limit : m_value > limit; }
    void reset() noexcept { m_value = 0; }

private:
    int m_value = 0;
};
RCCFRG_REFLECT(Counter, RCCFRG_METHOD(value, rccfrg::core::name("get")),
               RCCFRG_METHOD(add, rccfrg::core::permission("count"), rccfrg::core::since(3)), RCCFRG_METHOD(above),
               RCCFRG_METHOD(reset))

struct Sample {
    bool on = false;
    int volume = 50;
    double scale = 0.0;
    std::string title = "x";
    Mood mood = Mood::Calm;
    Inner inner;
    std::vector<int> list;
    std::optional<int> maybe;
};
RCCFRG_REFLECT(Sample, rccfrg::core::name("sampleEvent"), rccfrg::core::quiet(),
               RCCFRG_FIELD(on, rccfrg::core::label("sample.on")),
               RCCFRG_FIELD(volume, rccfrg::core::range(0, 100), rccfrg::core::key("audio.volume")),
               RCCFRG_FIELD(scale, rccfrg::core::range(1.0, 1.5), rccfrg::core::step(0.05),
                            rccfrg::core::special(0.0, "auto")),
               RCCFRG_FIELD(title, rccfrg::core::hint("sample.title"), rccfrg::core::readOnly()), RCCFRG_FIELD(mood),
               RCCFRG_FIELD(inner), RCCFRG_FIELD(list), RCCFRG_FIELD(maybe))

struct EnemyKilled {
    int enemyId = 0;
};
RCCFRG_REFLECT(EnemyKilled, RCCFRG_FIELD(enemyId))

} // namespace sample

using namespace rccfrg::core;

TEST_CASE("Описание типа: поля, атрибуты, обход во время компиляции") {
    static_assert(Reflected<sample::Sample>);
    static_assert(!Reflected<int>);
    static_assert(ReflectedEnum<sample::Mood>);
    static_assert(typeName<sample::Sample>() == "Sample");
    static_assert(enumName(sample::Mood::Angry) == "angry");
    static_assert(enumFromName<sample::Mood>("calm") == sample::Mood::Calm);
    static_assert(!enumFromName<sample::Mood>("sad"));
    static_assert(typeAttributes<sample::Sample>().quiet);

    sample::Sample object;
    std::vector<std::string> names;
    int sum = 0;
    forEachField(object, [&](const auto& field, auto& value) {
        names.emplace_back(field.name);
        if constexpr (std::is_same_v<std::remove_cvref_t<decltype(value)>, int>) {
            value += 1;
            sum += value;
        }
    });
    CHECK(names == std::vector<std::string>{"on", "volume", "scale", "title", "mood", "inner", "list", "maybe"});
    CHECK(object.volume == 51);
    CHECK(sum == 51);

    const sample::Sample& constant = object;
    int fields = 0;
    forEachField(constant, [&](const auto&, const auto&) { ++fields; });
    CHECK(fields == 8);
}

TEST_CASE("Описание типа во время работы: чтение и запись полей, ошибки") {
    const TypeInfo& info = typeInfo<sample::Sample>();
    CHECK(&info == &typeInfo<sample::Sample>());
    CHECK(info.name == "Sample");
    CHECK(info.eventName() == "sampleEvent");
    CHECK(typeInfo<sample::EnemyKilled>().eventName() == "enemyKilled");
    REQUIRE(info.fields.size() == 8);

    const FieldInfo* volume = info.field("volume");
    REQUIRE(volume != nullptr);
    CHECK(volume->kind == ValueKind::Int);
    CHECK(volume->jsonKey() == "audio.volume");
    CHECK(volume->attributes.hasRange);
    CHECK(volume->attributes.max == doctest::Approx(100.0));
    CHECK(info.field("on")->attributes.label == "sample.on");
    CHECK(info.field("title")->attributes.readOnly);
    CHECK(info.field("scale")->attributes.step == doctest::Approx(0.05));

    sample::Sample object;
    CHECK(std::get<std::int64_t>(volume->get(&object)) == 50);
    CHECK(volume->set(&object, std::int64_t{70}).empty());
    CHECK(object.volume == 70);
    CHECK(volume->set(&object, 42.9).empty()); // дробное — к нулю
    CHECK(object.volume == 42);
    CHECK(volume->set(&object, std::int64_t{150}) == "ожидалось число от 0 до 100");
    CHECK(volume->set(&object, std::string("x")) == "ожидалось целое число");
    CHECK(object.volume == 42);

    const FieldInfo* scale = info.field("scale");
    CHECK(scale->set(&object, 0.0).empty()); // особое значение «auto» — вне диапазона, но можно
    CHECK(scale->set(&object, 1.2).empty());
    CHECK(object.scale == doctest::Approx(1.2));
    CHECK_FALSE(scale->set(&object, 2.0).empty());

    const FieldInfo* mood = info.field("mood");
    CHECK(mood->kind == ValueKind::Enum);
    REQUIRE(mood->enumValues.size() == 2);
    CHECK(mood->enumValues[1].name == "angry");
    CHECK(std::get<std::string>(mood->get(&object)) == "calm");
    CHECK(mood->set(&object, std::string("angry")).empty());
    CHECK(object.mood == sample::Mood::Angry);
    CHECK_FALSE(mood->set(&object, std::string("sad")).empty());

    const FieldInfo* inner = info.field("inner");
    CHECK(inner->kind == ValueKind::Struct);
    REQUIRE(inner->type != nullptr);
    CHECK(inner->type->name == "Inner");
    CHECK(inner->nested(&object) == &object.inner);
    CHECK(info.field("list")->kind == ValueKind::List);
    CHECK(info.field("list")->element == ValueKind::Int);
    CHECK(info.field("maybe")->kind == ValueKind::Optional);

    CHECK(toText(Value{}) == "—");
    CHECK(toText(Value{true}) == "true");
    CHECK(toText(Value{std::int64_t{-3}}) == "-3");
    CHECK(toText(Value{0.5}) == "0.5");
    char small[4];
    CHECK(formatValue(Value{std::string("длинный")}, small, sizeof(small)) == 3);
}

TEST_CASE("Описание типа: методы — вызов с аргументами Value") {
    const TypeInfo& info = typeInfo<sample::Counter>();
    REQUIRE(info.methods.size() == 4);
    const MethodInfo* get = info.method("get");
    REQUIRE(get != nullptr);
    CHECK(info.method("value") == nullptr); // имя снаружи — get
    CHECK(get->isConst);
    CHECK(get->params.empty());
    CHECK(get->result == ValueKind::Int);
    const MethodInfo* add = info.method("add");
    REQUIRE(add != nullptr);
    CHECK(add->attributes.permission == "count");
    CHECK(add->attributes.since == 3);
    CHECK(add->params == std::vector<ValueKind>{ValueKind::Int});
    CHECK(add->result == ValueKind::None);

    sample::Counter counter;
    const std::vector<Value> five{std::int64_t{5}};
    CHECK(std::holds_alternative<std::monostate>(add->call(&counter, five)));
    CHECK(counter.value() == 5);
    CHECK(std::get<std::int64_t>(get->call(&counter, {})) == 5);
    const MethodInfo* above = info.method("above");
    CHECK(above->params == std::vector<ValueKind>{ValueKind::Int, ValueKind::Bool});
    const std::vector<Value> args{std::int64_t{5}, true};
    CHECK(std::get<bool>(above->call(&counter, args)));
    const std::vector<Value> strict{std::int64_t{5}, false};
    CHECK_FALSE(std::get<bool>(above->call(&counter, strict)));
    // Не того вида — значение по умолчанию: add("x") прибавляет 0.
    const std::vector<Value> wrong{std::string("x")};
    add->call(&counter, wrong);
    CHECK(counter.value() == 5);
    info.method("reset")->call(&counter, {});
    CHECK(counter.value() == 0);
}

TEST_CASE("Реестр типов по имени") {
    TypeRegistry registry;
    const TypeInfo& sampleType = registry.add<sample::Sample>();
    registry.add<sample::Counter>();
    registry.add<sample::Sample>(); // повтор — без второго описания
    CHECK(registry.all().size() == 2);
    CHECK(registry.find("Sample") == &sampleType);
    CHECK(registry.find("Counter") == &typeInfo<sample::Counter>());
    CHECK(registry.find("Nothing") == nullptr);
}
