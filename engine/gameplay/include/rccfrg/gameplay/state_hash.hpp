#pragma once

// Контрольный хеш состояния игры (M16c, решение 8 плана M16): запись ввода кладёт его каждые 60 шагов, воспроизведение
// считает заново и сравнивает — расхождение видно сразу, с частью состояния, которая разошлась. Хеш — FNV-1a 64 бита по
// значениям (одинаков во всех запусках одной сборки; std::hash — нет), считается без выделений памяти: описанные
// структуры (core/reflect.hpp, M12e) обходятся по описаниям полей, остальное — по своим функциям здесь.

#include <rccfrg/core/random.hpp>
#include <rccfrg/core/reflect.hpp>
#include <rccfrg/gameplay/game_state.hpp>

#include <array>
#include <cstdint>
#include <cstring>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <vector>

namespace rccfrg::gameplay {

class MapScene;

// FNV-1a, 64 бита.
class StateHasher {
public:
    void bytes(const void* data, std::size_t size) noexcept {
        const auto* p = static_cast<const unsigned char*>(data);
        for (std::size_t i = 0; i < size; ++i) {
            m_value = (m_value ^ p[i]) * 1099511628211ull;
        }
    }
    void add(std::uint64_t value) noexcept {
        unsigned char little[8];
        for (int i = 0; i < 8; ++i) {
            little[i] = static_cast<unsigned char>(value >> (8 * i));
        }
        bytes(little, sizeof(little));
    }
    void add(std::int64_t value) noexcept { add(static_cast<std::uint64_t>(value)); }
    void add(int value) noexcept { add(static_cast<std::int64_t>(value)); }
    void add(bool value) noexcept { add(static_cast<std::uint64_t>(value ? 1 : 0)); }
    void add(char value) noexcept { add(static_cast<std::uint64_t>(static_cast<unsigned char>(value))); }
    // Дробные — по битам: одна сборка на одной платформе считает их одинаково (решение 8: между платформами — позже).
    void add(double value) noexcept {
        std::uint64_t bits = 0;
        std::memcpy(&bits, &value, sizeof(bits));
        add(bits);
    }
    void add(float value) noexcept { add(static_cast<double>(value)); }
    void add(std::string_view text) noexcept {
        add(static_cast<std::uint64_t>(text.size()));
        bytes(text.data(), text.size());
    }
    void add(const std::string& text) noexcept { add(std::string_view(text)); }
    void add(const char* text) noexcept { add(std::string_view(text)); }
    void add(const core::RandomState& state) noexcept {
        add(state.state);
        add(state.increment);
    }

    // Значения состояния игры без описаний.
    void add(const data::ItemRef& item) noexcept {
        add(item.kind);
        add(item.id);
    }
    void add(const StateInstance& state) noexcept {
        add(state.id);
        add(state.turns);
        add(state.steps);
    }
    void add(const ActorState& actor) noexcept {
        add(actor.id);
        add(actor.level);
        add(actor.exp);
        add(actor.hp);
        add(actor.mp);
        add(actor.equipment);
        add(actor.states);
        add(actor.skills);
        add(actor.growth);
    }
    void add(const GameClock& clock) noexcept {
        add(clock.day);
        add(clock.minute);
        add(clock.units);
        add(clock.running);
        add(clock.speed);
    }

    // Перечисления — числом; описанные структуры — по полям; контейнеры — размер и элементы.
    template <class T>
        requires std::is_enum_v<T>
    void add(T value) noexcept {
        add(static_cast<std::uint64_t>(static_cast<std::underlying_type_t<T>>(value)));
    }
    template <core::Reflected T>
        requires(!std::is_enum_v<T>)
    void add(const T& object) noexcept {
        core::forEachField(object, [this](const auto&, const auto& value) { add(value); });
    }
    template <class T> void add(const std::vector<T>& list) noexcept {
        add(static_cast<std::uint64_t>(list.size()));
        for (const T& item : list) {
            add(item);
        }
    }
    template <class T, std::size_t N> void add(const std::array<T, N>& list) noexcept {
        for (const T& item : list) {
            add(item);
        }
    }
    template <class T> void add(const std::optional<T>& value) noexcept {
        add(value.has_value());
        if (value) {
            add(*value);
        }
    }
    template <class K, class V, class C> void add(const std::map<K, V, C>& map) noexcept {
        add(static_cast<std::uint64_t>(map.size()));
        for (const auto& [key, value] : map) {
            add(key);
            add(value);
        }
    }
    template <class K, class C> void add(const std::set<K, C>& set) noexcept {
        add(static_cast<std::uint64_t>(set.size()));
        for (const K& key : set) {
            add(key);
        }
    }
    template <class... T> void add(const std::tuple<T...>& tuple) noexcept {
        std::apply([this](const auto&... items) { (add(items), ...); }, tuple);
    }

    [[nodiscard]] std::uint64_t value() const noexcept { return m_value; }

private:
    std::uint64_t m_value = 14695981039346656037ull;
};

// Части хеша: что именно разошлось.
enum class HashPart : std::uint8_t {
    State, // переключатели, переменные, локальные переключатели, золото, инвентарь, время, часы, имена
    Party, // партия и экземпляры персонажей
    Map, // мир карты: герой, события (клетки, страницы, маршруты), идущее событие
    Random, // генераторы: ходьба, встречи, Math.random плагинов
    Count
};
inline constexpr std::size_t kHashPartCount = static_cast<std::size_t>(HashPart::Count);

struct StateHash {
    std::array<std::uint64_t, kHashPartCount> parts{};

    friend bool operator==(const StateHash&, const StateHash&) = default;
};

// Название части для лога: «состояние игры», «партия», «мир карты», «генераторы».
[[nodiscard]] const char* hashPartName(HashPart part) noexcept;

// Хеш состояния игры: map — карта на экране (под меню и боем; nullptr — карты нет, часть «мир карты» — 0 и генераторы
// карты не входят); pluginRandom — генератор Math.random плагинов.
[[nodiscard]] StateHash hashState(const GameState& state, const MapScene* map, const core::RandomState& pluginRandom);

} // namespace rccfrg::gameplay
