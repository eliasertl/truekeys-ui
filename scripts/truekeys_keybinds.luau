-- truekeys_keybinds.luau
-- Place this file in the launcher's scripts folder (the VISE UI kit is in scripts/lib).
-- Open it from the shared Mods page: press F10 (or LB + RB), then pick "Keybinds".
--
-- Phase 1: read truekeys.ini next to the game exe through the companion plugin
-- truekeys_ui_bridge.asi (events "truekeys_ui.request" / "truekeys_ui.response")
-- and show the binds grouped by state tabs. This phase never writes a file.

local UI = require("ui_kit")

-- The kit opens its shared Mods page with F10 or LB + RB. For LB + RB it reads
-- the game's control actions, and truekeys makes Tab act as LB and E as RB
-- (Tab = key:F13, F13 = FRONTEND_LB GAME_MENU_TAB_LEFT; E = FRONTEND_RB
-- GAME_MENU_TAB_RIGHT). So holding Tab (the wheel) and pressing E looked like
-- LB + RB and opened the Mods page. For that one binding, read the F10 key and
-- the real pad buttons instead, so truekeys keys never open the Mods page.
local Input = UI.input
local orig_combo = Input.combo
local mods_combo_held = false

local function input_read(method, ...)
    if vise.input == nil then
        return false
    end
    local fn = vise.input[method]
    if fn == nil then
        return false
    end
    local ok, down = pcall(fn, ...)
    return ok and down == true
end

function Input.combo(id, key, pad)
    if id ~= "mods" then
        return orig_combo(id, key, pad)
    end
    local state = Input.state
    local down = false
    if state.test ~= nil then
        down = state.test["combo:" .. id] == true
    else
        if key ~= nil and state.keyboard_on and input_read("is_down", key) then
            down = true
            state.device = "keyboard"
        elseif pad ~= nil and #pad > 0 and input_read("pad_is_down", pad[1]) then
            down = true
            for i = 2, #pad do
                if not input_read("pad_is_down", pad[i]) then
                    down = false
                    break
                end
            end
            if down then
                state.device = "pad"
            end
        end
    end
    local fired = down and not mods_combo_held
    mods_combo_held = down
    return fired
end

local REQUEST_EVENT = "truekeys_ui.request"
local RESPONSE_EVENT = "truekeys_ui.response"
-- VISE's Luau event bridge drops a host event string over 16 KiB (16384 bytes;
-- max_data_string_bytes) and gives each callback a step budget (the game log
-- reports 120000 steps), so the script keeps every callback small.
-- One read reply is a JSON string:
-- "ok <id> <exists> <size> <mtime> <eof> <hex>". 4096 raw bytes = 8192 hex
-- characters, so the reply is about 8.2 KiB (well under 16 KiB) and
-- hex_to_bytes() stays well inside the step budget.
local CHUNK = 4096
local MAX_FILE = 4 * 1024 * 1024
local REQUEST_TIMEOUT = 4.0
-- The parser and the row builder run a slice per tick, not in the event
-- handler, so a 40 KB file never runs out of steps.
local PARSE_LINES_PER_TICK = 24
local BUILD_ROWS_PER_TICK = 20

-- Tabs and sections, in the order of the spec. Layer sections get " (layer)".
local TABS = {
    {
        name = "On foot",
        sections = {
            { id = "foot", name = "Foot" },
            { id = "aim", name = "Aiming" },
            { id = "wheel", name = "Weapon wheel" },
            { id = "minigame", name = "Minigame" },
            { id = "talk", name = "Talk", layer = true },
        },
    },
    {
        name = "Vehicles",
        sections = {
            { id = "vehicle", name = "Vehicle" },
            { id = "car", name = "Car" },
            { id = "motorbike", name = "Motorbike" },
            { id = "bicycle", name = "Bicycle" },
            { id = "boat", name = "Boat" },
            { id = "heli", name = "Helicopter" },
            { id = "plane", name = "Plane" },
            { id = "passenger", name = "Passenger" },
            { id = "throttle", name = "Throttle", layer = true },
            { id = "radio", name = "Radio", layer = true },
            { id = "radio_tabs", name = "Radio tabs", layer = true },
        },
    },
    {
        name = "Menus & map",
        sections = {
            { id = "menu", name = "Menu" },
            { id = "map", name = "Map" },
        },
    },
    {
        name = "Native",
        sections = {
            { id = "native", name = "Native", note = "Changes apply after restart" },
        },
    },
    {
        name = "Common",
        sections = {
            { id = "common", name = "Common" },
        },
    },
}

