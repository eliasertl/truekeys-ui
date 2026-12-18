// truekeys_ui_bridge.cpp
// Companion VISE plugin for the truekeys-ui Keybinds page.
//
// VISE's Luau sandbox has no file API, so this small native plugin gives the
// Luau script read, write (temp file + rename), stat and backup access to
// truekeys.ini next to the game exe.
//
// It talks to Luau over the VISE host event bus (C ABI 1.3):
//   request  event "truekeys_ui.request"  (Luau -> plugin)
//   response event "truekeys_ui.response" (plugin -> Luau)
// Payloads are plain ASCII text in a JSON string. See plugin/README.md.
//
// Built against the VISE 0.6.2 SDK headers (ABI 1.7) so it loads on VISE
// 0.6.2 and newer 0.7.x hosts. Uses only the ABI 1.3 event functions.

#include <vise.hpp>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>

#include <algorithm>
#include <charconv>
#include <cstdint>
#include <cstdio>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace {

constexpr std::string_view kRequestEvent = "truekeys_ui.request";
constexpr std::string_view kResponseEvent = "truekeys_ui.response";
constexpr const wchar_t* kIniName = L"truekeys.ini";
constexpr const wchar_t* kBackupName = L"truekeys.ini.bak";
constexpr const wchar_t* kTempName = L"truekeys.ini.tui.tmp";
constexpr std::size_t kMaxChunk = 8192;
constexpr std::uint64_t kMaxFileBytes = 4u * 1024u * 1024u;

struct FileInfo {
    bool exists = false;
    std::uint64_t size = 0;
    std::uint64_t mtime_ms = 0;
};

struct BridgeState {
    vise::Host host{nullptr};
    vise_handle_t subscription{};
    bool paths_ready = false;
    std::filesystem::path ini_path;
    std::filesystem::path backup_path;
    std::filesystem::path temp_path;
    bool writing = false;
    std::uint32_t token = 0;
    std::uint32_t next_token = 1;
    std::uint64_t written = 0;
    std::ofstream out;
};

BridgeState g;

void log_line(vise_log_level_t level, std::string_view text) {
    if (g.host)
        g.host.log(level, text);
}

// ---- text helpers ---------------------------------------------------------

bool all_digits(std::string_view s) {
    if (s.empty())
        return false;
    for (const char c : s) {
        if (c < '0' || c > '9')
            return false;
    }
    return true;
}

bool parse_u64(std::string_view s, std::uint64_t& out) {
    if (s.empty())
        return false;
    out = 0;
    const char* first = s.data();
    const char* last = s.data() + s.size();
    const auto res = std::from_chars(first, last, out);
    return res.ec == std::errc{} && res.ptr == last;
}

bool parse_u32(std::string_view s, std::uint32_t& out) {
    std::uint64_t v = 0;
    if (!parse_u64(s, v) || v > 0xFFFFFFFFu)
        return false;
    out = static_cast<std::uint32_t>(v);
    return true;
}

std::vector<std::string_view> split_ws(std::string_view s) {
    std::vector<std::string_view> out;
    std::size_t i = 0;
    while (i < s.size()) {
        while (i < s.size() && s[i] == ' ')
            ++i;
        const std::size_t start = i;
        while (i < s.size() && s[i] != ' ')
            ++i;
        if (i > start)
            out.push_back(s.substr(start, i - start));
    }
    return out;
}

// Luau sends a JSON string, e.g. "\"read 1 0 8192 ini\"". Our commands use
// only ASCII letters, digits and spaces, so stripping the quotes is enough.
std::string unquote_payload(vise_str_view_t payload) {
    std::string_view sv = payload.data != nullptr ? std::string_view(payload.data, payload.len)
                                                  : std::string_view{};
    if (sv.size() >= 2 && sv.front() == '"' && sv.back() == '"') {
        sv.remove_prefix(1);
        sv.remove_suffix(1);
    }
    return std::string(sv);
}

std::string json_quote(std::string_view s) {
    std::string out;
    out.reserve(s.size() + 2);
    out.push_back('"');
    for (const char ch : s) {
        const auto c = static_cast<unsigned char>(ch);
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (c < 0x20) {
                char buf[8]{};
                std::snprintf(buf, sizeof buf, "\\u%04x", static_cast<unsigned int>(c));
                out += buf;
            } else {
                out.push_back(ch);
            }
            break;
        }
    }
    out.push_back('"');
    return out;
}

