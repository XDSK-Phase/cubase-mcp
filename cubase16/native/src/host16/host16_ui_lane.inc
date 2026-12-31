// lane ui (2026-12-23). The window lane of 15 (baseline-D156/native/p2_ui_layer_native.inc) for the 16 identity service.
// Included by host_minimal_service.inc before namespace identity_service, after host16_read_chain.inc. Host UI thread only.
//
// Same wire and same replies as 15:
//   ui_status | ui_windows[:all=1] | ui_active_window | ui_capture:<h>:<utf16hex .bmp>                       read
//   ui_press:<h>:<button> | ui_set_text:<h>:<edit>:<utf16hex> | ui_close:<h> | ui_activate:<h>
//   ui_input:<h>:click|key|char:<a>:<b>:enable=1 | ui_input:<h>:strip:<pid>:<w>:<h>:<l>:<t>:<r>:<b>:<x>:<y>:<fnv>:enable=1
// 16 only: ui_input:<h>:label:<same fields as strip>:enable=1. The questions of 16 hold no Windows button (live c-01 to c-03,
//   2026-12-23: "buttons":[] for the moved-folder question). The client reads the drawn button from a capture; the click is posted
//   only while the pixels of that button are still the ones that were read. Unlike `strip` it is meant for a modal question, so a
//   blocked main lane is no obstacle.
// and on the main lane inspect_host_menu | inspect_host_menu_owners | invoke_host_menu_path (host16_host_menu.inc).
//   ui_command:<category>|<command>, percent-encoded; the closed list of 15 (:304-313)
// ui_command runs from a one-shot timer of its own, in the host's message loop and outside every request, as the posted message of 15
//   (:322-336): the bridge goes on answering while the command shows a dialog. It is the only host call here; command manager and both
//   functions are the checked ones of host16_write.inc (commandService, wtarget).
//
// Everything else is Win32 only. Nothing takes the foreground, moves the cursor or uses SendInput.
// Two entries: route() from the ordinary dispatch, and nested() from a timer tick that runs inside a modal loop of the host while
// the main lane waits in a host call. nested() has its own files and buffers: those of the outer request stay untouched.
#pragma comment(lib, "gdi32.lib")
namespace host16_ui {
namespace rcx = host16_read_chain;
namespace cls = host16_read_chain::wr::pr::cls;   // lane only16: the window census and the rule of 15 for "a question is open"
static bool laneActive = false;                    // a UI request is being served; never two on one stack
static bool isNested = false;                      // the request being served came through nested()
static unsigned long long mainId = 0, blockedSince = 0, touchedAt = 0;   // touchedAt: the last press, key or text through this lane

#ifdef HOST16_UI_TEST_WINDOWS   // the shared harness replaces these two system functions for other scenarios
static DWORD threadOf(HWND h, DWORD* pid) { return harnessUiThread(h, pid); }
static HWND rootOf(HWND h) { return harnessUiRoot(h); }
#else
static DWORD threadOf(HWND h, DWORD* pid) { return GetWindowThreadProcessId(h, pid); }
static HWND rootOf(HWND h) { return GetAncestor(h, GA_ROOT); }
#endif
static const char* yes(bool b) { return b ? "true" : "false"; }
static unsigned long long hx(HWND h) { return static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(h)); }
static void error(FILE* f, const char* why) { fprintf(f, "\"ok\":false,\"error\":\"%s\"}", why); }
static void text16(FILE* f, const wchar_t* s, int cap = 512) {
    rcx::wideJson16(f, s, cap > 0 ? static_cast<size_t>(cap) : 0u);
}
static bool handleOf(const char*& p, HWND& out) {
    char* end = nullptr; const unsigned long long v = _strtoui64(p, &end, 16);
    if (end == p || !v) return false;
    out = reinterpret_cast<HWND>(static_cast<uintptr_t>(v)); p = end;
    if (*p == ':') ++p; else if (*p) return false;
    return true;
}
static bool utf16Hex(const char* s, std::wstring& out) {
    const size_t n = strlen(s); out.clear(); if (n % 4 || n > 4 * 4096) return false;
    for (size_t i = 0; i < n; i += 4) {
        unsigned v = 0;
        for (unsigned k = 0; k < 4; ++k) {
            const char c = s[i + k]; const unsigned d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : 99;
            if (d > 15) return false; v = v * 16 + d;
        }
        out.push_back(static_cast<wchar_t>(v));
    }
    return true;
}
static bool ownProcess(HWND h) { DWORD pid = 0; return h && IsWindow(h) && threadOf(h, &pid) && pid == GetCurrentProcessId(); }
static bool ownTop(HWND h) { return ownProcess(h) && rootOf(h) == h; }
static bool classIs(HWND h, const wchar_t* name) { wchar_t c[64] = {}; GetClassNameW(h, c, 64); return !_wcsicmp(c, name); }

