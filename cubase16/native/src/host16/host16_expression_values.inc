// Note Expression. As for D156 the operation is a batch over existing
// points. Resolve by the owning note, the leaf and parameter, never by row
// number. A Part may have acquired different shared copies since the read.
namespace ne269 {
struct Item { uintptr_t note=0, point=0; uint32_t parameter=0; double expected=0, value=0; };
static host16_rows::Table<Item> items;
static bool unit(double x) { return std::isfinite(x) && x>=0 && x<=1 && !std::signbit(x); }
static bool sameValue(double a,double b) { return !memcmp(&a,&b,sizeof(double)); }
static bool parseValue(const char* s,size_t n,Item& result) {
    const char* end=s+n;
    auto col=[&](const char*& x,size_t& len,bool last=false) {
        if (s>=end) return false;
        x=s;
        while (s<end && *s!=',') ++s;
        len=size_t(s-x);
        if (!len || (s==end)!=last) return false;
        if (!last) ++s;
        return true;
    };
    const char* v=nullptr; size_t m=0;
    uint64_t note=0, point=0, old=0, next=0; long long param=0;
    if (!col(v,m) || !wc::parseHex64(v,m,note) || !note ||
        !col(v,m) || !wc::parseHex64(v,m,point) || !point ||
        !col(v,m) || !wc::parseInt(v,m,0,UINT32_MAX,param) ||
        !col(v,m) || m!=16 || !wc::parseHex64(v,m,old) ||
        !col(v,m,true) || m!=16 || !wc::parseHex64(v,m,next) || old==next) return false;
    result.note=static_cast<uintptr_t>(note); result.point=static_cast<uintptr_t>(point);
    result.parameter=static_cast<uint32_t>(param);
    memcpy(&result.expected,&old,sizeof(double)); memcpy(&result.value,&next,sizeof(double));
    return unit(result.expected) && unit(result.value);
}
static const char* parse(const char* args,EditReq& e) {
    static const char* const keys[]={"part","expected_root","values"};
    static wc::IdIndex ids;
    ids.clear(); items.restart();
    e={};
    if (!args || !wc::onlyKeys(args,keys,3)) return "unknown_note_expression_value_section";
    uint64_t part=0, root=0;
    if (!argHex(args,"part",part) || !part || !argHex(args,"expected_root",root) || !root)
        return "expected_root_and_part_id_required";
    e.part=static_cast<uintptr_t>(part); e.root=static_cast<uintptr_t>(root);
    const char* s=nullptr; size_t n=0; int count=0;
    if (!wc::sectionValue(args,"values",s,n,count) || !n || s[n-1]==';')
        return "note_expression_values_required";
    const auto* end=s+n;
    while (s<end) {
        const auto* tok=s;
        while (s<end && *s!=';') ++s;
        if (!items.room(e.count+1)) return host16_rows::kNoMemory;
        auto& row=items[e.count];
        if (!parseValue(tok,size_t(s-tok),row)) return "invalid_note_expression_value_row";
        if (ids.at(row.point)>=0) return "duplicate_note_expression_point";
        if (!ids.add(row.point,static_cast<unsigned>(e.count))) return host16_rows::kNoMemory;
        ++e.count;
        if (s<end) ++s;
    }
    return nullptr;
}
} // namespace ne269

