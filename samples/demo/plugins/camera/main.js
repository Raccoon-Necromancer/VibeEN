// Плагин демо «Фотоаппарат» (шаг M16d, уровень API 7) — действие плагина и ввод.
//
// * Действие camera.snap («Снимок») объявлено в "actions" манифеста: клавиша P и кнопка «назад» геймпада по
//   умолчанию. Его видно в «Настройки → Управление» игры и в «Технологии → Управление» редактора — там его
//   переназначают, как встроенные.
// * Каждый шаг карты (событие frame) плагин спрашивает input.triggered("snap") — своё действие можно звать без
//   приставки — и делает снимок кадра screen.screenshot() (разрешение screen): PNG в папку screenshots/ данных
//   игрока, имя — в логе. Щелчок затвора — audio.playSound (разрешение audio).
// * Событие deviceChanged — в лог пишется, с какого устройства играют (клавиатура, геймпад, экранный геймпад).
import { audio, events, input, screen, log } from "rccfrg";

let shots = 0;

events.on("frame", () => {
    if (!input.triggered("snap")) {
        return;
    }
    screen.screenshot();
    audio.playSound("assets/audio/sounds/cursor.ogg", 90, 70);
    shots += 1;
    log(`снимок ${shots} (${input.lastDevice()})`);
});

events.on("deviceChanged", (info) => log("играют с устройства", info.device));

log("готов: действие camera.snap — клавиша P или кнопка «назад» геймпада");
