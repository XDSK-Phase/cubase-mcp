// R20-H §5. No formatter or meter creation. Values are host-published cache cells.
// Current / held peak need two independent readings against the same recent observation.
namespace p4 {
struct MeterField { const char* name; uint32_t proxy, delegate; bool flag; };
constexpr MeterField meterFields[] = {
    {"VUMeterValue",     0x11d0, 0x10b0, false},
    {"VUMeterMaxValue",  0x1220, 0x1118, false},
    {"VUMeterClipValue", 0x12c0, 0x0d40, true},
    {"VUMeterPeakValue", 0x1270, 0x0cd8, false},
};
struct Sample {
    uintptr_t channel = 0, vt = 0;
    unsigned index = 0, serial = 0;
    bool owner = false, live = false, steady = false, clip = false;
    float values[4] = {};
    const char* why = nullptr;
    uint64_t at = 0;
};
struct Meters {
    std::vector<Sample> rows;
    unsigned count = 0;
    bool transport = false, playing = false, recording = false;
    uintptr_t mixer = 0, parent = 0, transportMain = 0, api = 0;
};
struct Previous {
    uint64_t epoch = 0, at = 0;
    uintptr_t root = 0, mixer = 0, channel = 0, vt = 0;
    unsigned serial = 0;
    float current = 0, peak = 0;
};
// One sample per possible channel in this existing mixer census (15 holds 512).
// Preserve identity across page and row reordering without sweeping the pool on warm pages.
static Previous lastMeter[mx::kMaxChildren];
static uint64_t witnessEpoch217=0;
static unsigned witnessHigh217=0;
static Previous* previous217(const Request& q, const Sample& s) {
    if (witnessEpoch217!=state.scopeEpoch) {
        for (auto& row:lastMeter) row={};
        witnessEpoch217=state.scopeEpoch;
        witnessHigh217=0;
    }
    // s.index is rooted in mx::kids, whose existing cap is mx::kMaxChildren.
    Previous* const slot=&lastMeter[s.index % mx::kMaxChildren];
    auto same=[&](const Previous& old) {
        return old.serial==s.serial && old.epoch==mx::epoch && old.root==q.root;
    };
    if (same(*slot)) return slot;
    // serialFor issues increasing serials. A new serial cannot be in any other
    // slot. Do not shortcut a displaced row, even if its old slot is empty.
    if (s.serial>witnessHigh217) {
        witnessHigh217=s.serial;
        if (s.why) return nullptr;
        if (!slot->serial) return slot;
    }
    Previous* spare=slot;
    for (auto& old:lastMeter) {
        if (same(old)) {
            std::swap(old,*slot);
            return slot;
        }
        if (!old.serial || (spare->serial && old.at<spare->at)) spare=&old;
    }
    if (s.why) return nullptr;
    if (spare!=slot && slot->serial) *spare=*slot;
    *slot={};
    return slot;
}
static bool delegate(uintptr_t ch, const MeterField& field) {
    uintptr_t target = 0;
    const auto proxy = ch + field.proxy, expected = ch + field.delegate;
    if (!vtIs(proxy, 0x4827a58) || !slotIs(0x4827a58, 72, 0x15f5e30) ||
        !rdv(proxy + 0x48, target) || target != expected) return false;
    if (field.flag) return vtIs(target, 0x4825c90) && slotIs(0x4825c90, 28, 0x3a916e0);
    return vtIs(target, 0x4551738) && slotIs(0x4551738, 70, 0x3aac4b0) && slotIs(0x4551738, 65, 0x2bd5370);
}
static const char* sample(Meters& page, Sample& s) {
    const uintptr_t ch = s.channel;
    if (!object(ch) || !rdv(ch, s.vt) || mx::classOf(ch) < 0) return "channel_meter_page_identity_unavailable";
    s.serial = mx::serialFor(ch);
    if (!s.serial) return "channel_meter_page_identity_unavailable";
    switch (s.vt - state.base) {
    case 0x4557a90: case 0x42750b8: case 0x42776a0: case 0x4571050: // Audio, Synth, Instrument, Output
    case 0x4569538: case 0x4567ae0: break; // Group / FX only with the same local delegates
    default: s.why = "unqualified_audio_channel_owner"; return nullptr;
    }
    unsigned char dying = 0;
    if (channelClassOf(ch) < 0 || !rdv(ch + mf::kChannelDying, dying) || (dying & mf::kChannelDyingBit)) return "meter_channel_changed";
    s.owner = true;
    if (!page.transport) { s.why = "transport_unavailable"; return nullptr; }
    if (!page.playing && !page.recording) { s.why = "transport_stopped"; return nullptr; }
    for (unsigned i = 0; i < 4; ++i) {
        const auto& field = meterFields[i];
        if (!delegate(ch, field)) { s.why = "no_qualified_stock_local_delegate"; return nullptr; }
        if (field.flag) {
            uint32_t flags = 0;
            if (!rdv(ch + field.delegate + 0x20, flags)) { s.why = "native_clip_cell_unreadable"; return nullptr; }
            s.clip = (flags & 0x100u) != 0;
        } else if (!rdv(ch + field.delegate + 0x50, s.values[i]) || !std::isfinite(s.values[i]) || s.values[i] < 0) {
            s.why = "meter_value_unavailable_or_invalid"; return nullptr;
        }
        if (!delegate(ch, field)) return "meter_delegate_rebound_during_read";
    }
    s.at = nowMs();
    return nullptr;
}
static const char* meterPage(const Request& q, Meters& page) {
    static TransportMemory t;
    page.transport = guardedTransportMemory(t, q.root) && t.playing.read && t.recording.read;
    if (t.identityMismatch) { mx::setMismatch(t.error); return "transport_identity_changed"; }
    if (page.transport) {
        page.transportMain = t.main; page.api = t.api;
        page.playing = t.playing.value; page.recording = t.recording.value;
    }
    static mx::MixRoot root;
    if (const char* error = mixerRoot(root)) return error;
    page.count = root.ch.count; page.mixer = root.mixer; page.parent = root.channels;
    if (q.offset > page.count) return "channel_meter_page_offset_out_of_range";
    uintptr_t one = 0;
    if (q.serial) if (const char* error = getChannel(q.serial, one)) return error;
    const unsigned end = q.serial ? page.count : (std::min)(page.count, q.offset + q.limit);
    for (unsigned i = q.offset; i < end; ++i) {
        Sample s; s.index = i; s.channel = mx::childAt(root.ch, i);
        if (q.serial && s.channel != one) continue;
        if (const char* error = sample(page, s)) return error;
        if (q.serial && s.serial != q.serial) return "meter_channel_changed";
        for (const auto& other : page.rows) if (s.channel == other.channel || s.serial == other.serial) return "duplicate_meter_channel";
        page.rows.push_back(s);
    }
    return q.serial && page.rows.size() != 1 ? "meter_channel_changed" : nullptr;
}
static bool stablePage(const Meters& a, const Meters& b) {
    if (a.mixer != b.mixer || a.parent != b.parent || a.count != b.count || a.rows.size() != b.rows.size() ||
        a.api != b.api || a.transportMain != b.transportMain || a.transport != b.transport || a.playing != b.playing ||
        a.recording != b.recording) return false;
    for (size_t i = 0; i < b.rows.size(); ++i) {
        const auto& r = a.rows[i]; const auto& s = b.rows[i];
        if (r.serial != s.serial || r.index != s.index || r.channel != s.channel || r.vt != s.vt ||
            r.owner != s.owner || !!r.why != !!s.why || (r.why && strcmp(r.why, s.why))) return false;
    }
    return true;
}
static void rememberMeter(const Request& q, const Meters& p, const Sample& first, Sample& s) {
    Previous* target=previous217(q,s);
    if (s.why) { if (target) *target={}; return; }
    const auto& prev = *target;
    const bool recent = prev.serial == s.serial && prev.channel == s.channel && prev.vt == s.vt &&
        prev.mixer == p.mixer && prev.epoch == mx::epoch && prev.root == q.root && prev.at <= first.at &&
        first.at <= s.at && s.at - prev.at <= 500;
    auto moved = [&](const Sample& now) {
        return now.values[0] != prev.current || now.values[3] != prev.peak;
    };
    s.live = recent && moved(first) && moved(s);
    s.steady = recent && !moved(first) && !moved(s);
    *target = {mx::epoch, s.at, q.root, p.mixer, s.channel, s.vt, s.serial, s.values[0], s.values[3]};
}
static void emitMeter(FILE* f, const Meters& p, const Sample& s) {
    const char* reason = s.why ? s.why : s.live ? nullptr : "recent_native_meter_change_unverified";
    const bool stopped = p.transport && !p.playing && !p.recording;
    const char* status = s.live ? "live" : s.owner && (stopped || !s.why) ? "stale" : "unavailable";
    fprintf(f, "{\"channel\":\"%llx-%u\",\"track_id\":\"%llx-%u\",\"index\":%u,\"qualified_audio_owner\":%s,"
        "\"availability\":\"%s\",\"availability_reason\":", mx::epoch, s.serial, mx::epoch, s.serial, s.index, jb(s.owner), status);
    js(f, reason);
    fprintf(f, ",\"recent_two_sample_steady\":%s", jb(s.steady));
    if (s.live) fprintf(f, ",\"peak\":%.9g,\"max_hold\":%.9g,\"clip\":%s,\"sample_timestamp_ms\":%llu,"
        "\"freshness_basis\":\"independently_confirmed_recent_native_meter_change\"", static_cast<double>(s.values[3]),
        static_cast<double>(s.values[1]), jb(s.clip), static_cast<unsigned long long>(s.at));
    else fputs(",\"peak\":null,\"max_hold\":null,\"clip\":null,\"sample_timestamp_ms\":null", f);
    fprintf(f, ",\"meter_tap\":\"unknown\",\"unit\":\"linear\",\"timestamp_basis\":\"monotonic_observation_not_audio_thread\","
               "\"transport_playing\":%s,\"transport_recording\":%s,\"native_meter_cache\":[",
        p.transport ? jb(p.playing) : "null", p.transport ? jb(p.recording) : "null");
    for (unsigned i = 0; i < 4; ++i) {
        const auto& field = meterFields[i];
        fprintf(f, "%s{\"name\":\"%s\",\"status\":\"%s\",\"available\":%s,\"value\":", i ? "," : "", field.name,
            s.why ? status : "observed", jb(!s.why));
        if (s.why) fputs("null", f); else if (field.flag) fputs(jb(s.clip), f); else fprintf(f, "%.9g", static_cast<double>(s.values[i]));
        fprintf(f, ",\"unit\":\"%s\",\"observed_monotonic_ms\":", field.flag ? "native_clip_flag" : "linear_amplitude");
        if (s.why) fputs("null", f); else fprintf(f, "%llu", static_cast<unsigned long long>(s.at));
        fputs(",\"engine_sample_time\":null,\"engine_freshness_verified\":false,\"reason\":", f); js(f, s.why); fputc('}', f);
    }
    fputs("]}", f);
}
static void meters(FILE* f, const char* op, Text wire) {
    Request q;
    if (!scope(wire, q)) return refusal(f, "invalid_channel_meter_request");
    const bool ok = wire.substr(0, 10) == ":track_id=" ? channel(wire, q) :
        take(wire, ":offset=") && digits(wire, q.offset, 10, true) && q.offset <= 65535 &&
        take(wire, ":limit=") && digits(wire, q.limit) && q.limit <= 64;
    if (!ok || !wire.empty()) return refusal(f, "invalid_channel_meter_request");
    Meters a, b;
    auto read = [&]() -> const char* {
        if (const char* e = meterPage(q, a)) return e;
        if (const char* e = meterPage(q, b)) return e;
        return stablePage(a, b) ? nullptr : "meter_owner_or_transport_changed";
    };
    if (!observe(f, q, read)) { for (auto& p : lastMeter) p = {}; return; }
    if (!b.playing && !b.recording) for (auto& p : lastMeter) p = {};
    header(f, q, op);
    fprintf(f, ",\"source\":\"memory_local_channel_delegates\",\"owner_scope_verified\":true,"
               "\"channel_count\":%u,\"offset\":%u,\"channels\":[", b.count, q.offset);
    for (size_t i = 0; i < b.rows.size(); ++i) {
        if (b.playing || b.recording) rememberMeter(q, b, a.rows[i], b.rows[i]);
        if (i) fputc(',', f);
        emitMeter(f, b, b.rows[i]);
    }
    fputs("]}", f);
}
} // namespace p4

