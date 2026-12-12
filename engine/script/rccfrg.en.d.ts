// Raccoon RPG Forge plugin API declarations for autocompletion in code editors (VS Code and others) and
// TypeScript. The "rccfrg" module is the engine API; every plugin gets its own: params and storage belong
// to this plugin, and the set of functions follows the API level written in plugin.json ("api").
//
// API levels (docs/architecture/04-gameplay-scripting.md, "Plugin API levels"):
//   1 — M2c–M6b: commands, events (frame, mapEnter), state, storage, log;
//   2 — M6c: params, inventory, party, markup, events battleStart, battleEnd, damage, permissions;
//   3 — M12e: engine events on the event bus (enemyKilled, itemGained, goldChanged…), own events
//       events.emit, settings;
//   4 — M13: screen effects screen (tint, flash, blur and wave), particles, weather, the weatherChanged event,
//       the screen permission; the camera (screen.scroll, follow, zoom, shake); the game clock time, the
//       hourChanged and dayChanged events, lights (M13d); plugin shaders, the shaders permission (M13e);
//   5 — M14b: feature switches features (enabled, list), the "features" manifest field;
//   6 — M15: sound audio (music, ambience, jingles, sounds), the audio permission, events musicChanged and jingleEnded;
//   7 — M16: input (actions — built-in ones and the plugin's own from the manifest field "actions", long press, the
//       last device), the deviceChanged and textEntered events, frame screenshot screen.screenshot; the inputRecording
//       feature; vibration input.rumble, the input permission (M16e).
// Functions of a feature switched off in the project (particles, weather, screen effects, lights, the clock, shaders)
// do nothing and return undefined for a plugin of any level; a warning goes to the log once per function.
// A function that lacks a permission from the manifest's "permissions" writes an error to the log and
// returns undefined; the game goes on.
// IDs (switches, variables, items, actors, states) are an integer from 1 to 9999 (actorId in party,
// except add and remove, may also be 0: the whole party) or a string of digits 0–9 only with that value ("6",
// "06": a markup tag argument, a key from Object.keys(state.items())). Anything else is a RangeError, although
// in M6 (API 2) JS_ToInt32 made a number out of it: a fraction, NaN, a string with a space, sign, dot or
// exponent (" 6", "+6", "6.0", "6e0"), new String("6"), true, 6n, an object with valueOf.
// API groups (state, inventory…) are objects without a prototype: they have no then, toJSON, toString,
// hasOwnProperty from Object.prototype; String(state) is a TypeError. API functions keep only call, apply,
// bind and toString from Function.prototype. This way a getter that another plugin put on Object.prototype
// or Function.prototype does not get the API group or function itself.
// But built-in objects (Object.prototype, Array.prototype, Object.keys, Promise…) are shared by all plugins,
// and an API function works with the permissions of its own plugin, whoever calls it. An API group or
// function put into a plain object or array or passed to a built-in function (for…of over an array,
// Object.keys, returning { state } from an async function) can be taken by a plugin that replaced those
// built-ins. Permissions do not protect against such a plugin: enable only plugins you trust.
// Error.prepareStackTrace and Error.stackTraceLimit do not change (undefined and 10): assigning is a TypeError.
// Error.captureStackTrace with a proxy is a TypeError.
// Plugins have no DisposableStack and AsyncDisposableStack: their dispose bypassed the call time limit.
// No FinalizationRegistry either: its cleanup would run inside another plugin's call, on its behalf.
// using and await using work. Interruption by the time limit in dispose, as everywhere, is not caught by
// try/catch: the other variables of the block are not disposed, the call ends.
// The call time limit is checked between operations: on an API call — every time, on entering a function and
// on a loop step — once per hundred. A long built-in operation — a BigInt with hundreds of thousands of digits,
// replace or split of a huge string — is not interrupted itself, and with it on every loop step the call goes
// on after the limit for up to a hundred more steps, and the error's toString and stack getter, which the
// engine calls for the log, for up to a hundred more (once per call): a call may exceed the limit by a couple
// of hundred such operations. Promise jobs not done by the limit are dropped.
// A module whose evaluation was interrupted by the limit is not evaluated again until the game restarts or
// plugins are hot-reloaded: its import() — and every later import() of the same file — never settles (neither
// then nor catch), and the error is in the log once, at the call that imported the module first.
//
// The file is made by the engine (engine/script/rccfrg.en.d.ts, English; the Russian one is rccfrg.d.ts);
// the editor puts it into a new plugin's folder as rccfrg.d.ts.

