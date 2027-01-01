#pragma once
// P9 batch 1: reading one direct audio event completely (15 audio-event-geometry-frame.inc). Inside wr::ae.
static const GateTable slotTable = {ap::kSlots, sizeof(ap::kSlots) / sizeof(ap::kSlots[0]), ap::kBodies, sizeof(ap::kBodies) / sizeof(ap::kBodies[0])};
static_assert(sizeof(ap::kSlotStages) / sizeof(unsigned) == sizeof(ap::kSlots) / sizeof(ap::kSlots[0]), "audio edit stages");
static constexpr uintptr_t kEventVt = 0x41b61e0, kEventGenericVt = 0x41b6588, kClipVt = 0x41b7698, kFadeVt[2] = {0x41b6758, 0x41b6840},
    kSimpleCurveVt = 0x44694d0, kBezierCurveVt = 0x41d5750, kLinearVt = 0x42a1930, kLinearIfaceVt = 0x42a1a78, kPointVt = 0x42a1d10,
    kAttributeListVt = 0x4825328, kAttributeVt = 0x41b5c08;
static_assert(calls::facts::kFStringVtRva == 0x4190c98 && ttp::kGeneric == 0x20 && ttp::kOwner == 0x38, "audio frame layout");
static const char* failed = nullptr;   // the first reason of this request
static const char* failure() { return failed ? failed : "audio_edit_step_failed"; }
static bool fail(const char* why) { if (!failed) failed = why; return false; }
static bool is(uintptr_t object, uintptr_t rva) { uintptr_t vt = 0; return object && !(object & 7) && rdv(object, vt) && vt == state.base + rva; }

static uintptr_t contextPrimary(const Track& t) { return t.lease - taf::kCtxIfaceInPrimary; }
static bool witnessOf(uintptr_t lease, ac::Witness& w) {
    const uintptr_t p = lease - taf::kCtxIfaceInPrimary; uintptr_t vt = 0;
    return lease > taf::kCtxIfaceInPrimary && rdv(p, vt) && vt == state.base + taf::kEditCtxPrimaryVtRva && fgate(kArrangeTable, p, "a.ctx.owner(memory)", false) &&
           rdv(p + taf::kCtxEvent, w.event) && rdv(p + taf::kCtxOwner, w.owner) && a9::Capture::descriptor(p + 0x58, w.base) && rdv(p + 0x80, w.origin) && a9::Capture::descriptor(p + 0x88, w.originDesc);
}
// The track's context: this track, its event list, project seconds through this project's own tempo track (as host16_audio_scope.inc).
static bool trackWitness(const Track& t, ac::Witness& w) {
    if (t.outer) {
        const Track& track=job.track[t.outer-1]; uintptr_t list=0, data=0;
        return (t.partChildren && witnessOf(t.lease,w) && w.event==t.object && w.owner==t.owner &&
                rdv(t.object+ttp::kOwner,list) && list==track.owner && rdv(t.object+ttp::kPartData,data) && data==w.owner &&
                std::isfinite(w.origin)) || fail("audio_part_context_or_content_differs");
    }
    uintptr_t list = 0, rvt = 0, slot = 0, tempo = 0; unsigned char code[21] = {};
    if (!witnessOf(t.lease, w) || w.event != t.object || !w.owner || w.owner != t.owner || !rdv(t.object + ttp::kContainer, list) || list != t.owner ||
        !tr::vtIs(list, 0, ttp::kListNodeVt, ttp::kListNodeClass, 0)) return fail("audio_track_context_or_event_list_differs");
    if (w.base.kind != 0 || !w.base.provider || !ac::scope::equalDescriptors(w.base, w.originDesc) || !std::isfinite(w.origin)) return fail("qualified_parent_project_seconds_context_required");
    const uintptr_t p = contextPrimary(t);
    if (!fgate(a9::formalTable, p, "e.ctx.fnStart", false) || !fgate(a9::formalTable, p, "e.ctx.fnLength", false)) return fail("audio_track_context_time_methods_differ");
    if (!rdv(job.root, rvt) || rvt != state.base + wf::kRootIfaceVtRva || !rdv(rvt + 8ull * 13, slot) || slot != state.base + kRootSlot13Rva ||
        !rd(slot, code, sizeof(code)) || !::compat16::matches(kRootSlot13Bytes, code, sizeof(code)) || !rdv(job.root + kTempoTrackInRoot, tempo) ||
        !ac::scope::joinsTempoOwner(tempo, w.base.provider) || !tr::vtIs(tempo, 0, kTempoTrackVtRva, kTempoTrackClass, 0) ||
        !fgate(a9::formalTable, w.base.provider, "e.s.tempo.toSeconds", false)) return fail("audio_parent_tempo_provider_not_owned_by_this_project");
    return true;
}
static bool formalTime(const Track& t, uintptr_t reference, const char* getter, double& seconds) {
    const uintptr_t target = ftarget(a9::formalTable, reference, getter);
    if (!target) return fail("formal_audio_getter_gate_refused");
    wcall(); ++run.calls;
    seconds = reinterpret_cast<GetTimeFn>(callAddress(target))(reinterpret_cast<void*>(reference), reinterpret_cast<void*>(t.lease));
    return std::isfinite(seconds) || fail("nonfinite_formal_audio_time");
}

