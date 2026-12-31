namespace p4 {
// P395. Existing P4 guard and two snapshots; no host calls or stateful cache.
// Attribute and variation fields: see SOURCES.md. Local R12 identities only.
namespace versions395 {
struct Row {
    uintptr_t item=0, list=0;
    int32_t id=0;
    Label label;
    bool operator==(const Row& b) const {
        return item==b.item && list==b.list && id==b.id && label==b.label;
    }
};
struct Frame {
    uintptr_t track=0, pool=0, items=0, current=0;
    int32_t active=-1;
    std::string kind;
    std::vector<Row> rows;
    bool operator==(const Frame& b) const {
        return track==b.track && pool==b.pool && items==b.items && current==b.current &&
               active==b.active && kind==b.kind && rows==b.rows;
    }
};

static bool role(uintptr_t obj, unsigned off, uintptr_t vt, const char* type) {
    const char* why = nullptr;
    return object(obj) && vtIs(obj+off,vt) &&
        rc::rttiIs(state.report.image,state.base+vt,type,off,Reader{},&why);
}

static const char* snapshot(TrackMixScope& path, Frame& dst395) {
    namespace feat = ::host16::midifeat;
    namespace tp = tr::tp;
    tr::verdictCount = 0; tr::identityMismatch = false; tr::identityWhy = nullptr;
    if (!tr::pinsOk() || !path.depth || path.root<=cg::kRootInPrimary) return "track_versions_track_profile_unavailable";
    const uintptr_t root = path.root-cg::kRootInPrimary;
    if (!role(root,0,0x4471c40,".?AVMRoot@Steinberg@@")) return "track_versions_root_changed";
    for (unsigned k=0;k<path.depth;++k)
        if (!path.locate(k,k?path.nodes[k-1]:root) || tr::identityMismatch)
            return "track_versions_track_path_changed";
    const auto event = path.nodes[path.depth-1];
    uintptr_t eventVt = 0;
    if (!rdv(event,eventVt)) return "track_versions_track_event_unreadable";
    const int cls = tr::trackClassOf(event,eventVt);
    if (cls<0 || tr::identityMismatch) return "track_versions_track_event_class_unknown";
    const char* type = tp::kTrackClasses[cls].rtti;
    if (!strcmp(type,".?AVMMidiTrackEvent@Steinberg@@")) dst395.kind="midi";
    else if (!strcmp(type,".?AVMInstrumentTrackEvent@Steinberg@@")) dst395.kind="instrument";
    else if (!strcmp(type,".?AVMAudioTrackEvent@Steinberg@@")) dst395.kind="audio";
    else return "track_versions_class_unverified";
    dst395.track=event;
    mr::FeatMem mem{}; mem.base=state.base;
    feat::Attr a;
    if (auto why=feat::findAttr(mem,event,0x69435654u,a)) return why; // iCVT
    if (!rdv(event+tp::kContainer,dst395.current) ||
        (dst395.current && !role(dst395.current,0,tp::kListNodeVt,tp::kListNodeClass)))
        return "track_versions_current_list_unverified";
    if (!a.found) return nullptr;
    if (!(a.flags & feat::kAttrIsObject) || (a.flags & (0x100u|feat::kAttrIsDouble)))
        return "track_versions_attribute_not_a_direct_object";
    dst395.pool=static_cast<uintptr_t>(a.value);
    if (!role(dst395.pool,0,0x447fc68,".?AVMTrackVariationCollection@Steinberg@@"))
        return "track_versions_collection_unverified";
    int32_t count=-1;
    if (!rdv(dst395.pool+feat::kArrCount,count) || count<0 || count>4096 ||
        !rdv(dst395.pool+feat::kArrItems,dst395.items) || (count && !object(dst395.items)))
        return "track_versions_collection_bounds_unverified";
    std::vector<uintptr_t> refs(static_cast<size_t>(count));
    if (count && !rd(dst395.items,refs.data(),refs.size()*sizeof(uintptr_t)))
        return "track_versions_collection_items_unreadable";
    dst395.rows.resize(refs.size());
    unsigned activeHits=0;
    for (int32_t i=0;i<count;++i) {
        Row& row=dst395.rows[static_cast<size_t>(i)];
        row.item=refs[static_cast<size_t>(i)];
        if (!role(row.item,0,0x447fb98,".?AVMTrackVariation@Steinberg@@")) return "track_version_item_unverified";
        if (!rdv(row.item+0x28,row.list) || (row.list && !role(row.list,0,tp::kListNodeVt,tp::kListNodeClass)))
            return "track_version_list_unverified";
        if (!rdv(row.item+0x38,row.id)) return "track_version_id_unreadable";
        if (!labelAt(row.item+0x10,row.label)) row.label=Label{};
        if (dst395.current && row.list==dst395.current) { ++activeHits; dst395.active=i; }
    }
    if (activeHits!=1) dst395.active=-1;
    return nullptr;
}

static void emit(FILE* f, const Frame& b) {
    fputs("{\"two_snapshots_equal\":true,\"state\":",f);
    js(f,!b.pool ? "attribute_absent" : b.rows.empty() ? "empty_collection" :
         b.active<0 ? "active_unverified" : "active_list_match");
    if (!b.pool) { fputs(",\"count\":null,\"active_index\":null,\"versions\":null}",f); return; }
    fprintf(f,",\"count\":%u,\"active_index\":",static_cast<unsigned>(b.rows.size()));
    if (b.active<0) fputs("null",f); else fprintf(f,"%d",b.active+1);
    fputs(",\"versions\":[",f);
    unsigned index=0;
    for (const auto& row:b.rows) {
        if (index) fputc(',',f);
        ++index;
        fprintf(f,"{\"index\":%u,\"id\":%d,\"active\":%s,\"name\":",index,row.id,
                b.active<0?"null":jb(static_cast<unsigned>(b.active+1)==index));
        if (row.label.ok) js(f,row.label.text.c_str()); else fputs("null",f);
        fputc('}',f);
    }
    fputs("]}",f);
}

static void inspect(FILE* f, Text suffix) {
    Request q;
    if (!scope(suffix,q) || !take(suffix,":track_ref=") || !digits(suffix,q.track,16))
        return refusal(f,"track_versions_project_and_ref_required");
    TrackMixScope path{}; path.root=q.root;
    if (!suffix.empty()) {
        if (!take(suffix,":parents=")) return refusal(f,"track_versions_parent_path_invalid");
        do {
            if (path.depth+1>=tr::kMaxDepth || !digits(suffix,path.refs[path.depth],16))
                return refusal(f,"track_versions_parent_path_invalid");
            for (unsigned k=0;k<path.depth;++k)
                if (path.refs[k]==path.refs[path.depth]) return refusal(f,"track_versions_parent_path_invalid");
            if (q.track==path.refs[path.depth]) return refusal(f,"track_versions_parent_path_invalid");
            ++path.depth;
        } while (take(suffix,"."));
        if (!suffix.empty()) return refusal(f,"track_versions_parent_path_invalid");
    }
    path.refs[path.depth++]=q.track;
    Frame a, b;
    auto read = [&]() -> const char* {
        if (const auto why=snapshot(path,a)) return why;
        if (const auto why=snapshot(path,b)) return why;
        return a==b ? nullptr : "track_versions_changed_during_read";
    };
    if (!observe(f,q,read)) return;
    header(f,q,"inspect_track_versions");
    fprintf(f,",\"track_ref\":\"%llx\",\"track_kind\":\"%s\",\"track_versions\":",
            static_cast<unsigned long long>(q.track),b.kind.c_str());
    emit(f,b); fputc('}',f);
}
} // namespace versions395
// P395. Internal command witness. No selection or UI write, no generic command
// dispatch extension, no alternate calls, no retry. One user action per batch.
namespace versions395 {
enum class Op { NewVersion, DuplicateVersion, PreviousVersion, NextVersion };
struct RequestRow {
    TrackMixScope path{};
    unsigned count=0, index=0, id=0;
    Frame before, after;
    bool seen=false, readback=false, matched=false;
};
struct Batch {
    Request scope{};
    Op action=Op::NewVersion;
    const char* title=nullptr;
    uint64_t history=0, epoch=0;
    std::vector<RequestRow> tracks;
    std::vector<unsigned long long> refs;
    HWND active=nullptr, focus=nullptr, project=nullptr;
    wr::select16::Store store{};
    const char* issue=nullptr;
};
static bool parse395(Text wire, Batch& x) {
    if (!scope(wire,x.scope) || !take(wire,":expected_history=") || wire.size()<16 ||
        !wc::parseHex64(wire.data(),16,x.history) || !x.history) return false;
    wire.remove_prefix(16);
    if (take(wire,":action=new:")) { x.action=Op::NewVersion; x.title="New Version"; }
    else if (take(wire,":action=duplicate:")) { x.action=Op::DuplicateVersion; x.title="Duplicate Version"; }
    else if (take(wire,":action=previous:")) { x.action=Op::PreviousVersion; x.title="Previous Version"; }
    else if (take(wire,":action=next:")) { x.action=Op::NextVersion; x.title="Next Version"; }
    else return false;
    if (!take(wire,"tracks=")) return false;
    std::unordered_set<uintptr_t> requested;
    do {
        if (x.tracks.size()>=tr::kMaxNodes) return false;
        x.tracks.emplace_back();
        auto& row=x.tracks.back();
        auto& path=row.path; path.root=x.scope.root;
        do {
            if (path.depth>=tr::kMaxDepth || !digits(wire,path.refs[path.depth],16)) return false;
            for (unsigned j=0;j<path.depth;++j) if (path.refs[j]==path.refs[path.depth]) return false;
            ++path.depth;
        } while (take(wire,"."));
        if (!requested.insert(path.ref()).second || !take(wire,"@") ||
            !digits(wire,row.count,10,true) || !take(wire,",") ||
            !digits(wire,row.index,10,true) || !take(wire,",") ||
            !digits(wire,row.id,10,true) || row.count>4096 || row.index>row.count ||
            (row.count && !row.index) || row.id>0x7fffffffU || (!row.count && row.id)) return false;
        x.refs.push_back(path.ref());
    } while (take(wire,";"));
    return wire.empty();
}

static const char* receiver395(Batch& x,bool first) {
    wr::select16::Store store{};
    // Single project document. No window getter call or focus change.
    if (const auto* why=wr::select16::findStore(x.scope.root,store)) return why;
    HWND active=GetActiveWindow(), focus=GetFocus(), project=nullptr;
    if (wr::ae::sample296::receiver(x.scope.root,active,focus,project))
        return "track_versions_command_recipient_unavailable";
    if (first) { x.active=active; x.focus=focus; x.project=project; x.store=store; }
    else if (x.active!=active || x.focus!=focus || x.project!=project || !x.store.matches(store))
        return "track_versions_command_recipient_changed";
    return nullptr;
}
static const char* bind395(Batch& x) {
    const auto root=x.scope.root;
    if (!wr::granted(2) || !wr::freshProject(root,x.epoch) || wr::arrangePending())
        return "track_versions_command_scope_changed";
    // Called after the native isEnabled predicate, so a change of selection during
    // a pumped UI message cannot silently redirect the edit. No selection setter.
    if (auto reason=receiver395(x,false)) return reason;
    static tr::StackScene live;
    if (!tr::sceneRead(live,root) || tr::identityMismatch)
        return live.why?live.why:"track_versions_selection_unobserved";
    // sceneFrom ignores untyped rows. Only an opaque TRACK position can hide a
    // selected track (or an unwalked folder); unrelated child events do not.
    const auto& tree=tr::S();
    for (unsigned i=0;i<tree.count;++i) {
        const auto& node=tr::nodeAt(tree,i);
        if (node.kind==tr::Kind::Opaque && node.trackSlot)
            return "track_versions_selection_unknown_track_position";
    }
    if (!wr::sameRefSet(live.selected,live.selectedCount,x.refs.data(),static_cast<unsigned>(x.refs.size())))
        return "track_versions_selection_changed";
    for (auto& row:x.tracks) {
        if (const auto* why=snapshot(row.path,row.before)) return why;
        const auto& b=row.before;
        if (!row.count) {
            if (b.pool) return "track_versions_collection_changed";
        } else if (b.rows.size()!=row.count || b.active<0 || static_cast<unsigned>(b.active+1)!=row.index ||
                   b.rows[row.index-1].id!=static_cast<int32_t>(row.id)) return "track_versions_active_changed";
        if ((x.action==Op::PreviousVersion && row.index<=1) ||
            (x.action==Op::NextVersion && row.index>=row.count))
            return "track_versions_no_adjacent_target";
        Frame again;
        if (const auto* why=snapshot(row.path,again)) return why;
        if (!(again==row.before)) return "track_versions_changed_before_command";
        row.seen=true;
    }
    if (!wr::freshProject(root,x.epoch) || !wr::granted(2) || wr::arrangePending() ||
        x.active!=GetActiveWindow() || x.focus!=GetFocus() || hostBusyReason())
        return "track_versions_final_scope_changed";
    return nullptr;
}
static bool commit395(const TransportMemory&,const void* opaque) {
    auto& x=*static_cast<Batch*>(const_cast<void*>(opaque));
    x.issue=bind395(x);
    return x.issue==nullptr;
}
static bool changed395(const RequestRow& row, Op action) {
    const Frame& a=row.before;
    const Frame& b=row.after;
    if (!b.pool || b.active<0 || a.track!=b.track || a.kind!=b.kind || !b.current || a.current==b.current)
        return false;
    if (action==Op::NextVersion || action==Op::PreviousVersion) {
        const int delta=action==Op::NextVersion?1:-1;
        return a.active>=0 && b.active==a.active+delta && a.rows==b.rows;
    }
    if (!a.pool) {
        // First representation may be materialized lazily. Require both lists
        // and the original list on the other row before claiming the delta.
        return a.current && b.rows.size()==2 && b.rows[1u-static_cast<unsigned>(b.active)].list==a.current;
    }
    if (a.active<0 || b.rows.size()!=a.rows.size()+1) return false;
    const auto added=static_cast<size_t>(b.active);
    if (added>=b.rows.size()) return false;
    // In an untouched track the only version is a placeholder, version ID 0.
    // First New/Duplicate assigns IDs to both lists. A switch never takes this path.
    if (a.rows.size()==1 && a.active==0 && a.rows[0].id==0 && a.current &&
        b.rows.size()==2 && b.rows[1-added].id!=0) {
        const Row& source=a.rows[0];
        const Row& preserved=b.rows[1-added];
        const Row& target=b.rows[added];
        return source.list==a.current && preserved.list==a.current && target.list==b.current &&
               preserved.label==source.label && target.item!=preserved.item &&
               preserved.id>0 && target.id>0 && target.id!=preserved.id;
    }
    for (size_t i=0;i<a.rows.size();++i) {
        if (!(a.rows[i]==b.rows[i+(i>=added?1u:0u)]) ||
            a.rows[i].item==b.rows[added].item || a.rows[i].list==b.current) return false;
    }
    return true;
}
static const char* post395(Batch& x) {
    if (!wr::freshProject(x.scope.root,x.epoch)) return "track_versions_project_changed_after_command";
    bool matched=true;
    for (auto& row:x.tracks) {
        Frame again;
        if (const auto* why=snapshot(row.path,row.after)) return why;
        if (const auto* why=snapshot(row.path,again)) return why;
        if (!(again==row.after)) return "track_versions_changed_during_readback";
        row.readback=true;
        row.matched=changed395(row,x.action);
        if (!row.matched) matched=false;
    }
    if (!wr::freshProject(x.scope.root,x.epoch)) return "track_versions_project_changed_after_command";
    return matched?nullptr:"track_versions_delta_unconfirmed";
}

static void execute(FILE* f, Text wire) {
    Batch x;
    if (!parse395(wire,x)) return wr::refuseWrite(f,"track_versions_require_scope_history_action_and_current_tracks");
    if (!wr::needLevel(f,2)) return;
    if (!state.report.passed || state.latched || state.processLatched || state.hostFault ||
        state.probeLevel!=rc::kMaxProbeLevel) return wr::refuseWrite(f,"track_versions_read_chain_unavailable");
    static Registry g;
    if (!wr::partScope(f,x.scope.pid,x.scope.root,g,"track_versions_project_scope_mismatch",
                      "track_versions_pending_arrangement_receipt")) return;
    const auto root=x.scope.root;
    x.epoch=wr::ws.scopeEpoch;
    static TransportMemory t;
    static wr::History before, after;
    if (!guardedTransportMemory(t,root)) return wr::refuseWrite(f,"track_versions_transport_unavailable");
    if (!wr::guardedHistory(before,root) || !before.countsComplete || before.token!=x.history) {
        if (before.mismatch) latch("w1_history",before.error);
        return wr::refuseWrite(f,"track_versions_history_changed_or_unavailable");
    }
    if (auto busy=wr::userBusy(&t,&before)) return wr::wbusy(f,busy);
    gateLogReset();
    wr::Cmd c{};
    wr::CmdRun r{};
    const char* why=nullptr;
    auto body=[&] {
        NativeRegionCacheScope regions;
        if ((why=receiver395(x,true))!=nullptr) return;
        if (!wr::commandService(c)) { why=c.why?c.why:"track_versions_command_unavailable"; return; }
        const wr::CommandCommit commit{commit395,&x,"track_versions_target_changed"};
        wr::runCommand(c,"TrackVersions",x.title,r,root,&before,&t,nullptr,nullptr,&commit);
        why=r.executed?post395(x):x.issue?x.issue:r.why;
    };
    if (!H16_GUARD(body,"host16_track_versions_command")) {
        r.fault=true; state.hostFault=true; latch("w2_command","read_chain_guarded_fault_during_host_call");
        wr::wdrop("host_fault"); why="track_versions_guarded_fault";
    }
    if (x.issue && tr::identityMismatch && !r.fault) latch("tracks_read",tr::identityWhy?tr::identityWhy:"track_versions_identity_mismatch");
    const bool history=r.executed && !r.fault && wr::readSubmittedHistory(2,t,before,after);
    const bool step=history && wr::oneNewStep(before,after);
    const bool applied=r.executed && !why && step;
    if (applied) wr::noteOwned(after);
    if (!why && !step) why="track_versions_native_history_unconfirmed";
    wr::wuse();
    fprintf(f,"\"ok\":%s,\"submitted\":%s,\"executed\":%s,\"result_unknown\":%s,\"automatic_retry\":false,"
              "\"category\":\"TrackVersions\",\"name\":\"%s\",\"host_result_trusted\":false,"
              "\"one_host_undo_step\":%s,\"history_ownership\":%s,\"content_verified\":false,"
              "\"outcome\":\"%s\",\"error\":",jb(applied),jb(r.attempted),jb(r.executed),
            jb(r.attempted&&!applied),x.title,history?jb(step):"null",jb(applied),
            applied?"version_change_observed":r.attempted?"result_unknown":"not_submitted");
    js(f,why);
    fputs(",\"undo\":",f);
    if (applied) fprintf(f,"\"execute_16_command:category=Edit:name=Undo:expected_pid=%u:expected_root=%llx:expected_history=%016llx\"",
                          x.scope.pid,static_cast<unsigned long long>(root),static_cast<unsigned long long>(after.token));
    else fputs("null",f);
    fputs(",\"tracks\":[",f);
    unsigned index=0;
    for (const auto& row:x.tracks) {
        if (index++) fputc(',',f);
        fprintf(f,"{\"track_ref\":\"%llx\",\"change_observed\":%s,\"before\":",
                static_cast<unsigned long long>(row.path.ref()),row.readback?jb(row.matched):"null");
        if (row.seen) emit(f,row.before); else fputs("null",f);
        fputs(",\"after\":",f);
        if (row.readback) emit(f,row.after); else fputs("null",f);
        fputc('}',f);
    }
    fputs("]}",f);
}
} // namespace versions395




// P399. One Project > Duplicate Tracks operation on the exact current selection.
// No clone pointer, no window/selection writes, no generic command fallback.
namespace copy399 {
struct Track {
    uintptr_t id=0, parent=0, adjacent=0, source=0;
    int cls=-1;
    bool selected=false, named=false;
    std::wstring name;
};
struct Request399 {
    // Reuse the existing W2 command receiver, pid/root and history scope only.
    versions395::Batch guard;
    std::unordered_set<uintptr_t> requested;
    std::vector<Track> before, added;
    std::vector<uintptr_t> selected;
    const char* issue=nullptr;
    bool reading=false, observed=false, delta=false, mapped=false;
};
static const char* typeOf(int cls) {
    const char* name=tr::tp::kTrackClasses[cls].shortName;
    if (!strcmp(name,"MMidiTrackEvent")) return "midi";
    if (!strcmp(name,"MAudioTrackEvent")) return "audio";
    if (!strcmp(name,"MInstrumentTrackEvent")) return "instrument";
    return nullptr;
}
static bool parse(Text wire,Request399& x) {
    auto& b=x.guard;
    if (!scope(wire,b.scope) || !take(wire,":expected_history=") || wire.size()<16 ||
        !wc::parseHex64(wire.data(),16,b.history) || !b.history) return false;
    wire.remove_prefix(16);
    if (!take(wire,":tracks=")) return false;
    do {
        uintptr_t ref=0;
        if (b.refs.size()>=tr::kMaxNodes || !digits(wire,ref,16) || !x.requested.insert(ref).second) return false;
        b.refs.push_back(ref);
    } while (take(wire,","));
    return wire.empty();
}

// The command targets tracks. Do not walk Parts, clips, MIDI or plug-in state.
// Both passes use the native selection flag and the actual folder links.
static const char* capture(Request399& x,bool after) {
    const uintptr_t root=x.guard.scope.root;
    if (root<=cg::kRootInPrimary || !wr::freshProject(root,x.guard.epoch)) return "duplicate_project_changed";
    NativeRegionCacheScope regions;
    tr::verdictCount=0; tr::identityMismatch=false; tr::identityWhy=nullptr; tr::fstringGated=false;
    x.reading=true;
    if (!tr::pinsOk()) {
        tr::identityMismatch=true; tr::identityWhy=tr::pinFailure;
        return "duplicate_track_profile_unavailable";
    }
    tr::stackPins=tr::stackPinsOk();
    for (unsigned n=0;n<2;++n)
        if (!tr::walk(tr::snaps[n],root-cg::kRootInPrimary,true))
            return tr::snaps[n].error?tr::snaps[n].error:"duplicate_track_snapshot_unavailable";
    if (tr::identityMismatch) return "duplicate_track_identity_mismatch";
    if (!tr::sameSnapshot(tr::snaps[0],tr::snaps[1])) return "duplicate_track_tree_changed";
    const auto& s=tr::snaps[1];
    std::unordered_set<uintptr_t> old;
    if (after) {
        old.reserve(x.before.size());
        for (const auto& t:x.before) old.insert(t.id);
    } else x.before.reserve(s.count);
    size_t sourceCount=0, oldIndex=0;
    bool preserved=true;
    const char* mismatch=nullptr;
    for (unsigned i=1;i<s.count;++i) {
        const auto& n=tr::nodeAt(s,i);
        if (!tr::trackPosition16(n)) continue;
        if (!tr::selectedKnown16(n)) return "duplicate_selection_incomplete";
        const auto parent=tr::parentIndex(n);
        Track t;
        t.id=tr::ref(n); t.parent=parent?tr::ref(tr::nodeAt(s,parent)):0;
        t.cls=n.cls; t.selected=n.selected;
        if (!after) {
            if (t.selected!=static_cast<bool>(x.requested.count(t.id))) return "duplicate_selection_changed";
            if (t.selected) {
                if (!typeOf(t.cls)) return "duplicate_track_class_not_verified";
                ++sourceCount;
            }
            x.before.push_back(std::move(t));
            continue;
        }
        if (t.selected) x.selected.push_back(t.id);
        if (old.count(t.id)) {
            if (oldIndex>=x.before.size()) return "duplicate_original_track_repeated";
            const auto& prior=x.before[oldIndex++];
            if (prior.id!=t.id || prior.cls!=t.cls || prior.parent!=t.parent) preserved=false;
            continue;
        }
        if (!typeOf(t.cls)) mismatch="duplicate_unexpected_track_class";
        t.named=n.nameOk && !n.nameTruncated;
        if (t.named) for (unsigned k=0;k<n.nameLen;++k) t.name+=tr::poolAt(s,n.nameAt+k);
        const auto& previous=tr::nodeAt(s,i-1);
        if (tr::trackPosition16(previous) && tr::parentIndex(previous)==parent &&
            previous.cls==n.cls && x.requested.count(tr::ref(previous)))
            t.adjacent=tr::ref(previous);
        x.added.push_back(std::move(t));
    }
    if (!wr::freshProject(root,x.guard.epoch)) return "duplicate_project_changed";
    if (!after) return sourceCount==x.requested.size()?nullptr:"duplicate_current_tracks_missing";
    x.observed=true;
    if (!preserved || oldIndex!=x.before.size()) return "duplicate_original_track_topology_changed";
    if (mismatch) return mismatch;
    if (x.added.size()!=x.requested.size()) return "duplicate_new_track_count_unconfirmed";
    return nullptr;
}

// Same parent and same class for every new row. If several sources share both,
// only unambiguous adjacent pairs can receive a source id. Do not infer from names.
static bool byGroup(const Track* a,const Track* b) {
    return a->parent!=b->parent?a->parent<b->parent:a->cls<b->cls;
}
static const char* compare(Request399& x) {
    std::vector<Track*> from,to;
    for (auto& t:x.before) if (t.selected) from.push_back(&t);
    for (auto& t:x.added) to.push_back(&t);
    if (from.size()!=to.size() || from.empty()) return "duplicate_missing_track_group";
    std::sort(from.begin(),from.end(),byGroup);
    std::sort(to.begin(),to.end(),byGroup);
    for (size_t i=0;i<from.size();++i)
        if (from[i]->parent!=to[i]->parent || from[i]->cls!=to[i]->cls)
            return "duplicate_track_parent_or_type_changed";
    x.mapped=true;
    for (size_t i=0;i<from.size();) {
        size_t end=i+1;
        while (end<from.size() && !byGroup(from[i],from[end])) ++end;
        if (end==i+1) to[i]->source=from[i]->id;
        else {
            bool allAdjacent=true;
            for (size_t k=i;k<end;++k) if (!to[k]->adjacent) allAdjacent=false;
            if (allAdjacent) for (size_t k=i;k<end;++k) to[k]->source=to[k]->adjacent;
            else x.mapped=false;
        }
        i=end;
    }
    x.delta=true;
    return nullptr;
}
static const char* bind(Request399& x) {
    auto& b=x.guard;
    if (!wr::granted(2) || !wr::freshProject(b.scope.root,b.epoch) || wr::arrangePending())
        return "duplicate_scope_changed";
    if (versions395::receiver395(b,false)) return "duplicate_project_receiver_changed";
    if (const auto* why=capture(x,false)) return why;
    if (!wr::granted(2) || !wr::freshProject(b.scope.root,b.epoch) || wr::arrangePending() ||
        b.active!=GetActiveWindow() || b.focus!=GetFocus() || hostBusyReason()) return "duplicate_scope_changed";
    return nullptr;
}
static bool accept(const TransportMemory&,const void* opaque) {
    auto& x=*static_cast<Request399*>(const_cast<void*>(opaque));
    x.issue=bind(x);
    return !x.issue;
}
static void id(FILE* f,uintptr_t ref) {
    if (ref) fprintf(f,"\"%llx\"",static_cast<unsigned long long>(ref)); else fputs("null",f);
}
template<class Refs> static void ids(FILE* f,const Refs& refs) {
    fputc('[',f);
    bool comma=false;
    for (const auto ref:refs) {
        if (comma) fputc(',',f);
        comma=true; id(f,static_cast<uintptr_t>(ref));
    }
    fputc(']',f);
}
static void report(FILE* f,const Request399& x) {
    fputs(",\"source_track_refs\":",f); ids(f,x.guard.refs);
    if (!x.observed) { fputs(",\"selected_track_refs\":null,\"tracks\":null",f); return; }
    fputs(",\"selected_track_refs\":",f); ids(f,x.selected);
    fputs(",\"tracks\":[",f);
    bool comma=false;
    for (const auto& t:x.added) {
        if (comma) fputc(',',f);
        comma=true;
        fputs("{\"track_ref\":",f); id(f,t.id);
        fputs(",\"parent_ref\":",f); id(f,t.parent);
        fputs(",\"track_kind\":",f);
        if (const char* kind=typeOf(t.cls)) js(f,kind); else fputs("null",f);
        fputs(",\"class\":",f); js(f,tr::tp::kTrackClasses[t.cls].shortName);
        fputs(",\"name\":",f); if (t.named) jw(f,t.name.c_str()); else fputs("null",f);
        fputs(",\"source_track_ref\":",f); id(f,t.source);
        fprintf(f,",\"selected\":%s}",jb(t.selected));
    }
    fputc(']',f);
}
static void execute(FILE* f,Text wire) {
    Request399 x;
    if (!parse(wire,x)) return wr::refuseWrite(f,"duplicate_requires_scope_history_and_exact_selected_tracks");
    if (!wr::needLevel(f,2)) return;
    if (!state.report.passed || state.latched || state.processLatched || state.hostFault ||
        state.probeLevel!=rc::kMaxProbeLevel) return wr::refuseWrite(f,"duplicate_track_read_chain_unavailable");
    auto& b=x.guard;
    const auto root=b.scope.root;
    static Registry g;
    if (!wr::partScope(f,b.scope.pid,root,g,"duplicate_project_changed","duplicate_pending_edit")) return;
    b.epoch=wr::ws.scopeEpoch;
    static TransportMemory t;
    static wr::History before,after;
    if (!guardedTransportMemory(t,root)) return wr::refuseWrite(f,"duplicate_transport_unavailable");
    if (!wr::guardedHistory(before,root) || !before.countsComplete || before.token!=b.history) {
        if (before.mismatch) latch("w1_history",before.error);
        return wr::refuseWrite(f,"duplicate_history_changed");
    }
    if (const auto* busy=wr::userBusy(&t,&before)) return wr::wbusy(f,busy);
    gateLogReset();
    wr::Cmd c{};
    wr::CmdRun r{};
    const char* why=nullptr;
    auto body=[&] {
        if (versions395::receiver395(b,true)) { why="duplicate_project_receiver_unavailable"; return; }
        if (!wr::commandService(c)) { why=c.why?c.why:"duplicate_command_unavailable"; return; }
        const wr::CommandCommit commit{accept,&x,"duplicate_target_changed"};
        wr::runCommand(c,"Project","Duplicate Tracks",r,root,&before,&t,nullptr,nullptr,&commit);
        if (!r.executed) { why=x.issue?x.issue:r.why; return; }
        if ((why=capture(x,true))==nullptr) why=compare(x);
    };
    if (!H16_GUARD(body,"host16_duplicate_selected_tracks")) {
        r.fault=true; state.hostFault=true; latch("w2_command","read_chain_guarded_fault_during_host_call");
        wr::wdrop("host_fault"); why="duplicate_guarded_fault";
    }
    if (x.reading && tr::identityMismatch && !r.fault)
        latch("tracks_read",tr::identityWhy?tr::identityWhy:"duplicate_track_identity_mismatch");
    const bool history=r.executed && !r.fault && wr::readSubmittedHistory(2,t,before,after);
    const bool step=history && wr::oneNewStep(before,after);
    const bool applied=r.executed && !why && x.delta && step;
    if (applied) wr::noteOwned(after);
    if (!why && !applied) why="duplicate_track_history_unconfirmed";
    wr::wuse();
    fprintf(f,"\"ok\":%s,\"expected_pid\":%u,\"active_root\":\"%llx\",\"submitted\":%s,"
              "\"executed\":%s,\"result_unknown\":%s,\"automatic_retry\":false,"
              "\"category\":\"Project\",\"name\":\"Duplicate Tracks\",\"host_result_trusted\":false,"
              "\"track_delta_observed\":%s,\"source_map_complete\":%s,\"content_verified\":false,"
              "\"one_host_undo_step\":%s,\"history_ownership\":%s,\"outcome\":\"%s\",\"error\":",
        jb(applied),b.scope.pid,static_cast<unsigned long long>(root),jb(r.attempted),
        jb(r.executed),jb(r.attempted&&!applied),jb(x.delta),jb(x.mapped),
        history?jb(step):"null",jb(applied),
        applied?"tracks_duplicated":r.attempted?"result_unknown":"not_submitted");
    if (why) js(f,why); else fputs("null",f);
    fputs(",\"native_result\":",f);
    if (r.executed) fprintf(f,"%d",static_cast<int>(r.result)); else fputs("null",f);
    fputs(",\"undo\":",f);
    if (applied) fprintf(f,"\"execute_16_command:category=Edit:name=Undo:expected_pid=%u:expected_root=%llx:expected_history=%016llx\"",
                        b.scope.pid,static_cast<unsigned long long>(root),static_cast<unsigned long long>(after.token));
    else fputs("null",f);
    report(f,x);
    fputc('}',f);
}
} // namespace copy399

// P400. Track path and zero-call P4 observation. No controller or parameter creation.
namespace follow400 {
struct View400 {
    const char* rtti;
    const char* kind;
    unsigned offset;
    uintptr_t follower;
};
static constexpr View400 roles400[] = {
    {".?AVMAudioTrackEvent@Steinberg@@","audio",432,0x41dce60},
    {".?AVMMidiTrackEvent@Steinberg@@","midi",440,0x425d790},
    {".?AVMInstrumentTrackEvent@Steinberg@@","instrument",440,0x425e028},
    {".?AVMSamplerTrackEvent@Steinberg@@","sampler",440,0x4333c80},
    {".?AVMDrumTrackEvent@DrumTrack@Steinberg@@","drum",440,0x425e8c0}
};
struct Frame400 {
    const View400* role=nullptr;
    uintptr_t event=0, param=0;
    uint16_t flags=0;
    int16_t mode=0, voice=0;
    bool hasValues() const { return param && (flags&4u)!=0; }
    bool same(const Frame400& b) const {
        return role==b.role && event==b.event && param==b.param &&
               flags==b.flags && mode==b.mode && voice==b.voice;
    }
};
static const char* snapshot400(TrackMixScope& path, Frame400& sample400) {
    tr::verdictCount=0; tr::identityMismatch=false; tr::identityWhy=nullptr;
    if (!tr::pinsOk() || !path.depth || path.root<=cg::kRootInPrimary)
        return "chord_follower_track_profile_unavailable";
    const auto root=path.root-cg::kRootInPrimary;
    if (!versions395::role(root,0,0x4471c40,".?AVMRoot@Steinberg@@")) return "chord_follower_root_changed";
    for (unsigned i=0;i<path.depth;++i)
        if (!path.locate(i,i?path.nodes[i-1]:root) || tr::identityMismatch)
            return "chord_follower_track_path_changed";
    sample400.event=path.nodes[path.depth-1];
    uintptr_t vt=0;
    if (!rdv(sample400.event,vt)) return "chord_follower_track_unreadable";
    const int cls=tr::trackClassOf(sample400.event,vt);
    if (cls<0 || tr::identityMismatch) return "chord_follower_track_class_unverified";
    const auto& info=tr::tp::kTrackClasses[cls];
    for (const auto& row:roles400)
        if (!strcmp(info.rtti,row.rtti)) { sample400.role=&row; break; }
    if (!sample400.role) return "chord_follower_track_type_not_covered";
    const auto& role=*sample400.role;
    if (!versions395::role(sample400.event,role.offset,role.follower,role.rtti))
        return "chord_follower_interface_mismatch";
    // The relative field belongs to the IChordTrackFollower view, not the track primary.
    if (!rdv(sample400.event+role.offset+16,sample400.param)) return "chord_follower_param_link_unreadable";
    if (!sample400.param) return nullptr;   // A lazy parameter has no observed switch.
    if (!versions395::role(sample400.param,0,0x42290f0,".?AVPChordTrackParam@Steinberg@@"))
        return "chord_follower_param_class_mismatch";
    if (!rdv(sample400.param+120,sample400.flags)) return "chord_follower_flags_unreadable";
    if (sample400.hasValues() && (!rdv(sample400.param+16,sample400.mode) || !rdv(sample400.param+18,sample400.voice)))
        return "chord_follower_mode_or_voice_unreadable";
    return nullptr;
}
static void value424(FILE* f,const Frame400& b) {
    const bool present=b.param!=0;
    const bool values=b.hasValues();
    const bool known=values && b.mode>=0 && b.mode<=6;
    const char* state400=!present?"uninitialized":!values?"off":!known?"unrecognized_mode":
                          b.mode==0?"off":"on";
    const char* enabled=!present?"null":!values?"false":known?jb(b.mode!=0):"null";
    fprintf(f,"{\"two_snapshots_equal\":true,"
              "\"interface_verified\":true,\"parameter_initialized\":%s,\"parameter_class\":%s,"
              "\"state\":\"%s\",\"enabled\":%s,\"mask_0x4_set\":%s,",
        jb(present),present?"\"PChordTrackParam\"":"null",state400,enabled,
        present?jb(values):"null");
    if (values) fprintf(f,"\"mode\":%d,\"voice\":%d,\"mode_in_reference_range\":%s,"
                        "\"voice_in_reference_range\":%s",static_cast<int>(b.mode),
                        static_cast<int>(b.voice),jb(known),jb(b.voice>=0 && b.voice<=3));
    else fputs("\"mode\":null,\"voice\":null,\"mode_in_reference_range\":null,"
               "\"voice_in_reference_range\":null",f);
    fputs("}",f);
}

static void emit400(FILE* f,const Frame400& b) {
    fprintf(f,"\"track_kind\":\"%s\",\"chord_follower\":",b.role->kind);
    value424(f,b);
    fputc('}',f);
}
static void inspect(FILE* f, Text suffix) {
    Request q;
    if (!scope(suffix,q) || !take(suffix,":track_ref=") || !digits(suffix,q.track,16))
        return refusal(f,"chord_follower_project_and_ref_required");
    TrackMixScope path{};
    path.root=q.root;
    if (!suffix.empty()) {
        if (!take(suffix,":parents=")) return refusal(f,"chord_follower_parent_path_invalid");
        do {
            if (path.depth+1>=tr::kMaxDepth || !digits(suffix,path.refs[path.depth],16))
                return refusal(f,"chord_follower_parent_path_invalid");
            for (unsigned k=0;k<path.depth;++k)
                if (path.refs[k]==path.refs[path.depth]) return refusal(f,"chord_follower_parent_path_invalid");
            if (q.track==path.refs[path.depth]) return refusal(f,"chord_follower_parent_path_invalid");
            ++path.depth;
        } while (take(suffix,"."));
        if (!suffix.empty()) return refusal(f,"chord_follower_parent_path_invalid");
    }
    path.refs[path.depth++]=q.track;
    Frame400 a,b;
    auto read=[&]() -> const char* {
        if (const auto* why=snapshot400(path,a)) return why;
        if (const auto* why=snapshot400(path,b)) return why;
        return a.same(b)?nullptr:"chord_follower_changed_during_read";
    };
    if (!observe(f,q,read)) return;
    header(f,q,"inspect_track_chord_follower");
    fprintf(f,",\"track_ref\":\"%llx\",",static_cast<unsigned long long>(q.track));
    emit400(f,b);
}
namespace query418 {
struct Type417 {
    const char* kind;
    const char* name;
    uintptr_t primary, ctl, host;
    bool prefix200;
};
static constexpr Type417 types[]={
{"midi",".?AVPMidiTrackController@Steinberg@@",0x425c240,0x425c378,0x425c3e0,true},
{"instrument",".?AVPInstrumentTrackController@Steinberg@@",0x425c420,0x425c558,0x425c5c0,true},
{"sampler",".?AVPSamplerTrackController@Steinberg@@",0x4331858,0x4331990,0x43319f8,true},
{"drum",".?AVPDrumTrackController@DrumTrack@Steinberg@@",0x425c608,0x425c740,0x425c7a8,true},
{"audio",".?AVPAudioTrackController@Steinberg@@",0x41d1268,0x41d13a0,0x41d1408,false}
};
static constexpr Type417 settings={"settings",".?AVPChordTrackAtrributesController@Steinberg@@",0x42364d0,0x42365a0,0x4236608,false};
static uintptr_t as417(uintptr_t p,const Type417& t) {
    // Accept only the three sealed views. Type of the primary and both
    // secondary interfaces must agree before looking at any field.
    uintptr_t vt=0;
    if (!mx::heapObject(p) || !rdv(p,vt)) return 0;
    unsigned off=0;
    if (vt==state.base+t.ctl) off=16;
    else if (vt==state.base+t.host) off=24;
    else if (vt!=state.base+t.primary) return 0;
    if (p<=off) return 0;
    uintptr_t a=p-off;
    if (!mx::heapObject(a) || !versions395::role(a,0,t.primary,t.name) ||
        !versions395::role(a,16,t.ctl,t.name) || !versions395::role(a,24,t.host,t.name)) return 0;
    return a;
}

static constexpr uintptr_t subTarget[] = { 0x2401b70,0x2401b70,0x2401b70,0x2401b70,0x17047c0 };
static_assert(sizeof(types)/sizeof(types[0]) == sizeof(subTarget)/sizeof(subTarget[0]), "subcontroller role count");
struct Parent {
    uintptr_t ctrl=0, method=0;
};
static const char* resolve(const Frame400& current, Parent& parent) {
    namespace feat=::host16::midifeat;
    if (!current.role || !current.event) return "no_current_follower";
    mr::FeatMem mem{}; mem.base=state.base;
    feat::Attr attr{};
    // Verified on .174 by the five P417 observations, with and without selection.
    if (auto e=feat::findAttr(mem,current.event,0x6c727443u,attr)) return e;
    if (!attr.found || !(attr.flags&feat::kAttrIsObject) || (attr.flags&(0x100u|feat::kAttrIsDouble)))
        return "no_attached_track_controller";
    for (size_t i=0;i<sizeof(types)/sizeof(types[0]);++i) {
        const auto& type=types[i];
        if (strcmp(current.role->kind,type.kind)) continue;
        const auto p=static_cast<uintptr_t>(attr.value);
        if (!p || as417(p,type)!=p) return "expected_primary_track_controller";
        uintptr_t vt=0,fn=0;
        if (!rdv(p+16,vt) || vt!=state.base+type.ctl ||
            !rdv(vt+6*sizeof(uintptr_t),fn) || fn!=state.base+subTarget[i] ||
            rc::imageClass(state.report.image,fn)!=rc::AddressClass::ImageCode)
            return "track_controller_named_lookup_mismatch";
        parent.ctrl=p+16;
        parent.method=fn;
        return nullptr;
    }
    return "no_controller_for_kind";
}

// path and before are from the current operation's snapshot400, including parent folders.
// No project selection, fallback command or creation of a missing controller.
static const char* acquire(TrackMixScope& path, uint64_t epoch, const Frame400& before,
                           Frame400& current, uintptr_t& ownedByTrack, unsigned& calls) {
    ownedByTrack=0;
    current=Frame400{};
    Parent p{},again{};
    if (auto why=resolve(before,p)) return why;
    if (!wr::freshProject(path.root,epoch)) return "project_changed";
    if (auto why=hostCallRefusal()) return why;
    using Lookup=void*(__fastcall *)(void*,const char*);
    suspendNativeRegionCache();
    ++calls;
    mw::mcall();
    void* child=reinterpret_cast<Lookup>(p.method)(reinterpret_cast<void*>(p.ctrl),"chordtracksettings");
    if (!wr::freshProject(path.root,epoch)) return "project_changed_during_lookup";
    if (!child) return "missing_chord_track_settings";
    if (auto why=snapshot400(path,current)) return why;
    if (current.event!=before.event || current.role!=before.role) return "different_target_track";
    if (auto why=resolve(current,again)) return why;
    if (again.ctrl!=p.ctrl || again.method!=p.method) return "track_controller_changed";
    const auto primary=as417(reinterpret_cast<uintptr_t>(child),settings);
    if (!primary) return "other_child_type";
    uintptr_t owner=0;
    if (!rdv(primary+40,owner) || owner!=current.event+current.role->offset)
        return "settings_owner_mismatch";
    ownedByTrack=primary;
    return nullptr;
}
} // namespace query418

// One native track operation. Reuses the P400 path, P417 type table and P418 named receiver.
static bool isMode424(const Frame400& frame,unsigned mode,bool voiceSet,unsigned voice) {
    if (!frame.param) return false;
    if (!frame.hasValues()) return !mode;
    return frame.mode==static_cast<int>(mode) && (mode!=6 || !voiceSet || frame.voice==static_cast<int>(voice));
}
static void change424(FILE* f, Text wire) {
    Request q{};
    TrackMixScope path{};
    unsigned mode=0, voice=0;
    if (!scope(wire,q) || !take(wire,":track_ref=") || !digits(wire,q.track,16))
        return wr::refuseWrite(f,"chord_follower_project_and_ref_required");
    path.root=q.root;
    if (take(wire,":parents=")) {
        do {
            if (path.depth+1>=tr::kMaxDepth || !digits(wire,path.refs[path.depth],16) ||
                    path.refs[path.depth]==q.track)
                return wr::refuseWrite(f,"chord_follower_parent_path_invalid");
            for (unsigned k=0;k<path.depth;++k)
                if (path.refs[k]==path.refs[path.depth])
                    return wr::refuseWrite(f,"chord_follower_parent_path_invalid");
            ++path.depth;
        } while (take(wire,"."));
    }
    path.refs[path.depth++]=q.track;
    if (!take(wire,":mode=") || !digits(wire,mode,10,true) || mode>6)
        return wr::refuseWrite(f,"chord_follower_mode_required");
    const bool voiceSet=take(wire,":voice=");
    if ((voiceSet && (!digits(wire,voice,10,true) || voice>3)) || !wire.empty())
        return wr::refuseWrite(f,"chord_follower_voice_invalid");
    if (!wr::needLevel(f,12)) return;
    static Registry verified;
    if (!wr::partScope(f,q.pid,q.root,verified,"chord_follower_project_changed",
                       "chord_follower_pending_arrangement_receipt")) return;
    q.epoch=wr::ws.scopeEpoch;
    bool submitted=false, equal=false, beforeReady=false, afterReady=false, currentProject=true;
    unsigned calls=0;
    const char* why=nullptr;
    Frame400 first{}, before{}, after{}, stable{};
    auto body=[&] {
        NativeRegionCacheScope cache;
        if ((why=snapshot400(path,first))) return;
        uintptr_t settings=0;
        if ((why=query418::acquire(path,q.epoch,first,before,settings,calls))) {
            currentProject=wr::freshProject(q.root,q.epoch);
            return;
        }
        if (!before.same(first)) {
            if ((why=snapshot400(path,stable))) return;
            if (!stable.same(before)) { why="chord_follower_changed_during_lookup"; return; }
        }
        beforeReady=true;
        if (isMode424(before,mode,voiceSet,voice)) {
            equal=true; after=before; afterReady=true;
            return;
        }
        if (!voiceSet) voice=(before.hasValues() && before.voice>=0 && before.voice<=3)?
                                    static_cast<unsigned>(before.voice):0u;
        if (!wr::freshProject(q.root,q.epoch)) { why="project_changed"; currentProject=false; return; }
        if ((why=hostCallRefusal())) return;
        // Ordinary track settings action. One dispatch, no intermediary "off".
        const uintptr_t entry426=state.base+0x19a2b10;
        if (rc::imageClass(state.report.image,entry426)!=rc::AddressClass::ImageCode) {
            why="chord_follow_method_unavailable"; return;
        }
        using SetFollow426=void(__fastcall*)(void*,uint32_t,uint32_t,uint32_t);
        suspendNativeRegionCache();
        ++calls;
        mw::mcall();
        submitted=true;
        reinterpret_cast<SetFollow426>(entry426)(reinterpret_cast<void*>(settings),mode,voice,0u);
        if (!(currentProject=wr::freshProject(q.root,q.epoch))) { why="project_changed"; return; }
        stable=Frame400{};
        if ((why=snapshot400(path,after)) || (why=snapshot400(path,stable))) return;
        if (after.event!=first.event || after.role!=first.role || !after.same(stable)) {
            why="chord_follower_target_changed"; return;
        }
        afterReady=true;
    };
    if (!H16_GUARD(body,"host16_track_follow_change")) {
        state.hostFault=true; latch("track_follow","fault_during_host_call");
        wr::wdrop("host_fault"); why="chord_follower_guarded_fault";
        currentProject=false; afterReady=false;
    }
    wr::wuse();
    const bool ok=afterReady && !why;
    fprintf(f,"\"operation\":\"set_track_chord_follower\",\"expected_pid\":%u,"
              "\"active_root\":\"%llx\",\"track_ref\":\"%llx\",\"same_project_verified\":%s,"
              "\"submitted\":%s,\"executed\":%s,\"already_at_target\":%s,\"restarted\":false,"
              "\"ok\":%s,\"host_calls_this_request\":%u,\"result_unknown\":%s,\"error\":",
              q.pid,static_cast<unsigned long long>(q.root),static_cast<unsigned long long>(q.track),
              jb(currentProject),jb(submitted),jb(submitted),jb(equal),jb(ok),calls,jb(submitted&&!ok));
    js(f,why);
    if (first.role) fprintf(f,",\"track_kind\":\"%s\"",first.role->kind);
    if (beforeReady) { fputs(",\"before\":",f); value424(f,before); }
    if (afterReady) { fputs(",\"chord_follower\":",f); value424(f,after); }
    fputc('}',f);
}

} // namespace follow400

static bool dispatch(FILE* f, const char* op, size_t n) {
    const Text key(op, n), wire(op + n);
    if (key=="inspect_track_versions") { versions395::inspect(f,wire); return true; }
    if (key=="set_track_chord_follower") { follow400::change424(f,wire); return true; }
    if (key=="inspect_track_chord_follower") { follow400::inspect(f,wire); return true; }
    if (key=="edit_track_versions") { versions395::execute(f,wire); return true; }
    if (key=="duplicate_selected_tracks") { copy399::execute(f,wire); return true; }
    if (key == "inspect_mixer_channel_meter") { const char* name = "inspect_mixer_channel_meter"; meters(f, name, wire); return true; }
    if (key == "inspect_mixer_channel_meters") { const char* name = "inspect_mixer_channel_meters"; meters(f, name, wire); return true; }
    if (key == "inspect_master_loudness") { loudness(f, wire); return true; }
    if (key == "inspect_midi_track_io") { const char* name = "inspect_midi_track_io"; midi(f, name, wire, MidiView::IO); return true; }
    if (key == "inspect_midi_track_routing") { const char* name = "inspect_midi_track_routing"; midi(f, name, wire, MidiView::Connections); return true; }
    if (key == "midi_output_routing") { const char* name = "midi_output_routing"; midi(f, name, wire, MidiView::MME); return true; }
    if (key == "vst_instrument_output_routing") { const char* name = "vst_instrument_output_routing"; midi(f, name, wire, MidiView::Instruments); return true; }
    if (key == "inspect_plugin_sidechain_activation") { const char* name = "inspect_plugin_sidechain_activation"; sidechain(f, name, wire); return true; }
    if (key == "inspect_plugin_sidechain_endpoints") { const char* name = "inspect_plugin_sidechain_endpoints"; sidechain(f, name, wire); return true; }
    return false;
}
} // namespace p4