// ── windows ──
struct Tops { HWND h[96]; int n; bool truncated, all; };
static BOOL CALLBACK onTop(HWND h, LPARAM p) {
    Tops& t = *reinterpret_cast<Tops*>(p); DWORD pid = 0; threadOf(h, &pid);
    if (pid != GetCurrentProcessId() || (!t.all && !IsWindowVisible(h))) return TRUE;
    if (t.n < 96) t.h[t.n++] = h; else t.truncated = true;
    return TRUE;
}
struct Kids { FILE* f; int buttons, edits, statics, others, pass, listed; bool first; };
// The text of a control. A window of another thread is read without a message: it could be waiting for this very thread.
static void controlText(HWND h, wchar_t (&t)[260], bool edit) {
    t[0] = 0; DWORD_PTR done = 0;
    if (threadOf(h, nullptr) != GetCurrentThreadId()) InternalGetWindowText(h, t, 260);
    else if (edit) SendMessageTimeoutW(h, WM_GETTEXT, 260, reinterpret_cast<LPARAM>(t), SMTO_ABORTIFHUNG, 200, &done);
    else GetWindowTextW(h, t, 260);
}
static BOOL CALLBACK onKid(HWND h, LPARAM p) {
    Kids& k = *reinterpret_cast<Kids*>(p);
    wchar_t c[64] = {}; const auto classLen = rcx::windowUnits16(c, GetClassNameW(h, c, 64));
    const int kind = !_wcsicmp(c, L"Button") ? 1 : !_wcsicmp(c, L"Edit") ? 2 : !_wcsicmp(c, L"Static") ? 3 : 4;
    if (!k.pass) { ++(kind == 1 ? k.buttons : kind == 2 ? k.edits : kind == 3 ? k.statics : k.others); return TRUE; }
    if (kind != k.pass || (kind == 4 && k.listed++ >= 24)) return TRUE;
    if (!k.first) fputc(',', k.f); k.first = false;
    static wchar_t t[260]; controlText(h, t, kind == 2);
    fprintf(k.f, "{\"handle\":\"%llx\",\"id\":%d,\"visible\":%s,\"enabled\":%s,\"text\":", hx(h), GetDlgCtrlID(h), yes(IsWindowVisible(h) != FALSE), yes(IsWindowEnabled(h) != FALSE));
    text16(k.f, t, 259);
    if (kind == 4) { RECT r{}; GetWindowRect(h, &r); fputs(",\"class\":", k.f); rcx::wideJson16(k.f, c, classLen, "class"); fprintf(k.f, ",\"rect\":[%ld,%ld,%ld,%ld]", r.left, r.top, r.right, r.bottom); }
    fputc('}', k.f); return TRUE;
}
static void list(FILE* f, HWND h, Kids& k, const char* name, int pass) {
    fprintf(f, ",\"%s\":[", name); k.pass = pass; k.first = true; k.listed = 0; EnumChildWindows(h, onKid, reinterpret_cast<LPARAM>(&k)); fputc(']', f);
}
// One window as 15 reports it (p2_ui_layer_native.inc), plus "progress", "other_children" and, on a modal window, "others".
static void row(FILE* f, HWND h, int disabled, const cls::Census& seen) {
    static wchar_t c[128], title[512];
    c[0] = title[0] = 0;
    const auto classLen = rcx::windowUnits16(c, GetClassNameW(h, c, 128));
    const auto titleLen = rcx::windowUnits16(title, InternalGetWindowText(h, title, 512));
    RECT r{}; GetWindowRect(h, &r); const DWORD tid = threadOf(h, nullptr);
    const bool visible = IsWindowVisible(h) != FALSE, enabled = IsWindowEnabled(h) != FALSE;
    bool overlay = false, progress = false;
    for (unsigned k = 0; k < seen.count; ++k) if (seen.w[k].h == h) { overlay = cls::systemOverlay(seen.w[k]); progress = rcx::wr::pr::opn::progress(seen.w[k]); }
    fprintf(f, "{\"handle\":\"%llx\",\"class\":", hx(h)); rcx::wideJson16(f, c, classLen, "class"); fputs(",\"title\":", f); rcx::wideJson16(f, title, titleLen, "title");
    fprintf(f, ",\"visible\":%s,\"enabled\":%s,\"iconic\":%s,\"owner\":\"%llx\",\"thread\":%lu,\"ui_thread\":%s,\"rect\":[%ld,%ld,%ld,%ld]", yes(visible), yes(enabled), yes(IsIconic(h) != FALSE),
            hx(GetWindow(h, GW_OWNER)), tid, yes(tid == GetCurrentThreadId()), r.left, r.top, r.right, r.bottom);
    // 15: the enabled window while other visible ones are disabled. Beyond 15: not the input-method overlay of Windows (only16 systemOverlay).
    const bool modal = visible && enabled && disabled > 0 && !overlay;
    Kids k{f, 0, 0, 0, 0, 0, 0, true}; EnumChildWindows(h, onKid, reinterpret_cast<LPARAM>(&k));
    fprintf(f, ",\"likely_modal\":%s,\"progress\":%s,\"standard_controls\":{\"buttons\":%d,\"edits\":%d,\"statics\":%d},\"other_children\":%d,\"custom_drawn_body\":%s", yes(modal), yes(progress), k.buttons, k.edits, k.statics, k.others, yes(k.statics == 0));
    if (visible) { list(f, h, k, "buttons", 1); list(f, h, k, "edits", 2); list(f, h, k, "statics", 3); if (modal) list(f, h, k, "others", 4); }
    fputc('}', f);
}
static int census(Tops& t, bool all) {
    t = {}; t.all = all; EnumWindows(onTop, reinterpret_cast<LPARAM>(&t));
    int disabled = 0; for (int i = 0; i < t.n; ++i) if (IsWindowVisible(t.h[i]) && !IsWindowEnabled(t.h[i])) ++disabled;
    return disabled;
}
// "drawn_controls":"client" tells the client that the text and the buttons of a drawn question are read from a capture on its side.
static void windows(FILE* f, const char* arg) {
    static Tops t; static cls::Census seen; const bool all = !strcmp(arg, "all=1");
    if (*arg && !all) return error(f, "ui_windows_argument_must_be_all_1");
    const int disabled = census(t, all); cls::take(seen);
    fprintf(f, "\"ok\":true,\"read_only\":true,\"scope\":\"top_level_windows_of_this_process\",\"visible_only\":%s,\"truncated\":%s,\"disabled_visible_windows\":%d,\"drawn_controls\":\"client\",\"windows\":[", yes(!all), yes(t.truncated), disabled);
    for (int i = 0; i < t.n; ++i) { if (i) fputc(',', f); row(f, t.h[i], disabled, seen); }
    fputs("],\"text_note\":\"Steinberg-drawn dialog bodies are not standard controls; their message text is NOT readable here. Identify a dialog by its button set and title, or capture it with ui_capture.\"}", f);
}
// For the interim reply of a blocked request: "window":{...}
static void describe(FILE* f, HWND h, const cls::Census& seen) { static Tops t; const int disabled = census(t, false); fputs(",\"window\":", f); row(f, h, disabled, seen); }

// ── pixels ──
struct Shot {   // the window as DWM composed it, top down, 32 bit
    HDC screen = nullptr, mem = nullptr; HBITMAP dib = nullptr; HGDIOBJ old = nullptr; uint32_t* px = nullptr; int w = 0, h = 0; bool printed = false; BITMAPINFO bi{};
    explicit Shot(HWND window) {
        RECT r{}; if (!GetWindowRect(window, &r)) return;
        w = r.right - r.left; h = r.bottom - r.top; if (w <= 0 || h <= 0 || w > 8192 || h > 8192) return;
        screen = GetDC(nullptr); if (!screen || !(mem = CreateCompatibleDC(screen))) return;
        bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER); bi.bmiHeader.biWidth = w; bi.bmiHeader.biHeight = -h; bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32; bi.bmiHeader.biCompression = BI_RGB;
        void* bits = nullptr; dib = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &bits, nullptr, 0); if (!dib || !bits) return;
        px = static_cast<uint32_t*>(bits); old = SelectObject(mem, dib);
        printed = PrintWindow(window, mem, 2) != FALSE; GdiFlush();   // PW_RENDERFULLCONTENT, as 15
    }
    ~Shot() { if (old) SelectObject(mem, old); if (dib) DeleteObject(dib); if (mem) DeleteDC(mem); if (screen) ReleaseDC(nullptr, screen); }
    Shot(const Shot&) = delete; Shot& operator=(const Shot&) = delete;
    unsigned long long digest(int l, int t, int r, int b, int step = 1) const {
        unsigned long long v = 14695981039346656037ULL;
        for (int y = t; y < b; y += step) for (int x = l; x < r; x += step) { v ^= px[static_cast<size_t>(y) * w + x] & 0xffffff; v *= 1099511628211ULL; }
        return v;
    }
};
static void capture(FILE* f, const char* arg) {
    const char* p = arg; HWND window = nullptr; std::wstring path;
    if (!handleOf(p, window)) return error(f, "ui_capture_expects_window_and_path");
    if (!utf16Hex(p, path) || path.size() < 8 || path[1] != L':' || _wcsicmp(path.c_str() + path.size() - 4, L".bmp")) return error(f, "absolute_bmp_path_utf16_hex_required");
    if (!ownTop(window)) return error(f, "window_is_not_a_top_level_window_of_this_process");
    if (IsIconic(window)) return error(f, "window_is_minimized_nothing_to_capture");
    Shot s(window); if (s.w <= 0 || s.h <= 0 || s.w > 8192 || s.h > 8192) return error(f, "window_size_out_of_range");
    if (!s.px) return error(f, "dib_allocation_failed");
    const size_t total = static_cast<size_t>(s.w) * s.h; size_t differing = 0; const uint32_t first = s.px[0] & 0xffffff;
    for (size_t i = 0; i < total; i += 7) if ((s.px[i] & 0xffffff) != first) ++differing;
    bool written = false; DWORD why = 0;
    if (s.printed) {
        const HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file != INVALID_HANDLE_VALUE) {
            BITMAPFILEHEADER fh{}; fh.bfType = 0x4d42; fh.bfOffBits = sizeof(fh) + sizeof(BITMAPINFOHEADER); const DWORD n = static_cast<DWORD>(total * 4); fh.bfSize = fh.bfOffBits + n; DWORD a = 0, b = 0, c = 0;
            written = WriteFile(file, &fh, sizeof(fh), &a, nullptr) && WriteFile(file, &s.bi.bmiHeader, sizeof(BITMAPINFOHEADER), &b, nullptr) && WriteFile(file, s.px, n, &c, nullptr) && c == n;
            if (!written) why = GetLastError(); CloseHandle(file);
        } else why = GetLastError();
    }
    fprintf(f, "\"ok\":%s,\"read_only\":true,\"printwindow\":%s,\"flags\":\"PW_RENDERFULLCONTENT\",\"width\":%d,\"height\":%d,\"written\":%s,\"write_error\":%lu,\"uniform_image\":%s,\"sampled_pixels_differing\":%zu,"
               "\"focus_or_zorder_changed\":false,\"note\":\"content is the window's last composed frame; a fully occluded GPU window may not have repainted\"}",
            yes(s.printed && written), yes(s.printed), s.w, s.h, yes(written), why, yes(!differing), differing);
}

