#pragma once
// Create one empty MIDI Part (lane "parts", P1 R33). Inside namespace wr, after host16_parts_observe.inc.
//   preview_create_midi_part / create_midi_part / control_created_midi_part / inspect_created_midi_part_receipt:
//   15 names, arguments, reply members and refusal names (midi-part-create-operation.inc). One create = one Submit.
// Observed live on MIDI and instrument tracks; always open.
namespace p5 { namespace create33 {
namespace pc = host16_part_create;
static constexpr GateTable kTimeTable = {pc::kTimeTargets, sizeof(pc::kTimeTargets) / sizeof(pc::kTimeTargets[0]), nullptr, 0};
constexpr uint32_t kTypedInPrimary = 104;   // the interface lookup hands out; Add takes it (15: the lookup result)
constexpr uint32_t kOriginInCtx = 0x80;
using U64 = unsigned long long;

// What 15 asks of the host before and after a creation, and nothing else: the project is the active one and no history
// group is open (track-folder-operation.inc:84, midi-part-create-operation.inc:140). 15 looks at no mouse button, text
// caret, playback, locator, saved state or recording flag here. A drag, menu or modal state is the service's own yield.
// Take::Refuse: 15 asks historyBusy here, not groupedBlocks (track-folder-operation.inc:84, midi-part-create-operation.inc:140).
static const char* hostTaken(const History& h) { return userBusy(nullptr, &h, Take::Refuse); }
// The history of 15's sameSnapshot (midi-part-create-operation.inc:23): the object and its two heads. No count, clock or label.
static bool sameHeads(const History& a, const History& b) {
    return a.history == b.history && a.top.entry == b.top.entry && a.redo.entry == b.redo.entry;
}
static bool sameHead(const History& old, History& now) {   // nothing was submitted and nobody else added a step
    return freshProject(old.root, ws.scopeEpoch) && guardedHistory(now, old.root) && !now.busy && sameHeads(old, now);
}
static bool headAfter(const History& old, History& now) {   // the history as our Submit or Undo left it
    rc::resetInPlace(now);
    return freshProject(old.root, ws.scopeEpoch) && guardedHistory(now, old.root) && !now.busy;
}
// Our Submit made the entry on top (midi-part-create-operation.inc:140), directly above the old one: one request, one step.
// The number of entries is no measure: at Cubase's limit of undo steps the oldest entry leaves when a new one comes.
static bool ownStep(const History& old, const History& now, const wchar_t* label) {
    return now.history == old.history && now.top.entry && now.top.entry != old.top.entry && now.olderNode == old.top.node &&
           fullLabel(now.top) && sameLabel(now.top, label);
}

static const char* containerOf(bool instrument) { return instrument ? "a.instrumentTrack.container(memory)" : "a.midiTrack.container(memory)"; }

// Placement verifies the caller's explicit overlap policy. The second
// existing capture supplies the validated Part identities and time domains.
// Keep no fixed local array and never issue a second request for details.
struct Placement310 {
    struct Hit {
        unsigned at = 0;
        uintptr_t list = 0, data = 0;
        double a = 0, b = 0, startTick = 0, endTick = 0;
        bool mapped = false, ticks = false, intersects = false, unresolved = false;
    };
    host16_rows::Table<Hit> rows;
    uintptr_t track = 0;
    unsigned used = 0, expected = 0, unresolved = 0;
    pc::Geometry g{};
    static bool overlaps(const pc::Geometry& g, const tr::TNode& n) {
        return pc::overlap(g.localStart, g.localStart + g.length, n.g[0], n.g[0] + n.g[1]);
    }
    void observe(unsigned index, uintptr_t parent, const tr::TNode& n, const mr::DirPart& dp) {
        // Starts share the parent domain, but a child's stored duration
        // cannot be used as a parent duration without checking its units.
        if (used < expected && parent == track && n.g[0] < g.localStart+g.length) {
            auto& hit = rows[used++];
            hit=Hit{index,dp.list,dp.data};
            hit.intersects=overlaps(g,n); // usable *only* after confirming equal units
            hit.unresolved=true;
        }
    }
    // Use the original time domains. A Part's duration can have different
    // units from its start. Confirm the map against both measured endpoints.
    // A missing map must not be replaced by a guessed tempo.
    static void mapHit(Hit& hit, const mr::Domain16& owner, const mr::Domain16& content,
                       const pc::Geometry& g, const double* coords) {
        const bool sameUnit=(owner.ticks() && content.ticks()) ||
            (owner.seconds() && content.seconds() && owner.period==content.period);
        hit.unresolved = !sameUnit;
        if (!sameUnit) {
            // A known difference of units makes the old raw sum meaningless.
            // Keep unknown separate from both "overlap" and "clear".
            hit.intersects=false; hit.unresolved=true;
        }
        if (!owner.known() || !content.known() ||
            ((owner.ticks() || content.ticks()) && !tbr::tempo.secondsOk) ||
            !pc::close(owner.toSeconds(g.nativeStart),g.start) ||
            !pc::close(owner.toSeconds(g.nativeEnd),g.end)) return;
        const double x = coords[0] + g.origin;
        hit.a = owner.toSeconds(x);
        hit.ticks = owner.ticks() && content.ticks();
        if (hit.ticks) {
            hit.startTick = x; hit.endTick = x + coords[1];
            hit.b = tbr::toSeconds(hit.endTick);
        } else if (content.seconds()) {
            hit.b = hit.a + coords[1] * content.period;
        } else {
            const double start = owner.toTick(x);
            if (!std::isfinite(start)) return;
            hit.b = tbr::toSeconds(start + coords[1]);
        }
        if (!std::isfinite(hit.a) || !std::isfinite(hit.b) || !(hit.a<hit.b)) return;
        const bool crossing=pc::overlap(g.start,g.end,hit.a,hit.b);
        if (!sameUnit) { hit.intersects=crossing; hit.unresolved=false; }
        hit.mapped = crossing;
    }
    void map(uintptr_t root) {
        if (!used || used!=expected) return;
        auto read = [&] {
            NativeRegionCacheScope regions;
            if (!mr::domainPin(mr::kDescriptorSlots[0]) || !mr::domainPin(mr::kDescriptorSlots[1])) return;
            mr::Domain16 owner;
            if (!mr::domainOf(rows[0].list,owner) || !owner.known()) return;
            bool tempo = false;
            for (unsigned i=0;i<used;++i) {
                auto& hit=rows[i];
                mr::Domain16 content;
                if (hit.list != rows[0].list || !mr::domainOf(hit.data,content)) {
                    hit.intersects=false; hit.unresolved=true; continue;
                }
                if (!hit.intersects && owner.ticks() && content.ticks()) {
                    hit.unresolved=false; continue;
                }
                if (!tempo && (owner.ticks() || content.ticks())) {
                    tbr::resetTimeBase(); tbr::readTempo(root); tempo = true;
                }
                mapHit(hit,owner,content,g,tr::nodeAt(tr::S(),hit.at).g);
            }
        };
        if (!H16_GUARD(read,"host16_part_overlap_time")) {
            tbr::markFault();
            for (unsigned i=0;i<used;++i) {
                rows[i].mapped=false; rows[i].unresolved=true;
            }
        }
    }
    unsigned count() {
        unresolved=0;
        if (used!=expected) { unresolved=expected; return 0; }
        unsigned n=0;
        for (unsigned i=0;i<used;++i) {
            if (rows[i].unresolved) ++unresolved;
            else if (rows[i].intersects) ++n;
        }
        return n;
    }
    template<class F> void each(F fn, bool unknown=false) const {
        if (!expected) return;
        if (used==expected) {
            for (unsigned i=0;i<used;++i) {
                const auto& r=rows[i];
                if (unknown ? r.unresolved : r.intersects && !r.unresolved)
                    fn(tr::nodeAt(tr::S(),r.at),&r);
            }
            return;
        }
        // Partial collection, or no scratch space. Emit only unresolved
        // candidates, from the already-verified tree, without a new read.
        if (!unknown) return;
        for (unsigned i=1;i<tr::S().count;++i) {
            const auto& n=tr::nodeAt(tr::S(),i);
            if (n.parent>=0 && tr::nodeAt(tr::S(),tr::parentIndex(n)).obj==track &&
                n.kind==tr::Kind::Element && n.cls>=0 && ttp::kElementClasses[n.cls].elem==ttp::Elem::MidiPart &&
                n.geometry && n.g[0] < g.localStart + g.length) fn(n,nullptr);
        }
    }
    void emit(FILE* f, bool stable) const {
        bool comma=false;
        fputs("\"overlapping_Part_refs\":[",f);
        if (stable) each([&](const tr::TNode& n, const Hit*) {
            fprintf(f,"%s\"%llx\"",comma?",":"",tr::ref(n)); comma=true;
        });
        fputc(']',f);
        if (stable && unresolved) {
            fputs(",\"overlap_unresolved\":[",f);
            bool next=false;
            each([&](const tr::TNode& n, const Hit*) {
                fprintf(f,"%s{\"ref\":\"%llx\",\"name\":",next?",":"",tr::ref(n)); next=true;
                if (n.nameTruncated) fputs("null",f); else tr::emitName(f,n);
                fputc('}',f);
            }, true);
            fputc(']',f);
        }
        if (!comma) return;
        fputs(",\"overlapping_Parts\":[",f); comma=false;
        each([&](const tr::TNode& n, const Hit* hit) {
            fprintf(f,"%s{\"ref\":\"%llx\",\"name\":",comma?",":"",tr::ref(n)); comma=true;
            if (n.nameTruncated) fputs("null",f); else tr::emitName(f,n);
            if (hit && hit->mapped) {
                fprintf(f,",\"start\":%.17g,\"end\":%.17g",hit->a,hit->b);
                if (hit->ticks) fprintf(f,",\"start_tick\":%.17g,\"end_tick\":%.17g",hit->startTick,hit->endTick);
            } else fputs(",\"range_unavailable\":true",f);
            fputc('}',f);
        });
        fputc(']',f);
    }
};

// The music of every Part of the project except one: what a creation must leave as it was.
struct Inventory {
    wc::Fnv hash{};
    unsigned parts = 0;
    U64 rows = 0;
    bool ready = false;
    bool same(const Inventory& x) const { return ready && x.ready && hash.h == x.hash.h && parts == x.parts && rows == x.rows; }
};
static const char* collect(Inventory& out, uintptr_t skip, Placement310* placement) {
    const auto& s = tr::snaps[1];
    if (!s.count || s.count > tr::kMaxNodes) return "parent_observation_missing_track_tree";
    if (const char* why = beginPartContent()) return why;
    mr::ScoreView301 inventory304{};
    inventory304.siblings303 = true;
    for (unsigned i = 1; i < s.count; ++i) {
        const auto& n = tr::nodeAt(s, i);
        if (n.kind != tr::Kind::Element || n.cls < 0 || ttp::kElementClasses[n.cls].elem != ttp::Elem::MidiPart || n.obj == skip) continue;
        if (!n.geometry || n.parent < 0 || tr::parentIndex(n) >= i) return "parent_observation_part_missing_geometry";
        const auto& track = tr::nodeAt(s, tr::parentIndex(n));
        if (track.kind != tr::Kind::Track || track.cls < 0) return "parent_observation_part_not_in_track";
        mr::DirPart dp{}; pm::Item item{};
        if (const char* why = concretePart(n.obj, track.obj, n.g, dp, item, false, true, &inventory304)) return why;
        if (placement) placement->observe(i,track.obj,n,dp);
        out.hash.add(item.id); out.hash.add(item.track); out.hash.add(item.data); out.hash.add(item.music); out.hash.add(item.count);
        ++out.parts; out.rows += item.count;
    }
    out.ready = true;
    return nullptr;
}
static const char* inventory(Inventory& out, uintptr_t skip = 0, Placement310* placement = nullptr) {
    rc::resetInPlace(out);
    const char* why = nullptr;
    auto body = [&] { NativeRegionCacheScope regions; why = collect(out, skip, placement); };
    if (!H16_GUARD(body, "host16_part_create_music")) return "guarded_parent_music_read_failed";
    if (mr::identityMismatch) latch("midi_read", why ? why : "midi_read_identity_mismatch");
    return why;
}

// ── one request's host objects ──
struct Made {
    uintptr_t ctx = 0, agg = 0, typed = 0, primary = 0, data = 0;
    bool ours = false;      // the Part reference is ours: from lookup until a successful Add
    bool fault = false;
    pc::Geometry g{};
    pc::Timing t{};
};
template <class F> static bool phase(Made& m, const char* name, F&& fn) {
    auto body = [&] { NativeRegionCacheScope regions; fn(); };
    if (H16_GUARD(body, name)) return true;
    m.fault = true; state.hostFault = true;
    latch("w11_part_create", "read_chain_guarded_fault_during_host_call"); wdrop("host_fault");
    return false;
}
static const char* lease(Made& m, uintptr_t root, uintptr_t track, bool instrument, const mr::LayerRole204* layer) {
    // Reuse child[...].primary.slot70, already an internal, non-callable
    // target with the identical parent-list getter. Check before context
    // acquisition and after it. Never accept the instrument vtable instead.
    const auto* pin = layer ? cg::entry(layer->container) : nullptr;
    const GateTable layerTable{pin, pin ? 1u : 0u, nullptr, 0};
    if (layer && (!pin || !fgate(layerTable, track, layer->container, false)))
        return "layer_track_container_pin_unavailable";
    m.ctx = acquireContext(root, track + ttp::kGeneric);
    if (!m.ctx) return run.why ? run.why : "formal_target_track_time_context_profile_unavailable";
    if (layer) return trackContextCheck(m.ctx, track, layer->container, layerTable);
    return trackContextCheck(m.ctx, track, containerOf(instrument)) ? "formal_target_track_time_context_profile_unavailable" : nullptr;
}
static const char* measure(Made& m, double start, double end) {
    using Map = double (*)(void*, double);
    const uintptr_t tN = ai::fixedAddress("i.time.toNative"), tS = ai::fixedAddress("i.time.toSeconds");
    const uintptr_t primary = m.ctx - taf::kCtxIfaceInPrimary;
    double origin = 0;
    if (!tN || !tS || !rdv(primary + kOriginInCtx, origin)) return "parent_endpoint_mapping_unavailable";
    auto call = [&](uintptr_t target, double v) {
        const double r = reinterpret_cast<Map>(callAddress(target))(reinterpret_cast<void*>(primary), v); wcall();
        return r;
    };
    m.g = pc::geometry(start, end, origin, [&](double s) { return call(tN, s); }, [&](double n) { return call(tS, n); });
    return m.g.error;
}
// The Part is empty and carries exactly this name. The name goes through the tracks reader (its first scratch snapshot).
static const char* emptyNamed(Made& m, const wchar_t* name) {
    uintptr_t first = 1, last = 1;
    if (!rdv(m.primary + mr::kPeData, m.data) || !mr::heapObject(m.data) ||
        !mr::vtIs(m.data, 0, mr::kMidiPartVt, mr::kMidiPartClassName, 0) ||
        !rdv(m.data + mr::kListFirst, first) || first || !rdv(m.data + mr::kListLast, last) || last)
        return "detached_Part_concrete_name_or_zerochildren_unverified";
    tr::Snapshot& scratch = tr::snaps[0]; scratch.poolUsed = 0;
    tr::TNode n{}; tr::fresh(n);
    const size_t len = wcslen(name);
    const bool same = tr::readChainName(scratch, n, m.primary) && n.nameOk && n.nameLen <= len &&
                      (n.nameTruncated || n.nameLen == len) && !memcmp(scratch.pool + n.nameAt, name, n.nameLen * sizeof(wchar_t));
    return same ? nullptr : "detached_name_readback_mismatch";
}
// The 15 order; the private edit object comes first because a direct setter is allowed only on a detached object
// while a mode-0 edit exists (setter_guard).
static const char* build(Made& m, uintptr_t root, uintptr_t track, const wchar_t* name) {
    if (registryCheck(false, false)) return "private_mode0_aggregate_unavailable";
    m.agg = acquireAggregate();
    const uintptr_t tMode = m.agg ? wtarget(m.agg, "w.agg.setMode") : 0;
    if (!tMode) return "private_mode0_aggregate_unavailable";
    const int32_t mode = reinterpret_cast<ModeFn>(callAddress(tMode))(reinterpret_cast<void*>(m.agg), 0); wcall();
    if (mode != 0 || !setter_guard::mode0(m.agg)) return "private_mode0_aggregate_unavailable";

    const uintptr_t tLookup = evidence() ? 0 : wtarget(broker(), "w.broker.lookup");
    if (!tLookup || !projectIsActiveRoot(root)) return "detached_MIDI_Part_factory_unavailable";
    void* out = nullptr;
    const int32_t found = reinterpret_cast<LookupFn>(callAddress(tLookup))(reinterpret_cast<void*>(broker()), pp::kIID, &out); wcall();
    if (!out) return "detached_MIDI_Part_factory_unavailable";
    ++run.ledger.eventsObtained;
    m.typed = reinterpret_cast<uintptr_t>(out); m.ours = true;
    if (found != 0 || !freshPart(m.typed)) return "detached_MIDI_Part_factory_unavailable";
    m.primary = m.typed - kTypedInPrimary;

    using Init = int32_t (*)(void*, const wchar_t*, void*);
    const uintptr_t tInit = ftarget(p5::kTable, m.typed, "c.part.init");
    if (!tInit || !projectIsActiveRoot(root)) return "formal_Part_initializer_or_generic_unavailable";
    const int32_t made = reinterpret_cast<Init>(callAddress(tInit))(out, name, reinterpret_cast<void*>(track)); wcall();
    if (made != 0) return "formal_Part_initializer_or_generic_unavailable";
    if (const char* why = emptyNamed(m, name)) return why;

    const uintptr_t generic = m.primary + ttp::kGeneric;
    const uintptr_t tStart = ftarget(kArrangeTable, generic, "a.part.MMidiPartEvent.setStart"), tLength = ftarget(kTimeTable, generic, "pc.part.setLength");
    const uintptr_t gStart = ftarget(kArrangeTable, generic, "a.part.MMidiPartEvent.getStart"), gLength = ftarget(kTimeTable, generic, "pc.part.getLength");
    const uintptr_t tDuration = ai::fixedAddress("i.time.lenFromSeconds");
    const setter_guard::Fresh fresh{m.primary, m.agg};
    if (!tStart || !tLength || !gStart || !gLength || !tDuration || !setter_guard::allowed(m.primary, m.ctx, 0, fresh))
        return "original_Part_time_setter_profile_unverified";
    void* const ctx = reinterpret_cast<void*>(m.ctx); void* const gen = reinterpret_cast<void*>(generic);
    const int32_t startSet = reinterpret_cast<SetTime>(callAddress(tStart))(gen, ctx, m.g.start, nullptr); wcall();
    if (startSet != 0) return "detached_start_setter_rejected";
    using Duration = double (*)(void*, void*, double);
    m.t.converted = reinterpret_cast<Duration>(callAddress(tDuration))(reinterpret_cast<void*>(m.ctx - taf::kCtxIfaceInPrimary), reinterpret_cast<void*>(m.primary), m.g.seconds()); wcall();
    if (!pc::close(m.t.converted, m.g.length)) return "position_anchored_duration_converter_disagrees_with_ramp_endpoints";
    if (!setter_guard::allowed(m.primary, m.ctx, 0, fresh)) return "original_Part_time_setter_profile_unverified";
    const int32_t lengthSet = reinterpret_cast<SetTime>(callAddress(tLength))(gen, ctx, m.g.seconds(), nullptr); wcall();
    if (lengthSet != 0) return "detached_duration_setter_rejected";
    using GetTime = double (*)(void*, void*);
    m.t.formalStart = reinterpret_cast<GetTime>(callAddress(gStart))(gen, ctx); wcall();
    m.t.formalLength = reinterpret_cast<GetTime>(callAddress(gLength))(gen, ctx); wcall();
    if (!rdv(m.primary + ttp::kPartStart, m.t.storedStart) || !rdv(m.primary + ttp::kPartLength, m.t.storedLength) ||
        !rdv(m.primary + ttp::kPartOffset, m.t.storedOffset) || !pc::detachedExact(m.g, m.t) || emptyNamed(m, name))
        return "detached_original_getter_native_endpoint_or_empty_readback_mismatch";
    return nullptr;
}
// Every path ends here once. A Part that is still ours goes back only while it is provably alone (one reference, no
// owner, no neighbour); otherwise it is left alone and the bridge latches. After Add the edit object owns it.
static void drop(Made& m) {
    if (m.fault) return;   // the host state is unknown: nothing is touched again
    phase(m, "host16_part_create_release", [&] {
        if (m.ours) {
            m.ours = false;
            const uintptr_t primary = m.typed - kTypedInPrimary;
            const uintptr_t target = mr::isPartEvent(primary) && setter_guard::detached(primary) ? ftarget(p5::kTable, m.typed, "c.part.releaseInit") : 0;
            if (target) { reinterpret_cast<ReleaseFn>(callAddress(target))(reinterpret_cast<void*>(m.typed)); wcall(); ++run.ledger.eventsReleased; }
            else { ++run.ledger.unreleasable; run.ledger.unreleasableWhy = "detached_part_shared_linked_or_release_gate_refused"; }
        }
        if (m.agg) { const uintptr_t x = m.agg; m.agg = 0; releaseAgg(x); }
        if (m.ctx) { const uintptr_t x = m.ctx; m.ctx = 0; releaseCtx(x); }
    });
    // An object that is kept, or not provably released, is named in the ledger of the reply and blocks nothing (15 as well): only a host fault latches.
}
// The dependencies that are data in the image (no host call).
static const char* pins() {
    const char* why = nullptr;
    auto body = [&] {
        NativeRegionCacheScope regions;
        if (!wbodiesOf(3) || !fbodies(kArrangeTable)) { why = "part_call_targets_or_body_pins_unqualified"; return; }
        for (const auto& row : pc::kTimeTargets) if (!twImageGate(row)) { why = "part_call_targets_or_body_pins_unqualified"; return; }
        why = evidence();
    };
    return H16_GUARD(body, "host16_part_create_pins") ? why : "read_chain_guarded_read_fault";
}
static void emitGeometry(FILE* f, const pc::Geometry& g, double start, double end, bool allow) {   // 15 emitGeometry
    fprintf(f, "\"time_basis\":\"project_canonical_seconds\",\"requested_start_seconds\":%.17g,\"requested_end_seconds\":%.17g,"
               "\"effective_start_seconds\":%.17g,\"effective_end_seconds\":%.17g,\"parent_native_start\":%.17g,\"parent_native_end\":%.17g,"
               "\"parent_origin_native\":%.17g,\"new_content_policy\":\"new_factory_empty_Part_no_shared_copy_requested\","
               "\"shared_edit_propagation_verified\":false,\"new_Data_address_uniqueness_required\":false,\"overlap_policy\":\"%s\",",
            start, end, g.start, g.end, g.nativeStart, g.nativeEnd, g.origin, allow ? "allow_overlap" : "refuse_overlap");
}

// ── the request, the plan and the receipt ──
struct Request {
    unsigned pid = 0; uintptr_t root = 0, track = 0; unsigned depth = 0; uint32_t path[8] = {};
    double start = 0, end = 0; bool allow = false; wchar_t name[256] = {};
};
static bool parse(const char* a, Request& r) {   // 15 parse (line 18): same fields, order and canonical text
    U64 root = 0, track = 0; char path[64] = {}, name[2049] = {}, policy[24] = {}; int n = 0;
    if (!a || strlen(a) > 2500 ||
        sscanf_s(a, "expected_pid=%u:expected_root=%llx:track_path=%63[^:]:track_ref=%llx:start=%lf:end=%lf:name_utf8=%2048[^:]:overlap_policy=%23s%n",
                 &r.pid, &root, path, 64u, &track, &r.start, &r.end, name, 2049u, policy, 24u, &n) != 8 ||
        a[n] || !r.pid || !root || track <= ttp::kGeneric || !partPathParse(path, strlen(path), r.path, r.depth) || !std::isfinite(r.start) ||
        !std::isfinite(r.end) || r.start < 0 || !(r.start < r.end) || r.end > 1000000) return false;
    r.root = static_cast<uintptr_t>(root); r.track = static_cast<uintptr_t>(track) - ttp::kGeneric;
    if (!strcmp(policy, "allow_overlap")) r.allow = true; else if (strcmp(policy, "refuse_overlap")) return false;
    const size_t length = strlen(name);
    if (!length || (length & 1)) return false;
    char bytes[1025] = {}; int count = 0;
    for (size_t i = 0; i < length; i += 2) {
        auto nib = [](char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1; };
        const int x = nib(name[i]), y = nib(name[i + 1]);
        if (x < 0 || y < 0 || !(x * 16 + y)) return false;
        bytes[count++] = static_cast<char>(x * 16 + y);
    }
    const int wide = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, bytes, count, nullptr, 0);
    if (wide < 1 || wide > 255 || MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, bytes, count, r.name, wide) != wide) return false;
    r.name[wide] = 0;
    for (int i = 0; i < wide; ++i) if (r.name[i] < 32 || r.name[i] == 127) return false;
    char prefix[300];
    snprintf(prefix, sizeof(prefix), "expected_pid=%u:expected_root=%llx:track_path=%s:track_ref=%llx:start=%.17g:end=%.17g:name_utf8=", r.pid, root, path, track, r.start, r.end);
    const size_t p = strlen(prefix);
    return !strncmp(a, prefix, p) && !strncmp(a + p, name, length) && !strncmp(a + p + length, ":overlap_policy=", 16) && !strcmp(a + p + length + 16, policy);
}
struct Plan {
    Request req{}; pc::Geometry g{}; bool instrument = false; const mr::LayerRole204* layer = nullptr;
    uint64_t token = 0, at = 0; Inventory music{}; History history{};
};
static Plan plan;
static Proj planTree, before;   // static: ~0.6 MB each
struct Receipt {
    U64 serial = 0; uintptr_t root = 0, history = 0, entry = 0, node = 0, previousEntry = 0, previousNode = 0, created = 0;
    uint64_t beforeToken = 0, afterToken = 0; Inventory musicBefore{}, musicAfter{};
    bool applied = false, unknown = false, verified = false, afterStable = false, undoAttempted = false;
    wchar_t label[96] = {};
};
static Receipt receipt;
// Our entry is on top (15: midi-part-create-operation.inc:157, historyExact). 15 holds a reference to the entry; the label with
// our request number stands for that here. Another project being active in between changes nothing.
static bool onTop(const Receipt& r, const History& h) {
    return h.ok && !h.busy && r.root == h.root && r.history && r.history == h.history && r.entry && h.top.entry == r.entry && h.top.node == r.node &&
           fullLabel(h.top) && sameLabel(h.top, r.label);
}
static bool settle() { pc::receiptOpen = receipt.serial != 0; return pc::receiptOpen; }
static void clearReceipt() { rc::resetInPlace(receipt); settle(); }
static bool pending() {
    if (receipt.serial && projectClosed(receipt.root)) { clearReceipt(); ++acount.released; }
    return settle();
}
// What 15 compares between the preview and the creation, with its names for the difference (changedBoundary).
static const char* changed(const Proj& now, const History& h, const Inventory& music, bool fixed312) {
    if (h.history != plan.history.history) return "history_owner";
    if (h.top.entry != plan.history.top.entry) return "undo_head";
    if (h.redo.entry != plan.history.redo.entry) return "redo_head";
    if (now.token != planTree.token && (!fixed312 || !sameBoundTree312(planTree,now))) return sameIgnoringSelection(planTree, now) ? "track_selection" : "track_tree";
    return plan.music.same(music) ? nullptr : "music_or_audio";
}
static const char* target(const Request& r, bool& instrument, const mr::LayerRole204*& layer) {   // from the last complete walk
    const tr::TNode* t = nodeOfObj(r.track);
    uint32_t p[tr::kMaxDepth + 2] = {};
    if (!t || t->kind != tr::Kind::Track || t->cls < 0 || nodePath(tr::snaps[1], *t, p) != r.depth || memcmp(p, r.path, r.depth * sizeof(uint32_t)))
        return "fresh_track_path_identity_or_concrete_role_unavailable";
    const auto& c = ttp::kTrackClasses[t->cls];
    layer = mr::layerEvent204(c.rtti);
    if (layer) {
        if (!layer->createOpen()) return layer->unconfirmed;
        uintptr_t list = 0;
        if (!rdv(r.track + ttp::kContainer, list) || !mr::heapObject(list) ||
            !tr::vtIs(list, 0, ttp::kListNodeVt, ttp::kListNodeClass, 0))
            return "layer_target_track_midi_list_not_verified";
        return nullptr;
    }
    const char* role = c.shortName;
    instrument = !strcmp(role, "MInstrumentTrackEvent");
    return instrument || !strcmp(role, "MMidiTrackEvent") ? nullptr : "fresh_track_path_identity_or_concrete_role_unavailable";
}
struct Frame { unsigned frames = 0; U64 total = 0, longest = 0; };
static bool capture(Frame& c, Proj& p, Inventory& music, uintptr_t root, const char*& why, uintptr_t skip = 0, Placement310* placement = nullptr) {   // one full read, measured
    LARGE_INTEGER hz{}, a{}, b{}; QueryPerformanceFrequency(&hz); QueryPerformanceCounter(&a);
    bool ok = readTree(p, root);
    why = ok ? inventory(music, skip, placement) : p.error;
    if (ok && !why && placement) placement->map(root);
    ok = ok && !why;
    QueryPerformanceCounter(&b);
    const U64 us = hz.QuadPart ? static_cast<U64>((b.QuadPart - a.QuadPart) * 1000000 / hz.QuadPart) : 0;
    ++c.frames; c.total += us; if (us > c.longest) c.longest = us;
    return ok;
}
static void emitCapture(FILE* f, const Frame& c) {
    fprintf(f, "\"part_capture\":{\"frames\":%u,\"elapsed_us\":%llu,\"max_frame_us\":%llu},", c.frames, c.total, c.longest);
}
static void beforeFactory(FILE* f, const Frame& c, const char* stage, const char* detail = nullptr) {
    emitCapture(f, c);
    fputs("\"factory_called\":false,\"Submit_called\":false,\"write_attempted\":false,\"mutation_submitted\":false,\"receipt_preserved\":false,"
          "\"automatic_retry\":false,\"conflict_stage\":", f);
    js(f, stage); fputs(",\"conflict_detail\":", f); js(f, detail); fputc(',', f);
}
static void tail(FILE* f, U64 calls) {   // the 16 members after the 15 ones
    fprintf(f, ",\"host_calls_this_request\":%llu,", calls); emitLevelMembers(f);
    fputs(",\"saved\":false,\"host_verified_on_build\":false}", f);
}
static void faultReply(FILE* f, bool submitted, U64 calls) {
    fprintf(f, "\"ok\":false,\"factory_called\":true,\"Submit_called\":%s,\"known_precommit_project_unchanged\":false,\"receipt_preserved\":%s,\"automatic_retry\":false,"
               "\"receipt_id\":\"%016llx\",\"error\":\"read_chain_guarded_fault_during_host_call\",\"state_unknown\":true",
            jb(submitted), jb(receipt.serial != 0), receipt.serial);
    tail(f, calls);
}

