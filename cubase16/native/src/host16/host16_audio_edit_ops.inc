#pragma once
// P9 batch 1: geometry and layer, gain and mute, delete, duplicate. Inside wr::ae; the sequence is execute() (host16_audio_edit_run.inc).
static ac::Request req;                 // the parsed request; req.item[i] belongs to job.target[i]
static bool fill(ac::Kind kind, bool parsed) {
    if (!parsed) return false;
    open(kind);
    for (unsigned i = 0; i < req.items; ++i) {
        if (!job.addTarget(req.item[i].id, req.item[i].path, req.item[i].token)) return false;
        if (kind==ac::Kind::Properties) job.target[i].part=req.item[i].part;
    }
    return true;
}
struct Plan { double native, canonical; int32_t priority; uintptr_t memory; ac::Values values; };
static Plan plan[ac::kMaxTargets];
static int failedItem = -1;             // the batch item a refusal is about
static const char* at(unsigned i, const char* why) { failedItem = static_cast<int>(i); return why; }
static void emitFailedItem(FILE* f, bool submitted) { if (!submitted && failedItem >= 0) fprintf(f, ",\"failed_item\":%d,\"failed_event_ref\":\"%llx\",\"whole_request_refused\":true", failedItem, static_cast<unsigned long long>(job.target[failedItem].id)); }
static void emitRef(FILE* f, uintptr_t id) { fprintf(f, "\"%llx\"", static_cast<unsigned long long>(id)); }
template <class T> static bool holds(uintptr_t at, const T& want) { T v{}; return rdv(at, v) && ac::bits(v, want); }