declare module "rccfrg" {
    /** Where the command was called: map and event (0 — a common event). */
    export interface CommandContext {
        mapId: string;
        eventId: number;
    }

    /** Event commands "Plugin Command". @since API 1 */
    export const commands: {
        /**
         * Register a command. ID is "<plugin id>.<name>", as in the manifest's "commands".
         * A string returned by the handler is shown as a message (a "str:…" key works too).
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
        /** Battle rounds. */
        turns: number;
        /** How many times party members were knocked out. */
        partyKnockouts: number;
        exp: number;
        gold: number;
    }

    export interface DamageBattler {
        side: "party" | "enemy";
        index: number;
        /** Database actor or enemy. */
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
        /** Value after the formula, elements, critical hit, variance and guard (and earlier handlers). */
        value: number;
    }

    /** A party member took damage in battle (the actorDamaged event). @since API 3 */
    export interface ActorDamagedInfo {
        actorId: number;
        value: number;
        mp: boolean;
        critical: boolean;
        hp: number;
    }

    /** The inventory got more of something (the itemGained event). @since API 3 */
    export interface ItemGainedInfo {
        kind: "item" | "weapon" | "armor" | "accessory";
        id: number;
        count: number;
        total: number;
    }

    /** Game events. @since API 1 */
    export const events: {
        /** Every logic tick of the map (60 per second). @since API 1 */
        on(name: "frame", handler: (frame: FrameInfo) => void): void;
        /** The player entered a map. @since API 1 */
        on(name: "mapEnter", handler: (mapId: string) => void): void;
        /** Battle start. Permission battle. @since API 2 */
        on(name: "battleStart", handler: (battle: BattleStartInfo) => void): void;
        /** Battle end: outcome, rewards, losses. Permission battle. @since API 2 */
        on(name: "battleEnd", handler: (battle: BattleEndInfo) => void): void;
        /**
         * Damage and healing of a skill on one target: return the new value (at least 0) or nothing.
         * Handlers of different plugins run in load order. Permission battle. @since API 2
         */
        on(name: "damage", handler: (info: DamageInfo) => number | void): void;
        /** The player leaves the map through a transfer. @since API 3 */
        on(name: "mapLeft", handler: (info: { mapId: string; target: string }) => void): void;
        /** An enemy was defeated in battle (index — its place in the troop). Permission battle. @since API 3 */
        on(name: "enemyKilled", handler: (info: { enemyId: number; index: number; troopId: number }) => void): void;
        /** A party member took damage in battle (after damage); hp — HP after it. Permission battle. @since API 3 */
        on(name: "actorDamaged", handler: (info: ActorDamagedInfo) => void): void;
        /** The inventory got more of something: count — how many were added, total — how many now. @since API 3 */
        on(name: "itemGained", handler: (info: ItemGainedInfo) => void): void;
        /** Gold changed. @since API 3 */
        on(name: "goldChanged", handler: (info: { gold: number; delta: number }) => void): void;
        /** A switch changed. @since API 3 */
        on(name: "switchChanged", handler: (info: { id: number; value: boolean }) => void): void;
        /** A variable changed. @since API 3 */
        on(name: "variableChanged", handler: (info: { id: number; value: number }) => void): void;
        /** The player changed the settings: settings already holds the new values. @since API 3 */
        on(name: "settingsChanged", handler: (info: {}) => void): void;
        /** The game was saved (slot 0 — autosave). @since API 3 */
        on(name: "gameSaved", handler: (info: { slot: number }) => void): void;
        /** A save was loaded. @since API 3 */
        on(name: "gameLoaded", handler: (info: { slot: number }) => void): void;
        /** A resource file changed on disk and was reread (game from a folder). @since API 3 */
        on(name: "resourceReloaded", handler: (info: { type: string; path: string; version: number }) => void): void;
        /** The window size changed (physical pixels). @since API 3 */
        on(name: "windowResized", handler: (info: { width: number; height: number }) => void): void;
        /**
         * The weather changed: the Weather command, a plugin, entering a map with other weather, a load. frames —
         * over how many steps (0 — at once). @since API 4
         */
        on(name: "weatherChanged", handler: (info: Weather & { frames: number }) => void): void;
        /**
         * A new hour began on the game clock (time of day, M13d): the clock running, the Time of Day command,
         * time.set. day — the day number. @since API 4
         */
        on(name: "hourChanged", handler: (info: { hour: number; day: number }) => void): void;
        /** A new day began on the game clock. @since API 4 */
        on(name: "dayChanged", handler: (info: { day: number }) => void): void;
        /**
         * The music changed (command, map, battle, plugin): the file from the project root (empty — silence), volume
         * 0–1, pitch 0.5–1.5 and pan −1…1. Permission audio. @since API 6
         */
        on(name: "musicChanged", handler: (info: { path: string; volume: number; pitch: number; pan: number }) => void): void;
        /** A jingle finished (or another one replaced it). Permission audio. @since API 6 */
        on(name: "jingleEnded", handler: (info: { path: string }) => void): void;
        /**
         * The last device changed: "keyboard", "gamepad" or "touch" (the on-screen gamepad) — on the game step where the
         * player picked up another device. @since API 7
         */
        on(name: "deviceChanged", handler: (info: { device: "keyboard" | "gamepad" | "touch" }) => void): void;
        /**
         * The player entered a name on the "Name input" screen (an event command) and chose "Done": actor and name.
         * @since API 7
         */
        on(name: "textEntered", handler: (info: { actorId: number; text: string }) => void): void;
        /**
         * A plugin's own event: a dotted name, "<plugin ID>.<name>" (events.emit). The handler gets a copy of the
         * value. @since API 3
         */
        on(name: `${string}.${string}`, handler: (value: unknown) => void): void;
        /**
         * An own event for other plugins (and own handlers): the name is "<this plugin's ID>.<name>", the value is
         * whatever survives JSON.stringify. Handlers run at the end of the frame. @since API 3
         */
        emit(name: string, value?: unknown): void;
    };

