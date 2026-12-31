// fable-tracks2 (2026-12-24): track selection, a new folder from tracks, fold / automation view. Included by host16_tracks_write_structure.inc
// after host16_track_lifecycle.inc (its scope, edit and submit helpers). Shipped closed (host16_track_lifecycle_switches.hpp); NOT host-verified.
//   preview_project_track_selection | set_project_track_selection | select_project_tracks_current:<15 grammar>
//   preview_selected_tracks_new_folder | create_selected_tracks_new_folder:<15 grammar; a request without expected_plan is resolved here>
//   track_view_visibility:<15 grammar>
// Differs from 15:
//  - selection: slot 39 of each track (15's list object ends in the same slot, MAP 3.2) instead of the project window's list. hwnd is not used, no
//    receipt is kept, and the tree is not compared afterwards: what is read back is the selection and the history.
//  - new folder: one edit made of the factory, Add and the track-move stages (MAP 4.2). It neither needs nor changes the selection. Its undo is undo_created_tracks.
//  - view: the automation node is read from memory (slot 123 of MIDI and instrument tracks is never called) and lanes are walked in memory.
namespace vc = host16_track_view;
namespace vp = host16::track_view_profile;
static const GateTable kViewTable = {vp::kSlots, vp::kSlotCount, nullptr, 0};
static uintptr_t viewFixed(const char* id) {
    const auto* row = host16::fixed::find(vp::kFixed, id);
    const auto r = host16::fixed::check(state.base, row, [](uintptr_t a) { return rc::imageClass(state.report.image, a) == rc::AddressClass::ImageCode; }, Reader{});
    if (r.ok) return state.base + row->rva;
    if (!gateLog.id) { gateLog.id = id; gateLog.why = r.why; }
    return 0;
}
static const tr::TNode& liveNode(unsigned i) { return tr::nodeAt(tr::snaps[1], i); }   // the snapshot readTree just made; same index as its projection
static int indexOf(const Proj& p, uintptr_t ref) { const int i = ref > ttp::kGeneric ? findNode(p, ref - ttp::kGeneric) : -1; return i > 0 && isTrackNode(p.n[i]) ? i : -1; }
static bool isSelected(const PNode& n) { return (n.flags & ttp::kSelectedBit) != 0; }
static bool viewBegin(FILE* f, unsigned pid, unsigned long long root, const char* wrongPid, const char* wrongRoot, const char* noTransport) {
    if (pid != GetCurrentProcessId()) { refuse15(f, wrongPid); return false; }
    if (!lifeScope(f, pid, root, wrongRoot, noTransport)) return false;
    if (!readTree(sBefore, ls.g.activeRoot)) { refuse15(f, sBefore.error); return false; }
    return true;
}
static void viewFault(FILE* f, const char* what, const char* error) {
    lifeLatch(what);
    fputs(",\"error\":", f); js(f, error); fputs(",\"result_unknown\":true", f);
}