// ── fades, own text, attributes: memory only ──
static bool readCurve(uintptr_t at, ac::Curve& c) {
    c.pointCount440=0;
    if (!at) return true;
    c.object = at;
    if (is(at, kLinearVt)) {
        uintptr_t begin = 0, end = 0, cap = 0, again[3] = {}; double origin = 1, low = 1, high = 0;
        if (!is(at + 0x10, kLinearIfaceVt) || !rdv(at + 0x18, origin) || origin != 0 || !rdv(at + 0x20, c.length) || !std::isfinite(c.length) || c.length <= 0 || !rdv(at + 0x28, low) || low != 0 ||
            !rdv(at + 0x30, high) || high != 1 || !rdv(at + 0x38, begin) || !rdv(at + 0x40, end) || !rdv(at + 0x48, cap) || !begin || end < begin || end - begin < 0x40 || cap < end)
            return fail("audio_fade_linear_curve_layout_unknown");
        if (!rdv(at + 0x50, c.mode)) return fail("audio_fade_mode_unreadable");
        if (end-begin!=0x40 || c.mode!=0) {
            const uintptr_t stride440=0x20, count440=(end-begin)/stride440;
            if ((end-begin)%stride440 || (begin&7) || count440>host16_rows::kCeiling)
                return fail("audio_fade_point_range_unverified");
            ac::Sha256 exact440,shape440;
            double previous440=0.0;
            for (uintptr_t j=0;j<count440;++j) {
                const uintptr_t item=begin+stride440*j;
                double x440=0,y440=0;
                if (!is(item,kPointVt))
                    return fail("audio_fade_point_class_unconfirmed");
                if (!rdv(item+0x10,x440) || !rdv(item+0x18,y440))
                    return fail("audio_fade_point_values_unreadable");
                if (!std::isfinite(x440) || !std::isfinite(y440))
                    return fail("audio_fade_point_nonfinite");
                const bool final465=j+1==count440;
                if (x440<previous440 || (x440>c.length && !final465))
                    return fail("audio_fade_point_order_or_span_unverified");
                if ((!j && x440!=0.0) || (final465 && !aj::sameFadeEnd465(x440,c.length)))
                    return fail("audio_fade_point_endpoints_unverified");
                if (!j || j+1==count440) {
                    const unsigned endpoint440=j?1u:0u;
                    c.px[endpoint440]=x440; c.py[endpoint440]=y440;
                }
                previous440=x440;
                exact440.add(x440); exact440.add(y440);
                // Position is relative to native length. Only the shape
                // comparison rounds this ratio to a billionth to absorb
                // multiplication noise. Same-state checks retain all bits.
                const uint64_t normalized440=static_cast<uint64_t>(x440/c.length*1e9+0.5);
                shape440.add(normalized440); shape440.add(y440);
            }
            uint32_t mode440=0;
            double length440=0;
            if (!rd(at+0x38,again,sizeof(again)) || again[0]!=begin || again[1]!=end ||
                again[2]!=cap || !rdv(at+0x20,length440) || length440!=c.length)
                return fail("audio_fade_changed_while_read");
            if (!rdv(at+0x50,mode440)) return fail("audio_fade_mode_unreadable");
            if (mode440!=c.mode) return fail("audio_fade_mode_changed_while_read");
            c.linear=false;
            c.pointCount440=static_cast<uint32_t>(count440);
            exact440.finish(c.exact440);
            shape440.finish(c.shape440);
            return true;
        }

        for (unsigned i = 0; i < 2; ++i) {
            if (!is(begin + 0x20 * i,kPointVt)) return fail("audio_fade_linear_point_class_unconfirmed");
            if (!rdv(begin + 0x20 * i + 0x10, c.px[i]) || !rdv(begin + 0x20 * i + 0x18, c.py[i]) || !std::isfinite(c.px[i]) || !std::isfinite(c.py[i])) return fail("audio_fade_linear_point_layout_unknown");
        }
        if (!rd(at + 0x38, again, sizeof(again)) || again[0] != begin || again[1] != end || again[2] != cap) return fail("audio_fade_changed_while_read");
        c.linear = true; return true;
    }
    const bool bezier = is(at, kBezierCurveVt);
    if (!bezier && !is(at, kSimpleCurveVt)) return fail("audio_fade_curve_class_unknown");
    if (!rdv(at + 0x10, c.interpolator) || (c.interpolator && !rdv(c.interpolator, c.interpolatorVt))) return fail("audio_fade_interpolator_unreadable");
    if (bezier && (!rdv(at + 0x18, c.x) || !rdv(at + 0x1c, c.y) || !rdv(at + 0x20, c.w) || !std::isfinite(c.x) || !std::isfinite(c.y) || !std::isfinite(c.w))) return fail("audio_fade_bezier_unreadable");
    return true;
}
static bool readFade(uintptr_t at, unsigned side, ac::Fade& d) {
    if (!at) return true;
    uintptr_t curve[2] = {};
    if (!is(at, kFadeVt[side]) || !rd(at + 0x10, curve, sizeof(curve)) || !rdv(at + 0x20, d.raw)) return fail("audio_fade_class_or_layout_unknown");
    if (!curve[0] && !curve[1] && d.raw == ac::kEmptyFadeRaw) { d.raw = 0; return true; }   // 15: an empty wrapper is "no fade"
    d.object = at; d.vt = state.base + kFadeVt[side];
    return readCurve(curve[0], d.curve[0]) && readCurve(curve[1], d.curve[1]);
}
static unsigned char textBytes[2 * ac::kMaxText];
static bool readOwnText(uintptr_t at, ac::OwnText& t) {
    uintptr_t data = 0, data2 = 0; uint32_t flags = 0, flags2 = 0;
    if (!is(at, calls::facts::kFStringVtRva) || !rdv(at, t.vt) || !rdv(at + 8, data) || !rdv(at + 0x10, flags)) return fail("audio_own_text_header_unavailable");
    t.count = flags & 0x3fffffffu; t.wide = (flags & 0x40000000u) != 0;
    const size_t bytes = t.count * (t.wide ? size_t{2} : size_t{1});
    if (t.count > ac::kMaxText || (t.count && (!data || !rd(data, textBytes, bytes))) || !rdv(at + 8, data2) || !rdv(at + 0x10, flags2) || data2 != data || flags2 != flags) return fail("audio_own_text_unreadable");
    if (t.count) { ac::Sha256 h; h.bytes(textBytes, bytes); h.finish(t.digest); }
    return true;
}
// Included inside wr::ae after the verified audio frame layout. P400 r02-r06:
// little-endian PitF is a double on MAudioEvent. Absence is the default
// event pitch. Do not infer heard frequency, Track transpose, or time stretch.
static Pitch407 pitch407(uintptr_t list407,Pitch407* stretchPage435) {
    Pitch407 p{1.0,true,false}, s435{1.0,true,false};
    if (stretchPage435) *stretchPage435={};
    if (!list407) { if (stretchPage435) *stretchPage435=s435; return p; }
    int32_t cap407=0,count407=0;
    uintptr_t storage407=0;
    if (!is(list407,kAttributeListVt) || !rdv(list407+0x10,cap407) ||
        !rdv(list407+0x1c,count407) || !rdv(list407+0x20,storage407) || count407<0 ||
        cap407<count407 || cap407>4096 || (count407 && (!storage407 || storage407>UINTPTR_MAX-8ull*count407)))
        return {};
    for (int32_t i=0; i<count407; ++i) {
        uintptr_t attr407=0; uint32_t key407=0;
        if (!rdv(storage407+8ull*i,attr407) || !is(attr407,kAttributeVt) || !rdv(attr407+0x20,key407)) return {};
        if (stretchPage435 && key407==0x46727453u) {
            uint16_t type435=0;
            if (!s435.known || s435.stored || !rdv(attr407+0x18,type435) || (type435 & 0x30f)!=4 ||
                !rdv(attr407+0x10,s435.ratio) || !std::isfinite(s435.ratio) || s435.ratio<=0.0) s435={};
            else s435.stored=true;
            continue;
        }
        if (key407!=0x46746950u) continue;
        uint16_t type407=0;
        if (p.stored || !rdv(attr407+0x18,type407) || (type407 & 0x30f)!=4 ||
            !rdv(attr407+0x10,p.ratio) || !std::isfinite(p.ratio) || p.ratio<=0.0) return {};
        p.stored=true;
    }
    if (stretchPage435) *stretchPage435=s435;
    return p;
}
static void emitPitch407(FILE* f,const Pitch407& p) {
    if (!p.known) {
        fputs(",\"pitch_factor\":null,\"pitch_source\":\"unavailable\"",f); return;
    }
    fprintf(f,",\"pitch_factor\":%.17g,\"pitch_source\":\"%s\"",p.ratio,p.stored?"event":"event_default");
}

