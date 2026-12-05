// Описание API плагинов Raccoon RPG Forge для автодополнения в редакторах кода (VS Code и др.) и
// TypeScript. Модуль "rccfrg" — API движка; у каждого плагина он свой: params и storage — этого
// плагина, а набор функций — уровня API, который написан в plugin.json ("api").
//
// Уровни API (docs/architecture/04-gameplay-scripting.md, «Уровни API плагинов»):
//   1 — M2c–M6b: commands, events (frame, mapEnter), state, storage, log;
//   2 — M6c: params, inventory, party, markup, события battleStart, battleEnd, damage, разрешения.
// Функция, которой не хватает разрешения из "permissions" манифеста, пишет ошибку в лог и
// возвращает undefined; игра идёт дальше.
// ID (переключатели, переменные, вещи, персонажи, состояния) — целое число от 1 до 9999 (actorId в party,
// кроме add и remove, — и 0: вся партия) или строка только из цифр 0–9 с таким значением ("6", "06": аргумент
// тега разметки, ключ из Object.keys(state.items())). Другое — RangeError, хотя в M6 (API 2) число из него
// делал JS_ToInt32: дробное число, NaN, строка с пробелом, знаком, точкой или показателем (" 6", "+6", "6.0",
// "6e0"), new String("6"), true, 6n, объект с valueOf.
// Группы API (state, inventory…) — объекты без прототипа: then, toJSON, toString, hasOwnProperty из
// Object.prototype у них нет; String(state) — TypeError. У функций API из Function.prototype — только
// call, apply, bind и toString. Так геттер, который другой плагин поставил в Object.prototype или
// Function.prototype, не получит саму группу или функцию API.
// Но встроенные объекты (Object.prototype, Array.prototype, Object.keys, Promise…) у всех плагинов общие,
// а функция API работает с разрешениями своего плагина, кто бы её ни вызвал. Группу или функцию API,
// положенную в обычный объект или массив либо переданную встроенной функции (for…of по массиву,
// Object.keys, возврат { state } из async-функции), получит плагин, который подменил эти встроенные.
// От такого плагина разрешения не защищают: подключайте плагины, которым доверяете.
// Error.prepareStackTrace и Error.stackTraceLimit не меняются (undefined и 10): присвоить — TypeError.
// Error.captureStackTrace с прокси — TypeError.
// DisposableStack и AsyncDisposableStack у плагинов нет: их dispose обходил лимит времени вызова.
// FinalizationRegistry нет тоже: его уборка шла бы в вызове другого плагина, от его имени.
// using и await using работают. Прерывание по лимиту времени в dispose, как и везде, не ловится try/catch:
// остальные переменные блока не освобождаются, вызов кончается.
// Лимит времени вызова проверяется между операциями: при вызове API — каждый раз, при входе в функцию и на шаге
// цикла — раз в сотню. Долгая встроенная операция — BigInt с сотнями тысяч цифр, replace или split огромной
// строки — сама не прерывается, и с ней на каждом шаге цикла вызов идёт после лимита ещё до сотни шагов, а
// toString и геттер stack ошибки, которые движок зовёт для лога, — ещё до сотни (раз за вызов): вызов может
// выйти за лимит на пару сотен таких операций. Задачи обещаний, не выполненные к лимиту, снимаются.
// Модуль, чьё выполнение прервал лимит, до перезапуска игры или горячей перезагрузки плагинов заново не
// выполняется: его import() — и каждый следующий import() того же файла — не завершается (ни then, ни catch), а
// ошибка — в логе один раз, у вызова, который импортировал модуль первым.
//
// Файл делает движок (engine/script/rccfrg.d.ts; английский — rccfrg.en.d.ts, объявления те же); редактор
// кладёт его в папку нового плагина.

declare module "rccfrg" {
    /** Где вызвана команда: карта и событие (0 — общее событие). */
    export interface CommandContext {
        mapId: string;
        eventId: number;
    }

    /** Команды событий «Команда плагина». @since API 1 */
    export const commands: {
        /**
         * Зарегистрировать команду. ID — "<id плагина>.<имя>", как в "commands" манифеста.
         * Строка из обработчика показывается сообщением (можно ключ "str:…").
         * @since API 1
         */
        register(id: string, handler: (args: Record<string, any>, context: CommandContext) => string | void): void;
    };

    export interface FrameInfo {
        frame: number;
        mapId: string;
        playerX: number;
        playerY: number;
    }

    export interface BattleStartInfo {
        troopId: number;
        canEscape: boolean;
        canLose: boolean;
    }

    export interface BattleEndInfo {
        troopId: number;
        outcome: "win" | "escape" | "lose";
        /** Раундов боя. */
        turns: number;
        /** Сколько раз персонажи партии выбывали. */
        partyKnockouts: number;
        exp: number;
        gold: number;
    }

