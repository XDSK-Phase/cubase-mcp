#pragma once
// The 15 operations of host16_part_geometry16.inc, inside namespace wr, after the part move and its controls:
//   edit_midi_part_geometry:<scope>:action=slip|size|size_r|size_rn:part_path=..:part_id=..:start=..
//   size_midi_parts_moves_contents:<scope>:parts=<path>,<id>,left|right|normal_right,<s>[;..]  or  <path>,<id>,normal_left,<s>,<before start>,<before end>[;..]
//   slip_midi_parts_by_delta:<scope>:delta_seconds=..:parts=<path>,<id>,<before origin>[;..]
//   retain_ / undo_ / acknowledge_unverified_midi_part_slip_delta:<scope>:mutation_request_id=N[:acknowledge_unknown_effect=1]
// Names, grammar and reply members are those of 15 (part-geometry-operation.inc, part-geometry-batch-operation.inc, part-geometry-receipt.inc).
namespace geom16 {
constexpr const char kBadTargets[] = "explicit_unique_one_to_eight_fresh_Part_edge_targets_required";


static bool number(const char* s, size_t n, double& v) { return canonicalDouble(s, n, v); }
static bool addTarget(unsigned& count, const char* path, size_t pathLength, const char* id, size_t idLength, pg::Kind kind, double requested) {
    PartTarget t{}; unsigned long long ref = 0;
    if (!partPathParse(path, pathLength, t.path, t.depth) || !markerRef(id, idLength, ref) || ref <= ttp::kGeneric) return false;
    t.obj = static_cast<uintptr_t>(ref) - ttp::kGeneric;
    for (unsigned i = 0; i < count && i < kPartMax; ++i)
        if (pj.t[i].obj == t.obj || (pj.t[i].depth == t.depth && !memcmp(pj.t[i].path, t.path, t.depth * sizeof(uint32_t)))) return false;
    if (count < kPartMax) { pj.t[count] = t; plan[count] = pg::Plan{}; plan[count].kind = kind; plan[count].requested = requested; }
    ++count; return true;
}
// 0 not the grammar, 1 taken. The wire of 15 is bounded by its 3500 characters; kPartMax lies above what they can hold.
static int parseList(const char* list, bool slip, double delta) {
    unsigned count = 0; bool normal = false;
    if (!*list) return 0;
    for (const char* s = list;;) {
        const char* end = strchr(s, ';'); const size_t len = end ? static_cast<size_t>(end - s) : strlen(s);
        const char* at[7] = {s}; unsigned n = 1;
        for (size_t i = 0; i < len; ++i) if (s[i] == ',') { if (n == 6) return 0; at[n++] = s + i + 1; }
        at[n] = s + len + 1;
        auto size = [&](unsigned k) { return static_cast<size_t>(at[k + 1] - at[k] - 1); };
        auto is = [&](unsigned k, const char* word) { return size(k) == strlen(word) && !memcmp(at[k], word, size(k)); };
        pg::Plan p{};
        if (slip) {
            const bool perPart = delta == 0;   // opSlip validates the explicit per_part tag
            double shift = delta;
            if (n != (perPart ? 4u : 3u) || (perPart && !rowDelta454(at[3], size(3), shift)) ||
                !number(at[2], size(2), p.expected) || !pg::position(p.expected, true) || !pg::position(p.expected + shift, true)) return 0;
            p.kind = pg::Kind::Slip; p.hasExpected = true; p.requested = p.expected + shift;
        } else {
            if (n != 4 && n != 6) return 0;
            p.kind = is(2, "normal_left") ? pg::Kind::NormalLeft : is(2, "left") ? pg::Kind::Left : is(2, "right") ? pg::Kind::Right :
                     is(2, "normal_right") ? pg::Kind::NormalRight : pg::Kind::None;
            const bool thisNormal = p.kind == pg::Kind::NormalLeft;
            char b[64] = {}; if (p.kind == pg::Kind::None || (n == 6) != thisNormal || !size(3) || size(3) >= sizeof(b)) return 0;
            memcpy(b, at[3], size(3)); char* tail = nullptr; p.requested = strtod(b, &tail);
            if (tail == b || *tail || !pg::position(p.requested, false) || (count && thisNormal != normal)) return 0;
            normal = thisNormal;
            if (normal) {
                if (!number(at[4], size(4), p.expected) || !number(at[5], size(5), p.expectedEnd) || !pg::position(p.expected, false) || !pg::position(p.expectedEnd, false) ||
                    p.expected >= p.expectedEnd || p.requested >= p.expectedEnd || p.requested == p.expected) return 0;
                p.hasExpected = true;
            }
        }
        const unsigned slot = count;
        if (!addTarget(count, at[0], size(0), at[1], size(1), p.kind, p.requested)) return 0;
        if (slot < kPartMax) plan[slot] = p;
        if (!end) break;
        s = end + 1; if (!*s) return 0;
    }
    pj.n = count; return count <= kPartMax;
}
static bool scopePrefix(const char* a, const char* tail, unsigned& pid, unsigned long long& root, const char*& rest) {
    int used = 0; char prefix[192];
    if (!a || strlen(a) > 3500 || strpbrk(a, " \t\r\n") || sscanf_s(a, "expected_pid=%u:expected_root=%llx:%n", &pid, &root, &used) != 2 || !used || !pid || !root) return false;
    snprintf(prefix, sizeof(prefix), "expected_pid=%u:expected_root=%llx:%s", pid, root, tail);
    if (strncmp(a, prefix, strlen(prefix))) return false;
    rest = a + strlen(prefix); return true;
}
static void number(FILE* f, const char* name, double v, bool known = true) {
    fprintf(f, ",\"%s\":", name); if (known) fprintf(f, "%.17g", v); else fputs("null", f);
}
static void emitTarget(FILE* f, unsigned i) {
    const PartTarget& x = pj.t[i]; const pg::Plan& p = plan[i];
    fprintf(f, "%s{\"part_id\":\"%llx\",\"part_path\":\"", i ? "," : "", static_cast<unsigned long long>(x.obj + ttp::kGeneric));
    for (unsigned k = 0; k < x.depth; ++k) fprintf(f, "%s%u", k ? "." : "", x.path[k]);
    fputc('"', f);
    if (p.kind == pg::Kind::Slip) {
        fputs(",\"position_role\":\"Part_content_origin\"", f);
        number(f, "expected_before_content_origin_seconds", p.hasExpected ? p.expected : p.was.origin); number(f, "requested_content_origin_seconds", p.requested);
        number(f, "canonical_factory_input_seconds", p.canonical); number(f, "planned_native_offset", p.after.offset);
        number(f, "accepted_content_origin_seconds", p.is.origin, p.read); number(f, "accepted_delta_seconds", p.is.origin - p.was.origin, p.read);
    } else {
        fprintf(f, ",\"side\":\"%s\"", pg::sideName(p.kind));
        number(f, "requested_boundary_project_seconds", p.requested); number(f, "canonical_factory_input_seconds", p.canonical);
        fprintf(f, ",\"command_flags\":%u", p.flags);
        number(f, "planned_native_start", p.after.start); number(f, "planned_native_length", p.after.length); number(f, "planned_native_content_offset", p.after.offset);
        number(f, "before_boundary_project_seconds", p.prior()); number(f, "accepted_boundary_project_seconds", p.accepted(), p.read);
    }
    number(f, "accepted_minus_requested_seconds", p.accepted() - p.requested, p.read);
    fprintf(f, ",\"content_in_track_time_domain\":%s", jb(p.sameDomain));
    if (!p.sameDomain && p.kind != pg::Kind::NormalRight) fputs(",\"content_origin_basis\":\"converted_by_the_host_not_checked_independently\"", f);
    fputs(",\"before\":{\"start_seconds\":", f); fprintf(f, "%.17g,\"end_seconds\":%.17g,\"content_origin_seconds\":%.17g},\"after\":", p.was.start, p.was.end, p.was.origin);
    if (p.read) fprintf(f, "{\"start_seconds\":%.17g,\"end_seconds\":%.17g,\"content_origin_seconds\":%.17g}}", p.is.start, p.is.end, p.is.origin); else fputs("null}", f);
}
// The way out of a receipt whose effect is not verified.
static void emitRelease(FILE* f, unsigned pid, unsigned long long root) {
    if (grc.geometry == SlipBatch) fprintf(f, "\"release_if_acknowledged\":\"acknowledge_unverified_midi_part_slip_delta:expected_pid=%u:expected_root=%llx:mutation_request_id=%llu:acknowledge_unknown_effect=1\",", pid, root, grc.serial);
    else emitMoveRelease(f, grc, false);
}
// Scope, engine, reply. The plans and the targets are parsed.
static void edit(FILE* f, unsigned pid, unsigned long long root, Family family, const char* kind, double delta, const live_ui::Hold* hold = nullptr) {
    const bool single = kind != nullptr;
    const char* const scope = single ? "stable_expected_active_project_and_no_pending_receipts_required" : "stable_expected_active_root_and_pending0_required";
    static Registry g;
    if (!partScope(f, pid, root, g, single ? "noncanonical_or_wrong_geometry_PID" : kBadTargets, scope)) return;
    if (!requestIdNow) return refuse15(f, kBadTargets);
    if (!readTree(pNow, g.activeRoot)) return refuse15(f, pNow.error);
    if (const char* bad = resolveAll()) return refuse15(f, single ? "geometry_fresh_Part_path_identity_membership_mismatch" : "fresh_Part_path_identity_membership_mismatch", bad);
    rc::resetInPlace(grc); grc.serial = requestIdNow; grc.pid = pid; grc.geometry = family;
    batch = !single;
    static wchar_t label[96]; partLabel(label, L"Codex16 Part geometry batch ", requestIdNow);
    partEngine(g.activeRoot, PartAct::Geometry, label, grc, hold, true);
    const bool bound = hold && hold->bound;
    if (prun.fault) {
        if (!prun.submitted) { rc::resetInPlace(grc); return partFaultReply(f); }
        grc.unknown = true; grc.applied = grc.verified = false;   // submitted: the edit may stand, so its receipt stays
        if (bound) emitMoveInteraction(f, grc, false);
        else { fprintf(f, "\"result_unknown\":true,\"receipt_preserved\":true,\"mutation_request_id\":%s%llu%s,", family == SlipBatch ? "\"" : "", grc.serial, family == SlipBatch ? "\"" : ""); emitRelease(f, pid, root); }
        return partFaultReply(f);
    }
    if (!prun.submitted) {
        rc::resetInPlace(grc);
        if (prun.busy) return busy15(f, prun.why);
        if (prun.refused && !prun.staged && !prun.queued && prun.calls == 0) return refuse15(f, prun.why, prun.gate ? gateResolver(prun.why) : nullptr);
        ++ws.refusals;
        fputs("\"ok\":false,\"error\":", f); js(f, prun.why);
        fprintf(f, ",\"submitted\":false,\"requested_target_count\":%u,\"queued_commands\":%u,\"native_submit_count\":0,\"undo_available\":false,\"automatic_retry\":false,\"compensating_Undo_called\":false,"
                   "\"unsubmitted_aggregate_released_on_exit\":%s,\"known_precommit_project_unchanged\":%s,\"receipt_preserved\":false",
                pj.n, prun.queued, jb(run.ledger.aggObtained == run.ledger.aggReleased), jb(prun.precommitUnchanged));
        emitUnsubmittedPart(f); return;
    }
    if (single) {
        const pg::Plan& p = plan[0];
        fprintf(f, "\"semantic_action\":\"%s\",\"position_role\":\"%s\",\"time_basis\":\"project_canonical_seconds\",\"native_child_coordinate_policy\":\"preserve\",\"snap_or_grid_applied\":false",
                kind, p.kind == pg::Kind::Slip ? "content_origin" : p.kind == pg::Kind::Right ? "right_edge_content_follows" :
                      p.kind == pg::Kind::NormalRight ? "right_edge_content_stays" : "left_edge_content_follows");
        number(f, "requested_position_seconds", p.requested); number(f, "canonical_position_seconds", p.canonical); number(f, "canonical_delta_seconds", p.canonical - p.requested);
        fprintf(f, ",\"exact_request_representable\":%s", jb(p.canonical == p.requested));
        number(f, "accepted_boundary_seconds", p.accepted(), p.read);
        fprintf(f, ",\"requested_canonical_native_agreement\":true,\"precommit_unchanged\":true,\"independent_fresh_readback\":%s,\"boundary_policy\":\"allow_outside\",", jb(prun.read));
    }
    const bool settled = takeSettled();   // written into the history group of a running take: proved by content, no entry of our own
    if (settled) {}
    else if (bound) emitMoveInteraction(f, grc, grc.verified);
    else if (!grc.verified) {
        fputs("\"result_unknown\":", f); fprintf(f, "%s,\"receipt_preserved\":true,", jb(!grc.applied || !prun.read));
        emitRelease(f, pid, root);
    }
    fprintf(f, "\"ok\":%s,\"submitted\":true,\"native_submit_count\":1,\"single_native_transaction\":true,\"queued_commands\":%u,\"upfront_planned_target_count\":%u,\"precommit_complete_graph_unchanged\":true,"
               "\"history_ownership\":%s,\"entry_pin_succeeded\":%s,\"complete_after_graph\":%s,\"effect_verified\":%s,\"undo_available\":%s,\"recovery_only_receipt\":%s,\"unowned_submission\":%s,"
               "\"UI_selection_used\":false,\"automatic_retry\":false,\"effect_failure_domain\":",
            jb(grc.verified || (settled && prun.effectOk)), prun.queued, pj.n, jb(grc.applied), jb(grc.applied), jb(prun.read), jb(prun.effectOk), jb(bound ? grc.verified : grc.applied && prun.read), jb(grc.applied && !grc.verified), jb(!grc.applied));
    js(f, prun.effect);
    if (family == SlipBatch) {
        fprintf(f, ",\"mutation_request_id\":\"%llu\",\"independent_fresh_readback\":%s,\"semantic_action\":\"multi_Part_slip_by_project_content_origin_delta\"", grc.serial, jb(prun.read));
        emitDelta454(f, delta, delta == 0);
        fputs(",\"Part_boundaries\":\"unchanged\",\"stored_local_event_coordinates_and_lengths\":\"unchanged\",\"constant_child_seconds_shift_promised\":false", f);
    } else {
        if (!single && plan[0].kind == pg::Kind::NormalLeft)
            fputs(",\"semantic_action\":\"multi_Part_normal_left_boundary\",\"stored_outside_and_crossing_events\":\"preserved\",\"absolute_content_positions\":\"unchanged\",\"right_edges\":\"unchanged\"", f);
        fprintf(f, ",\"mutation_request_id\":%llu", grc.serial);
    }
    fprintf(f, ",\"history_grew_by_one\":%s,\"targets\":[", jb(prun.oneStep));
    for (unsigned i = 0; i < pj.n; ++i) emitTarget(f, i);
    fputs("],\"label\":", f); jw(f, grc.label);
    fputs(",\"history_controls\":\"existing_owned_geometry_Undo_retain_whole_graph(no_Redo_on_16)\"", f);
    emitTake(f); emitPartRun(f); fprintf(f, ",\"project_touched\":%s}", settled && !prun.effectOk ? "false" : "true");
    if (settled) rc::resetInPlace(grc);   // nothing to retain, nothing we may undo
}
static bool opSingle(FILE* f, const char* kind, const char* args, const live_ui::Hold& hold) {   // false: the caller's refusal by name stands
    const bool slip = !strcmp(kind, "slip");
    if (slip ? !pg::slipOpen() : !pg::resizeOpen()) return false;
    unsigned pid = 0; unsigned long long root = 0; const char* s = nullptr; char tail[32]; snprintf(tail, sizeof(tail), "action=%s:", kind);
    const char *path = nullptr, *id = nullptr, *start = nullptr; size_t np = 0, ni = 0, ns = 0;
    bool good = scopePrefix(args, tail, pid, root, s);
    while (good) {
        const char* end = strchr(s, ':'); const size_t len = end ? static_cast<size_t>(end - s) : strlen(s);
        auto field = [&](const char* key, const char*& at, size_t& n) { const size_t k = strlen(key); if (at || len <= k || strncmp(s, key, k)) return false; at = s + k; n = len - k; return true; };
        good = field("part_path=", path, np) || field("part_id=", id, ni) || field("start=", start, ns);
        if (!end) break;
        s = end + 1;
    }
    char b[64] = {}; char* stop16 = nullptr; double v = 0; unsigned count = 0;
    good = good && path && id && start && ns < sizeof(b);
    if (good) { memcpy(b, start, ns); v = strtod(b, &stop16); good = stop16 != b && !*stop16 && pg::position(v, slip); }
    rc::resetInPlace(pj);
    const pg::Kind k = slip ? pg::Kind::Slip : !strcmp(kind, "size_r") ? pg::Kind::Right :
                       !strcmp(kind, "size_rn") ? pg::Kind::NormalRight : pg::Kind::Left;
    if (!good || !addTarget(count, path, np, id, ni, k, v)) { refuse15(f, "fresh_geometry_path_and_Part_identity_required"); return true; }
    pj.n = count; edit(f, pid, root, slip ? Slip : Size, kind, 0, &hold); return true;
}
static void opSize(FILE* f, const char* args) {
    if (!pg::resizeOpen()) return refuse15(f, pg::kSizeOff, pg::kSizeResolver);
    unsigned pid = 0; unsigned long long root = 0; const char* list = nullptr; rc::resetInPlace(pj);
    const int r = scopePrefix(args, "parts=", pid, root, list) ? parseList(list, false, 0) : 0;
    if (r != 1) return refuse15(f, kBadTargets);
    edit(f, pid, root, Size, nullptr, 0);
}
static void opSlip(FILE* f, const char* args) {
    if (!pg::slipOpen()) return refuse15(f, pg::kSlipOff, pg::kSlipResolver);
    unsigned pid = 0; unsigned long long root = 0; const char* s = nullptr; double delta = 0; rc::resetInPlace(pj);
    const char* list = scopePrefix(args, "delta_seconds=", pid, root, s) ? strstr(s, ":parts=") : nullptr;
    const bool perPart = list && list - s == 8 && !memcmp(s, "per_part", 8);
    const bool good = perPart || (list && rowDelta454(s, static_cast<size_t>(list - s), delta));
    const int r = good ? parseList(list + 7, true, delta) : 0;
    if (r != 1) return refuse15(f, kBadTargets);
    edit(f, pid, root, SlipBatch, nullptr, delta);
}
// stretch_midi_part_content:<scope>:part_path=..:part_id=..:side=left|right:boundary=<s>   (15 stretch-operation.inc, same order of the fields)
static void opStretch(FILE* f, const char* args) {
    namespace ps = host16_part_stretch;
    if (!ps::stretchOpen()) return refuse15(f, ps::kOff, ps::kResolver);
    struct ScopeRows { ~ScopeRows() { stretch::plan.children = nullptr; stretch::now.drop(); stretch::before.drop(); stretch::planned.drop(); } } releaseRows;
    constexpr const char kArgs[] = "Stretch_explicit_current_PID_root_Part_path_ID_boundary_seconds_and_side_required";
    unsigned pid = 0; unsigned long long root = 0; char path[128] = {}, id[24] = {}, side[8] = {}, boundary[64] = {}; int used = 0; unsigned count = 0;
    const char* s = nullptr; rc::resetInPlace(pj);
    const bool good = scopePrefix(args, "part_path=", pid, root, s) &&
        sscanf_s(s, "%127[^:]:part_id=%23[^:]:side=%7[^:]:boundary=%63s%n", path, static_cast<unsigned>(sizeof(path)), id, static_cast<unsigned>(sizeof(id)), side, static_cast<unsigned>(sizeof(side)), boundary, static_cast<unsigned>(sizeof(boundary)), &used) == 4 &&
        used && !s[used] && (!strcmp(side, "left") || !strcmp(side, "right"));
    if (!good) return refuse15(f, kArgs);
    char* tail = nullptr; const double v = strtod(boundary, &tail);
    if (tail == boundary || *tail || !pg::position(v, false)) return refuse15(f, "Stretch_finite_nonnegative_project_boundary_seconds_required");
    if (!addTarget(count, path, strlen(path), id, strlen(id), !strcmp(side, "left") ? pg::Kind::StretchLeft : pg::Kind::StretchRight, v)) return refuse15(f, kArgs);
    pj.n = count;
    static Registry g;
    if (!partScope(f, pid, root, g, kArgs, "pending_receipt_requires_resolution_before_Stretch")) return;
    if (!requestIdNow) return refuse15(f, kArgs);
    if (!readTree(pNow, g.activeRoot)) return refuse15(f, pNow.error);
    if (const char* bad = resolveAll()) return refuse15(f, "Stretch_fresh_explicit_Part_membership_mismatch", bad);
    rc::resetInPlace(grc); grc.serial = requestIdNow; grc.pid = pid; grc.geometry = Stretch; batch = false; stretch::plan = ps::Plan{};
    stretch::diagnostic199 = stretch::Check199{};
    static wchar_t label[96]; partLabel(label, L"Codex16 Part Stretch ", requestIdNow);
    partEngine(g.activeRoot, PartAct::Geometry, label, grc);
    const pg::Plan& p = plan[0];
    if (prun.fault) {
        if (!prun.submitted) { rc::resetInPlace(grc); return partFaultReply(f); }
        grc.unknown = true; grc.applied = grc.verified = false;
        fprintf(f, "\"result_unknown\":true,\"receipt_preserved\":true,\"mutation_request_id\":%llu,", grc.serial); emitRelease(f, pid, root);
        return partFaultReply(f);
    }
    if (!prun.submitted) {
        rc::resetInPlace(grc);
        if (prun.busy) return busy15(f, prun.why);
        if (prun.refused && !prun.staged && !prun.queued && prun.calls == 0) return refuse15(f, prun.why, prun.gate ? gateResolver(prun.why) : nullptr);
        ++ws.refusals;
        fputs("\"ok\":false,\"error\":", f); js(f, prun.why);
        fputs(",\"submitted\":false,\"undo_available\":false,\"receipt_preserved\":false,\"automatic_retry\":false", f);
        emitUnsubmittedPart(f); return;
    }
    if (!grc.verified) { fprintf(f, "\"result_unknown\":%s,", jb(!grc.applied || !prun.read)); emitRelease(f, pid, root); }
    fprintf(f, "\"ok\":%s,\"submitted\":true,\"native_single_transaction\":true,\"original_MIDI_factory_called\":true,\"native_factory_returned\":true,\"effect_verified\":%s,\"after_complete\":%s,\"undo_available\":%s,\"receipt_preserved\":true",
            jb(grc.verified), jb(grc.verified), jb(prun.read), jb(grc.applied));
    if (grc.serial == requestIdNow && grc.n == 1)
        fprintf(f, ",\"part_id\":\"%llx\",\"expected_root\":\"%llx\"",
                static_cast<unsigned long long>(grc.ids[0]), static_cast<unsigned long long>(grc.root));
    number(f, "requested_boundary_seconds", p.requested); number(f, "accepted_boundary_seconds", p.canonical); number(f, "mapping_delta_seconds", p.canonical - p.requested);
    fprintf(f, ",\"mapping_source\":\"fresh_native_parent_FromScalar_ToScalar\",\"queued_command_count\":%u,\"actual_child_timing_change_required\":true,"
               "\"selection_scope\":\"all_stored_children_of_explicit_Part_independent_of_selection\",\"time_effect_comparison\":\"exact_original_queued_native_payload_bits_not_scalar_associativity\","
               "\"shared_policy\":\"refuse_source_aliases\",\"outside_policy\":\"refuse_outside_and_boundary_crossing\",\"nonempty_nested_expression\":\"unsupported_refused_before_submit\",\"automatic_retry\":false,\"error\":",
            stretch::plan.commands);
    if (grc.verified) fputs("null", f); else js(f, !prun.read ? "Stretch_after_capture_incomplete" : !grc.applied ? "Stretch_submitted_history_ownership_unknown" : "Stretch_complete_payload_effect_or_transport_unverified");
    fputs(",\"effect_failure_domain\":", f); js(f, prun.effect);
    const auto& detail199 = stretch::diagnostic199;
    if (detail199.rejoined) fputs(",\"child_order_rejoined_by_id\":true", f);
    if (!grc.verified) {
        fputs(",\"stretch_check\":{\"failed\":", f);
        js(f, !grc.applied ? "ownership" : !prun.read ? "after_capture" :
              detail199.failed ? detail199.failed : prun.effect ? prun.effect : "transport_or_history");
        if (detail199.eventId) fprintf(f, ",\"event_id\":\"%llx\"", static_cast<unsigned long long>(detail199.eventId));
        if (detail199.index != ~0u) fprintf(f, ",\"index\":%u", detail199.index);
        if (detail199.index < stretch::nowCount && detail199.index < stretch::beforeCount &&
            stretch::now[detail199.index].at == stretch::planned[detail199.index].at) {
            auto values199 = [&](const char* key199, const ps::Child& child199) {
                fprintf(f, ",\"%s\":{\"start\":%.17g,\"length\":%.17g}", key199, child199.start, child199.length);
            };
            values199("before", stretch::before[detail199.index]);
            values199("queued", stretch::planned[detail199.index]);
            values199("after", stretch::now[detail199.index]);
        }
        fputc('}', f);
    }
    fprintf(f, ",\"mutation_request_id\":%llu,\"history_grew_by_one\":%s,\"child_count\":%u,\"child_offset_or_factor_commands_not_read_back\":%u,\"side\":\"%s\"", grc.serial, jb(prun.oneStep), stretch::beforeCount, stretch::plan.otherChildValues, side);
    number(f, "planned_native_start", p.after.start); number(f, "planned_native_length", p.after.length); number(f, "planned_native_content_offset", p.after.offset);
    fprintf(f, ",\"before\":{\"start_seconds\":%.17g,\"end_seconds\":%.17g},\"after\":", p.was.start, p.was.end);
    if (p.read) fprintf(f, "{\"start_seconds\":%.17g,\"end_seconds\":%.17g}", p.is.start, p.is.end); else fputs("null", f);
    fputs(",\"label\":", f); jw(f, grc.label);
    emitPartRun(f); fputs(",\"project_touched\":true}", f);
}
static void opStretchControl(FILE* f, const char* op, bool undo) {   // 15 pscUndo, pscRetain
    // Preserve the 15 bare operation. A scoped caller must match this exact receipt
    // before the regular active root, history, music and interaction checks run.
    if (strchr(op, ':')) {
        unsigned pid = 0; unsigned long long root = 0, mutation = 0;
        if (!twc::parseControl(argsOf(op), pid, root, mutation, false) ||
            pid != GetCurrentProcessId() || pid != grc.pid || root != grc.root ||
            !grc.serial || mutation != grc.serial || grc.geometry != Stretch || grc.n != 1)
            return refuse15(f, "stretch_mutation_receipt_mismatch");
    }
    if (!grc.serial || grc.geometry != Stretch) return refuse15(f, undo ? "no_owned_part_stretch_content_undo_receipt" : "no_verified_part_stretch_content_state_to_retain");
    opGeometryControl(f, undo ? "undo_midi_part_geometry" : "retain_midi_part_geometry", undo);
}
enum class Control : uint8_t { Retain, Undo, Acknowledge };
static void opSlipControl(FILE* f, const char* args, Control what) {   // 15 controlSlip
    unsigned pid = 0; unsigned long long root = 0, request = 0;
    if (!twc::parseControl(args, pid, root, request, what == Control::Acknowledge) || pid != GetCurrentProcessId()) return refuse15(f, "explicit_PID_root_and_slip_mutation_required");
    if (!grc.serial || grc.geometry != SlipBatch || grc.serial != request || grc.root != static_cast<uintptr_t>(root)) return refuse15(f, "slip_mutation_receipt_mismatch");
    if (what == Control::Acknowledge) {   // releases the receipt, also after its project was closed; says nothing about the effect
        if (grc.verified && !grc.undoAttempted) return refuse15(f, "verified_slip_requires_retain_or_undo");
        rc::resetInPlace(grc); ++acount.released;
        fputs("\"ok\":true,\"receipt_released\":true,\"unknown_effect_acknowledged\":true,\"history_command_called\":false,\"automatic_retry\":false,\"host_calls_this_request\":0}", f); return;
    }
    opGeometryControl(f, what == Control::Undo ? "undo_midi_part_geometry" : "retain_midi_part_geometry", what == Control::Undo);
}
static bool dispatch(FILE* f, const char* op, size_t n) {
    auto is = [&](const char* name) { return strlen(name) == n && !memcmp(name, op, n); };
    const bool size = is("size_midi_parts_moves_contents"), slip = is("slip_midi_parts_by_delta");
    if (size || slip) { if (needLevel(f, 11)) size ? opSize(f, argsOf(op)) : opSlip(f, argsOf(op)); return true; }
    if (is("stretch_midi_part_content")) { if (needLevel(f, 11)) opStretch(f, argsOf(op)); return true; }
    if (is("retain_midi_part_stretch_content")) { opStretchControl(f, op, false); return true; }
    if (is("undo_midi_part_stretch_content")) { opStretchControl(f, op, true); return true; }
    if (grc.serial && grc.geometry == Stretch && !*argsOf(op) && (is("undo_midi_part_geometry") || is("retain_midi_part_geometry"))) {   // 15 keeps the two receipts apart
        refuse15(f, is("undo_midi_part_geometry") ? "no_owned_part_geometry_undo_receipt" : "no_verified_part_geometry_state_to_retain"); return true;
    }
    if (is("retain_midi_part_slip_delta")) { opSlipControl(f, argsOf(op), Control::Retain); return true; }
    if (is("undo_midi_part_slip_delta")) { opSlipControl(f, argsOf(op), Control::Undo); return true; }
    if (is("acknowledge_unverified_midi_part_slip_delta")) { opSlipControl(f, argsOf(op), Control::Acknowledge); return true; }
    if (grc.serial && grc.geometry == SlipBatch && !*argsOf(op) && (is("undo_midi_part_geometry") || is("retain_midi_part_geometry"))) { refuse15(f, "use_scoped_slip_receipt_control"); return true; }   // 15; a wire that names the request is scoped itself (the client releases that way)
    return false;
}
}  // namespace geom16
static const char* stretchSeen(uintptr_t obj, const mr::DirPart& dp, unsigned count, unsigned scoreCount304) {   // the scans of the engine pass every Part; only the one being stretched is kept
    if (!(asideInScan && grc.serial && grc.geometry == geom16::Stretch && grc.ids[0] == obj + ttp::kGeneric)) return nullptr;
    // Stretch rewrites every child time. A header fingerprint alone is
    // insufficient for that operation on the requested Part itself.
    if (scoreCount304) return "Stretch_score_event_timing_not_in_the_child_edit_scope";
    return geom16::stretch::seen(dp, obj + ttp::kGeneric, count, prun.submitted);
}
static bool geometryAside(uintptr_t obj) {   // these Parts change their length or offset: the tree token carries both, the content token not
    if (!asideInScan || !grc.serial || !grc.geometry) return false;
    for (unsigned i = 0; i < grc.n; ++i) if (grc.ids[i] == obj + ttp::kGeneric) return true;
    return false;
}