static bool readAttributes(ac::Frame& f) {
    const uintptr_t at = f.raw.attributes;
    if (!at) return true;
    if (!is(at, kAttributeListVt) || !rdv(at, f.listVt) || !rdv(at + 0x10, f.listCapacity) || !rdv(at + 0x1c, f.attributes) || !rdv(at + 0x20, f.listStorage)) return fail("audio_attribute_list_layout_unknown");
    if (f.attributes < 0 || f.listCapacity < f.attributes || f.listCapacity > 4096 || (f.attributes && !f.listStorage)) return fail("audio_attribute_list_bounds_unknown");
    if (f.attributes > static_cast<int32_t>(ac::kMaxAttributes)) return fail("audio_attributes_over_128_not_taken");
    for (int32_t i = 0; i < f.attributes; ++i) {
        ac::Attribute& a = f.attribute[i];
        if (!rdv(f.listStorage + 8ull * i, a.object) || !is(a.object, kAttributeVt) || !rdv(a.object, a.vt) || !rdv(a.object + 0x10, a.raw) || !rdv(a.object + 0x18, a.type) || !rdv(a.object + 0x20, a.key)) return fail("audio_attribute_item_layout_unknown");
        double v = 0; memcpy(&v, &a.raw, sizeof(v));
        if ((a.key == ac::kLinkNext || a.key == ac::kLinkPrevious) && is(static_cast<uintptr_t>(a.raw), kEventVt)) a.kind = 3;
        else if ((a.type & 0x30f) == 1) a.kind = 1;
        else if ((a.type & 0x30f) == 4 && std::isfinite(v)) a.kind = 2;
        else return fail("audio_attribute_value_type_unknown");
    }
    return true;
}

