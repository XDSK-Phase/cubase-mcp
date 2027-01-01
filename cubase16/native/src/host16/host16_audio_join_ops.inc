#pragma once
// P9 batch 2: audio event fades, crossfade, split, and the fades read. Inside wr::ae, on the shared sequence of batch 1
// (execute() / control(), host16_audio_edit_run.inc): one request = one aggregate = one Submit = one history entry.
static aj::Request join;                // join.item[i] belongs to job.target[i]; a split may add crossfade partners behind them
static bool fillJoin(ac::Kind kind, bool parsed) {
    if (!parsed) return false;
    open(kind);
    for (unsigned i = 0; i < join.items; ++i) if (!job.addTarget(join.item[i].id, ac::Path{}, join.item[i].token)) return false;
    return true;
}
static bool ofClass(uintptr_t object, const char* rtti, uint32_t offset = 0) {
    uintptr_t vt = 0; const char* why = nullptr; return object && rdv(object, vt) && rc::rttiIs(state.report.image, vt, rtti, offset, Reader{}, &why);
}

// ── fades ──
static constexpr const char* kFadeMake[2] = {"u.fade.in.make", "u.fade.out.make"};
// P440. The length and curve commands are different classes. Only
// length is changed on a non-default active curve. Do not clear, replace
// or take ownership of a curve or any of its points.
static constexpr ac::CommandClass lengths440[2]={
    {".?AVMFadeInLengthCommand@Steinberg@@",0x41b8e18,0x41b8f28,8},
    {".?AVMFadeOutLengthCommand@Steinberg@@",0x41b9280,0x41b9390,8}
};
static bool resizable440(const ac::Frame& v,unsigned side) {
    const auto& d=v.fade[side];
    const auto& c=d.curve[0];
    if (!d.object || !c.object ||
        (!c.pointCount440 && !(warp435::linkedSide441(v,side) && aj::linear(c,side))) ||
        c.length>v.raw.length ||
        c.px[0]!=0 || !aj::sameFadeEnd465(c.px[1],c.length) || c.py[0]!=(side==aj::kOut?1:0) ||
        c.py[1]!=(side==aj::kOut?0:1)) return false;
    // A retained slot or the other end cannot share the mutable duration.
    return c.object!=d.curve[1].object && c.object!=v.fade[1-side].curve[0].object &&
           c.object!=v.fade[1-side].curve[1].object;
}
struct FadePlan { bool change[2]; bool lengthOnly440[2]; double length[2]; ac::Curve curve[2]; uintptr_t clear[2], finalCommand[2]; };   // length in source samples; 0 = no fade
static FadePlan fadePlan[ac::kMaxTargets];
static unsigned fadeLeading454=0;
static bool changeGain454(unsigned i) {
    return join.item[i].setGain && !ac::bits(ac::linearGain(join.item[i].gainDb),job.target[i].before.raw.gain);
}
static bool changeMute454(unsigned i) {
    return join.item[i].setMute && join.item[i].mute!=((job.target[i].before.raw.flags&ac::kMuted)!=0);
}
static const char* fadesCheck() {
    failedItem = -1; memset(fadePlan, 0, sizeof(fadePlan)); bool any = false;
    for (unsigned s = 0; s < 2; ++s) { if (!fixedTarget(kFadeMake[s])) return failure(); if (!commandClassOk(aj::kFadeCommand[s])) return "audio_command_class_differs"; }
    for (unsigned i = 0; i < join.items; ++i) {
        const ac::Frame& v = job.target[i].before; const double scale = aj::secondsPerUnit(v);
        if (ac::linked(v)) return at(i, "fresh_unlocked_audio_event_without_crossfade_links_required");
        if (changeGain454(i)||changeMute454(i)) {
            if (v.raw.gain<0) return at(i,"stale_or_unqualified_audio_properties_target");
            any=true;
        }
        if (!(scale > 0)) return at(i, "exact_direct_audio_track_context_and_effective_sample_duration_required");
        for (unsigned s = 0; s < 2; ++s) {
            if (!join.item[i].set[s]) continue;
            const double length = join.item[i].seconds[s] / scale;
            if (!std::isfinite(length) || length > v.raw.length) return at(i, "fade_cannot_exceed_current_clip_span");
            const ac::Fade& d = v.fade[s];
            if (length == 0 && !d.curve[0].object) continue;   // no active fade: no command, keep both slots in the frame comparison
            if (length>0 && resizable440(v,s)) {
                if (!commandClassOk(lengths440[s])) return at(i,"fade_length_class_unconfirmed");
                fadePlan[i].lengthOnly440[s]=true;
            } else if (!aj::editableLinearFade(d,s))
                return at(i,"unsupported_fade_shape_or_shared_saved_curve");
            fadePlan[i].length[s] = length; fadePlan[i].change[s] = length != aj::fadeLength(v, s); any = any || fadePlan[i].change[s];
        }
    }
    return any ? nullptr : kNoChange;
}
static const char* queueFade(const Target& t, FadePlan& p, unsigned side, bool clearing) {
    uintptr_t curve = 0;
    if (!clearing && p.length[side] > 0) {
        const uintptr_t make = fixedTarget(kFadeMake[side]); if (!make) return failure();
        wcall(); ++run.calls;
        curve = reinterpret_cast<uintptr_t>(reinterpret_cast<void* (*)(double)>(callAddress(make))(p.length[side]));
        if (!curve) return "native_detached_linear_curve_readback_failed";
        if (!is(curve, kLinearVt)) { leaked("audio_fade_curve_of_unknown_class"); return failure(); }
    }
    // Our one curve reference goes to the command, the command to the aggregate: an unsubmitted aggregate frees both.
    const uintptr_t m = commandFromParts(aj::kFadeCommand[side], t.before.raw.object, trackOf(t).owner, &curve, sizeof(curve));
    if (!m) { if (curve) leaked("audio_fade_curve_not_taken_by_a_command"); return failure(); }
    // Snapshot while the command still owns the detached curve, before any host queue folding.
    const bool valid = !curve || (readCurve(curve, p.curve[side]) && aj::linear(p.curve[side], side) && ac::bits(p.curve[side].length, p.length[side]));
    if (!enqueue(m)) return failure();   // invalid payloads are released with the unsubmitted aggregate too
    if (clearing) p.clear[side] = m; else p.finalCommand[side] = m;
    return valid ? nullptr : "native_detached_linear_curve_readback_failed";
}
static const char* queueFadeSet436(unsigned n436) {
    for (unsigned i = 0; i < n436; ++i) for (unsigned s = 0; s < 2; ++s) {
        FadePlan& p = fadePlan[i]; const Target& t = job.target[i];
        if (!p.change[s]) continue;
        if (p.lengthOnly440[s]) {
            if (!aggregateReady() || !resizable440(t.before,s)) return at(i,"fade_length_target_changed");
            const double value=p.length[s];
            if (!(value>0.0) || !std::isfinite(value)) return at(i,"invalid_fade_length");
            const auto cmd=commandFromParts(lengths440[s],t.before.raw.object,trackOf(t).owner,&value,sizeof(value));
            if (!cmd || !enqueue(cmd)) return at(i,failure());
            p.finalCommand[s]=cmd;
            continue;
        }
        // A curve alone can inherit the old active duration. Do not clear a dormant slot.
        if (p.length[s] > 0 && t.before.fade[s].curve[0].object)
            if (const char* why = queueFade(t, p, s, true)) return at(i, why);
        if (const char* why = queueFade(t, p, s, false)) return at(i, why);
    }
    return nullptr;
}
// Only the new two-command replacement needs a queue witness. The complete mixed batch must
// still contain the exact commands in order, including the null payload preceding each new curve.
static const char* verifyFadeSet436(unsigned n436,unsigned skip436) {
    bool replacing = false;
    for (unsigned i = 0; i < n436; ++i) if (fadePlan[i].clear[0] || fadePlan[i].clear[1] ||
        (fadePlan[i].change[0] && fadePlan[i].lengthOnly440[0]) ||
        (fadePlan[i].change[1] && fadePlan[i].lengthOnly440[1])) { replacing = true; break; }
    if (!replacing) return nullptr;
    namespace mc = host16_part_stretch;
    uintptr_t macro = 0, node = 0, tail = 0, previous = 0;
    int32_t count = 0;
    if (!rdv(job.aggregate + wf::kAggMacro, macro) || !macro ||
        !holds(macro, state.base + mc::kMacroVt) || !holds(macro + 0x10, state.base + mc::kMacroVt16) ||
        !holds(macro + mc::kMacroList, state.base + mc::kMacroListVt) ||
        !rdv(macro + mc::kMacroList + mc::kListCount, count) || count <= 0 || static_cast<unsigned>(count) != job.commands ||
        !rdv(macro + mc::kMacroList + mc::kListHead, node) || !rdv(macro + mc::kMacroList + mc::kListTail, tail))
        return "fade_replacement_queue_missing_or_folded";
    if (skip436>=job.commands) return "fade_replacement_prefix_changed";
    for (unsigned step436=0;step436<skip436;++step436) {
        uintptr_t next436=0;
        if (!node || !holds(node + 0x10, previous) || !rdv(node + mc::kNodeNext,next436))
            return "fade_replacement_prefix_changed";
        previous=node;
        node=next436;
    }
    for (unsigned i = 0; i < n436; ++i) for (unsigned s = 0; s < 2; ++s) {
        const FadePlan& p = fadePlan[i]; const Target& t = job.target[i];
        if (!p.change[s]) continue;
        const auto& type = p.lengthOnly440[s]?lengths440[s]:aj::kFadeCommand[s];
        auto consume = [&](uintptr_t command, uintptr_t payload) {
            uintptr_t next = 0;
            if (!node || !command || !holds(node + 0x10, previous) || !holds(node + mc::kNodeItem, command) ||
                !holds(command, state.base + type.vt) || !holds(command + 0x10, state.base + type.vt10) ||
                !holds(command + 0x20, uint16_t{1}) || !holds(command + 0x28, t.before.raw.object) ||
                !holds(command + 0x30, trackOf(t).owner) || !holds(command + 0x38, payload) ||
                !rdv(node + mc::kNodeNext, next)) return false;
            previous = node; node = next;
            return true;
        };
        if (p.lengthOnly440[s]) {
            uintptr_t value=0;
            static_assert(sizeof(value)==sizeof(p.length[s]), "W11 length is a sample count stored as a double");
            memcpy(&value,&p.length[s],sizeof(value));
            if (p.clear[s] || !consume(p.finalCommand[s],value)) return at(i,"fade_length_queue_changed");
            continue;
        }
        if ((p.clear[s] && !consume(p.clear[s], 0)) || !consume(p.finalCommand[s], p.curve[s].object))
            return at(i, "fade_replacement_command_order_or_payload_changed");
    }
    return !node && previous == tail ? nullptr : "fade_replacement_queue_tail_changed";
}
static const char* compareFadeSides436(unsigned i) {
    static constexpr const char* kDiffers[2] = {"fade_in_differs_from_the_request", "fade_out_differs_from_the_request"};
        const Target& t = job.target[i]; const FadePlan& p = fadePlan[i];
        for (unsigned s = 0; s < 2; ++s) {
            const ac::Fade& d = t.after.fade[s];
            if (!p.change[s]) continue;
            if (!ac::sameCurve(t.before.fade[s].curve[1], d.curve[1], false))
                return at(i, s == aj::kIn ? "saved_fade_in_changed_during_active_edit" : "saved_fade_out_changed_during_active_edit");
            if (p.lengthOnly440[s]) {
                const auto& was=t.before.fade[s];
                const auto& a=was.curve[0];
                const auto& b=d.curve[0];
                if (!b.object) return at(i,"active_fade_missing_after_length_edit");
                if (b.mode!=a.mode) return at(i,"fade_mode_changed_during_length_edit");
                if (b.pointCount440!=a.pointCount440) return at(i,"fade_point_projection_changed_during_length_edit");
                if (!resizable440(t.after,s) || d.vt!=was.vt || d.raw!=was.raw)
                    return at(i,"fade_wrapper_or_endpoints_changed_during_length_edit");
                if (a.pointCount440 && !ac::bits(a.shape440,b.shape440))
                    return at(i,"fade_shape_changed_during_length_edit");
                if (!ac::closeSeconds(b.length,p.length[s])) return at(i,kDiffers[s]);
                continue;
            }
            if (!aj::editableLinearFade(d, s) ||
                (p.length[s] > 0 ? !d.object || !ac::sameCurve(d.curve[0], p.curve[s], false) : d.curve[0].object != 0))
                return at(i, kDiffers[s]);
        }
    return nullptr;
}
static const char* fadesCompare() {
    for (unsigned i = 0; i < join.items; ++i) {
        const Target& t = job.target[i]; const FadePlan& p = fadePlan[i];
        const bool gain=changeGain454(i), mute=changeMute454(i);
        if (const char* d = differenceById312(t.before,t.after,(p.change[0]?ac::kFadeIn:0u) |
                (p.change[1]?ac::kFadeOut:0u) | (gain?ac::kGain:0u) | (mute?ac::kMute:0u))) return at(i,d);
        if (gain && !ac::bits(t.after.raw.gain,ac::linearGain(join.item[i].gainDb))) return at(i,"event_gain_differs_from_the_request");
        if (mute && join.item[i].mute!=((t.after.raw.flags&ac::kMuted)!=0)) return at(i,"event_mute_differs_from_the_request");
        if (const char* reason436=compareFadeSides436(i)) return reason436;
    }
    return nullptr;
}
static const char* fadesQueue() {
    for (unsigned i=0;i<join.items;++i) {
        const auto& row=join.item[i];
        if (const char* why=queueLevel454(i,changeGain454(i),row.gainDb,changeMute454(i),row.mute)) return why;
    }
    fadeLeading454=job.commands;
    return queueFadeSet436(join.items);
}
static const char* fadesPrecommit() { return verifyFadeSet436(join.items,fadeLeading454); }
// P436. Shared W11 objects and submission. Do not acquire another aggregate.
// The property planner clears the marker before the first row. Only a request
// with a verified active fade uses fadePlan, after clearing all its own rows.
namespace warp435 {
static const char* prepare436(unsigned i) {
    const auto& v=job.target[i].before;
    if (!v.fade[0].curve[0].object && !v.fade[1].curve[0].object) return nullptr;
    if (!(aj::secondsPerUnit(v)>0.0)) return "stretch_fade_duration_domain_unobserved";
    if (!hasFades436) {
        for (unsigned j436=0;j436<job.targets;++j436) fadePlan[j436]={};
        hasFades436=true;
    }
    for (unsigned side436=0;side436<2;++side436) {
        if (linkedSide441(v,side436)) continue;
        const auto& fade436=v.fade[side436];
        if (!fade436.curve[0].object) continue;
        if (resizable440(v,side436)) {
            if (!commandClassOk(lengths440[side436])) return "fade_length_class_unconfirmed";
            fadePlan[i].lengthOnly440[side436]=true;
            fadePlan[i].change[side436]=true;
            continue;
        }
        if (!aj::editableLinearFade(fade436,side436))
            return "stretch_fade_shape_or_saved_curve_unverified";
        if (fade436.curve[0].length>v.raw.length)
            return "stretch_fade_exceeds_source_event_span";
        if (!fixedTarget(kFadeMake[side436])) return failure();
        if (!commandClassOk(aj::kFadeCommand[side436])) return "audio_command_class_differs";
        fadePlan[i].change[side436]=true;
    }
    return nullptr;
}
static unsigned mask436(unsigned i) {
    if (!hasFades436) return 0u;
    const auto& f436=fadePlan[i];
    return (f436.change[0]?ac::kFadeIn:0u) | (f436.change[1]?ac::kFadeOut:0u);
}
static const char* scaleFades436() {
    if (!hasFades436) return nullptr;
    // Count only this request's already queued operations. Every fade pair
    // follows this prefix in one contiguous suffix owned by the same macro.
    leading436=job.commands;
    for (unsigned i=0;i<job.targets;++i) {
        if (!mask436(i)) continue;
        const auto& v=job.target[i].before;
        const auto& geometry436=plan[i].values;
        for (unsigned side436=0;side436<2;++side436) {
            auto& f436=fadePlan[i];
            if (!f436.change[side436]) continue;
            const auto& c436=v.fade[side436].curve[0];
            // Use the actual accepted end. A whole-event fade scaled from a
            // fractional sample request must end at that same accepted edge.
            const double value436=(c436.length/v.raw.length)*geometry436.length;
            if (!(value436>0.0) || !std::isfinite(value436) || value436>geometry436.length)
                return at(i,"stretch_fade_duration_unrepresentable");
            f436.length[side436]=value436;
            f436.change[side436]=value436!=c436.length;
        }
    }
    if (const char* why=scaleCross441()) return why;
    return queueFadeSet436(job.targets);
}
static const char* verifyFades436() {
    return hasFades436?verifyFadeSet436(job.targets,leading436):nullptr;
}
static const char* compareFades436(unsigned i) {
    if (!mask436(i)) return nullptr;
    return compareFadeSides436(i);
}
} // namespace warp435
static uintptr_t fadePeer(const ac::Frame& v, bool next) {
    uintptr_t peer = 0;
    for (int i = 0; i < v.attributes; ++i) {
        const auto& a = v.attribute[i];
        if (a.key != (next ? ac::kLinkNext : ac::kLinkPrevious)) continue;
        if (peer || a.kind != 3 || a.type != (next ? aj::kLinkNextType : aj::kLinkPreviousType) ||
            !a.raw || a.raw == v.raw.object || a.raw > UINTPTR_MAX - ttp::kGeneric) return 0;
        peer = static_cast<uintptr_t>(a.raw) + ttp::kGeneric;
    }
    return peer;
}
static void emitFades(FILE* f, const ac::Frame& v, bool slots = false, bool includeLevel = false) {   // 15 emitFades
    static constexpr const char* kSide[2] = {"in", "out"}; const double scale = aj::secondsPerUnit(v);
    fputs("{\"event_ref\":", f); emitRef(f, v.raw.event); fprintf(f, ",\"state_token\":\"%s\",\"crossfade_linked\":%s", v.token, jb(ac::linked(v)));
    if (includeLevel) { fputc(',',f); a9::emitPropertyFields(f,v.raw); }
    fputs(",\"crossfade_next_ref\":", f); if (const auto peer = fadePeer(v, true)) emitRef(f, peer); else fputs("null", f);
    fputs(",\"crossfade_previous_ref\":", f); if (const auto peer = fadePeer(v, false)) emitRef(f, peer); else fputs("null", f);
    for (unsigned s = 0; s < 2; ++s) {
        const ac::Curve& c = v.fade[s].curve[0]; const bool linear = aj::linear(c, s);
        fprintf(f, ",\"fade_%s_seconds\":", kSide[s]);
        if (!c.object) fputc('0', f); else if ((linear || c.pointCount440) && scale > 0) fprintf(f, "%.17g", c.length * scale); else fputs("null", f);
        fprintf(f, ",\"fade_%s_curve_shape\":%s", kSide[s],
                linear ? "\"linear\"" : c.pointCount440 ? "\"point_curve\"" : "null");
        if (c.pointCount440)
            fprintf(f,",\"fade_%s_point_count\":%u,\"fade_%s_mode\":%u",kSide[s],c.pointCount440,kSide[s],c.mode);
    }
    // Inspect only. Neither the active length nor the compact batch replies include a dormant curve.
    if (slots) {
        fputs(",\"fade_slots\":{", f);
        for (unsigned s = 0; s < 2; ++s) {
            const ac::Fade& d = v.fade[s];
            const ac::Curve& live = d.curve[0];
            const ac::Curve& saved = d.curve[1];
            if (s) fputc(',', f);
            fprintf(f, "\"%s\":", kSide[s]);
            if (!d.object) { fputs("null", f); continue; }
            const double seconds = saved.length * scale;
            fprintf(f, "{\"active\":%s,\"default_coefficient\":%s,\"saved\":%s,\"shared_curve\":%s,"
                       "\"saved_linear\":%s,\"saved_direction\":%s,\"saved_seconds\":",
                    jb(live.object != 0), jb(d.raw == ac::kEmptyFadeRaw), jb(saved.object != 0),
                    jb(saved.object && live.object == saved.object), jb(saved.object && saved.linear),
                    aj::linear(saved, aj::kIn) ? "\"in\"" : aj::linear(saved, aj::kOut) ? "\"out\"" : "null");
            if (saved.object && saved.linear && std::isfinite(seconds) && seconds > 0) fprintf(f, "%.17g", seconds);
            else fputs("null", f);
            fputc('}', f);
        }
        fputc('}', f);
    }
    fputc('}', f);
}
static void fadesMembers(FILE* f, bool submitted) {
    emitFailedItem(f, submitted);
    if (submitted) fprintf(f, ",\"changed\":%s", jb(job.afterRead && !flow.zero));
    fputs(join.batch ? ",\"items\":[" : ",\"after\":", f);
    for (unsigned i = 0; i < join.items; ++i) {
        if (i) fputc(',', f);
        const bool combo=join.item[i].setGain||join.item[i].setMute;
        if (!submitted) emitFades(f, job.target[i].before,false,combo); else if (job.afterRead) emitFades(f, job.target[i].after,false,combo); else fputs("null", f);
    }
    if (join.batch) fputc(']', f);
    // A curve command can be accepted without changing the duration. Use snapshots, never dereference old objects.
    if (submitted && job.afterRead && flow.effect && failedItem >= 0 && static_cast<unsigned>(failedItem) < join.items) {
        const unsigned i = static_cast<unsigned>(failedItem);
        const Target& t = job.target[i]; const FadePlan& p = fadePlan[i];
        fprintf(f, ",\"fade_observation\":{\"item\":%u,\"event_ref\":", i); emitRef(f, t.id);
        for (unsigned s = 0; s < 2; ++s) if (p.change[s]) {
            const ac::Fade& was = t.before.fade[s]; const ac::Fade& now = t.after.fade[s];
            const ac::Curve& old = was.curve[0]; const ac::Curve& seenActive = now.curve[0];
            auto samples = [&](const ac::Curve& curve) {
                if (!curve.object) fputc('0', f);
                else if (curve.pointCount440 || aj::linear(curve, s)) fprintf(f, "%.17g", curve.length);
                else fputs("null", f);
            };
            fprintf(f, ",\"%s\":{\"requested_samples\":%.17g,\"before_samples\":", s ? "out" : "in", p.length[s]);
            samples(old); fputs(",\"after_samples\":", f); samples(seenActive);
            fprintf(f, ",\"same_as_before_object\":%s,\"same_as_staged_object\":%s,"
                       "\"same_as_before_curve\":%s,\"matches_staged_payload\":%s,"
                       "\"saved_before\":%s,\"saved_after\":%s,\"saved_unchanged\":%s}",
                    jb(seenActive.object && seenActive.object == old.object),
                    jb(seenActive.object && seenActive.object == p.curve[s].object),
                    jb(ac::sameCurve(old, seenActive, false)), jb(ac::sameCurve(p.curve[s], seenActive, true)),
                    jb(was.curve[1].object != 0), jb(now.curve[1].object != 0),
                    jb(ac::sameCurve(was.curve[1], now.curve[1], false)));
        }
        fputc('}', f);
    }
}
static void opFades(FILE* f, const char* args) {
    if (!fillJoin(ac::Kind::Fades, aj::parseFades(args, join))) return refuse15(f, "explicit_audio_fade_lengths_linear_shape_and_state_token_required");
    static const Operation op = {ac::Kind::Fades, L"Codex Audio Event fades", false, "audio_fades_request_id", "fresh_unlocked_audio_event_without_crossfade_links_required", "submitted_audio_fade_effect_or_history_unverified",
                                 &fadesCheck, &fadesQueue, &fadesCompare, &fadesMembers, &fadesPrecommit};
    execute(f, op, join.scope.pid, join.scope.root);
}
static void inspectFades(FILE* f, const char* args) {   // 15 inspect_audio_event_fades: one event, two equal frames, no edit
    static Registry g; ac::Text s{args, strlen(args)}; ac::Scope scope{}; uintptr_t id = 0;
    if (const char* closed = tokenClosed()) return refuse15(f, closed, closed == kProfileOff ? kProfileResolver : gateResolver(closed));
    if (!ac::head(s, scope) || !ac::take(s, "event_id=") || !ac::reference(s, id) || scope.pid != GetCurrentProcessId()) return refuse15(f, "explicit_current_audio_fade_pid_root_and_event_required");
    if (const char* refusal = hostCallRefusal()) return refuse15(f, refusal);
    if (!guardedRegistry(g) || g.activeRoot != scope.root) return refuse15(f, "expected_active_root_mismatch");
    const unsigned long long callsBefore = state.hostCalls; const char* why = observe(scope.root, id, ac::Path{});
    fprintf(f, "\"ok\":%s,\"read_only\":true,\"two_scoped_snapshots_stable\":%s,\"history_unchanged\":%s,\"native_mutation_calls\":0,\"error\":", jb(!why), jb(!why), jb(!why)); js(f, why);
    if (why && gateLog.id) { fputs(",\"gate\":", f); emitGateLog(f, true); }
    fputs(",\"properties\":", f); if (why) fputs("null", f); else emitFades(f, seen, true);
    fputc(',', f); emitLedger(f); fprintf(f, ",\"host_calls_this_request\":%llu,\"host_verified_on_build\":false}", state.hostCalls - callsBefore);
}

