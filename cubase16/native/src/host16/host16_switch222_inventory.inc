// P222. Same categories as activeReceiptKinds, across all open projects, plus
// outstanding dispatches. Projection does not retire, retain, replay or clear
// a receipt. It deliberately does not treat a last, already settled Undo as live.
namespace switch222 {
namespace pr=wr::pr;
static void inventory(Inventory& out,const Registry& g) {
    rc::resetInPlace(out);
    // Mirror 15 bridgeResolveClosedProjectReceipts without destructive cleanup:
    // ignore a demonstrably closed project, not a missing or ambiguous owner.
    auto live=[&](uintptr_t root) { return !root || hits(g,root)!=0; };
    auto history=[&](const char* name,uint64_t id,const auto& item,bool owns,uint32_t which=1) {
        if (live(item.root)) out.witnessed(name,id,item,owns,which);
    };
    auto token=[&](const char* name,uint64_t id,uintptr_t root) {
        if (live(root)) out.add(name,id,root);
    };
    const auto& rename=wr::rr;
    if (rename.pending) history("track_rename_by_ref_including_unknown",rename.mutation,rename,
                                rename.owned && !rename.undoAttempted);
    const auto* color=wr::tcol::receiptSlot;
    if (color && color->pending) token("project_track_color_including_unknown",color->request,color->root);
    const auto& marker=wr::mrc;
    if (marker.request) history("marker_edit",marker.request,marker,marker.owned && !marker.undoAttempted);
    const auto& removed=wr::drc;
    if (removed.serial) history("midi_parts_delete_owned_or_unknown",removed.serial,removed,
                                removed.applied && !removed.unknown && !removed.undoAttempted);
    const auto& geometry=wr::grc;
    if (geometry.serial) history("part_geometry_applied_redo_or_unowned",geometry.serial,geometry,
                                 geometry.applied && !geometry.unknown && !geometry.undoAttempted);
    const auto& created=wr::p5::create33::receipt;
    if (created.serial) history("midi_part_create_owned_or_unknown",created.serial,created,
                                created.applied && !created.unknown && !created.undoAttempted);
    const auto& split=wr::split16::rec.r;
    if (split.serial) history("midi_part_split",split.serial,split,split.applied && !split.unknown && !split.undoAttempted);
    const auto& moved=wr::smr;
    if (moved.request) history("project_track_move",moved.request,moved,moved.owned && !moved.undoAttempted);
    const auto& edit=wr::ae::held;
    if (edit.request && !edit.undone && !(edit.owned && edit.verified && !edit.undoAttempted))
        history("Audio_event_geometry_applied_redo_or_unowned",edit.request,edit,edit.owned && !edit.undoAttempted);
    if (wr::ai::ownerEngine) {
        const auto& item=wr::ai::ownerEngine->receipt;
        if (wr::ai::ownerEngine->busy) out.add("audio_import_in_flight",item.id);
        else if (item.id && !(item.owned() && item.verified && !item.undoAttempt))
            history("headless_wav_import_owned_or_unknown",item.id,item,item.owned() && !item.undoAttempt);
    }
    const auto& points=wr::aw::receipt16;
    if (points.valid) history("existing_automation_points_including_undone_or_unowned",
                              points.serial,points,!points.unowned && !points.uncertain,points.undone?2u:1u);
    const auto& lane=wr::aw::laneReceipt;
    if (lane.valid) token("channel_automation_lane_creation",lane.number,lane.root);
    const auto* tempo=wr::tcmd::tempoReceiptSlot;
    if (tempo && tempo->valid) history("tempo_edit",tempo->o.request,tempo->o,tempo->owned && !tempo->undoTried);
    const auto* signature=wr::tcmd::sigReceiptSlot;
    if (signature && signature->valid) history("time_signature_edit",signature->o.request,signature->o,
                                              signature->owned && !signature->undoTried);
    if (pr::rip::pending) token("render_in_place_pending",pr::rip::pending->id,pr::rip::pending->root);
    if (pr::phrasePending()) out.add("phrase_render",0,pr::phraseScope.root);
    if (host16_insert_move::receiptOpen)
        token("insert_slot_move",pl::move::owned().id,host16_insert_move::receiptRoot);
    if (host16_plugin_select::receiptOpen)
        token("scoped_suppress_editor_load",pl::select::pending.request,host16_plugin_select::receiptRoot);
    if (host16_instrument_state::receiptOpen)
        token("instrument_preset_state",pp::inststate::pending()?pp::inststate::owned()->core.number:0,
              host16_instrument_state::receiptRoot);
    const auto& queued=wr::tcmd::job;
    uint64_t projectRequest=0;
    if (host16_ui::projectDispatch222(projectRequest)) out.add("project_ui_command_in_flight",projectRequest);
    if (queued.armed || queued.inFlight) out.add("native_command_dispatch_in_flight",queued.request,queued.root);
    const auto& drop=pp::filedrop::pending();
    if (drop.state==1 || drop.state==2) out.add("plugin_file_drop_in_flight",drop.request);
    if (host16_media::blocks()) out.add("track_preset_request_in_flight",host16_media::presetJob().id);
    if (pr::opn::busy()) out.add("project_open_in_flight",pr::opn::opening.request);
    if (pr::cls::pending.valid) out.add("project_close_in_flight",pr::cls::pending.request);
    if (bridge_edit::txr().on) out.add("native_transaction_in_flight",0);
    for (const auto& p:bridge_edit::parked()) out.parked(p.kind,p.serial);
}
// Callback boundaries repeat the same tests. Read the history only for a
// potential return to one specifically proven owner. The inactive project's
// history is never published as the active project's observation.
static bool sameHistoryHeads(const wr::History& a,const wr::History& b) {
    auto sameEntry=[](const wr::Entry& x,const wr::Entry& y) {
        return x.node==y.node && x.entry==y.entry && x.stateValue==y.stateValue && x.classOk==y.classOk &&
            x.label.ok==y.label.ok && x.label.truncated==y.label.truncated &&
            (!x.label.ok || !memcmp(x.label.text,y.label.text,sizeof(x.label.text)));
    };
    return a.ok && b.ok && !a.busy && !b.busy && a.root && a.root==b.root && a.impl==b.impl &&
        a.history && a.history==b.history && a.lastTime==b.lastTime && a.olderNode==b.olderNode &&
        wr::saveBoundaryEqual(a,b) && sameEntry(a.top,b.top) && sameEntry(a.redo,b.redo);
}
static bool historyWitness(Inventory& receiptSet,const Registry& g,uintptr_t target,bool submitting) {
    if (!receiptSet.raw.count || receiptSet.raw.overflow || receiptSet.raw.count>64 ||
        hits(g,target)!=1) return false;
    for (unsigned i=0;i<receiptSet.raw.count && i<64;++i) {
        const auto& row=receiptSet.items[i];
        if (!row.entryState || !row.entry || row.root!=target || !row.history || !row.label[0]) return false;
    }
    static wr::History history,first;
    bool got=false;
    auto body=[&] {
        NativeRegionCacheScope regions;
        if (submitting) { got=wr::readHistory(history,target); return; }
        // 15's historyMatches requires a verified entry, state and label, never
        // the length of the Undo chain. Read only the heads here, twice.
        wr::readHistoryOnce(first,target,true);
        if (!first.ok || !receiptSet.uniqueOwner(g,target,first)) return;
        wr::readHistoryOnce(history,target,true);
        got=sameHistoryHeads(first,history);
    };
    return H16_GUARD(body,"switch222_receipt_owner_history") &&
           got && receiptSet.uniqueOwner(g,target,history);
}
} // switch222
