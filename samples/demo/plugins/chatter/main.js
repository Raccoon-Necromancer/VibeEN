// Плагин демо «Болтовня».
//
// * Команда chatter.phrase — случайная фраза (ключ строки "str:…", без повторов подряд).
//   Путница вызывает её командой события { "cmd": "plugin", "id": "chatter.phrase" }.
// * Счётчик шагов: событие frame приходит каждый логический шаг; когда клетка героя меняется
//   в пределах одной карты, переменная 5 увеличивается на 1.
import { commands, events, state, log } from "rccfrg";

const VAR_STEPS = 5;

const phrases = [
    "str:chatter.weather",
    "str:chatter.pond",
    "str:chatter.steps",
    "str:chatter.garden",
    "str:chatter.house",
];
let lastPhrase = -1;

commands.register("chatter.phrase", () => {
    let index = Math.floor(Math.random() * phrases.length);
    if (index === lastPhrase) {
        index = (index + 1) % phrases.length;
    }
    lastPhrase = index;
    return phrases[index];
});

let last = null;
events.on("frame", (frame) => {
    if (last !== null && last.mapId === frame.mapId && (last.x !== frame.playerX || last.y !== frame.playerY)) {
        state.setVariable(VAR_STEPS, state.getVariable(VAR_STEPS) + 1);
    }
    last = { mapId: frame.mapId, x: frame.playerX, y: frame.playerY };
});

events.on("mapEnter", (mapId) => log("герой на карте", mapId, "· шагов:", state.getVariable(VAR_STEPS)));

log("готов: команда chatter.phrase, счётчик шагов в переменной", VAR_STEPS);