// ── preview ──
static void opPreview(FILE* f, const char* op) {
    if (!needLevel(f, 2)) return;
    static Request r; rc::resetInPlace(r);
    if (!parse(argsOf(op), r) || r.pid != GetCurrentProcessId()) return refuse15(f, "explicit_current_PID_root_track_path_ref_name_canonical_endpoints_overlap_policy_required");
    if (arrangePending()) return refuse15(f, "resolve_pending_receipts_before_empty_Part_preview");
    if (const char* why = hostCallRefusal()) return refuse15(f, why);
    static Registry g; static History h0, h1; static Inventory m0, m1;
    if (!guardedRegistry(g) || !g.activeRoot || g.activeRoot != r.root) return refuse15(f, "expected_active_root_mismatch");
    if (!guardedHistory(h0, r.root)) return refuse15(f, h0.error ? h0.error : "native_part_history_required");
    if (const char* busy = hostTaken(h0)) return busy15(f, busy);
    gateLogReset(); rc::resetInPlace(m0); rc::resetInPlace(m1);
    const auto epoch = state.scopeEpoch;
    Frame c; const char* why = nullptr; bool instrument = false; const mr::LayerRole204* layer = nullptr;
    if (!capture(c, before, m0, r.root, why)) return refuse15(f, why);
    if ((why = target(r, instrument, layer)) != nullptr) return refuse15(f, why);
    if ((why = pins()) != nullptr) return refuse15(f, why);
    Made m{}; const U64 first = state.hostCalls;
    rc::resetInPlace(run);
    phase(m, "host16_part_create_preview", [&] {
        why = lease(m, r.root, r.track, instrument, layer);
        if (!why) why = measure(m, r.start, r.end);
    });
    drop(m);
    if (m.fault) return faultReply(f, false, state.hostCalls - first);
    // The Parts already on this track: their raw place is relative to the same origin.
    unsigned possible=0; bool known = true;
    if (!why) for (unsigned i = 1; i < tr::snaps[1].count; ++i) {
        const tr::TNode& n = tr::nodeAt(tr::snaps[1], i);
        if (n.parent < 0 || tr::nodeAt(tr::snaps[1], tr::parentIndex(n)).obj != r.track) continue;
        if (n.kind != tr::Kind::Element || n.cls < 0 || ttp::kElementClasses[n.cls].elem != ttp::Elem::MidiPart || !n.geometry) { known = false; continue; }
        if (n.g[0] < m.g.localStart+m.g.length) ++possible;
    }
    const char* late = nullptr;
    Placement310 placement;
    placement.track=r.track; placement.g=m.g; placement.expected=possible;
    auto* const details310=possible && placement.rows.room(possible) ? &placement : nullptr;
    const bool stable = !why && capture(c, planTree, m1, r.root, late, 0, details310) && planTree.token == before.token && m0.same(m1) &&
                        guardedHistory(h1, r.root) && sameHeads(h0, h1) && freshProject(r.root, epoch);
    const unsigned total=placement.count();
    const bool ready = stable && known && (r.allow || (!total && !placement.unresolved));
    rc::resetInPlace(plan);
    if (ready) {
        plan.req = r; plan.g = m.g; plan.instrument = instrument; plan.layer = layer; plan.music = m1; plan.history = h1; plan.at = GetTickCount64();
        wc::Fnv k; k.add(requestIdNow); k.add(r.root); k.add(plan.at); k.add(planTree.token); k.add(h1.token); k.add(++partPlanSequence);
        plan.token = k.h | 1;
    }
    wuse();
    emitCapture(f, c);
    fprintf(f, "\"ok\":%s,\"read_only\":true,\"plan_valid_for_ms\":300000,\"factory_called\":false,\"Submit_called\":false,\"two_complete_snapshots_stable\":%s,", jb(ready), jb(stable));
    if (m.g.available) emitGeometry(f, m.g, r.start, r.end, r.allow);
    if (ready) {
        const char* family206 = plan.layer ? plan.layer->family :
            (plan.instrument ? "native_instrument_track_event" : "native_midi_track_event");
        fprintf(f, "\"target_native_class_family\":\"%s\",", family206);
        fprintf(f, "\"bound_track_ref\":\"%llx\",", U64(r.track+ttp::kGeneric));
    }
    placement.emit(f,stable);
    placement.rows.drop();
    fputs(",\"plan_token\":", f);
    if (ready) fprintf(f, "\"%016llx\"", U64(plan.token)); else fputs("null", f);
    fputs(",\"error\":", f);
    js(f, ready ? nullptr : why ? why : !stable ? (late ? late : "root_tree_music_history_changed") : !known ? "target_track_child_not_a_complete_known_MIDI_Part" :
          !total && placement.unresolved ? "requested_interval_overlap_unresolved_under_refuse_overlap_policy" :
          "requested_interval_overlaps_existing_Part_under_refuse_overlap_policy");
    tail(f, state.hostCalls - first);
}

