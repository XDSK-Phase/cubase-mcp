#pragma once
// The expensive walks remain at the request boundaries. The values below were
// qualified by the initial registry/history/transport and Part reads. Refresh
// the local links and the actual call recipient after any callback, including
// between two fields in the same row. No extra host call, cache or UI action.
static bool midiLocalLinks(uintptr_t at, uintptr_t owner, uintptr_t previous, uintptr_t next) {
    uintptr_t left = 0, right = 0, x = 0;
    return at && owner && rdv(at+mr::kOwner,x) && x==owner &&
           rdv(at+mr::kPrev,left) && left==previous && rdv(at+mr::kNext,right) && right==next &&
           rdv(left ? left+mr::kNext : owner+mr::kListFirst,x) && x==at &&
           rdv(right ? right+mr::kPrev : owner+mr::kListLast,x) && x==at &&
           (!left || (rdv(left+mr::kOwner,x) && x==owner)) &&
           (!right || (rdv(right+mr::kOwner,x) && x==owner));
}
// A new shared neighbour may have joined this same list. Accept only a
// reciprocal current link on that exact owner; the final directory still
// rechecks the entire target path and all current members before Submit.
static bool midiPartLinks(const PartFrame& pf, uintptr_t list, bool follow) {
    const auto& b=pf.binding;
    if (midiLocalLinks(pf.partEvent,list,b.previous,b.next)) return true;
    if (!follow) return false;
    uintptr_t left=0,right=0;
    return rdv(pf.partEvent+mr::kPrev,left) && rdv(pf.partEvent+mr::kNext,right) &&
           left!=pf.partEvent && right!=pf.partEvent && (!left || left!=right) &&
           (!left || mr::heapObject(left)) && (!right || mr::heapObject(right)) &&
           midiLocalLinks(pf.partEvent,list,left,right);
}
static bool midiLocalPart(const PartFrame& pf, bool follow=false) {
    const auto& b=pf.binding;
    uintptr_t list=0, data=0; double g[3]{};
    return pf.ok && pf.partEvent && pf.partEvent+0x20==pf.partId && b.track && b.list && b.trackClass>=0 &&
           mr::trackClassPin(b.track)==b.trackClass && b.ownerList && rdv(b.track+mr::kOwner,list) && list==b.ownerList &&
           rdv(b.track+mr::kTrackPartList,list) && list==b.list &&
           mr::vtIs(list,0,mr::kListNodeVt,mr::kListNodeClass,0) &&
           midiPartLinks(pf,list,follow) && mr::isPartEvent(pf.partEvent) &&
           rdv(pf.partEvent+mr::kPeData,data) && data==pf.data && mr::heapObject(data) &&
           mr::vtIs(data,0,mr::kMidiPartVt,mr::kMidiPartClassName,0) &&
           rd(pf.partEvent+mr::kPeOffset,g,sizeof(g)) && g[0]==pf.offset && g[1]==pf.start && g[2]==pf.length;
}
static bool midiLocalEvent(const mr::MRow& row, const PartFrame& pf) {
    const auto* cls=row.sysex ? nullptr : mr::eventClass(row.at);
    return row.at && row.id==row.at+0x20 && mr::heapObject(row.at) &&
           (row.sysex ? mr::isSysex(row.at) : cls && cls->kind==row.kind) &&
           midiLocalLinks(row.at,pf.data,row.previous,row.next) &&
           mr::unchanged(row,pf.data,row.previous,row.next) && !mr::identityMismatch;
}
static bool midiLocalHistory(const History& h) {
    uintptr_t x=0; int32_t busy=0; uint32_t last=0;
    // Same state as the caller accepted at the start: a take's open group is its decision, not this check's.
    return h.ok && h.countsComplete && h.history && h.impl && h.primary &&
           rdv(h.primary+wf::kImplInRootPrimary,x) && x==h.impl &&
           rdv(h.impl+wf::kHistoryInImpl,x) && x==h.history &&
           rdv(h.history+wf::kHistoryCurrent,x) && x==h.top.node &&
           rdv(h.history+wf::kHistoryBusyCount,busy) && busy==h.busyCount &&
           rdv(h.history+wf::kHistoryGroup,x) && x==h.group &&
           rdv(h.history+wf::kHistoryLastTime,last) && last==h.lastTime &&
           (!h.top.node || (rdv(h.top.node+wf::kNodeEntry,x) && x==h.top.entry &&
                             rdv(h.top.node+wf::kNodeNewer,x) && x==h.redo.node));
}
// Re-read only certified fields of the same transport. No tempo/roll conversion,
// timeline walk or history walk. A rolling cursor by itself is not a takeover.
static bool midiLocalTransport(const TransportMemory& t) {
    uintptr_t x=0; unsigned char playing=0; BitValue rec{},cycle{};
    if (!t.main || !t.playing.read || !t.recording.read || t.recording.value || !t.cycleParameter.read ||
        !rdv(state.base+t16::transportSlot.rva16,x) || x!=t.main ||
        !rdv(t.main,x) || x!=state.base+t16::mainTable.rva16 ||
        !rdv(t.api,x) || x!=state.base+t16::apiTable.rva16 ||
        !rdv(t.playing.address,playing) || (playing!=0)!=t.playing.value ||
        !parameterBit(t.api+state.report.layout.recordParameterInApi,rec,"","") || rec.value ||
        !parameterBit(t.main+t16::cycleParameter.value16,cycle,"","") || cycle.value!=t.cycleParameter.value) return false;
    for (unsigned i=0; i<3; ++i) {
        const auto& m=t.models[i]; double value=0,scale=0; uint32_t kind=0;
        if (!m.ok || !rdv(m.address,x) || x!=state.base+t16::timeTable.rva16 ||
            !rdv(m.address+t16::timeValue.value16,x) || x!=state.base+t16::storedTimeTable.rva16 ||
            !rdv(m.address+t16::timeDescriptor.value16,kind) || kind!=m.kind ||
            !rdv(m.address+t16::timeDescriptor.value16+8,scale) || scale!=m.scale ||
            !rdv(m.address+t16::timeValue.value16+0x10,value) || !std::isfinite(value) ||
            ((i || !t.playing.value) && value!=m.stored)) return false;
    }
    return true;
}
struct MidiBoundary {
    const PartFrame& part;
    const TransportMemory& transport;   // kept for the caller; 15 compares neither transport nor focus while it stages (midi-part-mixed-edit.inc)
    const History& history;
    const unsigned long long epoch;
    const unsigned stage;
    const uintptr_t root, aggregate;
    uintptr_t context=0;
    bool follow=false;
    bool refuse(const char* why) const {
        run.why=why; return false;
    }
    bool current(const mr::MRow* target=nullptr) const {
        const auto signature=readSignature();
        // Even an aborted A-B-A observation must retire the old generation.
        observeScope(signature.ok?signature.manager:0,signature.ok?signature.active:0);
        uintptr_t x=0;
        if (!signature.ok || !sameSignature(signature,state.sigLast) || scopeRoot()!=root ||
            epoch!=state.scopeEpoch || !granted(stage) || !state.scopeNode ||
            !rdv(state.scopeNode+a16::nodeObject.value16,x) || x!=state.scopeObject)
            return refuse("midi_project_or_authority_changed_during_staging");
        if (!rdv(root,x) || x!=state.base+wf::kRootIfaceVtRva ||
            !rdv(root-wf::kRootIfaceInPrimary,x) || x!=state.base+wf::kRootPrimaryVtRva)
            return refuse("submit_project_is_not_the_active_mroot(would_reach_the_global_history)");
        if (!midiLocalHistory(history)) return refuse("midi_history_changed_during_staging");
        if (const auto* busy=hostBusyReason()) return refuse(busy);
        if (!setter_guard::mode0(aggregate))
            return refuse("midi_setter_needs_mode_zero_edit_or_fresh_detached_event");
        if (!midiLocalPart(part,follow)) return refuse("midi_part_owner_or_visible_shared_binding_changed_before_submit");
        if (context && (!wgate(context,"w.ctx.release",true) || !midiContextBelongs(context,part.partId,part.data)))
            return refuse("midi_context_or_submit_target_changed_during_staging");
        if (target && !midiLocalEvent(*target,part))
            return refuse("midi_stored_event_class_owner_links_or_value_changed_before_setter");
        return !mr::identityMismatch || refuse("midi_read_identity_mismatch");
    }
};