// ── geometry ──
// 15 layerOf: at the top (bottom) = no other audio event directly on the track has an equal or higher (lower) priority. One pass
// over the last tree walk for the whole request. A track with several stacking targets is not judged: their order is the request's.
// after = false: refuses what is already there. after = true: the edited event must really be on top (at the bottom), as in 15 layerEffect.
static const char* stacking(bool after) {
    static bool top[ac::kMaxTargets], bottom[ac::kMaxTargets]; static int only[ac::kMaxTargets];   // per track: its one stacking target, -1 none, -2 several
    bool any = false;
    for (unsigned k = 0; k < job.tracks; ++k) { top[k] = bottom[k] = true; only[k] = -1; }
    for (unsigned i = 0; i < job.targets; ++i) if (ac::layer(req.item[i].action)) { int& o = only[job.target[i].track]; o = o == -1 ? static_cast<int>(i) : -2; any = true; }
    if (!any) return nullptr;
    const tr::Snapshot& s = tr::snaps[1];
    for (unsigned n = 1; n < s.count && n < tr::kMaxNodes; ++n) {
        const tr::TNode& x = tr::nodeAt(s, n);
        if (x.kind != tr::Kind::Element || x.cls < 0 || ttp::kElementClasses[x.cls].elem != ttp::Elem::AudioEvent) continue;
        const int k = trackAt(tr::nodeAt(s, tr::parentIndex(x)).obj); if (k < 0 || only[k] < 0) continue;
        const Target& own = job.target[only[k]]; const ac::scope::Raw& mine = (after ? own.after : own.before).raw; int32_t other = 0;
        if (x.obj == mine.object) continue;
        if (!rdv(x.obj + 0x80, other)) return "audio_event_priority_unreadable";
        if (other >= static_cast<int32_t>(mine.priorityStart)) top[k] = false;
        if (other <= static_cast<int32_t>(mine.priorityStart)) bottom[k] = false;
    }
    for (unsigned k = 0; k < job.tracks; ++k) if (only[k] >= 0) {
        const bool front = req.item[only[k]].action == ac::Action::ToFront;
        const bool there = front ? top[k] : bottom[k];
        if (after && !there) return at(static_cast<unsigned>(only[k]), "the_event_is_not_above_or_below_every_other_event");
        if (!after && there) return at(static_cast<unsigned>(only[k]), front ? "already_front_layer_no_change" : "already_back_layer_no_change");
    }
    return nullptr;
}
static const char* geometryCheck() {
    failedItem = -1; memset(plan, 0, sizeof(plan));
    if (const char* why = stacking(false)) return why;
    for (unsigned i = 0; i < job.targets; ++i) {
        const ac::Item& q = req.item[i]; const Target& t = job.target[i]; const ac::Frame& v = t.before; Plan& p = plan[i];
        if (ac::layer(q.action)) continue;
        const bool grows = ac::outward(q.action), samples = ac::sampleDomain(v);
        if (grows && !samples) return at(i, "Audio_extend_requires_plain_sample_domain_source");
        if (grows && !audio_extend_policy::framesUsable(v.clipFrames)) return at(i, "Audio_clip_frame_count_unavailable");
        if (q.action != ac::Action::Move && !samples && !ac::trackDomain(v)) return at(i, "formal_source_sample_rate_and_duration_descriptor_disagree");
        if (!toNative(trackOf(t), q.seconds, p.native) || !toSeconds(trackOf(t), p.native, p.canonical)) return at(i, failure());
        const double c = p.canonical;
        if (q.action == ac::Action::Move) {
            if (c < 0) return at(i, "finite_Move_or_inward_Normal_trim_only_no_reveal");
            if (p.native == v.raw.start) return at(i, kNoChange);
        } else if (grows) {
            if (c == (ac::left(q.action) ? v.seconds.start : v.seconds.end)) return at(i, kNoChange);
            if (c < 0 || (ac::left(q.action) ? c >= v.seconds.start : c <= v.seconds.end)) return at(i, "finite_outward_extend_boundary_required");
        } else {
            if (c == (ac::left(q.action) ? v.seconds.start : v.seconds.end)) return at(i, kNoChange);
            if (c <= v.seconds.start || c >= v.seconds.end) return at(i, "finite_Move_or_inward_Normal_trim_only_no_reveal");
        }
    }
    return nullptr;
}
static const char* queueMove(const Target& t, Plan& p) {
    const ac::scope::Raw& r = t.before.raw; const Track& k = trackOf(t); uint16_t word = 0;
    const uintptr_t ctor = fixedTarget("u.cmd.move.ctor"); if (!ctor || !(p.memory = allocate(0x48))) return failure();
    wcall(); ++run.calls;
    void* made = reinterpret_cast<void* (*)(void*, void*, void*, double, int, int)>(callAddress(ctor))(reinterpret_cast<void*>(p.memory), reinterpret_cast<void*>(r.object), reinterpret_cast<void*>(k.owner), p.native,
                                                                                                    static_cast<int>(r.priorityStart), static_cast<int>(r.priorityEnd));
    if (!constructed(made, p.memory, ".?AVMMoveInsideCommand@Steinberg@@", r.object, 0x28, k.owner, 0x30)) return failure();
    const bool payload = rdv(p.memory + 0x20, word) && word == 1 && holds(p.memory + 0x38, p.native) && holds(p.memory + 0x40, r.priorityEnd) && holds(p.memory + 0x44, r.priorityStart);
    if (!enqueue(p.memory)) return failure();   // queued first: the aggregate owns the command and frees it when it is released unsubmitted
    return payload ? nullptr : "original_Audio_Move_payload_mismatch";
}
static const char* queueTrim(const Target& t, Plan& p, ac::Action action, bool elastic435=false) {
    const ac::scope::Raw& r = t.before.raw; const Track& k = trackOf(t); uint16_t word = 0; const bool isLeft = ac::left(action);
    const uintptr_t ctor = fixedTarget(isLeft ? "u.cmd.trimL.ctor" : "u.cmd.trimR.ctor"); if (!ctor || !(p.memory = allocate(0x60))) return failure();
    void *m = reinterpret_cast<void*>(p.memory), *e = reinterpret_cast<void*>(r.object), *c = reinterpret_cast<void*>(contextPrimary(k));
    wcall(); ++run.calls;
    void* made = isLeft ? reinterpret_cast<void* (*)(void*, void*, void*, double)>(callAddress(ctor))(m, e, c, p.native)
                        : reinterpret_cast<void* (*)(void*, void*, void*, double, const double*)>(callAddress(ctor))(m, e, c, p.native, nullptr);
    if (!constructed(made, p.memory, isLeft ? ".?AVMSizeStartCommand@Steinberg@@" : ".?AVMSizeEndCommand@Steinberg@@", r.object, 0x50, k.owner, 0x58)) return failure();
    p.values = {r.start, r.length, r.offset};
    const bool payload = rdv(p.memory + 0x20, word) && word == (isLeft ? 15 : 5) && rdv(p.memory + 0x30, p.values.length) && (!isLeft || (rdv(p.memory + 0x28, p.values.start) && rdv(p.memory + 0x38, p.values.offset)));
    if (!enqueue(p.memory)) return failure();
    if (!payload) return ac::outward(action) ? "original_Audio_Normal_trim_payload_not_positive_outward" : "original_Audio_Normal_trim_payload_not_positive_inward";
    if (elastic435 && !isLeft) return nullptr; // queue435 verifies positive scaled duration before Submit.
    return ac::trimResult(action, t.before, p.native, p.values);
}
static const char* queueLayer(const Target& t, Plan& p, bool front) {
    const ac::scope::Raw& r = t.before.raw; const Track& k = trackOf(t);
    if (!tr::vtIs(k.owner, 0, ttp::kListNodeVt, ttp::kListNodeClass, 0)) return "event_priority_container_unrecognized";
    const uintptr_t next = fixedTarget(front ? "u.prio.max" : "u.prio.min"); if (!next) return failure();
    wcall(); ++run.calls;
    p.priority = reinterpret_cast<int32_t (*)(void*)>(callAddress(next))(reinterpret_cast<void*>(k.owner));   // already the next free priority (the container counts on, as in 15)
    const int32_t now = static_cast<int32_t>(r.priorityStart);
    if (front ? p.priority <= now : p.priority >= now) return front ? "already_front_layer_no_change" : "already_back_layer_no_change";
    p.memory = commandFromParts(ac::kPriorityCommand, r.object, k.owner, &p.priority, sizeof(p.priority));
    return p.memory && enqueue(p.memory) ? nullptr : failure();
}
static const char* geometryQueue() {
    for (unsigned i = 0; i < job.targets; ++i) {
        const ac::Action a = req.item[i].action; const Target& t = job.target[i];
        if (const char* why = a == ac::Action::Move ? queueMove(t, plan[i]) : ac::layer(a) ? queueLayer(t, plan[i], a == ac::Action::ToFront) : queueTrim(t, plan[i], a)) return at(i, why);
    }
    return nullptr;
}
static const char* geometryCompare() {
    for (unsigned i = 0; i < job.targets; ++i) {
        const ac::Action a = req.item[i].action; const Target& t = job.target[i]; const Plan& p = plan[i]; const ac::scope::Raw &x = t.before.raw, &y = t.after.raw;
        // the host re-stacks an event that lands on another one's start: priorityStart may change with a new start
        const unsigned parts = ac::layer(a) ? ac::kStartMode : a == ac::Action::Move ? ac::kStart | ac::kStartMode : ac::left(a) ? ac::kStart | ac::kLength | ac::kOffset | ac::kStartMode : ac::kLength;
        if (const char* d = differenceById312(t.before, t.after, parts)) return at(i, d);
        if (ac::layer(a)) { if (static_cast<int32_t>(y.priorityStart) != p.priority) return at(i, "layer_priority_differs_from_the_command"); continue; }
        const double got = a == ac::Action::Move || ac::left(a) ? t.after.seconds.start : t.after.seconds.end;
        if (!ac::closeSeconds(got, p.canonical)) return at(i, "event_edge_is_not_at_the_requested_time");
        if (a == ac::Action::Move) { if (!ac::bits(y.start, p.native) || !ac::closeSeconds(t.after.seconds.length, t.before.seconds.length)) return at(i, "moved_event_start_or_length_differs"); }
        else if (!ac::bits(y.length, p.values.length) || (ac::left(a) && (!ac::bits(y.start, p.values.start) || !ac::bits(y.offset, p.values.offset)))) return at(i, "trimmed_event_payload_differs_from_the_command");
        else if (!ac::closeSeconds(ac::left(a) ? t.after.seconds.end : t.after.seconds.start, ac::left(a) ? t.before.seconds.end : t.before.seconds.start) || x.event != y.event) return at(i, "the_other_edge_moved");
    }
    return stacking(true);
}
static void emitGeometryItem(FILE* f, unsigned i, bool submitted) {
    const ac::Item& q = req.item[i]; const Target& t = job.target[i]; const Plan& p = plan[i]; const ac::scope::Raw& r = t.before.raw;
    fputs("\"event_ref\":", f); emitRef(f, t.id); fputs(",\"action\":", f); js(f, ac::kActionNames[static_cast<unsigned>(q.action)]);
    if (ac::layer(q.action)) fprintf(f, ",\"layer_action\":\"%s\",\"layer_priority_before\":%d,\"layer_priority_queued\":%d", ac::kActionNames[static_cast<unsigned>(q.action)], static_cast<int>(r.priorityStart), p.priority);
    else {
        fprintf(f, ",\"requested_seconds\":%.17g,\"accepted_parent_boundary_seconds\":%.17g,\"accepted_minus_requested_seconds\":%.17g,\"snap_applied\":false,\"planned_native_start\":%.17g", q.seconds, p.canonical, p.canonical - q.seconds, p.native);
        if (q.action != ac::Action::Move) fprintf(f, ",\"planned_native_length\":%.17g,\"planned_native_offset\":%.17g", p.values.length, p.values.offset);
        if (ac::outward(q.action)) {
            const auto reach = audio_extend_policy::reach(t.before.seconds.start, t.before.seconds.end, {r.start, r.length, r.offset}, t.before.clipFrames);
            fprintf(f, ",\"extend\":{\"clip_frames\":%lld", static_cast<long long>(t.before.clipFrames));
            if (reach.known) fprintf(f, ",\"max_end_seconds\":%.17g,\"min_start_seconds\":%.17g,\"current_start_seconds\":%.17g,\"current_end_seconds\":%.17g}", reach.maxEndSeconds, reach.minStartSeconds, t.before.seconds.start, t.before.seconds.end);
            else fputs(",\"max_end_seconds\":null,\"min_start_seconds\":null}", f);
        }
    }
    if (!submitted) return;
    fputs(",\"start_mode_set_by_host\":", f);
    if (job.afterRead && !ac::layer(q.action) && t.after.raw.priorityStart != r.priorityStart) fprintf(f, "{\"payload_offset\":\"0x80\",\"before\":%u,\"after\":%u,\"host_concept\":\"event_priority_layer\"}", r.priorityStart, t.after.raw.priorityStart);
    else fputs("false", f);
    fputs(",\"after\":", f); if (job.afterRead) emitEvent(f, t.after); else fputs("null", f);
}
static void geometryMembers(FILE* f, bool submitted) {
    emitFailedItem(f, submitted);
    if (!req.batch) { fputc(',', f); emitGeometryItem(f, 0, submitted); return; }
    fputs(",\"items\":[", f);
    for (unsigned i = 0; i < job.targets; ++i) { fputs(i ? ",{" : "{", f); emitGeometryItem(f, i, submitted); fputc('}', f); }
    fputc(']', f);
}
static void opGeometry(FILE* f, const char* args) {
    if (!fill(ac::Kind::Geometry, ac::parseGeometry(args, req))) return refuse15(f, "explicit_Audio_action_position_state_token_required");
    static const Operation op = {ac::Kind::Geometry, L"Codex Audio geometry", true, "geometry_request_id", "Audio_target_state_token_changed", "submitted_audio_geometry_effect_or_history_unverified",
                                 &geometryCheck, &geometryQueue, &geometryCompare, &geometryMembers};
    execute(f, op, req.scope.pid, req.scope.root);
}