// ── crossfade: one host command that holds four ──
struct { ac::Curve curve[2]; double length[2], overlap; } cross;   // 0 = fade out of the left event, 1 = fade in of the right event
// Compare only the captured pair. No host calls or retained pointers across requests.
static bool independentCrossfadeSlot(const ac::Frame& own, const ac::Frame& peer, unsigned side) {
    const ac::Curve& saved = own.fade[side].curve[1];
    if (!saved.object) return true;
    for (const auto& end : own.fade) for (const auto& c : end.curve)
        if (&c != &saved && c.object == saved.object) return false;
    for (const auto& end : peer.fade) for (const auto& c : end.curve)
        if (c.object == saved.object) return false;
    return true;
}
static bool vacantCrossfadeEnd(const ac::Frame& own, const ac::Frame& peer, unsigned side) {
    const ac::Fade& d = own.fade[side];
    return !d.curve[0].object && aj::editableLinearFade(d, side) && independentCrossfadeSlot(own, peer, side);
}
// P453. A new pair occupies left.out and right.in. A validated link
// on the opposite end stays in place. Remove Fades affects both ends.
static const char* crossAttrs453(const ac::Frame& f, bool left, uintptr_t peer, bool remove) {
    if (!fp424::pitch(f).known) return "invalid_or_duplicate_pitch_attribute";
    if (!fp424::stretch435(f).known) return "invalid_or_duplicate_stretch_attribute";
    bool inner=false;
    for (int i=0;i<f.attributes;++i) {
        const auto& a=f.attribute[i];
        if (a.key==p433::kPitF || a.key==fp424::kStrF435) continue;
        if (a.key!=ac::kLinkNext && a.key!=ac::kLinkPrevious) return "unverified_non_time_pitch_attribute";
        const bool next=a.key==ac::kLinkNext;
        if (next==left) {
            if (!remove) return left ? "left_out_already_linked" : "right_in_already_linked";
            if (inner || a.kind!=3 || a.type!=(next?aj::kLinkNextType:aj::kLinkPreviousType) ||
                !peer || a.raw!=peer || peer==f.raw.object) return "crossfade_link_not_unique_or_wrong_peer";
            inner=true;
        } else {
            if (remove) return left ? "Remove_Fades_would_affect_left_in_link" : "Remove_Fades_would_affect_right_out_link";
            // fadePeer also rejects duplicate keys, wrong types and self-links.
            if (!fadePeer(f,next) || a.raw==peer || !f.fade[next?aj::kOut:aj::kIn].curve[0].object)
                return left ? "left_in_link_unverified" : "right_out_link_unverified";
        }
    }
    return remove && !inner ? "crossfade_partner_link_missing" : nullptr;
}