    export interface PartyMember {
        id: number;
        level: number;
        exp: number;
        hp: number;
        mp: number;
        /** State IDs. */
        states: number[];
        /** Slot → ID of the equipped item. */
        equipment: Record<string, number>;
    }

    /** Game state: reading — always, writing switches and variables — permission state. @since API 1 */
    export const state: {
        /** @since API 1 */
        getSwitch(id: number): boolean;
        /** Permission state. @since API 1 */
        setSwitch(id: number, value: boolean): void;
        /** @since API 1 */
        getVariable(id: number): number;
        /** Integer: a fraction is rounded toward zero. Permission state. @since API 1 */
        setVariable(id: number, value: number): void;
        /** @since API 1 */
        gold(): number;
        /** Item ID → count. @since API 1 */
        items(): Record<number, number>;
        /** @since API 1 */
        weapons(): Record<number, number>;
        /** @since API 1 */
        armors(): Record<number, number>;
        /** @since API 1 */
        accessories(): Record<number, number>;
        /** The party in order. @since API 1 */
        party(): PartyMember[];
    };

    /** The plugin's own data in the save (JSON-compatible). Writing — permission storage. @since API 1 */
    export const storage: {
        /** @since API 1 */
        get(key: string): unknown;
        /** undefined — forget. Permission storage. @since API 1 */
        set(key: string, value: unknown): void;
    };

