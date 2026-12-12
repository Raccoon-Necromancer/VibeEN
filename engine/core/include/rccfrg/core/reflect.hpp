#pragma once

// Описание типов — рефлексия (шаг M12e, решение 7 плана M12). Структура описывается один раз, рядом с собой, в том
// же пространстве имён:
//
//   struct Settings { int masterVolume = 100; double uiScale = 0.0; void reset(); };
//   RCCFRG_REFLECT(Settings,
//       RCCFRG_FIELD(masterVolume, core::range(0, 100), core::key("volume.master"), core::hint("общая громкость")),
//       RCCFRG_FIELD(uiScale, core::range(1.0, 1.5), core::step(0.01), core::special(0.0, "auto")),
//       RCCFRG_METHOD(reset))
//
//   RCCFRG_ENUM(Direction, {Direction::Down, "down"}, {Direction::Left, "left"}, …)
//
// Описание даёт:
//   * обход полей во время компиляции — core::forEachField<T>(объект, fn): сериализация без стирания типов
//     (JSON — data/reflect_json.hpp, JavaScript — модуль script);
//   * описание во время работы — core::typeInfo<T>(): имя типа, поля (имя, вид, атрибуты, чтение и запись значения
//     core::Value), методы (имя, вызов с аргументами core::Value). По нему работают инспектор редактора, привязки
//     методов к JavaScript, шина событий (core/event_bus.hpp) и панель отладки F3.
//
// Виды полей: bool, целые, double и float, строки, перечисления с именами значений (RCCFRG_ENUM), вложенные описанные
// структуры, std::vector, std::array и std::optional из них. Элементы списков и необязательные значения в описании
// во время работы — только видом поля: их обходит компиляция.
//
// Атрибуты (поля, метода и всего типа — элементом списка RCCFRG_REFLECT): core::range, core::step, core::label,
// core::hint, core::hidden, core::readOnly, core::asset, core::key, core::special, core::absent, core::keys,
// core::omitDefault, core::translatable, core::name, core::permission, core::since, core::idArg, core::quiet,
// core::unwrap, core::color — что каждый значит, написано у функции.
//
// Реестр типов по имени (core::types()) заполняется явно: registerTypes() модуля при запуске. Статические объекты
// регистрации не годятся: линкер выбрасывает их из статических библиотек.
//
// Макросы ставятся в пространстве имён типа: описание находит поиск по аргументам (ADL).

#include <algorithm>
#include <array>
#include <cmath>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace rccfrg::core {

// --- атрибуты ------------------------------------------------------------------------------------------------------

// Все атрибуты поля, метода или типа. Строки — литералы (string_view на статическую память).
struct Attributes {
    std::string_view name; // своё имя: метод в JavaScript, событие шины (пусто — имя в коде)
    std::string_view key; // путь поля в JSON через точку: "volume.master" (пусто — имя поля)
    std::string_view label; // подпись поля в редакторе (ключ таблицы языка)
    std::string_view hint; // подсказка: в редакторе — ключ таблицы языка, у API плагинов — строка описания
    std::string_view asset; // поле — файл проекта из этой папки ("assets/audio/music")
    std::string_view permission; // разрешение плагина (метод API, событие шины)
    std::string_view specialName; // имя особого значения: "auto"
    std::span<const std::string_view> keys; // std::array — объект JSON с этими ключами по порядку элементов
    double min = 0.0;
    double max = 0.0;
    double step = 0.0; // шаг поля в редакторе; у дробных — ещё и точность записи в JSON
    double specialValue = 0.0; // это значение пишется именем specialName
    double absentValue = 0.0; // это значение — «поля нет в JSON» (hasAbsent)
    int since = 0; // уровень API плагинов, с которого есть (0 — не задан)
    bool hasRange = false;
    bool hasSpecial = false;
    bool hasAbsent = false;
    bool hidden = false; // не показывать (инспектор, F3)
    bool readOnly = false; // только чтение (инспектор, JavaScript)
    bool omitDefault = false; // в JSON не писать значение по умолчанию: пустую строку, перечисление и структуру
                              // T{}, элемент T{} массива с keys, логическое — как у поля по умолчанию
    bool translatable = false; // строка — текст игры: "str:ключ" или текст (редактор показывает перевод)
    bool idArg = false; // метод: первый аргумент — ID (в JavaScript — проверка, как у прежних функций API)
    bool quiet = false; // событие: не писать в лог и в список последних событий F3 (событие каждого кадра)
    bool unwrap = false; // событие с одним полем: плагин получает значение поля, а не объект (прежний хук mapEnter)
    bool color = false; // строка — цвет "#rrggbb" или "#rrggbbaa" (инспектор — выбор цвета)
};