// The array itself may grow. Exactly one new link must have been inserted,
// with every old row (including the outer link) still intact, in order.
static bool addedLink453(const ac::Frame& a, const ac::Frame& b, bool next, uintptr_t peer) {
    if (b.attributes!=a.attributes+1 || !peer || peer==a.raw.object) return false;
    int j=0;
    bool found=false;
    for (int i=0;i<b.attributes;++i) {
        const auto& x=b.attribute[i];
        if (x.key==(next?ac::kLinkNext:ac::kLinkPrevious)) {
            if (found || x.kind!=3 || x.type!=(next?aj::kLinkNextType:aj::kLinkPreviousType) || x.raw!=peer) return false;
            found=true;
            continue;
        }
        if (j>=a.attributes) return false;
        const auto& y=a.attribute[j++];
        if (x.object!=y.object || x.vt!=y.vt || x.key!=y.key || x.type!=y.type || x.kind!=y.kind || x.raw!=y.raw)
            return false;
    }
    return found && j==a.attributes;
}
static double overlap453(const ac::Frame& l, const ac::Frame& r) {
    return std::fmax(0.0, std::fmin(l.seconds.end,r.seconds.end)-std::fmax(l.seconds.start,r.seconds.start));
}
static const char* crossfadeCheck() {
    const Target &l=job.target[0], &r=job.target[1];
    if (!fixedTarget("u.xfade.ctor")) return failure();
    cross.overlap=overlap453(l.before,r.before);
    auto reject=[](const char* why,int item=-1) -> const char* {
        static char detail[320];
        besideError=why;
        snprintf(detail,sizeof(detail),"fresh_unlinked_partially_overlapping_audio_pair_on_same_track_required: %s%s (overlap_seconds=%.17g)",
                 item==0?"left: ":item==1?"right: ":"",why,cross.overlap);
        return item<0 ? detail : at(static_cast<unsigned>(item),detail);
    };
    if (l.track!=r.track) return reject("different_tracks");
    if (!aj::partialOverlap(l.before,r.before)) {
        if (!(l.before.seconds.start<r.before.seconds.start)) return reject("left_must_start_before_right");
        if (!(r.before.seconds.start<l.before.seconds.end)) return reject("no_positive_overlap");
        return reject("right_must_extend_past_left_end");
    }
    for (int i=0;i<2;++i) {
        const auto& own=job.target[i].before;
        const auto& peer=job.target[1-i].before;
        const unsigned side=i?aj::kIn:aj::kOut;
        if (const char* why=crossAttrs453(own,i==0,peer.raw.object,false)) return reject(why,i);
        if (!vacantCrossfadeEnd(own,peer,side)) {
            if (own.fade[side].curve[0].object) return reject(i?"right_in_active_fade":"left_out_active_fade",i);
            if (!independentCrossfadeSlot(own,peer,side)) return reject(i?"right_in_shared_saved_slot":"left_out_shared_saved_slot",i);
            return reject(i?"right_in_unverified_saved_slot":"left_out_unverified_saved_slot",i);
        }
        if (!(aj::secondsPerUnit(own)>0)) return reject("duration_unit_scale_unavailable",i);
    }
    return nullptr;
}
static bool nestedCommands(uintptr_t command) {   // fade out curve + length (left), fade in curve + length (right), exactly over the overlap
    static constexpr const char* kNested[4] = {".?AVMFadeOutCurveCommand@Steinberg@@", ".?AVMFadeOutLengthCommand@Steinberg@@", ".?AVMFadeInCurveCommand@Steinberg@@", ".?AVMFadeInLengthCommand@Steinberg@@"};
    uint16_t word = 0; int32_t count = 0; uintptr_t node = 0, tail = 0, previous = 0; const uintptr_t owner = trackOf(job.target[0]).owner;
    if (!rdv(command + 0x20, word) || word != 1 || !ofClass(command + 0x30, ".?AVCmDLinkedList@Steinberg@@") || !holds(command + 0x60, job.target[1].before.raw.object) || !rdv(command + 0x40, count) || count != 4 ||
        !rdv(command + 0x48, node) || !rdv(command + 0x50, tail)) return false;
    for (unsigned i = 0; i < 4; ++i) {
        const unsigned k = i / 2, side = k ? aj::kIn : aj::kOut; const ac::Frame& v = job.target[k].before; uintptr_t member = 0, next = 0, curve = 0;
        if (!node || !holds(node + 0x10, previous) || !rdv(node + 8, member) || !ofClass(member, kNested[i]) || !ofClass(member + 0x10, kNested[i], 0x10) || !rdv(member + 0x20, word) || word != 1 ||
            !holds(member + 0x28, v.raw.object) || !holds(member + 0x30, owner) || !rdv(node, next)) return false;
        if (!(i & 1)) { if (!rdv(member + 0x38, curve) || !curve || !readCurve(curve, cross.curve[k]) || !aj::linear(cross.curve[k], side)) return false; }
        else if (!rdv(member + 0x38, cross.length[k]) || !std::isfinite(cross.length[k]) || cross.length[k] <= 0 || cross.length[k] > v.raw.length ||
                 !ac::closeSeconds(cross.length[k] * aj::secondsPerUnit(v), cross.overlap)) return false;
        previous = node; node = next;
    }
    return !node && previous == tail && cross.curve[0].object != cross.curve[1].object;
}
static const char* crossfadeQueue() {
    const uintptr_t l = job.target[0].before.raw.object, r = job.target[1].before.raw.object; const Track& k = trackOf(job.target[0]);
    const uintptr_t ctor = fixedTarget("u.xfade.ctor"), m = ctor ? allocate(0x70) : 0; if (!m) return failure();
    wcall(); ++run.calls;
    void* made = reinterpret_cast<void* (*)(void*, void*, void*, void*, bool)>(callAddress(ctor))(reinterpret_cast<void*>(m), reinterpret_cast<void*>(l), reinterpret_cast<void*>(r), reinterpret_cast<void*>(contextPrimary(k)), false);
    if (!constructed(made, m, ".?AVMCrossfadeCommand@Steinberg@@", l, 0x58, k.owner, 0x68)) return failure();
    const bool payload = nestedCommands(m);
    if (!enqueue(m)) return failure();   // queued first: the aggregate owns the command and frees it when it is released unsubmitted
    return payload ? nullptr : "stock_nested_crossfade_commands_require_qualified_linear_presets_and_exact_overlap";
}
static const char* crossfadeCompare() {
    for (unsigned i = 0; i < 2; ++i) {
        const Target& t = job.target[i]; const unsigned side = i ? aj::kIn : aj::kOut; const ac::Fade& d = t.after.fade[side];
        if (const char* why = differenceById312(t.before, t.after, (i ? ac::kFadeIn : ac::kFadeOut) | ac::kLinks)) return at(i, why);
        if (!addedLink453(t.before, t.after, i == 0, job.target[1 - i].before.raw.object)) return at(i, "crossfade_partner_link_differs");
        if (!d.object || !aj::editableLinearFade(d, side) || d.curve[0].object != cross.curve[i].object || !ac::closeSeconds(d.curve[0].length, cross.length[i])) return at(i, "crossfade_curve_differs_from_the_command");
        // Slot 1 may no longer be present. An extant slot must still have its complete original payload.
        if (d.curve[1].object && (!ac::sameCurve(t.before.fade[side].curve[1], d.curve[1], true) ||
            !independentCrossfadeSlot(t.after, job.target[1 - i].after, side))) return at(i, "crossfade_saved_slot_changed_or_shared");
    }
    return nullptr;
}
static const char* crossfadeSavedState(const Target& t, unsigned side) {
    const auto& was = t.before.fade[side].curve[1]; const auto& now = t.after.fade[side].curve[1];
    if (!was.object) return now.object ? "new_after" : "none";
    if (!now.object) return "absent_after";
    if (!ac::sameCurve(was, now, true)) return "changed";
    return was.object == now.object ? "kept" : "equivalent_copy";
}
static void crossfadeSavedSlots(FILE* f) {
    const Target& l = job.target[0]; const Target& r = job.target[1];
    if (!job.afterRead || !(l.before.fade[aj::kOut].curve[1].object || r.before.fade[aj::kIn].curve[1].object ||
                            l.after.fade[aj::kOut].curve[1].object || r.after.fade[aj::kIn].curve[1].object)) return;
    fprintf(f, ",\"saved_slots\":{\"left_out\":\"%s\",\"right_in\":\"%s\"}",
            crossfadeSavedState(l, aj::kOut), crossfadeSavedState(r, aj::kIn));
}
static void crossfadeMembers(FILE* f, bool submitted) {
    emitFailedItem(f, submitted);
    fputs(",\"left_event_ref\":", f); emitRef(f, job.target[0].id); fputs(",\"right_event_ref\":", f); emitRef(f, job.target[1].id);
    if (!submitted) {
        const auto& l=job.target[0].before;
        const auto& r=job.target[1].before;
        if (l.complete && r.complete) fprintf(f,",\"overlap_seconds\":%.17g,\"same_track\":%s",
            overlap453(l,r),jb(job.target[0].track==job.target[1].track));
        return;
    }
    fprintf(f, ",\"nested_commands\":4,\"overlap_seconds\":%.17g,\"after\":", cross.overlap);
    if (!job.afterRead || flow.effect) { fputs("null", f); crossfadeSavedSlots(f); return; }
    fputs("{\"left\":", f); emitFades(f, job.target[0].after); fputs(",\"right\":", f); emitFades(f, job.target[1].after);
    crossfadeSavedSlots(f); fputc('}', f);
}
static void opCrossfade(FILE* f, const char* args) {
    // A stale token or a lock can refuse the pair before crossfadeCheck runs.
    failedItem = -1; memset(&cross, 0, sizeof(cross));
    if (!fillJoin(ac::Kind::Crossfade, aj::parseCrossfade(args, join))) return refuse15(f, "explicit_crossfade_pair_project_identity_and_event_state_tokens_required");
    static const Operation op = {ac::Kind::Crossfade, L"Codex Audio Event crossfade", false, "audio_crossfade_request_id", "fresh_unlinked_partially_overlapping_audio_pair_on_same_track_required", "submitted_native_crossfade_effect_or_history_unverified",
                                 &crossfadeCheck, &crossfadeQueue, &crossfadeCompare, &crossfadeMembers};
    execute(f, op, join.scope.pid, join.scope.root);
}

