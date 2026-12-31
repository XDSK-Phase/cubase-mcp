// Existing note and stream only. All values and positions on this wire are
// binary64. A note's stored expression coordinate is NOT a project tick.
namespace ne270 {
struct Add {
    double tick=0,value=0,sec=0,native=0,actualTick=0;
    uintptr_t id=0;
    uint64_t payload=0;
    bool planned=false;
    uint32_t parameter=0;
    size_t previous273=~size_t(0),latest273=0;
};
struct Remove { uintptr_t id=0; double native=0,value=0; };
struct Request {
    uintptr_t note=0,stream=0,witness=0;
    uint32_t parameter=0,target=0;
    bool missing=false,empty273=false;
    double expected=0;
    size_t na=0,nd=0;
};
static Request q;
static host16_rows::Table<Add> adds;
static host16_rows::Table<Remove> dels;
static host16_rows::IdIndex removed,created;
static bool bits(const char* s,size_t n,double& value) {
    uint64_t x=0;
    if (!s || n!=16 || !wc::parseHex64(s,n,x)) return false;
    memcpy(&value,&x,sizeof(value));
    return std::isfinite(value);
}
static const char* parseList(const char* args,bool add) {
    const char* s=nullptr;
    size_t n=0; int seen=0;
    if (!wc::sectionValue(args,add?"add":"delete",s,n,seen) || seen!=1 || !n || s[n-1]==';')
        return "expression_add_and_delete_lists_required";
    if (n==1 && *s=='-') return nullptr;
    const char* end=s+n;
    bool triples=false;
    while (s<end) {
        const char* p=s;
        while (s<end && *s!=';') ++s;
        const char* c=p;
        while (c<s && *c!=',') ++c;
        if (c==p || c==s) return "malformed_expression_collection_row";
        if (add) {
            Add item;
            item.parameter=q.parameter;
            if (q.empty273) {
                const bool tagged=s-c!=17;
                if (q.na && triples!=tagged) return "mixed_expression_add_columns";
                triples=tagged;
                if (tagged) {
                    long long id=0;
                    if (!wc::parseInt(p,size_t(c-p),0,UINT32_MAX,id) || s-c!=34 || c[17]!=',')
                        return "invalid_empty_stream_parameter_row";
                    item.parameter=static_cast<uint32_t>(id);
                    if (!q.na && item.parameter!=q.parameter) return "first_expression_parameter_differs";
                    p=c+1; c+=17;
                }
            }
            if (!bits(p,size_t(c-p),item.tick) || !bits(c+1,size_t(s-c-1),item.value) ||
                !ne269::unit(item.value)) return "invalid_expression_tick_or_value";
            if (!adds.room(q.na+1)) return host16_rows::kNoMemory;
            adds[q.na++]=item;
        } else {
            uint64_t id=0; Remove item;
            if (!wc::parseHex64(p,size_t(c-p),id) || id<=32 || s-c!=34 || c[17]!=',' ||
                !bits(c+1,16,item.native) || !bits(c+18,16,item.value) ||
                !ne269::unit(item.value)) return "invalid_expression_delete_row";
            item.id=static_cast<uintptr_t>(id);
            if (item.id==q.note || item.id==q.stream || removed.at(id)>=0)
                return "invalid_or_duplicate_expression_delete_identity";
            if (item.id==q.witness && !ne269::sameValue(item.value,q.expected))
                return "expression_delete_witness_value_disagrees";
            if (!dels.room(q.nd+1) || !removed.add(id,static_cast<unsigned>(q.nd)))
                return host16_rows::kNoMemory;
            dels[q.nd++]=item;
        }
        if (s<end) ++s;
    }
    return nullptr;
}
// Empty-stream initialization permits different parameters at the same
// tick. Remember the prior row of this parameter, even across interleaving.
static const char* order273() {
    static host16_rows::IdIndex first;
    first.clear();
    for (size_t i=0;i<q.na;++i) {
        auto& a=adds[i];
        const uint64_t key=uint64_t(a.parameter)+1;
        const int slot=first.at(key);
        if (slot<0) {
            if (!first.add(key,static_cast<unsigned>(i))) return host16_rows::kNoMemory;
            a.latest273=i;
        } else {
            a.previous273=adds[slot].latest273;
            if (!(a.tick>adds[a.previous273].tick)) return "new_parameter_ticks_must_increase";
            adds[slot].latest273=i;
        }
    }
    return nullptr;
}
static const char* parse(const char* args,EditReq& e) {
    static const char* const keys[]={"part","expected_root","note_id","stream_id","parameter",
                                    "witness","expected_value","add","delete","new_parameter"};
    adds.restart(); dels.restart(); removed.clear(); created.clear(); q={}; e={};
    if (!args || !wc::onlyKeys(args,keys,10)) return "unknown_expression_collection_section";
    uint64_t part=0,root=0,note=0,stream=0,witness=0;
    const char* raw=nullptr; size_t width=0; int occurrences=0;
    if (!wc::sectionValue(args,"witness",raw,width,occurrences) || occurrences!=1)
        return "existing_part_note_stream_and_change_required";
    q.empty273=width==1 && *raw=='-';
    if (!argHex(args,"part",part) || !part || !argHex(args,"expected_root",root) || !root ||
        !argHex(args,"note_id",note) || note<=32 || !argHex(args,"stream_id",stream) || stream<=32 ||
        (!q.empty273 && (!argHex(args,"witness",witness) || witness<=32)) ||
        note==stream || note==witness || stream==witness)
        return "existing_part_note_stream_and_change_required";
    e.part=static_cast<uintptr_t>(part); e.root=static_cast<uintptr_t>(root);
    q.note=static_cast<uintptr_t>(note); q.stream=static_cast<uintptr_t>(stream);
    q.witness=static_cast<uintptr_t>(witness);
    const char* s=nullptr; size_t n=0; int seen=0; long long param=0;
    if (!wc::sectionValue(args,"parameter",s,n,seen) || seen!=1 ||
        !wc::parseInt(s,n,0,UINT32_MAX,param)) return "invalid_expression_parameter";
    q.parameter=static_cast<uint32_t>(param);
    if (!wc::sectionValue(args,"expected_value",s,n,seen) || seen!=1 ||
        (q.empty273 ? !(n==1 && *s=='-') : (!bits(s,n,q.expected) || !ne269::unit(q.expected))))
        return "invalid_expression_expected_value";
    if (const auto* issue=parseList(args,true)) return issue;
    if (const auto* issue=parseList(args,false)) return issue;
    q.target=q.parameter;
    if (wc::sectionValue(args,"new_parameter",s,n,seen)) {
        if (q.empty273 || !wc::parseInt(s,n,0,UINT32_MAX,param) || !q.na || q.nd ||
            static_cast<uint32_t>(param)==q.parameter)
            return "expression_missing_parameter_needs_new_type_and_add_only";
        q.target=static_cast<uint32_t>(param); q.missing=true;
        for (size_t i=1;i<q.na;++i)
            if (!(adds[i].tick>adds[i-1].tick)) return "new_parameter_ticks_must_increase";
    } else if (seen) return "duplicate_new_parameter";
    if (q.empty273) {
        if (!q.na || q.nd) return "empty_expression_stream_needs_add_only";
        if (const auto* why=order273()) return why;
    } else if (q.missing) for (size_t i=0;i<q.na;++i) adds[i].parameter=q.target;
    e.count=q.na+q.nd;
    return e.count ? nullptr : "expression_collection_is_empty";
}
} // namespace ne270

