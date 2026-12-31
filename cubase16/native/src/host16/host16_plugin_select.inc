#pragma once
// Plug-in load / clear (R32 lane "load"). Included in pl after the P3 reports. Two routes, as on 15:
//
// SetFx (Ask::direct): 15's DEFAULT load and its scoped clear (p0_background_plugin_load_native.inc). Virtual slot 138 of the
// slot object with openEditor=0, so the plug-in window stays closed whatever Cubase's preference says, and with
// skipDiscardQuestion on an occupied slot. The bridge then switches the slot on, as 15 does (:81-95).
// The selection service (PProjectUtilities@16 slot 8): 15's suppress_editor_window=false load and load_instrument. The host's own
// change handler runs SetFx, switches the slot on and opens the window if the preference says so. What it loaded is taken back
// by the selector's own setter with 0.0f (15 removeOwnedPluginFromSlot).
//
// Each request makes at most ONE changing call. An unproven outcome is kept in `pending` and blocks the next change until
// it is acknowledged (or its project is closed). A read reports what the slot holds and never releases it, as on 15.
// A slot that verifiably holds what it held before is a known result where 15 treats it as one.
// Nothing is sent twice and nothing is rolled back by the bridge.
namespace strip { static const char* menuMismatch(const lc::Scope&,const lc::Binding&,const lc::ClassID&); }
namespace select {
namespace hs = host16_plugin_select;
namespace mp16 = host16::mixer_write_profile;
enum class Action : unsigned char { Load, Clear };
static bool stripFingerprint(const lc::Scope&,const lc::Binding&,char (&)[164]);
struct Ask {
    Action action=Action::Load;
    lc::Scope scope;
    lc::ClassID cid;
    bool replace=false;
    bool requireEmpty=false;   // 15 :require_empty=1 of the insert wire
    bool direct=false;      // SetFx itself; otherwise the selection service
    bool parameters=false;  // 15 :with_parameters=, answered with null: another request reads them
    lc::Text stripBefore{}, stripSwitches{};
    bool sampleAfter=false;
    unsigned long long observation=0, expectedStripSlot=0;
};
struct Pending {   // valid while hs::receiptOpen
    Action action=Action::Load;
    lc::Scope scope;
    lc::ClassID cid;
    uintptr_t slot=0,node=0,controller=0;              // what the slot held before; no node = it was empty
    uintptr_t loadedNode=0,loadedController=0;         // the instance the submitting request itself read back
    unsigned long long request=0;
    bool original(const lc::Binding& b) const {return node?b.occupied() && b.node==node && b.controller==controller:b.blank();}
    bool loaded(const lc::Binding& b) const {return loadedNode && b.occupied() && b.node==loadedNode && b.controller==loadedController;}
};
static Pending pending;
static void settle() {pending=Pending{}; hs::receiptOpen=false; hs::receiptRoot=0;}
static void withdraw() {hs::evidence=0; hs::ticket=0;}   // only after a host fault or when the service or its code is not the known one; anything else refuses its own request, as on 15
static unsigned long long submissions=0;
// 15 takes a load into an EMPTY slot back by receipt: it empties the slot again if the slot still holds the instance that
// load put there (p0_background_plugin_load_native.inc 647-669, plugin_slot_operations.inc remove, instrument_load.inc
// unload_instrument). Same here: the last 16 verified loads (15 keeps 16 receipts too). A record blocks nothing.
struct Made {unsigned long long number=0; lc::Scope scope; lc::ClassID cid; uintptr_t slot=0,node=0,controller=0; bool direct=false;};
static Made made[16];
static unsigned madeNext=0;
static constexpr const char kTakeBack[]="undo_scoped_plugin_load";
static bool samePlace(const lc::Scope& a,const lc::Scope& b) {
    return a.pid==b.pid && a.root==b.root && a.epoch==b.epoch && a.serial==b.serial && a.instrument==b.instrument && a.slot==b.slot;
}
// Another edit's result is still open: the 15 refusal names (p0_background_plugin_load_native.inc 572, 414).
static constexpr const char kPeerLoad[]="resolve_pending_changes_before_SetFx",kPeerClear[]="resolve_pending_changes_before_SetFx_clear";

// ── grammar ──
static bool take(lc::Text& text,lc::Text literal) {
    if(text.substr(0,literal.size())!=literal) return false;
    text.remove_prefix(literal.size()); return true;
}
static bool shortTrack(lc::Text& text,lc::Scope& scope) {   // the 15 short form "<epoch>-<serial>:"
    const auto end=text.find(':'); if(end==lc::Text::npos) return false;
    const auto id=text.substr(0,end); const auto dash=id.find('-');
    if(dash==lc::Text::npos || !lc::number(id.substr(0,dash),scope.epoch,16) || !scope.epoch ||
       !lc::number(id.substr(dash+1),scope.serial) || !scope.serial) return false;
    text.remove_prefix(end+1); return true;
}
static bool address(lc::Text text,lc::Scope& scope) {   // section=Strips:slot=0..5 beside the sections of an insert and an instrument
    return lc::scopedAddress(text,scope,true,true);
}
static const char* section(const lc::Scope& s) {return s.instrument?"Synth": ::host16_slot_kind::isStrip(s.slot)?"Strips": ::host16_slot_kind::isModulator(s.slot)?"Modulators":"Inserts";}
static bool modulatorSlot(const lc::Scope& s) {return !s.instrument && ::host16_slot_kind::isModulator(s.slot);}
static bool modulatorSlotsOpen() {
    return md::slotRouteOpen();
}
static bool hex16(lc::Text text,uint64_t& value) {
    value=0;
    if(text.size()!=16) return false;
    for(char c:text) {const int d=lc::ClassID::digit(c); if(d<0) return false; value=value<<4|static_cast<unsigned>(d);}
    return true;
}
static const char* parseChange(lc::Text name,lc::Text text,const char* op,Ask& ask);
static const char* parse(const char* op,size_t n,Ask& ask) {
    ask=Ask{};
    lc::Text text(op+n);
    constexpr lc::Text marker=":observation=";
    uint64_t ticket=0;
    if(const auto at=text.rfind(marker); at!=lc::Text::npos) {
        if(!hex16(text.substr(at+marker.size()),ticket) || !ticket) return "invalid_plugin_request";
        text=text.substr(0,at);
    }
    constexpr lc::Text expected=":expected_strip_slot=";
    if(const auto at=text.rfind(expected); at!=lc::Text::npos) {
        if(!lc::number(text.substr(at+expected.size()),ask.expectedStripSlot,16) ||
           !ask.expectedStripSlot) return "invalid_plugin_request";
        text=text.substr(0,at);
    }
    constexpr lc::Text switches=":strip_switches=";
    if(const auto at=text.rfind(switches); at!=lc::Text::npos) {
        const auto bits=text.substr(at+switches.size());
        if(bits.size()!=2 || bits.find_first_not_of("01-")!=lc::Text::npos || bits=="--")
            return "invalid_strip_switch_witness";
        ask.stripSwitches=bits;
        text=text.substr(0,at);
    }
    // A bound strip replacement carries both the service identity and the archived processor digest.
    constexpr lc::Text proof=":strip_before=";
    if(const auto at=text.rfind(proof); at!=lc::Text::npos) {
        auto word=text.substr(at+proof.size());
        ask.sampleAfter=take(word,"capture.");
        if(word.size()!=99 && word.size()!=162) return "invalid_strip_replacement_proof";
        ask.stripBefore=word;
        text=text.substr(0,at);
    }
    if(!ask.stripSwitches.empty() && ask.stripBefore.empty()) return "invalid_strip_switch_witness";
    const char* why=parseChange(lc::Text(op,n),text,op,ask);
    if(!why && ask.expectedStripSlot && !::host16_slot_kind::isStrip(ask.scope.slot))
        return "invalid_plugin_request";
    if(!why && !ask.stripBefore.empty() && (!host16::strip::kReplacementObserved ||
       !mw::stripPresetOpen() || !ask.direct || !ask.replace || ask.action!=Action::Load ||
       !ask.expectedStripSlot || !ask.scope.node || !ask.scope.controller ||
       !::host16_slot_kind::isStrip(ask.scope.slot))) return "strip_replace_not_available_or_unbound";
    ask.observation=ticket;
    return why;
}
static const char* parseChange(lc::Text name,lc::Text text,const char* op,Ask& ask) {
    const size_t n=name.size();
    const lc::Text whole(op,n+text.size());
    if(text.empty() || text.front()!=':') return "invalid_plugin_request";
    text.remove_prefix(1);
    ask.action=name=="clear_scoped_plugin_slot"?Action::Clear:Action::Load;
    const bool silent=name==hs::kSilentInsert || name==hs::kSilentSynth;
    const bool instrument=name=="load_instrument" || name==hs::kSilentSynth;
    ask.direct=silent || ask.action==Action::Clear;
    ask.parameters=silent && whole.rfind(":with_parameters=")!=lc::Text::npos;
    lc::scoped::Request old;
    if(lc::parseScoped(whole,old)) {
        const auto& s=old.scope;   // 15's own wires. A load of this form always asks for a closed editor, whatever its name
        ask.direct=true;
        ask.requireEmpty=old.requireEmpty;
        ask.replace=ask.action==Action::Load && !old.requireEmpty;   // 15 replaces what the slot holds unless :require_empty=1
        ask.scope={s.pid,s.serial,s.root,s.epoch,old.kind==lc::scoped::TargetKind::Instrument,s.index};
        if(ask.scope.instrument) ask.scope.slot=-1;
        ask.scope.node=old.expectedInstance;   // optional, as on 15: without it the class decides
        return ask.cid.parse(s.cid)?nullptr:"invalid_plugin_request";
    }
    if(ask.action==Action::Load && !silent && text.substr(0,13)!="expected_pid=") {
        // 15: insert_plugin:<epoch>-<serial>:<slot>:<cid>, load_instrument:<epoch>-<serial>:<cid>
        if(!shortTrack(text,ask.scope)) return "invalid_plugin_request";
        ask.scope.instrument=instrument;
        if(!instrument) {
            unsigned slot=0; const auto end=text.find(':');
            if(end==lc::Text::npos || !lc::number(text.substr(0,end),slot) || slot>15) return "invalid_plugin_request";
            ask.scope.slot=static_cast<int>(slot); text.remove_prefix(end+1);
        }
        return ask.cid.parse(text)?nullptr:"invalid_plugin_request";
    }
    const auto at=text.find(":cid=");
    if(at==lc::Text::npos || !address(text.substr(0,at),ask.scope)) return "invalid_plugin_request";
    lc::Text rest=text.substr(at+5);
    if(rest.size()<32 || !ask.cid.parse(rest.substr(0,32))) return "invalid_plugin_request";
    rest.remove_prefix(32);
    if(ask.action==Action::Load) {   // :replace=1 takes any slot, as 15; an instance it names must still be there. Without it the slot must be empty
        ask.replace=take(rest,":replace=1");
        if(silent && !take(rest,":suppress_editor_window=1")) return "invalid_plugin_request";
        const bool none=!ask.scope.node && !ask.scope.controller;
        return !rest.empty() || ask.scope.instrument!=instrument || !(ask.replace || none)?"invalid_plugin_request":nullptr;
    }
    if(!take(rest,":discard_state=1")) return "invalid_plugin_request";
    // As on 15 the instance is optional and no word for a dialog is needed (facade.py plugin_remove, supports_scoped_clear).
    take(rest,":allow_foreground_ui=1");
    return rest.empty() && !ask.scope.node==!ask.scope.controller?nullptr:"invalid_plugin_request";
}

// ── the slot, from memory ──
static uintptr_t channelOf(unsigned serial,const char*& why) {
    mx::resetRequest();
    if(!mx::pinsOk()) {why=mx::pinFailure; mx::setMismatch(why); return 0;}
    static mx::MixRoot root;
    mx::findRoot(root);
    if(root.error) {why=root.error; return 0;}
    uintptr_t want=0,wantVt=0,vt=0;
    for(unsigned i=0;i<mx::handleCount;++i) if(mx::handles[i].serial==serial) {want=mx::handles[i].primary; wantVt=mx::handles[i].vt0; break;}
    bool listed=false;
    for(unsigned i=0;want && i<root.ch.count && !listed;++i) listed=mx::childAt(root.ch,i)==want;
    uint8_t dying=0;
    if(!listed || !rdv(want,vt) || vt!=wantVt || mx::classOf(want)<0 || !rdv(want+mf::kChannelDying,dying) || (dying&mf::kChannelDyingBit)) {
        why="track_no_longer_present"; return 0;
    }
    return want;
}
// A rack instrument's channel (VSTSynthChannel) has no row of its own in the maps. It is used only when its live vtable
// answers slot 158 with the SAME getter that the three track-instrument classes have (F.channel.synthslot.*: 19 bytes,
// returns [channel+1708h]), and that member is an ASynthSlot that is this channel's child exactly once. Memory only.
struct RackSeen {uintptr_t getterRva=0,memberClassRva=0; unsigned children=0,hits=0; bool body=false;};
static RackSeen rackSeen;
static const char* rackBinding(uintptr_t channel,uintptr_t vtable,lc::Binding& b) {
    constexpr const char* unproven="rack_instrument_slot_route_unverified";
    const auto& row=facts::targets[facts::InstrumentChannel];
    rackSeen=RackSeen{};
    b.instrument=true;
    uintptr_t getter=0,vt=0;
    if(!rdv(vtable+row.slot*sizeof(uintptr_t),getter)) return unproven;
    if(getter>=state.base && getter<state.base+state.report.image.size) rackSeen.getterRva=getter-state.base;
    if(rackSeen.getterRva!=row.targetRva) return unproven;
    unsigned char code[64];
    if(row.bodyLength>sizeof(code) || !rd(getter,code,row.bodyLength)) return unproven;
    if(!(rackSeen.body=cg::fnv1a64(code,row.bodyLength)==row.bodyFnv)) return unproven;
    if(!rdv(channel+mx::inst::kSynthSlot,b.slot) || !b.slot || mx::classOf(b.slot)<0 || !rdv(b.slot,vt)) return unproven;
    if(vt>=state.base && vt<state.base+state.report.image.size) rackSeen.memberClassRva=vt-state.base;
    if(rackSeen.memberClassRva!=mx::inst::kSynthSlotClass) return unproven;
    const mx::MixKids k=mx::kids(channel);
    if(!k.ok) return "instrument_children_unavailable";
    rackSeen.children=k.count;
    for(unsigned i=0;i<k.count;++i) if(mx::childAt(k,i)==b.slot) ++rackSeen.hits;
    if(rackSeen.hits!=1) return unproven;
    b.rolePresent=true;
    const mx::MixKids nested=mx::kids(b.slot);
    if(!nested.ok || !rdv(b.slot+mf::kSlotEffect,b.node)) return "instrument_slot_effect_unreadable";
    if(!b.node && !nested.count) {b.empty=true; return slotFields(b);}
    if(!b.node || nested.count!=1 || mx::childAt(nested,0)!=b.node) return "instrument_child_disagrees_with_effect";
    if(mx::classOf(b.node)<0 || !rdv(b.node,vt) || vt!=state.base+mf::kInternalEffectVt0) return "instrument_effect_class_unavailable";
    if(!rdv(b.node+mf::kNodeHandler,vt) || vt!=state.base+mf::kHandlerVt || !rdv(b.node+mf::kNodeAccess,vt) || vt!=state.base+mf::kAccessVt ||
       !rdv(b.node+mf::kNodeAccess+mf::kAccessWrapper,b.controllerWrapper) || !mx::heapObject(b.controllerWrapper) ||
       !rdv(b.controllerWrapper,vt) || vt!=state.base+mf::kWrapperVt ||
       !rdv(b.controllerWrapper+mf::kWrapperController,b.controller) || !objectAddressOk(b.controller) || !rdv(b.controller,vt) || !vt)
        return "instrument_controller_unavailable";
    if(vt>=state.base && vt<state.base+state.report.image.size) return "instrument_missing_or_host_stand_in";
    b.hasControl=true;
    return slotFields(b);
}
static const char* bind(const lc::Scope& s,lc::Binding& b) {
    rc::resetInPlace(b);
    const char* why=nullptr;
    const uintptr_t channel=channelOf(s.serial,why);
    if(!channel) return why;
    b.channel=channel;
    if(s.instrument) {
        uintptr_t vt=0;
        if(!rdv(channel,vt)) return "channel_class_unreadable";
        const uintptr_t rva=vt-state.base;
        if(rva==mx::inst::kRackClass) why=rackBinding(channel,vt,b);
        else {
            if(!mx::inst::supported(rva)) return "instrument_slot_key_absent";
            if((why=pinsForChannel(channel,rva))!=nullptr) return why;
            why=instrumentBinding(channel,b);
        }
    } else {
        why=insertBinding(channel,s.slot,b);
        // 15 calls a slot a channel strip slot only for mode 2 AND category 4..9 (p0-slot-operations.inc,
        // p0_insert_slots_native.inc). A live 16 insert reads mode 2 with category 0; the slot here was reached through
        // the channel's single "Inserts" folder. The other lanes' mode-2 refusals are not changed.
        if(b.mode==2 && b.slot && b.rolePresent) {
            if(!b.strip && b.category>=4 && b.category<=9) return "channel_strip_slot_is_not_an_insert";
            if(b.empty) why=b.blank()?nullptr:"instrument_or_insert_empty_witness_inconsistent";
            else if(b.hasControl) {
                why=lc::readCid(Live{},b.node,b.cid);
                if(!why) {b.hasCid=true; if(!b.occupied()) why="plugin_identity_incomplete";}
            }
        }
    }
    if(!why && !typedSelector(b.slot)) why="unsupported_effect_type_parameter";
    return why;
}
static bool sameBinding(const lc::Binding& a,const lc::Binding& b) {return a.same(b);}
static bool stableBinding(const lc::Scope& s,lc::Binding& b,const char*& why) {   // two complete walks that agree
    static lc::Binding again;
    bool same=false;
    auto body=[&]{
        NativeRegionCacheScope regions;
        why=bind(s,b);
        if(why) return;
        why=bind(s,again);
        same=!why && sameBinding(b,again);
        if(!why && !same) why=lc::kStale;
    };
    if(!H16_GUARD(body,"host16_plugin_select_slot")) {why="read_chain_guarded_read_fault"; return false;}
    return same;
}

// ── the calls ──
static bool gate(uintptr_t object,hs::Index i,uintptr_t vtable=0) {
    const auto& t=hs::kTargets[i];
    ++gateLog.checked;
    const char* why="callee_object_not_in_committed_memory";
    if(vtable || objectAddressOk(object)) {
        const auto g=cg::check(state.report.image,state.base,object,&t,true,Reader{},vtable);
        if(g.ok) return true;
        why=g.why;
        if(!gateLog.id && g.seen.rttiOk) memcpy(gateLog.rtti,g.seen.rtti,sizeof(gateLog.rtti));
    }
    if(!gateLog.id) {gateLog.id=t.id; gateLog.why=why; gateLog.object=object;}
    return false;
}
static hs::Index setFxRow(const lc::Binding& b) {return b.instrument?hs::SetFxSynth:hs::SetFxInsert;}
static bool setFxOk(const lc::Binding& b) {   // the live slot object's class, table entry and body, and the functions behind it
    if(!gate(b.slot,setFxRow(b))) return false;
    static unsigned char code[2048];
    for(const auto& p:hs::kSetFxBodies)
        if(p.size>sizeof(code) || !rd(state.base+p.rva,code,p.size) || cg::fnv1a64(code,p.size)!=p.digest) {
            if(!gateLog.id) {gateLog.id=hs::kTargets[setFxRow(b)].id; gateLog.why="setfx_inner_body_differs"; gateLog.object=b.slot;}
            return false;
        }
    return true;
}
static bool tableOk(Action action,uintptr_t slot) {   // the image tables, before anything is obtained
    const uintptr_t vt=state.base+hs::kServiceVt;
    return gate(0,hs::Release,vt) && gate(0,hs::Selected,vt) &&
           (action==Action::Load?gate(0,hs::Select,vt):gate(slot+0x5b8,hs::Clear));
}
struct Uid {uintptr_t vt=0; lc::ClassID id;};   // 15 NativePluginUID: vtable word, 16 bytes
static_assert(sizeof(Uid)==24,"NativePluginUID layout");
struct Trace {
    unsigned started=0,returned=0;
    int32_t lookupResult=-1,getBefore=-1,getAfter=-1,setResult=-1;
    uint32_t releaseResult=0;
    uintptr_t device=0;                    // SetFx: what it returned
    int stripPowerBefore=-1, stripEditorBefore=-1;  // Outgoing instance, before SetFx retargets its proxies.
    bool powerSubmitted=false;
    const char* powerWhy=nullptr;
    bool obtained=false,released=false,foreign=false,differs=false,submitted=false,submitReturned=false,readAfter=false;
    lc::ClassID uidBefore,uidAfter;
    const char* why=nullptr;
    long long submitAt=0,submitEnd=0,powerUs=0;   // SetFx only, microseconds
    const char* detail=nullptr;            // what this bridge saw behind a name of 15 that covers several reasons
};
static long long microseconds() {
    static LARGE_INTEGER perSecond{};
    if(!perSecond.QuadPart) QueryPerformanceFrequency(&perSecond);
    LARGE_INTEGER now{}; QueryPerformanceCounter(&now);
    return now.QuadPart/perSecond.QuadPart*1000000+now.QuadPart%perSecond.QuadPart*1000000/perSecond.QuadPart;
}
template<class Call> static void counted(Trace& t,Call call) {++t.started; mw::mcall(); call(); ++t.returned;}
static uintptr_t obtain(Trace& t) {
    const uintptr_t broker=state.base+calls::facts::kStaticContextRva+wr::wf::kBrokerInContext;
    if(!wr::wbodiesOf(3)) {t.differs=true; t.why="component_registry_body_mismatch"; return 0;}
    const uintptr_t fn=wr::wtarget(broker,"w.broker.lookup");
    if(!fn) {t.differs=true; t.why="broker_lookup_call_gate_refused"; return 0;}
    void* out=nullptr;
    counted(t,[&]{t.lookupResult=reinterpret_cast<wr::LookupFn>(callAddress(fn))(reinterpret_cast<void*>(broker),hs::kServiceIid,&out);});
    const auto service=reinterpret_cast<uintptr_t>(out);
    if(!service) {t.why="plugin_selection_service_unavailable"; return 0;}
    t.obtained=true;
    // An object of another class is never called, not even to release it: the request latches instead.
    if(t.lookupResult!=0 || !gate(service,hs::Release)) {t.foreign=t.differs=true; t.why="plugin_selection_service_identity_differs"; return 0;}
    return service;
}
static void release(uintptr_t service,Trace& t) {
    if(!gate(service,hs::Release)) {t.differs=true; if(!t.why) t.why="plugin_selection_service_release_refused"; return;}
    counted(t,[&]{t.releaseResult=reinterpret_cast<wr::ReleaseFn>(callAddress(state.base+hs::kTargets[hs::Release].targetRva))(reinterpret_cast<void*>(service));});
    t.released=true;
}
static bool selected(uintptr_t service,uintptr_t slot,Trace& t,int32_t& result,lc::ClassID& id) {
    using Fn=int32_t(*)(void*,void*,void*);
    if(!gate(service,hs::Selected)) {t.differs=true; t.why="plugin_selection_call_gate_refused"; return false;}
    Uid uid; uid.vt=state.base+facts::fuidVt;
    counted(t,[&]{result=reinterpret_cast<Fn>(callAddress(state.base+hs::kTargets[hs::Selected].targetRva))(
        reinterpret_cast<void*>(service),reinterpret_cast<void*>(slot+0x5b8),&uid);});
    if(uid.vt!=state.base+facts::fuidVt) {t.differs=true; t.why="plugin_selection_result_layout_differs"; return false;}
    id=uid.id; return true;
}
// 15: 0 = a plug-in is selected and its id written; empty = the id stays zero and, for an INSERT, the code is 1. For an
// instrument 15 takes any code (p0_background_plugin_load_native.inc:190, instrument_load.inc:368-371).
static bool agrees(const lc::Binding& b,int32_t result,const lc::ClassID& id) {
    return b.blank()?(b.instrument || result==1) && !id.present():b.occupied() && result==0 && id==b.cid;
}

// ── one request ──
struct Frame {
    Registry project;
    TransportMemory transport;
    wr::History history;
    mw::MixHists mix;
    wr::History mixRows[mw::kMaxMixHistories];
    lc::Binding slot;
    unsigned long long epoch=0;
    bool historyRead=false;
};
static Frame frame;
static bool projectOpen(const Registry& g,uintptr_t root) {
    for(const auto& p:g.projects) if(p.root==root) return true;
    return false;
}
// 15's conditions for a slot change, and no others: the transport can be read and Cubase shows no question
// (p0_background_plugin_load_native.inc 413, 471, 621, 689). A take, an open history group, a new history entry, a held mouse
// button or a text caret do not refuse. The slot's own content is compared again right before the call and proves the result.
static const char* busyNow(const TransportMemory& t) {
    if(!t.recording.read) return "recording_state_unreadable";
    return hostBusyReason();
}
static bool stillFree(uintptr_t root,const Frame& x) {
    static TransportMemory t;
    return wr::freshProject(root,x.epoch) && guardedTransportMemory(t,root) && t.recording.read &&
           !hostBusyReason() && wr::granted(1);
}
// Everything a host call of this lane stands on. false = answered.
// transport = false: the editor operations. 15 answers them before its recording check (:609-613, the check is :621).
static bool open(FILE* f,lc::Scope& scope,Frame& x,bool transport=true) {
    if(const char* why=hostCallRefusal()) {mw::mrefuse(f,why); return false;}
    gateLogReset();
    if(!guardedRegistry(x.project)) {
        if(x.project.identityMismatch) latch("4_registry",x.project.error);
        mw::mrefuse(f,x.project.error?x.project.error:"registry_unavailable"); return false;
    }
    if(!scope.pid) scope.pid=GetCurrentProcessId();        // the 15 short form names neither; its epoch and serial
    if(!scope.root) scope.root=x.project.activeRoot;       // belong to exactly one project of this process
    lc::Context c; c.pid=GetCurrentProcessId(); c.project=x.project.activeRoot; c.epoch=mx::epoch;
    if(const char* why=lc::verifyAddress(scope,c)) {mw::mrefuse(f,why); return false;}
    if(mx::handlesRoot!=scope.root) {mw::mrefuse(f,"plugin_channel_epoch_or_serial_unavailable","inspect_mixer_channel_state gives the track_id of each channel"); return false;}
    if(hs::receiptOpen && !projectOpen(x.project,pending.scope.root)) settle();   // its slot is gone with its project
    if(transport && !guardedTransportMemory(x.transport,scope.root)) {mw::mrefuse(f,"transport_state_unavailable"); return false;}
    x.historyRead=wr::guardedHistory(x.history,scope.root);   // reported, never a condition, as the MixConsole history below
    if(const char* busy=transport ? busyNow(x.transport) : hostBusyReason()) {mw::mbusy(f,busy); return false;}
    x.epoch=state.scopeEpoch;
    const char* why=nullptr;
    const bool stable=stableBinding(scope,x.slot,why);
    if(mx::mismatch) {
        latch("plugin_select",mx::mismatchWhy?mx::mismatchWhy:"mixer_read_identity_mismatch"); mw::mdrop("mixer_identity_mismatch");
        mw::mrefuse(f,mx::mismatchWhy?mx::mismatchWhy:"mixer_read_identity_mismatch"); return false;
    }
    if(!stable) {
        char seen[260]; const bool rack=why && !strcmp(why,"rack_instrument_slot_route_unverified");
        if(rack) snprintf(seen,sizeof(seen),",\"rack_observation\":{\"slot158_rva\":\"0x%llx\",\"getter_body_ok\":%s,\"member_class_rva\":\"0x%llx\",\"children\":%u,\"slot_is_child\":%u}",
                          static_cast<unsigned long long>(rackSeen.getterRva),jb(rackSeen.body),static_cast<unsigned long long>(rackSeen.memberClassRva),rackSeen.children,rackSeen.hits);
        mw::mrefuse(f,why?why:lc::kStale,nullptr,rack?seen:nullptr); return false;
    }
    if((scope.node && scope.node!=x.slot.node) || (scope.controller && scope.controller!=x.slot.controller)) {
        mw::mrefuse(f,plugin_target_guard::instanceChanged); return false;
    }
    return true;
}
// Repeated immediately before the changing call: project, ladder, transport, history, user, and the same slot content.
static const char* unchanged(const Ask& ask,const Frame& x) {
    NativeRegionCacheScope regions;
    static lc::Binding b;
    mw::mcheck();
    if(mw::ms.level<1 || x.epoch!=state.scopeEpoch || mw::ms.grantEpoch!=state.scopeEpoch || hostCallRefusal()) return "write_permission_changed_before_submit";
    if(wr::moves11::peerPending()) return ask.action==Action::Load?kPeerLoad:kPeerClear;
    if(!stillFree(ask.scope.root,x)) return "project_transport_or_host_changed_before_submit";
    if(mx::handlesRoot!=ask.scope.root || mx::epoch!=ask.scope.epoch) return "project_or_channel_changed";
    if(bind(ask.scope,b) || !sameBinding(b,x.slot)) return "project_or_channel_changed";
    return nullptr;
}
// ── SetFx ──
struct SetFxParams {   // 15 p0_background_plugin_load_profile.hpp; the same block on 16 (R20-F F.params)
    Uid cid;
    uint8_t finishFlag=0,openEditor=0,skipDiscardQuestion=0,normalLifecycle=1;
    uint32_t pad=0;
    uintptr_t inputLanes=0,outputLanes=0;
};
static_assert(sizeof(SetFxParams)==0x30 && offsetof(SetFxParams,openEditor)==0x19 && offsetof(SetFxParams,skipDiscardQuestion)==0x1a &&
              offsetof(SetFxParams,normalLifecycle)==0x1b && offsetof(SetFxParams,inputLanes)==0x20 && offsetof(SetFxParams,outputLanes)==0x28,"SetFx block");
// A switch of the slot, read through the member's own link. As on 15 the slot's member is taken as it is; that the link ends in
// THIS plug-in's value with the member's tag is what proves it (live, the member's own owner and tag are not filled in).
static int slotSwitch(const lc::Binding& b,uintptr_t member,uint32_t tag) {
    uintptr_t value=0,owner=0; uint32_t seen=0;
    if(!b.slot || !b.node || !exactClass(b.slot+member,mp16::kValueClasses[mp16::kClassProxy].vt0,mp16::kValueClasses[mp16::kClassProxy].rtti) ||
       !rdv(b.slot+member+mf::kProxyTarget,value) || !objectAddressOk(value) ||
       !exactClass(value,mp16::kValueClasses[mp16::kClassValue].vt0,mp16::kValueClasses[mp16::kClassValue].rtti) ||
       !rdv(value+mf::kOwner,owner) || owner!=b.node || !rdv(value+mf::kTag,seen) || seen!=tag) return -1;
    const float raw=mw::memberBool(value);
    return raw==0.0f?0:raw==1.0f?1:-1;
}
static int powerOf(const lc::Binding& b) {return slotSwitch(b,mf::kSlotOn,mf::kSlotOnTag);}
static int editorOf(const lc::Binding& b) {return slotSwitch(b,0x3e8,0x1005);}
static int guardedSwitch(const lc::Binding& b,int(*read)(const lc::Binding&)) {
    int value=-1;
    auto go=[&]{NativeRegionCacheScope regions; value=read(b);};
    return H16_GUARD(go,"host16_plugin_select_switch")?value:-1;
}
// SetFx leaves the slot's "on" at 0; Cubase's own load handler then sets it to 1, and so does 15 (:81-95, same three calls).
static void switchOn(const lc::Binding& b,Trace& t) {
    const int on=powerOf(b);
    if(on==1) return;
    if(on<0) {t.powerWhy="slot_power_state_unreadable"; return;}
    const uintptr_t view=b.slot+mf::kSlotOn+mf::kIface;
    using Edit=void(*)(void*,bool); using Set=void(*)(void*,float,bool);
    const uintptr_t edit=mw::mtarget(view,"mw.Proxy@16.slot15"),set=mw::mtarget(view,"mw.Proxy@16.slot29");
    if(!edit || !set) {t.powerWhy="slot_power_call_gate_refused"; return;}
    auto* p=reinterpret_cast<void*>(view);
    t.powerSubmitted=true;
    counted(t,[&]{reinterpret_cast<Edit>(callAddress(edit))(p,true);});
    counted(t,[&]{reinterpret_cast<Set>(callAddress(set))(p,1.0f,true);});
    counted(t,[&]{reinterpret_cast<Edit>(callAddress(edit))(p,false);});
}
static constexpr const char kSetFxCode[]="pinned_SetFx_binary_and_host_dispatch_thread_required";   // 15 :549-552: the code behind SetFx is not the known one
// A modulator goes in and out through Cubase's modulation service, as its own add popup and remove do (static lane, modulation-r1 Q5): the service
// gives SetFx other flags than an insert gets, and its remove asks the plug-in first and takes the connections along.
static void modulator(const Ask& ask,const Frame& x,Trace& t) {
    namespace mcalls=host16_modulation_calls;
    const bool load=ask.action==Action::Load;
    const char* why=nullptr; const uintptr_t service=md::iservice(why);
    const auto& row=mcalls::kTargets[load?mcalls::Load:mcalls::Unload];
    if(service) {const auto g=cg::check(state.report.image,state.base,service,&row,true,Reader{}); why=g.ok?nullptr:g.why;}
    if(why) {t.why="modulation_service_call_gate_refused"; t.detail=why; return;}
    int64_t channel=0;
    if(md::openScopes(channel)<0) {t.why="open_modulation_steps_unreadable"; t.detail=md::kStepsUnread; return;}   // as for a connection
    auto* const self=reinterpret_cast<void*>(service); auto* const slot=reinterpret_cast<void*>(x.slot.slot);
    const uintptr_t fn=callAddress(state.base+row.targetRva);
    hs::receiptOpen=true; hs::receiptRoot=ask.scope.root; t.submitted=true; ++submissions; ++mw::ms.setterCalls;
    t.submitAt=microseconds();
    if(load) {Uid uid; uid.vt=state.base+facts::fuidVt; uid.id=ask.cid; counted(t,[&]{reinterpret_cast<mcalls::LoadFn>(fn)(self,&uid,slot);});}
    else counted(t,[&]{t.setResult=reinterpret_cast<mcalls::UnloadFn>(fn)(self,slot,false)?0:1;});
    t.submitEnd=microseconds(); t.submitReturned=true;
    static lc::Binding now;
    bool same=false;
    {NativeRegionCacheScope regions; same=wr::freshProject(ask.scope.root,x.epoch) && !bind(ask.scope,now) && now.slot==x.slot.slot;}
    t.device=same?now.node:0;   // neither call returns the device
    if(!load) return;
    t.setResult=t.device?0:1;
    if(same && now.node && now.cid==ask.cid) {const long long from=microseconds(); switchOn(now,t); t.powerUs=microseconds()-from;} else t.powerWhy="slot_not_read_back_right_after_the_load";
}
static void direct(const Ask& ask,const Frame& x,Trace& t,bool back) {
#ifdef HOST16_READ_CHAIN_TEST_STEP
    HOST16_READ_CHAIN_TEST_STEP("plugin_select_before_setfx");
#endif
    const bool load=ask.action==Action::Load;
    if(!ask.stripBefore.empty()) {
        char current[164]{};
        if(!stripFingerprint(ask.scope,x.slot,current) || ask.stripBefore!=current) {
            t.why="strip_replace_original_state_changed_or_unverified"; return;
        }
    }
    if((t.detail=unchanged(ask,x))!=nullptr) {   // 15 :471-476, 687-694: one name for all of it; its client sends the load once more on that name (plugin_ops.py 1483-1500)
        t.why=!strcmp(t.detail,"write_permission_changed_before_submit")?t.detail:back?"SetFx_slot_transport_or_foreground_changed_before_submit":
              !load?"SetFx_slot_transport_or_foreground_changed_before_clear":ask.requireEmpty?"SetFx_prepared_target_changed_before_submit":"SetFx_slot_transport_or_foreground_changed_before_submit";
        return;
    }
    if(modulatorSlot(ask.scope)) return modulator(ask,x,t);
    const hs::Index row=setFxRow(x.slot);
    if(!gate(x.slot.slot,row)) {t.why=kSetFxCode; return;}
    if(!ask.stripBefore.empty()) {
        // Last in-memory observation after the SDK read, same binding and gate. No second dispatch.
        // A missing proxy may legitimately yield -1. A fault while reading it must
        // abort this SetFx even if that bit was not sent by the client.
        struct { int power=-1, editor=-1; } guardedSwitches;
        auto readSwitches=[&] {
            NativeRegionCacheScope regions;
            guardedSwitches.power=powerOf(x.slot);
#ifdef HOST16_READ_CHAIN_TEST_STEP
            HOST16_READ_CHAIN_TEST_STEP("strip_replace_before_editor_read");
#endif
            guardedSwitches.editor=editorOf(x.slot);
        };
        if(!H16_GUARD(readSwitches,"host16_plugin_select_switch")) {
            t.why="read_chain_guarded_read_fault"; return;
        }
        t.stripPowerBefore=guardedSwitches.power;
        t.stripEditorBefore=guardedSwitches.editor;
        const auto bits=ask.stripSwitches;
        if(!bits.empty()) {
            if(bits[0]!='-' && t.stripPowerBefore!=bits[0]-'0') {
                t.why=t.stripPowerBefore<0?"strip_replace_power_unverified":"strip_replace_power_changed"; return;
            }
            if(bits[1]!='-' && t.stripEditorBefore!=bits[1]-'0') {
                t.why=t.stripEditorBefore<0?"strip_replace_editor_unverified":"strip_replace_editor_changed"; return;
            }
        }
    }
    SetFxParams params;
    params.cid.vt=state.base+facts::fuidVt;
    if(load) params.cid.id=ask.cid;
    params.skipDiscardQuestion=!x.slot.blank();   // 15: !loading || replaced
    using Fn=void*(*)(void*,const SetFxParams*);
    hs::receiptOpen=true; hs::receiptRoot=ask.scope.root; t.submitted=true; ++submissions; ++mw::ms.setterCalls;
    t.submitAt=microseconds();
    counted(t,[&]{t.device=reinterpret_cast<uintptr_t>(reinterpret_cast<Fn>(callAddress(state.base+hs::kTargets[row].targetRva))(reinterpret_cast<void*>(x.slot.slot),&params));});
    t.submitEnd=microseconds();
    t.submitReturned=true; t.setResult=load && !t.device?1:0;
    if(!load || !t.device) return;
    static lc::Binding now;
    bool ours=false;
    {
        NativeRegionCacheScope regions;
        ours=wr::freshProject(ask.scope.root,x.epoch) && !bind(ask.scope,now) && now.slot==x.slot.slot && now.node==t.device && now.cid==ask.cid;
    }
    if(ours) {const long long from=microseconds(); switchOn(now,t); t.powerUs=microseconds()-from;} else t.powerWhy="slot_not_read_back_right_after_SetFx";
}
// 15 asks Cubase whether the class is registered and fits this kind of slot, and refuses otherwise (:217, 637-640). Same rule from
// the registry in memory. Only a proven "no" refuses: what this reader cannot read is left to Cubase, and the reply names it.
static const char* classCheck(const lc::ClassID& cid,uint32_t category,bool modulator) {
    const char* why=nullptr;
    auto look=[&]{
        NativeRegionCacheScope regions;
        lc::Query q; q.filter=true; q.limit=modulator?4:1; q.cid=cid;
        mx::bReset(); mx::resetRequest();
        if((why=registryRead.capture(q))==nullptr) why=modulator?lc::modulatorEvidence(registryRead.page,cid):lc::registryEvidence(registryRead.page,cid,category);
    };
    return H16_GUARD(look,"host16_plugin_select_registry")?why:"registry_read_fault";
}
static bool provenMisfit(const char* why) {
    for(const char* x:{"requested_class_not_seen_in_registry","plugin_descriptor_disabled","plugin_descriptor_zero_max_instances","plugin_descriptor_slot_category_disagrees"})
        if(why && !strcmp(why,x)) return true;
    return false;
}
// No region cache spans a host call: Cubase may pump messages, map and free memory inside one.
static void body(const Ask& ask,const Frame& x,Trace& t) {
#ifdef HOST16_READ_CHAIN_TEST_STEP
    HOST16_READ_CHAIN_TEST_STEP("plugin_select_before_calls");
#endif
    if((t.why=unchanged(ask,x))!=nullptr) return;
    const uintptr_t service=obtain(t);
    if(!service) return;
    [&]{
        if(!selected(service,x.slot.slot,t,t.getBefore,t.uidBefore)) return;
        if(!agrees(x.slot,t.getBefore,t.uidBefore)) {t.why="selection_service_disagrees_with_the_slot"; return;}
#ifdef HOST16_READ_CHAIN_TEST_STEP
        HOST16_READ_CHAIN_TEST_STEP("plugin_select_before_submit");
#endif
        if((t.why=unchanged(ask,x))!=nullptr) return;
        const uintptr_t selector=x.slot.slot+0x5b8;
        // The address of the effectType parameter is the slot's own member (borrowed); 15 looks the same object up by name.
        if(ask.action==Action::Load) {
            using Fn=int32_t(*)(void*,void*,const void*);
            if(!gate(service,hs::Select)) {t.why="plugin_selection_call_gate_refused"; return;}
            Uid uid; uid.vt=state.base+facts::fuidVt; uid.id=ask.cid;
            hs::receiptOpen=true; hs::receiptRoot=ask.scope.root; t.submitted=true; ++submissions; ++mw::ms.setterCalls;
            counted(t,[&]{t.setResult=reinterpret_cast<Fn>(callAddress(state.base+hs::kTargets[hs::Select].targetRva))(
                reinterpret_cast<void*>(service),reinterpret_cast<void*>(selector),&uid);});
        } else {
            using Fn=void(*)(void*,float,bool);
            if(!gate(selector,hs::Clear)) {t.why="plugin_clear_call_gate_refused"; return;}
            hs::receiptOpen=true; hs::receiptRoot=ask.scope.root; t.submitted=true; ++submissions; ++mw::ms.setterCalls;
            counted(t,[&]{reinterpret_cast<Fn>(callAddress(state.base+hs::kTargets[hs::Clear].targetRva))(reinterpret_cast<void*>(selector),0.0f,true);});
        }
        t.submitReturned=true;
        // The host may have pumped messages. Ask the service again only about the same slot of the same project.
        static lc::Binding now;
        bool same=false;
        {
            NativeRegionCacheScope regions;
            same=wr::freshProject(ask.scope.root,x.epoch) && !bind(ask.scope,now) && now.slot==x.slot.slot;
        }
        int32_t r=-1; lc::ClassID id;
        if(same && selected(service,now.slot,t,r,id)) {t.getAfter=r; t.uidAfter=id; t.readAfter=true;}
    }();
    release(service,t);
}

// ── replies ──
static void uidOrNull(FILE* f,const lc::ClassID& id) {char s[33]{}; id.print(s); js(f,id.present()?s:nullptr);}
static void emitSlot(FILE* f,const lc::Binding& b,bool known,const Trace* prior=nullptr) {
    if(!known) {fputs("null",f); return;}
    const int on=prior?prior->stripPowerBefore:guardedSwitch(b,powerOf);
    const int edit=prior?prior->stripEditorBefore:guardedSwitch(b,editorOf);
    fprintf(f,"{\"empty\":%s,\"class_id\":",jb(b.blank())); uidOrNull(f,b.cid);
    fputs(",\"instance\":",f); token(f,b.node);
    fputs(",\"node_identity_token\":",f); token(f,b.node);
    fputs(",\"controller_identity_token\":",f); token(f,b.controller);
    fputs(",\"slot_identity_token\":",f); token(f,b.slot);
    if(b.strip) {
        fputs(",\"selected_item_id\":",f);
        if(b.hasIndices) fprintf(f,"%d",static_cast<int32_t>(b.selectedRaw)); else fputs("null",f);
    }
    fprintf(f,",\"slot_power_on\":%s,\"editor_switch_on\":%s,\"mode\":%u,\"category\":%u,\"edit_restricted\":%s}",
            on<0?"null":jb(on!=0),edit<0?"null":jb(edit!=0),b.mode,b.category,
            b.editRestrictionKnown?jb(b.editRestricted):"null");
}
static void emitTrace(FILE* f,const Trace& t) {
    auto result=[&](const char* key,bool have,int32_t v){if(have) fprintf(f,",\"%s\":%d",key,v); else fprintf(f,",\"%s\":null",key);};
    fprintf(f,"\"calls_started\":%u,\"calls_returned\":%u,\"service_obtained\":%s,\"service_released\":%s",t.started,t.returned,jb(t.obtained),jb(t.released));
    result("lookup_result",t.started>0,t.lookupResult);
    result("get_result_before",t.getBefore!=-1,t.getBefore);
    fputs(",\"selected_before\":",f); uidOrNull(f,t.uidBefore);
    result("get_result",t.readAfter,t.getAfter);
    fputs(",\"selected_after\":",f); uidOrNull(f,t.uidAfter);
}
static void emitAddress(FILE* f,const lc::Scope& s) {
    fprintf(f,",\"active_root\":\"%llx\",\"track_id\":\"%llx-%u\",\"channel_serial\":%u,\"section\":\"%s\",\"slot_index\":",
            static_cast<unsigned long long>(s.root),static_cast<unsigned long long>(s.epoch),s.serial,s.serial,section(s));
    if(s.instrument) fputs("null",f); else fprintf(f,"%d",::host16_slot_kind::shown(s.slot));
}
// Members the 15 replies carry that this route has no value for are present and null (plugin_slot_operations.inc 113,
// instrument_load.inc 495-522, p0_background_plugin_load_native.inc 372-394): no display text or raw value is read.
static void emitLikeOn15(FILE* f,const Ask& a,const lc::ClassID& before,const lc::ClassID& after) {
    if(a.action==Action::Clear) {
        fprintf(f,",\"receipt_id\":0,\"receipt_pending\":false,\"discard_question_skipped\":%s,\"foreground_window_unchanged\":null,"
              "\"host_preferences_unchanged_observed\":null,\"settings_restorable\":false,\"removed_class_id\":",jb(a.direct));
        uidOrNull(f,before);
    } else if(a.scope.instrument) {
        fputs(",\"slot\":\"instrument\",\"instrument_key\":\"effectType\",\"display_changed\":null,\"raw_changed\":null,\"display_before\":null,"
              "\"display_after\":null,\"raw_before\":null,\"raw_after\":null,\"rolled_back\":false,\"observed_uid\":",f);
        uidOrNull(f,after);
    }
}
static void emitPending(FILE* f) {
    if(!hs::receiptOpen) {fputs("null",f); return;}
    fprintf(f,"{\"operation_request_id\":%llu,\"mutation_request_id\":%llu,\"action\":\"%s\",\"track_id\":\"%llx-%u\",\"section\":\"%s\",\"slot_index\":%d,\"class_id\":",
            pending.request,pending.request,pending.action==Action::Load?"load":"clear",static_cast<unsigned long long>(pending.scope.epoch),
            pending.scope.serial,section(pending.scope),::host16_slot_kind::shown(pending.scope.slot));
    uidOrNull(f,pending.cid); fputc('}',f);
}
static bool journalLine(FILE* j,const Ask& a,unsigned long long id,const char* phase,const Trace* t,const char* outcome,const lc::Binding& b) {
    char cid[33]{}; a.cid.print(cid);
    fprintf(j,"{\"request\":%llu,\"kind\":\"%s\",\"host\":\"cubase16\",\"phase\":\"%s\",\"pid\":%lu,\"root\":\"%llx\",\"track_id\":\"%llx-%u\","
              "\"section\":\"%s\",\"slot\":%d,\"slot_identity\":\"%llx\",\"instance\":\"%llx\",\"class_id\":\"%s\"",
            id,a.action==Action::Load?"plugin_load":"plugin_clear",phase,GetCurrentProcessId(),static_cast<unsigned long long>(a.scope.root),
            static_cast<unsigned long long>(a.scope.epoch),a.scope.serial,section(a.scope),::host16_slot_kind::shown(a.scope.slot),
            static_cast<unsigned long long>(b.slot),static_cast<unsigned long long>(b.node),cid);
    if(t) fprintf(j,",\"submitted\":%s,\"returned\":%s,\"set_result\":%d",jb(t->submitted),jb(t->submitReturned),t->setResult);
    if(outcome) {fputs(",\"outcome\":",j); js(j,outcome);}
    fputs("}\n",j);
    return mw::journalCommit(j);
}
static void blocked(FILE* f) {
    char extra[200]; snprintf(extra,sizeof(extra),",\"pending_request_id\":%llu,\"pending_track_id\":\"%llx-%u\"",pending.request,
                              static_cast<unsigned long long>(pending.scope.epoch),pending.scope.serial);
    mw::mrefuse(f,"previous_plugin_slot_result_unknown","inspect_plugin_selection_service with :receipt=1 shows what that slot holds; acknowledge_unverified_plugin_slot_change with its mutation_request_id releases it; nothing is sent again",extra);
}
// Not in the build record: the request must carry the ticket of the observations this process made itself (admit()).
static const char* notAdmitted(const Ask& ask) {
    if(::host16_slot_kind::isStrip(ask.scope.slot) && !mw::channelStripOpen()) return host16::strip::kNotObserved;
    if(hs::enabled()) return nullptr;
    if(ask.direct) return nullptr;   // SetFx uses nothing of the service: its own switch, checked in change(), is enough
    if(state.latched || state.hostFault) withdraw();
    if(!hs::admitted() || ask.observation!=hs::ticket) return hs::kNotObserved;
    return nullptr;   // instruments with the same ticket: the request itself asks the service about the slot first
}
// undo_scoped_plugin_load:<address>:receipt=<mutation_request_id of the load>. The record stands for the ticket: only an
// admitted load makes one, and dispatch() serves this only while the route is open.
static const char* parseTakeBack(lc::Text text,Ask& ask,const Made*& of) {
    constexpr lc::Text marker=":receipt=";
    ask=Ask{}; ask.action=Action::Clear; of=nullptr;
    unsigned long long number=0;
    const auto at=text.rfind(marker);
    if(text.empty() || text.front()!=':' || at==lc::Text::npos || !at || !lc::number(text.substr(at+marker.size()),number) || !number ||
       !address(text.substr(1,at-1),ask.scope) || ask.scope.node) return "invalid_plugin_request";
    for(const auto& m:made) if(m.number==number && samePlace(m.scope,ask.scope)) of=&m;
    if(!of) return "unknown_plugin_receipt";
    ask.cid=of->cid; ask.direct=of->direct; return nullptr;   // by the way it came, as on 15
}
static bool modulatorRefused(FILE* f,const Ask& ask) {
    if(!modulatorSlotsOpen()) {mw::mrefuse(f,"modulator_slot_change_not_observed_on_16","one live load and removal of a modulator on a sandbox copy opens it (modulator_slots)"); return true;}
    if(!ask.direct) {mw::mrefuse(f,"modulator_load_has_no_editor_window","send insert_plugin_suppress_editor_window"); return true;}
    return false;
}
static void change(FILE* f,const char* op,size_t n) {
    static Ask ask;
    const Made* back=nullptr;
    const long long began=microseconds();   // these times are reported as on 15 (:742-775) and decide nothing
    if(lc::Text(op,n)==kTakeBack) {
        if(const char* why=parseTakeBack(lc::Text(op+n),ask,back)) return mw::mrefuse(f,why);
        if(state.latched || state.hostFault) withdraw();
        if(modulatorSlot(ask.scope)) {if(modulatorRefused(f,ask)) return;}
        else if(ask.direct && !hs::setFxOpen()) return mw::mrefuse(f,hs::kSetFxClosed,hs::kSetFxResolver);
        else if(!ask.direct && !hs::open()) return mw::mrefuse(f,hs::kNotObserved,hs::kResolver);
    } else {
        if(const char* why=parse(op,n,ask)) return mw::mrefuse(f,why);
        if(modulatorSlot(ask.scope)) {if(modulatorRefused(f,ask)) return;}   // its route is the modulation service, not SetFx or the selection service
        else if(ask.direct && !hs::setFxOpen()) return mw::mrefuse(f,hs::kSetFxClosed,hs::kSetFxResolver);
        else if(const char* why=notAdmitted(ask)) return mw::mrefuse(f,why,why==host16::strip::kNotObserved?host16::strip::kResolver:hs::kResolver);
    }
    if(!mw::needMixerLevel(f)) return;
    const bool load=ask.action==Action::Load;
    if(!open(f,ask.scope,frame)) return;
    if(hs::receiptOpen) return blocked(f);
    if(wr::moves11::peerPending()) return mw::mrefuse(f,load?kPeerLoad:kPeerClear);
    const lc::Binding& before=frame.slot;
    if(ask.expectedStripSlot && (!before.strip || before.slot!=ask.expectedStripSlot))
        return mw::mrefuse(f,"strip_slot_changed_before_submit");
    if(!ask.stripBefore.empty() && (!before.strip || !before.occupied() || before.cid==ask.cid))
        return mw::mrefuse(f,"strip_replace_requires_distinct_occupied_module");
    if(load && !before.blank() && !ask.replace) {
        char cid[33]{},extra[120]; before.cid.print(cid);
        snprintf(extra,sizeof(extra),",\"present_uid\":\"%s\",\"project_untouched_by_this_request\":true",cid);
        return mw::mrefuse(f,ask.requireEmpty?"SetFx_empty_insert_required":ask.scope.instrument?"require_empty_instrument_slot":"require_empty_insert_slot",nullptr,extra);   // 15 :634-636; probe 99, inst 374
    }
    // Both protocol forms (including the legacy implicit replace) converge here, after
    // binding the actual slot. No journal, editor, history or SetFx call on this refusal.
    if(load && ask.direct && !before.blank() && !ask.scope.instrument &&
       !::host16_slot_kind::isStrip(ask.scope.slot) && !modulatorSlot(ask.scope) && !hs::setFxOccupiedInsert())
        return mw::mrefuse(f,"SetFx_occupied_insert_replace_not_observed_on_16",
                           "The existing insert was left in place. Choose an empty insert to add another effect.",
                           ",\"submitted\":false,\"existing_insert_kept\":true");
    if(back && (before.slot!=back->slot || (!before.blank() && (before.node!=back->node || before.controller!=back->controller))))
        return mw::mrefuse(f,"original_effect_instance_no_longer_verified","the slot no longer holds the plug-in instance this load put there; nothing was removed");
    if(!load) {
        if(before.blank()) {
            fprintf(f,"\"ok\":true,\"operation\":\"%s\"",back?kTakeBack:"clear_scoped_plugin_slot");
            fputs(",\"submitted\":false,\"mutation_submitted\":false,\"changed\":false,"
                  "\"already_empty\":true,\"effect_verified\":true,\"result_unknown\":false,\"after\":",f);
            emitSlot(f,before,true); emitAddress(f,ask.scope); emitLikeOn15(f,ask,before.cid,before.cid); fputs(",\"error\":null,",f); mw::emitLevel(f); fputs(",\"host_calls_this_request\":0,\"project_touched\":false}",f); return;
        }
        if(!(before.cid==ask.cid)) return mw::mrefuse(f,"slot_does_not_hold_the_expected_plugin_class");   // 15 :436-440
    }
    if(ask.direct && !before.blank() && !load && guardedSwitch(before,editorOf)==1)   // 15 :427-432, 663-667: Cubase would close a window the user has open
        return mw::mrefuse(f,back?"verified_closed_original_plugin_editor_required_for_background_undo":"verified_closed_plugin_editor_required_for_background_clear",
                           "close the plug-in window, then send the request again");
    // Time the existing class lookup inside "first". Never issue another query.
    const bool registryTiming=ask.direct && load && !modulatorSlot(ask.scope);
    const long long registryStart=registryTiming?microseconds():0;
    const char* const fits=ask.direct && load?classCheck(ask.cid,before.category,modulatorSlot(ask.scope)):nullptr;
    const long long registryUs=registryTiming?microseconds()-registryStart:0;
    // The strip menu is specific to this exact slot. A generic tag such as
    // "Fx|Dynamics" need not include its UI role "Gate". Keep all other
    // negative evidence, including disabled and zero-instance descriptors.
    const bool categoryConflict=fits && !strcmp(fits,"plugin_descriptor_slot_category_disagrees");
    if(!ask.stripBefore.empty() && fits && !categoryConflict)
        return mw::mrefuse(f,fits);
    const bool checkMenu=(before.strip && before.blank() && categoryConflict) || !ask.stripBefore.empty();
    const char* const mismatch=checkMenu ? strip::menuMismatch(ask.scope,before,ask.cid) : nullptr;
    if(!ask.stripBefore.empty() && mismatch) return mw::mrefuse(f,mismatch);
    const bool menuFits=checkMenu && !mismatch;
    if(!menuFits && provenMisfit(fits)) {
        char extra[320];
        if(mismatch) snprintf(extra,sizeof(extra),",\"registry_check\":\"%s\",\"strip_menu_check\":\"%s\"",fits,mismatch);
        else snprintf(extra,sizeof(extra),",%s\"registry_check\":\"%s\"",modulatorSlot(ask.scope)?"\"submitted\":false,":"",fits);
        return mw::mrefuse(f,"slot_compatible_registered_CID_required",nullptr,extra);
    }
    if(fits && load && modulatorSlot(ask.scope)) {   // no proof either way is not enough here: the service would put any class into the slot
        char extra[320];
        snprintf(extra,sizeof(extra),",\"submitted\":false,\"registry_check\":\"%s\",\"retry\":\"harmless\"",fits);
        return mw::mrefuse(f,"modulator_class_not_confirmed_by_cubase_registry",nullptr,extra);
    }
    const long long checked=microseconds();
    bool gated=false;
    auto tables=[&]{NativeRegionCacheScope regions; gated=modulatorSlot(ask.scope) || (ask.direct?setFxOk(before):tableOk(ask.action,before.slot));};   // a modulator's own call is checked right before it
    if(!H16_GUARD(tables,"host16_plugin_select_tables")) return mw::mrefuse(f,"read_chain_guarded_read_fault");
    if(!gated) {   // 15 :549-552: refused, nothing sent, and the next request is judged by itself
        fputs("\"ok\":false,\"submitted\":false,\"mutation_submitted\":false,\"result_unknown\":false,\"error\":",f); js(f,ask.direct?kSetFxCode:"plugin_selection_call_gate_refused"); fputs(",\"gate\":",f);
        emitGateLog(f,true); fputs(",\"executed\":false,",f); mw::emitLevel(f); fprintf(f,",\"host_calls_this_request\":0,\"latched\":%s,\"project_touched\":false}",jb(state.latchedForGood())); return;
    }
    const unsigned long long id=++mw::requestSerial,callsBefore=state.hostCalls;
    const wchar_t* path=mw::journalPath();
    FILE* journal=nullptr;
    if(!path || _wfopen_s(&journal,path,L"ab") || !journal) {++mw::ms.journalFailures; return mw::mrefuse(f,"plugin_journal_unavailable");}
    if(!journalLine(journal,ask,id,"before",nullptr,nullptr,before)) {fclose(journal); ++mw::ms.journalFailures; return mw::mrefuse(f,"plugin_journal_commit_failed");}
    static Trace t; t=Trace{};
    pending=Pending{ask.action,ask.scope,ask.cid,before.slot,before.node,before.controller,0,0,id};   // armed only by the changing call itself
    const HWND foreground=GetForegroundWindow();
    // A successful load may rename an instrument. Observe the existing mixer
    // string on both sides of the same slot call, before the client waits on
    // progress dialogs or parameter pages. Missing text never blocks a load.
    mx::MixName nameBefore{}, nameAfter{};
    const bool named = load && ask.scope.instrument && before.channel &&
        mx::readFStringAt(before.channel+mx::hv::off::kChannelNameFString,nameBefore) &&
        !nameBefore.truncated && nameBefore.text[0];
    const long long journaled=microseconds();
    auto calls=[&]{ask.direct?direct(ask,frame,t,back!=nullptr):body(ask,frame,t);};
    if(!H16_GUARD(calls,"host16_plugin_select_call")) {
        journalLine(journal,ask,id,"fault",&t,"unknown",before); fclose(journal);
        state.hostFault=true; latch("plugin_select","read_chain_guarded_fault_during_host_call"); mw::mdrop("host_fault"); wr::wdrop("host_fault");
        if(t.submitted) ++mw::ms.writes;
        fprintf(f,"\"ok\":false,\"submitted\":%s,\"mutation_submitted\":%s,\"effect_verified\":false,\"result_unknown\":%s,\"after\":null,\"error\":\"read_chain_guarded_fault_during_host_call\",",
                jb(t.submitted),jb(t.submitted),jb(t.submitted));
        emitTrace(f,t); emitAddress(f,ask.scope);
        fprintf(f,",\"operation_request_id\":%llu,\"mutation_request_id\":%llu,\"retry_allowed\":false,\"host_calls_this_request\":%llu,\"latched\":true,\"project_touched\":%s,",id,id,state.hostCalls-callsBefore,jb(t.submitted)); mw::emitLevel(f); fputc('}',f); return;
    }
    // A service object that was not given back is kept and reported (service_released); it neither latches nor fails a load that is read back.
    if(!t.submitted) {
        journalLine(journal,ask,id,"not_submitted",&t,t.why,before); fclose(journal);
        ++mw::ms.refusals;
        fputs("\"ok\":false,\"submitted\":false,\"mutation_submitted\":false,\"changed\":false,\"effect_verified\":false,\"result_unknown\":false,\"error\":",f); js(f,t.why);
        fputs(",\"detail\":",f); js(f,t.detail);
        fputc(',',f); emitTrace(f,t); emitAddress(f,ask.scope);
        fputs(",\"gate\":",f); emitGateLog(f,true);
        fprintf(f,",\"host_calls_this_request\":%llu,\"latched\":%s,",state.hostCalls-callsBefore,jb(state.latchedForGood())); mw::emitLevel(f);
        fputs(",\"project_touched\":false}",f); return;
    }
    ++mw::ms.writes;
    // Readback from memory, independent of the service's answer.
    static lc::Binding after;
    const char* slotWhy=nullptr;
    const bool project=wr::freshProject(ask.scope.root,frame.epoch) && mx::handlesRoot==ask.scope.root && mx::epoch==ask.scope.epoch;
    const bool known=project && stableBinding(ask.scope,after,slotWhy) && after.slot==before.slot;
    const bool renamed = named && known && before.channel==after.channel &&
        mx::readFStringAt(after.channel+mx::hv::off::kChannelNameFString,nameAfter) &&
        !nameAfter.truncated && nameAfter.text[0] && strcmp(nameBefore.text,nameAfter.text);
    const long long readBack=microseconds();
    // SetFx answers with the device it left in the slot (15 :716-725: returned == after.device, or none when the slot is empty).
    const bool serviceAgrees=known && (ask.direct?t.submitReturned && (after.blank()?!t.device:t.device==after.node):
                                                  t.readAfter && agrees(after,t.getAfter,t.uidAfter));
    const bool ours=known && load && after.occupied() && after.cid==ask.cid && (ask.direct || after.node!=before.node || after.controller!=before.controller);
    // Cubase can reuse the slot's effect node for a different controller (daily158a/014).
    // Still require the exact slot, project, requested class, stable binding and selection-service agreement.
    if(ours && (!ask.direct || serviceAgrees)) {pending.loadedNode=after.node; pending.loadedController=after.controller;}
    const bool applied=serviceAgrees && (load?ours:after.blank());
    const bool kept=serviceAgrees && !before.blank() && after.same(before);   // the same instance is still there
    // SetFx, as 15 :738, 755-756: an empty slot settles the request, whatever came back; anything else that is not proven stays unknown.
    const bool emptied=ask.direct && !applied && known && after.blank();
    // Known "nothing happened", as on 15. A load that leaves the slot empty: whatever the code
    // (p0_background_plugin_load_native.inc:738-739, instrument_load.inc:427-451). An instrument that stayed: the clear
    // settles (p0-slot-operations.inc:518-530 unchangedSelection). An insert that stayed after a clear stays unknown (15 too);
    // after a replace it is known when the service itself said no, or when it already held the requested class.
    const bool nothingLoaded=load && before.blank() && serviceAgrees && after.blank();
    const bool refused=!load && modulatorSlot(ask.scope) && t.setResult==1 && known && after.same(before);   // the service itself said that nothing was removed
    const bool declined=!applied && (nothingLoaded || refused || (!ask.direct && kept && (ask.scope.instrument || (load && (t.setResult!=0 || before.cid==ask.cid)))));
    const bool unknown=!applied && !declined && !emptied;
    // 15 p0_background_plugin_load_power.hpp: a slot that reads "off" after a load is an error, the load stays and can be undone; an
    // unreadable switch is reported as unknown (slot_power_on null, slot_power_why) and is no error.
    const bool dark=applied && load && guardedSwitch(after,powerOf)==0;
    if(!unknown) settle();
    static wr::History history;
    const bool historyRead=project && frame.historyRead && wr::guardedHistory(history,ask.scope.root);
    const bool takeBack=applied && load && before.blank();   // a replace has none, as on 15 (:643): the old plug-in would come back without its settings
    if(takeBack) {made[madeNext]=Made{id,ask.scope,ask.cid,after.slot,after.node,after.controller,ask.direct}; madeNext=(madeNext+1)%16;}
    const long long finalizing=microseconds();
    const bool durable=journalLine(journal,ask,id,"complete",&t,applied?"applied":declined?"declined":"unknown",known?after:before);
    fclose(journal);
    if(!durable) ++mw::ms.journalFailures;
    if(applied) ++mw::ms.verified;
    mw::muse();
    const char* error=dark?"plugin_loaded_but_slot_power_stayed_off":applied?(durable?nullptr:ask.scope.instrument && load?"instrument_finished_journal_commit_failed":"plugin_finished_journal_commit_failed"):
        declined?(refused?"cubase_or_the_modulator_refused_the_removal":!load?"instrument_selection_remained_loaded":kept && before.cid==ask.cid?"same_plugin_already_loaded_instance_kept":
                  nothingLoaded && ask.scope.instrument?"instrument_load_verified_nothing_loaded":"plugin_load_declined_by_cubase"):
        !project?"project_or_channel_changed":
        ask.direct?(load?"SetFx_independent_readback_not_verified":"SetFx_clear_independent_readback_not_empty"):
        load?(ask.scope.instrument?"instrument_load_readback_failed":"insert_readback_not_verified"):"plugin_changed_or_remove_not_verified";
    fprintf(f,"\"ok\":%s,\"operation\":",jb(applied && durable && !dark)); const lc::Text name(op,n); char opName[64]{}; memcpy(opName,name.data(),n<63?n:63); js(f,opName);
    fprintf(f,",\"read_only\":false,\"submitted\":true,\"mutation_submitted\":true,\"changed\":%s,\"effect_verified\":%s,\"result_unknown\":%s,\"retry_allowed\":%s,\"error\":",
            applied?"true":declined?"false":emptied?jb(!before.blank()):"null",jb(applied),jb(unknown),jb(declined)); js(f,error);
    fputs(",\"requested_cid\":",f); uidOrNull(f,ask.cid);
    if(known && after.strip && after.occupied()) {
        // Use the just-verified binding, not a later unscoped slot query.
        mx::MixName stripName{};
        fputs(",\"strip_module_name\":",f);
        js(f,mx::readName(after.node,stripName) && !stripName.truncated ? stripName.text : nullptr);
    }
    if (applied && renamed) {
        fputs(",\"instrument_name_transition\":{\"scope\":\"same_slot_load\",\"before\":",f);
        js(f,nameBefore.text);
        fputs(",\"after\":",f); js(f,nameAfter.text);
        fputs(",\"conditional_rename\":true}",f);
    }
    if(load && !ask.direct) fprintf(f,",\"set_result\":%d",t.setResult); else if(load) fputs(",\"set_result\":null",f); else fputs(",\"set_result\":null,\"already_empty\":false",f);
    fputc(',',f); emitTrace(f,t);
    fprintf(f,",\"service_matches\":%s,\"before\":",jb(serviceAgrees)); emitSlot(f,before,true,ask.stripBefore.empty()?nullptr:&t);
    fputs(",\"after\":",f); emitSlot(f,after,known); fputs(",\"after_why\":",f); js(f,known?nullptr:slotWhy);
    char stepBack[220]{};   // 15 :334-341: after every Insert replace, whatever the history shows, with the slot clause that verifies the step
    if(applied && ask.replace && !before.blank() && !ask.scope.instrument && ask.scope.slot<16) {
        char old[33]{}; before.cid.print(old);
        snprintf(stepBack,sizeof(stepBack),"undo_mixconsole_step:expected_pid=%lu:expected_root=%llx:track_id=%llx-%u:slot=%d:expect_cid=%s",GetCurrentProcessId(),
                 static_cast<unsigned long long>(ask.scope.root),static_cast<unsigned long long>(ask.scope.epoch),ask.scope.serial,ask.scope.slot,old);
    }
    if(ask.replace && !before.blank()) {   // 15 names what a replace removed (p0_background_plugin_load_native.inc:333-352)
        fputs(",\"replaced\":",f); emitSlot(f,before,true,ask.stripBefore.empty()?nullptr:&t);
        fprintf(f,",\"discard_question_skipped\":%s",jb(ask.direct));
        if(stepBack[0]) fprintf(f,",\"undo_route\":\"mixconsole_history\",\"replace_undo\":\"%s\",\"replace_undo_available\":true,\"replace_undo_verified_by\":\"slot_plugin_class_read_back_polled_up_to_2000ms\",\"replace_undo_note\":\"undoes the TOP MixConsole step: send it before any other MixConsole change; the replaced plug-in comes back as a new instance; whether its parameter values come back is not verified\"",stepBack);
        else fprintf(f,",\"undo_route\":null,\"replace_undo\":null,\"replace_undo_available\":false,\"replace_undo_note\":\"%s\"",!applied?"the replace is not verified":"the MixConsole step verification reads Insert slots only");
    }
    emitAddress(f,ask.scope); emitLikeOn15(f,ask,before.cid,known?after.cid:lc::ClassID{});
    if(!ask.stripBefore.empty()) {
        fputs(",\"strip_state_matched_before_submit\":true",f);
        // Capture only to bind compensation to the exact state left by THIS call.
        // Successful ordinary replacements need no further state read.
        if(applied && (dark || ask.sampleAfter)) {
            char proof[164]{};
            const bool captured=stripFingerprint(ask.scope,after,proof);
            fputs(",\"strip_post_state\":",f); js(f,captured?proof:nullptr);
        }
    }
    const int editor=known && after.occupied()?guardedSwitch(after,editorOf):-1;
    fprintf(f,",\"operation_request_id\":%llu,\"mutation_request_id\":%llu,\"receipt\":null,\"journal_complete\":%s,\"host_auto_open_suppressed\":%s,\"slot_power_on_submitted\":%s,\"requires_foreground_ui\":%s",
            id,id,jb(durable),jb(ask.direct && load && editor!=1),jb(t.powerSubmitted),jb(!load && !ask.direct));
    fprintf(f,",\"load_route\":\"%s\"",modulatorSlot(ask.scope)?"modulation_service":ask.direct?"SetFx":"selection_service");
    if(ask.direct && (load || back)) {   // 15 :309, 766-775, in its load and its undo of a load
        const long long now=microseconds();
        fputs(",\"slot_power_contract\":\"after_SetFx_slot_on_set_like_the_host_load_handler\"",f);
        if(registryTiming) fprintf(f,",\"slot_registry_us\":%lld",registryUs);
        fprintf(f,",\"slot_timing_us\":{\"first\":%lld,\"prepare\":%lld,\"readback\":%lld,\"power\":%lld,\"settle\":%lld}",checked-began,t.submitAt-checked,readBack-t.submitEnd-t.powerUs,t.powerUs,now-readBack);
        fprintf(f,",\"slot_prepare_us\":{\"until_journal\":%lld,\"confirmed\":%lld,\"after_journal_and_final\":%lld},\"setfx_call_us\":%lld",journaled-checked,t.submitAt-journaled,now-finalizing,t.submitEnd-t.submitAt);
    }
    if(load) {
        fprintf(f,",\"editor_open\":%s,\"slot_power_why\":",editor<0?"null":jb(editor==1)); js(f,t.powerWhy);
        if(ask.direct) {fputs(",\"registry_check\":",f); js(f,menuFits?"registered_and_strip_menu_matches":fits?fits:"registered_and_fits"); fprintf(f,",\"foreground_window_unchanged\":%s",jb(foreground==GetForegroundWindow()));}
        if(ask.parameters) fputs(",\"parameters\":null,\"parameters_why\":\"read_them_with_inspect_plugin_parameter_values\"",f);
    }
    fprintf(f,",\"project_history_unchanged\":%s,\"mixconsole_history_changed\":null,\"mixconsole_new_entries\":null",historyRead?jb(history.token==frame.history.token):"null");
    // Always null: Cubase may list a step after the request, and an entry that appears during it may belong to an earlier step.
    // 15 offers its own clear for every load into an empty slot, whatever the history shows (:325-326; unload_instrument).
    if(stepBack[0]) fprintf(f,",\"undo_kind\":\"cubase_mixconsole_history\",\"undo_operation\":\"%s\",\"undo_note\":\"See replace_undo_note.\"",stepBack);
    else if(takeBack) {   // 15 unload_instrument: "tool_compensating_clear"
        fprintf(f,",\"undo_kind\":\"tool_compensating_clear\",\"undo_operation\":\"%s:expected_pid=%lu:expected_root=%llx:track_id=%llx-%u:section=%s",kTakeBack,
                GetCurrentProcessId(),static_cast<unsigned long long>(ask.scope.root),static_cast<unsigned long long>(ask.scope.epoch),ask.scope.serial,section(ask.scope));
        if(!ask.scope.instrument) fprintf(f,":slot=%d",::host16_slot_kind::shown(ask.scope.slot));
        fprintf(f,":receipt=%llu\"",id);
        fputs(",\"undo_note\":\"undo_operation empties the slot again if it still holds this instance. It is a clear made by the bridge, not a Cubase undo step.\"",f);
    }
    else {
        fputs(",\"undo_kind\":null,\"undo_operation\":null",f);
        if(applied) fprintf(f,",\"undo_note\":\"The bridge offers no undo for this.%s\"",load?"":" Do not use Edit|Undo right after a removal.");
    }
    fputs(",\"native_undo_verified\":false,\"project_saved\":false,\"pending\":",f); emitPending(f);
    fprintf(f,",\"host_calls_this_request\":%llu,\"latched\":%s,",state.hostCalls-callsBefore,jb(state.latchedForGood())); mw::emitLevel(f);
    fputs(",\"project_touched\":true,\"host_verified_on_build\":false}",f);
}

// What the slot of the open result holds, as seen now. A description, not a settlement.
static const char* readsAs(const lc::Binding& b) {
    if(b.slot!=pending.slot) return "slot_replaced";
    const bool load=pending.action==Action::Load;
    if(pending.original(b)) return "not_applied";
    if(b.blank()) return load?"slot_empty":"applied";
    return load && b.cid==pending.cid?"applied":"other_plugin_present";
}
// 15 settles a record only against a state it can name (p0_background_plugin_load_native.inc:647-651): the slot is empty, or
// it holds the instance the submitting request loaded and read back. Here also the ORIGINAL plug-in still in place: 15's
// replace and clear skip Cubase's "discard changes?" question, this route cannot, so "keep it" is an ordinary answer.
static bool settleable(const lc::Binding& b) {return b.slot==pending.slot && (b.blank() || pending.original(b) || pending.loaded(b));}
static bool lookAgain(lc::Binding& b,const char*& reason) {
    if(mx::handlesRoot!=pending.scope.root || mx::epoch!=pending.scope.epoch) {reason="plugin_channel_epoch_or_serial_unavailable"; return false;}
    return stableBinding(pending.scope,b,reason);
}
// 15 releases the record of a project that is open but not active without reading its slot (:561-613). Bookkeeping only.
static void acknowledgeBackground(FILE* f,unsigned long long request) {
    static Registry again;
    Ask was; was.action=pending.action; was.scope=pending.scope; was.cid=pending.cid;
    lc::Binding old; old.slot=pending.slot; old.node=pending.node;
    const wchar_t* path=mw::journalPath();
    FILE* journal=nullptr;
    if(!path || _wfopen_s(&journal,path,L"ab") || !journal) {++mw::ms.journalFailures; return mw::mrefuse(f,"plugin_journal_unavailable");}
    const bool durable=journalLine(journal,was,request,"settle_background",nullptr,"acknowledged",old);
    fclose(journal);
    if(!durable) {++mw::ms.journalFailures; return mw::mrefuse(f,"plugin_journal_commit_failed");}
    if(!guardedRegistry(again) || !projectOpen(again,was.scope.root)) return mw::mrefuse(f,"SetFx_target_changed_during_settlement");
    settle();
    fprintf(f,"\"ok\":true,\"operation\":\"%s\",\"mutation_request_id\":%llu,\"receipt_released\":true,\"unknown_effect_acknowledged\":true,"
              "\"background_project_retain\":true,\"slot_readback_skipped_inactive_project\":true,\"submitted\":false,\"mutation_submitted\":false,"
              "\"native_undo_called\":false,\"history_command_called\":false,\"project_content_changed\":false,\"effect_verified\":false,"
              "\"journal_complete\":true,\"slot_reads_as\":null,\"after\":null",hs::kAcknowledge,request);
    emitAddress(f,was.scope);
    fputs(",\"pending\":null,\"error\":null,",f); mw::emitLevel(f); fputs(",\"host_calls_this_request\":0,\"project_touched\":false}",f);
}
// The explicit release (15 retain, p0_background_plugin_load_native.inc 617-624, 642-669): the caller names the receipt, the
// slot is read twice with equal content, the journal gets its line, the slot is read once more, then the record is dropped.
// No host call and no change. A slot that cannot be read is refused, as on 15; closing the project ends the record.
static void acknowledge(FILE* f,const char* op,size_t n) {
    unsigned pid=0; unsigned long long root=0,request=0;
    static Registry project;
    if(op[n]!=':' || !wr::twc::parseControl(op+n+1,pid,root,request,true)) return mw::mrefuse(f,"invalid_plugin_acknowledge_request");
    if(const char* why=hostCallRefusal()) return mw::mrefuse(f,why);
    if(!hs::receiptOpen || pid!=GetCurrentProcessId() || request!=pending.request || root!=pending.scope.root ||
       !guardedRegistry(project) || !projectOpen(project,static_cast<uintptr_t>(root)))
        return mw::mrefuse(f,"matching_plugin_slot_receipt_and_active_project_required");
    if(project.activeRoot!=static_cast<uintptr_t>(root)) return acknowledgeBackground(f,request);
    static lc::Binding now,again;
    const char* why=nullptr; const char* whyAgain=nullptr;
    const bool seen=lookAgain(now,why);
    if(mx::mismatch) {
        latch("plugin_select",mx::mismatchWhy?mx::mismatchWhy:"mixer_read_identity_mismatch"); mw::mdrop("mixer_identity_mismatch");
        return mw::mrefuse(f,mx::mismatchWhy?mx::mismatchWhy:"mixer_read_identity_mismatch");
    }
    constexpr const char* wayOut="remove the plug-in by hand or undo it by hand so that the slot is empty, or close the project; nothing is sent again";
    if(!seen) return mw::mrefuse(f,why && !strcmp(why,lc::kStale)?"SetFx_target_changed_during_settlement":why?why:lc::kStale,wayOut);
    if(!settleable(now)) {
        char extra[80]; snprintf(extra,sizeof(extra),",\"slot_reads_as\":\"%s\"",readsAs(now));
        return mw::mrefuse(f,"original_effect_instance_no_longer_verified",wayOut,extra);
    }
    Ask was; was.action=pending.action; was.scope=pending.scope; was.cid=pending.cid;
    const char* reads=readsAs(now);
    const wchar_t* path=mw::journalPath();
    FILE* journal=nullptr;
    if(!path || _wfopen_s(&journal,path,L"ab") || !journal) {++mw::ms.journalFailures; return mw::mrefuse(f,"plugin_journal_unavailable");}
    const bool durable=journalLine(journal,was,request,"settle",nullptr,"acknowledged",now);
    fclose(journal);
    if(!durable) {++mw::ms.journalFailures; return mw::mrefuse(f,"plugin_journal_commit_failed");}
#ifdef HOST16_READ_CHAIN_TEST_STEP
    HOST16_READ_CHAIN_TEST_STEP("plugin_select_before_release");
#endif
    if(!lookAgain(again,whyAgain) || !sameBinding(now,again)) return mw::mrefuse(f,"SetFx_target_changed_during_settlement");
    settle();
    fprintf(f,"\"ok\":true,\"operation\":\"%s\",\"mutation_request_id\":%llu,\"receipt_released\":true,\"unknown_effect_acknowledged\":true,"
              "\"submitted\":false,\"mutation_submitted\":false,\"native_undo_called\":false,\"history_command_called\":false,\"project_content_changed\":false,"
              "\"effect_verified\":false,\"journal_complete\":true,\"slot_reads_as\":",hs::kAcknowledge,request);
    js(f,reads); fputs(",\"after\":",f); emitSlot(f,now,true); emitAddress(f,was.scope);
    fputs(",\"pending\":null,\"error\":null,",f); mw::emitLevel(f); fputs(",\"host_calls_this_request\":0,\"project_touched\":false}",f);
}

// ── the observation that records the route ──
struct Registration {unsigned hits=0; uintptr_t creatorRva=0; unsigned long long bytes=0; bool complete=false;};
static void findRegistration(Registration& r) {   // the service id in the image's writable data; a registry entry keeps its creator 16 bytes on
    static unsigned char block[0x4000+0x20];
    const auto& m=state.report.image;
    r.complete=true;
    for(unsigned i=0;i<m.count;++i) {
        const auto& s=m.sections[i];
        if(!(s.characteristics&0x80000000u)) continue;
        for(uint32_t at=0;at<s.size;at+=0x4000) {
            const size_t want=(std::min)(static_cast<size_t>(s.size-at),sizeof(block));
            const uintptr_t from=state.base+s.rva+at;
            if(!rd(from,block,want)) {r.complete=false; continue;}
            r.bytes+=(std::min)(want,static_cast<size_t>(0x4000));
            for(size_t k=0;k<0x4000 && k+16<=want;k+=8) if(!memcmp(block+k,hs::kServiceIid,16)) {
                ++r.hits;
                uintptr_t creator=0;
                if(rdv(from+k+16,creator) && rc::imageClass(m,creator)==rc::AddressClass::ImageCode) r.creatorRva=creator-state.base;
            }
        }
    }
}
// :receipt=1 names no slot: which plug-in result is open, and what its slot holds now. Memory only; releases nothing.
static void receiptReport(FILE* f,lc::Text text) {
    using p0_insert_preset::consume;
    lc::Text value; unsigned pid=0; uintptr_t root=0;
    static Registry project;
    if(!consume(text,"expected_pid=",value) || !lc::number(value,pid) || !consume(text,"expected_root=",value) || !lc::number(value,root,16) || !root || !text.empty())
        return mw::mrefuse(f,"plugin_state_scope_required");
    if(pid!=GetCurrentProcessId()) return mw::mrefuse(f,"observation_pid_is_not_this_process");
    if(!guardedRegistry(project) || project.activeRoot!=root) return mw::mrefuse(f,"expected_root_is_not_the_active_project");
    if(hs::receiptOpen && !projectOpen(project,pending.scope.root)) settle();
    static lc::Binding now; const char* why=nullptr; bool seen=false;
    const bool here=hs::receiptOpen && pending.scope.root==root;
    if(here) {
        why=hostCallRefusal();
        if(!why) seen=lookAgain(now,why);
        if(mx::mismatch) {why=mx::mismatchWhy?mx::mismatchWhy:"mixer_read_identity_mismatch"; latch("plugin_select",why); mw::mdrop("mixer_identity_mismatch"); seen=false;}
    } else if(hs::receiptOpen) why="receipt_belongs_to_a_project_that_is_not_active";
    fprintf(f,"\"ok\":true,\"operation\":\"inspect_plugin_selection_service\",\"read_only\":true,\"receipt_only\":true,\"active_root\":\"%llx\",\"pending\":",static_cast<unsigned long long>(root));
    emitPending(f); fputs(",\"pending_root\":",f);
    if(hs::receiptOpen) fprintf(f,"\"%llx\"",static_cast<unsigned long long>(pending.scope.root)); else fputs("null",f);
    fputs(",\"pending_reads_as\":",f); js(f,seen?readsAs(now):nullptr); fputs(",\"pending_slot\":",f); emitSlot(f,now,seen);
    fputs(",\"pending_slot_why\":",f); js(f,why);
    fprintf(f,",\"acknowledge_available\":%s,\"submitted\":false,\"host_calls_this_request\":0,\"project_touched\":false}",
            jb(hs::receiptOpen && (here?seen && settleable(now):!hostCallRefusal())));
}
// How often the service id occurs in the image is reported, not required: live it is 2 (W2, 2026-12-23), and the object the
// lookup returned has passed the class, table and body gates itself.
// The reviewed evidence of the live checklist, compared by the bridge itself: all four rows, both rounds
// equal to the slot in memory, a balanced reference count, both histories unchanged. Only then does this kind of slot count.
static void admit(const lc::Binding& b) {
    if(hs::enabled() || state.latched) return;
    hs::evidence|=b.instrument?hs::InstrumentSlot:b.blank()?hs::EmptyInsert:hs::OccupiedInsert;
    if((hs::evidence&hs::Inserts)==hs::Inserts && !hs::ticket) {
        LARGE_INTEGER q{}; QueryPerformanceCounter(&q);
        hs::ticket=mix64(static_cast<uint64_t>(q.QuadPart)^mix64(state.nonce)^reinterpret_cast<uintptr_t>(&frame));
        if(!hs::ticket) hs::ticket=1;
    }
}
static void inspect(FILE* f,lc::Text text) {
    auto bad=[&](const char* why){mw::mrefuse(f,why);};
    if(text.empty() || text.front()!=':') return bad("plugin_state_scope_required");
    text.remove_prefix(1);
    if(constexpr lc::Text receipt=":receipt=1"; text.size()>receipt.size() && text.substr(text.size()-receipt.size())==receipt)
        return receiptReport(f,text.substr(0,text.size()-receipt.size()));
    bool call=false; uint64_t nonce=0;
    constexpr lc::Text marker=":call=1:pid=";
    const auto at=text.find(marker);
    if(at!=lc::Text::npos) {
        const auto rest=text.substr(at+marker.size()); const auto split=rest.find(":nonce=");
        unsigned pid=0;
        if(split==lc::Text::npos || !lc::number(rest.substr(0,split),pid) || !hex16(rest.substr(split+7),nonce)) return bad("pid_and_single_use_nonce_from_status_or_report_required");
        if(pid!=GetCurrentProcessId()) return bad("observation_pid_is_not_this_process");
        call=true; text=text.substr(0,at);
    }
    static lc::Scope scope;
    if(!lc::scopedAddress(text,scope,!call,true)) return bad("plugin_state_scope_required");
    if(call && modulatorSlot(scope)) return bad("selection_service_observation_is_for_inserts_and_instruments");
    if(call) {
        if(!wr::granted(1)) return bad("write_level_1_required");
        if(!state.nonceOutstanding || nonce!=state.nonce) return bad("observation_nonce_stale_or_replayed");
        state.nonceOutstanding=false;
        if(nowMs()-state.nonceIssuedMs>kNonceLifetimeMs) return bad("observation_nonce_expired");
    }
    if(!open(f,scope,frame)) return;
    // An open result of THIS slot: say what the slot holds now. The record stays (only acknowledge releases it).
    const char* reads=nullptr;
    if(hs::receiptOpen && pending.scope.root==scope.root && pending.scope.epoch==scope.epoch && pending.scope.serial==scope.serial &&
       pending.scope.instrument==scope.instrument && pending.scope.slot==scope.slot) reads=readsAs(frame.slot);
    if(frame.slot.strip || modulatorSlot(scope)) {
        // open() checked the active project, channel and scoped folder.
        // Neither section uses instrument selection for this observation.
        fputs("\"ok\":true,\"operation\":\"inspect_plugin_selection_service\",\"read_only\":true,"
              "\"report_only\":true,\"memory_only\":true,\"verdict\":",f);
        js(f,modulatorSlot(scope)?"modulator_slot_binding_only":"strip_slot_binding_only");
        fputs(",\"why\":null,\"slot\":",f);
        emitSlot(f,frame.slot,true); emitAddress(f,scope);
        fputs(",\"pending_reads_as\":",f); js(f,reads);
        fputs(",\"pending\":",f); emitPending(f);
        fputs(",\"submitted\":false,\"mutation_submitted\":false,\"switches_anything_on\":false,"
              "\"host_calls_this_request\":0,\"project_touched\":false}",f);
        return;
    }
    static Registration found; found=Registration{};
    bool rows[4]={};
    auto look=[&]{
        NativeRegionCacheScope regions;
        for(unsigned i=0;i<4;++i) rows[i]=gate(i==hs::Clear?frame.slot.slot+0x5b8:0,static_cast<hs::Index>(i),i==hs::Clear?0:state.base+hs::kServiceVt);
        mx::resetRequest(); findRegistration(found);
    };
    if(!H16_GUARD(look,"host16_plugin_select_tables")) return bad("read_chain_guarded_read_fault");
    const bool tables=rows[0] && rows[1] && rows[2] && rows[3];
    if(call && tables) mw::guardedMixHists(frame.mix,frame.mixRows);   // reported beside the verdict
    bool setFx=false;   // reported beside the verdict: it is another route
    auto lookFx=[&]{NativeRegionCacheScope regions; setFx=setFxOk(frame.slot);};
    if(!H16_GUARD(lookFx,"host16_plugin_select_setfx")) setFx=false;
    static Trace t[2]; t[0]=t[1]=Trace{};
    const unsigned long long callsBefore=state.hostCalls;
    const char* why=tables?nullptr:"selection_service_rows_differ";
    bool match=tables;
    if(!tables) withdraw();
    bool mixSeen=false,mixMoved=false,projectSeen=false,projectMoved=false; static mw::MixHists mix;
    if(call && tables) {
        auto observe=[&]{
            for(auto& x:t) {
                const uintptr_t service=obtain(x);
                if(!service) return;
                if(selected(service,frame.slot.slot,x,x.getBefore,x.uidBefore) && !agrees(frame.slot,x.getBefore,x.uidBefore)) x.why="selection_service_disagrees_with_the_slot";
                release(service,x);
                if(x.why) return;
            }
        };
        if(!H16_GUARD(observe,"host16_plugin_select_observation")) {
            state.hostFault=true; why="read_chain_guarded_fault_during_host_call"; latch("plugin_select",why); mw::mdrop("host_fault"); wr::wdrop("host_fault");
        }
        for(const auto& x:t) {
            if(!why) why=x.why;
            if(!why && x.obtained!=x.released) why="plugin_selection_service_not_released";   // reported, no latch
        }
        if(!why && t[0].releaseResult!=t[1].releaseResult) why="service_reference_count_not_balanced";
        static wr::History history; static wr::History mixRows[mw::kMaxMixHistories];   // both histories are reported, never judged: 15 reads neither for a load, and Cubase may list an earlier step meanwhile
        static lc::Binding after; const char* slotWhy=nullptr;
        if(!why && !wr::freshProject(scope.root,frame.epoch)) why="project_changed_during_the_observation";
        projectSeen=frame.historyRead && wr::guardedHistory(history,scope.root); projectMoved=projectSeen && history.token!=frame.history.token;
        mixSeen=mw::guardedMixHists(mix,mixRows) && mix.complete && mix.count && frame.mix.ok && frame.mix.complete && frame.mix.count;   // only what was read completely is compared
        mixMoved=mixSeen && mix.token!=frame.mix.token;
        if(!why && (!stableBinding(scope,after,slotWhy) || !sameBinding(after,frame.slot))) why="slot_changed_during_the_observation";
        match=!why;
        if(match) admit(frame.slot);
        else if(state.hostFault || t[0].differs || t[1].differs) withdraw();   // a changed project or slot says nothing about the service
        wr::wuse();
    }
    fprintf(f,"\"ok\":%s,\"operation\":\"inspect_plugin_selection_service\",\"read_only\":true,\"report_only\":true,\"verdict\":",jb(match));
    js(f,!match?"differs":call?"matches_expectation":"tables_match_no_call_made"); fputs(",\"why\":",f); js(f,why);
    fprintf(f,",\"observed_in_build\":%s,\"rows\":{\"release\":%s,\"select\":%s,\"selected\":%s,\"clear\":%s},\"setfx_rows_ok\":%s,\"gate\":",jb(hs::enabled()),
            jb(rows[hs::Release]),jb(rows[hs::Select]),jb(rows[hs::Selected]),jb(rows[hs::Clear]),jb(setFx)); emitGateLog(f,true);
    fprintf(f,",\"registration\":{\"matches\":%u,\"complete\":%s,\"creator_rva\":",found.hits,jb(found.complete)); if(found.creatorRva) jhex(f,found.creatorRva); else fputs("null",f);
    fputs("},\"slot\":",f); emitSlot(f,frame.slot,true); emitAddress(f,scope);
    fputs(",\"rounds\":[",f);
    if(call) for(unsigned i=0;i<2;++i) {fputs(i?",{":"{",f); emitTrace(f,t[i]); fprintf(f,",\"release_result\":%u}",t[i].releaseResult);}
    fputs("],\"pending_reads_as\":",f); js(f,reads); fputs(",\"pending\":",f); emitPending(f);
    if(call) fprintf(f,",\"mixconsole_history_read\":%s,\"mixconsole_history_changed\":%s,\"project_history_changed\":%s",jb(mixSeen),mixSeen?jb(mixMoved):"null",projectSeen?jb(projectMoved):"null"); else {fputc(',',f); issueNonce(f);}
    fprintf(f,",\"observed_in_process\":{\"empty_insert\":%s,\"occupied_insert\":%s,\"instrument\":%s},\"ticket\":",
            jb((hs::evidence&hs::EmptyInsert)!=0),jb((hs::evidence&hs::OccupiedInsert)!=0),jb((hs::evidence&hs::InstrumentSlot)!=0));
    if(hs::admitted()) fprintf(f,"\"%016llx\"",hs::ticket); else fputs("null",f);
    fprintf(f,",\"submitted\":false,\"switches_anything_on\":%s,\"host_calls_this_request\":%llu,\"latched\":%s,\"project_touched\":false}",
            jb(!hs::enabled() && hs::admitted()),state.hostCalls-callsBefore,jb(state.latchedForGood()));
}
}  // namespace select
