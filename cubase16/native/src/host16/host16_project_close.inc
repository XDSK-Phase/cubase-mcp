// fable-16only (2026-12-23). Included inside wr::pr after host16_lifecycle.inc. Closing the sandbox project of 16.
//
//   inspect_project_prompts:expected_pid=<pid>[:terms=1]   (terms=1: also walk the device tree for "modified"; not for polling)
//       level 0, read only: the visible top-level windows of this process with their standard buttons, which of them 15 would
//       count as an open question, the recognised prompt, and the state of the last posted close. Text is read with
//       InternalGetWindowText: no message is sent, so no host window procedure runs. Served while a prompt is open.
//   close_project:expected_pid=<pid>:expected_root=<hex>:expected_path_hex=<utf8 hex>:unsaved=refuse|discard
//       Optional :expected_history=<hex>:expected_epoch=<decimal>:expected_modified=0|1|unknown from observe_project_lifecycle.
//       W5 with its sandbox, build switch kProjectWindowObserved. Posts one WM_CLOSE to the project window and returns; the host
//       closes (and may ask) after this tick, so the mailbox keeps answering.
//   answer_project_prompt:expected_pid=<pid>:expected_root=<hex>:prompt=<hwnd>:button=<hwnd>:answer=dont_save|cancel
//       W5, build switch kSavePromptObserved. Only the save prompt raised by our own close, once: dont_save after unsaved=discard,
//       cancel after unsaved=refuse (15: ui_ops.py _UNSAVED_TO_ANSWER).
//       The permission belongs to that one close. watch() runs on every serving tick (phraseTick) and ends it when the question
//       goes away (Cancel or any other answer, by anyone), when the project list changes and when the host stays idle.
//
// Evidence: WM_CLOSE posted to the project window closed the project on 16.0.5.174 twice (r17-window2/run16/
// closeproj16-A1.txt, -B1.txt: "Cubase Version 15.0.30 <gongcheng> - R17-oracleA", hub only after 1.2 s / 1.1 s). The process main
// window is NOT the target: in R17-L14 it was the floating transport panel. The three save-prompt buttons are those of
// 15 (ui_ops.py DIALOG_RULES save_changes); the 16 prompt itself is not recorded, hence the second switch.
namespace cls {
namespace sw = host16_project_close;
constexpr unsigned kMaxWindows = 96, kMaxButtons = 16;   // 96 as 15 (p2_ui_layer_native.inc:78)
constexpr unsigned long long kSettleMs = 3000, kPerTickMs = 500;   // idle time is counted in served ticks: a host that gets no time serves none
// The recorded strings of the host. The offline tests give their real windows other names, so that no tool that looks for
// Cubase by class or title can take a test window for it; the rules are tested on kHost with filled-in records, no window.
struct Names { const wchar_t *cls, *project, *middle, *box[2], *app; };
static constexpr Names kHost = {L"SteinbergWindowClass", L"Cubase Version ", L" \u5de5\u7a0b - ", {L"cubase pro", L"cubase"}, L"Cubase"};
static const Names& names() {
#ifdef HOST16_PROJECT_CLOSE_TEST_NAMES
    return HOST16_PROJECT_CLOSE_TEST_NAMES();
#else
    return kHost;
#endif
}
static DWORD threadOf(HWND h, DWORD& pid) {
#ifdef HOST16_PROJECT_CLOSE_TEST_THREAD_OF
    return HOST16_PROJECT_CLOSE_TEST_THREAD_OF(h, &pid);   // the shared harness replaces the system function for another scenario
#else
    return GetWindowThreadProcessId(h, &pid);
#endif
}
struct Button { HWND h; int id; wchar_t text[64]; };
struct Child { HWND h; int id; bool live; wchar_t cls[48], text[64]; };   // any child that is no Button: the questions of 16 draw their buttons (live c-01 to c-03, 2026-12-23)
struct Win { unsigned children, others; Child other[8]; HWND h, owner; DWORD thread; bool enabled; wchar_t cls[96], title[512]; unsigned buttons; Button button[kMaxButtons]; bool buttonsComplete; };
struct Census { Win w[kMaxWindows]; unsigned count, disabled; bool complete; };
static Census seen, seenAgain;
struct Pending {
    bool valid, discard, may, answered; uintptr_t root; unsigned long long epoch, idle, tickAt; HWND window, dialog;
    DWORD volume; unsigned long long file;
    bool bound; uint64_t request, history, lightweight; int modified;
    bool drawnConsumed; unsigned drawnMessages;
    wchar_t path[pc::kMaxPath + 1]; const char* last; const char* ended;   // ended: why the permission to answer is over
};
static Pending pending{};

static bool hasPrefix(const wchar_t* s, const wchar_t* p) { return !wcsncmp(s, p, wcslen(p)); }
static BOOL CALLBACK onChild(HWND h, LPARAM p) {
    Win& w = *reinterpret_cast<Win*>(p);
    wchar_t cls[16] = {};
    ++w.children;
    if (GetClassNameW(h, cls, 16) && _wcsicmp(cls, L"Button") && w.others < 8) {
        Child& c = w.other[w.others++];
        c.h = h; c.id = GetDlgCtrlID(h); c.live = IsWindowVisible(h) && IsWindowEnabled(h); c.cls[0] = c.text[0] = 0; GetClassNameW(h, c.cls, 48); InternalGetWindowText(h, c.text, 64);
    }
    if (!cls[0] || _wcsicmp(cls, L"Button") || !IsWindowVisible(h) || !IsWindowEnabled(h)) return TRUE;
    if (w.buttons >= kMaxButtons) { w.buttonsComplete = false; return FALSE; }
    Button& b = w.button[w.buttons++];
    b.h = h; b.id = GetDlgCtrlID(h); b.text[0] = 0; InternalGetWindowText(h, b.text, 64);
    return TRUE;
}
static BOOL CALLBACK onWindow(HWND h, LPARAM p) {
    Census& c = *reinterpret_cast<Census*>(p);
    DWORD pid = 0; const DWORD thread = threadOf(h, pid);
    if (pid != GetCurrentProcessId() || !IsWindowVisible(h)) return TRUE;
    if (c.count >= kMaxWindows) { c.complete = false; return FALSE; }
    Win& w = c.w[c.count++];
    w.h = h; w.owner = GetWindow(h, GW_OWNER); w.thread = thread; w.enabled = IsWindowEnabled(h) != FALSE; w.cls[0] = w.title[0] = 0; w.buttons = w.children = w.others = 0; w.buttonsComplete = true;
    if (!GetClassNameW(h, w.cls, 96)) c.complete = false;
    InternalGetWindowText(h, w.title, 512);
    if (!w.enabled) ++c.disabled;
    EnumChildWindows(h, onChild, reinterpret_cast<LPARAM>(&w));
    return TRUE;
}
// Every visible window of this process, as 15 (p2_ui_layer_native.inc:79-85, :104).
static void take(Census& c) { c.count = c.disabled = 0; c.complete = true; if (!EnumWindows(onWindow, reinterpret_cast<LPARAM>(&c))) c.complete = false; }

// A text as 15 compares it (ui_ops.py:22-23 _norm): '&' dropped, runs of white space as one space, trimmed, case folded (ASCII).
static bool textIs(const wchar_t* text, const wchar_t* want) {
    wchar_t t[64]; size_t n = 0; bool gap = false;
    for (; *text; ++text) {
        if (*text == L'&') continue;
        if (iswspace(*text)) { gap = n != 0; continue; }
        if (n + 2 >= 64) return false;
        if (gap) { t[n++] = L' '; gap = false; }
        t[n++] = pc::fold(*text);
    }
    t[n] = 0; return !wcscmp(t, want);
}
using Label = const wchar_t* [4];   // the accepted texts of one button; unused places are null
template <size_t K> static bool oneOf(const wchar_t* text, const wchar_t* const (&want)[K]) { for (auto* w : want) if (w && textIs(text, w)) return true; return false; }
// ui_ops.py DIALOG_RULES: save_changes, project_moved, keep_or_delete_new_files, missing_ports.
static constexpr Label kSave[] = {{L"\u4fdd\u5b58", L"save"}, {L"\u4e0d\u4fdd\u5b58", L"don't save", L"dont save", L"do not save"}, {L"\u53d6\u6d88", L"cancel"}};
static constexpr Label kMoved[] = {{L"\u65b0\u5efa (1)", L"new (1)"}, {L"\u65e7 (2)", L"old (2)"}, {L"\u53d6\u6d88", L"cancel"}};
static constexpr Label kNewFiles[] = {{L"\u5220\u9664", L"delete"}, {L"\u5426", L"no", L"\u4fdd\u7559", L"keep"}};
static constexpr Label kOk[] = {{L"\u786e\u5b9a", L"ok"}};
static constexpr const wchar_t* kPorts[] = {L"\u672a\u627e\u5230\u7aef\u53e3", L"missing ports", L"ports not found"};
template <size_t N> static bool buttonsAre(const Win& w, const Label (&want)[N], const Button* (&at)[N]) {   // exactly these, each once
    if (!w.buttonsComplete || w.buttons != N) return false;
    for (size_t k = 0; k < N; ++k) {
        at[k] = nullptr;
        for (unsigned i = 0; i < w.buttons; ++i) if (oneOf(w.button[i].text, want[k])) { if (at[k]) return false; at[k] = &w.button[i]; }
        if (!at[k]) return false;
    }
    return true;
}
template <size_t N> static bool asks(const Win& w, const Label (&want)[N]) { const Button* at[N] = {}; return buttonsAre(w, want, at); }
static bool steinberg(const Win& w) { return hasPrefix(w.cls, names().cls); }
enum Answer { kDontSave = 1, kCancel = 2 };   // the place of the button in kSave
static bool savePrompt(const Win& w, const Button*& button, Answer which = kDontSave) {
    const Button* at[3] = {};
    if (!w.enabled || !steinberg(w) || !buttonsAre(w, kSave, at)) return false;
    button = at[which]; return true;
}
// The input-method overlay that Windows itself puts into any process (recorded in a test process, 2026-12-23). It is no dialog of the
// host. All five must hold; any one alone could hide a real dialog. Beyond 15, which counts it as a second question.
static bool systemOverlay(const Win& w) {
    return (!wcscmp(w.cls, L"UAC Input Indicator") || !wcscmp(w.cls, L"UAC_InputIndicatorOverlayWnd")) &&
           w.thread != GetCurrentThreadId() && !w.owner && !w.title[0] && w.buttonsComplete && !w.buttons;
}
static const char* kindOf(const Win& w) {
    const Button* d = nullptr;
    if (savePrompt(w, d)) return "save_changes";
    return w.enabled && steinberg(w) && asks(w, kNewFiles) ? "keep_or_delete_new_files" : nullptr;
}
// An open question by the rule of 15 (ui_ops.py:489-502 _lifecycle_windows): the enabled window while another one is disabled
// (likely_modal, p2_ui_layer_native.inc:116-118), any Windows dialog, the missing-ports window, or an owned window with the
// buttons of a known question. With no owner needed, a second un-owned dialog counts too.
static bool question(const Census& c, const Win& w) {
    if (systemOverlay(w)) return false;
    if ((w.enabled && c.disabled) || !wcscmp(w.cls, L"#32770")) return true;
    if (oneOf(w.title, kPorts) && (!w.buttons || asks(w, kOk))) return true;
    return w.owner && (asks(w, kSave) || asks(w, kMoved) || asks(w, kNewFiles));
}
static const Win* anyQuestion(const Census& c) { for (unsigned i = 0; i < c.count; ++i) if (question(c, c.w[i])) return &c.w[i]; return nullptr; }
// The question of the closing project (ui_ops.py:554-561 _stock_prompt): the program's own message title, and no owner or this
// project's window. "A different explicit owner or a different application title cannot authorize a save/discard action."
static bool stockPrompt(const Win& w, HWND project) { return oneOf(w.title, names().box) && (!w.owner || w.owner == project); }
// The question as Cubase 16 shows it (live W2d c-01, r-50): the same window, but text and buttons are drawn, it has no Button child. A button
// message cannot reach it; the window lane reads and presses it (lane ui, adapters/ui_ops.py answer_dialog). Which question it is, the text says.
static bool drawnQuestion(const Win& w, HWND project) { return w.enabled && steinberg(w) && w.buttonsComplete && !w.buttons && stockPrompt(w, project); }
static constexpr char kDrawn[] = "question_buttons_are_drawn_answer_it_through_the_window_lane";
// The one question that may be answered (ui_ops.py:579-592: exactly one, stock, save_changes), or why not.
static const Win* answerable(const Census& c, HWND project, const Button*& button, const char*& why, Answer which = kDontSave) {
    const Win* hit = nullptr; bool blocked = false;
    if (!c.complete) { why = "window_list_incomplete"; return nullptr; }
    for (unsigned i = 0; i < c.count; ++i) {
        const Win& w = c.w[i];
        if (w.h == project) blocked = !w.enabled;
        if (!question(c, w)) continue;
        if (hit) { why = "another_dialog_is_open"; return nullptr; }
        hit = &w;
    }
    if (hit && blocked && drawnQuestion(*hit, project)) { why = kDrawn; button = nullptr; return nullptr; }
    if (!hit || !blocked || !savePrompt(*hit, button, which)) { why = "no_save_prompt_over_the_closing_project"; return nullptr; }
    if (!stockPrompt(*hit, project)) { why = "save_prompt_title_or_owner_is_not_of_the_closing_project"; return nullptr; }
    return hit;
}
// The recorded title form: "Cubase Version <n> <gongcheng> - <project name>", an un-owned window of the host UI thread. Recorded
// only for files last saved by 15.0.30; any other form is refused until kTitleRule15Observed admits the rule of 15 (`rule15`).
static bool projectWindow(const Win& w, const std::wstring& stem, bool rule15 = sw::titleRule15()) {
    if (w.owner || w.thread != GetCurrentThreadId() || !steinberg(w) || !hasPrefix(w.title, rule15 ? names().app : names().project)) return false;
    const std::wstring t(w.title), tail = (rule15 ? L" - " : names().middle) + stem;
    return t.size() > tail.size() && !t.compare(t.size() - tail.size(), tail.size(), tail);
}
static const Win* onlyProjectWindow(const Census& c, const std::wstring& stem, const char*& why, bool rule15 = sw::titleRule15()) {
    const Win* hit = nullptr;
    if (!c.complete) { why = "window_list_incomplete"; return nullptr; }
    for (unsigned i = 0; i < c.count; ++i) if (projectWindow(c.w[i], stem, rule15)) { if (hit) { why = "project_window_not_unique"; return nullptr; } hit = &c.w[i]; }
    if (!hit) why = "project_window_with_the_recorded_title_not_found";
    return hit;
}
static bool fileId(const std::wstring& path, DWORD& volume, unsigned long long& id) {
    const HANDLE h = CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    BY_HANDLE_FILE_INFORMATION i{}; const bool ok = GetFileInformationByHandle(h, &i) != FALSE; CloseHandle(h);
    volume = i.dwVolumeSerialNumber; id = static_cast<unsigned long long>(i.nFileIndexHigh) << 32 | i.nFileIndexLow; return ok;
}
// 16 touches sandbox projects only. 15 closes a project whose file is gone; so does this, by the place its path names.
static const char* outsideTheSandbox(const std::wstring& path) {
    std::wstring final; const char* bad = fs::existingFileInSandbox(sandbox(), path, final);
    if (bad && !strcmp(bad, "source_project_file_missing")) return GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES && pc::strictlyInside(sandbox(), path) ? nullptr : bad;
    return bad ? bad : lw::samePathInsensitive(final, path) ? nullptr : "bound_path_not_canonical_link_or_alias_refused";
}
static std::wstring stemOf(const std::wstring& path) { const std::wstring leaf(pc::leafOf(path)); const size_t dot = leaf.find_last_of(L'.'); return leaf.substr(0, dot); }
static void wide(FILE* f, const wchar_t* s) { jw(f, s); }   // code units: the class name of 16 holds half a surrogate pair
static void handle(FILE* f, HWND h) { if (h) fprintf(f, "\"%llx\"", static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(h))); else fputs("null", f); }

