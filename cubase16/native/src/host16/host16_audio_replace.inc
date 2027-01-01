#pragma once
// One file or one file per named event. Domains refer to the actual Pool clip, never a basename.
namespace clipSwap459 {
namespace media = ai::core;
namespace wave = p0_headless_wav_import;
using Host = ai::BridgeHost;
using Ref = uintptr_t;
using Wide = unsigned long long;
struct Request {
    uint32_t pid=0;
    Ref root=0;
    std::string scope;
    bool selected=false;
    uint64_t rateGuard462=0;
    std::vector<Ref> targets, parents; // generic IDs. A direct event has parent 0.
    std::vector<std::string> paths;
};
template<class F> static bool terms(std::string_view s, F fn){
    for (;;) {
        size_t j=s.find(',');
        if(s.empty() || !j || !fn(s.substr(0,j)))return false;
        if(j==std::string_view::npos)return true;
        s.remove_prefix(j+1);
    }
}
static bool parse(const char* op, Request& q){
    std::string_view in=wr::argsOf(op),v,files,events;
    uint64_t x=0;
    if(!media::take(in,"expected_pid=",v,false) || !media::decimal(v,x,0xffffffffull) || !x)return false;
    q.pid=static_cast<uint32_t>(x);
    if(!media::take(in,"expected_root=",v,false)||!media::lowerHex(v,x))return false;
    q.root=static_cast<Ref>(x);
    if(!media::take(in,"scope=",v,false)||(v!="events"&&v!="track"&&v!="project"))return false;
    q.scope=std::string(v);
    if(in.substr(0,11)=="rate_guard=" &&
       (!media::take(in,"rate_guard=",v,false)||!media::lowerHex(v,q.rateGuard462)))return false;
    if(!media::take(in,"paths=",files,false)||!media::take(in,"items=",events,true))return false;
    if(!terms(files,[&](auto s){if(s.size()%2 || s.find_first_not_of("0123456789abcdef")!=s.npos)return false;
                                  q.paths.emplace_back(s);return true;}))return false;
    q.selected=events=="selected";
    if(q.selected)return q.paths.size()==1;
    if(!terms(events,[&](auto field){
        Ref id=0,part=0;
        if(!ae::ac::propertyRef({field.data(),field.size()},id,part)||
           id<=ttp::kGeneric||(part&&part<=ttp::kGeneric))return false;
        q.targets.push_back(id);q.parents.push_back(part);return true;
    }))return false;
    return q.paths.size()==1||q.paths.size()==q.targets.size();
}
} // namespace clipSwap459

// Instantiate the native audio replacement command. The registered, empty
// factory is for deserialization. It does not initialize the per-edit state.
namespace clipFactory459 {
constexpr uintptr_t kPrimary=0x41ba428, kSecondary=0x41ba538;
constexpr const char* kType=".?AVMAudioClipReplaceCommand@Steinberg@@";
static constexpr size_t kStorage=168;
static constexpr host16::fixed::FixedTarget kReplaceCtor={
    "u.clip.replace.ctor",0x1685170,"10:d8f9a3d67491531db3a02e1fdddb4d6ac42f1d334baeca3ab06f0afb25427f90",139,0x111fd780c0c8b7c8ull,
    0,0,0,0,0,0,true,host16::fixed::Evidence::Only16,"clip462/Trial33-45",true,nullptr,11
};
static uintptr_t release459(uintptr_t obj) {
    constexpr struct { uintptr_t vt; const char* name; } t{kPrimary,kType};
    if (obj) return artq433::releaseTarget433(obj,t.vt,t.name);
    const auto* direct=wentry("w.curve.simpleRelease");
    uintptr_t fn=0;
    const auto vt=state.base+t.vt;
    if (!direct || direct->thisOffset || direct->slot!=2 || !vtableAddressOk(vt) ||
        !rdv(vt+2*sizeof(uintptr_t),fn)) return 0;
    const calls::CallTarget* use=direct;
    if (fn!=state.base+use->targetRva) {
        use=nullptr;
        for (const auto& alt:host16::project_profile::kProjectTargets) {
            if (!strcmp(alt.id,"p.file.release[FNPath]") && alt.bodyRva==direct->bodyRva &&
                alt.bodyFnv==direct->bodyFnv && !alt.thisOffset && alt.slot==2 &&
                fn==state.base+alt.targetRva) {use=&alt; break;}
        }
    }
    if (!use) return 0;
    auto row=*use;
    row.id="audio.clip.primary.release"; row.rttiClass=t.name; row.vtableRva=t.vt;
    return cg::check(state.report.image,state.base,0,&row,true,Reader{},vt).ok?fn:0;
}

struct Local459 { uintptr_t ctor=0,release=0; };
static bool tables459() {
    const char* why=nullptr;
    return vtableAddressOk(state.base+kPrimary) && vtableAddressOk(state.base+kSecondary) &&
        rc::rttiIs(state.report.image,state.base+kPrimary,kType,0,Reader{},&why) &&
        rc::rttiIs(state.report.image,state.base+kSecondary,kType,16,Reader{},&why);
}
static bool pair459(uintptr_t p) {
    uintptr_t a=0,b=0;
    return p && mr::heapObject(p) && rdv(p,a) && a==state.base+kPrimary &&
           rdv(p+16,b) && b==state.base+kSecondary;
}
static const char* resolve(Local459& s) {
    if(!tables459()) return "audio_replace_command_type_unavailable";
    const auto ok=host16::fixed::check(state.base,&kReplaceCtor,
        [](uintptr_t a){return rc::imageClass(state.report.image,a)==rc::AddressClass::ImageCode;},Reader{});
    if(!ok.ok)return "audio_replace_constructor_unavailable";
    s.ctor=state.base+kReplaceCtor.rva;
    s.release=release459(0);
    return s.release ? nullptr : "audio_replace_command_release_unavailable";
}
static const char* unresolved459(const char* why) {
    ++run.ledger.unreleasable;
    run.ledger.unreleasableWhy=why;
    return why;
}
static const char* make(const Local459& s,uintptr_t event,uintptr_t list,uintptr_t clip,uintptr_t& command) {
    command=0;
    if (!s.ctor || !event || !list || !clip) return "audio_replace_inputs_missing";
    const auto storage=ae::allocate(kStorage);
    if (!storage) return ae::failure();
    // This constructor initializes the entire native state and takes its own
    // clip reference. Dispose only a complete, not-yet-enqueued command.
    using Construct=void*(*)(void*,void*,void*,void*,bool);
    suspendNativeRegionCache();
    wcall(); ++run.calls;
    const auto result=reinterpret_cast<Construct>(callAddress(s.ctor))(
          reinterpret_cast<void*>(storage),reinterpret_cast<void*>(event),
          reinterpret_cast<void*>(list),reinterpret_cast<void*>(clip),true);
    uint32_t refs=0;
    if(reinterpret_cast<uintptr_t>(result)!=storage || !pair459(storage) ||
       !artq433::references433(storage,refs) || refs!=1)
        return unresolved459("audio_replace_command_not_constructed");
    command=storage;
    return nullptr;
}
static void drop(Local459& s,uintptr_t& command) {
    if(!command)return;
    const uintptr_t p=command;
    command=0;
    uint32_t refs=0;
    if(!pair459(p)||!artq433::references433(p,refs)||refs!=1||release459(p)!=s.release) {
        unresolved459("audio_replace_detached_command_changed");return;
    }
    artq433::drop433(p,s.release);
}
} // namespace clipFactory459