    /** A line to the log (the playtest console in the editor). @since API 1 */
    export function log(...values: unknown[]): void;

    /**
     * Plugin parameters: values from the project ("Plugins" in the editor), otherwise the manifest's "default".
     * Read only. @since API 2
     */
    export const params: Readonly<Record<string, number | boolean | string>>;

    /** Gold and items. Permission inventory. @since API 2 */
    export const inventory: {
        /** Add (subtract) gold. @since API 2 */
        changeGold(delta: number): void;
        /** Add (subtract) items of kind kind. @since API 2 */
        change(kind: "item" | "weapon" | "armor" | "accessory", id: number, delta: number): void;
    };

    /** The party. actorId 0 — the whole party (where allowed). Permission party. @since API 2 */
    export const party: {
        /** Add an actor to the party; false — already in the party or no such actor. @since API 2 */
        add(actorId: number): boolean;
        /** Remove from the party (level and equipment are kept). @since API 2 */
        remove(actorId: number): boolean;
        /** Change HP; without canKnockOut damage leaves 1 HP. Knocked-out actors are not touched. @since API 2 */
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
     * Player settings (the Settings menu), read-only: every read gives the current value. uiScale is a number or
     * "auto". A change is the settingsChanged event. @since API 3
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
        /** Effects quality (since M13): particles and blur; "auto" follows the device. */
        effectsQuality: "auto" | "high" | "medium" | "low";
    }>;

    /** Markup tags of message text. @since API 2 */
    export const markup: {
        /** {p:name} or {p:name:arg} in a message text — whatever the handler returns. @since API 2 */
        register(name: string, handler: (arg: string) => string | number): void;
    };

    /**
     * Screen effects and the camera on the current map — like the event commands "Screen Tone", "Screen Flash",
     * "Screen Effect", "Scroll Map", "Camera", "Camera Zoom", "Screen Shake" (they do not wait for the end). Steps are logical, 60 per second. Numbers out of range go to the nearest
     * limit. No map (title screen) — nothing happens. Permission screen. @since API 4
     */
    export const screen: {
        /**
         * World tone: added to the channels −255…255 and gray 0…255, smoothly over frames steps (60 by default;
         * 0 — at once). screen.tint(0, 0, 0) is the normal color. @since API 4
         */
        tint(red: number, green: number, blue: number, gray?: number, frames?: number): void;
        /** A flash of color "#rrggbb" with opacity strength 0…255 (170), fading over frames steps (30). @since API 4 */
        flash(color: string, strength?: number, frames?: number): void;
        /**
         * World effect: "blur", or "wave" along the rows; strength 0…32 pixels (0 removes it), smoothly over
         * frames steps (60). @since API 4
         */
        effect(kind: "blur" | "wave", strength: number, frames?: number): void;
        /**
         * Map scrolling — a camera offset from its target, like the "Scroll Map" command: distance more cells (5)
         * toward direction; "back" returns to the target; { x, y } puts a cell in the middle of the screen. speed
         * 1–6 (4) is like character speed. @since API 4
         */
        scroll(direction: "left" | "right" | "up" | "down", distance?: number, speed?: number): void;
        scroll(direction: "back", speed?: number): void;
        scroll(cell: { x: number; y: number }, speed?: number): void;
        /**
         * Whom the camera follows: "player" (the default), a map event by ID; "stay" keeps it where it is.
         * @since API 4
         */
        follow(target?: "player" | "stay" | number): void;
        /** Camera zoom 0.5–4 (1 is normal), smoothly over frames steps (60; 0 — at once). @since API 4 */
        zoom(zoom: number, frames?: number): void;
        /** Horizontal screen shake: power and speed 1–9 (5), frames steps (60; 0 removes it). @since API 4 */
        shake(power?: number, speed?: number, frames?: number): void;
        /**
         * A screenshot of the frame (with windows) as PNG — into the screenshots/ folder of the player's data
         * (user://screenshots/), the name goes to the log. Written after the frame is drawn. Works without a map too.
         * @since API 7
         */
        screenshot(): void;
    };