namespace attr {

struct Range {
    double min;
    double max;
    constexpr void apply(Attributes& a) const noexcept {
        a.min = min;
        a.max = max;
        a.hasRange = true;
    }
};
struct Step {
    double value;
    constexpr void apply(Attributes& a) const noexcept { a.step = value; }
};
struct Special {
    double value;
    std::string_view name;
    constexpr void apply(Attributes& a) const noexcept {
        a.specialValue = value;
        a.specialName = name;
        a.hasSpecial = true;
    }
};
struct Absent {
    double value;
    constexpr void apply(Attributes& a) const noexcept {
        a.absentValue = value;
        a.hasAbsent = true;
    }
};
struct Keys {
    std::span<const std::string_view> keys;
    constexpr void apply(Attributes& a) const noexcept { a.keys = keys; }
};
struct Since {
    int level;
    constexpr void apply(Attributes& a) const noexcept { a.since = level; }
};
// Строковый атрибут: член Attributes.
template <std::string_view Attributes::*Member> struct Text {
    std::string_view value;
    constexpr void apply(Attributes& a) const noexcept { a.*Member = value; }
};
// Флаг: член Attributes.
template <bool Attributes::*Member> struct Flag {
    constexpr void apply(Attributes& a) const noexcept { a.*Member = true; }
};

} // namespace attr

template <class A>
concept Attribute = requires(const A& attribute, Attributes& target) { attribute.apply(target); };

// Числа от min до max: инспектор ограничивает поле, JSON и JavaScript проверяют.
constexpr attr::Range range(double min, double max) noexcept {
    return {min, max};
}
// Шаг числа в редакторе; дробное в JSON округляется до шага.
constexpr attr::Step step(double value) noexcept {
    return {value};
}
// Подпись поля (ключ таблицы языка редактора).
constexpr attr::Text<&Attributes::label> label(std::string_view key) noexcept {
    return {key};
}
// Подсказка поля (ключ таблицы языка) или описание метода и поля в списке API плагинов.
constexpr attr::Text<&Attributes::hint> hint(std::string_view text) noexcept {
    return {text};
}
// Поле — файл проекта из папки folder: инспектор выбирает файл.
constexpr attr::Text<&Attributes::asset> asset(std::string_view folder) noexcept {
    return {folder};
}
// Путь поля в JSON через точку: поле лежит во вложенном объекте.
constexpr attr::Text<&Attributes::key> key(std::string_view path) noexcept {
    return {path};
}
// Своё имя: метода в JavaScript, события шины.
constexpr attr::Text<&Attributes::name> name(std::string_view value) noexcept {
    return {value};
}
// Разрешение плагина: метод API или событие шины только с ним.
constexpr attr::Text<&Attributes::permission> permission(std::string_view value) noexcept {
    return {value};
}
// Значение value пишется в JSON строкой name и читается из неё ("uiScale": "auto" — 0).
constexpr attr::Special special(double value, std::string_view name) noexcept {
    return {value, name};
}
// Значение value — «поля нет»: не пишется в JSON, а нет поля — оно и есть.
constexpr attr::Absent absent(double value) noexcept {
    return {value};
}
// std::array пишется объектом с этими ключами по порядку элементов.
constexpr attr::Keys keys(std::span<const std::string_view> names) noexcept {
    return {names};
}
// Уровень API плагинов, с которого есть метод или событие.
constexpr attr::Since since(int level) noexcept {
    return {level};
}
constexpr attr::Flag<&Attributes::hidden> hidden() noexcept {
    return {};
}
constexpr attr::Flag<&Attributes::readOnly> readOnly() noexcept {
    return {};
}
constexpr attr::Flag<&Attributes::omitDefault> omitDefault() noexcept {
    return {};
}
constexpr attr::Flag<&Attributes::translatable> translatable() noexcept {
    return {};
}
constexpr attr::Flag<&Attributes::idArg> idArg() noexcept {
    return {};
}
constexpr attr::Flag<&Attributes::quiet> quiet() noexcept {
    return {};
}
constexpr attr::Flag<&Attributes::unwrap> unwrap() noexcept {
    return {};
}
// Строка — цвет "#rrggbb" или "#rrggbbaa": инспектор рисует выбор цвета (M13a).
constexpr attr::Flag<&Attributes::color> color() noexcept {
    return {};
}