// Include inside wr, after clip459/request.inc and the W11 audio helpers.
// selectTargets consumes the most recent readTree pair. It sends no host commands.
// The lock pass belongs in the caller's gated W11 region, before any mutation.
namespace clipSwap459 {

struct Target {
    Ref event, track, owner, clip;  // primary objects. Public event ID = event + ttp::kGeneric.
    size_t pathIndex;              // zero-based index into Request::paths
    unsigned treeIndex;           // for this snapshot only
    bool seed;
    bool alias464=false;
    Ref part=0, outerList=0; // primary IDs; for a child, owner is the MAudioPart itself.
};

static const char* readTarget459(const a9::Capture& capture, unsigned index, a9::core::Raw& raw) {
    if (index >= capture.size()) return "audio_event_tree_changed";
    if (const char* why = capture.read(index, raw, nullptr)) return why;
    if (!ae::is(raw.object, ae::kEventVt) || !ae::is(raw.event, ae::kEventGenericVt))
        return "audio_event_identity_or_owner_changed";
    if (!ae::is(raw.clip, ae::kClipVt)) return "audio_source_clip_missing_or_not_a_PAudioClip";
    return nullptr;
}

// Inside clipSwap459. No new native calls. Keep the occurrence (Part) and
// the list containing the child (MAudioPart) distinct from its outer track.
struct Pick462 {
    unsigned index;       // direct event or outer Part index in the paired tree
    Ref child=0;          // child primary, zero for a direct event
    Ref data=0, outerList=0;
};

static bool partBound462(Ref track,Ref part,Ref list,Ref content) {
    Ref value=0;
    return rdv(track+ttp::kContainer,value) && value==list &&
           rdv(part+ttp::kOwner,value) && value==list &&
           rdv(part+ttp::kPartData,value) && value==content;
}
static bool targetOwner462(const Target& t) {
    if(t.part)return partBound462(t.track,t.part,t.outerList,t.owner);
    Ref list=0;
    return rdv(t.track+ttp::kContainer,list) && list==t.owner;
}
static void emitId462(FILE* f,const Target& t){
    if(t.part)fprintf(f,"\"%llx.%llx\"",static_cast<Wide>(t.part+ttp::kGeneric),
                     static_cast<Wide>(t.event+ttp::kGeneric));
    else fprintf(f,"\"%llx\"",static_cast<Wide>(t.event+ttp::kGeneric));
}

// Use the read-only containment rules of tr::part180::contents and the same
// event-list ownership as W11 childList. Only touch requested occurrences or
// those whose children are needed for selection or scope expansion.
template<class Visit>
static const char* children462(unsigned i,Visit&& visit) {
    const auto& s=tr::S();
    const auto& x=tr::nodeAt(s,i);
    const auto& outer=tr::nodeAt(s,tr::parentIndex(x));
    Ref list=0,data=0,vt=0,first=0,last=0;
    if(!rdv(outer.obj+ttp::kContainer,list) || !list ||
       !tr::vtIs(list,0,ttp::kListNodeVt,ttp::kListNodeClass,0) ||
       !rdv(x.obj+ttp::kPartData,data) || !mr::heapObject(data) ||
       !partBound462(outer.obj,x.obj,list,data) || !rdv(data,vt))
        return "part_track_list_or_outer_event_changed";
    const auto* cls=cg::nameNodeClass(state.base,vt);
    if(!cls || strcmp(cls->rttiClass,".?AVMAudioPart@Steinberg@@") ||
       !tr::vtIs(data,0,vt-state.base,cls->rttiClass,0))
        return "part_content_not_verified_MAudioPart";
    if(!rdv(data+ttp::kListFirst,first) || !rdv(data+ttp::kListLast,last) ||
       (!first)!=(!last))return "part_child_list_unavailable";
    Ref prior=0;
    size_t count=0;
    for(Ref item=first;item;) {
        tr::LinkHead link{};
        if(++count>host16_rows::kCeiling || !mr::heapObject(item) || !rd(item,&link,sizeof(link)) ||
           link.owner!=data || link.prev!=prior || (!link.next)!=(item==last))
            return "part_child_owner_or_link_mismatch";
        const int ci=tr::elementClassOf(item,link.vt);
        if(ci<0 || ttp::kElementClasses[ci].elem!=ttp::Elem::AudioEvent)
            return "part_child_identity_or_type_unavailable";
        if(const char* why=visit(Pick462{i,item,data,list}))return why;
        prior=item;
        item=link.next;
    }
    Ref again=0;
    if(!partBound462(outer.obj,x.obj,list,data) ||
       !rdv(data+ttp::kListFirst,again) || again!=first ||
       !rdv(data+ttp::kListLast,again) || again!=last)
        return "part_container_changed";
    return nullptr;
}

static const char* readChild462(const Target& t,a9::core::Raw& raw) {
    raw.object=t.event;
    raw.event=t.event+ttp::kGeneric;
    raw.track=t.part;
    if(!ae::is(raw.object,ae::kEventVt) || !ae::is(raw.event,ae::kEventGenericVt) ||
       !targetOwner462(t) || !rdv(raw.object+ttp::kOwner,raw.owner) || raw.owner!=t.owner ||
       !a9::core::rawFields(raw,Reader{}))return "part_child_identity_or_owner_unconfirmed";
    if(!ae::is(raw.clip,ae::kClipVt))return "audio_source_clip_missing_or_not_a_PAudioClip";
    return nullptr;
}

static const char* selectTargets(Ref root, const wr::Proj& tree, const Request& q, std::vector<Target>& out) {
    out.clear();
    const bool byTrack=q.scope=="track", global=q.scope=="project", expand=byTrack||global;
    if((!expand && q.scope!="events") || q.parents.size()!=q.targets.size() ||
       (q.selected ? (!q.targets.empty()||q.paths.size()!=1) :
        (q.targets.empty()||(q.paths.size()!=1&&q.paths.size()!=q.targets.size()))))
        return "invalid_clip_replacement_selection";
    const auto& s=tr::S();
    if (!tree.ok || root<=cg::kRootInPrimary || root!=q.root || q.pid!=GetCurrentProcessId() ||
        !tree.count || tree.count!=s.count || tree.count>tr::kMaxNodes ||
        tree.rootObj!=root-cg::kRootInPrimary || tree.rootObj!=tr::nodeAt(s,0).obj)
        return "audio_event_tree_changed";
    NativeRegionCacheScope regions;
    static a9::Capture capture;
    rc::resetInPlace(capture);
    capture.root=root;

    // Resolve the containing track before examining Part lists. A direct event
    // by ID never requires walking a Part, nor does a different track's edit.
    std::vector<unsigned> nodes;
    std::unordered_map<Ref,Ref> requested, tracks;
    std::unordered_map<Ref,std::unordered_map<Ref,size_t>> id;
    constexpr size_t absent=static_cast<size_t>(-1);
    for(size_t k=0;k<q.targets.size();++k){
        requested.emplace(q.parents[k]?q.parents[k]:q.targets[k],0);
        id[q.parents[k]].emplace(q.targets[k],absent);
    }
    for(unsigned i=1;i<tree.count;++i){
        const auto& n=tr::nodeAt(s,i);
        const auto& x=tree.n[i];
        if(n.parent<0 || tr::parentIndex(n)>=i || x.obj!=n.obj || x.index!=n.index ||
           x.cls!=n.cls || x.flags!=n.flags || x.kind!=static_cast<uint8_t>(n.kind) ||
           x.parentObj!=tr::nodeAt(s,tr::parentIndex(n)).obj)
            return "audio_event_tree_changed";
        if((global||q.selected) && n.kind==tr::Kind::Opaque && n.trackSlot)
            return "audio_event_track_census_incomplete";
        if(n.kind!=tr::Kind::Element || n.cls<0)continue;
        const auto elem=ttp::kElementClasses[n.cls].elem;
        if(elem!=ttp::Elem::AudioEvent && elem!=ttp::Elem::AudioPart)continue;
        const auto& track=tr::nodeAt(s,tr::parentIndex(n));
        if(track.kind!=tr::Kind::Track || track.cls<0 ||
           strcmp(ttp::kTrackClasses[track.cls].shortName,"MAudioTrackEvent"))continue;
        const auto it=requested.find(n.obj+ttp::kGeneric);
        if(it!=requested.end()){
            if(it->second)return "audio_event_identity_ambiguous";
            it->second=track.obj;
            if(byTrack)tracks.emplace(track.obj,0);
        }
        if(q.selected || expand || it!=requested.end())nodes.push_back(i);
    }
    for(auto& e:requested)if(!e.second)return "requested_audio_event_or_part_not_found";

    // Each outer ID has its own child namespace. Never collapse an occurrence
    // into a child address, or interpret a selected Part as all its children.
    std::vector<Pick462> picks;
    std::vector<size_t> seeds;
    auto admit=[&](const Pick462& p)->const char* {
        const auto& x=tr::nodeAt(s,p.index);
        const Ref parent=p.child ? x.obj+ttp::kGeneric : 0;
        const Ref event=(p.child?p.child:x.obj)+ttp::kGeneric;
        bool selected=false;
        if(q.selected){
            uint32_t flags=x.flags;
            if(p.child && !rdv(p.child+ttp::kFlags,flags))return "part_child_flags_unreadable";
            selected=(flags&ttp::kSelectedBit)!=0;
            if(!selected&&!expand)return nullptr;
        }
        // A narrow edit can name one child deep in a long Part. Validate the
        // list either way, but do not retain a row for every other sibling.
        auto group=id.find(parent);
        if(!expand&&!q.selected&&(group==id.end()||!group->second.count(event)))return nullptr;
        auto slot=id[parent].emplace(event,absent);
        if(slot.first->second!=absent)return "audio_event_identity_ambiguous";
        slot.first->second=picks.size();
        if(selected)seeds.push_back(picks.size());
        picks.push_back(p);
        return nullptr;
    };
    for(unsigned i:nodes){
        const auto& x=tr::nodeAt(s,i);
        if(byTrack&&!q.selected&&!tracks.count(tree.n[i].parentObj))continue;
        if(ttp::kElementClasses[x.cls].elem==ttp::Elem::AudioPart){
            if(const char* why=children462(i,admit))return why;
        }else if(const char* why=admit(Pick462{i}))return why;
    }
    for(size_t k=0;k<q.targets.size();++k){
        const auto position=id.at(q.parents[k]).at(q.targets[k]);
        if(position==absent)
            return q.parents[k] ? "requested_audio_part_child_missing" :
                "direct_MAudioEvent_on_audio_track_or_full_child_id_required";
        seeds.push_back(position);
    }
    if(seeds.empty())return "no_selected_audio_events";

    std::vector<Target> result;
    result.reserve(seeds.size());
    std::unordered_map<size_t,size_t> members;
    std::unordered_map<Ref,std::unordered_map<Ref,size_t>> domains;
    auto include=[&](size_t key,size_t path,bool seed)->const char* {
        const auto& pick=picks[key];
        const auto& n=tree.n[pick.index];
        const Ref track=n.parentObj;
        Target t{pick.child?pick.child:n.obj,track,pick.data,0,path,pick.index,seed};
        t.part=pick.child?n.obj:0;
        t.outerList=pick.outerList;
        Ref match=0;
        if(!seed){
            const auto domain=domains.find(byTrack?track:0);
            if(domain==domains.end())return nullptr;
            if(!rdv(t.event+ai::ix::kEventClip,match))return "audio_event_clip_unreadable";
            const auto found=domain->second.find(match);
            if(found==domain->second.end())return nullptr;
            t.pathIndex=found->second;
        }
        a9::core::Raw raw{};
        if(const char* why=t.part?readChild462(t,raw):readTarget459(capture,pick.index,raw))return why;
        if(raw.object!=t.event || (!t.part&&raw.track!=track) || (!seed&&raw.clip!=match))
            return "audio_clip_owner_or_event_changed";
        t.clip=raw.clip;
        t.owner=raw.owner;
        if(seed&&expand){
            const auto claim=domains[byTrack?track:0].emplace(t.clip,path);
            if(!claim.second && q.paths[claim.first->second]!=q.paths[path])
                return "conflicting_shared_clip_replacements";
            t.pathIndex=claim.first->second;
        }
        result.push_back(t);
        return nullptr;
    };
    for(size_t k=0;k<seeds.size();++k){
        const size_t path=q.paths.size()==1?0:k;
        const auto prior=members.emplace(seeds[k],path);
        if(!prior.second){
            if(q.paths[prior.first->second]!=q.paths[path])return "conflicting_audio_event_replacements";
            continue;
        }
        if(const char* why=include(seeds[k],path,true))return why;
    }
    if(expand)for(size_t i=0;i<picks.size();++i)if(!members.count(i))
        if(const char* why=include(i,0,false))return why;
    // Parent IDs describe occurrences. The editor owns the actual child.
    // Same file under another path has already been resolved by ClipMedia.
    std::unordered_map<Ref,size_t> first;
    for(size_t k=0;k<result.size();++k){
        auto& t=result[k];
        if(!t.part)continue;
        const auto added=first.emplace(t.event,k);
        if(added.second)continue;
        const auto& prior=result[added.first->second];
        if(t.owner!=prior.owner || t.clip!=prior.clip)return "part_child_has_multiple_owners";
        if(q.paths[t.pathIndex]!=q.paths[prior.pathIndex])return "conflicting_shared_child_replacements";
        t.alias464=true;
    }
    out.swap(result);
    return nullptr;
}

// A shared Audio Part has multiple occurrences but a single child list.
// Check the requested parent(s), report all linked occurrences from the same
// snapshot and only enqueue one replacement per actual child.
using LinkedParts = std::vector<std::vector<Ref>>;
static const char* childLocks462(const std::vector<Target>& targets, LinkedParts& linked) {
    std::unordered_map<Ref,size_t> owners;
    std::unordered_map<Ref,const Target*> requested;
    std::unordered_map<Ref,Ref> children;
    linked.clear();
    for(const auto& t:targets)if(t.part){
        if(owners.emplace(t.owner,linked.size()).second)linked.emplace_back();
        const auto parent=requested.emplace(t.part,&t);
        if(!parent.second && parent.first->second->owner!=t.owner)
            return "part_track_list_or_outer_event_changed";
        const auto child=children.emplace(t.event,t.owner);
        if(!child.second && child.first->second!=t.owner)return "part_child_has_multiple_owners";
    }
    if(owners.empty())return nullptr;
    const auto& s=tr::S();
    size_t found=0;
    for(unsigned i=1;i<s.count;++i){
        const auto& x=tr::nodeAt(s,i);
        if(children.count(x.obj))return "part_child_has_multiple_owners";
        if(x.kind!=tr::Kind::Element||x.cls<0||
           ttp::kElementClasses[x.cls].elem!=ttp::Elem::AudioPart)continue;
        Ref data=0;
        const auto named=requested.find(x.obj);
        if(!rdv(x.obj+ttp::kPartData,data)){
            if(named!=requested.end())return "part_container_owner_unavailable";
            continue;
        }
        const auto owner=owners.find(data);
        if(owner!=owners.end())linked[owner->second].push_back(x.obj+ttp::kGeneric);
        if(named==requested.end())continue;
        const auto& t=*named->second;
        uint32_t flags=0;
        if(data!=t.owner||t.treeIndex!=i||!targetOwner462(t)||!rdv(t.part+ttp::kFlags,flags))
            return "part_track_list_or_outer_event_changed";
        if(flags&ae::ac::kLocked)return "part_event_lock_flag";
        if(!ae::childPartUnlocked(ttp::kElementClasses[x.cls],t.part))return ae::failure();
        ++found;
    }
    return found==requested.size()?nullptr:"requested_audio_part_container_missing";
}

static void linkedReceipt(FILE* f,const LinkedParts& linked){
    bool opened=false;
    for(const auto& group:linked){
        if(group.size()<2)continue;
        fputs(opened?",[":",\"shared_part_groups\":[[",f);
        bool sep=false;
        for(const auto id:group){
            fprintf(f,"%s\"%llx\"",sep?",":"",static_cast<Wide>(id));
            sep=true;
        }
        opened=true;
        fputc(']',f);
    }
    if(opened)fputc(']',f);
}

// Caller: inside the existing W11 H16_GUARD, after opening the property job,
// initializing its diagnostics and passing ae::gatesOk(). Never use after a
// different walk. ae::unlocked applies the SDK-side lock and kLocked checks.
static const char* checkTargetLocks(Ref root, const std::vector<Target>& targets, LinkedParts& linked) {
    if (targets.empty() || root<=cg::kRootInPrimary) return "audio_event_tree_changed";
    static a9::Capture capture;
    rc::resetInPlace(capture);
    capture.root=root;
    if(const char* why=childLocks462(targets,linked))return why;
    static ae::Target probe; // keep W11's two full frames off the UI thread stack
    for (const auto& item : targets) {
        a9::core::Raw raw{};
        if (const char* why=item.part?readChild462(item,raw):readTarget459(capture,item.treeIndex,raw)) return why;
        if (raw.object!=item.event || raw.track!=(item.part?item.part:item.track) || raw.owner!=item.owner || raw.clip!=item.clip)
            return "audio_clip_owner_or_event_changed";
        probe.id=raw.event;
        probe.before.raw=raw;
        if (!ae::unlocked(probe) || (raw.flags & ae::ac::kLocked))
            return "Audio_native_editability_lock_guard_rejected";
    }
    return nullptr;
}

} // namespace clipSwap459