// ── the clip: duration descriptor, rate, frames ──
static bool readClip(ac::Frame& f) {
    const uintptr_t clip = f.raw.clip; uintptr_t target = 0;
    if (!is(clip, kClipVt) || !rdv(clip, f.clipVt)) return fail("audio_source_clip_missing_or_not_a_PAudioClip");
    if (!(target = ftarget(slotTable, clip, "u.clip.refresh"))) return fail("audio_clip_duration_getter_gate_refused");
    wcall(); ++run.calls;
    if (reinterpret_cast<uintptr_t (*)(void*)>(callAddress(target))(reinterpret_cast<void*>(clip)) != clip + 0x38 || !a9::Capture::descriptor(clip + 0x38, f.duration)) return fail("Audio_formal_Source_descriptor_query_pointer_unverified");
    if (!(target = ftarget(a9::clipTable, clip, "e.clip.rate"))) return fail("formal_source_sample_rate_method_unavailable");
    f.rateFn = target; wcall(); ++run.calls;
    f.sampleRate = reinterpret_cast<float (*)(void*)>(callAddress(target))(reinterpret_cast<void*>(clip));
    if (!(target = ftarget(a9::clipTable, clip, "e.clip.frames"))) return fail("formal_PAudioClip_frame_count_role_unavailable");
    wcall(); ++run.calls;
    f.clipFrames = reinterpret_cast<int64_t (*)(void*)>(callAddress(target))(reinterpret_cast<void*>(clip));
    if (!std::isfinite(f.sampleRate) || f.sampleRate <= 0) return fail("Audio_formal_float_samplerate_unavailable");
    if (f.duration.kind == 0) return ac::trackDomain(f) || fail("Audio_dynamic_duration_descriptor_is_not_the_tracks_domain");
    const double scale = ac::scaleOf(f.duration);
    if (f.duration.kind != 10 || !std::isfinite(scale) || scale <= 0) return fail("Audio_source_duration_descriptor_kind_unsupported");
    if (ac::sampleDomain(f)) return true;
    // 15 separateRates: the file's rate is not the project's; the effective rate comes from the clip owner's provider
    if (!rdv(clip + 0x30, f.rateOwner) || !f.rateOwner || !rdv(f.rateOwner + 0x128, f.provider) ||
        (f.provider && (!rdv(f.provider, f.providerVt) || !rdv(f.providerVt, f.providerFn) || rc::imageClass(state.report.image, f.providerFn) != rc::AddressClass::ImageCode)) ||
        !ac::scope::equalDescriptors(f.own.base, f.duration)) return fail("Audio_independent_effective_duration_and_own_context_not_joined");
    return true;
}