// ── gain and mute ──
// Isolated .174 W11 proposal. P406 type pair + P422 payload positions.
// No calls to a pitch getter, a derived constructor or a stretch command.
// commandFromParts slot names reflect Mute. P422 observed the reverse order.
namespace p433 {
static constexpr ac::CommandClass kPitch = {".?AVPAudioPitchCommand@Steinberg@@", 0x41bb620, 0x41bb730, 8};
static constexpr uint32_t kPitF=0x46746950u;
static bool sameOtherAttributes(const ac::Frame& a, const ac::Frame& b,bool pitch435=true,bool stretch435=false) {
    auto skip435=[&](uint32_t key435){return (pitch435 && key435==kPitF) ||
                                          (stretch435 && key435==fp424::kStrF435);};
    int i=0,j=0;
    for (;;) {
        while (i<a.attributes && skip435(a.attribute[i].key)) ++i;
        while (j<b.attributes && skip435(b.attribute[j].key)) ++j;
        if (i==a.attributes || j==b.attributes) return i==a.attributes && j==b.attributes;
        const auto& x=a.attribute[i++];
        const auto& y=b.attribute[j++];
        if (x.vt!=y.vt || x.key!=y.key || x.type!=y.type || x.raw!=y.raw || x.kind!=y.kind) return false;
    }
}
static bool equalRatio(double a,double b) {
    return a==b || std::fabs(a-b)<=8.881784197001252e-16*std::fmax(std::fabs(a),std::fabs(b));
}
static const char* check(const Target& t,double desired,bool& change) {
    const auto pitch=fp424::pitch(t.before);
    if (t.part || !pitch.known || !std::isfinite(desired) || !(desired>0.0))
        return "audio_pitch_direct_event_or_factor_unavailable";
    change=!equalRatio(pitch.ratio,desired);
    if (change && !commandClassOk(kPitch)) return "audio_pitch_command_class_unconfirmed";
    return nullptr;
}
static bool queue(const Target& t,double desired) {
    const auto& v=t.before;
    const auto& r=v.raw;
    const auto& tr433=trackOf(t);
    const auto pitch=fp424::pitch(v);
    if (pitch.known && equalRatio(pitch.ratio,desired)) return true;
    ac::Witness owner{};
    if (t.part || !pitch.known || !trackWitness(tr433,owner) ||
        !ac::scope::sameContext(owner,v.parent) || owner.owner!=r.owner ||
        owner.event!=r.track || t.id!=r.event || !r.object || !aggregateReady())
        return fail("audio_pitch_event_or_edit_context_changed");
    // P422 history.first=event_list and second=target_primary. W11 already
    // confirms the context owner is that very list. Never use the clip here.
    const uintptr_t m=commandFromParts(kPitch,owner.owner,r.object,&desired,sizeof(desired));
    if (!m) return false;
    uintptr_t first=0,second=0; uint32_t refs=0; double stored=0;
    if (!rdv(m+wf::kRefCountInPrimary,refs) || refs!=1 || !rdv(m+0x28,first) ||
        first!=owner.owner || !rdv(m+0x30,second) || second!=r.object ||
        !rdv(m+0x38,stored) || !ac::bits(stored,desired)) return leaked("audio_pitch_payload_mismatch");
    return enqueue(m);
}
static const char* compareRatio435(const Target& t,double desired) {
    const auto old=fp424::pitch(t.before);
    const auto now=fp424::pitch(t.after);
    if (!old.known || !now.known) return "audio_pitch_unobserved";
    if (equalRatio(now.ratio,desired)) return nullptr;
    if ((desired>old.ratio && now.ratio<=old.ratio) ||
        (desired<old.ratio && now.ratio>=old.ratio) ||
        std::fabs(std::log2(now.ratio/desired)*1200.0)>1.0)
        return "audio_pitch_factor_differs";
    return nullptr;
}
static const char* compare(const Target& t,double desired,unsigned pairMask441) {
    if (const char* why=differenceById312(t.before,t.after,ac::kAttributes|pairMask441)) return why;
    if (!sameOtherAttributes(t.before,t.after)) return "audio_non_pitch_attributes_changed";
    return compareRatio435(t,desired);
}
} // p433
// Inside W11 wr::ae, immediately after p433. No new callable targets.
// The ordinary pitch path has the same observed owner/event order as P434.
namespace warp435 {
static constexpr ac::CommandClass stretchClass435={
    ".?AVPAudioStretchCommand@Steinberg@@",0x41bb780,0x41bb890,8};
struct Elastic435 {
    double scale, duration, end, old, desired, ratio;
    bool change;
};
static Elastic435 elastic435[ac::kDirectProperties];
static bool hasFades436=false;
static unsigned leading436=0;
static const char* prepare436(unsigned);
static bool linkedSide441(const ac::Frame& v,unsigned s) {
    const uint32_t key=s==aj::kOut?ac::kLinkNext:ac::kLinkPrevious;
    for (int j=0;j<v.attributes;++j) if (v.attribute[j].key==key) return true;
    return false;
}
static const char* prepareCross441();
static const char* scaleCross441();
static const char* checkCross441();
static void emitCross441(FILE*);

static unsigned mask436(unsigned);
static const char* scaleFades436();
static const char* verifyFades436();
static const char* compareFades436(unsigned);

static bool near435(double a,double b,double tolerance) {
    return std::isfinite(a) && std::isfinite(b) &&
           (ac::closeSeconds(a,b) || std::fabs(a-b)<=tolerance);
}
static const char* check435(unsigned i,bool& changed) {
    const Target& t=job.target[i];
    const auto& v=t.before;
    auto& data=elastic435[i];
    data={};
    const auto old=fp424::stretch435(v);
    data.old=old.ratio;
    data.desired=req.item[i].stretchRatio435;
    if (t.part || !old.known || !std::isfinite(data.desired) || !(data.desired>0.0))
        return "direct_event_stretch_unavailable";
    if (p433::equalRatio(data.old,data.desired)) return nullptr;
    if (const char* why=prepare436(i)) return why;
    data.scale=aj::secondsPerUnit(v);
    if (!(data.scale>0.0) && !ac::trackDomain(v)) return "stretch_duration_domain_unobserved";
    data.ratio=data.desired/data.old;
    data.duration=v.seconds.length*data.ratio;
    if (v.raw.offset!=0.0) {
        // The event duration descriptor supplies seconds per length/offset
        // unit. Track coordinates alone do not supply this conversion.
        if (!(data.scale>0.0) || !near435(v.raw.length*data.scale,v.seconds.length,0.5*data.scale))
            return "stretch_offset_duration_domain_unobserved";
        const double offset440=v.raw.offset*data.ratio;
        if (!std::isfinite(offset440) || !std::isfinite(offset440*data.scale) ||
            offset440==0.0 || !std::isfinite(v.raw.length*data.ratio))
            return "stretch_offset_not_representable";
    }
    data.end=v.seconds.start+data.duration;
    if (!std::isfinite(data.end) || !(data.end>v.seconds.start) || !(data.duration>0.0))
        return "stretch_duration_unrepresentable";
    const auto& tr435=trackOf(t);
    auto& edge=plan[i];
    edge={};
    if (!commandClassOk(stretchClass435)) return "stretch_command_type_unverified";
    if (!toNative(tr435,data.end,edge.native) || !toSeconds(tr435,edge.native,edge.canonical))
        return failure();
    if (!near435(data.end,edge.canonical,0.5*data.scale) || !(edge.canonical>v.seconds.start))
        return "stretch_end_not_representable";
    data.change=changed=true;
    return nullptr;
}
static const char* queue435(unsigned i) {
    const auto& t=job.target[i];
    const auto& data=elastic435[i];
    if (!data.change) return nullptr;
    const auto& v=t.before;
    const auto& r=v.raw;
    ac::Witness owner{};
    if (!trackWitness(trackOf(t),owner) || !ac::scope::sameContext(owner,v.parent) ||
        owner.owner!=r.owner || owner.event!=r.track || r.event!=t.id || !r.object || !aggregateReady())
        return "stretch_edit_context_changed";
    const uintptr_t cmd=commandFromParts(stretchClass435,owner.owner,r.object,&data.desired,sizeof(data.desired));
    if (!cmd) return failure();
    const bool ok=holds(cmd+wf::kRefCountInPrimary,uint32_t{1}) &&
        holds(cmd+0x20,uint16_t{1}) && holds(cmd+0x28,owner.owner) &&
        holds(cmd+0x30,r.object) && holds(cmd+0x38,data.desired);
    if (!ok) { leaked("stretch_payload_unverified"); return failure(); }
    if (!enqueue(cmd)) return failure();
    auto& edge=plan[i];
    if (r.offset!=0.0) {
        if (!aggregateReady()) return failure();
        const geom16::pg::Raw desired440{r.start,r.length*data.ratio,r.offset*data.ratio};
        geom16::Command size440{};
        edge.memory=geom16::sizeCommand(desired440,r.object,owner.owner,size440);
        if (!edge.memory) return "stretch_offset_size_command_unavailable";
        // Transfer the verified command to the aggregate even on a payload
        // mismatch, as in W11 geometry. The failure then discards it unsubmitted.
        if (!enqueue(edge.memory)) return failure();
        if (size440.flags!=15 || size440.factor!=-1.0 || !geom16::pg::same(size440.v,desired440))
            return "stretch_offset_size_payload_changed";
        edge.values={size440.v.start,size440.v.length,size440.v.offset};
    } else {
        const auto action435=data.ratio>1.0?ac::Action::ExtendRight:ac::Action::TrimRight;
        if (const char* why=queueTrim(t,edge,action435,true)) return why;
    }
    // The host's right-edge constructor produced this value. A stretched
    // event can exceed clipFrames even when its source window is unchanged.
    const double wanted=data.scale>0.0?data.duration/data.scale:edge.native-r.start;
    const double tolerance=data.scale>0.0?0.5:0.0;
    if (!std::isfinite(edge.values.length) || !(edge.values.length>0.0) ||
        !near435(edge.values.length,wanted,tolerance) ||
        (data.ratio>1.0?edge.values.length<=r.length:edge.values.length>=r.length))
        return "stretch_end_payload_disagrees_with_duration";
    return nullptr;
}
static const char* compare435(unsigned i) {
    const auto& t=job.target[i];
    const auto& data=elastic435[i];
    const auto& a=t.before;
    const auto& b=t.after;
    const auto stretch=fp424::stretch435(b);
    const double pitch=req.item[i].pitchRatio433;
    const bool scaleOffset440=data.change && a.raw.offset!=0.0;
    const unsigned permitted=ac::kAttributes | (data.change?ac::kLength:0u) |
                             (scaleOffset440?ac::kOffset:0u) | mask436(i);
    if (const char* why=differenceById312(a,b,permitted)) return why;
    if (!p433::sameOtherAttributes(a,b,pitch>0.0,true)) return "stretch_unrelated_attributes_changed";
    if (const char* why=compareFades436(i)) return why;
    if (pitch>0.0) {
        if (const char* why=p433::compareRatio435(t,pitch)) return why;
    }
    if (!stretch.known || !near435(stretch.ratio,data.desired,1e-10*data.desired))
        return "stretch_factor_not_observed";
    if (!data.change) return nullptr;
    if (data.ratio>1.0 ? stretch.ratio<=data.old : stretch.ratio>=data.old)
        return "stretch_factor_not_changed";
    if (scaleOffset440 && !ac::bits(b.raw.offset,plan[i].values.offset))
        return "stretch_source_offset_not_observed";
    if (!ac::bits(b.raw.length,plan[i].values.length) ||
        !near435(b.seconds.length,data.duration,0.5*data.scale) ||
        !near435(b.seconds.end,data.end,0.5*data.scale))
        return "stretch_event_duration_not_observed";
    return nullptr;
}
} // namespace warp435