// Include immediately after clipSwap459/request.inc in the same scope.
// Reuse the qualified C16 WAV file, Pool, detached-clip and release routes.
// This object owns no event, command, history entry or project-wide receipt.
namespace clipSwap459 {

class ClipMedia final {
    static constexpr size_t none = static_cast<size_t>(-1);
    struct File {
        size_t first = none;
        wave::Input input;
        media::Prepared part;
        Ref oldRow = 0;
        bool inAudio = false;
    };
    struct Decoded {
        size_t first = none;
        std::wstring path;
        size_t canonical = none;
        size_t slot = none;
    };
    Host& host_;
    Ref root_ = 0;
    media::PoolState pool_{};
    std::vector<std::unique_ptr<File>> files_;
    std::vector<size_t> index_, sorted_;
    bool started_ = false, opened_ = false, prepared_ = false, released_ = false;
    bool listingKnown_ = false;

    // The Pool census uses wave::equalPath, i.e. case-insensitive ordinal
    // Windows comparison of the entire path. Keep the same equivalence.
    static bool before(const std::wstring& a, const std::wstring& b) {
        return CompareStringOrdinal(a.c_str(), static_cast<int>(a.size()),
            b.c_str(), static_cast<int>(b.size()), TRUE) == CSTR_LESS_THAN;
    }