// One complete frame. The event's own context is taken and given back inside; the track's context is the caller's.
// Explicit event operations do not take a selection as input. Keep the exact
// public token (also used by commands on the current selection). The extra
// comparison, only on mismatch, uses the same snapshot with one bit flipped.
// No host calls. textBytes belongs to the last readFrame; never retokenize a
// saved frame, or a row after reading a different row.
static const ac::Frame& oppositeSelection312(const ac::Frame& frame, bool freshToken) {
    static ac::Frame alternate;  // bounded scratch, never persisted or written into the event
    alternate = frame;
    alternate.raw.flags ^= uint32_t(ttp::kSelectedBit);
    if (freshToken) ac::makeToken(alternate, textBytes);
    return alternate;
}
static bool matchesIdToken312(const ac::Frame& live, const char* expected) {
    return !strcmp(live.token, expected) ||
           !strcmp(oppositeSelection312(live, true).token, expected);
}
static const char* differenceById312(const ac::Frame& a, const ac::Frame& b, unsigned parts) {
    // The existing comparison uses the captured text digest, never the scratch bytes.
    return ac::difference(a, ((a.raw.flags ^ b.raw.flags) & ttp::kSelectedBit)
                          ? oppositeSelection312(b, false) : b, parts);
}
static bool readFrame(ac::Frame& f, const Track& t, uintptr_t id, bool byId312=false) {
    memset(&f, 0, sizeof(f));
    ac::scope::Raw& r = f.raw; r.event = id; r.object = id - ttp::kGeneric; r.track = t.object;
    if (!is(r.object, kEventVt) || !is(id, kEventGenericVt) || !tr::vtIs(r.object, 0, kEventVt, ".?AVMAudioEvent@Steinberg@@", 0) || !rdv(r.object, f.vt)) return fail("editable_exact_audio_event_parent_content_and_clip_required");
    if (!rdv(r.object + ttp::kOwner, r.owner) || r.owner != t.owner) return fail("audio_event_left_its_track");
    const bool got = ac::scope::rawFields(r, Reader{}); ac::scope::Raw sane = r; if (sane.gain < 0) sane.gain = 0;   // 15 reads a negative gain too; only gain / mute refuses it
    if (!got || !ac::scope::valid(sane)) return fail("nonfinite_or_invalid_native_audio_fields");
    ac::Witness parent{};
    if (!trackWitness(t, f.parent)) return false;
    f.partChildren=t.partChildren; f.partShape=t.partShape;
    uintptr_t target = fgate(slotTable, r.object, "u.ev.nameImpl", false) ? ftarget(slotTable, id, "u.ev.name") : 0;
    if (!target) return fail("audio_name_getter_gate_refused");
    wcall(); ++run.calls;
    const uintptr_t text = reinterpret_cast<uintptr_t (*)(void*)>(callAddress(target))(reinterpret_cast<void*>(id));   // may be a host static buffer: copied at once
    if (!text) return fail("bounded_Audio_name_unreadable");
    for (;; ++f.nameLength) {
        if (f.nameLength > ac::kMaxName || !rdv(text + 2ull * f.nameLength, f.name[f.nameLength])) return fail("bounded_Audio_name_unreadable");
        if (!f.name[f.nameLength]) break;
    }
    if (const uintptr_t own = acquireContext(job.root, id)) {   // MRoot context of the event itself (the route of observation e8)
        const bool ok = witnessOf(own, f.own);
        releaseCtx(own);
        if (!ok || f.own.event != r.object || f.own.owner != r.clip) return fail("audio_event_own_context_differs");
    } else return fail(run.why ? run.why : "audio_event_own_context_unavailable");
    if (!readClip(f)) return false;
    if (!t.outer) {
        if (!formalTime(t, id, "e.ev.startSec", f.seconds.start) || !formalTime(t, id, "e.ev.lengthSec", f.seconds.length) || !formalTime(t, id, "e.ev.endSec", f.seconds.end)) return false;
        if (!ac::scope::valid(f.seconds)) return fail("formal_Audio_positive_span_required");
    }
    if (!readFade(r.fadeIn, 0, f.fade[0]) || !readFade(r.fadeOut, 1, f.fade[1]) || !readAttributes(f) || !readOwnText(r.object + 0xa8, f.text)) return false;
    ac::scope::Raw again = r;
    if (!ac::scope::rawFields(again, Reader{})) return fail("audio_event_changed_between_its_getters");
    if (byId312) r.flags ^= (r.flags ^ again.flags) & uint32_t(ttp::kSelectedBit);
    if (!ac::scope::same(r, again) || !trackWitness(t, parent) || !ac::scope::sameContext(parent, f.parent)) return fail("audio_event_changed_between_its_getters");
    ac::makeToken(f, textBytes);
    f.complete = true;
    return true;
}
static bool readTwice(ac::Frame& f, const Track& t, uintptr_t id, bool properties=false, bool byId312=false) {
    static ac::Frame second;
    if (!readFrame(f, t, id, byId312)) return false;
    if (properties) sampleVolumeProperties(f.raw,job.root,false);
    if (!readFrame(second, t, id, byId312)) return false;
    if (properties) sampleVolumeProperties(second.raw,job.root,true);
    if (byId312) {
        if (!matchesIdToken312(second, f.token) || differenceById312(f, second, ac::kNothing))
            return fail("Audio_frames_not_equal_in_two_reads");
        if (f.raw.flags != second.raw.flags) f = second;
        return true;
    }
    return ((!strcmp(f.token, second.token) && !ac::difference(f, second, ac::kNothing)) || fail("Audio_frames_not_equal_in_two_reads"));
}