// Include in wr after host16_edit_observe.inc and the caller's ne269::Item.
// Read-only ownership evidence. Not a write token, QI, getter or setter.
// The existing write lane serializes requests. Do not retain path() across captures.
namespace ne269 {
using Request269=Item;
using Moves274=bool(*)(size_t);
struct Frame {
    host16_rows::Table<wc::Fnv> metadata274;
    Moves274 mayMove274=nullptr;
    host16_rows::Table<ne201::Path> leaves;
    host16_rows::Table<Item> plan;
    size_t n=0;
    uintptr_t part=0, data=0;
    uint64_t branches=0;
    unsigned notes=0, partial=0, nodes=0;
    bool ok=false;
};
static Frame pair269[2];
static const ne201::Path& path(size_t idx, bool after) {
    static const ne201::Path missing{};
    const Frame& f=pair269[after ? 1 : 0];
    return f.ok && idx<f.n ? f.leaves[idx] : missing;
}
static unsigned partialNotes(bool after) {
    const Frame& f=pair269[after ? 1 : 0];
    return f.ok ? f.partial : 0;
}
static bool fail269(const char*& why,const char* message) { why=message; return false; }
static bool bits269(double x,double y) { return !memcmp(&x,&y,sizeof(x)); }
static bool unit269(double x) { return std::isfinite(x) && x>=0 && x<=1; }

struct Scratch269 {
    host16_rows::IdIndex targets, targetNotes, seenNotes;
    mr::expr::Census tree;
    void clear() {
        targets.clear(); targetNotes.clear(); seenNotes.clear(); tree.restart();
    }
};
static Scratch269 scratch269;

// A parallel token over each witnessed field of the SAME walk. The ordinary
// Part digest keeps the value. Only the parallel token omits requested double
// kEvNorm fields. The uintptr_t at this offset on Stream is still compared.
struct Fields269 : mr::expr::Native {
    using Base=mr::expr::Native;
    Frame& out;
    wc::Fnv& hash;
    mutable bool nonLeaf=false;
    // When a selected change moves across another leaf the list boundaries
    // and sibling links change. The ordinary mr::expr::walk still checks both
    // links and the real parents. Keep payloads of moving leaves keyed by
    // request id, the other payloads in their observed order. No sorting or
    // extra host read. A value-only request keeps its original exact digest.
    wc::Fnv& stable274;
    mutable wc::Fnv* current274=nullptr;
    mutable uintptr_t primary274=0,owner274=0;
    mutable bool moved274=false,selected274=false;
    Fields269(Frame& f,wc::Fnv& h,wc::Fnv& stable):out(f),hash(h),stable274(stable) {}
    template<class T> bool observe274(uintptr_t p,uint32_t off,const T& v) const {
        if constexpr (std::is_same<T,uintptr_t>::value) {
            if (off==mr::kOwner) owner274=v;
        }
        if constexpr (std::is_same<T,uint32_t>::value) {
            if (off==mr::kEvFlags) {
                const auto& tree=scratch269.tree;
                const unsigned n=tree.count;
                if (!n || tree.points[n-1].event!=p+32) return false;
                const auto& row=tree.points[n-1];
                const int ix=scratch269.targets.at(row.event);
                primary274=p; selected274=ix>=0;
                moved274=selected274 && out.mayMove274(static_cast<size_t>(ix));
                current274=moved274 ? &out.metadata274[ix] : &stable274;
                const uintptr_t parent274=row.parent<0 ? 0 : tree.points[row.parent].event;
                current274->add(row.note); current274->add(row.event);
                current274->add(row.kind); current274->add(owner274); current274->add(parent274);
            }
        }
        if (!current274 || p!=primary274) return true;
        if constexpr (std::is_same<T,double>::value) {
            if ((off==mr::kEvStart && moved274) || (off==mr::kEvNorm && selected274)) return true;
        }
        current274->add(off); current274->add(v);
        return true;
    }
    bool is(uintptr_t p,uint32_t off,uintptr_t vt,const char* cls) const {
        const bool yes=Base::is(p,off,vt,cls);
        if (yes) { hash.add(p); hash.add(off); hash.add(vt); }
        return yes;
    }
    template<class T> bool field(uintptr_t p,uint32_t off,T& value) const {
        if (!Base::field(p,off,value)) return false;
        if (out.mayMove274 && !observe274(p,off,value)) return false;
        hash.add(off);
        if constexpr (std::is_same<T,double>::value) {
            if (off==mr::kEvNorm && p<=UINTPTR_MAX-0x20 && scratch269.targets.at(p+0x20)>=0)
                return true;
        }
        hash.add(value);
        if constexpr (std::is_same<T,uintptr_t>::value) {
            if ((off==mr::kOwner || off==mr::kNoteExpression) && p<=UINTPTR_MAX-0x20) {
                const int ix=scratch269.targets.at(p+0x20);
                if (ix>=0) {
                    if (off==mr::kOwner) out.leaves[ix].nested=value;
                    else if (value) nonLeaf=true;
                }
            }
        }
        return true;
    }
    const char* attrs(uintptr_t p,uint64_t& attributes) const {
        const char* issue=Base::attrs(p,attributes);
        if (!issue) hash.add(attributes);
        if (!issue && current274) current274->add(attributes);
        return issue;
    }
    void curve(const wc::Curve& c) const {
        hash.add(c.shape); hash.bytes(c.xyw,sizeof(c.xyw));
        if (current274) { current274->add(c.shape); current274->bytes(c.xyw,sizeof(c.xyw)); }
    }
    const char* shape(uintptr_t p,wc::Curve& c) const {
        const char* issue=Base::shape(p,c);
        if (!issue) curve(c);
        return issue;
    }
    const char* controller(uintptr_t p,uintptr_t& owner,wc::Curve& c) const {
        const char* issue=Base::controller(p,owner,c);
        if (!issue && current274) current274->add(owner);
        if (!issue) { hash.add(owner); curve(c); }
        return issue;
    }
};

static bool walk269(const PartFrame& pf,mr::Rows& rows,const Item* requestedLeaves,size_t count,
                    bool after,Frame& out,const char*& why) {
    if (!pf.ok || !pf.data || !pf.partId || pf.count>rows.size() || !requestedLeaves || !count)
        return fail269(why,"ne269_part_or_targets_unavailable");
    auto& s=scratch269;
    s.clear();
    out.leaves.restart(); out.plan.restart();
    if (out.mayMove274) {
        out.metadata274.restart();
        if (!out.metadata274.room(count)) return fail269(why,host16_rows::kNoMemory);
        for (size_t ix=0;ix<count;++ix) out.metadata274[ix]=wc::Fnv{};
    }
    out.n=count; out.part=pf.partId; out.data=pf.data;
    out.notes=out.nodes=out.partial=0;
    if (!out.leaves.room(count) || !out.plan.copy(requestedLeaves,count))
        return fail269(why,host16_rows::kNoMemory);
    for (size_t ix=0;ix<count;++ix) {
        const auto& t=requestedLeaves[ix];
        if (!t.note || !t.point || t.note==t.point || !unit269(t.expected) || !unit269(t.value))
            return fail269(why,"ne269_invalid_item");
        if (!s.targets.add(t.point,static_cast<unsigned>(ix)))
            return fail269(why,"ne269_repeated_point_or_no_index");
        if (s.targetNotes.at(t.note)<0 && !s.targetNotes.add(t.note,static_cast<unsigned>(ix)))
            return fail269(why,host16_rows::kNoMemory);
        out.leaves[ix]=ne201::Path{};
    }
    wc::Fnv h;
    wc::Fnv raw274;
    Fields269 mem(out,out.mayMove274 ? raw274 : h,h);
    const mr::expr::Native native{};
    size_t found=0;
    for (unsigned i=0;i<pf.count;++i) {
        const auto& row=rows[i];
        if (row.kind!=mr::mt::Note || (!row.expression && !row.expressionOwner)) continue;
        const bool selected=s.targetNotes.at(row.id)>=0;
        if (!row.id || !row.at || row.at>UINTPTR_MAX-0x20 || row.at+0x20!=row.id ||
            !s.seenNotes.add(row.id,i))
            return fail269(why,"ne269_note_identity_unverified");
        ++out.notes;
        h.add(row.id); h.add(row.expression); h.add(row.expressionOwner);
        uintptr_t owner=0,top=0;
        const bool observed=native.field(row.at,mr::kOwner,owner) &&
                            native.field(row.at,mr::kNoteExpression,top);
        h.add(observed); h.add(owner); h.add(top);
        if (observed && (owner!=pf.data || top!=row.expressionOwner))
            return fail269(why,"ne269_note_owner_changed");
        if (!observed || !top || !row.expression) {
            if (selected) return fail269(why,"ne269_selected_note_owner_unreadable");
            ++out.partial; mr::expr::addToken(h,row.nested); continue;
        }
        auto& tree=s.tree;
        const unsigned first=tree.count;
        // Fresh independent walk. Never take projected points from a public
        // read or substitute a projection for the ordinary Part signature.
        tree.project252=ne201::candidate253(row);
        const auto raw=mr::expr::capture(mem,top,&tree,row.id);
        const auto snap=tree.present(raw);
        const bool projected=raw.projection252<tree.projectedCount;
        if (!mr::expr::same(row.nested,raw))
            return fail269(why,"ne269_note_changed_during_capture");
        if (tree.why && (!snap.why || strcmp(tree.why,snap.why)))
            return fail269(why,tree.why);
        // append precedes payload: a partial payload may leave a single
        // indexed but unfinished node, never usable as a selected target.
        const unsigned indexed=tree.count-first;
        if (indexed!=snap.nodes && !(snap.why && indexed==snap.nodes+1u))
            return fail269(why,"ne269_incomplete_point_index");
        h.add(indexed);
        h.add(projected); h.add(snap.complete); h.add(snap.nodes); h.add(snap.points);
        h.add(snap.provider252Seen); h.add(snap.nxp252Seen);
        if (!snap.complete || snap.why) {
            if (selected) return fail269(why,snap.why ? snap.why : "ne269_selected_note_incomplete");
            // Preserve the exact reason, observed prefix and owner. A stable
            // unknown sibling is neither proof of completeness nor a veto.
            ++out.partial; mr::expr::addToken(h,snap);
            tree.why=nullptr;
            continue;
        }
        if (!selected) continue;
        int priorParent=-1;
        ne201::Stream254 streamInfo{};
        for (unsigned j=first;j<tree.count;++j) {
            const auto& leaf=tree.points[j];
            const int ix=s.targets.at(leaf.event);
            if (ix<0) continue;
            auto& a=out.leaves[ix];
            const auto& t=requestedLeaves[ix];
            if (a.selected || leaf.kind!=mr::expr::Kind::Change || leaf.note!=row.id ||
                t.note!=row.id || t.parameter!=leaf.param || mem.nonLeaf ||
                leaf.parent<0 || static_cast<unsigned>(leaf.parent)<first ||
                static_cast<unsigned>(leaf.parent)>=j || !unit269(leaf.value) ||
                !std::isfinite(leaf.native) || (!after && !bits269(t.expected,leaf.value)))
                return fail269(why,"ne269_target_note_parameter_or_value_changed");
            const auto& stream=tree.points[leaf.parent];
            // walk already linked stream -> top, then Change -> the list
            // read from that stream. 'nested' is its real child owner, never
            // a generic stream id or a pointer supplied by the request.
            if (stream.kind!=mr::expr::Kind::Stream || stream.parent!=-1 || stream.note!=row.id ||
                stream.event<=0x20 || leaf.event<=0x20 || stream.event==row.id ||
                stream.event==leaf.event || !a.nested || a.nested==top ||
                (projected && (!snap.provider252Seen || !snap.nxp252Seen ||
                  !native.is(a.nested,0,mr::expr::nxpVt252,mr::expr::nxp252))))
                return fail269(why,"ne269_stream_or_change_owner_unverified");
            a.note=row.id; a.top=top; a.stream=stream.event; a.point=leaf.event;
            a.parameter=leaf.param; a.position=leaf.native; a.value=leaf.value;
            a.flags214=leaf.flags; a.word214=leaf.word; a.projected253=projected;
            a.observed253=snap; a.selected=true; ++found;
            if (projected) {
                if (priorParent!=leaf.parent) {
                    priorParent=leaf.parent;
                    streamInfo=ne201::publicStream254(tree,tree.count,leaf);
                }
                a.direct254=streamInfo;
                if (a.direct254.count) a.direct254.index=j-static_cast<unsigned>(leaf.parent)-1;
            }
        }
    }
    if (found!=count || mem.nonLeaf) return fail269(why,"ne269_change_not_a_unique_owned_leaf");
    out.nodes=s.tree.count; out.branches=h.h;
    return true;
}

static bool capture(const PartFrame& pf,mr::Rows& rows,const Item* requestedLeaves,size_t count,
                    bool after,const char*& why,Moves274 moves=nullptr) {
    why=nullptr;
    Frame& out=pair269[after ? 1 : 0];
    out.ok=false; out.mayMove274=moves;
    if (!after) pair269[1].ok=false;
    bool ok=false;
    auto body=[&] {
        NativeRegionCacheScope regions;
        ok=walk269(pf,rows,requestedLeaves,count,after,out,why);
    };
    if (!H16_GUARD(body,"host16_note_expression_capture"))
        return fail269(why,"read_chain_guarded_read_fault");
    out.ok=ok;
    return ok;
}

// Mask ONLY the observed target values. The caller must separately check the
// actual path(i,true).value against the intended stage (old / new / rolled back).
static bool sameExceptValues(const char*& why) {
    why=nullptr;
    const auto& a=pair269[0];
    const auto& b=pair269[1];
    if (!a.ok || !b.ok || a.mayMove274!=b.mayMove274 || a.n!=b.n || a.part!=b.part || a.data!=b.data)
        return fail269(why,"ne269_missing_or_different_part_frame");
    for (size_t i=0;i<a.n;++i) {
        const auto& ta=a.plan[i];
        const auto& tb=b.plan[i];
        const auto& x=a.leaves[i];
        const auto& y=b.leaves[i];
        if (ta.note!=tb.note || ta.point!=tb.point || ta.parameter!=tb.parameter ||
            !bits269(ta.expected,tb.expected) || !bits269(ta.value,tb.value))
            return fail269(why,"ne269_request_changed");
        if (!x.selected || !y.selected || x.note!=y.note || x.stream!=y.stream ||
            x.point!=y.point || x.top!=y.top || x.nested!=y.nested ||
            x.parameter!=y.parameter || x.flags214!=y.flags214 || x.word214!=y.word214 ||
            ((a.mayMove274 && a.mayMove274(i)) ? a.metadata274[i].h!=b.metadata274[i].h
             : !bits269(x.position,y.position)) || x.projected253!=y.projected253)
            return fail269(why,"ne269_target_identity_or_metadata_changed");
    }
    if (a.notes!=b.notes || a.nodes!=b.nodes || a.partial!=b.partial || a.branches!=b.branches)
        return fail269(why,"ne269_expression_tree_or_other_point_changed");
    return true;
}
} // namespace ne269

