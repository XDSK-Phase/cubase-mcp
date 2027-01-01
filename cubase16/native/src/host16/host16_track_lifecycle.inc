// fable-tracks (2026-12-23): adding and deleting tracks on 16. Included by host16_tracks_write_structure.inc inside
// namespace host16_read_chain::wr. Shipped closed (host16_track_lifecycle_switches.hpp: a closed operation is refused by its table row before this file runs); NOT host-verified.
//   create_tracks:<15 grammar>                 W12  createObject -> SetName on the detached track -> Add; one aggregate, one Submit
//   undo_created_tracks:<15 grammar>           W12  exact returned label on the history top, then Edit|Undo once
//   preview_remove_tracks_any:<15 grammar>     W2   memory plan + the host's own "may be removed" getter per target
//   remove_tracks_any:<15 grammar>             W12  Remove per target; one aggregate, one Submit
//   inspect_track_creation_state:<scope>:track_refs=<hex>[|<hex>...]   memory only
// Differences from 15 (all named in the replies):
//  - deleting does not touch the selection and runs no menu command. MIDI, instrument, audio, folder and channel tracks: PProjectEdit@16
//    slot 6 on each target; linked copies cannot be seen in memory and are reported as unchecked. Every other kind, a folder with its
//    group track and an instrument stack: the host's own MCommandPreparer (MAP 2.2), which takes linked copies along.
//  - What the host itself maintains (the other tracks, their notes, folder links, mixer, routing) is not compared afterwards: those 15
//    members are null. Read back is what the reply reports: the new tracks, the removed ones, the history entry its undo needs.
namespace tm = host16_track_management;
namespace lc = host16_track_lifecycle;
namespace lp = host16::track_lifecycle_profile;
static const GateTable kLifecycleTable = {lp::kSlots, lp::kSlotCount, nullptr, 0};
using CreateObjectFn = void* (*)(void*, const char*);
using RemovableFn = bool (*)(void*, int32_t);
struct LifeClass { const char* cls; const char* kind; unsigned createBit; const char* callback; const char* release; unsigned removeBit; const char* removable; int role; };   // role: MDeviceTrackEvent only (o.device.role)
static constexpr LifeClass kLifeClasses[] = {
    {"MMidiTrackEvent", "midi", lc::Midi, "f.cb.midi", "child[MMidiTrackEvent].generic.release", lc::MidiTrack, "s.MIDI.removable", 0},
    {"MInstrumentTrackEvent", "instrument", lc::Instrument, "f.cb.instrument", "child[MInstrumentTrackEvent].generic.release", lc::InstrumentTrack, "s.instrument.removable", 0},
    {"MAudioTrackEvent", "audio", lc::Audio, "f.cb.audio", "child[MAudioTrackEvent].generic.release", lc::AudioTrack, "s.audio.removable", 0},
    {"MFolderTrack", "folder", lc::Folder, "f.cb.folder", "child[MFolderTrack].generic.release", lc::FolderTrack, "s.folder.removable", 0},
    {"MMarkerTrackEvent", "marker", lc::Marker, "f.cb.marker", "child[MMarkerTrackEvent].generic.release", 0, nullptr, 0},
    {"MDeviceTrackEvent", "group", lc::Group, "f.cb.group", "child[MDeviceTrackEvent].generic.release", lc::GroupTrack, "s.device.removable", 1},
    {"MDeviceTrackEvent", "fx", lc::Fx, "f.cb.fx", "child[MDeviceTrackEvent].generic.release", lc::FxTrack, "s.device.removable", 7},
    {"MSamplerTrackEvent", "sampler", lc::Sampler, nullptr, "child[MSamplerTrackEvent].generic.release", 0, nullptr, 0},
    {"MDrumTrackEvent", "drum", lc::Drum, nullptr, "child[MDrumTrackEvent].generic.release", 0, nullptr, 0},
    {"MPlayRangeTrackEvent", "arranger", lc::Arranger, nullptr, "child[MPlayRangeTrackEvent].generic.release", 0, nullptr, 0},
    {"MChordTrackEvent", "chord", lc::Chord, nullptr, "child[MChordTrackEvent].generic.release", 0, nullptr, 0},
    {"MDeviceTrackEvent", "vca", 0, nullptr, "child[MDeviceTrackEvent].generic.release", lc::VcaTrack, "s.device.removable", 10},   // deleted, never created
};
static const LifeClass* lifeOfKind(const std::string& kind) { for (const auto& c : kLifeClasses) if (c.kind && kind == c.kind) return &c; return nullptr; }
static int deviceRole(uintptr_t obj) { int32_t v = -1; return rdv(obj + lp::kDeviceRole, v) ? v : -1; }
static const LifeClass* lifeOfTrack(int cls, uintptr_t obj) { for (const auto& c : kLifeClasses) if (!strcmp(c.cls, clsName(cls)) && (!c.role || deviceRole(obj) == c.role)) return &c; return nullptr; }
// ── gates ──
static uintptr_t lifeFixed(const char* id) {
    const auto* row = host16::fixed::find(lp::kFixed, id);
    const auto r = host16::fixed::check(state.base, row, [](uintptr_t a) { return rc::imageClass(state.report.image, a) == rc::AddressClass::ImageCode; }, Reader{});
    if (r.ok) return state.base + row->rva;
    if (!gateLog.id) { gateLog.id = id; gateLog.why = r.why; }
    return 0;
}
static bool lifeBody(const char* id) {
    for (const auto& b : lp::kBodies) if (!strcmp(b.id, id)) {
        const auto r = twbody(b);
        if (!r.ok && !gateLog.id) { gateLog.id = id; gateLog.why = r.why; }
        return r.ok;
    }
    return false;
}
// createObject asks this override first. 15 passes through the same place without looking at it, and a running Cubase 16 has one of its own installed
// (live c-03, 2026-12-23). It decides nothing here; the report of rung 12 names it.
static char createHookSeen[160];
static void nameCreateHook() {
    uintptr_t hook = 0, vt = 0; const char* seen = "not_code_of_Cubase"; decltype(rc::rttiOfVtable(state.report.image, vt, Reader{})) v{};
    if (!rdv(state.base + lp::kCreateHook, hook)) seen = "unreadable";
    else if (!hook) seen = "none";
    else if (rc::imageClass(state.report.image, hook) == rc::AddressClass::ImageCode) seen = "function_of_Cubase";
    else if (rdv(hook, vt) && vtableAddressOk(vt) && (v = rc::rttiOfVtable(state.report.image, vt, Reader{})).ok) seen = v.name;
    snprintf(createHookSeen, sizeof(createHookSeen), "%s", seen);
}
static bool lifecycleReport(FILE* f) {   // a member of its own: it does not decide rung 12 (the track moves stand there already)
    static const GateTable all = {lp::kSlots, lp::kSlotCount, lp::kBodies, lp::kBodyCount};
    const bool rows = freport(f, "track_lifecycle", all, lp::kSlotStage);
    bool fixed = false; createHookSeen[0] = 0;
    auto body = [&] { NativeRegionCacheScope regions; gateLogReset(); fixed = true; for (const auto& row : lp::kFixed) fixed = lifeFixed(row.id) != 0 && fixed; nameCreateHook(); };
    if (!state.report.passed || !H16_GUARD(body, "host16_track_lifecycle_report")) fixed = false;
    fprintf(f, ",\"track_lifecycle\":{\"fixed_ok\":%s,\"create_override\":\"%s\",\"all_match\":%s,\"create_kinds_open\":%u,\"remove_classes_open\":%u,\"preview_open\":%s,\"speaker_choice_open\":%s}",
            jb(fixed), createHookSeen, jb(rows && fixed), lc::createKinds(), lc::removeClasses(), jb(lc::previewOpen()), jb(lc::speakerOpen()));
    return rows && fixed;
}

// ── the shared start of a request: project, transport, history, tree (memory) ──
struct LifeScope { Registry g; TransportMemory t; History h0, h1, hp; };
static LifeScope ls;
static const char kFreshScope[] = "fresh_current_PID_project_GUI_and_readable_transport_required";
// noTransport: 15's refusal when the transport cannot be read: creation, its undo and the palette (unified-track-create-operation.inc:105),
// deletion (track-remove-any-operation.inc:207). nullptr: 15 reads no transport for this request (p0_track_color_operations.inc), it goes on.
static bool lifeScope(FILE* f, unsigned pid, unsigned long long root, const char* wrongProject, const char* noTransport) {
    if (pid != GetCurrentProcessId()) { refuse15(f, wrongProject); return false; }
    if (const char* refusal = hostCallRefusal()) { refuse15(f, refusal); return false; }
    gateLogReset();
    if (!guardedRegistry(ls.g)) { if (ls.g.identityMismatch) latch("4_registry", ls.g.error); refuse15(f, ls.g.error ? ls.g.error : "registry_unavailable"); return false; }
    if (!ls.g.activeRoot || ls.g.activeRoot != static_cast<uintptr_t>(root)) { refuse15(f, wrongProject); return false; }
    if (!guardedTransportMemory(ls.t, ls.g.activeRoot) && noTransport) { refuse15(f, noTransport, ls.t.error); return false; }
    if (!guardedHistory(ls.h0, ls.g.activeRoot)) {
        if (ls.h0.mismatch) latch("w1_history", ls.h0.error);
        if (ls.h0.error && !strcmp(ls.h0.error, "history_changed_during_read")) busy15(f, ls.h0.error); else refuse15(f, "project_history_unavailable");
        return false;
    }
    auto pins = [] { NativeRegionCacheScope regions; tr::stackPins = tr::stackPinsOk(); };   // the tree read takes the folder links only with these checked
    if (!H16_GUARD(pins, "host16_track_lifecycle_folder_pins")) tr::stackPins = false;
    return true;
}
namespace moves11 { static bool peerPending(); }   // defined after the modules
static bool lifeReceiptOpen() {   // 15 collectNativeActivationPending: an open receipt of any kind; one of a closed project is dropped first
    if (smr.request && projectClosed(smr.root)) { rc::resetInPlace(smr); ++scount.released; }
    if (rr.pending && projectClosed(rr.root)) rc::resetInPlace(rr);
    return moves11::peerPending();
}