// ── answers ──
static bool target(FILE* f, HWND window, HWND control, const wchar_t* kind) {
    const char* why = !ownTop(window) ? "window_is_not_a_top_level_window_of_this_process" : !IsWindowVisible(window) || !IsWindowEnabled(window) ? "window_not_visible_and_enabled"
        : !IsChild(window, control) || !classIs(control, kind) ? "control_is_not_a_matching_child_of_the_window" : !IsWindowVisible(control) || !IsWindowEnabled(control) ? "control_not_visible_and_enabled" : nullptr;
    if (why) error(f, why);
    return !why;
}
static void press(FILE* f, const char* p) {
    HWND window = nullptr, button = nullptr;
    if (!handleOf(p, window) || !handleOf(p, button) || *p) return error(f, "ui_press_expects_window_and_button_handles");
    if (!target(f, window, button, L"Button")) return;
    static wchar_t t[260]; controlText(button, t, false); bridgeLog16("ui.press");
    const bool posted = PostMessageW(button, BM_CLICK, 0, 0) != FALSE;
    fprintf(f, "\"ok\":%s,\"queued\":%s,\"press_via\":\"PostMessageW(BM_CLICK)\",\"effect_verified\":false,\"verify_with\":\"ui_windows (the dialog is gone) plus an independent state read\",\"button_text\":", yes(posted), yes(posted));
    text16(f, t, 259); fputc('}', f);
}
static void setText(FILE* f, const char* p) {
    HWND window = nullptr, edit = nullptr; std::wstring value;
    if (!handleOf(p, window) || !handleOf(p, edit)) return error(f, "ui_set_text_expects_window_edit_and_text");
    if (!utf16Hex(p, value)) return error(f, "text_must_be_utf16_code_unit_hex");
    if (!target(f, window, edit, L"Edit")) return;
    bridgeLog16("ui.set_text"); SendMessageW(edit, WM_SETTEXT, 0, reinterpret_cast<LPARAM>(value.c_str()));
    std::wstring back(value.size() + 8, L'\0'); const LRESULT n = SendMessageW(edit, WM_GETTEXT, back.size(), reinterpret_cast<LPARAM>(&back[0])); back.resize(n > 0 ? static_cast<size_t>(n) : 0);
    fprintf(f, "\"ok\":%s,\"readback_matches\":%s,\"characters\":%zu}", yes(back == value), yes(back == value), value.size());
}
static void closeWindow(FILE* f, const char* p) {
    HWND window = nullptr;
    if (!handleOf(p, window) || *p) return error(f, "ui_close_expects_one_window_handle");
    if (!ownTop(window) || !IsWindowVisible(window)) return error(f, "window_is_not_a_visible_top_level_window_of_this_process");
    bridgeLog16("ui.close"); const bool posted = PostMessageW(window, WM_SYSCOMMAND, SC_CLOSE, 0) != FALSE;
    fprintf(f, "\"ok\":%s,\"queued\":%s,\"close_via\":\"PostMessageW(WM_SYSCOMMAND,SC_CLOSE)\",\"effect_verified\":false,\"note\":\"a save prompt may follow; read ui_windows\"}", yes(posted), yes(posted));
}
static void activate(FILE* f, const char* p) {
    HWND window = nullptr;
    if (!handleOf(p, window) || *p) return error(f, "ui_activate_expects_one_window_handle");
    if (!ownTop(window) || !IsWindowVisible(window) || !IsWindowEnabled(window)) return error(f, "window_is_not_a_visible_enabled_top_level_window_of_this_process");
    if (threadOf(window, nullptr) != GetCurrentThreadId()) return error(f, "window_not_on_host_ui_thread");
    const HWND before = GetActiveWindow(), front = GetForegroundWindow(); DWORD pid = 0; if (front) threadOf(front, &pid);
    bridgeLog16("ui.activate"); const HWND previous = SetActiveWindow(window), after = GetActiveWindow();
    fprintf(f, "\"ok\":%s,\"active_before\":\"%llx\",\"previous_returned\":\"%llx\",\"active_after\":\"%llx\",\"cubase_was_foreground\":%s,\"foreground_changed_by_call\":%s,\"effect_verified\":%s}",
            yes(after == window), hx(before), hx(previous), hx(after), yes(pid == GetCurrentProcessId()), yes(GetForegroundWindow() != front), yes(after == window));
}
static bool handsOff() {   // nobody is dragging or holding a modifier (15: stripReady)
    return !GetCapture() && GetAsyncKeyState(VK_LBUTTON) >= 0 && GetAsyncKeyState(VK_CONTROL) >= 0 && GetAsyncKeyState(VK_SHIFT) >= 0 && GetAsyncKeyState(VK_MENU) >= 0;
}
// `strip` (15: a MixConsole strip or the Hub, main lane free) and `label` (a drawn button, main lane possibly waiting): null when the
// pixels are the read ones and the point is in client coordinates. Refusals: `strip` as p2_ui_layer_native.inc:205-243 (stripReady,
// stripStillMatches). `label` names its button by pixels where 15 names it by window handle, so it refuses what dialogTarget (:131-137)
// refuses, another button or a window that is not visible and enabled, and nothing else: no free main lane, no idle mouse or keyboard.
static const char* sameAsRead(HWND window, const char* p, bool strip, int& x, int& y) {
    unsigned pid = 0; int w = 0, h = 0, l = 0, t = 0, r = 0, b = 0, used = 0; unsigned long long want = 0;
    if (sscanf_s(p, "%u:%d:%d:%d:%d:%d:%d:%d:%d:%llx:enable=1%n", &pid, &w, &h, &l, &t, &r, &b, &x, &y, &want, &used) != 10 || p[used]) return "ui_input_drawn_target_wire_invalid";
    auto ready = [&] { return ownTop(window) && IsWindowVisible(window) && IsWindowEnabled(window) && (!strip || (threadOf(window, nullptr) == GetCurrentThreadId() && !IsIconic(window) && !isNested && handsOff())); };
    if (pid != GetCurrentProcessId() || !ready()) return "window_not_ready";
    RECT at{}, now{}; GetWindowRect(window, &at);
    if (w != at.right - at.left || h != at.bottom - at.top || l < 0 || t < 0 || r > w || b > h || x < l || x >= r || y < t || y >= b) return "window_changed_since_it_was_read";
    { Shot s(window); if (!s.printed || s.w != w || s.h != h || s.digest(l, t, r, b) != want) return "drawn_target_changed_since_it_was_read"; }
    POINT pt = {at.left + x, at.top + y};
    if (!ready() || !GetWindowRect(window, &now) || !EqualRect(&at, &now) || !ScreenToClient(window, &pt)) return "window_changed_since_it_was_read";
    x = pt.x; y = pt.y; return nullptr;
}
template<class Send>
static unsigned postClick(Send send) {
    if (!send(WM_MOUSEMOVE, 0)) return 0;
    if (!send(WM_LBUTTONDOWN, MK_LBUTTON)) return 1;
    return send(WM_LBUTTONUP, 0) ? 3u : 2u;
}
static void commandAdd(FILE* f, const char* arg, const char* first);
static void input(FILE* f, const char* arg) {
    const char* first = strchr(arg, ':');
    if (first && !strncmp(first + 1, "command_add", 11)) return commandAdd(f, arg, first);
    const char* p = arg; HWND window = nullptr; char kind[8] = {}; int a = 0, b = 0, used = 0;
    if (!handleOf(p, window)) return error(f, "ui_input_expects_window");
    // A drawn close is an answer to one project lifecycle request. Keep ordinary labels unchanged.
    unsigned long long closeID = 0, openID = 0; bool discard = false;
    if (!strncmp(p,"open_label:",11)) {
        p+=11;
        std::string id,answer;
        if (!cls::field(p,"open",id,false) || !cls::closeNumber(id,openID) || !openID ||
            !cls::field(p,"answer",answer,false) || answer!="use_new_location" ||
            strncmp(p,"label:",6)) return error(f,"invalid_drawn_open_request");
    }
    if (!strncmp(p,"close_label:",12)) {
        p+=12;
        std::string id,answer;
        if (!cls::field(p,"close",id,false) || !cls::closeNumber(id,closeID) || !closeID ||
            !cls::field(p,"answer",answer,false) || (answer!="dont_save" && answer!="cancel") ||
            strncmp(p,"label:",6)) return error(f,"invalid_drawn_close_request");
        discard = answer=="dont_save";
    }
    const bool strip = !strncmp(p, "strip:", 6), label = !strncmp(p, "label:", 6);
    if (strip || label) {
        if (const char* why = sameAsRead(window, p + 6, strip, a, b)) {
            fprintf(f, "\"ok\":false,\"posted\":false,\"write_attempted\":false,\"error\":\"%s\",\"why\":\"%s\"}", strip ? "channel_strip_changed_or_window_not_ready" : "drawn_button_changed_or_window_not_ready", why); return;
        }
        strcpy_s(kind, "click");
    } else if (sscanf_s(p, "%7[a-z]:%d:%d:enable=1%n", kind, static_cast<unsigned>(sizeof(kind)), &a, &b, &used) != 3 || p[used]) return error(f, "ui_input_requires_kind_a_b_and_explicit_enable_1");
    if (!ownProcess(window) || !IsWindowVisible(window)) return error(f, "input_target_must_be_a_visible_window_of_this_process");
    if (!strcmp(kind, "click")) {
        HWND to = window; POINT pt = {a, b}; RECT cr{}; GetClientRect(window, &cr);
        if (a < 0 || b < 0 || a >= cr.right || b >= cr.bottom) return error(f, "click_outside_client_area");
        for (int depth = 0; depth < 16; ++depth) { const HWND child = ChildWindowFromPointEx(to, pt, CWP_SKIPINVISIBLE | CWP_SKIPDISABLED | CWP_SKIPTRANSPARENT); if (!child || child == to) break; MapWindowPoints(to, child, &pt, 1); to = child; }
        if (closeID || openID) {
            if (const char* issue=openID ? rcx::wr::pr::opn::takeFolderAnswer(window,openID)
                                          : cls::takeDrawnAnswer(window,closeID,discard)) {
                fprintf(f,"\"ok\":false,\"posted\":false,\"write_attempted\":false,\"error\":\"%s\"}",issue);
                return;
            }
        }
        bridgeLog16("ui.click"); const LPARAM at = MAKELPARAM(pt.x, pt.y);
        const unsigned sent = postClick([&](UINT msg, WPARAM keys) { return PostMessageW(to, msg, keys, at) != FALSE; });
        const bool ok = sent == 3;
        if (closeID || openID) {
            if (openID) rcx::wr::pr::opn::recordFolderPost(openID,sent);
            else cls::recordDrawnPost(closeID,sent);
            fprintf(f, "\"answer_consumed\":true,\"messages_posted\":%u,\"do_not_replay\":true,", sent);
            if (!ok) {
                fprintf(f, "\"ok\":false,\"kind\":\"click\",\"target\":\"%llx\",\"target_point\":[%ld,%ld],"
                           "\"posted\":%s,\"result_unknown\":%s,\"effect_verified\":false,"
                           "\"error\":\"%s\",\"failed_message\":\"%s\"}",
                        hx(to), pt.x, pt.y, sent ? "null" : "false", yes(sent != 0),
                        sent ? "drawn_answer_partially_posted" : "drawn_answer_not_posted",
                        sent == 0 ? "WM_MOUSEMOVE" : sent == 1 ? "WM_LBUTTONDOWN" : "WM_LBUTTONUP");
                return;
            }
        }
        fprintf(f, "\"ok\":%s,\"kind\":\"click\",\"target\":\"%llx\",\"target_point\":[%ld,%ld],\"posted\":%s,\"effect_verified\":false}", yes(ok), hx(to), pt.x, pt.y, yes(ok)); return;
    }
    if (!strcmp(kind, "key")) {
        if (a <= 0 || a > 0xfe) return error(f, "virtual_key_out_of_range");
        bridgeLog16("ui.key"); const UINT scan = MapVirtualKeyW(static_cast<UINT>(a), MAPVK_VK_TO_VSC);
        const bool ok = PostMessageW(window, WM_KEYDOWN, a, 1 | (scan << 16)) && PostMessageW(window, WM_KEYUP, a, static_cast<LPARAM>(1 | (scan << 16) | (1u << 30) | (1u << 31)));
        fprintf(f, "\"ok\":%s,\"kind\":\"key\",\"vk\":%d,\"posted\":%s,\"effect_verified\":false}", yes(ok), a, yes(ok)); return;
    }
    if (!strcmp(kind, "char")) {
        if (a <= 0 || a > 0xffff) return error(f, "code_unit_out_of_range");
        bridgeLog16("ui.char"); const bool ok = PostMessageW(window, WM_CHAR, a, 1) != FALSE;
        fprintf(f, "\"ok\":%s,\"kind\":\"char\",\"posted\":%s,\"effect_verified\":false}", yes(ok), yes(ok)); return;
    }
    error(f, "unknown_input_kind");
}
// ---- ui_command ----
namespace rw = host16_read_chain::wr;
using CommandFn = int32_t (*)(void*, const char*, const char*);
enum class Job { None, Queued, Running, Returned, Refused };