// ── selection ──
static uintptr_t selectSetter(const PNode& n) {   // the track's own slot 39, when it is one of the reviewed bodies
    if (n.cls < 0 || !ttp::kTrackClasses[n.cls].selection) return 0;
    uintptr_t vt = 0, target = 0;
    if (!rdv(n.obj, vt) || vt != state.base + ttp::kTrackClasses[n.cls].vt0 || !rdv(vt + vp::kSelectSlot * 8, target)) return 0;
    for (size_t i = 0; i < vp::kSelectRows; ++i) if (target == state.base + vp::kSlots[i].targetRva) return twImageGate(vp::kSlots[i]) ? target : 0;
    return 0;
}
static void withForwards(const Proj& p, const std::vector<uintptr_t>& asked, std::vector<uintptr_t>& all) {   // a folder also selects its group track, a stack its MIDI track (15 effective(); MAP 3.2)
    all = asked;
    for (uintptr_t id : asked) {
        const int i = indexOf(p, id); if (i < 0) continue;
        for (uintptr_t linked : {tr::linkedTrack(static_cast<unsigned>(i), false), tr::linkedTrack(static_cast<unsigned>(i), true)}) if (linked && indexOf(p, linked + ttp::kGeneric) > 0 && !inRefs(all, linked + ttp::kGeneric)) all.push_back(linked + ttp::kGeneric);
    }
    std::sort(all.begin(), all.end());
}
static std::vector<uintptr_t> sortedSelection(const Proj& p) { std::vector<uintptr_t> v = selectedRefs(p); std::sort(v.begin(), v.end()); return v; }
static vc::Select& selq() { static vc::Select* p; if (!p) p = new vc::Select(); return *p; }
static std::vector<uintptr_t>& selWanted() { static std::vector<uintptr_t>* p; if (!p) p = new std::vector<uintptr_t>(); return *p; }
static std::vector<uintptr_t>& selUnset() { static std::vector<uintptr_t>* p; if (!p) p = new std::vector<uintptr_t>(); return *p; }
static void opSelect(FILE* f, const char* op, bool apply, bool plan) {
    if (!needLevel(f, apply ? 12 : 2)) return;
    vc::Select& q = selq(); std::vector<uintptr_t>& wanted = selWanted(); std::vector<uintptr_t>& unset = selUnset(); unset.clear();
    if (!vc::parseSelect(argsOf(op), q, plan)) return refuse15(f, "canonical_PID_root_Project_HWND_current_target_and_plan_required");
    if (lifeReceiptOpen()) return refuse15(f, "pending_tool_receipts_require_resolution_zero_track_setters");
    if (!viewBegin(f, q.pid, q.root, "expected_pid_mismatch_zero_track_setters", "expected_active_root_mismatch", "transport_unreadable")) return;
    auto fail = [&](const char* e) {
        const std::vector<uintptr_t> now = sortedSelection(sBefore);
        fputs("\"requested_track_refs\":", f); emitRefList(f, q.target); fputs(",\"bulk_selection_calls\":0,\"automatic_retry\":false,\"observed_selection_complete\":true,\"observed_selected_track_refs\":", f); emitRefList(f, now); fputc(',', f); refuse15(f, e);
    };
    if (sortedSelection(sBefore) != q.current) return fail("expected_complete_current_track_selection_changed");
    bool known = true;
    auto gates = [&] {
        NativeRegionCacheScope regions; gateLogReset();
        for (const auto* list : {&q.current, &q.target}) for (uintptr_t id : *list) known = known && indexOf(sBefore, id) > 0;
        if (!known) return;
        auto stuck = [&](uintptr_t id) { return !selectSetter(sBefore.n[indexOf(sBefore, id)]); };   // only asked for a track that has to change
        static std::vector<uintptr_t> able; able.clear();
        for (uintptr_t id : q.target) if (q.unset == vc::Unset::Report && !isSelected(sBefore.n[indexOf(sBefore, id)]) && stuck(id)) unset.push_back(id); else able.push_back(id);
        withForwards(sBefore, able, wanted);
        for (uintptr_t id : q.current) if (!inRefs(wanted, id) && stuck(id)) { known = known && q.unset != vc::Unset::Refuse; wanted.push_back(id); unset.push_back(id); }
        std::sort(wanted.begin(), wanted.end());
        for (uintptr_t id : wanted) known = known && (isSelected(sBefore.n[indexOf(sBefore, id)]) || !stuck(id));
    };
    if (!H16_GUARD(gates, "host16_track_selection_gates") || !known) return fail("current_or_target_track_class_or_identity_unavailable");
    const uint64_t token = vc::planToken(q, sBefore.token, ls.h0.token, q.target);
    if (plan && token != q.plan) return fail("expected_selection_plan_conflict_repreview_required");
    if (!apply) {
        fprintf(f, "\"ok\":true,\"read_only\":true,\"bulk_selection_calls\":0,\"plan_token\":\"%016llx\",\"current_selected_track_refs\":", static_cast<unsigned long long>(token)); emitRefList(f, q.current);
        fputs(",\"observed_selection_complete\":true,\"observed_selected_track_refs\":", f); emitRefList(f, q.current); fputs(",\"requested_track_refs\":", f); emitRefList(f, q.target);
        fputs(",\"effective_model_target_refs\":", f); emitRefList(f, wanted); fputs(",\"project_touched\":false}", f); return;
    }
    const bool noop = q.current == wanted;
    if (!noop) if (const char* busy = lifeBusy(ls.t, ls.h0)) return busy15(f, busy);
    if (!noop && !lifeHeld()) return fail("fresh_pre_set_context_or_transport_changed");
    lifeStart(); unsigned calls = 0; bool refused = false;
    auto set = [&](uintptr_t id, bool on) {
        const PNode& n = sBefore.n[indexOf(sBefore, id)]; uint32_t flags = 0;
        if (refused || !rdv(n.obj + ttp::kFlags, flags)) { refused = true; return; }
        if (((flags & ttp::kSelectedBit) != 0) == on) return;   // a folder has already forwarded it
        const uintptr_t t = selectSetter(n); if (!t) { refused = true; return; }
        reinterpret_cast<void (*)(void*, bool)>(callAddress(t))(reinterpret_cast<void*>(n.obj), on); wcall(); ++calls;
    };
    auto work = [&] {
        NativeRegionCacheScope regions;
        for (uintptr_t id : q.current) if (!inRefs(wanted, id)) set(id, false);
        for (uintptr_t id : q.target) if (inRefs(wanted, id)) set(id, true);
        for (uintptr_t id : wanted) if (!inRefs(q.target, id)) set(id, true);   // a folder that was selected already does not forward again; no track is asked twice
    };
    const bool returned = noop || H16_GUARD(work, "host16_track_selection_set");
    if (calls) wuse();
    const bool captured = returned && freshProject(ls.g.activeRoot, ws.scopeEpoch) && readTree(sAfter, ls.g.activeRoot);
    std::vector<uintptr_t> now; if (captured) now = sortedSelection(sAfter);
    const bool member = captured && now == wanted, history = captured && lifeAfter() && ls.h1.token == ls.h0.token, ok = member && history;
    fprintf(f, "\"ok\":%s,\"bulk_selection_calls\":%u,\"noop\":%s,\"formal_model_selection_effect_verified\":%s,\"selection_tree_and_history_preserved\":%s,\"full_music_payload_compared\":false,\"native_setter_calls\":%u,\"before_selected_track_refs\":",
            jb(ok), noop ? 0 : 1, jb(noop), jb(member), history ? "true" : "null", calls); emitRefList(f, q.current);
    fputs(",\"requested_track_refs\":", f); emitRefList(f, q.target); fputs(",\"effective_model_target_refs\":", f); emitRefList(f, wanted);
    if (q.unset != vc::Unset::Refuse) { fputs(",\"unset_track_refs\":", f); emitRefList(f, unset); }
    fprintf(f, ",\"observed_selection_complete\":%s,\"observed_selected_track_refs\":", jb(captured)); if (captured) emitRefList(f, now); else fputs("null", f);
    fputs(",\"selection_receipt_preserved\":false,\"restore_available\":false,\"receipt_id\":\"0\",\"native_music_Undo_called\":false,\"automatic_retry\":false", f);
    if (!returned) viewFault(f, "track_selection", "native_track_selection_interrupted");
    else { fputs(",\"error\":", f); js(f, ok ? nullptr : !captured ? "post_selection_frame_unavailable_inspect_no_replay" : !member ? "effective_model_selection_differs_inspect_no_replay" : "track_selection_boundary_or_history_changed_inspect_no_replay"); }
    lifeTail(f); fprintf(f, ",\"project_touched\":%s,\"host_verified_on_build\":false}", !returned ? "null" : jb(calls != 0));
}

