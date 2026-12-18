# ROADMAP — truekeys-ui

The finished mod is one VISE UI kit script. It adds a purple Settings-style page titled **Keybinds**, registered with `UI.register` so it appears on the shared Mods page (F10, or LB + RB, then pick "Keybinds" — the user calls this the VISE tab). The page reads `truekeys.ini` next to the game exe, shows every keybind grouped by truekeys state sections, lets the player press a new key for a bind, and saves changes back to `truekeys.ini`. `truekeys.ini` stays the only source of truth; the mod stores no settings of its own.

## Current state

- Phase 0 (baseline): done.
- Phase 1: done. The script reads `truekeys.ini` next to the game exe through the companion plugin `truekeys_ui_bridge.asi`, parses the binds, and shows the grouped tabs, section headings, rows, key values and description lines. Empty sections and tabs are hidden. It does not write any file.
- Phases 2–5: not started. See [Phases](#phases).

## Facts about truekeys

- `truekeys.ini` sits next to the game exe. Format: `Key = ACTION ...` lines inside `[section]` headers. `#` starts a comment.
- Sections are player states: `[common]`, `[foot]`, `[aim]`, `[wheel]`, `[vehicle]`, `[car]`, `[motorbike]`, `[bicycle]`, `[boat]`, `[heli]`, `[plane]`, `[passenger]`, `[menu]`, `[map]`, `[minigame]`; layers `[throttle]`, `[radio]`, `[talk]`, `[radio_tabs]`; plus `[native]`, `[options]`, `[mouse]`, `[groups]`. `[options]`, `[mouse]` and `[groups]` are settings/helpers, not keybind rows.
- A bind is one line: left of `=` is the key (`W`, `Mouse1`, `WheelUp`, `LCtrl`, `Num8`, `F13` ...), right of `=` is one or more actions/targets (`@LS_UP`, `weapon:prev`, `key:Esc`, `tap:key:Tab`, `MOVE_UD*-1 MOVE_UP_ONLY`, `layer:talk`, `level:+0.05`, empty).
- The same key appears in many sections on purpose (W in On foot, Vehicles and Native). Changing a key changes only the left side of that one line.
- truekeys reads the file live: saved changes apply within 1 second. Exception: `[native]` lines apply only after a game restart.
- truekeys is GPL-3.0. Do not copy truekeys source code or its default `truekeys.ini` into this repo; write the stub fixture from scratch. VISE is MIT.

## Why a VISE custom page (not Native Settings)

VISE's Native Settings is LARP-only and not confirmed on VODKA. It also has no key-capture row, so the player could not press a key to rebind. A VISE UI kit page with `UI.register` works with the kit that VISE ships, opens from the shared Mods page, and lets the script draw rows and run its own key capture.

## Companion plugin (truekeys_ui_bridge.asi)

VISE's Luau sandbox has no file read/write API. This was checked in VISE 0.6.2 and 0.7.1: the Luau sandbox has no `io` library and no `vise.fs`, and `vise.storage` only writes `scripts/.data/<script>.json`. So file access is done by a small C++20 `.asi` companion plugin, built from `plugin/` and placed in the launcher's `plugins` folder next to `vise-luau.asi`.

- Build: `plugin/build.sh` uses CMake, Visual Studio 2022 (x64) and the VISE 0.6.2 SDK headers (C ABI 1.7; headers are downloaded once to `plugin/.sdk/`, gitignored). It builds `plugin/build/Release/truekeys_ui_bridge.asi`. It uses only the ABI 1.3 host event bus, so it loads on VISE 0.6.2 and newer 0.7.x hosts.
- Talk: VISE host event bus. Luau emits `truekeys_ui.request`; the plugin answers on `truekeys_ui.response` (deferred, so the answer arrives on a later script tick). Payloads are JSON strings that hold plain ASCII tokens. The full protocol is in `plugin/README.md`.
- Game folder: VODKA runs the game image inside `vodka.exe`, so the process exe is not in the game folder. The plugin picks the first folder that has `truekeys.ini` from: a `.exe` path on the process command line (VODKA: `vodka.exe run "…\game_scarlett_master.exe"`), the process exe folder, `paths.gameDir` in `%APPDATA%\app.skuza.vodka\launcher-config.json`, the current folder.
- Files: only `truekeys.ini`, `truekeys.ini.bak` and `truekeys.ini.tui.tmp`, all in that game folder. No other paths are accepted.
- Ops: `ping`, `stat`, `read` (chunks of up to 8192 raw bytes, hex-encoded; see Chunking for the Luau limit), `write_begin` / `write_chunk` / `write_commit` (writes the temp file, checks an optional expected mtime, then `MoveFileExW` with `MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH` over `truekeys.ini`), `write_abort`, and `backup` (copies `truekeys.ini` to `truekeys.ini.bak` only when the backup is missing).
- Phase 1 uses only `stat` and `read`. Phase 2 uses the write ops. Phase 3 uses the commit mtime check (`changed_on_disk`) and the close prompt. Phase 4 uses `backup` and reads `ini` / `backup`. The Luau script never writes files directly.
- Chunking: the host event bus allows 32,768 bytes of JSON, but VISE's Luau event bridge caps one string at 16,384 bytes host -> Luau (`max_data_string_bytes`) and 4,096 bytes Luau -> host (`max_event_string_bytes`). A bigger string is dropped with `Host event ... dropped: payload is not valid JSON or exceeds Luau data limits`. The reply cap allows up to 7,168 raw bytes per read; the script uses 4,096-byte chunks (8,192 hex characters plus the reply header, about 8.2 KiB), so hex decoding also stays inside the Luau step budget. Write requests from Luau use at most 2,000 raw bytes per `write_chunk`: 4,000 hex characters plus the header stay under 4 KiB. The real `truekeys.ini` is about 40 KB (587 lines, CRLF, ASCII), so a read takes 10 chunk events and a write about 21. Bytes are moved raw, so CRLF and encoding stay byte-for-byte the same.
- Luau step budget: one callback may run at most about 120,000 steps (`a callback ran past 120000 steps`). The script parses the file and builds the page rows in small slices from the tick handler, not in the event callback. Keep new work out of event callbacks too.
- Section headers in the real file can have a suffix: `[aim : -]`, `[wheel : -]`, `[car : vehicle]`. The base name before ` : ` is the section. The Native tab shows a visible "Restart needed" note.

## VISE facts the script uses

VISE repo is `letilav0/VISE`; kit docs at `docs/ui/kit.md` and `docs/ui/gallery.md`.

- `local UI = require("ui_kit")`, `vise.on_tick(UI.tick)`.
- `UI.page({ title = "Keybinds", tabs = { { name = "...", rows = { ... } } } })` draws the purple Settings-look page: title, tab bar (LB/RB or Q/E change tab), rows on the left, the highlighted row's description on the right.
- Row builders: `UI.header(label)` (a section heading, skipped by the highlight), `UI.action(label, fn, opts)` (with `desc`, `locked`, `detail`), `UI.toggle`, `UI.slider`, `UI.choice`, `UI.info`. Rows take `id` for `page:list():value(id)` / `set_value(id, v)`.
- Queries: `UI.confirm(title, body, function(yes) end)`; `UI.notify(text)`.
- `UI.register("Keybinds", page, { desc = "..." })` puts the page on the shared Mods page (F10 / LB+RB). No own hotkey is needed.
- The kit stops drawing at 360 sprites per frame (the game allows 400, shared by all scripts); each letter is one sprite. A page as full as the game's Settings page reaches about 625 and gets cut off. Keep a page within about 105–351 sprites. A description/detail stops drawing at the 360th sprite, so keep it to about 200 characters.
- Scripts live in the game's `scripts` folder; the kit is in the game's `scripts/lib`. VISE runs 8 scripts per folder unless configured otherwise.
- File read/write: VISE 0.6.2 and 0.7.1 give Luau no file API (no `io` library, no `vise.fs`). All file access goes through the companion plugin (see above). Before Phase 2, still read the VISE docs and `sdk/luau/vise.d.luau` (from the VISE repo or the player's VISE install) for the raw key-press and input-blocking APIs (for example `vise.input`), and use the real API names. Do not guess function names.

## Product specification

### Tabs and sections

Grouped state tabs, in this order and with these readable names:

- **On foot**: Foot `[foot]`, Aiming `[aim]`, Weapon wheel `[wheel]`, Minigame `[minigame]`, and layer **Talk** `[talk]`
- **Vehicles**: Vehicle `[vehicle]`, Car `[car]`, Motorbike `[motorbike]`, Bicycle `[bicycle]`, Boat `[boat]`, Helicopter `[heli]`, Plane `[plane]`, Passenger `[passenger]`, and layers **Throttle** `[throttle]`, **Radio** `[radio]`, **Radio tabs** `[radio_tabs]`
- **Menus & map**: Menu `[menu]`, Map `[map]`
- **Native**: Native `[native]`, with a visible "restart needed" note
- **Common**: Common `[common]`

Rules: a layer section's heading is marked as a layer. A section with no key lines is hidden; a tab with no visible sections is hidden. `[options]`, `[mouse]` and `[groups]` are never shown. Inside a tab, sections appear in table order, each with a non-selectable `UI.header` heading and its rows in file order.

### Rows

- One row per `Key = ...` line in a shown section (`UI.action`, keyed by section + line).
- Row label = the right side of `=` (the actions), shortened to about 40 characters if long. Row value = the current key (left side). Strip inline trailing comments from the label.
- Description line = the comment line directly above the bind in the file (with `#` stripped); if none: `Sets <actions> in <section>.` Keep it under about 200 characters.
- Rows show the key as the value; selecting a row starts capture (Phase 2).

### Key capture

- Selecting a row shows a "Press any key now" state. Any keyboard key, mouse button or wheel notch sets the bind, written in truekeys key naming (for example `Mouse1`, `Mouse2`, `Mouse3`, `WheelUp`, `WheelDown`, `Esc`, `Tab`, `LCtrl`, `Space`, `Enter`, `Num8`, `F13`). Check truekeys' accepted key names before mapping.
- Esc alone cancels capture and changes nothing. Backspace alone does not clear a bind.
- The captured press must be swallowed: it must not move the kit's page, must not reach truekeys, and must not trigger a game action. In Phase 2, first check what VISE offers to block or consume input while a page is open and how truekeys treats keys while the game menu is active. If a press cannot be blocked reliably, stop and report it with the safest fallback instead of shipping a version that leaks presses.
- Only the left side of the line changes. The right side, inline comments, spacing around `=`, line order, other comments and every other line stay byte-for-byte the same.

### Pending changes and Apply

- A captured key is a pending change, marked visibly on the row. Pending changes stay while switching tabs.
- **Apply** writes `truekeys.ini` once, for all pending changes: write a temp file next to it, then rename over the original. Keep the file's line endings and encoding.
- Conflict check on capture, same section only (W in On foot and W in Car is normal and not flagged): if the new key is already on another line of the same section, show a message that names the other bind and asks: overwrite, or pick another key.
- Closing the page with pending changes asks: Apply / Discard / Cancel.
- If `truekeys.ini` changed on disk since the page opened or last applied, re-read it and tell the player before writing; do not silently drop their pending keys.
- `[native]` rows can be edited like others, with the visible "restart needed" note.

### Reset and backup

- First run: copy the original `truekeys.ini` to a backup file next to it, only if that backup does not exist yet. Never overwrite an existing backup.
- "Reset tab to defaults" resets the current tab's keys to the keys in the backup file, as pending changes. Apply saves them. Use the page's `extra` hint (Y / F) with a `UI.confirm`, like the VISE settings example.

### Keyboard image (Phase 5)

- Drawn in code from key boxes and text — no picture files. One keyboard for the selected row's section, only the keys that section uses, the selected row's key highlighted; updates as soon as a bind changes.
- Shows on state tabs only; hidden on Native and Common. Mouse buttons shown as a small extra beside the keyboard.
- Must stay inside the 360-sprite budget together with the rows and description.

### Phases (each has a checkbox at the top of its section; tick it when done)

1. `Phase 1: Read truekeys.ini and show rows` — find `truekeys.ini` next to the game; parse sections and bind lines; show grouped tabs, section headings, rows, values and description lines; hide empty sections/tabs; no writing. Done when the page shows real binds from the file and the file is untouched.
2. `Phase 2: Key capture, pending changes and Apply` — press-any-key capture with swallowed presses, Esc cancel, truekeys key naming, pending marks, Apply with atomic save; one line changed only; stays in the sprite budget. Done when a key can be changed, applied, and only that key changed in the file.
3. `Phase 3: Conflict warning, close prompt and file-changed check` — same-section conflict confirm; Apply/Discard/Cancel when closing with pending changes; re-read and warn when the file changed on disk. Done when each case is handled without data loss.
4. `Phase 4: Backup and reset to defaults` — original backup on first run; Reset tab to defaults as pending changes; Apply saves. Done when the backup is made once and reset restores the backup's keys for that tab.
5. `Phase 5: Keyboard image` — the keyboard drawn in code beside the page as specified. Done when it shows the selected row's section keys, highlights the selected key, updates on bind change, and the frame stays under the sprite limit.

## Phases

Each phase has a checkbox at the top of its section. Tick it when the phase is done. Start a phase only when the session message names it, for example `Implement Phase 1: Read truekeys.ini and show rows`. All file reads, writes, renames and backups go through the companion plugin's event ops (see [Companion plugin](#companion-plugin-truekeys_ui_bridgeasi)).

### Phase 1: Read truekeys.ini and show rows

- [x] Done.

Find `truekeys.ini` next to the game; parse sections and bind lines; show grouped tabs, section headings, rows, values and description lines; hide empty sections/tabs; no writing.

**Done when:** the page shows real binds from the file and the file is untouched.

**Implemented:** the script reads `truekeys.ini` through the plugin (`stat` + 4,096-byte `read` chunks), parses section headers with or without a ` : layer/parent` suffix (for example `[aim : -]`, `[car : vehicle]`), and hides empty sections and tabs. Rows show the key in `badge`. The Native tab has the note "Restart needed". If the plugin or file is missing, the page shows a status tab with the reason. Parsing and row building run in slices per tick, so the 40 KB file stays within the Luau callback step budget. The Mods page shortcut (F10, or real pad LB + RB) ignores truekeys' Tab to LB and E to RB remaps, so holding Tab and pressing E does not open the Mods page.

### Phase 2: Key capture, pending changes and Apply

- [ ] Not done yet.

Press-any-key capture with swallowed presses, Esc cancel, truekeys key naming, pending marks, Apply with atomic save; one line changed only; stays in the sprite budget.

**Done when:** a key can be changed, applied, and only that key changed in the file.

**Plugin ops:** `write_begin`, `write_chunk`, `write_commit`, `write_abort`.

### Phase 3: Conflict warning, close prompt and file-changed check

- [ ] Not done yet.

Same-section conflict confirm; Apply/Discard/Cancel when closing with pending changes; re-read and warn when the file changed on disk.

**Done when:** each case is handled without data loss.

**Plugin ops:** the `write_commit` expected-mtime check (`changed_on_disk`) and `stat` / `read` for re-reading the file.

### Phase 4: Backup and reset to defaults

- [ ] Not done yet.

Original backup on first run; Reset tab to defaults as pending changes; Apply saves.

**Done when:** the backup is made once and reset restores the backup's keys for that tab.

**Plugin ops:** `backup`, and `stat` / `read` with `ini` or `backup`.

### Phase 5: Keyboard image

- [ ] Not done yet.

The keyboard drawn in code beside the page as specified.

**Done when:** it shows the selected row's section keys, highlights the selected key, updates on bind change, and the frame stays under the sprite limit.

## Out of scope (all phases)

- No changes to the real game Settings menu, no XML, no Native Settings.
- No own hotkey binding (`UI.register` only).
- No settings saved in `vise.storage`, no extra pages.
- No extra files, except the Phase 4 backup of `truekeys.ini` (`truekeys.ini.bak`) and the temporary write file (`truekeys.ini.tui.tmp`) used by the plugin.
