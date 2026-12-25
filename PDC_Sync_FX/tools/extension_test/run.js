// Runs live_extension/index.js against a stand-in for Live's extension API and checks what ends up on the track.
//   PDC_SYNC_DATA_DIR=<empty folder> node tools/extension_test/run.js
// The stand-ins:
//   - one track "Bass": [Auto Filter, ShaperBox 3, Pro-Q 3, Echo Plug (AU), Off Plug (turned off), Missing Plug,
//     Mystery Plug, Rack > chain > Gate Plug], a clip slot with a clip on it;
//   - out_of_sync.json as the PDC_Sync control script writes it (live_script/PDC_Sync/out_of_sync.py);
//   - a fake pdc_sync_timed that gives each plugin a verdict by name after 1 s (a real one mostly waits for the plugin
//     to load) and logs every request it gets;
//   - a fake PDC_Sync control script that puts a PDC Sync after a plugin when the extension asks (loader.py; Live's
//     extension API itself refuses to insert a plugin by name, so the stand-in's trackInsertDevice fails too);
//   - a fake PDC Sync that answers wrap requests the way Source/WrapRequest.cpp does (it knows ShaperBox 3,
//     Echo Plug and Gate Plug, not Missing Plug).
const fs = require("node:fs");
const path = require("node:path");
const assert = require("node:assert");
const dir = process.env.PDC_SYNC_DATA_DIR;
if (!dir) { console.error("set PDC_SYNC_DATA_DIR to an empty folder"); process.exit(2); }

// the fake checker, before the extension is loaded (it reads PDC_SYNC_TIMED_BIN once)
const checker = path.join(dir, "fake_timed");
const checked = path.join(dir, "checked.txt");
fs.writeFileSync(checker, `#!${process.execPath}
const fs = require("node:fs");
let input = "";
process.stdin.on("data", (b) => { input += b; });
process.stdin.on("end", () => {
  const r = JSON.parse(input);
  fs.appendFileSync(${JSON.stringify(checked)}, r.name + "\\n");
  const verdict = { "ShaperBox 3": "wrap_keep", "Pro-Q 3": "leave", "Echo Plug": "wrap", "Missing Plug": "wrap",
    "Gate Plug": "wrap", "Mystery Plug": "unknown" }[r.name] || "unknown";
  console.log("loading " + r.name + " (format " + JSON.stringify(r.format) + ", " + r.params.length + " values)");
  setTimeout(() => console.log("PDCSYNC_TIMED " + JSON.stringify({ verdict, timed: verdict === "wrap",
    detail: verdict === "unknown" ? "random modulation" : "test" })), 1000);
});
`);
fs.chmodSync(checker, 0o755);
process.env.PDC_SYNC_TIMED_BIN = checker;

let nextId = 10n;
const objects = new Map();   // id -> {cls, name, parent, params, list}
const make = (cls, name, extra = {}) => { const id = nextId++; objects.set(id, { cls, name, ...extra }); return { id }; };
const track = make("AudioTrack", "Bass", { list: [] });
const slot = make("ClipSlot", "", { parent: track.id });
const clip = make("AudioClip", "Bass loop", { parent: slot.id });
const p = (name, value, min = 0, max = 1) => make("DeviceParameter", name, { value, min, max });
const add = (where, cls, name, params = []) => {
  const d = make(cls, name, { parent: where.id, params: [p("Device On", 1), ...params] });
  objects.get(where.id).list.push(d);
  return d;
};
add(track, "AutoFilter", "Auto Filter", [p("Frequency", 0.5)]);
const shaper = add(track, "PluginDevice", "ShaperBox 3", [p("Master Mix", 0.7)]);
add(track, "PluginDevice", "Pro-Q 3", [p("Band 1 Gain", 0.5)]);
add(track, "AuPluginDevice", "Echo Plug", [p("Feedback", 30, 0, 100)]);
const off = add(track, "PluginDevice", "Off Plug");
objects.get(objects.get(off.id).params[0].id).value = 0;
add(track, "PluginDevice", "Missing Plug");
add(track, "PluginDevice", "Mystery Plug");
const rack = add(track, "AudioEffectGroupDevice", "Rack");
const chain = make("Chain", "Chain", { parent: rack.id, list: [] });
objects.get(rack.id).chains = [chain];
add(chain, "PluginDevice", "Gate Plug", [p("Rate", 0.25)]);