// ── a new folder from tracks: one edit, one history entry ──
static vc::Folder& folq() { static vc::Folder* p; if (!p) p = new vc::Folder(); return *p; }
static std::vector<int>& folNodes() { static std::vector<int>* p; if (!p) p = new std::vector<int>(); return *p; }
static const char* planFolder(const Proj& p, const vc::Folder& q, std::vector<int>& nodes) {   // 15 track_folder_core::selectedScope; the tracks in project order
    nodes.clear(); parentsOf(p);
    for (uintptr_t id : q.tracks) {
        const int i = indexOf(p, id);
        if (i < 0) return "first_group_requires_current_selected_root_level_verified_tracks";
        if (!movableClass(p.n[i].cls)) return classRefusal(p.n[i].cls);
        if (ownStackMidi(p, i)) return "instrument_stack_midi_track_stays_with_its_stack";   // as for a move
        if (isFolderCls(p.n[i].cls) && subtreeHasDevice(p, i, !host16_track_lifecycle::folderNestOpen())) return deviceRefusal(p, i, "folder_holds_device_tracks(system_folder_check_0x2784530_medium_on_16)", "grouping_a_folder_with_its_own_group_track_is_not_yet_opened_on_this_build(live step S1g)");
        if (!nodes.empty() && p.n[i].parentObj != p.n[nodes[0]].parentObj) return "expected_current_selected_set_mismatch_or_not_same_parent";
        nodes.push_back(i);
    }
    std::sort(nodes.begin(), nodes.end()); return nullptr;
}
static void opNewFolder(FILE* f, const char* op, bool apply) {
    if (!needLevel(f, apply ? 12 : 2)) return;
    vc::Folder& q = folq(); std::vector<int>& nodes = folNodes();
    const bool plan = apply && strstr(op, ":expected_plan=") != nullptr;   // 15's client asks for a plan first; the 16 client sends one request
    if (!vc::parseFolder(argsOf(op), q, plan)) return refuse15(f, "explicit_canonical_PID_root_Project_HWND_selected_refs_and_plan_required");
    if (lifeReceiptOpen()) return refuse15(f, "pending_tool_receipts_require_resolution");
    if (!viewBegin(f, q.pid, q.root, "expected_pid_mismatch_no_Project_access", "expected_active_root_mismatch", "transport_unreadable")) return;
    if (const char* why = planFolder(sBefore, q, nodes)) return refuse15(f, why);
    FolderLinks194 links194;
    int first = nodes[0];
    while (pParent[first] > 0) {
        if (!links194.watch(pParent[first], true)) return refuse15(f, "folder_midi_link_unconfirmed");
        if (!tr::isStackFolder(static_cast<unsigned>(pParent[first]))) break;
        first = pParent[first];
    }
    const uint64_t token = links194.bind(vc::planToken(q, sBefore.token, ls.h0.token, q.tracks));
    if (!apply) {
        fprintf(f, "\"ok\":true,\"read_only\":true,\"can_create\":true,\"same_parent_selected_set_verified\":true,\"track_selection_setter_called\":false,\"plan_token\":\"%016llx\",\"project_touched\":false}", static_cast<unsigned long long>(token)); return;
    }
    if (plan && token != q.plan) return refuse15(f, "expected_plan_conflict_repreview_required");
    if (lifeTake(ls.t) && ls.h0.busy) return refuse15(f, "retained_original_history_boundary_required", "a take holds the history group open: group after it, as in 15");
    if (const char* busy = lifeBusy(ls.t, ls.h0)) return busy15(f, busy);
    const LifeClass& c = *lifeOfKind("folder"); bool gated = false;
    auto gates = [&] {
        NativeRegionCacheScope regions;
        gated = fbodies(kStructureTable) && wbodiesOf(3) && lifeBody("f.track.dtor") && lifeFixed("f.ren.generic") && fgate(kLifecycleTable, ls.g.activeRoot, "s.root.create", true) && lifeBody(c.callback) && twImageGate(*cg::entry(c.release));
    };
    if (!H16_GUARD(gates, "host16_track_new_folder_gates") || !gated) return gateRefusal(f, "unified_track_factory_source_profile_failed");
    if (const char* gate = editGateRefusal()) return refuse15(f, gate, gateResolver(gate));
    // Cubase's own command puts the folder where the first track stands, but outside a stack that holds it (static/stack-r1/MAP.md 8.3): a layer is a direct child.
    const uintptr_t parent = sBefore.n[first].parentObj; int32_t place = 0;
    rc::resetInPlace(mplan); mlistCount = 0;
    if (first != nodes[0]) if (MoveList* left = listOf(sBefore.n[nodes[0]].parentObj, sBefore)) {   // the layers that stay may get new numbers
        unsigned k = 0;
        for (unsigned i = 0; i < left->n; ++i) if (std::find(nodes.begin(), nodes.end(), static_cast<int>(left->idx[i])) == nodes.end()) left->idx[k++] = left->idx[i];
        left->n = k; noteLayerNumbers(sBefore, *left);
    }
    if (first == nodes[0] && pParent[first] > 0) mplan.stackUnknown = tr::linksUnknown(static_cast<unsigned>(pParent[first]));   // made inside a folder that may be a stack: null, not silence
    for (int i = 1; i < first; ++i) if (isTrackNode(sBefore.n[i]) && sBefore.n[i].parentObj == parent) ++place;
    lifeStart(); createdRefs().clear(); uintptr_t folder = 0;
    auto make = [&] {
        NativeRegionCacheScope regions;
        if (!lifeContext(sBefore.rootObj) || !lifeAggregate()) return;
        const uintptr_t t = ftarget(kLifecycleTable, ls.g.activeRoot, "s.root.create");
        if (t) makeTrack(t, c); else lifeFail("batch_pre_factory_context_or_name_conflict", "factory_gate_refused");
    };
    if (!H16_GUARD(make, "host16_track_new_folder_factory")) return lifeFault(f, "w12_folder");
    if (!lr.error && !lifeHeld()) lifeFail("factory_not_side_effect_free_or_project_changed", "the active project, its history or the user's state moved during the factory call");
    auto stage = [&] {
        NativeRegionCacheScope regions; const uintptr_t name = lifeFixed("f.ren.generic"), tStage = ftarget(kStructureTable, lr.agg, "s.agg.stageMove"); folder = lr.pending - ttp::kGeneric;
        if (!name || !tStage) { lifeFail("detached_track_name_rejected", "rename_or_stage_gate_refused"); return; }
        if (!nameTrack(name, L"Folder") || !addTrack()) return;
        auto put = [&](uintptr_t into, uintptr_t obj, int32_t at) {
            const uintptr_t ctx = lifeContext(into); if (!ctx) return false;
            if (!modeIsZero(lr.agg)) return lifeFail("edit_mode_zero_rejected", "aggregate_mode_changed_during_staging");
            lr.last = reinterpret_cast<StageMoveFn>(callAddress(tStage))(reinterpret_cast<void*>(lr.agg), reinterpret_cast<void*>(ctx), reinterpret_cast<void*>(obj + ttp::kGeneric), at); wcall();
            return !lr.last || lifeFail("native_track_move_stage_failed", "host_stage_move_rejected");
        };
        if (!put(parent, folder, place)) return;
        for (size_t i = 0; i < nodes.size(); ++i) if (!put(folder, sBefore.n[nodes[i]].obj, static_cast<int32_t>(i))) return;
    };
    if (!lr.error && !H16_GUARD(stage, "host16_track_new_folder_stage")) return lifeFault(f, "w12_folder");
    accountCreationStage("fresh_Project_tree_selection_history_or_route_changed", "staging changed the project before Submit");
    if (!lr.error && !links194.held()) lifeFail("folder_link_changed_before_submit", "the folder that determines placement changed");
    static wchar_t label[128]; swprintf_s(label, L"Codex folder track creation proof %lu %llu", GetCurrentProcessId(), requestIdNow);
    if (!lifeSubmit(label)) return lifeFault(f, "w12_folder");
    wuse();
    if (!lr.submitted) {
        ++ws.refusals;
        if (factoryEffectUnclear()) return emitFactoryUnclear(f, true);
        fputs("\"ok\":false,\"Interpret_called\":false,\"submitted\":false,\"submit_count\":0,\"automatic_retry\":false,\"error\":", f); js(f, lr.error); fputs(",\"detail\":", f); js(f, lr.why);
        fprintf(f, ",\"host_result\":%d,\"nothing_reached_the_history\":true,\"gate\":", lr.last); emitGateLog(f, true); lifeTail(f); fputs(",\"project_touched\":false}", f); return;
    }
    // read back: the folder stands where the first track stood and holds exactly the tracks, in project order
    const bool captured = freshProject(ls.g.activeRoot, ws.scopeEpoch) && readTree(sAfter, ls.g.activeRoot);
    const int at = captured ? findNode(sAfter, folder) : -1; std::vector<uintptr_t> inside, asked;
    for (int i : nodes) asked.push_back(sBefore.n[i].obj);
    if (at > 0) for (unsigned i = 1; i < sAfter.count; ++i) if (isTrackNode(sAfter.n[i]) && sAfter.n[i].parentObj == folder) inside.push_back(sAfter.n[i].obj);
    const bool members = at > 0 && isFolderCls(sAfter.n[at].cls) && sAfter.n[at].parentObj == parent && inside == asked;
    const bool hOk = lifeAfter(), owned = hOk && oneNewStep(ls.h0, ls.h1) && fullLabel(ls.h1.top) && sameLabel(ls.h1.top, label), ok = members && owned;
    fold16::confirmSubmit222(ls.h0, ls.h1, label, ok);
    if (ok) { noteOwned(ls.h1); ++scount.verified; }
    fprintf(f, "\"ok\":%s,\"submitted\":true,\"submit_count\":1,\"Interpret_called\":false,\"track_selection_setter_called\":false,\"history_ownership\":%s,\"effect_verified\":%s,\"new_folder_ref\":", jb(ok), jb(owned), jb(ok));
    if (at > 0) fprintf(f, "\"%llx\"", static_cast<unsigned long long>(folder + ttp::kGeneric)); else fputs("null", f);
    fprintf(f, ",\"new_folder_name\":\"Folder\",\"exact_members_verified\":%s,\"undo_available\":%s,\"receipt_preserved\":false,\"receipt_id\":\"0\",\"automatic_retry\":false,\"grouped_track_refs\":", jb(members), jb(owned)); emitRefList(f, q.tracks); emitLayerNumbers(f);
    fputs(",\"undo_label\":", f); jw(f, label); fputs(",\"undo_with\":\"undo_created_tracks:expected_pid=<pid>:expected_root=<hex>:undo_label_hex=<hex of undo_label>\",\"error\":", f);
    js(f, ok ? nullptr : !captured ? "after_frame_incomplete" : !owned ? "native_history_entry_not_owned" : "new_folder_members_or_tree_effect_unverified");
    lifeTail(f); fprintf(f, ",\"result_unknown\":%s,\"project_touched\":true,\"host_verified_on_build\":false}", jb(!ok));
}

