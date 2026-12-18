# AGENTS.md — truekeys-ui

Guide for the coding agent in this repo. Read this file, `ROADMAP.md` and `AGENTS.local.md` first.

## Project purpose

This repo holds the VISE UI kit (Luau) mod for GTA VI on PC with VODKA + VISE + truekeys. It adds a purple Settings-style page titled **Keybinds** on the shared Mods page, where the player changes keybinds of the truekeys mod inside the game.

- `ROADMAP.md` is the full product spec and the 5 phases. Read it before any change.
- `scripts/truekeys_keybinds.luau` is the mod script (Luau, VISE UI kit). Players copy it into the launcher's `scripts` folder (the VISE kit is in `scripts/lib`).
- `plugin/` is a small C++20 companion VISE plugin, `truekeys_ui_bridge.asi`. VISE's Luau sandbox has no file API, so the plugin gives the script read, write, stat and backup access to `truekeys.ini`. Build it with `plugin/build.sh`. Protocol details: `plugin/README.md`.
- `tests/fixtures/truekeys.ini` is a hand-written test stub. It is not a real config.
- `AGENTS.local.md` holds the paths on this computer (game folder, launcher scripts and plugins folders). It is local-only and gitignored.

## How later sessions start

A later session gets one short line, for example:

- `Implement Phase 1: Read truekeys.ini and show rows`
- `Implement Phase 2: Key capture, pending changes and Apply`
- `Implement Phase 3: Conflict warning, close prompt and file-changed check`
- `Implement Phase 4: Backup and reset to defaults`
- `Implement Phase 5: Keyboard image`

Do only the phase named in that line. Read the phase section in `ROADMAP.md` for its scope, exact titles and "Done when" criteria. The phase titles are used verbatim; do not change them.

Current state: Phase 0 (baseline) and Phase 1 (read `truekeys.ini` and show rows) are done. Next is Phase 2.

## The one rule: truekeys.ini is the only source of truth

- Read keybinds from `truekeys.ini` next to the game exe. Write changes back to `truekeys.ini`.
- Do not store settings in the mod, in `vise.storage`, or in extra files. The only extra file allowed is the backup of the original `truekeys.ini` (Phase 4).
- All file reads and writes go through the companion plugin's events (`truekeys_ui.request` / `truekeys_ui.response`). VISE Luau has no file API: do not use `io`, do not guess `vise.fs` or similar names.
- When a key changes, change only the left side of that one line. The right side, inline comments, spacing around `=`, line order, other comments and every other line stay byte-for-byte the same.
- Keep line endings and encoding of the file. The plugin moves raw bytes, so CRLF and encoding stay intact if the script only edits the needed bytes.
- Never copy truekeys source code or its default `truekeys.ini` into this repo. truekeys is GPL-3.0; VISE is MIT. Write any fixture or sample from scratch.

## truekeys facts the spec uses

- `truekeys.ini` format: `Key = ACTION ...` lines inside `[section]` headers. `#` starts a comment.
- Section headers in the real file can have a suffix: `[aim : -]`, `[wheel : -]`, `[menu : -]`, `[car : vehicle]`, `[radio : -]`. The base name before ` : ` is the section. `[foot]`, `[vehicle]`, `[native]`, `[common]` have no suffix.
- Player state sections: `[common]`, `[foot]`, `[aim]`, `[wheel]`, `[vehicle]`, `[car]`, `[motorbike]`, `[bicycle]`, `[boat]`, `[heli]`, `[plane]`, `[passenger]`, `[menu]`, `[map]`, `[minigame]`.
- Layer sections: `[throttle]`, `[radio]`, `[talk]`, `[radio_tabs]`.
- Helpers/settings, never shown as rows: `[options]`, `[mouse]`, `[groups]`. `[native]` is shown as its own tab with a "restart needed" note. Unknown sections (for example `pool_ball`, `pool_cue`, `radio_episodes`) are ignored.
- A bind: left of `=` is the key (`W`, `Mouse1`, `WheelUp`, `LCtrl`, `Num8`, `F13` ...). Right of `=` is one or more actions/targets (`@LS_UP`, `weapon:prev`, `key:Esc`, `tap:key:Tab`, `MOVE_UD*-1 MOVE_UP_ONLY`, `layer:talk`, `level:+0.05`, empty). The right side can have an inline `#` comment.
- The same key appears in many sections on purpose (W in On foot, Vehicles and Native). A change touches only that one line.
- truekeys reads the file live: saved changes apply within 1 second. Exception: `[native]` lines apply only after a game restart.
- Real file on this computer (Dec 2026): 587 lines, 40,378 bytes, CRLF, ASCII, 319 binds, 52 inline comments, 18 empty right sides. Do not hardcode these numbers.