static bool wantsGain(unsigned i) { const float g = ac::linearGain(req.item[i].gainDb); return req.item[i].setGain && !ac::bits(g, job.target[i].before.raw.gain); }
static bool wantsMute(unsigned i) { return req.item[i].setMute && req.item[i].mute != ((job.target[i].before.raw.flags & ac::kMuted) != 0); }
static const char* propertiesCheck() {
    warp435::hasFades436=false; warp435::leading436=0;
    failedItem = -1; bool any = false;
    for (unsigned i = 0; i < job.targets; ++i) {
        if (job.target[i].before.raw.gain < 0) return at(i, "stale_or_unqualified_audio_properties_target");   // 15 properties_operations: linearGain < 0
        bool changed433=false;
        if (req.item[i].pitchRatio433>0.0)
            if (const char* why=p433::check(job.target[i],req.item[i].pitchRatio433,changed433)) return at(i,why);
        bool changed435=false;
        if (req.item[i].stretchRatio435>0.0)
            if (const char* why=warp435::check435(i,changed435)) return at(i,why);
        if (!changed433 && !changed435 && !wantsGain(i) && !wantsMute(i)) continue;
        if (!unlocked(job.target[i])) { besideError = failure(); return at(i, "editable_exact_audio_event_parent_content_and_clip_required"); }
        any = true;
    }
    return any ? warp435::prepareCross441() : kNoChange;
}
static const char* queueLevel454(unsigned i,bool writeGain,double gainDb,bool writeMute,bool mute) {
    const ac::scope::Raw& r=job.target[i].before.raw;
    if (writeGain) {
        const float gain = ac::linearGain(gainDb);
        const uintptr_t ctor = fixedTarget("u.cmd.gain.ctor"), m = ctor ? allocate(0x40) : 0; if (!m) return at(i, failure());
        wcall(); ++run.calls;
        void* made = reinterpret_cast<void* (*)(void*, void*, void*, float)>(callAddress(ctor))(reinterpret_cast<void*>(m), reinterpret_cast<void*>(r.object), reinterpret_cast<void*>(r.clip), gain);
        if (!constructed(made, m, ".?AVMAudioVolumeCommand@Steinberg@@", r.object, 0x28, r.clip, 0x30)) return at(i, failure());
        uint16_t word = 0; const bool payload = holds(m + 0x38, gain) && rdv(m + 0x20, word) && word == 1;
        if (!enqueue(m)) return at(i, failure());
        if (!payload) return at(i, "original_Audio_gain_payload_mismatch");
    }
    if (writeMute) {   // the undoable command; never the event's raw flag setter
        const unsigned char value = mute ? 1 : 0;
        const uintptr_t m = commandFromParts(ac::kMuteCommand, r.object, r.owner, &value, sizeof(value));
        if (!m || !enqueue(m)) return at(i, failure());
    }
    return nullptr;
}
static const char* propertiesQueue() {
    for (unsigned i = 0; i < req.items; ++i) {
        const Target& t = job.target[i];
        if (req.item[i].stretchRatio435>0.0)
            if (const char* why=warp435::queue435(i)) return at(i,why);
        if (req.item[i].pitchRatio433>0.0 && !p433::queue(t,req.item[i].pitchRatio433)) return at(i,failure());
        if (const char* why=queueLevel454(i,wantsGain(i),req.item[i].gainDb,wantsMute(i),req.item[i].mute)) return why;
    }
    return warp435::scaleFades436();
}
static const char* propertiesCompare() {
    for (unsigned i = 0; i < req.items; ++i) {
        const Target& t = job.target[i]; const bool g = wantsGain(i), m = wantsMute(i); const float gain = ac::linearGain(req.item[i].gainDb);
        if (req.item[i].stretchRatio435>0.0) {
            if (const char* why=warp435::compare435(i)) return at(i,why);
            continue;
        }
        const unsigned pairMask441=warp435::mask436(i);
        if (const char* why=warp435::compareFades436(i)) return at(i,why);
        if (req.item[i].pitchRatio433>0.0) {
            if (const char* why=p433::compare(t,req.item[i].pitchRatio433,pairMask441)) return at(i,why);
            continue;
        }
        if (const char* d = differenceById312(t.before, t.after, pairMask441 | (g ? ac::kGain : 0u) | (m ? ac::kMute : 0u))) return at(i, d);
        if (g && !ac::bits(t.after.raw.gain, gain)) return at(i, "event_gain_differs_from_the_request");
        if (m && req.item[i].mute != ((t.after.raw.flags & ac::kMuted) != 0)) return at(i, "event_mute_differs_from_the_request");
    }
    return warp435::checkCross441();
}
static void propertiesMembers(FILE* f, bool submitted) {
    emitFailedItem(f, submitted);
    if (submitted) fprintf(f, ",\"changed\":%s", jb(job.afterRead && !flow.zero));
    fputs(req.batch ? ",\"items\":[" : ",\"after\":", f);
    for (unsigned i = 0; i < req.items; ++i) {
        if (i) fputc(',', f);
        const bool timing436=req.item[i].stretchRatio435>0.0;
        if (!submitted) emitEvent(f, job.target[i].before,false,timing436);
        else if (job.afterRead) emitEvent(f, job.target[i].after,false,timing436);
        else fputs("null",f);
    }
    if (req.batch) fputc(']', f);
    if (submitted && job.afterRead && !flow.effect) warp435::emitCross441(f);
}
static void opProperties(FILE* f, const char* args) {
    if (!fill(ac::Kind::Properties, ac::parseProperties(args, req))) return refuse15(f, "explicit_Audio_event_gain_mute_state_token_required");
    static const Operation op = {ac::Kind::Properties, L"Codex Audio Event properties", false, "audio_properties_request_id", "stale_or_unqualified_audio_properties_target", "submitted_audio_properties_effect_or_history_unverified",
                                 &propertiesCheck, &propertiesQueue, &propertiesCompare, &propertiesMembers, &warp435::verifyFades436};
    execute(f, op, req.scope.pid, req.scope.root);
}

