// Плагин демо «Награда за бой» — создан в редакторе «Плагины → Новый плагин…» (шаблон: plugin.json,
// main.js, rccfrg.d.ts, jsconfig.json), затем пример шаблона заменён хуком боя.
//
// Победа без потерь — никто в партии не выбывал — даёт золото сверх награды боя: параметр «Золото за
// победу без потерь» (в демо-проекте — 20, по умолчанию 10). Разрешения: battle (хук battleEnd) и
// inventory (золото). Зависит от «Болтовни» (requires в plugin.json) — пример проверки зависимостей:
// выключите «Болтовню» в панели «Плагины», и у «Награды» появится ошибка.
//
// С API 3 (шаг M12e) — событие шины enemyKilled: каждый побеждённый враг прибавляет 1 к переменной
// «Побеждено врагов» (параметр, в демо — переменная 7 enemies_defeated); её называет Летописец на лугу.
// Разрешение state (запись переменной).
//
// С API 4 (шаг M13a) — эффекты экрана: победа без потерь отмечается золотой вспышкой и пыльцой (эффект частиц 2
// «Пыльца») над героем — их видно, когда бой закрылся и карта пошла дальше. Разрешение screen.
import { events, inventory, params, particles, screen, state, log } from "rccfrg";

events.on("enemyKilled", (enemy) => {
    const total = state.getVariable(params.defeatedVariable) + 1;
    state.setVariable(params.defeatedVariable, total);
    log(`враг ${enemy.enemyId} побеждён (группа ${enemy.troopId}) — всего ${total}`);
});

events.on("battleEnd", (battle) => {
    if (battle.outcome !== "win") {
        return;
    }
    if (battle.partyKnockouts > 0) {
        log(`победа с потерями (выбывали ${battle.partyKnockouts} раз) — без бонуса`);
        return;
    }
    inventory.changeGold(params.bonusGold);
    screen.flash("#ffd84a", 120, 40);
    particles.play(2, "player");
    log(`победа без потерь над группой ${battle.troopId}: +${params.bonusGold} золота сверх награды (${battle.gold})`);
});

log("готов: бонус за победу без потерь —", params.bonusGold, "золота");
