#pragma once
// R18-A (2026-12-22): automation WRITES on Cubase 16 -- the 15 channel point ops on the write ladder (W6 one row, W7 batches),
// default OFF. Built and offline-tested; NOT host-verified. Included by host16/host16_write.inc inside namespace wr (it uses the
// ladder's state, gates, history read, command route and yields) and the automation read (namespace au: the lane / point walk).
//
// Operations (the 15 ids and reply shapes; the scope is the 16 one of inspect_channel_automation_lane):
//   preview_channel_automation_points:<scope>                                   W1+: read only (snapshot + frame token)
//   edit_channel_automation_points:<scope>:expected_owner=<hex>:expected_lane=<hex>:expected_frame=<hex>:
//       time_unit=project_canonical_seconds:value_unit=<unit>:edits=<a>,<id>,<time>,<value>|...   W6 (one row) / W7 (batch)
//       a: 1 add (id 0), 2 value, 3 time, 4 both, 5 remove; time = seconds or <n>t (project ticks, 16)
//   undo_ / redo_ / retain_ / reconcile_channel_automation_points:<scope>:receipt=<n>   W6: the receipt of the last edit
//   <scope> = expected_pid=<pid>:expected_root=<hex>:track_id=<16 track ref hex>:parameter_key=<volume|mute|pan|send<N>_level|native_<key>>
//   Every other 15 automation write op (curve, lane create / ensure, plugin points / curve, legacy existing points) is
//   answered with its named refusal and the live observation that would resolve it (no level needed, nothing called).
// Pass 2 (2026-12-22): values in 15's units -- volume = linear_gain by the replicated gain law (A5, mode 0; the bodies are
//   digest-checked), plugin lanes (parameter_key=native_<ParamID+0x1069>) = SDK_normalized through the memory route lane ->
//   VstCtrlInternalEffect -> VstUnitNode tree -> VstParamValue min / max (O10; continuous writes, stepped reads); the 15
//   legacy receipt ops undo / redo / retain / reconcile_existing_automation_points answer exactly as 15 does when no legacy
//   receipt exists (the 16 channel receipt is refused by 15's name). Curve and lane create are wired (pass 3, W6 / W8). Still refused:
//   the 15 plugin selector ops, legacy edit / inspect (15 mixer handle + owner object).
//
// 15 behaviour copied (p0_channel_automation_points_native.inc PointWriter + automation_exact_point_writer.inc):
//   ONE pending receipt; open = idle history + prior top + complete before frame == the caller's owner / lane / frame token,
//   no point property store, every id in the lane, gain law for volume values; stage on ONE mode-0 edit aggregate (add:
//   detached point, setStart without edit, value with edit, Add; value: typed slot 4; time: generic slot 21; remove: Remove);
//   precommit = history top unchanged, mode 0, queued frame == before; no-op answered without Submit; ONE Submit with the 15
//   label; owned = our label on top (one step); independent readback; effect = expected frame; a failed effect keeps the
//   receipt (no automatic recovery: 15 channel writer recoverImmediately false); an unowned submit keeps an unowned receipt.
// 16 differences: undo / redo are the W1 Edit|Undo / Edit|Redo commands (history slot 5 / 6 not pinned on 16) with the same
//   readback; times are compared in stored ticks within kTickNoise; the edit aggregate, the lane context and the point
//   factory are NOT high on 16: production refuses at acquisition by name (kAutoWriteRefused), the offline harness supplies
//   them (HOST16_AUTOMATION_WRITE_TEST_ACQUIRE / _DETACHED, never defined in the tree).
// RED LINE: nothing here calls, addresses or reads the lane container getter (lane slot 70) or the capability query; the
//   points are the automation read's memory walk (lane +0x58).
// 309: 15 automation_lane_display::emit; implemented next to the existing 16 view handlers.
static const char* revealEditedLane309(uintptr_t root, uintptr_t node, uintptr_t lane);
namespace aw {
namespace awc = host16_automation_write_core;
namespace awp = host16::automation_write_profile;
namespace awf = host16::automation_write_profile::facts;
namespace ap = host16_automation_profile;
namespace aoff = host16_automation_profile::off;

struct AutoState {
    bool stepPreview = false, stepUndo = false;   // W6 proof: a preview passed at W4; W7 proof: a W6 edit undone exactly by its receipt
    unsigned long long previews = 0, edits = 0, undos = 0, redos = 0, refusals = 0, requestSerial = 0, receiptSerial = 0, released = 0;   // released: receipts dropped with their closed project
};
static AutoState as;

// ── gates over the automation write profile (call_gate::check, as wgate) ──
static const calls::CallTarget* aentry(const char* id) { for (const auto& t : awp::kAutoWriteTargets) if (!strcmp(t.id, id)) return &t; return nullptr; }
static bool agate(uintptr_t object, const char* id, bool forCall) {
    const auto* e = aentry(id);
    if (!e || !object || !objectAddressOk(object)) {
        if (!gateLog.id) { gateLog.id = id; gateLog.why = !e ? "call_target_not_in_automation_write_table" : "callee_object_not_in_committed_memory"; gateLog.object = object; }
        return false;
    }
    ++gateLog.checked;
    const auto g = cg::check(state.report.image, state.base, object, e, forCall, Reader{});
    if (!g.ok && !gateLog.id) { gateLog.id = id; gateLog.why = g.why; gateLog.object = object; if (g.seen.rttiOk) memcpy(gateLog.rtti, g.seen.rtti, sizeof(gateLog.rtti)); }
    return g.ok;
}
static uintptr_t atarget(uintptr_t object, const char* id) { if (!agate(object, id, true)) return 0; return state.base + aentry(id)->targetRva; }
static constexpr const char* kStepsUnknown = "plugin_point_stepped_codec_rejected";   // 15 plugin-point-write-backend.hpp:62: the range names no step count
static const awp::Refused& refused(const char* id) {
    for (const auto& r : awp::kAutoWriteRefused) if (!strcmp(r.id, id)) return r;
    return awp::kAutoWriteRefused[0];
}

// ── pass 3: the gate kind "fixed-address function" (host16_fixed_gate.hpp; R19-I: the shared table host16_fixed_profile.hpp) ──
static const host16::fixed::FixedTarget* fentry(const char* id) { return host16::fixed::find(host16::fixed::kRows, id); }
static bool frow(const host16::fixed::FixedTarget& e) { return !strncmp(e.id, "fx.", 3); }   // this lane's rows
static uintptr_t ftarget(const char* id) {
    const auto* e = fentry(id);
    ++gateLog.checked;
    const auto r = host16::fixed::check(state.base, e, [](uintptr_t a) { return rc::imageClass(state.report.image, a) == rc::AddressClass::ImageCode; }, Reader{});
    if (!r.ok) { if (!gateLog.id) { gateLog.id = id; gateLog.why = r.why; gateLog.object = 0; } return 0; }
    return state.base + e->rva;
}

// ── acquisition (production: the aggregate is refused by name (E1); offline harness: supplied) ──
// pass 3 (A1): the lane time context is 15's own route, project slot 16(nullptr) -> root context slot 3(lane generic), both
// owned and released after the edit (15 automation_exact_point_writer clear()); gated calls, made only once the aggregate exists.
// Each reference is independently owned. An acquired object with a failed
// type/release gate cannot be disposed through a guessed or cached entry.
enum RefBit : unsigned { RefAggregate = 1, RefLane = 2, RefRoot = 4, RefAll = 7 };
struct Objects {
    uintptr_t agg = 0, context = 0, rootContext = 0;
    const char* why = nullptr; const char* resolver = nullptr;
    unsigned obtained = 0, blocked = 0, attempted = 0, returned = 0;
    const char* lost = nullptr; bool fault = false;
};
static void lostReference(Objects& o, unsigned bit, const char* why) {
    o.blocked |= bit;
    if (!o.lost) o.lost = why;
    if (!o.why) o.why = why;
}
static bool releaseReady(Objects& o, uintptr_t p, unsigned bit, bool perform) {
    if (!(o.obtained & bit) || (o.blocked & bit) || (o.attempted & bit) || !p) return false;
    const uintptr_t t = bit == RefAggregate ? wtarget(p, "w.agg.release") : atarget(p, "w.actx.release");
    if (!t) {
        lostReference(o,bit,bit == RefAggregate ? "automation_aggregate_release_gate_refused" :
                       bit == RefRoot ? "automation_root_context_release_gate_refused" : "automation_lane_context_release_gate_refused");
        return false;
    }
    if (!perform) return true;
    o.attempted |= bit;
    wcall();
    // Release returns a reference count, not a status. Success means the
    // trusted call returned; never dereference a reference after release.
    reinterpret_cast<ReleaseFn>(callAddress(t))(reinterpret_cast<void*>(p));
    o.returned |= bit;
    return true;
}
static bool releasable(Objects& o) {
    const bool a = releaseReady(o, o.agg, RefAggregate, false);
    const bool b = releaseReady(o, o.context, RefLane, false);
    const bool c = releaseReady(o, o.rootContext, RefRoot, false);
    return a && b && c;
}
static void releaseContexts(Objects& o) {   // 15 clear(): context, then rootContext
    if (releaseReady(o,o.context,RefLane,true)) o.context = 0;
    if (releaseReady(o,o.rootContext,RefRoot,true)) o.rootContext = 0;
}
static void releaseAggregate(Objects& o) {
    if (releaseReady(o,o.agg,RefAggregate,true)) o.agg = 0;
}
static bool refsAccounted(const Objects& o) {
    return !o.fault && !o.lost && !o.blocked && o.obtained == o.returned && o.attempted == o.returned;
}
static void emitRefs(FILE* f, const Objects& o) {
    fprintf(f,",\"release_report\":{\"mask_order\":\"1=aggregate,2=lane_context,4=root_context\","
              "\"obtained\":%u,\"blocked\":%u,\"attempted\":%u,\"returned\":%u,\"complete\":%s,\"why\":",
            o.obtained,o.blocked,o.attempted,o.returned,jb(refsAccounted(o)));
    js(f, o.lost ? o.lost : o.fault ? "guarded_host_call_did_not_return" : nullptr);
    fputc('}', f);
}
static void laneContext(Objects& o, uintptr_t root, uintptr_t laneGeneric) {
    using Get = uintptr_t (*)(void*, void*);
    const uintptr_t t1 = atarget(root, "w.actx.root");
    if (!t1) { o.why = "lane_time_context_call_gate_refused"; return; }
    wcall(); o.rootContext = reinterpret_cast<Get>(callAddress(t1))(reinterpret_cast<void*>(root), nullptr);
    if (!o.rootContext) { o.why = "automation_lane_time_context_unavailable"; return; }
    o.obtained |= RefRoot;
    const uintptr_t t2 = atarget(o.rootContext, "w.actx.lane");
    if (!t2) {
        lostReference(o,RefRoot,"lane_time_context_class_refused_root_context_not_released");
        return;
    }
    if (!releaseReady(o,o.rootContext,RefRoot,false)) return;
    wcall(); o.context = reinterpret_cast<Get>(callAddress(t2))(reinterpret_cast<void*>(o.rootContext), reinterpret_cast<void*>(laneGeneric));
    if (!o.context) { o.why = "automation_lane_time_context_unavailable"; return; }
    o.obtained |= RefLane;
    releaseReady(o,o.context,RefLane,false);
}
// R19-I: the aggregate comes from the shared W2 route (broker lookup -> a FRESH PProjectEdit@16, checked: class, mode 0, no
// macro, refcount 1), behind the one acquisition switch; a detached point from the same route behind its own record (A2).
static void acquireObjects(Objects& o, uintptr_t root, uintptr_t laneGeneric) {
    rc::resetInPlace(o);
    if (!editsConfirmed()) { o.why = host16_write_confirm::kEditUnconfirmedReason; o.resolver = host16_write_confirm::kEditUnconfirmedResolver; return; }   // R19-I: before every route, the harness one too
#ifdef HOST16_AUTOMATION_WRITE_TEST_ACQUIRE
    uintptr_t unused = 0;
    HOST16_AUTOMATION_WRITE_TEST_ACQUIRE(o.agg, unused, laneGeneric);   // offline harness only: a fake PProjectEdit@16 (the context: A1 below)
    if (!o.agg) { o.why = "edit_aggregate_acquisition_refused_by_test"; o.resolver = host16_write_confirm::kEditUnconfirmedResolver; return; }
#else
    auto get = [&] {
        NativeRegionCacheScope regions; rc::resetInPlace(run);
        if (!wbodiesOf(3)) { o.why = "acquisition_body_pin_mismatch"; return; }
        if ((o.why = registryCheck(false, false)) != nullptr) return;
        o.agg = acquireAggregate(); if (!o.agg) o.why = run.why ? run.why : "edit_aggregate_unavailable";
    };
    if (!H16_GUARD(get, "host16_write_automation_acquire")) { o.fault = true; o.why = "read_chain_guarded_fault_during_host_call"; state.hostFault = true; latch("r18a_acquire", o.why); return; }
    if (run.ledger.unreleasable) {
        lostReference(o,RefAggregate,run.ledger.unreleasableWhy);
        keptObject("r18a_acquire", run.ledger.unreleasableWhy);
    }
    if (o.why) return;
#endif
    o.obtained |= RefAggregate;
    auto body = [&] {
        NativeRegionCacheScope regions;
        if (releaseReady(o,o.agg,RefAggregate,false)) laneContext(o, root, laneGeneric);
    };
    if (!H16_GUARD(body, "host16_write_automation_lane_context")) {
        o.fault = true; o.why = "read_chain_guarded_fault_during_host_call"; state.hostFault = true;
        latch("r18a_lane_context", o.why); return;
    }
    if (!o.why) return;
    auto undo = [&] {
        NativeRegionCacheScope regions;
        releaseContexts(o);
        releaseAggregate(o);
    };
    if (!H16_GUARD(undo, "host16_write_automation_lane_context_release")) {
        o.fault = true; state.hostFault = true; latch("r18a_lane_context", "read_chain_guarded_fault_during_host_call");
    }
}
static uintptr_t detachedPoint() {   // a new MParamEvent (primary), or 0 (refused: detachedPointWhy)
#ifdef HOST16_AUTOMATION_WRITE_TEST_DETACHED
    return HOST16_AUTOMATION_WRITE_TEST_DETACHED();
#else
    if (!editsConfirmed()) return 0;   // the shared acquisition record; the factory itself is asked as on 15
    return acquireAutomationPoint();
#endif
}

static const char* detachedPointWhy() {   // 15 makeDetached: one name when the factory gives nothing (automation_exact_point_writer.inc:114)
#ifndef HOST16_AUTOMATION_WRITE_TEST_DETACHED
    if (!editsConfirmed()) return host16_write_confirm::kEditUnconfirmedReason;
    if (run.why && strcmp(run.why, "detached_event_lookup_returned_null")) return run.why;
#endif
    return "automation_float_point_factory_unavailable";
}

// ── capture: the automation read's two-walk memory frame of ONE lane -> awc::Frame (static frames) ──
static awc::Frame fBefore, fQueued, fAfter, fExpected, fNow, rBefore, rAfter;
static awc::Rows<awc::Row> canonical;
static awc::Rows<double> rowSeconds; static awc::Rows<float> rowRaw;
struct LaneInfo { host16_plugin_scope::Owner verified; bool ok = false; uintptr_t track = 0, lane = 0, owner = 0, node = 0; bool nested = false; char deviceClass[96] = {}; bool deviceRead = false;
                  host16_automation_codec::plugin::Range range; bool paramOwnerAgrees = false; uintptr_t slot = 0; mr::Domain16 domain; };   // pass 2: the plugin parameter range (O10); slot: the send slot; domain: LaneRow::domain
static LaneInfo laneInfo;
static bool secondsOk = false;
static bool ticksConfirmed = false;   // the unit of the stored times is known: ticks, or project seconds (storedSeconds)
static bool storedSeconds = false;    // of the last captured lane: linear time base
static const char* capturedTimeUnit() {
    return secondsOk ? "project_canonical_seconds" : ticksConfirmed && !storedSeconds ? "stored_native_ticks" : "stored_native_time";
}
static bool laneLatch = false;
// May this track kind be answered: decided once, by the ownership lane's au::trackKind (host16_automation_read.inc), which answers
// separately for reads and for writes. A kind admitted by an observation in this session is writable at once, as on 15.
// Three routes wait for one observation each: the parameter object of a plug-in lane (O10), the slot of a send lane, the panner of a pan lane (O8). `probing` is the
// audit or ticket form of the preview, which reports a closed route and writes nothing.
static bool probing = false;
static bool sendKey(const awc::Scope& sc) { return sc.kind == awc::Key::Send; }
static bool panKey(const awc::Scope& sc) { return sc.kind == awc::Key::Pan; }
// Mirror the scoped read. Existing point capture and hidden lane collection
// capture share the same layer eligibility, mixer binding and device test.
static void allowLayerWrite298(au::WalkReq& q, const awc::Scope& sc, const ap::Confirm& c) {
    if (au::canTryFolderDevice231(c) && !sc.plugin.named() &&
            (sc.kind == awc::Key::Volume || sc.kind == awc::Key::Mute || panKey(sc)))
        au::allowLayer298(q, c);
}
static bool laneProbe = false;   // the audit form of ensure (below)
static bool routeServed(const awc::Scope& sc, const ap::Confirm& c) {
    const auto on = host16_automation_structure::now();
    if (panKey(sc)) return c.laneOwnerKind || c.laneOwnerDevice || on.panLanes;
    return sendKey(sc) ? on.sendLanes : sc.kind != awc::Key::Native || c.pluginParamRoute || on.pluginRoute;
}
static bool routeTicketed(const awc::Scope& sc) {   // this session compared the route on a real lane
    const auto& on = host16_automation_structure::session().on;
    return sendKey(sc) ? on.sendLanes : panKey(sc) ? on.panLanes : sc.kind == awc::Key::Native && on.pluginRoute;
}
static bool ownsPan(const au::LaneRow& L, const ap::Confirm& c) { return au::panLane(L, c) || ((probing || laneProbe || host16_automation_structure::now().panLanes) && au::deviceIsPanner(L)); }
static const char* channelValueWhy(const awc::Scope& sc, const ap::Confirm& c, uint32_t key) {   // the ticket of a send lane compares its values
    // Typed stock controls only. Mute is encoded by awc::encodeStock as
    // exact 0 or 1. Neither a raw native key nor a routing switch qualifies.
    if (sc.kind == awc::Key::Mute && sc.nativeKey == 0x403u && key == sc.nativeKey &&
            !sc.plugin.named() && c.valueNormalisation) return nullptr;
    return sc.kind == awc::Key::Pan || sendKey(sc) ? nullptr : au::valueGateWhy(c, key);
}
// daily163a: MDeviceTrackEvent is shared with groups. Verify the current mixer
// registration AND this effect's parent channel, not the channel's displayed name.
// No laneJoin here: it would replace au::snaps while capture is using the snapshot.
static bool treePluginRequest(au::WalkReq& q, const awc::Scope& sc, const ap::Confirm& c) {
    if (!c.instrumentOwnerLane || !host16_automation_structure::built().pluginRoute ||
            sc.kind != awc::Key::Native || !sc.plugin.named() || sc.nativeKey < aoff::kPluginKeyBias || !sc.track)
        return false;
    // Local tree lookup only. Keep the session's existing flags and add
    // only the classes whose scoped plug-in path is available on this build.
    q.nestedOwner = sc.plugin;
    q.fxPosition = host16_live::automation_nested_fx_parameter;
    for (unsigned i = 0; i < sizeof(ap::kTrackNodeClasses) / sizeof(ap::kTrackNodeClasses[0]); ++i) {
        const int cls = static_cast<int>(i);
        if (au::samplerTrack291(cls,c)) {
            q.kinds |= 1u << i;
            q.inFolders |= 1u << i;
        }
        if (au::regularPluginTrack(cls, c) ||
                (q.fxPosition && au::deviceTrackRead(cls))) q.inFolders |= 1u << i;
    }
    return true;
}
static bool regularTreeWrite(const au::TrackRow& t, const ap::Confirm& c) {
    return au::regularNestedPlugin(t, c); // strip193a 008-011 and cluster199a 052-053
}
static const char* nestedPluginOwner(const au::Snapshot& s, const au::TrackRow& t,
                                     uintptr_t device, bool regular, bool creating = false) {
    const char* why = nullptr;
    auto read = [&] {
        NativeRegionCacheScope regions;
        mx::resetRequest();
        if (!mx::pinsOk()) { mx::setMismatch(mx::pinFailure); return; }
        static mx::MixRoot mixer;
        mx::findRoot(mixer);
        if (mixer.error) { why = mixer.error; return; }
        static mx::OwnerIndex index;
        index.prepare(mixer);
        mx::MixJoin join{};
        const bool sample332 = regular && au::samplerTrack291(t.cls,au::confirm());
        const auto* role332 = sample332 ? mr::layerEvent204(ap::kTrackNodeClasses[t.cls].rtti) : nullptr;
        if (sample332 && !role332) { why = "automation_plugin_channel_identity_required"; return; }
        const bool ins = regular && au::instrumentTrack(t.cls);
        // P444: observedOwner verifies the device role, class and kind together.
        // Only registered Group and FX devices join this scoped insert path.
        const bool joined444 = mx::observedOwner(t.track, mixer, join, &index);
        const bool group444 = !regular && joined444 && join.deviceRole == 1;
        const char* role = role332 ? role332->role : group444 ? "GroupChannel" :
                           !regular ? "FxChannel" : ins ? "Synth" : "AudioChannel";
        const char* type = role332 ? role332->channel : group444 ? ".?AVVSTGroupChannel@Steinberg@@" :
                           !regular ? ".?AVVSTFxChannel@Steinberg@@" :
                           ins ? ".?AVVstInstrumentChannel@Steinberg@@" : ".?AVVSTAudioChannel@Steinberg@@";
        if (!joined444 || !join.primary || strcmp(join.kind, role)) {
            why = regular ? "automation_plugin_channel_identity_required" : "automation_fx_channel_identity_required"; return;
        }
        const int cls = mx::classOf(join.primary);
        if (cls < 0 || strcmp(mx::hm::kNodeClasses[cls].rtti, type)) {
            why = regular ? "automation_plugin_channel_class_required" : "automation_fx_channel_class_required"; return;
        }
        if (index.owner(device, &why) != join.primary || why) {
            if (!why) why = regular ? "automation_plugin_not_on_current_channel" : "automation_effect_not_on_current_fx_channel";
            return;
        }
        const uintptr_t laneChannel = mx::laneChannel(s, t, mixer, &why, &index);
        // First lane: no lane can yet name the channel. Both the current
        // track join and instance must still identify the same live channel.
        if ((laneChannel || !creating) && laneChannel != join.primary && !why)
            why = regular ? "automation_lane_channel_disagrees_with_track" : "automation_lane_channel_disagrees_with_fx_track";
    };
    if (!H16_GUARD(read, "host16_automation_nested_fx_owner")) return "read_chain_guarded_read_fault";
    if (mx::mismatch) { laneLatch = true; return mx::mismatchWhy ? mx::mismatchWhy : "automation_fx_mixer_pin_mismatch"; }
    return why;
}
static const char* exactNestedOwner(au::WalkReq& q, const awc::Scope& sc, const au::Snapshot& s,
                                    const au::TrackRow& t, const au::LaneRow& lane, bool regular) {
    q.rawOwner = sc.plugin;
    if (!lane.paramFound || !host16_automation_codec::plugin::rangeOk(lane.range))
        return "automation_exact_plugin_parameter_required";
    if (!au::ownsLane(q, lane) || !lane.paramOwnerAgrees || !lane.param || lane.paramWhy ||
        (strcmp(lane.deviceClass, awf::kInternalEffectClass) &&
         (strcmp(lane.deviceClass, host16::strip::kEqClass) || !au::matchedEqLaneDevice(lane))))
        return regular ? "automation_exact_plugin_owner_required" : "automation_fx_exact_plugin_owner_required";
    return nestedPluginOwner(s, t, lane.device, regular);
}
static const char* capture(Registry& g, const awc::Scope& sc, awc::Frame& out) {
    out.complete = false; out.count = 0; laneLatch = false; rc::resetInPlace(laneInfo);
    const ap::Confirm c = au::confirm();
    if (!c.pointList || !c.pointLinks) return !c.pointList ? "point_list_head_tail_unconfirmed_on_build" : "point_links_unconfirmed_on_build";
    if (c.startDomain != ap::StartDomain::ProjectTicks480)
        return c.startDomain == ap::StartDomain::Unconfirmed ? "start_time_domain_unconfirmed" : "stored_seconds_domain_not_wired_for_writes";
    if (panKey(sc) && !probing && !laneProbe && !routeServed(sc, c) && !au::canTryFolderDevice231(c)) return "pan_lane_needs_lane_owner_device_unconfirmed_on_build";
    au::WalkReq q; q.trackRef = static_cast<uintptr_t>(sc.track); q.pointsKey = sc.nativeKey; q.pointCap = ap::kMaxPointsPerLane;
    au::allowAdmitted(q, au::admitted.writes);
    if (!sc.plugin.named() && (sc.kind == awc::Key::Volume || sc.kind == awc::Key::Mute || panKey(sc) || sendKey(sc)))
        au::allowChannelTree201(q, c);
    allowLayerWrite298(q, sc, c);
    const bool treeRequest = treePluginRequest(q, sc, c);
    const au::Frame fr = au::run(g, q, "host16_write_automation_capture");
    if (!fr.guarded) return "read_chain_guarded_read_fault";
    if (au::identityMismatch) { laneLatch = true; return au::identityWhy ? au::identityWhy : "automation_read_identity_mismatch"; }
    if (fr.error) { laneLatch = fr.latched; return fr.error; }
    if (!fr.stable) return "channel_automation_scope_changed_during_points_read";
    const au::Snapshot& s = *fr.snap;
    if (!s.trackCount) return c.nestedTracks ? "track_ref_not_found_in_the_track_tree" : "track_ref_not_a_root_track_folder_children_unavailable_on_build";
    const au::TrackRow& t = s.tracks[0];
    if (t.skipped) return t.skipped;
    if (t.error) return t.error;
    const char* kind = au::trackKind(t, c, false).write;
    const bool fx = treeRequest && au::nestedFxPlugin(q, t, c);
    const bool sampler332 = treeRequest && au::samplerPlugin332(q,t,c);
    const bool regular = sampler332 || (treeRequest && regularTreeWrite(t, c));
    const bool layer298 = au::layerChannel298(q, t, c);
    if (q.layer298 && au::layerTrack298(t.cls, c) && (!layer298 || !t.node || !t.listed || t.nodeAbsent))
        return "automation_layer_node_not_fully_observed";
    const bool mute298 = sc.kind == awc::Key::Mute;
    const bool folderDevice231 = layer298 || au::folderChannel201(q, t, c);
    const bool inChannel201 = folderDevice231 || stockDevice202(t, sc.send, panKey(sc));
    if (!folderDevice231 && !probing && !laneProbe && !routeServed(sc, c)) {
        if (panKey(sc)) return "pan_lane_needs_lane_owner_device_unconfirmed_on_build";
        if (sendKey(sc)) return "send_level_lane_owner_mapping_unavailable_on_build";
    }
    if (q.channelTree201 && t.nested && !inChannel201) return "automation_folder_track_identity_required";
    if (kind && !fx && !regular && !inChannel201) return kind;
    out.folder201 = {};
    if (inChannel201) {
        if (const char* why = resolveChannel201(s, t, sc.send, panKey(sc), out.folder201, laneLatch, mute298)) return why;
    }
    uintptr_t slot = 0;
    if (inChannel201 && (sendKey(sc) || panKey(sc))) slot = out.folder201.device;
    else if (sendKey(sc)) { const char* why = nullptr; slot = mx::laneDeviceOf(g.activeRoot, static_cast<uintptr_t>(sc.track), s, t, sc.send, &why); if (why) return why; }
    const au::LaneRow* L = nullptr; unsigned matches = 0;
    for (unsigned i = t.firstLane; i < t.firstLane + t.laneCount && i < ap::kMaxLanes; ++i) {
        const au::LaneRow& x = s.lanes[i];
        if (x.key != sc.nativeKey) continue;
        if (!host16_plugin_scope::match(sc.plugin, x.deviceRead, x.device, x.controller)) continue;
        if (inChannel201) {
            bool sibling262 = false;
            if (const char* why = checkLane201(out.folder201, x, panKey(sc), sc.send, sibling262, mute298)) return why;
            if (sibling262) continue;
        }
        if (panKey(sc) && !ownsPan(x, c) && !(folderDevice231 && au::deviceIsPanner(x))) continue;
        if (sendKey(sc) && !mx::ownsSendLane(slot, x)) continue;
        ++matches; L = &x;
    }
    if (matches > 1) return "native_key_not_unique_in_track_automation_node";
    if (!L) return sc.plugin.named() ? "no_lane_for_current_plugin_instance_and_parameter" : "channel_automation_existing_lane_required";
    if (sc.kind == awc::Key::Native) {   // pass 2 (O10): a plugin lane needs its parameter
        ap::Confirm route = c; static au::LaneRow own;
        if (!c.pluginParamRoute && (probing || routeServed(sc, c))) {   // the walk looks for it only with the build's own flag
            own = *L; route.pluginParamRoute = true;
            auto find = [&] { NativeRegionCacheScope regions; if (!own.paramTried) au::findParam(own); };
            if (!H16_GUARD(find, "host16_write_automation_parameter")) return "read_chain_guarded_read_fault";
            L = &own;
        }
        if (const char* why = au::pluginCodecWhy(*L, route)) return why;
    }
    if (sc.kind == awc::Key::Native && (!L->deviceRead || !L->device || !L->controller))
        return "plugin_instance_controller_unavailable";
    if (fx || regular) {
        if (const char* why = exactNestedOwner(q, sc, s, t, *L, regular)) return why;
    }
    if (!L->pointsServed || !L->pointsEnded) return L->pointsError ? L->pointsError : "point_chain_not_ended";
    if (!out.rows.room(L->pointCount)) return awc::kNoMemory;
    laneInfo.ok = true; laneInfo.track = t.track; laneInfo.lane = L->lane; laneInfo.owner = L->owner; laneInfo.node = t.node; laneInfo.nested = t.nested; laneInfo.slot = slot; laneInfo.domain = L->domain;
    laneInfo.deviceRead = L->deviceRead; memcpy(laneInfo.deviceClass, L->deviceClass, sizeof(laneInfo.deviceClass));
    out.owner = L->owner; out.lane = L->lane + aoff::kLaneLookupIface; out.key = L->key; out.count = L->pointCount;
    out.plugin = sc.kind == awc::Key::Native; out.pmin = out.pmax = 0; out.pmode = 0; out.param = 0;
    out.binding = {};
    if (out.plugin) laneInfo.verified = out.binding = {L->device,L->controller};
    if (out.plugin) { out.pmin = L->range.min; out.pmax = L->range.max; out.pmode = L->range.mode; out.param = L->param; laneInfo.range = L->range; laneInfo.paramOwnerAgrees = L->paramOwnerAgrees; }
    for (unsigned k = 0; k < L->pointCount; ++k) {
        const au::PointRow& p = s.points[L->firstPoint + k];
        awc::Row& r = out.rows[k];
        r.id = p.at + aoff::kGeneric; r.tick = p.start; r.value = p.value; r.flags = p.flags; r.store = p.store; r.shape = p.shape;
        r.shapeVt = p.curveVt; r.interpVt = p.interpVt; memcpy(r.xyw, p.xyw, sizeof(r.xyw));
    }
    const ap::StartDomain dom = au::laneDomain(c,*L);
    out.timeKind = L->domain.kind;
    storedSeconds = dom == ap::StartDomain::ProjectSeconds; out.period = storedSeconds ? L->domain.period : 0; ticksConfirmed = storedSeconds || dom == ap::StartDomain::ProjectTicks480;
    if (!ticksConfirmed || !(inChannel201 || fx || sampler332 || au::kindSecondsSeen(t.cls, c) || au::admitted.writes.has(t.cls))) secondsOk = false;   // R19-I (F4): ticks only on a track kind never compared live
    out.complete = true;
    return nullptr;
}
static void readSeconds(uintptr_t root) {
    tbr::resetTimeBase();
    auto tb = [&] { NativeRegionCacheScope regions; tbr::readTimeBase(root); };
    if (!H16_GUARD(tb, "host16_write_automation_timebase")) tbr::markFault();
    secondsOk = tbr::tempo.secondsOk;
}

// ── emit (the 15 apx row shape; context_scalar_time = seconds from stored ticks when the replica is confirmed) ──
// pass 2: the value in 15's unit next to the stored float when the codec is qualified (linear_gain / normalized)
enum class View { None, Gain, Plugin };
static View valueView = View::None;
static void emitValue(FILE* f, const awc::Frame& fr, const awc::Row& r) {
    namespace codec = host16_automation_codec;
    if (valueView == View::Gain) { double g = 0; fputs(",\"linear_gain\":", f); if (codec::gain::decode(r.value, g)) fprintf(f, "%.17g", g); else fputs("null", f); }
    if (valueView == View::Plugin) {
        codec::plugin::Range rg; rg.ok = fr.plugin; rg.min = fr.pmin; rg.max = fr.pmax; rg.mode = fr.pmode; float n = 0;
        if (codec::plugin::decode(rg, r.value, n)) {
            fprintf(f, ",\"normalized\":%.9g", static_cast<double>(n));
            if (codec::plugin::abovePlayed(rg, r.value)) fprintf(f, ",\"stored_value_out_of_range\":%.9g", static_cast<double>(r.value));   // 15 core/automation.py:922-924
        }
        else fprintf(f, ",\"normalized\":null,\"stored_value_out_of_range\":%.9g", static_cast<double>(r.value));
    }
}
static void emitRows(FILE* f, const awc::Frame& fr, bool timedEffect) {
    fputc('[', f);
    for (size_t i = 0; i < fr.count; ++i) {
        const awc::Row& r = fr.rows[i];
        fprintf(f, "%s{\"index_observation\":%u,\"point_id\":\"%llx\",\"context_scalar_time\":", i ? "," : "", static_cast<unsigned>(i), static_cast<unsigned long long>(r.id));
        if (secondsOk) fprintf(f, "%.17g", laneInfo.domain.toSeconds(r.tick)); else fputs("null", f);
        fprintf(f, ",\"native_float_value\":%.9g,\"native_flags_field30\":%u,\"generic_property_store_token\":\"%llx\",\"generic_property_contents_verified\":%s,\"shape_kind\":%d,"
                   "\"shape_vtable\":\"%llx\",\"interpolator_vtable\":\"%llx\",\"shape_xyw\":[%.9g,%.9g,%.9g],\"project_tick\":",
                static_cast<double>(r.value), r.flags, static_cast<unsigned long long>(r.store), jb(!r.store), r.shape, static_cast<unsigned long long>(r.shapeVt),
                static_cast<unsigned long long>(r.interpVt), static_cast<double>(r.xyw[0]), static_cast<double>(r.xyw[1]), static_cast<double>(r.xyw[2]));
        if (!ticksConfirmed || (storedSeconds && !secondsOk)) fputs("null,\"native_time\":", f);
        fprintf(f, "%.17g", storedSeconds && secondsOk ? laneInfo.domain.toTick(r.tick) : r.tick);
        // Existing tempo replica, no new host read. Only echo the local 1/1000-tick
        // window at a verified insert/move, never re-scale a whole lane by one BPM.
        if (timedEffect && secondsOk && ticksConfirmed && !storedSeconds && i < fExpected.count &&
                (!fExpected.rows[i].id || fExpected.rows[i].moved)) {
            const double at = laneInfo.domain.toSeconds(r.tick);
            const double lo = at - laneInfo.domain.toSeconds(r.tick - awc::kTickNoise);
            const double hi = laneInfo.domain.toSeconds(r.tick + awc::kTickNoise) - at;
            if (std::isfinite(lo) && std::isfinite(hi) && lo >= 0 && hi >= 0)
                fprintf(f, ",\"tick_seconds_noise\":%.17g", lo > hi ? lo : hi);
        }
        emitValue(f, fr, r); fputc('}', f);
    }
    fputc(']', f);
}
static void emitFrame(FILE* f, const awc::Frame& fr, bool timedEffect = false) {
    if (!fr.complete) { fputs("null", f); return; }
    fprintf(f, "{\"owner\":\"%llx\",\"lane\":\"%llx\",\"frame\":\"%llx\",\"points\":", static_cast<unsigned long long>(fr.owner), static_cast<unsigned long long>(fr.lane),
            static_cast<unsigned long long>(awc::token(fr)));
    emitRows(f, fr, timedEffect);
    fputs(",\"frame_scope_v16\":true}", f);
}
static void autoError(FILE* f, const char* why, const char* detail = nullptr, const char* resolver = nullptr,
                      unsigned long long calls = 0, const Objects* cleanup = nullptr) {
    ++as.refusals; ++ws.refusals;
    fputs("\"ok\":false,\"error\":", f); js(f, why);
    if (detail) { fputs(",\"detail\":", f); js(f, detail); }
    if (resolver) { fputs(",\"live_observation_that_resolves_it\":", f); js(f, resolver); }
    if (cleanup) {
        const bool lost=!refsAccounted(*cleanup);
        if (lost) keptObject("w6_automation_acquire",cleanup->lost ? cleanup->lost : why);
        fprintf(f,",\"retry_automatically\":false,\"receipt\":0,\"state_unknown\":%s,\"result_unknown\":%s",jb(lost),jb(lost));
        emitRefs(f,*cleanup);
    }
    fprintf(f,",\"mutation_submitted\":false,\"host_calls_this_request\":%llu,",calls); emitLevelMembers(f);
    fputs(",\"project_touched\":false,\"host_verified_on_build\":false}", f);
}
// Same-request, pinned native grid as inspected by readSeconds. No additional
// host read or conversion. Keep the subset understood by ScoreGrid.from_native.
static void emitMeter309(FILE* f) {
    const auto& s = tbr::sig;
    if (!ticksConfirmed || (storedSeconds && !secondsOk) || !tbr::meterOk ||
        !s.attempted || s.why || s.unsane || !s.anchored || !s.n) return;
    const long long whole = tbr::tb::kWholeNote;
    for (unsigned i = 0; i < s.n; ++i) {
        const auto& e = s.ev[i];
        if (e.den <= 0 || whole % e.den || tbr::tb::unitsPerBar(e.num, e.den) != e.num * (whole / e.den)) return;
    }
    fprintf(f, ",\"meter_at_edit\":{\"ppq\":%lld,\"time_signature\":{\"crosscheck\":{\"matches\":true,\"host_constant\":%lld},"
               "\"events_complete\":true,\"event_position_native_qualified\":true,\"event_count\":%u,\"events\":[",
            whole / 4, whole, s.n);
    for (unsigned i = 0; i < s.n; ++i) {
        const auto& e = s.ev[i];
        fprintf(f, "%s{\"position_bar_index\":%lld,\"position_native\":%lld,\"numerator\":%d,\"denominator\":%d}",
                i ? "," : "", e.bar, s.starts[i], e.num, e.den);
    }
    fputs("]}}", f);
}
// Only a submitted W6/W7 edit with an independently observed nonempty post-frame.
static unsigned emitEditedView309(FILE* f, uintptr_t root) {
    if (!fAfter.complete || !fAfter.count || !laneInfo.ok ||
        laneInfo.lane + aoff::kLaneLookupIface != fAfter.lane || laneInfo.owner != fAfter.owner) return 0;
    const auto before = state.hostCalls;
    const char* result = revealEditedLane309(root, laneInfo.node, laneInfo.lane);
    const unsigned calls = static_cast<unsigned>(state.hostCalls - before);
    fprintf(f, ",\"display_host_calls\":%u,\"lane_display\":", calls);
    js(f, result);
    return calls;
}
static void tail16(FILE* f, unsigned long long callsBefore) {
    if (laneInfo.ok && laneInfo.verified.named())
        fprintf(f,",\"owner_node\":\"%llx\",\"owner_controller\":\"%llx\"",laneInfo.verified.node,laneInfo.verified.controller);
    fprintf(f, ",\"time_domain\":\"%s\",\"seconds_source\":", !ticksConfirmed ? "unconfirmed" : storedSeconds ? "stored_project_seconds" : "stored_project_ticks_480"); js(f, secondsOk ? storedSeconds ? "stored_project_seconds" : "time_base_replica_from_stored_ticks" : nullptr);
    if (laneInfo.ok)
        fprintf(f, ",\"point_list_domain_type\":%d,\"point_list_domain_period\":%s", laneInfo.domain.kind, au::periodText(laneInfo.domain).c_str());
    fprintf(f, ",\"track_nested\":%s,\"owner_device_class\":", jb(laneInfo.nested)); js(f, laneInfo.deviceRead ? au::shortClass(laneInfo.deviceClass) : nullptr);
    fprintf(f, ",\"host_calls_this_request\":%llu,", state.hostCalls - callsBefore); emitLevelMembers(f);
}

// ── the one pending receipt (15 apxReceipt + pointOwnership; value copies and identity tokens only, no host object held) ──
struct AutomationSave {
    uintptr_t savedTop = 0;
    int modified = -1, poolBit = -1;
    uint32_t modifiedFlag = 0;
    static uint32_t rootFlag(const History& h) { return h.projectFlags & (1u << wf::kRootModifiedBit); }
    void capture(const History& h) {
        savedTop=h.savedTop; modified=h.modified; poolBit=h.poolBit; modifiedFlag=rootFlag(h);
    }
    bool matches(const History& h) const {
        return live_ui::idle(h) && savedTop==h.savedTop && modified==h.modified && poolBit==h.poolBit && modifiedFlag==rootFlag(h);
    }
};
static bool sameSave(const History& h, const History& next) {
    AutomationSave s; s.capture(h); return s.matches(next);
}
struct AReceipt {
    AutomationSave savedBefore, savedAfter;
    // Only opt-in point gestures pin the original interaction. Never acquire
    // a newer observation on behalf of the caller for an old receipt.
    unsigned stage = 6;
    unsigned long long observation = 0;
    uint64_t observationEpoch = 0, boundary = 0, mixHistory = 0;
    uintptr_t window = 0;
    uintptr_t history = 0, impl = 0; uint64_t redoToken = 0; bool uncertain = false;
    bool valid = false, verified = false, afterComplete = false, unowned = false, undone = false; unsigned forms = 0;
    unsigned long long serial = 0; awc::Scope scope; uintptr_t root = 0, entry = 0, node = 0, prior = 0, priorNode = 0; wchar_t label[96] = {};
};
static AReceipt receipt16;
static void clearReceipt() { rc::resetInPlace(receipt16); }
// 15 bridge-receipt-abandon.inc:45, 68: a receipt whose project is closed is dropped, known result or not. Its undo ended with the project.
static bool pendingPoints() {
    if (receipt16.valid && projectClosed(receipt16.root)) { clearReceipt(); ++as.released; }
    return receipt16.valid;
}

// ── request scaffolding ──
static awc::Request req16;
struct Common { Registry* g = nullptr; TransportMemory* t = nullptr; History* h = nullptr; };
static const char* scopeChecks(const awc::Scope& sc) {
    if (sc.pid != GetCurrentProcessId()) return "explicit_current_PID_root_required";
    if (sendKey(sc) && !probing && !laneProbe && !routeServed(sc, au::confirm()) && !au::canTryFolderDevice231(au::confirm())) return "send_level_lane_owner_mapping_unavailable_on_build";
    return nullptr;
}

// preview_channel_automation_points:<scope>
// Everything a person or a script compares with Cubase 15, or with what Cubase shows, before the ticket is passed on. The ticket is the
// frame token (owner, lane, parameter, range, every point) with the track and the slot.
static uint64_t routeTicket(const awc::Scope& sc, const awc::Frame& fr) {
    awc::Fnv h; h.add(awc::token(fr)); h.add(static_cast<uint64_t>(sc.kind)); h.add(static_cast<uint64_t>(sc.send)); h.add(laneInfo.track); h.add(laneInfo.node); h.add(laneInfo.slot);
    return h.h ? h.h : 1;
}
static const char* routeWhy(const awc::Scope& sc, const awc::Frame& fr, const char* readWhy) {
    namespace codec = host16_automation_codec;
    if (sc.kind != awc::Key::Native && !sendKey(sc) && !panKey(sc)) return "this_lane_needs_no_route_ticket";
    if (readWhy) return readWhy;
    if (fr.plugin && !laneInfo.paramOwnerAgrees) return "plugin_parameter_owner_is_not_the_lane_device";
    for (size_t i = 0; i < fr.count; ++i) {
        float n = 0; double gain = 0;
        if (fr.plugin ? !codec::plugin::decode(laneInfo.range, fr.rows[i].value, n) || codec::plugin::abovePlayed(laneInfo.range, fr.rows[i].value) : !codec::gain::decode(fr.rows[i].value, gain))
            return "stored_value_outside_the_parameter_range";
    }
    return nullptr;
}
static void opPreview(FILE* f, const char* full) {
    valueView = View::None;
    if (!needLevel(f, 1)) return;
    awc::Scope sc;
    char scoped[512]; unsigned long long observed = 0; bool audit = false; const char* args = full;
    if (const char* tail = strstr(full, ":audit=1")) audit = !tail[8]; 
    if (const char* tail = strstr(full, ":observed=")) { int n = 0; if (sscanf_s(tail, ":observed=%llx%n", &observed, &n) != 1 || tail[n]) observed = 0; }
    if (audit || observed) {
        const size_t n = static_cast<size_t>(strstr(full, audit ? ":audit=1" : ":observed=") - full);
        if (n >= sizeof(scoped)) return autoError(f, "channel_automation_invalid_exact_scope_or_point_edit", "scope_invalid");
        memcpy(scoped, full, n); scoped[n] = 0; args = scoped;
    }
    struct Probe { explicit Probe(bool on) { probing = on; } ~Probe() { probing = false; } } probe(audit || observed);
    if (!awc::parseScope(args, strlen(args), sc)) return autoError(f, "channel_automation_invalid_exact_scope_or_point_edit", "scope_invalid");
    if (const char* why = scopeChecks(sc)) return autoError(f, why);
    gateLogReset();
    const unsigned long long callsBefore = state.hostCalls;
    static Registry g;
    if (!guardedRegistry(g)) { if (g.identityMismatch) latch("4_registry", g.error); return autoError(f, g.error ? g.error : "registry_unavailable"); }
    if (!g.activeRoot || g.activeRoot != sc.root) return autoError(f, "channel_automation_active_project_changed");
    readSeconds(g.activeRoot);
    const char* why = capture(g, sc, fBefore);
    if (!why) why = capture(g, sc, fAfter);
    if (laneLatch) latch("r18a_automation_capture", why);
    if (why && !strcmp(why, "channel_automation_existing_lane_required"))
        emitStock202(f, fBefore.folder201, true);
    if (why) return autoError(f, why);
    if (!awc::frameEqual(fBefore, fAfter)) return autoError(f, "channel_automation_complete_stable_point_frame_unavailable");
    const ap::Confirm c = au::confirm();
    bool knownProperties = c.propertyStore;
    for (size_t i = 0; i < fAfter.count; ++i) if (fAfter.rows[i].store) knownProperties = false;
    const awc::Unit unit = awc::unitOf(sc.kind);
    // pass 2: every unit of 15 (pan / mute stock, volume gain law, plugin SDK_normalized); stepped plugin values read, not written
    const char* readWhy = !c.valueNormalisation ? "value_normalisation_unconfirmed_on_build" : !fAfter.plugin && channelValueWhy(sc, c, fAfter.key) ? channelValueWhy(sc, c, fAfter.key) : unit == awc::Unit::LinearGain ? au::gainLawWhy() : unit == awc::Unit::SdkNormalized ? host16_automation_codec::plugin::rangeWhy(laneInfo.range) : nullptr;
    const bool stepped = unit == awc::Unit::SdkNormalized && host16_automation_codec::plugin::steppedMode(laneInfo.range);
    const char* writeWhy = readWhy ? readWhy : stepped && !host16_automation_codec::plugin::stepsOf(laneInfo.range) ? kStepsUnknown : nullptr;
    const bool stock = unit != awc::Unit::None && !writeWhy;
    valueView = readWhy ? View::None : unit == awc::Unit::LinearGain ? View::Gain : unit == awc::Unit::SdkNormalized ? View::Plugin : View::None;
    uint64_t ticket = 0; const char* ticketWhy = nullptr;
    if (audit || observed) {
        auto& seen = host16_automation_structure::session();
        ticketWhy = routeWhy(sc, fAfter, readWhy);
        if (!ticketWhy) ticket = routeTicket(sc, fAfter);
        if (observed) {
            if (!ticket || ticket != observed || !seen.knows(ticket)) return autoError(f, "observation_ticket_is_not_current(repeat_the_request_with_audit=1)", ticketWhy);
            (sendKey(sc) ? seen.on.sendLanes : panKey(sc) ? seen.on.panLanes : seen.on.pluginRoute) = true;
        } else seen.issue(ticket);
    }
    ++as.previews; wuse();
    if (granted(4)) prove(as.stepPreview, g.activeRoot);   // the W6 proof
    fprintf(f, "\"ok\":true,\"read_only_project\":true,\"parameter_key\":\"%s\",\"time_unit\":\"%s\",\"stored_value_unit\":\"native_float_value\","
               "\"add_and_set_value\":%s,\"move_and_delete\":%s,\"value_unit\":\"%s\",\"snapshot\":",
            sc.key, capturedTimeUnit(), jb(stock && knownProperties), jb(knownProperties), awc::unitName(unit));
    emitFrame(f, fAfter);
    emitStock202(f, fAfter.folder201);
    fputs(",\"capture_phase_ms\":{\"captures\":2},\"lane_owner_walks\":0,\"lane_owner_walks_reused\":0", f);
    fprintf(f, ",\"wired_on_build\":{\"add\":%s,\"value\":%s,\"move\":%s,\"delete\":%s,\"acquisition\":", jb(editsConfirmed() && secondsOk && stock && knownProperties), jb(stock && knownProperties), jb(knownProperties && secondsOk), jb(knownProperties));
    js(f, editsConfirmed() ? nullptr : host16_write_confirm::kEditUnconfirmedReason);   // R19-I: the shared W2 acquisition, by its live records
    fputs(",\"add_reason\":", f); js(f, !editsConfirmed() ? host16_write_confirm::kEditUnconfirmedReason :
              !ticksConfirmed ? au::startGateWhy(c,fAfter.key,laneInfo.domain) : !secondsOk ? (tbr::tempo.secondsOk ? au::kKindSecondsWhy : "tempo_map_seconds_unavailable") : nullptr);
    if (!ticksConfirmed) { fputs(",\"move_reason\":", f); js(f, au::startGateWhy(c,fAfter.key,laneInfo.domain)); }
    fputc('}', f);
    fprintf(f, ",\"value_codec\":{\"unit\":\"%s\",\"values_served\":%s,\"why\":", awc::unitName(unit), jb(valueView != View::None)); js(f, readWhy);
    fprintf(f, ",\"value_writes\":%s,\"write_why\":", jb(stock)); js(f, writeWhy);
    if (unit == awc::Unit::LinearGain) fputs(",\"law\":\"15 converter V5 mode 0 replicated (16 VolumeHelper 0x39e5b30 / 0x39e60a0 bodies digest-checked)\"", f);
    if (fAfter.plugin) fprintf(f, ",\"plugin_parameter\":{\"parameter_id\":%u,\"native_min\":%.9g,\"native_max\":%.9g,\"value_mode\":%u,\"stepped\":%s,\"owner_field_is_device\":%s}",
                               fAfter.key - aoff::kPluginKeyBias, static_cast<double>(fAfter.pmin), static_cast<double>(fAfter.pmax), fAfter.pmode, jb(stepped), jb(laneInfo.paramOwnerAgrees));
    fputc('}', f);
    if (audit || observed) {
        fprintf(f, ",\"write_route_observation\":{\"route\":\"%s\",\"admitted\":%s,\"track_node\":\"%llx\",\"lane_device_class\":", sendKey(sc) ? "send_level" : panKey(sc) ? "pan" : sc.kind == awc::Key::Native ? "plugin_parameter" : "none",
                jb(routeServed(sc, c)), static_cast<unsigned long long>(laneInfo.node)); js(f, laneInfo.deviceRead ? laneInfo.deviceClass : nullptr);
        if (sendKey(sc)) fprintf(f, ",\"send_slot\":%d,\"send_slot_object\":\"%llx\"", sc.send, static_cast<unsigned long long>(laneInfo.slot));
        fputs(",\"ticket\":", f); if (ticket) fprintf(f, "\"%llx\"", static_cast<unsigned long long>(ticket)); else fputs("null", f);
        fputs(",\"ticket_why\":", f); js(f, ticketWhy); fputc('}', f);
    }
    tail16(f, callsBefore);
    fputs(",\"project_touched\":false,\"host_verified_on_build\":false}", f);
}

// ── the edit (W6 / W7) ──
// Same target as the command we put on this private aggregate. No retained host references.
struct ShapeTarget216 { uintptr_t cmd, point, curve; };
static awc::Rows<ShapeTarget216> shapeTargets216;   // never reset this allocation with Staged
static bool shapeTargetsStillBound216(uintptr_t);
struct Staged {
    uintptr_t curveOwner = 0, curveMacro = 0;
    size_t shapes = 0;
    bool modeZero = false, submitted = false, released = false, staged = false; const char* why = nullptr; unsigned calls = 0, rows = 0, failedRow = 0;
    int32_t modeResult = 0, lastResult = 0;
    const char* lost = nullptr;   // a point reference this request obtained and could neither hand over nor release
};
static Staged st;
static awc::IdIndex beforeIx;      // fBefore by point id
static awc::PtrSet detachedSeen;   // the detached points of the running request
using SetFloat = int32_t (*)(void*, void*, float, void*);
static bool setValue(uintptr_t typed, void* ctx, float v, void* edit) {
    if (!edit || !modeIsZero(reinterpret_cast<uintptr_t>(edit))) { st.why = "automation_aggregate_mode_changed"; return false; }
    const uintptr_t t = atarget(typed, "w.apt.setValue"); if (!t) { st.why = "setter_call_gate_refused"; return false; }
    wcall(); ++st.calls; st.lastResult = reinterpret_cast<SetFloat>(callAddress(t))(reinterpret_cast<void*>(typed), ctx, v, edit);
    if (st.lastResult != 0) { st.why = edit ? "automation_point_native_queue_rejected" : "automation_detached_value_queue_rejected"; return false; }
    return true;
}
static bool setStart(uintptr_t generic, void* ctx, double seconds, void* edit) {
    if (edit && !modeIsZero(reinterpret_cast<uintptr_t>(edit))) { st.why = "automation_aggregate_mode_changed"; return false; }
    const uintptr_t t = atarget(generic, "w.apt.setStart"); if (!t) { st.why = "time_setter_call_gate_refused"; return false; }
    wcall(); ++st.calls; st.lastResult = reinterpret_cast<SetTime>(callAddress(t))(reinterpret_cast<void*>(generic), ctx, seconds, edit);
    if (st.lastResult != 0) { st.why = edit ? "automation_point_native_queue_rejected" : "automation_detached_canonical_time_unavailable"; return false; }
    return true;
}
static void releaseTyped(uintptr_t typed) {
    const uintptr_t t = atarget(typed, "w.apt.typedRelease");
    if (!t) st.lost = "detached_automation_point_release_gate_refused";
    if (t) { reinterpret_cast<ReleaseFn>(callAddress(t))(reinterpret_cast<void*>(typed)); wcall(); ++st.calls; }
}
// a detached point read back after its direct setStart (15 makeDetached / apxReadPoint): its stored tick and curve
static bool readDetached(uintptr_t main, awc::Row& row) {
    double tick = 0; float value = 0; uint32_t flags = 0; uintptr_t store = 0, curve = 0, owner = 0;
    if (!rdv(main + aoff::kPointStart, tick) || !rdv(main + aoff::kPointValue, value) || !rdv(main + aoff::kPointFlags, flags) || !rdv(main + aoff::kPointStore, store) ||
        !rdv(main + aoff::kPointCurve, curve) || !rdv(main + aoff::kOwner, owner) || !std::isfinite(tick)) return false;
    if (owner) return false;   // detached: not in a list yet
    row.tick = tick; row.flags = flags; row.store = store; row.shape = 0; row.shapeVt = row.interpVt = 0; memset(row.xyw, 0, sizeof(row.xyw));
    if (curve) {
        row.shape = au::curveKind(curve, row.shapeVt);
        if (!row.shape) return false;
        uintptr_t interp = 0;
        if (!rdv(curve + aoff::kCurveInterp, interp) || (interp && !au::interpolator(interp, row.interpVt))) return false;
        if (row.shape == 2 && (!rdv(curve + aoff::kBezierX, row.xyw[0]) || !rdv(curve + aoff::kBezierY, row.xyw[1]) || !rdv(curve + aoff::kBezierW, row.xyw[2]))) return false;
    }
    (void)value;
    return true;
}
// 15 stage(): a move builds a detached point too and takes the canonical time from it (automation_exact_point_writer.inc, actions 1, 3 and 4). Here
// one point per request is enough: the time domain belongs to the lane. It shows, before anything is queued, that the host stores the requested time
// in the unit this lane was read in: ticks, or seconds on a linear time base. Time 0 is the same number on every scale and shows nothing.
static bool timeProven = false;
static bool storesRequestedTick(const awc::Spec& e, double seconds, double tick) {
    return awc::sameTime(tick, fBefore.period > 0 ? seconds / fBefore.period : e.ticks ? e.time : tbr::toTick(seconds), fBefore.period);
}
static bool probeTime(void* ctx, const awc::Spec& e, double seconds) {
    if (timeProven || !seconds) return true;
    const uintptr_t main = detachedPoint(); uint32_t held = 0; uintptr_t attached = 0; static awc::Row row;
    if (!main) {
        st.why = detachedPointWhy();
#ifndef HOST16_AUTOMATION_WRITE_TEST_DETACHED
        if (run.ledger.unreleasable) st.lost = run.ledger.unreleasableWhy;
#endif
        return false;
    }
    if (beforeIx.find(main + awf::kPointGenericInPrimary) >= 0) st.why = "automation_factory_aliases_existing_point";
    else if (!refsOf(main, held) || held != 1 || !rdv(main + aoff::kOwner, attached) || attached) st.why = "automation_factory_did_not_return_a_detached_single_reference";
    else if (!setStart(main + awf::kPointGenericInPrimary, ctx, seconds, nullptr) || !readDetached(main, row)) { if (!st.why) st.why = "automation_detached_canonical_time_unavailable"; }
    else if (!storesRequestedTick(e, seconds, row.tick)) st.why = "automation_moved_point_time_differs_from_the_request";
    else timeProven = true;
    releaseTyped(main + awf::kPointTypedInPrimary);
    return timeProven;
}
// Phase A (inside a guard): setMode(0) and every row queued on ONE aggregate (nothing executed in mode 0).
static bool stagePointCurve(const Objects&, uintptr_t, uintptr_t, const awc::Spec&, awc::Row&);
static uintptr_t notificationOwner(uintptr_t lanePrimary);
static void stageRows(const Objects& o, const awc::Request& r, const double* seconds, const float* raw) {
    void* ctx = reinterpret_cast<void*>(o.context); void* agg = reinterpret_cast<void*>(o.agg);
    const uintptr_t tMode = wtarget(o.agg, "w.agg.setMode"), tAdd = wtarget(o.agg, "w.agg.add"), tRemove = wtarget(o.agg, "w.agg.remove");
    if (!tMode || !tAdd || !tRemove) { st.why = "edit_aggregate_call_gate_refused"; return; }
    wcall(); ++st.calls; st.modeResult = reinterpret_cast<ModeFn>(callAddress(tMode))(agg, 0);
    if (st.modeResult != 0 || !modeIsZero(o.agg)) { st.why = "channel_automation_mode_zero_aggregate_required"; return; }
    st.modeZero = true;
    timeProven = false;
    for (size_t i = 0; i < r.count; ++i) timeProven = timeProven || (r.rows[i].action == 1 && seconds[i] != 0);   // a new point is compared itself, before Submit
    for (size_t i = 0; i < r.count; ++i) {
        const awc::Spec& e = r.rows[i]; st.failedRow = static_cast<unsigned>(i);
        awc::Row& out = canonical[i];
        if (e.action != 1) {
            const int at = beforeIx.find(e.id);
            if (at < 0) { st.why = "channel_automation_point_not_in_expected_lane"; return; }
            out = fBefore.rows[at];
        }
        if (awc::writesValue(e.action)) out.value = raw[i];
        if (e.action == 1) {   // 15 makeDetached + queueCanonical(add)
            const uintptr_t main = detachedPoint();
            if (!main) {
                st.why = detachedPointWhy();
#ifndef HOST16_AUTOMATION_WRITE_TEST_DETACHED
                if (run.ledger.unreleasable) st.lost = run.ledger.unreleasableWhy;
#endif
                return;
            }
            const uintptr_t generic = main + awf::kPointGenericInPrimary, typed = main + awf::kPointTypedInPrimary;
            if (beforeIx.find(generic) >= 0) { st.why = "automation_factory_aliases_existing_point"; releaseTyped(typed); return; }
            if (!detachedSeen.insert(main)) { st.why = "automation_factory_reused_detached_point"; return; }
            // Only the detached factory result may be initialized without an edit.
            // Compare freshness *before* the direct call, including owners outside this lane.
            uint32_t held = 0; uintptr_t attached = 0;
            if (!refsOf(main, held) || held != 1 || !rdv(main + aoff::kOwner, attached) || attached) {
                st.why = "automation_factory_did_not_return_a_detached_single_reference"; releaseTyped(typed); return;
            }
            if (!modeIsZero(o.agg)) { st.why = "automation_aggregate_mode_changed"; releaseTyped(typed); return; }
            bool ok = setStart(generic, ctx, seconds[i], nullptr) && readDetached(main, out);
            // Our own conversion, checked while nothing is in the project yet: the point must stand on the requested tick (a lane whose stored time is no tick shows here).
            if (ok && !storesRequestedTick(e, seconds[i], out.tick)) { ok = false; st.why = "automation_new_point_time_differs_from_the_request"; }
            if (ok && out.store) { ok = false; st.why = "automation_detached_point_properties_need_typed_reader"; }
            else if (!ok && !st.why) st.why = "automation_detached_canonical_time_unavailable";
            out.value = raw[i]; out.id = 0;
            if (ok && !modeIsZero(o.agg)) { ok = false; st.why = "automation_aggregate_mode_changed"; }
            if (ok) ok = setValue(typed, ctx, raw[i], agg);
            if (ok && !modeIsZero(o.agg)) { ok = false; st.why = "automation_aggregate_mode_changed"; }
            if (ok) {
                wcall(); ++st.calls; st.lastResult = reinterpret_cast<AddRemoveFn>(callAddress(tAdd))(agg, ctx, reinterpret_cast<void*>(typed));
                if (st.lastResult != 0) { ok = false; st.why = "automation_point_add_queue_rejected"; }
            }
            if (!ok) { releaseTyped(typed); return; }   // not added: our reference is released (15 releaseDetached)
            // added: the host's insert command owns the reference now
            if (e.curve >= 0 && !stagePointCurve(o, generic, laneInfo.lane, e, out)) return;
        } else {
            const uintptr_t generic = e.id, main = generic - awf::kPointGenericInPrimary, typed = main + awf::kPointTypedInPrimary;
            if ((e.action == 3 || e.action == 4) && !probeTime(ctx, e, seconds[i])) return;
            if (!modeIsZero(o.agg)) { st.why = "automation_aggregate_mode_changed"; return; }
            if (e.action == 2 || e.action == 4) { if (!setValue(typed, ctx, raw[i], agg)) return; }
            if (e.action == 3 || e.action == 4) { if (!setStart(generic, ctx, seconds[i], agg)) return; out.tick = fBefore.period > 0 ? seconds[i] / fBefore.period : tbr::toTick(seconds[i]); }   // the canonical time of the seconds handed to the host
            if (e.curve >= 0 && !stagePointCurve(o, generic, laneInfo.lane, e, out)) return;
            if (e.action == 5) {
                if (!agate(generic, "w.apt.setStart", false)) { st.why = "remove_target_class_refused"; return; }   // class check of the point (memory)
                wcall(); ++st.calls; st.lastResult = reinterpret_cast<AddRemoveFn>(callAddress(tRemove))(agg, ctx, reinterpret_cast<void*>(generic));
                if (st.lastResult != 0) { st.why = "automation_point_native_queue_rejected"; return; }
            }
        }
        if (!modeIsZero(o.agg)) { st.why = "automation_aggregate_mode_changed"; return; }
        ++st.rows;
    }
    st.staged = true;
}
// R23: suffix of live_ui::Hold, only for editing existing point values.
static bool pendingLane();
// 15 takeRec (p0_channel_automation_points_native.inc:161): Cubase records and the take holds the project history open. The edit then has no entry of
// its own; its result is proved by content (apxRunWithValidator, automation_point_transaction_core.hpp:73).
static bool takeHolds(const TransportMemory& t, const History& h) { return t.recording.read && t.recording.value && h.busy; }
enum class TakeEnd { None, Applied, Unchanged, Unknown };   // None: no take, or an entry of our own was found all the same
static TakeEnd takeEnd(bool inTake, bool owned, bool readback, bool effect) {
    return !inTake || owned ? TakeEnd::None : effect ? TakeEnd::Applied : readback && awc::frameEqual(fBefore, fAfter) ? TakeEnd::Unchanged : TakeEnd::Unknown;
}
static const char* takeError(TakeEnd e) {   // the names of 15
    return e == TakeEnd::Unchanged ? "cubase_did_not_apply_the_automation_edit_while_recording" : e == TakeEnd::Unknown ? "automation_effect_unverified_while_recording_receipt_kept" : nullptr;
}
static void emitTake(FILE* f, TakeEnd e) {   // 15 takeReplyFields (bridge-edit-ambient.hpp:302-314)
    if (e == TakeEnd::None) return;
    const bool unknown = e == TakeEnd::Unknown;
    fprintf(f, ",\"recording\":true,\"undo_bracket\":\"unavailable_while_recording\",\"verified_by\":\"content_read_back\",\"receipt_kept\":%s,\"cubase_did_not_apply_while_recording\":%s,\"take_effect_unknown\":%s,\"effect_unknown_no_receipt\":false",
            jb(unknown), jb(e == TakeEnd::Unchanged), jb(unknown));
}
// The MixConsole history: 15 asks for none of its automation writes, nor for their undo (transport_ops.py:1046-1073). Replies say whether it
// could be read (0: not, or none found); no request is refused and no result is judged by it.
static uint64_t readMix();   // host16_mixer_write.inc, after mixHistoryToken
static bool stillBound(const live_ui::Hold& hold, const History& h) {
    if (!hold.bound) return true;
    static History latest;
    return live_ui::idle(h) && guardedHistory(latest,h.root) &&
           live_ui::sameHistory(h,latest) && sameSave(h,latest) && latest.impl == h.impl && hold.after(h.root);
}
static bool gainStillValid(const awc::Scope& scope) {
    return awc::unitOf(scope.kind)!=awc::Unit::LinearGain || !au::gainLawWhy();
}
static void submitOrRelease(Objects& o, bool submit, const wchar_t* label, uintptr_t project,
                            const live_ui::Hold* hold = nullptr, const History* before = nullptr,
                            unsigned stage = 6) {
    void* agg = reinterpret_cast<void*>(o.agg);
    const uintptr_t tSubmit = wtarget(o.agg, "w.agg.submit");
    // Inspect every release *before* committing, then revalidate each target
    // at the point of disposal. Never replay a release after a refused gate.
    const bool disposal = !submit || releasable(o);
    if (submit && disposal && tSubmit && granted(6) && granted(stage) && projectIsActiveRoot(project) &&
        (!hold || !hold->bound || (before && modeIsZero(o.agg) && stillBound(*hold,*before) && gainStillValid(req16.scope) &&
          granted(6) && granted(stage) && !hostCallRefusal()))) {
        st.submitted = true; wcall(); ++st.calls; ++ws.editsSubmitted; ++as.edits;
        reinterpret_cast<SubmitFn>(callAddress(tSubmit))(agg, reinterpret_cast<void*>(project), label);
    } else if (submit) st.why = !disposal && o.lost ? o.lost : "automation_submit_scope_or_target_changed";
    releaseAggregate(o);
    st.released = (o.returned & RefAggregate) != 0;
    if (st.released) ++st.calls;
    releaseContexts(o);   // pass 3 (A1): both lane time contexts, after the aggregate (15 writer clear())
}

// A bound request pins the caller's observation, window, history and save boundary into its receipt.
static void bindReceipt(const live_ui::Hold& hold, const History& h0, const History& h1, bool owned, bool interaction, uint64_t mix) {
    if (!hold.bound) return;
    receipt16.observation=live_ui::claim;
    receipt16.observationEpoch=live_ui::observationEpoch;
    receipt16.window=hold.window;
    receipt16.savedBefore.capture(h0);
    if (owned) receipt16.savedAfter.capture(h1);
    receipt16.boundary=owned ? h1.token : 0;
    receipt16.mixHistory=mix;
    receipt16.uncertain=!interaction;
}
// An unknown result keeps only a non-executable
// receipt for a Submit already entered. Retrying the mutation, the release,
// or a global Undo is never an automatic recovery step.
// Only a host fault ends here. A release that was refused is reported beside the edit, which is read back and judged as any other:
// 15 does not judge its releases (automation_exact_point_writer.inc clear(), automation_point_transaction_core.hpp apxRunWithValidator).
static void keptBeside(const Objects& o) {
    if (!refsAccounted(o)) keptObject("w6_automation_edit", o.lost ? o.lost : "automation_release_unconfirmed");
}
static void interruptedEdit(FILE* f, Objects& o, const char* reason,
                            const awc::Scope& scope, const History& h0, unsigned stage,
                            const wchar_t* label, unsigned long long serial, unsigned long long callsBefore) {
    o.fault=true; state.hostFault=true;
    if (st.submitted) {
        rc::resetInPlace(receipt16);
        receipt16.valid=receipt16.uncertain=receipt16.unowned=true;
        receipt16.scope=scope; receipt16.serial=serial; receipt16.root=h0.root;
        receipt16.history=h0.history; receipt16.impl=h0.impl;
        receipt16.prior=h0.top.entry; receipt16.priorNode=h0.top.node; receipt16.stage=stage;
        receipt16.savedBefore.capture(h0);
        wcscpy_s(receipt16.label,label);
        rBefore=fBefore; rAfter.complete=false;
    }
    latch("w6_automation_edit",reason); wdrop("host_fault");
    fputs("\"ok\":false,\"error\":",f); js(f,reason);
    fprintf(f,",\"mutation_submitted\":%s,\"receipt\":%llu,\"receipt_preserved\":%s,"
              "\"state_unknown\":true,\"result_unknown\":true,\"retry_automatically\":false,"
              "\"native_history_owned\":false,\"effect_verified\":false,\"independent_readback\":false,"
              "\"undo\":null,\"aggregate_released\":%s,\"host_calls_this_request\":%llu,",
            jb(st.submitted),st.submitted?serial:0ull,jb(st.submitted),jb((o.returned & RefAggregate)!=0),state.hostCalls-callsBefore);
    emitLevelMembers(f); emitRefs(f,o);
    fprintf(f,",\"project_touched\":%s,\"saved\":false,\"host_verified_on_build\":false,"
              "\"what_to_do\":\"Inspect Cubase and its Edit menu. Do not retry the gesture or any cleanup.\"}",st.submitted?"null":"false");
}
static void opEdit(FILE* f, const char* args) {
    valueView = View::None;
    if (!needLevel(f, 6)) return;
    live_ui::Hold hold(args);
    if (!hold.valid) return autoError(f,"automation_invalid_interaction_or_history_scope");
    args = hold.args();
    awc::Request& r = req16;
    if (const char* detail = awc::parseEdits(args, r)) return autoError(f, "channel_automation_invalid_exact_scope_or_point_edit", detail);
    if (const char* why = scopeChecks(r.scope)) return autoError(f, why);
    if (awc::stageOf(r) == 7 && !granted(7)) return autoError(f, "write_level_7_required_for_automation_batches");
    if (hold.bound) {
        if (pendingLane()) return autoError(f,"channel_automation_foreign_receipt_pending");
        if (r.scope.kind==awc::Key::Native && !r.scope.plugin.named())
            return autoError(f,"automation_cooperative_plugin_requires_exact_instance");
    }
    if (pendingPoints() || as.receiptSerial == ~0ull) return autoError(f, "channel_automation_foreign_receipt_pending");
    if (const char* refusal = hostCallRefusal()) return autoError(f, refusal);
    gateLogReset();
    const unsigned long long callsBefore = state.hostCalls;
    static Registry g, g2; static TransportMemory t; static History h0, hp, h1;
    if (!guardedRegistry(g)) { if (g.identityMismatch) latch("4_registry", g.error); return autoError(f, g.error ? g.error : "registry_unavailable"); }
    if (!g.activeRoot || g.activeRoot != r.scope.root) return autoError(f, "channel_automation_active_project_changed");
    if (!guardedTransportMemory(t, g.activeRoot)) return autoError(f, t.error ? t.error : "transport_memory_unavailable");
    if (!guardedHistory(h0, g.activeRoot)) { if (h0.mismatch) latch("w1_history", h0.error); return h0.error && !strcmp(h0.error, "history_changed_during_read") ? wbusy(f, h0.error) : autoError(f, "channel_automation_idle_verified_history_required", h0.error); }
    if (const char* busy = userBusy(&t, &h0, Take::Serve)) return wbusy(f, busy);
    const bool inTake = takeHolds(t, h0);
    readSeconds(g.activeRoot);
    if (!hold.before(h0) || (hold.bound && h0.poolBit<0))
        return autoError(f,"automation_interaction_or_history_changed");
    const uint64_t mix = hold.bound ? readMix() : 0;
    const char* why = capture(g, r.scope, fBefore);
    if (laneLatch) latch("r18a_automation_capture", why);
    if (why) return autoError(f, why);
    if (fBefore.lane != r.lane || fBefore.owner != r.owner || awc::token(fBefore) != r.frame) return autoError(f, "channel_automation_target_or_point_frame_changed");
    const ap::Confirm c = au::confirm();
    if (!c.propertyStore) return autoError(f, "channel_automation_unqualified_point_properties", "point_property_store_unconfirmed_on_build");
    for (size_t i = 0; i < fBefore.count; ++i) if (fBefore.rows[i].store) return autoError(f, "channel_automation_unqualified_point_properties");
    // Every row this request can need is taken here, so nothing after the first host call can fail for memory.
    size_t most = fBefore.count, requestedShapes = 0;
    for (size_t i = 0; i < r.count; ++i) {
        most += r.rows[i].action == 1; requestedShapes += r.rows[i].curve >= 0;
    }
    if (!shapeTargets216.room(requestedShapes)) return autoError(f, awc::kNoMemory);
    if (!canonical.room(r.count) || !rowSeconds.room(r.count) || !rowRaw.room(r.count) || !detachedSeen.clear(r.count) || !beforeIx.e.room(fBefore.count) ||
        !awc::reserveChecks(fBefore.count, most) || !fQueued.rows.room(fBefore.count) || !fExpected.rows.room(most) ||
        !fAfter.rows.room(most) || !rBefore.rows.room(fBefore.count) || !rAfter.rows.room(most)) return autoError(f, awc::kNoMemory);
    if (!beforeIx.build(fBefore)) return autoError(f, "channel_automation_complete_stable_point_frame_unavailable", "one_point_listed_twice");
    bool changesValue = false, changesTime = false;
    for (size_t i = 0; i < r.count; ++i) {
        const awc::Spec& e = r.rows[i];
        if (e.action != 1 && beforeIx.find(e.id) < 0) return autoError(f, "channel_automation_point_not_in_expected_lane");
        if (e.curve >= 0) {
            if (!host16_live::inline_curves || !host16_automation_structure::now().curves)
                return autoError(f,"automation_inline_curves_unavailable_on_build");
            // The whole lane's properties and each existing ID were already checked above.
        }
        changesValue = changesValue || awc::writesValue(e.action); changesTime = changesTime || e.action == 1 || e.action == 3 || e.action == 4;
    }
    if (changesValue && !c.valueNormalisation) return autoError(f, "channel_automation_stock_value_outside_parameter_domain", "value_normalisation_unconfirmed_on_build");
    if (changesValue && !fBefore.plugin) if (const char* gate = channelValueWhy(r.scope, c, fBefore.key)) return autoError(f, "channel_automation_stock_value_outside_parameter_domain", gate);   // R19-I (F4)
    // pass 2 (A5): volume values by the replicated gain law (15 automationLinearGainToNativeV5), mode 0 only
    const char* lawWhy = r.unit == awc::Unit::LinearGain && c.valueNormalisation ? au::gainLawWhy() : nullptr;
    if (changesValue && r.unit == awc::Unit::LinearGain && lawWhy) return autoError(f, "channel_automation_fader_gain_law_unqualified", lawWhy);
    // pass 2 (O10): plugin values in SDK_normalized
    const bool stepped = r.unit == awc::Unit::SdkNormalized && host16_automation_codec::plugin::steppedMode(laneInfo.range);
    if (changesValue && stepped && !host16_automation_codec::plugin::stepsOf(laneInfo.range)) return autoError(f, kStepsUnknown);
    if (changesValue && r.unit == awc::Unit::SdkNormalized)
        if (const char* range = host16_automation_codec::plugin::rangeWhy(laneInfo.range)) return autoError(f, "channel_automation_stock_value_outside_parameter_domain", range);
    valueView = !c.valueNormalisation ? View::None : r.unit == awc::Unit::LinearGain ? (lawWhy ? View::None : View::Gain) : r.unit == awc::Unit::SdkNormalized ? View::Plugin : View::None;
    if (changesTime && !secondsOk) return autoError(f, "channel_automation_project_or_time_context_changed_before_queue", !ticksConfirmed ? au::startGateWhy(c,fBefore.key,laneInfo.domain) : tbr::tempo.secondsOk ? au::kKindSecondsWhy : "time_edits_need_the_tempo_map_replica(seconds_unavailable)");
    double* const seconds = rowSeconds.at; float* const raw = rowRaw.at;
    for (size_t i = 0; i < r.count; ++i) {
        const awc::Spec& e = r.rows[i];
        seconds[i] = 0; raw[i] = 0;
        if (e.action == 1 || e.action == 3 || e.action == 4) seconds[i] = e.ticks ? tbr::toSeconds(e.time) : e.time;
        if (awc::writesValue(e.action)) {
            namespace codec = host16_automation_codec;
            double back = 0;   // 15 p0_channel_automation_points_native.inc:225-229: a gain the fader cannot hold (above +6.02 dB) is refused, not clamped
            if (r.unit == awc::Unit::LinearGain && codec::gain::encode(e.value, raw[i]) && (!codec::gain::decode(raw[i], back) || fabs(back - e.value) > 8e-7 * e.value))
                return autoError(f, "channel_automation_linear_gain_outside_representable_domain");
            const bool ok = r.unit == awc::Unit::LinearGain ? codec::gain::encode(e.value, raw[i])
                          : stepped ? codec::plugin::encodeStep(laneInfo.range, e.value, raw[i]) : r.unit == awc::Unit::SdkNormalized ? codec::plugin::encodeContinuous(laneInfo.range, e.value, raw[i]) : awc::encodeStock(r.unit, e.value, raw[i]);
            if (!ok) return autoError(f, "channel_automation_stock_value_outside_parameter_domain");
        }
    }
    const unsigned stage = awc::stageOf(r);
    if (hold.bound && (!stillBound(hold,h0) || !gainStillValid(r.scope) || !granted(stage) || hostCallRefusal()))
        return autoError(f,"automation_interaction_changed_before_acquisition");
    static Objects o; acquireObjects(o, g.activeRoot, laneInfo.lane + aoff::kGeneric);
    if (o.why) return autoError(f, o.why, nullptr, o.resolver, state.hostCalls-callsBefore, &o);
    const unsigned long long serial = ++as.receiptSerial;
    wchar_t label[96] = {}; awc::label(label, 96, GetCurrentProcessId(), ++as.requestSerial, serial);
    rc::resetInPlace(st);
    // phase A: setMode(0) + every row queued
    auto bodyA = [&] {
        NativeRegionCacheScope regions;
        if (hold.bound && (!stillBound(hold,h0) || !gainStillValid(r.scope) || !granted(stage) || hostCallRefusal() ||
            capture(g,r.scope,fQueued) || !awc::frameEqual(fBefore,fQueued) || !hold.after(g.activeRoot))) {
            st.why="automation_interaction_changed_before_queue"; return;
        }
        stageRows(o, r, seconds, raw);
    };
    const bool guardA = H16_GUARD(bodyA, "host16_write_automation_stage");
    // precommit (15): history top unchanged and idle, mode still 0, the queued frame == before, the expected frame built
    bool precommit = false, noop = false;
    if (guardA && st.staged) {
        const bool hOk = beforeEditSubmit(awc::stageOf(r), t, h0, hp, Take::Serve);
        const char* qwhy = hOk ? capture(g, r.scope, fQueued) : "automation_precommit_changed";
        precommit = hOk && (inTake || !hp.busy) && hp.top.entry == h0.top.entry && hp.top.node == h0.top.node && modeIsZero(o.agg) && !qwhy && awc::frameEqual(fBefore, fQueued) &&
                    awc::token(fQueued) == r.frame && (!st.curveOwner || (notificationOwner(laneInfo.lane) == st.curveOwner && shapeTargetsStillBound216(o.agg))) &&
                    awc::buildExpected(fBefore, r, canonical.at, fExpected);
        noop = precommit && awc::frameEqual(fBefore, fExpected);
        if (!precommit && !st.why) st.why = "automation_precommit_changed";
    }
    // phase B: ONE Submit (or the release only), always releasing the aggregate
    auto bodyB = [&] {
        NativeRegionCacheScope regions;
        const bool law = !hold.bound || !precommit || r.unit!=awc::Unit::LinearGain || !au::gainLawWhy();
        if (!law) { st.why="automation_gain_law_changed_before_submit"; noop=false; }
        submitOrRelease(o, precommit && !noop && law, label, g.activeRoot, &hold, &h0, stage);
    };
    const bool guardB = guardA ? H16_GUARD(bodyB, "host16_write_automation_submit") : false;
    if (st.lost && !o.lost) o.lost = st.lost;
    if (!guardA || !guardB) return interruptedEdit(f,o,"read_chain_guarded_fault_during_host_call",r.scope,h0,stage,label,serial,callsBefore);
    keptBeside(o);
    unsigned budget = 8 + 6 * static_cast<unsigned>(r.count);
    for (size_t i = 0; i < r.count; ++i)
        if (r.rows[i].curve >= 0) budget += r.rows[i].curve == 1 ? 6u : 5u;
    const awc::Unit unit = r.unit;
    auto head = [&](bool ok, bool submitted, bool owned, bool readback, bool effect, unsigned long long rc) {
        fprintf(f, "\"ok\":%s,\"parameter_key\":\"%s\",\"no_op\":%s,\"mutation_submitted\":%s,\"queued_edits\":%u,\"effect_verified\":%s,\"independent_readback\":%s,"
                   "\"native_history_owned\":%s,\"receipt\":%llu,\"time_unit\":\"%s\",\"stored_value_unit\":\"native_float_value\",\"before\":",
                jb(ok), r.scope.key, jb(noop), jb(submitted), st.rows, jb(effect), jb(readback), jb(owned), rc, capturedTimeUnit());
    };
    if (!st.submitted) {
        wuse();
        const bool ok = noop;
        head(ok, false, false, noop, noop, 0);
        emitFrame(f, fBefore); fputs(",\"after\":", f); emitFrame(f, fBefore);
        fputs(",\"error\":", f); js(f, ok ? nullptr : st.why ? st.why : o.lost);   // the reason first; a refused release stays in release_report
        fprintf(f, ",\"failed_row\":%u,\"host_results\":{\"set_mode\":%d,\"last\":%d,\"trusted\":false},\"aggregate_released\":%s,\"nothing_reached_the_history\":true,\"gate\":",
                st.failedRow, st.modeResult, st.lastResult, jb(st.released));
        emitGateLog(f, true); emitRefs(f,o);
        fprintf(f, ",\"value_unit\":\"%s\"", awc::unitName(unit));
        if (noop) emitMeter309(f);
        tail16(f, callsBefore); fputs(",\"project_touched\":false,\"saved\":false,\"host_verified_on_build\":false}", f); return;
    }
    // owned: our label on top, one step, idle (15 owned(): top != prior, supported entry, our label, not busy)
    rc::resetInPlace(h1); fAfter.complete = false; fAfter.count = 0;
    const bool same = guardedRegistry(g2) && g2.activeRoot == g.activeRoot && granted(6);
    if (!same) rc::resetInPlace(laneInfo);
    const bool hOk = same && readSubmittedHistory(stage, t, h0, h1, Take::Serve);
    const char* awhy = same ? capture(g2, r.scope, fAfter) : "channel_automation_active_project_changed";
    const bool readback = !awhy;
    const bool interaction = !hold.bound || (hOk && h0.savedTop==h1.savedTop && h0.poolBit==h1.poolBit &&
        h1.modified==1 && gainStillValid(r.scope) && stillBound(hold,h1) && granted(stage));
    const bool owned = hOk && interaction && oneNewStep(h0, h1) && fullLabel(h1.top) && sameLabel(h1.top, label);
    const bool effect = readback && awc::expectedEffect(fBefore, fExpected, fAfter) &&
                        (!hold.bound || awc::unmovedExact(fExpected,fAfter));
    // receipts (15 apxRunWithValidator order): unowned -> unowned receipt; failed effect -> receipt kept, no recovery
    rc::resetInPlace(receipt16);
    receipt16.valid = true; receipt16.serial = serial; receipt16.scope = r.scope; receipt16.root = g.activeRoot; receipt16.prior = h0.top.entry; receipt16.priorNode = h0.top.node;
    receipt16.history = h0.history; receipt16.impl = h0.impl;
    receipt16.stage=stage;
    for (size_t i = 0, adds = 0; i < r.count; ++i) {   // which forms this one entry shows, for host16_automation_structure::Session
        using namespace host16_automation_structure; const int a = r.rows[i].action;
        if (st.curveOwner && r.rows[i].curve >= 0) receipt16.forms |= kCurved;
        receipt16.forms |= a == 1 ? (++adds > 1 ? kAdded | kAddedTogether : kAdded) : a == 3 || a == 4 ? kMoved : a == 5 ? kDeleted : 0u;
    }
    bindReceipt(hold,h0,h1,owned,interaction,mix);
    const TakeEnd ended = takeEnd(inTake, owned, readback, effect); const bool keeps = ended == TakeEnd::None || ended == TakeEnd::Unknown;
    fold16::confirmSubmit222(h0,h1,label,owned && effect && !inTake && ended==TakeEnd::None);
    if (owned && effect) noteOwned(h1);   // An unverified effect remains accessible by its scoped receipt only.
    receipt16.entry = owned ? h1.top.entry : 0; receipt16.node = owned ? h1.top.node : 0; wcscpy_s(receipt16.label, label);
    receipt16.unowned = !owned; receipt16.verified = owned && effect; receipt16.afterComplete = owned && readback;
    rBefore = fBefore; if (readback) rAfter = fAfter; else rAfter.complete = false;
    const char* error = ended != TakeEnd::None ? takeError(ended) : !interaction ? "automation_interaction_changed_after_submit" :
                        !owned ? "automation_submit_history_ownership_unverified" : !effect ? "automation_failed_effect_recovery_preserved" : nullptr;
    if (!keeps) clearReceipt();   // applied or refused by Cubase during a take: nothing to undo or release, as 15
    wuse();
    head(!error, true, owned, readback, effect, keeps ? serial : 0);
    emitFrame(f, fBefore); fputs(",\"after\":", f); if (readback) emitFrame(f, fAfter, effect && changesTime); else fputs("null", f);
    fputs(",\"error\":", f); js(f, error); emitTake(f, ended);
    fprintf(f,",\"aggregate_released\":%s",jb(st.released)); emitRefs(f,o);
    fputs(",\"label\":", f); jw(f, label);
    fprintf(f, ",\"host_results\":{\"set_mode\":%d,\"last\":%d,\"trusted\":false},\"history_before\":", st.modeResult, st.lastResult); emitHistory(f, h0);
    fputs(",\"history_after\":", f); emitHistory(f, h1);
    fprintf(f, ",\"modified_before\":%s,\"modified_after\":%s,\"undo\":", h0.modified < 0 ? "null" : h0.modified ? "true" : "false",
            !hOk || h1.modified < 0 ? "null" : h1.modified ? "true" : "false");
    if (!keeps || (hold.bound && !receipt16.verified)) fputs("null",f);
    else {
        fprintf(f,"\"undo_channel_automation_points:expected_pid=%u:expected_root=%llx:track_id=%llx:parameter_key=%s",r.scope.pid,r.scope.root,r.scope.track,r.scope.key);
        host16_plugin_scope::emitOwner(f,r.scope.plugin);
        fprintf(f,":receipt=%llu",serial);
        if (hold.bound)
            fprintf(f,":expected_history=%016llx:expected_project_hwnd=%llx:expected_observation=%llu",
                    receipt16.boundary,static_cast<unsigned long long>(hold.window),receipt16.observation);
        fputc('"', f);
    }
    if (hold.bound)
        fprintf(f,",\"interaction_bound\":true,\"mix_history_read\":%s,\"interaction_preserved\":%s,\"retry_automatically\":false,\"result_unknown\":%s",
                jb(mix != 0),jb(interaction),jb(!interaction || !owned || !readback));
    if (!error && readback && effect) emitMeter309(f);
    if (!error && readback && effect) budget += emitEditedView309(f, g2.activeRoot);
    fprintf(f,",\"value_unit\":\"%s\",\"budget\":%u", awc::unitName(unit), budget);
    tail16(f, callsBefore); fputs(",\"project_touched\":true,\"saved\":false,\"host_verified_on_build\":false}", f);
}

// ── receipt ops (15 undo / redo / retain / reconcile on the one pending receipt) ──
enum class RAct { Undo, Redo, Retain, Reconcile };
static bool sameReceiptHistory(const History& h) {   // 15 compares project, history and entry (automation_exact_point_writer.inc:163): another project in between is no reason to refuse
    return h.ok && !h.busy && h.countsComplete && receipt16.history && h.history == receipt16.history && h.impl == receipt16.impl && h.root == receipt16.root;
}
static bool historyTopOurs(const History& h) {
    return sameReceiptHistory(h) && receipt16.entry && h.top.entry == receipt16.entry && h.top.node == receipt16.node &&
           h.olderNode == receipt16.priorNode && fullLabel(h.top) && sameLabel(h.top, receipt16.label);
}
static bool redoTopOurs(const History& h) {
    return sameReceiptHistory(h) && receipt16.entry && h.redo.entry == receipt16.entry && h.redo.node == receipt16.node &&
           h.top.entry == receipt16.prior && h.top.node == receipt16.priorNode && fullLabel(h.redo) && sameLabel(h.redo, receipt16.label);
}
static bool saveAtReceipt(const AReceipt& r,const History& h) {
    return (r.undone ? r.savedBefore : r.savedAfter).matches(h);
}
struct AutomationCheck { const awc::Frame* frame; const History* history; const live_ui::Hold* hold; };
static bool automationCurrent(uintptr_t root, const void* check) {
    const AutomationCheck& a=*static_cast<const AutomationCheck*>(check);
    static Registry g;
    return granted(6) && root == receipt16.root &&
           guardedRegistry(g) && g.activeRoot == root && !capture(g, receipt16.scope, fQueued) &&
           awc::frameEqual(*a.frame, fQueued) && (!a.hold->bound ||
           (saveAtReceipt(receipt16,*a.history) && stillBound(*a.hold,*a.history) &&
            gainStillValid(receipt16.scope) && granted(6)));
}
static void opReceipt(FILE* f, const char* args, RAct act) {
    if (!needLevel(f, 6)) return;
    live_ui::Hold hold(args);
    if (!hold.valid) return autoError(f,"automation_invalid_interaction_or_history_scope");
    args=hold.args();
    awc::Scope sc; uint64_t number = 0;
    if (!awc::parseReceipt(args, sc, number) || !receipt16.valid || receipt16.serial != number || !awc::sameScope(sc, receipt16.scope) || sc.pid != GetCurrentProcessId())
        return autoError(f, "channel_automation_exact_process_project_channel_lane_receipt_required");
    gateLogReset();
    const unsigned long long callsBefore = state.hostCalls;
    static Registry g; static TransportMemory t; static History h0, h1;
    if (!guardedRegistry(g) || !g.activeRoot || g.activeRoot != receipt16.root || g.activeRoot != sc.root) return autoError(f, "channel_automation_exact_process_project_channel_lane_receipt_required", "project_changed");
    if (!guardedHistory(h0, g.activeRoot)) return h0.error && !strcmp(h0.error, "history_changed_during_read") ? wbusy(f, h0.error) : autoError(f, "channel_automation_idle_verified_history_required", h0.error);
    readSeconds(g.activeRoot);
    const char* why = capture(g, sc, fNow);
    const bool now = !why;
    AReceipt& rc16 = receipt16;
    const bool moving = act == RAct::Undo || act == RAct::Redo;
    if (hold.bound || (moving && rc16.observation)) {
        if (!hold.bound || rc16.observation!=live_ui::claim || rc16.observationEpoch!=live_ui::observationEpoch ||
            rc16.window!=hold.window || !hold.before(h0) ||
            rc16.boundary!=h0.token || !saveAtReceipt(rc16,h0) ||
            (awc::unitOf(sc.kind)==awc::Unit::LinearGain && au::gainLawWhy()))
            return autoError(f,"automation_receipt_interaction_or_history_changed");
        if (moving && !rc16.verified) return autoError(f,"automation_receipt_unverified_no_automatic_recovery");
    }
    if (act == RAct::Retain || act == RAct::Reconcile) {
        bool good = false;
        if (act == RAct::Retain) good = rc16.verified && rc16.afterComplete && now && (rc16.undone ? redoTopOurs(h0) : historyTopOurs(h0)) && awc::frameEqual(rc16.undone ? rBefore : rAfter, fNow);
        else good = now && sameReceiptHistory(h0) && h0.top.entry == rc16.prior && h0.top.node == rc16.priorNode && awc::frameEqual(rBefore, fNow);
        if (!good) return autoError(f, act == RAct::Retain ? (rc16.verified && rc16.afterComplete ? "automation_retain_context_or_payload_changed" : "automation_verified_current_receipt_required")
                                                              : "automation_reconcile_requires_full_before_and_verified_boundary", why);
        clearReceipt(); wuse();
        if (act == RAct::Retain) fputs("\"ok\":true,\"retained_effect_verified\":true,\"receipt_released\":true,\"native_undo_called\":false,\"next_edit_allowed\":true", f);
        else fputs("\"ok\":true,\"read_only_project\":true,\"full_ordered_known_before_restored\":true,\"receipt_reconciled\":true,\"native_undo_called\":false,\"next_edit_allowed\":true", f);
        tail16(f, callsBefore); fputs(",\"project_touched\":false,\"host_verified_on_build\":false}", f); return;
    }
    if (rc16.uncertain) return autoError(f, "automation_command_scope_or_previous_outcome_unconfirmed");
    if (const char* refusal = hostCallRefusal()) return autoError(f, refusal);
    if (!guardedTransportMemory(t, g.activeRoot)) return autoError(f, t.error ? t.error : "transport_memory_unavailable");
    if (const char* busy = userBusy(&t, &h0, Take::Refuse)) return wbusy(f, busy);   // 15 undoes and redoes with a free history only (automation_exact_point_writer.inc:163 apxReceiptCurrent)
    if (act == RAct::Undo) {
        if (rc16.unowned) return autoError(f, "automation_unowned_receipt_cannot_undo");
        if (rc16.undone || !historyTopOurs(h0) || !rc16.afterComplete || !now || !awc::frameEqual(rAfter, fNow)) return autoError(f, "automation_undo_requires_owned_top_and_complete_after", why);
    } else {
        if (rc16.unowned || !rc16.verified || !rc16.undone || !rc16.afterComplete) return autoError(f, "automation_verified_owned_undone_receipt_required");
        const Owned* o = ownedEntry(h0, h0.redo);
        if (!redoTopOurs(h0) || !o || !rc16.redoToken || o->undoWitness != h0.token || rc16.redoToken != h0.token || !now || !awc::frameEqual(rBefore, fNow)) return autoError(f, "automation_redo_requires_owned_redo_top_and_full_before", why);
    }
    static Cmd c; static CmdRun cr;
    rc::resetInPlace(cr);
    bool gated = false;
    const AutomationCheck current{&fNow,&h0,&hold};
    const CommandSubject frameCheck{automationCurrent, &current, "automation_lane_changed_before_execute"};
    auto body = [&] { NativeRegionCacheScope regions; gated = commandService(c); if (gated) runCommand(c, "Edit", act == RAct::Undo ? "Undo" : "Redo", cr, g.activeRoot, &h0, &t, nullptr, &frameCheck); };
    if (!H16_GUARD(body, "host16_write_automation_undo")) {
        state.hostFault = true; latch("w6_automation_undo", "read_chain_guarded_fault_during_host_call"); wdrop("host_fault");
        rc16.uncertain = cr.attempted;
        return commandFault(f, cr);
    }
    if (!gated) { if (c.why && strstr(c.why, "mismatch")) latch("w6_automation_undo", c.why); return autoError(f, c.why ? c.why : "command_call_gate_refused"); }
    const bool invoked = cr.executed;
    if (invoked) { if (act == RAct::Undo) { ++ws.undosExecuted; ++as.undos; } else ++as.redos; }
    rc::resetInPlace(h1);
    static Registry g2;
    const bool stillHere = guardedRegistry(g2) && g2.activeRoot == g.activeRoot && freshProject(g.activeRoot, cr.epoch);
    const bool moved = stillHere && readSubmittedHistory(6, t, h0, h1, Take::Serve) && confirmMove(cr, h0, h1, act == RAct::Undo, false);
    const char* awhy = stillHere ? capture(g2, sc, fNow) : "active_project_changed";
    const bool hOk = moved && stillBound(hold,h1) &&
        (!hold.bound || (state.hostCalls-callsBefore==2 && cr.calls==2 && gainStillValid(sc) &&
                         (act==RAct::Undo ? rc16.savedBefore : rc16.savedAfter).matches(h1)));
    rc16.uncertain = cr.attempted && !hOk;
    if (hold.bound && hOk) rc16.boundary=h1.token;
    wuse();
    if (act == RAct::Undo) {
        const bool restored = invoked && hOk && redoTopOurs(h1) && h1.top.entry == rc16.prior && !awhy && awc::frameEqual(rBefore, fNow);
        if (restored) {
            rc16.undone = true; rc16.redoToken = h1.token;
            if (rc16.verified && granted(6)) {
                // The edit may predate a switch away and back. Only this exact,
                // fully restored Undo is new evidence for Redo. Never transfer
                // an earlier witness across epochs or create an ownership row.
                if (Owned* o = ownedEntry(h0, h0.top)) {
                    o->epoch = cr.epoch;
                    o->undoWitness = h1.token;
                }
                prove(as.stepUndo, rc16.root); host16_automation_structure::session().restored(rc16.forms);
            }
        } else if (cr.attempted) rc16.uncertain = true;
        fprintf(f, "\"ok\":%s,\"native_undo_called\":%s,\"full_ordered_known_before_restored\":%s,\"observed_undo_boundary\":\"%llx\",\"error\":", jb(restored), jb(invoked), jb(restored),
                static_cast<unsigned long long>(restored ? h1.top.entry : 0));
        js(f, restored ? nullptr : invoked ? "automation_native_undo_did_not_restore_full_ordered_known_before" : cr.why);
        fputs(",\"undo_route\":\"Edit|Undo command (host native; 15 history slot 5 not pinned on 16)\",\"history_after\":", f); emitHistory(f, h1);
    } else {
        const bool owns = hOk && historyTopOurs(h1);
        const bool effect = invoked && owns && !awhy && awc::frameEqual(rAfter, fNow);
        if (owns) { rc16.redoToken = 0; rc16.undone = false; if (!effect) { rc16.verified = false; rc16.afterComplete = !awhy; if (!awhy) rAfter = fNow; } }   // preserve the recovery receipt on every failure (15)
        fprintf(f, "\"ok\":%s,\"native_redo_called\":%s,\"native_redo_result\":%s,\"history_ownership\":%s,\"full_ordered_known_after_restored\":%s,\"receipt_preserved\":true",
                jb(effect), jb(invoked), jb(invoked), jb(owns), jb(effect));
        fputs(",\"redo_route\":\"Edit|Redo command (host native; 15 history slot 6 not pinned on 16)\",\"history_after\":", f); emitHistory(f, h1);
    }
    fprintf(f, ",\"is_enabled_raw\":%d,\"host_result\":%d,\"host_result_trusted\":false,\"modified_now\":%s", cr.enabledRaw, cr.result,
            hOk ? (h1.modified < 0 ? "null" : h1.modified ? "true" : "false") : "null");
    tail16(f, callsBefore);
    if (hold.bound)
        fprintf(f,",\"interaction_bound\":true,\"mix_history_read\":%s,\"interaction_preserved\":%s,\"retry_automatically\":false",jb(rc16.mixHistory != 0),jb(hOk));
    fprintf(f, ",\"result_unknown\":%s,\"project_touched\":%s,\"saved\":false,\"host_verified_on_build\":false}", jb(rc16.uncertain), rc16.uncertain ? "null" : jb(cr.attempted));
}

// ══ pass 3, A4: lane ensure / create / compensating remove (15 p0_channel_automation_create_native.inc, copied) ══
// 15: Ensure answers an existing lane without a call; otherwise one owned receipt, a durable journal line, the collection
// lookup (bind: create=false) then the same lookup with create=true; creation is history-silent (no undo step: the
// receipt is the undo); Retain / Reconcile settle it; Undo is the 15 compensating remove of our own empty, undisplayed
// lane. 16: the lane / children / flags come from the automation read's memory walk (15: the list iterator); the live
// parameter value and the Read flag (15 sameContext) are not read in this piece and are reported null.
struct LaneFacts {
    awc::FolderChannel folder201{};
    // Observed by capLane's existing stable walk, not copied from the requested scope.
    uintptr_t device = 0, controller = 0;
    mr::Domain16 domain;
    ap::StartDomain start = ap::StartDomain::Unconfirmed;
    bool ok = false; uintptr_t track = 0, node = 0, lane = 0, displayed = 0; uint32_t nodeFlags = 0; size_t count = 0;
    bool laneEmpty = false, flagsRead = false; uint32_t laneFlags = 0, trackFlags = 0;
    uintptr_t historyTop = 0, historyNode = 0;
};
struct LaneObs : LaneFacts {
    awc::Rows<uintptr_t> children;
    LaneObs() = default; LaneObs(const LaneObs&) = delete;
    LaneObs& operator=(const LaneObs& o) { if (this != &o) { static_cast<LaneFacts&>(*this) = o; if (!children.copy(o.children, o.count)) clear(); } return *this; }
    void clear() { static_cast<LaneFacts&>(*this) = LaneFacts{}; }
};
struct LaneOwned { bool valid = false, removalAttempted = false, removing = false; unsigned long long number = 0; awc::Scope scope; uintptr_t root = 0, created = 0; int mixRead = -1; };   // mixRead: was the MixConsole history readable at the creation, -1 not asked
struct LaneReceipt : LaneOwned { LaneObs before; void clear() { static_cast<LaneOwned&>(*this) = LaneOwned{}; before.clear(); } };
static LaneObs lBefore, lAgain, lFresh, lAfter;
static LaneReceipt laneReceipt;
static bool pendingLane() {   // as pendingPoints
    if (laneReceipt.valid && projectClosed(laneReceipt.root)) { laneReceipt.clear(); ++as.released; }
    return laneReceipt.valid;
}
// R19-I: W8 by the shared rule (needLevel): when no request can raise it on this build the reply says why, not "raise it"
static bool laneLevel(FILE* f, const char* detail) {
    if (granted(8)) return true;
    static const char kNeeds[] = "write_level_8_required_for_automation_lane_create";
    if (const char* never = rungRefusal(8)) {
        ++as.refusals; ++ws.refusals;
        fputs("\"ok\":false,\"error\":", f); js(f, never); fputs(",\"also\":", f); js(f, kNeeds); fputs(",\"detail\":", f); js(f, detail);
        fputs(",\"live_observation_that_resolves_it\":", f); js(f, rungResolver(8, never));
        fputs(",\"mutation_submitted\":false,\"host_calls_this_request\":0,", f); emitLevelMembers(f); fputs(",\"project_touched\":false,\"host_verified_on_build\":false}", f);
        return false;
    }
    autoError(f, kNeeds, detail, "none needed: inspect_write_call_targets:rung=8 then set_write_level:8:pid=<pid>:nonce=<nonce>");
    return false;
}
constexpr uintptr_t kLaneIface424VtRva = 0x4209670, kLanePrimaryVtRva = 0x4209020;   // MAutomationTrackEvent @424 / @0 (host16_automation_profile kClassRows)
static constexpr const char* kPluginLaneCreateRow = "automation.pluginLaneCreate(15 relative identifier of a plug-in lane)";
// The 15 relative identifier (automation-native-owner-existing-v3.inc:229 pluginOwnerRelative: the path of the owner minus the path
// of the channel) read from memory: 16 joins the device names (FString at node +0x18) up the parent chain (+0x30) with '\\' (device
// slot 28, 0x3a99fc0) and its parser splits at '\\' or 0xa5 and finds each part as a child by exact name (0x3a9a390).
// Refused unless every name is unambiguous on the way down again, so the host can only resolve it to this very object.
using mx::deviceName; using mx::kDeviceParent; using mx::kMaxDeviceDepth;
struct LaneOwner { uintptr_t channel = 0; char relative[1024] = {}; unsigned parts = 0; const char* why = nullptr; };
static void relativeIdentifier(uintptr_t root, uintptr_t track, const au::Snapshot& s, const au::TrackRow& t, uintptr_t effect, LaneOwner& out) {
    rc::resetInPlace(out);
    mx::resetRequest();
    if (!mx::pinsOk()) { out.why = mx::pinFailure; return; }
    static mx::MixRoot mixer; mx::findRoot(mixer);
    if (mixer.error) { out.why = mixer.error; return; }
    // The host resolves the text from the channel of THIS track. That channel is proven by the owner of a lane the track already has,
    // or, for a track without lanes, by the mixer read's own track -> channel join (audio tracks at the project root).
    // trackChannel: host16_track_channel.inc.
    out.channel = mx::trackChannel(root, track, s, t, mixer, &out.why);
    if (out.why) return;
    static uintptr_t chain[kMaxDeviceDepth]; static char names[kMaxDeviceDepth][256]; static size_t lens[kMaxDeviceDepth];
    unsigned n = 0; uintptr_t x = effect;
    while (x != out.channel) {
        if (n >= kMaxDeviceDepth) { out.why = "plugin_lane_owner_path_beyond_bound"; return; }
        for (unsigned i = 0; i < mixer.ch.count; ++i) if (mx::childAt(mixer.ch, i) == x) { out.why = "plugin_instance_is_not_on_this_track"; return; }
        if (!deviceName(x, names[n], sizeof(names[n]), lens[n])) { out.why = "plugin_lane_owner_name_not_usable_as_identifier"; return; }
        chain[n++] = x;
        if (!rdv(x + kDeviceParent, x) || !x) { out.why = "plugin_instance_is_not_on_this_track"; return; }
    }
    if (!n) { out.why = "plugin_instance_is_not_on_this_track"; return; }
    size_t used = 0; uintptr_t at = out.channel; char other[256]; size_t otherLen = 0;
    for (unsigned k = n; k-- > 0;) {
        const mx::MixKids kids = mx::kids(at);
        if (!kids.ok) { out.why = kids.why; return; }
        unsigned same = 0; bool ours = false;
        for (unsigned i = 0; i < kids.count; ++i) {
            const uintptr_t c = mx::childAt(kids, i);
            if (c && deviceName(c, other, sizeof(other), otherLen) && otherLen == lens[k] && !memcmp(other, names[k], otherLen)) { ++same; ours = ours || c == chain[k]; }
        }
        if (same != 1 || !ours) { out.why = "plugin_lane_owner_name_is_not_unique_under_its_parent"; return; }
        if (used + lens[k] + 2 > sizeof(out.relative)) { out.why = "plugin_lane_owner_path_beyond_bound"; return; }
        if (used) out.relative[used++] = '\\';
        memcpy(out.relative + used, names[k], lens[k]); used += lens[k];
        at = chain[k]; ++out.parts;
    }
    out.relative[used] = 0;
}
static LaneOwner laneOwner;   // of the last capLane of a plug-in scope
// A lane that belongs to a device below the channel (plug-in, send, panner) is named by that device's path: 15 p0_channel_automation_native.inc:204-218
// takes the nested owner for every family but Channel and refuses an empty name. "" would name the channel itself.
static bool devicePath(const awc::Scope& sc) { return sc.kind == awc::Key::Native || sendKey(sc) || panKey(sc); }
static bool pluginLaneServed(const awc::Scope& sc) { return (laneProbe || host16_automation_structure::now().pluginLaneCreate) && (sendKey(sc) || panKey(sc) || sc.plugin.named()); }
// The parameter must exist once under this very instance (15: SDK index, info flags and native key fields of the same controller).
static const char* pluginOwnerWhy(uintptr_t root, const au::Snapshot& s, const au::TrackRow& t, const awc::Scope& sc, bool checkNestedRange) {
    static au::LaneRow probe; rc::resetInPlace(probe);
    probe.key = sc.nativeKey; probe.device = static_cast<uintptr_t>(sc.plugin.node); probe.deviceRead = objectAddressOk(probe.device);
    probe.ownerIsAutomationTrack = true;   // no lane here: the instance named by the caller stands in for a lane owner
    au::findParam(probe);
    if (!probe.paramFound) return probe.paramWhy;
    // For the missing nested lane use the same range contract as exactNestedOwner after creation.
    if (checkNestedRange && !host16_automation_codec::plugin::rangeOk(probe.range))
        return "automation_exact_plugin_parameter_required";
    if (au::liveLaneController(probe) != sc.plugin.controller) return "plugin_instance_controller_changed";
    relativeIdentifier(root, static_cast<uintptr_t>(sc.track), s, t, probe.device, laneOwner);
    return laneOwner.why;
}
static const char* capLane(Registry& g, const awc::Scope& sc, LaneObs& out) {
    static History h;
    out.clear(); laneLatch = false;
    const ap::Confirm c = au::confirm();
    if (panKey(sc) && !probing && !laneProbe && !routeServed(sc, c) && !au::canTryFolderDevice231(c)) return "pan_lane_needs_lane_owner_device_unconfirmed_on_build";
    au::WalkReq q; q.trackRef = static_cast<uintptr_t>(sc.track); q.pointsKey = sc.nativeKey; q.pointCap = ap::kMaxPointsPerLane;
    au::allowAdmitted(q, au::admitted.writes);
    if (!sc.plugin.named() && (sc.kind == awc::Key::Volume || sc.kind == awc::Key::Mute || panKey(sc) || sendKey(sc)))
        au::allowChannelTree201(q, c);
    allowLayerWrite298(q, sc, c);
    const bool treeRequest = treePluginRequest(q, sc, c);
    q.resolveMissingCollection = treeRequest && pluginLaneServed(sc);
    const au::Frame fr = au::run(g, q, "host16_write_automation_lane_capture");
    if (!fr.guarded) return "read_chain_guarded_read_fault";
    if (au::identityMismatch) { laneLatch = true; return au::identityWhy ? au::identityWhy : "automation_read_identity_mismatch"; }
    if (fr.error) { laneLatch = fr.latched; return fr.error; }
    if (!fr.stable) return "channel_lane_scope_or_transport_changed_during_read";
    const au::Snapshot& s = *fr.snap;
    if (!s.trackCount) return c.nestedTracks ? "track_ref_not_found_in_the_track_tree" : "track_ref_not_a_root_track_folder_children_unavailable_on_build";
    const au::TrackRow& t = s.tracks[0];
    if (t.skipped) return t.skipped;
    if (t.error) return t.error;
    const char* kind = au::trackKind(t, c, false).write;
    const bool fx = treeRequest && au::nestedFxPlugin(q, t, c);
    const bool sampler332 = treeRequest && au::samplerPlugin332(q,t,c);
    const bool regular = sampler332 || (treeRequest && regularTreeWrite(t, c));
    const bool layer298 = au::layerChannel298(q, t, c);
    if (q.layer298 && au::layerTrack298(t.cls, c) && (!layer298 || !t.node || !t.listed || t.nodeAbsent))
        return "automation_layer_node_not_fully_observed";
    const bool mute298 = sc.kind == awc::Key::Mute;
    const bool folderDevice231 = layer298 || au::folderChannel201(q, t, c);
    const bool inChannel201 = folderDevice231 || stockDevice202(t, sc.send, panKey(sc));
    if (!folderDevice231 && !probing && !laneProbe && !routeServed(sc, c)) {
        if (panKey(sc)) return "pan_lane_needs_lane_owner_device_unconfirmed_on_build";
        if (sendKey(sc)) return "send_level_lane_owner_mapping_unavailable_on_build";
    }
    if (q.channelTree201 && t.nested && !inChannel201) return "automation_folder_track_identity_required";
    if (kind && !fx && !regular && !inChannel201) return kind;
    out.folder201 = {};
    if (inChannel201) {
        if (const char* why = resolveChannel201(s, t, sc.send, panKey(sc), out.folder201, laneLatch, mute298)) return why;
    }
    out.track = t.track; out.node = t.node;
    uintptr_t vt = 0, project = 0;
    if (!out.node || !rdv(out.node, vt) || vt != state.base + awf::kNodePrimaryVtRva || !agate(out.node + awf::kCollectionInNode, "w.alane.lookup", false) ||
        !rdv(out.node + awf::kNodeProject, project) || project != g.activeRoot - cg::kRootInPrimary || !rdv(out.node + awf::kNodeFlags, out.nodeFlags) ||
        (out.nodeFlags & 0xc) || !rdv(out.node + awf::kNodeDisplayedLane, out.displayed)) return "channel_lane_exact_hidden_automation_collection_required";
    const char* slotWhy = nullptr;
    uintptr_t slot = 0;
    if (inChannel201 && (sendKey(sc) || panKey(sc))) slot = out.folder201.device;
    else if (sendKey(sc) || (panKey(sc) && pluginLaneServed(sc))) { slot = mx::laneDeviceOf(g.activeRoot, static_cast<uintptr_t>(sc.track), s, t, sendKey(sc) ? sc.send : -1, &slotWhy); if (slotWhy && sendKey(sc)) return slotWhy; }
    const au::LaneRow* L = nullptr; unsigned matches = 0;
    if (!out.children.room(t.laneCount)) return awc::kNoMemory;
    for (unsigned i = t.firstLane; i < t.firstLane + t.laneCount; ++i) {
        const au::LaneRow& x = s.lanes[i];
        out.children[out.count++] = x.lane;
        if (x.key != sc.nativeKey) continue;
        if (!host16_plugin_scope::match(sc.plugin, x.deviceRead, x.device, x.controller)) continue;
        if (inChannel201) {
            bool sibling262 = false;
            if (const char* why = checkLane201(out.folder201, x, panKey(sc), sc.send, sibling262, mute298)) return why;
            if (sibling262) continue;
        }
        if (panKey(sc) && !ownsPan(x, c) && !(folderDevice231 && au::deviceIsPanner(x))) continue;
        if (sendKey(sc) && !mx::ownsSendLane(slot, x)) continue;
        ++matches; L = &x;
    }
    if (matches > 1) return "native_key_not_unique_in_track_automation_node";
    if ((regular || fx) && L) {
        if (const char* why = exactNestedOwner(q, sc, s, t, *L, regular)) return why;
    } else if (regular || fx) {
        // Creating the first nested FX lane has its own evidence. W8 only.
        if (!q.resolveMissingCollection || (fx && !host16_live::automation_nested_fx_create))
            return "no_lane_for_current_plugin_instance_and_parameter";
        if (const char* why = nestedPluginOwner(s, t, static_cast<uintptr_t>(sc.plugin.node), regular, true)) return why;
    }
    if (L) {
        uintptr_t parent = 0;
        out.lane = L->lane;
        if (L->deviceRead) { out.device = L->device; out.controller = L->controller; }
        out.domain = L->domain; out.start = au::laneDomain(c, *L);
        if (!rdv(L->lane + awf::kLaneParent, parent) || parent != out.node) return "channel_lane_exact_leaf_membership_required";
        out.laneEmpty = L->pointsServed && L->pointsEnded && L->pointCount == 0;
        out.flagsRead = rdv(L->lane + awf::kLaneViewFlags, out.laneFlags) && rdv(L->lane + awf::kTrackViewFlags, out.trackFlags);
    }
    if ((!L || laneProbe) && devicePath(sc) && pluginLaneServed(sc)) {   // the owner names a lane to create; an existing lane is answered as it is, as 15
        const char* why = "read_chain_guarded_read_fault";
        auto owner = [&] {
            NativeRegionCacheScope regions;
            if (panKey(sc) && !slot) why = slotWhy ? slotWhy : "channel_has_no_panner";
            else if (sendKey(sc) || panKey(sc)) { relativeIdentifier(g.activeRoot, static_cast<uintptr_t>(sc.track), s, t, slot, laneOwner); why = laneOwner.why; }
            else why = pluginOwnerWhy(g.activeRoot, s, t, sc, regular || fx);
        };
        if (!H16_GUARD(owner, "host16_write_automation_lane_owner")) return "read_chain_guarded_read_fault";
        if (why) return why;
    }
    if (!guardedHistory(h, g.activeRoot) || h.busy) return "channel_lane_uninhibited_history_and_known_Read_Write_required";
    out.historyTop = h.top.entry; out.historyNode = h.top.node;
    // View focus does not identify a lane. An explicit UI witness, if present, is checked by stillBound.
    out.ok = true;
    return nullptr;
}
static bool childrenEqual(const LaneObs& a, const LaneObs& b) { return a.count == b.count && !memcmp(a.children.at, b.children.at, a.count * sizeof(uintptr_t)); }
static bool laneStructural(const LaneObs& a, const LaneObs& b) { return a.track == b.track && a.node == b.node && a.folder201 == b.folder201; }
static bool laneSameContext(const LaneObs& a, const LaneObs& b) {
    return laneStructural(a, b) && a.nodeFlags == b.nodeFlags && a.displayed == b.displayed && a.historyTop == b.historyTop && a.historyNode == b.historyNode;
}
static bool laneExactBaseline(const LaneObs& before, const LaneObs& cur) { return laneSameContext(before, cur) && childrenEqual(before, cur) && !cur.lane; }
static bool laneStructuralBaseline(const LaneObs& before, const LaneObs& cur) {
    return laneStructural(before, cur) && before.historyTop == cur.historyTop && before.historyNode == cur.historyNode && childrenEqual(before, cur) && !cur.lane;
}
static awc::CreatedCheck checkCreated(const LaneReceipt& r, const LaneObs& cur) {
    awc::CreatedCheck c; const LaneObs& b = r.before;
    c.createdIsBound = r.created && r.created == cur.lane;
    c.structural = laneStructural(b, cur);
    c.history = b.historyTop == cur.historyTop && b.historyNode == cur.historyNode;
    c.displayedSame = b.displayed == cur.displayed;
    c.parentFlagsSame = b.nodeFlags == cur.nodeFlags;
    c.laneDisplayed = cur.lane && cur.lane == cur.displayed;
    c.flagsRead = cur.lane && cur.flagsRead; c.laneFlags = cur.laneFlags; c.trackFlags = cur.trackFlags;
    c.viewFlagsClear = c.flagsRead && !(cur.laneFlags & 0xf) && !(cur.trackFlags & 0xc000);
    c.laneEmpty = cur.lane && cur.laneEmpty;
    c.childrenDelta = awc::childDeltaIsOnlyLane(b.children.at, b.count, cur.children.at, cur.count, cur.lane);
    return c;
}
static bool laneExactCreated(const LaneReceipt& r, const LaneObs& cur) {
    const awc::CreatedCheck c = checkCreated(r, cur);
    return c.createdIsBound && laneSameContext(r.before, cur) && !c.laneDisplayed && c.viewFlagsClear && c.laneEmpty && c.childrenDelta;
}
// 15 journal(): one durable JSONL line per phase in the bridge directory (written and flushed to disk before the next step)
static bool laneJournal(const LaneReceipt& r, const char* stage, const LaneObs* s) {
    if (!bridgeDir) return false;
    wchar_t path[1200] = {};
    if (swprintf_s(path, L"%lschannel-automation-lane-creation-journal.jsonl", bridgeDir) <= 0) return false;
    char line[512] = {};
    const int n = snprintf(line, sizeof(line), "{\"phase\":\"%s\",\"request_id\":%llu,\"receipt\":%llu,\"pid\":%u,\"root\":\"%llx\",\"track\":\"%llx\",\"parameter_key\":\"%s\",\"lane\":\"%llx\",\"children\":%zu}\n",
                           stage, as.requestSerial, r.number, r.scope.pid, r.scope.root, r.scope.track, r.scope.key, static_cast<unsigned long long>(s ? s->lane : 0), s ? s->count : 0);
    if (n <= 0 || n >= static_cast<int>(sizeof(line))) return false;
    const HANDLE h = CreateFileW(path, FILE_APPEND_DATA, FILE_SHARE_READ, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD wrote = 0;
    const bool ok = WriteFile(h, line, static_cast<DWORD>(n), &wrote, nullptr) && wrote == static_cast<DWORD>(n) && FlushFileBuffers(h);
    CloseHandle(h);
    return ok;
}
static void emitCheck(FILE* f, const awc::CreatedCheck& c, const char* mode) {
    fprintf(f, ",\"verification\":{\"mode\":\"%s\",\"created_is_bound\":%s,\"structural_context_same\":%s,\"history_top_same\":%s,\"value_same\":null,\"read_flag_same\":null,"
               "\"displayed_lane_same\":%s,\"parent_flags_same\":%s,\"lane_empty\":%s,\"lane_displayed\":%s,\"view_flags_read\":%s,\"lane_view_flags\":\"%x\",\"track_view_flags\":\"%x\","
               "\"children_delta_exact\":%s}",
            mode, jb(c.createdIsBound), jb(c.structural), jb(c.history), jb(c.displayedSame), jb(c.parentFlagsSame), jb(c.laneEmpty), jb(c.laneDisplayed), jb(c.flagsRead),
            c.laneFlags, c.trackFlags, jb(c.childrenDelta));
}
static void emitLane(FILE* f, bool success, bool submitted, bool released, const LaneReceipt& r, const LaneObs* after, const char* error,
                     const awc::CreatedCheck* check, const char* mode, unsigned long long callsBefore) {
    fprintf(f, "\"ok\":%s,\"mutation_submitted\":%s,\"effect_verified\":%s,\"receipt\":%llu,\"receipt_released\":%s,\"parameter_key\":\"%s\",\"after\":",
            jb(success), jb(submitted), jb(success), r.number, jb(released), r.scope.key);
    if (after) fprintf(f, "{\"lane_present\":%s,\"stored_native_key\":%u,\"lane\":\"%llx\",\"automation_child_count\":%zu,\"history_boundary_preserved\":%s}", jb(after->lane != 0),
                       r.scope.nativeKey, static_cast<unsigned long long>(after->lane ? after->lane + aoff::kGeneric : 0), after->count,
                       jb(after->historyTop == r.before.historyTop && after->historyNode == r.before.historyNode));
    else fputs("null", f);
    emitStock202(f, after ? after->folder201 : r.before.folder201);
    if (check) emitCheck(f, *check, mode ? mode : "unverified");
    if (r.mixRead >= 0) fprintf(f, ",\"mix_history_read\":%s", jb(r.mixRead != 0));
    fputs(",\"recovery_kind\":\"owned_native_empty_lane_compensation\",\"settle_contract\":\"v20_structural\",\"native_Undo_claimed\":false,\"error\":", f); js(f, error);
    fputs(",\"time_domain\":", f);
    if (after && after->lane) {
        js(f, after->start == ap::StartDomain::ProjectTicks480 ? "stored_project_ticks_480" :
              after->start == ap::StartDomain::ProjectSeconds ? "stored_project_seconds" : "unconfirmed");
        fprintf(f, ",\"point_list_domain_type\":%d,\"point_list_domain_period\":%s,\"observed_lane_lookup\":\"%llx\"",
                after->domain.kind, au::periodText(after->domain).c_str(),
                static_cast<unsigned long long>(after->lane + aoff::kLaneLookupIface));
        if (r.scope.plugin.named())
            fprintf(f, ",\"owner_node\":\"%llx\",\"owner_controller\":\"%llx\"",
                    static_cast<unsigned long long>(after->device), static_cast<unsigned long long>(after->controller));
    } else fputs("null", f);
    fprintf(f, ",\"host_calls_this_request\":%llu,", state.hostCalls - callsBefore); emitLevelMembers(f);
    fprintf(f, ",\"project_touched\":%s,\"saved\":false,\"host_verified_on_build\":false}", jb(submitted));
}
enum class LAct { Ensure, Retain, Undo, Reconcile, Inspect };
static const char kLookupFirst[] = "ensure_channel_automation_lane:<an existing lane>:audit=1 (one host lookup that creates nothing; it opens creation for this session)";
// ensure_channel_automation_lane:<scope of an EXISTING lane>:audit=1. One host call, the lookup with create=false (15's bind),
// with the identifier built from memory ("" for volume and mute): it must answer the very lane the walk found. Nothing can be created. That is the
// recorded observation of w.alane.lookup, and on a plug-in, send or pan lane also of the identifier.
static void lookupProof(FILE* f, Registry& g, const awc::Scope& sc, const LaneObs& at, unsigned long long callsBefore) {
    if (!at.lane) return autoError(f, "the_identifier_is_compared_on_a_lane_that_already_exists");
    const bool device = devicePath(sc);
    if (device && !laneOwner.relative[0]) return autoError(f, "plugin_lane_relative_identifier_empty");
    if (!laneLevel(f, "the lane lookup is a host call of write level 8")) return;
    if (const char* refusal = hostCallRefusal()) return autoError(f, refusal);
    static TransportMemory t; static History h, after;
    if (!guardedTransportMemory(t, g.activeRoot) || !guardedHistory(h, g.activeRoot)) return autoError(f, "channel_lane_uninhibited_history_and_known_Read_Write_required");
    if (const char* busy = userBusy(&t, &h, Take::Refuse)) return wbusy(f, busy);
    using Lookup = uintptr_t (*)(void*, const char*, int, bool);
    uintptr_t returned = 0; bool called = false; const uintptr_t collection = at.node + awf::kCollectionInNode;
    static char relative[sizeof(laneOwner.relative)]; relative[0] = 0; if (device) memcpy(relative, laneOwner.relative, sizeof(relative));
    auto body = [&] {
        NativeRegionCacheScope regions;
        const uintptr_t tl = atarget(collection, "w.alane.lookup");
        if (!tl) return;
        called = true;
        returned = reinterpret_cast<Lookup>(callAddress(tl))(reinterpret_cast<void*>(collection), relative, static_cast<int>(sc.nativeKey), false); wcall();
    };
    if (!H16_GUARD(body, "host16_write_automation_lane_lookup")) {
        state.hostFault = true; latch("w8_automation_lane_create", "read_chain_guarded_fault_during_host_call"); wdrop("host_fault");
        return autoError(f, "read_chain_guarded_fault_during_host_call");
    }
    if (!called) return autoError(f, "lane_lookup_call_gate_refused");
    const bool same = returned && returned == at.lane + awf::kLaneIface424;
    const char* why = capLane(g, sc, lAfter);
    const bool untouched = !why && laneSameContext(at, lAfter) && childrenEqual(at, lAfter) && at.lane == lAfter.lane && guardedHistory(after, g.activeRoot) && live_ui::sameHistory(h, after);
    auto& on = host16_automation_structure::session().on;
    if (same && untouched) { on.laneLookup = true; if (device) on.pluginLaneCreate = true; }
    wuse();
    fprintf(f, "\"ok\":%s,\"mutation_submitted\":false,\"identifier\":", jb(same && untouched)); js(f, relative);
    fprintf(f, ",\"lookup_returned_this_lane\":%s,\"project_unchanged\":%s,\"admitted\":%s,\"error\":", jb(same), jb(untouched), jb(same && untouched));
    js(f, !same ? "the_host_lookup_did_not_answer_this_lane" : untouched ? nullptr : why ? why : "channel_lane_scope_or_transport_changed_during_read");
    fprintf(f, ",\"host_calls_this_request\":%llu,", state.hostCalls - callsBefore); emitLevelMembers(f); fputs(",\"project_touched\":false,\"saved\":false,\"host_verified_on_build\":false}", f);
}
static void opLane(FILE* f, const char* args, LAct act) {
    if (!needLevel(f, 1)) return;
    const unsigned long long callsBefore = state.hostCalls;
    gateLogReset();
    static Registry g;
    if (act == LAct::Inspect) {   // read only: the owned receipt and every created-lane predicate against a fresh capture
        awc::Scope sc;
        if (!awc::parseScope(args, strlen(args), sc) || sc.pid != GetCurrentProcessId()) return autoError(f, "channel_lane_receipt_inspect_exact_scope_required");
        fprintf(f, "\"ok\":true,\"read_only\":true,\"settle_contract\":\"v20_structural\",\"owned_receipt\":%llu,\"owned_parameter_key\":", laneReceipt.valid ? laneReceipt.number : 0ull);
        js(f, laneReceipt.valid ? laneReceipt.scope.key : "");
        const bool same = laneReceipt.valid && awc::sameScope(sc, laneReceipt.scope);
        fprintf(f, ",\"scope_matches_owned\":%s", jb(same));
        const char* why = nullptr;
        if (same && guardedRegistry(g) && g.activeRoot == sc.root && !(why = capLane(g, sc, lFresh))) {
            const awc::CreatedCheck c = checkCreated(laneReceipt, lFresh);
            fprintf(f, ",\"lane_present\":%s,\"automation_child_count\":%zu,\"exact_created\":%s,\"settleable\":%s,\"structural_baseline\":%s", jb(lFresh.lane != 0), lFresh.count,
                    jb(laneExactCreated(laneReceipt, lFresh)), jb(awc::settleable(c)), jb(laneStructuralBaseline(laneReceipt.before, lFresh)));
            emitCheck(f, c, "inspect");
        } else if (same) { fputs(",\"capture_error\":", f); js(f, why ? why : "channel_automation_active_project_changed"); }
        fprintf(f, ",\"host_calls_this_request\":%llu,", state.hostCalls - callsBefore); emitLevelMembers(f); fputs(",\"project_touched\":false,\"host_verified_on_build\":false}", f);
        return;
    }
    if (act == LAct::Ensure) {
        awc::Scope sc;
        // A caller that holds an observation (the client's one gesture) creates the lane inside the same boundary.
        const auto served = host16_automation_structure::now();
        char scoped[512]; const char* auditTail = strstr(args, ":audit=1"); const bool audit = auditTail && !auditTail[8] && static_cast<size_t>(auditTail - args) < sizeof(scoped);
        if (audit) { memcpy(scoped, args, static_cast<size_t>(auditTail - args)); scoped[auditTail - args] = 0; args = scoped; }
        struct Probe { explicit Probe(bool on) { laneProbe = on; } ~Probe() { laneProbe = false; } } probe(audit);
        live_ui::Hold hold((served.pointRows || served.pluginLaneCreate) && !audit ? args : "");
        if (!hold.valid) return autoError(f,"automation_invalid_interaction_or_history_scope");
        if (hold.bound) args = hold.args();
        unsigned long long missing202 = 0;
        if (const char* tail202 = strstr(args, ":expected_missing_route=")) {
            int used202 = 0;
            if (audit || (!host16_automation_structure::scopedDevice202() && !au::canTryFolderDevice231(au::confirm())) ||
                static_cast<size_t>(tail202 - args) >= sizeof(scoped) ||
                sscanf_s(tail202, ":expected_missing_route=%16llx%n", &missing202, &used202) != 1 ||
                !used202 || tail202[used202] || !missing202)
                return autoError(f, "automation_invalid_missing_route");
            memcpy(scoped, args, static_cast<size_t>(tail202 - args));
            scoped[tail202 - args] = 0; args = scoped;
        }
        if (!awc::parseScope(args, strlen(args), sc) || sc.pid != GetCurrentProcessId() || pendingLane() || pendingPoints())
            return autoError(f, "channel_lane_exact_scope_and_no_pending_write_required");
        if (const char* why = scopeChecks(sc)) return autoError(f, why);
        if (devicePath(sc) && !panKey(sc) && !pluginLaneServed(sc)) return autoError(f, refused(kPluginLaneCreateRow).reason, refused(kPluginLaneCreateRow).id, refused(kPluginLaneCreateRow).liveResolver);
        if (!guardedRegistry(g)) { if (g.identityMismatch) latch("4_registry", g.error); return autoError(f, g.error ? g.error : "registry_unavailable"); }
        if (!g.activeRoot || g.activeRoot != sc.root) return autoError(f, "channel_automation_active_project_changed");
        static LaneReceipt next; next.clear(); next.scope = sc; next.root = g.activeRoot;
        const char* why = capLane(g, sc, next.before);
        if (laneLatch) latch("r18a_lane_capture", why);
        if (why) return autoError(f, why);
        if (missing202 && (next.before.lane || missing202 != awc::deviceToken202(next.before.folder201)))
            return autoError(f, "automation_lane_or_device_changed_before_create");
        if (audit) return lookupProof(f, g, sc, next.before, callsBefore);
        if (next.before.lane) {   // 15: an existing lane is answered as it is (no call, no receipt)
            const char* again = capLane(g, sc, lFresh);
            const bool stable = !again && laneSameContext(next.before, lFresh) && childrenEqual(next.before, lFresh) && next.before.lane == lFresh.lane;
            wuse();
            return emitLane(f, stable, false, false, next, stable ? &lFresh : nullptr, stable ? nullptr : "channel_lane_existing_lane_changed_during_observation", nullptr, nullptr, callsBefore);
        }
        if (devicePath(sc) && !pluginLaneServed(sc)) return autoError(f, refused(kPluginLaneCreateRow).reason, refused(kPluginLaneCreateRow).id, kLookupFirst);   // an existing pan lane was answered above
        if (!laneLevel(f, "the lane is absent; creating it needs write level 8")) return;   // R19-I
        if (const char* refusal = hostCallRefusal()) return autoError(f, refusal);
        static TransportMemory t; static History hb;
        if (!guardedTransportMemory(t, g.activeRoot)) return autoError(f, t.error ? t.error : "transport_memory_unavailable");
        if (!guardedHistory(hb, g.activeRoot)) return autoError(f, "channel_lane_uninhibited_history_and_known_Read_Write_required", hb.error);
        if (const char* busy = userBusy(&t, &hb, Take::Refuse)) return wbusy(f, busy);   // a history held open by a take: refused by capLane, as 15 (p0_channel_automation_create_native.inc:83)
        const uint64_t mix = hold.bound ? readMix() : 0;
        if (hold.bound) next.mixRead = mix != 0;
        if (!hold.before(hb)) return autoError(f,"automation_interaction_or_history_changed");
        if (!laneReceipt.before.children.room(next.before.count) || !lAfter.children.room(next.before.count + 1)) return autoError(f, awc::kNoMemory);
        next.number = ++as.receiptSerial; ++as.requestSerial;
        if (!laneJournal(next, "before_create", &next.before)) return autoError(f, "channel_lane_owned_history_and_durable_create_intent_required");
        why = capLane(g, sc, lAgain);
        if (why || !laneExactBaseline(next.before, lAgain)) return autoError(f, "channel_lane_exact_absent_baseline_changed_before_create", why);
        static char relative[sizeof(laneOwner.relative)];   // "" = the channel itself (volume / pan / mute)
        relative[0] = 0;
        if (devicePath(sc)) memcpy(relative, laneOwner.relative, sizeof(relative));
        if (devicePath(sc) && !relative[0]) return autoError(f, "plugin_lane_relative_identifier_empty");
        if (!stillBound(hold,hb) || !granted(8) || hostCallRefusal()) return autoError(f,"automation_interaction_changed_before_queue");
        laneReceipt = next; laneReceipt.valid = true;   // owned before the call (15 owned() = std::move(next))
        LaneReceipt& r = laneReceipt;
        const uintptr_t collection = lAgain.node + awf::kCollectionInNode;
        using Lookup = uintptr_t (*)(void*, const char*, int, bool);
        uintptr_t bound = 0, returned = 0; bool called = false, taken = false;
        auto body = [&] {
            NativeRegionCacheScope regions;
            const uintptr_t tl = atarget(collection, "w.alane.lookup");
            if (!tl) return;
            bound = reinterpret_cast<Lookup>(callAddress(tl))(reinterpret_cast<void*>(collection), relative, static_cast<int>(sc.nativeKey), false); wcall();   // 15 bind
            if (bound) return;
            if (r.before.folder201.slot202 >= -1) {
                if (!guardedRegistry(g) || g.activeRoot != r.root || capLane(g, sc, lFresh) ||
                    !laneExactBaseline(r.before, lFresh) ||
                    strcmp(relative, laneOwner.relative) || !granted(8) || hostCallRefusal() ||
                    atarget(collection, "w.alane.lookup") != tl) { taken = true; return; }
            }
            if (!stillBound(hold,hb)) { taken = true; return; }   // the user acted during the lookup: nothing is created
            called = true;
            returned = reinterpret_cast<Lookup>(callAddress(tl))(reinterpret_cast<void*>(collection), relative, static_cast<int>(sc.nativeKey), true); wcall();   // 15 create
        };
        if (!H16_GUARD(body, "host16_write_automation_lane_create")) {
            state.hostFault = true; latch("w8_automation_lane_create", "read_chain_guarded_fault_during_host_call"); wdrop("host_fault");
            laneJournal(r, "unverified_create", nullptr);
            return emitLane(f, false, true, false, r, nullptr, "read_chain_guarded_fault_during_host_call", nullptr, nullptr, callsBefore);
        }
        if (!called) {   // nothing created: the receipt is released (no mutation)
            const char* e = bound ? "channel_lane_lookup_found_a_lane_the_memory_walk_did_not" : taken ? "automation_interaction_changed_before_create" : "lane_lookup_call_gate_refused";
            if (bound) latch("w8_automation_lane_create", e);
            laneJournal(r, "create_not_called", nullptr); laneReceipt.clear();
            return autoError(f, e);
        }
        uintptr_t vt = 0;
        r.created = returned && rdv(returned, vt) && vt == state.base + kLaneIface424VtRva ? returned - awf::kLaneIface424 : 0;   // MAutomationTrackEvent@424 (kClassRows)
        const char* awhy = capLane(g, sc, lAfter);
        const bool observed = !awhy;
        awc::CreatedCheck check;
        if (observed) check = checkCreated(r, lAfter);
        const bool exact = observed && laneExactCreated(r, lAfter);
        const bool display = observed && !exact && awc::displayOnly(check);
        const bool effect = (exact || display) && stillBound(hold,hb);   // creation is history-silent
        const bool logged = laneJournal(r, effect ? (exact ? "after_create" : "after_create_display_only") : "unverified_create", observed ? &lAfter : nullptr);
        ++ws.editsSubmitted; wuse();
        return emitLane(f, effect && logged, true, false, r, observed ? &lAfter : nullptr, effect && logged ? nullptr : "channel_lane_create_requires_receipt_recovery_no_replay",
                        observed ? &check : nullptr, exact ? "exact" : display ? "display_only" : "unverified", callsBefore);
    }
    // Retain / Undo / Reconcile on the owned receipt
    awc::Scope sc; uint64_t number = 0;
    if (!awc::parseReceipt(args, sc, number) || !laneReceipt.valid || number != laneReceipt.number || !awc::sameScope(sc, laneReceipt.scope) ||
        sc.pid != GetCurrentProcessId() || laneReceipt.removing) return autoError(f, "channel_lane_exact_process_project_channel_and_receipt_required");
    LaneReceipt& r = laneReceipt;
    if (!guardedRegistry(g) || g.activeRoot != r.root || g.activeRoot != sc.root) return autoError(f, "channel_lane_exact_process_project_channel_and_receipt_required", "project_changed");
    const char* w1 = capLane(g, sc, lBefore);
    const char* w2 = w1 ? w1 : capLane(g, sc, lFresh);
    const bool ready = !w1 && !w2 && laneSameContext(lBefore, lFresh) && childrenEqual(lBefore, lFresh) && lBefore.lane == lFresh.lane;
    if (!ready) return emitLane(f, false, false, false, r, nullptr, "channel_lane_receipt_readback_incomplete", nullptr, nullptr, callsBefore);
    const awc::CreatedCheck check = checkCreated(r, lFresh);
    if (act == LAct::Retain || act == LAct::Reconcile) {
        const bool exact = act == LAct::Retain ? laneExactCreated(r, lFresh) : laneExactBaseline(r.before, lFresh);
        const bool relaxed = !exact && (act == LAct::Retain ? awc::settleable(check) : laneStructuralBaseline(r.before, lFresh));
        const bool settled = exact || relaxed;
        const char* stage = act == LAct::Retain ? (exact ? "retain" : "retain_settled_with_differences") : (exact ? "reconcile" : "reconcile_settled_with_differences");
        const bool verified = settled && laneJournal(r, stage, &lFresh);
        wuse();
        emitLane(f, verified, false, verified, r, &lFresh, verified ? nullptr : "channel_lane_receipt_state_or_journal_unconfirmed", &check,
                 exact ? "exact" : relaxed ? "settled_with_differences" : "unverified", callsBefore);
        if (verified) laneReceipt.clear();
        return;
    }
    // Undo: the 15 compensating remove of our own empty lane; a lane Cubase is displaying is never removed (retain settles it)
    if (!laneLevel(f, "removing the created lane needs write level 8")) return;   // R19-I
    if (const char* refusal = hostCallRefusal()) return autoError(f, refusal);
    // 15 undoes nothing here either: a creation is no history entry, its client retains the empty lane, and undo_channel_automation_lane is only the
    // repair of a creation that could not be verified (p0_channel_automation_create_native.inc:294-345, adapters/automation_ops.py ensure, retain).
    if ((laneExactCreated(r, lFresh) || awc::removable(check)) && !host16::fixed::usable(*host16::fixed::find(host16::fixed::kRows, "fx.lane.remove")))
        return emitLane(f, false, false, false, r, &lFresh, "lane_remove_fixed_target_gate_refused", &check, "unverified", callsBefore);
    if (r.removalAttempted || !(laneExactCreated(r, lFresh) || awc::removable(check)) || !laneJournal(r, "before_compensating_remove", &lFresh))
        return emitLane(f, false, false, false, r, &lFresh, check.laneDisplayed && awc::settleable(check) ? "channel_lane_displayed_retain_settles_it"
                                                                                                           : "channel_lane_undo_requires_exact_empty_leaf_and_original_history",
                        &check, "unverified", callsBefore);
    r.removalAttempted = r.removing = true;
    using Remove = bool (*)(void*, void*);
    bool invoked = false, gated = false;
    auto body = [&] {
        NativeRegionCacheScope regions;
        const uintptr_t tr = ftarget("fx.lane.remove");
        if (!tr) return;
        gated = true;
        invoked = reinterpret_cast<Remove>(callAddress(tr))(reinterpret_cast<void*>(lFresh.lane), reinterpret_cast<void*>(lFresh.node)); wcall();
    };
    const bool guarded = H16_GUARD(body, "host16_write_automation_lane_remove");
    r.removing = false;
    if (!guarded) { state.hostFault = true; latch("w8_automation_lane_create", "read_chain_guarded_fault_during_host_call"); wdrop("host_fault"); }
    if (guarded && !gated) { r.removalAttempted = false; return autoError(f, "lane_remove_fixed_target_gate_refused"); }   // nothing called: may be retried
    const char* awhy = capLane(g, sc, lAfter);
    const bool restored = invoked && !awhy && (laneExactBaseline(r.before, lAfter) || laneStructuralBaseline(r.before, lAfter));
    const bool logged = laneJournal(r, restored ? "after_compensating_remove" : "unverified_remove", awhy ? nullptr : &lAfter);
    wuse();
    emitLane(f, restored && logged, true, restored && logged, r, awhy ? nullptr : &lAfter, restored && logged ? nullptr : "channel_lane_compensation_requires_reconcile_no_replay",
             nullptr, nullptr, callsBefore);
    if (restored && logged) laneReceipt.clear();
}

// ══ pass 3, A3: curve shape (15 p0_channel_automation_curve_native.inc NativeCurveCommand, copied) ══
// The detached curve from the factory (+ the bezier setter on that new object only), operator new(0x48), the
// MChangeCurveCommand ctor (point, point+0x40, recipient, &curve) and the aggregate enqueue; then the point writer's precommit /
// ONE Submit / owned / readback / receipt. Recipient: 15 took lane slot 70 and required it to equal [lane+0x58]; 16 reads
// [lane+0x58] (plain field, the value the 16 host's own curve edit passes) and keeps 15's refusal of lane flag 0x80000.
static awc::CurveReq creq;
static awc::CurveVts curveVts() {
    awc::CurveVts v; v.simple = state.base + 0x44694d0; v.bezier = state.base + 0x41d5750;
    for (const auto& r : ap::kClassRows) { if (!strcmp(r.rtti, ap::kLinearOpClass)) v.linearOp = state.base + r.vtRva; if (!strcmp(r.rtti, ap::kStepOpClass)) v.stepOp = state.base + r.vtRva; }
    return v;
}
static bool imageReadOnly(uintptr_t a) { return rc::imageClass(state.report.image, a) == rc::AddressClass::ImageReadOnly; }
static bool imageCode(uintptr_t a) { return rc::imageClass(state.report.image, a) == rc::AddressClass::ImageCode; }
static uintptr_t notificationOwner(uintptr_t lanePrimary) {   // 15 notificationOwner without the slot-70 call
    uint32_t flags = 0; uintptr_t attached = 0, table = 0, willChange = 0, didChange = 0, vt = 0;
    if (!lanePrimary || !rdv(lanePrimary, vt) || vt != state.base + kLanePrimaryVtRva || !rdv(lanePrimary + aoff::kLaneFlags, flags) || (flags & awf::kAltContainerFlag) ||
        !rdv(lanePrimary + awf::kLaneRecipient, attached) || !attached || !rdv(attached, table) || !imageReadOnly(table) ||
        !rdv(table + 0xf8, willChange) || !rdv(table + 0x50, didChange) || !imageCode(willChange) || !imageCode(didChange)) return 0;
    return attached;
}
struct CurveRun { uintptr_t command = 0, point = 0, owner = 0, curve = 0; bool planned = false, queued = false; const char* why = nullptr; unsigned calls = 0; };
static CurveRun cr3;
static bool commandIdentity(uintptr_t cmd, uintptr_t point, uintptr_t owner, uintptr_t curve) {
    uintptr_t a = 0, b = 0, p = 0, s = 0, o = 0, c = 0, x = 0, u = 0;
    return rdv(cmd, a) && a == state.base + awf::kCurveCmdVtRva && rdv(cmd + 0x10, b) && b == state.base + awf::kCurveCmdIfaceVtRva &&
           rdv(state.base + awf::kCurveCmdVtRva + 8 * 25, x) && x == state.base + awf::kCurveCmdExecuteRva &&
           rdv(state.base + awf::kCurveCmdVtRva + 8 * 26, u) && u == state.base + awf::kCurveCmdUndoRva &&
           rdv(cmd + awf::kCmdPoint, p) && p == point && rdv(cmd + awf::kCmdShapeIface, s) && s == point + aoff::kPointShapeIface &&
           rdv(cmd + awf::kCmdRecipient, o) && o == owner && rdv(cmd + awf::kCmdCurve, c) && c == curve;
}
// 15 queueFrame on the 16 aggregate: mode 0; no macro before; after the enqueue a macro exists (its inner layout is not pinned on 16)
static bool queueFrame(uintptr_t agg, bool queued) {
    int32_t mode = -1; uintptr_t macro = 0;
    if (!rdv(agg + wf::kAggMode, mode) || mode || !rdv(agg + wf::kAggMacro, macro)) return false;
    return queued ? macro != 0 : macro == 0;
}
// P215. MMacroCommand and its CmDLinkedList are already qualified by the Part adapter.
static bool curveList215(uintptr_t agg, uintptr_t& macro, int32_t& count, uintptr_t command = 0) {
    namespace sm = host16_part_stretch;
    uintptr_t a = 0, b = 0, listVt = 0, first = 0, last = 0, item = 0;
    count = 0;
    uint32_t refs = 0;
    if (!modeIsZero(agg) || !rdv(agg + wf::kAggMacro, macro) ||
        !rdv(agg - wf::kAggPrimaryInIface + wf::kRefCountInPrimary, refs) || refs != 1) return false;
    if (!macro) return !command;
    const uintptr_t list = macro + sm::kMacroList;
    if (!rdv(macro,a) || a != state.base + sm::kMacroVt ||
        !rdv(macro+0x10,b) || b != state.base + sm::kMacroVt16 ||
        !rdv(list,listVt) || listVt != state.base + sm::kMacroListVt ||
        !rdv(list + sm::kListCount,count) || count < 0 ||
        !rdv(list + sm::kListHead,first) || !rdv(list + sm::kListTail,last)) return false;
    if (!count) return !command && !first && !last;
    return first && last && (!command ||
        (rdv(last + sm::kNodeItem,item) && item == command) ||
        (rdv(first + sm::kNodeItem,item) && item == command));
}
static bool shapeTargetsStillBound216(uintptr_t agg) {
    NativeRegionCacheScope regions;
    uintptr_t macro = 0; int32_t count = 0;
    if (!curveList215(agg, macro, count) || !macro || macro != st.curveMacro ||
        count < 0 || size_t(count) < st.shapes) return false;
    for (size_t i = 0; i < st.shapes; ++i) {
        const auto& row = shapeTargets216.at[i];
        if (!commandIdentity(row.cmd, row.point, st.curveOwner, row.curve)) return false;
    }
    return true;
}
static void releaseCurve(uintptr_t raw, bool bezier) {
    const uintptr_t t = atarget(raw, bezier ? "w.curve.bezierRelease" : "w.curve.simpleRelease");
    if (t) { reinterpret_cast<ReleaseFn>(callAddress(t))(reinterpret_cast<void*>(raw)); wcall(); ++cr3.calls; }
    else {
        // The detached curve no longer has a recognized release target. It is no longer our verified class.
        keptObject("w6_automation_curve", "detached_curve_release_gate_refused");
        if (!cr3.why) cr3.why = "channel_automation_curve_identity_lost_at_handoff";
    }
}
static void stageCurve(const Objects& o, uintptr_t generic, uintptr_t lanePrimary, const awc::CurveReq& q, awc::Row& next, bool partOfBatch = false) {
    const awc::CurveVts v = curveVts();
    uintptr_t macro215 = 0;
    int32_t initial215 = 0, again215 = 0;
    if (partOfBatch ? !curveList215(o.agg, macro215, initial215) : !queueFrame(o.agg, false)) { cr3.why = "channel_automation_curve_exact_point_or_private_edit_required"; return; }
    if (awc::observedKind(next, v) < 0) { cr3.why = "channel_automation_curve_reversible_original_shape_required"; return; }
    if (awc::matchesShape(next, q, v)) { cr3.planned = true; return; }
    const uintptr_t point = generic - aoff::kGeneric;
    uintptr_t sv = 0, s3 = 0, s4 = 0;
    if (!rdv(point + aoff::kPointShapeIface, sv) || sv != state.base + awf::kPointShapeVtRva || !rdv(sv + 0x18, s3) || s3 != state.base + awf::kPointShapeSlot3 ||
        !rdv(sv + 0x20, s4) || s4 != state.base + awf::kPointShapeSlot4 || !(cr3.owner = notificationOwner(lanePrimary))) {
        cr3.why = "channel_automation_curve_notify_owner_or_float_curve_role_unqualified"; return;
    }
    const uintptr_t tMake = ftarget("fx.curve.factory"), tSet = ftarget("fx.curve.bezierSet"), tNew = ftarget("fx.curve.alloc"), tCtor = ftarget("fx.curve.ctor"),
                    tQueue = ftarget("fx.curve.enqueue");
    if (!tMake || !tSet || !tNew || !tCtor || !tQueue) { cr3.why = "curve_fixed_target_gate_refused"; return; }
    using Make = uintptr_t* (*)(uintptr_t*, int);
    uintptr_t raw = 0;
    const uintptr_t* slotOut = reinterpret_cast<Make>(callAddress(tMake))(&raw, static_cast<int>(q.shape)); wcall(); ++cr3.calls;
    const bool bezier = q.shape == awc::Shape::Bezier;
    if (slotOut != &raw || !raw || !agate(raw, bezier ? "w.curve.bezierRelease" : "w.curve.simpleRelease", true)) {
        cr3.why = "channel_automation_curve_factory_type_unverified"; if (raw) keptObject("w6_automation_curve", cr3.why); return;
    }
    if (bezier) { reinterpret_cast<void (*)(void*, const float*)>(callAddress(tSet))(reinterpret_cast<void*>(raw), q.xyw); wcall(); ++cr3.calls; }
    static awc::Row detached; detached = next; uintptr_t interp = 0;   // the detached curve read back (15 ccReadCurveShape)
    detached.shape = au::curveKind(raw, detached.shapeVt); detached.interpVt = 0;
    if (!detached.shape || !rdv(raw + aoff::kCurveInterp, interp) || (interp && !au::interpolator(interp, detached.interpVt)) ||
        (detached.shape == 2 && (!rdv(raw + aoff::kBezierX, detached.xyw[0]) || !rdv(raw + aoff::kBezierY, detached.xyw[1]) || !rdv(raw + aoff::kBezierW, detached.xyw[2])))) {
        cr3.why = "channel_automation_curve_detached_readback_unavailable"; releaseCurve(raw, bezier); return;
    }
    if (detached.shape == 1) memset(detached.xyw, 0, sizeof(detached.xyw));
    if (!awc::matchesShape(detached, q, v)) { cr3.why = "channel_automation_curve_factory_effect_unverified"; releaseCurve(raw, bezier); return; }
    next.shape = detached.shape; next.shapeVt = detached.shapeVt; next.interpVt = detached.interpVt; memcpy(next.xyw, detached.xyw, sizeof(next.xyw));
    uintptr_t still215 = 0;
    if (notificationOwner(lanePrimary) != cr3.owner || !queueFrame(o.agg, macro215 != 0) ||
        (partOfBatch && (!curveList215(o.agg, still215, again215) || initial215 != again215 || macro215 != still215)) ||
        (partOfBatch && st.curveOwner && st.curveOwner != cr3.owner)) { cr3.why = "channel_automation_curve_stale_before_queue"; releaseCurve(raw, bezier); return; }
    using Allocate = void* (*)(size_t);
    using Construct = void* (*)(void*, void*, void*, void*, const uintptr_t*);
    using Enqueue = void (*)(void*, void*);
    void* memory = reinterpret_cast<Allocate>(callAddress(tNew))(awf::kCurveCmdSize); wcall(); ++cr3.calls;
    if (!memory) { cr3.why = "channel_automation_curve_command_allocation_failed"; releaseCurve(raw, bezier); return; }
    void* const shapeIface = reinterpret_cast<void*>(point + aoff::kPointShapeIface);
    void* command = reinterpret_cast<Construct>(callAddress(tCtor))(memory, reinterpret_cast<void*>(point), shapeIface, reinterpret_cast<void*>(cr3.owner), &raw); wcall(); ++cr3.calls;
    if (command != memory || !commandIdentity(uintptr_t(command), point, cr3.owner, raw)) {
        cr3.why = "channel_automation_curve_command_identity_changed"; keptObject("w6_automation_curve", cr3.why); return;   // not released: its identity is unproven
    }
    reinterpret_cast<Enqueue>(callAddress(tQueue))(reinterpret_cast<void*>(o.agg - 0x10), command); wcall(); ++cr3.calls;   // the aggregate primary (15 edit - 0x10)
    releaseCurve(raw, bezier);   // the command holds its own reference (ctor addRef); ours goes (15 Ref curve(raw))
    cr3.command = uintptr_t(command); cr3.curve = raw; cr3.point = point; cr3.queued = true;
    cr3.planned = partOfBatch ?
        (curveList215(o.agg, still215, again215, cr3.command) && (!macro215 || still215 == macro215) &&
         again215 > 0 && again215 - 1 == initial215) : queueFrame(o.agg, true);
    if (partOfBatch && cr3.planned) {
        if (st.curveMacro && st.curveMacro != still215) cr3.planned = false;
        else st.curveMacro = still215;
    }
    if (!cr3.planned && !cr3.why) cr3.why = "channel_automation_curve_native_macro_rejected";
}
static bool stagePointCurve(const Objects& o, uintptr_t generic, uintptr_t lane, const awc::Spec& e, awc::Row& row) {
    awc::CurveReq q;
    q.shape = static_cast<awc::Shape>(e.curve);
    memcpy(q.xyw, e.xyw, sizeof(q.xyw));
    rc::resetInPlace(cr3);
    stageCurve(o, generic, lane, q, row, true);
    st.calls += cr3.calls;
    if (!cr3.planned || cr3.why) {
        st.why = cr3.why ? cr3.why : "channel_automation_curve_native_macro_rejected";
        return false;
    }
    if (cr3.queued) {
        st.curveOwner = cr3.owner;
        shapeTargets216.at[st.shapes++] = {cr3.command, cr3.point, cr3.curve};
    }
    return true;
}
static void opCurve(FILE* f, const char* args) {
    valueView = View::None;
    if (!needLevel(f, 6)) return;
    // Not served: the suffix stays an unknown field of the 15 curve wire and the request is refused as before.
    live_ui::Hold hold(host16_automation_structure::now().curves ? args : "");
    if (!hold.valid) return autoError(f,"automation_invalid_interaction_or_history_scope");
    if (hold.bound) args = hold.args();
    awc::CurveReq& q = creq;
    if (!awc::parseCurve(args, q)) return autoError(f, "channel_automation_curve_invalid_exact_scope_or_shape");
    if (const char* why = scopeChecks(q.scope)) return autoError(f, why);
    if (hold.bound && q.scope.kind==awc::Key::Native && !q.scope.plugin.named())
        return autoError(f,"automation_cooperative_plugin_requires_exact_instance");
    if (pendingPoints() || pendingLane() || as.receiptSerial == ~0ull) return autoError(f, "channel_automation_curve_pinned_engine_and_unencumbered_scope_required");
    if (const char* refusal = hostCallRefusal()) return autoError(f, refusal);
    gateLogReset();
    const unsigned long long callsBefore = state.hostCalls;
    static Registry g, g2; static TransportMemory t; static History h0, hp, h1;
    if (!guardedRegistry(g)) { if (g.identityMismatch) latch("4_registry", g.error); return autoError(f, g.error ? g.error : "registry_unavailable"); }
    if (!g.activeRoot || g.activeRoot != q.scope.root) return autoError(f, "channel_automation_active_project_changed");
    if (!guardedTransportMemory(t, g.activeRoot)) return autoError(f, t.error ? t.error : "transport_memory_unavailable");
    if (!guardedHistory(h0, g.activeRoot)) return h0.error && !strcmp(h0.error, "history_changed_during_read") ? wbusy(f, h0.error) : autoError(f, "channel_automation_idle_verified_history_required", h0.error);
    if (const char* busy = userBusy(&t, &h0, Take::Serve)) return wbusy(f, busy);
    const bool inTake = takeHolds(t, h0);
    readSeconds(g.activeRoot);
    if (!hold.before(h0) || (hold.bound && h0.poolBit<0)) return autoError(f,"automation_interaction_or_history_changed");
    const uint64_t mix = hold.bound ? readMix() : 0;
    const char* why = capture(g, q.scope, fBefore);
    if (laneLatch) latch("r18a_automation_capture", why);
    if (why) return autoError(f, why);
    if (fBefore.lane != q.lane || fBefore.owner != q.owner || awc::token(fBefore) != q.frame) return autoError(f, "channel_automation_target_or_point_frame_changed");
    if (!canonical.room(1) || !fQueued.rows.room(fBefore.count) || !fExpected.rows.room(fBefore.count) || !fAfter.rows.room(fBefore.count) ||
        !rBefore.rows.room(fBefore.count) || !rAfter.rows.room(fBefore.count)) return autoError(f, awc::kNoMemory);
    const int at = awc::rowIndex(fBefore, q.point);
    if (at < 0) return autoError(f, "channel_automation_curve_exact_point_or_private_edit_required");
    const ap::Confirm c = au::confirm();
    if (!c.propertyStore || fBefore.rows[at].store) return autoError(f, "channel_automation_unqualified_point_properties");
    if (hold.bound && (!stillBound(hold,h0) || !granted(6) || hostCallRefusal()))
        return autoError(f,"automation_interaction_changed_before_acquisition");
    static Objects o; acquireObjects(o, g.activeRoot, laneInfo.lane + aoff::kGeneric);
    if (o.why) return autoError(f, o.why, nullptr, o.resolver, state.hostCalls-callsBefore, &o);
    const unsigned long long serial = ++as.receiptSerial;
    wchar_t label[96] = {}; awc::label(label, 96, GetCurrentProcessId(), ++as.requestSerial, serial);
    rc::resetInPlace(st); rc::resetInPlace(cr3);
    canonical[0] = fBefore.rows[at];
    const uintptr_t lanePrimary = laneInfo.lane;
    auto bodyA = [&] {
        NativeRegionCacheScope regions;
        if (hold.bound && (!stillBound(hold,h0) || !granted(6) || hostCallRefusal() ||
            capture(g,q.scope,fQueued) || !awc::frameEqual(fBefore,fQueued) || !hold.after(g.activeRoot))) {
            cr3.why="automation_interaction_changed_before_queue"; return;
        }
        const uintptr_t tMode = wtarget(o.agg, "w.agg.setMode");
        if (!tMode) { cr3.why = "edit_aggregate_call_gate_refused"; return; }
        wcall(); ++st.calls; st.modeResult = reinterpret_cast<ModeFn>(callAddress(tMode))(reinterpret_cast<void*>(o.agg), 0);
        if (st.modeResult != 0 || !modeIsZero(o.agg)) { cr3.why = "channel_automation_mode_zero_aggregate_required"; return; }
        stageCurve(o, q.point, lanePrimary, q, canonical[0]);
    };
    const bool guardA = H16_GUARD(bodyA, "host16_write_automation_curve_stage");
    bool precommit = false, noop = false;
    if (guardA && cr3.planned && !cr3.why) {
        const bool hOk = beforeEditSubmit(6, t, h0, hp, Take::Serve);
        const char* qwhy = hOk ? capture(g, q.scope, fQueued) : "automation_precommit_changed";
        fExpected = fBefore; fExpected.rows[at] = canonical[0];
        precommit = hOk && (inTake || !hp.busy) && hp.top.entry == h0.top.entry && hp.top.node == h0.top.node && !qwhy && awc::frameEqual(fBefore, fQueued) && awc::token(fQueued) == q.frame &&
                    queueFrame(o.agg, cr3.command != 0) && notificationOwner(lanePrimary) == (cr3.command ? cr3.owner : notificationOwner(lanePrimary)) &&
                    (!cr3.command || commandIdentity(cr3.command, cr3.point, cr3.owner, cr3.curve));
        noop = precommit && !cr3.command;
        if (!precommit && !cr3.why) cr3.why = "automation_precommit_changed";
    }
    auto bodyB = [&] { NativeRegionCacheScope regions; submitOrRelease(o, precommit && !noop, label, g.activeRoot, &hold, &h0, 6); };
    const bool guardB = guardA ? H16_GUARD(bodyB, "host16_write_automation_curve_submit") : false;
    if (!guardA || !guardB) return interruptedEdit(f,o,"read_chain_guarded_fault_during_host_call",q.scope,h0,6,label,serial,callsBefore);
    keptBeside(o);
    const awc::CurveVts v = curveVts();
    auto head = [&](bool ok, bool submitted, bool owned, bool readback, bool effect, unsigned long long rc, const awc::Frame& observed) {
        const int row = readback ? awc::rowIndex(observed, q.point) : -1;
        const int kind = row >= 0 && readback && observed.complete ? awc::observedKind(observed.rows[row], v) : -1;
        fprintf(f, "\"ok\":%s,\"parameter_key\":\"%s\",\"point_id\":\"%llx\",\"no_op\":%s,\"native_command_queued\":%s,\"mutation_submitted\":%s,\"effect_verified\":%s,"
                   "\"independent_readback\":%s,\"native_history_owned\":%s,\"receipt\":%llu,\"shape_kind\":",
                jb(ok), q.scope.key, static_cast<unsigned long long>(q.point), jb(noop), jb(cr3.planned && cr3.command), jb(submitted), jb(effect), jb(readback), jb(owned), rc);
        js(f, kind < 0 ? nullptr : awc::shapeName(static_cast<awc::Shape>(kind)));
        fputs(",\"shape_xyw\":", f);
        if (kind == static_cast<int>(awc::Shape::Bezier)) { const auto& x = observed.rows[row].xyw; fprintf(f, "[%.9g,%.9g,%.9g]", double(x[0]), double(x[1]), double(x[2])); } else fputs("null", f);
        fputs(",\"before\":", f); emitFrame(f, fBefore);
    };
    if (!st.submitted) {
        wuse();
        head(noop, false, false, noop, noop, 0, fBefore);
        fputs(",\"after\":", f); emitFrame(f, fBefore); fputs(",\"error\":", f); js(f, noop ? nullptr : st.why ? st.why : cr3.why ? cr3.why : o.lost);
        fprintf(f, ",\"aggregate_released\":%s,\"nothing_reached_the_history\":true,\"gate\":", jb(st.released)); emitGateLog(f, true); emitRefs(f,o);
        if (noop) emitMeter309(f);
        tail16(f, callsBefore); fputs(",\"project_touched\":false,\"saved\":false,\"host_verified_on_build\":false}", f); return;
    }
    rc::resetInPlace(h1); fAfter.complete = false; fAfter.count = 0;
    const bool same = guardedRegistry(g2) && g2.activeRoot == g.activeRoot && granted(6);
    if (!same) rc::resetInPlace(laneInfo);
    const bool hOk = same && readSubmittedHistory(6, t, h0, h1, Take::Serve);
    const bool interaction = !hold.bound || (hOk && h0.savedTop==h1.savedTop && h0.poolBit==h1.poolBit &&
        h1.modified==1 && stillBound(hold,h1) && granted(6));
    const bool owned = hOk && interaction && oneNewStep(h0, h1) && fullLabel(h1.top) && sameLabel(h1.top, label);
    const char* awhy = same ? capture(g2, q.scope, fAfter) : "channel_automation_active_project_changed";
    const bool readback = !awhy;
    const int ra = readback ? awc::rowIndex(fAfter, q.point) : -1;
    const bool effect = readback && ra >= 0 && awc::matchesShape(fAfter.rows[ra], q, v) && awc::frameEqual(fExpected, fAfter);
    rc::resetInPlace(receipt16);   // the point writer's receipt (15 curveReceipt = PointWriter::storeReceipt)
    receipt16.valid = true; receipt16.serial = serial; receipt16.scope = q.scope; receipt16.root = g.activeRoot; receipt16.prior = h0.top.entry; receipt16.priorNode = h0.top.node;
    receipt16.history = h0.history; receipt16.impl = h0.impl; receipt16.forms = host16_automation_structure::kCurved;
    bindReceipt(hold,h0,h1,owned,interaction,mix);
    const TakeEnd ended = takeEnd(inTake, owned, readback, effect); const bool keeps = ended == TakeEnd::None || ended == TakeEnd::Unknown;
    fold16::confirmSubmit222(h0,h1,label,owned && effect && !inTake && ended==TakeEnd::None);
    if (owned && effect) noteOwned(h1);   // An unverified effect remains accessible by its scoped receipt only.
    receipt16.entry = owned ? h1.top.entry : 0; receipt16.node = owned ? h1.top.node : 0; wcscpy_s(receipt16.label, label);
    receipt16.unowned = !owned; receipt16.verified = owned && effect; receipt16.afterComplete = owned && readback;
    rBefore = fBefore; if (readback) rAfter = fAfter; else rAfter.complete = false;
    const char* error = ended != TakeEnd::None ? takeError(ended) : !interaction ? "automation_interaction_changed_after_submit" : !owned ? "automation_submit_history_ownership_unverified" : !effect ? "automation_failed_effect_recovery_preserved" : nullptr;
    if (!keeps) clearReceipt();
    wuse();
    head(!error, true, owned, readback, effect, keeps ? serial : 0, fAfter);
    fprintf(f,",\"aggregate_released\":%s",jb(st.released)); emitRefs(f,o);
    fputs(",\"after\":", f); if (readback) emitFrame(f, fAfter); else fputs("null", f); fputs(",\"error\":", f); js(f, error); emitTake(f, ended);
    fputs(",\"label\":", f); jw(f, label);
    fputs(",\"history_before\":", f); emitHistory(f, h0); fputs(",\"history_after\":", f); emitHistory(f, h1);
    if (!keeps || (hold.bound && !receipt16.verified)) fputs(",\"undo\":null", f);
    else {
    fprintf(f, ",\"undo\":\"undo_channel_automation_curve:expected_pid=%u:expected_root=%llx:track_id=%llx:parameter_key=%s", q.scope.pid, q.scope.root, q.scope.track, q.scope.key);
    host16_plugin_scope::emitOwner(f, q.scope.plugin);
    fprintf(f, ":receipt=%llu",serial);
    if (hold.bound)
        fprintf(f,":expected_history=%016llx:expected_project_hwnd=%llx:expected_observation=%llu",
                receipt16.boundary,static_cast<unsigned long long>(hold.window),receipt16.observation);
    fputc('"', f);
    }
    if (hold.bound)
        fprintf(f,",\"modified_before\":%s,\"modified_after\":%s,\"interaction_bound\":true,\"mix_history_read\":%s,\"interaction_preserved\":%s,\"retry_automatically\":false,\"result_unknown\":%s",
                h0.modified < 0 ? "null" : jb(h0.modified != 0), !hOk || h1.modified < 0 ? "null" : jb(h1.modified != 0), jb(mix != 0), jb(interaction), jb(!interaction || !owned || !readback));
    if (!error && readback && effect) emitMeter309(f);
    if (!error && readback && effect) emitEditedView309(f, g2.activeRoot);
    tail16(f, callsBefore); fputs(",\"project_touched\":true,\"saved\":false,\"host_verified_on_build\":false}", f);
}
// undo / retain / reconcile_channel_automation_curve: 15 checks the receipt number + scope, then runs the point writer's receipt ops
static void opCurveReceipt(FILE* f, const char* args, RAct act) {
    awc::Scope sc; uint64_t number = 0;
    std::string plain;   // the interaction suffix is checked by opReceipt; this pre-check reads the 15 fields in front of it
    if (const char* tail = host16_automation_structure::now().curves && args ? strstr(args, ":expected_history=") : nullptr) plain.assign(args, tail);
    if (!awc::parseReceipt(plain.empty() ? args : plain.c_str(), sc, number) || !receipt16.valid || receipt16.serial != number || !awc::sameScope(sc, receipt16.scope) || sc.pid != GetCurrentProcessId())
        return autoError(f, "channel_automation_curve_exact_process_project_channel_lane_receipt_required");
    opReceipt(f, args, act);
}

// ── the 15 automation write ops that stay refused on 16 (named, with the observation that resolves each) ──
struct RefusedOp { const char* op; const char* refusedId; };
static constexpr RefusedOp kRefusedOps[] = {
// pass 3: curve (A3) and lane create (A4) are wired; the plug-in curve op needs the binding selector, the two legacy lane wires
// the 15 mixer handle / plug-in identifier
    {"edit_plugin_automation_curve", "automation.pluginBindingSelector(inspect_mixer_automation_parameter_bindings wire)"},
    {"create_owned_plugin_automation_lane", "automation.legacyLaneWires(ensure_channel_volume / create_owned_plugin wires)"},
    {"ensure_channel_volume_automation_lane", "automation.legacyLaneWires(ensure_channel_volume / create_owned_plugin wires)"},
// pass 2: the 15 plugin point ops address a lane through the mixer binding selector (not in this piece on 16); the same
// lanes are served by the channel point ops with parameter_key=native_<ParamID+0x1069>
    {"preview_plugin_automation_points", "automation.pluginBindingSelector(inspect_mixer_automation_parameter_bindings wire)"},
    {"edit_plugin_automation_points", "automation.pluginBindingSelector(inspect_mixer_automation_parameter_bindings wire)"},
    {"inspect_plugin_automation_lanes", "automation.pluginBindingSelector(inspect_mixer_automation_parameter_bindings wire)"},
    {"inspect_existing_automation_points", "automation.editAggregate(broker editAggregateID)"}, {"inspect_existing_automation_points_batch", "automation.editAggregate(broker editAggregateID)"},
    {"edit_existing_automation_points", "automation.editAggregate(broker editAggregateID)"},
};
// pass 2: the 15 legacy receipt ops (automation_exact_point_writer.inc automationPointReceiptWire): <pid>;<serial>. They act on
// the legacy (edit_existing) receipt, which 16 never creates (edit_existing is refused above), and refuse the channel
// writer's receipt by 15's own name; so each answers exactly 15's reply for "no such legacy receipt". No level, no host call.
enum class Legacy { Undo, Redo, Retain, Reconcile };
static void opLegacyReceipt(FILE* f, const char* args, Legacy act) {
    const char* semi = args ? strchr(args, ';') : nullptr;
    uint64_t pid = 0, serial = 0;
    if (!semi || strchr(semi + 1, ';') || !awc::unsignedToken(args, static_cast<size_t>(semi - args), 10, UINT32_MAX, pid) || !pid ||
        !awc::unsignedToken(semi + 1, strlen(semi + 1), 10, UINT64_MAX, serial) || !serial) return autoError(f, "automation_receipt_wire_invalid");
    if (receipt16.valid && receipt16.serial == serial) return autoError(f, "channel_automation_exact_Pid_root_track_and_parameter_receipt_wire_required");
    (void)pid;   // 15 checks the pid together with the (absent) legacy receipt: the same name either way
    autoError(f, act == Legacy::Undo ? "automation_current_pid_and_receipt_required" : act == Legacy::Redo ? "automation_verified_owned_undone_receipt_required"
                 : act == Legacy::Retain ? "automation_verified_current_receipt_required" : "automation_current_receipt_required");
}
static void opRefused(FILE* f, const char* op, const RefusedOp& x) {
    const awp::Refused& r = refused(x.refusedId);
    const bool legacy = strstr(op, "existing_automation_points") != nullptr;
    autoError(f, legacy ? "existing_automation_points_wire_names_the_15_owner_object_use_the_channel_point_ops_on_16" : r.reason, legacy ? nullptr : r.id,   // R19-I: the legacy wires wait for nothing
              legacy ? "none needed: inspect_channel_automation_lane and edit_channel_automation_points serve the same lanes" : r.liveResolver);
}
}  // namespace aw

// ── ladder hooks (declared at the top of host16_write.inc) ──
static void autoForget() { aw::as.stepPreview = aw::as.stepUndo = false; }
// W6 and W7 ask for a passed preview. 15 creates a lane without any earlier edit (prepare_multi_bridge.py:2363, p0_channel_automation_create_native.inc:
// 294-345), and a missing lane has nothing to preview: W8 stands on W4 and the history read only (host16_rungs.hpp).
static bool autoProof(unsigned wanted) { return wanted == 6 ? aw::as.stepPreview : aw::as.stepUndo; }
// inspect_write_call_targets: the automation rows (report only, never called); stage 6 / 7 need W3's aggregate rows and W2's commands
static void autoWriteReport(FILE* f, bool* stageOk) {
    namespace awp = host16::automation_write_profile;
    bool mine = state.report.passed;
    fputs("],\"automation_targets\":[", f);
    for (size_t i = 0; i < awp::kAutoWriteTargetCount; ++i) {
        const auto& e = awp::kAutoWriteTargets[i];
        cg::GateResult r;
        auto body = [&] { NativeRegionCacheScope regions; r = cg::check(state.report.image, state.base, 0, &e, true, Reader{}, state.base + e.vtableRva); };
        if (!state.report.passed) r.why = "read_chain_self_check_failed";
        else if (!H16_GUARD(body, "host16_write_report_automation_gate")) { rc::resetInPlace(r); r.why = "read_chain_guarded_read_fault"; }
        if (!r.ok) mine = false;
        if (i) fputc(',', f);
        fputs("{\"id\":", f); js(f, e.id); fprintf(f, ",\"stage\":%u,\"object_source\":\"image_vtable_not_instantiated_before_use\",\"expected_class\":", awp::kAutoWriteTargetStage[i]);
        js(f, e.rttiClass); fprintf(f, ",\"expected_this_offset\":%u,\"slot\":%u,\"expected_target_rva\":", e.thisOffset, e.slot); jhex(f, e.targetRva);
        fprintf(f, ",\"class_ok\":%s,\"vtable_ok\":%s,\"slot_ok\":%s,\"pin_ok\":%s,\"digest_ok\":%s,\"confidence\":\"high\",\"passes_gate\":%s,\"why\":",
                jb(r.classOk), jb(r.vtableOk), jb(r.slotOk), jb(r.pinOk), jb(r.bodyOk), jb(r.ok));
        js(f, r.why); fputc('}', f);
    }
    // pass 3: the fixed-address rows (host16_fixed_gate.hpp) and the per-stage verdicts (stage 8 = the lane lookup + remove)
    bool stage[9] = {false, true, true, true, true, true, true, true, true};
    for (size_t i = 0; i < awp::kAutoWriteTargetCount; ++i) {
        cg::GateResult r;
        const auto& e = awp::kAutoWriteTargets[i];
        auto body = [&] { NativeRegionCacheScope regions; r = cg::check(state.report.image, state.base, 0, &e, true, Reader{}, state.base + e.vtableRva); };
        if (!state.report.passed || !H16_GUARD(body, "host16_write_report_automation_gate2") || !r.ok) stage[awp::kAutoWriteTargetStage[i]] = false;
    }
    fputs("],\"automation_fixed_targets\":[", f);
    bool firstFixed = true;
    for (const auto& e : host16::fixed::kRows) {
        if (!aw::frow(e)) continue;
        host16::fixed::FixedResult r;
        auto body = [&] { NativeRegionCacheScope regions; r = host16::fixed::check(state.base, &e, [](uintptr_t a) { return rc::imageClass(state.report.image, a) == rc::AddressClass::ImageCode; }, Reader{}); };
        if (!state.report.passed) r.why = "read_chain_self_check_failed";
        else if (!H16_GUARD(body, "host16_write_report_fixed_gate")) { rc::resetInPlace(r); r.why = "read_chain_guarded_read_fault"; }
        if (!r.ok && !undoOnly(e.id)) stage[e.rung] = false;
        if (!firstFixed) fputc(',', f); firstFixed = false;
        fputs("{\"id\":", f); js(f, e.id); fprintf(f, ",\"stage\":%u,\"gate_kind\":\"fixed_address_function\",\"rva\":", e.rung); jhex(f, e.rva);
        fputs(",\"rva15\":", f); jhex(f, e.rva15);
        fprintf(f, ",\"similarity_permille\":%u,\"calls\":[%u,%u,%u],\"closure_functions\":%u,\"closure_clean\":%s", e.similarityPermille, e.calls16, e.calls15, e.callsAligned, e.closureFunctions, jb(e.closureClean));
        fprintf(f, ",\"code_ok\":%s,\"prologue_ok\":%s,\"digest_ok\":%s,\"meets_the_bar\":%s,\"passes_gate\":%s,\"why\":", jb(r.codeOk), jb(r.prologueOk), jb(r.bodyOk), jb(e.callable), jb(r.ok));
        js(f, r.why); fputc('}', f);
    }
    (void)mine;   // every row is reported above; the stages are decided per row (stage 8 rows do not block W6 / W7)
    stageOk[6] = state.report.passed && stage[6] && stageOk[2] && stageOk[3];
    stageOk[7] = stageOk[6];
    stageOk[8] = stageOk[7] && stage[8];
    fprintf(f, "],\"automation_stage_targets_match\":{\"6\":%s,\"7\":%s,\"8\":%s},\"automation_refused\":[", jb(stageOk[6]), jb(stageOk[7]), jb(stageOk[8]));
    for (size_t i = 0; i < awp::kAutoWriteRefusedCount; ++i) {
        const auto& x = awp::kAutoWriteRefused[i];
        if (i) fputc(',', f);
        fputs("{\"id\":", f); js(f, x.id); fputs(",\"confidence\":", f); js(f, x.confidence); fputs(",\"reason\":", f); js(f, x.reason);
        fputs(",\"never_called\":true,\"resolving_live_observation\":", f); js(f, x.liveResolver); fputc('}', f);
    }
    // the caller's next fprintf closes this array ("],\"stage_targets_match\"...")
}
static void autoLadderMembers(FILE* f) {
    namespace awp = host16::automation_write_profile;
    fprintf(f, ",\"automation\":{\"steps\":{\"preview_passed_at_w4\":%s,\"w6_edit_undone_by_receipt\":%s},\"approvals\":{\"6\":%s,\"7\":%s,\"8\":%s},\"stages\":[",
            jb(aw::as.stepPreview), jb(aw::as.stepUndo), jb(ws.approval[6]), jb(ws.approval[7]), jb(ws.approval[8]));
    for (unsigned s = 6; s <= 8; ++s) {
        fprintf(f, "%s{\"write_level\":%u,\"name\":", s > 6 ? "," : "", s); js(f, host16_write_core::levelName(s));
        fputs(",\"operations\":", f);
        js(f, host16_rungs::kRungs[s].operations);
        fputs(",\"wired\":[", f);
        if (s < 8) fputs("\"w.agg.setMode\",\"w.agg.add\",\"w.agg.remove\",\"w.agg.submit\",\"w.agg.release\",\"w.cmd.isEnabled\",\"w.cmd.execute\"", f);
        bool comma = s < 8;
        for (size_t i = 0; i < awp::kAutoWriteTargetCount; ++i) if ((awp::kAutoWriteTargetStage[i] == 8) == (s == 8)) { if (comma) fputc(',', f); comma = true; js(f, awp::kAutoWriteTargets[i].id); }
        for (const auto& e : host16::fixed::kRows) if (aw::frow(e) && (e.rung == 8) == (s == 8) && host16::fixed::usable(e)) { if (comma) fputc(',', f); comma = true; js(f, e.id); }
        fputs("]}", f);
    }
    fputs("],\"refused\":[", f);
    for (size_t i = 0; i < awp::kAutoWriteRefusedCount; ++i) {
        const auto& x = awp::kAutoWriteRefused[i];
        if (i) fputc(',', f);
        fputs("{\"id\":", f); js(f, x.id); fputs(",\"confidence\":", f); js(f, x.confidence); fputs(",\"reason\":", f); js(f, x.reason); fputs(",\"resolving_live_observation\":", f); js(f, x.liveResolver); fputc('}', f);
    }
    fprintf(f, "],\"receipt\":");
    if (aw::pendingPoints()) fprintf(f, "{\"serial\":%llu,\"verified\":%s,\"unowned\":%s,\"undone\":%s,\"parameter_key\":\"%s\"}", aw::receipt16.serial, jb(aw::receipt16.verified),
                                     jb(aw::receipt16.unowned), jb(aw::receipt16.undone), aw::receipt16.scope.key);
    else fputs("null", f);
    fputs(",\"cooperative_point_values\":{\"version\":1,\"edit_action\":2,\"requires_same_observation_for_undo\":true,\"ordered_frame_exact\":true,\"history_and_mix_pinned\":true}",f);
    if (const auto served = host16_automation_structure::now(); served.pointRows || served.curves || served.pluginLaneCreate || served.trackJoin)
        fprintf(f, ",\"cooperative_point_rows\":{\"version\":1,\"point_rows\":%s,\"edit_actions\":[1,2,3,4,5],\"curves\":%s,\"plugin_lane_create\":%s,\"track_join\":%s,"
                   "\"max_rows\":%zu,\"max_lane_points\":%zu,\"max_wire_bytes\":%zu,\"calls_per_action\":[%u,1,1,2,1],\"base_calls\":8,\"display_calls_max\":6%s}",
                jb(served.pointRows), jb(served.curves), jb(served.pluginLaneCreate), jb(served.trackJoin), aw::awc::kMaxRows, aw::awc::kMaxFrameRows, aw::awc::kMaxWire, 3 + host16_automation_structure::kDetachedCalls,
                host16_live::inline_curves && served.curves && served.pointRows ?
                ",\"inline_curves\":{\"shape_only_action\":6,\"simple_calls\":5,\"bezier_calls\":6}" : "");
    fputs(",\"lane_receipt\":", f);
    if (aw::pendingLane()) fprintf(f, "{\"serial\":%llu,\"parameter_key\":\"%s\",\"removal_attempted\":%s}", aw::laneReceipt.number, aw::laneReceipt.scope.key, jb(aw::laneReceipt.removalAttempted));
    else fputs("null", f);
    fprintf(f, ",\"counters\":{\"previews\":%llu,\"edits\":%llu,\"undos\":%llu,\"redos\":%llu,\"refusals\":%llu,\"receipts_released_with_closed_projects\":%llu}", aw::as.previews, aw::as.edits, aw::as.undos, aw::as.redos, aw::as.refusals, aw::as.released);
#if defined(HOST16_AUTOMATION_WRITE_TEST_ACQUIRE) || defined(HOST16_AUTOMATION_WRITE_TEST_DETACHED)
    fputs(",\"offline_test_hooks_compiled\":true}", f);
#else
    fputs(",\"offline_test_hooks_compiled\":false}", f);
#endif
}

static constexpr const char* kAutoWriteOps[] = {"preview_channel_automation_points", "edit_channel_automation_points", "undo_channel_automation_points",
                                                 "redo_channel_automation_points", "retain_channel_automation_points", "reconcile_channel_automation_points",
                                                 "undo_existing_automation_points", "redo_existing_automation_points", "retain_existing_automation_points",
                                                 "reconcile_existing_automation_points", "ensure_channel_automation_lane", "retain_channel_automation_lane",
                                                 "undo_channel_automation_lane", "reconcile_channel_automation_lane", "inspect_channel_automation_lane_receipt",
                                                 "edit_channel_automation_curve", "undo_channel_automation_curve", "retain_channel_automation_curve",
                                                 "reconcile_channel_automation_curve"};
static bool autoWriteOwns(const char* op, size_t n) {
    for (const char* name : kAutoWriteOps) if (strlen(name) == n && !memcmp(name, op, n)) return true;
    for (const auto& x : aw::kRefusedOps) if (strlen(x.op) == n && !memcmp(x.op, op, n)) return true;
    return false;
}
static bool autoWriteDispatch(FILE* f, const char* op, size_t n) {
    auto is = [&](const char* name) { return strlen(name) == n && !memcmp(name, op, n); };
    const char* args = op[n] == ':' ? op + n + 1 : op + n;
    if (is("preview_channel_automation_points")) { aw::opPreview(f, args); return true; }
    if (is("edit_channel_automation_points")) { aw::opEdit(f, args); return true; }
    if (is("undo_channel_automation_points")) { aw::opReceipt(f, args, aw::RAct::Undo); return true; }
    if (is("redo_channel_automation_points")) { aw::opReceipt(f, args, aw::RAct::Redo); return true; }
    if (is("retain_channel_automation_points")) { aw::opReceipt(f, args, aw::RAct::Retain); return true; }
    if (is("reconcile_channel_automation_points")) { aw::opReceipt(f, args, aw::RAct::Reconcile); return true; }
    if (is("undo_existing_automation_points")) { aw::opLegacyReceipt(f, args, aw::Legacy::Undo); return true; }
    if (is("redo_existing_automation_points")) { aw::opLegacyReceipt(f, args, aw::Legacy::Redo); return true; }
    if (is("retain_existing_automation_points")) { aw::opLegacyReceipt(f, args, aw::Legacy::Retain); return true; }
    if (is("reconcile_existing_automation_points")) { aw::opLegacyReceipt(f, args, aw::Legacy::Reconcile); return true; }
    if (is("ensure_channel_automation_lane")) { aw::opLane(f, args, aw::LAct::Ensure); return true; }
    if (is("retain_channel_automation_lane")) { aw::opLane(f, args, aw::LAct::Retain); return true; }
    if (is("undo_channel_automation_lane")) { aw::opLane(f, args, aw::LAct::Undo); return true; }
    if (is("reconcile_channel_automation_lane")) { aw::opLane(f, args, aw::LAct::Reconcile); return true; }
    if (is("inspect_channel_automation_lane_receipt")) { aw::opLane(f, args, aw::LAct::Inspect); return true; }
    if (is("edit_channel_automation_curve")) { aw::opCurve(f, args); return true; }
    if (is("undo_channel_automation_curve")) { aw::opCurveReceipt(f, args, aw::RAct::Undo); return true; }
    if (is("retain_channel_automation_curve")) { aw::opCurveReceipt(f, args, aw::RAct::Retain); return true; }
    if (is("reconcile_channel_automation_curve")) { aw::opCurveReceipt(f, args, aw::RAct::Reconcile); return true; }
    for (const auto& x : aw::kRefusedOps) if (is(x.op)) { aw::opRefused(f, x.op, x); return true; }
    return false;
}