// ── delete ──
static const char* deleteQueue() {
    failedItem = -1;
    for (unsigned i = 0; i < job.targets; ++i) if (!removeEvent(trackOf(job.target[i]), job.target[i])) return at(i, failure());
    return nullptr;
}
static const char* nothingMore() { return nullptr; }   // treeEffect proved: exactly the targets are gone
static void deleteMembers(FILE* f, bool submitted) {
    emitFailedItem(f, submitted);
    fputs(",\"targeted_event_refs\":[", f);
    for (unsigned i = 0; i < job.targets; ++i) { if (i) fputc(',', f); emitRef(f, job.target[i].id); }
    fputs("],\"deleted_event_refs\":[", f);
    const bool gone = submitted && job.afterRead && !flow.effect;
    for (unsigned i = 0; gone && i < job.targets; ++i) { if (i) fputc(',', f); emitRef(f, job.target[i].id); }
    fputs("],\"source_clips_stay_in_the_pool\":true,\"after\":", f);
    if (!submitted || !job.afterRead) { fputs("null", f); return; }
    unsigned events = 0; nodeAt.clear();
    for (unsigned n = 0; n < pNow.count; ++n) { nodeAt.put(pNow.n[n].obj, n); events += pNow.n[n].kind == static_cast<uint8_t>(tr::Kind::Element) && pNow.n[n].cls >= 0 && ttp::kElementClasses[pNow.n[n].cls].elem == ttp::Elem::AudioEvent; }
    fprintf(f, "{\"audio_event_count\":%u,\"target_events\":[", events);
    for (unsigned i = 0; i < job.targets; ++i) { fputs(i ? ",{\"event_ref\":" : "{\"event_ref\":", f); emitRef(f, job.target[i].id); fprintf(f, ",\"present\":%s}", jb(nodeAt.at(job.target[i].id - ttp::kGeneric) >= 0)); }
    fputs("]}", f);
}
static void opDelete(FILE* f, const char* args) {
    if (!fill(ac::Kind::Delete, ac::parseDelete(args, req))) return refuse15(f, "explicit_unique_Audio_event_targets_and_state_tokens_required");
    static const Operation op = {ac::Kind::Delete, L"Codex Audio Event delete", false, "audio_delete_request_id", "stale_or_unqualified_audio_delete_target", "submitted_audio_delete_effect_or_history_unverified",
                                 nullptr, &deleteQueue, &nothingMore, &deleteMembers};
    execute(f, op, req.scope.pid, req.scope.root);
}