// W11, inside wr::ae. Captured values only. No access to live objects.
namespace fp424 {
struct Timing {
    double offset=0.0, fade[2]={};
    bool hasOffset=false, hasFade[2]={};
    bool complete() const { return hasOffset && hasFade[0] && hasFade[1]; }
};
static Pitch407 pitch(const ac::Frame& v) {
    Pitch407 fp407{1.0,true,false};
    for(int32_t fi407=0;fi407<v.attributes;++fi407){
        const auto& fa407=v.attribute[fi407];
        if(fa407.key!=0x46746950u) continue;
        if(fp407.stored || fa407.kind!=2){fp407={};break;}
        memcpy(&fp407.ratio,&fa407.raw,sizeof(fp407.ratio));
        if(!std::isfinite(fp407.ratio) || fp407.ratio<=0.0){fp407={};break;}
        fp407.stored=true;
    }
    return fp407;
}
static constexpr uint32_t kStrF435=0x46727453u;
static Pitch407 stretch435(const ac::Frame& v) {
    Pitch407 out435{1.0,true,false};
    for (int j435=0;j435<v.attributes;++j435) {
        const auto& item435=v.attribute[j435];
        if (item435.key!=kStrF435) continue;
        if (out435.stored || item435.kind!=2) return {};
        memcpy(&out435.ratio,&item435.raw,sizeof(out435.ratio));
        if (!std::isfinite(out435.ratio) || !(out435.ratio>0.0)) return {};
        out435.stored=true;
    }
    return out435;
}
static void emitRatio435(FILE* f,const Pitch407& t435) {
    if (!t435.known) { fputs(",\"stretch_factor\":null,\"stretch_source\":\"unavailable\"",f); return; }
    fprintf(f,",\"stretch_factor\":%.17g,\"stretch_source\":\"%s\"",t435.ratio,t435.stored?"event":"event_default");
}
static void emitStretch435(FILE* f,const ac::Frame& v) { emitRatio435(f,stretch435(v)); }
static Timing timing(const ac::Frame& v) {
    Timing out{};
    // The duration descriptor supplies the effective sample scale, which
    // can differ from both project rate and the original WAV file rate.
    const double scale=aj::secondsPerUnit(v);
    if (v.raw.offset==0.0) out.hasOffset=true;
    else if (scale>0.0) {
        out.offset=v.raw.offset*scale;
        out.hasOffset=std::isfinite(out.offset);
    }
    for (unsigned side=0;side<2;++side) {
        const auto& active=v.fade[side].curve[0];
        if (!active.object) out.hasFade[side]=true;
        else if (scale>0.0 && (active.pointCount440 || aj::linear(active,side))) {
            out.fade[side]=active.length*scale;
            out.hasFade[side]=std::isfinite(out.fade[side]) && out.fade[side]>0;
        }
    }
    return out;
}
static void seconds(FILE* f,const char* key,bool known,double value) {
    fprintf(f,",\"%s\":",key);
    if (known && std::isfinite(value)) fprintf(f,"%.17g",value);
    else fputs("null",f);
}
static void emit(FILE* f,const ac::Frame& v) {
    const auto t=timing(v);
    seconds(f,"offset_seconds",t.hasOffset,t.offset);
    seconds(f,"fade_in_seconds",t.hasFade[0],t.fade[0]);
    seconds(f,"fade_out_seconds",t.hasFade[1],t.fade[1]);
}
} // namespace fp424