    /** Where a particle effect plays: "player" is the hero, a number is a map event ID, { x, y } is a map cell. */
    export type ParticleTarget = "player" | number | { x: number; y: number };

    /** Particle effects (data/database/particles.json) on the current map. Permission screen. @since API 4 */
    export const particles: {
        /**
         * Start effect effectId at where (the hero by default). loop — until stopped (particles.stop), otherwise
         * for the effect's duration (a second without one). false — no such effect, target or map. @since API 4
         */
        play(effectId: number, where?: ParticleTarget, loop?: boolean): boolean;
        /** Stop effect effectId (0 or none — all of them) at where (the hero by default). @since API 4 */
        stop(effectId?: number, where?: ParticleTarget): boolean;
    };

    /** Weather kind: none, rain, storm, snow, a particle effect with the "full screen" flag. */
    export type WeatherKind = "none" | "rain" | "storm" | "snow" | "effect";
    /** Weather: kind, power 1–9 and the particle effect (for "effect"). */
    export interface Weather {
        kind: WeatherKind;
        power: number;
        effect: number;
    }

    /**
     * Weather on maps — like the Weather event command (does not wait for the end). It lasts until a transfer to
     * another map: there the weather is that map's own. @since API 4
     */
    export const weather: {
        /**
         * Weather kind with power 1–9 (5), smoothly over frames steps (60; 0 — at once); for "effect" — effectId of a
         * particle effect with the "full screen" flag. No map — nothing happens. Permission screen. @since API 4
         */
        set(kind: WeatherKind, power?: number, frames?: number, effectId?: number): void;
        /** The current weather (the one being changed to); no map — "none". @since API 4 */
        current(): Weather;
    };

    /**
     * The game clock (time of day, M13d): it runs on the map and stops in menus, in battle and while a message is
     * open. Its pace is the System setting "day length". @since API 4
     */
    export const time: {
        /** The hour 0–23. @since API 4 */
        hour(): number;
        /** The minute of the hour 0–59. @since API 4 */
        minute(): number;
        /** The game day, from 1. @since API 4 */
        day(): number;
        /**
         * Set the clock to hour:minute (0–23, 0–59; out of range — to the nearest limit), like the Time of Day
         * command: earlier than now — that is already the next day. Permission state. @since API 4
         */
        set(hour: number, minute?: number): void;
        /** Start (the default) or stop the clock. Permission state. @since API 4 */
        run(on?: boolean): void;
    };

    /** A light: fields as in an event page's light; missing fields — the defaults. */
    export interface Light {
        /** Radius 8–1024 lp (144). */
        radius?: number;
        /** Color "#rrggbb" ("#ffd890"). */
        color?: string;
        /** Intensity 0–2 (1). */
        intensity?: number;
        /** Flicker 0–1 (0). */
        flicker?: number;
        /** Offset from the middle of the cell, lp (0). */
        offsetX?: number;
        offsetY?: number;
    }

    /**
     * Plugin lights on the current map (M13d): visible on maps with lighting (outdoor, indoor), they last until the
     * hero leaves the map. Permission screen. @since API 4
     */
    export const lights: {
        /**
         * A light in map cell { x, y } (fractions — between cells). The ID is for lights.remove; 0 — no map or
         * there are already 256 plugin lights. A wrong field — RangeError. @since API 4
         */
        add(cell: { x: number; y: number }, light?: Light): number;
        /** Remove a plugin light; false — there is no such light. @since API 4 */
        remove(id: number): boolean;
    };

    /** A shader parameter value: a number (params[i].x in the shader) or a color "#rrggbb[aa]" (RGBA 0–1). */
    export type ShaderValue = number | string;

