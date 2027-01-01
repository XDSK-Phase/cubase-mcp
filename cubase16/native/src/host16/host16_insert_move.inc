#pragma once
// Insert effects: move into an empty slot, reorder onto an occupied one, retain / undo / reconcile (15: p0_insert_move_native.inc).
// Included in pl after the selection module, whose project, history and user checks it uses.
//
// Wire, reply members and receipt are those of 15. The 16-slot frame holds device pointers: the node token that a 16 plugin_id carries.
// One forward request = one host gesture. The host's own content (parameters, power, bypass) is not compared afterwards: it is the same
// device object in another slot (PARADIGM rule 6). Playing, recording, a changed project history, an open edit group, the mouse and the text caret
// refuse nothing: 15 does not ask for them (eligible, p0_insert_move_native.inc:66-72).
//
// Every refusal and its 15 source (N = baseline-D156/native/p0_insert_move_native.inc, W = p0_insert_move_wire.hpp):
//   invalid_or_stale_scoped_insert_move_request ........ N:53-65, 275; W parse
//   exact_pending_insert_move_scope_and_receipt_required  N:283
//   finish_pending_mixer_edits_before_insert_move ...... N:66-72, 286 (another open edit, or the transport cannot be read)
//   insert_move_slot_owner_or_ordinal_unverified ....... N:112-128 (owner, ordinal, folder, 16 children, slot method 0x3f8)
//   insert_slot_child_is_not_the_bound_effect .......... N:148, 160 (one child, one device per slot)
//   insert_folder_message_handler_differs, insert_move_call_gate_refused, insert_move_message_call_gate_refused:
//                                                        N:105-106, 121 (15 compares its binary and the folder's methods)
//   insert_move_mixer_owner_changed_during_readback .... N:164-176
//   stale_expected_16_slot_instance_snapshot ........... N:296
//   wrong_insert_source_target_occupancy_or_no_empty_... N:298-299; W project
//   insert_move_write_ahead_failed_no_native_call ...... N:301-302
//   insert_move_context_changed_after_journal_no_native_call  N:305-307
//   retain / undo / reconcile .......................... N:336-404, one for one
// The mixer level (mrefuse / needMixerLevel) and the read level belong to the trunk's ladder, not to this module.
namespace move {
namespace im = host16_insert_move;
namespace iw = p0_insert_move_wire;
using iw::Action;
using iw::Frame;
struct Rack {
    uintptr_t channel=0,folder=0,folderVt=0;
    uintptr_t slots[16]{};
    lc::ClassID cids[16];
    bool named[16]{};
    Frame devices{};
    bool restricted=false;
    bool modulators=false;
    int width=16;
    bool same(const Rack& b) const {return modulators==b.modulators && width==b.width && channel==b.channel && folder==b.folder && folderVt==b.folderVt && !memcmp(slots,b.slots,sizeof(slots)) && devices==b.devices && restricted==b.restricted;}
    bool sameSlots(const Rack& b) const {return modulators==b.modulators && width==b.width && channel==b.channel && folder==b.folder && !memcmp(slots,b.slots,sizeof(slots));}
};
struct Receipt {   // valid while im::receiptOpen
    iw::Request request;
    unsigned long long id=0;
    Rack before;
    Frame expected{},last{};
    bool verified=false,unknown=false;
    unsigned planned=0,submitted=0,compensated=0;
};
static Receipt& owned() {static Receipt* p; if(!p) p=new Receipt(); return *p;}
static void settle() {owned()=Receipt{}; im::receiptOpen=false; im::receiptRoot=0;}
static bool peers() {   // every open result but this lane's own
    const bool mine=im::receiptOpen; im::receiptOpen=false;
    const bool others=wr::moves11::peerPending(); im::receiptOpen=mine; return others;
}
constexpr const char* const kNames[]={"move_insert_slot_to_empty","reorder_insert_slot","retain_insert_slot_move","undo_insert_slot_move","reconcile_insert_slot_move"};
constexpr const char kInspect[]="inspect_insert_slot_order";
static bool owns(lc::Text name) {
    if(name==kInspect) return true;
    for(const char* k:kNames) if(name==k) return true;
    return false;
}

// ── the rack, from memory ──
static const char* readRack(unsigned serial,Rack& r,bool mod) {
    r=Rack{}; r.modulators=mod;
    const char* why=nullptr;
    if(!(r.channel=select::channelOf(serial,why))) return why;
    static mw::Target t; rc::resetInPlace(t); t.channel=r.channel;
    // Both groups store APluginSlots. Use the existing modulator role check, including category 10.
    const uintptr_t first=mw::insertSlotOf(t,mod ? ::host16_slot_kind::kModulatorBase : 0);
    if(!first) return t.why?t.why:"missing_live_insert_slot";
    if(!rdv(first+im::kFolderInSlot,r.folder) || mx::classOf(r.folder)<0 || !rdv(r.folder,r.folderVt)) return "insert_move_slot_owner_or_ordinal_unverified";
    uintptr_t handler=0;
    if(!rdv(r.folderVt+im::kFolderMessageSlot*sizeof(uintptr_t),handler) || handler!=state.base+im::kFolderMessageRva) return "insert_folder_message_handler_differs";
    if(mod) {
        // Same channel and same concrete folder implementation as Inserts. Do not apply SetFx.
        static mw::Target ins; rc::resetInPlace(ins); ins.channel=r.channel;
        const uintptr_t is=mw::insertSlotOf(ins,0);
        uintptr_t parent=0,vt=0,group=0;
        if(!rdv(r.channel+::host16::modulators::kChannelModulatorsFolder,group) || group!=r.folder)
            return "modulator_folder_binding_changed";
        if(!is || !rdv(is+im::kFolderInSlot,parent) || !parent || parent==r.folder ||
           !rdv(parent,vt) || vt!=r.folderVt || !mx::nameIs(r.folder,"Modulators"))
            return "modulator_order_folder_differs";
    }
    const mx::MixKids k=mx::kids(r.folder);
    if(!k.ok || (mod ? k.count<1 || k.count>16 || k.count!=t.liveSlots : k.count!=16))
        return mod ? "modulator_order_width_unavailable" : "insert_folder_does_not_hold_16_slots";
    r.width=static_cast<int>(k.count);
    for(unsigned i=0;i<k.count;++i) {
        const uintptr_t slot=mx::childAt(k,i);
        uintptr_t vt=0,folder=0,effect=0; uint32_t ordinal=~0u,flags=0;
        if(!slot || (!i && slot!=first) || mx::classOf(slot)<0 || !rdv(slot,vt) || vt!=state.base+mf::kPluginSlotVt0 ||
           !rdv(slot+im::kFolderInSlot,folder) || folder!=r.folder || !rdv(slot+im::kOrdinalInSlot,ordinal) || ordinal!=i ||
           !rdv(slot+im::kFlagsInSlot,flags) || !rdv(slot+mf::kSlotEffect,effect)) return "insert_move_slot_owner_or_ordinal_unverified";
        if(mod) {
            uint32_t role=0,category=0;
            if(!rdv(slot+mf::kSlotMode,role) || !rdv(slot+::host16_slot_kind::kCategoryInSlot,category) ||
               !::host16_slot_kind::modulator(role,category)) return "modulator_slot_role_changed";
        }
        const mx::MixKids inner=mx::kids(slot);
        if(!inner.ok || inner.count!=(effect?1u:0u) || (effect && (mx::childAt(inner,0)!=effect || mx::classOf(effect)<0))) return "insert_slot_child_is_not_the_bound_effect";
        for(unsigned j=0;effect && j<i;++j) if(r.devices[j]==effect) return "insert_slot_child_is_not_the_bound_effect";
        r.slots[i]=slot; r.devices[i]=effect; r.restricted=r.restricted || (flags&im::kRestricted)!=0;
        if(effect && rdv(effect,vt) && vt==state.base+mf::kInternalEffectVt0) r.named[i]=!lc::readCid(Live{},effect,r.cids[i]);
    }
    return nullptr;
}
static bool stableRack(unsigned serial,Rack& r,const char*& why,bool mod) {   // two complete walks that agree
    static Rack again;
    auto body=[&]{
        NativeRegionCacheScope regions;
        why=readRack(serial,r,mod);
        if(!why) why=readRack(serial,again,mod);
        if(!why && !r.same(again)) why="insert_move_mixer_owner_changed_during_readback";
    };
    if(!H16_GUARD(body,"host16_insert_move_rack")) why="read_chain_guarded_read_fault";
    return !why;
}

// ── the gate ──
static bool fixedOk(im::Fixed i) {
    const auto& t=im::kFixed[i]; ++gateLog.checked;
    const auto r=host16::fixed::check(state.base,&t,[](uintptr_t a){return rc::imageClass(state.report.image,a)==rc::AddressClass::ImageCode;},Reader{});
    if(!r.ok && !gateLog.id) {gateLog.id=t.id; gateLog.why=r.why; gateLog.object=0;}
    return r.ok;
}
static bool setOk(uintptr_t object,uintptr_t vtable=0) {
    ++gateLog.checked;
    const auto g=cg::check(state.report.image,state.base,object,&im::kSet,true,Reader{},vtable);
    if(!g.ok && !gateLog.id) {gateLog.id=im::kSet.id; gateLog.why=g.why; gateLog.object=object;}
    return g.ok;
}
static bool tablesOk() {
    bool ok=false;
    auto body=[&]{NativeRegionCacheScope regions; ok=fixedOk(im::Ctor) && fixedOk(im::Dtor) && fixedOk(im::Drop) && setOk(0,state.base+im::kSet.vtableRva);};
    return H16_GUARD(body,"host16_insert_move_tables") && ok;
}

// ── one request ──
static select::Frame& frame() {static select::Frame* p; if(!p) p=new select::Frame(); return *p;}
static bool open(FILE* f,unsigned pid,uintptr_t root,uint64_t epoch,unsigned serial,Rack& rack,bool mod) {
    select::Frame& x=frame();
    if(const char* why=hostCallRefusal()) {mw::mrefuse(f,why); return false;}
    gateLogReset();
    if(!guardedRegistry(x.project)) {
        if(x.project.identityMismatch) latch("4_registry",x.project.error);
        mw::mrefuse(f,x.project.error?x.project.error:"registry_unavailable"); return false;
    }
    if(im::receiptOpen && !select::projectOpen(x.project,im::receiptRoot)) settle();   // its slots are gone with its project
    if(pid!=GetCurrentProcessId() || root!=x.project.activeRoot || mx::handlesRoot!=root || mx::epoch!=epoch || !serial) {
        mw::mrefuse(f,"invalid_or_stale_scoped_insert_move_request","inspect_mixer_channel_state gives the track_id of each channel"); return false;
    }
    x.epoch=state.scopeEpoch;
    const char* why=nullptr;
    const bool stable=stableRack(serial,rack,why,mod);
    if(mx::mismatch) {
        why=mx::mismatchWhy?mx::mismatchWhy:"mixer_read_identity_mismatch";
        latch("insert_move",why); mw::mdrop("mixer_identity_mismatch"); mw::mrefuse(f,why); return false;
    }
    if(!stable) {mw::mrefuse(f,why); return false;}
    return true;
}
// 15 eligible(), N:66-72: no other open edit, and a readable transport. 15 calls the second one notRecording(), but it
// only reads (p0_insert_slots_native.inc:158-162): a running take does not refuse.
static bool eligible(uintptr_t root) {
    static TransportMemory t;
    return !peers() && guardedTransportMemory(t,root);
}
// Reported, never a condition: 15 adds "recording":true to every reply of a write (prepare_multi_bridge.py:690-707). A move lies in the
// MixConsole history, not in the history group of the take, so receipt and undo stay as they are, as on 15.
static bool takeRunning=false;
static void noteTake(uintptr_t root) {static TransportMemory t; takeRunning=guardedTransportMemory(t,root) && t.recording.read && t.recording.value;}
// Repeated immediately before the changing call, as 15 does (N:305-307, 372-375): level, project, other open edits, and the same order.
static const char* unchanged(const iw::Request& q,const Rack& rack) {
    NativeRegionCacheScope regions;
    static Rack b;
    mw::mcheck();
    if(mw::ms.level<1 || frame().epoch!=state.scopeEpoch || mw::ms.grantEpoch!=state.scopeEpoch || hostCallRefusal()) return "write_permission_changed_before_submit";
    if(!eligible(q.root)) return "finish_pending_mixer_edits_before_insert_move";
    if(!wr::freshProject(q.root,frame().epoch) || mx::handlesRoot!=q.root || mx::epoch!=q.epoch || readRack(q.serial,b,q.modulators) || !b.same(rack)) return "insert_move_context_changed_after_journal_no_native_call";
    return nullptr;
}
struct Trace {unsigned started=0,returned=0; bool submitted=false,back=false,destroyed=false; const char* why=nullptr;};
template<class Call> static void counted(Trace& t,Call call) {++t.started; mw::mcall(); call(); ++t.returned;}
// The message holds the two slots by name, as in F.move.post; the missing folders are taken from the slots, duplicate and targetReplace stay off.
static void submit(const iw::Request& q,const Rack& rack,int from,int to,Trace& t) {
    static const char kMessage[]="ASlotDragging",kSource[]="sourceSlot",kTarget[]="targetSlot";
    alignas(16) static unsigned char message[im::kMessageBytes];
#ifdef HOST16_READ_CHAIN_TEST_STEP
    HOST16_READ_CHAIN_TEST_STEP("insert_move_before_calls");
#endif
    if((q.modulators && rack.restricted) || q.modulators!=rack.modulators || from<0 || from>=rack.width || to<0 || to>=rack.width ||
       !rack.slots[from] || !rack.slots[to]) {t.why="move_outside_bound_slots";return;}
    if((t.why=unchanged(q,rack))!=nullptr) return;
    memset(message,0,sizeof(message));
    const uintptr_t view=reinterpret_cast<uintptr_t>(message)+im::kMessageView;
    auto at=[](im::Fixed i){return callAddress(state.base+im::kFixed[i].rva);};
    counted(t,[&]{reinterpret_cast<void*(*)(void*,const char*)>(at(im::Ctor))(message,kMessage);});
    [&]{
        using Set=void(*)(void*,const char*,void*,bool);
        const int slots[]={from,to};
        for(int i=0;i<2;++i) {
            if(!setOk(view)) {t.why="insert_move_message_call_gate_refused"; return;}
            counted(t,[&]{reinterpret_cast<Set>(callAddress(state.base+im::kSet.targetRva))(reinterpret_cast<void*>(view),i?kTarget:kSource,reinterpret_cast<void*>(rack.slots[slots[i]]),false);});
        }
#ifdef HOST16_READ_CHAIN_TEST_STEP
        HOST16_READ_CHAIN_TEST_STEP("insert_move_before_submit");
#endif
        if((t.why=unchanged(q,rack))!=nullptr) return;
        t.submitted=true; im::receiptOpen=true; im::receiptRoot=q.root; ++mw::ms.setterCalls;
        counted(t,[&]{reinterpret_cast<void(*)(void*,void*)>(at(im::Drop))(reinterpret_cast<void*>(rack.folder),message);});
        t.back=true;
    }();
    counted(t,[&]{reinterpret_cast<void(*)(void*)>(at(im::Dtor))(message);}); t.destroyed=true;
}

// ── replies ──
static void emitFrame(FILE* f,const Frame* s) {
    if(!s) {fputs("null",f); return;}
    for(size_t i=0;i<16;++i) fprintf(f,"%s\"%llx\"",i?",":"[",static_cast<unsigned long long>((*s)[i]));
    fputc(']',f);
}
static void scopeText(FILE* f,const iw::Request& r) {
    if(r.modulators) fputs("section=Modulators:",f);
    fprintf(f,"expected_pid=%u:expected_root=%llx:track_id=%llx-%u:from_slot=%d:to_slot=%d:expected_instances=",r.pid,static_cast<unsigned long long>(r.root),
            static_cast<unsigned long long>(r.epoch),r.serial,r.from,r.to);
    for(size_t i=0;i<16;++i) fprintf(f,"%s%llx",i?",":"",static_cast<unsigned long long>(r.expected[i]));
}
static bool journal(const iw::Request& r,unsigned long long id,unsigned long long receipt,const char* phase,const Frame* before,const Frame* target,const Frame* seen,unsigned done) {
    const wchar_t* path=mw::journalPath(); FILE* j=nullptr;
    if(!path || _wfopen_s(&j,path,L"ab") || !j) {++mw::ms.journalFailures; return false;}
    fprintf(j,"{\"request\":%llu,\"kind\":\"insert_slot_move\",\"host\":\"cubase16\",\"receipt\":%llu,\"phase\":\"%s\",\"scope\":\"",id,receipt,phase); scopeText(j,r);
    fprintf(j,"\",\"compensation_steps_verified\":%u,\"before\":",done); emitFrame(j,before); fputs(",\"target\":",j); emitFrame(j,target); fputs(",\"observed\":",j); emitFrame(j,seen); fputs("}\n",j);
    const bool durable=mw::journalCommit(j); fclose(j);
    if(!durable) ++mw::ms.journalFailures;
    return durable;
}
struct Reply {
    bool ok=false,submitted=false,verified=false,released=false,unknown=false;
    unsigned long long id=0,receipt=0,calls=0;
    unsigned planned=0,steps=0,stepsVerified=0;
    const char* disposition=nullptr; const char* error=nullptr; const Rack* after=nullptr; Trace trace;
};
static void emit(FILE* f,const iw::Request& r,Action action,const Reply& o) {
    if(r.modulators) fputs("\"section\":\"Modulators\",",f);
    if(takeRunning) fputs("\"recording\":true,",f);
    fprintf(f,"\"ok\":%s,\"operation\":\"%s\",\"read_only\":%s,\"from_slot\":%d,\"to_slot\":%d,\"submitted\":%s,\"mutation_submitted\":%s,\"effect_verified\":%s,"
              "\"receipt_released\":%s,\"result_unknown\":%s,\"receipt_id\":%llu,\"native_history_owned\":false,\"native_mixconsole_undo_called\":false,",
            jb(o.ok),kNames[static_cast<unsigned>(action)],jb(!o.submitted),r.from,r.to,jb(o.submitted),jb(o.submitted),jb(o.verified),jb(o.released),jb(o.unknown),o.receipt);
    // "appended" as on 15 (p0_insert_move_native.inc:324,390): true for every verified move. No number: Cubase lists the step on its idle tick, after
    // this request, so nothing read here could count it. inspect_mixconsole_history shows it afterwards.
    fprintf(f,"\"mixconsole_history_appended\":%s,\"mixconsole_new_entries\":null",jb(o.submitted && (o.verified || o.stepsVerified)));
    fprintf(f,",\"planned_compensation_steps\":%u,\"submitted_compensation_steps\":%u,\"verified_compensation_steps\":%u,\"recovery_kind\":",o.planned,o.steps,o.stepsVerified);
    js(f,action==Action::Undo?"compensating_inverse_moves":nullptr); fputs(",\"disposition\":",f); js(f,o.disposition); fputs(",\"error\":",f); js(f,o.error);
    fputs(",\"after_instances\":",f); emitFrame(f,o.after?&o.after->devices:nullptr); fputs(",\"after_device_ptrs\":",f); emitFrame(f,o.after?&o.after->devices:nullptr);
    if(o.receipt && !o.released) for(const char* op:{"retain","undo","reconcile"}) {fprintf(f,",\"%s_operation\":\"%s_insert_slot_move:",op,op); scopeText(f,r); fprintf(f,":receipt=%llu\"",o.receipt);}
    fprintf(f,",\"operation_request_id\":%llu,\"mutation_request_id\":%llu,\"calls_started\":%u,\"calls_returned\":%u,\"message_destroyed\":%s,\"gate\":",o.id,o.submitted?o.id:o.receipt,o.trace.started,o.trace.returned,jb(o.trace.destroyed));
    emitGateLog(f,true);
    fprintf(f,",\"project_saved\":false,\"host_calls_this_request\":%llu,\"latched\":%s,\"project_touched\":%s,",o.calls,jb(state.latchedForGood()),jb(o.submitted)); mw::emitLevel(f); fputc('}',f);
}
// One gesture and its read-back. false: a fault in the host, everything is latched.
static bool gesture(const iw::Request& q,const Rack& rack,int from,int to,Reply& o,Rack& after,bool& readable) {
    o.trace=Trace{}; readable=false;
    const unsigned long long calls=state.hostCalls;
    auto body=[&]{submit(q,rack,from,to,o.trace);};
    const bool returned=H16_GUARD(body,"host16_insert_move_call");
    o.calls+=state.hostCalls-calls; o.submitted=o.submitted || o.trace.submitted;
    if(!returned) {
        state.hostFault=true; latch("insert_move","read_chain_guarded_fault_during_host_call"); mw::mdrop("host_fault"); wr::wdrop("host_fault");
        o.error="read_chain_guarded_fault_during_host_call"; return false;
    }
    if(!o.trace.submitted) return true;
    ++mw::ms.writes;
    const char* why=nullptr;
    readable=wr::freshProject(q.root,frame().epoch) && mx::handlesRoot==q.root && mx::epoch==q.epoch && stableRack(q.serial,after,why,q.modulators) && after.sameSlots(rack);
    return true;
}
static void forward(FILE* f,const iw::Request& q,Action action,Reply& o,Rack& now) {
    auto refuse=[&](const char* why){o.error=why; ++mw::ms.refusals; emit(f,q,action,o);};
    if(now.devices!=q.expected) {o.after=&now; return refuse("stale_expected_16_slot_instance_snapshot");}
    if(now.restricted) return refuse("insert_move_slot_owner_or_ordinal_unverified");
    // Where an occupied target makes room depends on the target slot's kind (15 asks the host and predicts one order). Both orders are
    // what the host does for this one gesture, so the read-back accepts either; the 15 client sends only moves where they are equal.
    Frame plain,anchored;
    if(!iw::project(now.devices,q.from,q.to,action==Action::Reorder,false,plain,now.width) || !iw::project(now.devices,q.from,q.to,action==Action::Reorder,true,anchored,now.width))
        return refuse("wrong_insert_source_target_occupancy_or_no_empty_slot_for_reorder");
    if(!journal(q,o.id,o.id,"forward_before",&now.devices,&plain,&now.devices,0)) return refuse("insert_move_write_ahead_failed_no_native_call");
    Receipt& r=owned(); r=Receipt{}; r.request=q; r.id=o.id; r.before=now; r.expected=plain; r.last=now.devices; r.unknown=true;
    static Rack after; bool readable=false;
    const bool alive=gesture(q,now,q.from,q.to,o,after,readable);
    if(!o.submitted) {settle(); journal(q,o.id,o.id,"not_submitted",&now.devices,&plain,nullptr,0); return refuse(o.error?o.error:o.trace.why);}
    o.receipt=o.id;
    const bool applied=alive && readable && (after.devices==plain || after.devices==anchored),same=alive && readable && after.devices==now.devices;
    o.after=readable?&after:nullptr;
    if(applied) {r.expected=r.last=after.devices; r.verified=true;}
    const bool durable=journal(q,o.id,o.id,"forward_after",&r.before.devices,&r.expected,o.after?&after.devices:nullptr,0);
    o.verified=applied; o.ok=applied && durable; r.unknown=!o.ok;
    if(applied) ++mw::ms.verified;
    if(durable && same) {o.released=true; o.disposition="unchanged"; settle();} else {o.unknown=!o.ok; o.disposition=applied?"applied":"unresolved";}
    if(!o.error) o.error=!durable?"insert_move_post_read_journal_failed":applied?nullptr:same?"cubase_insert_move_observed_no_change":"insert_move_post_read_not_exact";
    mw::muse(); emit(f,q,action,o);
}
static void resolve(FILE* f,const iw::Request& q,Action action,Reply& o,Rack& now) {
    Receipt& r=owned();
    auto refuse=[&](const char* why){o.error=why; ++mw::ms.refusals; emit(f,q,action,o);};
    o.after=&now;
    if(!now.sameSlots(r.before)) return refuse("insert_move_receipt_owner_or_slot_structure_changed");
    const bool isAfter=now.devices==r.expected && r.verified;
    if(action!=Action::Undo) {
        o.planned=r.planned; o.steps=r.submitted; o.stepsVerified=r.compensated;
        if(action==Action::Retain && (!isAfter || !r.verified || r.submitted)) return refuse("insert_move_retain_requires_exact_verified_forward_snapshot");
        // open() has already obtained two identical complete orders via stableRack.
        // Matching scope, receipt and slots are mandatory, but a new order belongs
        // to its author. Reconcile releases our bookkeeping without undoing it.
        if(!journal(q,o.id,r.id,action==Action::Retain?"retained":"reconciled",&r.before.devices,&r.expected,&now.devices,r.compensated)) {o.unknown=r.unknown; return refuse("insert_move_settlement_journal_failed_receipt_retained");}
        o.disposition=action==Action::Reconcile?"current_rack_observed_move_unconfirmed":"applied";
        o.released=o.ok=true; o.verified=action==Action::Retain && isAfter;
        settle(); return emit(f,q,action,o);
    }
    if(!r.verified || r.submitted || !isAfter) return refuse("insert_move_compensation_requires_exact_original_after_16_slot_snapshot");
    std::vector<p0_insert_move_permutation::Step> steps;
    // RC8: the original and inverse gestures on a full rack each free the
    // source slot. Both placement modes must reconstruct exactly the same order.
    const bool full=std::find(now.devices.begin(),now.devices.begin()+now.width,uintptr_t(0))==now.devices.begin()+now.width;
    if(full) {
        Frame plain,anchored;
        if(!iw::project(now.devices,q.to,q.from,true,false,plain,now.width) ||
           !iw::project(now.devices,q.to,q.from,true,true,anchored,now.width) ||
           plain!=r.before.devices || anchored!=plain) return refuse("full_rack_inverse_not_exact");
        steps.push_back({q.to,q.from});
    } else if(!p0_insert_move_permutation::plan(now.devices,r.before.devices,steps) || steps.empty()) {
        return refuse("no_lossless_empty_slot_compensation_plan");
    }
    o.planned=r.planned=static_cast<unsigned>(steps.size());
    static Rack current,after; current=now;
    for(const auto& s:steps) {
        Frame next;
        if(!iw::project(current.devices,s.from,s.to,full,false,next,current.width) || (full && next!=r.before.devices)) {
            o.unknown=o.submitted; return refuse("insert_move_compensation_order_changed");
        }
        if(!journal(q,o.id,r.id,"compensate_before",&r.before.devices,&next,&current.devices,o.stepsVerified)) {o.unknown=o.submitted; return refuse("insert_move_compensation_write_ahead_failed");}
        bool readable=false; const unsigned before=o.steps;
        const bool alive=gesture(q,current,s.from,s.to,o,after,readable);
        if(o.trace.submitted) {o.steps=before+1; ++r.submitted; r.unknown=true;}
        else {o.unknown=o.submitted; return refuse(o.trace.why && !o.submitted?o.trace.why:"insert_move_compensation_snapshot_drift_no_more_native_calls");}
        const bool exact=alive && readable && after.devices==next;
        if(exact) {current=after; r.last=next; ++r.compensated; ++o.stepsVerified;}
        if(!journal(q,o.id,r.id,"compensate_after",&r.before.devices,&next,readable?&after.devices:nullptr,o.stepsVerified) || !exact) {
            o.after=readable?&after:nullptr; o.unknown=true;
            return refuse(o.error?o.error:"insert_move_compensation_partial_or_unverified_no_automatic_retry");
        }
    }
    o.after=&current; o.ok=o.verified=o.released=true; o.disposition="compensated"; mw::muse(); settle(); emit(f,q,action,o);
}
static void inspect(FILE* f,lc::Text text) {
    const bool mod=select::take(text,"section=Modulators:");
    unsigned pid=0,serial=0; uintptr_t root=0,epoch=0; lc::Text v;
    const auto bad=[&]{mw::mrefuse(f,"invalid_or_stale_scoped_insert_move_request","inspect_mixer_channel_state gives the track_id of each channel");};
    if(!iw::field(text,"expected_pid=",v) || !iw::number(v,pid,10) || !iw::field(text,"expected_root=",v) || !iw::number(v,root,16) || !iw::field(text,"track_id=",v,true)) return bad();
    const auto dash=v.find('-');
    if(dash==v.npos || !iw::number(v.substr(0,dash),epoch,16) || !iw::number(v.substr(dash+1),serial,10)) return bad();
    static Rack rack;
    if(!open(f,pid,root,epoch,serial,rack,mod)) return;
    if (mod) fprintf(f,"\"section\":\"Modulators\",\"slot_count\":%d,",rack.width);
    const bool tables=tablesOk();
    fprintf(f,"\"ok\":true,\"operation\":\"%s\",\"read_only\":true,\"active_root\":\"%llx\",\"track_id\":\"%llx-%u\",\"instances\":",kInspect,static_cast<unsigned long long>(root),static_cast<unsigned long long>(epoch),serial);
    emitFrame(f,&rack.devices); fputs(",\"class_ids\":[",f);
    for(unsigned i=0;i<16;++i) {char s[33]{}; rack.cids[i].print(s); if(i) fputc(',',f); js(f,rack.named[i]?s:nullptr);}
    fprintf(f,"],\"folder_class_rva\":\"0x%llx\",\"edit_restricted\":%s,\"call_tables_match\":%s,\"gate\":",static_cast<unsigned long long>(rack.folderVt-state.base),jb(rack.restricted),jb(tables)); emitGateLog(f,true);
    fprintf(f,",\"move_available\":%s,\"open_receipt\":",jb(im::enabled() && tables && !rack.restricted));
    if(im::receiptOpen) fprintf(f,"%llu",owned().id); else fputs("null",f);
    fputs(",\"submitted\":false,\"host_calls_this_request\":0,\"project_touched\":false}",f);
}
static void dispatch(FILE* f,const char* op,size_t n) {
    const lc::Text name(op,n); lc::Text rest(op+n);
    if(!rest.empty() && rest.front()==':') rest.remove_prefix(1);
    if(name==kInspect) return inspect(f,rest);
    unsigned a=0; while(a<4 && name!=kNames[a]) ++a;
    const Action action=static_cast<Action>(a);
    if(!im::enabled()) return mw::mrefuse(f,im::kNotObserved,im::kResolver);
    static iw::Request q; q=iw::Request{};
    if(op[n]!=':' || !iw::parse(op+n+1,action,q)) return mw::mrefuse(f,"invalid_or_stale_scoped_insert_move_request");
    const bool settling=iw::resolution(action),edits=!settling || action==Action::Undo;
    if(edits && !mw::needMixerLevel(f)) return;
    static Rack now;
    if(!open(f,q.pid,q.root,q.epoch,q.serial,now,q.modulators)) return;
    if (q.modulators && (q.from<0 || q.to<0 || q.from>=now.width || q.to>=now.width))
        return mw::mrefuse(f,"modulator_slot_beyond_live_slot_count");
    noteTake(q.root);
    static Reply o; o=Reply{};
    if(settling && (!im::receiptOpen || owned().id!=q.receipt || (q.modulators && !owned().before.sameSlots(now)) || !iw::sameScope(owned().request,q))) return mw::mrefuse(f,"exact_pending_insert_move_scope_and_receipt_required");
    if(edits) {
        if((!settling && im::receiptOpen) || !eligible(q.root)) return mw::mrefuse(f,"finish_pending_mixer_edits_before_insert_move");
        if(!tablesOk()) {   // nothing is obtained or built; 15 only refuses this request (p0_insert_move_native.inc:106)
            o.error="insert_move_call_gate_refused"; return emit(f,q,action,o);
        }
    }
    o.id=wr::requestIdNow;
    if(!o.id) return mw::mrefuse(f,"insert_move_request_id_required_no_host_call");
    if(!settling) return forward(f,q,action,o,now);
    o.receipt=q.receipt; resolve(f,q,action,o,now);
}
}  // namespace move