// One fresh capture of each expressed note, including the typed P252 form.
// The existing reader validates both link directions and the real owners.
// Compare stable parent IDs, not ordinals shifted by the insertion/removal.
namespace ne270 {
using mr::expr::Point;
using mr::expr::Kind;
struct Detail {
    uintptr_t owner=0,children=0;
    wc::Fnv payload;
};
struct Frame {
    mr::expr::Census tree;
    host16_rows::Table<Detail> detail;
    host16_rows::IdIndex notes;
    wc::Fnv peers;
    unsigned first=0,end=0,partial=0,direct=0;
    uintptr_t top=0,nested=0;
    int stream=-1;
    bool projected=false,ready=false;
    void restart() {
        tree.restart(); detail.restart(); notes.clear(); peers={};
        first=end=partial=direct=0; top=nested=0; stream=-1; projected=ready=false;
    }
    int at(uintptr_t id) const { return id>32 ? tree.ids.at(id-32) : -1; }
    uintptr_t parent(unsigned j) const {
        const int p=tree.points[j].parent;
        return p<0 ? 0 : tree.points[p].event;
    }
    bool leaf(int j,const Add* adding=nullptr) const {
        if (j<0 || static_cast<unsigned>(j)<first || static_cast<unsigned>(j)>=end) return false;
        const auto& p=tree.points[j];
        return p.kind==Kind::Change && p.parent==stream && p.note==q.note &&
               p.param==(adding ? adding->parameter : q.parameter) && detail[j].owner==nested && !detail[j].children &&
               std::isfinite(p.native) && ne269::unit(p.value);
    }
};
static Frame original,observed;
static ne201::Path witness;
static bool tiedDeletion=false;
static bool fail(const char*& why,const char* message) { why=message; return false; }

// Keep the complete payload observed by mr::expr::payload, including channel,
// attribute identity/content and curve bits. Links are checked by the common
// walk and compared as the ordered sequence of surviving child identities.
struct Trace : mr::expr::Native {
    using Base=mr::expr::Native;
    Frame* f=nullptr;
    mutable Detail* dest=nullptr;
    mutable uintptr_t main=0,owner=0;
    mutable bool memory=false;
    explicit Trace(Frame& frame):f(&frame) {}
    explicit Trace(Detail& detail):dest(&detail) {}
    template<class T> bool field(uintptr_t p,uint32_t off,T& v) const {
        if (!Base::field(p,off,v)) return false;
        if constexpr (std::is_same<T,uintptr_t>::value) {
            if (off==mr::kOwner) owner=v;
        }
        if constexpr (std::is_same<T,uint32_t>::value) {
            if (off==mr::kEvFlags) {
                main=p;
                if (f) {
                    const unsigned n=f->tree.count;
                    if (!n || f->tree.points[n-1].event!=p+32) return false;
                    if (!f->detail.room(n)) { memory=true; return false; }
                    dest=&f->detail[n-1];
                }
                if (!dest) return false;
                *dest=Detail{}; dest->owner=owner;
            }
        }
        if (p==main && dest) {
            dest->payload.add(off); dest->payload.add(v);
            if constexpr (std::is_same<T,uintptr_t>::value) {
                if (off==mr::kNoteExpression || off==mr::kEvNorm) dest->children=v;
            }
        }
        return true;
    }
    const char* attrs(uintptr_t p,uint64_t& h) const {
        const auto* why=Base::attrs(p,h);
        if (!why && dest) dest->payload.add(h);
        return why;
    }
    void curve(const wc::Curve& c) const {
        if (dest) { dest->payload.add(c.shape); dest->payload.bytes(c.xyw,sizeof(c.xyw)); }
    }
    const char* controller(uintptr_t p,uintptr_t& o,wc::Curve& c) const {
        const auto* why=Base::controller(p,o,c);
        if (!why && dest) { dest->payload.add(o); curve(c); }
        return why;
    }
    const char* shape(uintptr_t p,wc::Curve& c) const {
        const auto* why=Base::shape(p,c);
        if (!why) curve(c);
        return why;
    }
};

static bool collect(const PartFrame& pf,mr::Rows& rows,Frame& out,bool after,const char*& why) {
    out.restart(); why=nullptr;
    if (!pf.ok || !pf.data || pf.count>rows.size()) return fail(why,"expression_part_unreadable");
    auto& all=out.tree;
    const mr::expr::Native native{};
    for (unsigned i=0;i<pf.count;++i) {
        const auto& r=rows[i];
        if (r.kind!=mr::mt::Note || (!r.expression && !r.expressionOwner)) continue;
        if (!r.at || r.at>UINTPTR_MAX-32 || r.id!=r.at+32 || !out.notes.add(r.id,i))
            return fail(why,"expression_note_index_unverified");
        const bool selected=r.id==q.note;
        uintptr_t owner=0,top=0;
        const bool complete=native.field(r.at,mr::kOwner,owner) &&
                            native.field(r.at,mr::kNoteExpression,top);
        if (complete && (owner!=pf.data || top!=r.expressionOwner))
            return fail(why,"expression_note_owner_changed");
        out.peers.add(r.id); out.peers.add(r.expression); out.peers.add(r.expressionOwner);
        out.peers.add(complete); out.peers.add(owner); out.peers.add(top);
        if (!complete || !r.expression || !top) {
            if (selected) return fail(why,"expression_selected_note_contents_unreadable");
            ++out.partial; mr::expr::addToken(out.peers,r.nested); continue;
        }
        all.project252=ne201::candidate253(r);
        const unsigned first=all.count;
        Trace trace(out);
        const auto raw=selected ? mr::expr::capture(trace,top,&all,r.id) :
                                  mr::expr::capture(native,top,&all,r.id);
        if (trace.memory) return fail(why,host16_rows::kNoMemory);
        const auto snap=all.present(raw);
        if (!mr::expr::same(r.nested,raw)) return fail(why,"expression_tree_changed_during_read");
        if (all.why && (!snap.why || strcmp(all.why,snap.why))) return fail(why,all.why);
        const unsigned indexed=all.count-first;
        if (indexed!=snap.nodes && !(snap.why && indexed==snap.nodes+1u))
            return fail(why,"expression_point_index_incomplete");
        if (!selected) {
            out.peers.add(indexed); mr::expr::addToken(out.peers,snap);
            if (snap.why || !snap.complete) ++out.partial;
            all.why=nullptr;
            continue;
        }
        if (!snap.complete || snap.why || all.why)
            return fail(why,snap.why ? snap.why : "expression_selected_note_incomplete");
        out.first=first; out.end=all.count; out.top=top;
        out.projected=raw.projection252<all.projectedCount;
        out.stream=out.at(q.stream);
        if (out.stream<0 || static_cast<unsigned>(out.stream)<first ||
            static_cast<unsigned>(out.stream)>=out.end || out.detail.size()<out.end)
            return fail(why,"expression_existing_stream_not_found");
        const auto& stream=all.points[out.stream];
        const auto& meta=out.detail[out.stream];
        if (stream.kind!=Kind::Stream || stream.note!=q.note || stream.parent!=-1 ||
            meta.owner!=top || !meta.children || meta.children==top ||
            (out.projected && (!snap.provider252Seen || !snap.nxp252Seen ||
            !native.is(meta.children,0,mr::expr::nxpVt252,mr::expr::nxp252))))
            return fail(why,"expression_stream_owner_unverified");
        out.nested=meta.children;
        if (after && (out.top!=original.top || out.nested!=original.nested || out.projected!=original.projected))
            return fail(why,"expression_existing_stream_identity_changed");
        for (unsigned j=out.first;j<out.end;++j) if (all.points[j].parent==out.stream) ++out.direct;
    }
    if (out.stream<0 || !out.nested) return fail(why,"existing_note_expression_stream_required");
    if (out.projected && all.points[out.stream].streamDirect273!=out.direct)
        return fail(why,"expression_selected_stream_list_ownership_or_count_unverified");
    out.ready=true;
    return true;
}
static bool capture(const PartFrame& pf,mr::Rows& rows,Frame& out,bool after,const char*& why) {
    bool ok=false;
    auto body=[&] { NativeRegionCacheScope regions; ok=collect(pf,rows,out,after,why); };
    if (!H16_GUARD(body,"host16_expression_collection_capture")) {
        out.ready=false;
        return fail(why,"read_chain_guarded_read_fault");
    }
    return ok;
}
static ne201::Path leafAt(const Frame& f,int index) {
    ne201::Path p{};
    if (!f.leaf(index)) return p;
    const auto& leaf=f.tree.points[index];
    p.note=leaf.note; p.stream=q.stream; p.point=leaf.event;
    p.top=f.top; p.nested=f.nested; p.parameter=leaf.param;
    p.value=leaf.value; p.position=leaf.native;
    p.flags214=leaf.flags; p.word214=leaf.word; p.projected253=f.projected; p.selected=true;
    return p;
}
static bool prepare(const PartFrame& pf,mr::Rows& rows,const char*& why) {
    witness={}; tiedDeletion=false;
    if (!capture(pf,rows,original,false,why)) return false;
    if (q.empty273) {
        if (!original.projected || original.end-original.first!=1 || original.direct ||
            original.tree.points[original.stream].streamDirect273!=0)
            return fail(why,"expression_existing_verified_empty_stream_required");
        return true;
    }
    witness=leafAt(original,original.at(q.witness));
    if (!witness.selected || !ne269::sameValue(witness.value,q.expected))
        return fail(why,"expression_stream_witness_or_expected_value_changed");
    if (q.missing) for (unsigned j=original.first;j<original.end;++j) {
        const auto& p=original.tree.points[j];
        if (p.kind==Kind::Change && p.param==q.target)
            return fail(why,"expression_new_parameter_already_exists_on_note");
    }
    static host16_rows::IdIndex times; times.clear();
    for (size_t i=0;i<q.nd;++i) {
        const auto& d=dels[i];
        const auto p=leafAt(original,original.at(d.id));
        if (!p.selected || !ne269::sameValue(p.position,d.native) || !ne269::sameValue(p.value,d.value))
            return fail(why,"expression_delete_identity_owner_parameter_time_or_value_changed");
        uint64_t key=0; if (d.native!=0) memcpy(&key,&d.native,sizeof(key));
        if (times.at(key+1)<0 && !times.add(key+1,static_cast<unsigned>(i))) return fail(why,host16_rows::kNoMemory);
    }
    if (q.nd) for (unsigned i=original.first;i<original.end;++i) {
        const auto& p=original.tree.points[i];
        if (p.parent!=original.stream || removed.at(p.event)>=0) continue;
        uint64_t key=0; if (p.native!=0) memcpy(&key,&p.native,sizeof(key));
        if (times.at(key+1)>=0) { tiedDeletion=true; break; }
    }
    return true;
}
static bool sameStream(const Frame& a,const Frame& b) {
    return a.ready && b.ready && a.top==b.top && a.nested==b.nested && a.projected==b.projected;
}
static bool preserved(const Frame& a,const Frame& b,bool except) {
    if (!sameStream(a,b) || a.partial!=b.partial || a.peers.h!=b.peers.h) return false;
    unsigned x=a.first,y=b.first;
    while (true) {
        if (except) {
            while (x<a.end && removed.at(a.tree.points[x].event)>=0) ++x;
            while (y<b.end && created.at(b.tree.points[y].event)>=0) ++y;
        }
        if (x==a.end || y==b.end) return x==a.end && y==b.end;
        const auto& p=a.tree.points[x]; const auto& r=b.tree.points[y];
        const auto& s=a.detail[x]; const auto& t=b.detail[y];
        if (p.event!=r.event || p.kind!=r.kind || p.note!=r.note || a.parent(x)!=b.parent(y) ||
            s.owner!=t.owner || s.children!=t.children || s.payload.h!=t.payload.h) return false;
        ++x; ++y;
    }
}
static bool exactAddition(const Add& a,const Frame& f) {
    const int i=f.at(a.id);
    if (!a.planned || !a.id || !f.leaf(i,&a)) return false;
    const auto& p=f.tree.points[i];
    return original.at(a.id)<0 && ne269::sameValue(a.value,p.value) &&
           ne269::sameValue(a.native,p.native) && a.payload==f.detail[i].payload.h;
}
static bool targets(const Frame& f,size_t& changed) {
    changed=0;
    if (!sameStream(original,f)) return false;
    bool verified=true;
    for (size_t i=0;i<q.nd;++i) {
        if (f.at(dels[i].id)<0) ++changed;
        else verified=false;
    }
    for (size_t i=0;i<q.na;++i) {
        const auto& a=adds[i];
        if (a.id && f.leaf(f.at(a.id),&a)) ++changed;
        if (!exactAddition(a,f)) verified=false;
    }
    return verified && changed==q.na+q.nd;
}
} // namespace ne270