// ── duplicate ──
static double copyNative[ac::kMaxCreated], copySeconds[ac::kMaxCreated];
static constexpr uint32_t kCopyFlags = 0xfffffbfa, kCopyReported = ac::kLocked | ac::kGrouped;   // 15: the flags a copy keeps; lock and group are reported
static const char* duplicateCheck() {
    failedItem = -1;
    for (unsigned i = 0; i < job.targets; ++i) {
        const Target& t = job.target[i];
        if (!ac::sampleDomain(t.before)) return at(i, "source_payload_unreadable_or_time_stretched_or_not_sample_domain");
        if (const char* why = duplicateVolumeOwner(t)) return at(i, why);
        for (unsigned k = req.item[i].first; k < req.item[i].first + req.item[i].positions; ++k) {
            if (!toNative(trackOf(t), req.position[k], copyNative[k]) || !toSeconds(trackOf(t), copyNative[k], copySeconds[k])) return at(i, failure());
            if (copySeconds[k] < 0 || copySeconds[k] > ac::kMaxSeconds) return at(i, "finite_duplicate_position_required");
        }
    }
    return nullptr;
}
// D156 p0_audio_event_duplicate_operations.inc 443-509. The aggregate holds
// these detached events. No event/track getters, new leases or project walk.
static bool detachedPayload(uintptr_t copy, ac::Frame& f) {
    memset(&f, 0, sizeof(f));
    ac::scope::Raw& r = f.raw;
    r.object = copy; r.event = copy + ttp::kGeneric;
    if (!is(copy, kEventVt) || !is(r.event, kEventGenericVt) || !rdv(copy + ttp::kOwner, r.owner) || r.owner ||
        !ac::scope::rawFields(r, Reader{}) || !std::isfinite(r.snap)) return false;
    if (r.model && (!emptyModelServed() ||
        !ownedVolumeModel(r,copy+ttp::kGeneric,ModelPhase::Detached))) return false;
    if (!readFade(r.fadeIn, 0, f.fade[0]) || !readFade(r.fadeOut, 1, f.fade[1]) ||
        !readAttributes(f) || !readOwnText(copy + 0xa8, f.text)) return false;
    // D156 treats an idle fade wrapper and an empty attributes list as absent.
    r.fadeIn = f.fade[0].object; r.fadeOut = f.fade[1].object;
    if (!f.attributes) r.attributes = 0;
    return true;
}
static bool sameDetachedPayload(const ac::Frame& before, const ac::Frame& now) {
    return ac::scope::same(before.raw, now.raw) &&
           ac::sameFade(before.fade[0], now.fade[0], false) && ac::sameFade(before.fade[1], now.fade[1], false) &&
           ac::sameAttributes(before, now, false, false) && before.text.vt == now.text.vt && before.text.count == now.text.count &&
           (!before.text.count || (before.text.wide == now.text.wide && ac::bits(before.text.digest, now.text.digest)));
}
static bool copyOf(const ac::scope::Raw& s, const ac::scope::Raw& c, double native) {
    return c.object != s.object && c.clip == s.clip && !c.model == !s.model &&
           ac::bits(c.gain, s.gain) && ac::bits(c.start, native) && ac::bits(c.length, s.length) && ac::bits(c.offset, s.offset) && !((c.flags ^ s.flags) & kCopyFlags & ~kCopyReported);
}
static const char* duplicateQueue() {
    // Reuse the scratch index that treeEffect rebuilds after Submit. A later
    // clone must not alias another event or take over an existing curve.
    static_assert(2 * (tr::kMaxNodes + ac::kMaxCreated) < Index::kSlots, "one event and at most one model per row");
    bool withModels = false;
    for (unsigned i = 0; i < job.targets; ++i) if (job.target[i].before.raw.model) withModels = true;
    nodeAt.clear();
    for (unsigned j = 0; j < mBefore.count; ++j) {
        const PNode& x = mBefore.n[j];
        if (x.obj) nodeAt.put(x.obj, j);
        uintptr_t model = 0;
        if (withModels && isAudio(x) && rdv(x.obj + 0x50, model) && model) nodeAt.put(model, j);
    }
    static ac::Frame positioned;
    for (unsigned i = 0; i < job.targets; ++i) {
        const Target& t = job.target[i]; const Track& k = trackOf(t); const ac::scope::Raw& s = t.before.raw;
        for (unsigned n = req.item[i].first; n < req.item[i].first + req.item[i].positions; ++n) {
            const uintptr_t clone = ftarget(slotTable, s.object, "u.ev.clone"); if (!clone) return at(i, "audio_event_clone_gate_refused");
            wcall(); ++run.calls;
            const uintptr_t copy = reinterpret_cast<uintptr_t (*)(void*, int)>(callAddress(clone))(reinterpret_cast<void*>(s.object), 0);
            if (!copy) return at(i, "audio_event_clone_returned_null");
            // Do not position or hand Add a borrowed identity on a bad clone reply.
            uintptr_t owner = 0;
            if (nodeAt.at(copy) >= 0 || !is(copy, kEventVt) || !rdv(copy + ttp::kOwner, owner) || owner) {
                leaked("detached_audio_clone_identity_unverified"); return at(i, failure());
            }
            nodeAt.put(copy, n);
            const uintptr_t place = is(copy + ttp::kGeneric, kEventGenericVt) ? ftarget(slotTable, copy, "u.ev.setStart") : 0;
            if (!place) { leaked("audio_event_clone_of_unknown_class"); return at(i, failure()); }
            wcall(); ++run.calls;
            reinterpret_cast<void (*)(void*, double)>(callAddress(place))(reinterpret_cast<void*>(copy), copyNative[n]);
            const bool same = detachedPayload(copy, positioned) && copyOf(s, positioned.raw, copyNative[n]) &&
                              (!s.model || (positioned.raw.model != s.model && nodeAt.at(positioned.raw.model) < 0));
            // The queue takes the clone in every case: an aggregate that is not submitted frees what it holds.
            if (!addEvent(k, copy + ttp::kGeneric, i, copySeconds[n])) return at(i, failure());
            if (!same) return at(i, "detached_audio_copy_payload_differs_from_its_source");
            if (positioned.raw.model) nodeAt.put(positioned.raw.model, n);
            job.created[job.creates - 1].after = positioned;   // addEvent can grow the array; never hold an element across Add
        }
    }
    return nullptr;
}
static const char* duplicatePrecommit() {
    // The source token includes the model identity but not its point list,
    // observer or owner. An Add can also affect an earlier queued clone.
    static constexpr const char* changed = "queued_audio_add_identity_or_full_graph_changed_no_submit";
    static ac::Frame now;
    if (job.creates != req.positions) return changed;
    for (unsigned i = 0; i < job.targets; ++i) {
        const auto& s = job.target[i].before.raw;
        if (s.model && (!emptyModelServed() ||
            !ownedVolumeModel(s,job.target[i].id,ModelPhase::Source,&sourceEnds[i]))) return at(i, changed);
        for (unsigned n = req.item[i].first; n < req.item[i].first + req.item[i].positions; ++n) {
            const Created& c = job.created[n];
            if (!c.clone || c.source != i || c.id != c.after.raw.event || !detachedPayload(c.after.raw.object, now) ||
                !sameDetachedPayload(c.after, now)) return at(i, changed);
        }
    }
    return nullptr;
}
static const char* duplicateCompare() {
    static ac::Frame copy;
    for (unsigned i = 0; i < job.targets; ++i) if (const char* d = differenceById312(job.target[i].before, job.target[i].after, ac::kNothing)) return at(i, d);
    for (unsigned c = 0; c < job.creates; ++c) {
        const Created& n = job.created[c]; const ac::Frame& s = job.target[n.source].before; copy = n.after;
        if (!((copy.raw.flags ^ s.raw.flags) & kCopyFlags & ~kCopyReported)) copy.raw.flags = s.raw.flags;
        if (const char* d = differenceById312(s, copy, ac::kIdentity | ac::kStart | ac::kStartMode | ac::kFadeIn | ac::kFadeOut | ac::kAttributes | ac::kSnap)) return at(n.source, d);
        if (s.raw.model && (copy.raw.model==s.raw.model ||
            !ownedVolumeModel(copy.raw,n.id,ModelPhase::Bound,&cloneEnds[c])))
            return at(n.source,"copy_volume_curve_owner_unverified");
        // differenceById312 above already checked the stored length and duration
        // domain. Subtracting late project positions loses precision and can reject
        // an exact 0.84 s copy. The destination start is the new value to check.
        if (!ac::closeSeconds(copy.seconds.start, n.seconds)) return at(n.source, "copy_is_not_at_the_requested_time");
    }
    return nullptr;
}
static void duplicateMembers(FILE* f, bool submitted) {
    emitFailedItem(f, submitted);
    if (!req.batch) { fputs(",\"source_event_ref\":", f); emitRef(f, job.target[0].id); fprintf(f, ",\"requested_seconds\":%.17g", req.position[0]); }
    fputs(",\"requested_seconds_all\":[", f); for (unsigned k = 0; k < req.positions; ++k) fprintf(f, "%s%.17g", k ? "," : "", req.position[k]);
    fputc(']', f);
    if (!submitted) return;
    const bool made = job.afterRead && !flow.effect;
    fputs(",\"new_event_ref\":", f); if (made) emitRef(f, job.created[0].id); else fputs("null", f);
    fputs(",\"new_event_refs\":[", f); for (unsigned c = 0; made && c < job.creates; ++c) { if (c) fputc(',', f); emitRef(f, job.created[c].id); }
    fputs("],\"new_event_state_tokens\":[", f); for (unsigned c = 0; made && c < job.creates; ++c) fprintf(f, "%s\"%s\"", c ? "," : "", job.created[c].after.token);
    fputs("],\"after\":", f); if (made) emitEvent(f, job.created[0].after); else fputs("null", f);
    const bool rows = job.creates <= ac::kMaxCopyRows;   // a longer list would not fit the reply buffer; references and tokens are above
    fprintf(f, ",\"copies_omitted\":%u,\"copies\":[", rows ? 0u : job.creates);
    for (unsigned c = 0; made && rows && c < job.creates; ++c) {
        const Created& n = job.created[c]; fputs(c ? ",{\"source_event_ref\":" : "{\"source_event_ref\":", f); emitRef(f, job.target[n.source].id); fputs(",\"event_ref\":", f); emitRef(f, n.id);
        fprintf(f, ",\"start_seconds\":%.17g,\"end_seconds\":%.17g,\"start_mode_set_by_host\":%u,\"carried\":{\"fade_in\":%s,\"fade_out\":%s,\"attributes\":%d,\"locked\":%s,\"grouped\":%s,\"crossfade_linked\":%s", n.after.seconds.start, n.after.seconds.end,
                n.after.raw.priorityStart, jb(ac::hasFade(n.after, 0)), jb(ac::hasFade(n.after, 1)), n.after.attributes, jb((n.after.raw.flags & ac::kLocked) != 0), jb((n.after.raw.flags & ac::kGrouped) != 0), jb(ac::linked(n.after)));
        if (job.target[n.source].before.raw.model) {
            fputs(",\"volume_curve\":{\"via\":\"host_clone\",\"point_values_verified\":false",f);
            if (sourceEnds[n.source]==CurveEnds::Both && cloneEnds[c]==CurveEnds::None)
                fputs(",\"observation\":\"source_list_has_endpoints_copy_list_empty\"",f);
            fputc('}',f);
        }
        fputs("}}",f);
    }
    fputc(']', f);
}
static void opDuplicate(FILE* f, const char* args) {
    if (!fill(ac::Kind::Duplicate, ac::parseDuplicate(args, req))) return refuse15(f, "explicit_Audio_event_positions_and_state_token_required");
    static const Operation op = {ac::Kind::Duplicate, L"Codex Audio Event duplicate", false, "audio_duplicate_request_id", "stale_or_unqualified_audio_duplicate_source", "submitted_audio_duplicate_effect_or_history_unverified",
                                 &duplicateCheck, &duplicateQueue, &duplicateCompare, &duplicateMembers, &duplicatePrecommit};
    execute(f, op, req.scope.pid, req.scope.root);
}
