// R18-G (2026-12-22): the headless render-in-place rung (W13) of the 16 write ladder. Built and offline-tested; NOT
// host-verified. Included by host16/host16_project.inc inside namespace host16_read_chain::wr::pr, after the export rung
// (it uses that rung's product read) and before the ladder integration.
//
// Operations (the 15 ids, the 15 grammar of p0_rip_headless_wire.hpp verbatim, the 15 reply members + 16 members):
//   W13  start_render_in_place:expected_pid=..:expected_root=..:source_track_ref=..:render_type=dry|channel_settings|
//       complete_signal_path|complete_signal_path_master_fx:events=separate:sample_format=32f:mute_source_events=0|1:
//       output_dir_hex=<utf8 hex>:range=full_source
//       = the 15 p0_rip_headless chain on 16 (addresses: host16_project_profile.hpp, rows p.rip.*, generated from the exe FILE):
//         eligible(track) -> default format == 5 -> detached RenderOptions -> source prep over the track events / Parts
//         -> flags (re-import results, mute sources) and render type, read back -> output folder (FNPath, directory kind), read
//         back -> submit(label, options): ONE entry "Embedded Render Service" in the project history -> destructors.
//       Verified by memory and disk, never by the return value alone: the new top entry (applied, the stock label, no redo),
//       new MAudioTrackEvent tracks, the source track kept, new 32-bit float WAV files in the output directory.
//       An entry that is ours but fails a check is undone at once (failure_recovery).
//       Single use: a start that made any host call consumes the W13 grant.
//   W5  undo_render_in_place:expected_pid=..:expected_root=..:receipt=<dec>    exactly one Edit|Undo (the W2 command channel; 15
//       calls history slot 5) and only while the owned entry is the top one. The WAV files and the Pool clips stay (as on 15).
//   any level (memory + disk reads, no host call): retain_render_in_place, reconcile_render_in_place.
// While the session has a sandbox (trial ladder) the bound project file lies strictly inside it and the output directory is the
// sandbox or a directory in it, both by FINAL path. Without one: any project and any existing local folder, as 15.
// Lifetimes: the bridge keeps no host object. The event pointers are only used inside the request (the host's group builder takes
// its own references: event slot 1 at 0x1ac0253); the receipt holds addresses as identity tokens, compared, never dereferenced.
// A pending receipt blocks the next start as on 15, except when it can no longer be resolved by anyone (its project closed, or
// its entry in neither history chain): then the start releases it and says so (previous_receipt_released).
namespace rip {
namespace rw = p0_rip_headless_wire;

struct Row { uintptr_t ref; uintptr_t obj; std::wstring name; const char* type; };
struct File { std::wstring path; ex::Product facts; };
struct Receipt {   // heap object behind a constant-initialized pointer (inert-path gate: nothing constructed at load)
    unsigned long long id = 0; uintptr_t root = 0, history = 0, entry = 0, previousEntry = 0, sourceTrack = 0;
    std::vector<uintptr_t> productTracks; std::vector<File> files;
    uint64_t owner446 = 0;   // the render request, never the retain request
    uintptr_t node = 0, previousNode = 0; bool undoSubmitted = false;   // as 15: project, history and entry identify it; it survives another project in front and a Save as
};
static Receipt* pending = nullptr;
// Only pending is a write obligation. The latest retained result has no
// hold on the project, the history, the next render or a batch.
static Receipt* retained446 = nullptr;
static unsigned long long nextReceipt = 1;
static void release() { delete pending; pending = nullptr; }

// ── the project's tracks (the R14-B tree walk: two guarded, compared snapshots; memory only) ──
static bool trackRows(uintptr_t root, std::vector<Row>& rows, const char*& why, uintptr_t source = 0, std::vector<uintptr_t>* events = nullptr, double* length = nullptr) {
    rows.clear(); why = nullptr;
    const char* error = nullptr; bool stable = false;
    auto body = [&] {
        NativeRegionCacheScope regions;
        QueryPerformanceFrequency(&mr::freq); QueryPerformanceCounter(&mr::t0);
        tr::verdictCount = 0; tr::identityMismatch = false; tr::identityWhy = nullptr; tr::fstringGated = false;
        if (!tr::pinsOk()) { error = tr::pinFailure; tr::identityMismatch = true; tr::identityWhy = tr::pinFailure; return; }
        for (auto& s : tr::snaps) if (!tr::walk(s, root - cg::kRootInPrimary)) { error = s.error; return; }
        stable = tr::sameSnapshot(tr::snaps[0], tr::snaps[1]);
    };
    if (!H16_GUARD(body, "host16_project_rip_tracks")) { why = "read_chain_guarded_read_fault"; return false; }
    if (tr::identityMismatch) { why = tr::identityWhy ? tr::identityWhy : "tracks_read_identity_mismatch"; latch("w13_tracks", why); return false; }
    if (error) { why = error; return false; }
    if (!stable) { why = "track_hierarchy_changed"; return false; }
    for (unsigned i = 0; i < tr::S().count && i < tr::kMaxNodes; ++i) {
        const tr::TNode& n = tr::nodeAt(tr::S(), i);
        if (n.kind == tr::Kind::Track) {
            Row r{static_cast<uintptr_t>(tr::ref(n)), n.obj, std::wstring(), tr::shortClass(n)};
            if (n.nameOk) for (unsigned k = 0; k < n.nameLen; ++k) r.name += tr::poolAt(tr::S(), n.nameAt + k);
            if (r.ref == source && n.childrenWhy) { why = "source_track_events_not_enumerated"; return false; }
            rows.push_back(std::move(r));
        } else if (events && n.kind == tr::Kind::Element && tr::parentRef(n) == source) {
            const auto elem = tr::tp::kElementClasses[n.cls].elem;
            const auto& parent=tr::nodeAt(tr::S(),tr::parentIndex(n));
            if (parent.kind!=tr::Kind::Track) continue;
            const char* role455=tr::shortClass(parent);
            if (!role455) continue;
            if (!strcmp(role455,"MAudioTrackEvent")) {
                if (elem != tr::tp::Elem::AudioEvent && elem != tr::tp::Elem::AudioPart) continue;
            } else {
                if (strcmp(role455,"MInstrumentTrackEvent") && strcmp(role455,"MMidiTrackEvent")) continue;
                if (elem!=tr::tp::Elem::MidiPart) continue;
                if (!mr::isPartEvent(n.obj)) { why="render_source_midi_part_changed"; return false; }
            }
            events->push_back(n.obj);
            if (length && n.geometry && std::isfinite(n.g[1]) && n.g[1] > 0) *length += n.g[1];
        }
    }
    return true;
}
static const Row* findRow(const std::vector<Row>& rows, uintptr_t ref) { for (const auto& r : rows) if (r.ref == ref) return &r; return nullptr; }
static bool sameRows(const std::vector<Row>& a, const std::vector<Row>& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) if (a[i].ref != b[i].ref || a[i].name != b[i].name || strcmp(a[i].type, b[i].type)) return false;
    return true;
}