    /**
     * Plugin shaders (M13e): declared in a version 3 manifest ("shaders"), the editor compiles them to .spv. The ID is
     * "<plugin ID>.<name>". Filters ("kind": "filter") go into the frame after the engine filters in plugin order —
     * the world ("target": "world") or the whole frame with windows ("screen"); they survive map transfers and are
     * saved. A material ("material") draws the frame of the hero or an event. Parameters missing from the object take
     * the manifest defaults. Without a map (title, battle) the functions do nothing and return false. Permission
     * shaders.
     *
     * A shader writes one function — vec4 effect(vec2 uv): uv is a point of the source (the scene or the character
     * frame), the source color is texture(rccfrg_source, uv). The rccfrg frame block: time (seconds), hour (0–24), fade
     * (effect share), ambient, sunDirection and sunHeight (the sun on screen and its height 0–1), targetSize,
     * texelSize, params[8]; own images — rccfrg_texture0 and rccfrg_texture1; a filter has rccfrg_screenUv (0–1 over
     * the screen), a material has rccfrg_color (the sprite color). The example is shaders/example.frag of the plugin
     * template. @since API 4
     */
    export const shaders: {
        /**
         * Turn a filter on with parameters; it fades in over frames steps (30; 60 is a second). Already on — the
         * parameters change smoothly. false — no map or no such filter (in the log). @since API 4
         */
        enable(id: string, params?: { [param: string]: ShaderValue }, frames?: number): boolean;
        /** Turn a filter off: it fades out over frames steps (30). false — it is not on. @since API 4 */
        disable(id: string, frames?: number): boolean;
        /**
         * A parameter of a filter that is on — to value over frames steps (0 — at once). false — it is not on.
         * @since API 4
         */
        set(id: string, param: string, value: ShaderValue, frames?: number): boolean;
        /**
         * The material of the hero ("player") or an event by ID on the current map; id null — remove it (an event gets
         * its page material back). The hero material survives transfers, an event one lasts until the hero leaves the
         * map; both are saved. false — no map or no such event. @since API 4
         */
        material(target: "player" | number, id: string | null, params?: { [param: string]: ShaderValue }): boolean;
    };

    /** An engine feature in the features.list() list. */
    export interface Feature {
        /** The ID is a key of the "features" object of the project file: "battle", "weather", "particles"… */
        id: string;
        /** The editor window whose "Features" section has its switch. */
        area: "gameplay" | "technology" | "graphics";
        /** On (together with the one it cannot work without: encounters without battles are off). */
        enabled: boolean;
    }

    /**
     * Project feature switches (M14b): the game author switches off what is not needed in the "Gameplay",
     * "Technology" and "Graphics" editor windows. No permission. Features the plugin cannot work without go into the
     * manifest — "features": ["weather"]: if one is off, the check and the "Plugins" window warn. @since API 5
     */
    export const features: {
        /** Whether a feature is on, by ID; an unknown ID is false. @since API 5 */
        enabled(id: string): boolean;
        /** All engine features in section order. @since API 5 */
        list(): Feature[];
    };

    /** A sound: file from the project root, volume 0–100, pitch 50–150 (sounds — up to 200), pan −100…100. */
    export interface Sound {
        file: string;
        volume: number;
        pitch: number;
        pan: number;
    }

    /** A bus effect (M15c): the preset ID and the share 0–100. */
    export interface Effect {
        preset: string;
        share: number;
    }