local SECTION_BY_ID = {}
for _, tab in ipairs(TABS) do
    for _, sec in ipairs(tab.sections) do
        SECTION_BY_ID[sec.id] = sec
    end
end

-- ---- text helpers ---------------------------------------------------------

local function is_space(b)
    return b == 32 or b == 9 or b == 10 or b == 11 or b == 12 or b == 13
end

local function trim(s)
    local first = string.find(s, "%S")
    if first == nil then
        return ""
    end
    local last = #s
    while last > first and is_space(string.byte(s, last)) do
        last -= 1
    end
    return string.sub(s, first, last)
end

local function clip(text, limit)
    if #text <= limit then
        return text
    end
    return string.sub(text, 1, limit - 3) .. "..."
end

local function hex_to_bytes(hex)
    if #hex % 2 ~= 0 then
        return nil
    end
    local bad = false
    local out = string.gsub(hex, "..", function(pair)
        local b = tonumber(pair, 16)
        if b == nil then
            bad = true
            return ""
        end
        return string.char(b)
    end)
    if bad then
        return nil
    end
    return out
end

-- ---- truekeys.ini parser --------------------------------------------------

local BOM = string.char(239, 187, 191)

-- "[foot]" or "[aim : -]" or "[car : vehicle]" (the suffix is the layer or parent).
-- Expects a trimmed line. Returns the base section name or nil.
local function section_header(t)
    if string.sub(t, 1, 1) ~= "[" then
        return nil
    end
    local close = string.find(t, "]", 2, true)
    if close == nil then
        return nil
    end
    local after = trim(string.sub(t, close + 1))
    if after ~= "" and string.sub(after, 1, 1) ~= "#" then
        return nil
    end
    local inside = string.sub(t, 2, close - 1)
    local colon = string.find(inside, ":", 1, true)
    if colon ~= nil then
        inside = string.sub(inside, 1, colon - 1)
    end
    inside = trim(inside)
    if inside == "" or string.find(inside, "[^%w_]") ~= nil then
        return nil
    end
    return inside
end

local function comment_text(t)
    local s = string.match(t, "^#+(.*)$")
    if s == nil then
        return nil
    end
    s = trim(s)
    if s == "" then
        return nil
    end
    return s
end

local function new_binds()
    local binds = {}
    for _, tab in ipairs(TABS) do
        for _, sec in ipairs(tab.sections) do
            binds[sec.id] = {}
        end
    end
    return binds
end

local function parse_line(p, line, line_no)
    local t = trim(line)
    if t == "" then
        p.prev_comment = nil
        return
    end
    if string.sub(t, 1, 1) == "#" then
        p.prev_comment = comment_text(t)
        return
    end
    local header = section_header(t)
    if header ~= nil then
        p.current = if SECTION_BY_ID[header] ~= nil then header else nil
        p.prev_comment = nil
        return
    end
    local eq = string.find(line, "=", 1, true)
    local key = if eq ~= nil then trim(string.sub(line, 1, eq - 1)) else nil
    if p.current ~= nil and key ~= nil and key ~= "" then
        local right = string.sub(line, eq + 1)
        local hash = string.find(right, "#", 1, true)
        if hash ~= nil then
            right = string.sub(right, 1, hash - 1)
        end
        local actions = trim(right)
        local sec = SECTION_BY_ID[p.current]
        local label = if actions ~= "" then actions else "(no action)"
        local desc = p.prev_comment
        if desc == nil then
            desc = "Sets " .. label .. " in " .. sec.name .. "."
        end
        table.insert(p.binds[p.current], {
            id = p.current .. ":" .. line_no,
            line = line_no,
            key = key,
            actions = actions,
            label = clip(label, 40),
            desc = clip(desc, 200),
        })
    end
    p.prev_comment = nil
end

local parser = nil
local builder = nil
local start_build = nil -- assigned below, after the page exists

local function start_parse(text)
    builder = nil
    parser = {
        text = text,
        pos = 1,
        line_no = 1,
        current = nil,
        prev_comment = nil,
        binds = new_binds(),
        done = false,
    }
end