// Under the same mode-0 PProjectEdit as the MIDI writer. No direct mutation
// of the attached list, aggregate, command, event fields, or history.
namespace ne270 {
struct Seen {
    bool queue=false, preflight=false;
    int32_t commands=-1;
    unsigned made=0, removedCalls=0, addedCalls=0;
};
static Seen evidence;
static bool pinned(const ne201::Path& p) {
    return p.selected && ne269::views(p) && wgate(p.point,"d.ne.setStart",false);
}
static bool gateAdd(const ne201::Path& p) {
    // Before requesting any new object prove on the same attached class that
    // @64 has the already registered shared MIDI Release. No inferred target.
    const auto view=p.point+0x78;
    return wtarget(p.point+0x20,"d.ne.typedRelease") &&
           wtarget(view,"d.ne.setParam") && wtarget(view,"d.ne.getParam") &&
           wtarget(view,"d.ne.setValue") && wtarget(view,"d.ne.getValue") &&
           wtarget(p.point,"d.ne.setStart") && midiFixed("fac.noteChange");
}
// There is no old leaf on an empty stream. Use only the registered
// image-table report path here. No address from this check can be called.
// enqueueNew() and drop() use wtarget on the actual fresh object as usual.
static bool classSlot273(const char* id,unsigned offset,unsigned slot) {
    const auto* t=wentry(id);
    if (!t || strcmp(t->rttiClass,".?AVMNoteChangeEvent@Steinberg@@") ||
        t->thisOffset!=offset || t->slot!=slot || !t->vtableRva) return false;
    ++gateLog.checked;
    const auto g=cg::check(state.report.image,state.base,0,t,true,Reader{},state.base+t->vtableRva);
    if (!g.ok && !gateLog.id) {
        gateLog.id=id; gateLog.why=g.why; gateLog.object=0;
        if (g.seen.rttiOk) memcpy(gateLog.rtti,g.seen.rtti,sizeof(gateLog.rtti));
    }
    return g.ok;
}
static bool gateRelease273() { return classSlot273("d.ne.typedRelease",64,2); }
static bool gateDetached273() {
    return gateRelease273() && classSlot273("d.ne.setParam",152,3) &&
           classSlot273("d.ne.getParam",152,4) && classSlot273("d.ne.getValue",152,5) &&
           classSlot273("d.ne.setValue",152,6) && classSlot273("d.ne.setStart",32,21) &&
           midiFixed("fac.noteChange");
}
static bool emptyAttached273(const PartFrame& pf) {
    if (!q.empty273 || !original.ready || !original.projected || original.direct || original.stream<0 ||
        !original.top || !original.nested || q.note<=32 || q.stream<=32 ||
        original.tree.points[original.stream].event!=q.stream ||
        original.tree.points[original.stream].note!=q.note ||
        original.tree.points[original.stream].streamDirect273!=0) return false;
    const auto note=q.note-32, stream=q.stream-32;
    uintptr_t x=0;
    const mr::expr::Native native{};
    return ne269::linked(note,pf.data) &&
           native.field(note,mr::kNoteExpression,x) && x==original.top &&
           native.is(original.top,0,mr::expr::providerVt252,mr::expr::provider252) &&
           ne269::linked(stream,original.top) &&
           mr::expr::classify(native,stream)==Kind::Stream &&
           native.field(stream,0x68,x) && x==original.nested &&
           native.is(original.nested,0,mr::expr::nxpVt252,mr::expr::nxp252) &&
           native.field(original.nested,mr::kListFirst,x) && !x &&
           native.field(original.nested,mr::kListLast,x) && !x;
}
struct Hold {
    const MidiBoundary& b;
    ProofRef note{ProbeKind::Context},stream{ProbeKind::Context};
    bool current() const {
        if (!b.current()) return false;
        if (!(q.empty273 ? emptyAttached273(b.part) : ne269::attached(witness,b.part)) ||
            (note.held && !ne201::bound(note.p,q.note,original.top)) ||
            (stream.held && !ne201::bound(stream.p,q.stream,original.nested)))
            return b.refuse("expression_existing_stream_or_context_changed");
        return true;
    }
    bool existing(uintptr_t generic) const {
        return original.at(generic)>=0 || original.notes.at(generic)>=0;
    }
    bool canCreate() const {
        return current() && (q.empty273 ? gateRelease273() : wtarget(witness.point+0x20,"d.ne.typedRelease")!=0);
    }
    bool fresh(uintptr_t primary) const {
        if (!current()) return false;
        if (setter_guard::allowed(primary,stream.p,0,{primary,b.aggregate}) &&
            mr::expr::classify(mr::expr::Native{},primary)==Kind::Change) return true;
        return b.refuse("expression_new_change_no_longer_detached");
    }
};
// Host converters operate on the primary of each held context. Go from real
// project ticks to seconds with the Part, into the stream with its own mapping,
// and back to project ticks. Never use the note-on or a fixed BPM as origin.
template<class Held,class Mapping>
static bool coordinates(const Held& h,Add* points,size_t n,const ne201::Path* known,
                        bool increasing,size_t offset,Mapping& part,Mapping& inner) {
    const auto& pf=h.b.part;
    if (known) {
        const auto oldSec=inner.seconds(known->position);
        if (!h.current() || !std::isfinite(oldSec)) return h.b.refuse("expression_time_witness_unreadable");
        const auto oldLocal=inner.native(oldSec);
        if (!h.current() || !std::isfinite(oldLocal) || std::fabs(oldLocal-known->position)>wc::kTickNoise)
            return h.b.refuse("expression_stream_time_witness_did_not_round_trip");
    }
    for (size_t i=0;i<n;++i) {
        auto& a=points[i];
        run.insideRow=true; run.failedRow=static_cast<unsigned>(offset+i);
        const double local=a.tick-pf.origin;
        if (!std::isfinite(local)) return h.b.refuse("expression_requested_time_not_representable");
        a.sec=pf.clock.periodic ? tbr::toSeconds(a.tick) : part.seconds(local);
        if (!h.current() || !std::isfinite(a.sec)) return h.b.refuse("expression_project_seconds_unavailable");
        a.native=inner.native(a.sec);
        if (!h.current() || !std::isfinite(a.native)) return h.b.refuse("expression_stream_coordinate_unavailable");
        const double accepted=inner.seconds(a.native);
        if (!h.current() || !std::isfinite(accepted)) return h.b.refuse("expression_stream_seconds_unavailable");
        a.actualTick=pf.clock.periodic ? tbr::toTick(accepted) : pf.origin+part.native(accepted);
        if (!h.current() || !std::isfinite(a.actualTick) || std::fabs(a.actualTick-a.tick)>wc::kTickNoise)
            return h.b.refuse("expression_tick_round_trip_failed");
        if (increasing && i && !(a.native>points[i-1].native))
            return h.b.refuse("expression_new_parameter_canonical_time_collision");
        run.insideRow=false;
    }
    return true;
}
template<class Held>
static bool mapTimes(const Held& h,Add* points,size_t n,const ne201::Path* known,
                     bool increasing,size_t offset) {
    if (!n) return true;
    const auto& pf=h.b.part;
    if (!h.current()) return false;
    if (pf.clock.why || h.b.context<0xe0 || h.stream.p<0xe0 ||
        (pf.clock.periodic && !tbr::tempo.secondsOk))
        return h.b.refuse("expression_project_time_mapping_unavailable");
    midi_time::Map part,inner;
    part.context=reinterpret_cast<void*>(h.b.context-0xe0);
    inner.context=reinterpret_cast<void*>(h.stream.p-0xe0);
    inner.toNative=part.toNative=midi_time::gate("g.time.toNative");
    inner.toSeconds=part.toSeconds=midi_time::gate("g.time.toSeconds");
    if (!inner.toNative || !inner.toSeconds) return h.b.refuse("expression_time_converters_unavailable");
    return coordinates(h,points,n,known,increasing,offset,part,inner);
}
static void drop(uintptr_t main) {
    const auto t=setter_guard::detached(main) ? wtarget(main+0x40,"d.ne.typedRelease") : 0;
    if (!t) {
        ++run.ledger.unreleasable; run.ledger.unreleasableWhy="expression_detached_release_not_verified";
        return;
    }
    wcall(); ++run.calls;
    reinterpret_cast<ReleaseFn>(callAddress(t))(reinterpret_cast<void*>(main+0x40));
    ++run.ledger.eventsReleased;
}
static bool detachedPayload(uintptr_t main,Add& a,uint32_t target,bool compare) {
    if (mr::expr::classify(mr::expr::Native{},main)!=Kind::Change) return false;
    Detail info; Trace trace(info); Point got;
    uintptr_t nested=0; wc::Fnv raw;
    if (mr::expr::payload(trace,main,Kind::Change,raw,nested,&got) || nested ||
        got.param!=target || !ne269::sameValue(got.native,a.native) ||
        !ne269::sameValue(got.value,a.value)) return false;
    if (compare) return a.planned && a.payload==info.payload.h;
    a.payload=info.payload.h;
    return true;
}
template<class Held>
static bool enqueueNew(const Held& h,Add& a,uint32_t target,unsigned index,host16_rows::IdIndex& newIds) {
    const auto& b=h.b;
    if (!h.canCreate())
        return b.refuse("expression_detached_release_not_verified");
    const auto make=midiFixed("fac.noteChange");
    if (!make) return b.refuse("expression_factory_unavailable");
    ++evidence.made; wcall(); ++run.calls;
    const auto main=reinterpret_cast<uintptr_t (*)()>(callAddress(make))();
    if (!main) return b.refuse("expression_factory_returned_null");
    ++run.ledger.eventsObtained;
    if (main>UINTPTR_MAX-168 || main==b.part.partEvent || !setter_guard::detached(main) ||
        mr::expr::classify(mr::expr::Native{},main)!=Kind::Change ||
        h.existing(main+32) || newIds.at(main+32)>=0 ||
        !wtarget(main+0x40,"d.ne.typedRelease")) {
        ++run.ledger.unreleasable; run.ledger.unreleasableWhy="expression_factory_identity_or_ownership_not_verified";
        return b.refuse("expression_factory_did_not_return_unique_detached_change");
    }
    const uintptr_t view=main+0x98,generic=main+32;
    auto initialize=[&]() {
        if (!newIds.add(generic,index)) return b.refuse(host16_rows::kNoMemory);
        a.id=generic;
        if (!h.fresh(main)) return false;
        const auto parameter=wtarget(view,"d.ne.setParam");
        if (!parameter) return b.refuse("expression_parameter_initializer_not_verified");
        using Param=int32_t(*)(void*,uint32_t);
        using Value=int32_t(*)(void*,double,void*,void*);
        wcall(); ++run.calls;
        run.lastResult=reinterpret_cast<Param>(callAddress(parameter))(reinterpret_cast<void*>(view),target);
        if (run.lastResult) return b.refuse("expression_parameter_initializer_rejected");
        if (!h.fresh(main)) return false;
        const auto setter=wtarget(view,"d.ne.setValue");
        if (!setter) return b.refuse("expression_value_initializer_not_verified");
        wcall(); ++run.calls;
        run.lastResult=reinterpret_cast<Value>(callAddress(setter))(reinterpret_cast<void*>(view),a.value,nullptr,nullptr);
        if (run.lastResult) return b.refuse("expression_value_initializer_rejected");
        if (!h.fresh(main) || !callTime(generic,"d.ne.setStart",reinterpret_cast<void*>(h.stream.p),
                                      a.sec,nullptr,{main,b.aggregate}) || !h.fresh(main)) return false;
        const auto getParam=wtarget(view,"d.ne.getParam");
        if (!getParam) return b.refuse("expression_parameter_getter_not_verified");
        wcall(); ++run.calls;
        const auto actual=reinterpret_cast<uint32_t(*)(void*)>(callAddress(getParam))(reinterpret_cast<void*>(view));
        if (actual!=target) return b.refuse("expression_new_change_parameter_mismatch");
        if (!h.fresh(main)) return false;
        const auto getValue=wtarget(view,"d.ne.getValue");
        if (!getValue) return b.refuse("expression_value_getter_not_verified");
        wcall(); ++run.calls;
        const auto actualValue=reinterpret_cast<double(*)(void*)>(callAddress(getValue))(reinterpret_cast<void*>(view));
        if (!ne269::sameValue(actualValue,a.value) || !h.fresh(main) || !detachedPayload(main,a,target,false))
            return b.refuse("expression_new_change_time_or_payload_mismatch");
        const auto enqueue=wtarget(b.aggregate,"w.agg.add");
        if (!enqueue || !h.fresh(main)) return b.refuse("expression_add_target_changed");
        // The typed pointer at +152 is D156's input to Add. The single
        // retained constructor reference transfers only when Add succeeds.
        ++evidence.addedCalls; wcall(); ++run.calls;
        run.lastResult=reinterpret_cast<AddRemoveFn>(callAddress(enqueue))(reinterpret_cast<void*>(b.aggregate),
                     reinterpret_cast<void*>(h.stream.p),reinterpret_cast<void*>(view));
        if (run.lastResult) return b.refuse("expression_host_add_rejected");
        ++run.ledger.eventsAdded; a.planned=true;
        return true;
    };
    if (!initialize()) { drop(main); return false; }
    return h.current();
}
static bool erase(const Hold& h,const Remove& d) {
    const auto p=leafAt(original,original.at(d.id));
    if (!h.current() || !ne269::attached(p,h.b.part) || !pinned(p) ||
        !ne269::sameValue(p.position,d.native) || !ne269::sameValue(p.value,d.value))
        return h.b.refuse("expression_delete_target_changed");
    const auto t=wtarget(h.b.aggregate,"w.agg.remove");
    if (!t) return h.b.refuse("expression_remove_target_changed");
    ++evidence.removedCalls; wcall(); ++run.calls;
    run.lastResult=reinterpret_cast<AddRemoveFn>(callAddress(t))(reinterpret_cast<void*>(h.b.aggregate),
                   reinterpret_cast<void*>(h.stream.p),reinterpret_cast<void*>(d.id));
    if (run.lastResult) return h.b.refuse("expression_host_remove_rejected");
    return h.current();
}
// D156 p0_time_signature_operations.inc:319 and collection-plan.hpp, R12
// remove.cmdCtor and R20 vt_map, using both views and actual host owners.
template<class Boundary>
static bool plan(const Boundary& b,size_t count) {
    namespace m=host16_part_stretch;
    uintptr_t macro=0,x=0,node=0,tail=0,last=0;
    uint16_t policy=0; int32_t n=0;
    if (!b.current() || !rdv(b.aggregate+wf::kAggMacro,macro) || !macro ||
        !rdv(macro,x) || x!=state.base+m::kMacroVt ||
        !rdv(macro+0x10,x) || x!=state.base+m::kMacroVt16)
        return b.refuse("expression_collection_macro_missing");
    const auto list=macro+m::kMacroList;
    if (!rdv(list,x) || x!=state.base+m::kMacroListVt ||
        !rdv(list+m::kListCount,n) || !rdv(list+0x14,policy) ||
        !rdv(list+m::kListHead,node) || !rdv(list+m::kListTail,tail))
        return b.refuse("expression_collection_command_list_unreadable");
    evidence.commands=n;
    if (n<=0 || size_t(n)!=count || count!=q.nd+q.na || policy!=1)
        return b.refuse("expression_collection_command_count_or_policy_differs");
    for (size_t k=0;k<count;++k) {
        const bool remove=k<q.nd;
        const uintptr_t event=remove ? dels[k].id : adds[k-q.nd].id;
        const auto vt=state.base+(remove ? 0x446add8u : 0x4205cd8u);
        const auto vt16=state.base+(remove ? 0x446aee8u : 0x4205de8u);
        uintptr_t cmd=0,leaf=0,owner=0,back=0; uint16_t flags=0;
        run.insideRow=true; run.failedRow=static_cast<unsigned>(k);
        if (event<=32 || !node || !rdv(node+0x10,back) || back!=last ||
            !rdv(node+m::kNodeItem,cmd) || !cmd || !rdv(cmd,x) || x!=vt ||
            !rdv(cmd+0x10,x) || x!=vt16 || !rdv(cmd+0x20,flags) || flags!=1 ||
            !rdv(cmd+0x28,leaf) || leaf!=event-32 || !rdv(cmd+0x30,owner) || owner!=original.nested)
            return b.refuse("expression_collection_command_identity_or_owner_differs");
        if (remove) {
            const auto p=leafAt(original,original.at(event));
            if (!ne269::attached(p,b.part)) return b.refuse("expression_remove_event_changed_before_submit");
        } else {
            if (!rdv(leaf+mr::kOwner,x) || x || !rdv(leaf+mr::kPrev,x) || x ||
                !rdv(leaf+mr::kNext,x) || x || !detachedPayload(leaf,adds[k-q.nd],adds[k-q.nd].parameter,true))
                return b.refuse("expression_add_event_changed_before_submit");
        }
        last=node;
        if (!rdv(node+m::kNodeNext,node)) return b.refuse("expression_collection_command_next_unreadable");
        run.insideRow=false;
    }
    evidence.queue=!node && last==tail;
    return evidence.queue || b.refuse("expression_collection_command_tail_differs");
}
static bool stage(const MidiBoundary& b,size_t count,bool final) {
    if (final) {
        if (!plan(b,count)) return false;
        const char* why=nullptr;
        if (!capture(b.part,frameRows[0],observed,false,why) || !preserved(original,observed,false))
            return b.refuse(why ? why : "expression_collection_changed_during_staging");
        return b.current();
    }
    uintptr_t macro=1;
    if (!count || count!=q.nd+q.na || !rdv(b.aggregate+wf::kAggMacro,macro) || macro ||
        !original.ready || !(q.empty273 ? emptyAttached273(b.part) :
                             (ne269::attached(witness,b.part) && pinned(witness))))
        return b.refuse("expression_existing_witness_or_empty_aggregate_required");
    if (q.na && !(q.empty273 ? gateDetached273() : gateAdd(witness))) return b.refuse("expression_factory_or_typed_slots_not_verified");
    if ((q.na && !wtarget(b.aggregate,"w.agg.add")) || (q.nd && !wtarget(b.aggregate,"w.agg.remove")))
        return b.refuse("expression_native_add_or_remove_unavailable");
    evidence.preflight=true;
    ProofRef parent{ProbeKind::Context,b.context,true};
    Hold h{b};
    static CallObs o; rc::resetInPlace(o);
    auto send=[&] {
        if (!h.current() || !ne201::child(h.note,parent,q.note,parent.p,o) || !h.current() ||
            !ne201::child(h.stream,h.note,q.stream,parent.p,o) || !h.current() || !mapTimes(h,adds,q.na,q.empty273 ? nullptr : &witness,q.missing,q.nd)) return false;
        if (q.empty273) for (size_t i=0;i<q.na;++i) {
            const auto prior=adds[i].previous273;
            if (prior<i && !(adds[i].native>adds[prior].native)) {
                run.failedRow=static_cast<unsigned>(i); run.insideRow=true;
                return b.refuse("expression_new_parameter_canonical_time_collision");
            }
        }
        for (size_t k=0;k<count;++k) {
            run.failedRow=static_cast<unsigned>(k); run.insideRow=true;
            if (k<q.nd) {
                if (!erase(h,dels[k])) return false;
            } else if (!enqueueNew(h,adds[k-q.nd],adds[k-q.nd].parameter,static_cast<unsigned>(k-q.nd),created)) return false;
            ++run.rowsStaged; run.insideRow=false;
        }
        return true;
    };
    const bool ok=send();
    dropProbe(h.stream,o); dropProbe(h.note,o);
    run.calls+=o.started;
    if (!ok || run.why || o.nRelease!=2) {
        if (!run.why) run.why="expression_existing_stream_context_not_verified_or_unbalanced";
        return false;
    }
    return b.current();
}
} // namespace ne270

