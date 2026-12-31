// P221-2. Additional memory evidence on the two existing window snapshots. No
// AddRef, Release, lookup or notification occurs here. Counts are observations.
namespace proof221 {
static bool requested(std::string_view wire,uint32_t pid) {
    constexpr std::string_view tail=":switch_chain=2";
    return wire.size()>tail.size() && wire.substr(wire.size()-tail.size())==tail &&
           lc::expectedPid(wire.substr(0,wire.size()-tail.size()),pid);
}
constexpr lc::Type managerType{a16::managerVT.rva16,".?AVMProject@Steinberg@@",0};
constexpr auto& addSource=host16::project_profile::kProjectTargets[6];
constexpr auto& dropSource=host16::project_profile::kProjectTargets[7];
constexpr auto countOffset=host16::write_profile::facts::kRefCountInPrimary;
static_assert(addSource.slot==1 && addSource.targetRva==a16::managerAdd.rva16 &&
              dropSource.slot==2 && dropSource.targetRva==a16::managerRelease.rva16 &&
              addSource.bodyRva==0x15c8390 && addSource.bodyLength==14 &&
              dropSource.bodyRva==0x3b89d20 && dropSource.bodyLength==65 && countOffset==8,
              "shared FObject thunks / resolved bodies changed");
struct Pair {
    const char* add="not_observed";
    const char* drop="not_observed";
    bool counted=false;
    int32_t count=0;
    bool matched() const { return !add && !drop; }
};
struct Row { uintptr_t root=0,controller=0; Pair primary,unit; };
struct Frame {
    bool complete=false;
    int used=0;
    Pair manager;
    const char* notify="not_observed";
    Row rows[lc::maxProjects];
};
// A matched primary has the original common slot pair, including both indirect
// destinations. An unrelated target is never followed to discover a new body.
template<class Read>
static Pair observePair(uintptr_t object,lc::Type type,Read read) {
    Pair p;
    auto one=[&](calls::CallTarget t)->const char* {
        t.role=calls::Role::Internal; t.callable=false; t.blocker="observation_only";
        t.rttiClass=type.name; t.thisOffset=type.adjustment; t.vtableRva=type.rva;
        uintptr_t vt=0, slot=0;
        if (!object || type.adjustment || !read(object,&vt,sizeof(vt)) || vt!=state.base+type.rva)
            return "primary_identity_unverified";
        if (!read(vt+t.slot*sizeof(uintptr_t),&slot,sizeof(slot)) || slot!=state.base+t.targetRva)
            return "primary_reference_slot_mismatch";
        const auto proof=cg::check(state.report.image,state.base,object,&t,false,read);
        return proof.ok ? nullptr : proof.why;
    };
    p.add=one(addSource); p.drop=one(dropSource);
    if (p.matched()) p.counted=read(object+countOffset,&p.count,sizeof(p.count));
    return p;
}
static void capture(Frame& out,const Registry& g,const lc::Scan& s,bool linked) {
    rc::resetInPlace(out);
    auto body=[&] {
        NativeRegionCacheScope regions;
        out.manager=observePair(g.manager,managerType,Reader{});
        if (!linked || s.count<0 || s.count>lc::maxWindows ||
            s.mapped<0 || s.mapped>lc::maxProjects || s.mapped>g.count) return;
        for (int j=0;j<s.count && j<lc::maxWindows;++j) {
            const auto& w=s.windows[j];
            if (!w.root) continue;
            if (out.used<0 || out.used>=lc::maxProjects || out.used>=s.mapped ||
                !w.unit || !w.primary || w.primary+cg::kRootInPrimary!=w.root) return;
            auto& row=out.rows[out.used];
            row.root=w.root; row.controller=w.unit;
            row.primary=observePair(w.primary,lc::rootType,Reader{});
            row.unit=observePair(w.unit,lc::controllerType,Reader{});
            // Every unit has already passed the same exact typed vtable in lc::scan.
            if (!out.used) out.notify=notifyProof(w.unit,Reader{}).why;
            ++out.used;
        }
        out.complete=out.used==s.mapped;
    };
    if (!H16_GUARD(body,"host16_activation_observation")) rc::resetInPlace(out);
}
static void emitWhy(FILE* f,const char* why) {
    if (why) js(f,why); else fputs("null",f);
}
static void emitPair(FILE* f,const Pair& a,const Pair& b) {
    const bool ok=a.matched() && b.matched();
    fprintf(f,"{\"pair_verified\":%s,\"add_error\":",jb(ok));
    emitWhy(f,a.add?a.add:b.add);
    fputs(",\"release_error\":",f); emitWhy(f,a.drop?a.drop:b.drop);
    fputs(",\"observed_counts\":[",f);
    if (a.counted) fprintf(f,"%d",int(a.count)); else fputs("null",f);
    fputc(',',f);
    if (b.counted) fprintf(f,"%d",int(b.count)); else fputs("null",f);
    fputs("]}",f);
}
static int observedIdle(const Registry& g) {
    static_assert(a16::busyFlag.value16==0x70 && a16::blockedFlag.value16==0x71,"R20-I a.mgr.busy");
    if (!g.idlePairRead221 || g.busy>1 || g.blocked>1) return -1;
    return int(g.busy==0 && g.blocked==0);
}
static void emit(FILE* f,const Frame& a,const Frame& b,bool windows,const Registry& ga,const Registry& gb) {
    bool complete=windows && a.complete && b.complete && a.used==b.used && a.used>=0 && a.used<=lc::maxProjects;
    for (int i=0;complete && i<a.used && i<lc::maxProjects;++i) complete=a.rows[i].root==b.rows[i].root &&
        a.rows[i].controller==b.rows[i].controller;
    const bool observed=complete && a.used>0;
    fprintf(f,",\"switch_proof\":{\"schema\":2,\"two_snapshots\":%s,"
              "\"notify_profile_length\":%u,\"notify_verified\":%s,\"notify_error\":",
              jb(complete),unsigned(notifyEntry.bodyLength),observed?jb(!a.notify && !b.notify):"null");
    emitWhy(f,observed?(a.notify?a.notify:b.notify):"no_stable_mapped_controller");
    const bool equal=ga.busy==gb.busy && ga.blocked==gb.blocked;
    fprintf(f,",\"manager_idle_observation\":%s,\"manager_flags_read\":[%s,%s]",
            equal?activation_observe::both(observedIdle(ga),observedIdle(gb)):"null",
            jb(ga.idlePairRead221),jb(gb.idlePairRead221));
    fputs(",\"manager\":",f); emitPair(f,a.manager,b.manager);
    fputs(",\"projects\":[",f);
    if (observed) for (int i=0;i<a.used && i<lc::maxProjects;++i) {
        const auto& x=a.rows[i]; const auto& y=b.rows[i];
        if (i) fputc(',',f);
        fputs("{\"root\":",f); hexOrNull(f,x.root);
        fputs(",\"controller\":",f); hexOrNull(f,x.controller);
        fputs(",\"primary\":",f); emitPair(f,x.primary,y.primary);
        fputs(",\"unit\":",f); emitPair(f,x.unit,y.unit);
        fputc('}',f);
    }
    fputs("],\"message_constructed\":false,\"references_acquired\":false,"
          "\"activation_called\":false,\"authorizes_write\":false}",f);
}
} // proof221
