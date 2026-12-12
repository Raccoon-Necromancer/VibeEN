// Описание API плагинов Raccoon RPG Forge для автодополнения в редакторах кода (VS Code и др.) и
// TypeScript. Модуль "rccfrg" — API движка; у каждого плагина он свой: params и storage — этого
// плагина, а набор функций — уровня API, который написан в plugin.json ("api").
//
// Уровни API (docs/architecture/04-gameplay-scripting.md, «Уровни API плагинов»):
//   1 — M2c–M6b: commands, events (frame, mapEnter), state, storage, log;
//   2 — M6c: params, inventory, party, markup, события battleStart, battleEnd, damage, разрешения;
//   3 — M12e: события движка на шине (enemyKilled, itemGained, goldChanged…), свои события events.emit,
//       settings;
//   4 — M13: эффекты экрана screen (тон, вспышка, размытие и волна), частицы particles, погода weather,
//       событие weatherChanged, разрешение screen; камера (screen.scroll, follow, zoom, shake); часы игры time,
//       события hourChanged и dayChanged, свет lights (M13d); шейдеры плагинов shaders, разрешение shaders (M13e);
//   5 — M14b: выключатели возможностей features (enabled, list), поле манифеста "features";
//   6 — M15: звук audio (музыка, фон, джинглы, звуки), разрешение audio, события musicChanged и jingleEnded;
//   7 — M16: ввод input (действия — встроенные и свои из поля манифеста "actions", долгое нажатие, последнее
//       устройство), события deviceChanged и textEntered, снимок кадра screen.screenshot; возможность inputRecording;
//       вибрация input.rumble, разрешение input (M16e).
// Функции возможности, выключенной в проекте (частицы, погода, эффекты экрана, свет, часы, шейдеры), у плагина
// любого уровня ничего не делают и возвращают undefined; предупреждение — в логе, один раз на функцию.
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

    /** Персонаж партии получил урон в бою (событие actorDamaged). @since API 3 */
    export interface ActorDamagedInfo {
        actorId: number;
        value: number;
        mp: boolean;
        critical: boolean;
        hp: number;
    }

    /** Вещей стало больше (событие itemGained). @since API 3 */
    export interface ItemGainedInfo {
        kind: "item" | "weapon" | "armor" | "accessory";
        id: number;
        count: number;
        total: number;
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
        /** Герой уходит с карты переходом. @since API 3 */
        on(name: "mapLeft", handler: (info: { mapId: string; target: string }) => void): void;
        /** Враг побеждён в бою (index — номер в группе). Разрешение battle. @since API 3 */
        on(name: "enemyKilled", handler: (info: { enemyId: number; index: number; troopId: number }) => void): void;
        /** Персонаж партии получил урон в бою (после damage); hp — HP после урона. Разрешение battle. @since API 3 */
        on(name: "actorDamaged", handler: (info: ActorDamagedInfo) => void): void;
        /** Вещей в инвентаре стало больше: count — сколько прибавилось, total — сколько теперь. @since API 3 */
        on(name: "itemGained", handler: (info: ItemGainedInfo) => void): void;
        /** Золото изменилось. @since API 3 */
        on(name: "goldChanged", handler: (info: { gold: number; delta: number }) => void): void;
        /** Переключатель изменился. @since API 3 */
        on(name: "switchChanged", handler: (info: { id: number; value: boolean }) => void): void;
        /** Переменная изменилась. @since API 3 */
        on(name: "variableChanged", handler: (info: { id: number; value: number }) => void): void;
        /** Игрок изменил настройки: settings — уже новые значения. @since API 3 */
        on(name: "settingsChanged", handler: (info: {}) => void): void;
        /** Игра сохранена (слот 0 — автосохранение). @since API 3 */
        on(name: "gameSaved", handler: (info: { slot: number }) => void): void;
        /** Сохранение загружено. @since API 3 */
        on(name: "gameLoaded", handler: (info: { slot: number }) => void): void;
        /** Файл ресурса изменился на диске и перечитан (игра из папки). @since API 3 */
        on(name: "resourceReloaded", handler: (info: { type: string; path: string; version: number }) => void): void;
        /** Размер окна изменился (физические пиксели). @since API 3 */
        on(name: "windowResized", handler: (info: { width: number; height: number }) => void): void;
        /**
         * Погода изменилась: команда «Погода», плагин, вход на карту с другой погодой, загрузка. frames — за
         * сколько шагов (0 — сразу). @since API 4
         */
        on(name: "weatherChanged", handler: (info: Weather & { frames: number }) => void): void;
        /**
         * Пошёл новый час игровых часов (время суток, M13d): ход часов, команда «Время суток», time.set. day —
         * номер дня. @since API 4
         */
        on(name: "hourChanged", handler: (info: { hour: number; day: number }) => void): void;
        /** Начался новый день игровых часов. @since API 4 */
        on(name: "dayChanged", handler: (info: { day: number }) => void): void;
        /**
         * Сменилась музыка (команда, карта, бой, плагин): файл от корня проекта (пусто — тишина), громкость 0–1,
         * высота 0,5–1,5 и панорама −1…1. Разрешение audio. @since API 6
         */
        on(name: "musicChanged", handler: (info: { path: string; volume: number; pitch: number; pan: number }) => void): void;
        /** Джингл доиграл (или его сменил другой). Разрешение audio. @since API 6 */
        on(name: "jingleEnded", handler: (info: { path: string }) => void): void;
        /**
         * Сменилось последнее устройство: "keyboard", "gamepad" или "touch" (экранный геймпад) — на шаге игры, где
         * игрок взялся за другое устройство. @since API 7
         */
        on(name: "deviceChanged", handler: (info: { device: "keyboard" | "gamepad" | "touch" }) => void): void;
        /**
         * Игрок ввёл имя на экране «Ввод имени» (команда события) и нажал «Готово»: персонаж и имя. @since API 7
         */
        on(name: "textEntered", handler: (info: { actorId: number; text: string }) => void): void;
        /**
         * Своё событие плагина: имя с точкой, "<ID плагина>.<имя>" (events.emit). Обработчик получает копию
         * значения. @since API 3
         */
        on(name: `${string}.${string}`, handler: (value: unknown) => void): void;
        /**
         * Своё событие для других плагинов (и своих обработчиков): имя — "<ID этого плагина>.<имя>", значение —
         * то, что переживает JSON.stringify. Обработчики вызываются в конце кадра. @since API 3
         */
        emit(name: string, value?: unknown): void;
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

    /**
     * Настройки игрока (меню «Настройки»), только чтение: каждое чтение — текущее значение. uiScale — число или
     * "auto". Изменение — событие settingsChanged. @since API 3
     */
    export const settings: Readonly<{
        masterVolume: number;
        musicVolume: number;
        soundVolume: number;
        alwaysDash: boolean;
        uiScale: number | "auto";
        showDebug: boolean;
        battleSpeed: number;
        autoBattle: boolean;
        virtualGamepad: Readonly<{ size: number; transparency: number }>;
        /** Качество эффектов (с M13): частицы и размытие; "auto" — по устройству. */
        effectsQuality: "auto" | "high" | "medium" | "low";
    }>;

    /** Теги разметки текста сообщений. @since API 2 */
    export const markup: {
        /** {p:name} или {p:name:arg} в тексте сообщения — то, что вернёт обработчик. @since API 2 */
        register(name: string, handler: (arg: string) => string | number): void;
    };

    /**
     * Эффекты экрана и камера на текущей карте — как команды событий «Тон экрана», «Вспышка экрана», «Эффект
     * экрана», «Прокрутка карты», «Камера», «Масштаб камеры», «Тряска экрана» (не ждут конца). Шаги — логические, 60 в секунду. Числа вне пределов — к ближайшему пределу. Карты нет
     * (титул) — ничего. Разрешение screen. @since API 4
     */
    export const screen: {
        /**
         * Тон мира: прибавка к каналам −255…255 и серость 0…255, плавно за frames шагов (по умолчанию 60; 0 —
         * сразу). screen.tint(0, 0, 0) — обычный цвет. @since API 4
         */
        tint(red: number, green: number, blue: number, gray?: number, frames?: number): void;
        /** Вспышка цвета "#rrggbb" с непрозрачностью strength 0…255 (170), гаснет за frames шагов (30). @since API 4 */
        flash(color: string, strength?: number, frames?: number): void;
        /**
         * Эффект мира: "blur" — размытие, "wave" — волна по строкам; сила 0…32 пикселей (0 — снять), плавно за
         * frames шагов (60). @since API 4
         */
        effect(kind: "blur" | "wave", strength: number, frames?: number): void;
        /**
         * Прокрутка карты — сдвиг камеры от цели, как команда «Прокрутка карты»: ещё на distance клеток (5) в
         * сторону direction; "back" — обратно к цели; { x, y } — клетка в середину экрана. speed 1–6 (4) — как
         * скорость персонажей. @since API 4
         */
        scroll(direction: "left" | "right" | "up" | "down", distance?: number, speed?: number): void;
        scroll(direction: "back", speed?: number): void;
        scroll(cell: { x: number; y: number }, speed?: number): void;
        /**
         * За кем следует камера: "player" (по умолчанию), событие карты по ID; "stay" — стоит, где сейчас.
         * @since API 4
         */
        follow(target?: "player" | "stay" | number): void;
        /** Масштаб камеры 0,5–4 (1 — обычный), плавно за frames шагов (60; 0 — сразу). @since API 4 */
        zoom(zoom: number, frames?: number): void;
        /** Тряска экрана по горизонтали: сила и скорость 1–9 (5), frames шагов (60; 0 — снять). @since API 4 */
        shake(power?: number, speed?: number, frames?: number): void;
        /**
         * Снимок кадра (с окнами) в PNG — в папку screenshots/ данных игрока (user://screenshots/), имя — в логе.
         * Пишется после отрисовки кадра. Работает и без карты. @since API 7
         */
        screenshot(): void;
    };

    /** Где эффект частиц: "player" — герой, число — событие карты по ID, { x, y } — клетка карты. */
    export type ParticleTarget = "player" | number | { x: number; y: number };

    /** Эффекты частиц (data/database/particles.json) на текущей карте. Разрешение screen. @since API 4 */
    export const particles: {
        /**
         * Запустить эффект effectId у цели where (по умолчанию — герой). loop — пока не снят (particles.stop),
         * иначе — на длительность эффекта (без неё — секунду). false — нет эффекта, цели или карты. @since API 4
         */
        play(effectId: number, where?: ParticleTarget, loop?: boolean): boolean;
        /** Снять эффект effectId (0 или без него — все) у цели where (по умолчанию — герой). @since API 4 */
        stop(effectId?: number, where?: ParticleTarget): boolean;
    };

    /** Вид погоды: без погоды, дождь, гроза, снег, эффект частиц с флажком «на весь экран». */
    export type WeatherKind = "none" | "rain" | "storm" | "snow" | "effect";
    /** Погода: вид, сила 1–9 и эффект частиц (у "effect"). */
    export interface Weather {
        kind: WeatherKind;
        power: number;
        effect: number;
    }

    /**
     * Погода на картах — как команда события «Погода» (не ждёт конца). Действует до перехода на другую карту: там
     * погода — её собственная. @since API 4
     */
    export const weather: {
        /**
         * Погода kind силой power 1–9 (5), плавно за frames шагов (60; 0 — сразу); у "effect" — effectId эффекта
         * частиц с флажком «на весь экран». Карты нет — ничего. Разрешение screen. @since API 4
         */
        set(kind: WeatherKind, power?: number, frames?: number, effectId?: number): void;
        /** Погода сейчас (к которой идёт смена); карты нет — "none". @since API 4 */
        current(): Weather;
    };

    /**
     * Часы игры (время суток, M13d): идут на карте, стоят в меню, бою и пока открыто сообщение. Ход — настройка
     * «Системы» «длина суток». @since API 4
     */
    export const time: {
        /** Час 0–23. @since API 4 */
        hour(): number;
        /** Минута часа 0–59. @since API 4 */
        minute(): number;
        /** День игры, с 1. @since API 4 */
        day(): number;
        /**
         * Поставить часы на hour:minute (0–23, 0–59; вне пределов — к ближайшему), как команда «Время суток»: раньше
         * нынешнего — это уже следующий день. Разрешение state. @since API 4
         */
        set(hour: number, minute?: number): void;
        /** Пустить (по умолчанию) или остановить часы. Разрешение state. @since API 4 */
        run(on?: boolean): void;
    };

    /** Свет: поля — как у света страницы события; поля, которых нет, — по умолчанию. */
    export interface Light {
        /** Радиус 8–1024 лп (144). */
        radius?: number;
        /** Цвет "#rrggbb" ("#ffd890"). */
        color?: string;
        /** Яркость 0–2 (1). */
        intensity?: number;
        /** Мерцание 0–1 (0). */
        flicker?: number;
        /** Сдвиг от середины клетки, лп (0). */
        offsetX?: number;
        offsetY?: number;
    }

    /**
     * Свет плагинов на текущей карте (M13d): виден на картах с освещением («улица», «помещение»), живёт до ухода с
     * карты. Разрешение screen. @since API 4
     */
    export const lights: {
        /**
         * Свет в клетке { x, y } карты (дробные — между клетками). ID — для lights.remove; 0 — карты нет или
         * источников плагинов уже 256. Неверное поле — RangeError. @since API 4
         */
        add(cell: { x: number; y: number }, light?: Light): number;
        /** Снять свет плагина; false — такого нет. @since API 4 */
        remove(id: number): boolean;
    };

    /** Значение параметра шейдера: число (в шейдере — params[i].x) или цвет "#rrggbb[aa]" (params[i] — RGBA 0–1). */
    export type ShaderValue = number | string;

    /**
     * Шейдеры плагинов (M13e): объявляются в манифесте версии 3 ("shaders"), редактор компилирует их в .spv. ID —
     * "<ID плагина>.<имя>". Фильтры ("kind": "filter") встают в кадр после фильтров движка по порядку плагинов —
     * мир ("target": "world") или весь кадр с окнами ("screen"); они переживают переход и лежат в сохранении.
     * Материал ("material") рисует кадр героя или события. Параметры, которых нет в объекте, — по умолчанию
     * манифеста. Без карты (титул, бой) функции ничего не делают и возвращают false. Разрешение shaders.
     *
     * Шейдер пишет одну функцию — vec4 effect(vec2 uv): uv — точка исходника (сцены или кадра персонажа), цвет
     * исходника — texture(rccfrg_source, uv). Блок кадра rccfrg: time (секунды), hour (0–24), fade (доля эффекта),
     * ambient (окружение), sunDirection и sunHeight (солнце: на экране и высота 0–1), targetSize, texelSize,
     * params[8]; свои картинки — rccfrg_texture0 и rccfrg_texture1; у фильтра — rccfrg_screenUv (0–1 по экрану),
     * у материала — rccfrg_color (цвет спрайта). Пример — shaders/example.frag шаблона плагина. @since API 4
     */
    export const shaders: {
        /**
         * Включить фильтр с параметрами; появляется за frames шагов (30; 60 — секунда). Уже включён — параметры
         * меняются плавно. false — карты нет или такого фильтра нет (в логе). @since API 4
         */
        enable(id: string, params?: { [param: string]: ShaderValue }, frames?: number): boolean;
        /** Выключить фильтр: гаснет за frames шагов (30). false — не включён. @since API 4 */
        disable(id: string, frames?: number): boolean;
        /** Параметр включённого фильтра — к value за frames шагов (0 — сразу). false — не включён. @since API 4 */
        set(id: string, param: string, value: ShaderValue, frames?: number): boolean;
        /**
         * Материал героя ("player") или события по ID на текущей карте; id null — снять (у события — снова материал
         * страницы). Материал героя переживает переход, события — до ухода с карты; оба — в сохранении. false —
         * карты или события нет. @since API 4
         */
        material(target: "player" | number, id: string | null, params?: { [param: string]: ShaderValue }): boolean;
    };

    /** Возможность движка в списке features.list(). */
    export interface Feature {
        /** ID — ключ объекта "features" файла проекта: "battle", "weather", "particles"… */
        id: string;
        /** Окно редактора, в разделе «Возможности» которого её выключатель. */
        area: "gameplay" | "technology" | "graphics";
        /** Включена (и та, без которой она не работает: встречи без боя — выключены). */
        enabled: boolean;
    }

    /**
     * Выключатели возможностей проекта (M14b): автор игры выключает ненужное в окнах «Геймплей», «Технологии» и
     * «Графика» редактора. Без разрешения. Возможности, без которых плагин не работает, пишутся в манифест —
     * "features": ["weather"]: выключена — «Проверка» и окно «Плагины» предупреждают. @since API 5
     */
    export const features: {
        /** Включена ли возможность по ID; неизвестный ID — false. @since API 5 */
        enabled(id: string): boolean;
        /** Все возможности движка по порядку разделов. @since API 5 */
        list(): Feature[];
    };

    /** Звук: файл от корня проекта, громкость 0–100, высота 50–150 (у звуков — до 200), панорама −100…100. */
    export interface Sound {
        file: string;
        volume: number;
        pitch: number;
        pan: number;
    }

    /** Эффект шины (M15c): ID пресета и доля 0–100. */
    export interface Effect {
        preset: string;
        share: number;
    }

    /**
     * Звук игры (M15a) — как команды событий «Музыка», «Фон», «Джингл» и другие. Файл — путь от корня проекта
     * ("assets/audio/music/meadow.ogg"); громкость — проценты 0–100 (100), высота — 50–150 % (100; у музыки и фона
     * меняет и скорость), панорама — −100 (слева) … 100 (справа) (0), переход — шаги (60 — секунда). Разрешение
     * audio, кроме current. @since API 6
     */
    export const audio: {
        /** Музыка; пустой файл — затихает. Тот же файл не начинается заново. @since API 6 */
        playMusic(file: string, volume?: number, pitch?: number, pan?: number, fade?: number): void;
        /** Музыка затихает за fade шагов (60). @since API 6 */
        fadeMusic(fade?: number): void;
        /** Запомнить музыку, которая звучит, и место в ней (одна на игру, в сохранении). @since API 6 */
        saveMusic(): void;
        /** Вернуть запомненную музыку с того же места; не запоминали — ничего. @since API 6 */
        restoreMusic(fade?: number): void;
        /**
         * Фон на дорожке track 1–4 (по кругу, независимо от музыки); пустой файл — дорожка затихает. До перехода на
         * карту со своим фоном. @since API 6
         */
        playAmbience(track: number, file: string, volume?: number, pitch?: number, pan?: number, fade?: number): void;
        /** Дорожка фона затихает; track 0 или без него — все. @since API 6 */
        stopAmbience(track?: number, fade?: number): void;
        /**
         * Джингл: музыка стоит до его конца и продолжается с того же места (duck — только приглушается), фон тише.
         * @since API 6
         */
        playJingle(file: string, volume?: number, pitch?: number, pan?: number, duck?: boolean): void;
        /** Звук мира (высота 50–200). @since API 6 */
        playSound(file: string, volume?: number, pitch?: number, pan?: number): void;
        /**
         * Звук мира с позицией (M15b): из клетки героя ("player"), события (ID) или клетки ({ x, y }) — громкость
         * падает до нуля на радиусе в клетках (8), панорама — по горизонтали от центра камеры. Не на карте или
         * позиционный звук выключен — звук без позиции. @since API 6
         */
        playSoundAt(file: string, at: "player" | number | { x: number; y: number }, radius?: number, volume?: number,
                    pitch?: number): void;
        /** Оборвать звуки; музыка, фон и джингл звучат дальше. @since API 6 */
        stopSounds(): void;
        /**
         * Эффект звука (M15c): на шинах мира ("all" — музыка, фон и звуки мира, или одна), пресет — ID стандартного
         * ("room", "hall", "cave", "underwater", "radio", "distance") или своего из «Технологии → Звук → Эффекты», ""
         * — снять; доля 0–100 (100); смена — за frames шагов (60). До перехода на другую карту. Возможность «Эффекты
         * звука» выключена — ничего. @since API 6
         */
        setEffect(bus: "all" | "music" | "ambience" | "world", preset: string, share?: number, frames?: number): void;
        /**
         * Что звучит: музыка, 4 дорожки фона (молчит — пустой file), идёт ли джингл, эффекты шин (без эффекта — пустой
         * preset). Без разрешения. @since API 6
         */
        current(): {
            music: Sound;
            ambience: Sound[];
            jingle: boolean;
            effects: { music: Effect; ambience: Effect; world: Effect };
        };
    };

    /**
     * Ввод (M16d): действия шага — те же, что видит игра (по раскладке игрока; при воспроизведении записи — из
     * записи). Действие — ID встроенного: "up", "down", "left", "right", "ok", "cancel", "menu", "dash", "pageUp",
     * "pageDown" — или действия плагина из поля "actions" манифеста: "camera.snap" (своё можно и без приставки:
     * "snap"). Неизвестное — RangeError. Без разрешения, кроме rumble (разрешение input). @since API 7
     */
    export const input: {
        /** Действие нажато (держат) в этом шаге. @since API 7 */
        pressed(action: string): boolean;
        /** Действие нажато в этом шаге — один шаг на нажатие. @since API 7 */
        triggered(action: string): boolean;
        /**
         * Удержание действия дошло до порога долгого нажатия (0,5 с; «Технологии → Управление») — один шаг на
         * нажатие. @since API 7
         */
        longPressed(action: string): boolean;
        /** Последнее устройство: клавиатура, геймпад или экранный геймпад ("touch"). @since API 7 */
        lastDevice(): "keyboard" | "gamepad" | "touch";
        /**
         * Вибрация, как команда «Вибрация» (M16e): сила 1–100 % (по умолчанию 60), время в шагах 1–600 (20). Трясётся
         * геймпад, а когда играют экранным геймпадом — телефон; выключенная в настройках игрока — ничего. Не ждёт.
         * Разрешение input. @since API 7
         */
        rumble(power?: number, steps?: number): void;
    };
}

/** Код команды события «Код JavaScript» (автор игры): тот же API, всё разрешено. */
declare const rccfrg: typeof import("rccfrg");
