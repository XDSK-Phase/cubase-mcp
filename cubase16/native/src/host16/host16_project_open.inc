// fable-16only (2026-12-23). Included inside wr::pr after host16_project_close.inc. Opening a sandbox .cpr on 16, from one request.
//
//   open_project:expected_pid=<pid>:sandbox_hex=<utf8 hex>:path_hex=<utf8 hex>[:folder=new|old]:start=native|handoff|with_file
//       Build switch kProjectOpenObserved. No level: at the hub there is no project a level could be raised for. The request names its
//       own sandbox, by the rules of the W5 raise. start=native also beside open projects, as on 15; a handoff only at the hub (the
//       running host would ask whether to activate).
//       native:    the application's own open call, on the serving tick after the reply (own switch kNativeOpenObserved), as
//                  open_native_project does on 15 (p0_project_lifecycle_open.hpp): the recent-file flag is off during the call, so the
//                  host does not ask whether to activate. 15 replies after the load, and a long load then ends as "outcome unknown" in
//                  the client (handoff/STATUS.md:378); here the reply is out before the call. A question raised inside the call blocks
//                  the serving tick, so a thread timer of this file (kCallTimerMs) looks at the questions meanwhile.
//       handoff:   starts this host's own program once with the file, as a double click does; the running host takes the file over.
//       with_file: starts nothing. For a host that was started with this very file: its own command line must name it.
//       The reply comes at once. watch() then answers, on the serving ticks, each question 15 answers by itself, once:
//         project_moved          folder=new: New (15, ui_ops.py ANSWERS), folder=old: Old, only when asked for
//         select_project_folder  always types the .cpr's own folder, reads it back, confirms (facade.py own folder). What the chooser
//                                shows is never accepted: it was the OLD project's folder live, and the host crashed while loading (2026-12-23)
//         missing_files          SC_CLOSE: opens with those files offline
//       Every other question, two at once, or one that ignores its answer is left to the user and named (missing ports and newer
//       backup too: 15 reads their text by OCR first). inspect_project_prompts gives the state in its member "open".
//   handoff and with_file call no host function address: one process start and window messages.
//   native calls six: operator new, the FNPath constructor, the flag setter twice, application slot 47, the release of the file object.
#pragma comment(lib, "gdi32.lib")   // picture()
namespace opn {
namespace sw = host16_project_close;
constexpr unsigned long long kLookMs = 300, kPressMs = 2000, kOpenedMs = 1000, kNothingMs = 15000, kTickMs = 500;   // observation after one post only
enum Rule { kNone = 0, kMovedRule, kFolderRule, kMissingRule, kRules };
static constexpr const char* kRuleName[kRules] = {nullptr, "project_moved", "select_project_folder", "missing_files"};
static constexpr cls::Label kPick[] = {{L"\u9009\u62e9\u6587\u4ef6\u5939", L"select folder", L"\u786e\u5b9a", L"ok"}, {L"\u53d6\u6d88", L"cancel"}};
static constexpr const wchar_t* kPickTitle[] = {L"\u9009\u62e9\u5de5\u7a0b\u6587\u4ef6\u5939", L"\u9009\u62e9\u9879\u76ee\u6587\u4ef6\u5939", L"select project folder", L"choose project folder", L"set project folder"};
static constexpr const wchar_t* kMissingTitle[] = {L"\u67e5\u627e\u7f3a\u5931\u6587\u4ef6", L"resolve missing files"};
// load_progress.py _LOADING and _OPEN, without white space and trailing dots
static constexpr const wchar_t* kProgress[] = {L"\u6b63\u5728\u52a0\u8f7dmixconsole", L"\u52a0\u8f7dmixconsole", L"loadingmixconsole", L"\u6b63\u5728\u52a0\u8f7d\u63d2\u4ef6", L"\u6b63\u5728\u52a0\u8f7d\u4e50\u5668",
    L"loadingplug-in", L"loadingplugin", L"loadinginstrument", L"loadingvstinstrument", L"loadingvstplug-in", L"\u8bfb\u53d6\u5de5\u7a0b\u6587\u4ef6", L"\u6b63\u5728\u8bfb\u53d6\u5de5\u7a0b\u6587\u4ef6", L"readingprojectfile", L"readingproject",
    L"\u6b63\u5728\u52a0\u8f7d\u5de5\u7a0b", L"loadingproject"};
static constexpr cls::Label kAbort[] = {{L"\u4e2d\u65ad", L"abort", L"cancel", L"\u53d6\u6d88"}};

struct Opening {
    unsigned long long request; bool folderConsumed;
    fs::Facts source; bool scopedByCaller, haveDirty; uintptr_t fromRoot; uint64_t fromEpoch, previousHistory, previousDirty, fromOrigin;
    uintptr_t before[kMaxOpenProjects]; int beforeCount;   // what was open when the call was made
    uintptr_t root; const char* asked;   // the project it became; the question seen meanwhile, whoever answered it
    bool valid, old, may, opened, native, restored, unchanged; unsigned calls; int returned; const char* refused; HANDLE helper;
    unsigned long long seenAt, pressedAt, openedAt, last, idle; HWND dialog; Rule done[kRules]; bool posted[kRules]; unsigned answers;
    wchar_t box[pc::kMaxPath + 1], path[pc::kMaxPath + 1], folder[pc::kMaxPath + 1], shown[pc::kMaxPath + 1], title[128], picture[pc::kMaxPath + 1]; const char* outcome; const char* stopped;
};
static Opening opening{};
static cls::Census now;
static bool busy() { return opening.valid; }
static const char* askedDuringOpen(uintptr_t root) { return root && opening.root == root ? opening.asked : nullptr; }

static bool progress(const cls::Win& w) {
    if (!cls::steinberg(w) || !w.buttonsComplete || w.buttons > 1 || (w.buttons && !cls::asks(w, kAbort))) return false;
    wchar_t t[64]; size_t n = 0;
    for (const wchar_t* s = w.title; *s; ++s) { if (iswspace(*s)) continue; if (n + 1 >= 64) return false; t[n++] = pc::fold(*s); }
    while (n && (t[n - 1] == L'.' || t[n - 1] == L'\u2026')) --n;
    t[n] = 0;
    for (auto* p : kProgress) if (!wcscmp(t, p)) return true;
    return false;
}
struct Edits { HWND h; unsigned n; };
static BOOL CALLBACK onEdit(HWND h, LPARAM p) {
    wchar_t c[16] = {}; Edits& e = *reinterpret_cast<Edits*>(p);
    if (GetClassNameW(h, c, 16) && !_wcsicmp(c, L"Edit") && IsWindowVisible(h) && IsWindowEnabled(h)) { e.h = h; ++e.n; }
    return TRUE;
}
// The question by its title, class and exact buttons (ui_ops.py classify), with the button of the wanted answer (null: SC_CLOSE).
static Rule ruleOf(const cls::Win& w, bool old, HWND& button, HWND& edit) {
    const cls::Button* m[3] = {}; const cls::Button* p[2] = {};
    button = edit = nullptr;
    if (!w.enabled || w.thread != GetCurrentThreadId()) return kNone;
    if (cls::steinberg(w) && cls::oneOf(w.title, cls::names().box) && cls::buttonsAre(w, cls::kMoved, m)) { button = m[old ? 1 : 0]->h; return kMovedRule; }
    if (cls::steinberg(w) && cls::oneOf(w.title, cls::names().box) && w.buttonsComplete && !w.buttons) {   // the same question with buttons that are no Windows buttons
        HWND hit[3] = {}; unsigned n = 0;
        for (unsigned i = 0; i < w.others; ++i) for (unsigned k = 0; k < 3; ++k) if (w.other[i].live && cls::oneOf(w.other[i].text, cls::kMoved[k])) { ++n; hit[k] = w.other[i].h; }
        if (n == 3 && hit[0] && hit[1] && hit[2]) { button = hit[old ? 1 : 0]; return kMovedRule; }
    }
    if (cls::steinberg(w) && cls::oneOf(w.title, kMissingTitle) && w.buttonsComplete && !w.buttons) return kMissingRule;
    if (!wcscmp(w.cls, L"#32770") && cls::oneOf(w.title, kPickTitle) && cls::buttonsAre(w, kPick, p)) {
        Edits e{}; EnumChildWindows(w.h, onEdit, reinterpret_cast<LPARAM>(&e));
        if (e.n == 1) { button = p[0]->h; edit = e.h; return kFolderRule; }
    }
    return kNone;
}
static void dropHelper() { if (opening.helper) CloseHandle(opening.helper); opening.helper = nullptr; }
static void settle(const char* outcome) { state.projectMoving = false; dropHelper(); opening.valid = opening.may = false; opening.outcome = outcome; }
// Keep the message envelope. No diagnostic screenshot in the release.
static bool picture(HWND, const std::wstring&, wchar_t (&path)[pc::kMaxPath + 1]) {
    path[0] = 0;
    return false;
}
static void leave(const char* why, const cls::Win& w) { picture(w.h, opening.box, opening.picture); opening.may = false; opening.stopped = why; opening.dialog = w.h; wcsncpy_s(opening.title, w.title, _TRUNCATE); }
static bool typeFolder(HWND edit) {
    wchar_t t[pc::kMaxPath + 1] = {};
    SendMessageW(edit, WM_GETTEXT, pc::kMaxPath, reinterpret_cast<LPARAM>(opening.shown));   // a child of this very thread: no wait on another one
    SendMessageW(edit, WM_SETTEXT, 0, reinterpret_cast<LPARAM>(opening.folder));
    SendMessageW(edit, WM_GETTEXT, pc::kMaxPath, reinterpret_cast<LPARAM>(t));
    return !wcscmp(t, opening.folder);
}
static bool windowsButton(HWND h) { wchar_t c[16] = {}; return GetClassNameW(h, c, 16) && !_wcsicmp(c, L"Button"); }
static void question(const cls::Win& w, unsigned long long t) {
    if (w.thread != GetCurrentThreadId()) return leave("question_not_on_the_opening_thread",w);
    if (opening.dialog != w.h) { opening.dialog = w.h; opening.seenAt = t; opening.pressedAt = 0; return; }
    if (opening.pressedAt) {
        // A sent click may have been consumed even while the window is still visible.
        // Never activate that window or try a second input against a potentially reused handle.
        if (t - opening.pressedAt >= kPressMs) leave("the_question_ignored_its_answer", w);
        return;
    }
    if (t - opening.seenAt < kLookMs) return;
    if (!opening.asked) opening.asked = "a_question";   // drawn by Cubase: which one is not known here
    HWND button = nullptr, edit = nullptr; const Rule r = ruleOf(w, opening.old, button, edit);
    if (r == kNone && w.buttonsComplete && !w.buttons && t - opening.seenAt < kPressMs) return;   // its buttons may still come
    if (r == kNone) return leave("this_question_has_no_automatic_answer", w);
    for (unsigned i = 0; i < opening.answers; ++i) if (opening.done[i] == r) return leave("the_same_question_came_twice", w);
    if (r == kMovedRule || r == kFolderRule) opening.asked = "the_project_folder_question";
    if (r == kFolderRule && !typeFolder(edit)) return leave("the_folder_field_did_not_take_the_folder", w);
    const unsigned index = opening.answers++;
    opening.done[index] = r; opening.pressedAt = t;   // before the message: never answered twice
    if (button && !windowsButton(button)) {
        const BOOL down = PostMessageW(button, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(4, 4));
        opening.posted[index] = down && PostMessageW(button, WM_LBUTTONUP, 0, MAKELPARAM(4, 4));
    } else {
        opening.posted[index] = (button ? PostMessageW(button, BM_CLICK, 0, 0)
                                        : PostMessageW(w.h, WM_SYSCOMMAND, SC_CLOSE, 0)) != FALSE;
    }
    if (!opening.posted[index]) leave("question_answer_post_not_confirmed", w);
}
// Looks at the open questions and answers the one that has a rule. True: something is on screen or loading.
static bool questions(unsigned long long t, bool& complete) {
    cls::take(now);
    complete = now.complete;
    if (!complete) return true;
    const cls::Win* ask = nullptr; unsigned n = 0; bool loading = false;
    for (unsigned i = 0; i < now.count; ++i) {
        if (progress(now.w[i])) { loading = true; continue; }
        if (cls::question(now, now.w[i])) { ask = &now.w[i]; ++n; }
    }
    // A question the automation could not identify is a handoff. Clearing it
    // does not grant permission to answer a different question for the user.
    if (opening.stopped && (!n || (n == 1 && ask->h != opening.dialog))) {
        // The folder picker can follow the native question immediately when the
        // user answered the custom-drawn buttons (f16_drawn). Only this specific
        // continuation, never a stock button on a later, unrelated question.
        HWND button = nullptr, edit = nullptr;
        if (n==1 && ask->thread==GetCurrentThreadId() && !opening.answers &&
            !strcmp(opening.stopped,"this_question_has_no_automatic_answer") &&
            cls::oneOf(opening.title,cls::names().box) && opening.asked && !strcmp(opening.asked,"a_question") &&
            ruleOf(*ask,opening.old,button,edit)==kFolderRule)
            opening.may = true;
        opening.stopped = nullptr;
    }
    if (n > 1) { if (opening.may) leave("more_than_one_question_is_open", *ask); }
    else if (n) { if (opening.may) question(*ask, t); }
    else { opening.dialog = nullptr; opening.pressedAt = 0; }
    return n || loading;
}
static bool wasOpen(uintptr_t root) { for (int i = 0; i < opening.beforeCount; ++i) if (opening.before[i] == root) return true; return false; }
static void watch(const Registry& g, unsigned long long t) {
    const unsigned long long step = t - opening.last < kTickMs ? t - opening.last : kTickMs;   // a host that loads serves no tick: that time is not idle
    opening.last = t;
    if (opening.helper && WaitForSingleObject(opening.helper, 0) == WAIT_OBJECT_0) dropHelper();
    static Doc d;
    uintptr_t mine = 0; int added = 0; bool listed = false;
    for (int i = 0; i < g.count; ++i) if (!wasOpen(g.projects[i].root)) { ++added; mine = g.projects[i].root; }
    if (added > 1) return settle("another_project_opened");
    if (added && guardedDoc(mine, d)) {
        if (!lw::samePathInsensitive(d.path, opening.path)) return settle("another_project_opened");
        listed = true;
        if (!opening.opened && g.activeRoot == mine) { opening.opened = true; opening.openedAt = t; opening.root = mine; }
    }
    bool complete = false;
    const bool shown = questions(t, complete);
    if (!complete) return;
    if (shown) { opening.idle = 0; opening.openedAt = t; return; }
    if (now.disabled || hostUiBusyReason()) { opening.idle = 0; return; }
    if (opening.opened) { if (t - opening.openedAt >= kOpenedMs) settle("opened"); return; }
    if (opening.helper || (added && !listed)) { opening.idle = 0; return; }
    opening.idle += step;
    if (opening.idle >= kNothingMs) settle(listed ? "opened_project_not_active" : "nothing_opened_host_idle");
}
// ── a message of Cubase inside a save ──
// saveDocument can show a modal message ("this project is damaged", live c-01, 2026-12-23). Nothing answers the request until it is gone.
// A title alone cannot establish ownership. Observe the message only. The identity service publishes a
// same-id interim response while the host waits, and the final response after the user answers.
struct Message { bool seen; const char* closed; unsigned long long seenAt, triedAt; HWND h; wchar_t title[128], text[8][64], picture[pc::kMaxPath + 1]; unsigned texts; };
static Message message{}; static UINT_PTR saveTimer = 0;
static void CALLBACK duringSave(HWND, UINT, UINT_PTR id, DWORD) {
    static bool inside = false;
    if (inside || !saveTimer || id != saveTimer) return;
    inside = true; struct Leave { ~Leave() { inside = false; } } done;
    cls::take(now); const cls::Win* box = nullptr; const unsigned long long t = nowMs();
    for (unsigned i = 0; i < now.count && !box; ++i) {
        const cls::Win& w = now.w[i];
        if (w.enabled && w.thread == GetCurrentThreadId() && cls::steinberg(w) && cls::oneOf(w.title, cls::names().box) && cls::question(now, w) && !progress(w)) box = &w;
    }
    if (!box) { message.h = nullptr; return; }
    if (message.h != box->h) { message.h = box->h; message.seenAt = t; message.triedAt = 0; return; }
    if (t - message.seenAt < kOpenedMs) return;   // a short-lived window is no message
    if (!message.triedAt) {
        message.seen = true; message.texts = 0; wcsncpy_s(message.title, box->title, _TRUNCATE);
        for (unsigned i = 0; i < box->others; ++i) if (box->other[i].text[0]) wcscpy_s(message.text[message.texts++], box->other[i].text);
        picture(box->h, sandbox(), message.picture);
        message.triedAt = t;
        message.closed = nullptr;   // no close command, key or acknowledgement was sent
    }
}
static void watchSave() { message = {}; saveTimer = SetTimer(nullptr, 0, 50, duringSave); }
static void endSave() { if (saveTimer) KillTimer(nullptr, saveTimer); saveTimer = 0; }
static bool messageSeen() { return message.seen; }
static void reportMessage(FILE* f) {
    fputs(",\"cubase_message\":", f);
    if (!message.seen) { fputs("null", f); return; }
    fputs("{\"title\":", f); cls::wide(f, message.title); fputs(",\"texts\":[", f);
    for (unsigned i = 0; i < message.texts; ++i) { if (i) fputc(',', f); cls::wide(f, message.text[i]); }
    fputs("],\"picture\":", f); if (message.picture[0]) jpath(f, message.picture); else fputs("null", f);
    fputs(",\"automatic_answer_sent\":false,\"closed_by\":", f); js(f, message.closed); fputc('}', f);
}
// ── start=native ──
// Mapped by results/r20-map/I-project (rows o.app.openFile, o.app.openFile.cubase, o.app.tracking, o.app.trackingFlag). The slot takes
// (application, FFile*, project folder or 0) and gives a bool. 0 is passed: how a folder would have to be given is not recorded.
static constexpr uint32_t kOpenBody = 1048;   // above the 1024 bytes the shared gate reads: digested here, whole
static constexpr calls::CallTarget kOpenFile[] = {
    {"p.app.openFile[PCubaseApplication]", calls::Role::Call, ".?AVPCubaseApplication@Steinberg@@", 0, 0x45d07a0, 47, 0x1d53bb0, "10:e60bc0f195cdfb5bdceee7a57cba744caf60efcdbff835911fb66eb15946246c", 0x1d53bb0, kOpenBody, 0x3d0e89675dde8cd4ull, host16::Confidence::High, true, nullptr, 0x2918e90, "r20_o.app.openFile"},
    {"p.app.openFile[PSequencerApplication]", calls::Role::Call, ".?AVPSequencerApplication@Steinberg@@", 0, 0x42eba20, 47, 0x1d53bb0, "10:e60bc0f195cdfb5bdceee7a57cba744caf60efcdbff835911fb66eb15946246c", 0x1d53bb0, kOpenBody, 0x3d0e89675dde8cd4ull, host16::Confidence::High, true, nullptr, 0x2918e90, "r20_o.app.openFile"}};
static constexpr uintptr_t kSetTracking = 0x3632be0;   // the whole function: mov [rcx+15h],dl; ret. Below the 5 bytes the shared fixed gate asks for
static constexpr const char* kSetTrackingBody = "04:a7f29e95882bcdd02395bad8639ef0d48c70926b837c08bbdba9eb03c44f761a";
static constexpr uintptr_t kTrackingFlag = 0x15;
static constexpr UINT kCallTimerMs = 50;
static uintptr_t hostFunction(uintptr_t rva) {
#ifdef HOST16_PROJECT_OPEN_TEST_CALL
    if (const uintptr_t stub = HOST16_PROJECT_OPEN_TEST_CALL(rva)) return stub;
#endif
    return callAddress(state.base + rva);
}
static uintptr_t application47() {   // the application object, when its class, vtable, slot, entry and whole body are the mapped ones
    const char* unused = nullptr; const uintptr_t app = application(unused);
    for (const auto& row : kOpenFile) {
        const auto g = app ? cg::check(state.report.image, state.base, app, &row, true, Reader{}) : cg::GateResult{};
        if (!g.classOk || !g.vtableOk || !g.slotOk || !g.pinOk || !g.barOk) continue;
        static unsigned char body[kOpenBody];
        if (rd(state.base + row.bodyRva, body, kOpenBody) && cg::fnv1a64(body, kOpenBody) == row.bodyFnv) return app;
    }
    return 0;
}
static const char* nativeGate(uintptr_t& app) {   // null: every function of the sequence is the mapped one
    unsigned char set[4] = {};
    if (!(app = application47())) return "application_open_slot_differs";
    if (rc::imageClass(state.report.image, state.base + kSetTracking) != rc::AddressClass::ImageCode || !rd(state.base + kSetTracking, set, 4) || !::compat16::matches(kSetTrackingBody, set, sizeof(set))) return "recent_file_flag_setter_differs";
    for (const char* id : {"p.alloc.operatorNew", "p.file.ctor"}) if (!fixedCheck(pfixedRow(id), "fixed_function_not_in_the_shared_table").ok) return "file_object_function_differs";
    return nullptr;
}
static UINT_PTR callTimer = 0;
static void CALLBACK duringCall(HWND, UINT, UINT_PTR id, DWORD) {   // from the message loop of a question inside the call
    static bool inside = false;
    if (inside || !callTimer || id != callTimer || !opening.valid) return;
    inside = true; bool complete; questions(nowMs(), complete); inside = false;
}
static Registry atCall;
static bool alreadyOpen(const Registry& g, const wchar_t* path) {   // 15: findOpen
    static Doc d;
    for (int i = 0; i < g.count; ++i) if (guardedDoc(g.projects[i].root, d) && lw::samePathInsensitive(d.path, path)) return true;
    return false;
}
static const char* nativeReady(uintptr_t& app, const wchar_t* path) {
    Registry& g = atCall; const char* gate = nullptr;
    auto body = [&] { NativeRegionCacheScope regions; gate = nativeGate(app); };
    if (!H16_GUARD(body, "host16_project_open_gate")) return "read_chain_guarded_read_fault";
    if (gate) return gate;
    if (!guardedRegistry(g)) return g.error ? g.error : "registry_unavailable";
    if (alreadyOpen(g, path)) return "project_already_open_refused";
    if (!g.lowRead || g.busy || g.blocked) return "project_manager_not_idle";   // the slot would only post the open for later
    cls::take(now);
    return !now.complete ? "window_list_incomplete" : cls::anyQuestion(now) ? "modal_dialog_open" : hostUiBusyReason();
}
// Opening a document is deferred by one serving tick. Preserve the earlier
// scope instead of replacing it with the set of projects at the second tick.
// Capture just the file identity and metadata here. The existing full digest
// remains at the call boundary. No new scan of this project or its devices.
static void captureOpenScope(Opening& o, const Registry& g, bool compareOrigin = false) {
    o.beforeCount = g.count;
    for (int i=0; i<g.count; ++i) o.before[i] = g.projects[i].root;
    o.fromRoot = g.activeRoot; o.fromEpoch = state.scopeEpoch;
    if (o.fromRoot) {
        static History h; static Doc d; static CloseTerms terms;
        if (guardedHistory(h, o.fromRoot)) {
            o.previousHistory = h.token;
            if (guardedDoc(o.fromRoot,d)) {
                guardedCloseTerms(d, terms, false);
                o.previousDirty = cls::closeWord(d,h,terms); o.haveDirty = true;
                if (compareOrigin) o.fromOrigin = life16::openOrigin(g,d,h,terms);
            }
        }
    }
}
static bool captureOpenFile(const wchar_t* path, fs::Facts& file) {
    const HANDLE f = CreateFileW(path, FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                 nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    BY_HANDLE_FILE_INFORMATION info{};
    const bool read = GetFileInformationByHandle(f, &info) != FALSE;
    CloseHandle(f);
    if (!read || (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT))) return false;
    file.volume = info.dwVolumeSerialNumber;
    file.index = (uint64_t(info.nFileIndexHigh) << 32) | info.nFileIndexLow;
    file.size = (uint64_t(info.nFileSizeHigh) << 32) | info.nFileSizeLow;
    file.written = info.ftLastWriteTime;
    return file.index != 0;
}
static bool sameOpenFile(const Opening& o) {
    std::wstring final;
    if (hasFileRoot() && !lw::samePathInsensitive(sandbox(), o.box)) return false;
    if (fs::existingFileInSandbox(o.box,o.path,final) || !lw::samePathInsensitive(final,o.path)) return false;
    fs::Facts at;
    return captureOpenFile(o.path,at) && fs::sameFile(o.source,at) && o.source.size == at.size && fs::sameWrite(o.source,at);
}
// A positive recording indication means the user took over since the scoped
// read. Preserve 15's ordinary playback and unscoped open semantics.
static bool beganRecording(const Opening& o) {
    static TransportMemory transport;
    return o.fromOrigin && guardedTransportMemory(transport, o.fromRoot) &&
           transport.recording.read && transport.recording.value;
}
static bool sameOpenScope(const Opening& o, const Registry& g) {
    if (g.count != o.beforeCount || g.activeRoot != o.fromRoot || state.scopeEpoch != o.fromEpoch) return false;
    for (int i=0; i<g.count; ++i) if (!wasOpen(g.projects[i].root)) return false;
    if (o.previousHistory) {
        static History h;
        if (!guardedHistory(h, o.fromRoot) || h.token != o.previousHistory) return false;
        if (o.haveDirty) {
            static Doc d; static CloseTerms terms;
            if (!guardedDoc(o.fromRoot,d)) return false;
            guardedCloseTerms(d,terms,false);
            if (cls::closeWord(d,h,terms) != o.previousDirty) return false;
            if (o.fromOrigin && o.fromOrigin != life16::openOrigin(g,d,h,terms)) return false;
        }
    }
    return true;
}

static void callNative() {
    opening.native = false;   // once, whatever happens below
    uintptr_t app = 0;
    if (!sameOpenFile(opening)) { opening.refused = "open_file_changed_before_call"; return settle("not_called"); }
    const fs::Facts before = fs::facts(opening.path);
    if (!fs::sameFile(opening.source,before) || !fs::sameWrite(opening.source,before) || before.size!=opening.source.size) {
        opening.refused = "open_file_changed_before_call"; return settle("not_called");
    }
    // Compare after reading the destination on disk, next to the call.
    if (const char* why = nativeReady(app, opening.path)) { opening.refused = why; return settle("not_called"); }
    if ((opening.scopedByCaller && cls::capturedByUser()) || !sameOpenScope(opening,atCall) ||
        beganRecording(opening)) { opening.refused = "open_context_changed_before_call"; return settle("not_called"); }
    unsigned char tracking = 0; bool flagRead = false, called = false;
    const auto setFlag = [&](unsigned char v) { reinterpret_cast<void (*)(void*, unsigned char)>(hostFunction(kSetTracking))(reinterpret_cast<void*>(app), v); pcall(opening.calls); };
    struct Busy { Busy() { state.busy = true; } ~Busy() { state.busy = false; } } busy;
    callTimer = SetTimer(nullptr, 0, kCallTimerMs, duringCall);
    if (!callTimer) { opening.refused = "no_timer_for_the_questions"; return settle("not_called"); }
    auto body = [&] {
        NativeRegionCacheScope regions;
        if (!(flagRead = rdv(app + kTrackingFlag, tracking))) return;
        void* storage = reinterpret_cast<void* (*)(size_t)>(hostFunction(pfixedRow("p.alloc.operatorNew")->rva))(pf::kFileSize); pcall(opening.calls);
        if (!storage) return;
        reinterpret_cast<void* (*)(void*, const wchar_t*, int)>(hostFunction(pfixedRow("p.file.ctor")->rva))(storage, opening.path, 0); pcall(opening.calls);
        const uintptr_t file = reinterpret_cast<uintptr_t>(storage), release = ptarget(file, "p.file.release[FNPath]");
        std::wstring readBack; const char* why = nullptr;
        if (!release) return;   // leaked: never call an unproven release
        if (readFilePath(file, readBack, why) && readBack == opening.path) {
            setFlag(0); called = true; pcall(opening.calls);
            opening.returned = reinterpret_cast<bool (*)(void*, void*, void*)>(hostFunction(kOpenFile[0].targetRva))(reinterpret_cast<void*>(app), storage, nullptr) ? 1 : 0;
        }
        reinterpret_cast<uint32_t (*)(void*)>(hostFunction(release - state.base))(storage); pcall(opening.calls);
    };
    const bool guarded = H16_GUARD(body, "host16_project_open_native");
    KillTimer(nullptr, callTimer); callTimer = 0;
    auto restore = [&] { unsigned char v = 0; if (called) setFlag(tracking); opening.restored = flagRead && rdv(app + kTrackingFlag, v) && v == tracking; };
    if (!H16_GUARD(restore, "host16_project_open_flag")) opening.restored = false;
    if (!guarded) { state.hostFault = true; latch("project_open", "read_chain_guarded_fault_during_host_call"); wdrop("host_fault"); return settle("fault_during_the_call_do_not_repeat"); }
    const fs::Facts after = fs::facts(opening.path);
    opening.unchanged = before.readable && after.readable && !strcmp(before.sha256, after.sha256);
    if (!called) { opening.refused = "native_FFile_literal_destination_readback_mismatch"; return settle("not_called"); }
    wuse();
    opening.last = nowMs(); opening.idle = 0;
    if (!opening.returned) settle("cubase_did_not_open_it");   // a cancelled question or a file it refuses; else watch() reads the project list
}
static void tick(unsigned long long unpublished) {
    if (!opening.valid || state.busy || hostCallRefusal()) return;   // e.g. no visible window yet: nothing is concluded
    // Hold only a not-yet-started open with the matching unpublished ID.
    // No sleep, command replay, extra checks, or change to phrase deadlines.
    if (opening.native && unpublished && opening.request==unpublished) return;
    if (opening.native) return callNative();
    static Registry g;
    if (guardedRegistry(g)) watch(g, nowMs());
}
// The "new / old / cancel" chooser is owner drawn on some installations.
 // The main mailbox can't service its census until the modal call returns.
 // Use the existing UI lane inside that call. Only this live, scoped open can
 // lend the client a button, and only while the SAME question is still there.
static bool openDrawnPending(const Opening& o) {
    return callTimer && o.returned<0 && o.valid && o.request && o.scopedByCaller && !o.old && !o.opened &&
        !o.folderConsumed && !o.answers && !o.pressedAt && !o.may && o.dialog &&
        o.stopped && !strcmp(o.stopped,"this_question_has_no_automatic_answer") &&
        o.asked && !strcmp(o.asked,"a_question") && cls::oneOf(o.title,cls::names().box);
}
static void uiOpenStatus(FILE* f) {
    const Opening& o = opening;
    if (!o.request || !o.scopedByCaller) return;
    fprintf(f,"\"project_open\":{\"request\":\"%llu\",\"pending\":%s,\"consumed\":%s",
            o.request,jb(o.valid),jb(o.folderConsumed));
    if (o.valid && o.stopped) {
        fputs(",\"left_to_the_user\":",f); js(f,o.stopped);
        if (openDrawnPending(o)) fprintf(f,",\"drawn\":\"%llx\"",static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(o.dialog)));
    }
    fputs("},",f);
}
static const char* takeFolderAnswer(HWND window, unsigned long long request) {
    if (!request || opening.request != request || !openDrawnPending(opening) ||
        window != opening.dialog || !sw::openEnabled() || !sw::nativeOpenEnabled() ||
        hostCallRefusal() || cls::capturedByUser() ||
        GetActiveWindow()!=window) return "open_question_not_owned";
    // The window lane has just verified the pixels and geometry for this PID.
    // Check the modal census again on the owner thread, not a stored HWND alone.
    static cls::Census current;
    cls::take(current);
    if (!current.complete) return "open_census_incomplete";
    const cls::Win* hit = nullptr;
    for (unsigned i=0;i<current.count;++i) {
        const auto& w=current.w[i];
        if (progress(w) || !cls::question(current,w)) continue;
        if (hit || !cls::steinberg(w) || w.h!=window || w.thread!=GetCurrentThreadId() || !w.buttonsComplete ||
            w.buttons || wcscmp(w.title,opening.title)) return "open_question_changed";
        hit=&w;
    }
    if (!hit || opening.request!=request || !openDrawnPending(opening) || opening.dialog!=window ||
        cls::capturedByUser() || GetActiveWindow()!=window) return "open_question_changed";
    opening.folderConsumed = true; // even if the first post fails, never resend
    return nullptr;
}
static void recordFolderPost(unsigned long long request, unsigned messages) {
    auto& o=opening;
    if (!o.valid || o.request!=request || !o.folderConsumed || o.answers) return;
    o.done[0]=kMovedRule; o.posted[0]=messages==3; o.answers=1;
    o.pressedAt=nowMs();
    o.asked="the_project_folder_question";
    if (messages==3) { o.stopped=nullptr; o.may=true; } // the native folder picker may follow
    else o.stopped=messages ? "drawn_answer_partially_posted" : "drawn_answer_not_posted";
}
static void report(FILE* f) {
    fprintf(f, ",\"open\":{\"pending\":%s,\"path\":", jb(opening.valid));
    if (opening.path[0]) jpath(f, opening.path); else fputs("null", f);
    if (opening.request) fprintf(f,",\"request\":\"%llu\"",opening.request);
    fputs(",\"last_outcome\":", f); js(f, opening.outcome);
    fprintf(f, ",\"folder\":%s,\"helper_running\":%s,\"answered\":[", !opening.path[0] ? "null" : opening.old ? "\"old\"" : "\"new\"", jb(opening.helper != nullptr));
    for (unsigned i = 0; i < opening.answers; ++i) {
        const Rule r = opening.done[i];
        fprintf(f, "%s{\"question\":\"%s\",\"answer\":\"%s\",\"posted\":%s}", i ? "," : "", kRuleName[r], r == kMovedRule ? opening.old ? "keep_old_location" : "use_new_location" : r == kFolderRule ? "choose" : "close", jb(opening.posted[i]));
    }
    fputs("],\"folder_shown\":", f); if (opening.shown[0]) cls::wide(f, opening.shown); else fputs("null", f);
    fputs(",\"left_to_the_user\":", f); js(f, opening.stopped);
    fputs(",\"question_title\":", f); if (opening.stopped) cls::wide(f, opening.title); else fputs("null", f);
    fputs(",\"question_picture\":", f); if (opening.picture[0]) jpath(f, opening.picture); else fputs("null", f);
    fputs(",\"native\":", f);
    if (!opening.calls && !opening.refused) fputs("null}", f);
    else {
        fprintf(f, "{\"native_called\":%s,\"native_returned\":%s,\"refused\":", opening.returned < 0 ? "null" : "\"0x1d53bb0\"", opening.returned < 0 ? "null" : jb(opening.returned == 1)); js(f, opening.refused);
        fprintf(f, ",\"host_calls\":%u,\"recent_file_tracking_restored\":%s,\"source_cpr_unchanged\":%s,\"activation_question_skipped\":%s}}", opening.calls, jb(opening.restored), jb(opening.unchanged), jb(opening.returned >= 0));
    }
}
static bool startedWith(const std::wstring& path) {   // one whole argument of this process's own command line (a file name holds no quote)
#ifdef HOST16_PROJECT_OPEN_TEST_COMMAND_LINE
    const wchar_t* c = HOST16_PROJECT_OPEN_TEST_COMMAND_LINE();
#else
    const wchar_t* c = GetCommandLineW();
#endif
    for (bool first = true; *c; first = false) {
        while (*c == L' ' || *c == L'\t') ++c;
        std::wstring arg; bool quoted = false;
        for (; *c && (quoted || (*c != L' ' && *c != L'\t')); ++c) { if (*c == L'"') quoted = !quoted; else arg += *c; }
        if (!first && lw::samePathInsensitive(arg, path)) return true;
    }
    return false;
}
static bool launch(const std::wstring& path, HANDLE& process) {
    wchar_t exe[1024]; const DWORD n = GetModuleFileNameW(nullptr, exe, 1024);
    if (!n || n >= 1024) return false;
    std::wstring line = L"\"" + std::wstring(exe) + L"\" \"" + path + L"\"", dir(exe); dir.resize(dir.find_last_of(L'\\'));
#ifdef HOST16_PROJECT_OPEN_TEST_LAUNCH
    return HOST16_PROJECT_OPEN_TEST_LAUNCH(exe, line.c_str(), process);
#else
    STARTUPINFOW s{}; s.cb = sizeof(s); PROCESS_INFORMATION p{};
    if (!CreateProcessW(exe, line.data(), nullptr, nullptr, FALSE, 0, nullptr, dir.c_str(), &s, &p)) return false;
    CloseHandle(p.hThread); process = p.hProcess; return true;
#endif
}
struct OpenClaim {
    bool bound = false;
    unsigned long long epoch = 0, root = 0, history = 0, origin = 0;
    bool read(const char*& p) {
        if (strncmp(p,"from_root=",10)) return true;
        bound = true;
        std::string first, second, third;
        if (!cls::field(p,"from_root",first,false) || !cls::field(p,"from_epoch",second,false) ||
            !cls::field(p,"from_history",third,false) || !cls::closeNumber(second,epoch)) return false;
        if (first == "hub") return third == "none";
        if (!cls::hexValue(first,root) || !cls::hexValue(third,history)) return false;
        if (strncmp(p,"from_origin=",12)) return true;   // the original open_compare_v1
        std::string value;
        return cls::field(p,"from_origin",value,false) && cls::hexValue(value,origin);
    }
    bool matches(const Opening& o) const {
        return !bound || (epoch == o.fromEpoch && o.fromRoot == root &&
            (root ? (history == o.previousHistory && o.haveDirty &&
                     (o.beforeCount==1 || (origin && o.beforeCount>1)) &&
                     (!origin || origin == o.fromOrigin)) : o.beforeCount==0));
    }
};