    const char* decode(const Request& q) {
        // Decode repeated wire values only once. Then group path aliases
        // before opening any file. Input has a noncopyable Windows handle.
        std::unordered_map<std::string_view, size_t> wire;
        std::vector<Decoded> decoded;
        std::vector<size_t> order;
        index_.reserve(q.paths.size());
        for (size_t i = 0; i < q.paths.size(); ++i) {
            failedIndex = i;
            auto found = wire.emplace(std::string_view(q.paths[i]), decoded.size());
            if (found.second) {
                Decoded d;
                d.first = i;
                if (!host_.sourcePath(q.paths[i], d.path)) return "literal_local_absolute_WAV_source_required";
                order.push_back(decoded.size());
                decoded.emplace_back(std::move(d));
            }
            index_.push_back(found.first->second);
        }
        std::sort(order.begin(), order.end(), [&](size_t i, size_t j) {
            const auto& a = decoded[i].path;
            const auto& b = decoded[j].path;
            return wave::equalPath(a, b) ? i < j : before(a, b);
        });
        size_t last = none;
        for (size_t n : order) {
            if (last == none || !wave::equalPath(decoded[last].path, decoded[n].path)) last = n;
            decoded[n].canonical = last;
        }
        for (size_t i = 0; i < decoded.size(); ++i) {
            auto& d = decoded[i];
            if (d.canonical != i) { d.slot = decoded[d.canonical].slot; continue; }
            failedIndex = d.first;
            d.slot = files_.size();
            auto file = std::make_unique<File>();
            file->first = d.first;
            if (!file->input.open(d.path)) return "complete_local_WAV_preflight_failed";
            files_.emplace_back(std::move(file));
        }
        for (auto& n : index_) n = decoded[n].slot;
        for (size_t n : order) if (decoded[n].canonical == n) sorted_.push_back(decoded[n].slot);
        failedIndex = none;
        return nullptr;
    }

