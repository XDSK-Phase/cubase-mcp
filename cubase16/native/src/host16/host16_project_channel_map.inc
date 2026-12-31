// Keep each track's own channel and its current lane owner together. No retained
// project object, name matching, editor, playback, parameter, or event traversal.
static const char* ownerCheck(MixJoin& j,const MixRoot& r,uintptr_t primary,bool allowLanes,OwnerIndex* table=nullptr) {
    static au::Snapshot scratch;   // its Rows buffers retain their allocation, not a decision
    au::TrackRow row{};
    row.track=j.node;
    uintptr_t vt=0;
    if (!rdv(j.node,vt)) return "track_node_class_unavailable";
    int idx=0;
    for(const auto& c:au::ap::kTrackNodeClasses) {
        if (vt==state.base+c.vtRva && au::vtIs(j.node,0,c.vtRva,c.rtti,0)) {
            row.cls=idx; row.delegated=c.delegated; break;
        }
        ++idx;
    }
    // An unsupported layout is not permission to read another object's memory.
    if (row.cls<0) return j.primary ? registeredLaneIssue(j,0) : "no_supported_owner";
    if (!rdv(j.node+au::aoff::kTrackNode,row.node)) return "track_automation_node_field_unreadable";
    if (!row.node) return j.primary ? registeredLaneIssue(j,0) : "no_supported_owner";
    uintptr_t root=0;
    if (!au::isNode(row.node) || !rdv(row.node+au::aoff::kNodeRoot,root) || root!=primary)
        return "track_automation_node_not_owned_by_active_root";
    au::WalkReq options;
    options.pointsKey=0x100000000LL;   // outside all uint32_t keys, even volume. Only metadata.
    options.pointCap=0;
    scratch.laneCount=scratch.pointCount=0;
    scratch.laneBound=scratch.pointBound=scratch.cycle=false;
    au::walkLanes(scratch,row,options,au::confirm());
    if (row.error || !row.listed) return row.error ? row.error : "unreadable_track_lane_owners";
    const char* why=nullptr;
    const uintptr_t owner=laneChannel(scratch,row,r,&why,table);
    if (why) return why;
    if (const char* issue=registeredLaneIssue(j,owner)) return issue;
    if (owner && !j.primary && allowLanes) {
        static MixName role;
        if (!readName(owner,role)) return "channel_kind_unreadable";
        j.primary=owner; j.hits=j.matches=1;
        copyName(j.kind,sizeof(j.kind),role.text);
    }
    return j.primary ? nullptr : "no_supported_owner";
}
static const char* ownerPins() {
    au::identityMismatch=false; au::identityWhy=nullptr; au::verdictCount=0;
    if (!au::pinsOk()) { setMismatch(au::pinFailure); return au::pinFailure; }
    return nullptr;
}
static const char* ownerResult(const char* issue) {
    if (au::identityMismatch) {
        const char* why=au::identityWhy ? au::identityWhy : "automation_owner_class_changed";
        setMismatch(why); return why;
    }
    return issue;
}
static bool sameJoin(const MixJoin& a,const MixJoin& b) {
    return a.node==b.node && a.data==b.data && a.iface==b.iface && a.primary==b.primary &&
           a.matches==b.matches && a.deviceRole==b.deviceRole && a.provenField==b.provenField && !strcmp(a.kind,b.kind) &&
           ((!a.error && !b.error) || (a.error && b.error && !strcmp(a.error,b.error)));
}
struct JoinedRow {MixJoin join; unsigned serial,index;};
using JoinedRows=host16_automation_rows::Rows<JoinedRow,tr::kMaxNodes>;
static const char* ownerPass(tr::Snapshot& tree, MixRoot& r, uintptr_t primary,
                             JoinedRows& rows, unsigned& count, bool compare) {
    resetRequest();
    if (!pinsOk()) { setMismatch(pinFailure);return pinFailure; }
    if (const char* reason=ownerPins()) return reason;
    tr::verdictCount=0; tr::identityMismatch=false; tr::identityWhy=nullptr; tr::fstringGated=false;
    if (!tr::pinsOk()) { setMismatch(tr::pinFailure);return tr::pinFailure; }
    QueryPerformanceFrequency(&mr::freq); QueryPerformanceCounter(&mr::t0);
    if (!tr::walk(tree,primary,true) || tr::identityMismatch) {
        if (tr::identityMismatch) setMismatch(tr::identityWhy ? tr::identityWhy : "track_tree_type_changed");
        return tree.error ? tree.error : "track_list_unavailable";
    }
    findRoot(r); if (r.error) return r.error;
    static OwnerIndex table; table.prepare(r);
    const bool allowLanes=host16_automation_structure::now().trackJoin;
    unsigned n=0;
    for(unsigned i=1;i<tree.count && i<tr::kMaxNodes;++i) {
        const tr::TNode& t=tr::nodeAt(tree,i);
        if(t.kind!=tr::Kind::Track) continue;
        if(!rows.room(n+1)) return "channel_inventory_not_enough_memory";
        MixJoin j{};
        if(!observedOwner(t.obj,r,j,&table)) {
            j.node=t.obj;
            if(!allowLanes && !j.error) j.error="no_supported_owner";
        }
        if(!j.error) j.error=ownerResult(ownerCheck(j,r,primary,allowLanes,&table));
        if(mismatch) return mismatchWhy?mismatchWhy:"track_owner_mismatch";
        if(compare) {
            if(n>=count || rows[n].index!=i || !sameJoin(rows[n].join,j)) return "track_channel_changed_during_read";
            if(j.primary) {
                rows[n].serial=serialFor(j.primary);
                if(!rows[n].serial) return "mixer_handle_unavailable";
            }
        } else {rows[n].join=j;rows[n].serial=0;rows[n].index=i;}
        ++n;
    }
    if(compare && n!=count) return "track_inventory_changed_during_read";
    count=n;
    return nullptr;
}
// Carry the concrete branch, not the names or positions. The setter finds
// each object from the live project lists, never by dereferencing wire IDs.
static void emitMixTrackPath(FILE* f,const tr::Snapshot* tree,unsigned i,uintptr_t root,uintptr_t node) {
    uintptr_t reversed[tr::kMaxDepth]{};
    unsigned n=0;
    if (tree) {
        if (root<cg::kRootInPrimary || !i || i>=tree->count || i>=tr::kMaxNodes ||
            tr::nodeAt(*tree,i).obj!=node || tr::nodeAt(*tree,0).obj!=root-cg::kRootInPrimary) return;
        while (i) {
            const auto& row=tr::nodeAt(*tree,i);
            if (row.kind!=tr::Kind::Track || row.parent<0 || tr::parentIndex(row)>=i || n==tr::kMaxDepth) return;
            reversed[n++]=row.obj;
            i=tr::parentIndex(row);
        }
    } else reversed[n++]=node;
    fputs(",\"track_mix_path\":\"",f);
    while(n) {
        const auto value=reversed[--n]+cg::kChildGenericInNode;
        fprintf(f,"%llx%s",static_cast<unsigned long long>(value),n?".":"");
    }
    fputc('"',f);
}
static void opTrackMap(FILE* f,uintptr_t root) {
    static Registry g,g2; RegistrySignature sig;
    if(!begin(f,g,sig)) return;
    if(!root || root!=g.activeRoot || root<cg::kRootInPrimary) { mixError(f,"fresh_active_project_required");return; }
    static MixRoot mixer; static JoinedRows rows;
    unsigned count=0;
    const char* error=nullptr;
    auto body=[&] {
        NativeRegionCacheScope regions;
        const uintptr_t primary=root-cg::kRootInPrimary;
        error=ownerPass(tr::snaps[0],mixer,primary,rows,count,false);
        if (!error) error=ownerPass(tr::snaps[1],mixer,primary,rows,count,true);
        if (!error && !tr::sameSnapshot(tr::snaps[0],tr::snaps[1])) error="track_list_changed_during_read";
    };
    bReset();
    const bool guarded=H16_GUARD(body,"host16_read_chain_mixer_owners");
    if(!finish(f,guarded,error,sig,"project_list_changed_during_mixer_join")) return;
    if(!guardedRegistry(g2) || g2.activeRoot!=root) {mixError(f,"active_root_changed_during_read");return;}
    fprintf(f,"\"ok\":true,\"read_only\":true,\"expected_pid\":%u,\"active_root\":\"%llx\",\"all_tracks\":true,"
              "\"track_count\":%u,\"two_track_channel_snapshots_stable\":true,\"formal_track_tree_unchanged\":true,"
              "\"join_is_native_identity\":true,\"name_join_used\":false,\"host_calls_this_request\":0,"
              "\"track_walks\":2,\"includes_content\":false,\"channel_map\":[",
              GetCurrentProcessId(),static_cast<unsigned long long>(root),count);
    for(unsigned i=0;i<count;++i) {
        const auto& item=rows[i]; const auto& j=item.join;
        if(i) fputc(',',f);
        fprintf(f,"{\"track_ref\":\"%llx\"",static_cast<unsigned long long>(j.node+cg::kChildGenericInNode));
        const auto& current=tr::nodeAt(tr::snaps[1],item.index);
        fprintf(f,",\"name_complete\":%s,\"name\":",jb(current.nameOk && !current.nameTruncated));
        tr::emitName(f,current);
        if(item.serial) {
            fprintf(f,",\"channel_track_id\":\"%llx-%u\",\"channel_kind\":",epoch,item.serial);js(f,j.kind);
        }
        if (!j.error) emitMixTrackPath(f,&tr::snaps[1],item.index,root,j.node);
        if (j.error) {fputs(",\"unavailable\":",f);js(f,j.error);}
        else fprintf(f,",\"join_proof\":\"%s\"",j.provenField ? "registered_channel_from_track_state" : "automation_lane_owner");
        fputc('}',f);
    }
    fputs("]}",f);
}