// --- описание во время компиляции -----------------------------------------------------------------------------------

template <class T, class M> struct FieldDesc {
    using Owner = T;
    using Type = M;
    std::string_view name;
    M T::*member;
    Attributes attributes;

    [[nodiscard]] constexpr std::string_view publicName() const noexcept {
        return attributes.name.empty() ? name : attributes.name;
    }
};

template <class T, class F> struct MethodDesc {
    using Owner = T;
    using Function = F;
    std::string_view name;
    F function;
    Attributes attributes;

    [[nodiscard]] constexpr std::string_view publicName() const noexcept {
        return attributes.name.empty() ? name : attributes.name;
    }
};

template <class E> struct EnumName {
    E value;
    std::string_view name;
};

namespace detail {

template <class T> struct IsFieldDesc : std::false_type {};
template <class T, class M> struct IsFieldDesc<FieldDesc<T, M>> : std::true_type {};
template <class T> struct IsMethodDesc : std::false_type {};
template <class T, class F> struct IsMethodDesc<MethodDesc<T, F>> : std::true_type {};

// makeField(имя, член)(атрибуты…): атрибуты — вторым вызовом, чтобы макросу не нужен был __VA_OPT__ (его не знает
// прежний препроцессор MSVC): пустые скобки допустимы при любом.
template <class T, class M> struct FieldMaker {
    std::string_view name;
    M T::*member;

    template <Attribute... A> constexpr FieldDesc<T, M> operator()(const A&... attributes) const noexcept {
        FieldDesc<T, M> desc{name, member, {}};
        (attributes.apply(desc.attributes), ...);
        return desc;
    }
};

template <class F> struct MethodMaker {
    std::string_view name;
    F function;

    template <Attribute... A>
    constexpr MethodDesc<std::nullptr_t, F> operator()(const A&... attributes) const noexcept {
        MethodDesc<std::nullptr_t, F> desc{name, function, {}};
        (attributes.apply(desc.attributes), ...);
        return desc;
    }
};

template <class T, class M> constexpr FieldMaker<T, M> makeField(std::string_view name, M T::*member) noexcept {
    return {name, member};
}

template <class F> constexpr MethodMaker<F> makeMethod(std::string_view name, F function) noexcept {
    return {name, function};
}

// "data::Settings" → "Settings".
constexpr std::string_view shortName(std::string_view name) noexcept {
    const std::size_t colon = name.rfind(':');
    return colon == std::string_view::npos ? name : name.substr(colon + 1);
}

} // namespace detail

template <class T>
concept Reflected = std::is_class_v<T> && requires(const T* type) { rccfrgMembers(type); };

template <class T>
concept ReflectedEnum = std::is_enum_v<T> && requires(const T* type) { rccfrgEnumValues(type); };

// Члены описания T: поля, методы и атрибуты типа — кортеж.
template <Reflected T> constexpr auto membersOf() noexcept {
    return rccfrgMembers(static_cast<const T*>(nullptr));
}

template <Reflected T> constexpr std::string_view typeName() noexcept {
    return rccfrgTypeName(static_cast<const T*>(nullptr));
}

template <ReflectedEnum E> constexpr auto enumValues() noexcept {
    return rccfrgEnumValues(static_cast<const E*>(nullptr));
}

// Атрибуты типа — элементы описания, которые не поле и не метод.
template <Reflected T> constexpr Attributes typeAttributes() noexcept {
    Attributes result;
    std::apply(
        [&](const auto&... member) {
            const auto one = [&](const auto& item) {
                using Item = std::remove_cvref_t<decltype(item)>;
                if constexpr (Attribute<Item>) {
                    item.apply(result);
                }
            };
            (one(member), ...);
        },
        membersOf<T>());
    return result;
}

// Имя значения перечисления (пусто — у значения нет имени).
template <ReflectedEnum E> constexpr std::string_view enumName(E value) noexcept {
    for (const auto& entry : enumValues<E>()) {
        if (entry.value == value) {
            return entry.name;
        }
    }
    return {};
}