int hex_nibble(char c) {
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    return -1;
}

std::string hex_encode(std::string_view bytes) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    out.resize(bytes.size() * 2);
    for (std::size_t i = 0; i < bytes.size(); ++i) {
        const auto b = static_cast<unsigned char>(bytes[i]);
        out[i * 2] = kHex[b >> 4];
        out[i * 2 + 1] = kHex[b & 0x0F];
    }
    return out;
}

bool hex_decode(std::string_view hex, std::string& out) {
    if (hex.size() % 2 != 0)
        return false;
    out.clear();
    out.reserve(hex.size() / 2);
    for (std::size_t i = 0; i < hex.size(); i += 2) {
        const int hi = hex_nibble(hex[i]);
        const int lo = hex_nibble(hex[i + 1]);
        if (hi < 0 || lo < 0)
            return false;
        out.push_back(static_cast<char>((hi << 4) | lo));
    }
    return true;
}

// ---- replies --------------------------------------------------------------

void emit_text(std::string_view text) {
    if (!g.host)
        return;
    const std::string payload = json_quote(text);
    (void)g.host.emit_event(kResponseEvent, payload, VISE_EVENT_EMIT_DEFERRED);
}

void reply_ok(std::string_view id, std::string_view rest = {}) {
    std::string text;
    text.reserve(3 + id.size() + rest.size() + 1);
    text += "ok ";
    text += id;
    if (!rest.empty()) {
        text += ' ';
        text += rest;
    }
    emit_text(text);
}

void reply_err(std::string_view id, std::string_view code, std::string_view detail = {}) {
    std::string text;
    text.reserve(4 + id.size() + code.size() + detail.size() + 1);
    text += "err ";
    text += id;
    text += ' ';
    text += code;
    if (!detail.empty()) {
        text += ' ';
        text += detail;
    }
    emit_text(text);
}

// ---- paths and files ------------------------------------------------------

std::filesystem::path executable_dir() {
    std::wstring buf(1024, L'\0');
    for (;;) {
        const DWORD n = ::GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
        if (n == 0)
            return {};
        if (n < buf.size()) {
            buf.resize(n);
            break;
        }
        if (buf.size() >= 32768)
            break;
        buf.resize(buf.size() * 2);
    }
    return std::filesystem::path(buf).parent_path();
}

std::string wide_to_utf8(const std::wstring& w) {
    if (w.empty())
        return {};
    const int n = ::WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()),
                                        nullptr, 0, nullptr, nullptr);
    if (n <= 0)
        return {};
    std::string out(static_cast<std::size_t>(n), '\0');
    (void)::WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()),
                                out.data(), n, nullptr, nullptr);
    return out;
}

bool dir_exists(const std::filesystem::path& p) {
    if (p.empty())
        return false;
    std::error_code ec;
    return std::filesystem::is_directory(p, ec);
}

void add_candidate(std::vector<std::filesystem::path>& list, std::filesystem::path p) {
    if (p.empty())
        return;
    for (const auto& existing : list) {
        if (existing == p)
            return;
    }
    list.push_back(std::move(p));
}

// VODKA runs the game image inside vodka.exe: `vodka.exe run "...\game_scarlett_master.exe"`.
// The game exe is not the process exe, so take the folder of a .exe path from the
// process command line first.
std::vector<std::filesystem::path> command_line_exe_dirs() {
    std::vector<std::filesystem::path> out;
    int argc = 0;
    LPWSTR* argv = ::CommandLineToArgvW(::GetCommandLineW(), &argc);
    if (argv == nullptr)
        return out;
    for (int i = 1; i < argc; ++i) {
        const std::wstring_view arg(argv[i]);
        if (arg.size() < 5)
            continue;
        std::wstring ext(arg.substr(arg.size() - 4));
        for (wchar_t& c : ext)
            c = static_cast<wchar_t>(::towlower(c));
        if (ext != L".exe")
            continue;
        std::error_code ec;
        std::filesystem::path p{arg};
        if (p.is_relative())
            p = std::filesystem::absolute(p, ec);
        if (ec)
            continue;
        add_candidate(out, p.parent_path());
    }
    ::LocalFree(argv);
    return out;
}