const answered = [];
let insertFails = false;
function fakePdcSync() {   // like PluginProcessor::timerCallback: looks for the request from 0.5 s after it is made
  setTimeout(() => {
    const file = path.join(dir, "wrap_request.json");
    if (!fs.existsSync(file)) return;
    const r = JSON.parse(fs.readFileSync(file, "utf8"));
    fs.rmSync(file);
    const known = ["ShaperBox 3", "Echo Plug", "Gate Plug"].includes(r.name);
    answered.push(r);
    fs.writeFileSync(path.join(dir, "wrap_result.json"), JSON.stringify({ id: r.id, ok: known,
      message: known ? `${r.name}, ${r.params.length - 1} parameter values carried over` : `PDC Sync found no VST3 or AU effect named "${r.name}"` }));
  }, 600);
}

/** What the control script writes: the out-of-sync plugins by path, each with its name and the latency in front. */
function outOfSync(plugins, { ageS = 0, trackName = "Bass" } = {}) {
  fs.writeFileSync(path.join(dir, "out_of_sync.json"), JSON.stringify({ written: Date.now() / 1000 - ageS,
    tracks: [{ track: trackName, plugins: plugins.map(([pathTo, device, offset = 512, extra = {}]) => ({ path: pathTo, device, offset, ...extra })) }],
    returns: [], main: { track: "Main", plugins: [] } }));
}
const everything = [[[1], "ShaperBox 3", 64], [[2], "Pro-Q 3"], [[3], "Echo Plug"], [[4], "Off Plug"],
  [[5], "Missing Plug"], [[6], "Mystery Plug"], [[7, 0, 0], "Gate Plug", 1024]];

// Like Live: a change (insert, delete, set a value) is only sent when it is committed: by withinTransaction, or by
// a parameter read outside one. Until then nothing happens and its callback never comes.
const held = [];
let inTransaction = false;
const commit = () => { for (const send of held.splice(0)) send(); };
const later = (send) => { held.push(send); };

const refuse = (name, index, ok, err) => later(() => setTimeout(() => err("Failed to insert device"), 5));

// The control script: takes insert_request.json, finds the plugin by its path and loads a PDC Sync right after it;
// a "remove" request takes out the PDC Sync it loaded for that insert. Like Live, the extension's lists show a device
// the control script added only some time later (Live 13.0b25 did not show it 0.05 s after the script saw it).
const insertRequests = [], removeRequests = [], placed = new Map();
let removeSilent = false;
const showAfterMs = 1500;
setInterval(() => {
  const file = path.join(dir, "insert_request.json");
  if (!fs.existsSync(file)) return;
  const r = JSON.parse(fs.readFileSync(file, "utf8"));
  const answer = (ok, message, index = null) =>
    fs.writeFileSync(path.join(dir, "insert_result.json"), JSON.stringify({ id: r.id, ok, index, message }));
  if (r.action === "remove") {
    if (removeSilent) return;     // the control script was turned off in the meantime
    fs.rmSync(file);
    removeRequests.push(r);
    const at = placed.get(r.insert);
    placed.delete(r.insert);
    if (!at) { answer(true, `No PDC Sync was loaded after ${r.device}, nothing to take out`); return; }
    const list = objects.get(at.where.id).list;
    list.splice(list.findIndex((x) => x.id === at.device.id), 1);
    answer(true, `The PDC Sync loaded after ${r.device} was taken out again`);
    return;
  }
  fs.rmSync(file);
  insertRequests.push(r);
  assert.strictEqual(r.action, "insert");
  if (insertFails) { answer(false, "Live's browser has no plugin called PDC Sync under Plug-Ins"); return; }
  assert.deepStrictEqual([r.kind, r.track], ["tracks", 0]);
  let where = track, list = objects.get(track.id).list, device = null;
  for (let k = 0; k < r.path.length; k += 2) {
    device = list[r.path[k]];
    if (k + 1 < r.path.length) { where = objects.get(device.id).chains[r.path[k + 1]]; list = objects.get(where.id).list; }
  }
  assert.strictEqual(objects.get(device.id).name, r.device, "the request's path points at the plugin");
  const index = r.path[r.path.length - 1];
  const added = make("PluginDevice", "PDC Sync", { parent: where.id, params: [p("Device On", 1)], shownAt: Date.now() + showAfterMs });
  list.splice(index + 1, 0, added);
  placed.set(r.id, { where, device: added });
  fakePdcSync();
  answer(true, `PDC Sync loaded right after ${r.device}`, index + 1);
}, 100).unref();
const shown = (list) => list.filter((d) => !(objects.get(d.id).shownAt > Date.now())).map((d) => ({ id: d.id }));
const remove = (where, d, ok) => later(() => setTimeout(() => {
  const list = objects.get(where.id).list;
  list.splice(list.findIndex((x) => x.id === d.id), 1);
  ok();
}, 10));

