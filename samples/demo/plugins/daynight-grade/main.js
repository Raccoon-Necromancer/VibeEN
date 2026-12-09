// Плагин демо «Краски суток» (шаг M13e) — создан в редакторе «Плагины → Новый плагин…» (шаблон: plugin.json, main.js,
// rccfrg.d.ts, jsconfig.json, пример шейдера), затем пример заменён своими шейдерами.
//
// Фильтр мира daynight-grade.grade (shaders/grade.frag) красит мир по часам игры сверх кривой окружения: в шейдер
// приходит час (rccfrg.hour), а таблица цветов shaders/grade_lut.png (её рисует tools/make_demo_assets.py) говорит,
// каким становится серый цвет каждой яркости в этот час. Фильтр включается на картах под открытым небом (параметр
// «Карты») и плавно гаснет на остальных; «Сила» меняется в менеджере плагинов.
//
// Материал daynight-grade.shimmer (shaders/shimmer.frag) задаёт страница события в редакторе («Материал»): сундук в
// доме мерцает, пока закрыт. Разрешение shaders.
import { events, params, shaders, log } from "rccfrg";

const outdoor = new Set(String(params.maps).split(",").map((id) => id.trim()).filter((id) => id !== ""));

events.on("mapEnter", (mapId) => {
    if (outdoor.has(mapId)) {
        // Уже включён (переход между картами под небом) — параметры те же, фильтр не мигает.
        shaders.enable("daynight-grade.grade", { strength: params.strength }, 30);
    } else if (shaders.disable("daynight-grade.grade", 0)) {
        log(`карта ${mapId} — под крышей: краски суток выключены`);
    }
});