    export interface DamageBattler {
        side: "party" | "enemy";
        index: number;
        /** Персонаж или враг базы данных. */
        id: number;
        name: string;
    }

    export interface DamageInfo {
        user: DamageBattler;
        target: DamageBattler;
        skill: number;
        item: number;
        type: "hp-damage" | "hp-recover" | "mp-damage" | "mp-recover";
        critical: boolean;
        /** Значение после формулы, стихий, крита, разброса и защиты (и прошлых обработчиков). */
        value: number;
    }

    /** События игры. @since API 1 */
    export const events: {
        /** Каждый логический шаг карты (60 в секунду). @since API 1 */
        on(name: "frame", handler: (frame: FrameInfo) => void): void;
        /** Герой вошёл на карту. @since API 1 */
        on(name: "mapEnter", handler: (mapId: string) => void): void;
        /** Начало боя. Разрешение battle. @since API 2 */
        on(name: "battleStart", handler: (battle: BattleStartInfo) => void): void;
        /** Конец боя: исход, награды, потери. Разрешение battle. @since API 2 */
        on(name: "battleEnd", handler: (battle: BattleEndInfo) => void): void;
        /**
         * Урон и лечение навыка по одной цели: верните новое значение (не меньше 0) или ничего.
         * Обработчики разных плагинов — по порядку загрузки. Разрешение battle. @since API 2
         */
        on(name: "damage", handler: (info: DamageInfo) => number | void): void;
    };

    export interface PartyMember {
        id: number;
        level: number;
        exp: number;
        hp: number;
        mp: number;
        /** ID состояний. */
        states: number[];
        /** Слот → ID надетой вещи. */
        equipment: Record<string, number>;
    }

    /** Состояние игры: чтение — всегда, запись переключателей и переменных — разрешение state. @since API 1 */
    export const state: {
        /** @since API 1 */
        getSwitch(id: number): boolean;
        /** Разрешение state. @since API 1 */
        setSwitch(id: number, value: boolean): void;
        /** @since API 1 */
        getVariable(id: number): number;
        /** Целое: дробное округляется к нулю. Разрешение state. @since API 1 */
        setVariable(id: number, value: number): void;
        /** @since API 1 */
        gold(): number;
        /** ID предмета → количество. @since API 1 */
        items(): Record<number, number>;
        /** @since API 1 */
        weapons(): Record<number, number>;
        /** @since API 1 */
        armors(): Record<number, number>;
        /** @since API 1 */
        accessories(): Record<number, number>;
        /** Партия по порядку. @since API 1 */
        party(): PartyMember[];
    };

    /** Свои данные плагина в сохранении (JSON-совместимые). Запись — разрешение storage. @since API 1 */
    export const storage: {
        /** @since API 1 */
        get(key: string): unknown;
        /** undefined — забыть. Разрешение storage. @since API 1 */
        set(key: string, value: unknown): void;
    };

    /** Строка в лог (консоль плейтеста в редакторе). @since API 1 */
    export function log(...values: unknown[]): void;

    /**
     * Параметры плагина: значения из проекта («Плагины» в редакторе), иначе "default" манифеста.
     * Только чтение. @since API 2
     */
    export const params: Readonly<Record<string, number | boolean | string>>;

    /** Золото и вещи. Разрешение inventory. @since API 2 */
    export const inventory: {
        /** Прибавить (убавить) золото. @since API 2 */
        changeGold(delta: number): void;
        /** Прибавить (убавить) вещи вида kind. @since API 2 */
        change(kind: "item" | "weapon" | "armor" | "accessory", id: number, delta: number): void;
    };

    /** Партия. actorId 0 — вся партия (где можно). Разрешение party. @since API 2 */
    export const party: {
        /** Ввести персонажа в партию; false — уже в партии или его нет. @since API 2 */
        add(actorId: number): boolean;
        /** Вывести из партии (уровень и снаряжение сохраняются). @since API 2 */
        remove(actorId: number): boolean;
        /** Изменить HP; без canKnockOut урон оставляет 1 HP. Выбывших не трогает. @since API 2 */
        changeHp(actorId: number, delta: number, canKnockOut?: boolean): void;
        /** @since API 2 */
        changeMp(actorId: number, delta: number): void;
        /** @since API 2 */
        addState(actorId: number, stateId: number): boolean;
        /** @since API 2 */
        removeState(actorId: number, stateId: number): boolean;
        /** @since API 2 */
        changeLevel(actorId: number, delta: number): void;
    };

    /** Теги разметки текста сообщений. @since API 2 */
    export const markup: {
        /** {p:name} или {p:name:arg} в тексте сообщения — то, что вернёт обработчик. @since API 2 */
        register(name: string, handler: (arg: string) => string | number): void;
    };
}

/** Код команды события «Код JavaScript» (автор игры): тот же API, всё разрешено. */
declare const rccfrg: typeof import("rccfrg");
