// Included in pp, after opInspect. Same PP1, object and IEditController acquisition as
// inspect_plugin_parameters. No host call, handler edit, state load, or program change.
namespace pv = host16_plugin_values;
namespace sdkval {
static bool external(uintptr_t p) {
    return p && (ownController || !(p>=state.base && p-state.base<state.report.image.size));
}
static bool slotAddress(uintptr_t iface, unsigned index, uintptr_t& vt, uintptr_t& fn) {
    if (index>pc::kGet || !rdv(iface,vt) || !external(vt) || vt>UINTPTR_MAX-index*8ull ||
        !rdv(vt+index*8ull,fn) || !external(fn)) return false;
    MEMORY_BASIC_INFORMATION m{};
    if (!countedVirtualQuery(reinterpret_cast<const void*>(fn), &m) || m.State!=MEM_COMMIT ||
        (m.Protect & (PAGE_GUARD|PAGE_NOACCESS))) return false;
    const DWORD executable=PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
    return (m.Protect & executable)!=0;
}
struct Session {
    const pv::Query& q;
    const Node& start;
    Controller& c;
    uintptr_t vt=0, methods[pc::kGet+1]{};
    const char* failure=nullptr;
    const synth_observation::Frame* observation=nullptr;
    bool bind(unsigned slotIndex) {
        uintptr_t t=0,addr=0;
        if (!slotAddress(c.ec,slotIndex,t,addr) || (vt && vt!=t)) return false;
        vt=t; methods[slotIndex]=addr;
        return true;
    }
    bool begin() {
        // Bind the one SDK reference, including its release, before reading any parameter.
        return bind(pc::kRelease) && bind(pc::kCount) && bind(pc::kInfo) &&
            bind(pc::kGet) && bind(pv::kFormat) && bind(pv::kPlain) &&
            (q.wire.parses.empty() || bind(pv::kParse));
    }
    void finish() {
        if (!c.owned) return;
        // A nested reference could not be retired safely. No further SDK calls.
        if (ps.faulted && !pcalls.fault) {failure="controller_release_target_unverified";return;}
        uintptr_t t=0,a=0;
        if (!pcalls.fault && (!methods[pc::kRelease] || !slotAddress(c.ec,pc::kRelease,t,a) ||
            t!=vt || a!=methods[pc::kRelease])) {
            // Do not call a changed or unproved destructor. Make the unreleased reference visible.
            failure="controller_release_target_unverified";
            ps.faulted=true; ps.faultCall="release_target_check"; ++ps.faults;
            pdrop("plugin_release_target_changed");
            return;
        }
        releaseController(c);
    }
    const char* checkpoint() {
        pcheck();
        if (!ps.level || state.hostFault || state.latched || state.processLatched || hostCallRefusal())
            return "plugin_parameter_permission_changed";
        if (const char* why=pv::guard(q,GetCurrentProcessId(),mx::handlesRoot,mx::epoch)) return why;
        if (!currentRoot(q.wire.guard.root)) return plugin_target_guard::projectChanged;
        Node now; bool same=false, gated=false;
        auto resolve=[&]{
            NativeRegionCacheScope regions;
            same=resolveNodeWithEvidence(q.serial,q.slot,now,observation) && sameNode(start,now);
            gated=same && gateNode(now,false);
        };
        if (!H16_GUARD(resolve,"host16_sdk_value_recheck")) return "read_chain_guarded_read_fault";
        if (now.mismatch || (same && !gated)) {
            latch("plugin_param",now.why ? now.why : "plugin_gate_refused"); pdrop("gate_refused");
            return "plugin_call_gate_refused";
        }
        return same && gated ? nullptr : plugin_target_guard::instanceChanged;
    }
    // QI keeps this *same* controller alive. No second lookup by slot between callbacks.
    // Validate its SDK table on every invocation. Do not consolidate host dispatch with SDK dispatch.
    template<class Fn,class F> bool call(unsigned index,const char* name,F fn) {
        if (pcalls.fault || failure) return false;
        if (!ps.level || ps.grantEpoch!=state.scopeEpoch || mx::epoch!=q.epoch || mx::handlesRoot!=q.wire.guard.root) {
            failure="plugin_parameter_scope_changed"; return false;
        }
        return contained(name,[&]{
            uintptr_t t=0,addr=0;
            memcpy(&t,reinterpret_cast<const void*>(c.ec),sizeof(t));
            if (t==vt) memcpy(&addr,reinterpret_cast<const void*>(vt+8ull*index),sizeof(addr));
            if (!addr || addr!=methods[index]) { failure="controller_sdk_table_changed"; return; }
            fn(reinterpret_cast<Fn>(addr),reinterpret_cast<void*>(c.ec));
        }) && !failure;
    }
    bool count(int32_t& total) {
        using Fn=int32_t(*)(void*);
        return call<Fn>(pc::kCount,"getParameterCount",[&](Fn fn,void* p){total=fn(p);});
    }
    int unreadable=0;   // rows the plug-in declined, for a refusal
    bool declined() { if (pcalls.fault || failure) return false; ++unreadable; return true; }   // after info(): the plug-in answered with an error for that row
    bool info(int32_t index,pc::ParameterInfo& dest) {
        using Fn=int32_t(*)(void*,int32_t,pc::ParameterInfo*);
        int32_t r=-1; dest={};
        return call<Fn>(pc::kInfo,"getParameterInfo",[&](Fn fn,void* p){r=fn(p,index,&dest);}) && r==0;
    }
    bool normalized(uint32_t id,double& value) {
        using Fn=double(*)(void*,uint32_t);
        return call<Fn>(pc::kGet,"getParamNormalized",[&](Fn fn,void* p){value=fn(p,id);});
    }
    // String128 has 128 UTF-16 units including the terminator. Some
    // controllers also clear the next unit. Never give the plug-in the
    // caller's stack array. Reuse private storage, one buffer per Session.
    std::vector<char16_t> textBuffer447{};
    unsigned textExtra447=0;
    bool format(uint32_t id,double norm,char16_t* out,int32_t& result) {
        using Fn=int32_t(*)(void*,uint32_t,double,char16_t*);
        if (textBuffer447.empty()) textBuffer447.resize(4096);
        auto* scratch=textBuffer447.data();
        std::fill_n(scratch,128,char16_t{});
        scratch[128]=char16_t(0xffff);
        if (!call<Fn>(pv::kFormat,"getParamStringByValue",[&](Fn fn,void* p){result=fn(p,id,norm,scratch);}))
            return false;
        if (scratch[128]!=char16_t(0xffff)) ++textExtra447;
        std::copy_n(scratch,128,out);
        return true;
    }
    bool parse(uint32_t id,char16_t* text,double& out,int32_t& result) {
        using Fn=int32_t(*)(void*,uint32_t,char16_t*,double*);
        return call<Fn>(pv::kParse,"getParamValueByString",[&](Fn fn,void* p){result=fn(p,id,text,&out);});
    }
    bool plain(uint32_t id,double norm,double& out) {
        using Fn=double(*)(void*,uint32_t,double);
        return call<Fn>(pv::kPlain,"normalizedParamToPlain",[&](Fn fn,void* p){out=fn(p,id,norm);});
    }
};
static void number(FILE* f,double value,bool valid=true) {
    if (valid && std::isfinite(value)) fprintf(f,"%.17g",value);
    else fputs("null",f);
}
static void display(FILE* f,const char* key,const pv::Label& label) {
    fprintf(f,",\"%s_result\":",key);
    if (label.attempted) fprintf(f,"%d",label.result); else fputs("null",f);
    fprintf(f,",\"%s\":",key); js(f,label.ok()?label.text.c_str():nullptr);
    if (label.reason) { fprintf(f,",\"%s_why\":",key); js(f,label.reason); }
}
static void flags(FILE* f,int32_t bits) {
    struct Bit {int32_t bit;const char* name;};
    static constexpr Bit labels[]={{1,"can_automate"},{2,"read_only"},{4,"wrap_around"},{8,"list"},
        {16,"hidden"},{1<<15,"program_change"},{1<<16,"bypass"}};
    bool first=true; fputc('[',f);
    for (const auto& item:labels) if (bits&item.bit) { if (!first) fputc(',',f); js(f,item.name); first=false; }
    fputc(']',f);
}
static const pv::Row* entry(FILE* f,const pv::Result& r,uint32_t id,size_t i) {
    const auto* row=r.lookup(id);
    fprintf(f,"%s{\"id\":%u,\"known\":%s",i ? "," : "",id,jb(row!=nullptr));
    if (!row) fputs(",\"reason\":\"parameter_id_not_found\"",f);
    else if (row->constant) fputs(",\"formatter_ignores_requested_value\":true",f);
    return row;
}
static DataParameter blocks;   // of the plug-in read last (sdkval::read)
static void emit(FILE* f,const pv::Wire& w,const pv::Result& r) {
    fprintf(f,",\"parameter_count\":%d,\"table_complete\":%s,\"requested_rows_complete\":true,\"metadata_rows_scanned\":%zu,\"parameters\":[",
        r.count,jb(r.readWholeTable),r.entriesScanned);
    for (size_t i=0;i<r.order.size();++i) {
        if (const auto* row=entry(f,r,r.order[i],i)) {
            const auto& p=row->p;
            fprintf(f,",\"index\":%d,\"title\":",row->index); js(f,row->title.c_str());
            fputs(",\"short_title\":",f); js(f,row->shortTitle.c_str()); fputs(",\"units\":",f); js(f,row->units.c_str());
            fprintf(f,",\"step_count\":%d,\"default_normalized\":",p.stepCount);
            number(f,p.defaultNormalizedValue,pc::normalizedOk(p.defaultNormalizedValue));
            fprintf(f,",\"unit_id\":%d,\"flags\":%d,\"flag_names\":",p.unitId,p.flags); flags(f,p.flags);
            const bool block=pc::dataNumber(row->current) || (!blocks.unread && blocks.is(p.id));
            fputs(",\"normalized\":",f); number(f,row->current,!block && pc::normalizedOk(row->current));
            if (block) { fputs(",\"value_why\":",f); js(f,pc::kDataParameter); }
            display(f,"display",row->display); fputs(",\"plain\":",f); number(f,row->plain);
            fprintf(f,",\"normalized_only\":%s",jb(!row->display.ok()));
            if (w.steps && p.stepCount>=0) {
                const char* key=p.stepCount==0 ? "range" : "step_labels";
                fprintf(f,",\"%s\":",key);
                if (!row->responsive || row->choicesWhy) fputs("null",f);
                else {
                    fputc('[',f);
                    for (size_t k=0;k<row->choices.size();++k) {
                        if (k) fputc(',',f);
                        js(f,row->choices[k].text.c_str());
                    }
                    fputc(']',f);
                }
                if (row->choicesWhy) { fprintf(f,",\"%s_why\":",key); js(f,row->choicesWhy); }
            }
        }
        fputc('}',f);
    }
    fputc(']',f);
    if (!r.skipped.empty()) {
        size_t unreadable=0; for (const auto& x:r.skipped) unreadable+=strcmp(x.second,"duplicate_parameter_id")!=0;
        fprintf(f,",\"unreadable_parameter_rows\":%zu,\"skipped_rows_count\":%zu,\"skipped_rows\":[",unreadable,r.skipped.size());
        for (size_t i=0;i<r.skipped.size() && i<256;++i) fprintf(f,"%s{\"index\":%d,\"skipped\":\"%s\"}",i ? "," : "",r.skipped[i].first,r.skipped[i].second);
        fputc(']',f);
    }
    if (!r.duplicateInfo310.empty()) {
        fputs(",\"duplicate_parameter_metadata\":[",f);
        for (size_t i=0;i<r.duplicateInfo310.size();++i) {
            const auto& extra=r.duplicateInfo310[i];
            const auto& p=extra.p;
            const auto* original=r.lookup(p.id);
            fprintf(f,"%s{\"index\":%d,\"parameter_id\":%u,\"first_index\":%d,\"title\":",
                    i ? "," : "", extra.index,p.id,original ? original->index : -1);
            js(f,extra.title.c_str()); fputs(",\"units\":",f); js(f,extra.units.c_str());
            fprintf(f,",\"step_count\":%d,\"unit_id\":%d,\"flags\":%d,\"default_normalized\":",p.stepCount,p.unitId,p.flags);
            number(f,p.defaultNormalizedValue,pc::normalizedOk(p.defaultNormalizedValue));
            fputc('}',f);
        }
        fputc(']',f);
    }
    fputs(",\"formats\":[",f);
    for (size_t i=0;i<w.formats.size();++i) {
        const auto& x=r.formats[i];
        const auto* row=entry(f,r,w.formats[i].first,i);
        fputs(",\"normalized\":",f); number(f,x.target);
        if (row) display(f,"display",x.display);
        fputc('}',f);
    }
    fputs("],\"parses\":[",f);
    for (size_t i=0;i<w.parses.size();++i) {
        const auto& x=r.parses[i];
        const auto* row=entry(f,r,w.parses[i].first,i);
        fputs(",\"text\":",f); js(f,x.original.c_str());
        if (row) {
            fprintf(f,",\"parse_result\":%d,\"normalized\":",x.result);
            number(f,x.parsed,x.result==0 && pc::normalizedOk(x.parsed));
            display(f,"display_of_parsed",x.display);
            fprintf(f,",\"display_of_parsed_available\":%s",jb(x.display.ok()));
        }
        fputc('}',f);
    }
    fputc(']',f);
}
static void fail(FILE* f,const char* why,const Controller& c,const char* name,int unreadable=0) {
    ++ps.refusals;
    fprintf(f,"\"ok\":false,\"read_only\":true,\"operation\":\"%s\",\"error\":",name);
    js(f,why); if (unreadable) fprintf(f,",\"unreadable_parameter_rows\":%d",unreadable); emitCalls(f);
    fprintf(f,",\"references\":{\"acquired\":%s,\"released\":%s,\"qi_result\":%d,\"failed_qi_pointer_written_not_released\":%s},",
        jb(c.ec!=0),jb(c.released),c.qiResult,jb(c.pointerWrittenOnFailure)); emitPLevel(f);
    fputs(",\"write_attempted\":false,\"setter_called\":false,\"same_instance_verified\":false,\"host_calls_this_request\":0,\"project_touched\":false,\"host_verified_on_build\":false}",f);
}
template<class Reader,class Scope=synth_observation::Frame>
static void read(FILE* f,const char* op,Reader& reader,Scope* observation=nullptr,bool* collectOnly=nullptr) {
    // Replacement uses the identical PP1 release and guard path, without emitting a nested JSON reply.
    if (collectOnly) { *collectOnly=false; pcheck(); if(ps.level<1) return; }
    else if (!needPLevel(f,1)) return;
    gateLogReset(); rc::resetInPlace(pcalls);
    Controller c{};
    auto fail=[&](const char* why){if(!collectOnly) sdkval::fail(f,pcalls.fault ? "controller_fault" : why,c,reader.operation());};
    pv::Query q;
    try {
        if (const char* why=observation ? observation->parse(op,q) : reader.parse(op,q)) return fail(why);
    } catch (...) { return fail("plugin_values_request_allocation_failed"); }
    if (const char* refusal=hostCallRefusal()) return fail(refusal);
    if (const char* why=pv::guard(q,GetCurrentProcessId(),mx::handlesRoot,mx::epoch)) return fail(why);
    if (!currentRoot(q.wire.guard.root)) return fail(plugin_target_guard::projectChanged);
    Node n; bool resolved=false, gated=false;
    auto resolve=[&]{
        NativeRegionCacheScope regions;
        resolved=resolveNodeWithEvidence(q.serial,q.slot,n,observation);
        gated=resolved && gateNode(n,false);
    };
    if (!H16_GUARD(resolve,"host16_sdk_value_resolve")) return fail("read_chain_guarded_read_fault");
    if (!resolved) {
        if (n.mismatch) { latch("plugin_param",n.why); pdrop("identity_mismatch"); }
        return fail(n.why ? n.why : "controller_unavailable");
    }
    if (!gated) {
        latch("plugin_param",gateLog.why ? gateLog.why : "plugin_gate_refused"); pdrop("gate_refused");
        return fail("plugin_call_gate_refused");
    }
    if (!(n.thirdParty || ownController) || n.node!=q.wire.guard.node || n.controller!=q.wire.guard.controller)
        return fail(plugin_target_guard::instanceChanged);
    auto candidate=[&](bool after) -> const char* {
        const char* why=nullptr;
        auto walk=[&]{ NativeRegionCacheScope regions; why=observation->capture(n,after); };
        if (!H16_GUARD(walk,"host16_instrument_read_binding")) return "read_chain_guarded_read_fault";
        return why;
    };
    sdkval::Session sdk{q,n,c};
    sdk.observation=observation;
    if (observation) {
        if (const char* why=candidate(false)) return fail(why);
        if (const char* before=sdk.checkpoint()) return fail(before);
    }
    uintptr_t vt=0,qi=0;
    if (!sdkval::slotAddress(n.controller,pc::kQi,vt,qi)) return fail("controller_query_target_unverified");
    if (!acquire(n,c)) return fail("controller_unavailable");
    const char* why=nullptr;
    try {
        ++ps.reads;
        if (!sdk.begin()) why="controller_sdk_target_unverified";
        else if (!(why=sdk.checkpoint())) why=reader.collect(sdk);
    } catch (...) { why="plugin_values_collection_failed"; }
    sdk.finish();
    if (collectOnly && (pcalls.fault || sdk.failure || why)) return;
    if (pcalls.fault || sdk.failure || why) return sdkval::fail(f,pcalls.fault ? "controller_fault" : sdk.failure ? sdk.failure : why,c,reader.operation(),sdk.unreadable);
    if (!c.released) return fail("controller_not_released");
    if (const char* invalid=sdk.checkpoint()) return fail(invalid);
    if (observation) {
        if (const char* post=candidate(true)) return fail(post);
        if (const char* invalid=sdk.checkpoint()) return fail(invalid);
    }
    puse();
    if (collectOnly) { *collectOnly=true; return; }
    blocks=dataParameter(q.slot,n.node);
    fprintf(f,"\"ok\":true,\"read_only\":true,\"operation\":\"%s\",\"error\":null",reader.operation());
    emitSlot(f,q.serial,q.slot); emitNodeMembers(f,n,false); emitVerification(f,q.wire.guard.root,true);
    fprintf(f,",\"channel_epoch\":\"%llx\",\"section\":\"%s\",\"probed\":false",
        static_cast<unsigned long long>(q.epoch),q.wire.section.c_str());
    reader.emit(f,q.wire);
    if (observation) observation->emit(f);
    if (sdk.textExtra447) fprintf(f,",\"formatter_extended_buffer_writes\":%u",sdk.textExtra447);
    emitCalls(f);
    fputs(",\"references\":{\"acquired\":true,\"released\":true},\"write_attempted\":false,\"setter_called\":false,\"writes_performed\":false,\"project_touched\":false,\"project_saved\":false,\"host_calls_this_request\":0,",f);
    emitPLevel(f); fputs(",\"host_verified_on_build\":false}",f);
}
struct ValueReader {
    pv::Result r;
    const char* operation() const {return "inspect_plugin_parameter_values";}
    const char* parse(const char* op,pv::Query& q){return pv::request(op,q);}
    const char* collect(Session& sdk){
        return pv::collect(sdk.q.wire,sdk,r,sdk.observation && sdk.observation->metadataOnly);
    }
    void emit(FILE* f,const pv::Wire& w) const {
        fputs(",\"value_source\":\"IEditController\"",f);
        sdkval::emit(f,w,r);
    }
};
} // sdkval
static void opValues(FILE* f,const char* op) {
    sdkval::ValueReader reader;
    if (synth_observation::scoped(op)) {
        synth_observation::Frame exact;
        exact.sdk=&reader.r;
        exact.primary325=synth_observation::Frame::PrimaryRead325::ValuesOrDigest;
        return sdkval::read(f,op,reader,&exact);
    }
    sdkval::read(f,op,reader);
}