// In the MIDI request thread, under the existing mode-0 editor. The host
// creates its own value command. Never write an event field directly.
namespace ne269 {
struct Seen {
    int32_t count=-1;
    int policy=-1, flags=-1, kind=-1;
    bool command=false, plan=false;
    unsigned getCalls=0, setCalls=0;
};
static Seen evidence;
// Use the generic event that the public snapshot traced through the actual
// owner chain. The typed view is embedded (+152 from primary, +120 from
// generic). Its lifetime for a synchronous slot is that of the attached event.
static bool linked(uintptr_t primary,uintptr_t data) {
    uintptr_t left=0,right=0;
    return rdv(primary+mr::kPrev,left) && rdv(primary+mr::kNext,right) &&
           left!=primary && right!=primary && (!left || left!=right) &&
           midiLocalLinks(primary,data,left,right);
}
static bool attached(const ne201::Path& p,const PartFrame& pf) {
    uintptr_t x=0;
    double d=0; uint32_t parameter=0;
    if (!p.selected || p.note<=32 || p.stream<=32 || p.point<=32) return false;
    const uintptr_t note=p.note-32, stream=p.stream-32, leaf=p.point-32;
    return linked(note,pf.data) && linked(stream,p.top) && linked(leaf,p.nested) &&
           rdv(note+mr::kOwner,x) && x==pf.data &&
           rdv(note+mr::kNoteExpression,x) && x==p.top &&
           rdv(stream+mr::kOwner,x) && x==p.top &&
           rdv(stream+0x68,x) && x==p.nested &&
           rdv(leaf+mr::kOwner,x) && x==p.nested &&
           rdv(leaf+0xa4,parameter) && parameter==p.parameter &&
           rdv(leaf+mr::kEvStart,d) && sameValue(d,p.position) &&
           rdv(leaf+mr::kEvNorm,d) && sameValue(d,p.value);
}
static bool views(const ne201::Path& p) {
    const auto typed=ne201::valueEvidence214(p.point);
    if (!typed.complete()) return false;
    const auto property=ne201::scope222::inspect(p.point,p.nested,Reader{});
    if (property.command) return false;
    const auto sample=ne201::layout259::sample(p.point,p.nested,typed,property,Reader{});
    return ne201::layout259::inner269::inspect(p.point,sample,Reader{}).complete();
}
// D156 note-expression-values-operation.inc commandPlan, with 16 macro and
// linked-list rows shared with curveList215. Read the queued command the host
// actually created, before the only Submit. No command allocation by the bridge.
static bool plan(const MidiBoundary& b,size_t count) {
    namespace m=host16_part_stretch;
    uintptr_t macro=0,x=0,node=0,tail=0,last=0;
    uint16_t policy=0; int32_t n=0;
    if (!modeIsZero(b.aggregate) || !rdv(b.aggregate+wf::kAggMacro,macro) || !macro ||
        !rdv(macro,x) || x!=state.base+m::kMacroVt ||
        !rdv(macro+0x10,x) || x!=state.base+m::kMacroVt16) return b.refuse("expression_macro_missing");
    const uintptr_t list=macro+m::kMacroList;
    if (!rdv(list,x) || x!=state.base+m::kMacroListVt ||
        !rdv(list+m::kListCount,n) || !rdv(list+0x14,policy) ||
        !rdv(list+m::kListHead,node) || !rdv(list+m::kListTail,tail))
        return b.refuse("expression_command_list_unreadable");
    evidence.count=n; evidence.policy=policy;
    if (n<=0 || size_t(n)!=count) return b.refuse("expression_queue_count_differs");
    for (size_t k=0;k<count;++k) {
        const auto& p=path(k,false);
        uintptr_t cmd=0,leaf=0,owner=0;
        int32_t kind=0; uint16_t flags=0; double value=0;
        if (!node || !rdv(node+m::kNodeItem,cmd) || !cmd || !wgate(cmd,"d.cmd.value.do",false) ||
            !rdv(cmd+0x20,flags) || !rdv(cmd+0x28,leaf) || !rdv(cmd+0x30,owner) ||
            !rdv(cmd+0x38,kind) || !rdv(cmd+0x40,value))
            return b.refuse("expression_value_command_unverified");
        evidence.command=true; evidence.kind=kind; evidence.flags=flags;
        if (policy!=1 || flags!=1 || kind!=6 || leaf!=items[k].point-32 || owner!=p.nested ||
            !sameValue(value,items[k].value) || !attached(p,b.part))
            return b.refuse("expression_value_command_or_owner_mismatch");
        last=node;
        if (!rdv(node+m::kNodeNext,node)) return b.refuse("expression_command_next_unreadable");
    }
    evidence.plan=!node && last==tail;
    return evidence.plan || b.refuse("expression_command_tail_mismatch");
}
static bool one(const MidiBoundary& b,const Item& item,const ne201::Path& p) {
    if (!attached(p,b.part) || !views(p) || p.point!=item.point || p.note!=item.note ||
        p.parameter!=item.parameter || !sameValue(p.value,item.expected))
        return b.refuse("note_expression_point_changed_before_set");
    ProofRef parent{ProbeKind::Context,b.context,true}, note{ProbeKind::Context}, stream{ProbeKind::Context};
    static CallObs o; rc::resetInPlace(o);
    auto belongs=[&]() {
        if (!b.current()) return false;
        if (attached(p,b.part) && (!note.held || ne201::bound(note.p,p.note,p.top)) &&
            (!stream.held || ne201::bound(stream.p,p.stream,p.nested))) return true;
        return b.refuse("note_expression_context_owner_or_value_changed");
    };
    auto send=[&]() {
        if (!belongs() || !ne201::child(note,parent,p.note,parent.p,o) || !belongs() ||
            !ne201::child(stream,note,p.stream,parent.p,o) || !belongs()) return false;
        if (!views(p)) return b.refuse("note_expression_typed_view_changed");
        const uintptr_t view=p.point+0x78;
        const auto get=wtarget(view,"d.ne.getValue");
        if (!get) return b.refuse("note_expression_typed_get_unavailable");
        using Get=double(*)(void*);
        using Set=int32_t(*)(void*,double,void*,void*);
        ++evidence.getCalls; wcall(); ++run.calls;
        const auto before=reinterpret_cast<Get>(callAddress(get))(reinterpret_cast<void*>(view));
        if (!sameValue(before,item.expected)) return b.refuse("note_expression_expected_value_changed");
        if (!belongs()) return false;
        // No cross-callback borrow. All three owner links and the typed
        // recipient are re-resolved after the host getter returns.
        if (!views(p)) return b.refuse("note_expression_typed_view_changed");
        const auto set=wtarget(p.point+0x78,"d.ne.setValue");
        if (!set || !setter_guard::mode0(b.aggregate)) return b.refuse("note_expression_typed_set_unavailable");
        ++evidence.setCalls; wcall(); ++run.calls;
        run.lastResult=reinterpret_cast<Set>(callAddress(set))(reinterpret_cast<void*>(view),
                item.value,reinterpret_cast<void*>(stream.p),reinterpret_cast<void*>(b.aggregate));
        if (run.lastResult!=0) return b.refuse("note_expression_value_setter_rejected");
        return belongs();
    };
    const bool ok=send();
    dropProbe(stream,o); dropProbe(note,o); run.calls+=o.started;
    return ok && !run.why && o.nRelease==2 && b.current();
}
static bool stage(const MidiBoundary& b,size_t count,bool final) {
    if (final) {
        if (!plan(b,count)) return false;
        const char* why=nullptr;
        if (!capture(b.part,frameRows[0],items,count,true,why) || !sameExceptValues(why))
            return b.refuse(why?why:"expression_changed_while_staging");
        for (size_t k=0;k<count;++k)
            if (!sameValue(path(k,true).value,items[k].expected)) return b.refuse("expression_changed_while_staging");
        return true;
    }
    uintptr_t initial=1;
    if (!rdv(b.aggregate+wf::kAggMacro,initial) || initial)
        return b.refuse("expression_aggregate_not_empty");
    for (size_t i=0;i<count;++i) {
        run.failedRow=static_cast<unsigned>(i); run.insideRow=true;
        if (!one(b,items[i],path(i,false))) {
            if (!run.why) run.why="expression_point_or_context_unavailable";
            return false;
        }
        ++run.rowsStaged; run.insideRow=false;
    }
    return true;
}
} // namespace ne269

