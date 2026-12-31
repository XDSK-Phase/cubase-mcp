#pragma once
// P3. Included after P2 and pp, inside host16_read_chain. This lane performs
// report-only observations. No plugin interface, selection-service or host
// method is called. Nothing here can approve the write or plug-in ladders.
namespace pl {
namespace lc = host16_plugin_load_core;
namespace sc = host16_plugin_state_core;
namespace mf = host16::mixer_write_profile::facts;
#include "host16_plugin_load_profile.hpp"
static bool pin(uintptr_t object,facts::Index i) {
    const auto& t=facts::targets[static_cast<unsigned>(i)];
    if(t.role!=calls::Role::Memory || t.callable) return false;
    return cg::check(state.report.image,state.base,object,&t,false,Reader{}).ok;
}
static bool exactClass(uintptr_t obj,uintptr_t rva,const char* cls) {
    uintptr_t vt=0;
    const char* why=nullptr;
    return objectAddressOk(obj) && rdv(obj,vt) && vt==state.base+rva && vtableAddressOk(vt) &&
           rc::rttiIs(state.report.image,vt,cls,0,Reader{},&why);
}
struct Live {
    mutable bool descriptorPins=false, pluginPins=false;
    // The derived descriptor must answer with the very functions pinned for the base class; an override is not read.
    static bool derivedPin(uintptr_t object,facts::Index i) {
        auto t=facts::targets[static_cast<unsigned>(i)];
        t.vtableRva=facts::pluginView; t.rttiClass=facts::pluginClass;
        return t.role==calls::Role::Memory && !t.callable && cg::check(state.report.image,state.base,object,&t,false,Reader{}).ok;
    }
    bool object(uintptr_t p) const {return mx::heapObject(p);}
    bool storage(uintptr_t p) const {return p && !strcmp(regionClass(p),"private_rw");}
    bool read(uintptr_t p,void* out,size_t n) const {return rd(p,out,n);}
    bool registry(uintptr_t& registryObject) const {
        const auto slot=state.base+facts::registry;
        return !strcmp(regionClass(slot),"image_writable_data") && rdv(slot,registryObject) &&
               exactClass(registryObject,facts::registryVt,".?AVFComponentRegistry@Steinberg@@");
    }
    bool descriptor(uintptr_t p) const {
        uintptr_t primary=0,iface=0;
        if(!object(p) || p>UINTPTR_MAX-0x131 || !rdv(p,primary) || !rdv(p+16,iface)) return false;
        if(primary==state.base+facts::pluginVt && iface==state.base+facts::pluginView) {
            if(!pluginPins) pluginPins=exactClass(p,facts::pluginVt,facts::pluginClass) && derivedPin(p+16,facts::MaxInstances) &&
                                       derivedPin(p+16,facts::Subcategory) && derivedPin(p+16,facts::Enabled);
            return pluginPins;
        }
        if(primary!=state.base+facts::descriptorVt || iface!=state.base+facts::descriptorView) return false;
        // Pin the shared vtables and bodies once per walk, always require the
        // same two vtables on each descriptor. Never call a descriptor getter.
        if(!descriptorPins) {
            if(!exactClass(p,facts::descriptorVt,".?AVFComponentDescription@Steinberg@@") ||
               !pin(p+16,facts::MaxInstances) || !pin(p+16,facts::Subcategory) || !pin(p+16,facts::Enabled))
                return false;
            descriptorPins=true;
        }
        return true;
    }
    bool effect(uintptr_t p) const {
        return p && p<=UINTPTR_MAX-0x478 && mx::classOf(p)>=0 && pin(p,facts::DeviceCID);
    }
    bool fuid(uintptr_t p) const {
        return p<=UINTPTR_MAX-0x478 && exactClass(p+0x460,facts::fuidVt,".?AVFUID@Steinberg@@");
    }
};
// One pair of bounded buffers is shared by F1 and a scoped *load*
// diagnostic. The bridge already forbids reentrancy; each registry()
// call resets its page before any lookup and rechecks the descriptor pins.
struct RegistryRead {
    lc::Page page,confirm;
    lc::Scratch work;
    const char* capture(const lc::Query& q) {
        if(const char* why=lc::registry(Live{},q,page,work)) return why;
        if(const char* why=lc::registry(Live{},q,confirm,work)) return why;
        return page.same(confirm)?nullptr:"registry_changed_during_read";
    }
};
static RegistryRead registryRead;
static bool repeatedProject(Registry& after,uintptr_t expected) {
    if(!guardedRegistry(after)) {
        if(after.identityMismatch) latch("4_registry",after.error);
        return false;
    }
    return expected && expected==after.activeRoot;
}
static void emitRegistry(FILE*,const lc::Query&,const lc::Page&,uintptr_t);
static void registryObservation(FILE* f,lc::Text args) {
    lc::Query q;
    if(const char* why=lc::query(args,q)) return mx::mixError(f,why);
    static Registry project,again;
    RegistrySignature sig;
    if(!mx::begin(f,project,sig)) return;
    const char* error=nullptr;
    auto capture=[&] {
        NativeRegionCacheScope regions;
        mx::bReset(); mx::resetRequest();
        error=registryRead.capture(q);
    };
    const bool ok=H16_GUARD(capture,"host16_plugin_registry_audit");
    if(!mx::finish(f,ok,error,sig,"project_changed_during_plugin_registry_read")) return;
    if(!repeatedProject(again,project.activeRoot)) return mx::mixError(f,lc::kStale);
    emitRegistry(f,q,registryRead.page,project.activeRoot);
}
static const char* pinsForChannel(uintptr_t channel,uintptr_t rva) {
    const auto test=rva==mx::inst::kInstrumentClass?facts::InstrumentChannel:
                    rva==mx::inst::kDrumClass?facts::DrumChannel:facts::SamplerChannel;
    return mx::inst::supported(rva) && pin(channel,test)?nullptr:"synth_slot_member_getter_pin_mismatch";
}
#include "host16_plugin_state.inc"
#include "host16_plugin_slot_observation.inc"
#include "host16_slot_evidence.inc"
struct Channel {
    unsigned index=0, serial=0;
    uintptr_t vt=0;
    lc::Binding value;
    const char* why=nullptr;
    bool instrument=false;
    mx::MixName kind{}, title{};
    StateView view{}; SlotObservation slotObservation{};
    // Optional metadata. Never invalidate a slot or another channel if only On changed.
    int inventoryPower=-1;
};
static bool sameText(const char* a,const char* b) {
    return a && b ? !strcmp(a,b) : a==b;
}
static bool sameChannel(const Channel& a,const Channel& b) {
    return a.index==b.index && a.serial==b.serial && a.vt==b.vt &&
           a.instrument==b.instrument && a.value.same(b.value) && sameText(a.why,b.why) &&
           a.kind.ok==b.kind.ok && a.kind.truncated==b.kind.truncated && !strcmp(a.kind.text,b.kind.text) &&
           a.title.ok==b.title.ok && a.title.truncated==b.title.truncated && !strcmp(a.title.text,b.title.text) &&
           a.view.same(b.view) && a.slotObservation.same(b.slotObservation);
}
struct Inventory {
    uintptr_t channels=0, mixer=0;
    unsigned reported=0,total=0,relevant=0,identified=0;
    Channel rows[mx::kMaxChildren];
};
struct ReadPlan {
    unsigned only=0;
    int insert=-1;
    bool exact=false;
    slot_evidence::Report* fingerprint=nullptr;
    const lc::Scope* pinScope=nullptr;
    bool insertDiscovery=false;
};
// F3 discovery only. A mode value is not an Inserts/Strip classifier. Keep the original
// refusal. Compare the evidence obtained BEFORE CID, selector and component reads twice.
static bool deniedInsertPrefix(const ReadPlan& q,const Channel& row) {
    const auto& b=row.value;
    return q.insertDiscovery && q.exact && q.only && q.only==row.serial && q.insert>=0 &&
           !q.fingerprint && !q.pinScope && !b.instrument && b.mode==2 && b.rolePresent &&
           !b.verified && !b.empty && b.channel && b.slot && b.node && b.hasControl &&
           b.controller && b.controllerWrapper && !b.hasCid && !b.hasComponent && !b.handlerTwo &&
           sameText(row.why,"channel_strip_preset_binding_unverified_on_16");
}
static void emitDeniedInsertPrefix(FILE* f,const ReadPlan& q,const Channel& row,const lc::Context& c) {
    const auto& b=row.value;
    fprintf(f,"\"insert_observation\":{\"version\":1,\"section\":\"Inserts\","
              "\"slot_source\":\"single_named_inserts_folder\",\"slot_index\":%d,"
              "\"active_root\":\"%llx\",\"track_id\":\"%llx-%u\",\"channel_index\":%u,"
              "\"slot_identity_token\":\"%llx\",\"node_identity_token\":\"%llx\","
              "\"controller_identity_token\":\"%llx\",\"mode\":%u,\"category\":%u,"
              "\"two_reads_match\":true,\"device_child_agreement\":true,"
              "\"class_id\":null,\"strip_binding_verified\":false,\"slot_binding_verified\":false,"
              "\"reason\":\"mode2_insert_preset_unverified\"},\"latched\":%s,\"plugin_calls\":0,",
              q.insert,static_cast<unsigned long long>(c.project),static_cast<unsigned long long>(c.epoch),
              row.serial,row.index,static_cast<unsigned long long>(b.slot),
              static_cast<unsigned long long>(b.node),static_cast<unsigned long long>(b.controller),
              b.mode,b.category,jb(state.latchedForGood()));
}
static const char* observe(const ReadPlan& q,Inventory& inventory,bool compare) {
    if(q.fingerprint && (!q.only || !q.exact || !q.pinScope)) return "exact_plugin_slot_scope_required";
    if(!mx::pinsOk()) return mx::pinFailure;
    static mx::MixRoot r;
    mx::findRoot(r);
    if(r.error) return r.error;
    if(r.channelsMatches!=1 || r.ch.count>mx::kMaxChildren) return "mixer_channels_not_unique_or_over_bound";
    if(compare) {
        if(inventory.channels!=r.channels || inventory.mixer!=r.mixer || inventory.total!=r.ch.count) return lc::kStale;
    } else {
        inventory.channels=r.channels; inventory.mixer=r.mixer; inventory.total=r.ch.count;
        inventory.reported=inventory.relevant=inventory.identified=0;
    }
    unsigned count=0;
    static Channel snapshot;
    for(unsigned i=0;i<r.ch.count;++i) {
        const uintptr_t channel=mx::childAt(r.ch,i);
        if(!channel || mx::classOf(channel)<0) return "plugin_channel_unreadable_or_unidentified";
        const unsigned serial=mx::serialFor(channel);
        if(!serial) return "mixer_serial_unavailable";
        if(q.only && serial!=q.only) continue;
        if(q.only && count) return "duplicate_plugin_channel_identity";
        rc::resetInPlace(snapshot); snapshot.serial=serial; snapshot.index=i;
        if(!rdv(channel,snapshot.vt)) return "channel_class_unreadable";
        const uintptr_t rva=snapshot.vt-state.base;
        const bool instrument=mx::inst::supported(rva);
        mx::readName(channel,snapshot.kind);
        snapshot.instrument=instrument;
        auto& binding=snapshot.value; binding.channel=channel;
        const bool deniedAgain=compare && count<inventory.reported &&
                               deniedInsertPrefix(q,inventory.rows[count]);
        if(q.insert>=0) snapshot.why=insertBinding(channel,q.insert,binding,deniedAgain);
        else if(instrument) {
            snapshot.why=pinsForChannel(channel,rva);
            if(!snapshot.why) snapshot.why=instrumentBinding(channel,binding);
        } else snapshot.why=rva==mx::inst::kRackClass?"rack_instrument_slot_route_unverified":"not_an_instrument_channel";
        if(!compare && q.exact && snapshot.why && !deniedInsertPrefix(q,snapshot)) return snapshot.why;
        if(deniedAgain && !deniedInsertPrefix(q,snapshot)) return lc::kStale;
        if(q.exact && !snapshot.why) observeSlot(binding,snapshot.slotObservation);
        if(!q.exact && q.insert<0 && rva==mx::inst::kInstrumentClass && !snapshot.why && binding.occupied()) {
            SlotObservation power;
            observeSlot(binding,power,true);
            snapshot.inventoryPower=power.on;
        }
        if(!snapshot.why && binding.occupied()) {
            mx::readName(binding.node,snapshot.title);
            stateView(binding,snapshot.view);
        }
        if(compare) {
            if(count>=inventory.reported || !sameChannel(inventory.rows[count],snapshot)) return lc::kStale;
            if(inventory.rows[count].inventoryPower!=snapshot.inventoryPower)
                inventory.rows[count].inventoryPower=-1;
        } else {
            inventory.rows[count]=snapshot;
            if(instrument) ++inventory.relevant;
            if(!snapshot.why && (binding.occupied() || binding.blank())) ++inventory.identified;
            ++inventory.reported;
        }
        if(q.fingerprint) {
            // Post-qualification, after the ordinary second-pass identity check.
            // The slot role comes from the request and must match the binding.
            // A channel hosting an instrument can also have insert slots.
            if(snapshot.why || binding.instrument!=(q.insert<0) || binding.instrument!=q.pinScope->instrument ||
               serial!=q.pinScope->serial || q.insert!=q.pinScope->slot) return lc::kStale;
            if((q.pinScope->node || q.pinScope->controller) && (!binding.occupied() ||
               binding.node!=q.pinScope->node || binding.controller!=q.pinScope->controller))
                return plugin_target_guard::instanceChanged;
            const auto observed=slot_evidence::inspect(binding,q.insert<0);
            if(compare) {
                if(!q.fingerprint->same(observed)) return lc::kStale;
            } else *q.fingerprint=observed;
        }
        ++count;
    }
    if(count!=inventory.reported) return lc::kStale;
    if(q.only && count!=1) return "track_no_longer_present";
    return nullptr;
}
static bool inventoryRead(FILE* f,const ReadPlan& q,Inventory& inventory,lc::Context& c,
                          const lc::Scope* target=nullptr,bool forPreflight=false,const lc::ClassID* requested=nullptr) {
    static Registry project,again;
    RegistrySignature sig;
    if(!mx::begin(f,project,sig)) return false;
    c.pid=GetCurrentProcessId(); c.project=project.activeRoot; c.epoch=mx::epoch;
    if(target) {
        if(const char* why=lc::verifyAddress(*target,c)) { mx::mixError(f,why); return false; }
        if(!q.only || q.only!=target->serial || q.insert!=target->slot) { mx::mixError(f,"plugin_slot_scope_disagrees"); return false; }
    }
    const char* error=nullptr;
    static TransportMemory t0,t1;
    if(forPreflight) {
        if(!guardedTransportMemory(t0,c.project)) { mx::mixError(f,"transport_state_unavailable"); return false; }
        c.playingKnown=t0.playing.read; c.playing=t0.playing.value; c.recordingKnown=t0.recording.read; c.recording=t0.recording.value;
    }
    auto capture=[&] {
        NativeRegionCacheScope regions;
        mx::bReset(); mx::resetRequest();
        error=observe(q,inventory,false);
        if(!error && !mx::mismatch && requested) {
            lc::Query filter; filter.filter=true; filter.limit=1; filter.cid=*requested;
            error=registryRead.capture(filter);
        }
        if(!error && !mx::mismatch) error=observe(q,inventory,true);
    };
    const bool ok=H16_GUARD(capture,"host16_plugin_binding_audit");
    if(!mx::finish(f,ok,error,sig,"project_changed_during_plugin_slot_read")) return false;
    if(!repeatedProject(again,project.activeRoot)) { mx::mixError(f,lc::kStale); return false; }
    c.epoch=mx::epoch;
    if(target) {
        if(const char* why=lc::verifyAddress(*target,c)) { mx::mixError(f,why); return false; }
        if(forPreflight) {
            if(!guardedTransportMemory(t1,again.activeRoot)) { mx::mixError(f,"transport_state_unavailable"); return false; }
            const lc::Context end{c.pid,again.activeRoot,mx::epoch,t1.playing.read,t1.playing.value,t1.recording.read,t1.recording.value};
            if(const char* why=lc::mutationGuard(*target,c,end)) { mx::mixError(f,why); return false; }
        }
    }
    return true;
}

#include "host16_plugin_report.inc"
#include "host16_plugin_select.inc"
#include "host16_strip.inc"
#include "host16_insert_move.inc"   // lane presets
static Inventory snapshotFrame;
static void bindingReport(FILE* f,lc::Text args) {
    if(args.empty() || args.front()!=':') return mx::mixError(f,"plugin_state_scope_required");
    args.remove_prefix(1);
    constexpr lc::Text option=":setfx_observation=1";
    const bool extended=args.size()>option.size() && args.substr(args.size()-option.size())==option;
    if(extended) args.remove_suffix(option.size());
    lc::Scope target;
    lc::Context ctx;
    constexpr lc::Text prefix="preflight=";
    const bool preflight=args.substr(0,prefix.size())==prefix;
    lc::scoped::Request planned;
    lc::ClassID cid;
    if(preflight) {
        // A restricted 15 request is data for this diagnostic only. Never
        // redispatch a nested operation. No attempt, retry or receipt.
        args.remove_prefix(prefix.size());
        if(!lc::parseScoped(args,planned) || (planned.action!=lc::scoped::Action::Load && planned.action!=lc::scoped::Action::Clear) ||
           !cid.parse(planned.scope.cid)) return mx::mixError(f,"expected_scoped_load_or_clear_wire");
        const auto& s=planned.scope;
        target={s.pid,s.serial,s.root,s.epoch,planned.kind==lc::scoped::TargetKind::Instrument,s.index};
    } else if(!lc::scopedAddress(args,target)) return mx::mixError(f,"plugin_state_scope_required");
    slot_evidence::Report evidence;
    const bool insertDiscovery=!preflight && !extended && !target.instrument && target.slot>=0 &&
                                !target.node && !target.controller;
    const ReadPlan q{target.serial,target.slot,true,extended?&evidence:nullptr,extended?&target:nullptr,insertDiscovery};
    const bool lookup=preflight && planned.action==lc::scoped::Action::Load;
    if(!inventoryRead(f,q,snapshotFrame,ctx,&target,preflight,lookup?&cid:nullptr)) return;
    if(snapshotFrame.rows[0].why) {
        const auto& denied=snapshotFrame.rows[0];
        if(deniedInsertPrefix(q,denied)) emitDeniedInsertPrefix(f,q,denied,ctx);
        return mx::mixError(f,denied.why);
    }
    const auto& checked=snapshotFrame.rows[0].value;
    if((target.node || target.controller) && (!checked.occupied() || target.node!=checked.node || target.controller!=checked.controller))
        return mx::mixError(f,plugin_target_guard::instanceChanged);
    if(preflight) {
        const auto& row=snapshotFrame.rows[0];
        const char* blocked=lc::preflight(planned,row.value,cid);
        if(lookup) {
            const auto& page=registryRead.page;
            if(extended) {
                char requestedCid[33]{};
                cid.print(requestedCid);
                fputs("\"requested_class_id\":",f); js(f,requestedCid); fputc(',',f);
            }
            const char* reason=lc::registryEvidence(page,cid,row.value.category);
            if((blocked==lc::kLoadBarrier || blocked==lc::kSynthBarrier) && reason) blocked=reason;
            fprintf(f,"\"registry_evidence\":{\"descriptors\":%u,\"matching_class_descriptors\":%u,\"unread_descriptors\":%u,"
                      "\"category_index\":%u,\"reason\":",page.total,page.matches,page.unread,row.value.category);
            js(f,reason); fputs(",\"eligibility_proven\":false,\"scan_started\":false},",f);
        }
        fputs("\"diagnostic_only\":true,\"would_submit\":false,\"preflight_reason\":",f); js(f,blocked);
        fputs(",\"track_ref_verified\":false,\"registry_eligibility_verified\":false,\"execution_barrier\":",f);
        js(f,target.instrument?lc::kSynthBarrier:lc::kLoadBarrier); fputc(',',f);
    }
    if(extended) slot_evidence::emit(f,evidence);
    emitInventory(f,snapshotFrame,ctx,lc::Kind::Binding,target.slot,0);
}
#include "host16_plugin_editor.inc"   // lane ui
static void dispatch(FILE* f,const char* op,size_t n) {
    if(editor::owns(lc::Text(op,n))) return editor::dispatch(f,op,n);
    const lc::Text name(op,n),tail(op+n);
    if(move::owns(name)) return move::dispatch(f,op,n);
    if(strip::owns(name)) return strip::dispatch(f,name,tail);
    const auto kind=lc::route(name);
    using Kind=lc::Kind;
    if(kind==Kind::Unknown) return deny(f,"unknown_plugin_lifecycle_operation");
    if(kind==Kind::Registry) return registryObservation(f,tail);
    if(kind==Kind::Binding) return bindingReport(f,tail);
    if(kind==Kind::Selection) return select::inspect(f,tail);
    if(kind==Kind::Acknowledge) return host16_plugin_select::releasable()?select::acknowledge(f,op,n):deny(f,host16_plugin_select::kNotObserved);
    if((host16_plugin_select::open() || host16_plugin_select::setFxOpen()) && host16_plugin_select::serves(name)) return select::change(f,op,n);
    if(kind==Kind::InstrumentLoad || kind==Kind::InstrumentSlot) {
        unsigned depth=0, serial=0;
        if(const char* why=lc::observationArgs(tail,kind==Kind::InstrumentSlot,serial,depth)) return mx::mixError(f,why);
        lc::Context ctx;
        const ReadPlan q{serial,-1};
        if(!inventoryRead(f,q,snapshotFrame,ctx)) return;
        return emitInventory(f,snapshotFrame,ctx,kind,-1,depth);
    }
    // No disabled action ever touches a project, looks up a target, reads a
    // file, interacts with a third-party plugin or turns into a different op.
    fputs("\"operation\":\"",f); fwrite(op,1,n,f); fputs("\",",f); // only exact fixed names reach dispatch
    constexpr const char* observation=lc::kStaticEvidence;
    if(kind==Kind::NoReceipt) return deny(f,lc::kNoReceipt);
    if(kind==Kind::NoState) return deny(f,lc::kNoStateReceipt);
    if(kind==Kind::OldInsert) return deny(f,lc::kLoadBarrier,observation);
    if(kind==Kind::OldSynth) return deny(f,lc::kSynthBarrier,observation);
    if(kind==Kind::InstrumentState) {
        sc::StateRequest r;
        if(!sc::instrument(op,r)) return deny(f,lc::kStateReadBarrier,observation,"invalid_instrument_state_wire");
        return deny(f,sc::stateError(r),observation);
    }
    if(kind==Kind::InsertState) {
        sc::legacy::Request r;
        if(!sc::legacy::parse(op,r)) return deny(f,lc::kStateReadBarrier,observation,"invalid_insert_state_wire");
        return deny(f,sc::insertError(r),observation);
    }
    if(kind==Kind::Scoped) {
        lc::scoped::Request r;
        const bool parsed=lc::parseScoped(op,r);
        const bool instrument=parsed ? r.kind==lc::scoped::TargetKind::Instrument :
                             (name=="load_instrument" || name=="load_instrument_suppress_editor_window");
        return deny(f,instrument?lc::kSynthBarrier:lc::kLoadBarrier,observation);
    }
    deny(f,"unknown_plugin_lifecycle_operation");
}
}  // namespace pl
static bool pluginLifecycleOwns(const char* op,size_t n) {
    if(pl::editor::owns(pl::lc::Text(op,n))) return true;   // lane ui
    return pl::strip::owns(pl::lc::Text(op,n)) || pl::lc::route(pl::lc::Text(op,n))!=pl::lc::Kind::Unknown || pl::move::owns(pl::lc::Text(op,n));
}
