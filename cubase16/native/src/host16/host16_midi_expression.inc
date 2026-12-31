#pragma once
// P1 review. Read-only witness of Note Expression children. No iterator / QI /
// command calls. A pointer is not interpreted as an MListNode unless its exact
// class matches and its child list, both bounds, back links and owners agree.
// Static sources: R20-D rows.json ne.*, work/src_ne.txt and MAP.md §7,
// R8 midi_event_classes16.json, R19 automation profile. Compare raw values;
// do not project a stream's stored positions into unconfirmed musical units.
namespace expr {
struct Native {
    bool object(uintptr_t p) const { return heapObject(p); }
    bool is(uintptr_t p, uint32_t off, uintptr_t vt, const char* cls) const {
        return p <= UINTPTR_MAX - off && vtIs(p, off, vt, cls, off);
    }
    bool slot(uintptr_t vt, unsigned k, uintptr_t rva, const char* bytes) const {
        uintptr_t target = 0;
        return rdv(state.base + vt + 8ull * k, target) && target == state.base + rva && bytesAt(rva, bytes);
    }
    template<class T> bool field(uintptr_t p, uint32_t off, T& value) const {
        return p <= UINTPTR_MAX - off && rdv(p + off, value);
    }
    const char* attrs(uintptr_t p, uint64_t& hash) const { return captureAttributes(p, hash); }
    const char* shape(uintptr_t p, mc::Curve& c) const { return curveSnapshot(p, c); }
    const char* controller(uintptr_t p, uintptr_t& owner, mc::Curve& c) const {
        MRow row; row.at = p; row.kind = mt::CC;
        return readCurveOwner(row, owner, c);
    }
};
enum class Kind : uint8_t { Controller = 1, Parameter = 2, Change = 3, Stream = 4, Unknown = 0 };
// D156 note-expression-census.inc. Copy values while hashing the first walk,
// and compare that digest with the ordinary independent second walk. No
// extra reads and no per-point memory for other MIDI reads or edits.
struct Point {
    uintptr_t note=0,event=0;
    int parent=-1;
    Kind kind=Kind::Unknown;
    uint32_t flags=0,param=0;
    uint16_t word=0;
    unsigned streamDirect273=~0u; // set only on a verified stream with a typed NXP
    double native=0,value=0;
    mc::Curve curve;
};
// Public, read-only supplementary frame for a Note whose generic list
// failed at depth zero. A later writer must not consume this observation.
constexpr uintptr_t container252(const char* wanted) {
    for (const auto& item : ::host16_observe::kClasses) {
        if (item.role!=::host16_observe::Role::Container || item.thisOffset ||
            item.size < kListLast+sizeof(uintptr_t)) continue;
        const char* left=item.rttiClass;
        const char* right=wanted;
        while (*left && *left==*right) { ++left; ++right; }
        if (!*left && !*right) return item.vtableRva;
    }
    return 0;
}
static constexpr const char provider252[]=".?AVMArticulationProvider@Steinberg@@";
static constexpr const char nxp252[]=".?AVMNxpDataNode@Steinberg@@";
static constexpr uintptr_t providerVt252=container252(provider252),nxpVt252=container252(nxp252);
static_assert(providerVt252 && nxpVt252 && providerVt252!=nxpVt252,"known note container rows");
struct Census {
    host16_rows::Table<ExpressionSnapshot> projected;
    unsigned projectedCount=0;
    bool project252=false;
    const ExpressionSnapshot& present(const ExpressionSnapshot& x) const {
        return x.projection252<projectedCount ? projected[x.projection252] : x;
    }
    host16_rows::Table<Point> points;
    host16_rows::IdIndex ids,streamLists273;
    unsigned count=0;
    const char* why=nullptr;
    void restart() { projected.restart(); projectedCount=0; project252=false; points.restart(); ids.clear(); streamLists273.clear(); count=0; why=nullptr; }
    Point* append(uintptr_t note,uintptr_t p,int parent,Kind kind) {
        if (why) return nullptr;
        if (count>=kMaxRows) { why="note_expression_rows_exceed_read_bound"; return nullptr; }
        if (!points.room(count+1)) { why=host16_rows::kNoMemory; return nullptr; }
        if (!ids.add(p,count)) { why="expression_duplicate_or_incomplete_identity_index"; return nullptr; }
        Point& point=points[count++]; point=Point{};
        point.note=note; point.event=p+0x20; point.parent=parent; point.kind=kind;
        return &point;
    }
};
template<class Mem>
static Kind classify(const Mem& m, uintptr_t p) {
    constexpr const char* change = ".?AVMNoteChangeEvent@Steinberg@@";
    constexpr const char* stream = ".?AVMidiStreamArticulation@Steinberg@@";
    constexpr const char* cc = ".?AVMMidiController@Steinberg@@";
    if (!m.object(p)) return Kind::Unknown;
    if (m.is(p,0,0x43db0e0,change) && m.is(p,32,0x43db4b8,change) &&
        m.is(p,64,0x43db5c8,change) && m.is(p,152,0x43db670,change) &&
        m.slot(0x43db670,4,0x164dd40,"04:2e339cdc5de837ec151dbde90057caeabba18ac3ea32e7c2cffc8f95df41a6ff") && m.slot(0x43db670,5,0x2248820,"06:9cee761ec9d0917c87ba6468307a22448780d956c7725be7b31b775d03c53f43") &&
        m.slot(0x43db0e0,27,0x168af70,"06:4890d41f8c81488eca026c224f6d8138c506f7afa1b07a3fdccf2b34a4a05a3e")) return Kind::Change;
    if (m.is(p,0,0x43d0980,stream) && m.is(p,32,0x43d0d40,stream) && m.is(p,64,0x43d0e50,stream))
        return Kind::Stream;
    if (m.is(p,0,0x43d9830,cc) && m.is(p,32,0x43d9c08,cc) && m.is(p,64,0x43d9d18,cc) &&
        m.slot(0x43d9830,27,0x168af70,"06:4890d41f8c81488eca026c224f6d8138c506f7afa1b07a3fdccf2b34a4a05a3e")) return Kind::Controller;
    if (m.is(p,0,0x4205e48,map16::kPointClass) && m.is(p,32,0x42061f0,map16::kPointClass) &&
        m.is(p,64,0x4206300,map16::kPointClass) && m.is(p,80,0x4206360,map16::kPointClass) &&
        m.slot(0x4205e48,27,0x168af70,"06:4890d41f8c81488eca026c224f6d8138c506f7afa1b07a3fdccf2b34a4a05a3e") && m.slot(0x4205e48,75,0x15f5e20,"05:20079dcb13f6f722cbd484a7ab5f1afc081ce44433d165cfd9f3a95d2d319332") &&
        m.slot(0x4206300,6,0x27061f0,"09:a8b3e58c585e70d11d80649e2223a1661f065b324442578d862ce54bd42371c9") && m.slot(0x4206360,3,0x1884490,"06:c4cf8b26658a3c5813a3d005045b8cf672e9a71eabae286f4ef237cf45d84876"))
        return Kind::Parameter;
    return Kind::Unknown;
}
template<class Mem>
static const char* payload(const Mem& m, uintptr_t p, Kind kind, mc::Fnv& h, uintptr_t& nested, Point* point=nullptr, mc::Fnv* values=nullptr) {
    uint32_t flags = 0; uintptr_t attr = 0; uint64_t hash = 0;
    if (!m.field(p, kEvFlags, flags) || !m.field(p, mf::kEvAttrList, attr) || m.attrs(attr, hash))
        return "note_expression_flags_or_attributes_unverified";
    h.add(flags); h.add(attr); h.add(hash);
    if (values) { values->add(flags); values->add(hash); }
    if (point) point->flags=flags;
    nested = 0;
    if (kind == Kind::Stream) {
        // No projected value and no +58 start on a structural container.
        if (!m.field(p,0x68,nested)) return "note_expression_stream_list_unreadable";
        return nullptr;
    }
    double start = 0;
    if (!m.field(p,kEvStart,start) || !std::isfinite(start)) return "note_expression_stored_position_unreadable";
    h.add(start); if (values) values->add(start);
    if (point) point->native=start;
    uintptr_t owner = 0; mc::Curve curve;
    if (kind == Kind::Parameter) {
        float raw = 0;
        if (!m.field(p,map16::off::kPointValue,raw) || !std::isfinite(raw) ||
            !m.field(p,map16::off::kPointCurve,owner) || m.shape(owner,curve))
            return "note_expression_parameter_or_curve_unverified";
        h.add(raw); if (values) values->add(raw);
        if (point) point->value=raw;
    } else {
        double raw = 0; uint16_t word = 0; uint8_t channel = 0;
        if (!m.field(p,kEvNorm,raw) || !std::isfinite(raw) || !m.field(p,kEvChannel,channel) ||
            !m.field(p,kNoteExpression,nested)) return "note_expression_value_or_child_list_unverified";
        h.add(channel); h.add(raw);
        if (values) { values->add(channel); values->add(raw); }
        if (kind == Kind::Change) {
            // MNoteChangeEvent +a0 is a word, NOT a curve pointer.
            uint32_t param = 0;
            if (!m.field(p,0xa0,word) || !m.field(p,0xa4,param)) return "note_expression_native_parameter_unreadable";
            h.add(word); h.add(param);
            if (values) { values->add(word); values->add(param); }
            if (point) point->param=param;
        } else {
            if (kind != Kind::Controller || !m.field(p,kEvWord,word) || m.controller(p,owner,curve))
                return "note_expression_controller_or_curve_unverified";
            h.add(word); if (values) values->add(word);
        }
        if (point) { point->word=word; point->value=raw; }
    }
    if (point) point->curve=curve;
    h.add(owner); h.add(curve.shape); h.bytes(curve.xyw,sizeof(curve.xyw));
    if (values) { values->add(curve.shape); values->bytes(curve.xyw,sizeof(curve.xyw)); }
    return nullptr;
}
template<class Mem>
static const char* walk(const Mem& m, uintptr_t list, unsigned depth, uintptr_t* path, ExpressionSnapshot& out, mc::Fnv& h,
                        Census* rows=nullptr,uintptr_t note=0,int parent=-1,mc::Fnv* values=nullptr,
                        bool project252=false,Kind parentKind252=Kind::Unknown) {
    if (!list) return nullptr;
    if (depth > 4) return "note_expression_depth_unverified";    // 15 note-expression-census.inc
    for (unsigned i=0; i<depth; ++i) if (path[i]==list) return "note_expression_container_cycle";
    bool special252=false;
    if (!m.object(list)) return "note_expression_list_class_unverified";
    if (project252 && !depth) {
        if (!m.is(list,0,providerVt252,provider252))
            return m.is(list,0,nxpVt252,nxp252) ? "note_expression_nxp_at_note_role_unverified" :
                   "note_expression_provider_class_unverified";
        out.provider252Seen=true;
        special252=true;
    } else if (!m.is(list,0,kListNodeVt,kListNodeClass)) {
        if (!project252) return "note_expression_list_class_unverified";
        if (depth!=1 || parentKind252!=Kind::Stream) return "note_expression_nested_list_class_unverified";
        if (!m.is(list,0,nxpVt252,nxp252)) return "note_expression_stream_owner_class_unverified";
        if (rows && !rows->why) {
            if (parent<0 || static_cast<unsigned>(parent)>=rows->count ||
                rows->points[parent].kind!=Kind::Stream || rows->points[parent].note!=note)
                return "note_expression_stream_parent_unverified";
            const int earlier273=rows->streamLists273.at(list);
            if (earlier273>=0) {
                // The first owner can have been selected before this second
                // owner appeared on a peer. Invalidate that precise stream.
                rows->points[earlier273].streamDirect273=~0u;
                return rows->why="note_expression_stream_list_has_multiple_owners";
            }
            if (!rows->streamLists273.add(list,static_cast<unsigned>(parent)))
                return rows->why=host16_rows::kNoMemory;
        }
        out.nxp252Seen=true;
        special252=true;
    }
    if (project252) h.add(special252);
    path[depth]=list;
    uintptr_t head=0,tail=0;
    if (!m.field(list,kListFirst,head) || !m.field(list,kListLast,tail) || (!head != !tail))
        return "note_expression_list_ends_unverified";
    if (special252 && !depth && !head) return "note_expression_provider_bounds_unverified";
    // The only other special role above is an NXP under its concrete stream.
    // Both ends must still agree when re-read below, even when both were zero.
    unsigned direct273=0;
    h.add(list); h.add(depth); h.add(head); h.add(tail);
    // A parallel, value-only stream for matching a detached copy. Include the
    // shape of every nested list, even empty lists, never the container pointer.
    if (values) { values->add(depth); values->add(head!=0); }
    uintptr_t last = 0;
    for (uintptr_t p=head; p;) {
        if (out.nodes >= kMaxRows) return "note_expression_rows_exceed_read_bound";
        const Kind kind=classify(m,p);
        if (kind==Kind::Unknown) return "note_expression_child_identity_unverified";
        if (special252 && !depth && kind!=Kind::Stream) return "note_expression_provider_child_role_unverified";
        if (special252 && depth && kind!=Kind::Change) return "note_expression_nxp_child_role_unverified";
        uintptr_t previous=0,next=0,owner=0,nested=0;
        if (!m.field(p,kPrev,previous) || !m.field(p,kNext,next) || !m.field(p,kOwner,owner) ||
            previous!=last || owner!=list || (p==tail) != !next) return "note_expression_child_links_or_owner_unverified";
        h.add(p); h.add(kind); h.add(previous); h.add(next);
        if (values) { values->add(kind); values->add(next!=0); }
        const int index=rows ? static_cast<int>(rows->count) : -1;
        Point* point=rows ? rows->append(note,p,parent,kind) : nullptr;
        if (const char* why=payload(m,p,kind,h,nested,point,values)) return why;
        ++out.nodes; ++direct273;
        if (special252 && !depth && !nested) return "note_expression_stream_list_missing";
        if (kind!=Kind::Stream) ++out.points;
        h.add(nested); if (values) values->add(nested!=0);
        if (nested) if (const char* why=walk(m,nested,depth+1,path,out,h,rows,note,index,values,project252,kind)) return why;
        last=p; p=next;
    }
    uintptr_t checkHead=0,checkTail=0;
    if (last!=tail || !m.field(list,kListFirst,checkHead) || !m.field(list,kListLast,checkTail) ||
        head!=checkHead || tail!=checkTail) return "note_expression_list_changed_during_read";
    // Recursion can grow the table. Reacquire the row by index.
    if (special252 && depth==1 && rows && !rows->why)
        rows->points[parent].streamDirect273=direct273;
    return nullptr;
}
template<class Mem>
static ExpressionSnapshot readProvider252(const Mem& m,uintptr_t owner,Census* rows,uintptr_t note) {
    ExpressionSnapshot observed;
    uintptr_t path[5]{};
    mc::Fnv h;
    observed.why=walk(m,owner,0,path,observed,h,rows,note,-1,nullptr,true,Kind::Unknown);
    observed.digest=h.h;
    observed.complete=!observed.why;
    return observed;
}
template<class Mem>
static ExpressionSnapshot capture(const Mem& m, uintptr_t owner, Census* rows=nullptr, uintptr_t note=0, bool content=false) {
    ExpressionSnapshot x;
    if (!owner) return x;
    uintptr_t path[5]{};
    mc::Fnv h, values;
    x.why=walk(m,owner,0,path,x,h,rows,note,-1,content ? &values : nullptr);
    if (content && !x.why) x.sharedDigest = values.h;
    // Keep the original signature in x and in the write-token path. No
    // row was appended at a failed outer class. A projection is emitted
    // only by opReadMidiParts with explicit expression_points=1.
    if (rows && rows->project252 && !rows->why && x.why && !x.nodes &&
        !strcmp(x.why,"note_expression_list_class_unverified")) {
        if (rows->projectedCount>=kMaxRows || !rows->projected.room(rows->projectedCount+1ull))
            rows->why=host16_rows::kNoMemory;
        else {
            x.projection252=rows->projectedCount++;
            rows->projected[x.projection252]=readProvider252(m,owner,rows,note);
        }
    }
    if (rows && x.why && !rows->why) rows->why=rows->present(x).why;
    x.digest=h.h;
    x.complete=!x.why;
    return x;
}
static bool same(const ExpressionSnapshot& a, const ExpressionSnapshot& b) {
    return a.complete==b.complete && a.nodes==b.nodes && a.points==b.points && a.digest==b.digest &&
           ((!a.why && !b.why) || (a.why && b.why && !strcmp(a.why,b.why)));
}
static void addToken(mc::Fnv& h, const ExpressionSnapshot& x) {
    h.add(x.complete); h.add(x.nodes); h.add(x.points); h.add(x.digest);
    if (x.why) h.bytes(x.why,strlen(x.why)+1);
}
static const char* timingCheck(const MRow& x) {
    if (!x.expression && !x.expressionOwner) return nullptr;
    if (x.expression && x.expressionOwner && x.nested.complete && !x.nested.why) return nullptr;
    return x.nested.why ? x.nested.why : "note_expression_children_needed_for_timing_change";
}
struct Coverage { unsigned notes=0, verified=0, points=0, nodes=0; const char* why=nullptr; };
static Coverage coverage(const MRow* events, unsigned count, const ReadScope& scope={},const Census* display252=nullptr) {
    Coverage c;
    for (unsigned i=0; i<count; ++i) if (events[i].expression && scope.includes(events[i])) {
        ++c.notes;
        const auto& x=display252 ? display252->present(events[i].nested) : events[i].nested;
        const char* why=events[i].nested.projection252!=~0u && display252 ? x.why : timingCheck(events[i]);
        if (why) { if (!c.why) c.why=why; }
        else { ++c.verified; c.points+=x.points; c.nodes+=x.nodes; }
    }
    return c;
}
static void describe(FILE* f,const Coverage& c) {
    fprintf(f,",\"expression_scope\":\"%s\",\"includes_expression_points\":%s,\"expression_notes_verified\":%u,\"expression_points_observed\":%u",
            !c.notes ? "none" : c.notes==c.verified ? "all_recognized_children" : c.verified ? "partial" : "owner_identity_only",
            jb(c.notes && c.notes==c.verified),c.verified,c.points);
    if (c.why) { fputs(",\"expression_limit\":",f); js(f,c.why); }
}
static void detail(FILE* f,const MRow& r,const Census* display252=nullptr) {
    if (!r.expression) return;
    const auto& x=display252 ? display252->present(r.nested) : r.nested;
    const bool projected252=display252 && r.nested.projection252!=~0u;
    const char* reason252=projected252 ? x.why : timingCheck(r);
    fprintf(f,",\"expression_snapshot\":{\"complete\":%s,\"nodes_seen\":%u,\"points_seen\":%u,\"why\":",jb(!reason252),x.nodes,x.points);
    js(f,reason252);
    if (projected252) fprintf(f,",\"read_only_projection\":true,\"articulation_provider\":%s,\"nxp_data_node\":%s",jb(x.provider252Seen),jb(x.nxp252Seen));
    fputc('}',f);
}
static void emitPoints(FILE* f,const Census& exprSnapshot,const Coverage& summary) {
    const char* why=exprSnapshot.why ? exprSnapshot.why : summary.why;
    if (!why && summary.nodes!=exprSnapshot.count) why="expression_census_count_mismatch";
    fputs(",\"expression_points_complete\":",f); fputs(jb(!why),f);
    if (why) { fputs(",\"expression_points_error\":",f); js(f,why); return; }
    fputs(",\"expression_points\":[",f);
    for (unsigned i=0;i<exprSnapshot.count;++i) {
        const Point& x=exprSnapshot.points[i];
        const bool stream=x.kind==Kind::Stream, change=x.kind==Kind::Change, cc=x.kind==Kind::Controller;
        fprintf(f,"%s{\"index\":%u,\"parent_point_index\":%d,\"note_id\":\"%llx\",\"event_id\":\"%llx\","
                  "\"class\":\"%s\",\"node_kind\":\"%s\",\"complete\":true,\"native_flags_u32\":%u,",
                i ? "," : "",i,x.parent,static_cast<unsigned long long>(x.note),static_cast<unsigned long long>(x.event),
                stream ? "MidiStreamArticulation" : change ? "MNoteChangeEvent" : cc ? "MMidiController" : "MParamEvent",
                stream ? "container" : "value_event",x.flags);
        if (stream) fputs("\"stored_native_position\":null,\"normalized_value\":null",f);
        else fprintf(f,"\"stored_native_position\":%.17g,\"normalized_value\":%.17g",x.native,x.value);
        if (stream && x.streamDirect273!=~0u)
            fprintf(f,",\"stream_contents_verified\":true,\"stream_empty\":%s,\"stream_point_count\":%u",
                    jb(x.streamDirect273==0),x.streamDirect273);
        fputs(",\"formal_time_scalar\":null,\"native_controller_word\":",f);
        if (cc) fprintf(f,"%u",static_cast<unsigned>(x.word)); else fputs("null",f);
        fputs(",\"native_note_expression_parameter_u32\":",f);
        if (change) fprintf(f,"%u",x.param); else fputs("null",f);
        fputs(",\"native_note_change_word_u16\":",f);
        if (change) fprintf(f,"%u",static_cast<unsigned>(x.word)); else fputs("null",f);
        fputs(",\"value_source\":",f);
        js(f,stream ? "structural_container_has_no_normalized_value" : change ? "MNoteChangeEvent.main+0x68 float64" :
             cc ? "MMidiController.main+0x68 float64" : "MParamEvent.main+0x60 float32");
        fputs(",\"curve_shape\":",f);
        if (!stream && !change) js(f,shapeName(x.curve.shape)); else fputs("null",f);
        if (x.curve.shape==mc::Shape::Bezier)
            fprintf(f,",\"curve_xyw_known\":true,\"curve_xyw\":[%.9g,%.9g,%.9g]",x.curve.xyw[0],x.curve.xyw[1],x.curve.xyw[2]);
        else fputs(",\"curve_xyw_known\":false,\"curve_xyw\":null",f);
        fputs(",\"error\":null}",f);
    }
    fputc(']',f);
}
} // namespace expr