    File* find(const std::wstring& path) const {
        auto it = std::lower_bound(sorted_.begin(), sorted_.end(), path,
            [&](size_t n, const std::wstring& p) { return before(files_[n]->input.path, p); });
        return it != sorted_.end() && wave::equalPath(files_[*it]->input.path, path) ? files_[*it].get() : nullptr;
    }

    // A single Pool traversal and one file-list read for the whole request.
    // Only matching clips incur clipFacts. A basename is never a match.
    const char* resolve(const media::Frame& frame) {
        std::vector<media::PoolRow> rows;
        if (const char* why = host_.poolRows(frame, rows)) return why;
        std::unordered_map<Ref, Ref> owners;
        std::vector<Ref> ask;
        for (const auto& r : rows) if (r.audioClip) {
            if (!r.row || !r.clip || r.clipPool != frame.pool.pool) return "foreign_or_unresolved_Pool_clip";
            if (owners.emplace(r.clip, r.row).second) ask.push_back(r.clip);
        }
        std::vector<media::ClipKey> keys;
        if (!ask.empty() && (!host_.clipKeys(ask, keys) || keys.size() != ask.size()))
            return "incomplete_Pool_clip_source_list";
        for (size_t i = 0; i < keys.size(); ++i) {
            const auto& k = keys[i];
            if (k.clip != ask[i] || k.paths.size() != k.files.size() || k.paths.empty())
                return "incomplete_Pool_clip_source_identity";
            for (const auto& path : k.paths) {
                File* f = find(path);
                if (!f) continue;
                failedIndex = f->first;
                if (k.files.size() != 1 || f->part.clip) return "ambiguous_Pool_WAV_source";
                const auto& in = f->input;
                media::ClipFacts facts;
                if (!host_.clipFacts(k.clip, facts, true) || !facts.statsRead ||
                    facts.paths.size() != 1 || !wave::equalPath(facts.paths[0], in.path) ||
                    facts.rate != float(in.wave.sample_rate) || facts.clipFrames <= 0 ||
                    uint64_t(facts.clipFrames) != in.wave.frames || facts.bits != int(in.wave.bits) ||
                    facts.channels != int(in.wave.channels) || !in.stable())
                    return "Pool_clip_WAV_identity_or_metadata_changed";
                f->part.clip = k.clip;
                f->oldRow = owners.find(k.clip)->second;
                failedIndex = none;
            }
        }
        // Existing verified Pool clips stay native. Incompatible new clips
        // must stop at the one explicit copy plan, before any Pool change.
        for (auto& f : files_) if (!f->part.clip) {
            failedIndex = f->first;
            if (f->input.wave.channels > 2) return "mono_or_stereo_PCM_source_required_for_this_profile";
            if (f->input.wave.sample_rate != frame.pool.rate)
                needRate462 = true;
        }
        for (auto& f : files_) if (f->part.clip) {
            failedIndex = f->first;
            if (!host_.takeRef(f->part.clip)) return "existing_Pool_clip_reference_unavailable";
            f->part.reused = f->part.held = true;
            ++reused;
        }
        failedIndex = none;
        return nullptr;
    }

