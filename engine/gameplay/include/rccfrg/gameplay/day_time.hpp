#pragma once

// Часы игры и время суток (шаг M13d, решение 14 плана M13).
//
// Часы — в состоянии игры (GameState::clock): день, минута суток и доля минуты. Ход — настройка «Системы» «длина
// суток» (data::DayTimeDef::dayLength, минут реального времени на игровые сутки; 24 — игровой час за минуту) и
// скорость часов (команда «Время суток», 100 % — обычная). Часы идут с шагом логики на карте (MapScene); в меню, бою
// и пока открыто сообщение они стоят.
//
// Доля минуты считается целыми единицами хода: шаг логики (1/60 с) при скорости 100 % — 100 единиц, игровая минута —
// dayLength × 250 единиц (сутки — dayLength × 3600 шагов). Так часы точны при любой длине суток и скорости.
//
// Сменился час — движок пишет его в переменную часа («Система», hourVariable), если она задана, и ставит в очередь
// событие шины HourChanged; сменился день — DayChanged (gameplay/events.hpp).

#include <rccfrg/data/event.hpp>
#include <rccfrg/data/lighting.hpp>
#include <rccfrg/gameplay/game_state.hpp>

#include <string>

namespace rccfrg::gameplay {

// Единиц хода на игровую минуту.
[[nodiscard]] int clockUnitsPerMinute(const data::DayTimeDef& time) noexcept;
// Часы новой игры: день 1, startHour:startMinute, идут с обычной скоростью.
[[nodiscard]] GameClock startClock(const data::DayTimeDef& time) noexcept;
// Шаг часов (если идут): минута, час и день — с переменной часа и событиями шины.
void tickClock(GameState& state, const data::DayTimeDef& time);
// Поставить время hour:minute. Часы идут только вперёд: раньше нынешнего — это уже следующий день («Поспать до утра»).
void setClockTime(GameState& state, const data::DayTimeDef& time, int hour, int minute);
// Команда «Время суток»: поставить, пустить, остановить, скорость.
void applyTimeCommand(GameState& state, const data::DayTimeDef& time, const data::TimeCommand& command);
// Записать текущий час в переменную часа (если она задана и значение другое): новая игра, загрузка.
void syncHourVariable(GameState& state, const data::DayTimeDef& time);
// Час суток с долей (0–24): для кривой суток.
[[nodiscard]] double clockHour(const GameClock& clock, const data::DayTimeDef& time) noexcept;
// «19:05».
[[nodiscard]] std::string formatClock(const GameClock& clock);

} // namespace rccfrg::gameplay