    /**
     * Game sound (M15a) — like the event commands "Music", "Ambience", "Jingle" and others. A file is a path from the
     * project root ("assets/audio/music/meadow.ogg"); volume — percent 0–100 (100), pitch — 50–150 % (100; for music
     * and ambience it changes the speed too), pan — −100 (left) … 100 (right) (0), fade — steps (60 is a second).
     * Permission audio, except current. @since API 6
     */
    export const audio: {
        /** Music; an empty file fades it out. The same file does not start over. @since API 6 */
        playMusic(file: string, volume?: number, pitch?: number, pan?: number, fade?: number): void;
        /** The music fades out over fade steps (60). @since API 6 */
        fadeMusic(fade?: number): void;
        /** Remember the playing music and its position (one per game, kept in the save). @since API 6 */
        saveMusic(): void;
        /** Bring back the remembered music from the same place; nothing remembered — nothing. @since API 6 */
        restoreMusic(fade?: number): void;
        /**
         * Ambience on track 1–4 (looping, independent of the music); an empty file fades the track out. Lasts until
         * a transfer to a map with its own ambience. @since API 6
         */
        playAmbience(track: number, file: string, volume?: number, pitch?: number, pan?: number, fade?: number): void;
        /** An ambience track fades out; track 0 or none — all of them. @since API 6 */
        stopAmbience(track?: number, fade?: number): void;
        /**
         * A jingle: the music stops until it ends and continues from the same place (duck — only lowered), the
         * ambience gets quieter. @since API 6
         */
        playJingle(file: string, volume?: number, pitch?: number, pan?: number, duck?: boolean): void;
        /** A world sound (pitch 50–200). @since API 6 */
        playSound(file: string, volume?: number, pitch?: number, pan?: number): void;
        /**
         * A world sound with a position (M15b): from the hero's cell ("player"), an event (ID) or a cell ({ x, y }) —
         * the volume falls to zero at the radius in cells (8), the pan follows the horizontal offset from the camera
         * center. Off the map or with positional sound turned off — a sound without a position. @since API 6
         */
        playSoundAt(file: string, at: "player" | number | { x: number; y: number }, radius?: number, volume?: number,
                    pitch?: number): void;
        /** Cut off the sounds; music, ambience and jingle keep playing. @since API 6 */
        stopSounds(): void;
        /**
         * A sound effect (M15c): on the world buses ("all" — music, ambience and world sounds, or one of them), the
         * preset is the ID of a standard one ("room", "hall", "cave", "underwater", "radio", "distance") or of your own
         * from "Technology → Sound → Effects", "" — remove; share 0–100 (100); the change takes frames steps (60).
         * Until the transfer to another map. With the "Sound effects" feature off — nothing. @since API 6
         */
        setEffect(bus: "all" | "music" | "ambience" | "world", preset: string, share?: number, frames?: number): void;
        /**
         * What is playing: music, 4 ambience tracks (silent — empty file), whether a jingle plays, the bus effects (no
         * effect — empty preset). No permission. @since API 6
         */
        current(): {
            music: Sound;
            ambience: Sound[];
            jingle: boolean;
            effects: { music: Effect; ambience: Effect; world: Effect };
        };
    };

    /**
     * Input (M16d): the step's actions — the same ones the game sees (by the player's layout; when a recording is
     * replayed — from the recording). An action is the ID of a built-in one: "up", "down", "left", "right", "ok",
     * "cancel", "menu", "dash", "pageUp", "pageDown" — or of a plugin action from the manifest field "actions":
     * "camera.snap" (your own may go without the prefix: "snap"). An unknown one — RangeError. No permission, except
     * rumble (the input permission). @since API 7
     */
    export const input: {
        /** The action is pressed (held) on this step. @since API 7 */
        pressed(action: string): boolean;
        /** The action was pressed on this step — one step per press. @since API 7 */
        triggered(action: string): boolean;
        /**
         * Holding the action reached the long-press threshold (0.5 s; "Technology → Controls") — one step per press.
         * @since API 7
         */
        longPressed(action: string): boolean;
        /** The last device: keyboard, gamepad or the on-screen gamepad ("touch"). @since API 7 */
        lastDevice(): "keyboard" | "gamepad" | "touch";
        /**
         * Vibration, like the "Rumble" command (M16e): strength 1–100% (default 60), duration in steps 1–600 (20). The
         * gamepad rumbles, or the phone when playing with the on-screen gamepad; nothing if the player switched it off.
         * Does not wait. The input permission. @since API 7
         */
        rumble(power?: number, steps?: number): void;
    };
}

/** Code of the "JavaScript Code" event command (game author): the same API, everything allowed. */
declare const rccfrg: typeof import("rccfrg");