    // Read ownership of all newly attached clips together. Do not perform
    // another file or metadata census. A failed attach may still own a row.
    const char* observeAttachments(const media::Frame& frame, const std::unordered_map<Ref, File*>& fresh) {
        std::vector<media::PoolRow> rows;
        if (const char* why = host_.poolRows(frame, rows)) return why;
        for (const auto& r : rows) {
            auto it = fresh.find(r.clip);
            if (it == fresh.end() || !it->second->part.attachTried) continue;
            auto& f = *it->second;
            f.part.listed = true;  // An unclear row must never authorize releasing the Pool's clip.
            if (r.audioClip && r.row && r.clipPool == frame.pool.pool && r.parent == frame.pool.audioRow &&
                    !f.inAudio) {
                f.inAudio = true;
                ++added;
            }
        }
        listingKnown_ = true;
        for (const auto& f : files_) if (!f->part.reused && f->part.attachTried && !f->inAudio) {
            failedIndex = f->first;
            return "Pool_attachment_not_observed_in_Audio";
        }
        return nullptr;
    }

public:
    bool countKnown() const {return !poolAttempted||listingKnown_;}
    size_t failedIndex = none;  // first input index of the affected source, not an expanded event index
    size_t added = 0, reused = 0;
    bool poolAttempted = false;
    bool needRate462 = false;

    explicit ClipMedia(Host& h) : host_(h) {}
    ClipMedia(const ClipMedia&) = delete;
    ClipMedia& operator=(const ClipMedia&) = delete;
    ~ClipMedia() { release(); }

    size_t key(size_t i) const {
        if (!opened_ || released_) return none;
        if (index_.size() == 1) return index_.front();
        return i < index_.size() ? index_[i] : none;
    }
    size_t uniqueCount() const { return files_.size(); }
    const wave::Input& input(size_t i) const { return files_.at(key(i))->input; }
    Ref clip(size_t i) const {
        const size_t k = key(i);
        return k != none ? files_[k]->part.clip : 0;
    }
    bool stable() const {
        if (!opened_ || released_) return false;
        for (const auto& f : files_) if (!f->input.stable()) return false;
        return true;
    }

    // Caller has already checked the P9 WAV routes and obtained this action's frame.
    const char* open(const Request& q, const media::Frame& frame) {
        if (started_ || released_) return "clip_media_already_opened";
        started_ = true;
        if (!frame.ok || !frame.poolOk || frame.root != q.root || q.pid != host_.pid())
            return "current_project_Pool_frame_required";
        if (q.paths.empty() || (q.paths.size() != 1 && (q.selected || q.paths.size() != q.targets.size())))
            return "one_WAV_or_one_per_requested_event_required";
        root_ = frame.root;
        pool_ = frame.pool;
        if (const char* why = decode(q)) return why;
        host_.hostRows = true;  // same iterator as the P9 WAV import
        if (const char* why = resolve(frame)) return why;
        opened_ = true;
        return nullptr;
    }

    template<class Current>
    const char* prepare(const media::Frame& frame, Current&& stillCurrent) {
        if (!opened_ || prepared_ || released_) return "clip_media_not_open_or_already_prepared";
        prepared_ = true;
        if (!frame.ok || !frame.poolOk || frame.root != root_ || !(frame.pool == pool_) || !stillCurrent())
            return "project_or_targets_changed_before_WAV_preparation";
        std::unordered_map<Ref, File*> fresh;
        // Prepare every detached clip before the first possible Pool change.
        for (auto& f : files_) {
            failedIndex = f->first;
            if (!f->input.stable()) return "WAV_changed_after_open";
            if (f->part.reused) continue;
            if (const char* busy = host_.userBusy()) return busy;
            const char* why = nullptr;
            if (!host_.prepare(f->input.path, f->input.wave, f->part, why) ||
                !f->part.held || !f->part.clip || !fresh.emplace(f->part.clip, f.get()).second)
                return why ? why : "exact_detached_WAV_clip_required";
        }
        failedIndex = none;
        if (fresh.empty()) return nullptr;
        const char* failure = nullptr;
        for (auto& f : files_) if (!f->part.reused) {
            failedIndex = f->first;
            if (!stillCurrent()) return "project_or_targets_changed_before_Pool_attach";
            if (const char* busy = host_.userBusy()) return busy;
            if (!f->input.stable()) return "WAV_changed_before_Pool_attach";
            const bool accepted = host_.attach(frame, f->part, media::Variant{});
            poolAttempted = poolAttempted || f->part.attachTried;
            if (!accepted || !f->part.attachTried || !f->part.attached) {
                failure = f->part.why ? f->part.why : "native_Pool_attachment_unconfirmed";
                break;
            }
        }
        if (!poolAttempted) return failure ? failure : "no_Pool_attach_attempt";
        const size_t at = failedIndex;
        if (host_.faulted || !stillCurrent()) return failure ? failure : "project_changed_after_Pool_attach";
        failedIndex = none;
        const char* why = observeAttachments(frame, fresh);
        if (failure) { failedIndex = at; return failure; }
        return why;
    }

    void release() noexcept {
        if (released_) return;
        released_ = true;
        for (auto it = files_.rbegin(); it != files_.rend(); ++it) {
            auto& p = (*it)->part;
            if (!p.held) continue;
            // As in P9, an attempted transfer without a trustworthy post-list
            // must not release a clip that the Pool may have accepted.
            if (p.attachTried && !listingKnown_) p.listed = true;
            host_.discard(p);
        }
        files_.clear();  // closes only this request's read handles
    }
};

} // namespace clipSwap459

namespace clipSwap459 {
namespace cf = clipFactory459;

// One live project, a native command per changed event, one submit. The
// audio files are staged independently, never as temporary project events.
struct Transaction {
    Request req;
    Host host;
    ClipMedia files{host};
    cf::Local459 factory{};
    std::vector<Target> items;
    LinkedParts linked;
    Ref pending=0;
    unsigned long long epoch=0;
    size_t changed=0, at=static_cast<size_t>(-1);
    bool ownsAggregate=false, submitted=false, effect=false, owned=false, fault=false;
    wchar_t label[120]{};
    const char* why=nullptr;
    const char* faultStep=nullptr;
    const char* stage="request";

