// R14-A (2026-12-21): inspect_tempo_map and inspect_time_grid on Cubase 16 (level 0, memory only, zero host calls).
// The 15 operation ids, the 15 plain-form reply keys in the 15 order (tempo_map.inc inspectTempoMap, time_grid.inc
// inspectTimeGrid bare branch), values from the time base read (host16_timebase_read.inc); trailing 16 members
// (replica, memory_only, host_calls_this_request 0, host_writes 0, host_verified_on_build false). The 15 argument forms
// (inspect_tempo_map:at= / to_seconds= / interp=, inspect_time_grid:quarters= / host_mapper=) are parsed with the 15
// grammar and errors, then refused by name: their answers are 15 derivations in QUARTERS from 15-only evidence.
// Included by host16_read_chain.inc inside namespace host16_read_chain, after host16_midi_read.inc.
namespace tbr {
#include "host16/host16_p7_time.inc"
// The request frame both operations share (= opReadMidiParts): latch / busy / registry signature / active root, the time
// base read in a guarded window, the signature compared after. Returns false after emitting the refusal.
static bool frame(FILE* f, const char* operation) {
    if (state.processLatched || state.hostFault) {
        fputs("\"ok\":false,\"read_only\":true,\"executed\":false,\"host_calls_this_request\":0,\"error\":\"timebase_read_refused_after_host_fault_or_exception\",\"latched\":true}", f); return false;
    }
    if (const char* busy = state.sigTicks >= 2 ? hostBusyReason() : hostUiBusyReason()) { state.lastBusy = busy; ++state.busyDeferrals; emitBusy(f); return false; }
    noteActivity(); gateLogReset();
    const RegistrySignature before = readSignature();
    static Registry g;
    if (!guardedRegistry(g)) {
        if (g.identityMismatch) latch("4_registry", g.error);
        fputs("\"ok\":false,\"read_only\":true,\"error\":", f); js(f, g.error ? g.error : "registry_unavailable"); fprintf(f, ",\"operation\":\"%s\"}", operation); return false;
    }
    if (!g.activeRoot) { fprintf(f, "\"ok\":false,\"read_only\":true,\"error\":\"no_current_project\",\"operation\":\"%s\"}", operation); return false; }
    p7Time = {g.activeRoot, g.manager, g.activeObject, state.scopeEpoch};
    resetTimeBase();
    auto body = [&] { NativeRegionCacheScope regions; readTimeBase(g.activeRoot); };
    if (!H16_GUARD(body, "host16_timebase_read")) markFault();
    if (!sameSignature(before, readSignature()) || !sameTimeFrame(p7Time)) { state.lastBusy = "project_list_changed_during_timebase_read"; ++state.busyDeferrals; emitBusy(f); return false; }
    return true;
}
static void emitTrailing(FILE* f) {
    emitTimeScope(f);
    fputs(",\"replica\":", f); emitReplicaSummary(f);
    fputs(",\"memory_only\":true,\"host_calls_this_request\":0,\"host_writes\":0,\"host_verified_on_build\":false}", f);
}
static void emitTempoOwnerPath(FILE* f) {
    const TempoSnap* s = tempo.snap;
    fputs("{\"method\":\"16: the active project's root interface (MRoot @152, vtable + RTTI) +0x60 = the tempo owner (root slot 13 = mov rdx,[rcx+60h]; lea rax,[rdx+1A8h], byte-pinned); "
          "owner: 5 vtables + RTTI MTempoTrackEvent; collection [owner+0x58] (owner slot 70 = mov rax,[rcx+58h], pinned) MTempoTrackNode with its MEventArray at +0x98 (count +0xb4, data +0xb8, "
          "pinned accessors); every element 3 vtables + RTTI MTempoEvent, next link +0x10 = the array order. No slot is called.\",\"ok\":", f);
    fputs(jb(tempo.ownerOk), f);
    fputs(",\"failed_step\":", f); js(f, tempo.ownerOk ? (tempo.nodesOk ? nullptr : tempo.nodesWhy) : tempo.why);
    fputs(",\"route\":\"root_interface_plus_0x60\",\"owner\":", f); if (s && tempo.ownerOk) jaddr(f, s->track); else fputs("null", f);
    fputs(",\"map\":", f); if (s && tempo.ownerOk) jaddr(f, s->track + tp::kMapInTrack); else fputs("null", f);
    fputs(",\"collection\":", f); if (s && tempo.nodesOk) jaddr(f, s->node); else fputs("null", f);
    fprintf(f, ",\"snapshots\":%u,\"snapshots_equal\":%s}", tempo.snapshots, jb(tempo.why == nullptr || strcmp(tempo.why, "tempo_map_changing")));
}
}  // namespace tbr