// ── create ──
// before = every old node in the same order; after = the same plus exactly one MIDI Part under the track. Only the
// place of later siblings may move by one (15 singleInsertionPaths).
static const char* inserted(const Proj& b, const Proj& a, uintptr_t track, uintptr_t part, bool fixed312, bool& picked312) {
    if (a.count != b.count + 1) return "node_count_did_not_grow_by_exactly_one";
    unsigned j = 0; bool seen = false;
    for (unsigned i = 0; i < a.count; ++i) {
        const PNode& y = a.n[i];
        if (y.obj == part) {
            if (seen || y.parentObj != track || y.kind != static_cast<uint8_t>(tr::Kind::Element) || y.cls < 0 || ttp::kElementClasses[y.cls].elem != ttp::Elem::MidiPart) return "new_node_is_not_the_part_on_the_track";
            seen = true; continue;
        }
        if (j>=b.count) return "new_part_not_found_in_the_tree";
        const PNode& x = b.n[j++];
        if (x.obj != y.obj || x.parentObj != y.parentObj || x.cls != y.cls || x.kind != y.kind || x.content != y.content) return "an_existing_node_changed";
        if (x.flags!=y.flags) {
            if (!fixed312 || boundFlags312(x)!=boundFlags312(y)) return "an_existing_node_changed";
            picked312=true;
        }
        if (x.index != y.index && !(seen && y.parentObj == track && y.index == x.index + 1)) return "an_existing_node_moved";
    }
    return seen ? nullptr : "new_part_not_found_in_the_tree";
}
struct Attached { uintptr_t data = 0; uint64_t content = 0; bool bound = false; const char* why = "not_read"; int children = -1; pc::Timing t{}; bool read = false; tr::TNode const* node = nullptr; };
static void readAttached(Attached& a, const Made& m, uintptr_t track, const wchar_t* name) {   // 15 emptyAttached, from the last walk
    const tr::TNode* n = nodeOfObj(m.primary);
    if (!n || !n->geometry) { a.why = "new_part_not_found_in_the_tree"; return; }
    a.node = n; a.t.storedStart = n->g[0]; a.t.storedLength = n->g[1]; a.t.storedOffset = n->g[2]; a.t.converted = m.t.converted;
    mr::DirPart dp{}; pm::Item item{};
    if (const char* why = concretePart(n->obj, track, n->g, dp, item)) { a.why = why; return; }
    a.children = static_cast<int>(item.count); a.read = true;
    a.data = dp.data;
    // Same snapshot and empty-event digest as read_midi_parts, before the owner/sibling binding.
    a.bound = !item.count && !mr::contentToken(item.id, dp.data, dp.start, dp.offset, dp.length, mr::midiRows(), 0, a.content);
    const size_t len = wcslen(name); bool same = n->nameOk && n->nameLen <= len && (n->nameTruncated || n->nameLen == len);
    for (size_t i = 0; same && i < n->nameLen; ++i) same = tr::poolAt(tr::snaps[1], n->nameAt + static_cast<uint32_t>(i)) == name[i];
    a.why = !same ? "new_part_name_differs" : a.children ? "new_part_is_not_empty" : nullptr;
}
static void emitEndpoints(FILE* f, double start, double duration, double raw, double length, double end) {
    fprintf(f, "{\"formal_start\":%.17g,\"formal_duration\":%.17g,\"stored_local_start\":%.17g,\"stored_length\":%.17g,\"mapped_end\":%.17g}", start, duration, raw, length, end);
}
// The legacy wire may have been resolved from the active selection. Only
// the same explicit ref echoed by this plan opts in. No extra capability call.
static bool explicitPlan312(const char* args, unsigned& pid, U64& root, U64& token, bool& fixed) {
    fixed=false;
    const auto* tail=args ? strstr(args,":track_ref=") : nullptr;
    if (!tail) return parsePlanControl(args,"expected_plan",pid,root,token);
    if (!plan.token || !plan.req.track) return false;
    char wanted[48]{},prefix[160]{};
    snprintf(wanted,sizeof(wanted),":track_ref=%llx",U64(plan.req.track+ttp::kGeneric));
    const auto n=static_cast<size_t>(tail-args);
    if (!n || n>=sizeof(prefix) || strcmp(tail,wanted)) return false;
    memcpy(prefix,args,n);
    fixed=true;
    return parsePlanControl(prefix,"expected_plan",pid,root,token);
}
static void opCreate(FILE* f, const char* op) {
    if (!needLevel(f, 11)) return;
    static History h0, h1, now; static Inventory music, check;
    Frame c; unsigned pid = 0; U64 root = 0, token = 0;
    rc::resetInPlace(music); rc::resetInPlace(check);
    auto refuse = [&](const char* stage, const char* why, const char* detail = nullptr) { beforeFactory(f, c, stage, detail); refuse15(f, why); };
    bool fixed312=false;
    if (!explicitPlan312(argsOf(op), pid, root, token, fixed312) || pid != GetCurrentProcessId())
        return refuse("request", "explicit_PID_root_canonical_plan_token_required_zero_factory");
    if (token != plan.token || root != plan.req.root) return refuse("plan_owner", "preview_token_or_owner_conflict_repreview_required_zero_factory");
    if (GetTickCount64() - plan.at > 300000) return refuse("plan_expired", "preview_expired_repreview_required_zero_factory_no_automatic_replay");
    if (arrangePending()) return refuse("pending_receipt", "pending_receipt_blocks_Part_create");
    if (const char* why = hostCallRefusal()) return refuse("capture", why);
    if (const char* gate = editGateRefusal()) return refuse("capture", gate);
    const Request r = plan.req;   // a copy: the plan is cleared before the reply is written
    if (!requestIdNow || !freshProject(r.root, state.scopeEpoch))
        return refuse("active_project", "preview_context_tree_music_history_conflict_no_factory");
    if (!guardedHistory(h0, r.root)) return refuse("capture", "preview_context_tree_music_history_conflict_no_factory", h0.error);
    if (const char* busy = hostTaken(h0)) { beforeFactory(f, c, "host_busy"); return busy15(f, busy); }
    const char* why = nullptr; bool instrument = false; const mr::LayerRole204* layer = nullptr;
    if (!capture(c, before, music, r.root, why)) return refuse("capture", "preview_context_tree_music_history_conflict_no_factory", why);
    if (const char* boundary = changed(before, h0, music, fixed312)) return refuse(boundary, "preview_context_tree_music_history_conflict_no_factory");
    bool picked312=fixed312 && before.token!=planTree.token;
    if ((why = target(r, instrument, layer)) != nullptr) return refuse("target_context", why, why);
    if (layer != plan.layer || instrument != plan.instrument)
        return refuse("target_context", "part_target_role_changed_before_factory");
    if ((why = pins()) != nullptr) return refuse("capture", why);
    gateLogReset();

    Made m{}; const U64 first = state.hostCalls; const char* conflict = nullptr;
    rc::resetInPlace(run);
    phase(m, "host16_part_create_context", [&] {
        if ((why = lease(m, r.root, r.track, instrument, layer)) != nullptr) { conflict = "target_context"; return; }
        why = measure(m, r.start, r.end);
        if (why || !m.g.same(plan.g)) { conflict = "parent_mapping"; why = "parent_time_mapping_changed_repreview_no_factory"; }
    });
    auto calls = [&] { return state.hostCalls - first; };
    if (m.fault) return faultReply(f, false, calls());
    if (conflict) { drop(m); return m.fault ? faultReply(f, false, calls()) : refuse(conflict, why); }

    // The project as it was: the same tree, music and history, read again.
    // A read that failed keeps its own name: it is not a change.
    auto touched = [&]() -> const char* {
        const char* e = nullptr;
        if (!capture(c, pNow, check, r.root, e)) return e ? e : "track_tree_unavailable";
        const bool stable312=pNow.token==before.token || (fixed312 && sameBoundTree312(before,pNow));
        if (stable312 && pNow.token!=before.token) picked312=true;
        return stable312 && music.same(check) && granted(11) && sameHead(h0, now) ? nullptr : "Add_not_deferred_or_root_changed_no_Submit";
    };
    auto fail = [&](const char* error) {   // nothing was submitted
        drop(m);
        if (m.fault) return faultReply(f, false, calls());
        const bool unchanged = !touched();   // 15, line 132: the project decides, not an object we kept
        if (unchanged) clearReceipt();
        else if (!receipt.serial) { receipt.serial = requestIdNow; receipt.root = r.root; receipt.unknown = true; settle(); }
        rc::resetInPlace(plan); ++ws.refusals; wuse();
        emitCapture(f, c);
        fprintf(f, "\"ok\":false,\"factory_called\":true,\"Submit_called\":false,\"known_precommit_project_unchanged\":%s,\"receipt_preserved\":%s,\"automatic_retry\":false,\"receipt_id\":\"%016llx\",\"error\":",
                jb(unchanged), jb(receipt.serial != 0), receipt.serial);
        js(f, error); fputc(',', f); emitLedger(f); tail(f, calls());
    };
    phase(m, "host16_part_create_build", [&] { why = build(m, r.root, r.track, r.name); });
    if (m.fault) return faultReply(f, false, calls());
    if (why) return fail(why);
    if (!granted(11) || !freshProject(r.root, ws.scopeEpoch)) return fail("active_project_changed_before_private_Add");

    clearReceipt();
    receipt.serial = requestIdNow; receipt.root = r.root; receipt.created = m.primary; receipt.unknown = true;
    receipt.history = h0.history; receipt.previousEntry = h0.top.entry; receipt.previousNode = h0.top.node;
    receipt.beforeToken = before.token; receipt.musicBefore = music;
    partLabel(receipt.label, L"Codex16 empty MIDI Part ", requestIdNow);
    settle();
    uintptr_t tSubmit = 0;
    phase(m, "host16_part_create_add", [&] {
        const uintptr_t tAdd = wtarget(m.agg, "w.agg.add");
        tSubmit = wtarget(m.agg, "w.agg.submit");
        if (!tAdd || !tSubmit || !setter_guard::allowed(m.primary, m.ctx, 0, setter_guard::Fresh{m.primary, m.agg}) || !projectIsActiveRoot(r.root)) { why = "active_project_changed_before_private_Add"; return; }
        const int32_t added = reinterpret_cast<AddRemoveFn>(callAddress(tAdd))(reinterpret_cast<void*>(m.agg), reinterpret_cast<void*>(m.ctx), reinterpret_cast<void*>(m.typed)); wcall();
        if (added != 0) { why = "Part_Add_rejected_no_Submit"; return; }
        m.ours = false; ++run.ledger.eventsAdded;   // the edit object owns it now, submitted or dropped
    });
    if (m.fault) return faultReply(f, false, calls());
    if (why) return fail(why);
    if (const char* now16 = touched()) return fail(now16);
    bool submitted = false;
    phase(m, "host16_part_create_submit", [&] {
        if (!modeIsZero(m.agg) || !granted(11) || !projectIsActiveRoot(r.root)) return;
        submitted = true; ++ws.editsSubmitted; ++acount.submitted; wcall();
        reinterpret_cast<SubmitFn>(callAddress(tSubmit))(reinterpret_cast<void*>(m.agg), reinterpret_cast<void*>(r.root), receipt.label);
    });
    if (m.fault) { rc::resetInPlace(plan); return faultReply(f, submitted, calls()); }
    if (!submitted) return fail("Add_not_deferred_or_root_changed_no_Submit");

    // ── after: history, tree, music, the new Part ──
    const bool hOk = headAfter(h0, h1);
    const bool owned = hOk && ownStep(h0, h1, receipt.label);
    receipt.applied = owned; receipt.unknown = !owned;
    if (owned) { receipt.entry = h1.top.entry; receipt.node = h1.top.node; }
    const char* readWhy = nullptr;
    const bool captured = freshProject(r.root, ws.scopeEpoch) && capture(c, pNow, check, r.root, readWhy, m.primary);
    const char* oldWhy = !captured ? (readWhy ? readWhy : "after_state_unreadable") : inserted(before, pNow, r.track, m.primary, fixed312, picked312);
    if (!oldWhy && !music.same(check)) oldWhy = "existing_midi_content_changed";
    Attached a;
    if (captured) {
        phase(m, "host16_part_create_readback", [&] {
            readAttached(a, m, r.track, r.name);
            if (!a.node) return;
            using GetTime = double (*)(void*, void*);
            const uintptr_t generic = m.primary + ttp::kGeneric;
            const uintptr_t gStart = ftarget(kArrangeTable, generic, "a.part.MMidiPartEvent.getStart"), gLength = ftarget(kTimeTable, generic, "pc.part.getLength");
            if (!gStart || !gLength) { a.why = "part_getter_call_gate_refused"; return; }
            a.t.formalStart = reinterpret_cast<GetTime>(callAddress(gStart))(reinterpret_cast<void*>(generic), reinterpret_cast<void*>(m.ctx)); wcall();
            a.t.formalLength = reinterpret_cast<GetTime>(callAddress(gLength))(reinterpret_cast<void*>(generic), reinterpret_cast<void*>(m.ctx)); wcall();
            if (!a.why && !pc::detachedExact(m.g, a.t)) a.why = "new_part_place_or_length_differs";
        });
        // The state a later Undo is compared with. Counted with the new Part, unlike `check`.
        if (!m.fault && !inventory(receipt.musicAfter)) receipt.afterToken = pNow.token;
    }
    receipt.afterStable = captured && !m.fault && receipt.afterToken != 0;
    drop(m);
    rc::resetInPlace(plan);
    if (m.fault) return faultReply(f, true, calls());
    receipt.verified = owned && receipt.afterStable && !oldWhy && !a.why;
    fold16::confirmSubmit222(h0,h1,receipt.label,receipt.verified && oneNewStep(h0,h1));
    if (receipt.verified) { ++acount.verified; noteOwned(h1); }
    wuse();
    emitCapture(f, c);
    fprintf(f, "\"ok\":%s,\"factory_called\":true,\"Submit_called\":true,\"one_original_Add\":true,\"native_history_owned\":%s,\"effect_verified\":%s,\"new_Part_ref\":\"%llx\",\"new_Part_child_count\":",
            jb(receipt.verified), jb(owned), jb(receipt.verified), U64(m.primary + ttp::kGeneric));
    if (a.children < 0) fputs("null", f); else fprintf(f, "%d", a.children);
    fprintf(f, ",\"old_known_music_Audio_tree_selection_preserved\":%s,\"receipt_id\":\"%016llx\",\"receipt_preserved\":true,\"automatic_retry\":false,", captured ? jb(!oldWhy && !picked312) : "null", receipt.serial);
    if (fixed312 && picked312) fprintf(f,"\"bound_track_ref\":\"%llx\",\"display_selection_changed\":true,\"old_known_music_Audio_tree_preserved\":%s,",
        U64(r.track+ttp::kGeneric),captured ? jb(!oldWhy) : "null");
    fprintf(f, "\"postcondition_diagnostics\":{\"before_tree_visited\":%u,\"after_tree_visited\":", before.count);
    if (captured) fprintf(f, "%u", pNow.count); else fputs("null", f);
    fprintf(f, ",\"old_protected_verified\":%s,\"empty_attached_evaluated\":%s,\"empty_attached_verified\":%s,\"effect_failure\":", captured ? jb(!oldWhy) : "null", jb(a.read), a.read ? jb(!a.why) : "null");
    js(f, oldWhy ? oldWhy : a.why);
    fputs(",\"expected_endpoint_frame\":", f); emitEndpoints(f, m.g.start, m.g.seconds(), m.g.localStart, m.g.length, m.g.end);
    fputs(",\"actual_endpoint_frame\":", f);
    if (a.read) emitEndpoints(f, a.t.formalStart, a.t.formalLength, a.t.storedStart, a.t.storedLength, a.t.formalStart + a.t.formalLength); else fputs("null", f);
    fputs("},", f);
    emitGeometry(f, m.g, r.start, r.end, r.allow);
    fputs("\"creation_binding\":",f);
    if (receipt.verified && a.bound && a.data && owned) {
        fprintf(f,"{\"history_token\":\"%016llx\",\"data_token\":\"%llx\",\"content_token\":\"%016llx\"},",
                U64(h1.token),U64(a.data),U64(a.content));
    } else fputs("null,",f);
    fprintf(f, "\"new_detached_Data_observed\":%s,\"new_detached_Data_token\":\"%llx\",\"current_tree\":", jb(m.data != 0), U64(m.data));
    if (a.node) {   // the new Part's row (15 prints the whole tree; the tracks read does that here)
        uint32_t path[tr::kMaxDepth + 2] = {}; const unsigned depth = nodePath(tr::snaps[1], *a.node, path);
        fprintf(f, "[{\"event_ref\":\"%llx\",\"parent_event_ref\":\"%llx\",\"native_concrete_class_verified\":true,\"native_class_family\":\"midi_part\",\"event_path\":[",
                U64(m.primary + ttp::kGeneric), U64(r.track + ttp::kGeneric));
        for (unsigned i = 0; i < depth; ++i) fprintf(f, "%s%u", i ? "," : "", path[i]);
        fprintf(f, "],\"name_complete\":%s,\"name\":", jb(a.node->nameOk && !a.node->nameTruncated)); jw(f, r.name); fputs("}]", f);
    } else fputs("null", f);
    fputs(",\"error\":", f);
    js(f, receipt.verified ? nullptr : !owned ? "submitted_history_ownership_unknown_no_replay" : !receipt.afterStable ? "after_frame_incomplete_or_changed_no_replay" : "new_empty_Part_or_protected_content_unverified_no_replay");
    fputs(",\"label\":", f); jw(f, receipt.label); fputs(",\"undo_route_16\":\"Edit|Undo command (host native)\",\"project_touched\":true,", f);
    emitLedger(f); tail(f, calls());
}