    bool stillCurrent() const {
        return !host.faulted && granted(11) && freshProject(req.root,epoch);
    }
    bool currentTargets(bool after) const {
        NativeRegionCacheScope regions;
        for(const auto& row:items) {
            Ref owner=0,clip=0;
            if(!ae::is(row.event,ae::kEventVt) ||
               !rdv(row.event+ttp::kOwner,owner)||owner!=row.owner||
               !targetOwner462(row)||
               !rdv(row.event+ai::ix::kEventClip,clip)||
               clip!=(after?files.clip(row.pathIndex):row.clip))return false;
        }
        return true;
    }
    bool sameHistory(const History& before) const {
        static History now;
        return stillCurrent() && guardedHistory(now,req.root) && !now.busy &&
            before.history==now.history && before.top.entry==now.top.entry && before.top.node==now.top.node;
    }
    const char* aggregate() {
        if(const char* err=registryCheck(false,false))return err;
        ae::job.aggregate=acquireAggregate();
        const Ref agg=ae::job.aggregate;
        if(!agg)return run.why?run.why:"edit_aggregate_lookup_refused";
        ownsAggregate=true;
        const Ref mode=wtarget(agg,"w.agg.setMode");
        if(!mode||!wtarget(agg,"w.agg.submit"))return "edit_aggregate_unavailable";
        wcall(); ++run.calls;
        const auto rcMode=reinterpret_cast<ModeFn>(callAddress(mode))(reinterpret_cast<void*>(agg),0);
        return rcMode==0&&ae::aggregateReady()?nullptr:"private_edit_group_unavailable";
    }
    const char* add(const Target& row) {
        const Ref next=files.clip(row.pathIndex);
        if(!next || !Host::clipRole(next))return "replacement_clip_unavailable";
        if(row.alias464 || next==row.clip)return nullptr;
        if(!ae::aggregateReady())return ae::failure();
        stage="construct_command";
        if(const auto* err=cf::make(factory,row.event,row.owner,next,pending))return err;
        stage="queue_command";
        const auto previous=ae::job.commands;
        const bool queued=ae::enqueue(pending);
        if(ae::job.commands!=previous)pending=0; // transferred, even on a later refusal
        return queued?nullptr:ae::failure();
    }
// Only the incompatible-source path gets here. No Pool mutation, detached
    // import, edit aggregate or constructor is allowed on a planning response.
    struct RateItem462 { size_t at, first; uint32_t inputRate; };
    struct RatePlan462 {
        Wide stamp=0;
        uint32_t rate=0;
        std::wstring folder;
        std::vector<RateItem462> sources;
    } ratePlan462;

    const char* checkRate462(const media::Frame& frame) {
        auto& plan=ratePlan462;
        if(!frame.poolOk || !frame.pool.rate || !host.audioFolder(frame,plan.folder) || plan.folder.empty())
            return "native_project_Audio_destination_unavailable";
        if(!stillCurrent() || !files.stable())return "project_or_WAV_changed_before_conversion";
        plan.rate=frame.pool.rate;
        // A compact equality witness for this action's target domain. A change
        // on another track, history movement or tree renumbering is irrelevant.
        // Never reinterpret this value as a reference or as an access grant.
        Wide h=14695981039346656037ull;
        auto mix=[&](Wide x){ h^=x; h*=1099511628211ull; };
        mix(req.pid); mix(frame.root); mix(frame.epoch); mix(frame.pool.pool);
        mix(frame.pool.project); mix(plan.rate); mix(req.selected); mix(req.paths.size());
        for(auto c:plan.folder)mix(static_cast<uint16_t>(c));
        for(auto c:req.scope)mix(static_cast<unsigned char>(c));
        mix(items.size());
        for(const auto& t:items) {
            mix(t.event); mix(t.owner); mix(t.track); mix(t.clip); mix(t.pathIndex); mix(t.seed);
            mix(t.part); mix(t.outerList);
        }
        if(!h)h=1;
        if(req.rateGuard462) {
            if(req.rateGuard462!=h)return "audio_replacement_project_or_targets_changed_during_conversion";
            return files.needRate462 ? "project_rate_WAV_copy_still_required" : nullptr;
        }
        const size_t none=static_cast<size_t>(-1);
        std::vector<size_t> first(files.uniqueCount(),none);
        for(size_t i=0;i<req.paths.size();++i) {
            const auto sr=files.input(i).wave.sample_rate;
            if(files.clip(i) || sr==plan.rate)continue;
            auto& firstSource=first.at(files.key(i));
            if(firstSource==none)firstSource=i;
            plan.sources.push_back({i,firstSource,sr});
        }
        if(plan.sources.empty())return "replacement_source_plan_unavailable";
        plan.stamp=h;
        return "WAV_project_rate_copy_required";
    }

