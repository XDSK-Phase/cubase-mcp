// fable-tracks (2026-12-23): the colour of a track on 16. Included by host16_track_lifecycle.inc. Shipped closed; NOT host-verified.
//   inspect_track_creation_palette:<scope>                              W2   the project's own palette. Never 0x2e5c210: that one writes a palette into the project
//   set_project_track_color:<scope>:track_ref=<hex>:palette_index=<n>   W12  one MColorCommand in a mode 0 aggregate, one Submit, a receipt
//   retain_ / undo_ / acknowledge_unverified_track_color_edit           the receipt's controls
// Wire, replies, error names and the receipt: 15 p0_track_color_operations.inc:219-430, unified-track-create-operation.inc:187, unified-track-color.hpp.
// Difference from 15: a folder is coloured alone (children_colored:false). 15 uses the project window's macro, which also colours the children when the
// user's preference says so; its 16 body is below the bar (797 permille, calls 23/22/18).
namespace tcol {
struct Index { bool available = false, custom = false, overridden = false, hasRgb = false; int value = -1; uint32_t rgb = 0; };
static bool sameIndex(const Index& a, const Index& b) { return a.available == b.available && a.value == b.value && a.custom == b.custom && a.overridden == b.overridden && a.hasRgb == b.hasRgb && (!a.hasRgb || a.rgb == b.rgb); }
struct Frame { uintptr_t target = 0, parent = 0, primary = 0, collection = 0; bool folder = false; Index index; lc::Palette palette; };
struct Receipt { bool pending = false, verified = false, afterRead = false, undoAttempted = false; unsigned pid = 0; uintptr_t root = 0; unsigned long long request = 0; uintptr_t entry = 0, node = 0, previousEntry = 0, previousNode = 0; Frame before, after; wchar_t label[96] = {}; };
static Receipt* receiptSlot = nullptr;
static Receipt& receipt() { auto& p = receiptSlot; if (!p) p = new Receipt(); return *p; }
static bool receiptOpen() {   // the receipt of a closed project is dropped first
    if (receipt().pending && projectClosed(receipt().root)) { receipt() = Receipt{}; ++scount.released; }
    return receipt().pending;
}
static bool readGates() {
    const char* why = nullptr;
    if (!rc::rttiIs(state.report.image, state.base + lp::kPaletteVt, lp::kPaletteClass, 0, Reader{}, &why)) { if (!gateLog.id) { gateLog.id = lp::kPaletteClass; gateLog.why = why; } return false; }
    return lifeFixed("f.attr.get") && lifeFixed("f.color.read") && lifeFixed("f.color.readRgb") && lifeFixed("f.color.find");
}
static bool writeGates() {
    const char* why = nullptr;
    if (!rc::rttiIs(state.report.image, state.base + lp::kColorCommandVt, lp::kColorCommandClass, 0, Reader{}, &why)) { if (!gateLog.id) { gateLog.id = lp::kColorCommandClass; gateLog.why = why; } return false; }
    return readGates() && lifeFixed("f.alloc") && lifeFixed("f.color.cmd") && lifeFixed("f.agg.append") && fbodies(kStructureTable) && wbodiesOf(3);
}
static lc::Palette readOnce(uintptr_t root) {   // 15 unified_track_color::readOnce, its list accessors replaced by the object's own members
    lc::Palette p; p.project = root; uint32_t key = 0; uint16_t type = 0; int32_t count = 0; uintptr_t vt = 0, data = 0;
    if (!rdv(state.base + lp::kPaletteKey, key) || !key) { p.error = "palette_property_key_unreadable"; return p; }
    const uintptr_t find = lifeFixed("f.attr.get"); if (!find) { p.error = "track_color_original_profile_changed"; return p; }
    const uintptr_t entry = reinterpret_cast<uintptr_t>(reinterpret_cast<void* (*)(void*, uint32_t)>(callAddress(find))(reinterpret_cast<void*>(root + lp::kAttributes), key)); wcall();
    if (!entry || !rdv(entry + lp::kEntryType, type) || !(type & 2) || !rdv(entry + lp::kEntryValue, p.object) || !p.object) { p.object = 0; p.error = "existing_project_palette_unavailable_no_fallback_or_creation"; return p; }
    if (!rdv(p.object, vt) || vt != state.base + lp::kPaletteVt) { p.error = "existing_palette_UColorSet_role_unverified"; return p; }
    if (!rdv(p.object + lp::kPaletteCount, count) || count < 1 || count > 512) { p.error = "palette_count_outside_bound"; return p; }
    p.colors.resize(static_cast<size_t>(count));
    if (!rdv(p.object + lp::kPaletteData, data) || !data || !rd(data, p.colors.data(), p.colors.size() * 4)) { p.error = "palette_elements_or_count_changed"; return p; }
    p.available = true; p.error = nullptr; return p;
}
static lc::Palette readPalette(uintptr_t root) {   // 15 capture: two equal reads
    lc::Palette a = readOnce(root); const lc::Palette b = readOnce(root);
    if (!lc::samePalette(a, b)) { a.available = false; if (!a.error) a.error = b.error ? b.error : "palette_changed_during_read"; }
    return a;
}
static bool readIndex(uintptr_t obj, Index& out) {   // 15 readPrimary; false = a gate or key refused
    out = Index{}; uint32_t rgbKey = 0, overrideKey = 0;
    const uintptr_t read = lifeFixed("f.color.read"), readRgb = lifeFixed("f.color.readRgb"), find = lifeFixed("f.color.find");
    if (!read || !readRgb || !find || !rdv(state.base + lp::kColorRgbKey, rgbKey) || !rdv(state.base + lp::kColorOverrideKey, overrideKey) || !rgbKey || !overrideKey) return false;
    void* const list = reinterpret_cast<void*>(obj + lp::kAttributes);
    out.available = reinterpret_cast<bool (*)(void*, int*)>(callAddress(read))(reinterpret_cast<void*>(obj), &out.value); wcall(); if (!out.available) out.value = -1;
    out.hasRgb = reinterpret_cast<bool (*)(void*, uint32_t*)>(callAddress(readRgb))(reinterpret_cast<void*>(obj), &out.rgb); wcall();
    using Find = int (*)(void*, uint32_t);
    out.custom = reinterpret_cast<Find>(callAddress(find))(list, rgbKey) >= 0; wcall();
    out.overridden = reinterpret_cast<Find>(callAddress(find))(list, overrideKey) >= 0; wcall();
    return true;
}
static const char* capture(const Proj& p, uintptr_t target, Frame& out) {   // nullptr = read
    out = Frame{}; const int n = findNode(p, target - ttp::kGeneric); if (n < 1) return "track_color_track_ref_not_found";
    const PNode& x = p.n[n]; if (!isTrackNode(x)) return "track_color_target_class_unverified";
    out.target = target; out.parent = x.parentObj + ttp::kGeneric; out.primary = x.obj; out.folder = isFolderCls(x.cls);
    if (!rdv(x.obj + ttp::kContainer, out.collection) || !out.collection) return "track_color_collection_unverified";
    if (!readIndex(x.obj, out.index)) return "active_project_or_track_color_profile_mismatch";
    out.palette = readPalette(p.rootObj);
    return out.palette.available ? nullptr : "track_color_palette_unavailable";
}
static bool sameTarget(const Frame& a, const Frame& b) { return a.target == b.target && a.parent == b.parent && a.primary == b.primary && a.collection == b.collection && a.folder == b.folder && lc::samePalette(a.palette, b.palette); }
static void emit(FILE* f, const Frame* x) {
    if (!x) { fputs("null", f); return; }
    fprintf(f, "{\"track_ref\":\"%llx\",\"parent_ref\":\"%llx\",\"index_available\":%s,\"palette_index\":%d,\"custom_color_property_present\":%s,\"color_override_property_present\":%s}", static_cast<unsigned long long>(x->target),
            static_cast<unsigned long long>(x->parent), jb(x->index.available), x->index.value, jb(x->index.custom), jb(x->index.overridden));
}
static void opPalette(FILE* f, const char* op) {
    if (!needLevel(f, 2)) return;
    unsigned pid = 0; unsigned long long root = 0;
    if (const char* error = lc::parsePalette(argsOf(op), pid, root)) return refuse15(f, error);
    if (!lifeScope(f, pid, root, kFreshScope, kFreshScope)) return;
    if (!readTree(pNow, ls.g.activeRoot)) return refuse15(f, pNow.error);
    if (const char* busy = lifeBusy(ls.t, ls.h0)) return busy15(f, busy);
    bool gated = false; auto gates = [&] { NativeRegionCacheScope regions; gated = readGates(); };
    if (!H16_GUARD(gates, "host16_track_color_gates") || !gated) return gateRefusal(f, "track_color_original_profile_changed");
    lifeStart(); static lc::Palette p; auto read = [&] { NativeRegionCacheScope regions; p = readPalette(pNow.rootObj); };
    if (!H16_GUARD(read, "host16_track_color_palette")) return lifeFault(f, "w2_palette");
    wuse(); const bool same = freshProject(ls.g.activeRoot, ws.scopeEpoch), valid = p.available && same;
    fprintf(f, "\"ok\":true,\"read_only\":true,\"available\":%s,\"native_mutation_calls\":0,\"fallback_palette_creation_called\":false,\"global_AddTrack_configuration_changed\":false,\"palette_token\":", jb(valid));
    if (valid) fprintf(f, "\"%016llx\"", static_cast<unsigned long long>(lc::paletteToken(p, pid, static_cast<uintptr_t>(root)))); else fputs("null", f);
    fprintf(f, ",\"palette_ref\":\"%llx\",\"choices\":[", static_cast<unsigned long long>(p.object));
    for (size_t i = 0; valid && i < p.colors.size(); ++i) fprintf(f, "%s{\"palette_index\":%zu,\"native_color_uint32\":%u}", i ? "," : "", i, p.colors[i]);
    fputs("],\"error\":", f); js(f, valid ? nullptr : p.error ? p.error : "current_project_changed");
    fprintf(f, ",\"scope\":\"existing_project_UColorSet_native_indices_and_packed_values_not_color_space_conversion\",\"host_calls_this_request\":%llu,", state.hostCalls - lr.callsBefore);
    emitLevelMembers(f); fputs(",\"project_touched\":false,\"host_verified_on_build\":false}", f);
}
static void refuse(FILE* f, const char* why, const char* resolver = nullptr) { fputs("\"effect_verified\":false,", f); refuse15(f, why, resolver); }
static bool queue(const Frame& to, unsigned index) {   // the host's own command object, checked member by member before it is handed over
    uintptr_t macro = 1; if (!rdv(lr.agg + wf::kAggMacro, macro) || macro) return lifeFail("private_native_color_aggregate_unavailable", "the aggregate already holds something");
    const uintptr_t alloc = lifeFixed("f.alloc"), make = lifeFixed("f.color.cmd"), append = lifeFixed("f.agg.append"); if (!alloc || !make || !append) return lifeFail("private_native_color_aggregate_unavailable", "colour_gate_refused");
    const uintptr_t memory = reinterpret_cast<uintptr_t>(reinterpret_cast<void* (*)(size_t)>(callAddress(alloc))(0x40)); wcall(); if (!memory) return lifeFail("native_color_command_allocation_failed", nullptr);
    const uintptr_t made = reinterpret_cast<uintptr_t>(reinterpret_cast<void* (*)(void*, void*, int, void*)>(callAddress(make))(reinterpret_cast<void*>(memory), reinterpret_cast<void*>(to.primary), static_cast<int>(index), reinterpret_cast<void*>(to.collection))); wcall();
    uintptr_t vt = 0, track = 0, list = 0; uint16_t flags = 0; int32_t staged = -1;
    if (made != memory || !rdv(made, vt) || vt != state.base + lp::kColorCommandVt || !rdv(made + 0x20, flags) || flags != 5 || !rdv(made + 0x28, track) || track != to.primary || !rdv(made + 0x30, list) || list != to.collection ||
        !rdv(made + 0x38, staged) || staged != static_cast<int32_t>(index)) { return lifeFail("typed_native_palette_command_mismatch", "not released: its identity is unproven"); }
    reinterpret_cast<void (*)(void*, void*)>(callAddress(append))(reinterpret_cast<void*>(lr.agg - wf::kAggPrimaryInIface), reinterpret_cast<void*>(made)); wcall();   // takes our reference
    return (rdv(lr.agg + wf::kAggMacro, macro) && macro) || lifeFail("track_color_state_changed_before_submit", "the aggregate did not take the command");
}
static void opSet(FILE* f, const char* op) {
    if (!needLevel(f, 12)) return;
    static lc::ColorRequest q; static Frame before, fresh;
    if (const char* error = lc::parseColor(argsOf(op), q)) return refuse(f, error);
    if (!requestIdNow || lifeReceiptOpen()) return refuse(f, "canonical_track_color_request_and_idle_host_required");
    if (!lifeScope(f, q.pid, q.root, "active_project_or_track_color_profile_mismatch", nullptr)) return;
    const bool grouped = lifeTake(ls.t) && ls.h0.busy;
    if (ls.h0.busy && !grouped) return refuse(f, "idle_project_history_required");
    if (!readTree(sBefore, ls.g.activeRoot)) return refuse(f, "track_color_track_directory_unavailable", sBefore.error);
    if (const char* busy = lifeBusy(ls.t, ls.h0)) return busy15(f, busy);
    bool gated = false; auto gates = [&] { NativeRegionCacheScope regions; gated = writeGates(); };
    if (!H16_GUARD(gates, "host16_track_color_gates") || !gated) return gateRefusal(f, "active_project_or_track_color_profile_mismatch");
    if (const char* gate = editGateRefusal()) return refuse(f, gate, gateResolver(gate));
    lifeStart(); const char* why = nullptr; auto first = [&] { NativeRegionCacheScope regions; why = capture(sBefore, static_cast<uintptr_t>(q.target), before); };
    if (!H16_GUARD(first, "host16_track_color_read")) return lifeFault(f, "w12_color");
    wuse(); if (!why && q.index >= before.palette.colors.size()) why = "track_color_palette_index_out_of_range";
    if (why) return refuse(f, why);
    if (!before.folder && before.index.available && before.index.value == static_cast<int>(q.index)) {
        fputs("\"ok\":true,\"submitted\":false,\"effect_verified\":true,\"already_at_requested_value\":true,\"after\":", f); emit(f, &before);
        lifeTail(f); fputs(",\"project_touched\":false}", f); return;
    }
    auto stage = [&] {
        NativeRegionCacheScope regions; if (!lifeAggregate()) { lr.error = "private_native_color_aggregate_unavailable"; return; }
        if (!queue(before, q.index)) return;
        if (const char* now = capture(sBefore, static_cast<uintptr_t>(q.target), fresh)) lifeFail(now, nullptr);
        else if (!lc::samePalette(before.palette, fresh.palette)) lifeFail("track_color_palette_changed_before_submit", nullptr);
        else if (!sameTarget(before, fresh)) lifeFail("track_color_event_identity_changed", nullptr);
        else if (!sameIndex(before.index, fresh.index)) lifeFail("track_color_state_changed_before_submit", nullptr);
    };
    if (!H16_GUARD(stage, "host16_track_color_stage")) return lifeFault(f, "w12_color");
    if (!lr.error && !lifeStill()) lifeFail("track_color_state_changed_before_submit", "the project, its history or the user's state moved before Submit");
    static wchar_t label[96]; swprintf_s(label, L"Codex track palette index %u %llu", q.pid, requestIdNow);
    if (!lr.error) {   // 15: pending from here
        receipt() = Receipt{}; receipt().pending = true; receipt().pid = q.pid; receipt().root = ls.g.activeRoot; receipt().request = requestIdNow; receipt().before = before; receipt().previousEntry = ls.h0.top.entry; receipt().previousNode = ls.h0.top.node; wcscpy_s(receipt().label, label);
    }
    if (!lifeSubmit(label)) return lifeFault(f, "w12_color");   // the receipt stays: the outcome is unknown
    wuse();
    if (!lr.submitted) { receipt() = Receipt{}; ++ws.refusals; fputs("\"ok\":false,\"submitted\":false,\"submit_count\":0,\"effect_verified\":false,\"error\":", f); js(f, lr.error); fputs(",\"detail\":", f); js(f, lr.why); lifeTail(f); fputs(",\"project_touched\":false}", f); return; }
    auto last = [&] { NativeRegionCacheScope regions; receipt().afterRead = freshProject(ls.g.activeRoot, ws.scopeEpoch) && readTree(pNow, ls.g.activeRoot) && !capture(pNow, receipt().before.target, receipt().after); };
    if (!H16_GUARD(last, "host16_track_color_after")) return lifeFault(f, "w12_color");
    const bool hOk = lifeAfter(), owned = hOk && oneNewStep(ls.h0, ls.h1) && fullLabel(ls.h1.top) && sameLabel(ls.h1.top, label);
    if (owned) { receipt().entry = ls.h1.top.entry; receipt().node = ls.h1.top.node; }
    receipt().verified = owned && receipt().afterRead && sameTarget(receipt().before, receipt().after) && receipt().after.index.available && receipt().after.index.value == static_cast<int>(q.index);
    fold16::confirmSubmit222(ls.h0, ls.h1, label, receipt().verified && !grouped);
    if (receipt().verified) { noteOwned(ls.h1); ++scount.verified; }
    if (grouped && !owned) {   // 15 p0_track_color_operations.inc:347-370 with takeReplyFields: proven by the content, no step of our own, no receipt unless the effect is unknown
        const bool same = receipt().afterRead && sameTarget(receipt().before, receipt().after), done = same && receipt().after.index.available && receipt().after.index.value == static_cast<int>(q.index), unchanged = !done && same && sameIndex(receipt().before.index, receipt().after.index), unknown = !done && !unchanged;
        fprintf(f, "\"ok\":%s,\"submitted\":true,\"effect_verified\":%s,\"owned_history\":false,\"mutation_request_id\":\"%llu\",\"before\":", jb(done), jb(done), receipt().request); emit(f, &receipt().before); fputs(",\"after\":", f); emit(f, receipt().afterRead ? &receipt().after : nullptr);
        fprintf(f, ",\"recording\":true,\"undo_bracket\":\"unavailable_while_recording\",\"verified_by\":\"content_read_back\",\"receipt_kept\":%s,\"cubase_did_not_apply_while_recording\":%s,\"take_effect_unknown\":%s,\"effect_unknown_no_receipt\":false,\"error\":", jb(unknown), jb(unchanged), jb(unknown));
        js(f, done ? nullptr : unchanged ? "cubase_did_not_apply_the_edit_while_recording" : "edit_effect_unverified_while_recording_receipt_kept");
        if (before.folder) fputs(",\"children_colored\":false", f);
        fputs(",\"submit_count\":1", f); lifeTail(f); fprintf(f, ",\"result_unknown\":%s,\"project_touched\":true,\"host_verified_on_build\":false}", jb(unknown));
        if (!unknown) receipt() = Receipt{};
        return;
    }
    fprintf(f, "\"ok\":%s,\"submitted\":true,\"effect_verified\":%s,\"owned_history\":%s,\"mutation_request_id\":\"%llu\",\"before\":", jb(receipt().verified), jb(receipt().verified), jb(owned), receipt().request); emit(f, &receipt().before);
    fputs(",\"after\":", f); emit(f, receipt().afterRead ? &receipt().after : nullptr); fputs(",\"error\":", f); js(f, receipt().verified ? nullptr : "track_color_effect_or_history_unverified");
    if (before.folder) fputs(",\"children_colored\":false", f);
    fputs(",\"submit_count\":1,\"undo_label\":", f); jw(f, label); lifeTail(f); fprintf(f, ",\"result_unknown\":%s,\"project_touched\":true,\"host_verified_on_build\":false}", jb(!receipt().verified));
}
static void opFinish(FILE* f, const char* op, MoveFinish action) {   // 15 finish
    if (action == MoveFinish::Undo && !needLevel(f, 12)) return;
    unsigned pid = 0; unsigned long long root = 0, request = 0; const bool ack = action == MoveFinish::Acknowledge;
    if (!twc::parseControl(argsOf(op), pid, root, request, ack) || pid != GetCurrentProcessId() || !receipt().pending || receipt().pid != pid || receipt().root != static_cast<uintptr_t>(root) || request != receipt().request)
        return refuse(f, "exact_original_track_color_receipt_required");
    if (action != MoveFinish::Undo) {
        if (ack ? receipt().verified && !receipt().undoAttempted : !receipt().verified || receipt().undoAttempted) return refuse(f, "track_color_receipt_not_eligible_for_requested_release");
        receipt() = Receipt{}; ++scount.released;
        fprintf(f, "\"ok\":true,\"receipt_released\":true,\"effect_verified\":%s,\"history_command_called\":false,\"unknown_effect_acknowledged\":%s,\"host_calls_this_request\":0}", jb(!ack), jb(ack)); return;
    }
    static const char kNoUndo[] = "verified_track_color_after_and_owned_history_required_no_undo"; static Frame now;
    if (!lifeScope(f, pid, root, "exact_original_track_color_receipt_required", nullptr)) return;
    if (!receipt().entry || !receipt().afterRead || receipt().undoAttempted || ls.h0.top.entry != receipt().entry || ls.h0.top.node != receipt().node || !fullLabel(ls.h0.top) || !sameLabel(ls.h0.top, receipt().label) || !readTree(pNow, ls.g.activeRoot)) return refuse(f, kNoUndo);
    if (const char* busy = lifeBusy(ls.t, ls.h0)) return busy15(f, busy);
    lifeStart(); const char* why = nullptr; auto read = [&] { NativeRegionCacheScope regions; why = capture(pNow, receipt().before.target, now); };
    if (!H16_GUARD(read, "host16_track_color_read")) return lifeFault(f, "w12_color_undo");
    if (why || !sameTarget(receipt().after, now) || !sameIndex(receipt().after.index, now.index)) return refuse(f, kNoUndo);
    static CmdRun r; bool faulted = false; undoTop16(r, faulted, ls.h0, ls.t, pNow.token); receipt().undoAttempted = r.attempted;
    if (faulted) return lifeUndoFault(f, "w12_color_undo", r);
    const bool moved = r.executed && lifeAfter() && confirmMove(r, ls.h0, ls.h1, true, false) && ls.h1.top.entry == receipt().previousEntry && ls.h1.top.node == receipt().previousNode && ls.h1.redo.entry == receipt().entry;
    bool readBack = false; auto back = [&] { NativeRegionCacheScope regions; readBack = readTree(pNow, ls.g.activeRoot) && !capture(pNow, receipt().before.target, now); };
    if (r.executed && !H16_GUARD(back, "host16_track_color_after")) return lifeUndoFault(f, "w12_color_undo", r);
    const bool restored = moved && readBack && sameTarget(receipt().before, now) && sameIndex(receipt().before.index, now.index);
    if (restored) { ++scount.undone; if (Owned* o = ownedEntry(ls.h0, ls.h0.top)) o->undoWitness = ls.h1.token; }
    wuse(); fprintf(f, "\"ok\":%s,\"native_undo_called\":%s,\"effect_verified\":%s,\"receipt_released\":%s,\"after\":", jb(restored), jb(r.executed), jb(restored), jb(restored)); emit(f, readBack ? &now : nullptr);
    fputs(",\"error\":", f); js(f, restored ? nullptr : !r.executed ? r.why ? r.why : "edit_undo_not_executed" : "track_color_undo_outcome_unverified_reread_no_replay");
    fprintf(f, ",\"undo_route\":\"Edit|Undo command (host native)\",\"host_calls_this_request\":%llu,", state.hostCalls - lr.callsBefore); emitLevelMembers(f);
    fprintf(f, ",\"result_unknown\":%s,\"project_touched\":%s,\"host_verified_on_build\":false}", jb(r.attempted && !restored), jb(r.attempted));
    if (restored) receipt() = Receipt{};
}
}