let cancel = null;
const entries = {};
const commandsById = {};
const dataModel = {
  getObjectIsOfClass: (h, cls) => {
    const o = objects.get(h.id);
    if (cls === "Track") return o.cls.endsWith("Track");
    return o.cls === cls;
  },
  getObjectCanonicalParent: (h) => ({ id: objects.get(h.id).parent }),
  getRoot: () => ({ id: 1n }),
  withinTransaction: (fn) => {
    inTransaction = true;
    try { return fn(); } finally { inTransaction = false; commit(); }
  },
  rootGetSong: () => ({ id: 2n }),
  songGetTracks: () => [{ id: track.id }],
  songGetReturnTracks: () => [],
  songGetMainTrack: () => ({ id: 3n }),
  trackGetName: (h) => objects.get(h.id).name,
  trackGetDevices: (t) => shown(objects.get(t.id).list),
  rackdeviceGetChains: (r) => objects.get(r.id).chains || [],
  chainGetDevices: (c) => shown(objects.get(c.id).list),
  deviceGetName: (h) => objects.get(h.id).name,
  deviceGetParameters: (h) => objects.get(h.id).params,
  deviceParameterGetName: (h) => objects.get(h.id).name,
  deviceParameterGetInternalMin: (h) => objects.get(h.id).min,
  deviceParameterGetInternalMax: (h) => objects.get(h.id).max,
  deviceParameterGetInternalValue: (h, cb) => { later(() => setTimeout(() => cb(objects.get(h.id).value), 5)); if (!inTransaction) commit(); },
  deviceParameterSetInternalValue: (h, v, ok) => later(() => setTimeout(() => { objects.get(h.id).value = v; ok(); }, 5)),
  trackInsertDevice: refuse,
  trackDeleteDevice: (t, d, ok, err) => remove(t, d, ok, err),
  chainInsertDevice: refuse,
  chainDeleteDevice: (c, d, ok, err) => remove(c, d, ok, err),
};
const api = {
  dataModel,
  commands: { registerCommand: (id, fn) => { commandsById[id] = fn; } },
  ui: { public: {
    registerContextMenuAction: (scope, title, id, done) => { entries[`${scope}/${title}`] = id; done(); },
    showProgressDialog: (opts, onShow, onCancelled) => { cancel = onCancelled; onShow({ update: () => {}, close: () => {} }); },
  } },
};
const names = (where = track) => objects.get(where.id).list.map((d) => objects.get(d.id).name);
const checks = () => (fs.existsSync(checked) ? fs.readFileSync(checked, "utf8").trim().split("\n") : []);
const log = () => fs.readFileSync(path.join(dir, "extension.log"), "utf8");
const json = JSON.stringify;
const wait = (ms) => new Promise((r) => setTimeout(r, ms));
const isOn = (d) => objects.get(objects.get(d.id).params[0].id).value;
/** Waits until test() is true; resolves to the time it took, rejects after maxMs. */
async function until(test, maxMs, what) {
  const start = Date.now();
  while (!test()) {
    if (Date.now() - start > maxMs) throw new Error(`${what}: not within ${maxMs / 1000} s`);
    await wait(50);
  }
  return Date.now() - start;
}

