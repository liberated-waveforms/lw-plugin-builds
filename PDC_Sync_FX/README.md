# PDC Sync

A VST3/AU wrapper that hosts another effect (e.g. ShaperBox 3) and hands it a play head moved back by **Offset**
samples. Behind a latency-adding device in Live 12, a tempo-synced plugin gets a play head that is ahead of the
audio it is processing; setting Offset to the latency in front of it moves the plugin's clock back by that much.

## Build and install

```bash
cmake -S . -B build -G "Unix Makefiles" -DCMAKE_BUILD_TYPE=Release
```

```bash
cmake --build build -j 8
```

The build copies the plugins to `~/Library/Audio/Plug-Ins/VST3/PDC Sync.vst3` and
`~/Library/Audio/Plug-Ins/Components/PDC Sync.component` (universal arm64 + x86_64, ad-hoc signed).
JUCE comes from `../DelayLama_Port/third_party/JUCE` (shared, not modified).

## Using it

- **Plugin menu** (header): lists installed VST3 and AU effects; the chosen one opens inside the PDC Sync window.
- **OFFSET**: 0–48000 samples, shown in samples and ms. Plain automatable parameter, always parameter 1 after Live's
  Device On. The status line shows the host beat next to the beat the inner plugin sees.
- **Latency**: PDC Sync reports the inner plugin's latency to Live and follows it when it changes.
- **Audio and MIDI** pass through; the bus layout follows the inner plugin (stereo in/out, optional stereo sidechain).
  On the VST3, MIDI notes pass through; MIDI CC does not (the CC-as-parameters emulation is off to keep the
  parameter list short).
- **Saved state**: the Live set keeps the inner plugin, its state and Offset. If the inner plugin is missing when the
  set opens, its saved state is kept and written back unchanged.

### Inner parameters: 16 slots

Hosts don't allow a plugin's parameter list to change after loading, so PDC Sync exposes 16 fixed slots
(`slot01`–`slot16`) that forward to inner parameters. A newly loaded plugin gets its first 16 automatable parameters.
**SLOTS** menu: *Learn* (touch inner knobs to assign them to slots in order), *Map first 16*, *Clear*. The mapping is
saved with the set. Automate the slots in Live like any other parameter.

## Auto Offset in Live (control surface script)

`live_script/PDC_Sync/` is a Live remote script, installed to
`~/Music/Ableton/User Library/Remote Scripts/PDC_Sync/`. Turn it on in Live: Settings > Link, Tempo & MIDI >
Control Surface: **PDC_Sync** (no MIDI ports needed).

About 3 times a second it walks every track (and rack chains), adds up Live's reported `latency_in_samples` for the
devices in front of each PDC Sync, and writes that into its Offset when that sum changes and whenever a PDC Sync is
new at its place (put there by the extension, brought back by undo or redo, moved). For 10 s after it appears the value
is written again if it doesn't hold. After that, a value you set by hand stays until the latency in front changes. The status bar shows each change. Live's Log.txt gets a "devices:" list
for every track with a PDC Sync (each device's class and reported latency) whenever it changes.
Racks count with their longest chain (Live 12.4 reports 0 for a rack). On a grouped track the script also adds the
delay Live uses to line that track up with its slowest sibling at the group input, at every group level; on a group
track it adds the slowest child path. The same alignment across ungrouped top-level tracks is only logged
("set-wide alignment would be"), not applied.
To keep an instance fully manual, rename it in Live (Cmd+R) so its name no longer starts with "PDC Sync".

Test the script's math offline:

```bash
python3 live_script/test_offsets.py
```

## Delay Compensate Track from Live's right-click menu (Live 13 extension)

`live_extension/` is a Live 13 extension. Pack it with `scripts/make_extension.sh`, then in Live choose
`build/PDC_Sync.ablx` in Settings > Extensions (once; again after changing the extension). The PDC_Sync control
script (above) must be on.

Right-click a track header, a clip or an empty clip slot > **PDC Sync: Delay Compensate Track**. It puts that
track's plugins inside PDC Sync, but only the ones that need it:

1. **Out of sync**: the plugin has latency in front of it (also inside racks, and the group alignment above). The
   extension API can't see latency, so the control script writes every track's such plugins to
   `~/Library/Application Support/PDC Sync/out_of_sync.json` (`live_script/PDC_Sync/out_of_sync.py`). A plugin
   first on its track, a PDC Sync, and anything turned off are left alone.
2. **Timed**: its sound follows the play head (tempo-synced shapers, gates, LFOs, step effects). An EQ, compressor or
   reverb sounds the same wherever the play head is, so latency in front of it doesn't matter. The extension reads
   the plugin's parameter values from Live and runs `pdc_sync_timed` (`tools/timed/main.cpp`, installed to
   `~/Library/Application Support/PDC Sync/bin/`). It loads the same installed plugin with those values and renders
   the same noise from beat 0, from beat 0.37 and from beat 0 again; it also notes whether the plugin asks the host
   for the beat (for a VST3, through its installed AU). About 0.3–3 s per plugin, most of it loading the plugin.