// ── one edit: the objects it holds and what happened ──
struct LifeRun {
    bool stagedTrackObserved = false, stagedTreeUnavailable = false;
    uintptr_t agg = 0, pending = 0; const char* pendingRelease = nullptr;   // pending: a created track the bridge still owns (generic)
    uintptr_t tMode = 0, tSubmit = 0, tAdd = 0, tRemove = 0;
    bool submitted = false, committed = false; const char* error = nullptr; const char* why = nullptr; int32_t last = 0; unsigned long long callsBefore = 0;
};
// the host's MCommandPreparer: its 0x30 bytes are ours (the host keeps it on its stack, MAP 2.2); from the heap, because the object gate accepts
// private memory only. live = built, its destructor is owed
struct Preparer { unsigned char* raw; bool live; uintptr_t commit, dtor; uintptr_t at() const { return reinterpret_cast<uintptr_t>(raw); } };
static Preparer prep;
static LifeRun lr;
static std::vector<std::pair<uintptr_t, uintptr_t>>& lifeContexts() { static std::vector<std::pair<uintptr_t, uintptr_t>>* p; if (!p) p = new std::vector<std::pair<uintptr_t, uintptr_t>>(); return *p; }   // parent object -> its context (static: a fault leaves nothing unwound)
static bool lifeFail(const char* error, const char* why) { if (!lr.error) { lr.error = error; lr.why = why; } return false; }
static void lifeRelease() {
    if (lr.pending) {
        if (const uintptr_t t = gatedTarget(lr.pending, lr.pendingRelease)) { reinterpret_cast<ReleaseFn>(callAddress(t))(reinterpret_cast<void*>(lr.pending)); wcall(); ++run.ledger.eventsReleased; }
        else { ++run.ledger.unreleasable; run.ledger.unreleasableWhy = "detached_track_release_gate_refused"; }
        lr.pending = 0;
    }
    for (const auto& c : lifeContexts()) releaseCtx(c.second);
    lifeContexts().clear();
    if (lr.agg) { releaseAgg(lr.agg); lr.agg = 0; }
    if (prep.live) { prep.live = false; reinterpret_cast<void (*)(void*)>(callAddress(prep.dtor))(prep.raw); wcall(); }   // without a commit nothing has run
}
static void lifeLatch(const char* operation) {
    state.hostFault = true; latch(operation, "read_chain_guarded_fault_during_host_call"); wdrop("host_fault");
}
static void lifeUndoFault(FILE* f, const char* operation, const CmdRun& cmd) {
    lifeLatch(operation);
    const bool sent = cmd.attempted;
    fprintf(f, "\"ok\":false,\"error\":\"read_chain_guarded_fault_during_host_call\",\"submitted\":%s,\"submit_count\":%d,"
               "\"native_undo_called\":%s,\"executed\":%s,\"result_unknown\":%s,\"do_not_replay\":%s,"
               "\"project_saved\":false,\"host_calls_this_request\":%llu,",
            jb(sent), sent ? 1 : 0, jb(sent), cmd.executed ? "true" : sent ? "null" : "false",
            jb(sent), jb(sent), state.hostCalls - lr.callsBefore);
    emitLevelMembers(f);
    fprintf(f, ",\"project_touched\":%s,\"what_to_do\":\"look at Cubase: Edit menu shows the top undo entry; the bridge is latched\"}", sent ? "null" : "false");
}
static void lifeFault(FILE* f, const char* operation) {
    lifeLatch(operation);
    fprintf(f, "\"ok\":false,\"submitted\":%s,\"submit_count\":%d,\"error\":\"read_chain_guarded_fault_during_host_call\",\"state_unknown\":true,\"result_unknown\":true,\"created\":null,\"project_saved\":false,\"host_calls_this_request\":%llu,",
            jb(lr.submitted), lr.submitted ? 1 : 0, state.hostCalls - lr.callsBefore);
    emitLevelMembers(f); fputs(",\"project_touched\":null,\"what_to_do\":\"look at Cubase: Edit menu shows the top undo entry; the bridge is latched\"}", f);
}
static uintptr_t lifeContext(uintptr_t parentObj) {   // the context of one track list, checked in memory (as the track moves)
    for (const auto& c : lifeContexts()) if (c.first == parentObj) return c.second;
    const uintptr_t ctx = acquireContext(ls.g.activeRoot, parentObj == sBefore.rootObj ? 0 : parentObj + ttp::kGeneric);
    if (!ctx) { lifeFail("root_edit_context_unavailable", run.why); return 0; }
    lifeContexts().emplace_back(parentObj, ctx);
    if (const char* why = moveContextCheck(ctx, parentObj)) { lifeFail("root_edit_context_unavailable", why); return 0; }
    return ctx;
}
static bool lifeAggregate() {
    if (const char* why = registryCheck(false, false)) return lifeFail("edit_aggregate_unavailable", why);
    lr.agg = acquireAggregate();
    if (!lr.agg) return lifeFail("edit_aggregate_unavailable", run.why);
    lr.tMode = wtarget(lr.agg, "w.agg.setMode"); lr.tSubmit = wtarget(lr.agg, "w.agg.submit"); lr.tAdd = wtarget(lr.agg, "w.agg.add"); lr.tRemove = wtarget(lr.agg, "w.agg.remove");
    if (!lr.tMode || !lr.tSubmit || !lr.tAdd || !lr.tRemove) return lifeFail("unsupported_edit_aggregate_vtable", "edit_aggregate_call_gate_refused");
    lr.last = reinterpret_cast<ModeFn>(callAddress(lr.tMode))(reinterpret_cast<void*>(lr.agg), 0); wcall();
    return (!lr.last && modeIsZero(lr.agg)) || lifeFail("edit_mode_zero_rejected", "supported_mode_zero_edit_aggregate_required");
}
static bool lifePreparer() {   // this = our 0x30 bytes, the root's primary, no macro, no flag
    if (const char* why = registryCheck(false, false)) return lifeFail("host_command_preparer_unavailable", why);
    const uintptr_t ctor = lifeFixed("f.prep.ctor"); prep.commit = lifeFixed("f.prep.commit"); prep.dtor = lifeFixed("f.prep.dtor");
    if (!ctor || !prep.commit || !prep.dtor) return lifeFail("host_command_preparer_unavailable", "preparer_gate_refused");
    if (!prep.raw) prep.raw = static_cast<unsigned char*>(HeapAlloc(GetProcessHeap(), 0, lp::kPreparerSize));   // one block, kept for the process
    if (!prep.raw) return lifeFail("host_command_preparer_unavailable", "no memory for the preparer");
    memset(prep.raw, 0, lp::kPreparerSize); const void* made = reinterpret_cast<void* (*)(void*, void*, void*, int)>(callAddress(ctor))(prep.raw, reinterpret_cast<void*>(sBefore.rootObj), nullptr, 0); wcall();
    uintptr_t vt = 0, root = 0, macro = 1; memcpy(&vt, prep.raw, 8); memcpy(&root, prep.raw + lp::kPreparerRoot, 8); memcpy(&macro, prep.raw + lp::kPreparerMacro, 8);
    if (made != prep.raw || vt != state.base + lp::kPreparerVt || root != sBefore.rootObj || macro) { latch("w12_remove", "preparer_layout_differs_from_the_map"); return lifeFail("host_command_preparer_unavailable", "preparer_layout_differs_from_the_map"); }
    prep.live = true; return true;
}
static bool preparerHolds() { uintptr_t macro = 0, pending = 0; memcpy(&macro, prep.raw + lp::kPreparerMacro, 8); memcpy(&pending, prep.raw + lp::kPreparerPending, 8); return macro || pending; }
// Recording is never a refusal by itself (15 prepare_multi_bridge.py:685, bridge-edit-ambient.hpp:285-295). The rule is Take::Serve of the shared checks,
// written here so that this file also builds on a tree without it. What a history group held open by the take means is decided per family, as in 15:
// colour and every read go on (p0_track_color_operations.inc:240-245), creation, its undo and deletion need a closed history
// (track_factory_create.inc:170, track_factory_undo.inc:119, track-folder-operation.inc:84: historyBusy, not groupedBlocks).
static bool lifeTake(const TransportMemory& t) { return t.recording.read && t.recording.value; }
static bool lifeFree(const TransportMemory& t) { return !t.ok || lifeTake(t); }   // also a transport that could not be read, where 15 does not read it
static const char* lifeBusy(const TransportMemory& t, const History& h) {
    if (!lifeFree(t)) return userBusy(&t, &h, Take::Refuse);   // no take: an open group refuses, 15 track_factory_create.inc:170
    static TransportMemory calm; static History own; calm = t; own = h; calm.recording.read = true; calm.recording.value = false; own.busy = false; return userBusy(&calm, &own, Take::Refuse);
}
static bool lifeHeld() {   // history, level, project, open receipts; without a take also what the shared check looks at
    if (moves11::peerPending()) return false;
    if (!lifeFree(ls.t)) return beforeEditSubmit(12, ls.t, ls.h0, ls.hp, Take::Refuse);
    static TransportMemory t; const uintptr_t root = ls.g.activeRoot;
    return granted(12) && freshProject(root, ws.scopeEpoch) && guardedHistory(ls.hp, root) && ls.hp.top.entry == ls.h0.top.entry && ls.hp.top.node == ls.h0.top.node && ls.hp.redo.entry == ls.h0.redo.entry &&
           (guardedTransportMemory(t, root) || !ls.t.ok) && !lifeBusy(t, ls.hp) && granted(12);   // the take may end meanwhile: 15 compares the history, not the transport
}
static bool lifeAfter() { return lifeFree(ls.t) ? freshProject(ls.g.activeRoot, ws.scopeEpoch) && guardedHistory(ls.h1, ls.g.activeRoot) : readSubmittedHistory(12, ls.t, ls.h0, ls.h1, Take::Refuse); }
static bool lifeStill() {   // the same, and the tree the request was prepared on
    return lifeHeld() && readTree(pNow, ls.g.activeRoot) && sameBoundTree312(pNow,sBefore);
}
static bool lifeSubmit(const wchar_t* label) {   // false = a guarded fault; lr.submitted says how far it came
    auto commit = [&] {
        NativeRegionCacheScope regions;
        if (!lr.error && !prep.live && !modeIsZero(lr.agg)) lifeFail("edit_mode_zero_rejected", "aggregate_mode_changed_before_submit");
        if (!lr.error && (!granted(12) || !projectIsActiveRoot(ls.g.activeRoot))) lifeFail("before_track_tree_changed_before_submit", "submit_project_is_not_the_active_mroot(would_reach_the_global_history)");
        if (!lr.error) {
            lr.submitted = true; ++ws.editsSubmitted; ++scount.submitted; wcall();
            if (prep.live) lr.committed = reinterpret_cast<bool (*)(void*, const wchar_t*)>(callAddress(prep.commit))(prep.raw, label);
            else reinterpret_cast<SubmitFn>(callAddress(lr.tSubmit))(reinterpret_cast<void*>(lr.agg), reinterpret_cast<void*>(ls.g.activeRoot), label);
        }
        lifeRelease();
    };
    return H16_GUARD(commit, "host16_track_lifecycle_submit");
}
static void lifeBalance(const char*) {}   // lane timecmd calls it too. A kept object is named in the reply (`objects`) and stops nothing, as on 15 (bridge-edit-ambient.hpp:46,66)
static void lifeStart() { rc::resetInPlace(lr); prep.live = false; rc::resetInPlace(run); lifeContexts().clear(); lr.callsBefore = state.hostCalls; }
static void lifeTail(FILE* f) {
    fputc(',', f); emitLedger(f); fprintf(f, ",\"host_calls_this_request\":%llu,", state.hostCalls - lr.callsBefore); emitLevelMembers(f);
}
static void gateRefusal(FILE* f, const char* error) {
    ++ws.refusals; fputs("\"ok\":false,\"submitted\":false,\"submit_count\":0,\"error\":", f); js(f, error); fputs(",\"gate\":", f); emitGateLog(f, true);
    fputs(",\"executed\":false,\"host_calls_this_request\":0,", f); emitLevelMembers(f); fputs(",\"project_touched\":false}", f);
}

#include "host16_track_color.inc"   // the project palette, set_project_track_color and its receipt
// ── create ──
static bool inRefs(const std::vector<uintptr_t>& v, uintptr_t id) { return track_remove_any_core::has(v, id); }
static void emitRefList(FILE* f, const std::vector<uintptr_t>& v) { fputc('[', f); for (size_t i = 0; i < v.size(); ++i) fprintf(f, "%s\"%llx\"", i ? "," : "", static_cast<unsigned long long>(v[i])); fputc(']', f); }
static unified_track_observer::Frame frameOf(const tr::Snapshot& s) {   // the 15 observer's frame of the snapshot readTree just made
    unified_track_observer::Frame out; out.complete = true; out.nodes.reserve(s.count);
    for (unsigned i = 0; i < s.count; ++i) {
        const tr::TNode& n = tr::nodeAt(s, i); unified_track_observer::Node x;
        const bool track = n.kind == tr::Kind::Track;
        x.id = n.obj + ttp::kGeneric; x.primary = n.obj; x.vt = track ? ttp::kTrackClasses[n.cls].vt32 : n.gvt; x.track = track;
        if (n.parent >= 0) { const auto& p = out.nodes[tr::parentIndex(n)]; x.parent = p.id; x.path = p.path; x.path.push_back(n.index); }
        x.role = track ? clsName(n.cls) : ""; x.verified = track; x.nameKnown = n.nameOk; x.iteratorKnown = n.iterator;
        for (uint32_t k = 0; k < n.nameLen; ++k) x.name += tr::poolAt(s, n.nameAt + k);
        out.nodes.push_back(std::move(x));
    }
    return out;
}
static unsigned rootTracks(const Proj& p) { unsigned n = 0; for (unsigned i = 1; i < p.count; ++i) if (isTrackNode(p.n[i]) && p.n[i].parentObj == p.rootObj) ++n; return n; }
static lc::CreateRequest& cq() { static lc::CreateRequest* p; if (!p) p = new lc::CreateRequest(); return *p; }
static std::vector<uintptr_t>& createdRefs() { static std::vector<uintptr_t>* p; if (!p) p = new std::vector<uintptr_t>(); return *p; }
static unified_track_observer::Frame& createBefore() { static unified_track_observer::Frame* p; if (!p) p = new unified_track_observer::Frame(); return *p; } static unified_track_observer::Frame& createAfter() { static unified_track_observer::Frame* p; if (!p) p = new unified_track_observer::Frame(); return *p; }