// ── split ──
struct SplitPlan { int left, right; };            // indices into job.created once the halves are found
static SplitPlan splitPlan[ac::kMaxTargets];
static ac::Path halfPath[ac::kMaxCreated];
// A grouped or locked source is split as Cubase's own Split does it (15 relaxedPair): the command may cut other members of the group too.
// Only the requested events are judged then, everything else is counted (Job::othersCounted). Otherwise a split watches the crossfade
// partners behind the requested targets (0 .. join.items - 1), which the host links to a half: read before, checked again before Submit,
// read after, covered by the undo comparison.
static struct { bool relaxed; unsigned partnersNotCompared, membersNotCompared; } along;
static bool watch(uintptr_t object, unsigned track, unsigned& k) {   // one more target; k = its index
    if (job.targets >= ac::kMaxTargets) return fail("too_many_crossfade_partners");
    k = job.targets; Target& t = job.target[k]; memset(&t, 0, sizeof(t)); t.id = object + ttp::kGeneric; t.track = track;
    if (!readTwice(t.before, job.track[track], t.id, false, true)) return false;
    memcpy(t.token, t.before.token, sizeof(t.token)); targetAt.put(object, k); ++job.track[track].targets; ++job.targets; return true;
}
// P441. Inside wr::ae, immediately after watch(). No unlink, no replacement
// curve, no UI. Both partner snapshots are part of the existing W11 job.
namespace warp435 {
struct Pair441 { unsigned left,right,request; };
static Pair441 pairs441[2*ac::kDirectProperties];
static unsigned count441=0;
static bool changes441(unsigned i) {
    return i<req.items && req.item[i].stretchRatio435>0.0 && elastic435[i].change;
}
static bool shared441(const ac::Curve& c,const ac::Frame& peer) {
    for (const auto& d:peer.fade) for (const auto& slot:d.curve)
        if (c.object && c.object==slot.object) return true;
    return false;
}
static const char* prepareCross441() {
    count441=0;
    for (unsigned i=0;i<req.items;++i) {
        if (!changes441(i)) continue;
        const Target& t=job.target[i];
        const auto& a=t.before;
        for (unsigned s=0;s<2;++s) {
            if (!linkedSide441(a,s)) continue;
            const bool outgoing=s==aj::kOut;
            const uintptr_t id=fadePeer(a,outgoing);
            if (!id) return at(i,"stretch_crossfade_partner_unresolved");
            unsigned k=0;
            while (k<job.targets && job.target[k].id!=id) ++k;
            if (k==job.targets) {
                if (!watch(id-ttp::kGeneric,t.track,k)) return at(i,failure());
                fadePlan[k]={};
            }
            const auto& b=job.target[k].before;
            if (job.target[k].track!=t.track || job.target[k].part ||
                fadePeer(b,!outgoing)!=t.id || !a.fade[s].curve[0].object || !b.fade[1-s].curve[0].object)
                return at(i,"stretch_crossfade_pair_changed");
            // Visit both links on middle events but each edge exactly once.
            if (!outgoing && changes441(k)) continue;
            Pair441 pair=outgoing?Pair441{i,k,i}:Pair441{k,i,i};
            const auto& left=job.target[pair.left].before;
            const auto& right=job.target[pair.right].before;
            if (!aj::partialOverlap(left,right)) return at(i,"stretch_crossfade_has_no_partial_overlap");
            if (!hasFades436) return at(i,"stretch_crossfade_has_no_active_curve");
            pairs441[count441++]=pair;
        }
    }
    return nullptr;
}
static double end441(unsigned i) {
    const auto& v=job.target[i].before;
    if (!changes441(i)) return v.seconds.end;
    return v.seconds.start+plan[i].values.length*elastic435[i].scale;
}
static const char* scaleCross441() {
    for (unsigned j=0;j<count441;++j) {
        const auto& p=pairs441[j];
        const auto& left=job.target[p.left].before;
        const auto& right=job.target[p.right].before;
        const double old=left.seconds.end-right.seconds.start;
        const double end=end441(p.left);
        const double span=end-right.seconds.start;
        if (!std::isfinite(span) || !(span>0.0) || !(end<end441(p.right)))
            return at(p.request,"stretch_would_remove_or_invert_existing_crossfade");
        // With fixed starts, resizing the right event alone does not change
        // the overlap. Its incoming fade stays byte-for-byte untouched.
        if (!changes441(p.left) || ac::closeSeconds(old,span)) continue;
        for (unsigned s=0;s<2;++s) {
            const unsigned k=s==aj::kOut?p.left:p.right;
            const auto& t=job.target[k];
            const auto& v=t.before;
            const auto& peer=s==aj::kOut?right:left;
            const auto& curve=v.fade[s].curve[0];
            const double unit=aj::secondsPerUnit(v);
            if (!(unit>0.0) || !resizable440(v,s) || shared441(curve,peer))
                return at(p.request,"stretch_crossfade_needs_independent_known_curves");
            const double length=curve.length*(span/old);
            const double room=changes441(k)?plan[k].values.length:v.raw.length;
            if (!std::isfinite(length) || !(length>0.0) || length>room)
                return at(p.request,"stretch_crossfade_length_outside_event");
            if (length==curve.length) continue;
            if (!changes441(k) && !unlocked(t)) return at(p.request,"stretch_crossfade_partner_locked");
            if (!commandClassOk(lengths440[s])) return at(p.request,"fade_length_class_unconfirmed");
            auto& f=fadePlan[k];
            f.length[s]=length;
            f.change[s]=true;
            f.lengthOnly440[s]=true;
        }
    }
    return nullptr;
}
static const char* checkCross441() {
    for (unsigned k=req.items;k<job.targets;++k) {
        const Target& t=job.target[k];
        if (const char* why=differenceById312(t.before,t.after,mask436(k))) return why;
        if (const char* why=compareFades436(k)) return why;
    }
    for (unsigned j=0;j<count441;++j) {
        const auto& p=pairs441[j];
        const auto& lt=job.target[p.left];
        const auto& rt=job.target[p.right];
        const auto& l=lt.after;
        const auto& r=rt.after;
        if (!aj::partialOverlap(l,r) || fadePeer(l,true)!=rt.id || fadePeer(r,false)!=lt.id)
            return at(p.request,"stretch_crossfade_link_or_overlap_changed");
        if (changes441(p.left) && (shared441(l.fade[aj::kOut].curve[0],r) ||
                                   shared441(r.fade[aj::kIn].curve[0],l)))
            return at(p.request,"stretch_crossfade_curve_became_shared");
    }
    return nullptr;
}
static void emitCross441(FILE* f) {
    if (!count441) return;
    fputs(",\"linked_crossfades\":[",f);
    for (unsigned j=0;j<count441;++j) {
        if (j) fputc(',',f);
        const auto& p=pairs441[j];
        const auto& l=job.target[p.left];
        const auto& r=job.target[p.right];
        fputs("{\"left\":",f); emitRef(f,l.id);
        fputs(",\"right\":",f); emitRef(f,r.id);
        fprintf(f,",\"before_overlap_seconds\":%.17g,\"overlap_seconds\":%.17g}",
                l.before.seconds.end-r.before.seconds.start,l.after.seconds.end-r.after.seconds.start);
    }
    fputc(']',f);
    if (job.targets<=req.items) return;
    fputs(",\"linked_peer_rows\":[",f);
    for (unsigned k=req.items;k<job.targets;++k) {
        if (k>req.items) fputc(',',f);
        emitEvent(f,job.target[k].after,false,true);
    }
    fputc(']',f);
}
} // namespace warp435