template <ReflectedEnum E> constexpr std::optional<E> enumFromName(std::string_view name) noexcept {
    for (const auto& entry : enumValues<E>()) {
        if (entry.name == name) {
            return entry.value;
        }
    }
    return std::nullopt;
}

// Обход описаний полей: fn(описание поля FieldDesc).
template <Reflected T, class Fn> constexpr void forEachFieldDesc(Fn&& fn) {
    std::apply(
        [&](const auto&... member) {
            const auto one = [&](const auto& item) {
                if constexpr (detail::IsFieldDesc<std::remove_cvref_t<decltype(item)>>::value) {
                    fn(item);
                }
            };
            (one(member), ...);
        },
        membersOf<T>());
}

// Обход полей объекта: fn(описание поля, ссылка на значение) — константная, если объект константный.
template <class Object, class Fn>
    requires Reflected<std::remove_const_t<Object>>
constexpr void forEachField(Object& object, Fn&& fn) {
    forEachFieldDesc<std::remove_const_t<Object>>([&](const auto& field) { fn(field, object.*(field.member)); });
}

// --- описание во время работы ---------------------------------------------------------------------------------------

// Значение поля, аргумента или результата метода. Перечисление — имя значения (строка).
using Value = std::variant<std::monostate, bool, std::int64_t, double, std::string>;

enum class ValueKind : std::uint8_t {
    None, // void (результат метода)
    Bool,
    Int,
    Double,
    String,
    Enum, // имя значения
    Struct, // вложенная описанная структура
    List, // std::vector или std::array
    Optional,
};

struct EnumInfo {
    std::string_view name;
    std::int64_t value = 0;
};

struct TypeInfo;

struct FieldInfo {
    std::string_view name; // имя в коде
    ValueKind kind = ValueKind::None;
    Attributes attributes;
    std::vector<EnumInfo> enumValues; // перечисление: значения по порядку описания
    const TypeInfo* type = nullptr; // Struct: описание структуры
    ValueKind element = ValueKind::None; // List, Optional: вид элемента
    // Значение поля объекта (скаляры и перечисления; другие виды — пусто).
    Value (*get)(const void* object) = nullptr;
    // Записать значение: пусто — записано, иначе что не так (core::msg). nullptr — вид поля не записывается.
    std::string (*set)(void* object, const Value& value) = nullptr;
    // Struct: вложенный объект.
    const void* (*nested)(const void* object) = nullptr;

    [[nodiscard]] std::string_view publicName() const noexcept {
        return attributes.name.empty() ? name : attributes.name;
    }
    [[nodiscard]] std::string_view jsonKey() const noexcept { return attributes.key.empty() ? name : attributes.key; }
};

struct MethodInfo {
    std::string_view name; // имя снаружи (атрибут name или имя в коде)
    Attributes attributes;
    std::vector<ValueKind> params;
    ValueKind result = ValueKind::None;
    bool isConst = false;
    // Вызов: аргументов — сколько params (их проверяет вызывающий), вид каждого — как в params (иначе — значение по
    // умолчанию вида). Целые за пределами типа зажимаются.
    Value (*call)(void* object, std::span<const Value> args) = nullptr;
};

struct TypeInfo {
    std::string_view name; // короткое имя типа: "Settings"
    Attributes attributes;
    std::vector<FieldInfo> fields;
    std::vector<MethodInfo> methods;

    [[nodiscard]] const FieldInfo* field(std::string_view fieldName) const noexcept;
    [[nodiscard]] const MethodInfo* method(std::string_view methodName) const noexcept;
    // Имя для шины событий и плагинов: атрибут name или имя типа с маленькой буквы ("EnemyKilled" → "enemyKilled").
    [[nodiscard]] std::string eventName() const;
};

// Значение текстом: true, 12, 0.5, текст как есть, пусто — "—". Без выделения памяти — в буфер (обрезается).
[[nodiscard]] std::string toText(const Value& value);
std::size_t formatValue(const Value& value, char* buffer, std::size_t size) noexcept;

// Вид значения поля по типу.
template <class M> constexpr ValueKind valueKindOf() noexcept;