static bool lifeKindGate(const LifeClass& c) {
    struct Registered392 { unsigned bit; const UnifiedTrackKind* kind; const char* cls; const char* name; const char* release; };
    static constexpr Registered392 kinds392[] = {
        {lc::Drum, &lc::kDrumKind16, "MDrumTrackEvent", "child[MDrumTrackEvent].generic.name", "child[MDrumTrackEvent].generic.release"},
        {lc::Sampler, &lc::kSamplerKind16, "MSamplerTrackEvent", "child[MSamplerTrackEvent].generic.name", "child[MSamplerTrackEvent].generic.release"},
        {lc::Arranger, &lc::kArranger392, "MPlayRangeTrackEvent", "child[MPlayRangeTrackEvent].generic.name", "child[MPlayRangeTrackEvent].generic.release"},
        {lc::Chord, &lc::kChord392, "MChordTrackEvent", "child[MChordTrackEvent].generic.name", "child[MChordTrackEvent].generic.release"},
    };
    const Registered392* item392 = nullptr;
    for (const auto& row392 : kinds392) if (c.createBit == row392.bit) item392 = &row392;
    if (!item392) return c.callback && lifeBody(c.callback);
    if (c.callback || !c.kind || lc::createKind16(c.kind) != item392->kind ||
        strcmp(c.cls, item392->cls) || !c.release || strcmp(c.release, item392->release)) return false;
    const int idx = trackClassIndex(c.cls);
    const auto* name = cg::entry(item392->name);
    const auto* release = cg::entry(c.release);
    if (idx < 0 || !name || !release) return false;
    const auto& cls = ttp::kTrackClasses[idx];
    return cls.vt0 && cls.vt32 && name->vtableRva == cls.vt32 && release->vtableRva == cls.vt32 &&
           name->thisOffset == ttp::kGeneric && release->thisOffset == ttp::kGeneric &&
           twImageGate(*name);  // release is gated for every class in opCreateTracks
}
// one detached track from the factory: its class, that it is in no list, that the bridge now owns it
static bool makeTrack(uintptr_t tCreate, const LifeClass& c) {
    const auto& cls = ttp::kTrackClasses[trackClassIndex(c.cls)];
    const uintptr_t made = reinterpret_cast<uintptr_t>(reinterpret_cast<CreateObjectFn>(callAddress(tCreate))(reinterpret_cast<void*>(ls.g.activeRoot), lc::createKind16(c.kind)->factory)); wcall();
    if (!made) return lifeFail("factory_returned_null_for_a_known_type", "this product or project does not offer the kind; not retried with another string");
    ++run.ledger.eventsObtained;
    const uintptr_t obj = made - lp::kCreatedInPrimary; uintptr_t vt = 0, gvt = 0, owner = 1, group = 0, stack = 0;
    if (made <= lp::kCreatedInPrimary || !objectAddressOk(obj) || !rdv(obj, vt) || vt != state.base + cls.vt0 || !rdv(obj + ttp::kGeneric, gvt) || gvt != state.base + cls.vt32) {
        ++run.ledger.unreleasable; run.ledger.unreleasableWhy = "factory_returned_a_foreign_class_not_released";
        return lifeFail("factory_object_interfaces_unavailable", "created_object_class_differs_from_the_kind");
    }
    lr.pending = obj + ttp::kGeneric; lr.pendingRelease = c.release;
    if (!rdv(obj + ttp::kOwner, owner) || owner) return lifeFail("factory_not_side_effect_free_or_project_changed", "the_new_track_is_already_in_a_list");
    if (c.role && deviceRole(obj) != c.role) return lifeFail("factory_object_interfaces_unavailable", "created_channel_track_has_another_role_than_the_kind");
    if (c.createBit == lc::Folder && (!rdv(obj + host16_stack::kGroupTrack, group) || !rdv(obj + host16_stack::kStackMidiTrack, stack) || group || stack))
        return lifeFail("detached_track_name_rejected", "new_folder_has_a_linked_track(its own rename override would be needed)");
    return true;
}
// ── the speaker arrangement of a new channel (15 unified-track-channel-config.hpp configure / configureAudio / attach) ──
static tm::Catalog speakers;   // the registry of this request
struct SpeakerCalls { uintptr_t alloc, free, model, object, attrs, set, assign, readAudio, readBus, release; };
static SpeakerCalls sp;
struct ItemSpeaker { bool set = false, observed = false; };
static std::vector<ItemSpeaker>& itemSpeakers() { static std::vector<ItemSpeaker>* p; if (!p) p = new std::vector<ItemSpeaker>(); return *p; }
static const tm::Speaker* speakerOf(int id, bool audio) { for (unsigned i = 0; i < tm::kLayouts; ++i) if (speakers.rows[i].id == id) return tm::choice(speakers, i, audio) ? &speakers.rows[i] : nullptr; return nullptr; }
// 15 unified-track-channel-config.hpp isAudioSpeaker (0x5f77b90), Release::p->release().
// R20 xmap/vt_map.json: ASpeakerArrangement primary @0. Do not assume the device track thunk.
// The verified ASpeakerArrangement primary slot is direct on this image.
// Attribute/container release targets below belong to other objects.
// The map alone does not certify the live slot: attest the image before allocating, then each object.
static constexpr uintptr_t kLifeSpeakerVt = 0x41aa0b0;
static constexpr calls::CallTarget kLifeSpeakerRelease[] = {
    {"s.arrangement.release.direct", calls::Role::Call, ".?AVASpeakerArrangement@Steinberg@@", 0, kLifeSpeakerVt, 2, 0x3b89d20, "10:b704259208d8bcf2b85a754006347063b67813d4ee9c8c6c1ccc01f5e4af3755", 0x3b89d20, 65, 0x7f46e2ffe1fec733ull, host16::Confidence::High, true, nullptr, 0x39c19c0, "r20_xmap_primary_release_live_slot_required"},
};
static const calls::CallTarget* lifeSpeakerEntry = nullptr;
static bool speakerImageGate() {
    uintptr_t slot = 0;
    const bool read = rdv(state.base + kLifeSpeakerVt + 2 * sizeof(uintptr_t), slot);
    if (read) for (const auto& row : kLifeSpeakerRelease) if (slot == state.base + row.targetRva) {
        if (!twImageGate(row)) return false;
        lifeSpeakerEntry = &row;
        return true;
    }
    if (!gateLog.id) {
        gateLog.id = "s.arrangement.release";
        gateLog.why = read ? "speaker_release_slot2_not_a_sealed_primary_entry" : "speaker_release_slot2_unreadable";
    }
    return false;
}
static uintptr_t lifeSpeakerTarget(uintptr_t object) {
    if (!lifeSpeakerEntry) return 0;
    const GateTable table{lifeSpeakerEntry, 1, nullptr, 0};
    return ftarget(table, object, lifeSpeakerEntry->id);
}
static bool speakerGates(bool bus, bool needObject = false) {
    lifeSpeakerEntry = nullptr;
    // Existing live layout readers/setters keep their original gates. The container still needs its old thunk.
    const auto* release = bus || !needObject ? fentry(kLifecycleTable, "s.device.release") : nullptr;
    sp = {lifeFixed("f.alloc"), lifeFixed("f.free"), lifeFixed("f.cfg.modelCtor"), lifeFixed("f.cfg.obj"), bus ? lifeFixed("f.cfg.attrs") : 1, bus ? lifeFixed("f.cfg.attrObj") : 1, lifeFixed("f.cfg.descAssign"),
          lifeFixed("f.cfg.audioSpeaker"), bus && lifeBody("f.cfg.engine") ? lifeFixed("f.cfg.busSpeaker") : !bus, release && twImageGate(*release) ? state.base + lp::kReleaseRva : 0};
    return sp.alloc && sp.free && sp.model && sp.object && sp.attrs && sp.set && sp.assign && sp.readAudio && sp.readBus &&
           (sp.release || (needObject && !bus)) && (!needObject || speakerImageGate());
}
static bool vectorIs(uintptr_t at, const tm::Speaker& s) {   // {begin, end} of 32-bit position codes
    uintptr_t b = 0, e = 0; int32_t codes[64]; const size_t bytes = s.count * 4ull;
    return s.count && rdv(at, b) && rdv(at + 8, e) && b && e - b == bytes && rd(b, codes, bytes) && !memcmp(codes, s.codes, bytes);
}
static void* hostAlloc(size_t n) { wcall(); return reinterpret_cast<void* (*)(size_t)>(callAddress(sp.alloc))(n); }
static void hostFree(uintptr_t p) { if (!p) return; wcall(); reinterpret_cast<void (*)(void*)>(callAddress(sp.free))(reinterpret_cast<void*>(p)); }
// Attributes are not an arrangement. Keep the existing binding; no alternate class or entry inferred.
static bool attributeReleaseKnown(uintptr_t object) {
    uintptr_t vt = 0, t = 0;
    return sp.release && rdv(object, vt) && rc::imageClass(state.report.image, vt) != rc::AddressClass::OutsideImage &&
           rdv(vt + 16, t) && t == sp.release;
}
struct LocalModel {   // the program's 0x58-byte model; its only allocation is the position vector (MAP 1.4: its own destructor misses the bar)
    alignas(8) unsigned char data[0x58] = {};
    explicit LocalModel(int id, uintptr_t ctor = sp.model) { wcall(); reinterpret_cast<void* (*)(void*, int)>(callAddress(ctor))(data, id); }
    uintptr_t at() const { return reinterpret_cast<uintptr_t>(data); }
    void drop(uintptr_t releaseVector = sp.free) {
        uintptr_t v = 0; memcpy(&v, data, 8);
        if (v) { wcall(); reinterpret_cast<void (*)(void*)>(callAddress(releaseVector))(reinterpret_cast<void*>(v)); }
        memset(data, 0, 24);
    }   // called on every path: a guarded fault does not unwind
};
static const char* speakerDetail = nullptr;
static bool speakerFail(const char* applied, const char* detail) { if (!lr.error) speakerDetail = detail; return lifeFail("detached_requested_configuration_failed", applied); }   // 15 track_factory_create.inc: configureDetached refused
static bool keepSpeaker(const char* operation, const char* why) {
    ++run.ledger.unreleasable;
    if (!run.ledger.unreleasableWhy) run.ledger.unreleasableWhy = why;
    return speakerFail(operation, why);
}
static bool releaseSpeakerRef(uintptr_t object, bool attributes = false) {
    // Recheck the same slot on this object immediately before the call. Never free a constructed object by hand.
    const uintptr_t t = attributes ? (attributeReleaseKnown(object) ? sp.release : 0) : lifeSpeakerTarget(object);
    if (!t) return keepSpeaker("private_descriptor_release_unconfirmed", attributes ?
        "attribute_container_release_changed_not_released" : "arrangement_release_changed_not_released");
    wcall(); reinterpret_cast<ReleaseFn>(callAddress(t))(reinterpret_cast<void*>(object));
    return true;
}
static bool isLifeSpeaker(uintptr_t object, const tm::Speaker& s) {
    uintptr_t vt = 0;
    return object && rdv(object, vt) && vt == state.base + kLifeSpeakerVt && vectorIs(object + 0x10, s);
}
static uintptr_t speakerObject(const tm::Speaker& s) {   // one reference, ours until adoption
    const char* failed = "native_audio_speaker_allocation_failed";
    LocalModel model(s.id);
    if (!vectorIs(model.at(), s)) { model.drop(); speakerFail(failed, "the program's model does not hold the registered positions"); return 0; }
    const uintptr_t mem = reinterpret_cast<uintptr_t>(hostAlloc(0x68));
    if (!mem) { model.drop(); speakerFail(failed, "no memory for the arrangement"); return 0; }
    wcall();
    const uintptr_t made = reinterpret_cast<uintptr_t>(reinterpret_cast<void* (*)(void*, const void*)>(callAddress(sp.object))(reinterpret_cast<void*>(mem), model.data));
    if (!made) { model.drop(); hostFree(mem); speakerFail(failed, "arrangement_constructor_returned_null"); return 0; }
    if (made != mem) { model.drop(); keepSpeaker(failed, "arrangement_constructor_returned_foreign_storage"); return 0; }
    if (!lifeSpeakerTarget(made)) {
        uintptr_t vt = 0;
        const bool exact = rdv(made, vt) && vt == state.base + kLifeSpeakerVt;
        model.drop();
        keepSpeaker(failed, exact ? "arrangement_release_gate_refused" : "arrangement_class_differs_from_the_map");
        return 0;
    }
    // f.cfg.obj copies its model. Never release the same buffer via two owners if the contract changed.
    uintptr_t own = 0, inner = 0; memcpy(&own, model.data, sizeof(own));
    if (own && rdv(made + 0x10, inner) && own == inner) {
        speakerFail(failed, "arrangement_aliased_the_temporary_model"); releaseSpeakerRef(made); return 0;
    }
    model.drop();
    if (vectorIs(made + 0x10, s)) return made;
    speakerFail(failed, "arrangement_registered_position_codes_differ"); releaseSpeakerRef(made); return 0;
}
static bool applySpeaker(const LifeClass& c, const tm::Speaker& want) {
    const bool audio = !c.role; const uintptr_t obj = lr.pending - ttp::kGeneric, desc0 = lp::kStateDescriptor;
    uintptr_t st = 0, current = 0;
    const uintptr_t expected = audio ? host16::mixer::kAudioTrackVt : lc::kBusStateVtRva;
    auto samePrivate = [&](uintptr_t& value) {
        uintptr_t at = 0, owner = 1, vt = 0, channel = 1; uint16_t tag = 0; int32_t kind = 0;
        return lr.pending == obj + ttp::kGeneric && rdv(obj + ttp::kOwner, owner) && !owner &&
            rdv(obj + ttp::kData, at) && at == st && rdv(st, vt) && vt == state.base + expected &&
            rdv(st + desc0, tag) && tag == 1 && rdv(st + desc0 + lp::kDescriptorKind, kind) &&
            kind == (audio ? 1 : c.role == 1 ? 4 : 5) &&
            (!audio || (rdv(st + lp::kStateChannel, channel) && !channel)) &&
            rdv(st + desc0 + lp::kDescriptorAttributes, value);
    };
    if (!rdv(obj + ttp::kData, st) || !st || !samePrivate(current))
        return speakerFail(audio ? "fresh_detached_audio_factory_speaker_required" : "native_private_descriptor_configuration_failed", "channel_descriptor_differs");
    const uintptr_t desc = st + desc0;
    auto assign = [&](uintptr_t object) { wcall(); reinterpret_cast<void (*)(void*, void*)>(callAddress(sp.assign))(reinterpret_cast<void*>(desc), reinterpret_cast<void*>(object)); };
    auto holds = [&](uintptr_t object) { uintptr_t now = 0; return granted(12) && freshProject(ls.g.activeRoot, ws.scopeEpoch) && samePrivate(now) && now == object; };
    if (audio) {
        const tm::Speaker* mono = speakerOf(0, true);
        if (!mono || !isLifeSpeaker(current, *mono)) return speakerFail("fresh_detached_audio_factory_speaker_required", "the factory's own mono object is not there");
        if (want.id == mono->id) return true;
        const uintptr_t object = speakerObject(want); if (!object) return false;
        bool ok = false;
        if (!holds(current) || !isLifeSpeaker(current, *mono) || !isLifeSpeaker(object, want))
            speakerFail("native_audio_factory_model_or_scope_changed", "the factory's private model or scope changed before assignment");
        else {
            assign(object);   // retains object and releases current. Never release the borrowed current ourselves.
            ok = holds(object) && isLifeSpeaker(object, want);
            if (!ok) speakerFail("configured_private_descriptor_readback_or_scope_changed", "private_audio_arrangement_or_positions_changed");
        }
        return releaseSpeakerRef(object) && ok;
    }
    if (current) return speakerFail("factory_descriptor_has_existing_attributes_no_overwrite", "the new channel already has attributes");
    const char* failed = "native_private_descriptor_configuration_failed";
    const uintptr_t mem = reinterpret_cast<uintptr_t>(hostAlloc(0x20)); if (!mem) return speakerFail(failed, "no memory for the attributes");
    wcall(); const uintptr_t attrs = reinterpret_cast<uintptr_t>(reinterpret_cast<void* (*)(void*)>(callAddress(sp.attrs))(reinterpret_cast<void*>(mem)));
    if (!attrs) { hostFree(mem); return speakerFail(failed, "attribute_constructor_returned_null"); }
    if (attrs != mem) return keepSpeaker(failed, "attribute_constructor_returned_foreign_storage");
    if (!attributeReleaseKnown(attrs)) return keepSpeaker(failed, "attribute_container_release_differs_from_the_map");
    const uintptr_t object = speakerObject(want); bool ok = false;
    if (object) {
        wcall(); const bool stored = reinterpret_cast<bool (*)(void*, const char*, void*, bool)>(callAddress(sp.set))(reinterpret_cast<void*>(attrs), "speakerArr", reinterpret_cast<void*>(object), true);
        if (!stored) { speakerFail(failed, "the arrangement was not stored"); releaseSpeakerRef(object); }
        else if (!holds(0)) speakerFail(failed, "the new channel no longer has the same empty descriptor");
        else {
            // Stored with transfer=true: the container alone owns the arrangement, even on assignment failure.
            assign(attrs); ok = holds(attrs);
            if (!ok) speakerFail("configured_private_descriptor_readback_or_scope_changed", "the descriptor does not hold the new object");
        }
    }
    return releaseSpeakerRef(attrs, true) && ok;
}
static bool readSpeaker(const LifeClass& c, uintptr_t obj, const tm::Speaker& want) {   // what the reply reports; false = could not be read or another one
    uintptr_t st = 0, channel = 0, bus = 0, vt = 0, engine = 0;
    if (!rdv(obj + ttp::kData, st) || !rdv(st + lp::kStateChannel, channel) || !channel) return false;
    if (!c.role) {
        LocalModel model(-1); wcall();
        const bool got = reinterpret_cast<bool (*)(void*, void*)>(callAddress(sp.readAudio))(reinterpret_cast<void*>(obj), model.data) && vectorIs(model.at(), want);
        model.drop(); return got;
    }
    if (!rdv(channel + lp::kChannelBus, bus) || !bus || !rdv(bus, vt) || !rdv(vt + lp::kBusEngineSlot, engine) || engine != state.base + lp::kBusEngineRva) return false;   // without a bus the getter would build a global default
    wcall(); return vectorIs(reinterpret_cast<uintptr_t>(reinterpret_cast<const void* (*)(void*)>(callAddress(sp.readBus))(reinterpret_cast<void*>(channel))), want);
}
struct ItemColor { uintptr_t ref; bool ok; tcol::Index before, after; };
static std::vector<ItemColor>& itemColors() { static std::vector<ItemColor>* p; if (!p) p = new std::vector<ItemColor>(); return *p; }
static bool colorDetached(const lc::Palette& palette) {   // 15 unified_track_color::applyDetached: set, clear the override, read back, the palette unchanged
    const uintptr_t obj = lr.pending - ttp::kGeneric, write = lifeFixed("f.color.write"), clear = lifeFixed("f.color.clearOverride"); static const char kFailed[] = "detached_requested_configuration_failed";
    ItemColor item{lr.pending, false, {}, {}};
    if (!write || !clear || !tcol::readIndex(obj, item.before)) return lifeFail(kFailed, "colour_gate_refused");
    reinterpret_cast<void (*)(void*, int)>(callAddress(write))(reinterpret_cast<void*>(obj), cq().colorIndex); wcall();
    reinterpret_cast<void (*)(void*, bool)>(callAddress(clear))(reinterpret_cast<void*>(obj), false); wcall();
    item.ok = tcol::readIndex(obj, item.after) && item.after.available && item.after.value == cq().colorIndex && !item.after.custom && !item.after.overridden && lc::samePalette(palette, tcol::readPalette(sBefore.rootObj));
    itemColors().push_back(item);
    return item.ok || lifeFail(kFailed, "detached_color_readback_or_scope_unverified_cancel_aggregate");
}
static bool nameTrack(uintptr_t tName, const std::wstring& name) {
    const uintptr_t ctx = lifeContexts().front().second, obj = lr.pending - ttp::kGeneric;
    lr.last = reinterpret_cast<SetNameFn>(callAddress(tName))(reinterpret_cast<void*>(lr.pending), reinterpret_cast<void*>(ctx), name.c_str(), nullptr); wcall();   // null edit: direct, on a track in no project
    if (lr.last) return lifeFail("detached_track_name_rejected", "slot 11 refused the name on the detached object");
    static Text text; uintptr_t node = 0, vt = 0;
    if (!rdv(obj + ttp::kContainer, node) || !rdv(node, vt) || !cg::nameNodeClass(state.base, vt) || !readFString(node + calls::facts::kNameStringInNode, text) || text.truncated || name != text.text)
        return lifeFail("detached_track_name_readback_failed", "the name was accepted but did not read back");
    return true;
}
static bool addTrack() {
    const uintptr_t ctx = lifeContexts().front().second, obj = lr.pending - ttp::kGeneric;
    if (!modeIsZero(lr.agg)) return lifeFail("edit_mode_zero_rejected", "aggregate_mode_changed_during_staging");
    lr.last = reinterpret_cast<AddRemoveFn>(callAddress(lr.tAdd))(reinterpret_cast<void*>(lr.agg), reinterpret_cast<void*>(ctx), reinterpret_cast<void*>(obj + lp::kCreatedInPrimary)); wcall();
    if (lr.last) return lifeFail("batch_add_or_detachment_failed", "host_add_rejected");   // still ours: released with the rest
    lr.pending = 0; ++run.ledger.eventsAdded; createdRefs().push_back(obj + ttp::kGeneric);   // the insert command owns it now
    return true;
}
static void emitFactoryEffect(FILE* f) {   // 15 track_factory_create.inc:263-270: what had moved when the factory step was abandoned
    const bool same = freshProject(ls.g.activeRoot, ws.scopeEpoch);
    const bool complete = same && readTree(pNow, ls.g.activeRoot); int identity = 0;
    if (complete) { const auto now = frameOf(tr::snaps[1]); for (uintptr_t id : createdRefs()) identity += unified_track_observer::find(now, id) != nullptr; }
    const bool h = same && guardedHistory(ls.h1, ls.g.activeRoot);
    fprintf(f, ",\"objects_before\":%u,\"objects_now\":", rootTracks(sBefore)); if (complete) fprintf(f, "%u", rootTracks(pNow)); else fputs("null", f);
    fprintf(f, ",\"identity\":%d,\"complete\":%s,\"same_project\":%s,\"history_top_moved\":%s,\"history_inhibited\":%s,\"undone\":false", identity, jb(complete), jb(same),
            h ? jb(ls.h1.top.entry != ls.h0.top.entry) : "null", h ? jb(ls.h1.busy) : "null");
}
static bool creationTreeHeld() {
    if (!lifeHeld() || !readTree(pNow, ls.g.activeRoot)) {
        // The normal read was skipped or failed. An older pNow must not settle this Add.
        // Do not perform a new read against a different project or after control was ceded.
        lr.stagedTreeUnavailable = !createdRefs().empty();
        return false;
    }
    if (pNow.token == sBefore.token) return true;
    for (unsigned i = 1; i < pNow.count; ++i) {
        if (isTrackNode(pNow.n[i]) && inRefs(createdRefs(), pNow.n[i].obj + ttp::kGeneric)) {
            lr.stagedTrackObserved = true;
            break;
        }
    }
    return false;
}
static bool factoryEffectUnclear() {
    if (lr.stagedTrackObserved || lr.stagedTreeUnavailable) return true;
    return lr.error && (!strcmp(lr.error, "factory_not_side_effect_free_or_project_changed") ||
            (!strcmp(lr.error, "factory_object_interfaces_unavailable") && lr.why &&
             !strcmp(lr.why, "created_object_class_differs_from_the_kind")));  // owner was never readable
}
static void accountCreationStage(const char* error, const char* why) {
    if (!lr.error) {
        if (!creationTreeHeld()) lifeFail(error, why);
        return;
    }
    // The first error still cancels Submit. A previous Add can already be visible.
    // Only supplement its evidence, without retrying or revisiting a lost factory scope.
    if (createdRefs().empty()) return;
    if (factoryEffectUnclear()) lr.stagedTreeUnavailable = true;
    else (void)creationTreeHeld();  // lifeHeld first, fresh tree only, no old pNow
}
static void emitFactoryUnclear(FILE* f, bool folder) {
    fputs("\"ok\":false,\"submitted\":null,\"submit_count\":null,\"aggregate_submitted\":false,\"aggregate_submit_count\":0,"
          "\"factory_object_created\":true,\"created\":null,\"project_saved\":false,\"nothing_reached_the_history\":null,"
          "\"project_touched\":null,\"result_unknown\":true,\"do_not_replay\":true,\"automatic_retry\":false,\"error\":", f);
    js(f, lr.error); fputs(",\"detail\":", f); js(f, lr.why);
    if (lr.stagedTrackObserved) fputs(",\"staged_track_observed_before_submit\":true", f);
    else if (lr.stagedTreeUnavailable) fputs(",\"staged_track_observed_before_submit\":null", f);
    if (folder) fputs(",\"Interpret_called\":false", f);
    else {
        fprintf(f, ",\"staged_tracks\":%zu", createdRefs().size());
        if (speakerDetail) { fputs(",\"configuration_detail\":", f); js(f, speakerDetail); }
        if (!strcmp(lr.error, "factory_not_side_effect_free_or_project_changed")) emitFactoryEffect(f);
    }
    fprintf(f, ",\"host_result\":%d,\"gate\":", lr.last); emitGateLog(f, true);
    lifeTail(f); fputc('}', f);
}
static void noteTemporaryAudioMix236(FILE* f, uintptr_t root, uintptr_t ref);
static void opCreateTracks(FILE* f, const char* op) {
    if (!needLevel(f, 12)) return;
    if (const char* error = lc::parseCreate(op, cq())) return refuse15(f, error);
    for (const auto& k : cq().kinds) {
        const LifeClass* c = lifeOfKind(k);
        if (!(c->createBit & lc::createKinds())) return refuse15(f, "track_kind_unconfirmed_on_live_host", lc::kCreateObservation);
    }
    if (cq().speaker && !lc::speakerOpen()) return refuse15(f, "channel_settings_unconfirmed_on_live_host", lc::kSpeakerObservation);
    if (cq().output) return refuse15(f, "creation_output_not_served_on_16(the choice is an entry of the host's output menu; no track created)", "set the output after the creation with routing_set (assign_mixer_routing_destination), as the 15 tools do");
    if (cq().color && !lc::createColorOpen()) return refuse15(f, "creation_color_not_served_on_16(unconfirmed on a live host; no track created. Colour the track afterwards: set_project_track_color)", lc::kColorObservation);
    if (lifeReceiptOpen()) return refuse15(f, "pending_receipt_requires_explicit_resolution");
    if (!lifeScope(f, cq().pid, cq().root, kFreshScope, kFreshScope)) return;
    if (!readTree(sBefore, ls.g.activeRoot)) return refuse15(f, "complete_stable_recursive_creation_baseline_required", sBefore.error);
    createBefore() = frameOf(tr::snaps[1]); bool bus = false, needObject = false;
    for (const auto* projectKind392 : {"arranger", "chord"}) {
        const auto count392 = std::count(cq().kinds.begin(), cq().kinds.end(), projectKind392);
        if (!count392) continue;
        const auto* special392 = lifeOfKind(projectKind392);
        bool duplicate392 = count392 > 1;
        for (const auto& seen392 : createBefore().nodes)
            if (seen392.track && seen392.role == special392->cls) { duplicate392 = true; break; }
        if (duplicate392)
            return refuse15(f, special392->createBit == lc::Chord ?
                "one_chord_track_per_project_use_existing_track" : "one_arranger_track_per_project_use_existing_track");
    }
    if (cq().speaker) {
        bool read = false; const tm::ScopeRoot scope{cq().pid, static_cast<uintptr_t>(cq().root)};
        auto catalog = [&] { NativeRegionCacheScope regions; read = tm::catalog(state.base, Reader{}, speakers); };
        const char* changed = "registered_speaker_catalog_or_choice_changed_no_factory";
        if (!H16_GUARD(catalog, "host16_track_lifecycle_speakers") || !read || tm::configurationToken(speakers, scope) != cq().speakerToken) return refuse15(f, changed);
        for (size_t i = 0; i < cq().kinds.size(); ++i) if (cq().speakers[i] >= 0) {
            const bool audio = cq().kinds[i] == "audio"; bus = bus || !audio; needObject = needObject || !audio || cq().speakers[i] != 0;
            if (!speakerOf(cq().speakers[i], false)) return refuse15(f, changed);
            if (audio && !speakerOf(cq().speakers[i], true)) return refuse15(f, "registered_audio_mono_or_stereo_required_no_factory");
        }
    }
    if (lifeTake(ls.t) && ls.h0.busy) return refuse15(f, "project_history_inhibited_or_grouped", "a take holds the history group open: create after it, as in 15");
    if (const char* busy = lifeBusy(ls.t, ls.h0)) return busy15(f, busy);
    bool gated = false;
    auto gates = [&] {
        NativeRegionCacheScope regions;
        gated = fbodies(kStructureTable) && wbodiesOf(3) && lifeBody("f.track.dtor") && lifeFixed("f.ren.generic") && fgate(kLifecycleTable, ls.g.activeRoot, "s.root.create", true);
        for (const auto& c : kLifeClasses) for (const auto& k : cq().kinds) if (c.kind && k == c.kind) { gated = gated && lifeKindGate(c) && twImageGate(*cg::entry(c.release)); break; }
        if (cq().speaker) gated = gated && speakerGates(bus, needObject);
        if (cq().color) gated = gated && tcol::readGates() && lifeFixed("f.color.write") && lifeFixed("f.color.clearOverride");
    };
    if (!H16_GUARD(gates, "host16_track_lifecycle_gates") || !gated) return gateRefusal(f, "unified_track_factory_source_profile_failed");
    if (const char* gate = editGateRefusal()) return refuse15(f, gate, gateResolver(gate));
    lifeStart(); createdRefs().clear(); itemSpeakers().assign(cq().kinds.size(), ItemSpeaker{}); speakerDetail = nullptr; itemColors().clear(); static lc::Palette palette;
    if (cq().color) {
        auto read = [&] { NativeRegionCacheScope regions; palette = tcol::readPalette(sBefore.rootObj); };
        if (!H16_GUARD(read, "host16_track_lifecycle_palette")) return lifeFault(f, "w12_create");
        if (!palette.available || static_cast<size_t>(cq().colorIndex) >= palette.colors.size() || lc::paletteToken(palette, cq().pid, static_cast<uintptr_t>(cq().root)) != cq().paletteToken) return refuse15(f, "palette_changed_or_requested_index_unavailable_no_factory");
    }
    auto acquire = [&] { NativeRegionCacheScope regions; if (lifeContext(sBefore.rootObj)) lifeAggregate(); };
    if (!H16_GUARD(acquire, "host16_track_lifecycle_acquire")) return lifeFault(f, "w12_create");
    for (size_t i = 0; i < cq().kinds.size() && !lr.error; ++i) {
        const LifeClass& c = *lifeOfKind(cq().kinds[i]);
        auto make = [&] {
            NativeRegionCacheScope regions;
            const uintptr_t t = ftarget(kLifecycleTable, ls.g.activeRoot, "s.root.create");
            if (t) makeTrack(t, c); else lifeFail("batch_pre_factory_context_or_name_conflict", "factory_gate_refused");
        };
        if (!H16_GUARD(make, "host16_track_lifecycle_factory")) return lifeFault(f, "w12_create");
        if (!lr.error && !lifeHeld()) lifeFail("factory_not_side_effect_free_or_project_changed", "the active project, its history or the user's state moved during the factory call");
        auto add = [&] {
            NativeRegionCacheScope regions; const uintptr_t t = lifeFixed("f.ren.generic");
            if (!t) { lifeFail("detached_track_name_rejected", "rename_gate_refused"); return; }
            if (!nameTrack(t, cq().names[i])) return;
            if (cq().speakers[i] >= 0 && !(itemSpeakers()[i].set = applySpeaker(c, *speakerOf(cq().speakers[i], !c.role)))) return;
            if (cq().color && !colorDetached(palette)) return;
            addTrack();
        };
        if (!lr.error && !H16_GUARD(add, "host16_track_lifecycle_add")) return lifeFault(f, "w12_create");
    }
    accountCreationStage("batch_add_or_detachment_failed", "staging_changed_the_project_before_submit");
    static wchar_t label[128];
    const bool folderWord = cq().mixed || cq().kind == "folder";   // 15: the mixed request's own factory word is "folder"
    swprintf_s(label, L"Codex %ls track creation proof %lu %llu", folderWord ? L"folder" : L"track", GetCurrentProcessId(), requestIdNow);
    if (!lifeSubmit(label)) return lifeFault(f, "w12_create");
    wuse();
    const char* factory = cq().mixed ? "per_item_see_kinds" : lc::createKind16(cq().kind.c_str())->factory;
    fprintf(f, "\"operation\":\"create_tracks\",\"common_factory_and_aggregate\":true,\"count\":%u,\"kind\":", cq().count); js(f, cq().kind.c_str());
    if (cq().mixed) { fputs(",\"kinds\":[", f); for (size_t i = 0; i < cq().kinds.size(); ++i) { if (i) fputc(',', f); js(f, cq().kinds[i].c_str()); } fputs("],\"one_history_entry_for_all_kinds\":true", f); }
    fputs(",\"parent_policy\":\"project_root\",\"placement_policy\":\"native_default\",\"placement_observed_after_submit\":true,\"outside_folder_not_requested_or_promised\":true,\"routing_selected_tracks_or_sends_requested\":false,\"project_save_requested\":false,\"whole_original_music_routes_Mixer_verified\":false,\"name_encoding\":\"UTF16_JSON_u_escape\",\"track_type\":", f);
    js(f, factory);
    if (needObject && lifeSpeakerEntry) { fputs(",\"speaker_image_gate\":", f); js(f, lifeSpeakerEntry->id); }
    if (!lr.submitted) {
        ++ws.refusals;
        if (factoryEffectUnclear()) { fputc(',', f); return emitFactoryUnclear(f, false); }
        fputs(",\"ok\":false,\"submitted\":false,\"submit_count\":0,\"error\":", f); js(f, lr.error); fputs(",\"detail\":", f); js(f, lr.why);
        if (speakerDetail) { fputs(",\"configuration_detail\":", f); js(f, speakerDetail); }
        fprintf(f, ",\"host_result\":%d,\"staged_tracks\":%zu,\"created\":false,\"project_saved\":false,\"nothing_reached_the_history\":true,\"gate\":", lr.last, createdRefs().size()); emitGateLog(f, true);
        lifeTail(f); fputs(",\"project_touched\":false}", f); return;
    }
    // What the reply reports: the new tracks by reference, their kind and name, and the history entry that belongs to the undo label. Everything
    // else in the project is the host's.
    const bool observed = freshProject(ls.g.activeRoot, ws.scopeEpoch) && readTree(sAfter, ls.g.activeRoot);
    createAfter() = observed ? frameOf(tr::snaps[1]) : unified_track_observer::Frame{};
    std::vector<std::string> kinds; bool kindsOk = observed && createdRefs().size() == cq().kinds.size(), present = kindsOk; unsigned unnamed = 0; std::vector<uintptr_t> autoFolders;
    for (size_t i = 0; i < createdRefs().size(); ++i) {
        const auto* n = unified_track_observer::find(createAfter(), createdRefs()[i]); std::string k = "unknown";
        if (n) for (const auto& c : kLifeClasses) if (n->role == c.cls && (!c.role || deviceRole(n->primary) == c.role)) k = c.kind;
        kinds.push_back(k); kindsOk = kindsOk && k == cq().kinds[i]; present = present && n && (!n->nameKnown || n->name == cq().names[i]);
        if (n && !n->nameKnown) ++unnamed;   // its channel's name could not be read
        for (const auto* up = n; up && (up = unified_track_observer::find(createAfter(), up->parent)) != nullptr && !unified_track_observer::find(createBefore(), up->id);) if (!inRefs(autoFolders, up->id)) autoFolders.push_back(up->id);
    }
    present = present && kindsOk;
    bool speakersOk = present && cq().speaker;
    if (speakersOk) {
        auto read = [&] { NativeRegionCacheScope regions; for (size_t i = 0; i < createdRefs().size(); ++i) if (cq().speakers[i] >= 0) { const LifeClass& c = *lifeOfKind(cq().kinds[i]); speakersOk = (itemSpeakers()[i].observed = readSpeaker(c, createdRefs()[i] - ttp::kGeneric, *speakerOf(cq().speakers[i], !c.role))) && speakersOk; } };
        if (!H16_GUARD(read, "host16_track_lifecycle_speaker_read")) return lifeFault(f, "w12_create");
    }
    bool colorsOk = cq().color && present;   // 15 verifyColors
    if (colorsOk) {
        auto read = [&] { NativeRegionCacheScope regions; for (uintptr_t id : createdRefs()) { tcol::Index now; colorsOk = colorsOk && tcol::readIndex(id - ttp::kGeneric, now) && now.available && now.value == cq().colorIndex && !now.custom && !now.overridden; } };
        if (!H16_GUARD(read, "host16_track_lifecycle_color_read")) return lifeFault(f, "w12_create");
    }
    const bool hOk = lifeAfter();
    const bool owned = hOk && oneNewStep(ls.h0, ls.h1) && fullLabel(ls.h1.top) && sameLabel(ls.h1.top, label), ok = present && owned;
    fold16::confirmSubmit222(ls.h0, ls.h1, label, ok);
    if (ok) { noteOwned(ls.h1); ++scount.verified; }
    auto hex = [&](uintptr_t v) { fprintf(f, "\"%llx\"", static_cast<unsigned long long>(v)); };
    if (cq().mixed) fputs(",\"track_name\":null,\"track_names_see\":\"created_track_names\"", f); else { fputs(",\"track_name\":", f); jw(f, cq().names[0].c_str()); }
    fprintf(f, ",\"keep_requested\":true,\"objects_before\":%u,\"detached_before_factory\":true,\"submit_intent\":{\"request_id\":%llu,\"requested_count\":%u,\"owned_undo_label\":", rootTracks(sBefore), requestIdNow, cq().count); jw(f, label);
    fputs(",\"history_before\":", f); hex(ls.h0.top.entry); fputs(",\"recovery_requires_fresh_exact_history_top\":true},\"submit_observation\":{\"history_after\":", f); if (hOk) hex(ls.h1.top.entry); else fputs("null", f);
    fputs(",\"submit_returned\":true},\"color\":{", f);
    fprintf(f, "\"policy\":\"%s\",\"palette_index\":%d,\"native_GetColorIndex_after_Submit_verified\":%s,\"global_AddTrack_configuration_changed\":false,\"detached_results\":[", cq().color ? "palette_index" : "native_default", cq().colorIndex, jb(colorsOk));
    for (size_t i = 0; i < itemColors().size(); ++i) { const ItemColor& x = itemColors()[i]; fprintf(f, "%s{\"generic_ref\":\"%llx\",\"ok\":%s,\"before_available\":%s,\"before_index\":%d,\"after_available\":%s,\"after_index\":%d,\"native_setter_calls\":1,\"native_override_clear_calls\":1}", i ? "," : "", static_cast<unsigned long long>(x.ref), jb(x.ok), jb(x.before.available), x.before.value, jb(x.after.available), x.after.value); }
    fputs("]},", f);
    const bool one = cq().speakerId >= 0;
    fprintf(f, "\"configuration\":{\"policy\":\"%s\",\"available\":%s,\"observed\":", cq().speaker ? "speaker_arrangement_id" : "native_default", jb(speakersOk)); if (one && speakersOk) fprintf(f, "%d", cq().speakerId); else fputs("null", f);
    fputs(",\"reason\":\"explicit_registered_ID_native_getter_or_unqualified_native_default\"},"
          "\"output_routing\":{\"policy\":\"native_default\",\"available\":false,\"observed\":null,\"reason\":\"explicit_formal_output_menu_ID_native_integer_getter_or_unqualified_native_default\"},"
          "\"requested_channel_settings\":{", f);
    fprintf(f, "\"speaker_explicit\":%s,\"speaker_arrangement_id\":%d,\"output_explicit\":false,\"native_output_bus_id\":0,\"outside_folder_explicit\":false,\"outside_insert_commands_queued\":0,\"post_Submit_native_readback_verified\":%s,\"global_AddTrack_settings_changed\":false,\"detached_results\":[", jb(cq().speaker), cq().speakerId, jb(speakersOk));
    { bool more = false; for (size_t i = 0; i < createdRefs().size(); ++i) if (cq().speakers[i] >= 0) {
        fprintf(f, "%s{\"ref\":\"%llx\",\"ok\":%s,\"descriptor_was_empty\":%s,\"speaker_attribute_verified\":%s,\"output_attribute_verified\":true,\"error\":\"\",\"index\":%zu,\"speaker_arrangement_id\":%d,\"observed_after_Submit\":%s}", more ? "," : "",
                static_cast<unsigned long long>(createdRefs()[i]), jb(itemSpeakers()[i].set), jb(cq().kinds[i] != "audio"), jb(itemSpeakers()[i].set), i, cq().speakers[i], jb(itemSpeakers()[i].observed)); more = true; } }
    fputs("]}", f);
    if (cq().mixed) {
        fputs(",\"per_item_kinds\":[", f);
        for (size_t i = 0; i < kinds.size(); ++i) { fprintf(f, "%s{\"index\":%zu,\"requested_kind\":", i ? "," : "", i); js(f, cq().kinds[i].c_str()); fputs(",\"observed_kind\":", f); js(f, kinds[i].c_str()); fputc('}', f); }
        fprintf(f, "],\"per_item_kinds_verified\":%s", jb(kindsOk));
    }
    fprintf(f, ",\"recursive_tree_observation\":{\"complete\":%s,\"verified\":%s,\"original_node_count\":%zu,\"observed_node_count\":%zu,\"error\":", jb(observed), jb(present), createBefore().nodes.size(), createAfter().nodes.size()); js(f, observed ? (present ? "" : "created_tracks_not_all_present_as_asked") : sAfter.error);
    fprintf(f, ",\"names_not_readable_here\":%u,\"other_tracks_compared\":false,\"native_automatic_folder_refs\":", unnamed); emitRefList(f, autoFolders);
    fputs(",\"requested_root_context_not_actual_direct_root_placement_promise\":true,\"new_target_placements\":[", f);
    bool comma = false;
    for (uintptr_t id : createdRefs()) if (const auto* n = unified_track_observer::find(createAfter(), id)) {
        fputs(comma ? ",{\"ref\":" : "{\"ref\":", f); comma = true; hex(n->id);
        // frameOf recorded the observed class in role. No second project walk.
        if (ok && n->track) for (const auto& c : ttp::kTrackClasses) if (n->role == c.shortName) {
            fputs(",\"native_class_family\":", f); js(f, tr::observedTrackFamily458(c)); break;
        }
        fputs(",\"parent_ref\":", f); hex(n->parent); fprintf(f, ",\"placement\":\"%s\",\"path\":[", n->parent == createBefore().nodes[0].id ? "direct_root" : "inside_another_track");
        for (size_t i = 0; i < n->path.size(); ++i) fprintf(f, "%s%u", i ? "," : "", n->path[i]);
        fputs("]}", f);
    }
    fprintf(f, "]},\"requested_count\":%u,\"observed_created_count\":%u,\"observed_created_count_complete\":%s,\"created_track_refs\":[", cq().count, present ? cq().count : 0, jb(present));
    for (size_t i = 0; i < createdRefs().size(); ++i) { if (i) fputc(',', f); hex(createdRefs()[i]); }
    fputs("],\"created_track_names\":[", f); for (size_t i = 0; i < cq().names.size(); ++i) { if (i) fputc(',', f); jw(f, cq().names[i].c_str()); }
    fprintf(f, "],\"independent_type_role_verified\":%s,\"ok\":%s,\"add_result\":0,\"deferred_before_submit\":true,\"submitted\":true,\"submit_count\":1,\"history_label_verified\":%s,\"native_undo_called\":false,\"native_undo_result\":false,"
               "\"objects_after\":%u,\"track_present\":%s,\"track_absent\":false,\"history_restored\":false,\"created\":true,\"project_saved\":false,"
               "\"factory_contract\":\"no undo of any kind is attempted unless the history top is an entry this run labelled, the exact current owned label and project/history gates are required; this is not a full human-concurrency guarantee\",\"error\":",
            jb(kindsOk), jb(ok), jb(owned), observed ? rootTracks(sAfter) : 0, jb(present));
    js(f, ok ? nullptr : !hOk ? "submitted_but_history_unreadable_or_user_active_reread_no_replay" : !owned ? "submitted_but_our_label_is_not_the_one_new_history_top_reread_no_replay" : !observed ? "submitted_but_tree_unreadable_reread_no_replay" : "submitted_but_created_tracks_unverified_reread_no_replay");
    if (ok) fputs(",\"kept_for_followup\":true", f);
    if (ok && kinds.size()==1 && kinds[0]=="audio" && createdRefs().size()==1)
        noteTemporaryAudioMix236(f, ls.g.activeRoot, createdRefs()[0]);
    fputs(",\"undo_label\":", f); jw(f, label);
    if (ok) fputs(",\"undo_with\":\"undo_created_tracks:expected_pid=<pid>:expected_root=<hex>:undo_label_hex=<hex of undo_label>\",\"next_step\":\"Independently inspect the exact returned track name/ref and current Mixer/routing state. Configuration/output are native defaults with unavailable qualified readers; do not infer mono/stereo/NoBus. For recovery use the exact returned undo_label after fresh PID/root and history qualification. No Save or automatic replay.\"", f);
    lifeTail(f); fprintf(f, ",\"result_unknown\":%s,\"project_touched\":true,\"host_verified_on_build\":false}", jb(!ok));
}
static void opUndoCreated(FILE* f, const char* op) {
    if (!needLevel(f, 12)) return;
    static lc::UndoRequest q;
    if (const char* error = lc::parseUndo(op, q)) {
        if (!strcmp(error, "label_does_not_have_this_bridge's_shape")) { fputs("\"supplied\":", f); jw(f, q.label); fputs(",\"expected_shape\":\"Codex <kind> track creation proof <pid> <id>\",", f); }
        return refuse15(f, error);
    }
    if (!lifeScope(f, q.pid, q.root, kFreshScope, kFreshScope)) return;
    if (ls.h0.busy) {
        fputs("\"why\":\"the history is grouped or inhibited, so one undo could revert more than one entry or none, and the result could not be attributed\",", f);
        return refuse15(f, "project_history_inhibited_or_grouped");
    }
    const bool owned = fullLabel(ls.h0.top) && sameLabel(ls.h0.top, q.label);
    static const char kMethod[] = "undo through the project's own history: the top must carry exactly the label the create returned, then Edit|Undo once; then the top is compared and the redo entry is read";
    if (!owned) {
        fputs("\"ok\":true,\"read_only\":false,\"method\":", f); js(f, kMethod);
        fputs(",\"history_present\":true,\"history_inhibited\":false,\"top_is_bridge_owned\":false,\"undo_performed\":false,\"refusal\":\"the current history top does not carry the supplied label, so it belongs to a different edit -- the user's, another agent's, or a different creation of our own. Nothing was popped.\",\"host_calls_this_request\":0,", f);
        emitLevelMembers(f); fputs(",\"project_touched\":false}", f); return;
    }
    if (const char* busy = lifeBusy(ls.t, ls.h0)) return busy15(f, busy);
    lifeStart();
    static CmdRun r; bool faulted = false;
    const CommandSubject subject{[](uintptr_t root, const void*) { return freshProject(root, ws.scopeEpoch); }, nullptr, "command_active_project_changed"};   // the history top is compared by the command itself
    undoTop16(r, faulted, ls.h0, ls.t, 0, &subject);
    if (faulted) return lifeUndoFault(f, "w12_create_undo", r);
    const bool read = r.executed && lifeAfter(), moved = read && ls.h1.top.node != ls.h0.top.node, redo = read && ls.h1.redo.entry == ls.h0.top.entry;
    const bool exact = read && confirmMove(r, ls.h0, ls.h1, true);
    if (exact) { ++scount.undone; fold16::witnessedStep(ls.h0, ls.h1, true); }
    wuse();
    fprintf(f, "\"ok\":%s,\"read_only\":false,\"method\":", jb(r.executed)); js(f, kMethod);
    fprintf(f, ",\"history_present\":true,\"history_inhibited\":false,\"top_is_bridge_owned\":true,\"undo_called\":%s,\"undo_result\":%s,\"history_top_moved\":%s,\"redo_entry_is_the_undone_entry\":%s,\"verdict\":",
            jb(r.executed), jb(exact), jb(moved), jb(redo));
    js(f, exact ? "the undo ran, the history top changed, and the redo entry is the entry that was undone. STILL CONFIRM THE TRACK IS GONE WITH AN OUTSIDE READ" : !r.executed ? "the undo was not run: the track is still present" : "the undo ran but the history did not go back by exactly this entry: read the project before anything else");
    fputs(",\"error\":", f); js(f, exact ? nullptr : r.executed ? "creation_undo_outcome_unverified_reread_no_replay" : r.why ? r.why : "edit_undo_not_executed");
    fputs(",\"next_step\":\"confirm with an outside read of the track tree\"", f);
    fprintf(f, ",\"undo_route\":\"Edit|Undo command (host native)\",\"host_calls_this_request\":%llu,", state.hostCalls - lr.callsBefore); emitLevelMembers(f);
    fprintf(f, ",\"result_unknown\":%s,\"project_touched\":%s,\"host_verified_on_build\":false}", jb(r.attempted && !exact), jb(r.attempted));
}