static void emitChildren(FILE* f, const Win& w) {
    RECT r{}; GetWindowRect(w.h, &r);
    fprintf(f, ",\"size\":[%ld,%ld],\"other_children\":[", r.right - r.left, r.bottom - r.top);
    for (unsigned k = 0; k < w.others; ++k) {
        const Child& c = w.other[k];
        fputs(k ? ",{\"class\":" : "{\"class\":", f); wideJson16(f, c.cls, sizeof(c.cls)/sizeof(wchar_t), "class", false); fprintf(f, ",\"id\":%d,\"live\":%s,\"text\":", c.id, jb(c.live)); wide(f, c.text); fputc('}', f);
    }
    fputc(']', f);
}
// Fixed order, every key once, nothing after the last.
static bool field(const char*& p, const char* key, std::string& out, bool last) {
    const size_t n = strlen(key);
    if (strncmp(p, key, n) || p[n] != '=') return false;
    p += n + 1; const char* e = strchr(p, ':');
    if (last ? e != nullptr : e == nullptr) return false;
    if (!e) e = p + strlen(p);
    if (e == p) return false;
    out.assign(p, e); p = last ? e : e + 1; return true;
}
static bool hexValue(const std::string& s, unsigned long long& v) {
    if (s.empty() || s.size() > 16) return false;
    v = 0; for (char c : s) { const int d = lw::hexNibble(c); if (d < 0) return false; v = v << 4 | static_cast<unsigned>(d); }
    return v != 0;
}
// An optional compare-and-post for the two requests separated by a modal loop.
// Do not rewalk the device tree while observing a question. Even if the heavy
// state is unchanged, a newer History step, document or dirty source revokes it.
struct CloseExpectation { bool bound = false; unsigned long long history = 0, epoch = 0; int modified = -1; };
static bool closeNumber(const std::string& v, unsigned long long& n) {
    n = 0;
    if (v.empty() || v.size() > 20) return false;
    for (char c : v) {
        if (c < '0' || c > '9') return false;
        const unsigned digit = unsigned(c-'0');
        if (n > (~0ull-digit)/10) return false;
        n = 10*n + digit;
    }
    return true;
}
static bool readClosePolicy(const char*& p, std::string& policy, CloseExpectation& e) {
    e.bound = strchr(p, ':') != nullptr;
    if (!field(p, "unsaved", policy, !e.bound)) return false;
    if (!e.bound) return true;
    std::string hist, epoch, dirty;
    if (!field(p, "expected_history", hist, false) || !hexValue(hist, e.history) ||
        !field(p, "expected_epoch", epoch, false) || !closeNumber(epoch, e.epoch) ||
        !field(p, "expected_modified", dirty, true) || (dirty!="0" && dirty!="1" && dirty!="unknown")) return false;
    e.modified = dirty=="0" ? 0 : dirty=="1" ? 1 : -1;
    return true;
}
static bool readAnswer(const char*& p, std::string& word, unsigned long long& request) {
    const bool bound = strchr(p, ':') != nullptr;
    if (!field(p, "answer", word, !bound)) return false;
    if (!bound) return true;
    std::string id;
    return field(p, "expected_close_request", id, true) && closeNumber(id, request) && request;
}
static uint64_t closeWord(const Doc& d, const History& h, const CloseTerms& t) {
    wc::Fnv stamp;
    stamp.add(d.primary); stamp.add(d.arrangement); stamp.add(d.file);
    stamp.add(d.dirty); stamp.add(h.modified); stamp.add(t.flag); stamp.add(t.windows);
    return stamp.h;
}
// GetCapture only observes the serving thread. Do not block other desktop input.
static bool capturedByUser() { return GetCapture() && mouseButtonDown(); }
static bool sameClose(const Pending& p, const Doc& d, const History& h, const CloseTerms& t) {
    return d.ok && h.ok && state.scopeEpoch == p.epoch && p.history == h.token &&
           p.lightweight == closeWord(d,h,t);
}