// ── the history entry (label and state read from the GAction itself) ──
static bool ours(const Entry& e, uint32_t stateValue) { return e.entry && e.classOk && e.stateValue == stateValue && sameLabel(e, pf::kRipHistoryLabel); }
static bool owned(const Receipt& r, uintptr_t root, const History& h, bool applied) {
    if (root != r.root || h.root != root || !h.ok || !h.countsComplete || h.history != r.history || h.busy) return false;
    if (applied) return h.top.node == r.node && h.olderNode == r.previousNode && h.top.entry == r.entry && ours(h.top, pf::kEntryApplied);
    return h.top.node == r.previousNode && h.redo.node == r.node && h.top.entry == r.previousEntry && h.redo.entry == r.entry && ours(h.redo, pf::kEntryUndone);
}
static bool entryInHistory(const History& h, uintptr_t entry) {   // along both chains from the current node (h.countsComplete: no cycle); unreadable = true (not proven gone)
    for (const uint32_t link : {wf::kNodeOlder, wf::kNodeNewer}) {
        unsigned n = 0;
        for (uintptr_t at = h.top.node; at; ++n) {
            uintptr_t e = 0, next = 0;
            if (n >= kMaxHistoryNodes || !isNode(at) || !rdv(at + wf::kNodeEntry, e) || !rdv(at + link, next)) return true;
            if (e == entry) return true;
            at = next;
        }
    }
    return false;
}
// Why the pending receipt can no longer be resolved by retain / undo (nullptr: it still can, or that is not proven).
static const char* staleReceipt(const Registry& g, const History& h) {
    bool open = false;
    for (int i = 0; i < g.count && i < static_cast<int>(kMaxOpenProjects); ++i) open = open || g.projects[i].root == pending->root;
    if (!open || (pending->root == g.activeRoot && pending->history != h.history)) return "its_project_is_closed";
    if (pending->root != g.activeRoot || !h.countsComplete) return nullptr;
    bool found = true;
    auto body = [&] { NativeRegionCacheScope regions; found = entryInHistory(h, pending->entry); };
    if (!H16_GUARD(body, "host16_project_rip_entry_search")) return nullptr;
    return !found ? "its_history_entry_no_longer_exists" : nullptr;
}

// The session sandbox binds the output folder and the project as long as one is given (trial ladder: the W13 raise asks for it). Without one:
// any folder and any project, as 15.
static const char* outputFolder(const std::wstring& requested, std::wstring& dir) { return hasFileRoot() ? fs::existingDirectoryInSandbox(sandbox(), requested, dir) : fs::existingDirectory(requested, dir); }
static const char* projectRefusal(uintptr_t root) {
    static Doc d; std::wstring path; if (!hasFileRoot()) return nullptr;
    return guardedDoc(root, d) ? fs::existingFileInSandbox(sandbox(), d.path, path) : d.why ? d.why : "document_unreadable";
}