namespace detail {

template <class M> struct IsVector : std::false_type {};
template <class E, class A> struct IsVector<std::vector<E, A>> : std::true_type {
    using Element = E;
};
template <class M> struct IsArray : std::false_type {};
template <class E, std::size_t N> struct IsArray<std::array<E, N>> : std::true_type {
    using Element = E;
};
template <class M> struct IsOptional : std::false_type {};
template <class E> struct IsOptional<std::optional<E>> : std::true_type {
    using Element = E;
};

template <class M>
concept Scalar = std::same_as<M, bool> || std::integral<M> || std::floating_point<M> || std::same_as<M, std::string>;

// Значение типа M из Value: подходящего вида — значение (целые зажаты, дробное в целое — к нулю), иначе — пусто.
template <class M> std::optional<M> fromValue(const Value& value) {
    // Каждая ветка кончается своим return: общий return после цепочки MSVC считает недостижимым (C4702).
    if constexpr (std::same_as<M, bool>) {
        if (const bool* flag = std::get_if<bool>(&value)) {
            return *flag;
        }
        return std::nullopt;
    } else if constexpr (std::integral<M>) {
        double number = 0.0;
        if (const std::int64_t* integer = std::get_if<std::int64_t>(&value)) {
            if constexpr (sizeof(M) >= sizeof(std::int64_t) && std::is_signed_v<M>) {
                return static_cast<M>(*integer);
            } else {
                number = static_cast<double>(*integer);
            }
        } else if (const double* real = std::get_if<double>(&value)) {
            if (!std::isfinite(*real)) {
                return std::nullopt;
            }
            number = std::trunc(*real);
        } else {
            return std::nullopt;
        }
        const double low = static_cast<double>(std::numeric_limits<M>::min());
        const double high = static_cast<double>(std::numeric_limits<M>::max());
        return static_cast<M>(std::clamp(number, low, high));
    } else if constexpr (std::floating_point<M>) {
        if (const double* real = std::get_if<double>(&value)) {
            return static_cast<M>(*real);
        }
        if (const std::int64_t* integer = std::get_if<std::int64_t>(&value)) {
            return static_cast<M>(*integer);
        }
        return std::nullopt;
    } else if constexpr (std::same_as<M, std::string>) {
        if (const std::string* text = std::get_if<std::string>(&value)) {
            return *text;
        }
        return std::nullopt;
    } else if constexpr (ReflectedEnum<M>) {
        if (const std::string* text = std::get_if<std::string>(&value)) {
            return enumFromName<M>(*text);
        }
        return std::nullopt;
    } else {
        return std::nullopt;
    }
}

template <class M> Value toValue(const M& value) {
    if constexpr (std::same_as<M, bool> || std::same_as<M, std::string>) {
        return value;
    } else if constexpr (std::integral<M>) {
        return static_cast<std::int64_t>(value);
    } else if constexpr (std::floating_point<M>) {
        return static_cast<double>(value);
    } else if constexpr (ReflectedEnum<M>) {
        return std::string(enumName(value));
    } else {
        return {};
    }
}

// Ошибка записи значения (reflect.cpp): «ожидалось …», «число от … до …».
[[nodiscard]] std::string wrongKind(ValueKind kind);
[[nodiscard]] std::string outOfRange(double min, double max);

template <class M> std::string setValue(M& target, const Value& value, const Attributes& attributes) {
    std::optional<M> converted = fromValue<M>(value);
    if (!converted) {
        return wrongKind(valueKindOf<M>());
    }
    if constexpr (std::integral<M> || std::floating_point<M>) {
        if constexpr (!std::same_as<M, bool>) {
            const auto number = static_cast<double>(*converted);
            const bool special = attributes.hasSpecial && number == attributes.specialValue;
            if (attributes.hasRange && !special && (number < attributes.min - 1e-9 || number > attributes.max + 1e-9)) {
                return outOfRange(attributes.min, attributes.max);
            }
        }
    }
    target = std::move(*converted);
    return {};
}

template <class F> struct MethodTraits;
// QUALIFIERS — квалификаторы метода: скобки вокруг них недопустимы.
// NOLINTBEGIN(bugprone-macro-parentheses)
#define RCCFRG_METHOD_TRAITS(QUALIFIERS, CONST)                                                                        \
    template <class R, class C, class... A> struct MethodTraits<R (C::*)(A...) QUALIFIERS> {                           \
        using Result = R;                                                                                              \
        using Class = C;                                                                                               \
        using Args = std::tuple<std::remove_cvref_t<A>...>;                                                            \
        static constexpr bool isConst = CONST;                                                                         \
        static constexpr std::size_t arity = sizeof...(A);                                                             \
    };
RCCFRG_METHOD_TRAITS(, false)
RCCFRG_METHOD_TRAITS(const, true)
RCCFRG_METHOD_TRAITS(noexcept, false)
RCCFRG_METHOD_TRAITS(const noexcept, true)
#undef RCCFRG_METHOD_TRAITS
// NOLINTEND(bugprone-macro-parentheses)

template <class T, std::size_t I> constexpr auto memberAt() noexcept {
    return std::get<I>(membersOf<T>());
}

template <class M> void describeEnum(FieldInfo& info) {
    if constexpr (ReflectedEnum<M>) {
        for (const auto& entry : enumValues<M>()) {
            info.enumValues.push_back({entry.name, static_cast<std::int64_t>(entry.value)});
        }
    }
}

} // namespace detail

