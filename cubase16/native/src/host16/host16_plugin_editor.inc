// The plug-in editor of one slot: open, close, look, drive (15: p0_plugin_editor_native.inc = E, plugin-file-drop-operation.inc = O).
// Included inside namespace pl after host16_plugin_select.inc, whose slot reading (open, stableBinding, editorOf) is used here.
//
//   open_plugin_editor:<project>:track_id=<epoch>-<serial>:section=Synth|Inserts[:slot=N][:node=H:controller=H]:cid=<32 hex>:placement=offscreen|asis
//   close_plugin_editor:<same address>:cid=<32 hex>:editor_receipt=N
//   inspect_plugin_editor:editor_receipt=N | closed_receipt=N                                                     read
//   drive_plugin_editor:editor_receipt=N:method=message|input|virtual:settle=MS:capture=-|<hex>:steps=<steps>
//   inspect_plugin_editor_input:sequence=N | inspect_plugin_windows[:window=<hex>]                                 read
//   observe_plugin_file_activity:editor_receipt=N:action=start:duration_ms=D:threads=ui|any | action=read | action=stop
// Wire and reply members of 15, without track_ref (on 16 track_id names the channel). Differences, all in favour of the caller:
//   - a receipt whose window is gone, or whose project is closed, no longer blocks the next open (15 E:269 keeps it for good);
//   - the refusal for a receipt that is still open names it (open_editor), so that a new client can close it;
//   - inspect_plugin_editor names a window that has not appeared yet with the words 15's client waits for.
// Only open and close call Cubase: beginEdit(1), setNormalized(v), beginEdit(0) on the slot's own "edit" member.
#ifdef HOST16_UI_TEST_WINDOWS
#pragma push_macro("GetWindowThreadProcessId")
#pragma push_macro("GetAncestor")
#pragma push_macro("IsWindowVisible")
#pragma push_macro("SetWindowPos")
#undef GetWindowThreadProcessId
#undef GetAncestor
#undef IsWindowVisible
#undef SetWindowPos
#endif
namespace editor {
namespace ed = host16_plugin_editor;
namespace pfd = plugin_file_drop;
using namespace plugin_file_drop;
enum class Placement { AsIs, Offscreen };
struct Ask { lc::Scope scope; lc::ClassID cid; Placement placement = Placement::AsIs; unsigned long long receipt = 0; };
struct Slot { bool known = false; lc::Binding b; int editor = -1, power = -1; };
static bool systemOverlay(HWND w);
#include "host16_plugin_editor_claim.inc"
struct EditorRecord {
    struct { Placement placement; } request{Placement::AsIs};
    lc::Scope scope; lc::ClassID cid; uintptr_t slot = 0, node = 0, controller = 0;
    HWND window = nullptr; RECT originalRect{}; bool parked = false;
    bool ourInputVisible = false; mutable bool yieldedPlacement = false;
    EditorArrival arrival; HWND activeBefore = nullptr, foregroundBefore = nullptr;
    unsigned long long number = 0; DWORD openedAt = 0;
};
static std::shared_ptr<EditorRecord>& editorOwned() { static auto* p = new std::shared_ptr<EditorRecord>(); return *p; }
static const wchar_t* folder() {   // beside the other journals
    static wchar_t dir[1200]; const wchar_t* p = mw::journalPath(); dir[0] = 0;
    if (p && wcslen(p) < 1200) { wcscpy_s(dir, p); if (wchar_t* cut = wcsrchr(dir, L'\\')) cut[1] = 0; else dir[0] = 0; }
    return dir;
}
// The file drop itself belongs to another lane. While it is absent no drop is pending (O:28-44, `state` and `rootsBefore`).
struct DropView { int state = 0; std::vector<HWND> rootsBefore; };
static DropView& pending() { static auto* p = new DropView; return *p; }
static void emitWidePath(FILE* f, const wchar_t* s) {
    wideJson16(f, s, 1024);
}
static void wireError(FILE* f, const char* why) { fputs("\"ok\":false,\"error\":", f); js(f, why); fputc('}', f); }
static void refuse(FILE* f, const char* why) {   // O:283-286
    fputs("\"ok\":false,\"read_only\":true,\"queued\":false,\"target_calls\":0,\"mutation_submitted\":false,\"error\":", f); js(f, why); fputc('}', f);
}
// The input-method overlay that Windows itself puts into any process, on a thread of its own (recorded 2026-12-23, criteria of
// host16_project_close.inc systemOverlay). 15 counts it as a second new window and then calls the editor ambiguous.
static bool systemOverlay(HWND w) {
    wchar_t cls[64]{}, title[8]{}; GetClassNameW(w, cls, 64);
    return (!wcscmp(cls, L"UAC Input Indicator") || !wcscmp(cls, L"UAC_InputIndicatorOverlayWnd")) &&
           GetWindowThreadProcessId(w, nullptr) != GetCurrentThreadId() && !GetWindow(w, GW_OWNER) && !InternalGetWindowText(w, title, 8);
}
static bool sameEditorWindow(const EditorRecord& record, HWND root) {
    const auto& origin = record.arrival;
    if (record.window != root || !origin.key.matches(root) || record.yieldedPlacement) return false;
    if (record.parked && !record.ourInputVisible) {
        RECT actual{};
        if (!GetWindowRect(root,&actual)) return false;
        // A user brought an off-screen window back. Once observed, relinquish
        // it permanently, even if it is subsequently moved away from the desktop.
        if (IsIconic(root) || MonitorFromRect(&actual,MONITOR_DEFAULTTONULL)) {
            record.yieldedPlacement=true;
            return false;
        }
    }
    if (!origin.hidden && !origin.reshown) return true;
    if (!origin.controllerChild || !origin.controllerCode || GetAncestor(origin.controllerChild, GA_ROOT) != root) return false;
    EditorChildMatch proof{origin.controllerCode};
    findControllerWindow(origin.controllerChild, reinterpret_cast<LPARAM>(&proof));
    return proof.found == origin.controllerChild;
}
static bool awaitingEditor(const EditorRecord& record) {
    const auto& a = record.arrival;
    return !record.window && a.hidden && a.controllerCode && a.key.matches(a.key.root);
}
static const char* editorProof(const EditorRecord& record) {
    return record.arrival.hidden ? "same_hidden_root_and_controller" :
           record.arrival.reshown ? "reshown_in_setter_and_controller" : "synchronous_slot_open";
}
static bool liveEditor(const std::shared_ptr<EditorRecord>& rec, HWND root);
#include "host16_plugin_editor_windows.inc"

// ── the slot ──
static bool readSlot(const lc::Scope& s, Slot& x) {
    const char* why = nullptr; x = Slot{};
    if (!select::stableBinding(s, x.b, why)) return false;
    x.known = true;
    if (x.b.occupied()) { x.editor = select::guardedSwitch(x.b, select::editorOf); x.power = select::guardedSwitch(x.b, select::powerOf); }
    return true;
}
static bool sameDevice(const EditorRecord& r, const lc::Binding& b) {
    return b.occupied() && b.slot == r.slot && b.node == r.node && b.controller == r.controller && b.cid == r.cid;
}
// Host UI thread only. A window callback can replace a slot or activate another project.
static bool liveScope(const lc::Scope& s) {
    return !hostCallRefusal() && lc::sameScope(s, GetCurrentProcessId(), mx::handlesRoot, mx::epoch) && pp::currentRoot(s.root);
}
static bool liveEditor(const std::shared_ptr<EditorRecord>& rec, HWND root) {
    Slot slot;
    return rec && editorOwned() == rec && sameEditorWindow(*rec, root) && !editorWindowGone(root) &&
           GetWindowThreadProcessId(root, nullptr) == GetCurrentThreadId() && liveScope(rec->scope) &&
           readSlot(rec->scope, slot) && !mx::mismatch && sameDevice(*rec, slot.b) && slot.editor == 1;
}
static void emitSlot(FILE* f, const Slot* x) {   // E stateJson; "raw" and the processor state are not read on 16
    if (!x || !x->known) { fputs("null", f); return; }
    fprintf(f, "{\"empty\":%s,\"class_id\":", jb(x->b.blank())); select::uidOrNull(f, x->b.cid);
    if (x->b.occupied()) fprintf(f, ",\"node_identity_token\":\"%llx\",\"controller_identity_token\":\"%llx\"",
            static_cast<unsigned long long>(x->b.node), static_cast<unsigned long long>(x->b.controller));
    fprintf(f, ",\"raw\":null,\"device\":\"%llx\",\"instance\":\"%llx\",\"editor_open\":%s,\"slot_power_on\":%s,\"processor_active\":null}",
            static_cast<unsigned long long>(x->b.node), static_cast<unsigned long long>(x->b.node), x->editor < 0 ? "null" : jb(x->editor == 1), x->power < 0 ? "null" : jb(x->power == 1));
}
static void emitAddress(FILE* f, const EditorRecord& r) {
    char cid[33]{}; r.cid.print(cid);
    fprintf(f, "{\"editor_receipt\":%llu,\"expected_root\":\"%llx\",\"track_id\":\"%llx-%u\",\"section\":\"%s\",\"slot\":%d,\"class_id\":\"%s\"}", r.number,
            static_cast<unsigned long long>(r.scope.root), static_cast<unsigned long long>(r.scope.epoch), r.scope.serial, r.scope.instrument ? "Synth" : "Inserts", r.scope.slot, cid);
}
static bool editorJournal(const EditorRecord& r, unsigned long long id, const char* phase, const char* detail) {
    const wchar_t* dir = folder(); wchar_t path[1300]; FILE* j = nullptr;
    if (!*dir) return false;
    swprintf_s(path, L"%lsplugin-editor-journal.jsonl", dir);
    if (_wfopen_s(&j, path, L"ab") || !j) return false;
    fprintf(j, "{\"host\":\"cubase16\",\"request\":%llu,\"phase\":\"%s\",\"tick_ms\":%llu,\"editor\":", id, phase, GetTickCount64()); emitAddress(j, r);
    fprintf(j, ",\"window\":\"%p\",\"parked\":%s,\"original_rect\":[%ld,%ld,%ld,%ld],\"detail\":", static_cast<void*>(r.window), jb(r.parked), r.originalRect.left, r.originalRect.top, r.originalRect.right, r.originalRect.bottom);
    js(j, detail); fputs("}\n", j);
    const bool durable = mw::journalCommit(j); return fclose(j) == 0 && durable;
}
struct Reply {
    const char *operation = "", *error = nullptr, *windowClose = nullptr; const Slot *before = nullptr, *after = nullptr; const EditorRecord* record = nullptr;
    bool ok = false, submitted = false, unknown = false, active = false, changed = false, restored = false; unsigned long long closed = 0, calls = 0, released = 0;
};
static void emit(FILE* f, const Ask& a, const Reply& r) {
    const HWND verified = r.record && sameEditorWindow(*r.record, r.record->window) ? r.record->window : nullptr;
    fprintf(f, "\"ok\":%s,\"operation\":\"%s\",\"section\":\"%s\",\"read_only\":%s,\"submitted\":%s,\"mutation_submitted\":%s,\"result_unknown\":%s,\"editor_receipt\":%llu,"
               "\"route\":\"slot_member_edit_0x3e8_tag_0x1005_bracket_setter\",\"named_parameter_matches\":null,\"active_window_restored\":%s,\"foreground_changed\":%s,\"foreground_restored\":%s,\"parked_offscreen\":%s,\"before\":",
            jb(r.ok), r.operation, a.scope.instrument ? "Synth" : "Inserts", jb(!r.submitted), jb(r.submitted), jb(r.submitted), jb(r.unknown), r.record ? r.record->number : 0ull, jb(r.active), jb(r.changed), jb(r.restored), jb(verified && r.record->parked && !r.record->ourInputVisible));
    emitSlot(f, r.before); fputs(",\"after\":", f); emitSlot(f, r.after);
    if (r.record || (r.released && r.windowClose && !strcmp(r.windowClose, "editor_window_unconfirmed"))) {
        fputs(",\"window_control\":", f); js(f, verified ? "identified" : "unconfirmed");
        fputs(",\"window_basis\":", f); js(f, verified ? editorProof(*r.record) : nullptr);
        fprintf(f, ",\"window_pending\":%s", jb(r.record && awaitingEditor(*r.record)));
    }
    fputs(",\"window\":", f); emitWindow(f, verified); fputc(',', f);
    emitDropSupport(f, verified, 0);
    fputs(",\"window_close\":", f); js(f, r.windowClose);
    if (r.released) fprintf(f, ",\"released_editor_receipt\":%llu", r.released);
    fprintf(f, ",\"closed_editor_receipt\":%llu,\"open_editor\":", r.closed);
    if (editorOwned()) emitAddress(f, *editorOwned()); else fputs("null", f);
    fprintf(f, ",\"host_calls_this_request\":%llu,\"project_touched\":false,", r.calls); mw::emitLevel(f); fputs(",\"error\":", f); js(f, r.error); fputc('}', f);
}
static const char* parse(const char* op, size_t n, bool opening, Ask& a) {
    a = Ask{}; const lc::Text text(op + n);
    const auto cid = text.find(":cid=");
    if (text.empty() || text.front() != ':' || cid == lc::Text::npos || !cid || !lc::scopedAddress(text.substr(1, cid - 1), a.scope) || (!opening && a.scope.node)) return "invalid_plugin_request";
    lc::Text rest = text.substr(cid + 5);
    if (rest.size() < 33 || rest[32] != ':' || !a.cid.parse(rest.substr(0, 32))) return "invalid_plugin_request";
    rest.remove_prefix(33);
    if (opening) {
        if (rest == "placement=offscreen") a.placement = Placement::Offscreen; else if (rest != "placement=asis") return "invalid_plugin_request";
        return nullptr;
    }
    static constexpr lc::Text key = "editor_receipt=";
    return rest.size() > key.size() && rest.substr(0, key.size()) == key && lc::number(rest.substr(key.size()), a.receipt) && a.receipt ? nullptr : "invalid_plugin_request";
}
// E:102-115 writeEditGuarded. false = refused before the first call (why) or a fault inside (faulted).
static bool write(const lc::Binding& b, float value, const char*& why, bool& faulted) {
    uintptr_t edit = 0, set = 0; const uintptr_t view = b.slot + ed::kEditMember + mf::kIface; faulted = false;
    auto gates = [&] { NativeRegionCacheScope regions; edit = mw::mtarget(view, "mw.Proxy@16.slot15"); set = mw::mtarget(view, "mw.Proxy@16.slot29"); };
    if (!H16_GUARD(gates, "host16_plugin_editor_gate") || !edit || !set) { why = "slot_editor_call_gate_refused"; return false; }
    using Edit = void (*)(void*, bool); using Set = void (*)(void*, float, bool);
    auto* p = reinterpret_cast<void*>(view);
    auto calls = [&] {
        mw::mcall(); reinterpret_cast<Edit>(callAddress(edit))(p, true);
        mw::mcall(); reinterpret_cast<Set>(callAddress(set))(p, value, true);
        mw::mcall(); reinterpret_cast<Edit>(callAddress(edit))(p, false);
    };
    if (H16_GUARD(calls, "host16_plugin_editor_call")) return true;
    faulted = true; why = "edit_member_write_access_violation_state_unknown";
    state.hostFault = true; latch("plugin_editor", "read_chain_guarded_fault_during_host_call"); mw::mdrop("host_fault"); wr::wdrop("host_fault");
    return false;
}
static select::Frame& frame() { static auto* p = new select::Frame; return *p; }
static void release(const EditorRecord& r, unsigned long long id, const char* why) {
    plugin_file_activity::stop("editor_close"); editorJournal(r, id, "released", why); editorOwned().reset();
}
static void runOpen(FILE* f, const char* op, size_t n, unsigned long long id) {
    Ask a; Reply r; r.operation = "open_plugin_editor";
    if (const char* why = parse(op, n, true, a)) return mw::mrefuse(f, why);
    if (!ed::enabled()) return mw::mrefuse(f, ed::kNotObserved, ed::kResolver);
    if (!a.scope.instrument && !ed::insertEnabled()) return mw::mrefuse(f, ed::kInsertNotObserved, ed::kInsertResolver);
    if (!mw::needMixerLevel(f)) return;
    if (disabledVisibleRoots()) { r.error = "host_modal_state_or_disabled_window_present"; return emit(f, a, r); }
    auto& x = frame();
    if (!select::open(f, a.scope, x, false)) return;
    if (auto old = editorOwned()) {
        if (!select::projectOpen(x.project, old->scope.root)) release(*old, id, "project_closed");
        else if (old->window && (editorWindowGone(old->window) || !sameEditorWindow(*old, old->window)) && !plugin_editor_input::running()) release(*old, id, "window_gone");
    }
    if (editorOwned()) { r.error = "close_the_open_bridge_editor_receipt_first"; return emit(f, a, r); }
    Slot before, after;
    const bool known = readSlot(a.scope, before) && before.b.same(x.slot);
    r.before = known ? &before : nullptr;
    if (!known) r.error = "slot_or_modal_state_changed_before_editor_open";
    else if (a.scope.node && (before.b.node != a.scope.node || before.b.controller != a.scope.controller))
        r.error = "editor_owner_changed_before_open";
    else if (!before.b.occupied() || !(before.b.cid == a.cid)) r.error = "slot_does_not_hold_the_expected_plugin_class";
    else if (before.editor < 0) r.error = "slot_editor_member_unreadable";
    else if (before.editor == 1) r.error = "editor_already_open_not_opened_by_bridge";
    if (r.error) return emit(f, a, r);
    auto rec = std::make_shared<EditorRecord>();
    rec->request.placement = a.placement; rec->scope = a.scope; rec->cid = a.cid; rec->slot = before.b.slot; rec->node = before.b.node; rec->controller = before.b.controller;
    rec->number = id; rec->activeBefore = GetActiveWindow(); rec->foregroundBefore = GetForegroundWindow();
    if (!editorJournal(*rec, id, "before_open", nullptr)) { ++mw::ms.journalFailures; r.error = "durable_editor_write_ahead_required"; return emit(f, a, r); }
    const char* why = nullptr; bool faulted = false; const auto calls = state.hostCalls;
    const auto beforeWindows = openingWindows();
    const bool written = write(before.b, 1.0f, why, faulted);
    r.calls = state.hostCalls - calls;
    if (!written) {
        editorJournal(*rec, id, faulted ? "open_native_exception" : "open_not_submitted", why);
        r.error = why; r.submitted = r.unknown = faulted; return emit(f, a, r);
    }
    ++mw::ms.writes;
    if (editorOwned()) {
        editorJournal(*rec, id, "after_open", "editor_receipt_changed_during_open");
        r.error = "editor_receipt_changed_during_open"; r.submitted = r.unknown = true;
        mw::muse(); return emit(f, a, r);
    }
    editorOwned() = rec; rec->openedAt = GetTickCount();
    const auto afterWindows = openingWindows();
    bool stable = liveScope(a.scope) && readSlot(a.scope, after) && !mx::mismatch && sameDevice(*rec, after.b);
    if (stable && after.editor == 1) {
        rec->arrival = openingArrival(beforeWindows, afterWindows, after.b.controller);
        const auto& candidate = rec->arrival.key;
        if (!rec->arrival.hidden && candidate.matches(candidate.root) && IsWindowVisible(candidate.root) &&
            IsWindowEnabled(candidate.root) && !disabledVisibleRoots()) rec->window = candidate.root;
    }
    r.changed = GetForegroundWindow() != rec->foregroundBefore;
    if (rec->window && liveEditor(rec, rec->window)) {
        const HWND foreground = GetForegroundWindow();
        if ((GetActiveWindow() == rec->window || GetActiveWindow() == rec->activeBefore) &&
            (foreground == rec->window || foreground == rec->foregroundBefore))
            giveBackActivation(rec->activeBefore, rec->foregroundBefore, r.active, r.changed, r.restored);
        stable = liveEditor(rec, rec->window);
        if (stable && a.placement == Placement::Offscreen) {
            rec->parked = parkOffscreen(rec->window, rec->originalRect);
            stable = liveEditor(rec, rec->window);
        }
    } else if (rec->window) {
        rec->window = nullptr;
        stable = false;
    }
    stable = stable && editorOwned() == rec;
    const bool recorded = editorJournal(*rec, id, "after_open", rec->arrival.ambiguous ? "several_new_windows" : nullptr);
    r.error = !stable ? "slot_unreadable_after_edit_write" : after.editor != 1 ? "edit_member_did_not_read_open_after_write" :
              rec->arrival.ambiguous ? "several_windows_appeared_editor_window_ambiguous" :
              !rec->window && rec->arrival.sawVisible ? "editor_window_owner_unconfirmed" :
              !rec->window ? "no_new_visible_window_yet_call_inspect_plugin_editor" :
              a.placement == Placement::Offscreen && !rec->parked ? "editor_open_but_offscreen_park_failed" : !recorded ? "after_open_journal_failed" : nullptr;
    r.ok = !r.error; r.submitted = true; r.unknown = !stable; r.after = stable ? &after : nullptr; r.record = editorOwned() == rec ? rec.get() : nullptr;
    if (r.ok) ++mw::ms.verified;
    mw::muse(); emit(f, a, r);
}
static void runClose(FILE* f, const char* op, size_t n, unsigned long long id) {
    Ask a; Reply r; r.operation = "close_plugin_editor";
    if (const char* why = parse(op, n, false, a)) return mw::mrefuse(f, why);
    auto rec = editorOwned(); r.record = rec.get();
    if (!rec || rec->number != a.receipt || rec->scope.instrument != a.scope.instrument || rec->scope.slot != a.scope.slot || rec->scope.root != a.scope.root ||
        rec->scope.serial != a.scope.serial || rec->scope.epoch != a.scope.epoch || !(rec->cid == a.cid)) r.error = "exact_editor_receipt_for_this_slot_required";
    else if (gestureDepth() > 0) r.error = "plugin_file_drop_gesture_in_progress_answer_the_plugin_dialog_first";
    else if (plugin_editor_input::running()) r.error = "an_input_sequence_is_still_running_inspect_plugin_editor_input";
    else if (disabledVisibleRoots()) r.error = "host_modal_state_or_disabled_window_present_close_after_answering_it";
    if (r.error) return emit(f, a, r);
    if (!mw::needMixerLevel(f)) return;
    if (!select::open(f, a.scope, frame(), false)) return;
    Slot before, after;
    const HWND originalWindow = rec->window;
    auto stillMine = [&]() {
        return editorOwned() == rec && rec->number == a.receipt && rec->window == originalWindow;
    };
    bool readable = readSlot(a.scope, before) && !mx::mismatch && (before.b.occupied() || before.b.blank());
    bool same = readable && sameDevice(*rec, before.b);
    if (same) r.before = &before;
    // A slot can report open again for a *different* window of the same instance.
    // Never unpark or close through the slot when the recorded window stopped being
    // visible. Release just that receipt, and keep a still-open or unreadable slot
    // distinct from a confirmed close. A receipt without a proven window owns no close.
    auto releaseInvisible = [&]() {
        if (!stillMine()) {
            r.record = nullptr; r.error = "editor_receipt_changed_before_close";
            emit(f, a, r); return true;
        }
        if (!rec->window || (!editorWindowGone(rec->window) && !sameEditorWindow(*rec, rec->window))) {
            r.released = rec->number;
            r.record = nullptr;
            r.after = r.before;
            r.windowClose = "editor_window_unconfirmed";
            r.ok = same && before.editor == 0;
            if (!r.ok) r.error = "editor_window_owner_unconfirmed";
            release(*rec, id, "editor_window_unconfirmed");
            emit(f, a, r);
            return true;
        }
        if (!editorWindowGone(rec->window)) return false;
        r.released = rec->number;
        r.record = nullptr;
        r.after = r.before;
        r.windowClose = "recorded_window_not_visible";
        r.ok = readable && (!same || before.editor == 0);
        if (!r.ok) r.error = same && before.editor == 1 ? "recorded_editor_window_gone_slot_still_open" :
                                                 "recorded_editor_window_gone_slot_unreadable";
        release(*rec, id, r.error ? r.error : "window_gone");
        emit(f, a, r);
        return true;
    };
    if (releaseInvisible()) return;
    if (!same) { r.error = "slot_changed_since_editor_open"; return emit(f, a, r); }
    if (before.editor < 0) { r.error = "slot_editor_member_unreadable"; return emit(f, a, r); }
    plugin_file_activity::stop("editor_close");
    if (before.editor == 1 && rec->parked && originalWindow && IsWindow(originalWindow)) {
        const Slot prior = before;
        const bool moved = unpark(originalWindow, rec->originalRect);
        if (moved) rec->parked = false;
        // SetWindowPos can synchronously re-enter the plug-in, the host or the bridge.
        // Re-resolve from the channel. Never reuse the old slot address or editor switch.
        if (!stillMine()) {
            r.record = nullptr; r.error = "editor_receipt_changed_before_close"; return emit(f, a, r);
        }
        if (!liveScope(a.scope)) { r.error = "editor_project_changed_before_close"; return emit(f, a, r); }
        readable = readSlot(a.scope, before) && !mx::mismatch && (before.b.occupied() || before.b.blank());
        same = readable && sameDevice(*rec, before.b);
        r.before = same ? &before : nullptr;
        if (releaseInvisible()) return;
        if (!same || !prior.b.same(before.b)) r.error = "slot_changed_since_editor_open";
        else if (prior.editor != before.editor || prior.power != before.power) r.error = "slot_state_changed_before_editor_close";
        else if (GetWindowThreadProcessId(originalWindow, nullptr) != GetCurrentThreadId() ||
                 !IsWindowEnabled(originalWindow) || disabledVisibleRoots() || hostBusyReason() ||
                 gestureDepth() > 0 || plugin_editor_input::running()) r.error = "editor_interaction_changed_before_close";
        if (r.error) return emit(f, a, r);
    }
    const HWND activeBefore = GetActiveWindow(), foregroundBefore = GetForegroundWindow();
    if (!editorJournal(*rec, id, "before_close", nullptr)) { ++mw::ms.journalFailures; r.error = "durable_editor_write_ahead_required"; return emit(f, a, r); }
    if (releaseInvisible()) return;   // unparking can run window callbacks
    if (before.editor != 1) {
        editorJournal(*rec, id, "already_closed", nullptr); editorOwned().reset();
        r.ok = true; r.record = nullptr; r.after = r.before; return emit(f, a, r);
    }
    const char* why = nullptr; bool faulted = false; const auto calls = state.hostCalls;
    const bool written = write(before.b, 0.0f, why, faulted);
    r.calls = state.hostCalls - calls;
    if (!written) {
        editorJournal(*rec, id, faulted ? "close_native_exception" : "close_not_submitted", why);
        r.error = why; r.submitted = r.unknown = faulted; return emit(f, a, r);
    }
    ++mw::ms.writes;
    const bool stable = stillMine() && liveScope(a.scope) && readSlot(a.scope, after) && !mx::mismatch && sameDevice(*rec, after.b);
    const bool windowGone = editorWindowGone(rec->window);
    // As on open, never restore over a different application or another
    // same-process window which became active in the close callback.
    const HWND activeNow=GetActiveWindow(), foregroundNow=GetForegroundWindow();
    r.changed = foregroundBefore != foregroundNow;
    if ((activeNow == activeBefore || activeNow == originalWindow)
        && (foregroundNow == foregroundBefore || foregroundNow == originalWindow))
        giveBackActivation(activeBefore, foregroundBefore, r.active, r.changed, r.restored);
    editorJournal(*rec, id, "after_close", windowGone ? nullptr : "window_destruction_pending_timer_check");
    const bool closed = stable && after.editor == 0 && stillMine();
    if (closed) { startCloseCheck(rec->number, rec->window); editorOwned().reset(); ++mw::ms.verified; }
    r.error = !stable ? "slot_unreadable_after_edit_write" : !closed ? "edit_member_did_not_read_closed_after_write" : nullptr;
    r.ok = !r.error; r.submitted = true; r.unknown = !stable || (!closed && !stillMine()); r.after = stable ? &after : nullptr; r.record = closed || !stillMine() ? nullptr : rec.get(); r.closed = closed ? rec->number : 0;
    r.windowClose = !closed ? nullptr : windowGone ? "gone_at_reply" : closeCheck().verdict == 1 ? "pending_host_destroys_it_after_this_reply_timer_checks_up_to_1000ms" : "unverified_timer_unavailable";
    mw::muse(); emit(f, a, r);
}
static void inspect(FILE* f, const char* arg) {   // E inspectEditor
    unsigned long long number = 0; int used = 0; auto rec = editorOwned();
    if (arg && sscanf_s(arg, "closed_receipt=%llu%n", &number, &used) == 1 && !arg[used]) {
        const auto& c = closeCheck(); static const char* const names[] = {"unknown", "pending", "gone", "still_visible_after_1000ms"};
        if (!number || c.receipt != number) { fputs("\"ok\":false,\"read_only\":true,\"error\":\"no_close_check_for_this_receipt\"}", f); return; }
        fprintf(f, "\"ok\":true,\"read_only\":true,\"closed_editor_receipt\":%llu,\"window_close\":\"%s\",\"window_gone_now\":%s,\"gone_after_ms\":%lu,\"error\":null}",
                number, names[c.verdict < 0 || c.verdict > 3 ? 0 : c.verdict], jb(editorWindowGone(c.window)), c.goneAfterMs); return;
    }
    if (!arg || sscanf_s(arg, "editor_receipt=%llu%n", &number, &used) != 1 || arg[used] || !rec || rec->number != number) {
        fputs("\"ok\":false,\"read_only\":true,\"error\":\"exact_open_editor_receipt_required\"}", f); return;
    }
    if (!rec->window || !editorWindowGone(rec->window)) {
        Slot slot;
        if (!liveScope(rec->scope) || !readSlot(rec->scope, slot) || mx::mismatch || !sameDevice(*rec, slot.b) || slot.editor != 1) {
            fputs("\"ok\":false,\"read_only\":true,\"error\":\"editor_owner_changed_before_inspect\"}", f); return;
        }
    }
    bool moved = false;
    if (!rec->window) {
        auto& origin = rec->arrival;
        const HWND h = origin.key.root;
        // Neither a new title, a sole later HWND nor a second editor of the same
        // module can manufacture the root observed inside this exact open.
        if (origin.hidden && origin.key.matches(h) && IsWindowVisible(h) && IsWindowEnabled(h) &&
            !disabledVisibleRoots() && !plugin_editor_input::running() && !gestureDepth() &&
            origin.controllerCode && controllerCode(rec->controller) == origin.controllerCode) {
            origin.controllerChild = controllerWindow(h, origin.controllerCode);
            if (origin.controllerChild) {
                rec->window = h;
                if (!liveEditor(rec, h)) rec->window = nullptr;
                else {
                    if (rec->request.placement == Placement::Offscreen)
                        moved = rec->parked = parkOffscreen(h, rec->originalRect);
                    editorJournal(*rec, 0, "window_found_late", "same_hidden_root_and_controller");
                }
            }
        }
    }
    const bool live = rec->window && liveEditor(rec, rec->window);
    const bool parked = rec->request.placement != Placement::Offscreen || rec->parked;
    const bool unobserved = !rec->window && !rec->arrival.ambiguous && !rec->arrival.sawVisible;
    const bool gone = rec->window && editorWindowGone(rec->window);
    const bool changed = rec->window && !gone && !live;
    const char* error = live ? (parked ? nullptr : "editor_open_but_offscreen_park_failed") :
                        changed ? "editor_owner_changed_before_inspect" : gone ? "editor_window_gone" :
                        rec->arrival.ambiguous ? "several_windows_appeared_editor_window_ambiguous" :
                        unobserved ? "no_new_visible_window_yet_call_inspect_plugin_editor" : "editor_window_owner_unconfirmed";
    fprintf(f, "\"ok\":%s,\"read_only\":%s,\"editor_receipt\":%llu,\"parked_offscreen\":%s,\"after\":{\"editor_open\":%s},"
               "\"window_control\":\"%s\",\"window_basis\":", jb(live && parked), jb(!moved), rec->number, jb(live && rec->parked && !rec->ourInputVisible),
               gone || changed ? "null" : "true", live ? "identified" : "unconfirmed");
    js(f, live ? editorProof(*rec) : nullptr);
    fprintf(f, ",\"window_pending\":%s", jb(awaitingEditor(*rec)));
    fputs(",\"window\":", f); emitWindow(f, live ? rec->window : nullptr); fputc(',', f);
    emitDropSupport(f, live ? rec->window : nullptr, 0);
    fputs(",\"error\":", f); js(f, error); fputc('}', f);
}
static void stop() {   // the service stops: no timer and no import hook of this module may outlive it; the window goes back on screen
    plugin_editor_input::stop("bridge_stop"); plugin_file_activity::stop("bridge_stop");
    auto& c = closeCheck(); if (c.timer) KillTimer(nullptr, c.timer); c = CloseCheck{};
    if (auto r = editorOwned()) { if (r->parked && sameEditorWindow(*r, r->window) && !editorWindowGone(r->window)) unpark(r->window, r->originalRect); editorOwned().reset(); }
}
static constexpr const char* kOps[] = {"open_plugin_editor", "close_plugin_editor", "inspect_plugin_editor", "drive_plugin_editor", "inspect_plugin_editor_input", "inspect_plugin_windows", "observe_plugin_file_activity"};
static bool owns(lc::Text name) { for (const char* o : kOps) if (name == o) return true; return false; }
static void dispatch(FILE* f, const char* op, size_t n) {
    const lc::Text name(op, n); const char* arg = op[n] == ':' ? op + n + 1 : nullptr; const auto id = wr::requestIdNow;
    if (name == kOps[0]) return runOpen(f, op, n, id);
    if (name == kOps[1]) return runClose(f, op, n, id);
    if (name == kOps[2]) return inspect(f, arg);
    if (name == kOps[3]) {
        if (const char* why = hostCallRefusal()) return refuse(f, why);
        if (!ed::messagesEnabled()) return refuse(f, ed::kInputNotObserved);
        return driveEditor(f, id, arg);
    }
    if (name == kOps[4]) return inspectInput(f, arg);
    if (name == kOps[5]) return inspectWindows(f, arg);
    fileActivity(f, arg);
}
}  // namespace editor
#ifdef HOST16_UI_TEST_WINDOWS
#pragma pop_macro("SetWindowPos")
#pragma pop_macro("IsWindowVisible")
#pragma pop_macro("GetAncestor")
#pragma pop_macro("GetWindowThreadProcessId")
#endif