// Exactly one Edit|Undo of our own top entry, with readback. Nothing is sent unless the entry on top is that entry.
struct Undo { bool called = false, returned = false, moved = false, fault = false; unsigned calls = 0; const char* why = nullptr; };
struct UndoScope { const Receipt* receipt; uint64_t frame; };
static bool renderUndoCurrent(uintptr_t root, const void* context) {
    const auto& check = *static_cast<const UndoScope*>(context);
    const Receipt& r = *check.receipt;
    return root == r.root && granted(pc::kTransportRung) && freshProject(root, ws.scopeEpoch) &&
           !projectRefusal(root) && treeStillCurrent(root, &check.frame);
}
// At entry the caller has just captured a complete live tree and the applicable
// product/source track set. Keep that projection through command enablement.
static Undo undoEntry(Receipt& r, uint64_t treeToken, bool retained=false) {
    Undo u;
    static History h, after; static Cmd c; static CmdRun sent;
    rc::resetInPlace(sent);
    static TransportMemory t;   // not read: 15 undoes whatever the transport does
    // A posted command can still run after we inspect the stack.
    if (r.undoSubmitted) { u.why = "render_undo_already_submitted"; return u; }
    if (!granted(pc::kTransportRung) || !freshProject(r.root, ws.scopeEpoch) || !guardedHistory(h, r.root) || !owned(r, r.root, h, true)) {
        u.why = "render_entry_not_on_top"; return u;
    }
    if ((u.why = projectRefusal(r.root)) || (u.why = userBusy(nullptr, &h, Take::Refuse /* idle history: 15 p0_rip_headless_native.inc:464 */))) return u;
    bool gated = false;
    const UndoScope before{&r, treeToken};
    const CommandSubject document{renderUndoCurrent, &before, "render_document_or_tracks_changed_before_undo"};
    // Same one-shot owner as a registered project undo. The command service
    // spends it only after isEnabled, the product tree and the live history
    // have all been checked, immediately before calling Edit|Undo.
    const fold16::Registered identity446{&h,r.entry,r.owner446};
    const CommandCommit spend446{fold16::spendStep,&identity446,"render_owner_no_longer_current"};
    auto body = [&] { NativeRegionCacheScope regions; gated = commandService(c); if (gated) runCommand(c, "Edit", "Undo", sent, r.root, &h, nullptr, nullptr, &document, retained ? &spend446 : nullptr); };
    const bool guarded = H16_GUARD(body, "host16_project_rip_undo");
    u.calls = sent.calls; ps.hostCalls += sent.calls; u.called = sent.attempted; u.returned = sent.executed;
    if (sent.attempted) r.undoSubmitted = true;
    if (!guarded) {
        u.fault = true; u.why = "read_chain_guarded_fault_during_host_call";
        state.hostFault = true; latch("w13_rip_undo", u.why); wdrop("host_fault");
        return u;
    }
    if (!gated) { u.why = c.why ? c.why : "command_service_unavailable"; if (strstr(u.why, "mismatch")) latch("w13_rip_undo", u.why); return u; }
    if (!sent.executed) u.why = sent.why;
    u.moved = sent.executed && readSubmittedHistory(pc::kTransportRung, t, h, after, Take::Refuse /* idle history: 15 p0_rip_headless_native.inc:464 */) && confirmMove(sent, h, after, true, false) &&
        owned(r, r.root, after, false);   // never infer a move from the native return alone
    if (retained && u.moved) fold16::witnessedStep(h,after,true);
    if (u.moved) ++ps.ripUndone; else if (!u.why) u.why = "history_not_back_at_the_previous_entry";
    return u;
}

