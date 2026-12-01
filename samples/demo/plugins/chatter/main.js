// Плагин демо «Болтовня» (манифест версии 2, уровень API 2).
//
// * Команда chatter.phrase — случайная фраза на тему из аргумента «Тема» (ключ строки "str:…"); с
//   параметром «Без повторов подряд» одна фраза не звучит дважды подряд. Путница вызывает её
//   командой события «Болтовня: Фраза» (форма — по описанию в plugin.json).
// * Счётчик шагов: событие frame приходит каждый логический шаг; когда клетка героя меняется в
//   пределах одной карты, переменная из параметра «Переменная шагов» растёт на 1 (разрешение state).
// * Тег {p:steps} в сообщениях — «123 шага» с правильным окончанием.
import { commands, events, markup, params, state, log } from "rccfrg";

const phrases = {
    weather: ["str:chatter.weather", "str:chatter.weather.2"],
    pond: ["str:chatter.pond", "str:chatter.pond.2"],
    garden: ["str:chatter.garden", "str:chatter.garden.2"],
    house: ["str:chatter.house", "str:chatter.house.2"],
};
phrases.any = [...phrases.weather, ...phrases.pond, ...phrases.garden, ...phrases.house, "str:chatter.steps"];

let lastPhrase = null;

commands.register("chatter.phrase", (args) => {
    const list = phrases[args.topic] ?? phrases.any;
    let phrase = list[Math.floor(Math.random() * list.length)];
    if (params.noRepeat && phrase === lastPhrase && list.length > 1) {
        phrase = list[(list.indexOf(phrase) + 1) % list.length];
    }
    lastPhrase = phrase;
    return phrase;
});

// «1 шаг», «2 шага», «5 шагов», «21 шаг», «112 шагов».
function stepsText(n) {
    const tens = n % 100;
    const ones = n % 10;
    const word = tens >= 11 && tens <= 14 ? "шагов" : ones === 1 ? "шаг" : ones >= 2 && ones <= 4 ? "шага" : "шагов";
    return `${n} ${word}`;
}

markup.register("steps", () => stepsText(state.getVariable(params.stepsVariable)));

let last = null;
events.on("frame", (frame) => {
    if (last !== null && last.mapId === frame.mapId && (last.x !== frame.playerX || last.y !== frame.playerY)) {
        state.setVariable(params.stepsVariable, state.getVariable(params.stepsVariable) + 1);
    }
    last = { mapId: frame.mapId, x: frame.playerX, y: frame.playerY };
});

events.on("mapEnter", (mapId) => log("герой на карте", mapId, "·", stepsText(state.getVariable(params.stepsVariable))));

log("готов: команда chatter.phrase, тег {p:steps}, шаги — в переменной", params.stepsVariable);
