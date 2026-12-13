// Le strict nécessaire des API navigateur / Node que Strudel touche en
// dehors du son. Script exécuté avant les modules.
globalThis.window = undefined;
globalThis.process = { env: {} };
globalThis.performance = { now: () => Date.now() };
globalThis.setInterval = () => 0;
globalThis.clearInterval = () => {};
globalThis.setTimeout = (f) => { Promise.resolve().then(f); return 0; };
globalThis.clearTimeout = () => {};
const log = (level) => (...args) => __tlm_log(level, args.map(String).join(" "));
globalThis.console = { log: log("info"), info: log("info"), warn: log("warn"), error: log("error"), debug: () => {} };