## Companion plugin (truekeys_ui_bridge.asi)

- C++20, built with `plugin/build.sh`. It uses the VISE 0.6.2 SDK headers (C ABI 1.7) and only the ABI 1.3 host event bus, so it loads on VISE 0.6.2 (installed in VODKA) and on newer 0.7.x hosts. Do not switch to the 0.7.1 headers (ABI 1.8): the plugin would refuse to load on 0.6.2.
- It talks to Luau over the VISE host event bus:
  - Luau sends `vise.events.emit("truekeys_ui.request", "<request>")`.
  - The plugin answers with `host->emit_event("truekeys_ui.response", "<response>", VISE_EVENT_EMIT_DEFERRED)`. The answer arrives on a later script tick.
  - Payloads are JSON strings holding plain ASCII text. Request: `<op> <id> [args]`. Response: `ok <id> [fields]` or `err <id> <code> [details]`.
- Full protocol and fields: `plugin/README.md`. Keep it in sync when you change the plugin or the script's request code.
- Ops: `ping`, `stat`, `read` (up to 8192 raw bytes per chunk, hex-encoded), `write_begin`, `write_chunk`, `write_commit` (optional expected mtime check, then temp file renamed with `MoveFileExW(MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)`), `write_abort`, `backup` (copies to `truekeys.ini.bak` only if missing).
- Event string limits (VISE Luau bridge, 0.6.2 and 0.7.x): host -> Luau event strings are capped at 16384 bytes (`max_data_string_bytes`) and Luau -> host strings at 4096 bytes (`max_event_string_bytes`). A host event over the cap is dropped with `Host event '<name>' dropped: payload is not valid JSON or exceeds Luau data limits`; the script then sees no reply and times out. The reply cap allows up to 7168 raw bytes per read; the script uses `CHUNK = 4096` (8192 hex chars, reply about 8.2 KiB) so `hex_to_bytes()` also stays well inside the Luau step budget. Never raise the read chunk to 8192: its reply is 16411 characters and gets dropped. In Phase 2, a `write_chunk` request from Luau must carry at most 2000 raw bytes (4000 hex chars plus header under 4096). Keep replies as single strings; Luau also caps event data at 512 nodes and depth 8.
- Luau callback step budget: one callback may run at most about 120000 steps (the game log says `a callback ran past 120000 steps; split long work across ticks with vise.wait(0) or vise.timer.after`). Too much work in one event callback kills the load. Do file parsing and UI row building in small slices from the tick handler (`PARSE_LINES_PER_TICK = 24`, `BUILD_ROWS_PER_TICK = 20` in the script), not inside the event callback. Keep write chunks small too and do not build a full page in one callback.
- Game folder: VODKA runs the game image inside `vodka.exe`, so `GetModuleFileNameW` returns the VODKA folder, not the game folder. The plugin picks the first folder that has `truekeys.ini` from: a `.exe` path on the process command line (VODKA: `vodka.exe run "…\game_scarlett_master.exe"`), the process exe folder, `paths.gameDir` in `%APPDATA%\app.skuza.vodka\launcher-config.json`, the current folder. If none has the file, it uses the first folder that exists and `stat` / `read` report it missing. It logs `truekeys_ui_bridge: game folder <path> (...)` at startup.
- Files: only `truekeys.ini`, `truekeys.ini.bak` and `truekeys.ini.tui.tmp`, all in that game folder. Never add path arguments to the protocol.
- If another program (or a test) keeps `truekeys.ini` open, `MoveFileExW` fails: commit returns `err <id> io_error` and logs a WARN with the Win32 error. Close streams before commit.
- Phase 1 uses only `stat` and `read`. Phase 2 adds the write ops; Phase 3 uses the commit mtime check; Phase 4 uses `backup`. Do not call write or backup ops from the script before the phase that needs them.
- Build output: `plugin/build/Release/truekeys_ui_bridge.asi`. Offline load check after building:
  `plugin/.sdk/sdk/bin/vise-sdk-host.exe "$(cygpath -w "$PWD/plugin/build/Release/truekeys_ui_bridge.asi")"` — it logs `truekeys_ui_bridge: ready` and `stopped`, then exits cleanly.