template <Reflected T> const TypeInfo& typeInfo();

template <class M> constexpr ValueKind valueKindOf() noexcept {
    if constexpr (std::same_as<M, bool>) {
        return ValueKind::Bool;
    } else if constexpr (std::integral<M>) {
        return ValueKind::Int;
    } else if constexpr (std::floating_point<M>) {
        return ValueKind::Double;
    } else if constexpr (std::same_as<M, std::string>) {
        return ValueKind::String;
    } else if constexpr (ReflectedEnum<M>) {
        return ValueKind::Enum;
    } else if constexpr (Reflected<M>) {
        return ValueKind::Struct;
    } else if constexpr (detail::IsVector<M>::value || detail::IsArray<M>::value) {
        return ValueKind::List;
    } else if constexpr (detail::IsOptional<M>::value) {
        return ValueKind::Optional;
    } else {
        return ValueKind::None;
    }
}

namespace detail {

template <class T, std::size_t I> void describeMember(TypeInfo& info) {
    constexpr auto member = memberAt<T, I>();
    using Item = std::remove_cvref_t<decltype(member)>;
    if constexpr (IsFieldDesc<Item>::value) {
        using M = typename Item::Type;
        static_assert(valueKindOf<M>() != ValueKind::None, "RCCFRG_FIELD: вид поля не поддерживается описанием типов");
        FieldInfo field;
        field.name = member.name;
        field.kind = valueKindOf<M>();
        field.attributes = member.attributes;
        describeEnum<M>(field);
        if constexpr (Scalar<M> || ReflectedEnum<M>) {
            field.get = [](const void* object) -> Value {
                constexpr auto desc = memberAt<T, I>();
                return toValue(static_cast<const T*>(object)->*(desc.member));
            };
            field.set = [](void* object, const Value& value) -> std::string {
                constexpr auto desc = memberAt<T, I>();
                return setValue(static_cast<T*>(object)->*(desc.member), value, desc.attributes);
            };
        } else if constexpr (Reflected<M>) {
            field.type = &typeInfo<M>();
            field.nested = [](const void* object) -> const void* {
                constexpr auto desc = memberAt<T, I>();
                return &(static_cast<const T*>(object)->*(desc.member));
            };
        } else if constexpr (IsVector<M>::value || IsArray<M>::value || IsOptional<M>::value) {
            using E =
                typename std::conditional_t<IsOptional<M>::value, IsOptional<M>,
                                            std::conditional_t<IsVector<M>::value, IsVector<M>, IsArray<M>>>::Element;
            field.element = valueKindOf<E>();
            if constexpr (Reflected<E>) {
                field.type = &typeInfo<E>();
            }
        }
        info.fields.push_back(std::move(field));
    } else if constexpr (IsMethodDesc<Item>::value) {
        using Traits = MethodTraits<typename Item::Function>;
        static_assert(std::is_base_of_v<typename Traits::Class, T>, "RCCFRG_METHOD: метод не этого типа");
        MethodInfo method;
        method.name = member.publicName();
        method.attributes = member.attributes;
        method.isConst = Traits::isConst;
        method.result = std::is_void_v<typename Traits::Result>
                            ? ValueKind::None
                            : valueKindOf<std::remove_cvref_t<typename Traits::Result>>();
        [&]<std::size_t... A>(std::index_sequence<A...>) {
            (method.params.push_back(valueKindOf<std::tuple_element_t<A, typename Traits::Args>>()), ...);
        }(std::make_index_sequence<Traits::arity>{});
        method.call = [](void* object, std::span<const Value> args) -> Value {
            constexpr auto desc = memberAt<T, I>();
            using MT = MethodTraits<typename decltype(desc)::Function>;
            return [&]<std::size_t... A>(std::index_sequence<A...>) -> Value {
                const auto argument = [&]<std::size_t N>(std::integral_constant<std::size_t, N>) {
                    using Arg = std::tuple_element_t<N, typename MT::Args>;
                    std::optional<Arg> converted = N < args.size() ? fromValue<Arg>(args[N]) : std::nullopt;
                    return converted ? std::move(*converted) : Arg{};
                };
                T& self = *static_cast<T*>(object);
                if constexpr (std::is_void_v<typename MT::Result>) {
                    (self.*(desc.function))(argument(std::integral_constant<std::size_t, A>{})...);
                    return {};
                } else {
                    return toValue((self.*(desc.function))(argument(std::integral_constant<std::size_t, A>{})...));
                }
            }(std::make_index_sequence<MT::arity>{});
        };
        info.methods.push_back(std::move(method));
    }
}

template <Reflected T> TypeInfo buildTypeInfo() {
    TypeInfo info;
    info.name = typeName<T>();
    info.attributes = typeAttributes<T>();
    constexpr std::size_t count = std::tuple_size_v<decltype(membersOf<T>())>;
    [&]<std::size_t... I>(std::index_sequence<I...>) {
        (describeMember<T, I>(info), ...);
    }(std::make_index_sequence<count>{});
    return info;
}

} // namespace detail