// H3 is an existence check only. 15's loudness module pins and ranges do not apply.
// Never ask Cubase for a BigMeter: its getter may create one.
namespace p4 {
// P217. R20 H-routing rows lo.off.{main,outputs,selfbus,dict} and R14 mixer
// profile. There is no confirmed 16 join from VU's selected source to the
// terminal of Main. Therefore the two answers stay separate. No getter.
constexpr uintptr_t kSelfBus217 = 0x15a8;
struct Reference217 {
    uintptr_t bus=0, outputs=0, output=0, vuBus=0;
    uintptr_t first=0, last=0, wrapper=0, controller=0, controllerVt=0;
    int32_t count=-1, entries=-1;
    unsigned serial=0; unsigned long long epoch=0;
    const char* why=nullptr;
    bool vuBusRead=false, bigPresent=false, directory=false, internal=false, sdk=false;
    bool sameMain(const Reference217& b) const {
        return bus==b.bus && outputs==b.outputs && output==b.output && count==b.count &&
               serial==b.serial && epoch==b.epoch && ((!why && !b.why) || (why && b.why && !strcmp(why,b.why)));
    }
    bool sameMeter(const Reference217& b) const {
        return vuBusRead==b.vuBusRead && vuBus==b.vuBus && bigPresent==b.bigPresent && first==b.first && last==b.last &&
               entries==b.entries && directory==b.directory && internal==b.internal &&
               wrapper==b.wrapper && controller==b.controller && controllerVt==b.controllerVt && sdk==b.sdk;
    }
};
static void reference217(const mx::MixRoot& root, Reference217& m) {
    namespace hm217 = host16::mixer;
    if (!rdv(root.mixer+0xa10,m.bus) || !m.bus) { m.why="main_bus_absent_or_unreadable"; return; }
    // CmArray is embedded, like p1_master_loudness_owner::collection. Never
    // fall back to the first output, the selected channel or a display name.
    const uintptr_t list = root.mixer+0xb10;
    int32_t cap=0;
    if (!vtIs(list,hm217::kCmArrayVt) || !rdv(list+hm217::kArrCount,m.count) ||
        !rdv(list+hm217::kArrCapacity,cap) || m.count<0 || cap<m.count ||
        static_cast<unsigned>(m.count)>mx::kMaxChildren || !rdv(list+hm217::kArrItems,m.outputs) ||
        (m.count && !object(m.outputs))) { m.why="main_output_array_unconfirmed"; return; }
    unsigned matches=0;
    for (int32_t i=0; i<m.count; ++i) {
        uintptr_t outputCandidate217=0, bus=0;
        if (!rdv(m.outputs+sizeof(uintptr_t)*static_cast<unsigned>(i),outputCandidate217) || !object(outputCandidate217)) {
            m.why="main_output_entry_unreadable"; return;
        }
        // R20 lo.off.selfbus, slot 139. An unknown output family prevents a
        // uniqueness conclusion; no new refusal for the surrounding audit.
        uintptr_t vt=0;
        if (!rdv(outputCandidate217,vt) || vt<state.base || vt-state.base>=state.report.image.size ||
            !slotIs(vt-state.base,139,0x1a45ce0) || !rdv(outputCandidate217+kSelfBus217,bus)) {
            m.why="output_bus_accessor_unconfirmed"; return;
        }
        if (bus==m.bus) { ++matches; m.output=outputCandidate217; }
    }
    if (matches!=1) { m.why=matches?"main_output_ambiguous":"main_output_not_in_array"; return; }
    unsigned live=0;
    for (unsigned i=0; i<root.ch.count; ++i) if (mx::childAt(root.ch,i)==m.output) ++live;
    unsigned char dying=0;
    if (live!=1 || !vtIs(m.output,0x4571050) || mx::classOf(m.output)<0 ||
        channelClassOf(m.output)<0 || !rdv(m.output+mf::kChannelDying,dying) ||
        (dying & mf::kChannelDyingBit)) { m.why="main_output_not_unique_live_output_channel"; return; }
    m.serial=mx::serialFor(m.output); m.epoch=mx::epoch;
    if (!m.serial || !m.epoch) m.why="main_output_channel_handle_unavailable";
}
static void meterDetails217(Reference217& m, uintptr_t big, uintptr_t effect) {
    m.bigPresent=true;
    m.directory=rdv(big+0x78,m.entries) && m.entries>=0 && rdv(big+0x80,m.first) &&
        rdv(big+0x88,m.last) && ((m.entries==0 && !m.first && !m.last) ||
        (m.entries>0 && object(m.first) && object(m.last)));
    // Value-directory nodes have no qualified 16 key layout yet. The only
    // information taken here is the directory's envelope and the PP1 chain.
    m.internal=vtIs(effect,mf::kInternalEffectVt0);
    m.sdk=m.internal && vtIs(effect+mf::kNodeHandler,mf::kHandlerVt) &&
        vtIs(effect+mf::kNodeAccess,mf::kAccessVt) &&
        rdv(effect+mf::kNodeAccess+mf::kAccessWrapper,m.wrapper) && vtIs(m.wrapper,mf::kWrapperVt) &&
        rdv(m.wrapper+mf::kWrapperController,m.controller) && object(m.controller) &&
        rdv(m.controller,m.controllerVt) && m.controllerVt &&
        !(m.controllerVt>=state.base && m.controllerVt-state.base<state.report.image.size);
}
static void emitReference217(FILE* f,const Reference217& a,const Reference217& b) {
    const bool main=a.sameMain(b), meter=a.sameMeter(b);
    const bool identified=main && !b.why && b.serial && b.epoch;
    fputs(",\"main_output_reference\":{\"channel\":",f);
    if (identified) fprintf(f,"\"%llx-%u\"",b.epoch,b.serial); else fputs("null",f);
    fputs(",\"reason\":",f); js(f,main?b.why:"main_output_changed_during_observation");
    fputs(",\"output_count\":",f);
    if (main && b.count>=0 && static_cast<unsigned>(b.count)<=mx::kMaxChildren) fprintf(f,"%d",b.count);
    else fputs("null",f);
    fprintf(f,",\"same_output_verified\":%s,\"meter_source_verified\":false,\"selected_channel_verified\":false,"
              "\"vu_bus_distinct\":%s,\"binding_count\":",
            jb(identified),main && meter && b.bus && b.vuBusRead && b.vuBus?jb(b.vuBus!=b.bus):"null");
    if (meter && b.directory) fprintf(f,"%d",b.entries); else fputs("null",f);
    fprintf(f,",\"internal_effect_class\":%s,\"controller_chain_present\":%s,\"meter_chain_stable\":%s}",
            jb(meter && b.internal),jb(meter && b.sdk),a.bigPresent && b.bigPresent ? jb(meter) : "null");
}
struct LoudnessProbe {
    Reference217 main;
    uintptr_t mixer = 0, vu = 0, big = 0, effect = 0;
    bool operator==(const LoudnessProbe& b) const {
        return mixer == b.mixer && vu == b.vu && big == b.big && effect == b.effect;
    }
};
static const char* peekLoudness(LoudnessProbe& p) {
    static mx::MixRoot root;
    if (const char* e = mixerRoot(root)) return e;
    p.mixer = root.mixer;
    reference217(root, p.main);
    if (!rdv(p.mixer + 0xe60, p.vu)) return "VU_owner_unreadable";
    if (!p.vu) return nullptr;
    if (!vtIs(p.vu, 0x4576728) || mx::classOf(p.vu) < 0 || !rdv(p.vu + 0x1808, p.big)) return "VU_owner_or_slot_unqualified";
    p.main.vuBusRead = slotIs(0x4576728,139,0x1a45ce0) && rdv(p.vu + kSelfBus217, p.main.vuBus);
    if (!p.big) return nullptr;
    if (!vtIs(p.big, 0x4577280) || !rdv(p.big + 0x48, p.effect) || (p.effect && !object(p.effect)))
        return "big_meter_identity_unavailable";
    meterDetails217(p.main, p.big, p.effect);
    return nullptr;
}
static void loudness(FILE* f, Text wire) {
    Request q;
    if (!scope(wire, q) || wire != ":audit=1") return refusal(f, "H3_metadata_only_expected_pid_root_and_audit_1");
    LoudnessProbe a, b;
    auto read = [&]() -> const char* {
        if (const char* e = peekLoudness(a)) return e;
        if (const char* e = peekLoudness(b)) return e;
        return a == b ? nullptr : "big_meter_changed_during_read";
    };
    if (!observe(f, q, read)) return;
    header(f, q, "inspect_master_loudness");
    emitReference217(f, a.main, b.main);
    fprintf(f, ",\"audit_only\":true,\"meter_created\":false,\"controller_calls\":0,\"vu_present\":%s,"
        "\"big_meter_present\":%s,\"effect_present\":%s,\"availability\":\"unavailable\",\"loudness\":null,"
        "\"owner_scope_verified\":false,\"availability_reason\":", jb(b.vu != 0), jb(b.big != 0), jb(b.effect != 0));
    js(f, !b.vu ? "VU_channel_absent" : !b.big ? "big_meter_not_initialized" : !b.effect ? "big_meter_has_no_effect" :
        "H3_main_output_join_controller_units_ranges_and_silence_floor_unverified");
    fputc('}', f);
}
} // namespace p4