// ── delete ──
static lc::RemoveRequest& dq() { static lc::RemoveRequest* p; if (!p) p = new lc::RemoveRequest(); return *p; }
// Defined after pl::instrumentBinding. No extra client round trip, host
// command, window or selection change. Only failed sound cleanup opts in.
static const char* temporaryContents(const Proj& tree, const lc::RemoveRequest& request);
// Only for automatic cleanup: no collateral references, including opaque
// events. Reuse the ordinary post-submit set. New arrivals do not by
// themselves constitute a missing survivor.
static bool temporarySurvivors(const Proj& before, uintptr_t target,
                               const std::unordered_set<uintptr_t>& now, std::vector<uintptr_t>& copies) {
    bool found = true;
    for (unsigned i = 1; i < before.count; ++i) {
        const uintptr_t id = before.n[i].obj + ttp::kGeneric;
        if (id == target || now.count(id)) continue;
        if (isTrackNode(before.n[i])) copies.push_back(id);
        found = false;
    }
    return found;
}
static void temporaryEvidence(FILE* f, bool commit) {
    if (dq().cleanup.wire.empty()) return;
    fputs(dq().cleanup.audio ? "\"cleanup_audio\":" : "\"cleanup_instrument\":", f); js(f, dq().cleanup.wire.c_str());
    fprintf(f, ",\"cleanup_owner_verified\":true,\"cleanup_commit_checked\":%s,", jb(commit));
}
static bool opaqueTrack(const tr::TNode& n) { return n.kind == tr::Kind::Opaque && n.trackSlot; }   // a track of a class the reader does not know
// FgGt identifies a *direct* child. Selection or matching names do not prove
// ownership. Never reinterpret a different device role as that group.
static bool ownedGroup297(unsigned folder) {
    const auto& s = tr::snaps[1];
    const auto& f = tr::nodeAt(s, folder);
    if (!tr::isFolderNode(f) || f.folderExt != tr::FxOk || !f.groupTrack || f.stackMidi) return false;
    const int at = tr::childOf(s, folder, f.groupTrack);
    if (at < 1) return false;
    const auto& g = tr::nodeAt(s, static_cast<unsigned>(at));
    return g.kind == tr::Kind::Track && !strcmp(tr::shortClass(g), "MDeviceTrackEvent") && deviceRole(g.obj) == 1;
}
// The 15 planner protects channel-only system containers. A sole FgGt child
// of its own user folder is not an automatic container. This exception affects
// only the container classifier; it stays a track for every content policy.
static bool onlyOwnedGroup297(unsigned child) {
    const auto& s = tr::snaps[1];
    const auto& g = tr::nodeAt(s, child);
    if (g.parent <= 0 || g.index != 0) return false;
    const unsigned folder = tr::parentIndex(g);
    const auto& f = tr::nodeAt(s, folder);
    if (f.groupTrack != g.obj || !ownedGroup297(folder)) return false;
    for (unsigned i = child + 1; i < s.count; ++i) {
        const auto& n = tr::nodeAt(s, i);
        if (n.depth <= f.depth) break;
        if (n.parent == g.parent) return false;
    }
    return true;
}
// A live row in this track's validated element list is positive content
// even when its event serializer isn't supported. A null/data container, or
// a class whose children cannot be walked, does not provide such evidence.
static bool observedSpecialChild297(unsigned i) {
    const auto& s = tr::snaps[1]; const auto& n = tr::nodeAt(s, i);
    if (n.kind != tr::Kind::Opaque || n.trackSlot || n.parent <= 0) return false;
    const auto& owner = tr::nodeAt(s, tr::parentIndex(n));
    if (owner.kind != tr::Kind::Track) return false;
    const char* type = tr::shortClass(owner);
    // A non-track entry on this owner's walked event list is content
    // even when it has no typed event serializer. 15's planner applies
    // this bit only to descendants in scope under RefuseContents.
    if (owner.iterator && (!strcmp(type, "MMidiTrackEvent") || !strcmp(type, "MAudioTrackEvent") ||
                           !strcmp(type, "MInstrumentTrackEvent"))) return true;
    return lc::specialRemove297(type) || !strcmp(type, "MChordTrackEvent") || !strcmp(type, "MSamplerTrackEvent") || !strcmp(type, "MMarkerTrackEvent");
}
static std::vector<track_remove_any_core::Node> removeNodes(const Proj& p) {   // 15 track_remove_any::nodes on the 16 projection of the tree just read
    std::vector<track_remove_any_core::Node> v; v.reserve(p.count);
    for (unsigned i = 0; i < p.count; ++i) {
        const PNode& x = p.n[i]; const bool track = isTrackNode(x) || opaqueTrack(tr::nodeAt(tr::snaps[1], i)), element = x.kind == static_cast<uint8_t>(tr::Kind::Element);
        v.push_back({x.obj + ttp::kGeneric, i ? x.parentObj + ttp::kGeneric : 0, track, track && isFolderCls(x.cls), track && !strcmp(clsName(x.cls), "MDeviceTrackEvent") && !onlyOwnedGroup297(i),
                     element || observedSpecialChild297(i)});
    }
    return v;
}
static std::vector<uintptr_t>& removedRefs() { static std::vector<uintptr_t>* p; if (!p) p = new std::vector<uintptr_t>(); return *p; } static std::vector<uintptr_t>& vanishable() { static std::vector<uintptr_t>* p; if (!p) p = new std::vector<uintptr_t>(); return *p; } static std::vector<uintptr_t>& stagedRefs() { static std::vector<uintptr_t>* p; if (!p) p = new std::vector<uintptr_t>(); return *p; }   // everything that goes; containers that may go; what is passed to Remove
static bool byPreparer; static uintptr_t neverRef;   // this request needs the host's command preparer; an input / output channel in the scope
// what may go, by which route (reads the snapshot readTree just made)
static const char* removeRefusal(bool apply, FolderLinks194& links194) {
    const tr::Snapshot& s = tr::snaps[1]; byPreparer = false; neverRef = 0;
    for (unsigned i = 1; i < s.count; ++i) {
        const tr::TNode& n = tr::nodeAt(s, i); const bool gone = inRefs(removedRefs(), n.obj + ttp::kGeneric), track = n.kind == tr::Kind::Track, folder = track && isFolderCls(n.cls);
        if (gone && n.parent > 0 && (track || opaqueTrack(n))) {
            const bool possibleMidi = !track || !strcmp(clsName(n.cls), "MMidiTrackEvent");
            const bool possibleGroup = !track || !strcmp(clsName(n.cls), "MDeviceTrackEvent");
            if ((possibleMidi && !links194.watch(n.parent, true)) || (possibleGroup && !links194.watch(n.parent, false)))
                return "folder_links_unreadable";
        }
        if (gone && opaqueTrack(n)) {   // 15 walks into every class and so sees what such a track holds; the 16 reader does not (host16_tracks_read.inc:384-389)
            if (dq().policy == track_remove_any_core::Policy::RefuseContents) return "track_contents_not_read_on_16(use content_policy include_contents)";
            if (!lc::kindRemoveOpen("")) return "track_class_not_removed_on_16(unidentified_track_class)";
            byPreparer = true; continue;
        }
        if (gone && track) {
            // The value track is identified, its events are not counted. Apply
            // the existing empty-only policy to these targets only. Do not treat
            // this as a reason to reject an explicit removal with contents.
            if (dq().policy == track_remove_any_core::Policy::RefuseContents && n.childrenWhy &&
                (!strcmp(clsName(n.cls), "MTransposeTrackEvent") || !strcmp(clsName(n.cls), "MChordTrackEvent")))
                return "value_track_contents_not_read_on_16(use content_policy include_contents)";
            const LifeClass* c = lifeOfTrack(n.cls, n.obj); const bool channel = !strcmp(clsName(n.cls), "MDeviceTrackEvent"); const int role = channel ? deviceRole(n.obj) : 0;
            if (role == 4 || role == 5) { neverRef = n.obj + ttp::kGeneric; return "track_not_removable_in_Cubase"; }   // input / output, at any depth: the aggregate does not ask the host
            if (!strcmp(clsName(n.cls), "MAutomationTrackEvent") && !inRefs(dq().selected, n.obj + ttp::kGeneric)) continue;   // goes with its track
            if (!strcmp(clsName(n.cls), "MAutomationTrackEvent")) return "automation_lane_not_removed_on_16(Cubase deletes lanes on a route of their own)";   // MAP 2.3; a gap to 15, not a limit
            if ((!c || !c->removeBit) && (!strcmp(clsName(n.cls), "MMarkerTrackEvent") ? lc::markerRemoveOpen() : lc::kindRemoveOpen(clsName(n.cls)))) { byPreparer = true; continue; }   // also a channel of any other role: the host's command asks for itself
            if (!c || !c->removeBit) return "track_class_not_removed_on_16(unidentified_track_or_channel_role)";
            if (apply && !(c->removeBit & lc::removeClasses())) return "track_class_removal_unconfirmed_on_live_host";
        }
        if (!folder) continue;
        if (n.folderExt != tr::FxOk) {
            if (gone) return "folder_links_unreadable";
            for (const uintptr_t linked : {tr::linkedTrack(i, false), tr::linkedTrack(i, true)}) if (linked && inRefs(removedRefs(), linked + ttp::kGeneric)) return "removal_reaches_another_Folder_forward_target";
            continue;
        }
        // 15 track-remove-any-operation.inc:201-206: a link may go only together with what it leads to
        if (gone && (n.groupTrack || n.stackMidi)) {
            if ((n.groupTrack && !inRefs(removedRefs(), n.groupTrack + ttp::kGeneric)) || (n.stackMidi && !inRefs(removedRefs(), n.stackMidi + ttp::kGeneric))) return "Folder_forward_target_outside_removal_set";
            if (n.stackMidi && !lc::stackOpen()) return "instrument_stack_needs_the_host_delete_command";
            if (n.groupTrack && !n.stackMidi && !ownedGroup297(i))
                return "folder_group_link_does_not_identify_a_direct_Group_child";
            byPreparer = true;   // the same command that already owns a stack's linked group
        }
        if (gone && (!links194.watch(static_cast<int>(i), false) || !links194.watch(static_cast<int>(i), true)))
            return "folder_links_unreadable";
        if (!gone && ((n.groupTrack && inRefs(removedRefs(), n.groupTrack + ttp::kGeneric)) || (n.stackMidi && inRefs(removedRefs(), n.stackMidi + ttp::kGeneric)))) return "removal_reaches_another_Folder_forward_target";
    }
    return nullptr;
}
static std::string& removalScope() { static std::string* p; if (!p) p = new std::string(); return *p; }   // 15 emitScope, written while the names are in the snapshot
static void keepScope() {
    removalScope() = "["; const tr::Snapshot& s = tr::snaps[1]; char text[224];
    for (unsigned i = 1; i < s.count; ++i) {
        const tr::TNode& n = tr::nodeAt(s, i); if (!inRefs(removedRefs(), n.obj + ttp::kGeneric)) continue;
        const bool known = n.cls >= 0 && n.kind != tr::Kind::Opaque, track = n.kind == tr::Kind::Track || opaqueTrack(n); uintptr_t cls = 0;
        const char* kind = !known ? "" : track ? ttp::kTrackClasses[n.cls].kind15 : ttp::kElementClasses[n.cls].kind15;   // unknown class: null, as 15
        if (known) cls = track ? ttp::kTrackClasses[n.cls].vt32 : ttp::kElementClasses[n.cls].vt32; else if (rdv(n.obj + ttp::kGeneric, cls)) cls = rc::imageClass(state.report.image, cls) != rc::AddressClass::OutsideImage ? cls - state.base : 0;
        snprintf(text, sizeof(text), "%s{\"event_ref\":\"%llx\",\"parent_ref\":\"%llx\",\"track\":%s,\"formal_track_compatible\":%s,\"class_rva\":\"%llx\",\"kind\":", removalScope().size() > 1 ? "," : "", static_cast<unsigned long long>(n.obj + ttp::kGeneric),
                 static_cast<unsigned long long>(tr::nodeAt(s, tr::parentIndex(n)).obj + ttp::kGeneric), jb(track), jb(n.kind == tr::Kind::Track), static_cast<unsigned long long>(cls));
        removalScope() += text; removalScope() += *kind ? std::string("\"") + kind + "\"" : "null"; removalScope() += ",\"name\":";
        if (!n.nameOk) { removalScope() += "null}"; continue; }
        removalScope() += '"';
        for (uint32_t k = 0; k < n.nameLen; ++k) { snprintf(text, sizeof(text), "\\u%04x", static_cast<unsigned>(tr::poolAt(s, n.nameAt + k))); removalScope() += text; }
        removalScope() += "\"}";
    }
    removalScope() += "]";
}
static std::vector<uintptr_t> selectedRefs(const Proj& p) { std::vector<uintptr_t> v; for (unsigned i = 1; i < p.count; ++i) if (isTrackNode(p.n[i]) && (p.n[i].flags & ttp::kSelectedBit)) v.push_back(p.n[i].obj + ttp::kGeneric); std::sort(v.begin(), v.end()); return v; }
static void removeRefuse(FILE* f, const char* why, const char* resolver = nullptr) {   // 15's refusal members, then the 16 ones
    fputs("\"Interpret_called\":false,\"selection_setter_called\":false,\"automatic_retry\":false,", f); refuse15(f, why, resolver);
}
// The mapped removable(primary,0) shared by MIDI, instrument and audio can be
// queried on a named special track ONLY when the very same sealed implementation
// is present in that track's own verified class at the very same slot. A class
// override stays internal to Cubase's existing command; never call an unknown getter.
static bool sharedRemovable297(const PNode& x, bool& available, bool& answer) {
    available = false;
    if (!isTrackNode(x) || !lc::specialRemove297(clsName(x.cls))) return true;
    const auto& cls = ttp::kTrackClasses[x.cls];
    const auto* common = fentry(kLifecycleTable, "s.MIDI.removable");
    if (!common) return lifeFail("track_removal_call_targets_or_body_pins_unqualified", "missing_shared_removable");
    calls::CallTarget row = *common;
    row.id = "s.known_track.shared_removable"; row.rttiClass = cls.rtti; row.vtableRva = cls.vt0;
    uintptr_t slot = 0;
    if (!rdv(state.base + row.vtableRva + row.slot * sizeof(uintptr_t), slot))
        return lifeFail("track_removal_call_targets_or_body_pins_unqualified", "unreadable_removable_slot");
    if (slot != state.base + row.targetRva) return true;
    const GateTable table{&row, 1, nullptr, 0};
    const uintptr_t t = ftarget(table, x.obj, row.id);
    if (!t) return lifeFail("track_removal_call_targets_or_body_pins_unqualified", "shared_removable_gate_refused");
    answer = reinterpret_cast<RemovableFn>(callAddress(t))(reinterpret_cast<void*>(x.obj), 0);
    wcall(); available = true;
    return true;
}
static void opRemoveTracks(FILE* f, const char* op, bool apply) {
    if (!needLevel(f, apply ? 12 : 2)) return;
    if (!lc::parseRemove(argsOf(op), dq(), apply) || dq().pid != GetCurrentProcessId()) return removeRefuse(f, "explicit_PID_root_Project_HWND_targets_plan_and_content_policy_required");
    DWORD owner = 0;
    if (dq().hwnd && (!GetWindowThreadProcessId(reinterpret_cast<HWND>(static_cast<uintptr_t>(dq().hwnd)), &owner) || owner != GetCurrentProcessId())) return removeRefuse(f, "Project_window_is_not_the_verified_command_recipient");
    if (lifeReceiptOpen()) return removeRefuse(f, "pending_receipt_requires_explicit_resolution");
    if (!lifeScope(f, dq().pid, dq().root, "expected_active_project_root_mismatch", "transport_unreadable")) return;
    if (!readTree(sBefore, ls.g.activeRoot)) return removeRefuse(f, sBefore.error);
    const auto before = removeNodes(sBefore);
    if (const char* why = track_remove_any_core::plan(before, dq().selected, dq().policy, removedRefs(), vanishable())) return removeRefuse(f, why);
    FolderLinks194 links194;
    if (const char* why = removeRefusal(apply, links194)) {
        if (neverRef) fprintf(f, "\"target_ref\":\"%llx\",\"read_only\":%s,", static_cast<unsigned long long>(neverRef), jb(!apply));
        return removeRefuse(f, why, neverRef ? nullptr : strstr(why, "_on_16") || strstr(why, "_needs_the_host") ? lc::kPreparerObservation : lc::kRemoveObservation);
    }
    const bool temporary = !dq().cleanup.wire.empty();
    if (temporary) {
        if (byPreparer || removedRefs() != dq().selected || !vanishable().empty())
            return removeRefuse(f, dq().cleanup.audio ? "temporary_cleanup_requires_one_audio_track_without_descendants"
                                                      : "temporary_cleanup_requires_one_instrument_track_without_descendants");
        if (const char* why = temporaryContents(sBefore, dq())) return removeRefuse(f, why);
    }
    keepScope(); parentsOf(sBefore); stagedRefs().clear();
    std::vector<int> nodes; std::vector<const LifeClass*> classes;
    for (uintptr_t id : dq().selected) {   // a target inside another target goes with it
        const int node = findNode(sBefore, id - ttp::kGeneric); bool inner = false;
        for (int a = pParent[node]; a > 0 && !inner; a = pParent[a]) inner = inRefs(dq().selected, sBefore.n[a].obj + ttp::kGeneric);
        if (!inner) { stagedRefs().push_back(id); nodes.push_back(node); classes.push_back(lifeOfTrack(sBefore.n[node].cls, sBefore.n[node].obj)); if (classes.back() && !classes.back()->removable) classes.back() = nullptr; }   // nullptr: the preparer asks the host itself
    }
    uint64_t token = boundToken312(sBefore) ^ (ls.h0.token * 1099511628211ull) ^ 0x414e595452454d56ull;   // 15's constants and target mix
    if (dq().policy != track_remove_any_core::Policy::RefuseContents) token ^= 0x4d49444950415254ull;
    if (dq().policy == track_remove_any_core::Policy::IncludeFolderContents) token ^= 0x464f4c4445524d49ull;
    for (uintptr_t id : dq().selected) { token ^= id; token *= 1099511628211ull; }
    for (unsigned char c : dq().cleanup.wire) { token ^= c; token *= 1099511628211ull; }
    token = links194.bind(token);
    if (apply && token != dq().token) return removeRefuse(f, "removal_preview_conflict_repreview_required");
    if (apply && lifeTake(ls.t) && ls.h0.busy) return removeRefuse(f, "clean_supported_history_required", "a take holds the history group open: delete after it, as in 15. The preview is served");
    if (const char* busy = lifeBusy(ls.t, ls.h0)) return busy15(f, busy);
    bool gated = false;
    auto gates = [&] {
        NativeRegionCacheScope regions;
        gated = !apply || (fbodies(kStructureTable) && wbodiesOf(3));
        if (apply && byPreparer) gated = gated && lifeFixed("f.prep.ctor") && lifeFixed("f.prep.commit") && lifeFixed("f.prep.dtor") && twImageGate(*fentry(kLifecycleTable, "s.prep.remove"));
        for (size_t i = 0; i < nodes.size(); ++i) gated = gated && (!classes[i] || fgate(kLifecycleTable, sBefore.n[nodes[i]].obj, classes[i]->removable, true));
    };
    if (!H16_GUARD(gates, "host16_track_lifecycle_remove_gates") || !gated) return gateRefusal(f, "track_removal_call_targets_or_body_pins_unqualified");
    if (apply) if (const char* gate = editGateRefusal()) return removeRefuse(f, gate, gateResolver(gate));
    lifeStart();
    std::vector<uintptr_t> confirmed297, delegated297; uintptr_t fixedByHost = 0;   // the host says this one may not be removed (input / output channels)
    // The aggregate removes without asking, 15's command asks for itself: so every target is asked here and must say yes. That yes means "may go" was
    // seen live on ordinary tracks (W2b c-01, 2026-12-23). Input and output channels never come this far (removeRefusal).
    auto may = [&](int node, const char* row, bool& answer) {
        const uintptr_t obj = sBefore.n[node].obj, t = ftarget(kLifecycleTable, obj, row); if (!t) return lifeFail("track_removal_call_targets_or_body_pins_unqualified", "removable_gate_refused");
        answer = reinterpret_cast<RemovableFn>(callAddress(t))(reinterpret_cast<void*>(obj), 0); wcall();   // 0 only: 1 takes the host's product query
        return true;
    };
    auto ask = [&] {
        NativeRegionCacheScope regions;
        bool answer = false;
        for (size_t i = 0; i < nodes.size() && !lr.error && !fixedByHost; ++i) {
            const PNode& x = sBefore.n[nodes[i]];
            if (classes[i]) {
                if (!may(nodes[i], classes[i]->removable, answer)) break;
            } else {
                bool available = false;
                if (!sharedRemovable297(x, available, answer)) break;
                if (!available) { delegated297.push_back(x.obj + ttp::kGeneric); continue; }
            }
            if (!answer) fixedByHost = x.obj + ttp::kGeneric;
            else confirmed297.push_back(x.obj + ttp::kGeneric);
        }
    };
    if (!H16_GUARD(ask, "host16_track_lifecycle_removable")) return lifeFault(f, "w12_remove");
    auto eligibility297 = [&] {
        fputs(",\"removable_confirmed_refs\":", f); emitRefList(f, confirmed297);
        fputs(",\"removable_deferred_refs\":", f); emitRefList(f, delegated297);
    };
    if (fixedByHost) lifeFail("track_not_removable_in_Cubase", "the host's own check answers no for one target");
    if (!apply) {
        wuse();
        if (lr.error) {
            ++ws.refusals; fputs("\"ok\":false,\"read_only\":true,\"Interpret_called\":false,\"selection_setter_called\":false,\"automatic_retry\":false,\"submitted\":false,\"error\":", f); js(f, lr.error);
            fprintf(f, ",\"target_ref\":\"%llx\"", static_cast<unsigned long long>(fixedByHost)); lifeTail(f); fputs(",\"project_touched\":false}", f); return;
        }
        temporaryEvidence(f, false);
        fprintf(f, "\"ok\":true,\"read_only\":true,\"Interpret_called\":false,\"selection_setter_called\":false,\"plan_token\":\"%016llx\",\"content_policy\":\"%s\",\"target_refs\":", static_cast<unsigned long long>(token), lc::policyName(dq().policy));
        emitRefList(f, dq().selected); fputs(",\"removal_scope\":", f); fputs(removalScope().c_str(), f); fputs(",\"vanishable_container_refs\":", f); emitRefList(f, vanishable());
        fputs(",\"current_selected_track_refs\":", f); emitRefList(f, selectedRefs(sBefore));
        fprintf(f, ",\"undo_entry\":\"%llx\",\"redo_entry\":\"%llx\",\"Project_receiver_verified\":null,\"native_confirmation_policy\":\"none_no_command_is_run\",\"removal_route\":\"%s\",\"removable_in_Cubase\":%s,\"removable_answer\":\"%s\",\"linked_copies_checked\":%s",
                static_cast<unsigned long long>(ls.h0.top.entry), static_cast<unsigned long long>(ls.h0.redo.entry), byPreparer ? "host_command_preparer" : "edit_aggregate", delegated297.empty() ? "true" : "null", delegated297.empty() ? "each_target_said_yes" :
                confirmed297.empty() ? "asked_by_the_host_command_itself" : "partly_deferred_to_host_command", jb(false));   // no after-state in a preview
        eligibility297();
        lifeTail(f); fputs(",\"project_touched\":false,\"host_verified_on_build\":false}", f); return;
    }
    auto stage = [&] {
        NativeRegionCacheScope regions;
        for (int node : nodes) if (!lr.error && !byPreparer) lifeContext(sBefore.n[node].parentObj);
        if (lr.error || !(byPreparer ? lifePreparer() : lifeAggregate())) return;
        for (int node : nodes) {
            const PNode& x = sBefore.n[node]; uintptr_t list = 0, parentList = 1;
            if (!rdv(x.obj + ttp::kOwner, list) || !rdv(x.parentObj + ttp::kContainer, parentList) || !list || list != parentList) { lifeFail("fresh_Project_tree_music_selection_history_or_route_changed", "a target left its track list before its removal was queued"); return; }
            if (byPreparer) {   // the host command for one track: it asks for itself whether the track may go, and takes linked copies along
                const uintptr_t t = ftarget(kLifecycleTable, prep.at(), "s.prep.remove"); if (!t) { lifeFail("host_command_preparer_unavailable", "preparer_gate_refused"); return; }
                reinterpret_cast<void (*)(void*, void*)>(callAddress(t))(prep.raw, reinterpret_cast<void*>(x.obj)); wcall();
                // A nonempty preparer does not prove it accepted each later target.
                // Only the post-command snapshot can answer this per object.
                if (!preparerHolds()) { lifeFail("track_not_removable_in_Cubase", "the host's command queued nothing for the first target; released without a commit"); return; }
                continue;
            }
            lr.last = reinterpret_cast<AddRemoveFn>(callAddress(lr.tRemove))(reinterpret_cast<void*>(lr.agg), reinterpret_cast<void*>(lifeContext(x.parentObj)), reinterpret_cast<void*>(x.obj + ttp::kGeneric)); wcall();
            if (lr.last) { lifeFail("host_remove_rejected", "the aggregate refused one target; released without Submit"); return; }
        }
    };
    if (!lr.error && !H16_GUARD(stage, "host16_track_lifecycle_remove_stage")) return lifeFault(f, "w12_remove");
    if (!lr.error && !lifeStill()) lifeFail("fresh_Project_tree_music_selection_history_or_route_changed", "the project, its history or the user's state moved before Submit");
    if (!lr.error && !links194.held()) lifeFail("folder_link_changed_before_submit", "the link used by this removal changed");
    // lifeStill has just double-read the complete tree. Reuse that projection and
    // check non-tree contents again after the host staged removal, before Submit.
    if (!lr.error && temporary) {
        if (const char* why = temporaryContents(pNow, dq())) lifeFail(why, "temporary_track_changed_before_submit");
    }
    static wchar_t label[96]; swprintf_s(label, L"Codex16 remove tracks %lu %llu", GetCurrentProcessId(), requestIdNow);
    if (!lifeSubmit(label)) return lifeFault(f, "w12_remove");
    wuse();
    if (!lr.submitted) {
        ++ws.refusals;
        fputs("\"ok\":false,\"Interpret_called\":false,\"selection_setter_called\":false,\"automatic_retry\":false,\"submitted\":false,\"submit_count\":0,\"error\":", f); js(f, lr.error); fputs(",\"detail\":", f); js(f, lr.why);
        if (fixedByHost) fprintf(f, ",\"target_ref\":\"%llx\"", static_cast<unsigned long long>(fixedByHost));
        eligibility297();
        fprintf(f, ",\"host_result\":%d,\"nothing_reached_the_history\":true,\"gate\":", lr.last); emitGateLog(f, true); lifeTail(f); fputs(",\"project_touched\":false}", f); return;
    }
    const bool sameRoot297 = freshProject(ls.g.activeRoot, ws.scopeEpoch);
    const bool captured = sameRoot297 && readTree(sAfter, ls.g.activeRoot);
    std::vector<uintptr_t> remaining297, partialGone297;
    std::vector<uintptr_t> vanished, copies; bool structural = captured;   // read back: the targets and what was in them are gone, and which automatic folders went too
    if (captured) {
        std::unordered_set<uintptr_t> now; for (unsigned i = 0; i < sAfter.count; ++i) now.insert(sAfter.n[i].obj + ttp::kGeneric);
        for (uintptr_t id : removedRefs()) if (now.count(id)) remaining297.push_back(id);
        if (!remaining297.empty()) {
            structural = false;
            for (uintptr_t id : removedRefs()) if (!now.count(id)) partialGone297.push_back(id);
        }
        for (uintptr_t id : vanishable()) if (!now.count(id)) vanished.push_back(id);
        if (temporary && !temporarySurvivors(sBefore, dq().selected.front(), now, copies)) structural = false;
        if (byPreparer) for (unsigned i = 1; i < sBefore.count; ++i) { const uintptr_t id = sBefore.n[i].obj + ttp::kGeneric; if (isTrackNode(sBefore.n[i]) && !now.count(id) && !inRefs(removedRefs(), id) && !inRefs(vanished, id)) copies.push_back(id); }   // what the host took along
    }
    const bool hOk = lifeAfter(), history = hOk && oneNewStep(ls.h0, ls.h1) && fullLabel(ls.h1.top) && sameLabel(ls.h1.top, label), ok = structural && history;
    fold16::confirmSubmit222(ls.h0, ls.h1, label, ok);
    if (ok) { noteOwned(ls.h1); ++scount.verified; }
    temporaryEvidence(f, true);
    fprintf(f, "\"ok\":%s,\"submitted\":true,\"submit_count\":1,\"removal_route\":\"%s\",\"Interpret_called\":false,\"single_native_action\":true,\"selection_setter_called\":false,\"exact_target_selection_verified\":null,\"effect_verified\":%s,"
               "\"structural_removal_verified\":%s,\"survivor_tree_exact\":null,\"survivor_music_audio_mutes_exact\":null,\"survivor_Folder_links_exact\":null,\"one_new_history_top_state1\":%s,\"undo_entry_before\":\"%llx\",\"redo_entry_before\":\"%llx\"",
            jb(ok), byPreparer ? "host_command_preparer" : "edit_aggregate", jb(ok), jb(structural), jb(history), static_cast<unsigned long long>(ls.h0.top.entry), static_cast<unsigned long long>(ls.h0.redo.entry));
    fputs(",\"CanInterpret_raw\":null,\"Interpret_raw\":null,\"non_generic_children_before\":null,\"non_generic_children_after\":null", f);   // 15 members of its command route and its counter; not observed here
    if (hOk) fprintf(f, ",\"undo_entry_after\":\"%llx\",\"redo_entry_after\":\"%llx\"", static_cast<unsigned long long>(ls.h1.top.entry), static_cast<unsigned long long>(ls.h1.redo.entry)); else fputs(",\"undo_entry_after\":null,\"redo_entry_after\":null", f);
    fprintf(f, ",\"receipt_id\":\"0\",\"pending_receipt\":false,\"content_policy\":\"%s\",\"removed_refs\":", lc::policyName(dq().policy));
    // removal_scope describes intent; absent/present evidence is confined to
    // that scope. Never claim the origin of changes observed in the same turn.
    auto observed297 = [&](const std::vector<uintptr_t>& ids) { if (captured) emitRefList(f, ids); else fputs("null", f); };
    observed297(remaining297.empty() ? removedRefs() : partialGone297);
    fputs(",\"remaining_refs\":", f); observed297(remaining297);
    fputs(",\"removal_observation\":", f); js(f, !captured ? "unavailable" : remaining297.empty() ? "all_absent" :
            partialGone297.empty() ? "all_present" : "partial");
    fputs(",\"removal_scope\":", f); fputs(removalScope().c_str(), f); fputs(",\"vanished_container_refs\":", f); observed297(vanished);
    fputs(",\"ancestor_Folder_summaries_relaxed\":[],\"after_selected_track_refs\":", f); if (captured) emitRefList(f, selectedRefs(sAfter)); else fputs("null", f);
    fprintf(f, ",\"native_confirmation\":null,\"linked_copies_checked\":%s,\"linked_copies_removed_refs\":", jb(captured && (byPreparer || temporary))); observed297(copies); if (byPreparer) fprintf(f, ",\"host_commit_returned\":%s", jb(lr.committed)); fputs(",\"after_frame_error\":", f); js(f, captured ? nullptr : !sameRoot297 ? "active_project_changed" : sAfter.error ? sAfter.error : "after_snapshot_unavailable");
    eligibility297();
    fputs(",\"undo_route_16\":\"Edit|Undo command (host native)\",\"undo_label\":", f); jw(f, label);
    if (!ok) fputs(",\"do_not_replay\":true", f);
    fputs(",\"automatic_retry\":false,\"error\":", f);
    js(f, ok ? nullptr : !captured ? "after_snapshot_unavailable_reread_no_replay" : !history ? "history_top_not_one_new_entry_reread_no_replay" : "removal_effect_unverified_reread_no_replay");
    lifeTail(f); fprintf(f, ",\"result_unknown\":%s,\"project_touched\":true,\"saved\":false,\"host_verified_on_build\":false}", jb(!ok));
}