static bool scope(const char*& p, uint32_t& pid, uintptr_t& root) {
    std::string a, b; unsigned long long r = 0;
    if (!field(p, "expected_pid", a, false) || !lw::parsePid(a, pid) || !field(p, "expected_root", b, false) || !hexValue(b, r)) return false;
    root = static_cast<uintptr_t>(r); return true;
}

static bool isOpen(const Registry& g, uintptr_t root) { for (int i = 0; i < g.count; ++i) if (g.projects[i].root == root) return true; return false; }
static void endPermission(const char* why) { if (pending.may) { pending.may = false; pending.ended = why; } }
static void settled(const char* outcome) { state.projectMoving = false; endPermission(outcome); pending.valid = false; pending.last = outcome; }
// What became of our close. WM_CLOSE is taken before any later timer tick, so a host that stays idle with the project still open
// was cancelled, declined, or spent the message elsewhere: the next request starts from the state it finds, as on 15.
static void watch(const Registry& g, const Census& c) {
    if (!pending.valid) return;
    if (!isOpen(g, pending.root)) return settled("closed");
    // A project being taken down is for a moment still listed and no longer active. Nothing may be answered from then on; the watch goes on.
    const bool moved = pending.epoch != state.scopeEpoch;
    if (moved) endPermission("project_list_changed_since_the_close");
    if (pending.may) {
        const Button* d = nullptr; const HWND asked = pending.dialog; bool there = false;
        for (unsigned i = 0; i < c.count; ++i) {
            there |= c.w[i].h == asked;
            if (!pending.dialog && (savePrompt(c.w[i], d) ||
                 (pending.bound && c.disabled && drawnQuestion(c.w[i],pending.window)))) pending.dialog = c.w[i].h;   // the first save question after our close, and no later one
        }
        if (asked && !there) endPermission("the_question_was_answered_or_closed");
    }
    const unsigned long long t = nowMs(), step = t - pending.tickAt < kPerTickMs ? t - pending.tickAt : kPerTickMs; pending.tickAt = t;
    if (c.disabled || hostUiBusyReason()) pending.idle = 0;
    else if ((pending.idle += step) >= kSettleMs) settled(moved ? "project_list_changed_outcome_unknown" : "still_open_host_idle");
}
static void tick() {   // every serving tick; no work unless a close of ours is unresolved. Memory and window reads only.
    if (!pending.valid || state.busy) return;
    if (hostCallRefusal()) return endPermission("bridge_refuses_host_work");
    static Registry g;
    if (!guardedRegistry(g)) return;   // unreadable for the moment: nothing is concluded
    take(seen); watch(g, seen);
}
// The question our close raised, and no other (watch() has noted it), with the button of the policy that close was asked with.
static const Win* ownQuestion(const Census& c, const Button*& button, const char*& why) {
    const Win* hit = answerable(c, pending.window, button, why, pending.discard ? kDontSave : kCancel);
    if (hit && hit->h != pending.dialog) { why = "question_is_not_the_one_our_close_raised"; return nullptr; }
    return hit;
}
// Before any answer which could lose unsaved work, make the same check as
// answer_project_prompt on the main lane. No I/O on ordinary window enumeration.
static const char* closeFileIssue(const Doc& d) {
    DWORD volume = 0; unsigned long long file = 0;
    if (!d.ok || !lw::samePathInsensitive(d.path, pending.path)) return "bound_document_changed_since_the_close";
    if (!fileId(d.path, volume, file) && pending.file) return "bound_document_file_unreadable";
    if (volume != pending.volume || file != pending.file) return "bound_document_changed_since_the_close";
    if (!ps.sandboxLength) return "bound_document_not_in_the_sandbox";
    return outsideTheSandbox(d.path);
}
static const char* takeDrawnAnswer(HWND window, unsigned long long request, bool discard) {
    // This function is called on the owner thread AFTER pixel and placement checks.
    // A missing, different or already settled request must not be promoted to an ordinary click.
    if (!sw::answerEnabled() || !granted(pc::kTransportRung) || hostCallRefusal() || capturedByUser())
        return "close_permission_no_longer_active";
    if (!request || !pending.valid || !pending.bound || pending.request != request || discard != pending.discard ||
        !pending.may || pending.answered || GetActiveWindow() != window) return "close_question_changed";
    static Registry g;
    if (!guardedRegistry(g) || g.activeRoot != pending.root) return "closing_project_no_longer_active";
    take(seenAgain); watch(g, seenAgain);
    const Button* button = nullptr; const char* why = nullptr;
    const Win* q = anyQuestion(seenAgain);
    if (!pending.valid || !pending.may || pending.answered || pending.request != request ||
        pending.dialog != window || !q || q->h != window ||
        ownQuestion(seenAgain, button, why) || why != kDrawn) return "close_question_changed";
    static Doc doc; static History history; static CloseTerms terms;
    if (!guardedDoc(pending.root,doc) || !guardedHistory(history,pending.root)) return "close_snapshot_unavailable";
    guardedCloseTerms(doc, terms, false);
    if (!sameClose(pending,doc,history,terms) || (discard && pending.modified != 1)) {
        endPermission("project_edit_changed_before_answer");
        return "project_edit_changed_before_answer";
    }
    if (discard) if (auto bad=closeFileIssue(doc)) { endPermission(bad); return bad; }
    // Consume first. A failed or partial post must never authorize a second click.
    pending.drawnConsumed = true;
    endPermission("drawn_answer_consumed");
    pending.idle = 0;
    return nullptr;
}
static void recordDrawnPost(unsigned long long request, unsigned messages) {
    if (!pending.valid || pending.request != request || !pending.drawnConsumed) return;
    pending.drawnMessages = messages;
    pending.answered = messages == 3;
    pending.ended = pending.answered ? "answered_by_the_bridge" :
                    messages ? "drawn_answer_partially_posted" : "drawn_answer_not_posted";
}