// Fallback for VODKA when the game exe is not on the command line: the launcher
// stores the game folder in launcher-config.json (paths.gameDir).
std::filesystem::path launcher_config_game_dir() {
    const DWORD need = ::GetEnvironmentVariableW(L"APPDATA", nullptr, 0);
    if (need == 0)
        return {};
    std::wstring buf(need, L'\0');
    const DWORD got = ::GetEnvironmentVariableW(L"APPDATA", buf.data(), need);
    if (got == 0 || got >= need)
        return {};
    buf.resize(got);
    const std::filesystem::path cfg =
        std::filesystem::path(buf) / L"app.skuza.vodka" / L"launcher-config.json";
    std::ifstream in(cfg, std::ios::binary);
    if (!in)
        return {};
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (text.empty() || text.size() > 1024u * 1024u)
        return {};
    const std::string key = "\"gameDir\"";
    std::size_t pos = text.find(key);
    if (pos == std::string::npos)
        return {};
    pos += key.size();
    const auto skip_ws = [&] {
        while (pos < text.size() && (text[pos] == ' ' || text[pos] == '\t' || text[pos] == '\r' ||
                                     text[pos] == '\n'))
            ++pos;
    };
    skip_ws();
    if (pos >= text.size() || text[pos] != ':')
        return {};
    ++pos;
    skip_ws();
    if (pos >= text.size() || text[pos] != '"')
        return {};
    ++pos;
    std::wstring value;
    bool closed = false;
    while (pos < text.size()) {
        const char c = text[pos++];
        if (c == '"') {
            closed = true;
            break;
        }
        if (c != '\\') {
            value.push_back(static_cast<wchar_t>(static_cast<unsigned char>(c)));
            continue;
        }
        if (pos >= text.size())
            return {};
        const char esc = text[pos++];
        switch (esc) {
        case '\\': value.push_back(L'\\'); break;
        case '"': value.push_back(L'"'); break;
        case '/': value.push_back(L'/'); break;
        case 'n': value.push_back(L'\n'); break;
        case 'r': value.push_back(L'\r'); break;
        case 't': value.push_back(L'\t'); break;
        case 'u': {
            if (pos + 4 > text.size())
                return {};
            unsigned cp = 0;
            for (int k = 0; k < 4; ++k) {
                const int d = hex_nibble(text[pos++]);
                if (d < 0)
                    return {};
                cp = cp * 16u + static_cast<unsigned>(d);
            }
            if (cp < 0x80u)
                value.push_back(static_cast<wchar_t>(cp));
            break;
        }
        default:
            value.push_back(static_cast<wchar_t>(static_cast<unsigned char>(esc)));
            break;
        }
    }
    if (!closed || value.empty())
        return {};
    return std::filesystem::path(value);
}

std::filesystem::path current_dir() {
    std::wstring buf(1024, L'\0');
    for (;;) {
        const DWORD n = ::GetCurrentDirectoryW(static_cast<DWORD>(buf.size()), buf.data());
        if (n == 0)
            return {};
        if (n < buf.size()) {
            buf.resize(n);
            break;
        }
        if (buf.size() >= 32768)
            return {};
        buf.resize(buf.size() * 2);
    }
    return std::filesystem::path(buf);
}

FileInfo stat_file(const std::filesystem::path& path);

// The game folder is the first candidate folder that holds truekeys.ini. If none
// does, use the first folder that exists (stat/read then report the file missing).
std::filesystem::path resolve_game_dir(std::string& how) {
    std::vector<std::filesystem::path> candidates;
    for (const auto& dir : command_line_exe_dirs())
        add_candidate(candidates, dir);
    add_candidate(candidates, executable_dir());
    const std::filesystem::path cfg_dir = launcher_config_game_dir();
    if (dir_exists(cfg_dir))
        add_candidate(candidates, cfg_dir);
    const std::filesystem::path cwd = current_dir();
    if (dir_exists(cwd))
        add_candidate(candidates, cwd);

    for (const auto& dir : candidates) {
        if (!dir.empty() && stat_file(dir / kIniName).exists) {
            how = "truekeys.ini found";
            return dir;
        }
    }
    for (const auto& dir : candidates) {
        if (dir_exists(dir)) {
            how = "truekeys.ini not found";
            return dir;
        }
    }
    how.clear();
    return {};
}