// ── O1: what a track's channel state looks like in memory (nothing is interpreted, nothing is called) ──
static void opCreationState(FILE* f, const char* op) {
    static MoveRequest q;   // the scope and track_refs grammar of the track moves
    if (!parseMove(argsOf(op), q, false) || q.before) return refuse15(f, "scope_and_track_refs_required");
    if (!lifeScope(f, q.pid, q.root, "expected_active_project_root_mismatch", nullptr)) return;
    if (!readTree(pNow, ls.g.activeRoot)) return refuse15(f, pNow.error);
    for (unsigned i = 0; i < q.n; ++i) { const int n = findNode(pNow, q.refs[i] - ttp::kGeneric); if (n < 1 || !isTrackNode(pNow.n[n])) return refuse15(f, "track_ref_not_a_track_of_this_project"); }
    fputs("\"ok\":true,\"read_only\":true,\"host_calls_this_request\":0,\"tracks\":[", f);
    auto words = [&](const char* name, uintptr_t at, unsigned bytes) {   // qwords; an image address is given as "+rva"
        fprintf(f, ",\"%s\":{", name); bool comma = false;
        for (unsigned o = 0; o < bytes; o += 8) {
            uint64_t v = 0; if (!at || !rdv(at + o, v) || !v) continue;
            const bool image = rc::imageClass(state.report.image, static_cast<uintptr_t>(v)) != rc::AddressClass::OutsideImage;
            fprintf(f, "%s\"%x\":\"%s%llx\"", comma ? "," : "", o, image ? "+" : "", static_cast<unsigned long long>(image ? v - state.base : v)); comma = true;
        }
        fputc('}', f);
    };
    for (unsigned i = 0; i < q.n; ++i) {
        const uintptr_t obj = q.refs[i] - ttp::kGeneric; uintptr_t data = 0, attributes = 0, channel = 0;
        rdv(obj + ttp::kData, data); if (data) { rdv(data + 0xc0, attributes); rdv(data + 0xc8, channel); }
        fprintf(f, "%s{\"track_ref\":\"%llx\",\"class\":", i ? "," : "", static_cast<unsigned long long>(q.refs[i])); js(f, clsName(pNow.n[findNode(pNow, obj)].cls));
        auto dump = [&] { NativeRegionCacheScope regions; words("track_1a0", obj + 0x1a0, 0x60); words("state", data, 0x100); words("state_c0", attributes, 0x40); words("state_c8", channel, 0x40); words("state_c8_1580", channel ? channel + 0x1580 : 0, 0x40); };
        if (!H16_GUARD(dump, "host16_track_creation_state")) fputs(",\"read_fault\":true", f);
        fputc('}', f);
    }
    fputs("],\"what_to_compare\":\"one mono and one stereo audio track, one Group, one FX: the values that differ exactly by speaker choice and by kind\",\"project_touched\":false}", f);
}