// ── files ──
static bool wavNames(const std::wstring& dir, std::vector<std::wstring>& names) {
    names.clear();
    WIN32_FIND_DATAW d{};
    HANDLE h = FindFirstFileW((dir + L"\\*.wav").c_str(), &d);
    if (h == INVALID_HANDLE_VALUE) return GetLastError() == ERROR_FILE_NOT_FOUND;
    bool more = true;
    for (; more && names.size() < 65536; more = FindNextFileW(h, &d) != FALSE) if (!(d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) names.emplace_back(d.cFileName);
    FindClose(h);
    return !more;
}
static bool isFloatWave(const ex::Product& p) { return p.readable && !p.wave.error && p.wave.floatSamples && p.wave.bits == 32 && p.wave.frames > 0; }
static void emitFiles(FILE* f, const std::vector<File>& files, bool reread) {
    fputs(",\"product_files\":[", f);
    for (size_t i = 0; i < files.size(); ++i) {
        fputs(i ? ",{\"path\":" : "{\"path\":", f); jpath(f, files[i].path);
        if (reread) { static ex::Product now; ex::readProduct(files[i].path.c_str(), now); ex::emitProduct(f, "wav", now); }
        else ex::emitProduct(f, "wav", files[i].facts);
        fputc('}', f);
    }
    fputc(']', f);
}
static void emitTracks(FILE* f, const std::vector<Row>& rows, const std::vector<uintptr_t>& refs) {
    fputs(",\"product_tracks\":[", f);
    bool comma = false;
    for (const uintptr_t ref : refs)
        if (const Row* r = findRow(rows, ref)) {
            fprintf(f, "%s{\"track_ref\":\"%llx\",\"type\":", comma ? "," : "", static_cast<unsigned long long>(ref)); js(f, r->type);
            fputs(",\"name\":", f); jw(f, r->name.c_str()); fputc('}', f); comma = true;
        }
    fputc(']', f);
}
static void emitRipRedLine(FILE* f) {   // recorded, never a gate
    fputs(",\"red_line\":{\"bridge_calls_or_reads_it\":false,\"host_targets_that_reach_it_inside_the_host\":[", f);
    bool comma = false;
    for (const auto& x : pp::kProjectRedReach) if (x.reaches16 && !strncmp(x.id, "p.rip.", 6)) { if (comma) fputc(',', f); comma = true; js(f, x.id); }
    fputs("],\"fifteen_twins_reach_too\":true,\"gated\":false}", f);
}
static void tailMembers(FILE* f, unsigned calls, bool consumed, bool touched) {
    fprintf(f, ",\"host_calls_this_request\":%u,\"write_level_consumed\":%s,", calls, jb(consumed)); emitLevelMembers(f);
    fputs(",\"gate\":", f); emitGateLog(f, true);
    fprintf(f, ",\"project_touched\":%s,\"host_verified_on_build\":false}", jb(touched));
}

// ── start_render_in_place (W13) ──
// 15 :396-401: the same history, idle, the same undo and redo top. The transport is not looked at.
static bool sameTops(const History& h) {
    static History now;
    return guardedHistory(now, h.root) && now.ok && !now.busy && now.history == h.history && now.top.entry == h.top.entry && now.redo.entry == h.redo.entry;
}
static bool historyNow(uintptr_t root, History& now) { rc::resetInPlace(now); return freshProject(root, ws.scopeEpoch) && guardedHistory(now, root); }   // after a submit: read, whatever the user is doing
struct Prepared { const std::vector<uintptr_t>* events; uintptr_t track, root; const History* history; const TransportMemory* play; const std::wstring* dir; const rw::Request* req; };
struct Run {
    unsigned calls; const char* why; bool imageDiffers, optionsMade, optionsDestroyed, labelMade, labelDestroyed, submitted, native;
    std::vector<std::wstring>* filesBefore; bool listed;
};
static Run run;
static unsigned char* options = nullptr;   // private heap memory, 16-aligned, allocated once and kept (the live object gate refuses an object inside a module image)
alignas(16) static unsigned char label[pf::kRipLabelBytes];
static uintptr_t fixedAddress(const char* id) { return state.base + pfixedRow(id)->rva; }   // (every id used is checked by imageReady first)
// Every row this rung uses, against the live image, before the first host call.
static bool imageReady(const char*& why) {
    for (size_t i = 0; i < pp::kProjectTargetCount; ++i) {
        const auto& e = pp::kProjectTargets[i];
        if (pp::kProjectTargetRung[i] != pc::kRenderRung && strcmp(e.id, "p.file.release[FNPath]")) continue;
        ++gateLog.checked;
        const auto g = cg::check(state.report.image, state.base, 0, &e, true, Reader{}, state.base + e.vtableRva);
        if (!g.ok) { if (!gateLog.id) { gateLog.id = e.id; gateLog.why = g.why; } why = "render_in_place_call_gate_refused"; return false; }
    }
    const bool ok = pbodiesOf(pc::kRenderRung);   // includes shared FFile gates
    if (!ok) why = "render_in_place_body_pin_mismatch";
    return ok;
}
static bool sourceGroupComplete(uintptr_t o, size_t events) {   // the prepared source list: one track group holding every event
    uintptr_t groups = 0, sentinel = 0, node = 0, group = 0, begin = 0, end = 0;
    if (!rdv(o + pf::kRipGroupCount, groups) || groups != 1) { run.why = "render_source_track_group_not_resolved"; return false; }
    if (!rdv(o + pf::kRipGroupList, sentinel) || !sentinel || !rdv(sentinel, node) || !node || node == sentinel || !rdv(node + pf::kRipNodeGroup, group) || !group ||
        !rdv(group + pf::kRipGroupEvents, begin) || !begin || !rdv(group + pf::kRipGroupEventsEnd, end) || end < begin || end - begin != events * sizeof(void*)) {
        run.why = "render_source_event_group_incomplete"; return false;
    }
    return true;
}
static bool folderIs(uintptr_t file, const std::wstring& dir) {   // a directory-kind FFile whose path is dir (15 checkPath)
    uint16_t kind = 0; std::wstring path; const char* why = nullptr;
    if (!rdv(file + pf::kFileKind, kind) || kind != 1 || !readFilePath(file, path, why)) return false;
    while (path.size() > 3 && path.back() == L'\\') path.pop_back();
    return lw::samePathInsensitive(path, dir);
}
static bool setFolder(uintptr_t o, uintptr_t tModel, const std::wstring& dir) {
    using Ref = uint32_t (*)(void*);
    const uintptr_t m = reinterpret_cast<uintptr_t>(reinterpret_cast<void* (*)(void*)>(callAddress(tModel))(reinterpret_cast<void*>(o))); pcall(run.calls);
    const uintptr_t tSet = ptarget(m, "p.rip.path.set"), tGet = ptarget(m, "p.rip.path.get");
    if (!tSet || !tGet) return false;
    void* storage = reinterpret_cast<void* (*)(size_t)>(callAddress(fixedAddress("p.alloc.operatorNew")))(pf::kFileSize); pcall(run.calls);
    if (!storage) return false;
    void* file = reinterpret_cast<void* (*)(void*, const wchar_t*, int)>(callAddress(fixedAddress("p.file.ctor")))(storage, (dir + L"\\").c_str(), 1); pcall(run.calls);
    const uintptr_t folder = reinterpret_cast<uintptr_t>(storage);
    auto ownFolder = [&]() -> uintptr_t {
        uintptr_t vt16 = 0; uint16_t kind = 0; int32_t refs = 0;
        const bool role = file == storage && rdv(folder + 0x10, vt16) && vt16 == state.base + pf::kFNPath16VtRva &&
                          rdv(folder + pf::kFileKind, kind) && kind == 1 && rdv(folder + pf::kFileRefCount, refs) && refs == 1;
        return role ? ptarget(folder, "p.file.release[FNPath]") : 0;
    };
    const uintptr_t tRelease = ownFolder();
    if (!tRelease) return false;   // leaked: never call an unproven release
    bool ok = folderIs(folder, dir);
    if (ok) {
        ok = reinterpret_cast<bool (*)(void*, const void*)>(callAddress(tSet))(reinterpret_cast<void*>(m), storage); pcall(run.calls);
        if (ok) {
            const uintptr_t kept = reinterpret_cast<uintptr_t>(reinterpret_cast<void* (*)(void*)>(callAddress(tGet))(reinterpret_cast<void*>(m))); pcall(run.calls);
            ok = kept && folderIs(kept, dir);   // borrowed: never release this result
        }
    }
    if (ownFolder() != tRelease) return false;
    reinterpret_cast<Ref>(callAddress(tRelease))(storage); pcall(run.calls);
    return ok;
}
static bool prepareOptions(uintptr_t o, const Prepared& p) {
    const uintptr_t tSetFlag = ptarget(o, "p.rip.options.setFlag"), tGetFlag = ptarget(o, "p.rip.options.getFlag"), tSetLevel = ptarget(o, "p.rip.options.setLevel"),
                    tGetLevel = ptarget(o, "p.rip.options.getLevel"), tModel = ptarget(o, "p.rip.options.path");
    if (!tSetFlag || !tGetFlag || !tSetLevel || !tGetLevel || !tModel) { run.why = "stock_render_settings_type_mismatch"; return false; }
    struct Sources { const uintptr_t* begin; const uintptr_t* end; const uintptr_t* capacity; };   // borrowed: the host reads begin / end only
    const uintptr_t* data = p.events->data();
    const Sources sources{data, data + p.events->size(), data + p.events->size()};
    void* self = reinterpret_cast<void*>(o);
    reinterpret_cast<void (*)(const Sources*, void*, double, double)>(callAddress(fixedAddress("p.rip.sourcePrep")))(&sources, self, -1.0, -1.0); pcall(run.calls);
    if (!sourceGroupComplete(o, p.events->size())) return false;
    using SetFlag = void (*)(void*, int, bool);
    using GetFlag = bool (*)(void*, int);
    reinterpret_cast<SetFlag>(callAddress(tSetFlag))(self, pf::kRipReImportResults, true); pcall(run.calls);
    reinterpret_cast<SetFlag>(callAddress(tSetFlag))(self, pf::kRipMuteSourceEvents, p.req->muteSourceEvents); pcall(run.calls);
    reinterpret_cast<void (*)(void*, const int*)>(callAddress(tSetLevel))(self, &p.req->renderType); pcall(run.calls);
    const bool import = reinterpret_cast<GetFlag>(callAddress(tGetFlag))(self, pf::kRipReImportResults); pcall(run.calls);
    const bool mute = reinterpret_cast<GetFlag>(callAddress(tGetFlag))(self, pf::kRipMuteSourceEvents); pcall(run.calls);
    const int type = reinterpret_cast<int (*)(void*)>(callAddress(tGetLevel))(self); pcall(run.calls);
    if (!import || mute != p.req->muteSourceEvents || type != p.req->renderType) { run.why = "stock_render_options_readback_mismatch"; return false; }
    if (!setFolder(o, tModel, *p.dir)) { run.why = "stock_render_output_directory_readback_mismatch"; return false; }
    return true;
}
static void submitPrepared(const Prepared& p) {
    void* made = reinterpret_cast<void* (*)(void*, const wchar_t*, int, bool)>(callAddress(fixedAddress("p.rip.labelCtor")))(label, pf::kRipHistoryLabel, -1, true); pcall(run.calls);
    if (made != label) { run.why = "stock_render_history_label_construction_failed"; return; }
    run.labelMade = true;
#ifdef HOST16_READ_CHAIN_TEST_STEP
    HOST16_READ_CHAIN_TEST_STEP("project_rip_before_last_read");   // offline harness: the user edits between the checks and the submit
#endif
    run.listed = wavNames(*p.dir, *run.filesBefore);
    std::wstring path;
    if (!freshProject(p.root, ws.scopeEpoch) ||
        outputFolder(*p.dir, path) || !lw::samePathInsensitive(*p.dir, path) ||
        projectRefusal(p.root) || !granted(pc::kRenderRung) || !sameTops(*p.history)) {
        run.why = "render_project_or_history_changed_before_submit"; return;
    }
    run.submitted = true; pcall(run.calls);
    run.native = reinterpret_cast<bool (*)(const void*, void*)>(callAddress(fixedAddress("p.rip.submit")))(label, options);
}
static void runRender(const Prepared& p) {
    if (!imageReady(run.why)) { run.imageDiffers = true; return; }
    if (!granted(pc::kRenderRung) || !freshProject(p.root, ws.scopeEpoch)) { run.why = "render_project_changed_before_prepare"; return; }
    const bool eligible = reinterpret_cast<bool (*)(void*)>(callAddress(fixedAddress("p.rip.eligibility")))(reinterpret_cast<void*>(p.track)); pcall(run.calls);
    if (!eligible) { run.why = "source_track_not_eligible_for_stock_render"; return; }
    const int32_t format = reinterpret_cast<int32_t (*)()>(callAddress(fixedAddress("p.rip.defaultFormat")))(); pcall(run.calls);
    if (format != pf::kRipFormatFloat32) { run.why = "stock_render_format_is_not_32bit_float"; return; }
    const void* uid = reinterpret_cast<const void* (*)()>(callAddress(fixedAddress("p.rip.uid")))(); pcall(run.calls);
    if (!options) options = static_cast<unsigned char*>(malloc(pf::kRipOptionsBytes));
    if (!options) { run.why = "stock_render_settings_construction_failed"; return; }
    memset(options, 0, pf::kRipOptionsBytes); memset(label, 0, sizeof(label));
    void* made = reinterpret_cast<void* (*)(void*, const void*, const char*, int, int)>(callAddress(fixedAddress("p.rip.optionsCtor")))(options, uid, "EmbeddedRenderService", 0, 1); pcall(run.calls);
    if (made != options) { run.why = "stock_render_settings_construction_failed"; return; }
    run.optionsMade = true;
    if (prepareOptions(reinterpret_cast<uintptr_t>(options), p)) submitPrepared(p);
    if (run.labelMade) { reinterpret_cast<void (*)(void*)>(callAddress(fixedAddress("p.rip.labelDtor")))(label); pcall(run.calls); run.labelDestroyed = true; }
    reinterpret_cast<void (*)(void*)>(callAddress(fixedAddress("p.rip.optionsDtor")))(options + pf::kRipOptionsDtorThis); pcall(run.calls); run.optionsDestroyed = true;
}
static void refuse(FILE* f, const char* why) { ++ps.ripRefusals; projectError(f, why); }
static void opStart(FILE* f, const char* wire) {
    if (!ex::renderOpen()) return refuse15(f, ex::kRenderOff, ex::kRenderResolver);
    if (!needLevel(f, pc::kRenderRung)) return;
    rw::Request req;
    if (const char* bad = rw::parse(rw::Action::Start, wire, req)) return refuse(f, bad);
    if (req.pid != GetCurrentProcessId()) return refuse(f, "render_in_place_pid_or_thread_mismatch");
    const std::wstring root(fileSandbox());
    std::wstring requested, dir;
    if (!fs::toWide(req.outputDirUtf8, requested)) return refuse(f, "output_dir_must_be_absolute_local_directory");
    if (const char* bad = outputFolder(requested, dir)) return refuse(f, bad);
    if (const char* refusal = hostCallRefusal()) return refuse(f, refusal);
    gateLogReset();
    static Registry g; static TransportMemory t0; static History h0, h1;
    if (!guardedRegistry(g)) { if (g.identityMismatch) latch("4_registry", g.error); return refuse(f, g.error ? g.error : "registry_unavailable"); }
    if (!g.activeRoot || g.activeRoot != req.root) return refuse(f, "expected_active_project_mismatch");
    if (!guardedTransportMemory(t0, g.activeRoot)) return refuse(f, t0.error ? t0.error : "transport_memory_unavailable");
    if (!guardedHistory(h0, g.activeRoot)) { if (h0.mismatch) latch("w1_history", h0.error); return h0.error && !strcmp(h0.error, "history_changed_during_read") ? wbusy(f, h0.error) : refuse(f, h0.error); }
    if (const char* busy = hostBusyReason()) return wbusy(f, busy);
    if (h0.busy) return refuse(f, "idle_project_history_required");   // 15 :320
    const char* staleWhy = nullptr; const unsigned long long staleId = pending ? pending->id : 0;
    if (pending) {
        staleWhy = staleReceipt(g, h0);
        if (!staleWhy) return refuse(f, "previous_render_in_place_receipt_must_be_retained_or_undone");
        release();
    }
    if (arrangePending()) return refuse(f, "finish_pending_receipts_before_render_in_place");   // 15 p0_rip_headless_native.inc:305-308
    if (const char* bad = projectRefusal(g.activeRoot)) return refuse(f, bad);
    std::vector<Row> before, after; std::vector<uintptr_t> events; double length = 0; const char* why = nullptr;
    if (!trackRows(g.activeRoot, before, why, req.sourceTrack, &events, &length)) return refuse(f, why);
    const Row* source = findRow(before, req.sourceTrack);
    if (!source) return refuse(f,"render_source_track_changed");
    const bool music455=!strcmp(source->type,"MInstrumentTrackEvent") || !strcmp(source->type,"MMidiTrackEvent");
    if (!music455 && strcmp(source->type,"MAudioTrackEvent")) return refuse(f,"render_source_requires_audio_instrument_or_midi");
    if (events.empty()) return refuse(f,music455?"source_track_has_no_renderable_midi_parts":"source_track_has_no_renderable_audio_events");
    std::vector<std::wstring> filesBefore, filesAfter;
    ++ps.ripAttempts;
    run = Run{}; run.filesBefore = &filesBefore;
    const Prepared prepared{&events, source->obj, g.activeRoot, &h0, &t0, &dir, &req};
    auto body = [&] { NativeRegionCacheScope regions; runRender(prepared); };
    const bool guarded = H16_GUARD(body, "host16_project_rip");
    if (run.calls) consumeRung(pc::kRenderRung, "render_in_place_consumed_the_w13_rung");
    if (!guarded) {
        state.hostFault = true; latch("w13_rip", "read_chain_guarded_fault_during_host_call"); wdrop("host_fault");
        run.why = "read_chain_guarded_fault_during_host_call";
    } else if (gateLog.why && (run.imageDiffers || strstr(gateLog.why, "mismatch"))) latch("w13_rip", gateLog.why);
    if (run.calls) wuse();
    if (!guarded || !run.submitted) {   // nothing was submitted (or the call faulted: its effect is unknown)
        ++ps.ripRefusals;
        fputs("\"ok\":false,\"error\":", f); js(f, run.why);
        fprintf(f, ",\"executed\":%s,\"submitted\":%s,\"native_called\":null,\"stock_options_destroyed\":%s", run.submitted ? "null" : "false", jb(run.submitted), jb(!run.optionsMade || run.optionsDestroyed));
        fprintf(f, ",\"result_unknown\":%s", jb(run.submitted));
        return tailMembers(f, run.calls, run.calls != 0, run.submitted);
    }
    ++ps.ripSubmits;
    const bool same = freshProject(req.root, ws.scopeEpoch);
    rc::resetInPlace(h1);
    const bool historyRead = same && historyNow(req.root, h1);
    const bool ownedEntry = historyRead && oneNewStep(h0, h1) && ours(h1.top, pf::kEntryApplied);
    const char* treeWhy = nullptr;
    const bool treeRead = same && trackRows(req.root, after, treeWhy);
    if (treeRead) projectSnapshot(tr::S(), pNow);
    std::vector<uintptr_t> products; bool productsAudio = true;
    for (const auto& r : after) if (!findRow(before, r.ref)) { products.push_back(r.ref); productsAudio = productsAudio && !strcmp(r.type, "MAudioTrackEvent"); }
    const bool sourceKept = treeRead && findRow(after, req.sourceTrack);
    std::vector<File> files;
    const bool listed = wavNames(dir, filesAfter) && run.listed;   // 15 :402: the listing is evidence for the reply, never a condition of the render
    for (const auto& n : filesAfter) {
        if (!listed) break;   // which files are new is not known then
        if (std::find(filesBefore.begin(), filesBefore.end(), n) != filesBefore.end()) continue;
        files.push_back({dir + L"\\" + n, {}}); ex::readProduct(files.back().path.c_str(), files.back().facts);
    }
    const bool filesFloat = listed && !files.empty() && std::all_of(files.begin(), files.end(), [](const File& x) { return isFloatWave(x.facts); });
    const char* error = rw::startError({run.native, ownedEntry, treeRead, !products.empty(), productsAudio, sourceKept, filesFloat});
    Receipt made;
    made.root = req.root; made.history = h1.history; made.entry = h1.top.entry; made.previousEntry = h0.top.entry; made.sourceTrack = req.sourceTrack;
    made.node = h1.top.node; made.previousNode = h0.top.node;
   
    Undo recovery; bool tracksRestored = false;
    if (!error) {
        // Preserve a numeric <=48 bit receipt. A fresh bridge must not
        // recycle receipt 1 for every first render. Requests are Unix ns.
        const auto stamp446 = requestIdNow / 1000000ull;
        if (nextReceipt < stamp446) nextReceipt = stamp446;
        made.owner446 = requestIdNow;
        fold16::confirmSubmit222(h0,h1,pf::kRipHistoryLabel,ownedEntry);
        delete retained446; retained446 = nullptr;
        made.id = nextReceipt++; made.productTracks = products; made.files = files;
        pending = new Receipt(made); ++ps.ripRendered;
    } else if (!ownedEntry) recovery.why = "no_entry_that_is_provably_ours";
    else if (h0.redo.entry) recovery.why = "a_redo_branch_existed_before_the_render_and_is_gone";   // 15 rule: undone only when that restores the previous boundary exactly
    else if (!treeRead) recovery.why = "render_tree_unavailable_no_automatic_undo";
    else if (!editScope(pc::kTransportRung, t0, h1, Take::Refuse /* idle history: 15 p0_rip_headless_native.inc:221, :396 */)) recovery.why = "render_state_changed_no_automatic_undo";
    else {
        recovery = undoEntry(made, pNow.token);
        std::vector<Row> back; const char* ignored = nullptr;
        tracksRestored = recovery.moved && trackRows(req.root, back, ignored) && sameRows(before, back);
    }
    fprintf(f, "\"ok\":%s,\"error\":", jb(!error)); js(f, error);
    fprintf(f, ",\"receipt\":%llu,\"native_called\":", made.id); jhex(f, pfixedRow("p.rip.submit")->rva);
    fprintf(f, ",\"native_returned\":%s,\"source_event_count\":%zu,\"render_type\":%d,\"events\":\"separate\",\"sample_format\":\"32f\",\"mute_source_events_requested\":%s,"
               "\"reimport_results_enabled\":true,\"native_output_directory_verified\":true,\"range\":\"full_source\",\"history_entry\":",
            jb(run.native), events.size(), req.renderType, jb(req.muteSourceEvents));
    if (historyRead) fprintf(f, "\"%llx\"", static_cast<unsigned long long>(h1.top.entry)); else fputs("null", f);
    fputs(",\"history_label\":", f); if (ownedEntry) jw(f, h1.top.label.text); else fputs("null", f);
    if (error) {
        fprintf(f, ",\"failure_recovery\":{\"native_undo_called\":%s,\"native_undo_returned\":%s,\"history_boundary_restored\":%s,\"track_list_restored\":%s,\"disk_and_pool_rolled_back\":false,\"why\":",
                jb(recovery.called), jb(recovery.returned), jb(recovery.moved), jb(tracksRestored));
        js(f, recovery.why); fputc('}', f);
        if (recovery.called && !recovery.moved)
            fputs(",\"undo_submitted\":true,\"result_unknown\":true,\"automatic_retry_allowed\":false", f);
    }
    fprintf(f, ",\"source_track_ref\":\"%llx\",\"source_track_present\":%s", static_cast<unsigned long long>(req.sourceTrack), jb(sourceKept));
    emitTracks(f, after, products);
    emitFiles(f, files, false);
    fputs(",\"product_event_and_pool_clip_read_back\":false,\"source_event_mute_read_back\":false,\"dialog_path_used\":false", f);
    // the 16 members
    fputs(",\"output_directory\":", f); jpath(f, dir); fputs(",\"sandbox_root\":", f); jpath(f, root);
    fputs(",\"track_tree_why\":", f); js(f, treeWhy);
    if (staleWhy) { fprintf(f, ",\"previous_receipt_released\":{\"receipt\":%llu,\"why\":", staleId); js(f, staleWhy); fputc('}', f); }
    emitRipRedLine(f);
    tailMembers(f, run.calls + recovery.calls, true, true);
}

// ── retain / undo / reconcile (15 control()) ──
static void opControl(FILE* f, rw::Action action, const char* wire) {
    if (action == rw::Action::Undo && !needLevel(f, pc::kTransportRung)) return;
    rw::Request req;
    if (const char* bad = rw::parse(action, wire, req)) return refuse(f, bad);
    if (req.pid != GetCurrentProcessId()) return refuse(f, "render_in_place_pid_or_thread_mismatch");
    if (state.processLatched || state.hostFault) return refuse(f, "refused_after_host_fault_or_exception");
    if (action == rw::Action::Undo) if (const char* refusal = hostCallRefusal()) return refuse(f, refusal);
    gateLogReset();
    static Registry g; static History h;
    if (!guardedRegistry(g)) { if (g.identityMismatch) latch("4_registry", g.error); return refuse(f, g.error ? g.error : "registry_unavailable"); }
    if (!g.activeRoot || g.activeRoot != req.root) return refuse(f, "expected_active_project_mismatch");
    const bool retained = action == rw::Action::Undo && !pending && retained446 && retained446->id == req.receipt;
    Receipt*& ticket = retained ? retained446 : pending;
    if (!ticket || ticket->id != req.receipt) return refuse(f, "unknown_render_in_place_receipt");
    if (!guardedHistory(h, g.activeRoot)) { if (h.mismatch) latch("w1_history", h.error); return h.error && !strcmp(h.error, "history_changed_during_read") ? wbusy(f, h.error) : refuse(f, h.error); }
    std::vector<Row> rows; const char* why = nullptr;
    const bool treeRead = trackRows(g.activeRoot, rows, why);
    auto present = [&] { unsigned n = 0; for (const uintptr_t x : ticket->productTracks) n += findRow(rows, x) ? 1u : 0u; return n; };
    const unsigned here = present();
    const bool applied = owned(*ticket, g.activeRoot, h, true), undone = owned(*ticket, g.activeRoot, h, false), all = here == ticket->productTracks.size();
    const unsigned long long id = ticket->id;
    // Only a verified move into our Redo slot settles a submitted Undo.
    // If still pending, neither another Undo nor Retain can consume the
    // receipt. Return the same observation an explicit reconcile would see.
    const bool observeOnly = ticket->undoSubmitted && !undone;
    if (action == rw::Action::Reconcile || observeOnly) {
        const bool query = action == rw::Action::Reconcile;
        fprintf(f, "\"ok\":%s,\"read_only\":true,\"receipt\":%llu,\"history_state\":\"%s\",\"product_tracks_present\":%u,\"product_tracks_expected\":%zu,\"source_track_present\":%s,\"tree_read\":%s",
                jb(query), id, applied ? "applied_top" : undone ? "undone_top_redo" : "not_owned_top", here, ticket->productTracks.size(), jb(treeRead && findRow(rows, ticket->sourceTrack)), jb(treeRead));
        emitFiles(f, ticket->files, true);
        fprintf(f, ",\"undo_submitted\":%s,\"undo_outcome_unconfirmed\":%s", jb(ticket->undoSubmitted), jb(ticket->undoSubmitted && !undone));
        if (!query) {
            fputs(",\"error\":\"render_undo_already_submitted\",\"native_undo_called\":false,"
                  "\"receipt_released\":false,\"history_mutated\":false,\"result_unknown\":true,"
                  "\"automatic_retry_allowed\":false,\"do_not_replay\":true", f);
        }
        return tailMembers(f, 0, false, false);
    }
    if (action == rw::Action::Retain) {
        if (!applied || !treeRead || !all) return refuse(f, "retain_requires_owned_applied_render_with_all_product_tracks");
        fprintf(f, "\"ok\":true,\"receipt\":%llu,\"result_retained\":true,\"history_mutated\":false", id);
        retained446 = pending; pending = nullptr; ++ps.ripRetained;
        fputs(",\"retained_undo_v1\":true,\"receipt_pending\":false",f);
        return tailMembers(f, 0, false, false);
    }
    Undo u;
    if (!undone) {
        if (const char* busy = userBusy(nullptr, &h, Take::Refuse)) return wbusy(f, busy);   // first, so an open group is named; 15 p0_rip_headless_native.inc:464
        if (!applied || !treeRead || !all) return refuse(f, "undo_requires_owned_render_entry_on_top_with_product_tracks");
        if (retained && !findRow(rows, ticket->sourceTrack)) return refuse(f, "render_source_track_no_longer_present");
        projectSnapshot(tr::S(), pNow);
        u = undoEntry(*ticket, pNow.token, retained);
        wuse();
    }
    const bool moved = undone || u.moved;   // (already undone by the user: the receipt is released, nothing is called)
    const bool read = undone ? treeRead : freshProject(g.activeRoot, ws.scopeEpoch) && trackRows(g.activeRoot, rows, why);
    const unsigned remaining = present();
    const bool sourceKept = read && findRow(rows, ticket->sourceTrack);
    const bool ok = moved && read && !remaining && sourceKept;
    fprintf(f, "\"ok\":%s,\"receipt\":%llu,\"native_undo_called\":%s,\"native_undo_returned\":%s,\"own_entry_moved_to_redo\":%s,\"receipt_released\":%s,\"product_tracks_remaining\":%u,"
               "\"source_track_present\":%s,\"track_event_undo_verified\":%s,\"disk_and_pool_rolled_back\":false,\"error\":",
            jb(ok), id, jb(u.called), undone ? "null" : jb(u.returned), jb(moved), jb(moved), remaining, jb(sourceKept), jb(ok));
    js(f, ok ? nullptr : u.why ? u.why : "render_undo_project_effect_unverified");
    emitFiles(f, ticket->files, true);
    fprintf(f, ",\"undo_submitted\":%s,\"result_unknown\":%s", jb(ticket->undoSubmitted), jb(ticket->undoSubmitted && !ok));
    if (moved) { delete ticket; ticket = nullptr; }
    tailMembers(f, u.calls, false, u.called);
}

static bool opIs(const char* op, size_t n, const char* name) { return strlen(name) == n && !memcmp(name, op, n); }
static constexpr const char* kOps[] = {"start_render_in_place", "retain_render_in_place", "undo_render_in_place", "reconcile_render_in_place"};
static bool owns(const char* op, size_t n) { for (const char* name : kOps) if (opIs(op, n, name)) return true; return false; }
static void dispatch(FILE* f, const char* op, size_t n) {
    const char* wire = op[n] == ':' ? op + n + 1 : nullptr;
    if (opIs(op, n, "start_render_in_place")) return opStart(f, wire);
    opControl(f, opIs(op, n, "retain_render_in_place") ? rw::Action::Retain : opIs(op, n, "undo_render_in_place") ? rw::Action::Undo : rw::Action::Reconcile, wire);
}
static void ladderMembers(FILE* f) {
    fprintf(f, ",\"render_in_place\":{\"attempts\":%llu,\"submitted\":%llu,\"rendered\":%llu,\"undone\":%llu,\"retained\":%llu,\"refusals\":%llu,\"pending_receipt\":%llu,\"new_render_directory_v1\":%s}",
            ps.ripAttempts, ps.ripSubmits, ps.ripRendered, ps.ripUndone, ps.ripRetained, ps.ripRefusals, pending ? pending->id : 0ull,
            jb(ex::renderOpen() && !hasFileRoot()));
}
}  // namespace rip