std::uint64_t filetime_to_unix_ms(const FILETIME& ft) {
    ULARGE_INTEGER u{};
    u.LowPart = ft.dwLowDateTime;
    u.HighPart = ft.dwHighDateTime;
    constexpr std::uint64_t kUnixEpoch = 116444736000000000ULL;
    if (u.QuadPart < kUnixEpoch)
        return 0;
    return (u.QuadPart - kUnixEpoch) / 10000ULL;
}

FileInfo stat_file(const std::filesystem::path& path) {
    WIN32_FILE_ATTRIBUTE_DATA data{};
    if (!::GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data))
        return {};
    if ((data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0)
        return {};
    FileInfo info;
    info.exists = true;
    ULARGE_INTEGER size{};
    size.LowPart = data.nFileSizeLow;
    size.HighPart = data.nFileSizeHigh;
    info.size = size.QuadPart;
    info.mtime_ms = filetime_to_unix_ms(data.ftLastWriteTime);
    return info;
}

bool file_path(std::string_view which, std::filesystem::path& out) {
    if (which == "ini") {
        out = g.ini_path;
        return true;
    }
    if (which == "backup") {
        out = g.backup_path;
        return true;
    }
    return false;
}

void reset_write(bool remove_temp) {
    if (g.out.is_open())
        g.out.close();
    g.out.clear();
    if (remove_temp && g.paths_ready) {
        std::error_code ec;
        std::filesystem::remove(g.temp_path, ec);
    }
    g.writing = false;
    g.token = 0;
    g.written = 0;
}

std::string format_stat(const FileInfo& fi) {
    char buf[128]{};
    std::snprintf(buf, sizeof buf, "%d %llu %llu", fi.exists ? 1 : 0,
                  static_cast<unsigned long long>(fi.size),
                  static_cast<unsigned long long>(fi.mtime_ms));
    return std::string(buf);
}

// ---- operations -----------------------------------------------------------

void op_read(std::string_view id, const std::vector<std::string_view>& tok) {
    if (tok.size() < 4 || tok.size() > 5) {
        reply_err(id, "bad_request");
        return;
    }
    std::uint64_t offset = 0;
    std::uint64_t length = 0;
    if (!parse_u64(tok[2], offset) || !parse_u64(tok[3], length) || length > kMaxChunk) {
        reply_err(id, "bad_request");
        return;
    }
    std::filesystem::path path = g.ini_path;
    if (tok.size() == 5 && !file_path(tok[4], path)) {
        reply_err(id, "bad_request");
        return;
    }
    const FileInfo fi = stat_file(path);
    if (!fi.exists) {
        reply_ok(id, "0 0 0 1");
        return;
    }
    if (offset >= fi.size || length == 0) {
        char head[160]{};
        std::snprintf(head, sizeof head, "1 %llu %llu 1",
                      static_cast<unsigned long long>(fi.size),
                      static_cast<unsigned long long>(fi.mtime_ms));
        reply_ok(id, head);
        return;
    }
    const std::uint64_t take = std::min<std::uint64_t>(length, fi.size - offset);
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        reply_err(id, "io_error");
        return;
    }
    in.seekg(static_cast<std::streamoff>(offset), std::ios::beg);
    if (!in) {
        reply_err(id, "io_error");
        return;
    }
    std::string data(static_cast<std::size_t>(take), '\0');
    in.read(data.data(), static_cast<std::streamsize>(take));
    if (static_cast<std::uint64_t>(in.gcount()) != take) {
        reply_err(id, "io_error");
        return;
    }
    const bool eof = offset + take >= fi.size;
    char head[160]{};
    std::snprintf(head, sizeof head, "1 %llu %llu %d",
                  static_cast<unsigned long long>(fi.size),
                  static_cast<unsigned long long>(fi.mtime_ms), eof ? 1 : 0);
    std::string rest(head);
    if (!data.empty()) {
        rest += ' ';
        rest += hex_encode(data);
    }
    reply_ok(id, rest);
}