static void emitEvent(FILE* f, const ac::Frame& v, bool properties, bool detail424) {
    const ac::scope::Raw& r = v.raw; const unsigned long long id = r.event;
    if (v.partChildren) {
        const auto parent=static_cast<unsigned long long>(r.track+ttp::kGeneric);
        fprintf(f,"{\"event_id\":\"%llx.%llx\",\"event_ref\":\"%llx\",\"part_ref\":\"%llx\",\"parent_event_ref\":\"%llx\","
                  "\"parent_content_verified\":true,\"verified_part_children\":%u,\"state_token\":\"%s\","
                  "\"source_clip\":\"%llx\",\"write_eligible\":%s,",parent,id,id,parent,parent,v.partChildren,v.token,
                  static_cast<unsigned long long>(r.clip),jb(audioEditEnabled()));
        a9::emitPropertyFields(f,r);
        fputc('}',f); return;
    }
    fprintf(f, "{\"event_id\":\"%llx\",\"event_ref\":\"%llx\",\"parent_event_ref\":\"%llx\",\"name\":", id, id, static_cast<unsigned long long>(r.track + ttp::kGeneric));
    static wchar_t name[ac::kMaxName + 1]; for (uint32_t i = 0; i <= v.nameLength; ++i) name[i] = static_cast<wchar_t>(v.name[i]);
    jw(f, name);
    fprintf(f, ",\"state_token\":\"%s\",\"write_eligible\":%s,\"complete_known_payload\":true,\"project_start_seconds\":%.17g,\"project_end_seconds\":%.17g,\"formal_length_seconds\":%.17g,"
               "\"native_start_parent_domain\":%.17g,\"native_length_raw\":%.17g,\"native_offset_raw\":%.17g,\"native_snap_raw\":%.17g,\"source_clip\":\"%llx\",\"source_sample_rate\":%.9g,\"source_clip_frames\":%lld,"
               "\"Move_source_units_eligible\":true,\"Trim_source_units_eligible\":%s,\"native_priority_start\":%d,",
            v.token, jb(audioEditEnabled()), v.seconds.start, v.seconds.end, v.seconds.length, r.start, r.length, r.offset, r.snap, static_cast<unsigned long long>(r.clip), static_cast<double>(v.sampleRate), static_cast<long long>(v.clipFrames),
            jb(ac::sampleDomain(v) || ac::trackDomain(v)), static_cast<int>(r.priorityStart));
    a9::emitPropertyFields(f, r);
    // Use the very same captured attributes as this frame's token.
    emitPitch407(f,fp424::pitch(v));
    fp424::emitStretch435(f,v);
    if (detail424) fp424::emit(f,v);
    if (properties) emitVolumeProperties(f);
    fprintf(f, ",\"editable_gain_min_db\":-60,\"editable_gain_max_db\":24,\"has_fade_in\":%s,\"has_fade_out\":%s,\"crossfade_linked\":%s}", jb(ac::hasFade(v, 0)), jb(ac::hasFade(v, 1)), jb(ac::linked(v)));
}