// Описание типа T во время работы (строится при первом вызове; из любого потока).
template <Reflected T> const TypeInfo& typeInfo() {
    static const TypeInfo info = detail::buildTypeInfo<T>();
    return info;
}

// --- реестр типов ---------------------------------------------------------------------------------------------------

// Описания по имени: инструменты, поиск события по имени. Заполняется при запуске (registerTypes() модулей), читается
// из любого потока.
class TypeRegistry {
public:
    // Добавить описание; тип с тем же именем уже есть — заменить нельзя, остаётся прежний (ошибка в лог, если другой).
    void add(const TypeInfo& type);
    template <Reflected T> const TypeInfo& add() {
        const TypeInfo& type = typeInfo<T>();
        add(type);
        return type;
    }
    [[nodiscard]] const TypeInfo* find(std::string_view name) const noexcept;
    // Все описания по порядку добавления.
    [[nodiscard]] std::vector<const TypeInfo*> all() const;

private:
    std::vector<const TypeInfo*> m_types;
};

[[nodiscard]] TypeRegistry& types();

} // namespace rccfrg::core

// Описание структуры Type: поля, методы и атрибуты типа через запятую. Ставится в пространстве имён Type.
#define RCCFRG_REFLECT(Type, ...)                                                                                      \
    [[maybe_unused]] constexpr std::string_view rccfrgTypeName(const Type*) noexcept {                                 \
        return ::rccfrg::core::detail::shortName(#Type);                                                               \
    }                                                                                                                  \
    [[maybe_unused]] constexpr auto rccfrgMembers(const Type*) noexcept {                                              \
        using RccfrgSelf [[maybe_unused]] = Type;                                                                      \
        return std::make_tuple(__VA_ARGS__);                                                                           \
    }

// Поле field описываемой структуры и его атрибуты.
#define RCCFRG_FIELD(field, ...) ::rccfrg::core::detail::makeField(#field, &RccfrgSelf::field)(__VA_ARGS__)

// Метод method описываемой структуры и его атрибуты (core::name — имя снаружи).
#define RCCFRG_METHOD(method, ...) ::rccfrg::core::detail::makeMethod(#method, &RccfrgSelf::method)(__VA_ARGS__)

// Имена значений перечисления: RCCFRG_ENUM(Direction, {Direction::Down, "down"}, …).
#define RCCFRG_ENUM(Type, ...)                                                                                         \
    [[maybe_unused]] constexpr auto rccfrgEnumValues(const Type*) noexcept {                                           \
        return std::to_array<::rccfrg::core::EnumName<Type>>({__VA_ARGS__});                                           \
    }
