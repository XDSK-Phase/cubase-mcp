// P217. Included only inside pp in the trial. H3 follows the published PP1 ABI.
// This is not a measurement. No meter getter, provider, setter, reset, transport
// command, menu, focus, window change, plug-in creation or renderer.
namespace h3217 {
namespace p4m = mw::p4;
namespace af = host16::automation_write_profile::facts;
static constexpr const char* kOp = "inspect_master_loudness_h3";
// R20 H-routing lo.param is MEDIUM. These are candidate IDs from 15, not a
// declaration of their function in 16. Read only IDs present once in the catalog.
static constexpr uint32_t wanted[] = {1,2,3,8,9,10,11,71,13,104,74};
constexpr size_t nWanted = sizeof(wanted)/sizeof(wanted[0]);
static size_t pos(uint32_t id) {
    for (size_t i=0; i<nWanted; ++i) if (wanted[i]==id) return i;
    return nWanted;
}
struct Cache {
    uintptr_t param=0;
    unsigned hits=0;
    bool keyOk=false, ownerOk=false, readable=false;
    uint32_t mode=0;
    float cur=0, lo=0, hi=0;
};
struct Cells {
    Cache cells[nWanted]{};
    const char* why=nullptr;
    void record(uint32_t key,uintptr_t param,uintptr_t owner) {
        if (key<af::kFirstPluginKey) return;
        const size_t ix=pos(key-af::kFirstPluginKey);
        if (ix==nWanted) return;
        Cache& c=cells[ix];
        if (++c.hits!=1) return;
        c.param=param;
        uint32_t second=0; uintptr_t actual=0;
        c.keyOk=rdv(param+af::kParamKey2,second) && second==key;
        c.ownerOk=rdv(param+af::kParamOwner,actual) && actual==owner;
        c.readable=c.keyOk && c.ownerOk && rdv(param+af::kParamMode,c.mode) &&
            rdv(param+af::kParamCur,c.cur) && rdv(param+af::kParamMin,c.lo) && rdv(param+af::kParamMax,c.hi) &&
            std::isfinite(c.cur) && std::isfinite(c.lo) && std::isfinite(c.hi);
    }
    void capture(uintptr_t device) {
        au::LaneRow target{};
        target.device=device; target.deviceRead=true; target.key=af::kFirstPluginKey;
        au::visitParams217(target,this); why=target.paramWhy;
    }
};
struct Snapshot {
    p4m::LoudnessProbe meter{};
    Cells cells{};
    bool transport=false, playing=false, recording=false;
    void clock() {
        static TransportMemory t;
        transport=guardedTransportMemory(t,mx::handlesRoot) && t.playing.read && t.recording.read;
        if (transport) { playing=t.playing.value; recording=t.recording.value; }
    }
    bool same(const Snapshot& rhs) const {
        return meter==rhs.meter && meter.main.sameMain(rhs.meter.main) && meter.main.sameMeter(rhs.meter.main);
    }
};
static const char* resolve217(const Snapshot& a,Node& n) {
    const auto& m=a.meter;
    if (!m.vu) return "VU_channel_absent";
    if (!m.big) return "big_meter_not_initialized";
    if (!m.effect) return "big_meter_has_no_effect";
    if (!m.main.internal) return "big_meter_effect_not_internal";
    if (!m.main.sdk || mx::classOf(m.effect)<0) return "big_meter_controller_chain_unconfirmed";
    n.node=m.effect; n.handler=m.effect+mf::kNodeHandler; n.access=m.effect+mf::kNodeAccess;
    n.wrapper=m.main.wrapper; n.controller=m.main.controller; n.thirdParty=true;
    return gateNode(n,false)?nullptr:"big_meter_controller_gate_refused";
}
struct Candidate {
    double value=0, plain=0, atZero=0, atOne=0;
    int32_t formatted=-1;
    char16_t display[128]{};
    const char* why=nullptr;
    unsigned hits=0;
};
struct Data {
    Candidate rows[nWanted]{};
    std::vector<pc::ParameterInfo> catalog;
    uint64_t started=0, ended=0;
};
static const char* checkpoint(const p4m::Request& scope,const Snapshot& start,const Node& node,
                              Snapshot* after=nullptr) {
    pcheck();
    if (!ps.level || ps.faulted || hostCallRefusal() || !currentRoot(scope.root))
        return "big_meter_project_or_plugin_scope_changed";
    Snapshot now{};
    Node again{};
    const char* lost=nullptr;
    auto check=[&] {
        NativeRegionCacheScope regions;
        if ((lost=p4m::peekLoudness(now.meter)) || !now.same(start) ||
            (lost=resolve217(now,again)) || !sameNode(node,again)) {
            if (!lost) lost="big_meter_instance_changed";
            return;
        }
        if (after) now.cells.capture(again.node);
    };
    if (!H16_GUARD(check,"host16_h3_check")) return "big_meter_identity_read_failed";
    if (lost) return lost;
    if (after) { now.clock(); *after=now; }
    return nullptr;
}
static const char* collect(sdkval::Session& sdk,const p4m::Request& scope,const Snapshot& start,
                           const Node& node,Data& data) {
    int32_t total=0;
    if (!sdk.count(total) || total<0 || total>pc::kMaxParameterCount) return "parameter_count_out_of_bounds";
    data.catalog.reserve(static_cast<size_t>(total));
    for (int32_t i=0; i<total; ++i) {
        pc::ParameterInfo infoRow{};
        if (!sdk.info(i,infoRow)) {
            if (!sdk.declined()) return "big_meter_metadata_fault";
            continue;
        }
        data.catalog.push_back(infoRow);
        const size_t at=pos(infoRow.id);
        if (at!=nWanted) ++data.rows[at].hits;
    }
    if (const char* why=checkpoint(scope,start,node)) return why;
    data.started=nowMs();
    for (size_t i=0; i<nWanted; ++i) {
        Candidate& r=data.rows[i];
        const uint32_t id=wanted[i];
        // Keep other identified rows if an unrelated info() was declined.
        // A partial catalog is explicitly marked and cannot establish a mapping.
        if (r.hits!=1) {
            r.why=r.hits?"duplicate_id":"id_not_observed"; continue;
        }
        if (!sdk.normalized(id,r.value)) return "big_meter_normalized_unavailable";
        if (!pc::normalizedOk(r.value) || pc::dataNumber(r.value)) {
            r.why="non_scalar_or_invalid_normalized"; continue;
        }
        if (!sdk.plain(id,r.value,r.plain) || !sdk.plain(id,0,r.atZero) ||
            !sdk.plain(id,1,r.atOne) || !sdk.format(id,r.value,r.display,r.formatted))
            return "big_meter_conversion_failed";
    }
    data.ended=nowMs();
    return nullptr;
}
static void emit217(FILE* f,const p4m::Request& q,const Snapshot& a,const Snapshot& b,
                    const Data& data,int unreadable) {
    p4m::header(f,q,kOp); p4m::emitReference217(f,a.meter.main,b.meter.main);
    p4m::Hash identity;
    identity.add(q.root); identity.add(state.scopeEpoch); identity.add(a.meter.mixer);
    identity.add(a.meter.vu); identity.add(a.meter.big); identity.add(a.meter.effect);
    identity.add(a.meter.main.wrapper); identity.add(a.meter.main.controller);
    // source_token includes the Main reference. This additional token names
    // only the project and the qualified, already-present BigMeter chain.
    // One output is a reference, not proof of the selected measurement input.
    const auto& ref280=a.meter.main;
    auto meterIdentity281=identity;
    meterIdentity281.add(ref280.vuBusRead);
    meterIdentity281.add(ref280.vuBus);
    const bool single280=ref280.sameMain(b.meter.main) && ref280.count==1 &&
        !ref280.why && ref280.output && ref280.epoch && ref280.serial && ref280.bus &&
        ref280.vuBusRead && ref280.vuBus && ref280.vuBus!=ref280.bus;
    fprintf(f,",\"meter_observation\":{\"kind\":\"cubase_big_meter\",\"meter_token\":\"%llx\","
              "\"source_attribution\":\"%s\",\"scale_display\":",
              static_cast<unsigned long long>(meterIdentity281.h),single280?"single_output_reference":"unresolved");
    const auto& scale280=data.rows[pos(74)];
    bool scaleNamed280=false;
    if (!unreadable && scale280.hits==1 && !scale280.why && !scale280.formatted && scale280.display[0]) {
        for (const auto& meta280:data.catalog) if (meta280.id==74 && meta280.stepCount==1 &&
                !memcmp(meta280.title,u"ScaleLU",sizeof(u"ScaleLU"))) { scaleNamed280=true; break; }
    }
    if (scaleNamed280) emitString16(f,scale280.display); else fputs("null",f);
    fputc('}',f);
    identity.add(a.meter.main.bus); identity.add(a.meter.main.output);
    fprintf(f,",\"audit_only\":true,\"meter_created\":false,\"reset_called\":false,\"setter_called\":false,"
        "\"owner_scope_verified\":false,\"loudness\":null,\"availability\":\"unavailable\","
        "\"availability_reason\":\"H3_observations_only_source_units_and_floor_unverified\","
        "\"same_instance_verified\":true,\"source_token\":\"%llx\",\"references\":{\"acquired\":true,\"released\":true},"
        "\"observation_start_ms\":%llu,\"observation_end_ms\":%llu,\"timestamp_basis\":\"monotonic_observation_not_audio_thread\","
        "\"transport_playing_before\":%s,\"transport_playing_after\":%s,"
        "\"transport_recording_before\":%s,\"transport_recording_after\":%s,"
        "\"controller_calls\":%u,\"catalog_unreadable\":%d,\"cache_issue_before\":",
        static_cast<unsigned long long>(identity.h), static_cast<unsigned long long>(data.started),
        static_cast<unsigned long long>(data.ended),a.transport?jb(a.playing):"null",b.transport?jb(b.playing):"null",
        a.transport?jb(a.recording):"null",b.transport?jb(b.recording):"null",pcalls.count,unreadable);
    js(f,a.cells.why); fputs(",\"cache_issue_after\":",f); js(f,b.cells.why);
    fputs(",\"catalog\":[",f);
    bool comma=false;
    for (const auto& meta:data.catalog) {
        fprintf(f,"%s{\"id\":%u,\"title\":",comma?",":"",meta.id); emitString16(f,meta.title);
        fputs(",\"units\":",f); emitString16(f,meta.units);
        fprintf(f,",\"unit_id\":%d,\"steps\":%d,\"flags\":%d}",meta.unitId,meta.stepCount,meta.flags);
        comma=true;
    }
    fputs("],\"candidates\":[",f);
    for (size_t i=0; i<nWanted; ++i) {
        const Candidate& r=data.rows[i]; const Cache& x=a.cells.cells[i]; const Cache& y=b.cells.cells[i];
        const bool valid=!a.cells.why && !b.cells.why && x.hits==1 && y.hits==1 && x.readable && y.readable &&
            x.param==y.param && x.mode==y.mode && x.lo==y.lo && x.hi==y.hi;
        fprintf(f,"%s{\"id\":%u,\"catalog_hits\":%u,\"issue\":",i?",":"",wanted[i],r.hits); js(f,r.why);
        fputs(",\"native_value_cache\":",f);
        if (valid) fprintf(f,"{\"before\":%.9g,\"after\":%.9g,\"min\":%.9g,\"max\":%.9g,\"mode\":%u}",
            double(x.cur),double(y.cur),double(x.lo),double(x.hi),x.mode&15u);
        else fputs("null",f);
        if (!r.why) {
            fputs(",\"normalized\":",f); sdkval::number(f,r.value);
            fputs(",\"plain\":",f); sdkval::number(f,r.plain);
            fputs(",\"plain_at_zero\":",f); sdkval::number(f,r.atZero);
            fputs(",\"plain_at_one\":",f); sdkval::number(f,r.atOne);
            fputs(",\"display\":",f); if (!r.formatted) emitString16(f,r.display); else fputs("null",f);
        }
        fputc('}',f);
    }
    fputc(']',f); emitCalls(f); fputc('}',f);
}
static void run(FILE* f,p4m::Text wire) {
    p4m::Request scope{};
    if (!p4m::scope(wire,scope) || !wire.empty()) return p4m::refusal(f,"expected_pid_and_root_required");
    if (!needPLevel(f,1)) return;
    if (const char* refusal=hostCallRefusal()) return p4m::refusal(f,refusal);
    Snapshot start{}, end{};
    Node node{};
    auto read=[&]() -> const char* {
        Snapshot prev{};
        if (const char* why=p4m::peekLoudness(prev.meter)) return why;
        if (const char* why=p4m::peekLoudness(start.meter)) return why;
        if (!prev.same(start)) return "big_meter_changed_during_read";
        if (const char* why=resolve217(start,node)) return why;
        start.cells.capture(node.node);
        return nullptr;
    };
    if (!p4m::observe(f,scope,read)) return;
    start.clock();
    rc::resetInPlace(pcalls);
    Controller c{};
    auto reject=[&](const char* why) {sdkval::fail(f,pcalls.fault?"controller_fault":why,c,kOp);};
    if (!currentRoot(scope.root) || hostCallRefusal()) return reject("big_meter_project_changed");
    pv::Query q{};
    q.epoch=mx::epoch;
    q.wire.guard.present=true; q.wire.guard.pid=scope.pid; q.wire.guard.root=scope.root;
    q.wire.guard.node=node.node; q.wire.guard.controller=node.controller;
    // Keep controller trust local. A preceding strip read may have accepted a
    // controller inside the host image. H3 is for a distinct module only.
    struct ExternalOnly {
        bool saved=ownController;
        ExternalOnly(){ownController=false;}
        ~ExternalOnly(){ownController=saved;}
    } externalOnly;
    uintptr_t table=0,qi=0;
    if (!sdkval::slotAddress(node.controller,pc::kQi,table,qi) || table!=start.meter.main.controllerVt)
        return reject("controller_query_target_unverified");
    if (!acquire(node,c)) return reject("controller_unavailable");
    sdkval::Session sdk{q,node,c};
    Data data{};
    const char* why=nullptr;
    try {
        ++ps.reads;
        if (!sdk.begin()) why="controller_sdk_target_unverified";
        else if (!(why=checkpoint(scope,start,node))) why=collect(sdk,scope,start,node,data);
    } catch (...) {why="big_meter_observation_allocation_failed";}
    sdk.finish();
    if (pcalls.fault || sdk.failure || why) return reject(pcalls.fault?"controller_fault":sdk.failure?sdk.failure:why);
    if (!c.released) return reject("controller_not_released");
    if (const char* changed=checkpoint(scope,start,node,&end)) return reject(changed);
    puse(); emit217(f,scope,start,end,data,sdk.unreadable);
}
} // namespace h3217