static const char* watchPartners(unsigned i) {
    for (int a = 0; a < job.target[i].before.attributes; ++a) {
        const ac::Attribute& link = job.target[i].before.attribute[a]; if (link.kind != 3) continue;
        const uintptr_t object = static_cast<uintptr_t>(link.raw); unsigned k = 0;
        while (k < job.targets && job.target[k].before.raw.object != object) ++k;
        if (i < join.items && k < join.items) return at(i, "crossfade_partner_is_also_split_in_this_request(split_them_in_two_requests)");
        if (k < job.targets) continue;   // already watched
        // 15 refuses none of these: the split goes on, the reply says that this partner was not compared
        if (along.relaxed || job.targets >= ac::kMaxTargets || !holds(object + ttp::kOwner, trackOf(job.target[i]).owner)) { ++along.partnersNotCompared; continue; }
        if (!watch(object, job.target[i].track, k)) return at(i, failure());
    }
    return nullptr;
}
// Split's own gate for events with a volume curve object. It is separate from kEmptyVolumeModelProfile (duplicate): one does not open the other.
static constexpr bool kSplitEmptyVolumeModelProfile = true;   // true only after E-A4 passed AND E-B2 (a split by hand gives each half its own empty object)
static bool splitModelServed() {
#ifdef HOST16_AUDIO_SPLIT_TEST_MODEL
    return HOST16_AUDIO_SPLIT_TEST_MODEL();   // offline harness only
#else
    return kSplitEmptyVolumeModelProfile;
#endif
}
static const char* splitModel(const Target& t) {   // nullptr: no curve object, or the gate is open and the object is proven empty
    if (!t.before.raw.model || (splitModelServed() && modelEmpty(t.id - ttp::kGeneric, ModelPhase::Source))) return nullptr;
    job.resolver = "E-A4 for the source event, then E-B2: split an event with an empty volume curve object by hand on 16 and read volume_model= of both halves";
    return "source_audio_split_requires_exact_owned_empty_volume_curve_model";
}
static const char* splitCheck() {
    failedItem = -1; memset(splitPlan, 0xff, sizeof(splitPlan)); memset(&along, 0, sizeof(along));
    if (!fixedTarget("u.split.ctor")) return failure();
    for (unsigned i = 0; i < join.items; ++i) {
        const Target& t = job.target[i];
        if (!ac::sampleDomain(t.before)) return at(i, "source_payload_unreadable_or_time_stretched_or_not_sample_domain");
        if (const char* why = splitModel(t)) return at(i, why);
        if (!aj::interior(join.item[i].cut, t.before.seconds.start, t.before.seconds.end)) return at(i, "cut_must_be_at_least_point_0001_project_seconds_inside_qualified_audio_event");
        along.relaxed = along.relaxed || (t.before.raw.flags & kCopyReported);
    }
    for (unsigned i = 0; i < join.items; ++i) if (const char* why = watchPartners(i)) return why;
    return nullptr;
}
static bool listOf(uintptr_t list, int32_t& count, uintptr_t* items, int32_t room) {   // 15 eventListAny: a complete CmLinkedList of events
    uintptr_t node = 0, tail = 0, last = 0;
    if (!ofClass(list, ".?AVCmLinkedList@Steinberg@@") || !rdv(list + 0x10, count) || count < 0 || count > 4096 || !rdv(list + 0x18, node) || !rdv(list + 0x20, tail)) return false;
    for (int32_t i = 0; i < count; ++i) { uintptr_t item = 0; if (!node || !rdv(node + 8, item) || !item) return false; if (i < room) items[i] = item; last = node; if (!rdv(last, node)) return false; }
    return !node && (!count || last == tail);
}
static constexpr int32_t kMaxOriginals = 4096;
static uintptr_t original[kMaxOriginals]; static int32_t originals = 0;   // the events the staged command will cut
static bool stagedSplit(uintptr_t m, const Target& t, double cut) {   // 15 stagedCommand: with lock or group bits the command may name more events
    const Track& k = trackOf(t); uint16_t word = 0; unsigned char mode = 0; int32_t made = 0, lists[2] = {}, cuts = 0; uintptr_t copy = 0, node = 0, next = 1; ac::scope::Descriptor base{}, origin{};
    if (!rdv(m + 0x20, word) || word != 1 || !rdv(m + 0xd0, mode) || !listOf(m + 0x58, originals, original, kMaxOriginals) || !listOf(m + 0x30, made, nullptr, 0) || !listOf(m + 0x80, lists[0], nullptr, 0) || !listOf(m + 0xa8, lists[1], nullptr, 0)) return false;
    bool named = false; for (int32_t i = 0; i < originals; ++i) named = named || original[i] == t.before.raw.object;
    if (!named || (!(t.before.raw.flags & kCopyReported) && (mode || originals != 1 || made || lists[0] || lists[1]))) return false;
    if (!rdv(m + 0xd8, copy) || copy == contextPrimary(k) || !ofClass(copy, ".?AVMContext@Steinberg@@") || !holds(copy + 0x28, k.object) || !holds(copy + 0x30, k.owner) || !a9::Capture::descriptor(copy + 0x58, base) ||
        !ac::scope::equalDescriptors(base, k.witness.base) || !holds(copy + 0x80, k.witness.origin) || !a9::Capture::descriptor(copy + 0x88, origin) || !ac::scope::equalDescriptors(origin, k.witness.originDesc)) return false;
    return ofClass(m + 0xe0, ".?AV?$TLinkedList@N@Steinberg@@") && rdv(m + 0xf0, cuts) && cuts == 1 && rdv(m + 0xf8, node) && node && holds(m + 0x100, node) && rdv(node, next) && !next && holds(node + 8, cut);
}
static bool cutsAt(unsigned i, double cut) { Target& t = job.target[i]; t.removed = true; return expectCreated(t.track, i, t.before.seconds.start) && expectCreated(t.track, i, cut); }   // the host takes the event out and puts two in
static bool cutsAnotherItem(unsigned i) {   // a list naming two members of one group: the first command would already cut the second
    for (int32_t o = 0; o < originals; ++o) for (unsigned k = 0; k < join.items; ++k) if (k != i && original[o] == job.target[k].before.raw.object) return true;
    return false;
}
// ── the other events of a grouped or locked split, before Submit ──
// 15 takes the whole project graph before the split and compares it again after queueing (split:193 snapshotTwice, :281-282 same): every
// field of every audio event and the content of every MIDI part. Here the same is done for the events this split can change: the members
// the command names, and the crossfade partners of the source and of each audio member. The tree comparison of the core covers the rest
// of the project (class, place, name, flags). Two reads per event; per read an audio event costs its full frame, a MIDI part one context
// of its own (its content is read from memory), and a change of track one context: no other host call.
struct Member { uintptr_t object, track; int node; bool audio, read, gone; double start, end; unsigned char seen[32]; };
static Member member[kMaxOriginals]; static unsigned members = 0; static Index memberAt;
static bool addMember(uintptr_t object) {
    for (unsigned i = 0; i < join.items; ++i) if (job.target[i].before.raw.object == object) return true;   // the core compares these
    if (memberAt.at(object) >= 0) return true;
    if (members >= static_cast<unsigned>(kMaxOriginals)) return fail("too_many_group_members_in_one_request");
    Member& m = member[members]; memset(&m, 0, sizeof(m)); m.object = object; m.node = nodeAt.at(object); memberAt.put(object, members++); return true;
}
static bool addPartners(const ac::Frame& v) {
    for (int a = 0; a < v.attributes; ++a) if (v.attribute[a].kind == 3 && !addMember(static_cast<uintptr_t>(v.attribute[a].raw))) return false;
    return true;
}
static void addWitness(ac::Sha256& h, const ac::Witness& w) {
    h.add(w.event); h.add(w.owner); h.add(w.origin);
    for (const auto* d : {&w.base, &w.originDesc}) { h.add(d->kind); h.add(d->provider); h.add(d->payload); }
}
static bool onTrack(Track& t, uintptr_t object) {   // the one context held while the members are read
    if (t.lease && t.object == object) return true;
    if (const uintptr_t c = t.lease) { t.lease = 0; releaseCtx(c); }
    t.object = object;
    if (!rdv(object + ttp::kContainer, t.owner) || !tr::vtIs(t.owner, 0, ttp::kListNodeVt, ttp::kListNodeClass, 0)) return fail("audio_track_event_list_class_unknown");
    t.lease = acquireContext(job.root, object + ttp::kGeneric);
    return t.lease || fail(run.why ? run.why : "audio_track_context_missing");
}
static const char* readMember(Member& m, Track& t, bool again) {   // nullptr: m.read says whether the content could be read at all
    static ac::Frame now; const tr::Snapshot& s = tr::snaps[1]; m.read = false;
    if (m.node < 1) return nullptr;   // not in the project tree: an event inside an audio part
    const tr::TNode &x = tr::nodeAt(s, static_cast<unsigned>(m.node)), &k = tr::nodeAt(s, tr::parentIndex(x));
    if (x.kind != tr::Kind::Element || x.cls < 0 || k.kind != tr::Kind::Track) return nullptr;
    const ttp::Elem kind = ttp::kElementClasses[x.cls].elem; m.audio = kind == ttp::Elem::AudioEvent;
    if (!m.audio && kind != ttp::Elem::MidiPart) return nullptr;
    if (!onTrack(t, k.obj)) return failure();
    ac::Sha256 h;
    if (m.audio) {   // the 15 state token: every field audioSame() compares (audio-event-geometry-frame.inc:308-309)
        if (!readFrame(now, t, m.object + ttp::kGeneric, true) || (!again && !addPartners(now))) return failure();
        // Split keeps the exact group roster and payload witness. Only the
        // display bit of an audio member is normalized, identically on both reads.
        const auto& content312 = (now.raw.flags & ttp::kSelectedBit) ? oppositeSelection312(now, true) : now;
        h.bytes(content312.token, sizeof(content312.token)); m.track = k.obj; m.start = now.seconds.start; m.end = now.seconds.end;
    } else {   // normalLeftFramesEqual() (normal-left-dynamic-protection.inc:49-64): geometry, every event, both time contexts
        mr::DirPart part{}; pm::Item item{}; ac::Witness w{};
        const char* why = beginPartContent(); if (!why) why = concretePart(m.object, k.obj, x.g, part, item, false, true);
        if (mr::identityMismatch) { latch("midi_read", why); return why; }   // as guardedPartMusic()
        if (why) return nullptr;
        if (!witnessOf(t.lease, w) || w.event != k.obj) return "midi_part_track_context_differs";
        addWitness(h, w);
        const uintptr_t own = acquireContext(job.root, m.object + ttp::kGeneric); if (!own) return run.why ? run.why : "midi_part_context_unavailable";
        const bool ok = witnessOf(own, w); releaseCtx(own); if (!ok || w.event != m.object || w.owner != part.data) return "midi_part_own_context_differs";
        addWitness(h, w); h.add(item.count); h.add(item.music);
    }
    h.finish(m.seen); m.read = true; return nullptr;
}
static const char* membersBefore(unsigned first) {   // grows while it runs: an audio member adds its crossfade partners
    static Track t; memset(&t, 0, sizeof(t)); const char* why = nullptr;
    for (unsigned i = first; !why && i < members; ++i) { why = readMember(member[i], t, false); if (!why && !member[i].read) ++along.membersNotCompared; }
    if (const uintptr_t c = t.lease) { t.lease = 0; releaseCtx(c); }
    return why;
}
static bool membersUnchanged() {
    static Track t; memset(&t, 0, sizeof(t)); bool same = true;
    for (unsigned i = 0; same && i < members; ++i) { const Member was = member[i]; same = !readMember(member[i], t, true) && member[i].read == was.read && (!was.read || !memcmp(member[i].seen, was.seen, sizeof(was.seen))); }
    if (const uintptr_t c = t.lease) { t.lease = 0; releaseCtx(c); }
    return same;
}
static const char* membersOf(unsigned i) {   // of one requested event, before its command is queued
    if (!along.relaxed) return nullptr;
    const unsigned first = members;
    for (int32_t o = 0; o < originals; ++o) if (!addMember(original[o])) return failure();
    return addPartners(job.target[i].before) ? membersBefore(first) : failure();
}
static const char* splitQueue() {
    job.othersCounted = along.relaxed; members = 0; memberAt.clear();
    if (along.relaxed) { const tr::Snapshot& s = tr::snaps[1]; nodeAt.clear(); for (unsigned n = 1; n < s.count && n < tr::kMaxNodes; ++n) nodeAt.put(tr::nodeAt(s, n).obj, n); }
    for (unsigned i = 0; i < join.items; ++i) {
        const Target& t = job.target[i]; const Track& k = trackOf(t); const double cut = join.item[i].cut;
        const uintptr_t ctor = fixedTarget("u.split.ctor"), m = ctor ? allocate(0x108) : 0; if (!m) return at(i, failure());
        wcall(); ++run.calls;
        void* made = reinterpret_cast<void* (*)(void*, void*, void*, double)>(callAddress(ctor))(reinterpret_cast<void*>(m), reinterpret_cast<void*>(t.before.raw.object), reinterpret_cast<void*>(contextPrimary(k)), cut);
        if (!constructed(made, m, ".?AVMSplitCommand@Steinberg@@", k.owner, 0x28, k.owner, 0x28)) return at(i, failure());
        // everything is read and expected first, then queued; a refusal follows the queueing, so that the aggregate frees the command
        const char* why = !stagedSplit(m, t, cut) ? "native_audio_split_command_payload_did_not_match_explicit_cut"
                        : cutsAnotherItem(i) ? "event_group_member_is_also_split_in_this_request(split_them_in_two_requests)" : !cutsAt(i, cut) ? failure() : membersOf(i);
        if (!enqueue(m)) return at(i, failure());
        if (why) return at(i, why);
    }
    for (unsigned i = 0; i < join.items; ++i) if (const char* why = splitModel(job.target[i])) return at(i, why);   // still empty with everything queued
    return membersUnchanged() ? nullptr : "audio_split_queue_or_project_changed_before_submit";   // split:286
}
static const char* halfOf(const Target& t, const ac::Frame& made) {   // nullptr: this new event carries what the split event had
    static ac::Frame half; half = made; const ac::scope::Raw& s = t.before.raw;
    if (!((half.raw.flags ^ s.flags) & kCopyFlags & ~kCopyReported)) half.raw.flags = s.flags;
    if (made.raw.model && (made.raw.model == s.model || !modelEmpty(made.raw.object, ModelPhase::Bound))) return "volume_curve_object_is_not_its_own_empty_one";   // its observer must be this half, so two halves cannot share one
    return differenceById312(t.before, half, ac::kIdentity | ac::kStart | ac::kLength | ac::kOffset | ac::kStartMode | ac::kFadeIn | ac::kFadeOut | ac::kAttributes | ac::kSnap);
}
static const char* findHalves(unsigned i, bool (&used)[ac::kMaxCreated]) {   // the host makes the events: they are told apart by content, never by order
    const Target& t = job.target[i]; const double cut = join.item[i].cut; const char* near_ = "a_split_half_is_not_at_the_requested_time";
    unsigned left = job.creates, right = job.creates;
    for (unsigned l = 0; l < job.creates; ++l) {
        const Created& a = job.created[l];
        if (used[l] || a.track != t.track || !aj::sameBoundary(a.after.seconds.start, t.before.seconds.start) || !aj::sameBoundary(a.after.seconds.end, cut)) continue;
        if (const char* d = halfOf(t, a.after)) { near_ = d; continue; }
        for (unsigned r = 0; r < job.creates; ++r) {
            const Created& b = job.created[r];
            if (r == l || used[r] || b.track != t.track || !aj::sameBoundary(b.after.seconds.start, cut) || !aj::sameBoundary(b.after.seconds.end, t.before.seconds.end)) continue;
            if (const char* d = halfOf(t, b.after)) { near_ = d; continue; }
            if (!aj::contiguous(t.before, a.after, b.after, cut)) { near_ = "split_halves_do_not_join_in_the_source_clip"; continue; }
            if (left != job.creates) return "multiple_split_halves_match_the_same_source";
            left = l; right = r;
            if (along.relaxed) goto found;   // 15 relaxedPair takes the first pair that matches; stacked group members may be equal
        }
    }
found:
    if (left == job.creates) return near_;
    used[left] = used[right] = true; splitPlan[i] = {static_cast<int>(left), static_cast<int>(right)};
    job.created[left].source = job.created[right].source = i;
    return nullptr;
}
static const char* partnerDiffers(const Target& p) {   // content as before; every link to a split event now names one of its halves
    if (const char* d = differenceById312(p.before, p.after, ac::kLinks | ac::kObjects)) return d;
    int links = 0, kept = 0;
    for (int a = 0; a < p.before.attributes; ++a) {
        const ac::Attribute& was = p.before.attribute[a]; if (was.kind != 3) continue;
        ++links; unsigned i = 0; while (i < job.targets && !(job.target[i].removed && job.target[i].before.raw.object == was.raw)) ++i;
        if (i < job.targets && (splitPlan[i].left < 0 || splitPlan[i].right < 0)) return "crossfade_partner_split_identity_unverified";
        for (int b = 0; b < p.after.attributes; ++b) {
            const ac::Attribute& now = p.after.attribute[b]; if (now.kind != 3 || now.key != was.key || now.type != was.type) continue;
            if (i == job.targets ? now.raw == was.raw : now.raw + ttp::kGeneric == job.created[splitPlan[i].left].id || now.raw + ttp::kGeneric == job.created[splitPlan[i].right].id) ++kept;
        }
    }
    return links == kept ? nullptr : "crossfade_partner_is_not_linked_to_a_half_of_the_split_event";
}
static void pathsOfHalves() {   // one pass over the after tree
    memset(halfPath, 0, sizeof(halfPath)); nodeAt.clear(); for (unsigned c = 0; c < job.creates; ++c) nodeAt.put(job.created[c].id - ttp::kGeneric, c);
    const tr::Snapshot& s = tr::snaps[1];
    for (unsigned n = 1; n < s.count && n < tr::kMaxNodes; ++n) {
        const tr::TNode& x = tr::nodeAt(s, n); const int c = nodeAt.at(x.obj); if (c < 0) continue;
        uint32_t path[tr::kMaxDepth + 2] = {}; const unsigned depth = nodePath(s, x, path);
        if (depth <= ac::kMaxDepth) { halfPath[c].depth = depth; memcpy(halfPath[c].index, path, depth * sizeof(uint32_t)); }
    }
}
static void membersGone() {   // report-only: which of the members' events the host replaced (memory, one pass over the after tree)
    const tr::Snapshot& s = tr::snaps[1]; for (unsigned i = 0; i < members; ++i) member[i].gone = member[i].audio && member[i].node >= 1;
    for (unsigned n = 1; n < s.count && n < tr::kMaxNodes; ++n) { const int m = memberAt.at(tr::nodeAt(s, n).obj); if (m >= 0) member[m].gone = false; }
}
static void emitMembersSplit(FILE* f, bool made) {   // one row per member cut along; its halves are named only when exactly one new pair fits
    static bool taken[ac::kMaxCreated]; memset(taken, 0, sizeof(taken)); bool first = true; fputs(",\"group_members_split\":[", f);
    for (unsigned i = 0; made && i < members; ++i) {
        const Member& m = member[i]; if (!m.gone) continue;
        int left = -1, right = -1; unsigned pairs = 0;
        for (unsigned l = 0; m.read && l < job.creates; ++l) {
            const Created& a = job.created[l]; if (a.source != kNotOurs || taken[l] || !a.after.token[0] || job.track[a.track].object != m.track || !aj::sameBoundary(a.after.seconds.start, m.start)) continue;
            for (unsigned r = 0; r < job.creates; ++r) {
                const Created& b = job.created[r];
                if (r == l || b.source != kNotOurs || taken[r] || b.track != a.track || !b.after.token[0] || !aj::sameBoundary(b.after.seconds.end, m.end) || !aj::sameBoundary(b.after.seconds.start, a.after.seconds.end)) continue;
                ++pairs; left = static_cast<int>(l); right = static_cast<int>(r);
            }
        }
        if (pairs == 1) taken[left] = taken[right] = true;
        fputs(first ? "{\"source_event_ref\":" : ",{\"source_event_ref\":", f); first = false; emitRef(f, m.object + ttp::kGeneric);
        fputs(",\"left_event_ref\":", f); if (pairs == 1) emitRef(f, job.created[left].id); else fputs("null", f);
        fputs(",\"right_event_ref\":", f); if (pairs == 1) emitRef(f, job.created[right].id); else fputs("null", f);
        fputc('}', f);
    }
    fputc(']', f);
}
static const char* splitCompare() {
    static bool used[ac::kMaxCreated]; memset(used, 0, sizeof(used)); pathsOfHalves(); membersGone();
    for (unsigned c = 0; c < job.creates; ++c) job.created[c].source = kNotOurs;   // the core filled the places in tree order: findHalves() names the owner
    for (unsigned i = 0; i < join.items; ++i) if (const char* d = findHalves(i, used)) { job.afterRead = false; return at(i, d); }
    // 15 compares the peers of an ordinary split by content and counts those of a grouped or locked one
    if (along.partnersNotCompared && !along.relaxed) { job.afterRead = false; return "crossfade_partner_not_compared"; }
    for (unsigned k = join.items; k < job.targets; ++k) if (const char* d = partnerDiffers(job.target[k])) return d;
    return nullptr;
}
static void emitHalf(FILE* f, unsigned c) {   // the 15 row = emitEvent() plus event_path, written over its closing brace
    emitEvent(f, job.created[c].after);
    if (!halfPath[c].depth || fseek(f, -1, SEEK_CUR)) return;
    fputs(",\"event_path\":[", f); for (unsigned d = 0; d < halfPath[c].depth; ++d) fprintf(f, "%s%u", d ? "," : "", halfPath[c].index[d]);
    fputs("]}", f);
}
static void emitCarried(FILE* f, const ac::Frame& s, const ac::Frame& v) {   // 15 emitCarried
    static constexpr const char* kSide[2] = {"in", "out"};
    fputc('{', f);
    for (unsigned k = 0; k < 2; ++k) {
        const ac::Fade& d = v.fade[k]; fprintf(f, "\"fade_%s\":", kSide[k]);
        if (d.object) fprintf(f, "{\"present\":true,\"object\":\"%llx\",\"raw\":\"%llx\",\"curves\":[%s,%s]},", static_cast<unsigned long long>(d.object), static_cast<unsigned long long>(d.raw), jb(d.curve[0].object != 0), jb(d.curve[1].object != 0));
        else fputs("{\"present\":false},", f);
        fprintf(f, "\"fade_%s_same_content_as_source\":%s,", kSide[k], jb(ac::sameFade(s.fade[k], d, true)));
    }
    fprintf(f, "\"fade_objects_shared_with_source\":%s,\"flags\":\"%x\",\"source_flags\":\"%x\",\"lock_or_group_bits\":\"%x\",\"source_lock_or_group_bits\":\"%x\",\"snap_point\":%.17g,\"source_snap_point\":%.17g,\"attributes\":%d,\"source_attributes\":%d,\"crossfade_linked\":%s}",
            jb((s.fade[0].object && s.fade[0].object == v.fade[0].object) || (s.fade[1].object && s.fade[1].object == v.fade[1].object)), v.raw.flags, s.raw.flags, v.raw.flags & kCopyReported, s.raw.flags & kCopyReported,
            v.raw.snap, s.raw.snap, v.attributes, s.attributes, jb(ac::linked(v)));
}
static void emitSplitItem(FILE* f, unsigned i, bool made) {
    const Target& t = job.target[i]; const int side[2] = {splitPlan[i].left, splitPlan[i].right};
    fprintf(f, "\"cut_seconds\":%.17g,\"source_event_ref\":", join.item[i].cut); emitRef(f, t.id);
    fputs(",\"left_event_ref\":", f); if (made) emitRef(f, job.created[side[0]].id); else fputs("null", f);
    fputs(",\"right_event_ref\":", f); if (made) emitRef(f, job.created[side[1]].id); else fputs("null", f);
    fprintf(f, ",\"crossfade_linked_source\":%s,\"source_lock_or_group_bits\":\"%x\",\"after\":", jb(ac::linked(t.before)), t.before.raw.flags & kCopyReported);
    if (!made) { fputs("null", f); return; }
    for (unsigned k = 0; k < 2; ++k) { fputs(k ? ",\"right\":" : "{\"left\":", f); emitHalf(f, static_cast<unsigned>(side[k])); }
    fputs("},\"carried\":", f);
    for (unsigned k = 0; k < 2; ++k) { fputs(k ? ",\"right\":" : "{\"left\":", f); emitCarried(f, t.before, job.created[side[k]].after); }
    fputc('}', f);
}
static void splitMembers(FILE* f, bool submitted) {
    emitFailedItem(f, submitted); const bool made = submitted && job.afterRead && !flow.effect;
    if (submitted) {   // 15 other_events_changed: audio events in the project more than the requested halves account for
        if (made) fprintf(f, ",\"other_events_changed\":%d", job.otherEvents); else fputs(",\"other_events_changed\":null", f);
        fprintf(f, ",\"cubase_made_no_change\":%s,\"crossfade_partners_not_compared\":%u,\"other_events_checked_before_submit\":%u,\"other_events_with_unread_content\":%u", jb(flow.zero), along.partnersNotCompared, members, along.membersNotCompared);
        emitMembersSplit(f, made);
    }
    if (!join.batch) { fputc(',', f); emitSplitItem(f, 0, made); return; }
    fputs(",\"items\":[", f);
    for (unsigned i = 0; i < join.items; ++i) { fputs(i ? ",{" : "{", f); emitSplitItem(f, i, made); fputc('}', f); }
    fputc(']', f);
}
static void opSplit(FILE* f, const char* args) {
    if (!fillJoin(ac::Kind::Split, aj::parseSplit(args, join))) return refuse15(f, "explicit_audio_event_state_and_project_cut_seconds_required");
    static const Operation op = {ac::Kind::Split, L"Codex Audio Event split", false, "audio_split_request_id", "stale_or_unqualified_audio_split_source", "submitted_audio_split_effect_or_history_unverified",
                                 &splitCheck, &splitQueue, &splitCompare, &splitMembers};
    execute(f, op, join.scope.pid, join.scope.root);
}

