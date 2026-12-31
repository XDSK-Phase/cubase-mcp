// "recording":true in the reply of every write sent while a take is recorded (15: baseline-D156/native/prepare_multi_bridge.py:685-698, 732).
// Included inside wr::fold16, after host16_batch.inc.
static bool healthy() { return state.report.passed && !state.latchedForGood() && !state.hostFault && !state.processLatched; }
static bool recordingNow() {   // a report only: unreadable counts as not recording, as bridgeRecordingNow of 15
    static Registry g; static TransportMemory t; static GateLog kept;
    if (!healthy()) return false;
    kept = gateLog; const bool on = guardedRegistry(g) && g.activeRoot && guardedTransportMemory(t, g.activeRoot) && t.recording.read && t.recording.value;
    gateLog = kept; return on;
}
static bool replyText(FILE* f, std::string& text) {
    if (!f || ferror(f) || fflush(f)) return false;
    const long end = ftell(f);
    if (end <= 2 || end > static_cast<long>(bridge_ceiling::kWireBytes) || fseek(f, 0, SEEK_SET)) { fseek(f, 0, SEEK_END); return false; }
    try { text.assign(static_cast<size_t>(end), '\0'); } catch (...) { fseek(f, 0, SEEK_END); return false; }
    const size_t got = fread(&text[0], 1, text.size(), f);
    const bool whole = got == text.size();
    if (!whole) clearerr(f);   // a report must never cost the reply: publish() drops a file with an error mark
    fseek(f, 0, SEEK_END); return whole;
}
// 15 writes the member at the head of the reply; a reply that states its own "recording" then has the key twice, and the reader of 16
// reports that as a fault of the bridge. So it is added at the end, and only when the reply has none.
static void sayRecording(FILE* f) {
    std::string text;
    if (!replyText(f, text)) return;
    try { for (const auto& kv : batch16::bt::replyTopLevel(text)) if (kv.first == "recording") return; } catch (...) { return; }
    append(f, ",\"recording\":true");
}

// D156 prepare_multi_bridge.py:718-723,754 and Claude's transaction2/spare draft.
// Keep the same suffix parser, top-level ok test, older-kind rule and retirement logic.
// Only expose the receipt family of THIS operation. A newly appearing receipt in another
// family (e.g. an import or a plug-in) is not evidence of this caller's ownership.
namespace retain16 {
static const batch16::Kind* target = nullptr;
static const batch16::Kind* match(const char* op, size_t n) {
    static const struct { const char* operation; const char* kind; } names[] = {
        {"edit_channel_automation_points", "existing_automation_points_including_undone_or_unowned"},
        {"edit_channel_automation_curve", "existing_automation_points_including_undone_or_unowned"},
        {"rename_track_by_ref", "track_rename_by_ref_including_unknown"},
        {"set_project_track_color", "project_track_color_including_unknown"},
        {"ensure_channel_automation_lane", "channel_automation_lane_creation"}
    };
    for (const auto& name : names) if (strlen(name.operation) == n && !memcmp(name.operation, op, n))
        for (const auto& k : batch16::kKinds) if (!strcmp(k.name, name.kind)) return &k;
    return nullptr;
}
static const char* undoAfter(const char* kind) {
    if (!target || !kind || strcmp(target->name, kind)) return nullptr;
    // D156 bridge-receipt-retire.inc: the new empty lane has no Project History entry.
    return !strcmp(kind, "channel_automation_lane_creation") ? "none" : "cubase_edit_undo";
}
static bool inventory(bridge_edit::PendingList& out) {
    if (!target) return false;
    if (const auto serial = target->serial()) out.emplace_back(target->name, serial);
    return true;
}
static bool retire(const char* kind) {
    if (!target || !target->retire || !kind || strcmp(target->name, kind)) return false;
    if (!strcmp(kind, "existing_automation_points_including_undone_or_unowned") &&
        (!aw::receipt16.verified || aw::receipt16.unowned || aw::receipt16.uncertain)) return false;
    target->retire();
    return true;
}
struct Hooks {
    const batch16::Kind* previous = target;
    decltype(bridge_edit::pendingHook()) pending = bridge_edit::pendingHook();
    decltype(bridge_edit::retireHook()) gone = bridge_edit::retireHook();
    decltype(bridge_edit::undoAfterRetainHook()) undo = bridge_edit::undoAfterRetainHook();
    bool (*wasPending)(bridge_edit::PendingList&); bool (*wasGone)(const char*); const char* (*wasUndo)(const char*);
    explicit Hooks(const batch16::Kind* kind) : wasPending(pending), wasGone(gone), wasUndo(undo) {
        target = kind; pending = &inventory; gone = &retire; undo = &undoAfter;
    }
    ~Hooks() { pending = wasPending; gone = wasGone; undo = wasUndo; target = previous; }
};
}  // namespace retain16
struct Retain {
    const char* op;
    const batch16::Kind* kind = nullptr;
    bool force = false, have = false;
    std::string stripped;
    bridge_edit::PendingList before;
    Retain(const char* wire, size_t n) : op(wire) {
        if (!tx::open() || bridge_edit::txr().on || !batch16::bt::retainSuffix(wire, stripped, &force)) return;
        kind = retain16::match(wire, n);
        if (!kind) return;
        op = stripped.c_str();
        retain16::Hooks hooks(kind);
        have = healthy() && retain16::inventory(before);
    }
    void finish(FILE* f) {
        if (!kind) return;
        retain16::Hooks hooks(kind);
        batch16::bt::retainNewReceipts(f, before, have && healthy(), force);
    }
};
