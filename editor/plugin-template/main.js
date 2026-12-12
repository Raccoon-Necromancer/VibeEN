// Плагин «{{name}}» ({{id}}).
//
// Описание API движка — rccfrg.d.ts рядом: редакторы кода (VS Code и другие) подсказывают функции по
// jsconfig.json. Параметры описаны в plugin.json ("params"), их значения задаются в редакторе игры:
// «Вид → Плагины» → «{{name}}». Что плагину можно менять — "permissions" в plugin.json.
import { commands, params, state, log } from "rccfrg";

// Команда события «{{name}}: Привет»: сообщение «Привет, мир!», счётчик вызовов — в переменной.
commands.register("{{id}}.hello", (args) => {
    state.setVariable(args.counter, state.getVariable(args.counter) + 1);
    return `${params.greeting}, ${args.who}!`;
});

log("загружен: команда {{id}}.hello");