void op_write_begin(std::string_view id) {
    if (g.writing)
        reset_write(true);
    g.out.open(g.temp_path, std::ios::binary | std::ios::trunc);
    if (!g.out.is_open()) {
        g.out.clear();
        reply_err(id, "io_error");
        return;
    }
    g.writing = true;
    g.token = g.next_token++;
    if (g.next_token == 0)
        g.next_token = 1;
    if (g.token == 0)
        g.token = g.next_token++;
    g.written = 0;
    char buf[32]{};
    std::snprintf(buf, sizeof buf, "%u", static_cast<unsigned int>(g.token));
    reply_ok(id, buf);
}

void op_write_chunk(std::string_view id, const std::vector<std::string_view>& tok) {
    if (tok.size() != 4) {
        reply_err(id, "bad_request");
        return;
    }
    std::uint32_t token = 0;
    if (!parse_u32(tok[2], token)) {
        reply_err(id, "bad_request");
        return;
    }
    if (!g.writing || token != g.token) {
        reply_err(id, "write_not_open");
        return;
    }
    std::string bytes;
    if (!hex_decode(tok[3], bytes)) {
        reply_err(id, "bad_request");
        return;
    }
    if (bytes.size() > kMaxFileBytes || g.written + bytes.size() > kMaxFileBytes) {
        reply_err(id, "too_large");
        return;
    }
    if (!bytes.empty()) {
        g.out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        if (!g.out) {
            reset_write(true);
            reply_err(id, "io_error");
            return;
        }
        g.written += bytes.size();
    }
    char buf[64]{};
    std::snprintf(buf, sizeof buf, "%llu", static_cast<unsigned long long>(g.written));
    reply_ok(id, buf);
}

void op_write_commit(std::string_view id, const std::vector<std::string_view>& tok) {
    if (tok.size() != 4) {
        reply_err(id, "bad_request");
        return;
    }
    std::uint32_t token = 0;
    std::uint64_t expect_mtime = 0;
    if (!parse_u32(tok[2], token) || !parse_u64(tok[3], expect_mtime)) {
        reply_err(id, "bad_request");
        return;
    }
    if (!g.writing || token != g.token) {
        reply_err(id, "write_not_open");
        return;
    }
    g.out.flush();
    const bool flushed = static_cast<bool>(g.out);
    g.out.close();
    g.out.clear();
    if (!flushed) {
        reset_write(true);
        reply_err(id, "io_error");
        return;
    }
    if (expect_mtime != 0) {
        const FileInfo cur = stat_file(g.ini_path);
        if (!cur.exists || cur.mtime_ms != expect_mtime) {
            reset_write(true);
            reply_err(id, "changed_on_disk", format_stat(cur));
            return;
        }
    }
    if (!::MoveFileExW(g.temp_path.c_str(), g.ini_path.c_str(),
                       MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        const DWORD err = ::GetLastError();
        char msg[128]{};
        std::snprintf(msg, sizeof msg,
                      "truekeys_ui_bridge: could not replace truekeys.ini (win32 error %lu)",
                      static_cast<unsigned long>(err));
        log_line(VISE_LOG_WARN, msg);
        reset_write(true);
        reply_err(id, "io_error");
        return;
    }
    const std::uint64_t total = g.written;
    reset_write(false);
    const FileInfo fi = stat_file(g.ini_path);
    char buf[128]{};
    std::snprintf(buf, sizeof buf, "%llu %llu",
                  static_cast<unsigned long long>(fi.exists ? fi.size : total),
                  static_cast<unsigned long long>(fi.mtime_ms));
    reply_ok(id, buf);
}

void op_write_abort(std::string_view id, const std::vector<std::string_view>& tok) {
    if (tok.size() != 3) {
        reply_err(id, "bad_request");
        return;
    }
    std::uint32_t token = 0;
    if (!parse_u32(tok[2], token)) {
        reply_err(id, "bad_request");
        return;
    }
    if (!g.writing || token != g.token) {
        reply_err(id, "write_not_open");
        return;
    }
    reset_write(true);
    reply_ok(id);
}

void op_backup(std::string_view id) {
    const FileInfo bak = stat_file(g.backup_path);
    if (bak.exists) {
        reply_ok(id, "0 1");
        return;
    }
    const FileInfo src = stat_file(g.ini_path);
    if (!src.exists) {
        reply_err(id, "no_file");
        return;
    }
    if (!::CopyFileW(g.ini_path.c_str(), g.backup_path.c_str(), TRUE)) {
        const DWORD err = ::GetLastError();
        if (err == ERROR_FILE_EXISTS || err == ERROR_ALREADY_EXISTS) {
            reply_ok(id, "0 1");
            return;
        }
        reply_err(id, "io_error");
        return;
    }
    reply_ok(id, "1 1");
}

void handle_request(std::string_view op, std::string_view id,
                    const std::vector<std::string_view>& tok) {
    if (!g.paths_ready) {
        reply_err(id, "not_ready");
        return;
    }
    if (op == "ping") {
        reply_ok(id, "pong truekeys_ui_bridge 1");
    } else if (op == "stat") {
        std::filesystem::path path = g.ini_path;
        if (tok.size() == 3 && !file_path(tok[2], path)) {
            reply_err(id, "bad_request");
            return;
        }
        if (tok.size() > 3) {
            reply_err(id, "bad_request");
            return;
        }
        reply_ok(id, format_stat(stat_file(path)));
    } else if (op == "read") {
        op_read(id, tok);
    } else if (op == "write_begin") {
        op_write_begin(id);
    } else if (op == "write_chunk") {
        op_write_chunk(id, tok);
    } else if (op == "write_commit") {
        op_write_commit(id, tok);
    } else if (op == "write_abort") {
        op_write_abort(id, tok);
    } else if (op == "backup") {
        op_backup(id);
    } else {
        reply_err(id, "bad_request");
    }
}

void VISE_CALL on_request(void* /*user*/, vise_str_view_t /*name*/, vise_str_view_t payload_json) {
    if (!g.host)
        return;
    const std::string payload = unquote_payload(payload_json);
    const auto tok = split_ws(payload);
    if (tok.size() < 2 || !all_digits(tok[1]))
        return;
    handle_request(tok[0], tok[1], tok);
}

} // namespace