// A queued manager command is not permission to operate in whatever project is active later.
// The guarded registry already checks the current project's membership twice and observes
// manager/object/list-node changes. Reuse its epoch, including an observed A -> B -> A.
struct CommandScope {
    uintptr_t root = 0; unsigned long long epoch = 0;
    // Quit applies to all documents; a newly opened inactive project must not join that command.
    int quitCount = -1; uintptr_t quitRoots[rcx::kMaxOpenProjects] = {};
};
struct Deferred {
    Job state = Job::None; char category[128] = {}, name[192] = {};
    unsigned long long request = 0, since = 0; int result = 0;
    const char* why = nullptr; UINT_PTR timer = 0;
    CommandScope project{}; bool attempted = false;
};
static Deferred job;
// Deferred commands own a separate timer. The outside mailbox tick can be
// idle while Cubase is running an AddTrack or closing a document.
static bool projectDispatch222(uint64_t& request) {
    if (job.state!=Job::Queued && job.state!=Job::Running) return false;
    if (strcmp(job.category,"AddTrack") && (strcmp(job.category,"File") ||
        (strcmp(job.name,"Close") && strcmp(job.name,"Quit")))) return false;
    request=job.request;
    return true;
}
static const char* const kProjectChanged = "command_project_changed";
static const char* const kProjectUnknown = "command_project_unavailable";
static const char* commandProject(Deferred& d, bool bind = false) {
    static rcx::Registry g;
    if (!rcx::guardedRegistry(g)) return kProjectUnknown;
    auto& p = d.project;
    if (p.quitCount >= 0 && g.activeRoot) {
        // The caller may still own the same project after recording began.
        static rcx::TransportMemory t;
        if (rcx::guardedTransportMemory(t, g.activeRoot) && t.recording.read && t.recording.value)
            return "recording_started_before_quit";
    }
    if (bind) {
        // A scoped Quit checks the Hub or the complete requested project set
        // BEFORE accepting the command as well as on its existing timer path.
        if (p.quitCount >= 0) {
            if (p.quitCount != g.count || p.root != g.activeRoot || p.epoch != rcx::state.scopeEpoch)
                return kProjectChanged;
            for (int i = 0; i < g.count; ++i) if (p.quitRoots[i] != g.projects[i].root) return kProjectChanged;
        }
        if (p.root && p.root != g.activeRoot) return kProjectChanged;   // explicit expected_root, before isEnabled
        if (!g.activeRoot && (!strcmp(d.category, "AddTrack") ||
                             (!strcmp(d.category, "File") && !strcmp(d.name, "Close")))) return kProjectUnknown;
        // A verified Hub (root == 0) may still quit or open a non-project device/window.
        p.root = g.activeRoot; p.epoch = rcx::state.scopeEpoch;
        if (!strcmp(d.category, "File") && !strcmp(d.name, "Quit")) {
            p.quitCount = g.count;
            for (int i = 0; i < g.count; ++i) p.quitRoots[i] = g.projects[i].root;
        }
    } else {
        if (p.root != g.activeRoot || p.epoch != rcx::state.scopeEpoch) return kProjectChanged;
        if (p.quitCount >= 0) {
            if (p.quitCount != g.count) return kProjectChanged;
            for (int i = 0; i < g.count; ++i) if (p.quitRoots[i] != g.projects[i].root) return kProjectChanged;
        }
    }
    return nullptr;
}
static void commandReceipt(FILE* f, const Deferred& d) {
    fprintf(f, ",\"dispatch_attempted\":%s,\"scope_epoch\":%llu,\"project_root\":", yes(d.attempted), d.project.epoch);
    if (d.project.root) fprintf(f, "\"%llx\"", static_cast<unsigned long long>(d.project.root));
    else fputs("null", f);
    if (d.why) fputs(d.attempted ? ",\"result_unknown\":true,\"do_not_replay\":true,\"automatic_retry_allowed\":false" :
                                    ",\"outcome\":\"not_submitted\"", f);
}
static void commandNotQueued(FILE* f, const char* why) {
    fprintf(f, "\"ok\":false,\"error\":\"%s\",\"queued\":false,\"dispatch_attempted\":false,\"outcome\":\"not_submitted\"}", why);
}
// Only the synchronous AddTrack manager call can own the modal it opened. Neither a
// queued/returned request nor a second UI thread can claim a dialog by title alone.
struct AddTrackCall;
static thread_local AddTrackCall* addCall = nullptr;
struct AddTrackCall {
    Tops before{}; bool ready[96] = {};
    DWORD thread = 0; unsigned long long request = 0;
    HWND dialog = nullptr, owner = nullptr;
    bool consumed = false, lost = false;
    ~AddTrackCall() { if (addCall == this) addCall = nullptr; }   // including a caught native fault
    void begin() {
        request = job.request; thread = GetCurrentThreadId();
        before.all = true;   // include old hidden dialogs, even if they become visible during execute
        if (!request || addCall || !EnumThreadWindows(thread, onTop, reinterpret_cast<LPARAM>(&before)) || before.truncated) return;
        for (int i = 0; i < before.n; ++i) {
            HWND h = before.h[i]; ready[i] = ownTop(h) && IsWindowVisible(h) && IsWindowEnabled(h);
        }
        addCall = this;
    }
    int prior(HWND h) const {
        for (int i = 0; i < before.n; ++i) if (before.h[i] == h) return i;
        return -1;
    }
    HWND observe() {
        if (addCall != this || consumed || lost || thread != GetCurrentThreadId() || job.state != Job::Running ||
            job.request != request || strcmp(job.category, "AddTrack") || rcx::state.hostFault || rcx::state.processLatched) return nullptr;
        // Only survey this GUI thread. An owner in the same process but on another thread is not evidence.
        Tops now{}; HWND found = nullptr, parent = nullptr;
        auto refuse = [&]() -> HWND { lost = true; return nullptr; };
        if (!EnumThreadWindows(thread, onTop, reinterpret_cast<LPARAM>(&now)) || now.truncated) return refuse();
        for (int i = 0; i < now.n; ++i) {
            HWND h = now.h[i], o = GetWindow(h, GW_OWNER);
            wchar_t title[512] = {};
            InternalGetWindowText(h, title, 512);
            // ui_ops.DIALOG_RULES["add_track"] and the existing 15 text normalization.
            if (!cls::textIs(title, L"add track") && !cls::textIs(title, L"\u6dfb\u52a0\u8f68\u9053")) {
                const int index = prior(h);
                if ((index < 0 || !ready[index]) && IsWindowEnabled(h) &&
                    (classIs(h, L"#32770") || (o && !IsWindowEnabled(o)))) return refuse();
                continue;
            }
            const int at = prior(o);
            if (found || prior(h) >= 0 || at < 0 || !ready[at] || !ownTop(o) || !IsWindowVisible(o) || IsWindowEnabled(o) ||
                threadOf(o, nullptr) != thread || !ownTop(h) || !IsWindowEnabled(h) || threadOf(h, nullptr) != thread) return refuse();
            cls::Win w{}; w.h = h; w.buttonsComplete = true;
            if (!GetClassNameW(h, w.cls, 96) || !cls::steinberg(w)) return refuse();
            EnumChildWindows(h, cls::onChild, reinterpret_cast<LPARAM>(&w));
            if (!w.buttonsComplete || w.buttons) return refuse();
            found = h; parent = o;
        }
        if (dialog && (found != dialog || parent != owner)) return refuse();   // never transfer a claim
        if (!found) return nullptr;   // status can arrive before the dialog exists
        HWND active = GetActiveWindow();
        if (active && active != found) return refuse();   // never activate it
        owner = parent; dialog = found; return found;
    }
};
template<class Post>
static unsigned postAddEnter(AddTrackCall& proof, Post post) {
    if (proof.consumed) return 0;
    proof.consumed = true;   // reserve the one attempt before the first post, even on partial failure
    const UINT scan = MapVirtualKeyW(VK_RETURN, MAPVK_VK_TO_VSC);
    if (!post(WM_KEYDOWN, 1 | (scan << 16))) return 0;
    return post(WM_KEYUP, static_cast<LPARAM>(1 | (scan << 16) | (1u << 30) | (1u << 31))) ? 2u : 1u;
}
static void commandAdd(FILE* f, const char* arg, const char* first) {
    unsigned long long request = 0; HWND window = nullptr;
    auto reject = [&](const char* why) {
        fprintf(f, "\"ok\":false,\"command_request\":%llu,\"posted\":false,\"write_attempted\":false,\"error\":\"%s\"}", request, why);
    };
    if (strncmp(first, ":command_add:", 13)) return reject("invalid_command_add_input");
    const char* token = first + 13; const char* tail = strchr(token, ':');
    unsigned long long parsed = 0;
    if (!tail || !cls::closeNumber(std::string(token, tail), parsed) || !parsed) return reject("invalid_command_add_request");
    request = parsed;
    const size_t digits = static_cast<size_t>(first - arg);
    if (!digits || digits > 2 * sizeof(uintptr_t) || strspn(arg, "0123456789abcdefABCDEF") != digits ||
        !handleOf(arg, window) || strcmp(tail, ":key:13:0:enable=1")) return reject("invalid_command_add_input");
    AddTrackCall* proof = addCall;
    if (!proof || proof->request != request || job.state != Job::Running || job.request != request) return reject("command_add_not_running");
    if (proof->consumed) return reject("command_add_already_answered");
    if (!job.why) job.why = commandProject(job);
    if (job.why) {
        proof->lost = true;   // command already dispatched; no Enter posted
        fprintf(f, "\"ok\":false,\"command_request\":%llu,\"posted\":false,\"write_attempted\":false,\"error\":\"%s\"", request, job.why);
        commandReceipt(f, job); fputc('}', f); return;
    }
    if (proof->dialog != window || proof->observe() != window) return reject("command_add_dialog_not_owned");
    if (GetAsyncKeyState(VK_RETURN) < 0 || GetAsyncKeyState(VK_ESCAPE) < 0) { proof->lost = true; return reject("command_add_user_active"); }
    const unsigned sent = postAddEnter(*proof, [&](UINT message, LPARAM flags) {
        return PostMessageW(window, message, VK_RETURN, flags) != FALSE;
    });
    fprintf(f, "\"ok\":%s,\"kind\":\"key\",\"vk\":13,\"target\":\"%llx\",\"command_request\":%llu,"
               "\"posted\":%s,\"messages_posted\":%u,\"answer_consumed\":true,\"effect_verified\":false,"
               "\"result_unknown\":%s,\"do_not_replay\":true", yes(sent == 2), hx(window), request,
               sent == 2 ? "true" : sent ? "null" : "false", sent, yes(sent == 1));
    if (sent != 2) fprintf(f, ",\"error\":\"%s\"", sent ? "command_add_partially_posted" : "command_add_not_posted");
    fputc('}', f);
}
static void bytes8(FILE* f, const char* s) {   // 15: jsonString, one \u00xx per byte
    fputc('"', f);
    for (; *s; ++s) { const unsigned c = static_cast<unsigned char>(*s); if (c == '"' || c == '\\') { fputc('\\', f); fputc(static_cast<int>(c), f); } else if (c < 0x20 || c >= 0x7f) fprintf(f, "\\u%04x", c); else fputc(static_cast<int>(c), f); }
    fputc('"', f);
}
static void decode(char* s) {   // 15: percentDecodeInPlace; anything that is no %XX stays as it is
    auto hex = [](char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; };
    char* o = s;
    while (*s) { if (*s == '%' && hex(s[1]) >= 0 && hex(s[2]) >= 0) { *o++ = static_cast<char>(hex(s[1]) << 4 | hex(s[2])); s += 3; } else *o++ = *s++; }
    *o = 0;
}
static bool payload(const char* w, Deferred& d) {   // 15: parseCommandPayload
    const char* bar = strchr(w, '|'); if (!bar || bar == w || !bar[1]) return false;
    // Parse before decoding. A literal ':' in a quoted name (%3A) is not a scope.
    const char* quit = strstr(bar + 1, ":expected_quit");
    if (quit) {
        static constexpr char prefix[] = "File|Quit:expected_quit=";
        if (strncmp(w, prefix, sizeof(prefix)-1)) return false;
        const char* item = w + sizeof(prefix)-1;
        d.project.quitCount = 0;
        for (int i = 0; ; ++i) {
            const char* end = strchr(item, ',');
            uint64_t n = 0;
            if (!host16_write_core::parseHex64(item, end ? size_t(end-item) : strlen(item), n)) return false;
            if (!i) d.project.epoch = n;
            else if (i == 1) d.project.root = static_cast<uintptr_t>(n);
            else {
                if (!n || d.project.quitCount >= rcx::kMaxOpenProjects) return false;
                d.project.quitRoots[d.project.quitCount++] = static_cast<uintptr_t>(n);
            }
            if (!end) { if (i < 1) return false; break; }
            item = end + 1;
        }
        strcpy_s(d.category,"File"); strcpy_s(d.name,"Quit"); return true;
    }
    const char* suffix = strstr(bar + 1, ":expected_root");
    const size_t a = static_cast<size_t>(bar - w), b = suffix ? static_cast<size_t>(suffix - bar - 1) : strlen(bar + 1);
    if (!b || a >= sizeof(d.category) || b >= sizeof(d.name)) return false;
    if (suffix) {
        if (strncmp(suffix, ":expected_root=", 15)) return false;
        uint64_t root = 0;
        if (!host16_write_core::parseHex64(suffix + 15, strlen(suffix + 15), root) || !root) return false;
        d.project.root = static_cast<uintptr_t>(root);
    }
    memcpy(d.category, w, a); memcpy(d.name, bar + 1, b); decode(d.category); decode(d.name); return true;
}
static bool listed(const Deferred& d) {   // 15: deferredAllowed (:304-313), same names
    static const char* const exact[] = {"File|Close", "File|Quit", "AddTrack|Chord", "AddTrack|Tempo", "AddTrack|Signature", "AddTrack|VCA Fader", "AddTrack|Sampler",
        "AddTrack|Marker", "AddTrack|Arranger", "AddTrack|Ruler", "Devices|Mixer", "Devices|MixConsole Lower Zone", "Devices|VST Instruments"};
    const std::string pair = std::string(d.category) + "|" + d.name;
    for (const char* e : exact) if (pair == e) return true;
    return !strcmp(d.category, "Window Zones");
}
// Calls one of the two functions of the command manager. False: not called (service not there or not the known one), or faulted.
static bool callCommand(const char* target, const Deferred& d, int& result, bool& faulted) {
    bool called = false; int32_t got = -1; AddTrackCall scope;
    auto body = [&] {
        static rw::Cmd c; uintptr_t t = 0;
        { NativeRegionCacheScope regions; if (rw::commandService(c)) t = rw::wtarget(c.iface, target); }
        if (!t) return;
        if (&d == &job && job.state == Job::Running && !strcmp(target, "w.cmd.execute")) {
            if (!strcmp(d.category, "AddTrack")) scope.begin();
            job.why = commandProject(job);   // last check before actual dispatch, no second enable or retry
            if (job.why) return;
            job.attempted = true; ++rw::ws.commandsExecuted; bridgeLog16("ui.deferred_command_begin");
        }
        rw::wcall(); got = reinterpret_cast<CommandFn>(rcx::callAddress(t))(reinterpret_cast<void*>(c.iface), d.category, d.name); called = true;
    };
    if (!H16_GUARD(body, "ui_command")) { faulted = true; rcx::state.hostFault = true; rcx::latch("ui_command", "read_chain_guarded_fault_during_host_call"); rw::wdrop("host_fault"); return false; }
    result = got; return called;
}
static void stopCommand() { addCall = nullptr; rcx::pp::filedrop::stop(); rcx::pl::editor::stop(); if (job.timer) KillTimer(nullptr, job.timer); job.timer = 0; if (job.state == Job::Queued) job.state = Job::None; }   // the service stops
static void CALLBACK runCommand(HWND, UINT, UINT_PTR id, DWORD) {
    if (job.state != Job::Queued || !id || id != job.timer) return;
    if (rcx::state.busy || laneActive) return;   // a request opened a message loop before the command began: after it
    KillTimer(nullptr, job.timer); job.timer = 0; job.since = GetTickCount64(); job.state = Job::Running;
    bool faulted = false; int result = -1;
    if (!job.why) job.why = rcx::hostCallRefusal();
    if (!job.why && !callCommand("w.cmd.execute", job, result, faulted) && !job.why)
        job.why = faulted ? "host_fault" : "command_service_unavailable";
    // Close and Quit can change the active document as their intended effect.
    if (!job.why && job.attempted && strcmp(job.category, "File")) job.why = commandProject(job);
    job.result = job.attempted ? result : -1;
    job.state = !job.attempted && (job.why == kProjectChanged || job.why == kProjectUnknown) ? Job::Refused : Job::Returned;
    bridgeLog16("ui.deferred_command_returned", job.result);
}
static void command(FILE* f, const char* arg) {
    Deferred d; int raw = -1; bool faulted = false;
    if (!payload(arg, d)) return commandNotQueued(f, "invalid_command_payload");
    if (!listed(d)) return commandNotQueued(f, "command_not_in_ui_thread_list_use_dispatch_command");
    if (isNested) return commandNotQueued(f, "main_lane_busy_retry_after_it_answers");
    if (job.state == Job::Queued || job.state == Job::Running) return commandNotQueued(f, "a_deferred_command_is_still_running");
    if (const char* why = rcx::hostCallRefusal()) return commandNotQueued(f, why);
    if (const char* why = commandProject(d, true)) return commandNotQueued(f, why);
    rcx::gateLogReset();
    if (!callCommand("w.cmd.isEnabled", d, raw, faulted)) return commandNotQueued(f, faulted ? "read_chain_guarded_fault_during_host_call" : "command_service_unavailable");
    if (raw) { fputs("\"dispatch_attempted\":false,\"outcome\":\"not_submitted\",", f); fprintf(f, "\"ok\":false,\"error\":\"command_not_enabled\",\"raw_state_before\":%d,\"queued\":false}", raw); return; }
    if (const char* why = commandProject(d)) return commandNotQueued(f, why);   // isEnabled may have pumped
    d.timer = SetTimer(nullptr, 0, 0, runCommand); if (!d.timer) return commandNotQueued(f, "post_failed_nothing_queued");
    d.state = Job::Queued; d.request = rw::requestIdNow; job = d;
    fputs("\"ok\":true,\"queued\":true,\"runs_on\":\"host_ui_thread_message_loop\",\"category\":", f); bytes8(f, d.category); fputs(",\"command\":", f); bytes8(f, d.name);
    fputs(",\"effect_verified\":false,\"confirmation_required\":\"ui_status (command state) and an independent read\"", f);
    commandReceipt(f, d); fputc('}', f);
}
static void status(FILE* f) {
    // main_lane_busy: a tick is on the stack below this one, so the main lane waits in a host call. The id is the last request it took.
    // A request held back for Cubase's open modulation step waits in the same way: the caller goes on waiting for it.
    const unsigned long long heldId = isNested ? 0 : rcx::md::heldRequest();
    fprintf(f, "\"ok\":true,\"read_only\":true,\"main_lane_busy\":%s,\"main_lane_busy_ms\":%llu,\"main_lane_last_request\":%llu,\"worker_dispatch_pending\":false,", yes(isNested || heldId), isNested ? GetTickCount64() - blockedSince : heldId ? rcx::nowMs() - rcx::md::held.since : 0ull, heldId ? heldId : mainId);
    if (heldId) fprintf(f, "\"held_request\":%llu,\"held_for\":\"cubase_has_a_modulation_step_open\",", heldId);
    rcx::wr::pr::opn::uiOpenStatus(f);
    fputs("\"command_project_v1\":true,", f);
    // A status observation while a timer waits is evidence too. Never use a later
    // return to the original tab to re-arm a displaced command.
    if (!job.why && (job.state == Job::Queued || (job.state == Job::Running && addCall))) job.why = commandProject(job);
    static const char* const names[] = {"none", "queued", "running", "returned", "refused"};
    fprintf(f, "\"deferred_command\":{\"request\":%llu,\"state\":\"%s\",\"category\":", job.request, names[static_cast<int>(job.state)]); bytes8(f, job.category); fputs(",\"command\":", f); bytes8(f, job.name);
    fprintf(f, ",\"running_ms\":%llu,\"result\":%d", job.state == Job::Running ? GetTickCount64() - job.since : 0ull, job.result);
    if (job.why) fprintf(f, ",\"error\":\"%s\"", job.why);
    if (job.state != Job::None) commandReceipt(f, job);
    if (addCall && !job.why) if (HWND dialog = addCall->observe()) fprintf(f, ",\"add_track_dialog\":\"%llx\"", hx(dialog));
    fputs("}}", f);
}
// ---- the menu of the window (15: host_menu.inc) ----
namespace menu {
#include "host16_host_menu.inc"
}
static const char* const kReads[] = {"ui_status", "ui_windows", "ui_active_window", "ui_capture", "inspect_host_menu", "inspect_host_menu_owners"};
static const char* const kWrites[] = {"ui_press", "ui_set_text", "ui_close", "ui_input", "ui_activate", "ui_command", "invoke_host_menu_path"};
static bool named(const char* op, const char* name) { const size_t n = strlen(name); return !strncmp(op, name, n) && (!op[n] || op[n] == ':'); }
static bool isWrite(const char* op) { for (auto* n : kWrites) if (named(op, n)) return true; return false; }
static bool owns(const char* op) { for (auto* n : kReads) if (named(op, n)) return true; return isWrite(op); }
static bool serves(const char* op) { return !strncmp(op, "ui_", 3) || owns(op); }   // what identity_service::dispatch hands to this lane
static void run(FILE* f, const char* op) {
    if (!owns(op)) return error(f, "unknown_ui_operation");
    if (isWrite(op) && (rcx::state.hostFault || rcx::state.processLatched)) {   // 15: taintRefuses / taintReply (bridge-transaction.inc:451-458)
        fputs("\"write_attempted\":false,\"taint_note\":\"a host fault was caught earlier; every UI action is refused until Cubase restarts; reads stay available, best effort\",", f); return error(f, "bridge_tainted_by_host_fault_writes_refused_until_cubase_restarts");
    }
    const char* arg = strchr(op, ':'); arg = arg ? arg + 1 : "";
    if (isWrite(op)) touchedAt = GetTickCount64();
    if (named(op, "ui_status")) status(f);
    else if (named(op, "ui_windows")) windows(f, arg);
    else if (named(op, "ui_active_window")) fprintf(f, "\"ok\":true,\"read_only\":true,\"active_window\":\"%llx\"}", hx(GetActiveWindow()));
    else if (named(op, "ui_capture")) capture(f, arg);
    else if (named(op, "ui_press")) press(f, arg);
    else if (named(op, "ui_set_text")) setText(f, arg);
    else if (named(op, "ui_close")) closeWindow(f, arg);
    else if (named(op, "ui_input")) input(f, arg);
    else if (named(op, "ui_activate")) activate(f, arg);
    else if (named(op, "inspect_host_menu")) menu::inspectHostMenu(f, arg);
    else if (named(op, "inspect_host_menu_owners")) menu::inspectHostMenuOwners(f);
    else if (named(op, "invoke_host_menu_path")) menu::invokeHostMenuPath(f, rw::requestIdNow, arg);
    else command(f, arg);
}
// From identity_service::dispatch: the main lane, or the UI lane of an ordinary tick. last: the last main request taken.
// 15 has no "busy" answer here (mainLane, :391), so none is given.
static void route(FILE* f, const char* op, bool whole, unsigned long long last) {
    if (!whole) { fputs("\"ok\":false,\"error\":\"ui_request_too_long_refused_not_truncated\",\"ui_request_limit_bytes\":8199}", f); return; }
    laneActive = true; struct Leave { ~Leave() { laneActive = false; } } leave;
    isNested = false; mainId = last; run(f, op);
}
// From a tick inside a tick. Reads bridge-ui-request.txt and answers it with buffers and a stream of its own (15: laneTick).
static void nested(const wchar_t* dir, unsigned long long& lastUi, host16_reply_pending::Reply& reply, unsigned long long lastMain, bool trial) {
    static unsigned long long blocked = 0;
    if (laneActive) return;   // the outer tick is itself serving this lane
    if (blocked != lastMain || !blockedSince) { blocked = lastMain; blockedSince = GetTickCount64(); }
    static wchar_t in[1100], out[1100], temp[1100];
    swprintf_s(in, L"%lsbridge-ui-request.txt", dir); swprintf_s(out, L"%lsbridge-ui-response.json", dir); swprintf_s(temp, L"%lsbridge-ui-response.tmp", dir);
    if (reply.pending()) { reply.publish(temp, out); return; }
    FILE* req = nullptr; _wfopen_s(&req, in, L"rb"); if (!req) return;
    laneActive = true; struct Leave { ~Leave() { laneActive = isNested = false; } } leave;
    static char buffer[8300], op[8200]; const size_t n = fread(buffer, 1, sizeof(buffer) - 1, req); fclose(req); buffer[n] = 0;
    unsigned long long id = 0; int used = 0; op[0] = 0;
    if (sscanf_s(buffer, "%llu %8199s%n", &id, op, static_cast<unsigned>(sizeof(op)), &used) != 2 || !id || id <= lastUi) return;
    if (strncmp(op, "ui_", 3)) { lastUi = id; return; }   // 15: no window request, passed over
    bool whole = n < sizeof(buffer) - 1; for (int k = used; whole && buffer[k]; ++k) if (!isspace(static_cast<unsigned char>(buffer[k]))) whole = false;
    FILE* f = nullptr; _wfopen_s(&f, temp, L"wb"); if (!f) return;   // nothing ran: taken again on the next tick
    lastUi = id; isNested = true; mainId = lastMain;
    fprintf(f, "{\"id\":%llu,\"pid\":%lu,\"thread\":%lu,\"protocol\":1,\"lane\":\"ui\",%s", id, GetCurrentProcessId(), GetCurrentThreadId(), trial ? "\"trial\":true," : "");
    if (!whole) fputs("\"ok\":false,\"error\":\"ui_request_too_long_refused_not_truncated\",\"ui_request_limit_bytes\":8199}", f);
    else try { run(f, op); } catch (...) { fputs("\"ok\":false,\"error\":\"ui_handler_exception\"}", f); }   // never through the frames of the host
    const bool good = !ferror(f), closed = fclose(f) == 0;
    if (good && closed) { reply.hold(id); reply.publish(temp, out); }
}
static void unblocked() { blockedSince = 0; laneActive = false; }   // an ordinary tick runs: nothing is on the stack, also after a frame that never returned

// The question a blocked request waits for, or null: not a loading window, not one whose picture still changes (a drawn progress bar has
// no title of its own to know it by), and not while an answer through this lane is on its way. The caller times it.
static const cls::Win* asks(const cls::Census& seen) {
    static HWND window = nullptr; static unsigned long long look = 0, picture = 0;
    const unsigned long long t = GetTickCount64(); const cls::Win* q = nullptr;
    if (!seen.complete || (touchedAt && t - touchedAt < 3000)) return nullptr;
    for (unsigned i = 0; i < seen.count && !q; ++i) if (cls::question(seen, seen.w[i]) && !rcx::wr::pr::opn::progress(seen.w[i])) q = &seen.w[i];
    if (!q) { window = nullptr; return nullptr; }
    if (window == q->h && t - look < 500) return q;
    look = t; Shot s(q->h); const unsigned long long now = s.printed ? s.digest(0, 0, s.w, s.h, 3) : 0;
    const bool same = window != q->h || now == picture;
    window = q->h; picture = now; return same ? q : nullptr;
}
}  // namespace host16_ui
