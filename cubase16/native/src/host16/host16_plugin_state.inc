#pragma once
// P3 memory facts, included in pl. P2 is the sole instrument binding walk.
// Read-only evidence is deliberately distinct from SDK QI, serialization,
// editor visibility and the host's current selection-service answer.
struct StateView {
    uintptr_t wrapperRva=0;
    char wrapperRtti[128]{};
    bool observed=false;
    const char* why=nullptr;
    bool same(const StateView& v) const {
        return observed==v.observed && wrapperRva==v.wrapperRva && !strcmp(wrapperRtti,v.wrapperRtti) &&
               (why==v.why || (why && v.why && !strcmp(why,v.why)));
    }
};
static const char* slotFields(lc::Binding& b,bool deniedRecheck=false) {
    if(!pin(b.slot,b.instrument?facts::SynthDevice:facts::InsertDevice))
        return "slot_device_getter_unqualified";
    uintptr_t effect=0;
    if(!rdv(b.slot+mf::kSlotEffect,effect) || effect!=b.node) return "plugin_slot_device_changed";
    // The selector proxy is not called. +5e8 is observed as raw bits only;
    // +618 is the current integer index, never treated as an empty witness.
    if(!rdv(b.slot+mf::kSlotMode,b.mode) || !rdv(b.slot+0x610,b.category)) return "slot_mode_or_category_unreadable";
    b.hasIndices=rdv(b.slot+0x5e8,b.selectedRaw) && rdv(b.slot+0x618,b.currentRaw);
    if(!b.instrument) {
        uint32_t flags=0;
        b.editRestrictionKnown=pin(b.slot,facts::InsertRestricted) && rdv(b.slot+0x258,flags);
        if(b.editRestrictionKnown) b.editRestricted=(flags & 64u)!=0;
        if(!b.strip && ::host16_slot_kind::strip(b.mode,b.category)) return "channel_strip_preset_binding_unverified_on_16";
        if(deniedRecheck) return lc::kStale; // An unqualified mode-2 observation cannot advance to a CID read.
    }
    if(b.empty) return b.blank()?nullptr:"instrument_or_insert_empty_witness_inconsistent";
    if(!b.hasControl || !b.node || !b.controller || !b.controllerWrapper) return "controller_binding_unverified";
    if(const char* why=lc::readCid(Live{},b.node,b.cid)) return why;
    b.hasCid=true;
    return b.occupied()?nullptr:"plugin_identity_incomplete";
}
static const char* instrumentBinding(uintptr_t channel,lc::Binding& b) {
    mx::inst::Link link;
    b.instrument=true;
    if(const char* why=mx::inst::inspect(channel,link)) return why;
    b.slot=link.slot; b.verified=mx::inst::verified(link.kind); b.rolePresent=link.member;
    b.empty=!link.occupied; b.node=link.effect; b.controllerWrapper=link.wrapper;
    b.controller=link.controller; b.hasControl=link.bound;
    return slotFields(b);
}
// A slot of the folder "Modulators" whose object says so itself: type 2 and category 10 (static lane, modulation-r1).
static bool modulatorObject(uintptr_t slot,int index) {
    uint32_t type=0,category=0;
    return ::host16_slot_kind::isModulator(index) && rdv(slot+mf::kSlotMode,type) && rdv(slot+::host16_slot_kind::kCategoryInSlot,category) && ::host16_slot_kind::modulator(type,category);
}
static const char* insertBinding(uintptr_t channel,int index,lc::Binding& b,bool deniedRecheck=false) {
    uint8_t dying=0;
    if(!rdv(channel+mf::kChannelDying,dying) || (dying&mf::kChannelDyingBit)) return "insert_channel_detaching";
    static mw::Target t; rc::resetInPlace(t); t.channel=channel;
    b.strip=::host16_slot_kind::isStrip(index);
    b.slot=mw::insertSlotOf(t,index);
    if(!b.slot) return t.why?t.why:"missing_live_insert_slot";
    const mx::MixKids k=mx::kids(b.slot);
    if(!k.ok || !rdv(b.slot+mf::kSlotEffect,b.node)) return "insert_child_list_unavailable";
    b.rolePresent=true; b.verified=false;
    if(!b.node && !k.count) {b.empty=true; return slotFields(b,deniedRecheck);}
    if(!b.node || k.count!=1 || mx::childAt(k,0)!=b.node) return "insert_slot_child_is_not_the_bound_effect";
    uintptr_t vt=0;
    if(!rdv(b.node,vt) || vt!=state.base+mf::kInternalEffectVt0 || mx::classOf(b.node)<0)
        return "not_a_loaded_internal_vst_effect";
    if(!rdv(b.node+mf::kNodeHandler,vt) || vt!=state.base+mf::kHandlerVt ||
       !rdv(b.node+mf::kNodeAccess,vt) || vt!=state.base+mf::kAccessVt ||
       !rdv(b.node+facts::controllerOffset,b.controllerWrapper) || !mx::heapObject(b.controllerWrapper) ||
       !rdv(b.controllerWrapper,vt) || vt!=state.base+mf::kWrapperVt ||
       !rdv(b.controllerWrapper+mf::kWrapperController,b.controller) || !objectAddressOk(b.controller) ||
       !rdv(b.controller,vt) || !vt) return "insert_controller_wrapper_unverified";
    const bool missing=vt==state.base+mf::kMissingControllerVt, hostCode=vt>=state.base && vt<state.base+state.report.image.size;
    const bool builtIn=b.strip || modulatorObject(b.slot,index);   // kinds that Cubase itself may drive with a controller of its own
    if(missing || (hostCode && !builtIn)) return "plugin_missing_host_stand_in_controller";
    b.hasControl=true;
    return slotFields(b,deniedRecheck);
}
static void stateView(lc::Binding& b,StateView& view) {
    // F.node.component is a field observation, F.component.wrapper provides
    // the +28 read but no independent identity for the wrapper. Report its
    // runtime type and class RVA to allow later independent review. The
    // candidate component is never dereferenced or used for any call.
    uintptr_t vt=0;
    b.handlerTwo=rdv(b.node+0x488,vt) && vt==state.base+facts::handler2Vt;
    if(!rdv(b.node+facts::componentOffset,b.componentWrapper) || !mx::heapObject(b.componentWrapper) ||
       !rdv(b.componentWrapper,b.componentWrapperVt) || !vtableAddressOk(b.componentWrapperVt)) {
        view.why="component_wrapper_missing_or_unreadable"; return;
    }
    const auto info=rc::rttiOfVtable(state.report.image,b.componentWrapperVt,Reader{});
    if(!info.ok || info.thisOffset!=0 || !(view.wrapperRva=rvaOf(b.componentWrapperVt))) {
        view.why="component_wrapper_primary_rtti_unavailable"; return;
    }
    if(strlen(info.name)>=sizeof(view.wrapperRtti)) {view.why="component_wrapper_rtti_too_long";return;}
    memcpy(view.wrapperRtti,info.name,strlen(info.name)+1);
    if(!rdv(b.componentWrapper+0x28,b.component) || !mx::heapObject(b.component)) {
        view.why="candidate_component_unreadable"; return;
    }
    b.hasComponent=true; view.observed=true; view.why=lc::kStateReadBarrier;
}
// P2 R32: the instrument binding plus the component fields above, for one exact instance. An unreadable component is
// reported as absent, never as a refusal of the read.
static const char* instanceBinding(uintptr_t channel,lc::Binding& b) {
    if(const char* why=instrumentBinding(channel,b)) return why;
    StateView view;
    if(b.occupied()) stateView(b,view);
    return nullptr;
}