// ── inspect_tempo_map ──
static void opTempoMap(FILE* f, const char* op) {
    using namespace tbr;
    const size_t n = host_profile::operationNameLength(op);
    const char* arg = op[n] == ':' ? op + n + 1 : op + n;
    bool argumentForm = false;
    if (*arg) {   // the 15 grammar and error names (tempo_map.inc inspectTempoMap)
        char sections[128] = {};
        if (strlen(arg) >= sizeof(sections)) { fputs("\"ok\":false,\"error\":\"tempo_map_argument_too_long_refused_not_truncated\"}", f); return; }
        strncpy_s(sections, sizeof(sections), arg, sizeof(sections) - 1);
        char* cursor = sections;
        while (*cursor) {
            char* end = cursor; while (*end && *end != ',') ++end;
            const bool last = *end == 0; *end = 0;
            if (!_strnicmp(cursor, "at=", 3)) { char* tail = nullptr; const double v = strtod(cursor + 3, &tail); if (tail == cursor + 3 || !std::isfinite(v)) { fputs("\"ok\":false,\"error\":\"invalid_tempo_position\"}", f); return; } }
            else if (!_strnicmp(cursor, "to_seconds=", 11)) { char* tail = nullptr; const double v = strtod(cursor + 11, &tail); if (tail == cursor + 11 || !std::isfinite(v) || v < 0) { fputs("\"ok\":false,\"error\":\"invalid_tempo_position\"}", f); return; } }
            else if (!_strnicmp(cursor, "interp=", 7)) { if (_stricmp(cursor + 7, "host") && _stricmp(cursor + 7, "constant") && _stricmp(cursor + 7, "ramp")) { fputs("\"ok\":false,\"error\":\"unknown_tempo_interpolation\"}", f); return; } }
            else { fputs("\"ok\":false,\"error\":\"unknown_tempo_map_section\"}", f); return; }
            argumentForm = true;
            if (last) break; cursor = end + 1;
        }
    }
    if (argumentForm) {
        fputs("\"ok\":false,\"read_only\":true,\"error\":\"tempo_map_position_forms_unavailable_on_build_use_plain_form\",\"plain_form\":\"inspect_tempo_map\","
              "\"why\":\"at= / to_seconds= answer in quarters with 15 candidate derivations; on 16 the plain form returns the nodes, and read_midi_parts returns exact seconds of ticks\",\"memory_only\":true,\"host_calls_this_request\":0}", f);
        return;
    }
    if (!frame(f, "inspect_tempo_map")) return;
    if (pinFailed || !pinsChecked) {
        fputs("\"ok\":false,\"read_only\":true,\"playhead_moved\":false,\"error\":\"tempo_node_profile_unassessed\",\"profile_gate\":\"host16_timebase_profile\",\"failed_pin\":", f);
        js(f, pinFailed); fputs(",\"profile_gate_pins\":", f); emitPins(f); emitTrailing(f); return;
    }
    if (!tempo.ownerOk) {
        fputs("\"ok\":false,\"read_only\":true,\"playhead_moved\":false,\"error\":", f); js(f, tempo.why);
        fputs(",\"owner_path\":", f); emitTempoOwnerPath(f); emitTrailing(f); return;
    }
    fputs("\"ok\":true,\"read_only\":true,\"playhead_moved\":false,\"history_command_submitted\":false,\"profile_gate\":\"host16_timebase_profile:passed\",\"profile_gate_pins\":", f);
    emitPins(f);
    fprintf(f, ",\"identity_slots\":{\"method\":\"each pinned vtable slot holds the pinned function (host16_timebase_profile kSlotPins)\",\"checks\":%u,\"matched\":%u,\"all_matched\":true}", tp::kSlotPinCount, tp::kSlotPinCount);
    fputs(",\"owner_path\":", f); emitTempoOwnerPath(f);
    fputs(",\"value_source\":\"tempo_track_nodes\",\"position_basis\":\"musical_ppq\",\"beats_per_bar\":\"see inspect_time_grid (16: the signature track is read)\","
          "\"time_signature\":\"see inspect_time_grid\",\"bar_beat_positions\":\"see read_midi_parts bbt / inspect_time_grid\","
          "\"tempo_track_active\":\"derived: fast_path_mode false = the host's t2s/s2t take the tempo-map branch (tempo track on); true = fixed tempo fast_path_bpm\",\"fast_path_bpm\":", f);
    if (tempo.fixedRead && std::isfinite(tempo.bpm)) fprintf(f, "%.9g", static_cast<double>(tempo.bpm)); else fputs("null", f);
    fprintf(f, ",\"fast_path_mode\":%s,", tempo.fixedRead ? jb(tempo.fixed) : "null");
    fputs("\"fast_path_note\":\"owner+0x1b8 float (map+0x10) and owner+0x1bc byte (map+0x14), the two fields the host's slot 6 / slot 5 fast branches read. "
          "With the byte 0 the host converts through the nodes below, and this scalar is NOT the tempo at a position.\",", f);
    fprintf(f, "\"node_count\":%u,\"complete\":%s,\"curve_enum_semantics\":\"16 static (recompute 0x2772e30, t2s 0x27701b0): the int32 at node+0x60 governs the segment ENDING at that node: "
               "0 = jump (the previous node's tempo holds until this node), 1 = linear-BPM ramp from the previous node (log integral 0x276d5c0), other = the host's 0.5 s/beat fallback\","
               "\"segment_kind\":\"see per-node curve_type_raw\",\"nodes\":", tempo.nodesOk ? tempo.n : 0u, jb(tempo.nodesOk));
    emitNodes(f);
    if (!tempo.nodesOk) { fputs(",\"nodes_unavailable_why\":", f); js(f, tempo.nodesWhy); }
    // Project seconds from the active branch. In track mode a valid host cache must match bit-for-bit.
    // R16-N12 (N5): seconds are data ONLY when tempo.secondsOk. On a cache mismatch replica_seconds is null; the bridge's
    // own recompute moves under a diagnostic member whose name says it is not confirmed (never a seconds column).
    fputs(",\"replica_seconds\":", f);
    if (tempo.nodesOk && tempo.secondsOk) {
        fputc('[', f); for (unsigned i = 0; i < tempo.n; ++i) { if (i) fputc(',', f); emitDouble(f, nodeProjectSeconds(tempo.fixed, tempo.bpm, tempo.ev[i].tick, tempo.ev[i].sec)); } fputc(']', f);
    } else fputs("null", f);
    if (tempo.nodesOk && !tempo.secondsOk && tempo.secondsWhy && !strcmp(tempo.secondsWhy, "tempo_map_cache_mismatch")) {
        fprintf(f, ",\"seconds_diagnostic\":{\"kind\":\"tempo_map_cache_mismatch\",\"cache_mismatch_index\":%u,\"replica_seconds_unconfirmed\":[", tempo.cacheMismatchIndex);
        for (unsigned i = 0; i < tempo.n; ++i) { if (i) fputc(',', f); emitDouble(f, tempo.ev[i].sec); }
        fputs("],\"note\":\"the bridge's own recompute; the host's cached seconds disagree with it at cache_mismatch_index, so no seconds are served (not data)\"}", f);
    }
    emitTrailing(f);
}