## VISE kit usage and docs

- VISE repo: `letilav0/VISE` (MIT). Kit docs: `docs/ui/kit.md` and `docs/ui/gallery.md` in that repo. Example pages: `scripts/examples/ui_kit_settings.luau`. Type definitions: `sdk/luau/vise.d.luau`. The installed kit is `scripts/lib/ui_kit.luau` (with `ui_kit_page.luau`, `ui_kit_parts.luau`, `ui_kit_pause.luau`, `ui_kit_input.luau` next to it).
- Calls the script uses now:
  - `local UI = require("ui_kit")`, `vise.on_tick(UI.tick)`.
  - `UI.page({ title = "Keybinds", tabs = { { name = "...", rows = { ... } } } })`.
  - `UI.header(label)` is a section heading (skipped by the highlight). `UI.info(label, text)` is a non-selectable row with its text on the right. `UI.action(label, fn, opts)` is a selectable row; `opts` takes `id`, `desc`, `locked`, `badge`.
  - **Row value = `badge`.** On an action row the key is shown on the right with `badge = key`. `value` is only for toggle, slider and choice rows.
  - The highlighted row's description comes from `desc` (under about 200 characters).
  - Replacing tabs on an open page: `page.tabs = {}`, `page.tab = 1`, `page.tab_scroll = 0`, then `page:add_tab({ name = ..., rows = ... })` for each tab, then `page:set_tab(1)`. Keep the same page object passed to `UI.register`.
  - `UI.register("Keybinds", page, { desc = "..." })` puts the page on the shared Mods page (F10 / LB + RB). The mod needs no own hotkey.
  - `vise.events.on(name, fn)` / `vise.events.emit(name, payload)`; `vise.log(text)`.
  - Page `extra` hint (Y / F) with `on_key = function(page, action, row) end` and `UI.confirm` (Phase 4), as in the VISE settings example.
- Mods shortcut fix: the kit opens the shared Mods page on F10 or LB + RB, and for LB + RB it reads the game's control actions. truekeys maps Tab to LB (`Tab = key:F13`, `F13 = FRONTEND_LB GAME_MENU_TAB_LEFT`) and E to RB (`E = FRONTEND_RB GAME_MENU_TAB_RIGHT`), so holding Tab (the wheel) and pressing E opened the Mods page. The script replaces `UI.input.combo` for the `mods` binding only: it checks `vise.input.is_down(UI.mods_key)` for the key and `vise.input.pad_is_down` for the real pad buttons, not the game's control actions. Keep this override; do not go back to the kit's game-action read for that binding.
- Before Phase 2, read the VISE docs and `sdk/luau/vise.d.luau` for raw key input and for blocking input while a page is open (for example `vise.input`). Use real API names; do not guess function names.

## Coding rules

