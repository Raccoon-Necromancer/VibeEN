#pragma once

#include <rccfrg/core/random.hpp>
#include <rccfrg/data/database.hpp>

#include <span>

namespace rccfrg::ai {

// Решения врагов в бою (docs/architecture/08-ai.md). Логика боя (4.6) отдаёт ИИ представление
// боя только для чтения и исполняет решение — сам ИИ ничего не меняет.

// Боец глазами ИИ.
struct BattlerView {
    int hp = 0;
    int maxHp = 1;
    int mp = 0;
    int maxMp = 0;
    bool alive = true;
};

struct EnemyDecision {
    int skill = 0;   // ID навыка (0 — врагу нечего делать)
    int target = -1; // индекс цели в стороне, на которую действует навык; -1 — без выбора цели
};

// Действие врага: навык выбирается случайно по весам среди тех, на которые хватает MP (нет ни
// одного — навык атаки из system.json). Цель противника — случайный живой; цель-союзник для
// лечения — самый раненый живой (по доле HP). Условия действий и выбор слабейшего — в M4b.
// self — индекс врага среди allies.
[[nodiscard]] EnemyDecision chooseEnemyAction(const data::EnemyDef& enemy, const data::Database& database,
                                              std::span<const BattlerView> allies, std::size_t self,
                                              std::span<const BattlerView> opponents, core::Random& random);

} // namespace rccfrg::ai