// ── inspect_time_grid ──
namespace tbr {
struct GridUnit { const char* name; double quarters; bool triplet; };
static const GridUnit kGridUnits[] = {{"1/4", 1.0, false}, {"1/8", 0.5, false}, {"1/16", 0.25, false}, {"1/32", 0.125, false}, {"1/8T", 1.0 / 3.0, true}, {"1/16T", 1.0 / 6.0, true}};
static void emitGridUnits(FILE* f, int ppq) {   // = 15 emitTimeGridUnits
    int integral = 0; const int count = static_cast<int>(sizeof(kGridUnits) / sizeof(kGridUnits[0]));
    fputs("{\"method\":\"each unit is quarters * ppq; a unit whose tick count is not a whole number is reported null rather than rounded, because rounding it is exactly the drift this operation exists to expose\",\"units\":{", f);
    for (int i = 0; i < count; ++i) {
        const double ticks = kGridUnits[i].quarters * static_cast<double>(ppq);
        const bool whole = std::isfinite(ticks) && std::fabs(ticks - std::nearbyint(ticks)) < 1e-9;
        if (whole) ++integral;
        fprintf(f, "%s\"%s\":{\"quarters\":", i ? "," : "", kGridUnits[i].name); emitDouble(f, kGridUnits[i].quarters);
        fputs(",\"native\":", f); if (whole) fprintf(f, "%lld", static_cast<long long>(std::llround(ticks))); else fputs("null", f);
        fprintf(f, ",\"triplet\":%s}", jb(kGridUnits[i].triplet));
    }
    fprintf(f, "},\"all_units_integral\":%s,\"integral_units\":%d,\"unit_count\":%d,\"native_unit\":\"ticks (PPQ); the same unit the tempo nodes' position coordinate uses\","
               "\"how_to_use_it\":\"a writer should require a position whose tick value is an integer multiple of one of these native sizes, and must not round a musical position into whole seconds -- on a tempo ramp one second is a different number of ticks at every point\"}",
            jb(integral == count), integral, count);
}
static void emitSigOwnerPath(FILE* f) {
    const SigSnap* s = sig.snap;
    fputs("{\"field\":\"16: root interface +0x68 (root slot 14 = mov rdx,[rcx+68h]; lea rax,[rdx+1A8h], byte-pinned) -> MSignatureTrackEvent (5 vtables + RTTI) -> [owner+0x58] MSignatureTrackNode, "
          "list head +0xb0 (pinned 0x274e82d) / tail +0xb8; events 3 vtables + RTTI MTimeSignatureEvent, next +0x10, previous +0x18, owner +0x38 == the node\",\"error\":", f);
    js(f, sig.why);
    fputs(",\"signature_owner\":", f); if (s && !sig.why) jaddr(f, s->track); else fputs("null", f);
    fputs(",\"signature_event_collection\":", f); if (s && !sig.why) jaddr(f, s->node); else fputs("null", f);
    fprintf(f, ",\"list_pins_matched\":%s,\"snapshots\":%u,\"ok\":%s}", jb(!pinFailed && pinsChecked), sig.snapshots, jb(!sig.why));
}
// = 15 emitTimeGridSignature (selected index: the event in force at native 0, as the 15 bare grid)
static void emitSignature(FILE* f, int ppq) {
    const bool ok = !sig.why && sig.n > 0;
    const tb::SigEv* e0 = ok ? &sig.ev[0] : nullptr;
    const int num = e0 ? e0->num : 0, den = e0 ? e0->den : 0;
    const bool selOk = ok && tb::signatureSane(num, den);
    fputs("{\"value\":", f); if (selOk) fprintf(f, "\"%d/%d\"", num, den); else js(f, "unassessed");
    if (selOk) fprintf(f, ",\"numerator\":%d,\"denominator\":%d,\"beats_per_bar\":%d,\"beat_unit\":%d,\"quarters_per_bar\":", num, den, num, den); else fputs(",\"numerator\":null,\"denominator\":null,\"beats_per_bar\":null,\"beat_unit\":null,\"quarters_per_bar\":", f);
    emitDouble(f, selOk ? static_cast<double>(num) * 4.0 / static_cast<double>(den) : NAN);
    fputs(",\"units_per_bar_native\":", f); if (selOk) fprintf(f, "%lld", tb::unitsPerBar(num, den)); else fputs("null", f);
    fputs(",\"source\":", f); js(f, selOk ? "native_signature_event_list" : "unassessed");
    fprintf(f, ",\"read_from\":\"16: root+0x68 signature owner, [owner+0x58] list; event field +0x48 bar, +0x50 numerator / +0x52 denominator\",\"event_count\":%u,\"distinct_signatures\":%u,\"all_events_agree\":%s,"
               "\"additive_components_present\":%s,\"events_truncated\":false,\"unsane_events\":%u,\"selected_index\":%d,\"selected_position_native\":0,\"requested_native\":0,\"events\":[",
            ok ? sig.n : 0u, ok ? sig.distinct : 0u, jb(ok && sig.distinct == 1), jb(ok && sig.additive), ok ? sig.unsane : 0u, selOk ? 0 : -1);
    for (unsigned i = 0; ok && i < sig.n; ++i) {
        const auto& e = sig.ev[i];
        fprintf(f, "%s{\"position_raw\":%lld,\"position_bar_index\":%lld,\"position_semantics\":\"zero_based_bar_index\",\"numerator\":%d,\"denominator\":%d,\"sub_numerator_1_raw\":%d,\"position_native\":",
                i ? "," : "", e.bar, e.bar, e.num, e.den, e.sub1);
        if (sig.anchored) fprintf(f, "%lld", sig.starts[i]); else fputs("null", f);
        fputc('}', f);
    }
    fprintf(f, "],\"events_complete\":%s,\"event_position_native_qualified\":%s,\"native_anchor_basis\":\"raw_bar0_is_native0_mathematical_bar1_not_ruler\",\"additive_grouping\":\"unqualified_raw_metadata_only\",",
            jb(selOk && !sig.unsane), jb(sig.anchored));
    if (selOk) {
        const long long host = tb::unitsPerBar(num, den);
        const double requested = static_cast<double>(num) * (static_cast<double>(ppq) * 4.0 / static_cast<double>(den));
        fprintf(f, "\"crosscheck\":{\"host_expression\":\"numerator * (0x780 / denominator), INTEGER division, at 0x2764e24 (16; 15: 0x31cf795)\",\"host_constant\":%lld,\"host_units_per_bar\":%lld,"
                   "\"requested_expression\":\"numerator * (ppq * 4 / denominator)\",\"ppq\":%d,\"requested_units_per_bar\":", tb::kWholeNote, host, ppq);
        emitDouble(f, requested);
        fprintf(f, ",\"matches\":%s,\"why\":\"0x780 is the host's own 4*PPQ constant (4*480) compiled into its bar arithmetic (byte-pinned in the live image), and integer division 0x780/denominator is exact for every power-of-two "
                   "denominator up to 128, so the two expressions must agree EXACTLY\"}", jb(std::isfinite(requested) && std::fabs(requested - static_cast<double>(host)) < 1e-9));
    } else fputs("\"crosscheck\":{\"evaluated\":false,\"why\":\"a cross-check needs a signature; nothing was read\"}", f);
    fputs(",\"error\":", f); js(f, sig.why);
    fputs(",\"owner_path\":", f); emitSigOwnerPath(f);
    fputc('}', f);
}
static void emitBarSpan(FILE* f, int ppq) {   // = 15 emitTimeGridBarSpan
    const bool ok = !sig.why && sig.n > 0 && tb::signatureSane(sig.ev[0].num, sig.ev[0].den);
    if (!ok) { fputs("{\"value\":\"unknown\",\"quarters_per_bar\":null,\"native_per_bar\":null,\"reason\":\"by construction from time_signature: unassessed\"}", f); return; }
    const int num = sig.ev[0].num, den = sig.ev[0].den; const bool agree = sig.distinct == 1;
    fputs("{\"value\":", f); js(f, agree ? "established" : "established_per_segment");
    fputs(",\"quarters_per_bar\":", f); emitDouble(f, static_cast<double>(num) * 4.0 / static_cast<double>(den));
    fputs(",\"native_per_bar\":", f); emitDouble(f, static_cast<double>(tb::unitsPerBar(num, den)));
    fprintf(f, ",\"basis\":\"quarters_per_bar = numerator * 4 / denominator = %d*4/%d; native_per_bar = numerator * (4*ppq/denominator) = %d*(4*%d/%d) -- the same identity the host's own bar arithmetic evaluates at 0x2764e24\","
               "\"per_segment\":%s,\"note\":", num, den, num, ppq, den, jb(!agree));
    js(f, agree ? "every signature event in this project carries the same meter, so one bar span is valid everywhere in the tempo map"
                : "this project carries more than one meter, so a single bar span is valid only inside the segment the selected event covers; distinct_signatures in time_signature says how many, and bar_beat_of reports the signature it used");
    fputc('}', f);
}
}  // namespace tbr
static void opTimeGrid(FILE* f, const char* op) {
    using namespace tbr;
    const size_t n = host_profile::operationNameLength(op);
    const char* arg = op[n] == ':' ? op + n + 1 : op + n;
    bool argumentForm = false;
    if (*arg) {   // the 15 grammar and error names (time_grid.inc inspectTimeGrid)
        char sections[160] = {};
        if (strlen(arg) >= sizeof(sections)) { fputs("\"ok\":false,\"error\":\"time_grid_argument_too_long_refused_not_truncated\"}", f); return; }
        strncpy_s(sections, sizeof(sections), arg, sizeof(sections) - 1);
        char* cursor = sections;
        while (*cursor) {
            char* end = cursor; while (*end && *end != ',') ++end;
            const bool last = *end == 0; *end = 0;
            if (!_strnicmp(cursor, "quarters=", 9)) { char* tail = nullptr; const double v = strtod(cursor + 9, &tail); if (tail == cursor + 9 || !std::isfinite(v) || v < 0) { fputs("\"ok\":false,\"error\":\"invalid_time_grid_quarters\"}", f); return; } }
            else if (!_strnicmp(cursor, "host_mapper=", 12)) { if (strcmp(cursor + 12, "1")) { fputs("\"ok\":false,\"error\":\"unknown_time_grid_host_mapper_value\"}", f); return; } }
            else { fputs("\"ok\":false,\"error\":\"unknown_time_grid_section\"}", f); return; }
            argumentForm = true;
            if (last) break; cursor = end + 1;
        }
    }
    if (argumentForm) {
        fputs("\"ok\":false,\"read_only\":true,\"operation\":\"inspect_time_grid\",\"grid_reported\":false,\"error\":\"time_grid_mapping_unavailable_on_build_use_plain_form\",\"plain_form\":\"inspect_time_grid\","
              "\"why\":\"quarters= / host_mapper=1 are 15 mapping diagnostics (host mapper calls); on 16 the plain grid is served from memory\",\"memory_only\":true,\"host_calls_this_request\":0}", f);
        return;
    }
    if (!frame(f, "inspect_time_grid")) return;
    if (pinFailed || !pinsChecked) {
        fputs("\"ok\":false,\"read_only\":true,\"playhead_moved\":false,\"history_command_submitted\":false,\"operation\":\"inspect_time_grid\",\"grid_reported\":false,\"error\":\"tempo_map_unavailable\","
              "\"underlying_profile_error\":\"tempo_node_profile_unassessed\",\"failed_pin\":", f);
        js(f, pinFailed); fputs(",\"profile_gate_pins\":", f); emitPins(f); emitTrailing(f); return;
    }
    if (!tempo.ownerOk || !tempo.nodesOk) {   // = 15: the grid is reported only beside a complete, ordered node frame
        fputs("\"ok\":false,\"read_only\":true,\"playhead_moved\":false,\"history_command_submitted\":false,\"operation\":\"inspect_time_grid\",\"grid_reported\":false,\"error\":\"tempo_map_unavailable\",\"underlying_owner_error\":", f);
        js(f, tempo.ownerOk ? tempo.nodesWhy : tempo.why); fputs(",\"owner_path\":", f); emitTempoOwnerPath(f); emitTrailing(f); return;
    }
    const int ppq = static_cast<int>(tb::kWholeNote / 4);   // 480: the pinned 0x780 / 4
    if (sig.why || !sig.anchored) {
        fputs("\"ok\":false,\"read_only\":true,\"operation\":\"inspect_time_grid\",\"grid_reported\":false,\"error\":\"time_signature_unavailable\",\"time_signature\":", f);
        emitSignature(f, 0); emitTrailing(f); return;
    }
    fprintf(f, "\"ok\":true,\"read_only\":true,\"operation\":\"inspect_time_grid\",\"grid_reported\":true,\"ppq\":%d,\"profile_gate\":\"host16_timebase_profile:passed\","
               "\"ppq_source\":{\"kind\":\"pinned_native_signature_arithmetic_whole_note_divided_by_four\",\"instruction_rva\":\"2764e24\",\"whole_note_units\":%lld,\"pin_verified\":true,\"host_musical_position_acceptance\":false},\"time_signature\":",
            ppq, tb::kWholeNote);
    emitSignature(f, ppq);
    fputs(",\"grid_units\":", f); emitGridUnits(f, ppq);
    fputs(",\"bar_span\":", f); emitBarSpan(f, ppq);
    fputs(",\"nodes\":", f); emitNodes(f);
    fputs(",\"fast_path_bpm\":", f); emitDouble(f, tempo.fixedRead ? static_cast<double>(tempo.bpm) : NAN);
    fprintf(f, ",\"fast_path_mode\":%s,\"mapping\":{\"requested\":false},\"ruler_offset_qualified\":false,\"write_permission\":false", tempo.fixedRead ? jb(tempo.fixed) : "null");
    emitTrailing(f);
}