-- Parses up to PARSE_LINES_PER_TICK lines of the file. Runs from the tick
-- handler, so one callback never runs out of Luau steps.
local function parse_step()
    if parser == nil or parser.done then
        return
    end
    local text = parser.text
    local n = #text
    local count = 0
    while parser.pos <= n and count < PARSE_LINES_PER_TICK do
        local nl = string.find(text, "\n", parser.pos, true)
        local line
        if nl ~= nil then
            line = string.sub(text, parser.pos, nl - 1)
            parser.pos = nl + 1
        else
            line = string.sub(text, parser.pos)
            parser.pos = n + 1
        end
        if string.sub(line, -1) == "\r" then
            line = string.sub(line, 1, -2)
        end
        local line_no = parser.line_no
        if line_no == 1 and string.sub(line, 1, 3) == BOM then
            line = string.sub(line, 4)
        end
        parse_line(parser, line, line_no)
        parser.line_no += 1
        count += 1
    end
    if parser.pos > n then
        parser.done = true
        if start_build ~= nil then
            start_build(parser.binds, n)
        end
    end
end

-- ---- page -----------------------------------------------------------------

local page = UI.page({
    title = "Keybinds",
    tabs = {
        {
            name = "Loading",
            rows = {
                UI.header("Loading keybinds..."),
            },
        },
    },
})

local function set_page_tabs(tabs)
    page.tabs = {}
    page.tab = 1
    page.tab_scroll = 0
    for _, t in ipairs(tabs) do
        page:add_tab(t)
    end
    if #page.tabs > 0 then
        page:set_tab(1)
    end
end

local function show_status(title, detail)
    set_page_tabs({
        {
            name = "Keybinds",
            rows = {
                UI.header(title),
                UI.action("Reason", nil, { locked = true, desc = clip(detail, 200) }),
            },
        },
    })
end

local function fail(title, detail)
    vise.log("truekeys_keybinds: " .. title .. ": " .. detail)
    show_status(title, detail)
end

local function error_detail(code)
    if code == "no_reply" then
        return "The truekeys_ui_bridge plugin did not answer. Put truekeys_ui_bridge.asi in the VODKA plugins folder and restart the game."
    elseif code == "no_file" then
        return "truekeys.ini was not found next to the game exe."
    elseif code == "io_error" then
        return "Windows could not access truekeys.ini."
    elseif code == "not_ready" then
        return "The truekeys_ui_bridge plugin could not find the game folder."
    elseif code == "bad_request" then
        return "The truekeys_ui_bridge plugin refused the request."
    end
    return "Error: " .. tostring(code)
end

local function fail_code(code)
    fail("Keybinds not loaded", error_detail(code))
end

-- ---- building the page rows, a slice per tick -----------------------------