- Luau: one script (`scripts/truekeys_keybinds.luau`), one page (`Keybinds`), registered only with `UI.register`. No own hotkey binding. No game Settings menu changes, no XML, no Native Settings, no extra pages.
- The mod stores no settings of its own. No `vise.storage` for this mod.
- Sprite budget: the kit stops drawing at 360 sprites per frame (each letter is one sprite). Keep the page within about 105–351 sprites. Keep row descriptions and detail bodies at about 200 characters or less (the current script clips labels to 40 and descriptions to 200).
- `[options]`, `[mouse]` and `[groups]` are never shown. Empty sections and empty tabs are hidden. Unknown sections are ignored. The Native tab has a visible "Restart needed" info row.
- One row per `Key = ...` line in a shown section, in file order. Row id is `<section>:<file line number>`. Row label is the right side without the inline comment (clipped to 40 characters); empty right side shows `(no action)`. Row value is the key. Description is the comment line directly above the bind (`#` stripped), else `Sets <actions> in <Section>.`
- Section headers may have a ` : suffix` (layer or parent) in the file; use the base name before ` : `.
- Do not break earlier phases. Phase 1 must stay read-only (no write or backup requests).
- Plugin rules: fixed file names only in the game exe folder; raw bytes only; keep temporary file next to `truekeys.ini`; atomic rename; never overwrite an existing backup; plain ASCII in protocol payloads (hex for bytes); keep the event names and request syntax stable so the script and plugin stay in sync.

## Build, deploy and ask the user to test

After every change to the script or the plugin, always fully build it and put it into the launcher, then tell the user what to test. Do not stop at a syntax check.

1. **Build the script:** run a Luau syntax check (see below).
2. **Build the plugin** when `plugin/` changed: run `./plugin/build.sh` from the repo root. It downloads the VISE 0.6.2 SDK headers once into `plugin/.sdk/` (gitignored), configures CMake with Visual Studio 2022 (x64) and builds `plugin/build/Release/truekeys_ui_bridge.asi`. Run the offline host check on it.
3. **Deploy to the launcher** (VODKA on this computer; exact paths and copy commands are in `AGENTS.local.md`):
   - Copy `scripts/truekeys_keybinds.luau` into the VODKA `scripts` folder. Luau scripts hot-reload.
   - Copy `plugin/build/Release/truekeys_ui_bridge.asi` into the VODKA `plugins` folder. VISE loads plugins at game start (`enable_plugin_watch = false`), so the game must be restarted after a plugin change.
   - Check that each copied file is the same as the repo file (`cmp` or matching SHA-256).
   - If a folder is missing or a copy fails, say so plainly and give the user the exact copy command.
4. **Tell the user what to test:** start the game through the launcher, the keys to press, what to look at or try, and the expected result. Ask the user to report what they saw and to send lines about `truekeys_keybinds`, `truekeys_ui_bridge` or `ui_kit` from `vise.log` if something fails.

## How to verify changes

- Run a Luau syntax check if a checker is installed (`luau-compile` / `luau-analyze` from the Luau CLI, or another checker). If none is installed, download the Luau CLI to the system temp folder (official release zip) and run `luau-compile --binary scripts/truekeys_keybinds.luau` there. `luau-analyze` will report `Unknown global 'vise'` and unknown `require` modules, which is expected. Remove temp files when done.
- For parser changes, a temporary Luau harness with stub `vise` and `ui_kit` tables can run the real script against `tests/fixtures/truekeys.ini` (and read the real `truekeys.ini` without writing it). Keep such harnesses in the temp folder, not in the repo.
- Plugin: `./plugin/build.sh` compiles with `/W4 /WX /permissive-`. The SDK's offline host `plugin/.sdk/sdk/bin/vise-sdk-host.exe` loads, ticks and shuts down the `.asi`. For file op tests, a small mock host can call `vise_plugin_init` and the subscribed event handler in a temp folder next to a copy of the fixture. Put a `truekeys.ini` copy in the mock exe folder (or pass a fake `run "<dir>\game.exe"` argument) so the plugin resolves that temp folder before it can fall back to the VODKA launcher config. Close any open test file stream before `write_commit`. In the mock, also check string limits: each request string sent from Luau must be <= 4096 bytes and each response string <= 16384 bytes; test against a copy of the real ~40 KB `truekeys.ini` to cover chunk boundaries.
- GTA VI and VISE cannot run in this workspace. Say plainly what was not verified by you: loading in VISE, drawing in the game, sprite counts, key capture, the event round trip in the game process, and how truekeys reacts to saved files. The user tests those in the game.

## When a phase is done

- Tick the checkbox at the top of that phase's section in `ROADMAP.md`: change `- [ ]` to `- [x]`.
- Report what changed, what was checked, and what could not be verified.
