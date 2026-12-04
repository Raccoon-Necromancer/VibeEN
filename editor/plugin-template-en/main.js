// Plugin “{{name}}” ({{id}}).
//
// The engine API is described in rccfrg.d.ts next to this file: code editors (VS Code and others) suggest
// functions through jsconfig.json. Parameters are described in plugin.json ("params"), their values are set in
// the game editor: “View → Plugins” → “{{name}}”. What the plugin may change is "permissions" in plugin.json.
import { commands, params, state, log } from "rccfrg";

// Event command “{{name}}: Hello”: the message “Hello, world!”, the call counter is kept in a variable.
commands.register("{{id}}.hello", (args) => {
    state.setVariable(args.counter, state.getVariable(args.counter) + 1);
    return `${params.greeting}, ${args.who}!`;
});

log("loaded: command {{id}}.hello");