(async () => {
  require(path.resolve(__dirname, "../../live_extension/index.js")).activate({ initializeExtensionHost: () => api });
  for (const k of ["AudioTrack", "MidiTrack", "GroupTrack", "ReturnTrack", "AudioClip", "MidiClip", "ClipSlot"])
    assert.ok(entries[`${k}/Delay Compensate Track`], `${k} entry registered`);
  assert.ok(entries["PluginDevice/Delay Compensate"], "plugin entry registered");
  const compensate = (scope, payload) => commandsById[entries[`${scope}/Delay Compensate Track`]](payload);

  // 1. the control script is off (old file): nothing is checked, nothing changes
  outOfSync(everything, { ageS: 30 });
  compensate("AudioTrack", { id: track.id });
  await wait(3500);
  assert.match(log(), /Turn on the PDC_Sync control script/);
  assert.deepStrictEqual(checks(), []);

  // 2. the devices changed since the file was written: nothing changes
  outOfSync([[[2], "Echo Plug"]]);
  compensate("AudioClip", { id: clip.id });
  await wait(3500);
  assert.match(log(), /The devices just changed; try again/);
  assert.deepStrictEqual(checks(), []);

  // 3. an empty clip slot of the track (Live sends slot selections nested): only the out-of-sync, timed plugins
  outOfSync(everything);
  compensate("ClipSlot", { slots: [{ slot: { id: slot.id } }] });
  const took = await until(() => /-> ShaperBox 3 is now inside/.test(log()), 15000, "step 3");
  // 6 checks of 1 s each, 4 at a time, then 4 loads (the new PDC Sync takes the request 0.6 s after it is made):
  // one after another this was over 9 s
  assert.ok(took < 6500, `step 3 took ${took} ms`);
  assert.deepStrictEqual(checks().sort(), ["Echo Plug", "Gate Plug", "Missing Plug", "Mystery Plug", "Pro-Q 3", "ShaperBox 3"],
    "every out-of-sync plugin that is on was checked: " + checks());
  assert.deepStrictEqual(names(), ["Auto Filter", "ShaperBox 3", "PDC Sync", "Pro-Q 3", "PDC Sync", "Off Plug", "Missing Plug",
    "Mystery Plug", "Rack"], "track result: " + names());
  assert.deepStrictEqual(names(chain), ["PDC Sync"], "Gate Plug wrapped inside the rack");
  assert.strictEqual(isOn(shaper), 0, "ShaperBox kept, turned off");
  assert.deepStrictEqual(answered.map((r) => r.name), ["Gate Plug", "Missing Plug", "Echo Plug", "ShaperBox 3"], "last first");
  const echo = answered.find((r) => r.name === "Echo Plug");
  assert.strictEqual(echo.format, "AudioUnit");
  assert.deepStrictEqual(echo.params[1], { name: "Feedback", value: 30, min: 0, max: 100 });
  assert.deepStrictEqual(answered.find((r) => r.name === "ShaperBox 3").params.map((q) => [q.name, q.value]),
    [["Device On", 1], ["Master Mix", 0.7]]);
  const text = log();
  assert.match(text, /Echo Plug follows the play head: now inside PDC Sync/);
  assert.match(text, /ShaperBox 3 is now inside PDC Sync .*the original is kept, turned off/);
  assert.match(text, /Pro-Q 3: sounds the same wherever the play head is, left as is/);
  assert.match(text, /Off Plug: turned off, left as is/);
  assert.match(text, /Mystery Plug: left as is, could not tell whether it follows the play head \(random modulation\)/);
  assert.match(text, /found no VST3 or AU effect named "Missing Plug"/);
  assert.deepStrictEqual(insertRequests.map((r) => [r.device, r.format, json(r.path)]), [["Gate Plug", "", "[7,0,0]"],
    ["Missing Plug", "", "[5]"], ["Echo Plug", "AudioUnit", "[3]"], ["ShaperBox 3", "", "[1]"]], "insert requests by path");
  assert.deepStrictEqual(removeRequests.map((r) => [r.device, r.insert]), [["Missing Plug", insertRequests[1].id]],
    "the PDC Sync after Missing Plug was taken out by the control script");
  assert.match(text, /Missing Plug: PDC Sync found no VST3 or AU effect named "Missing Plug"; the new PDC Sync was taken out again/);

  // 4. again, now Pro-Q 3 and Mystery Plug are the only ones left: answers come from the cache, nothing changes
  outOfSync([[[3], "Pro-Q 3"], [[7], "Mystery Plug"]]);
  const before = checks().length;
  compensate("AudioTrack", { id: track.id });
  await wait(7000);
  assert.strictEqual(checks().length, before, "same plugin, same values: not checked again");
  assert.strictEqual(names().length, 9);

  // 5. the control script can't load PDC Sync: the wrap request is withdrawn and the track is as it was
  insertFails = true;
  outOfSync([[[6], "Missing Plug"]]);
  compensate("MidiClip", { id: clip.id });
  await wait(4000);
  assert.match(log(), /Missing Plug: no PDC Sync was put after it \(Live's browser has no plugin called PDC Sync/);
  assert.ok(!fs.existsSync(path.join(dir, "wrap_request.json")), "request withdrawn");
  assert.strictEqual(names().length, 9);

  // 6. nothing out of sync on the track
  outOfSync([]);
  compensate("AudioTrack", { id: track.id });
  await wait(3500);
  assert.match(log(), /Bass: no plugin has latency in front of it, nothing to put back in time/);
  assert.strictEqual(held.length, 0, "no change left uncommitted");

  // 7. Cancel right away: nothing is checked or changed, and the next run is not blocked
  outOfSync([[[6], "Missing Plug"]]);
  compensate("AudioTrack", { id: track.id });
  cancel();
  await wait(3500);
  assert.match(log(), /Bass: stopped \(Cancel\), nothing changed/);
  assert.strictEqual(names().length, 9);

  // 8. a new Live session: the verdicts saved on disk are used, only the unknown one is asked again
  const known = checks().length, logged = log().length;
  require(path.resolve(__dirname, "../../live_extension/index.js")).activate({ initializeExtensionHost: () => api });
  outOfSync([[[3], "Pro-Q 3"], [[7], "Mystery Plug"]]);
  compensate("AudioTrack", { id: track.id });
  await until(() => /-> Mystery Plug: left as is/.test(log().slice(logged)), 5000, "step 8");
  assert.deepStrictEqual(checks().slice(known), ["Mystery Plug"], "Pro-Q 3 came from verdicts.json");
  // 9. undo brought back only the original Pro-Q 3; the PDC Sync loaded for it is right after it: not wrapped again
  const checked9 = checks().length, logged9 = log().length;
  outOfSync([[[3], "Pro-Q 3", 512, { wrapped_after: true }]]);
  compensate("AudioTrack", { id: track.id });
  await until(() => /-> Pro-Q 3: a copy of it is already inside the PDC Sync right after it/.test(log().slice(logged9)), 5000, "step 9");
  assert.strictEqual(checks().length, checked9, "not checked");
  assert.strictEqual(names().length, 9, "nothing changed");
  console.log(`extension test passed (step 3 took ${took} ms)`);
  process.exit(0);
})().catch((e) => { console.error(e); process.exit(1); });