static void open(FILE* f, const char* op) {
    OpenClaim claim{};
    if (!sw::openEnabled()) return projectError(f, sw::kOpenOff, sw::kOpenResolver);
    const char* p = strchr(op, ':'); uint32_t pid = 0; std::string a, box, file, folder = "new", start, raw; std::wstring wanted, root, path, final;
    if (!p || !cls::field(++p, "expected_pid", a, false) || !lw::parsePid(a, pid) || !claim.read(p) || !cls::field(p, "sandbox_hex", box, false) || !lw::hexDecode(box, raw) || !fs::toWide(raw, wanted) ||
        !cls::field(p, "path_hex", file, false) || !lw::hexDecode(file, raw) || !fs::toWide(raw, path) || (!strncmp(p, "folder=", 7) && !cls::field(p, "folder", folder, false)) || (folder != "old" && folder != "new") ||
        !cls::field(p, "start", start, true) || (start != "native" && start != "handoff" && start != "with_file")) return projectError(f, "invalid_open_project_wire");
    const bool handoff = start == "handoff", native = start == "native";
    if (claim.bound && !native) return projectError(f,"invalid_open_project_wire");
    if (native && !sw::nativeOpenEnabled()) return projectError(f, sw::kNativeOff, sw::kOpenResolver);
    if (pid != GetCurrentProcessId()) return projectError(f, "project_lifecycle_pid_or_thread_mismatch");
    if (const char* refusal = hostCallRefusal()) return projectError(f, refusal);
    if (const char* bad = fs::sandboxRoot(wanted, root)) return projectError(f, bad);
    if (hasFileRoot() && !lw::samePathInsensitive(sandbox(), root)) return projectError(f, "sandbox_root_already_fixed_for_this_session");
    if (!lw::absoluteCprPath(path) || path.size() > pc::kMaxPath) return projectError(f, "literal_absolute_cpr_path_required");
    if (const char* bad = fs::existingFileInSandbox(root, path, final)) return projectError(f, bad);
    if (!lw::samePathInsensitive(final, path)) return projectError(f, "bound_path_not_canonical_link_or_alias_refused");
    if (opening.valid) return projectError(f, "previous_open_not_settled");   // never handed over twice
    if (cls::pending.valid) return projectError(f, "previous_close_not_settled");
    static Registry g;
    if (!cls::registry(f, g)) return;
    if (handoff || native) {
        if (handoff && g.count) return projectError(f, "no_project_may_be_open");
        if (rip::pending) return projectError(f, "finish_pending_render_in_place_before_opening_project");   // p0_project_lifecycle_native.inc:345
        cls::take(now);
        if (!now.complete) return projectError(f, "window_list_incomplete");
        if (cls::anyQuestion(now)) return wbusy(f, "modal_dialog_open");
        if (const char* busy = hostUiBusyReason()) return wbusy(f, busy);
    } else if (!startedWith(path)) return projectError(f, "this_host_was_not_started_with_that_file");
    uintptr_t app = 0;
    if (native) if (const char* why = nativeReady(app, path.c_str())) return projectError(f, why);
    Opening next{}; next.request = requestIdNow; next.returned = -1; next.native = native; next.old = folder == "old"; next.last = nowMs();
    if (root.size() <= pc::kMaxPath) wcscpy_s(next.box, root.c_str());
    wcsncpy_s(next.path, path.c_str(), _TRUNCATE); wcsncpy_s(next.folder, path.substr(0, path.find_last_of(L'\\')).c_str(), _TRUNCATE);
    if (native) {
        if (!captureOpenFile(next.path,next.source)) return projectError(f,"bound_file_unreadable");
        captureOpenScope(next,atCall,claim.origin != 0);
        if (!claim.matches(next)) return projectError(f,"open_context_changed_before_dispatch");
        if (beganRecording(next)) return wbusy(f,"user_took_over_project");
        if (claim.bound && cls::capturedByUser()) return wbusy(f,"host_mouse_capture");
        next.scopedByCaller = claim.bound;
    }
    if (handoff && !launch(path, next.helper)) return projectError(f, "the_program_could_not_be_started");
    next.valid = next.may = true; next.outcome = native ? "call_next" : handoff ? "handed_over" : "watching"; opening = next; state.projectMoving = true; state.movedAt = state.movedWhy = nullptr;
    fprintf(f, "\"ok\":true,\"error\":null,\"submitted\":%s,\"start\":\"%s\",\"path\":", jb(handoff || native), start.c_str()); jpath(f, path);
    fprintf(f, ",\"folder\":\"%s\",\"outcome\":\"pending\",\"verify_with\":\"inspect_project_prompts\",\"automatic_retry\":false,\"host_calls_this_request\":0,\"processes_started\":%d,\"helper_pid\":%lu,\"project_touched\":false,\"host_verified_on_build\":false}", folder.c_str(), handoff ? 1 : 0, next.helper ? GetProcessId(next.helper) : 0ul);
}
}  // namespace opn