// ── inspect / retain / undo / abandon ──
static bool musicIs(const Inventory& want) { static Inventory now16; rc::resetInPlace(now16); return want.ready && !inventory(now16) && want.same(now16); }
struct UndoSubject { const Receipt* receipt; const History* before; U64 serial; };
static bool stillCurrent(uintptr_t root, const void* context) {
    const auto& s = *static_cast<const UndoSubject*>(context); const Receipt& r = *s.receipt;
    return s.serial && r.serial == s.serial && r.root == root && r.applied && onTop(r, *s.before) &&
           readTree(pNow, root) && pNow.token == r.afterToken && musicIs(r.musicAfter);
}
static void opControl(FILE* f, const char* op, bool inspect) {
    auto refuse = [&](const char* why) {
        fputs("\"write_attempted\":false,\"mutation_submitted\":false,\"receipt_modified\":false,\"history_command_called\":false,", f); refuse15(f, why);
    };
    const char* a = argsOf(op); char body[200] = {}; const char* action = "inspect";
    if (!inspect) {
        if (!a || !*a) return refuse("explicit_receipt_control_required");
        const char* suffix = strrchr(a, ':');
        if (!suffix || strncmp(suffix, ":action=", 8) || (strcmp(suffix + 8, "undo") && strcmp(suffix + 8, "retain") && strcmp(suffix + 8, "abandon")) || static_cast<size_t>(suffix - a) >= sizeof(body))
            return refuse("explicit_undo_retain_or_abandon_action_required");
        memcpy(body, a, static_cast<size_t>(suffix - a)); action = suffix + 8; a = body;
    }
    unsigned pid = 0; U64 root = 0, serial = 0;
    if (!parsePlanControl(a, "receipt_id", pid, root, serial) || pid != GetCurrentProcessId() || !receipt.serial || receipt.serial != serial || receipt.root != static_cast<uintptr_t>(root))
        return refuse("expected_PID_root_owned_receipt_mismatch_no_control");
    Receipt& r = receipt;
    static Registry g; static History h, h1; static TransportMemory t;
    const bool active = guardedRegistry(g) && g.activeRoot == r.root;
    if (!strcmp(action, "retain")) {   // metadata only: later edits do not matter (15)
        if (!active) return refuse("owned_project_inactive_no_control");
        if (!r.applied || r.unknown) return refuse("creation_history_ownership_unknown_no_control");
        if (!r.verified) return refuse("known_creation_effect_unverified_no_Retain_inspect_owned_Undo_eligibility");
        const U64 part = r.created + ttp::kGeneric; clearReceipt(); ++acount.released;
        fprintf(f, "\"ok\":true,\"receipt_id\":\"%016llx\",\"new_Part_ref\":\"%llx\",\"receipt_released\":true,\"receipt_modified\":true,\"known_original_creation_effect_verified\":true,"
                   "\"metadata_only\":true,\"history_entries\":0,\"history_command_called\":false,\"mutation_submitted\":false,\"project_content_changed\":false,\"current_Part_content_reverified\":false,\"saved\":false,\"host_calls_this_request\":0}", serial, part);
        return;
    }
    const bool history = active && guardedHistory(h, r.root) && onTop(r, h);
    const bool treeRead = active && r.afterStable && readTree(pNow, r.root);
    const char* const unread = active && r.afterStable && !treeRead ? (pNow.error ? pNow.error : "track_tree_unavailable") : nullptr;
    const bool exact = treeRead && pNow.token == r.afterToken && musicIs(r.musicAfter);
    const bool undoEligible = r.applied && !r.unknown && !r.undoAttempted && history && exact;
    if (inspect) {
        fprintf(f, "\"ok\":true,\"read_only\":true,\"receipt_id\":\"%016llx\",\"new_Part_ref\":\"%llx\",\"submitted_result_unknown\":%s,\"effect_verified\":%s,\"active_owned_root\":%s,\"two_complete_snapshots_stable\":%s,"
                   "\"exact_owned_history_top_state1\":%s,\"full_after_snapshot_matches\":%s,\"exclusive_pending_owner\":true,\"Undo_eligible\":%s,\"Retain_eligible\":%s,\"history_command_called\":false,\"receipt_modified\":false,\"host_calls_this_request\":0}",
                r.serial, U64(r.created ? r.created + ttp::kGeneric : 0), jb(r.unknown), jb(r.verified), jb(active), jb(exact), jb(history), jb(exact), jb(undoEligible), jb(active && r.applied && !r.unknown && r.verified));
        return;
    }
    if (!strcmp(action, "abandon")) {   // needs no active project (15)
        if (!r.unknown || r.applied) return refuse("abandon_requires_an_unknown_unapplied_receipt");
        const U64 part = r.created ? r.created + ttp::kGeneric : 0; clearReceipt(); ++acount.released;
        fprintf(f, "\"ok\":true,\"receipt_released\":true,\"history_command_called\":false,\"native_mutation_not_claimed\":true,\"may_have_created_an_untracked_Part\":true,\"untracked_new_Part_ref\":\"%llx\","
                   "\"no_automatic_undo\":true,\"no_automatic_retry\":true,\"saved\":false,\"next_step\":\"The Part at untracked_new_Part_ref may exist and is no longer owned by this bridge. Delete it manually if unwanted, or reopen the project. This action does not restore the pre-create snapshot.\","
                   "\"owned_project_active_at_abandon\":%s,\"untracked_Part_ref_is_a_stale_hint_when_that_is_false\":true,\"host_calls_this_request\":0}", part, jb(active));
        return;
    }
    if (!needLevel(f, 11)) return;
    if (!undoEligible)
        return refuse(!active ? "owned_project_inactive_no_control" : !r.applied || r.unknown ? "creation_history_ownership_unknown_no_control" :
                      !history ? "owned_history_top_state_changed_no_control" : unread ? unread : "created_Part_or_protected_snapshot_changed_no_control");
    if (const char* why = hostCallRefusal()) return refuse(why);
    if (const char* busy = hostTaken(h)) return busy15(f, busy);
    guardedTransportMemory(t, r.root);   // the shared Undo command compares it itself
    gateLogReset();
    const U64 first = state.hostCalls;
    static CmdRun u; bool faulted = false;
    const UndoSubject evidence{&r, &h, r.serial};
    const CommandSubject subject{stillCurrent, &evidence, "created_Part_or_protected_snapshot_changed_no_control"};
    undoTop16(u, faulted, h, t, pNow.token, &subject);
    if (u.attempted) { r.undoAttempted = true; r.unknown = true; r.applied = false; }
    const bool back = !faulted && u.executed && headAfter(h, h1) && confirmMove(u, h, h1, true, false) && h1.top.entry == r.previousEntry &&
                      h1.top.node == r.previousNode && h1.redo.entry == r.entry && sameLabel(h1.redo, r.label);
    const bool restored = back && readTree(pNow, r.root) && pNow.token == r.beforeToken && musicIs(r.musicBefore);
    if (restored) {
        if (granted(11)) prove(ws.stepRung[11], r.root);   // the W12 proof: a W11 edit undone to the exact prior project
        ++acount.undone;
        if (Owned* o = ownedEntry(h, h.top)) o->undoWitness = h1.token;
    }
    wuse();
    fprintf(f, "\"ok\":%s,\"Undo_called\":%s,\"native_Undo_return\":%s,\"new_Part_removed_and_original_snapshot_restored\":%s,\"receipt_preserved\":%s,\"automatic_retry\":false,\"saved\":false,\"error\":",
            jb(restored), jb(u.attempted), jb(u.executed), jb(restored), jb(!restored));
    js(f, restored ? nullptr : faulted ? "read_chain_guarded_fault_during_host_call" : !u.attempted ? (pNow.error ? pNow.error : u.why ? u.why : "owned_part_Undo_not_dispatched") : "owned_Undo_result_unknown_or_restore_unverified_no_replay");
    fprintf(f, ",\"undo_route\":\"Edit|Undo command (host native)\",\"history_back_at_previous_entry\":%s,\"result_unknown\":%s,\"project_touched\":%s,\"host_calls_this_request\":%llu,",
            jb(back), jb(u.attempted && !restored), jb(u.attempted), state.hostCalls - first);
    emitLevelMembers(f); fputc('}', f);
    if (restored) clearReceipt();
}

static bool is(const char* op, size_t n, const char* name) { return strlen(name) == n && !memcmp(name, op, n); }
static bool owns(const char* op, size_t n) {
    return is(op, n, "preview_create_midi_part") || is(op, n, "create_midi_part") || is(op, n, "control_created_midi_part") || is(op, n, "inspect_created_midi_part_receipt");
}
static void dispatch(FILE* f, const char* op, size_t n) {
    if (is(op, n, "preview_create_midi_part")) return opPreview(f, op);
    if (is(op, n, "create_midi_part")) return opCreate(f, op);
    opControl(f, op, is(op, n, "inspect_created_midi_part_receipt"));
}
}}  // namespace p5::create33