VISE_PLUGIN_ENTRY(const vise_host_api_v1* host, vise_plugin_info_v1* info) {
    const vise::Host api(host);
    if (const auto st = api.check(); st != VISE_OK)
        return st;
    if (g.host)
        return VISE_ERR_ALREADY_REGISTERED;
    if (!api.has_events())
        return VISE_ERR_NOT_SUPPORTED;
    if (const auto st = vise::fill_info(info, "truekeys-ui bridge", "0.1.0", "truekeys-ui");
        st != VISE_OK)
        return st;
    std::string dir_how;
    const std::filesystem::path dir = resolve_game_dir(dir_how);
    if (dir.empty())
        return VISE_ERR_UNAVAILABLE;
    g.ini_path = dir / kIniName;
    g.backup_path = dir / kBackupName;
    g.temp_path = dir / kTempName;
    g.paths_ready = true;
    g.writing = false;
    g.token = 0;
    g.next_token = 1;
    g.written = 0;
    if (const auto st = api.subscribe_event(kRequestEvent, on_request, nullptr, &g.subscription);
        st != VISE_OK) {
        g.paths_ready = false;
        return st;
    }
    g.host = api;
    log_line(VISE_LOG_INFO, "truekeys_ui_bridge: game folder " + wide_to_utf8(dir.wstring()) + " (" +
                               dir_how + ")");
    log_line(VISE_LOG_INFO, "truekeys_ui_bridge: ready (truekeys.ini next to the game exe)");
    return VISE_OK;
}

VISE_PLUGIN_SHUTDOWN(const vise_host_api_v1* host) {
    if (g.host.get() != host)
        return;
    reset_write(true);
    if (g.subscription.id != 0)
        (void)g.host.unsubscribe_event(g.subscription);
    g.subscription = {};
    log_line(VISE_LOG_INFO, "truekeys_ui_bridge: stopped");
    g.paths_ready = false;
    g.host = vise::Host(nullptr);
}