local function finish_build(b)
    builder = nil
    if #page.tabs == 0 then
        show_status("No keybinds found", "truekeys.ini has no keybinds in the sections this page shows.")
    else
        page:set_tab(1)
    end
    vise.log(("truekeys_keybinds: loaded %d bytes, %d tabs, %d rows"):format(b.bytes, #page.tabs, b.added_rows))
end

local function build_step()
    if builder == nil or builder.done then
        return
    end
    local b = builder
    local budget = BUILD_ROWS_PER_TICK
    while budget > 0 do
        local tabcfg = TABS[b.tab]
        if tabcfg == nil then
            b.done = true
            break
        end
        local seccfg = tabcfg.sections[b.sec]
        if seccfg == nil then
            b.tab += 1
            b.sec = 1
            b.section_open = false
            b.bind_at = 0
            b.list = nil
        elseif not b.section_open then
            local list = b.binds[seccfg.id]
            if list ~= nil and #list > 0 then
                if b.list == nil then
                    b.list = page:add_tab({ name = tabcfg.name, rows = {} })
                end
                local heading = seccfg.name
                if seccfg.layer then
                    heading ..= " (layer)"
                end
                b.list:add(UI.header(heading))
                budget -= 1
                if seccfg.note ~= nil then
                    b.list:add(UI.info("Restart needed", seccfg.note))
                    budget -= 1
                end
                b.section_open = true
                b.bind_at = 1
            else
                b.sec += 1
            end
        else
            local list = b.binds[seccfg.id]
            if list == nil or b.bind_at > #list then
                b.section_open = false
                b.bind_at = 0
                b.sec += 1
            else
                local bind = list[b.bind_at]
                b.list:add(UI.action(bind.label, nil, {
                    id = bind.id,
                    badge = bind.key,
                    desc = bind.desc,
                }))
                b.bind_at += 1
                b.added_rows += 1
                budget -= 1
            end
        end
    end
    if b.done then
        finish_build(b)
    end
end

start_build = function(binds, bytes)
    page.tabs = {}
    page.tab = 1
    page.tab_scroll = 0
    builder = {
        binds = binds,
        bytes = bytes,
        tab = 1,
        sec = 1,
        bind_at = 0,
        section_open = false,
        list = nil,
        added_rows = 0,
        done = false,
    }
end

-- ---- reading truekeys.ini through the bridge plugin -----------------------

local next_id = 0
local pending = nil -- { id, elapsed, on_ok, on_err }

local function request(op, args, on_ok, on_err)
    next_id += 1
    local id = next_id
    local text = op .. " " .. tostring(id)
    if args ~= nil and args ~= "" then
        text ..= " " .. args
    end
    pending = { id = id, elapsed = 0, on_ok = on_ok, on_err = on_err }
    vise.events.emit(REQUEST_EVENT, text)
end

local load = { offset = 0, size = 0, mtime = 0, chunks = {}, received = 0 }

local function finish_load(text)
    pending = nil
    start_parse(text)
end

local function request_chunk()
    request("read", tostring(load.offset) .. " " .. tostring(CHUNK) .. " ini", function(rest)
        local exists_s, size_s, mtime_s, eof_s, hex = string.match(rest, "^(%d+) (%d+) (%d+) (%d+) ?(.*)$")
        if exists_s == nil then
            fail("Bad reply", "The truekeys_ui_bridge plugin sent an unknown read answer.")
            return
        end
        if tonumber(exists_s) == 0 then
            fail_code("no_file")
            return
        end
        if tonumber(size_s) ~= load.size or tonumber(mtime_s) ~= load.mtime then
            fail("truekeys.ini changed", "The file changed while it was being read. Reload the script or restart the game and open the page again.")
            return
        end
        local bytes = hex_to_bytes(hex or "")
        if bytes == nil then
            fail("Bad file data", "The truekeys_ui_bridge plugin sent file data that could not be read.")
            return
        end
        table.insert(load.chunks, bytes)
        load.received += #bytes
        load.offset += #bytes
        if load.received > MAX_FILE then
            fail("truekeys.ini is too large", "The file is larger than 4 MB, so it was not loaded.")
            return
        end
        if tonumber(eof_s) == 1 or #bytes == 0 then
            finish_load(table.concat(load.chunks))
        else
            request_chunk()
        end
    end, function(code)
        fail_code(code)
    end)
end

local function request_stat()
    request("stat", "ini", function(rest)
        local exists_s, size_s, mtime_s = string.match(rest, "^(%d+) (%d+) (%d+)$")
        if exists_s == nil then
            fail("Bad reply", "The truekeys_ui_bridge plugin sent an unknown stat answer.")
            return
        end
        if tonumber(exists_s) == 0 then
            fail_code("no_file")
            return
        end
        local size = tonumber(size_s) or 0
        if size > MAX_FILE then
            fail("truekeys.ini is too large", "The file is larger than 4 MB, so it was not loaded.")
            return
        end
        load = { offset = 0, size = size, mtime = tonumber(mtime_s) or 0, chunks = {}, received = 0 }
        request_chunk()
    end, function(code)
        fail_code(code)
    end)
end

vise.events.on(RESPONSE_EVENT, function(payload)
    if pending == nil or type(payload) ~= "string" then
        return
    end
    local status, id_s, rest = string.match(payload, "^(%S+) (%d+) ?(.*)$")
    if status == nil or tonumber(id_s) ~= pending.id then
        return
    end
    local p = pending
    pending = nil
    local ok, err = pcall(function()
        if status == "ok" then
            p.on_ok(rest)
        elseif status == "err" then
            local code, detail = string.match(rest, "^(%S+) ?(.*)$")
            p.on_err(code or "error", detail or "")
        else
            p.on_err("bad_reply", "")
        end
    end)
    if not ok then
        fail("Keybinds error", "The page could not handle the answer from truekeys_ui_bridge: " .. tostring(err))
    end
end)

-- ---- tick -----------------------------------------------------------------

local started = false

local function pump(dt)
    if not started then
        started = true
        request_stat()
        return
    end
    if pending ~= nil then
        pending.elapsed += dt or 0
        if pending.elapsed > REQUEST_TIMEOUT then
            local p = pending
            pending = nil
            p.on_err("no_reply", "")
        end
    end
    local ok, err = pcall(function()
        parse_step()
        build_step()
    end)
    if not ok then
        parser = nil
        builder = nil
        fail("Keybinds error", "The page could not load truekeys.ini: " .. tostring(err))
    end
end

UI.register("Keybinds", page, { desc = "Change truekeys keybinds inside the game." })
vise.on_tick(pump)
vise.on_tick(UI.tick)