static bool registry(FILE* f, Registry& g) {
    if (guardedRegistry(g)) return true;
    if (g.identityMismatch) latch("4_registry", g.error);
    else if (g.error) { wbusy(f, g.error); return false; }   // the list is being changed (a project closing or opening): ask again
    projectError(f, g.error ? g.error : "registry_unavailable"); return false;
}

static void inspect(FILE* f, const char* wire) {
    std::string_view asked = wire ? wire : ""; static constexpr std::string_view kTerms = ":terms=1";
    const bool walk = asked.size() > kTerms.size() && asked.substr(asked.size() - kTerms.size()) == kTerms;
    if (walk) asked.remove_suffix(kTerms.size());
    if (!life16::lc::expectedPid(asked, GetCurrentProcessId())) return projectError(f, "expected_pid_required");
    if (const char* why = hostCallRefusal()) return projectError(f, why);
    static Registry g;
    if (!registry(f, g)) return;
    take(seen); watch(g, seen);
    const char* busy = life16::uiIdle();
    static Doc doc; static History past;   // what a close compares; read here also while the user types, drags or has a group open, as 15 closes then
    const bool named = g.activeRoot && guardedDoc(g.activeRoot, doc), known = g.activeRoot && guardedHistory(past, g.activeRoot);
    const std::wstring stem = named ? stemOf(doc.path) : std::wstring();
    fprintf(f, "\"ok\":true,\"read_only\":true,\"expected_pid\":%lu,\"thread_id\":%lu,\"scope_epoch\":%llu,\"project_count\":%d,\"active_root\":",
            GetCurrentProcessId(), GetCurrentThreadId(), static_cast<unsigned long long>(state.scopeEpoch), g.count);
    life16::hexOrNull(f, g.activeRoot);
    fprintf(f, ",\"ui_idle\":%s,\"busy_reason\":", jb(!busy)); js(f, busy);
    fputs(",\"history_token\":", f); if (known) life16::hexOrNull(f, past.token); else fputs("null", f);
    if (g.activeRoot && !known) past.modified = -1;
    static CloseTerms terms; if (named) guardedCloseTerms(doc, terms, walk && !pending.valid && !opn::busy()); else rc::resetInPlace(terms);
    const int changed = named ? modifiedState(past, doc, terms) : -1;
    emitModified(f, changed, g.activeRoot ? unknownWhy(changed) : nullptr, doc, terms);
    fputs(",\"asked_during_open\":", f); js(f, opn::askedDuringOpen(g.activeRoot));   // r-50: observed with the folder question answered New
    fputs(",\"unread\":", f); js(f, !g.activeRoot ? nullptr : !named ? doc.why : !known ? past.error : nullptr);
    // Each term from its own place. r-50: the first five were clear and Cubase asked; the device nodes and the window manager were not read then.
    fputs(",\"unsaved_terms\":", f);
    if (!named || !known) fputs("null", f);
    else {
        fprintf(f, "{\"root_flags\":%u,\"top_is_saved_top\":%s,\"pool_bit\":%d,\"arrangement_byte\":%u", past.projectFlags, jb(past.top.entry == past.savedTop), past.poolBit, doc.dirty);
        for (int i = 0; i < 2; ++i) { fprintf(f, ",\"%s_0x144\":", i ? "root" : "arrangement"); if (doc.flagRead[i]) fprintf(f, "%u", doc.flagWord[i]); else fputs("null", f); }
        fprintf(f, ",\"device_nodes\":%s,\"device_nodes_walked\":%u,\"device_nodes_set\":%u,\"window_manager\":%s,\"not_read\":", triBool(terms.device), terms.nodes, terms.set, triBool(terms.windows));
        js(f, terms.why); fputc('}', f);
    }
    fprintf(f, ",\"disabled_windows\":%u,\"complete\":%s,\"windows\":[", seen.disabled, jb(seen.complete));
    for (unsigned i = 0; i < seen.count; ++i) {
        const Win& w = seen.w[i];
        fputs(i ? ",{\"handle\":" : "{\"handle\":", f); handle(f, w.h); fputs(",\"owner\":", f); handle(f, w.owner);
        fprintf(f, ",\"enabled\":%s,\"class\":", jb(w.enabled)); wideJson16(f, w.cls, sizeof(w.cls)/sizeof(wchar_t), "class", false); fputs(",\"title\":", f); wide(f, w.title);
        fprintf(f, ",\"host_thread\":%s,\"question\":%s", jb(w.thread == GetCurrentThreadId()), jb(question(seen, w)));
        fprintf(f, ",\"system_overlay\":%s,\"project_title\":", jb(systemOverlay(w)));
        js(f, !named ? nullptr : projectWindow(w, stem, false) ? "recorded" : projectWindow(w, stem, true) ? "rule_of_15" : nullptr);
        fputs(",\"prompt\":", f); js(f, kindOf(w)); fprintf(f, ",\"buttons_complete\":%s,\"buttons\":[", jb(w.buttonsComplete));
        for (unsigned k = 0; k < w.buttons; ++k) { fputs(k ? ",{\"handle\":" : "{\"handle\":", f); handle(f, w.button[k].h); fprintf(f, ",\"id\":%d,\"text\":", w.button[k].id); wide(f, w.button[k].text); fputc('}', f); }
        fprintf(f, "],\"children\":%u", w.children);
        if (question(seen, w)) emitChildren(f, w);
        fputc('}', f);
    }
    fprintf(f, "],\"close\":{\"pending\":%s,\"root\":", jb(pending.valid)); life16::hexOrNull(f, pending.valid ? pending.root : 0);
    fprintf(f, ",\"prompt_answered\":%s,\"last_outcome\":", jb(pending.answered)); js(f, pending.last);
    if (pending.drawnConsumed)
        fprintf(f, ",\"answer_consumed\":true,\"drawn_messages_posted\":%u", pending.drawnMessages);
    const Button* button = nullptr; const char* why = pending.valid ? pending.ended : "no_own_close_is_pending";
    const Win* may = pending.valid && pending.may ? ownQuestion(seen, button, why) : nullptr;
    fputs(",\"answerable\":", f); handle(f, may ? may->h : nullptr); fputs(",\"dont_save\":", f); handle(f, may && pending.discard ? button->h : nullptr);
    fputs(",\"cancel\":", f); handle(f, may && !pending.discard ? button->h : nullptr);
    fputs(",\"not_answerable_because\":", f); js(f, may ? nullptr : why);
    fputs(",\"drawn_question\":", f);   // the window to give to the window lane; only while our close is unresolved
    { const Win* q = !may && why == kDrawn ? anyQuestion(seen) : nullptr; handle(f, q ? q->h : nullptr); }
    fputs(",\"close_request_id\":", f);
    if (pending.valid && pending.request) fprintf(f, "%llu", static_cast<unsigned long long>(pending.request)); else fputs("null", f);
    const bool comparable = pending.valid && pending.bound;
    const bool matches = comparable && pending.may && known && named && pending.root==g.activeRoot &&
        granted(pc::kTransportRung) && !capturedByUser() &&
        sameClose(pending, doc, past, terms) && (!pending.discard || !closeFileIssue(doc));
    fputs(",\"close_snapshot_current\":", f); fputs(comparable ? jb(matches) : "null", f);
    fputs(",\"mismatch_while_changing\":", f);   // what a read met while the project was being closed or opened: the cause, no latch
    if (state.movedAt) { fputs("{\"step\":", f); js(f, state.movedAt); fputs(",\"reason\":", f); js(f, state.movedWhy); fputc('}', f); } else fputs("null", f);
    fputc('}', f); opn::report(f);
    fputs(",\"messages_sent\":0,\"host_calls_this_request\":0,\"host_writes\":0,\"project_touched\":false}", f);
}
static void close(FILE* f, const char* op) {
    if (!needLevel(f, pc::kTransportRung)) return;
    const char* p = strchr(op, ':'); uint32_t pid = 0; uintptr_t root = 0; std::string path8, unsaved, raw; std::wstring want;
    CloseExpectation asked{};
    if (!p || !scope(++p, pid, root) || !field(p, "expected_path_hex", path8, false) ||
        !lw::hexDecode(path8, raw) || !fs::toWide(raw, want) || !readClosePolicy(p, unsaved, asked) || (unsaved != "refuse" && unsaved != "discard"))
        return projectError(f, "invalid_close_project_wire");
    if (pid != GetCurrentProcessId()) return projectError(f, "project_lifecycle_pid_or_thread_mismatch");
    if (!ps.sandboxLength) return projectError(f, "sandbox_root_required_at_the_w5_w13_w14_or_w15_raise");
    if (const char* refusal = hostCallRefusal()) return projectError(f, refusal);
    static Registry g; static History h0; static Doc d0, d1;
    if (!registry(f, g)) return;
    take(seen); watch(g, seen);
    if (pending.valid) return projectError(f, "previous_close_not_settled");   // never posted twice
    if (opn::busy()) return projectError(f, "previous_open_not_settled");
    if (!g.activeRoot || g.activeRoot != root) return projectError(f, "active_project_identity_mismatch");
    if (asked.bound && capturedByUser()) return wbusy(f, "host_mouse_capture");
    if (!guardedHistory(h0, root)) h0.modified = -1;   // not known: sent all the same, below
    if (const char* busy = hostBusyReason()) return wbusy(f, busy);   // a caret, a held mouse button or an open history group do not stop a close on 15
    if (anyQuestion(seen)) return wbusy(f, "modal_dialog_open");   // facade.py:14436 lifecycle_busy, before anything is sent
    if (!guardedDoc(root, d0)) return projectError(f, d0.why);
    if (!lw::absoluteCprPath(d0.path)) return projectError(f, "native_project_file_is_not_an_absolute_cpr");
    if (const char* bad = outsideTheSandbox(d0.path)) return projectError(f, bad);
    if (!lw::samePathInsensitive(want, d0.path)) return projectError(f, "expected_path_is_not_the_bound_project");
    static CloseTerms terms; guardedCloseTerms(d0, terms, true);
    const int dirty = modifiedState(h0, d0, terms);   // unknown: sent all the same, the question tells, as on 15 (facade.py:14443-14453)
    if (asked.bound && (asked.epoch != state.scopeEpoch || !h0.ok || h0.token != asked.history ||
                        (asked.modified >= 0 && asked.modified != dirty)))
        return projectError(f, "project_edit_changed_before_close");
    if (dirty == 1 && unsaved == "refuse") {
        ++ps.refusals; ++ws.refusals;
        fputs("\"ok\":false,\"error\":\"project_has_unsaved_changes\"", f); emitLatchCause(f); emitModified(f, dirty, nullptr, d0, terms);
        fputs(",\"executed\":false,\"submitted\":false,\"native_called\":null,\"host_calls_this_request\":0,", f); emitLevelMembers(f);
        fputs(",\"project_touched\":false,\"host_verified_on_build\":false}", f); return;
    }
    if (dirty && dirty != kMoreUnread && !sw::answerEnabled()) return projectError(f, "discard_of_unsaved_changes_needs_the_save_prompt_answer", sw::kAnswerResolver);   // never leave a question that nothing may answer
    const char* why = nullptr;
    const Win* w = onlyProjectWindow(seen, stemOf(d0.path), why);
    if (!w) return projectError(f, why);
    const HWND target = w->h; Pending next{};
    next.request = requestIdNow;
    next.bound = asked.bound;
    next.history = h0.token; next.modified = dirty; next.epoch = state.scopeEpoch;
    next.lightweight = closeWord(d0, h0, terms);
    if (!fileId(d0.path, next.volume, next.file)) next.volume = 0, next.file = 0;   // no file: only the path says which document it is
#ifdef HOST16_READ_CHAIN_TEST_STEP
    HOST16_READ_CHAIN_TEST_STEP("project_close_before_last_read");
#endif
    take(seenAgain);
    const Win* again = onlyProjectWindow(seenAgain, stemOf(d0.path), why);
    // a read that fails is reported as that, never as a change
    static Registry g1;
    if (!seenAgain.complete) return projectError(f, "window_list_incomplete");
    if (!registry(f, g1)) return;
    if (!guardedDoc(root, d1)) return projectError(f, d1.why ? d1.why : "bound_document_unreadable");
    if (const char* busy = hostBusyReason()) return wbusy(f, busy);
    if (!again || again->h != target || anyQuestion(seenAgain) || !sameDocument(d0, d1) || !granted(pc::kTransportRung) ||
        g1.activeRoot != root || ws.scopeEpoch != state.scopeEpoch || (next.bound && capturedByUser()))
        return projectError(f, "project_or_window_changed_before_close");
    if (next.bound) {
        static History latest; static CloseTerms current;
        guardedCloseTerms(d1, current, false);
        if (!guardedHistory(latest, root) || !sameClose(next, d1, latest, current))
            return projectError(f, "project_edit_changed_before_close");
        // A later discard must not be inferred from an unobserved initial state.
        if (unsaved == "discard" && asked.modified < 0 && dirty == 1)
            return projectError(f, "discard_needs_the_observed_modified_state");
    }
    pending = next; pending.discard = unsaved == "discard"; pending.root = root; pending.epoch = state.scopeEpoch; pending.idle = 0; pending.tickAt = nowMs(); pending.window = target;
    wcsncpy_s(pending.path, d0.path.c_str(), _TRUNCATE);
    const bool posted = PostMessageW(target, WM_CLOSE, 0, 0) != FALSE;
    pending.valid = state.projectMoving = posted; state.movedAt = state.movedWhy = nullptr; pending.may = posted; pending.last = posted ? "posted" : "not_posted";
    if (posted) { ++ps.closesPosted; wuse(); }
    fprintf(f, "\"ok\":%s,\"error\":%s,\"submitted\":%s,\"message\":\"WM_CLOSE\",\"window\":", jb(posted), posted ? "null" : "\"window_did_not_accept_the_message\"", jb(posted));
    handle(f, target); fputs(",\"title\":", f); wide(f, w->title); fputs(",\"path\":", f); jpath(f, d0.path);
    emitModified(f, dirty, unknownWhy(dirty), d0, terms);
    if (next.bound) fputs(",\"close_snapshot_matched\":true", f);
    fprintf(f, ",\"unsaved\":\"%s\",\"outcome\":\"pending\",\"verify_with\":\"inspect_project_prompts\",\"automatic_retry\":false,\"host_calls_this_request\":0,", unsaved.c_str());
    emitLevelMembers(f); fprintf(f, ",\"project_touched\":%s,\"host_verified_on_build\":false}", jb(posted));
}
static void answer(FILE* f, const char* op) {
    if (!sw::answerEnabled()) return projectError(f, sw::kAnswerOff, sw::kAnswerResolver);
    if (!needLevel(f, pc::kTransportRung)) return;
    const char* p = strchr(op, ':'); uint32_t pid = 0; uintptr_t root = 0; std::string a, b, word; unsigned long long dialog = 0, pressed = 0;
    unsigned long long expectedRequest = 0;
    if (!p || !scope(++p, pid, root) || !field(p, "prompt", a, false) || !hexValue(a, dialog) || !field(p, "button", b, false) || !hexValue(b, pressed) ||
        !readAnswer(p, word, expectedRequest) || (word != "dont_save" && word != "cancel")) return projectError(f, "invalid_answer_project_prompt_wire");
    if (pid != GetCurrentProcessId()) return projectError(f, "project_lifecycle_pid_or_thread_mismatch");
    if (const char* refusal = hostCallRefusal()) return projectError(f, refusal);
    static Registry g; static Doc d;
    if (!registry(f, g)) return;
    take(seen); watch(g, seen);
    if (!pending.valid || pending.root != root) return projectError(f, "no_own_close_of_this_project_is_pending");
    if ((expectedRequest && expectedRequest != pending.request) || (!expectedRequest && pending.bound))
        return projectError(f, "close_request_changed_before_answer");
    const bool discard = word == "dont_save";
    if (discard && !pending.discard) return projectError(f, "close_was_not_requested_with_unsaved_discard");
    if (!discard && pending.discard) return projectError(f, "cancel_answers_only_a_close_with_unsaved_refuse");
    if (pending.answered) return projectError(f, "prompt_already_answered_once");
    if (!pending.may) return projectError(f, "permission_to_answer_ended_with_its_question");
    if (discard) {   // Cancel loses nothing, whatever happened to the project meanwhile
        if (!guardedDoc(root, d)) return projectError(f, d.why ? d.why : "bound_document_unreadable");
        if (const char* bad = closeFileIssue(d)) return projectError(f, bad);
    }
    const Button* button = nullptr; const char* why = nullptr;
    const Win* hit = ownQuestion(seen, button, why);
    if (!hit) return projectError(f, why);
    if (reinterpret_cast<uintptr_t>(hit->h) != dialog || reinterpret_cast<uintptr_t>(button->h) != pressed) return projectError(f, "prompt_or_button_is_not_the_inspected_one");
    if (pending.bound) {
        static History latest; static CloseTerms current;
        if (g.activeRoot != root || !guardedHistory(latest, root) || (!discard && !guardedDoc(root, d)))
            return projectError(f,"project_snapshot_unavailable_before_answer");
        guardedCloseTerms(d, current, false);
        if (capturedByUser()) return wbusy(f,"host_mouse_capture");
        if (!sameClose(pending, d, latest, current) || (discard && pending.modified != 1)) {
            endPermission("project_edit_changed_before_answer");
            return projectError(f,"project_edit_changed_before_answer");
        }
    }
    endPermission("answer_consumed"); pending.idle = 0;   // consume before the message; never replay an unclear press
    const bool posted = PostMessageW(button->h, BM_CLICK, 0, 0) != FALSE;
    pending.answered = posted;
    pending.ended = posted ? "answered_by_the_bridge" : "button_did_not_accept_the_message";
    if (posted) { ++ps.promptsAnswered; wuse(); }
    fprintf(f, "\"ok\":%s,\"error\":%s,\"submitted\":%s,\"answer\":\"%s\",\"button_text\":", jb(posted), posted ? "null" : "\"button_did_not_accept_the_message\"", jb(posted), word.c_str());
    wide(f, button->text); fputs(",\"outcome\":\"pending\",\"verify_with\":\"inspect_project_prompts\",\"automatic_retry\":false,\"host_calls_this_request\":0,", f);
    emitLevelMembers(f); fprintf(f, ",\"project_touched\":%s,\"host_verified_on_build\":false}", jb(posted));
}
}  // namespace cls