static bool joinReport(FILE* f) {   // report-only: the four rows and the two command classes against the image, no host call
    bool all = true; fputs(",\"audio_join_fixed\":[", f);
    auto row = [&](const char* id, bool ok, const char* why) { all = all && ok; fputs(id == ajp::kFixed[0].id ? "{\"id\":" : ",{\"id\":", f); js(f, id); fprintf(f, ",\"target_ok\":%s,\"why\":", jb(ok)); js(f, why); fputc('}', f); };
    for (const auto& x : ajp::kFixed) {
        host16::fixed::FixedResult r;
        auto body = [&] { NativeRegionCacheScope regions; r = host16::fixed::check(state.base, &x, [](uintptr_t a) { return rc::imageClass(state.report.image, a) == rc::AddressClass::ImageCode; }, Reader{}); };
        if (!state.report.passed || !H16_GUARD(body, "host16_audio_join_report")) { r.ok = false; r.why = "read_chain_self_check_or_guard_failed"; }
        row(x.id, r.ok, r.why);
    }
    for (const auto& c : aj::kFadeCommand) {
        bool ok = false; auto body = [&] { NativeRegionCacheScope regions; ok = commandClassOk(c); };
        if (!state.report.passed || !H16_GUARD(body, "host16_audio_join_report")) ok = false;
        row(c.rtti, ok, ok ? nullptr : "audio_command_class_differs");
    }
    fprintf(f, "],\"audio_join_targets_ok\":%s", jb(all));
    return all;
}