| Verdict | Meaning | What happens |
|---|---|---|
| wrap | output changes with the play head position | goes inside PDC Sync |
| wrap_keep | passes audio through with these values but asks for the beat: what it does is in its saved state (ShaperBox's drawn shapes) | goes inside PDC Sync; the original stays, turned off, in front of it, to copy its pattern over and then delete |
| leave | sounds the same wherever the play head is | left as is |
| unknown | could not tell (random modulation, plugin not installed, no answer in 30 s) | left as is, with the reason |

Up to 4 plugins are checked at the same time. Answers are saved in `verdicts.json` next to the log and reused (also in
later Live sessions) while the plugin's values stay the same, for two weeks; an "unknown" is asked again in the next
Live session.

A plugin with default settings that asks for the beat anyway (many JUCE plugins do) can come out as wrap_keep.

How a plugin goes inside PDC Sync: Live's extension API can read a device's name and parameter values but cannot
move a plugin into another plugin or read its saved state. The extension writes
`~/Library/Application Support/PDC Sync/wrap_request.json` (the plugin's name, AU or not, every parameter value) and
has a PDC Sync put right after the plugin. Live 13.0b25's extension API refuses to insert a plugin by name ("Failed to
insert device") and doesn't give extensions the browser, so the control script does this part
(`live_script/PDC_Sync/loader.py`): the extension writes `insert_request.json` (where the plugin is), the script
selects that plugin and loads PDC Sync from Browser > Plug-Ins (the AU one for an AU, else the VST3), which Live puts
right after it, and answers in `insert_result.json`. If Live puts it anywhere else, the script takes it out again. A new, empty PDC Sync looks for a request written in the last 20 s from 0.5 s to 3 s
after it is made (`Source/WrapRequest.h`), loads the installed plugin with that name (the same format first, then
VST3, then AU), sets the parameters that match by name and answers in `wrap_result.json`; the request stays until
then. The extension then removes the original (or turns it off, for wrap_keep). If the plugin didn't load inside
PDC Sync, the extension asks the control script to take that PDC Sync out again (`insert_request.json` with
`"action": "remove"`; the script remembers exactly which device it loaded), so the track is as it was and no empty
PDC Sync is left behind. Plugins are done last first. Offset is then set by the control script as usual.

Undo: the control script's load and the extension's removal of the original are separate undo steps, so one undo
brings back only the original, in front of the PDC Sync that holds its copy. The control script remembers which
plugin each PDC Sync it loaded is for and marks such a plugin in `out_of_sync.json` (`"wrapped_after"`); Delay
Compensate Track then leaves it as is and says so, instead of wrapping it a second time. Undo once more to take the
PDC Sync out too.

- Only parameter values carry over, not the plugin's whole state.
- A plugin renamed in Live is found only if its name still matches the installed plugin's name.
- A "Delay Compensate" entry for plugins is registered too, for a later Live that adds extension entries to devices
  (Live 13.0b25 shows them only on tracks, clips and clip slots).
- Log: `~/Library/Application Support/PDC Sync/extension.log`.

```bash
build/pdc_sync_check_artefacts/Release/pdc_sync_check wrap ~/Library/Audio/Plug-Ins/VST3/PDC\ Sync.vst3 "/Library/Audio/Plug-Ins/VST3/ShaperBox 3.vst3"
```

```bash
echo '{"name":"ShaperBox 3","format":"","params":[]}' | ~/Library/Application\ Support/PDC\ Sync/bin/pdc_sync_timed
```

```bash
PDC_SYNC_DATA_DIR="$(mktemp -d)" node tools/extension_test/run.js
```

```bash
python3 live_script/test_out_of_sync.py
```

```bash
python3 live_script/test_loader.py
```

The first checks the hand-off in the built plugin (also with the AU id); the second asks the checker about one
plugin; the third runs the extension against a stand-in for Live's API with a fake checker and a fake control script;
the fourth checks the out-of-sync list the control script writes; the fifth checks how the control script puts a
PDC Sync after a plugin.

## Checks

```bash
build/pdc_sync_check_artefacts/Release/pdc_sync_check math
```

```bash
build/pdc_sync_check_artefacts/Release/pdc_sync_check host ~/Library/Audio/Plug-Ins/VST3/PDC\ Sync.vst3 "/Library/Audio/Plug-Ins/VST3/ShaperBox 3.vst3" 2400
```

End to end with the test-only Playhead Probe (built in `build/`, not installed), which writes the play head it
receives into its output, so the check reads exactly what the inner plugin sees:

```bash
build/pdc_sync_check_artefacts/Release/pdc_sync_check host "AudioUnit:Effects/aufx,Pdcs,Lwfm" "$PWD/build/PlayheadProbe_artefacts/Release/VST3/Playhead Probe.vst3" 2400
```

```bash
auval -v aufx Pdcs Lwfm
```

With the AU wrapper, the host check also switches offline render on and off from a worker thread (what Live does
for a bounce or freeze) while the message thread is blocked, and fails if that hangs. It then checks that offline and
realtime renders give the same output.

### Bounce / freeze (offline render)

Live switches the AU to offline render from a worker thread, which makes JUCE call `prepareToPlay` again. PDC Sync
no longer re-prepares the hosted plugin when the sample rate, block size and bus layout are unchanged: re-preparing
a VST3 waits for the message thread, and while Live's main thread waits for audio that deadlocked ("bounce group to
new track" hung, then the watchdog crashed Live). The hosted plugin still learns it is rendering offline
(`setNonRealtime`, and JUCE's VST3 host sends kOffline per block). If a real change arrives off the message thread,
the re-prepare is run on the message thread and audio passes through dry until it has run.
