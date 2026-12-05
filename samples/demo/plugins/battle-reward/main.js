// Плагин демо «Награда за бой» — создан в редакторе «Плагины → Новый плагин…» (шаблон: plugin.json,
// main.js, rccfrg.d.ts, jsconfig.json), затем пример шаблона заменён хуком боя.
//
// Победа без потерь — никто в партии не выбывал — даёт золото сверх награды боя: параметр «Золото за
// победу без потерь» (в демо-проекте — 20, по умолчанию 10). Разрешения: battle (хук battleEnd) и
// inventory (золото). Зависит от «Болтовни» (requires в plugin.json) — пример проверки зависимостей:
// выключите «Болтовню» в панели «Плагины», и у «Награды» появится ошибка.
import { events, inventory, params, log } from "rccfrg";

events.on("battleEnd", (battle) => {
    if (battle.outcome !== "win") {
        return;
    }
    if (battle.partyKnockouts > 0) {
        log(`победа с потерями (выбывали ${battle.partyKnockouts} раз) — без бонуса`);
        return;
    }
    inventory.changeGold(params.bonusGold);
    log(`победа без потерь над группой ${battle.troopId}: +${params.bonusGold} золота сверх награды (${battle.gold})`);
});

log("готов: бонус за победу без потерь —", params.bonusGold, "золота");