namespace ne270 {
static void emitChanges(FILE* f) {
    fputs(",\"added\":[",f);
    bool comma=false;
    for (size_t i=0;i<q.na;++i) {
        const auto& a=adds[i];
        const int j=observed.at(a.id);
        if (!a.id || !observed.leaf(j,&a)) continue;
        const auto& p=observed.tree.points[j];
        if (comma) fputc(',',f);
        comma=true;
        fprintf(f,"{\"note_id\":\"%llx\",\"event_id\":\"%llx\",\"stream_id\":\"%llx\","
                  "\"parameter_id\":%u,\"normalized_value\":%.17g,\"stored_native_position\":%.17g,"
                  "\"requested_project_tick\":%.17g,\"project_tick_from_stream_mapping\":%.17g,"
                  "\"request_index\":%zu,\"exact_match\":%s}",
                static_cast<unsigned long long>(p.note),static_cast<unsigned long long>(p.event),
                static_cast<unsigned long long>(q.stream),p.param,p.value,p.native,a.tick,a.actualTick,
                i,jb(exactAddition(a,observed)));
    }
    fputs("],\"deleted\":[",f); comma=false;
    for (size_t i=0;i<q.nd;++i) if (observed.at(dels[i].id)<0) {
        if (comma) fputc(',',f);
        comma=true;
        fprintf(f,"\"%llx\"",static_cast<unsigned long long>(dels[i].id));
    }
    fputc(']',f);
}
static void report(FILE* f,const EditReq& e,const History& old,const wchar_t* label,
                   bool wasRecording,unsigned long long callsBefore) {
    static Registry live;
    static History h;
    const char* why=nullptr;
    const bool project=!state.hostFault && guardedRegistry(live) && live.activeRoot==e.root;
    const bool history=project && guardedHistory(h,e.root);
    const bool oneStep=history && oneNewStep(old,h);
    const bool owned=oneStep && fullLabel(h.top) && sameLabel(h.top,label);
    const bool inTake=history && wasRecording && h.busy;
    const bool read=project && guardedPart(frames[1],frameRows[1],e.part,live,true,true) &&
                    frames[0].data==frames[1].data &&
                    capture(frames[1],frameRows[1],observed,true,why) && sameStream(original,observed);
    size_t changedCount=0;
    const bool changed=read && targets(observed,changedCount);
    const bool surrounding=read && ne269::surrounding(frames[0],frames[1]);
    const bool except=surrounding && preserved(original,observed,true);
    const bool same=surrounding && preserved(original,observed,false);
    const bool accepted=run.submitted && changed && (owned || inTake);
    const bool intact=!run.submitted && same && history && old.token==h.token;
    if (accepted && owned && except && !inTake) noteOwned(h);
    if (run.submitted) {
        ++ws.editsSubmitted;
        fold16::confirmSubmit222(old,h,label,accepted && owned && except && !inTake);
    }
    wuse();
    fprintf(f,"\"ok\":%s,\"submitted\":%s,\"executed\":%s,\"project_touched\":%s,"
              "\"part_ref\":\"%llx\",\"project_root\":\"%llx\",\"effect_verified\":%s,"
              "\"history_ownership\":%s,\"history_entry_is_ours\":%s,\"one_host_undo_step\":%s,"
              "\"expression_before_after_match_except_collection\":%s,\"changed_count\":",
            jb(accepted),jb(run.submitted),jb(run.submitted),run.submitted?"true":intact?"false":"null",
            static_cast<unsigned long long>(e.part),static_cast<unsigned long long>(e.root),
            jb(changed && run.submitted),jb(owned),jb(owned),jb(oneStep),read?jb(except):"null");
    if (read) {
        fprintf(f,"%zu,\"other_expression_notes_incomplete\":%u",changedCount,observed.partial);
        emitChanges(f);
    } else fputs("null,\"added\":null,\"deleted\":null",f);
    if (inTake && run.submitted) takeReply(f,changed,same);
    if (tiedDeletion) fputs(",\"delete_order\":{\"route\":\"native_remove\","
                           "\"undo_order_guaranteed\":false,"
                           "\"reason\":\"native_remove_does_not_prove_same_tick_undo_order\"}",f);
    if (read && !except && !same) {
        fputs(",\"other_changes\":",f);
        js(f,surrounding?"expression_survivor_or_other_note_changed":"other_midi_content_changed");
    }
    if (!accepted) {
        fputs(",\"error\":",f);
        js(f,run.why?run.why:why?why:!read?"expression_collection_after_not_read":
             !changed?"expression_collection_result_did_not_match":"expression_history_owner_unconfirmed");
        if (run.insideRow) fprintf(f,",\"failed_row\":%u,\"failed_action\":\"%s\",\"failed_action_index\":%zu",
                run.failedRow,run.failedRow<q.nd?"delete":"add",
                run.failedRow<q.nd?size_t(run.failedRow):size_t(run.failedRow)-q.nd);
        if (intact) fputs(",\"nothing_reached_the_history\":true,\"outcome\":\"not_submitted\"",f);
        else fputs(",\"result_unknown\":true,\"automatic_retry_allowed\":false",f);
    }
    fprintf(f,",\"expression_commands\":{\"preflight\":%s,\"factory_calls\":%u,"
              "\"remove_calls\":%u,\"add_calls\":%u,\"count\":%d,\"matched\":%s},"
              "\"host_calls_this_request\":%llu,\"aggregate_released\":%s,",
              jb(evidence.preflight),evidence.made,evidence.removedCalls,evidence.addedCalls,
              evidence.commands,jb(evidence.queue),state.hostCalls-callsBefore,jb(run.released));
    emitLedger(f); fputc(',',f); emitLevelMembers(f); fputc('}',f);
}
static void apply(FILE* f,const char* op) {
    if (!editsConfirmed()) return refuseWrite(f,host16_write_confirm::kEditUnconfirmedReason);
    if (!needLevel(f,4)) return;
    static EditReq e;
    if (const char* why=parse(argsOf(op),e)) return refuseWrite(f,why);
    if (const char* why=hostCallRefusal()) return refuseWrite(f,why);
    gateLogReset();
    static Registry g; static History h; static TransportMemory t;
    if (!guardedRegistry(g) || g.activeRoot!=e.root) return refuseWrite(f,"expected_root_is_not_the_active_project");
    if (!guardedTransportMemory(t,e.root)) return refuseWrite(f,"transport_memory_unavailable");
    tbr::resetTimeBase();
    for (auto& rows:frameRows) rows.restart();
    mr::midiRows().restart(); mr::restartCohorts();
    if (!guardedPart(frames[0],frameRows[0],e.part,g,true,true)) return refuseWrite(f,frames[0].error);
    if (!guardedHistory(h,e.root) || !h.countsComplete) return wbusy(f,"project_history_unavailable");
    if (const char* busy=userBusy(&t,&h,Take::Serve)) return wbusy(f,busy);
    if (const char* gate=editGateRefusal()) return refuseWrite(f,gate,gateResolver(gate));
    const char* issue=nullptr;
    if (!prepare(frames[0],frameRows[0],issue))
        return refuseWrite(f,issue ? issue : "expression_stream_or_change_not_found");
    if (ws.receiptSerial==~0ull) return refuseWrite(f,"receipt_serial_exhausted");
    e.expectedHistory=h.token;
    e.expectedPart=frames[0].token;
    // The list may have acquired new shared peers. The aggregate is bound
    // to this exact Part and owner data, as in follow-the-current-links.
    e.expectedTarget=mr::targetToken(frames[0].binding,frames[0].clock,frames[0].content);
    evidence={};
    wchar_t label[96]={};
    wc::label(label,96,GetCurrentProcessId(),++ws.receiptSerial,e.count);
    const auto callsBefore=state.hostCalls;
    auto body=[&] {
        NativeRegionCacheScope regions;
        stageAndSubmit(e,frames[0],label,e.root,false,false,t,&h,stage);
    };
    if (!H16_GUARD(body,"host16_note_expression_collection")) {
        state.hostFault=true; latch("w4_expression","read_chain_guarded_fault_during_host_call"); wdrop("host_fault");
        fprintf(f,"\"ok\":false,\"error\":\"read_chain_guarded_fault_during_host_call\",\"submitted\":%s,"
                  "\"result_unknown\":true,\"automatic_retry_allowed\":false,\"project_touched\":null,",jb(run.submitted));
        emitLedger(f); fputc('}',f); return;
    }
    if (!run.ledger.balanced()) keptObject("w4_expression","edit_object_ledger_unbalanced");
    report(f,e,h,label,t.recording.value,callsBefore);
}
} // namespace ne270
