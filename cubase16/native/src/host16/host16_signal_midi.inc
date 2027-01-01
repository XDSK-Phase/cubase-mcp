// Lane "signal": the MIDI routing writes of 15 (midi-track-io.inc, midi-output-routing.inc, vst-instrument-routing.inc), same names, order and members.
// Included inside mw after host16_signal_sidechain.inc; the walk is captureMidi of host16_midi_routing.inc, read twice.
//   * set_midi_track_io: clear(input port), connect(input port, source), then the track's own channel setter. Only what differs is called.
//   * output: clear(output port) once, then connect(output port, target) in the requested order. 15 has no history step for either; the way
//     back is the same request with the former list, which every reply carries (before_connections).
//   * a refused connect after a clear is answered ok:false with the state read back, as on 15. Nothing is repeated.
// Every refusal below is one of 15's; docs/refusals.md names file and line.
namespace p4 {
static bool midiTrackIoOpen() {
#ifdef HOST16_SIGNAL_TEST_MIDI_IO
    return HOST16_SIGNAL_TEST_MIDI_IO();   // offline harness only
#else
    return sg::kMidiTrackIoObserved;
#endif
}
static bool midiOutputOpen() {
#ifdef HOST16_SIGNAL_TEST_MIDI_OUTPUT
    return HOST16_SIGNAL_TEST_MIDI_OUTPUT();   // offline harness only
#else
    return sg::kMidiOutputObserved;
#endif
}
// history: only the output routing asks for an idle history without open receipts (15: midi-output-routing.inc:14, 27); the track I/O of 15 asks for neither.
static bool midiHeld(const Request& q, bool history) {   // as contextHeld, without the mixer's channel handles: this request names a track, not a channel
    return wr::freshProject(q.root, ms.grantEpoch) && (!history || (!wr::moves11::peerPending() && wr::guardedHistory(wH1, q.root) && !wH1.busy && wH1.token == wH0.token));
}
static bool midiMayCall(const Request& q, bool history) {
    mcheck();
    return ms.level >= 1 && ms.grantEpoch == state.scopeEpoch && !hostCallRefusal() && midiHeld(q, history);
}
static bool midiEnter(FILE* f, const Request& q, const char* project, bool history) {
    if (q.pid != GetCurrentProcessId()) { mrefuse(f, project); return false; }
    if (const char* why = hostCallRefusal()) { mrefuse(f, why); return false; }
    gateLogReset();
    if (!guardedRegistry(wReg)) { if (wReg.identityMismatch) latch("4_registry", wReg.error); mrefuse(f, wReg.error ? wReg.error : project); return false; }
    if (wReg.activeRoot != q.root || !wr::freshProject(q.root, ms.grantEpoch)) { mrefuse(f, project); return false; }
    if (history) {
        if (wr::moves11::peerPending()) { mrefuse(f, "CAS_snapshot_or_pending_receipts_changed_no_execution"); return false; }
        if (!wr::guardedHistory(wH0, q.root)) {
            if (wH0.mismatch) latch("w1_history", wH0.error);
            wH0.error && !strcmp(wH0.error, "history_changed_during_read") ? mbusy(f, wH0.error) : mrefuse(f, wH0.error); return false;
        }
        if (wH0.busy) { mrefuse(f, "history_unavailable_or_busy"); return false; }
    }
    return true;
}
static const char* midiTwice(const Request& q, MidiView view, MidiFrame& m) {
    try {
        mx::resetRequest(); mx::bReset();
        m = MidiFrame{}; MidiFrame again;
        if (const char* e = captureMidi(q, view, m)) return e;
        if (const char* e = captureMidi(q, view, again)) return e;
        return m == again ? nullptr : "MIDI_routing_changed_during_read";
    } catch (...) { return "p4_snapshot_allocation_failed"; }
}
static const char* guardedMidi(const Request& q, MidiView view, MidiFrame& m) {
    const char* why = nullptr;
    auto body = [&] { NativeRegionCacheScope regions; why = midiTwice(q, view, m); };
    if (!H16_GUARD(body, "host16_signal_midi_read")) why = "read_chain_guarded_read_fault";
    if (mx::mismatch) { latch("mixer_write", mx::mismatchWhy ? mx::mismatchWhy : "mixer_read_identity_mismatch"); mdrop("mixer_identity_mismatch"); }
    return why;
}
static std::vector<uintptr_t> refsOf(const MidiPort& p) { std::vector<uintptr_t> v; for (const auto& x : p.peers) v.push_back(x.ref); return v; }
static bool sameSet(std::vector<uintptr_t> a, std::vector<uintptr_t> b) { std::sort(a.begin(), a.end()); std::sort(b.begin(), b.end()); return a == b; }
static uintptr_t channelSetter() {
    namespace fx = host16::fixed; const auto* row = fx::find(sg::kFixed, "mi.channel"); ++gateLog.checked;
    const auto r = fx::usable(*row) ? fx::check(state.base, row, [](uintptr_t a) { return rc::imageClass(state.report.image, a) == rc::AddressClass::ImageCode; }, Reader{}) : fx::FixedResult{};
    if (r.ok) return state.base + row->rva;
    if (!gateLog.id) { gateLog.id = row->id; gateLog.why = r.why; }
    return 0;
}
// 15 asks an input port for its class (midi-track-routing-read-core.hpp:32) but an output port only for the two functions in its own table
// (midi-output-routing.inc:29): the output of a track is a PCollectPort or a PMidiOutput. So the class of an output row is that of the port itself.
static uintptr_t portTarget(uintptr_t port, const char* id, bool output) {
    const auto* row = signalRow(id); static rc::RttiView own; uintptr_t vt = 0;
    if (!output || !row || !port || !rdv(port, vt) || !vtableAddressOk(vt) || !(own = rc::rttiOfVtable(state.report.image, vt, Reader{})).ok || own.thisOffset) return signalTarget(port, id);
    calls::CallTarget e = *row; e.rttiClass = own.name; e.vtableRva = vt - state.base;
    return gated(port, id, &e);
}
// One request against the track's ports. The calls stop at the first one the host refuses.
struct PortEdit { bool history = false, output = false, replace = false, setChannel = false; const char *clearId = nullptr, *connectId = nullptr; uintptr_t port = 0, data = 0; std::vector<uintptr_t> targets; int32_t channel = -2; };
struct PortResult { bool cleared = false, clearOk = false, accepted = true; unsigned connects = 0; };
static bool portCalls(const Request& q, MidiView view, const MidiFrame& before, const PortEdit& e, PortResult& r) {
    wCall = Call{}; r = PortResult{};
    auto body = [&] {
        NativeRegionCacheScope regions;
#ifdef HOST16_READ_CHAIN_TEST_STEP
        HOST16_READ_CHAIN_TEST_STEP("mixer_write_before_calls");
#endif
        MidiFrame fresh;
        if (!midiMayCall(q, e.history) || midiTwice(q, view, fresh) || mx::mismatch || !(fresh == before)) { wCall.stale = true; return; }
        const uintptr_t clear = e.replace ? portTarget(e.port, e.clearId, e.output) : 0, connect = e.replace && !e.targets.empty() ? portTarget(e.port, e.connectId, e.output) : 0, set = e.setChannel ? channelSetter() : 0;
        if ((e.replace && (!clear || (!e.targets.empty() && !connect))) || (e.setChannel && !set)) { wCall.gate = true; return; }
        auto counted = [&](bool ok) { ++wCall.calls; mcall(); return ok; };
        wCall.called = true; ++ms.setterCalls;
        if (e.replace) {
            r.cleared = true;
            r.accepted = r.clearOk = counted(reinterpret_cast<bool (*)(void*)>(callAddress(clear))(reinterpret_cast<void*>(e.port)));
            for (size_t i = 0; r.accepted && i < e.targets.size(); ++i) {
                ++r.connects;
                r.accepted = counted(reinterpret_cast<bool (*)(void*, void*)>(callAddress(connect))(reinterpret_cast<void*>(e.port), reinterpret_cast<void*>(e.targets[i])));
            }
        }
        if (r.accepted && e.setChannel) r.accepted = counted(reinterpret_cast<bool (*)(void*, int32_t)>(callAddress(set))(reinterpret_cast<void*>(e.data), e.channel));
    };
    return H16_GUARD(body, "host16_signal_midi_call");
}
static void emitRefs(FILE* f, const std::vector<uintptr_t>& v) {
    fputc('[', f); for (size_t i = 0; i < v.size(); ++i) fprintf(f, "%s\"%llx\"", i ? "," : "", static_cast<unsigned long long>(v[i])); fputc(']', f);
}
static FILE* midiJournal(const Request& q, unsigned long long id, const char* kind, const MidiFrame& m, const PortEdit& e, bool& durable) {
    // 15 keeps no journal for these two writes, so a missing one is reported (journal_complete:false) and stops nothing
    const wchar_t* jp = journalPath(); FILE* j = nullptr; durable = true;
    if (!jp || _wfopen_s(&j, jp, L"ab") || !j) { ++ms.journalFailures; durable = false; if (_wfopen_s(&j, L"NUL", L"ab") || !j) return nullptr; }
    fprintf(j, "{\"request\":%llu,\"kind\":\"%s\",\"host\":\"cubase16\",\"phase\":\"before\",\"pid\":%u,\"root\":\"%llx\",\"track_ref\":\"%llx\",\"channel\":%d,\"input\":", id, kind, q.pid,
            static_cast<unsigned long long>(q.root), static_cast<unsigned long long>(q.track), m.channel);
    emitRefs(j, refsOf(m.input)); fputs(",\"output\":", j); emitRefs(j, refsOf(m.output)); fputs(",\"requested\":", j); emitRefs(j, e.targets);
    fprintf(j, ",\"requested_channel\":%d}\n", e.channel);
    durable = journalCommit(j) && durable; return j;
}
static bool journalDone(FILE* j, unsigned long long id, const char* kind, bool good) {
    fprintf(j, "{\"request\":%llu,\"kind\":\"%s\",\"phase\":\"after\",\"calls\":%u,\"postconditions_verified\":%s}\n", id, kind, wCall.calls, jb(good));
    const bool durable = journalCommit(j); fclose(j); muse(); return durable;
}
static constexpr char kMidiFault[] = "\"attempted\":true,\"submitted\":true,\"mutation_submitted\":true,\"effect_verified\":false";
static constexpr char kMidiNoCall[] = "\"attempted\":false,\"submitted\":false,\"mutation_submitted\":false,\"effect_verified\":false";
static void emitChannel(FILE* f, int32_t channel) { if (channel == -1) fputs("\"any\"", f); else fprintf(f, "%d", channel + 1); }

// Only the selected output set, source and device identity. Do not retain
// pointers or pin unrelated ports, channel numbers, labels, counters or history.
static uint64_t outputIdentity(const Request& q,const MidiFrame& m,bool input314) {
    Hash h;
    const auto& route=input314 ? m.input : m.output;
    h.add(q.root); h.add(q.track); h.add(m.data); h.add(route.self.ref);
    // port() bounds the connection array at 64. Order is not significant (sameSet).
    uint64_t keys[64]; unsigned n=0;
    for (const auto& p:route.peers) {
        Hash k; k.add(p.ref); k.add(p.owner); k.add(p.vt); k.add(p.bus);
        if (n < 64) keys[n++]=k.h;
    }
    std::sort(keys,keys+n);
    h.add(n); h.bytes(keys,n*sizeof(uint64_t));
    return h.h;
}
static bool selectedOwnersHeld(const MidiFrame& before,const MidiFrame& after) {
    if (before.data!=after.data) return false;
    for (const auto& link:after.output.peers) {
        auto connected=[&](const MidiPeer& p){return p.ref==link.ref;};
        auto a=std::find_if(before.dest.begin(),before.dest.end(),connected);
        if (a==before.dest.end()) continue;  // existing connection outside this catalog
        auto b=std::find_if(after.dest.begin(),after.dest.end(),connected);
        if (b==after.dest.end() || a->owner!=b->owner || b->owner!=link.owner ||
            a->vt!=b->vt || b->vt!=link.vt || a->bus!=b->bus || b->bus!=link.bus ||
            a->instrument!=b->instrument || a->slot!=b->slot || a->insert!=b->insert || a->mod461!=b->mod461 ||
            (a->mod461 && (a->channels!=b->channels || b->channels!=link.channels)) ||
            (a->insertController && a->insertController!=b->insertController) ||
            (a->formalTrack && (a->formalTrack!=b->formalTrack || a->formalData!=b->formalData))) return false;
    }
    return true;
}
static void setMidiIO(FILE* f, Text wire, unsigned long long id) {
    static constexpr char kind[] = "midi_track_io", kProject[] = "expected_active_project_mismatch";
    if (!needMixerLevel(f)) return;
    Request q; uintptr_t source = 0; bool setInput = false; int32_t channel = -2;
    if (!scope(wire, q) || !take(wire, ":track_ref=") || !digits(wire, q.track, 16)) return mrefuse(f, "fresh_PID_root_MIDI_track_required");
    if (!take(wire, ":input=")) return mrefuse(f, "explicit_input_and_output_channel_required");
    if (!take(wire, "keep")) { setInput = true; if (!take(wire, "none") && !digits(wire, source, 16)) return mrefuse(f, "invalid_MIDI_input_port"); }
    if (!take(wire, ":channel=")) return mrefuse(f, "explicit_input_and_output_channel_required");
    if (take(wire, "any")) channel = -1;
    else if (!take(wire, "keep")) { unsigned n = 0; if (!digits(wire, n) || n > 16) return mrefuse(f, "output_channel_must_be_1_to_16_or_any"); channel = static_cast<int32_t>(n) - 1; }
    uint64_t expectedOutput = 0;
    const bool bound = take(wire, ":output_identity=");
    if (bound && !digits(wire,expectedOutput,16,true)) return mrefuse(f, "explicit_input_and_output_channel_required");
    uint64_t previousInput=0;
    int32_t previousChannel=-2;
    const bool checkInput=bound && setInput && take(wire,":input_before=");
    if (checkInput && !digits(wire,previousInput,16,true)) return mrefuse(f,"invalid_MIDI_track_IO_scope");
    if (bound && channel!=-2 && take(wire,":channel_before=")) {
        if (take(wire,"any")) previousChannel=-1;
        else {
            unsigned n=0;
            if (!digits(wire,n) || n>16) return mrefuse(f,"invalid_MIDI_track_IO_scope");
            previousChannel=static_cast<int32_t>(n)-1;
        }
    }
    if (!wire.empty()) return mrefuse(f, "explicit_input_and_output_channel_required");
    if (!midiEnter(f, q, kProject, false)) return;
    static MidiFrame before, after;
    if (const char* why = guardedMidi(q, MidiView::IO, before)) return refuseWhy(f, "MIDI_input_or_output_channel_snapshot_unavailable", why);
    if (bound && (before.outputLink.why || before.output.peers.size()>64 || outputIdentity(q,before)!=expectedOutput))
        return mrefuse(f,"MIDI_output_target_changed_before_track_IO_no_execution");
    if (source && std::none_of(before.sources.begin(), before.sources.end(), [&](const MidiPeer& p) { return p.ref == source; }))
        return mrefuse(f, "requested_input_port_not_in_current_MIDI_sources");
    PortEdit e; e.clearId = "mi.port.in.clear"; e.connectId = "mi.port.in.connect"; e.port = before.input.self.ref; e.data = before.data; e.channel = channel;
    if (source) e.targets.push_back(source);
    e.replace = setInput && !sameSet(refsOf(before.input), e.targets); e.setChannel = channel != -2 && channel != before.channel;
    // User takeover between the output operation and this request. A cell
    // already at the target needs no call and does not block its neighbour.
    const bool inputMoved=checkInput && e.replace && outputIdentity(q,before,true)!=previousInput;
    const bool channelMoved=previousChannel!=-2 && e.setChannel && before.channel!=previousChannel;
    const bool moved=inputMoved || channelMoved;
    const bool any = !moved && (e.replace || e.setChannel);
    PortResult r; bool known = true, good = !moved, durable = true;
    if (any) {
        FILE* j = midiJournal(q, id, kind, before, e, durable); if (!j) return mrefuse(f, "p4_snapshot_allocation_failed");
        if (!portCalls(q, MidiView::IO, before, e, r)) return callFault(f, j, kind, id, wCall.called ? kMidiFault : kMidiNoCall);
        if (!wCall.called) return notCalled(f, j, kind, id, "MIDI_input_or_output_channel_snapshot_unavailable");
        ++ms.writes;
        known = !guardedMidi(q, MidiView::IO, after);
        good = r.accepted && known && after.primary == before.primary && after.output.self.ref == before.output.self.ref && sameSet(refsOf(after.output), refsOf(before.output)) &&
               (!bound || (!after.outputLink.why && after.output.peers.size()<=64 && outputIdentity(q,after)==expectedOutput)) &&
               (!setInput || sameSet(refsOf(after.input), e.targets)) && (channel == -2 || after.channel == channel);
        if (good) { ++ms.verified; }
        durable = journalDone(j, id, kind, good) && durable;
    }
    const MidiFrame& now = any ? after : before;
    fprintf(f, "\"ok\":%s,\"operation\":\"set_midi_track_io\",\"effect_verified\":%s,\"attempted\":%s,\"submitted\":%s,\"mutation_submitted\":%s,\"noop\":%s,\"result_unknown\":%s,\"journal_complete\":%s,\"track_ref\":\"%llx\",\"output_channel\":",
            jb(good), jb(good), jb(any), jb(any), jb(any), jb(!any && !moved), jb(!known), jb(durable), static_cast<unsigned long long>(q.track));
    if (known) {
        emitChannel(f, now.channel); fputs(",\"MIDI_input_routing\":", f); emitPort(f, now.input); fputs(",\"MIDI_output_routing\":", f); emitOutput(f, now);
        fputs(",\"available_input_ports\":[", f); size_t i = 0; for (const auto& p : now.sources) { if (i++) fputc(',', f); emitPeer(f, p); } fputc(']', f);
    } else fputs("null,\"MIDI_input_routing\":null,\"MIDI_output_routing\":null", f);
    fputs(",\"before_output_channel\":", f); emitChannel(f, before.channel); fputs(",\"before_connections\":", f); emitRefs(f, refsOf(before.input));
    if (moved) fprintf(f,",\"error\":\"MIDI_track_IO_changed_before_assignment\",\"input_changed\":%s,\"channel_changed\":%s,\"submit_count\":0,\"automatic_retry_allowed\":false",jb(inputMoved),jb(channelMoved));
    else if (!good) fputs(",\"error\":\"MIDI_routing_write_not_verified_read_current_state_before_retrying\"", f);
    fprintf(f, ",\"native_Undo_claimed\":false,\"host_calls_this_request\":%u,", any ? wCall.calls : 0u); emitLevel(f); fprintf(f, ",\"project_touched\":%s,\"host_verified_on_build\":false}", jb(any));
}

static void setMidiOutput(FILE* f, const char* op, Text wire, MidiView view, unsigned long long id) {
    static constexpr char kind[] = "midi_output_routing";
    if (!needMixerLevel(f)) return;
    Request q; uint64_t token = 0; PortEdit e; e.history = e.output = e.replace = true; e.clearId = "mi.port.out.clear"; e.connectId = "mi.port.out.connect";
    if (!scope(wire, q) || !take(wire, ":track_ref=") || !digits(wire, q.track, 16)) return mrefuse(f, "explicit_PID_root_track_and_canonical_request_required");
    if (view == MidiView::Instruments && take(wire,":track_bindings=1")) view = MidiView::BoundInstruments;
    if (!take(wire, ":snapshot=")) return mrefuse(f, "explicit_PID_root_track_and_canonical_request_required");
    size_t n = 0;   // the digest is printed with leading zeros
    for (; n < wire.size() && n < 16; ++n) { const char c = wire[n]; const int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1; if (d < 0) break; token = token << 4 | static_cast<unsigned>(d); }
    wire.remove_prefix(n);
    const bool scoped314 = take(wire,":output_scope=");
    uint64_t source314=0, prior314=0;
    std::vector<uint64_t> ports314;
    if (scoped314) {
        if (!digits(wire,source314,16,true) || !take(wire,",") || !digits(wire,prior314,16,true))
            return mrefuse(f,"invalid_MIDI_output_scope");
        while (take(wire,",")) {
            uint64_t key=0;
            if (!digits(wire,key,16,true)) return mrefuse(f,"invalid_MIDI_output_scope");
            ports314.push_back(key);
        }
    }
    if (!n || !take(wire, ":destinations=")) return mrefuse(f, "explicit_PID_root_track_and_canonical_request_required");
    if (!take(wire, "none")) do { uintptr_t ref = 0; if (!digits(wire, ref, 16)) return mrefuse(f, "canonical_destinations_required"); e.targets.push_back(ref); } while (take(wire, ","));
    if (!wire.empty()) return mrefuse(f, "canonical_destinations_required");
    if (!midiEnter(f, q, "expected_active_root_mismatch", true)) return;
    static MidiFrame before, after;
    if (const char* why = guardedMidi(q, view, before)) return refuseWhy(f, "two_complete_snapshots_differ", why);
    if (before.outputLink.why) return refuseWhy(f, "routing_state_incomplete", before.outputLink.why);
    for (const auto ref:e.targets) if (before.conflicts461(ref))
        return mrefuse(f,"MIDI_destination_port_or_slot_conflict_no_execution");
    if (scoped314) {
        if (ports314.size()!=e.targets.size()) return mrefuse(f,"invalid_MIDI_output_scope");
        auto changed314=[&] {
            fprintf(f,"\"track_ref\":\"%llx\",\"submitted\":false,\"submit_count\":0,\"automatic_retry_allowed\":false,\"current_output_routing\":",
                    static_cast<unsigned long long>(q.track));
            emitOutput(f,before); fputc(',',f);
            mrefuse(f,"MIDI_output_or_target_changed_before_assignment");
        };
        if (sourceScope314(q,view,before,token)!=source314) return changed314();
        for (size_t i=0;i<e.targets.size();++i) {
            auto dest=std::find_if(before.dest.begin(),before.dest.end(),[&](const MidiPeer& p){return p.ref==e.targets[i];});
            if (dest==before.dest.end() || destinationScope314(source314,*dest)!=ports314[i]) return changed314();
        }
        // The user already did this exact edit? Return the native no-op
        // only with the observed port owners. Never rewrite a different edit.
        if (sameSet(refsOf(before.output),e.targets)) {
            if (!selectedOwnersHeld(before,before)) return changed314();
        } else if (outputIdentity(q,before)!=prior314) return changed314();
    } else if (catalogDigest(q, view, before) != token) return mrefuse(f, "CAS_snapshot_or_pending_receipts_changed_no_execution");
    for (size_t i = 0; i < e.targets.size(); ++i) {   // a port the track is connected to now may always be named again (15: the original MME owners stay in the catalog)
        auto is = [&](const MidiPeer& p) { return p.ref == e.targets[i]; };
        if ((std::none_of(before.dest.begin(), before.dest.end(), is) && std::none_of(before.output.peers.begin(), before.output.peers.end(), is)) ||
            std::find(e.targets.begin(), e.targets.begin() + i, e.targets[i]) != e.targets.begin() + i) return mrefuse(f, "fresh_unique_catalog_destinations_required");
    }
    e.port = before.output.self.ref;
    const bool any = !sameSet(refsOf(before.output), e.targets); PortResult r; bool known = true, good = true, same = true, durable = true;
    if (any) {
        FILE* j = midiJournal(q, id, kind, before, e, durable); if (!j) return mrefuse(f, "p4_snapshot_allocation_failed");
        if (!portCalls(q, view, before, e, r)) return callFault(f, j, kind, id, wCall.called ? kMidiFault : kMidiNoCall);
        if (!wCall.called) return notCalled(f, j, kind, id, "expected_current_snapshot_or_protected_frame_changed");
        ++ms.writes;
        known = !guardedMidi(q, view, after) && !after.outputLink.why; same = midiHeld(q, true);
        good = r.accepted && known && after.primary == before.primary && after.output.self.ref == before.output.self.ref && sameSet(refsOf(after.output), e.targets) && sameSet(refsOf(after.input), refsOf(before.input));
        if (good) for (const auto ref:e.targets) if (after.conflicts461(ref)) { good=false; break; }
        const bool modTarget461=std::any_of(before.dest.begin(),before.dest.end(),[&](const MidiPeer& p) {
            return p.mod461 && std::find(e.targets.begin(),e.targets.end(),p.ref)!=e.targets.end();
        });
        if (good && (scoped314 || view==MidiView::BoundInstruments || modTarget461))
            good = (same || midiHeld(q,false)) && selectedOwnersHeld(before,after);
        if (good) { ++ms.verified; }
        durable = journalDone(j, id, kind, good) && durable;
    }
    const MidiFrame& now = any ? after : before;
    fprintf(f, "\"ok\":%s,\"operation\":\"%s\",\"track_ref\":\"%llx\",\"attempted\":%s,\"submitted\":%s,\"mutation_submitted\":%s,\"noop\":%s,\"effect_verified\":%s,\"clear_called\":%s,\"clear_result\":%s,\"connect_calls\":%u,"
               "\"complete_known_after\":%s,\"result_unknown\":%s,\"protected_tree_history_unchanged\":%s,\"journal_complete\":%s,\"automatic_retry\":false,\"before_connections\":",
            jb(good), op, static_cast<unsigned long long>(q.track), jb(any), jb(any), jb(any), jb(!any), jb(good), jb(r.cleared), jb(r.clearOk), r.connects, jb(known), jb(!known), jb(same), jb(durable));
    emitRefs(f, refsOf(before.output));
    if (good && now.output.peers.size()<=64)
        fprintf(f,",\"output_identity\":\"%llx\"",static_cast<unsigned long long>(outputIdentity(q,now)));
    fputs(",\"after_snapshot\":", f);
    if (known) { fprintf(f, "{\"track_ref\":\"%llx\"", static_cast<unsigned long long>(q.track)); emitCatalog(f, q, view, now); fputc('}', f); } else fputs("null", f);
    fputs(",\"error\":", f); js(f, good ? nullptr : "native_replacement_not_fully_verified_no_automatic_retry");
    fprintf(f, ",\"native_Undo_claimed\":false,\"host_calls_this_request\":%u,", any ? wCall.calls : 0u); emitLevel(f); fprintf(f, ",\"project_touched\":%s,\"host_verified_on_build\":false}", jb(any));
}

static bool signalDispatch(FILE* f, const char* op, size_t n, unsigned long long& serial) {
    const Text key(op, n), args(op + n);
    auto open = [&](bool on, const char* resolver) { if (!on) mrefuse(f, sg::kNotObserved, resolver); return on; };
    auto side = [&] { return open(sidechainWriteOpen(), sg::kSidechainResolver); };
    if (key == "inspect_plugin_sidechain_endpoints") return endpoints(f, args, serial), true;
    if (key == "inspect_plugin_sidechain_activation" && args.substr(0, 19) == ":receiver_snapshot=") return activationRead(f, args), true;
    if (key == "release_plugin_sidechain_snapshot") return releaseLease(f, args), true;
    if (key == "set_plugin_sidechain_activation") { if (side()) setActivation(f, args, ++serial); return true; }
    if (key == "prepare_plugin_sidechain_sender") { if (side()) prepareSender(f, args, ++serial); return true; }
    if (key == "assign_plugin_sidechain_send" || key == "restore_plugin_sidechain_send_destination") { if (side()) assignSender(f, args, ++serial, key[0] == 'r'); return true; }
    if (key == "set_midi_track_io") { if (open(midiTrackIoOpen(), sg::kMidiTrackIoResolver)) setMidiIO(f, args, ++serial); return true; }
    const bool mme = key == "midi_output_routing";
    if ((mme || key == "vst_instrument_output_routing") && args.find(":snapshot=") != Text::npos) {
        if (open(midiOutputOpen(), sg::kMidiOutputResolver)) setMidiOutput(f, mme ? "midi_output_routing" : "vst_instrument_output_routing", args, mme ? MidiView::MME : MidiView::Instruments, ++serial);
        return true;
    }
    return false;
}
} // namespace p4