// One PProjectEdit for the requested values. Match D156's value plan,
// not a caller supplied owner address. Keep the user's native history.
namespace ne269 {
static bool surrounding(const PartFrame& a,const PartFrame& b) {
    if (a.partId!=b.partId || a.partEvent!=b.partEvent || a.data!=b.data || a.count!=b.count ||
        !a.siblings303.same(b.siblings303) ||
        (a.siblings303.count && a.siblings303.links.h!=b.siblings303.links.h) ||
        !tickBits(a.start,b.start) || !tickBits(a.length,b.length) || !tickBits(a.offset,b.offset)) return false;
    for (unsigned i=0;i<a.count;++i) {
        const auto& actual=frameRows[1][i];
        const auto& original=frameRows[0][i];
        if (original.id!=actual.id) return false;
        static mr::MRow expected;
        expected=original;
        // The nested snapshot is compared by the expression tree pass
        // (masking the exact selected values), not as an unchanged hash.
        if (original.expression) expected.nested=actual.nested;
        if (!sameContent(expected,actual)) return false;
    }
    return true;
}
static bool valuesMatch(const EditReq& e,bool original) {
    for (size_t i=0;i<e.count;++i) {
        const auto& prev=path(i,false);
        const auto& p=path(i,true);
        if (!p.selected || p.note!=items[i].note || p.point!=items[i].point ||
            p.parameter!=items[i].parameter || p.stream!=prev.stream ||
            p.nested!=prev.nested || p.top!=prev.top ||
            !sameValue(p.value,original?items[i].expected:items[i].value)) return false;
    }
    return true;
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
                    capture(frames[1],frameRows[1],items,e.count,true,why);
    const bool except=read && sameExceptValues(why) && surrounding(frames[0],frames[1]);
    const bool changed=read && valuesMatch(e,false);
    const bool same=read && valuesMatch(e,true);
    const bool accepted=run.submitted && changed && (owned || inTake);
    const bool intact=!run.submitted && same && except && history && old.token==h.token;
    const bool ownChange=accepted && owned && except && !inTake;
    fold16::confirmSubmit222(old,h,label,ownChange);
    if (ownChange) noteOwned(h);
    if (run.submitted) ++ws.editsSubmitted;
    wuse();
    fprintf(f,"\"ok\":%s,\"submitted\":%s,\"executed\":%s,\"project_touched\":%s,"
              "\"part_ref\":\"%llx\",\"project_root\":\"%llx\",\"effect_verified\":%s,"
              "\"history_ownership\":%s,\"history_entry_is_ours\":%s,\"one_host_undo_step\":%s,"
              "\"expression_before_after_match_except_values\":%s,\"changed_count\":",
            jb(accepted),jb(run.submitted),jb(run.submitted),run.submitted?"true":intact?"false":"null",
            static_cast<unsigned long long>(e.part),static_cast<unsigned long long>(e.root),jb(changed),
            jb(owned),jb(owned),jb(oneStep),read?jb(except):"null");
    if (read) {
        size_t changedCount=0;
        for (size_t i=0;i<e.count;++i) if (!sameValue(items[i].expected,path(i,true).value)) ++changedCount;
        fprintf(f,"%zu,\"other_expression_notes_incomplete\":%u,\"values\":[",changedCount,partialNotes(true));
        for (size_t i=0;i<e.count;++i) {
            const auto& p=path(i,true);
            if (i) fputc(',',f);
            fprintf(f,"{\"note_id\":\"%llx\",\"event_id\":\"%llx\",\"stream_id\":\"%llx\","
                      "\"parameter_id\":%u,\"normalized_value\":%.17g}",
                    static_cast<unsigned long long>(p.note),static_cast<unsigned long long>(p.point),
                    static_cast<unsigned long long>(p.stream),p.parameter,p.value);
        }
        fputc(']',f);
    } else fputs("null,\"values\":null",f);
    if (inTake && run.submitted) takeReply(f,changed,same);
    if (read && !except) { fputs(",\"other_changes\":",f); js(f,why?why:"other_midi_content_changed"); }
    if (!accepted) {
        fputs(",\"error\":",f);
        js(f,run.why?run.why:why?why:!read?"expression_after_not_read":
             !changed?"expression_value_did_not_match":"expression_history_owner_unconfirmed");
        if (run.insideRow) fprintf(f,",\"failed_row\":%u",run.failedRow);
        if (intact) fputs(",\"nothing_reached_the_history\":true,\"outcome\":\"not_submitted\"",f);
        else fputs(",\"result_unknown\":true,\"automatic_retry_allowed\":false",f);
    }
    fprintf(f,",\"expression_commands\":{\"get_calls\":%u,\"set_calls\":%u,\"observed\":%s,"
              "\"count\":%d,\"flags\":%d,\"field\":%d,\"list_policy\":%d,\"matched\":%s},"
              "\"host_calls_this_request\":%llu,\"aggregate_released\":%s,",
              evidence.getCalls,evidence.setCalls,jb(evidence.command),evidence.count,evidence.flags,
              evidence.kind,evidence.policy,jb(evidence.plan),state.hostCalls-callsBefore,jb(run.released));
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
    if (!capture(frames[0],frameRows[0],items,e.count,false,issue))
        return refuseWrite(f,issue ? issue : "note_expression_point_not_found");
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
    if (!H16_GUARD(body,"host16_note_expression_values")) {
        state.hostFault=true; latch("w4_expression","read_chain_guarded_fault_during_host_call"); wdrop("host_fault");
        fprintf(f,"\"ok\":false,\"error\":\"read_chain_guarded_fault_during_host_call\",\"submitted\":%s,"
                  "\"result_unknown\":true,\"automatic_retry_allowed\":false,\"project_touched\":null,",jb(run.submitted));
        emitLedger(f); fputc('}',f); return;
    }
    if (!run.ledger.balanced()) keptObject("w4_expression","edit_object_ledger_unbalanced");
    report(f,e,h,label,t.recording.value,callsBefore);
}
} // namespace ne269
