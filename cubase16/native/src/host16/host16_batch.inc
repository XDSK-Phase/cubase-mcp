// read_batch, transaction, apply_to_set, restore_parked_receipt on 16. The whole logic (item loop, options, ${j.field}, rollback, budget,
// receipts, reply) is baseline-D156/native/bridge-transaction.inc, compiled here a second time, unchanged, inside its own namespace. This file
// only binds it to 16: how one item runs, the history host, the receipt inventory, and the fault record.
// 16 opens no shared aggregate (its families Submit on their own), so 15's own second mode serves: undo_mode "merged", shared_unavailable says why.
// Included inside wr::fold16 (host16_transaction.inc).
namespace batch16 {
static wchar_t folder[1200] = {};
static const wchar_t* bridgeDir = folder;            // the item files lie in the mailbox folder of 16, never in the one of 15
static bool nativeWindowContextRead(uintptr_t a, void* out, size_t n) { return rd(a, out, n); }
#pragma warning(push)
#pragma warning(disable : 4459 4505 4996)   // its names meet those of 16; parts that 16 does not call; sscanf
#define writeSnapshot runItem16   // its runner of one item; the name itself is a global function of the 15 bridge, and FILE* would make both visible
// Only the two parser entry points report argument errors before runTransaction.
static void argumentError228(FILE* f, const char* why, const char* caller) {
    if (!strcmp(caller,"transaction") || !strcmp(caller,"applyToSet"))
        fputs("\"write_attempted\":false,",f);
    controlError(f,why);
}
#define controlError(f_, why_) argumentError228((f_), (why_), __func__)
#include "../bridge-transaction.inc"
#undef controlError
#undef writeSnapshot
#pragma warning(pop)
namespace be = bridge_edit; namespace bt = batch16::bridge_transaction;   // qualified: never the one of 15, whose hooks and history host belong to Cubase 15

// ── one item ──
static bool latchedBefore = false;   // an older fault is not one of this batch: the reads that still work after it still work here
static void noteHostFault(const char* where) { if ((state.hostFault || state.processLatched) && !latchedBefore && !be::fault().any) be::noteFault(0, nullptr, where); }
static void runItem16(FILE* f, unsigned long long id, const char* op) {
    const auto request = requestIdNow; const bool busy = state.busy;
    requestIdNow = id; state.busy = false;          // the outer request holds the guard; receipts carry the number of the item
    fprintf(f, "{\"id\":%llu,", id);
    if (!strncmp(op, "plan_16_", 8)) fputs("\"read_only\":true,", f);   // a read only 16 has: without the mark the rollback would list it as a change it could not undo
    try { host16_read_chain::dispatch(f, op, false, bridgeHostResolution()); } catch (...) {
        onHandlerException();
        rewind(f); (void)_chsize_s(_fileno(f), 0);
        fputs("{\"ok\":false,\"executed\":\"unknown\",\"error\":\"identity_service_handler_exception\"}", f);
    }
    state.busy = busy; requestIdNow = request;
    noteHostFault("transaction_item");
    nextRequest();   // a mismatch refuses the item that met it, not the items after it and not the rollback
}

// ── the open receipts, by the kind names of 15 (bridge-receipt-retire.inc) ──
struct Kind { const char* name; unsigned long long (*serial)(); void (*retire)(); };   // no retire: its receipt is the only undo
static unsigned long long importId() { return ai::pending() && ai::ownerEngine ? ai::ownerEngine->receipt.id : 0; }
// audio import, package e: the receipt can hold a reference to its clip (leased). 15 gives it back in cleanup() (bridge-receipt-retire.inc:55);
// here the clip goes on the list the next import request releases, as ai::pending() does for a closed project. Without package e there is none.
template <class E, class = void> struct Leases : std::false_type {};
template <class E> struct Leases<E, std::void_t<decltype(std::declval<E&>().receipt.leased), decltype(std::declval<E&>().parked)>> : std::true_type {};
template <class E> static void clearImport(E& e) {
    if constexpr (Leases<E>::value) if (e.receipt.leased) e.parked.push_back(e.receipt.clip);
    e.receipt = decltype(e.receipt){};
}
static const Kind kKinds[] = {
    {"track_rename_by_ref_including_unknown", [] { return rr.pending ? rr.mutation : 0ull; }, [] { rc::resetInPlace(rr); }},
    {"project_track_color_including_unknown", [] { return tcol::receiptOpen() ? tcol::receipt().request : 0ull; }, [] { tcol::receipt() = tcol::Receipt{}; }},
    {"marker_edit", [] { return mrc.request; }, [] { rc::resetInPlace(mrc); }},
    {"midi_parts_delete_owned_or_unknown", [] { return drc.serial; }, [] { rc::resetInPlace(drc); }},
    {"part_geometry_applied_redo_or_unowned", [] { return grc.serial; }, [] { rc::resetInPlace(grc); }},
    {"midi_part_create_owned_or_unknown", [] { return p5::create33::pending() ? p5::create33::receipt.serial : 0ull; }, [] { p5::create33::clearReceipt(); }},
    {"project_track_move", [] { return smr.request; }, [] { rc::resetInPlace(smr); }},
    {"Audio_event_geometry_applied_redo_or_unowned", [] { return ae::pending() ? ae::held.request : 0ull; }, [] { rc::resetInPlace(ae::held); }},
    {"headless_wav_import_owned_or_unknown", importId, [] { clearImport(*ai::ownerEngine); }},
    {"existing_automation_points_including_undone_or_unowned", [] { return aw::receipt16.valid ? aw::receipt16.serial : 0ull; }, [] { aw::clearReceipt(); }},
    {"channel_automation_lane_creation", [] { return aw::laneReceipt.valid ? aw::laneReceipt.number : 0ull; }, [] { rc::resetInPlace(aw::laneReceipt); }},
    {"insert_slot_move", [] { return host16_insert_move::receiptOpen ? pl::move::owned().id : 0ull; }, [] { pl::move::settle(); }},
    {"scoped_suppress_editor_load", [] { return host16_plugin_select::receiptOpen ? static_cast<unsigned long long>(pl::select::pending.request) : 0ull; }, nullptr},
    {"render_in_place_pending", [] { return pr::rip::pending ? 1ull : 0ull; }, nullptr},
    {"phrase_render", [] { return pr::phrasePending() ? 1ull : 0ull; }, nullptr},
};
static bool inventory(be::PendingList& out) {
    for (const auto& k : kKinds) if (const auto id = k.serial()) out.emplace_back(k.name, id);
    return true;
}
static bool retire(const char* name) {
    for (const auto& k : kKinds) if (name && !strcmp(k.name, name)) { if (!k.retire) return false; k.retire(); return true; }
    return false;
}
// The receipt of an insert move is one object; a later item of the same kind may run while the transaction holds it (15 bridge-receipt-retire.inc: stash).
struct HeldMove { pl::move::Receipt receipt; uintptr_t root = 0; };
static bool stash(const char* kind, void** handle, int action) {
    if (!kind || !handle || strcmp(kind, "insert_slot_move")) return false;
    auto* held = static_cast<HeldMove*>(*handle);
    if (action == 0) {
        if (!host16_insert_move::receiptOpen) return false;
        *handle = new HeldMove{pl::move::owned(), host16_insert_move::receiptRoot}; pl::move::settle(); return true;
    }
    if (!held) return false;
    if (action == 1) {
        if (host16_insert_move::receiptOpen) return false;
        pl::move::owned() = held->receipt; host16_insert_move::receiptRoot = held->root; host16_insert_move::receiptOpen = true;
    }
    delete held; *handle = nullptr; return true;
}

// ── the project history (15 bridge-undo-fold-host.inc); the fold calls are those of fold_history_entries ──
static uint64_t previousRequest = 0;
static uintptr_t previousTop = 0;
static bool hOpen(uf::Session& s) {
    previousRequest = 0; previousTop = 0;
    static Registry g; static History h; s = uf::Session{};
    if (!guardedRegistry(g) || !g.activeRoot) { s.openError = "no_current_project"; return false; }
    if (!guardedHistory(h, g.activeRoot)) { s.openError = h.error ? h.error : "project_history_unavailable"; return false; }
    root = g.activeRoot;
    if (const auto* q = trusted(h)) { previousRequest = q->request; previousTop = h.top.entry; }
    void* top = reinterpret_cast<void*>(h.top.entry);
    if (top && tx::open() && !hRetain(top)) { noteHostFault("history_fold_host"); s.openError = "unsupported_pre_transaction_history_entry"; return false; }
    s.project = reinterpret_cast<void*>(root); s.history = reinterpret_cast<void*>(h.history); s.preTop = top;
    if (h.busy) s.openError = "history_inhibited_or_grouped_at_open";
    else if (!h.countsComplete) s.openError = "undo_stack_not_readable";
    else if (!fixedOf(tx::Label) || !fixedOf(tx::Move) || !slotOf(s.history, tx::Remove)) s.openError = "unsupported_history_fold_profile";
    else s.bracketable = true;
    return true;
}
static void hClose(uf::Session& s) { if (s.preTop && tx::open()) hRelease(s.preTop); s = uf::Session{}; }
struct Listed {   // the shape bridge_edit::filterPending works on (15 NativeActivationPending)
    const char* names[_countof(kKinds)] = {}; unsigned long long receiptIds[_countof(kKinds)] = {}; unsigned count = 0; bool overflow = false;
    void add(bool on, const char* name, unsigned long long id) { if (on) { names[count] = name; receiptIds[count++] = id; } }
};
static unsigned hOpenReceipts() {   // as fold_history_entries: an own, verified, standing audio edit or import is settled
    Listed raw; const bool settled = !ai::readPending();
    if (!settled) for (const auto& k : kKinds) if (const auto id = k.serial()) raw.add(true, k.name, id);
    return be::filterPending(raw).count;
}
static void* hRedoTop(void*) { static History h; return heads(h) ? reinterpret_cast<void*>(h.redo.entry) : reinterpret_cast<void*>(uintptr_t(1)); }
// One host Undo of the entry the caller has just compared with the top. The route is the Edit|Undo command, the one every undo of 16 takes.
static bool hUndo(void* history) {
    static History h; static TransportMemory t; static CmdRun r; static Cmd c; bool gated = false;
    if (!guardedHistory(h, root) || h.history != num(history) || !guardedTransportMemory(t, root)) return false;
    void* const mine = be::guardedHistory(); be::guardedHistory() = nullptr; rc::resetInPlace(r);
    guarded([&] { NativeRegionCacheScope regions; gated = commandService(c); if (gated) runCommand(c, "Edit", "Undo", r, root, &h, &t); }, "host16_transaction_undo");
    be::guardedHistory() = mine;
    if (r.executed) { ++ws.undosExecuted; wuse(); }
    noteHostFault("history_fold_host");
    return r.executed && !be::fault().any;
}
template <bool (*Call)(void*, void*)> static bool noted(void* a, void* b) { const bool ok = Call(a, b); noteHostFault("history_fold_host"); return ok; }
static bool nRetain(void* e) { const bool ok = hRetain(e); noteHostFault("history_fold_host"); return ok; }
static void nRelease(void* e) { hRelease(e); noteHostFault("history_fold_host"); }
static bool nLabel(void* e, const wchar_t* t) { const bool ok = hLabel(e, t); noteHostFault("history_fold_host"); return ok; }
namespace bridge_transaction {
static const bridge_undo_fold::Host& undoHost() {
    static const bridge_undo_fold::Host h{hOpen, hClose, hSame, hOpenReceipts, hInhibited, hTop, hNode, hOlder, hEntry, hFoldable, nRetain, nRelease, noted<hMove>, nLabel,
                                          noted<hRemove>, hLabelled, hRedoTop, hUndo};
    return h;
}
static const bridge_edit::Native* editNative() { return nullptr; }
}  // namespace bridge_transaction

// 15 bridge-read-only-ops.inc lists the read names both builds share; these are the reads only 16 has. By exact name, never by prefix.
static bool readable(const char* op) {
    static const char* const only16[] = {"inspect_audio_pool_state", "inspect_insert_preset_targets", "inspect_insert_slot_order", "inspect_midi_edit_observations",
        "inspect_mixer_write_ladder", "inspect_mixer_write_targets", "inspect_modulation_routings", "inspect_modulation_write_targets", "inspect_native_project_path",
        "inspect_object_graph", "inspect_plugin_parameter_ladder", "inspect_plugin_parameter_targets", "inspect_plugin_registry", "inspect_plugin_selection_service",
        "inspect_plugin_state_binding", "inspect_project_prompts", "inspect_project_windows", "inspect_read_chain_call_targets", "inspect_read_chain_diagnostic", "inspect_stack_layer_filters",
        "inspect_track_creation_state", "inspect_track_versions", "inspect_track_chord_follower", "inspect_track_modulators", "inspect_track_write_coverage", "inspect_undo_history", "inspect_write_call_targets", "inspect_write_ladder"};
    const std::string name(op, host_profile::operationNameLength(op));
    for (const char* x : only16) if (name == x) return true;
    return std::binary_search(std::begin(bt::kReadOnlyOps), std::end(bt::kReadOnlyOps), name, [](const auto& a, const auto& b) { return std::string(a) < std::string(b); });
}

// The hooks are shared with the 15 code in this file; it does not serve in this process, and they are put back all the same.
struct Bind {
    decltype(be::pendingHook()) pending = be::pendingHook(); decltype(be::retireHook()) gone = be::retireHook(); decltype(be::stashHook()) held = be::stashHook();
    bool (*wasPending)(be::PendingList&); bool (*wasGone)(const char*); bool (*wasHeld)(const char*, void**, int);
    Bind() : wasPending(pending), wasGone(gone), wasHeld(held) { pending = &inventory; gone = &retire; held = &stash; bt::readBatchClassifier() = &readable; }
    ~Bind() { pending = wasPending; gone = wasGone; held = wasHeld; be::recordingWrite() = false; }
};
static bool openFolder() {
    const auto& host = bridgeHostResolution(); wchar_t leaf[160] = {};
    if (!::bridgeDir || !MultiByteToWideChar(CP_UTF8, 0, host.mailboxLeaf, -1, leaf, _countof(leaf))) return false;
    return swprintf_s(folder, L"%ls%ls", ::bridgeDir, leaf) > 0;
}
// A committed transaction left one entry: fold_history_entries and Undo know it as ours (15 noteOwnEntry).
static void ownResult(FILE* f) {
    static History h;
    if (!be::fault().any && guardedHistory(h, root) && fullLabel(h.top)) if (const auto* row = bt::findOwnEntry(reinterpret_cast<void*>(h.top.entry))) if (row->label == h.top.label.text) {
        bindTop(h,entryOf(h.olderNode)==previousTop ? previousRequest : 0,true); noteOwned(h);
        append(f, ",\"fold_owners_v1\":true");
    }
    bt::ownEntries().clear();
}
static void serve(FILE* f, const char* op, size_t n) {
    const char* arg = op[n] == ':' ? op + n + 1 : nullptr;
    const auto is = [&](const char* name) { return strlen(name) == n && !memcmp(op, name, n); };
    if (be::txr().on) return bt::transaction(f, 0, "items=7472616e73616374696f6e3a");   // 15's own refusal of a nested one
    Bind bind;
    if (is("restore_parked_receipt")) return !tx::open() ? refuseWrite(f, tx::kClosed, tx::kResolver) : bt::restoreParkedReceipt(f, requestIdNow, arg);
    const auto refuseBatch = [&](const char* why, const char* detail=nullptr) {
        if (is("transaction") || is("apply_to_set")) fputs("\"write_attempted\":false,",f);
        refuseWrite(f,why,detail);
    };
    if (!openFolder()) return refuseBatch("mailbox_folder_unavailable");
    be::fault() = be::Fault{}; latchedBefore = state.hostFault || state.processLatched;
    if (is("read_batch")) return bt::readBatch(f, requestIdNow, arg);
    callsBefore = state.hostCalls; faulted = false; wcheck();
    if (!strstr(op, ":undo=per_item")) {   // one step and a rollback need the fold and Edit|Undo
        if (!tx::open()) return refuseBatch(tx::kClosed, tx::kResolver);
        if (!needLevel(f, 2)) return append(f,",\"write_attempted\":false");
    }
    if (const char* why = hostCallRefusal()) return refuseBatch(why);
    static Registry g; static TransportMemory t;
    if (!guardedRegistry(g) || !g.activeRoot) return refuseBatch("no_current_project");
    root = g.activeRoot;
    be::recordingWrite() = guardedTransportMemory(t, root) && t.recording.read && t.recording.value;
    bt::tainted() = false;   // 16 keeps its own fault latch (hostCallRefusal above)
    if (is("transaction")) bt::transaction(f, requestIdNow, arg); else bt::applyToSet(f, requestIdNow, arg);
    ownResult(f);
}
}  // namespace batch16
