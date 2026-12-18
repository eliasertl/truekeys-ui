# truekeys-ui bridge plugin

`truekeys_ui_bridge.asi` is a small companion plugin for the **Keybinds** page. VISE's Luau sandbox has no file API, so this plugin gives the script read, write, stat and backup access to `truekeys.ini` next to the game exe.

- Built for VISE 0.6.2 and newer 0.7.x (uses the VISE 0.6.2 SDK headers, C ABI 1.7; only the ABI 1.3 host event bus is used).
- The plugin is loaded by VISE from the launcher's `plugins` folder at game start (`enable_plugin_watch = false`, so restart the game after changing the `.asi`).
- Game folder: VODKA runs the game image inside `vodka.exe`, so the process exe is not in the game folder. The plugin picks the first folder that has `truekeys.ini` from this list:
  1. The folder of a `.exe` path on the process command line (VODKA: `vodka.exe run "…\game_scarlett_master.exe"`).
  2. The folder of the process exe (`GetModuleFileNameW`; direct launches).
  3. `paths.gameDir` from `%APPDATA%\app.skuza.vodka\launcher-config.json` (VODKA launcher config).
  4. The current folder.

  If none has `truekeys.ini`, it uses the first folder that exists and `stat` / `read` report the file missing. The chosen folder is logged at startup: `truekeys_ui_bridge: game folder <path> (...)`.
- Files it touches, all in that game folder:
  - `truekeys.ini` (read and atomic write)
  - `truekeys.ini.bak` (backup copy, only if missing)
  - `truekeys.ini.tui.tmp` (temporary file during a write; removed on commit, abort or shutdown)

## Build

Run from Git Bash:

```bash
plugin/build.sh
```

This downloads the VISE 0.6.2 SDK headers once into `plugin/.sdk/` (gitignored), configures CMake with Visual Studio 2022 (x64) and builds `plugin/build/Release/truekeys_ui_bridge.asi`. Needs curl, unzip, CMake 3.24+, Visual Studio 2022 with C++ and a Windows SDK.

Offline load check (the SDK package includes the host):

```bash
"$(cygpath -w "$PWD/plugin/.sdk/sdk/bin/vise-sdk-host.exe")" "$(cygpath -w "$PWD/plugin/build/Release/truekeys_ui_bridge.asi")"
```

It should log `truekeys_ui_bridge: ready` and exit cleanly. On a machine with VODKA installed, the host test has no game exe on its command line, so it finds the folder through the VODKA launcher config (or the current folder).

## Protocol

The script and the plugin talk over the VISE host event bus:

- Luau sends `vise.events.emit("truekeys_ui.request", "<request>")`.
- The plugin answers with `host->emit_event("truekeys_ui.response", "<response>", VISE_EVENT_EMIT_DEFERRED)`. The answer arrives on a later script tick.
- Payloads are JSON strings that hold plain ASCII text. Fields are separated by single spaces.

Request: `<op> <id> [args...]`
Response: `ok <id> [fields...]` or `err <id> <code> [details...]`

`<id>` is a decimal number chosen by the script. Responses with another id are ignored by the script.

| Request | Success response fields | Notes |
|---|---|---|
| `ping <id>` | `pong truekeys_ui_bridge 1` | Plugin present check |
| `stat <id> [ini\|backup]` | `<exists 0\|1> <size> <mtime_ms>` | `mtime_ms` is Unix time in ms (0 if missing) |
| `read <id> <offset> <length> [ini\|backup]` | `<exists> <size> <mtime_ms> <eof 0\|1> [hex]` | `length` is 0..8192 bytes; for Luau listeners keep the reply under 16384 bytes (at most 7168 raw bytes; the script uses 4096, see Limits). `hex` is the raw bytes, two hex digits per byte. Missing file: `0 0 0 1` |
| `write_begin <id>` | `<token>` | Opens `truekeys.ini.tui.tmp` for a new write |
| `write_chunk <id> <token> <hex>` | `<total_bytes>` | Appends raw bytes (hex) |
| `write_commit <id> <token> <expect_mtime_ms>` | `<size> <mtime_ms>` | `expect_mtime_ms = 0` skips the check. Otherwise the current `truekeys.ini` mtime must match, or the temp file is removed and the answer is `err changed_on_disk <exists> <size> <mtime_ms>`. Renames the temp file over `truekeys.ini` with `MoveFileExW(MOVEFILE_REPLACE_EXISTING \| MOVEFILE_WRITE_THROUGH)`. |
| `write_abort <id> <token>` | (none) | Closes and removes the temp file |
| `backup <id>` | `<created 0\|1> <exists 0\|1>` | Copies `truekeys.ini` to `truekeys.ini.bak` only when the backup does not exist. Never overwrites a backup |

Error codes: `bad_request`, `write_not_open`, `io_error`, `no_file`, `too_large`, `changed_on_disk`, `not_ready`.

Limits: the plugin accepts up to 8192 raw bytes per read or write chunk and 4 MB per file. The host event bus allows 32768 bytes of JSON, but VISE's Luau event bridge has smaller string limits: 16384 bytes host -> Luau (`max_data_string_bytes`) and 4096 bytes Luau -> host (`max_event_string_bytes`). A bigger string is dropped with `Host event '<name>' dropped: payload is not valid JSON or exceeds Luau data limits`.

- Read: a reply is one JSON string (`ok <id> <exists> <size> <mtime> <eof> <hex>`). The 16384-byte cap allows at most 7168 raw bytes per chunk, but the script uses `CHUNK = 4096` (8192 hex characters plus header, about 8.2 KiB) so `hex_to_bytes()` stays well inside the Luau callback step budget (one callback may run about 120000 steps; parsing and row building run in slices per tick).
- Write: a `write_chunk` request comes from Luau, so it must stay under 4096 bytes. Use at most 2000 raw bytes per chunk (4000 hex characters plus the header stay under 4096).

The real `truekeys.ini` is about 40 KB (587 lines, CRLF, ASCII): a read takes 10 chunk events and a write about 21. Bytes are moved raw, so CRLF and encoding stay byte-for-byte the same.