// ── fold / unfold and the automation view (15 track-view-visibility.inc) ──
struct ViewRow { uintptr_t id = 0; const char* state = "unvisited"; unsigned used = 0; bool changed = false; uint32_t node[2] = {}, after[2] = {}; bool nodeRead = false; };
static std::vector<ViewRow>& viewList() { static std::vector<ViewRow>* p; if (!p) p = new std::vector<ViewRow>(); return *p; }
static vc::View& viewq() { static vc::View* p; if (!p) p = new vc::View(); return *p; }
struct ViewCalls { uintptr_t folder, used, show, mark; unsigned n; };
static ViewCalls vcall;
static bool isFolderTrack(unsigned i) { return isTrackNode(sBefore.n[i]) && isFolderCls(sBefore.n[i].cls); }
static bool folderOpen(uintptr_t obj, bool& open) { uint32_t v = 0; if (!rdv(obj + vp::kFoldFlags, v)) return false; open = (v & vp::kExpanded) != 0; return true; }
static uintptr_t automationNode(unsigned i) {   // what slot 123 returns, from memory (MAP 8.1): the track's node, or the stack folder's for its hidden MIDI track
    uintptr_t obj = sBefore.n[i].obj, node = 0; const int p = pParent[i];
    if (p > 0 && isFolderTrack(static_cast<unsigned>(p)) && tr::linkedTrack(static_cast<unsigned>(p), true) == obj) obj = sBefore.n[p].obj;
    return rdv(obj + au::aoff::kTrackNode, node) ? node : 0;
}
static bool viewSet(uintptr_t node, bool on, bool& was, bool& is) {   // false: not callable
    const uintptr_t view = node + vp::kNodeView, get = ftarget(kViewTable, view, "s.view.get"), set = ftarget(kViewTable, view, "s.view.set");
    if (!get || !set) return false;
    auto read = [&] { wcall(); ++vcall.n; return reinterpret_cast<bool (*)(void*)>(callAddress(get))(reinterpret_cast<void*>(view)); };
    is = was = read();
    if (was != on) { reinterpret_cast<void (*)(void*, bool)>(callAddress(set))(reinterpret_cast<void*>(view), on); wcall(); ++vcall.n; is = read(); }
    return true;
}
// 309: scoped equivalent of 15 automation_lane_display::reveal. Never run usedLanes:
// the owner may have other, intentionally hidden parameters or unused rows.
static const char* revealEditedLane309(uintptr_t root, uintptr_t node, uintptr_t lane) {
    // Only after a verified W6/W7 edit and its fresh W6 frame. Explicit track_view_visibility still has its own W12.
    if (!lc::viewOpen()) return "view_unavailable";
    if (!root || scopeRoot() != root || !node || !lane) return "unresolved_view";
    const char* status = "view_unavailable";
    auto show = [&] {
        NativeRegionCacheScope regions;
        if (hostUiBusyReason()) { status = "window_busy"; return; }
        uintptr_t parent = 0;
        uint32_t flags = 0;
        auto observed = [&] {
            return au::isNode(node) && au::isLane(lane) &&
                rdv(lane + aw::awf::kLaneParent, parent) && parent == node &&
                rdv(lane + au::aoff::kLaneFlags, flags);
        };
        if (!observed()) { status = "unresolved_view"; return; }
        if (flags & vp::kLaneSpecial) { status = "special_lane"; return; }
        const bool hidden = (flags & vp::kLaneShown) == 0;
        uintptr_t mark = 0, notify = 0;
        if (hidden) {
            // Qualify every setter before showing a hidden row. The actual view getter/setter
            // and repaint order match applyAutomation; the other lanes are never visited.
            const uintptr_t view = node + vp::kNodeView;
            if (!ftarget(kViewTable, view, "s.view.get") || !ftarget(kViewTable, view, "s.view.set")) return;
            const uintptr_t reveal = viewFixed("f.vis.laneShow");
            mark = viewFixed("f.vis.mark");
            notify = ftarget(kViewTable, node, "s.view.notify");
            if (!mark || !reveal || !notify) return;
            reinterpret_cast<void (*)(void*, bool)>(callAddress(reveal))(reinterpret_cast<void*>(lane), true); wcall();
            if (!observed()) { status = "unresolved_view"; return; }
        }
        bool before = false, after = false;
        if (!viewSet(node, true, before, after)) return;
        if (hidden) {
            if (!observed()) { status = "unresolved_view"; return; }
            reinterpret_cast<void (*)(void*, int)>(callAddress(mark))(reinterpret_cast<void*>(node), 0x10); wcall();
            reinterpret_cast<void (*)(void*, int)>(callAddress(notify))(reinterpret_cast<void*>(node), 1); wcall();
        }
        status = !after || !observed() || !(flags & vp::kLaneShown) ? "not_visible" :
                 before && !hidden ? "already_visible" : "revealed";
    };
    if (!H16_GUARD(show, "host16_edited_parameter_view")) return "native_view_error";
    return status;
}
static void setFolder(uintptr_t obj, bool open) { reinterpret_cast<void (*)(void*, bool, bool)>(callAddress(vcall.folder))(reinterpret_cast<void*>(obj), open, false); wcall(); ++vcall.n; }
static void applyFolder(unsigned i, bool open, ViewRow& row) {
    if (!isFolderTrack(i)) { row.state = "not_a_folder"; return; }
    const uintptr_t obj = sBefore.n[i].obj; bool before = false, after = false;
    if (!folderOpen(obj, before)) { row.state = "native_folder_state_unavailable"; return; }
    if (before != open) {
        setFolder(obj, open);
        const uintptr_t group = tr::linkedTrack(i, false); const int g = group ? findNode(sBefore, group) : -1; bool was = false, is = false;   // 15 folderGroupSetter: the view of the folder's group track goes along
        if (g > 0) if (const uintptr_t node = automationNode(static_cast<unsigned>(g))) if (au::isNode(node)) viewSet(node, open, was, is);
    }
    if (!folderOpen(obj, after)) { row.state = "native_folder_state_unavailable"; return; }
    row.changed = before != after; row.state = after == open ? (after ? "expanded" : "collapsed") : "unconfirmed";
}
static bool usedLanes(uintptr_t node, ViewRow& row) {   // 15 setUsedLanes on the node's own list; the host's iterator is not called
    static std::vector<uintptr_t> lanes; lanes.clear(); uintptr_t at = 0, tail = 0; std::unordered_set<uintptr_t> seen;
    if (!rdv(node + au::aoff::kListHead, at) || !rdv(node + au::aoff::kListTail, tail)) return false;
    for (; at; ) {   // the whole list is checked before the first lane is touched
        uintptr_t next = 0;
        if (!au::isLane(at) || !seen.insert(at).second || !rdv(at + au::aoff::kNext, next) || (at == tail) != !next) return false;
        lanes.push_back(at); at = next;
    }
    for (uintptr_t lane : lanes) {
        uint32_t flags = 0; if (!rdv(lane + au::aoff::kLaneFlags, flags)) return false;
        const bool used = reinterpret_cast<bool (*)(void*, bool, bool)>(callAddress(vcall.used))(reinterpret_cast<void*>(lane), true, false); wcall(); ++vcall.n;
        row.used += used;
        if (flags & vp::kLaneSpecial) continue;
        if (((flags & vp::kLaneShown) != 0) != used) { reinterpret_cast<void (*)(void*, bool)>(callAddress(vcall.show))(reinterpret_cast<void*>(lane), used); wcall(); ++vcall.n; row.changed = true; }
    }
    return true;
}
static void nodeWords(uintptr_t node, uint32_t* out, bool& read) { read = rdv(node + 0x14c, out[0]) && rdv(node + 0x150, out[1]); }   // reported only: the automation lane needs both values from the first live window
static void applyAutomation(unsigned i, vc::Action action, ViewRow& row) {
    const uintptr_t node = automationNode(i); bool was = false, is = false, open = action == vc::Action::ShowAutomation;
    if (!node) { row.state = "no_automation_view"; return; }
    if (!au::isNode(node)) { row.state = "native_automation_view_unavailable"; return; }
    nodeWords(node, row.node, row.nodeRead);
    if (action == vc::Action::ShowUsed) {
        if (!usedLanes(node, row)) { row.state = "automation_lanes_unavailable"; return; }
        open = row.used != 0;  // Special lanes share the track view but keep their own visibility flags.
    }
    const bool lanes = row.changed;
    if (!viewSet(node, open, was, is)) { row.state = "native_automation_view_unavailable"; return; }
    if (lanes) {   // a view that was open already still needs to repaint
        const uintptr_t notify = ftarget(kViewTable, node, "s.view.notify"); if (!notify) { row.state = "view_refresh_unavailable"; return; }
        reinterpret_cast<void (*)(void*, int)>(callAddress(vcall.mark))(reinterpret_cast<void*>(node), 0x10); wcall(); ++vcall.n;
        reinterpret_cast<void (*)(void*, int)>(callAddress(notify))(reinterpret_cast<void*>(node), 1); wcall(); ++vcall.n;
    }
    row.changed |= was != is; row.state = is != open ? "unconfirmed" : is ? "shown" : "hidden";
    bool read = false; nodeWords(node, row.after, read); row.nodeRead = row.nodeRead && read;
}
static bool viewUnresolved(const ViewRow& r) { return !strcmp(r.state, "unvisited") || !strcmp(r.state, "not_a_folder") || !strcmp(r.state, "unconfirmed") || strstr(r.state, "_unavailable"); }
static void viewCommand(FILE* f, const vc::Command& c) {   // 15 runCommand: the host's own menu command; what it did is not observed
    static Cmd cmd; static CmdRun r;
    auto work = [&] { NativeRegionCacheScope regions; gateLogReset(); if (commandService(cmd)) runCommand(cmd, c.category, c.name, r, ls.g.activeRoot, nullptr); else { rc::resetInPlace(r); r.why = "project_view_command_service_unavailable"; } };
    if (!H16_GUARD(work, "host16_track_view_command")) { fputs("\"ok\":true,\"status\":\"incomplete\"", f); viewFault(f, "track_view", "native_view_command_interrupted"); fputc('}', f); return; }
    if (!r.ran) return refuse15(f, r.why);
    wuse();
    fprintf(f, "\"ok\":true,\"status\":\"%s\",\"native_command\":", r.executed && !r.result ? "submitted" : "native_command_returned"); js(f, c.name);
    fprintf(f, ",\"native_result\":%d,\"view_confirmed\":false", r.executed ? r.result : r.enabledRaw);
    if (!r.executed) { fputs(",\"error\":", f); js(f, r.why); }
    fputc(',', f); emitLevelMembers(f); fputc('}', f);
}
static void opView(FILE* f, const char* op) {
    if (!needLevel(f, 12)) return;
    vc::View& q = viewq(); std::vector<ViewRow>& rows = viewList();
    if (!vc::parseView(argsOf(op), q)) return refuse15(f, "invalid_track_view_request");
    if (aw::pendingLane()) return refuse15(f, "automation_lane_creation_receipt_open", "keep or undo the new automation lane first: its undo compares the view fields that this request changes");
    if (!viewBegin(f, q.pid, q.root, "expected_active_project_changed", "expected_active_project_changed", nullptr)) return;
    if (const char* busy = hostBusyReason()) return busy15(f, busy);   // a view is no history edit: 15 track-view-visibility.inc looks at no take, playback or history group (Take::Free of the shared rule)
    lifeStart(); const vc::Command command = vc::commandOf(q.action, q.range);
    if (command.name) return viewCommand(f, command);
    rows.clear(); static std::vector<unsigned> targets; targets.clear(); parentsOf(sBefore); const bool folders = q.folders(), showUsed = q.action == vc::Action::ShowUsed;
    vcall = {}; bool gated = false;
    auto gates = [&] {
        NativeRegionCacheScope regions; gateLogReset(); gated = true;
        if (folders || showUsed) gated = (vcall.folder = viewFixed("f.vis.folder")) != 0;
        if (showUsed) gated = gated && (vcall.used = viewFixed("f.vis.laneUsed")) != 0 && (vcall.show = viewFixed("f.vis.laneShow")) != 0 && (vcall.mark = viewFixed("f.vis.mark")) != 0;
        for (const auto& row : vp::kSlots) if (!strncmp(row.id, "s.view.", 7)) gated = gated && twImageGate(row);
    };
    if (!H16_GUARD(gates, "host16_track_view_gates") || !gated) return gateRefusal(f, "native_track_view_not_qualified_for_this_build");
    for (unsigned i = 1; i < sBefore.count; ++i) {
        const PNode& n = sBefore.n[i]; const uintptr_t id = n.obj + ttp::kGeneric; if (!isTrackNode(n)) continue;
        if (!(q.range == vc::Range::Tracks ? std::binary_search(q.ids.begin(), q.ids.end(), id) : isSelected(n)) || (folders && q.range != vc::Range::Tracks && !isFolderTrack(i))) continue;
        rows.emplace_back(); rows.back().id = id; targets.push_back(i);
    }
    if (q.range == vc::Range::Tracks && rows.size() != q.ids.size()) return refuse15(f, "specified_track_no_longer_exists_refresh_project_overview");
    if (!freshProject(ls.g.activeRoot, ws.scopeEpoch)) return refuse15(f, "expected_active_project_changed");
    auto work = [&] {
        NativeRegionCacheScope regions;
        for (size_t k = 0; k < targets.size(); ++k) {
            const unsigned i = targets[k]; ViewRow& row = rows[k];
            if (folders) { applyFolder(i, q.action == vc::Action::ExpandFolder, row); continue; }
            applyAutomation(i, q.action, row);
            if (!showUsed || !row.used || viewUnresolved(row)) continue;
            for (int p = pParent[i]; p > 0; p = pParent[p]) if (isFolderTrack(static_cast<unsigned>(p))) {   // the folders around it, as the host's own command does
                bool open = false;
                if (!folderOpen(sBefore.n[p].obj, open)) { row.state = "parent_folder_view_unavailable"; break; }
                if (!open) { setFolder(sBefore.n[p].obj, true); row.changed = true; }
            }
        }
    };
    const bool returned = H16_GUARD(work, "host16_track_view_apply"), complete = returned && std::none_of(rows.begin(), rows.end(), viewUnresolved);
    if (vcall.n) wuse();
    fprintf(f, "\"ok\":true,\"status\":\"%s\",\"track_count\":%zu,\"results\":[", !complete ? "incomplete" : rows.empty() ? "no_matching_tracks" : "applied", rows.size());
    for (size_t i = 0; i < rows.size(); ++i) {
        fprintf(f, "%s{\"track_ref\":\"%llx\",\"status\":", i ? "," : "", static_cast<unsigned long long>(rows[i].id)); js(f, rows[i].state);
        fprintf(f, ",\"changed\":%s", jb(rows[i].changed)); if (showUsed) fprintf(f, ",\"used_lanes\":%u", rows[i].used); fputc('}', f);
    }
    fputs("],\"view_words\":[", f); bool comma = false;   // {ref, node +0x14c / +0x150 before and after}: for the first live window; not shown by the client
    for (const ViewRow& r : rows) if (r.nodeRead) { fprintf(f, "%s[\"%llx\",\"%x\",\"%x\",\"%x\",\"%x\"]", comma ? "," : "", static_cast<unsigned long long>(r.id), r.node[0], r.node[1], r.after[0], r.after[1]); comma = true; }
    const bool h = returned && lifeAfter(); fprintf(f, "],\"history_unchanged\":%s", h ? jb(ls.h1.token == ls.h0.token) : "null");
    if (!returned) viewFault(f, "track_view", "native_track_view_interrupted");
    lifeTail(f); fputs(",\"host_verified_on_build\":false}", f);
}
static bool trackViewReport(FILE* f) {
    static const GateTable renames = {vp::kRename, sizeof(vp::kRename) / sizeof(vp::kRename[0]), nullptr, 0};
    const bool names = freport(f, "track_rename_more", renames, vp::kRenameStage), rows = freport(f, "track_view", kViewTable, vp::kSlotStage) && names; bool fixed = false;
    auto body = [&] { NativeRegionCacheScope regions; gateLogReset(); fixed = true; for (const auto& row : vp::kFixed) fixed = viewFixed(row.id) != 0 && fixed; };
    if (!state.report.passed || !H16_GUARD(body, "host16_track_view_report")) fixed = false;
    fprintf(f, ",\"track_view\":{\"fixed_ok\":%s,\"all_match\":%s,\"selection_open\":%s,\"new_folder_open\":%s,\"view_open\":%s,\"channel_rename_open\":%s,\"folder_rename_open\":%s}", jb(fixed), jb(rows && fixed), jb(lc::selectOpen()), jb(lc::newFolderOpen()), jb(lc::viewOpen()), jb(lc::channelRenameOpen()), jb(lc::folderRenameOpen()));
    return rows && fixed;
}