    void writeRate462(FILE* f) const {
        const auto& plan=ratePlan462;
        if(!plan.stamp || fault || submitted || files.poolAttempted || files.added || !why ||
           strcmp(why,"WAV_project_rate_copy_required"))return;
        fprintf(f,",\"project_sample_rate\":%u,\"audio_folder\":",unsigned(plan.rate));
        media::jwide(f,&plan.folder);
        fprintf(f,",\"target_guard\":\"%llx\",\"rate_sources\":[",plan.stamp);
        bool sep=false;
        for(const auto& row:plan.sources) {
            fprintf(f,"%s[%zu,%zu,%u]",sep?",":"",row.at,row.first,unsigned(row.inputRate));
            sep=true;
        }
        fputc(']',f);
    }
    const char* perform(const History& h0,media::Frame& frame) {
        stage="sources";
        if(const auto* err=files.open(req,frame))return err;
        if(req.paths.size()>1 && files.uniqueCount()!=req.paths.size()) {
            std::vector<size_t> first(files.uniqueCount(),static_cast<size_t>(-1));
            for(size_t k=0;k<req.paths.size();++k) {
                auto& pos=first.at(files.key(k));
                if(pos==static_cast<size_t>(-1))pos=k;
                else req.paths[k]=req.paths[pos];
            }
        }
        stage="events";
        static Proj tree;
        if(!readTree(tree,req.root))return tree.error?tree.error:"audio_event_list_unavailable";
        if(const auto* err=selectTargets(req.root,tree,req,items))return err;
        if(files.needRate462 || req.rateGuard462) {
            stage="source_rates";
            if(const auto* err=checkRate462(frame))return err;
        }
        for(const auto& item:items) if(!item.alias464 && files.clip(item.pathIndex)!=item.clip)++changed;
        if(!changed)return nullptr;
        stage="editability";
        ae::open(ae::ac::Kind::Properties);
        ae::job.root=req.root;
        ae::failed=nullptr;
        if(!ae::gatesOk())return ae::failure();
        // A no-op is only a witness, not a write to a locked event.
        if(changed==items.size()) {
            if(const auto* err=checkTargetLocks(req.root,items,linked))return err;
        } else {
            std::vector<Target> changing;
            changing.reserve(changed);
            for(const auto& t:items) if(files.clip(t.pathIndex)!=t.clip)changing.push_back(t);
            if(const auto* err=checkTargetLocks(req.root,changing,linked))return err;
        }
        stage="class";
        if(const auto* err=cf::resolve(factory))return err;
        if(!sameHistory(h0))return "project_changed_before_preparation";
        stage="pool";
        if(const auto* err=files.prepare(frame,[&]{return stillCurrent();}))return err;
        if(!sameHistory(h0)||!currentTargets(false))return "project_or_event_changed_before_replacement";
        stage="aggregate";
        if(const auto* err=aggregate())return err;
        stage="command";
        for(at=0;at<items.size();++at)if(const auto* err=add(items[at]))return err;
        at=static_cast<size_t>(-1);
        stage="submit";
        const auto agg=ae::job.aggregate;
        const Ref submit=ae::aggregateReady()?wtarget(agg,"w.agg.submit"):0;
        if(!submit||ae::job.commands!=changed)return "replacement_group_not_ready";
        if(!files.stable())return "WAV_changed_before_submit";
        if(!sameHistory(h0)||!projectIsActiveRoot(req.root)||!currentTargets(false))
            return "project_or_event_changed_before_submit";
        swprintf_s(label,L"Codex Replace Audio %lu %llu",GetCurrentProcessId(),requestIdNow);
        submitted=true; ++ws.editsSubmitted; wcall(); ++run.calls;
        reinterpret_cast<SubmitFn>(callAddress(submit))(reinterpret_cast<void*>(agg),reinterpret_cast<void*>(req.root),label);
        stage="receipt";
        effect=stillCurrent()&&currentTargets(true);
        return effect?nullptr:"audio_clip_change_not_confirmed";
    }
    void finish(){
        if(pending) {faultStep="release_command";cf::drop(factory,pending);}
        if(ownsAggregate && ae::job.aggregate) {
            const auto agg=ae::job.aggregate;
            ae::job.aggregate=0;
            faultStep="release_aggregate";releaseAgg(agg);
        }
    }
    void reply(FILE* f) {
        const bool unknown=fault||(submitted&&!effect);
        const bool ok=!why&&!unknown;
        fprintf(f,"\"operation\":\"replace_audio_clip\",\"ok\":%s,\"submitted\":%s,\"submit_count\":%u,"
                  "\"executed\":%s,\"effect_verified\":%s,\"project_touched\":%s,"
                  "\"expected_pid\":%u,\"active_root\":\"%llx\",\"one_host_undo_step\":%s,"
                  "\"history_ownership\":%s,\"result_unknown\":%s,\"automatic_retry_allowed\":false,"
                  "\"matched_count\":%zu,\"pool_attempted\":%s,\"reused_pool_clips\":%zu",
                  jb(ok),jb(submitted),submitted?1u:0u,jb(submitted),jb(effect),
                  jb(submitted||files.poolAttempted),req.pid,static_cast<Wide>(req.root),jb(owned),
                  jb(owned),jb(unknown),items.size(),jb(files.poolAttempted),static_cast<size_t>(files.reused));
        if(ratePlan462.stamp)writeRate462(f);
        if(files.countKnown())fprintf(f,",\"new_pool_clips\":%zu",files.added);
        else fputs(",\"new_pool_clips\":null",f);
        if(!unknown)fprintf(f,",\"changed_count\":%zu",effect?changed:size_t(0));
        if(why){
            fputs(",\"error\":",f);js(f,why);
            fputs(",\"failed_stage\":",f);js(f,stage);
            if(files.failedIndex!=static_cast<size_t>(-1))fprintf(f,",\"failed_index\":%zu",files.failedIndex);
            if(at<items.size()){fputs(",\"failed_event_id\":",f);emitId462(f,items[at]);}
        }
        if(fault&&faultStep){fputs(",\"fault_stage\":",f);js(f,faultStep);}
        if(ok){
            linkedReceipt(f,linked);
            fputs(",\"event_ids\":[",f);
            bool sep=false;
            for(const auto& row:items){
                if(sep)fputc(',',f);
                emitId462(f,row);
                sep=true;
            }
            fputc(']',f);
        }
        fputc('}',f);
    }
};
static void apply(FILE* f,const char* op) {
    Transaction x;
    if(!requestIdNow||!parse(op,x.req))return refuse15(f,"audio_clip_request_invalid");
    if(x.host.importRefused(f))return;
    static Registry reg;
    if(!partScope(f,x.req.pid,x.req.root,reg,"expected_active_root_mismatch","pending_arrangement_receipt"))return;
    if(const char* busy=hostBusyReason())return busy15(f,busy);
    x.epoch=state.scopeEpoch;
    x.host.hostRows=true;
    static History h0,h1;
    media::Frame frame{};
    if(const char* err=x.host.frame(x.req.root,frame))return refuse15(f,err);
    if(!guardedHistory(h0,x.req.root)||!h0.countsComplete||h0.busy||h0.token!=frame.historyToken)
        return refuse15(f,"project_history_or_recording_active");
    auto work=[&]{ x.why=x.perform(h0,frame); };
    if(!H16_GUARD(work,"host16_audio_replace"))x.fault=true;
    if(!x.fault&&!x.host.faulted){
        auto cleanup=[&]{x.finish();};
        if(!H16_GUARD(cleanup,"host16_audio_replace_cleanup"))x.fault=true;
    }
    if(x.fault||x.host.faulted){
        x.host.faulted=true;
        ae::fault16("w11_audio_replace");
        x.fault=true;
        if(!x.faultStep)x.faultStep=x.stage;
        if(!x.why)x.why="audio_replacement_host_fault";
    }
    if(x.submitted&&!x.fault){
        rc::resetInPlace(h1);
        x.owned=x.stillCurrent()&&guardedHistory(h1,x.req.root)&&!h1.busy&&oneNewStep(h0,h1)&&
            fullLabel(h1.top)&&sameLabel(h1.top,x.label);
        if(x.owned)noteOwned(h1);
        fold16::confirmSubmit222(h0,h1,x.label,x.owned&&x.effect);
    }
    x.files.release();
    if(x.host.faulted && !x.fault){
        x.fault=true; x.faultStep="return_pool_references";
        ae::fault16("w11_audio_source_release");
        if(!x.why)x.why="audio_replacement_cleanup_unconfirmed";
    }
    x.reply(f);
}
} // namespace clipSwap459
