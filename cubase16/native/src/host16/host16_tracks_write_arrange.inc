// R18-B second pass (2026-12-22): the W11 family "arrange" of the 16 tracks / arrangement writes (included by
// host16_tracks_write.inc inside namespace host16_read_chain::wr, after the W9 / W10 code it reuses: gates, tree walk,
// history read, receipts' refusal shapes, Edit|Undo). Built and offline-tested; NOT host-verified. Default OFF: every
// write below needs rung 11 (w11_arrangement_edit), reached only by the ladder (its proof: a W9 rename undone exactly).
//
// Operations (the 15 op ids, grammar, reply members and receipt rules of p0_marker_edit_operation.inc):
//   create_marker:expected_pid=:expected_root=:track_ref=:type=position|cycle:start_seconds=[:end_seconds=][:description_utf8_hex=]   W11
//   edit_marker:<scope>:track_ref=:event_ref=[:start_seconds=][:end_seconds=][:description_utf8_hex=]                           W11
//   delete_marker:<scope>:track_ref=:event_ref=                                                                                   W11
//   retain_marker_edit / acknowledge_unverified_marker_edit:<scope>:mutation_request_id=[:acknowledge_unknown_effect=1]          (no call)
//   undo_marker_edit:<scope>:mutation_request_id=                                                                                 W11 (Edit|Undo, host native)
//   the MIDI part / audio event op ids of this group                                                                               refused by name + resolver
//
// The 15 route, on the R17-W2 acquisition: a FRESH mode-0 edit aggregate (broker slot 3), the MARKER TRACK's context
// (MRoot@152 slot 16 with the track's generic interface; checked to be this track's: [ctx+0x28] = the track primary,
// [ctx+0x30] = its marker list, the 15 parentContext rule), one Submit with our label = one host undo step.
//   create: a NEW detached marker from the broker registry (entry .data 0x58b6080 position / 0x58b60c0 cycle: the
//           host's own creators 0x1bb3490 / 0x1bb34d0, reached by the gated broker lookup -- never operator new + ctor,
//           which no call gate admits); setId (primary slot 117), setStart / setLength / SetName with a NULL edit (as
//           15: the detached marker has no history of its own), read back (number, seconds by the getters, text), then
//           Add(edit, context, generic). Not added: our reference released (@64 slot 2).
//   edit:   only the changed fields, each setter with the mode-0 aggregate as its edit (never null: a null edit writes
//           with no undo).
//   delete: Remove(edit, context, generic).
// Verification (independent of the host's answers): the R14-B tree walk (twice, equal) before / after: every node
// outside the marker track identical; inside it exactly the requested insert / change / removal (the others' content
// unchanged; the host may re-order by position); the target's number and text in memory; its seconds by the gated
// getters (slot 20 / 22, the 15 readMarker getters) with the marker track context; our label on top, one step.
// 16 differences: start/end_project_native and *_bars_beats are refused by name (the conversions are not ported); the
// label is "Codex16 marker edit <pid> <request>"; the undo is Edit|Undo (GUndoManager slot 5 is MEDIUM on 16).
namespace tap = host16::tracks_arrange_profile;
namespace taf = host16::tracks_arrange_profile::facts;
static const GateTable kArrangeTable = {tap::kArrangeTargets, tap::kArrangeTargetCount, tap::kArrangeBodies, tap::kArrangeBodyCount};
constexpr unsigned kMarkerBudget = 20;   // lookups 2, context, setMode, setId, setters 3, getters 2 + 2, Add / Remove, Submit, releases 3 (+ spare)

struct MarkerIds { const char *setName, *getStart, *setStart, *getLength, *setLength, *setId, *typedRelease, *id, *text; };
static constexpr MarkerIds kMarkerIds[2] = {
    {"a.marker.MMarkerEvent.setName", "a.marker.MMarkerEvent.getStart", "a.marker.MMarkerEvent.setStart", nullptr, nullptr, "a.marker.MMarkerEvent.setId",
     "a.marker.MMarkerEvent.typedRelease", "a.marker.MMarkerEvent.id(memory)", "a.marker.MMarkerEvent.text(memory)"},
    {"a.marker.MRangeMarkerEvent.setName", "a.marker.MRangeMarkerEvent.getStart", "a.marker.MRangeMarkerEvent.setStart", "a.marker.MRangeMarkerEvent.getLength",
     "a.marker.MRangeMarkerEvent.setLength", "a.marker.MRangeMarkerEvent.setId", "a.marker.MRangeMarkerEvent.typedRelease", "a.marker.MRangeMarkerEvent.id(memory)",
     "a.marker.MRangeMarkerEvent.text(memory)"}};

// ── the 15 grammar (p0_marker_edit::parse): scope, then key=value sections in any order, each at most once ──
enum class MAction : uint8_t { Create, Edit, Delete };
struct MarkerRequest {
    unsigned pid; unsigned long long root, track, event;
    bool type, cycle, hasStart, hasEnd, hasDesc, startMusical, endMusical;
    double start, end; wchar_t desc[256];
};
static bool markerRef(const char* v, size_t n, unsigned long long& out) {   // from_chars base 16: hex digits only, non-zero
    if (!n || n > 16) return false;
    unsigned long long x = 0;
    for (size_t i = 0; i < n; ++i) {
        const char c = v[i]; const int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
        if (d < 0) return false;
        x = x << 4 | static_cast<unsigned>(d);
    }
    out = x; return x != 0;
}
static bool markerSeconds(const char* v, size_t n, double& out) {   // a decimal number (from_chars general): no sign but '-', no hex, finite
    if (!n || n > 64) return false;
    char b[65] = {};
    for (size_t i = 0; i < n; ++i) {
        const char c = v[i];
        const bool expSign = (c == '+' || c == '-') && i && (v[i - 1] == 'e' || v[i - 1] == 'E');
        if (!((c >= '0' && c <= '9') || c == '.' || c == 'e' || c == 'E' || (c == '-' && !i) || expSign)) return false;
        b[i] = c;
    }
    char* end = nullptr; out = strtod(b, &end);
    return end == b + n && std::isfinite(out);
}
static bool markerBarsBeats(const char* v, size_t n) {   // bar.beat[.tick], 1..9 digits each, bar / beat >= 1 (15 grammar; refused on 16 after the parse)
    long long f[3] = {}; int k = 0; size_t i = 0;
    while (k < 3) {
        size_t j = i; long long x = 0;
        while (j < n && v[j] != '.') { if (v[j] < '0' || v[j] > '9' || j - i >= 9) return false; x = x * 10 + (v[j] - '0'); ++j; }
        if (j == i) return false;
        f[k++] = x;
        if (j == n) break;
        i = j + 1;
        if (i >= n || k == 3) return false;
    }
    return k >= 2 && f[0] >= 1 && f[1] >= 1;
}
static bool markerDescription(const char* v, size_t n, wchar_t* out) {   // "-" = empty; else UTF-8 hex pairs, no NUL byte, valid UTF-8 (<= 255 units on 16)
    out[0] = 0;
    if (n == 1 && v[0] == '-') return true;
    if (!n || (n & 1) || n > 2040) return false;
    char utf8[1021] = {};
    for (size_t i = 0; i < n; i += 2) {
        unsigned long long x = 0;
        if (!markerRef(v + i, 2, x) || x > 0xff) return false;   // non-zero pair
        utf8[i / 2] = static_cast<char>(x);
    }
    const int units = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8, static_cast<int>(n / 2), nullptr, 0);
    if (units <= 0 || units > 255) return false;
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8, static_cast<int>(n / 2), out, 255) != units) return false;
    out[units] = 0;
    return true;
}
static bool parseMarker(const char* wire, MarkerRequest& r, MAction a) {
    rc::resetInPlace(r);
    if (!twc::parseScope(wire, r.pid, r.root)) return false;
    const char* p = wire;
    bool startNative = false, endNative = false, startBars = false, endBars = false;
    while (*p) {
        const char* colon = strchr(p, ':');
        const size_t len = colon ? static_cast<size_t>(colon - p) : strlen(p);
        if (colon && !colon[1]) return false;   // a trailing empty section
        const char* eq = static_cast<const char*>(memchr(p, '=', len));
        if (!eq) return false;
        const size_t kl = static_cast<size_t>(eq - p); const char* v = eq + 1; const size_t vl = len - kl - 1;
        auto key = [&](const char* k) { return strlen(k) == kl && !memcmp(p, k, kl); };
        if (key("track_ref") && !r.track) { if (!markerRef(v, vl, r.track)) return false; }
        else if (key("event_ref") && !r.event && a != MAction::Create) { if (!markerRef(v, vl, r.event)) return false; }
        else if (key("type") && !r.type && a == MAction::Create) {
            if (vl == 8 && !memcmp(v, "position", 8)) r.cycle = false; else if (vl == 5 && !memcmp(v, "cycle", 5)) r.cycle = true; else return false;
            r.type = true;
        } else if ((key("start_seconds") || key("end_seconds")) && a != MAction::Delete) {
            const bool s = key("start_seconds"); bool& has = s ? r.hasStart : r.hasEnd;
            if (has || !markerSeconds(v, vl, s ? r.start : r.end)) return false;
            has = true;
        } else if ((key("start_project_native") || key("end_project_native")) && a != MAction::Delete) {
            const bool s = key("start_project_native"); bool& has = s ? startNative : endNative; double x = 0;
            if (has || !markerSeconds(v, vl, x)) return false;
            has = true;
        } else if ((key("start_bars_beats") || key("end_bars_beats")) && a != MAction::Delete) {
            const bool s = key("start_bars_beats"); bool& has = s ? startBars : endBars;
            if (has || !markerBarsBeats(v, vl)) return false;
            has = true;
        } else if (key("description_utf8_hex") && a != MAction::Delete && !r.hasDesc) {
            if (!markerDescription(v, vl, r.desc)) return false;
            r.hasDesc = true;
        } else return false;
        p = colon ? colon + 1 : p + len;
    }
    if (!r.track) return false;
    if (int(r.hasStart) + int(startNative) + int(startBars) > 1 || int(r.hasEnd) + int(endNative) + int(endBars) > 1) return false;   // one unit per endpoint
    r.startMusical = startNative || startBars; r.endMusical = endNative || endBars;
    const bool hasStart = r.hasStart || r.startMusical, hasEnd = r.hasEnd || r.endMusical;
    if (a == MAction::Create) return r.type && hasStart && r.cycle == hasEnd;
    return r.event && (a == MAction::Delete || hasStart || hasEnd || r.hasDesc);
}
static void markerLabel(wchar_t* out, size_t cap, unsigned long pid, unsigned long long request) {   // ownership = exact equality
    wchar_t tmp[96] = {}; size_t o = 0;
    auto put = [&](const wchar_t* t) { while (*t && o + 1 < 96) tmp[o++] = *t++; };
    auto num = [&](unsigned long long x) { wchar_t d[24]; size_t n = 0; do { d[n++] = static_cast<wchar_t>(L'0' + x % 10); x /= 10; } while (x && n < 24); while (n && o + 1 < 96) tmp[o++] = d[--n]; };
    put(L"Codex16 marker edit "); num(pid); put(L" "); num(request);
    size_t i = 0; for (; i + 1 < cap && tmp[i]; ++i) out[i] = tmp[i];
    if (cap) out[i] = 0;
}
static bool closeSeconds(double a, double b) { const double m = std::fabs(b) > 1.0 ? std::fabs(b) : 1.0; return std::fabs(a - b) <= 1e-9 * m; }   // 15 closeSeconds

// ── the marker frame of one track, from the last walk (tr::snaps[1], read right after readTree) ──
struct MarkerScan {
    const char* why; int trackNode; unsigned count, idCount;
    bool found; uintptr_t obj; bool cycle, textOk; int32_t id; unsigned textLen; wchar_t text[256];
};
static int32_t markerIdsSeen[tr::kMaxPerList];   // static: the numbers of one type on the track (create: the smallest free one)
static bool isMarkerElem(const tr::TNode& n, bool& cycle) {
    if (n.kind != tr::Kind::Element || n.cls < 0) return false;
    const auto e = ttp::kElementClasses[n.cls].elem;
    cycle = e == ttp::Elem::RangeMarker;
    return e == ttp::Elem::Marker || e == ttp::Elem::RangeMarker;
}
static void scanMarkers(uintptr_t trackObj, uintptr_t eventObj, bool idsOfCycle, MarkerScan& m) {
    rc::resetInPlace(m); m.trackNode = -1;
    const tr::Snapshot& s = tr::snaps[1];
    for (unsigned i = 1; i < s.count && i < tr::kMaxNodes; ++i) {
        const tr::TNode& n = tr::nodeAt(s, i);
        if (n.obj == trackObj && n.kind == tr::Kind::Track) { m.trackNode = static_cast<int>(i); break; }
    }
    if (m.trackNode < 0) { m.why = "track_ref_not_a_track_in_the_current_project_tree"; return; }
    const tr::TNode& t = tr::nodeAt(s, static_cast<unsigned>(m.trackNode));
    if (t.cls < 0 || strcmp(ttp::kTrackClasses[t.cls].shortName, "MMarkerTrackEvent")) { m.why = "track_ref_not_a_marker_track"; return; }
    for (unsigned i = static_cast<unsigned>(m.trackNode) + 1; i < s.count && i < tr::kMaxNodes; ++i) {
        const tr::TNode& n = tr::nodeAt(s, i);
        if (n.parent != m.trackNode) continue;
        bool cycle = false;
        if (!isMarkerElem(n, cycle) || !n.geometry) { m.why = "marker_track_element_class_not_a_marker"; return; }
        ++m.count;
        if (cycle == idsOfCycle && m.idCount < tr::kMaxPerList) markerIdsSeen[m.idCount++] = n.markerId;
        if (n.obj != eventObj || !eventObj) continue;
        m.found = true; m.obj = n.obj; m.cycle = cycle; m.id = n.markerId; m.textOk = n.nameOk;
        m.textLen = n.nameLen < 255 ? n.nameLen : 255;
        for (unsigned j = 0; j < m.textLen; ++j) m.text[j] = tr::poolAt(s, n.nameAt + j);
        m.text[m.textLen] = 0;
        if (n.nameTruncated) m.textOk = false;
    }
}
static bool markerIdTaken[tr::kMaxPerList + 2];   // static: numbers 1..n+1 taken (the answer is always among them)
static int32_t smallestFreeId(unsigned n) {   // 15: the smallest number >= 1 not taken by a marker of the same type on the track
    if (n > tr::kMaxPerList) return 0;
    for (unsigned i = 0; i <= n + 1; ++i) markerIdTaken[i] = false;
    for (unsigned i = 0; i < n; ++i) if (markerIdsSeen[i] >= 1 && static_cast<unsigned>(markerIdsSeen[i]) <= n + 1) markerIdTaken[markerIdsSeen[i]] = true;
    for (unsigned want = 1; want <= n + 1; ++want) if (!markerIdTaken[want]) return static_cast<int32_t>(want);
    return 0;   // (unreachable: n numbers cannot fill 1..n+1) -> marker_id_space_exhausted
}
static int elementClassIndex(bool cycle) {
    for (size_t i = 0; i < sizeof(ttp::kElementClasses) / sizeof(ttp::kElementClasses[0]); ++i)
        if (ttp::kElementClasses[i].elem == (cycle ? ttp::Elem::RangeMarker : ttp::Elem::Marker)) return static_cast<int>(i);
    return -2;
}
// the structural effect: every node outside the marker track identical; inside it exactly the requested change
static Proj mBefore;   // static (~0.6 MB): this op's before frame (pNow stays the shared scratch read)
static const char* markerEffect(const Proj& b, const Proj& a, uintptr_t track, MAction act, uintptr_t target, int wantCls) {
    unsigned i = 0, j = 0;
    for (;;) {   // the sequences without the track's children (the track is a leaf list: its children are contiguous)
        while (i < b.count && b.n[i].parentObj == track) ++i;
        while (j < a.count && a.n[j].parentObj == track) ++j;
        if (i == b.count || j == a.count) break;
        const PNode& x = b.n[i]; const PNode& y = a.n[j];
        if (x.obj != y.obj || x.parentObj != y.parentObj || x.index != y.index || x.cls != y.cls || x.kind != y.kind || boundFlags312(x) != boundFlags312(y) || x.content != y.content) return "a_node_outside_the_marker_track_changed";
        ++i; ++j;
    }
    if (i != b.count || j != a.count) return "the_tree_outside_the_marker_track_changed";
    unsigned nb = 0, na = 0; bool seen = false;
    for (unsigned k = 0; k < b.count; ++k) if (b.n[k].parentObj == track) ++nb;
    for (unsigned k = 0; k < a.count; ++k) {
        if (a.n[k].parentObj != track) continue;
        ++na;
        const PNode& y = a.n[k];
        const int at = findNode(b, y.obj);
        if (at < 0 || b.n[at].parentObj != track) {   // a new marker
            if (act != MAction::Create || y.obj != target || seen) return "an_unexpected_marker_appeared";
            if (y.cls != wantCls) return "the_new_marker_is_not_the_wanted_type";
            seen = true; continue;
        }
        const PNode& x = b.n[at];
        if (x.cls != y.cls || x.kind != y.kind || boundFlags312(x) != boundFlags312(y)) return "a_marker_changed_class_or_flags";
        if (y.obj == target) { if (act == MAction::Delete) return "the_deleted_marker_is_still_present"; seen = true; continue; }
        if (x.content != y.content) return "another_marker_changed";
    }
    if (act == MAction::Create && (na != nb + 1 || !seen)) return "the_new_marker_is_not_in_the_track";
    if (act == MAction::Delete && (na + 1 != nb || seen)) return "the_marker_count_did_not_drop_by_one";
    if (act == MAction::Edit && (na != nb || !seen)) return "the_edited_marker_is_missing";
    return nullptr;
}

// ── the receipt (15 markerReceipt: one at a time; value copies only, no host object retained) ──
struct MarkerReceipt {
    unsigned long long request = 0; unsigned pid = 0; uintptr_t root = 0, history = 0, entry = 0, node = 0, previousEntry = 0, previousNode = 0, epoch = 0;
    uint64_t beforeToken = 0, afterToken = 0; bool owned = false, read = false, verified = false, undoAttempted = false;
    wchar_t label[96] = {};
};
static MarkerReceipt mrc;
static bool arrangePending();   // any receipt of this family pending (15: one pending ordinary edit blocks the next)
struct ArrangeCounters { unsigned long long submitted = 0, verified = 0, undone = 0, released = 0; };
static ArrangeCounters acount;
struct MarkerRun {
    bool staged = false, submitted = false, released = false, eventHeld = false; const char* why = nullptr; unsigned calls = 0;
    int32_t modeResult = 0, lastResult = 0; double priorStart = 0, priorLength = 0, afterStart = 0, afterLength = 0; bool afterTimes = false;
};
static MarkerRun mrun;
using GetTimeFn = double (*)(void*, void*);
using SetIdFn = void (*)(void*, int32_t);

static const char* markerRegCheck(bool cycle) {   // the detached marker's registry entry (memory) before its lookup
    const auto& r = tap::kMarkerRegs[cycle ? tap::kRegMarkerCycle : tap::kRegMarkerPosition];
    unsigned char iid[16] = {}; uintptr_t creator = 0;
    if (!rd(state.base + r.entryRva + wf::kRegIid, iid, sizeof(iid)) || memcmp(iid, r.iid, sizeof(iid))) return "marker_registry_entry_iid_mismatch";
    if (!rdv(state.base + r.entryRva + wf::kRegCreator, creator) || creator != state.base + r.creatorRva) return "marker_registry_entry_creator_mismatch";
    return nullptr;
}
// the context must be the marker track's own (15 parentContext): MEditContext@0, [+0x28] = the track primary, [+0x30] = its list
static const char* markerContextCheck(uintptr_t ctxU, uintptr_t trackObj) {
    const uintptr_t p = ctxU - taf::kCtxIfaceInPrimary;
    uintptr_t vt = 0, event = 0, owner = 0, list = 0;
    if (!rdv(p, vt) || vt != state.base + taf::kEditCtxPrimaryVtRva || !fgate(kArrangeTable, p, "a.ctx.owner(memory)", false)) return "marker_context_primary_class_mismatch";
    if (!rdv(p + taf::kCtxEvent, event) || event != trackObj) return "marker_context_is_not_the_marker_tracks(event)";
    if (!fgate(kArrangeTable, trackObj, "a.markerTrack.container(memory)", false)) return "marker_track_class_gate_refused";
    if (!rdv(p + taf::kCtxOwner, owner) || !rdv(trackObj + taf::kTrackContainer, list) || !owner || owner != list) return "marker_context_owner_is_not_the_marker_list";
    return nullptr;
}
static bool markerGet(uintptr_t generic, const char* id, uintptr_t ctx, double& out) {
    const uintptr_t t = ftarget(kArrangeTable, generic, id);
    if (!t) { mrun.why = "marker_getter_call_gate_refused"; return false; }
    out = reinterpret_cast<GetTimeFn>(callAddress(t))(reinterpret_cast<void*>(generic), reinterpret_cast<void*>(ctx)); wcall(); ++mrun.calls;
    if (!std::isfinite(out)) { mrun.why = "marker_getter_not_finite"; return false; }
    return true;
}
static bool markerSetTime(uintptr_t generic, const char* id, uintptr_t ctx, double v, uintptr_t edit, setter_guard::Fresh fresh = {}) {
    const uintptr_t t = ftarget(kArrangeTable, generic, id);
    if (!t) { mrun.why = "marker_setter_call_gate_refused"; return false; }
    if (!ctx || generic <= taf::kMarkerGenericInPrimary || !setter_guard::allowed(generic - taf::kMarkerGenericInPrimary, ctx, edit, fresh)) {
        mrun.why = "marker_or_part_setter_needs_mode_zero_edit_or_fresh_detached_marker"; return false;
    }
    mrun.lastResult = reinterpret_cast<SetTime>(callAddress(t))(reinterpret_cast<void*>(generic), reinterpret_cast<void*>(ctx), v, reinterpret_cast<void*>(edit)); wcall(); ++mrun.calls;
    if (mrun.lastResult != 0) { mrun.why = "host_marker_setter_rejected"; return false; }
    return true;
}
static bool markerSetText(uintptr_t generic, const char* id, uintptr_t ctx, const wchar_t* text, uintptr_t edit, setter_guard::Fresh fresh = {}) {
    const uintptr_t t = ftarget(kArrangeTable, generic, id);
    if (!t) { mrun.why = "marker_setter_call_gate_refused"; return false; }
    if (!ctx || generic <= taf::kMarkerGenericInPrimary || !setter_guard::allowed(generic - taf::kMarkerGenericInPrimary, ctx, edit, fresh)) {
        mrun.why = "marker_or_part_setter_needs_mode_zero_edit_or_fresh_detached_marker"; return false;
    }
    mrun.lastResult = reinterpret_cast<SetNameFn>(callAddress(t))(reinterpret_cast<void*>(generic), reinterpret_cast<void*>(ctx), text, reinterpret_cast<void*>(edit)); wcall(); ++mrun.calls;
    if (mrun.lastResult != 0) { mrun.why = "host_marker_description_rejected"; return false; }
    return true;
}

static void markerStageFailure(FILE* f, const char* precommit, unsigned long long calls) {   // 15: marker_stage_or_before_state_unverified (nothing submitted)
    ++ws.refusals;
    fputs("\"ok\":false,\"submitted\":false,\"submit_count\":0,\"error\":\"marker_stage_or_before_state_unverified\",\"why\":", f); js(f, precommit ? precommit : mrun.why);
    fprintf(f, ",\"host_results\":{\"set_mode\":%d,\"last\":%d,\"trusted\":false},\"aggregate_released\":%s,\"nothing_reached_the_history\":true,\"host_calls_this_request\":%llu,\"gate\":",
            mrun.modeResult, mrun.lastResult, jb(run.ledger.aggObtained == run.ledger.aggReleased), calls);
    emitGateLog(f, true); fputc(',', f); emitLedger(f); fputc(',', f); emitLevelMembers(f); fputs(",\"project_touched\":false}", f);
}
static void markerFault(FILE* f, bool submitted, unsigned long long calls) {
    state.hostFault = true; latch("w11_marker", "read_chain_guarded_fault_during_host_call"); wdrop("host_fault");
    fprintf(f, "\"ok\":false,\"submitted\":%s,\"submit_count\":%d,\"error\":\"read_chain_guarded_fault_during_host_call\",\"state_unknown\":true,\"result_unknown\":true,\"host_calls_this_request\":%llu,",
            jb(submitted), submitted ? 1 : 0, calls);
    emitLevelMembers(f); fputs(",\"project_touched\":null,\"what_to_do\":\"look at Cubase: Edit menu shows the top undo entry; the bridge is latched\"}", f);
}

static void opMarker(FILE* f, const char* op, MAction act) {
    if (!needLevel(f, 11)) return;
    static MarkerRequest q;
    if (!requestIdNow || !parseMarker(argsOf(op), q, act) || q.pid != GetCurrentProcessId()) return refuse15(f, "explicit_current_project_marker_and_fields_required");
    if (q.startMusical || q.endMusical)
        return refuse15(f, "project_native_and_bars_beats_marker_positions_not_ported_on_16", "the 15 projectNativeToSeconds / projectBarsBeatsToNative conversions ported on 16 (tempo and signature maps read) and compared with one marker placed by hand");
    if (arrangePending()) return refuse15(f, "qualified_active_project_and_no_unresolved_marker_receipt_required");
    if (const char* refusal = hostCallRefusal()) return refuse15(f, refusal);
    gateLogReset();
    static Registry g; static TransportMemory t; static History h0, h1, hp;
    if (!guardedRegistry(g)) { if (g.identityMismatch) latch("4_registry", g.error); return refuse15(f, g.error ? g.error : "registry_unavailable"); }
    if (!g.activeRoot || g.activeRoot != static_cast<uintptr_t>(q.root)) return refuse15(f, "qualified_active_project_and_no_unresolved_marker_receipt_required");
    if (!guardedTransportMemory(t, g.activeRoot)) return refuse15(f, t.error ? t.error : "transport_memory_unavailable");
    if (!guardedHistory(h0, g.activeRoot)) { if (h0.mismatch) latch("w1_history", h0.error); return h0.error && !strcmp(h0.error, "history_changed_during_read") ? busy15(f, h0.error) : refuse15(f, "native_marker_history_required"); }
    const uintptr_t trackObj = static_cast<uintptr_t>(q.track) - ttp::kGeneric, eventObj = act == MAction::Create ? 0 : static_cast<uintptr_t>(q.event) - ttp::kGeneric;
    static MarkerScan before;
    if (!readTree(pNow, g.activeRoot)) return refuse15(f, pNow.error);
    scanMarkers(trackObj, eventObj, q.cycle, before);
    auto frameRefusal = [&](const char* why) {
        ++ws.refusals;
        fputs("\"ok\":false,\"submitted\":false,\"submit_count\":0,\"error\":\"complete_marker_track_frame_and_native_context_required\",\"why\":", f); js(f, why);
        fputs(",\"executed\":false,\"host_calls_this_request\":0,", f); emitLevelMembers(f); fputs(",\"project_touched\":false,\"host_verified_on_build\":false}", f);
    };
    if (before.why) return frameRefusal(before.why);
    if (act != MAction::Create && !before.found) return frameRefusal("event_ref_not_a_marker_of_this_track");
    if (act != MAction::Create && !before.textOk) return frameRefusal("marker_text_unreadable_or_longer_than_255_units");
    const bool cycle = act == MAction::Create ? q.cycle : before.cycle;
    if (act == MAction::Edit && q.hasEnd && !cycle) return refuse15(f, "position_marker_has_no_end");
    if (act == MAction::Create && cycle && !(q.end > q.start)) return refuse15(f, "cycle_marker_end_must_follow_start");
    int32_t number = before.id;
    if (act == MAction::Create) { number = smallestFreeId(before.idCount); if (!number) return refuse15(f, "marker_id_space_exhausted"); }
    if (const char* busy = userBusy(&t, &h0)) return busy15(f, busy);
    const MarkerIds& ids = kMarkerIds[cycle ? 1 : 0];
    const uintptr_t generic = eventObj ? eventObj + ttp::kGeneric : 0, trackGeneric = trackObj + ttp::kGeneric;
    // the gates of every call this request can make, before the first one (a created marker is gated again once it exists)
    bool gated = false; const char* regWhy = nullptr;
    auto gates = [&] {
        NativeRegionCacheScope regions;
        gated = fbodies(kArrangeTable) && wbodiesOf(3);
        for (size_t i = 0; gated && i < kArrangeTable.count; ++i) {
            const auto& e = kArrangeTable.rows[i];
            if (e.role == calls::Role::Call && !strncmp(e.id, "a.marker.", 9) && !twImageGate(e)) gated = false;
        }
        if (gated && generic) gated = fgate(kArrangeTable, generic, ids.getStart, true) && fgate(kArrangeTable, generic, ids.setStart, true) &&
                                      fgate(kArrangeTable, generic, ids.setName, true) && fgate(kArrangeTable, eventObj, ids.setId, false) &&
                                      (!cycle || (fgate(kArrangeTable, generic, ids.getLength, true) && fgate(kArrangeTable, generic, ids.setLength, true)));
        if (gated) gated = fgate(kArrangeTable, trackObj, "a.markerTrack.container(memory)", false);
        if (gated && act == MAction::Create) regWhy = markerRegCheck(cycle);   // the detached marker's registry entry (memory), before any call
    };
    if (!H16_GUARD(gates, "host16_tracks_arrange_gates") || !gated) {
        ++ws.refusals;
        fputs("\"ok\":false,\"submitted\":false,\"submit_count\":0,\"error\":\"marker_call_targets_or_body_pins_unqualified\",\"gate\":", f); emitGateLog(f, true);
        fputs(",\"executed\":false,\"host_calls_this_request\":0,", f); emitLevelMembers(f); fputs(",\"project_touched\":false}", f); return;
    }
    if (regWhy) return refuse15(f, regWhy, "the marker registry entry .data 0x58b6080 / 0x58b60c0 read live (IID + creator) after the project opened");
    if (const char* gate = editGateRefusal()) return refuse15(f, gate, gateResolver(gate));   // the W2 data flag: zero host calls
    mBefore = pNow;
    const unsigned long long callsBefore = state.hostCalls;
    rc::resetInPlace(mrun); rc::resetInPlace(run);
    uintptr_t aggU = 0, ctxU = 0, typed = 0;
    auto release = [&] {   // every path after an object was obtained: a detached marker not added, the context, the aggregate (W2 ledger)
        if (mrun.released) return;
        if (typed && mrun.eventHeld) {
            const uintptr_t tr0 = setter_guard::detached(typed - taf::kMarkerTypedInPrimary) ?
                ftarget(kArrangeTable, typed, ids.typedRelease) : 0;
            if (!tr0) { ++run.ledger.unreleasable; run.ledger.unreleasableWhy = "detached_marker_release_gate_refused"; }
            else { reinterpret_cast<ReleaseFn>(callAddress(tr0))(reinterpret_cast<void*>(typed)); wcall(); ++mrun.calls; ++run.ledger.eventsReleased; }
            mrun.eventHeld = false;
        }
        if (ctxU) releaseCtx(ctxU);
        if (aggU) releaseAgg(aggU);
        mrun.released = true;
    };
    // phase A: the marker track context (and, for an edit, the prior seconds by the getters: the 15 capture)
    auto phaseA = [&] {
        NativeRegionCacheScope regions;
        ctxU = acquireContext(g.activeRoot, trackGeneric);
        if (!ctxU) { mrun.why = run.why ? run.why : "marker_track_context_refused"; return; }
        if (const char* why = markerContextCheck(ctxU, trackObj)) { mrun.why = why; release(); return; }
        if (act == MAction::Edit) {
            if (!markerGet(generic, ids.getStart, ctxU, mrun.priorStart) || (cycle && !markerGet(generic, ids.getLength, ctxU, mrun.priorLength))) { release(); return; }
            if (cycle && !(mrun.priorLength > 0)) { mrun.why = "cycle_marker_length_not_positive"; release(); return; }
        }
    };
    if (!H16_GUARD(phaseA, "host16_tracks_arrange_context")) return markerFault(f, false, state.hostCalls - callsBefore);
    if (mrun.why) {
        if (!run.ledger.balanced()) keptObject("w11_marker", run.ledger.unreleasableWhy ? run.ledger.unreleasableWhy : "edit_object_ledger_unbalanced");
        return markerStageFailure(f, nullptr, state.hostCalls - callsBefore);
    }
    // desired (15 run): create = request; edit = prior with the given fields (a cycle end follows a moved start)
    double dStart = q.start, dEnd = q.hasEnd ? q.end : q.start; const wchar_t* dText = q.hasDesc ? q.desc : L"";
    bool chStart = true, chLength = cycle, chText = act == MAction::Create && q.hasDesc && q.desc[0];
    if (act == MAction::Edit) {
        const double pEnd = cycle ? mrun.priorStart + mrun.priorLength : mrun.priorStart;
        dStart = q.hasStart ? q.start : mrun.priorStart;
        dEnd = cycle ? (q.hasEnd ? q.end : pEnd + (dStart - mrun.priorStart)) : dStart;
        dText = q.hasDesc ? q.desc : before.text;
        chStart = dStart != mrun.priorStart; chLength = cycle && dEnd - dStart != pEnd - mrun.priorStart; chText = wcscmp(dText, before.text) != 0;
        if (!chStart && dEnd == pEnd && !chText) {   // the 15 no-op
            auto rel = [&] { NativeRegionCacheScope regions; release(); };
            if (!H16_GUARD(rel, "host16_tracks_arrange_release")) return markerFault(f, false, state.hostCalls - callsBefore);
            fprintf(f, "\"ok\":true,\"submitted\":false,\"changed\":false,\"host_calls_this_request\":%llu,", state.hostCalls - callsBefore);
            emitLedger(f); fputc(',', f); emitLevelMembers(f); fputs(",\"project_touched\":false}", f); return;
        }
        if (cycle && !(dEnd > dStart)) {
            auto rel = [&] { NativeRegionCacheScope regions; release(); };
            if (!H16_GUARD(rel, "host16_tracks_arrange_release")) return markerFault(f, false, state.hostCalls - callsBefore);
            return refuse15(f, "cycle_marker_end_must_follow_start");
        }
    }
    // the receipt (15: pending from here)
    rc::resetInPlace(mrc);
    mrc.request = requestIdNow; mrc.pid = q.pid; mrc.root = g.activeRoot; mrc.history = h0.history; mrc.epoch = ws.scopeEpoch; mrc.previousEntry = h0.top.entry; mrc.previousNode = h0.top.node;
    mrc.beforeToken = mBefore.token;
    markerLabel(mrc.label, 96, GetCurrentProcessId(), mrc.request);
    uintptr_t resultObj = eventObj, tMode = 0, tSubmit = 0, tAdd = 0, tRemove = 0;
    // phase B: the aggregate, mode 0, staging (15 stage)
    auto stage = [&] {
        NativeRegionCacheScope regions;
        if (const char* why = registryCheck(false, false)) { mrun.why = why; release(); return; }
        if (act == MAction::Create) if (const char* why = markerRegCheck(cycle)) { mrun.why = why; release(); return; }
        aggU = acquireAggregate();
        if (!aggU) { mrun.why = run.why ? run.why : "edit_aggregate_lookup_refused"; release(); return; }
        tMode = wtarget(aggU, "w.agg.setMode"); tSubmit = wtarget(aggU, "w.agg.submit"); tAdd = wtarget(aggU, "w.agg.add"); tRemove = wtarget(aggU, "w.agg.remove");
        if (!tMode || !tSubmit || !tAdd || !tRemove) { mrun.why = "edit_aggregate_call_gate_refused"; release(); return; }
        void* agg = reinterpret_cast<void*>(aggU);
        mrun.modeResult = reinterpret_cast<ModeFn>(callAddress(tMode))(agg, 0); wcall(); ++mrun.calls;
        if (mrun.modeResult != 0 || !modeIsZero(aggU)) { mrun.why = "supported_mode_zero_edit_aggregate_required"; release(); return; }
        if (act == MAction::Delete) {
            mrun.lastResult = reinterpret_cast<AddRemoveFn>(callAddress(tRemove))(agg, reinterpret_cast<void*>(ctxU), reinterpret_cast<void*>(generic)); wcall(); ++mrun.calls;
            if (mrun.lastResult != 0) { mrun.why = "host_remove_rejected"; release(); return; }
        } else if (act == MAction::Edit) {   // only the changed fields, each with the aggregate as its edit (never null)
            if (chStart && !markerSetTime(generic, ids.setStart, ctxU, dStart, aggU)) { release(); return; }
            if (chLength && !markerSetTime(generic, ids.setLength, ctxU, dEnd - dStart, aggU)) { release(); return; }
            if (chText && !markerSetText(generic, ids.setName, ctxU, dText, aggU)) { release(); return; }
        } else {   // create: a NEW detached marker from the host's registry creator (the @64 interface, refcount 1)
            const uintptr_t broker = state.base + calls::facts::kStaticContextRva + wf::kBrokerInContext;
            const uintptr_t tl = wtarget(broker, "w.broker.lookup");
            if (!tl) { mrun.why = "broker_lookup_call_gate_refused"; release(); return; }
            void* out = nullptr;
            run.lookupResult = reinterpret_cast<LookupFn>(callAddress(tl))(reinterpret_cast<void*>(broker), tap::kMarkerRegs[cycle ? tap::kRegMarkerCycle : tap::kRegMarkerPosition].iid, &out); wcall(); ++mrun.calls;
            typed = reinterpret_cast<uintptr_t>(out);
            if (!typed) { mrun.why = "detached_marker_lookup_returned_null"; release(); return; }
            ++run.ledger.eventsObtained;
            const uintptr_t primary = typed - taf::kMarkerTypedInPrimary, g2 = primary + taf::kMarkerGenericInPrimary;
            uintptr_t v0 = 0, v32 = 0, v64 = 0; int32_t id0 = -1;
            if (!rdv(typed, v64) || v64 != state.base + taf::kMarkerVt64[cycle] || !rdv(primary, v0) || v0 != state.base + taf::kMarkerVt0[cycle] ||
                !rdv(g2, v32) || v32 != state.base + taf::kMarkerVt32[cycle] || !fgate(kArrangeTable, typed, ids.typedRelease, true)) {
                ++run.ledger.unreleasable; run.ledger.unreleasableWhy = "detached_marker_of_a_foreign_class_not_released"; mrun.why = "detached_marker_class_mismatch"; release(); return;
            }
            // One creation per marker request. Check the already captured tree
            // once, then only this object's ownership before each direct setter.
            if (!setter_guard::claimMarker(primary, findNode(mBefore, primary) >= 0)) {
                ++run.ledger.unreleasable; run.ledger.unreleasableWhy = "factory_returned_live_or_aliased_marker";
                mrun.why = "detached_marker_is_listed_linked_or_shared"; release(); return;
            }
            if (run.lookupResult != 0) {
                unownedObject("detached_marker_lookup_failed","failed_lookup_no_marker_transfer");
                mrun.why=run.why; release(); return;
            }
            mrun.eventHeld = true;
            const setter_guard::Fresh fresh{primary, aggU};
            if (!rdv(primary + taf::kMarkerId, id0) || id0 != 0 || !fgate(kArrangeTable, typed, ids.id, false)) { mrun.why = "detached_marker_not_fresh"; release(); return; }
            const uintptr_t tId = ftarget(kArrangeTable, primary, ids.setId);
            if (!tId) { mrun.why = "marker_setid_call_gate_refused"; release(); return; }
            if (!setter_guard::allowed(primary, 0, 0, fresh)) { mrun.why = "marker_or_mode_changed_before_set_id"; release(); return; }
            reinterpret_cast<SetIdFn>(callAddress(tId))(reinterpret_cast<void*>(primary), number); wcall(); ++mrun.calls;
            // initialised before Add with a NULL edit and the owner context (15 stage: the detached marker has no history)
            if (!markerSetTime(g2, ids.setStart, ctxU, dStart, 0, fresh) || (cycle && !markerSetTime(g2, ids.setLength, ctxU, dEnd - dStart, 0, fresh)) ||
                (chText && !markerSetText(g2, ids.setName, ctxU, dText, 0, fresh))) { release(); return; }
            // 15 readMarker check before Add: number, text (memory), seconds (the getters)
            static Text tx; int32_t idNow = 0; double s = 0, len = 0;
            if (!rdv(primary + taf::kMarkerId, idNow) || idNow != number || !readFString(primary + taf::kMarkerText, tx) || !tx.ok || tx.truncated || wcscmp(tx.text, dText)) { mrun.why = "detached_marker_readback_differs(number_or_text)"; release(); return; }
            if (!markerGet(g2, ids.getStart, ctxU, s) || (cycle && !markerGet(g2, ids.getLength, ctxU, len))) { release(); return; }
            if (!closeSeconds(s, dStart) || (cycle && !closeSeconds(s + len, dEnd))) { mrun.why = "detached_marker_readback_differs(seconds)"; release(); return; }
            if (!setter_guard::allowed(primary, 0, 0, fresh)) { mrun.why = "aggregate_or_detached_marker_changed_before_add"; release(); return; }
            mrun.lastResult = reinterpret_cast<AddRemoveFn>(callAddress(tAdd))(agg, reinterpret_cast<void*>(ctxU), reinterpret_cast<void*>(g2)); wcall(); ++mrun.calls;
            if (mrun.lastResult != 0) { mrun.why = "host_add_rejected"; release(); return; }
            mrun.eventHeld = false; ++run.ledger.eventsAdded;   // added: the host's insert command owns the reference now (15)
            resultObj = primary;
        }
        if (!modeIsZero(aggU)) { mrun.why = "aggregate_mode_changed_during_staging"; release(); return; }
        mrun.staged = true;
    };
    if (!H16_GUARD(stage, "host16_tracks_arrange_stage")) { mrc.request = 0; return markerFault(f, false, state.hostCalls - callsBefore); }
    // precommit (15: capture == before, exact history, mode 0): nothing executed before Submit
    const char* precommit = nullptr;
    if (mrun.staged) {
        if (!readTree(pNow, g.activeRoot) || !sameBoundTree312(pNow,mBefore)) precommit = "staging_changed_the_track_tree_before_submit";
        else if (!beforeEditSubmit(11, t, h0, hp)) precommit = "history_changed_or_busy_before_submit";
    }
    auto commit = [&] {
        NativeRegionCacheScope regions;
        if (!mrun.staged || precommit) { release(); return; }
        if (!modeIsZero(aggU)) { mrun.why = "aggregate_mode_changed_before_submit"; release(); return; }
        if (!granted(11) || !projectIsActiveRoot(g.activeRoot)) { mrun.why = "submit_project_is_not_the_active_mroot(would_reach_the_global_history)"; release(); return; }
        mrun.submitted = true; ++ws.editsSubmitted; ++acount.submitted; wcall(); ++mrun.calls;
        reinterpret_cast<SubmitFn>(callAddress(tSubmit))(reinterpret_cast<void*>(aggU), reinterpret_cast<void*>(g.activeRoot), mrc.label);
    };
    if (!H16_GUARD(commit, "host16_tracks_arrange_submit")) return markerFault(f, mrun.submitted, state.hostCalls - callsBefore);
    if (!mrun.submitted) {
        mrc.request = 0;
        auto rel = [&] { NativeRegionCacheScope regions; release(); };
        if (!H16_GUARD(rel, "host16_tracks_arrange_release")) return markerFault(f, false, state.hostCalls - callsBefore);
        if (!run.ledger.balanced()) keptObject("w11_marker", run.ledger.unreleasableWhy ? run.ledger.unreleasableWhy : "edit_object_ledger_unbalanced");
        return markerStageFailure(f, precommit, state.hostCalls - callsBefore);
    }
    // readback: the tree (memory), the target's number / text (memory) and seconds (getters, the marker track context), the history
    static MarkerScan after;
    mrc.read = freshProject(g.activeRoot, ws.scopeEpoch) && readTree(pNow, g.activeRoot);
    if (mrc.read) scanMarkers(trackObj, act == MAction::Delete ? 0 : resultObj, cycle, after);
    const char* effect = !mrc.read ? (pNow.error ? pNow.error : "after_state_unreadable") : after.why ? after.why :
                         markerEffect(mBefore, pNow, trackObj, act, resultObj, elementClassIndex(cycle));
    if (!effect && act != MAction::Delete && (!after.found || after.id != number || !after.textOk || wcscmp(after.text, dText))) effect = "marker_number_or_text_differs_from_request";
    mrc.afterToken = pNow.token;
    auto times = [&] {
        NativeRegionCacheScope regions;
        if (act != MAction::Delete && after.found) {
            const uintptr_t g2 = resultObj + ttp::kGeneric;
            mrun.afterTimes = markerGet(g2, ids.getStart, ctxU, mrun.afterStart) && (!cycle || markerGet(g2, ids.getLength, ctxU, mrun.afterLength));
        }
        release();
    };
    if (!H16_GUARD(times, "host16_tracks_arrange_readback")) return markerFault(f, true, state.hostCalls - callsBefore);
    if (!effect && act != MAction::Delete && (!mrun.afterTimes || !closeSeconds(mrun.afterStart, dStart) || (cycle && !closeSeconds(mrun.afterStart + mrun.afterLength, dEnd))))
        effect = "marker_seconds_differ_from_request";
    const bool hOk = readSubmittedHistory(11, t, h0, h1);
    const bool oneStep = hOk && oneNewStep(h0, h1);
    const bool ownTop = oneStep && fullLabel(h1.top) && sameLabel(h1.top, mrc.label);
    mrc.owned = ownTop; mrc.entry = ownTop ? h1.top.entry : 0; mrc.node = ownTop ? h1.top.node : 0;
    mrc.verified = ownTop && oneStep && mrc.read && !effect;
    fold16::confirmSubmit222(h0, h1, mrc.label, mrc.verified);
    if (mrc.verified) noteOwned(h1);
    if (mrc.verified) ++acount.verified;
    mrun.calls += run.calls;   // + the W2 route's lookup / context / releases
    if (!run.ledger.balanced()) keptObject("w11_marker", run.ledger.unreleasableWhy ? run.ledger.unreleasableWhy : "edit_object_ledger_unbalanced");
    wuse();
    const char* error = mrc.verified ? nullptr : !oneStep ? "marker_edit_outcome_requires_review(history_did_not_grow_by_exactly_one)" :
                        !ownTop ? "marker_edit_outcome_requires_review(our_label_is_not_the_history_top)" : effect;
    fprintf(f, "\"ok\":%s,\"submitted\":true,\"effect_verified\":%s,\"independent_readback\":%s,\"undo_available\":%s,\"mutation_request_id\":%llu,\"event_ref\":\"%llx\",\"marker_id\":%d",
            jb(mrc.verified), jb(mrc.verified), jb(mrc.read), jb(mrc.owned && mrc.read), mrc.request, static_cast<unsigned long long>(resultObj + ttp::kGeneric), number);
    if (act != MAction::Delete && mrun.afterTimes) { fprintf(f, ",\"start_seconds\":%.17g", mrun.afterStart); if (cycle) fprintf(f, ",\"end_seconds\":%.17g", mrun.afterStart + mrun.afterLength); }
    fputs(",\"submit_count\":1,\"history_ownership\":", f); fputs(jb(mrc.owned), f);
    fputs(",\"error\":", f); js(f, error); fputs(",\"label\":", f); jw(f, mrc.label);
    fprintf(f, ",\"type\":\"%s\",\"action\":\"%s\",\"undo_route_16\":\"Edit|Undo command (host native)\",\"history_before\":", cycle ? "cycle" : "position", act == MAction::Create ? "create" : act == MAction::Edit ? "edit" : "delete");
    emitHistory(f, h0); fputs(",\"history_after\":", f); if (hOk) emitHistory(f, h1); else fputs("null", f);
    fputs(",\"modified_before\":", f); emitModified(f, h0.modified); fputs(",\"modified_after\":", f); emitModified(f, hOk ? h1.modified : -1);
    fputc(',', f); emitLedger(f);
    fprintf(f, ",\"host_calls_this_request\":%llu,\"budget\":%u,", state.hostCalls - callsBefore, kMarkerBudget); emitLevelMembers(f);
    fputs(",\"project_touched\":true,\"saved\":false,\"host_verified_on_build\":false}", f);
}

// ── the receipt controls (15 finish): retain / acknowledge need no level and make no call; undo is W11 Edit|Undo ──
enum class MControl : uint8_t { Keep, Undo, Acknowledge };
static void opMarkerControl(FILE* f, const char* op, MControl c) {
    if (c == MControl::Undo && !needLevel(f, 11)) return;
    unsigned pid = 0; unsigned long long root = 0, request = 0;
    if (!twc::parseControl(argsOf(op), pid, root, request, c == MControl::Acknowledge)) return refuse15(f, "explicit_marker_receipt_scope_required");
    static Registry g;
    const bool active = !hostCallRefusal() && guardedRegistry(g) && g.activeRoot == static_cast<uintptr_t>(root);
    if (pid != GetCurrentProcessId() || !mrc.request || mrc.request != request || mrc.root != static_cast<uintptr_t>(root) || mrc.pid != pid || !active)
        return refuse15(f, "matching_marker_receipt_and_active_project_required");
    if (c == MControl::Keep) {
        if (!mrc.verified || mrc.undoAttempted) return refuse15(f, "verified_marker_edit_required_for_retain");
        rc::resetInPlace(mrc); ++acount.released;
        fputs("\"ok\":true,\"receipt_released\":true,\"native_undo_called\":false,\"host_calls_this_request\":0}", f); return;
    }
    if (c == MControl::Acknowledge) {
        if (mrc.verified && !mrc.undoAttempted) return refuse15(f, "verified_marker_edit_use_retain");
        rc::resetInPlace(mrc); ++acount.released;
        fputs("\"ok\":true,\"receipt_released\":true,\"unknown_effect_acknowledged\":true,\"native_undo_called\":false,\"host_calls_this_request\":0}", f); return;
    }
    gateLogReset();
    static TransportMemory t; static History h0, h1;
    const bool hOk = guardedHistory(h0, g.activeRoot);
    if (!mrc.entry || !mrc.read || mrc.undoAttempted || !hOk || !receiptHistoryTop(mrc, h0) ||
        !readTree(pNow, g.activeRoot) || pNow.token != mrc.afterToken) return refuse15(f, "marker_edit_no_longer_owns_current_native_history");
    if (!guardedTransportMemory(t, g.activeRoot)) return refuse15(f, t.error ? t.error : "transport_memory_unavailable");
    if (const char* busy = userBusy(&t, &h0)) return busy15(f, busy);
    const unsigned long long callsBefore = state.hostCalls;
    static CmdRun r; bool faulted = false;
    undoTop16(r, faulted, h0, t, pNow.token);
    mrc.undoAttempted = r.attempted;
    if (faulted) {
        fprintf(f, "\"ok\":false,\"receipt_released\":false,\"native_undo_called\":%s,\"result_unknown\":%s,\"restored_before\":false,\"error\":\"read_chain_guarded_fault_during_host_call\",\"host_calls_this_request\":%llu,", jb(r.attempted), jb(r.attempted), state.hostCalls - callsBefore);
        emitLevelMembers(f); fputs(",\"project_touched\":null}", f); return;
    }
    const bool hBack = r.executed && readSubmittedHistory(11, t, h0, h1) && confirmMove(r, h0, h1, true, false) && h1.top.entry == mrc.previousEntry && h1.top.node == mrc.previousNode && h1.redo.entry == mrc.entry && sameLabel(h1.redo, mrc.label);
    const bool restored = hBack && readTree(pNow, g.activeRoot) && pNow.token == mrc.beforeToken;
    if (restored && granted(11)) prove(ws.stepRung[11], g.activeRoot);   // the W12 proof: a W11 marker edit undone to the exact prior tree
    if (restored) ++acount.undone;
    if (restored) if (Owned* o = ownedEntry(h0, h0.top)) o->undoWitness = h1.token;
    wuse();
    fprintf(f, "\"ok\":%s,\"receipt_released\":%s,\"native_undo_called\":%s,\"restored_before\":%s,\"undo_route\":\"Edit|Undo command (host native)\",\"is_enabled_raw\":%d,\"host_result\":%d,\"host_result_trusted\":false,\"history_back_at_previous_entry\":%s,\"why\":",
            jb(restored), jb(restored), jb(r.executed), jb(restored), r.enabledRaw, r.result, jb(hBack));
    js(f, restored ? nullptr : !r.executed ? (r.why ? r.why : "edit_undo_not_executed") : !hBack ? "history_not_back_at_the_previous_entry" : "marker_track_not_restored_to_the_prior_state");
    fprintf(f, ",\"host_calls_this_request\":%llu,", state.hostCalls - callsBefore); emitLevelMembers(f);
    fprintf(f, ",\"result_unknown\":%s,\"project_touched\":%s,\"saved\":false,\"host_verified_on_build\":false}", jb(r.attempted && !restored), jb(r.attempted));
    if (restored) rc::resetInPlace(mrc);
}

// ═══ Round 2: MIDI parts (15 midi-part-delete-operation.inc, part-geometry-batch-operation.inc / part-geometry-operation.inc) ═══
//   preview_delete_midi_parts:<scope>:content_policy=include_contents|empty_only:targets=<part_id>@<path>[;...]   (memory only, no level)
//   delete_midi_parts:<scope>:expected_plan=<016x>                                                                    W11
//   inspect_deleted_midi_parts_receipt:<scope>:receipt_id=<016x>                                                      (memory only)
//   control_deleted_midi_parts:<scope>:receipt_id=<016x>:action=undo|retain|abandon                                   undo W11 (Edit|Undo)
//   move_midi_parts_by_delta:<scope>:delta_seconds=<%.17g>:parts=<path>,<part_id>,<before %.17g>[;...]               W11
//   edit_midi_part_geometry:<scope>:action=move:part_path=<path>:part_id=<id>:start=<seconds>                         W11 (slip / size / size_r / size_rn dispatch to geom16)
//   undo_midi_part_geometry / retain_midi_part_geometry (no arguments, the 15 ids)                                    undo W11 (Edit|Undo)
// The route: the W2 mode-0 aggregate; per track ONE context of that track (MRoot@152 slot 16 with the track's generic;
// [ctx+0x28] = the track, [ctx+0x30] = its part list, the marker rule); delete = PProjectEdit Remove (W2 row
// w.agg.remove, 0x2726550) per part; move = generic slot 21 setStart (0x2743060: with the mode-0 edit it appends
// MMoveInsideCommand, 15 0x31a8e30 the same) per part with absolute project seconds; one Submit = one history step.
// Verified independently: the tracks walk before / after (every node outside the targets' tracks identical; inside: the
// deleted parts gone, the moved parts' stored length / offset unchanged, every other part unchanged), the moved parts'
// seconds by the gated getter (slot 20), our label on top, one step. P5 compares all stored MIDI children via P1,
// guarding both content policies, target moves and the original after Undo. Preview reports no seconds (memory only; 15 read them);
// at most 8 targets per request; the label "Codex16 ..."; undo is Edit|Undo; no redo.
constexpr unsigned kPartMax = 512;   // more than the 3500 characters of a wire can name (15: part-geometry-batch-operation.inc:9,45)
struct PartTarget {
    uintptr_t obj, track; const char* container; unsigned depth, k; uint32_t path[tr::kMaxDepth + 2];
    double expected, want, prior, after; double g[3]; bool hasExpected, afterOk, nameOk; unsigned nameLen; wchar_t name[256];
};
struct PartTrackCtx { uintptr_t obj, ctx; const char* container; };
struct PartJob { unsigned n, nk; PartTarget t[kPartMax]; PartTrackCtx k[kPartMax]; };
static PartJob pj;   // static: ~4.5 KB
static bool partPathParse(const char* s, size_t n, uint32_t* out, unsigned& depth) {   // 15 pathParse: dotted, <= 8 parts, 0..4095, canonical
    depth = 0; if (!n) return false;
    size_t i = 0;
    for (;;) {
        size_t j = i; unsigned v = 0;
        while (j < n && s[j] != '.') { if (s[j] < '0' || s[j] > '9' || j - i >= 4) return false; v = v * 10 + static_cast<unsigned>(s[j] - '0'); ++j; }
        if (j == i || v > 4095 || (j - i > 1 && s[i] == '0') || depth == 8) return false;
        out[depth++] = v;
        if (j == n) return true;
        i = j + 1; if (i == n) return false;
    }
}
static unsigned nodePath(const tr::Snapshot& s, const tr::TNode& n, uint32_t* out) {
    uint32_t rev[tr::kMaxDepth + 2] = {}; unsigned k = 0;
    for (const tr::TNode* at = &n; at->parent >= 0 && k < tr::kMaxDepth + 2; at = &tr::nodeAt(s, tr::parentIndex(*at))) rev[k++] = at->index;
    for (unsigned j = 0; j < k; ++j) out[j] = rev[k - 1 - j];
    return k;
}
// one target from the last walk (tr::snaps[1]): a MIDI part with exactly this path, on a MIDI / instrument track
static const char* resolvePart(uintptr_t id, const uint32_t* path, unsigned depth, PartTarget& t) {
    const tr::Snapshot& s = tr::snaps[1]; const uintptr_t obj = id - ttp::kGeneric;
    for (unsigned i = 1; i < s.count && i < tr::kMaxNodes; ++i) {
        const tr::TNode& n = tr::nodeAt(s, i);
        if (n.obj != obj) continue;
        if (n.kind != tr::Kind::Element || n.cls < 0 || ttp::kElementClasses[n.cls].elem != ttp::Elem::MidiPart || !n.geometry) return "part_ref_is_not_a_midi_part";
        uint32_t p[tr::kMaxDepth + 2] = {}; const unsigned d = nodePath(s, n, p);
        if (d != depth || memcmp(p, path, d * sizeof(uint32_t))) return "part_path_and_identity_disagree";
        const tr::TNode& tk = tr::nodeAt(s, tr::parentIndex(n));
        if (tk.kind != tr::Kind::Track || tk.cls < 0) return "part_parent_is_not_a_track";
        const char* sn = ttp::kTrackClasses[tk.cls].shortName;
        t.container = !strcmp(sn, "MMidiTrackEvent") ? "a.midiTrack.container(memory)" : !strcmp(sn, "MInstrumentTrackEvent") ? "a.instrumentTrack.container(memory)" : nullptr;
        if (!t.container) return "part_track_class_not_wired_on_16(MIDI and instrument tracks only)";
        t.obj = obj; t.track = tk.obj; t.depth = d; memcpy(t.path, p, sizeof(p));
        t.g[0] = n.g[0]; t.g[1] = n.g[1]; t.g[2] = n.g[2];
        t.nameOk = n.nameOk && !n.nameTruncated; t.nameLen = n.nameLen < 255 ? n.nameLen : 255;
        for (unsigned j = 0; j < t.nameLen; ++j) t.name[j] = tr::poolAt(s, n.nameAt + j);
        t.name[t.nameLen] = 0;
        return nullptr;
    }
    return "part_ref_not_in_the_current_project_tree";
}
static const char* resolveAll() {   // every target again from the last walk; the tracks grouped (one context each)
    pj.nk = 0;
    for (unsigned i = 0; i < pj.n; ++i) {
        PartTarget& t = pj.t[i];
        if (const char* why = resolvePart(t.obj + ttp::kGeneric, t.path, t.depth, t)) return why;
        unsigned k = 0;
        while (k < pj.nk && pj.k[k].obj != t.track) ++k;
        if (k == pj.nk) { pj.k[k].obj = t.track; pj.k[k].ctx = 0; pj.k[k].container = t.container; ++pj.nk; }
        t.k = k;
    }
    return nullptr;
}
static const tr::TNode* nodeOfObj(uintptr_t obj) {
    const tr::Snapshot& s = tr::snaps[1];
    for (unsigned i = 1; i < s.count && i < tr::kMaxNodes; ++i) if (tr::nodeAt(s, i).obj == obj) return &tr::nodeAt(s, i);
    return nullptr;
}
static bool partIsTarget(uintptr_t o) { for (unsigned i = 0; i < pj.n; ++i) if (pj.t[i].obj == o) return true; return false; }
static bool partTrackAffected(uintptr_t o) { for (unsigned k = 0; k < pj.nk; ++k) if (pj.k[k].obj == o) return true; return false; }
static const char* partsEffect(const Proj& b, const Proj& a, bool remove) {
    unsigned i = 0, j = 0;
    for (;;) {   // outside the targets' tracks: the same sequence, node for node
        while (i < b.count && partTrackAffected(b.n[i].parentObj)) ++i;
        while (j < a.count && partTrackAffected(a.n[j].parentObj)) ++j;
        if (i == b.count || j == a.count) break;
        const PNode& x = b.n[i]; const PNode& y = a.n[j];
        if (x.obj != y.obj || x.parentObj != y.parentObj || x.index != y.index || x.cls != y.cls || x.kind != y.kind || boundFlags312(x) != boundFlags312(y) || x.content != y.content) return "a_node_outside_the_target_tracks_changed";
        ++i; ++j;
    }
    if (i != b.count || j != a.count) return "the_tree_outside_the_target_tracks_changed";
    for (unsigned k = 0; k < pj.nk; ++k) {
        unsigned nb = 0, na = 0, gone = 0;
        for (unsigned q = 0; q < b.count; ++q) if (b.n[q].parentObj == pj.k[k].obj) ++nb;
        for (unsigned q = 0; q < pj.n; ++q) if (pj.t[q].k == k) ++gone;
        for (unsigned q = 0; q < a.count; ++q) {
            const PNode& y = a.n[q];
            if (y.parentObj != pj.k[k].obj) continue;
            ++na;
            const int at = findNode(b, y.obj);
            if (at < 0 || b.n[at].parentObj != y.parentObj) return "a_part_appeared_or_changed_track";
            const PNode& x = b.n[at];
            if (x.cls != y.cls || x.kind != y.kind || boundFlags312(x) != boundFlags312(y)) return "a_part_changed_class_or_flags";
            if (partIsTarget(y.obj)) { if (remove) return "a_deleted_part_is_still_present"; continue; }
            if (x.content != y.content) return "another_part_changed";
        }
        if (remove ? na + gone != nb : na != nb) return remove ? "the_part_count_did_not_drop_by_the_targets" : "a_part_appeared_or_disappeared";
    }
    return nullptr;
}
static const char* trackContextCheck(uintptr_t ctxU, uintptr_t trackObj, const char* containerRow, const GateTable& ownerTable=kArrangeTable) {   // the marker rule, for any track
    const uintptr_t p = ctxU - taf::kCtxIfaceInPrimary;
    uintptr_t vt = 0, event = 0, owner = 0, list = 0;
    if (!rdv(p, vt) || vt != state.base + taf::kEditCtxPrimaryVtRva || !fgate(kArrangeTable, p, "a.ctx.owner(memory)", false)) return "part_context_primary_class_mismatch";
    if (!rdv(p + taf::kCtxEvent, event) || event != trackObj) return "part_context_is_not_the_parts_track(event)";
    if (!fgate(ownerTable, trackObj, containerRow, false)) return "part_track_class_gate_refused";
    if (!rdv(p + taf::kCtxOwner, owner) || !rdv(trackObj + taf::kTrackContainer, list) || !owner || owner != list) return "part_context_owner_is_not_the_tracks_part_list";
    return nullptr;
}

// ── the receipts (one at a time with the markers: arrangePending) ──
#include "host16_parts_music.inc"
static uint64_t partPlanSequence = 0;
static TransportMemory deleteTransport{};
// Part deletion is bound by the explicit target, project, track tree, music and
// history. Cursor, play state, locators and cycle are neither inputs nor outputs.
static bool sameDeleteTransport312(const TransportMemory& before, const TransportMemory& now) {
    return before.ok && now.ok && before.main && before.main==now.main && before.api==now.api &&
        before.recording.read && now.recording.read && before.recording.value==now.recording.value;
}

struct DeletePlan { pm::Music music{}; bool include = false; uint64_t epoch = 0, history = 0, token = 0, at = 0, beforeToken = 0; unsigned pid = 0; uintptr_t root = 0; unsigned n = 0; uintptr_t ids[kPartMax] = {}; unsigned depth[kPartMax] = {}; uint32_t path[kPartMax][tr::kMaxDepth + 2] = {}; };
static DeletePlan dplan;
#include "host16_move_guard.inc"
struct PartReceipt {   // delete (15 midi_part_delete::receipt) and geometry (15 part_geometry::receipt) share the shape
    moves11::Owner interaction{};
    pm::Music musicBefore{}, musicAfter{};
    unsigned long long serial = 0; unsigned pid = 0; uintptr_t root = 0, history = 0, entry = 0, node = 0, previousEntry = 0, previousNode = 0, epoch = 0;
    uint64_t beforeToken = 0, afterToken = 0, retain312 = 0; bool applied = false, unknown = false, verified = false, afterStable = false, undoAttempted = false;
    unsigned n = 0; uintptr_t ids[kPartMax] = {}; wchar_t label[96] = {};
    uint8_t geometry = 0;   // geom16::Family; 0: moved only
};
static PartReceipt drc, grc;
// A command enablement callback can deliver a user edit. Tree identity alone
// does not cover event values. Recheck the receipt and the entire saved music
// at the command boundary, including survivors of a removal, instead of the
// generic tree-only subject. This makes no additional host calls.
struct PartUndoSubject {
    const PartReceipt* receipt;
    const History* before;
    const live_ui::Hold* hold;
    uint64_t serial;
    bool deleted;
};
static bool partUndoStillCurrent(uintptr_t root, const void* context) {
    const auto& s = *static_cast<const PartUndoSubject*>(context);
    const auto& r = *s.receipt;
    return s.serial && r.serial == s.serial && r.pid == GetCurrentProcessId() && r.root == root &&
           r.applied && !r.unknown && !r.undoAttempted && r.afterStable && receiptHistoryTop(r,*s.before) &&
           readTree(pNow,root) && pNow.token == r.afterToken &&
           musicMatches(r.musicAfter,r.ids,r.n,true,s.deleted) &&
           (!r.interaction.bound() || (s.hold && r.verified && r.interaction.atReceipt(*s.hold,*s.before)));
}
static bool audioEditPending();   // host16_audio_edit.inc (included later): the one pending audio receipt
static bool audioEditDispatch(FILE* f, const char* op, size_t n);
static bool audioEditReport(FILE* f);
static bool audioJoinReport(FILE* f);
namespace split16 { static bool pending(); static bool dispatch(FILE* f, const char* op, size_t n); }   // host16_part_split16.inc
namespace select16 { static bool dispatch(FILE* f, const char* op, size_t n); }   // host16_part_select16.inc
namespace ai { static bool pending(); }   // host16_audio_import.inc (included later): the one pending WAV import receipt
namespace p5 { namespace create33 { static bool pending(); } }   // host16_part_create33.inc
static bool arrangePending() {
    if (mrc.request && projectClosed(mrc.root)) { rc::resetInPlace(mrc); ++acount.released; }   // R19-I: as 15
    for (PartReceipt* r : {&drc, &grc}) if (r->serial && projectClosed(r->root)) { rc::resetInPlace(*r); ++acount.released; }
    if (split16::pending()) return true;
    return mrc.request || drc.serial || grc.serial || audioEditPending() || ai::pending() || p5::create33::pending();
}
static void partLabel(wchar_t* out, const wchar_t* what, unsigned long long request) {
    wchar_t tmp[96] = {}; size_t o = 0;
    auto put = [&](const wchar_t* t) { while (*t && o + 1 < 96) tmp[o++] = *t++; };
    auto num = [&](unsigned long long x) { wchar_t d[24]; size_t n = 0; do { d[n++] = static_cast<wchar_t>(L'0' + x % 10); x /= 10; } while (x && n < 24); while (n && o + 1 < 96) tmp[o++] = d[--n]; };
    put(what); num(GetCurrentProcessId()); put(L" "); num(request);
    memcpy(out, tmp, sizeof(tmp));
}
static void emitPartIds(FILE* f, const uintptr_t* ids, unsigned n) {
    fputc('[', f);
    for (unsigned i = 0; i < n; ++i) fprintf(f, "%s\"%llx\"", i ? "," : "", static_cast<unsigned long long>(ids[i]));
    fputc(']', f);
}

#include "host16_part_geometry16.inc"
// ── the shared engine: contexts, staging (Remove / setStart), Submit, readback; the caller formats the 15 reply ──
enum class PartAct : uint8_t { Delete, Move, Geometry };
struct PartRun {
    bool refused = false, gate = false, busy = false, fault = false, submitted = false, staged = false, read = false, owned = false, oneStep = false, effectOk = false, timesOk = false, precommitUnchanged = true, precommitTreeChanged = false;
    bool take = false, takeUnchanged = false;   // submitted into the history group of a running take, no entry of our own; and nothing changed
    const char* why = nullptr; const char* effect = nullptr; unsigned queued = 0; unsigned long long calls = 0; unsigned beforeCount = 0, afterCount = 0;
};
static PartRun prun;
static History ph0, ph1;   // static: the history before / after of the last part edit
static void partEngine(uintptr_t root, PartAct act, const wchar_t* label, PartReceipt& rc0,
                       const live_ui::Hold* hold = nullptr, bool serveTake = false) {   // serveTake: the caller's reply knows prun.take (emitTake, takeSettled)
    rc::resetInPlace(prun); rc::resetInPlace(mrun); rc::resetInPlace(run);
    static TransportMemory t; static History hp;
    gateLogReset();
    auto refuse = [&](const char* why) { prun.refused = true; prun.why = why; };
    if (!guardedTransportMemory(t, root)) return refuse(t.error ? t.error : "transport_memory_unavailable");
    if (!guardedHistory(ph0, root)) { if (ph0.mismatch) latch("w1_history", ph0.error); return refuse(ph0.error ? ph0.error : "native_part_history_required"); }
    const Take take = serveTake && t.recording.read && t.recording.value ? Take::Serve : Take::Refuse;   // read once, as 15 recordingWrite()
    const bool inTake = take == Take::Serve && ph0.busy;
    if (const char* busy = userBusy(&t, &ph0, take)) { prun.busy = true; return refuse(busy); }
    auto& interaction = rc0.interaction;
    if (!interaction.begin(hold, ph0)) return refuse("part_move_interaction_history_or_pending_changed");
    const bool removing = act == PartAct::Delete;
    const bool include = !removing || dplan.include;
    rc0.n = pj.n;
    for (unsigned i = 0; i < pj.n; ++i) rc0.ids[i] = pj.t[i].obj + ttp::kGeneric;
    if (removing && (dplan.history != ph0.token || dplan.epoch != state.scopeEpoch || !sameDeleteTransport312(deleteTransport, t)))
        return refuse("preview_history_transport_or_scope_changed_no_Remove");
    if (const char* why = guardedPartMusic(rc0.musicBefore, rc0.ids, rc0.n, include)) return refuse(why);
    if (removing && !pm::same(dplan.music, rc0.musicBefore)) return refuse("preview_midi_contents_changed_no_Remove");
    if (!beforeEditSubmit(11, t, ph0, hp, take)) return refuse("history_changed_or_busy_before_part_contexts");
    bool gated = false;
    auto gates = [&] {
        NativeRegionCacheScope regions;
        gated = fbodies(kArrangeTable) && wbodiesOf(3);
        for (size_t i = 0; gated && i < kArrangeTable.count; ++i) {
            const auto& e = kArrangeTable.rows[i];
            if (e.role == calls::Role::Call && !strncmp(e.id, "a.part.", 7) && !twImageGate(e)) gated = false;
        }
        for (unsigned i = 0; gated && i < pj.n; ++i) {
            const uintptr_t gen = pj.t[i].obj + ttp::kGeneric;
            gated = fgate(kArrangeTable, gen, "a.part.MMidiPartEvent.getStart", true) && fgate(kArrangeTable, gen, "a.part.MMidiPartEvent.setStart", true) &&
                    fgate(kArrangeTable, pj.t[i].track, pj.t[i].container, false) && (act != PartAct::Geometry || geom16::gates(i));
        }
    };
    if (!H16_GUARD(gates, "host16_tracks_arrange_part_gates") || !gated) return refuse("part_call_targets_or_body_pins_unqualified");
    if (const char* gate = editGateRefusal()) { prun.gate = true; return refuse(gate); }   // the W2 data flag: zero host calls
    if (!interaction.at(hold, ph0)) return refuse("part_move_interaction_changed_before_contexts");
    mBefore = pNow; prun.beforeCount = mBefore.count;
    const unsigned long long callsBefore = state.hostCalls;
    uintptr_t aggU = 0;
    auto release = [&] {
        if (mrun.released) return;
        for (unsigned k = 0; k < pj.nk; ++k) if (pj.k[k].ctx) { releaseCtx(pj.k[k].ctx); pj.k[k].ctx = 0; }
        if (aggU) { releaseAgg(aggU); aggU = 0; }
        mrun.released = true;
    };
    // phase A: one context per track (checked to be that track's), the prior seconds of every moved part
    auto phaseA = [&] {
        NativeRegionCacheScope regions;
        for (unsigned k = 0; k < pj.nk; ++k) {
            if (!interaction.here(root)) { mrun.why = "part_move_interaction_changed_during_acquisition"; release(); return; }
            pj.k[k].ctx = acquireContext(root, pj.k[k].obj + ttp::kGeneric);
            if (!pj.k[k].ctx) { mrun.why = run.why ? run.why : "part_track_context_refused"; release(); return; }
            if (const char* why = trackContextCheck(pj.k[k].ctx, pj.k[k].obj, pj.k[k].container)) { mrun.why = why; release(); return; }
        }
        if (act == PartAct::Geometry) {
            for (unsigned i = 0; i < pj.n; ++i) if (!geom16::prior(i)) { mrun.why = geom16::why; release(); return; }
            return;
        }
        if (act != PartAct::Move) return;
        for (unsigned i = 0; i < pj.n; ++i) {
            PartTarget& x = pj.t[i];
            if (!interaction.here(root)) { mrun.why = "part_move_interaction_changed_before_prior"; release(); return; }
            if (!markerGet(x.obj + ttp::kGeneric, "a.part.MMidiPartEvent.getStart", pj.k[x.k].ctx, x.prior)) { release(); return; }
            if (x.hasExpected && !closeSeconds(x.prior, x.expected)) { mrun.why = "part_start_is_not_the_expected_before(stale_request)"; release(); return; }
            if (x.want == x.prior) { mrun.why = "whole_batch_refuses_no_change_target"; release(); return; }
        }
    };
    auto fault = [&] { prun.fault = true; prun.calls = state.hostCalls - callsBefore; state.hostFault = true; latch("w11_parts", "read_chain_guarded_fault_during_host_call"); wdrop("host_fault"); };
    if (!H16_GUARD(phaseA, "host16_tracks_arrange_part_contexts")) return fault();
    if (mrun.why) {
        if (!run.ledger.balanced()) keptObject("w11_parts", run.ledger.unreleasableWhy ? run.ledger.unreleasableWhy : "edit_object_ledger_unbalanced");
        prun.calls = state.hostCalls - callsBefore; return refuse(mrun.why);
    }
    // the receipt (pending from here)
    rc0.root = root; rc0.history = ph0.history; rc0.epoch = ws.scopeEpoch; rc0.previousEntry = ph0.top.entry; rc0.previousNode = ph0.top.node; rc0.beforeToken = mBefore.token; rc0.unknown = true;
    memcpy(rc0.label, label, sizeof(rc0.label));
    if (!readTree(pNow, root) || (interaction.bound() ? pNow.token!=mBefore.token : !sameBoundTree312(pNow,mBefore)) || !musicMatches(rc0.musicBefore, rc0.ids, rc0.n, include) ||
        !beforeEditSubmit(11, t, ph0, hp, take) || !interaction.at(hold, hp)) {
        auto drop = [&] { NativeRegionCacheScope regions; release(); };
        if (!H16_GUARD(drop, "host16_parts_drop_stale_contexts")) return fault();
        if (!run.ledger.balanced()) keptObject("w11_parts", "edit_object_ledger_unbalanced");
        prun.calls = state.hostCalls - callsBefore;
        prun.precommitUnchanged = false;
        return refuse("project_music_history_or_control_changed_before_staging");
    }
    uintptr_t tMode = 0, tSubmit = 0, tRemove = 0;
    auto stage = [&] {
        NativeRegionCacheScope regions;
        if (const char* why = registryCheck(false, false)) { mrun.why = why; release(); return; }
        aggU = acquireAggregate();
        if (!aggU) { mrun.why = run.why ? run.why : "edit_aggregate_lookup_refused"; release(); return; }
        tMode = wtarget(aggU, "w.agg.setMode"); tSubmit = wtarget(aggU, "w.agg.submit"); tRemove = wtarget(aggU, "w.agg.remove");
        if (!tMode || !tSubmit || !tRemove) { mrun.why = "edit_aggregate_call_gate_refused"; release(); return; }
        if (!interaction.here(root)) { mrun.why = "part_move_interaction_changed_before_mode"; release(); return; }
        void* agg = reinterpret_cast<void*>(aggU);
        mrun.modeResult = reinterpret_cast<ModeFn>(callAddress(tMode))(agg, 0); wcall(); ++mrun.calls;
        if (mrun.modeResult != 0 || !modeIsZero(aggU)) { mrun.why = "private_mode0_aggregate_unavailable"; release(); return; }
        for (unsigned i = 0; i < pj.n; ++i) {
            const PartTarget& x = pj.t[i]; const uintptr_t gen = x.obj + ttp::kGeneric, ctx = pj.k[x.k].ctx;
            if (act == PartAct::Delete) {
                if (!setter_guard::mode0(aggU)) { mrun.why = "aggregate_mode_changed_before_remove"; release(); return; }
                mrun.lastResult = reinterpret_cast<AddRemoveFn>(callAddress(tRemove))(agg, reinterpret_cast<void*>(ctx), reinterpret_cast<void*>(gen)); wcall(); ++mrun.calls;
                if (mrun.lastResult != 0) { mrun.why = "host_remove_rejected"; release(); return; }
            } else if (act == PartAct::Geometry) {
                if (!interaction.here(root)) { mrun.why = "part_move_interaction_or_context_changed_before_queue"; release(); return; }
                if (!geom16::queue(i, aggU)) { mrun.why = geom16::why; release(); return; }
            } else if (!interaction.here(root) ||
                       (interaction.bound() && trackContextCheck(ctx, x.track, x.container))) {
                mrun.why = "part_move_interaction_or_context_changed_before_queue"; release(); return;
            } else if (!markerSetTime(gen, "a.part.MMidiPartEvent.setStart", ctx, x.want, aggU)) {
                if (!mrun.why || !strcmp(mrun.why, "host_marker_setter_rejected")) mrun.why = "host_part_move_rejected(locked_or_refused)";
                release(); return;
            }
            ++prun.queued;
        }
        if (!modeIsZero(aggU)) { mrun.why = "aggregate_mode_changed_during_staging"; release(); return; }
        prun.staged = true;
    };
    if (!H16_GUARD(stage, "host16_tracks_arrange_part_stage")) return fault();
    // A setter may change the model before Submit. Keep this observation even if aggregate release
    // restores the old graph. A failed scope/read check is uncertainty, not evidence of a change.
    auto samePartTree = [&] {
        if (!freshProject(root, ws.scopeEpoch) || !readTree(pNow, root)) return false;
        if (interaction.bound() ? pNow.token==mBefore.token : sameBoundTree312(pNow,mBefore)) return true;
        prun.precommitTreeChanged = true;
        return false;
    };
    const char* precommit = nullptr;
    if (prun.staged) {
        if (!samePartTree()) precommit = "queued_parts_changed_the_tree_before_submit";
        else if (!musicMatches(rc0.musicBefore, rc0.ids, rc0.n, include)) precommit = "midi_children_changed_or_unreadable_before_submit";
        else if (!beforeEditSubmit(11, t, ph0, hp, take)) precommit = "history_changed_or_busy_before_submit";
    }
    auto commit = [&] {
        NativeRegionCacheScope regions;
        if (!prun.staged || precommit) { release(); return; }
        if (!modeIsZero(aggU)) { mrun.why = "aggregate_mode_changed_before_submit"; release(); return; }
        if (!granted(11) || !projectIsActiveRoot(root)) { mrun.why = "submit_project_is_not_the_active_mroot(would_reach_the_global_history)"; release(); return; }
        if (interaction.bound() && (!interaction.at(hold, ph0) ||
            wtarget(aggU, "w.agg.submit") != tSubmit || !modeIsZero(aggU))) {
            mrun.why = "part_move_interaction_or_target_changed_before_submit"; release(); return;
        }
        prun.submitted = true; ++ws.editsSubmitted; ++acount.submitted; wcall(); ++mrun.calls;
        reinterpret_cast<SubmitFn>(callAddress(tSubmit))(reinterpret_cast<void*>(aggU), reinterpret_cast<void*>(root), rc0.label);
    };
    if (!H16_GUARD(commit, "host16_tracks_arrange_part_submit")) return fault();
    if (!prun.submitted) {
        auto rel = [&] { NativeRegionCacheScope regions; release(); };
        if (!H16_GUARD(rel, "host16_tracks_arrange_part_release")) return fault();
        if (!run.ledger.balanced()) keptObject("w11_parts", run.ledger.unreleasableWhy ? run.ledger.unreleasableWhy : "edit_object_ledger_unbalanced");
        prun.precommitUnchanged = samePartTree() && !prun.precommitTreeChanged &&
            musicMatches(rc0.musicBefore, rc0.ids, rc0.n, include) && beforeEditSubmit(11, t, ph0, hp, take);
        prun.calls = state.hostCalls - callsBefore;
        return refuse(precommit ? precommit : mrun.why);
    }
    // readback: the walk (memory), the moved parts' seconds (the gated getter, the track context), the history
    prun.read = freshProject(root, ws.scopeEpoch) && readTree(pNow, root);
    prun.afterCount = pNow.count;
    prun.effect = !prun.read ? (pNow.error ? pNow.error : "after_state_unreadable") : partsEffect(mBefore, pNow, act == PartAct::Delete);
    if (act == PartAct::Geometry)
        for (unsigned i = 0; i < pj.n && !prun.effect; ++i) { const tr::TNode* n = nodeOfObj(pj.t[i].obj); prun.effect = n ? geom16::effect(i, n->g) : "after_state_unreadable"; }
    if (!prun.effect && act == PartAct::Move)
        for (unsigned i = 0; i < pj.n && !prun.effect; ++i) {   // 15: stored local length and offset unchanged
            const tr::TNode* n = nodeOfObj(pj.t[i].obj);
            if (!n || n->g[1] != pj.t[i].g[1] || n->g[2] != pj.t[i].g[2]) prun.effect = "a_moved_part_changed_its_length_or_offset";
        }
    if (prun.read) {
        if (const char* why = guardedPartMusic(rc0.musicAfter, rc0.ids, rc0.n, true, removing)) {
            if (!prun.effect) prun.effect = why;
            prun.read = false;
        } else if (!prun.effect && !(act == PartAct::Geometry && rc0.geometry == geom16::Stretch ? geom16::stretch::sameButTimes(rc0.musicBefore, rc0.musicAfter) : pm::same(rc0.musicBefore, rc0.musicAfter, removing))) {
            prun.effect = "midi_part_children_data_or_survivors_changed";
        }
    }
    rc0.afterToken = pNow.token;
    if (prun.read && !interaction.bound()) rc0.retain312=boundToken312(pNow);
    auto times = [&] {
        NativeRegionCacheScope regions;
        if (act == PartAct::Geometry && !prun.effect)
            for (unsigned i = 0; i < pj.n; ++i) if (!geom16::readBack(i)) prun.effect = "part_geometry_requested_and_canonical_native_plan_disagree";
        if (act == PartAct::Move && !prun.effect) {
            prun.timesOk = true;
            for (unsigned i = 0; i < pj.n; ++i) {
                PartTarget& x = pj.t[i];
                if (!interaction.here(root) ||
                    (interaction.bound() && trackContextCheck(pj.k[x.k].ctx, x.track, x.container))) {
                    prun.timesOk = false; prun.effect = "part_move_interaction_or_context_changed_after_submit"; break;
                }
                x.afterOk = markerGet(x.obj + ttp::kGeneric, "a.part.MMidiPartEvent.getStart", pj.k[x.k].ctx, x.after);
                if (!x.afterOk || !closeSeconds(x.after, x.want)) prun.timesOk = false;
            }
        }
        release();
    };
    if (!H16_GUARD(times, "host16_tracks_arrange_part_readback")) return fault();
    if (!prun.effect && act == PartAct::Move && !prun.timesOk) prun.effect = "a_moved_part_start_differs_from_request";
    prun.effectOk = prun.read && !prun.effect;
    const bool hOk = readSubmittedHistory(11, t, ph0, ph1, take);
    prun.oneStep = hOk && oneNewStep(ph0, ph1);
    const bool preserved = !interaction.bound() || (hOk &&
        interaction.pinAfter(hold, ph0, ph1));
    if (!preserved) { prun.effect = "part_move_interaction_changed_after_submit_no_replay"; prun.effectOk = false; }
    prun.owned = preserved && prun.oneStep && fullLabel(ph1.top) && sameLabel(ph1.top, rc0.label);
    prun.take = inTake && !prun.owned;
    prun.takeUnchanged = prun.take && !prun.effectOk && freshProject(root, ws.scopeEpoch) && pNow.token == mBefore.token && musicMatches(rc0.musicBefore, rc0.ids, rc0.n, include);
    if (prun.owned && prun.effectOk) noteOwned(ph1);
    rc0.applied = prun.owned; rc0.unknown = !prun.owned; rc0.entry = prun.owned ? ph1.top.entry : 0; rc0.node = prun.owned ? ph1.top.node : 0;
    rc0.afterStable = prun.read; rc0.verified = prun.owned && prun.oneStep && prun.effectOk;
    fold16::confirmSubmit222(ph0, ph1, rc0.label, rc0.verified && !inTake);
    if (rc0.verified) ++acount.verified;
    mrun.calls += run.calls;
    if (!run.ledger.balanced()) keptObject("w11_parts", run.ledger.unreleasableWhy ? run.ledger.unreleasableWhy : "edit_object_ledger_unbalanced");
    prun.calls = state.hostCalls - callsBefore;
    wuse();
}
static bool takeSettled() { return prun.take && (prun.effectOk || prun.takeUnchanged); }   // the caller then keeps no receipt
static void emitTake(FILE* f) {   // 15 bridge_edit::takeReplyFields
    if (!prun.take) return;
    const bool done = prun.effectOk, same = !done && prun.takeUnchanged;
    fprintf(f, ",\"recording\":true,\"undo_bracket\":\"unavailable_while_recording\",\"verified_by\":\"content_read_back\",\"receipt_kept\":%s,\"cubase_did_not_apply_while_recording\":%s,"
               "\"take_effect_unknown\":%s,\"effect_unknown_no_receipt\":false,\"undo_in_cubase\":\"the edit lies in the history group of the take: Undo after the take also takes back the take\"", jb(!done && !same), jb(same), jb(!done && !same));
    if (same) fputs(",\"error\":\"cubase_did_not_apply_the_edit_while_recording\"", f);
}
static void emitPartRun(FILE* f) {   // the 16 members after the 15 ones
    fputs(",\"history_before\":", f); emitHistory(f, ph0);
    fputc(',', f); emitLedger(f);
    fprintf(f, ",\"host_calls_this_request\":%llu,\"undo_route_16\":\"Edit|Undo command (host native)\",", prun.calls); emitLevelMembers(f);
    fputs(",\"saved\":false,\"host_verified_on_build\":false", f);
}
static void emitUnsubmittedPart(FILE* f) {
    // A changed frame is not proof of ownership. A failed read is not proof of no side effect.
    emitPartRun(f);
    fprintf(f, ",\"precommit_tree_change_observed\":%s,\"project_touched\":%s,"
            "\"result_unknown\":%s,\"do_not_replay\":%s}",
            jb(prun.precommitTreeChanged), prun.precommitTreeChanged ? "true" : (prun.precommitUnchanged ? "false" : "null"),
            jb(!prun.precommitUnchanged), jb(!prun.precommitUnchanged));
}
static void partFaultReply(FILE* f) {
    fprintf(f, "\"ok\":false,\"submitted\":%s,\"error\":\"read_chain_guarded_fault_during_host_call\",\"state_unknown\":true,\"host_calls_this_request\":%llu,", jb(prun.submitted), prun.calls);
    emitLevelMembers(f); fputs(",\"project_touched\":null,\"what_to_do\":\"look at Cubase: Edit menu shows the top undo entry; the bridge is latched\"}", f);
}
// the environment every part request starts from (memory only): registry, the expected root, no pending receipt
static bool partScope(FILE* f, unsigned pid, unsigned long long root, Registry& g, const char* scopeError, const char* pendingError) {
    if (pid != GetCurrentProcessId()) { refuse15(f, scopeError); return false; }
    if (arrangePending()) { refuse15(f, pendingError); return false; }
    if (const char* refusal = hostCallRefusal()) { refuse15(f, refusal); return false; }
    if (!guardedRegistry(g)) { if (g.identityMismatch) latch("4_registry", g.error); refuse15(f, g.error ? g.error : "registry_unavailable"); return false; }
    if (!g.activeRoot || g.activeRoot != static_cast<uintptr_t>(root)) { refuse15(f, "expected_active_project_mismatch"); return false; }
    return true;
}

// ── delete: preview (memory only) then the planned Remove ──
static bool parseDeletePreview(const char* a, unsigned& pid, unsigned long long& root, bool& include, DeletePlan& p) {
    unsigned long long r = 0; char policy[24] = {}; int used = 0;
    if (!a || strlen(a) > 1200 || sscanf_s(a, "expected_pid=%u:expected_root=%llx:content_policy=%23[^:]:targets=%n", &pid, &r, policy, static_cast<unsigned>(sizeof(policy)), &used) != 3 || !used || !pid || !r) return false;
    if (!strcmp(policy, "include_contents")) include = true; else if (!strcmp(policy, "empty_only")) include = false; else return false;
    char prefix[160]; snprintf(prefix, sizeof(prefix), "expected_pid=%u:expected_root=%llx:content_policy=%s:targets=", pid, r, policy);
    if (strncmp(a, prefix, strlen(prefix)) || strlen(prefix) != static_cast<size_t>(used)) return false;
    root = r; p.n = 0;
    const char* s = a + used;
    if (!*s) return false;
    for (;;) {
        const char* end = strchr(s, ';'); const size_t len = end ? static_cast<size_t>(end - s) : strlen(s);
        const char* at = static_cast<const char*>(memchr(s, '@', len));
        if (!at || at == s || at - s > 16 || p.n >= kPartMax) return false;
        unsigned long long id = 0;
        for (const char* c = s; c < at; ++c) if (!((*c >= '0' && *c <= '9') || (*c >= 'a' && *c <= 'f'))) return false;   // 15: lowercase canonical hex
        if (!markerRef(s, static_cast<size_t>(at - s), id) || s[0] == '0') return false;
        for (unsigned i = 0; i < p.n; ++i) if (p.ids[i] == id) return false;
        if (!partPathParse(at + 1, len - static_cast<size_t>(at + 1 - s), p.path[p.n], p.depth[p.n])) return false;
        p.ids[p.n++] = static_cast<uintptr_t>(id);
        if (!end) return true;
        s = end + 1; if (!*s) return false;
    }
}
static bool parsePlanControl(const char* a, const char* key, unsigned& pid, unsigned long long& root, unsigned long long& token) {   // 15 midiPartCreateControlRequest
    char format[120]; snprintf(format, sizeof(format), "expected_pid=%%u:expected_root=%%llx:%s=%%llx%%n", key);
    int n = 0; unsigned long long x = 0, t = 0;
    if (!a || sscanf_s(a, format, &pid, &x, &t, &n) != 3 || a[n] || !pid || !x || !t) return false;
    char text[160]; snprintf(text, sizeof(text), "expected_pid=%u:expected_root=%llx:%s=%016llx", pid, x, key, t);
    if (strcmp(a, text)) return false;
    root = x; token = t; return true;
}
static void opPreviewDeleteParts(FILE* f, const char* op) {
    unsigned pid = 0; unsigned long long root = 0; bool include = false; static DeletePlan p;
    rc::resetInPlace(p);
    if (!parseDeletePreview(argsOf(op), pid, root, include, p)) return refuse15(f, "explicit_PID_root_Part_targets_and_content_policy_required");
    static Registry g;
    if (!partScope(f, pid, root, g, "explicit_PID_root_Part_targets_and_content_policy_required", "resolve_pending_receipts_before_Part_delete_preview")) return;
    static History previewHistory;
    static TransportMemory previewTransport;
    if (!guardedHistory(previewHistory, g.activeRoot) || !previewHistory.countsComplete ||
        !guardedTransportMemory(previewTransport, g.activeRoot))
        return refuse15(f, "midi_part_preview_needs_complete_history_and_transport");
    p.epoch = state.scopeEpoch; p.history = previewHistory.token; p.include = include;
    if (!readTree(pNow, g.activeRoot)) return refuse15(f, pNow.error);
    rc::resetInPlace(pj); pj.n = p.n;
    for (unsigned i = 0; i < p.n; ++i) { pj.t[i].obj = p.ids[i] - ttp::kGeneric; pj.t[i].depth = p.depth[i]; memcpy(pj.t[i].path, p.path[i], sizeof(pj.t[i].path)); }
    if (const char* why = resolveAll()) return refuse15(f, "fresh_concrete_MIDI_Part_path_and_identity_required", why);
    p.pid = pid; p.root = g.activeRoot; p.beforeToken = boundToken312(pNow); p.at = GetTickCount64();
    if (const char* why = guardedPartMusic(p.music, p.ids, p.n, include)) return refuse15(f, why);
    if (!freshProject(p.root, p.epoch)) return refuse15(f, "preview_active_scope_changed");
    p.token = pm::planToken(++partPlanSequence, pid, p.root, p.epoch, requestIdNow, p.at, p.beforeToken, p.history, include, p.music);
    deleteTransport = previewTransport;
    dplan = p;
    fprintf(f, "\"ok\":true,\"read_only\":true,\"plan_valid_for_ms\":300000,\"plan_token\":\"%016llx\",\"content_policy\":\"%s\",\"Submit_called\":false,\"targets\":[", static_cast<unsigned long long>(dplan.token), include ? "include_contents" : "empty_only");
    for (unsigned i = 0; i < pj.n; ++i) {
        const PartTarget& x = pj.t[i];
        fprintf(f, "%s{\"part_id\":\"%llx\",\"part_path\":[", i ? "," : "", static_cast<unsigned long long>(x.obj + ttp::kGeneric));
        for (unsigned k = 0; k < x.depth; ++k) fprintf(f, "%s%u", k ? "," : "", x.path[k]);
        fprintf(f, "],\"parent_event_ref\":\"%llx\",\"name\":", static_cast<unsigned long long>(x.track + ttp::kGeneric));
        if (x.nameOk) jw(f, x.name); else fputs("null", f);
        fprintf(f, ",\"stored_child_count\":%u,\"part_start_seconds\":null,\"part_end_seconds\":null,\"content_scope\":\"all_stored_children_including_outside_playback_bounds\",\"locked_or_grouped_policy_verified\":false}", dplan.music.targeted[i].count);
    }
    fputs("],\"scope\":\"Part_containers_and_all_stored_content_not_individual_Note_Erase\",\"seconds_read_on_16\":false,\"host_calls_this_request\":0}", f);
}
static void opDeleteParts(FILE* f, const char* op) {
    if (!needLevel(f, 11)) return;
    unsigned pid = 0; unsigned long long root = 0, token = 0;
    if (!parsePlanControl(argsOf(op), "expected_plan", pid, root, token) || pid != GetCurrentProcessId() || token != dplan.token || static_cast<uintptr_t>(root) != dplan.root || !dplan.token ||
        dplan.epoch != state.scopeEpoch || GetTickCount64() - dplan.at > 300000) return refuse15(f, "current_PID_root_plan_required_or_expired_repreview_no_Remove");
    static Registry g;
    if (!partScope(f, pid, root, g, "current_PID_root_plan_required_or_expired_repreview_no_Remove", "pending_receipt_blocks_Part_delete")) return;
    if (!requestIdNow) return refuse15(f, "current_PID_root_plan_required_or_expired_repreview_no_Remove");
    if (!readTree(pNow, g.activeRoot) || boundToken312(pNow) != dplan.beforeToken) return refuse15(f, "preview_context_changed_no_Remove");
    rc::resetInPlace(pj); pj.n = dplan.n;
    for (unsigned i = 0; i < dplan.n; ++i) { pj.t[i].obj = dplan.ids[i] - ttp::kGeneric; pj.t[i].depth = dplan.depth[i]; memcpy(pj.t[i].path, dplan.path[i], sizeof(pj.t[i].path)); }
    if (const char* why = resolveAll()) return refuse15(f, "fresh_concrete_MIDI_Part_path_and_identity_required", why);
    rc::resetInPlace(drc); drc.serial = requestIdNow; drc.pid = pid;
    static wchar_t label[96]; partLabel(label, L"Codex16 MIDI Part container delete ", requestIdNow);
    partEngine(g.activeRoot, PartAct::Delete, label, drc);
    rc::resetInPlace(dplan);   // single-use also on a guarded fault
    if (prun.fault) { rc::resetInPlace(drc); return partFaultReply(f); }
    if (!prun.submitted) {
        rc::resetInPlace(drc);
        if (prun.busy) return busy15(f, prun.why);
        if (prun.refused && !prun.staged && !prun.queued && prun.calls == 0) return refuse15(f, prun.why, prun.gate ? gateResolver(prun.why) : nullptr);   // nothing called
        ++ws.refusals;
        fprintf(f, "\"ok\":false,\"Submit_called\":false,\"queued_Remove_count\":%u,\"known_precommit_project_unchanged\":%s,\"receipt_preserved\":false,\"receipt_id\":\"%016llx\",\"automatic_retry\":false,\"error\":\"Remove_not_deferred_or_staging_refused_no_Submit\",\"why\":",
                prun.queued, jb(prun.precommitUnchanged), 0ull);
        js(f, prun.why); emitUnsubmittedPart(f); return;
    }
    const char* error = drc.verified ? nullptr : "submitted_result_or_after_frame_unverified_inspect_owned_receipt_no_replay";
    fprintf(f, "\"ok\":%s,\"Submit_called\":true,\"queued_Remove_count\":%u,\"effect_verified\":%s,\"native_history_owned\":%s,\"after_complete_and_stable\":%s,\"receipt_id\":\"%016llx\",\"receipt_preserved\":true,\"automatic_retry\":false,\"targeted_part_refs\":",
            jb(drc.verified), prun.queued, jb(drc.verified), jb(drc.applied), jb(prun.read), drc.serial);
    emitPartIds(f, drc.ids, drc.n);
    fprintf(f, ",\"postcondition_diagnostics\":{\"before_tree_visited\":%u,\"after_tree_visited\":", prun.beforeCount);
    if (prun.read) fprintf(f, "%u", prun.afterCount); else fputs("null", f);
    fprintf(f, ",\"target_count\":%u,\"survivors_evaluated\":%s,\"survivors_verified\":", drc.n, jb(drc.applied && prun.read));
    fputs(drc.applied && prun.read ? jb(prun.effectOk) : "null", f);
    fputs(",\"history_grew_by_one\":", f); fputs(jb(prun.oneStep), f); fputs(",\"effect_failure\":", f); js(f, prun.effect);
    fputs("},\"deleted_part_refs\":", f); if (drc.verified) emitPartIds(f, drc.ids, drc.n); else fputs("null", f);
    fputs(",\"error\":", f); js(f, error); fputs(",\"label\":", f); jw(f, drc.label);
    emitPartRun(f); fputs(",\"project_touched\":true}", f);
}
static void opDeletedPartsControl(FILE* f, const char* op, bool inspect) {
    const char* a = argsOf(op); char body[200] = {}; const char* action = "inspect";
    if (!inspect) {
        const char* suffix = a ? strrchr(a, ':') : nullptr;
        if (!suffix || strncmp(suffix, ":action=", 8) || (strcmp(suffix + 8, "undo") && strcmp(suffix + 8, "retain") && strcmp(suffix + 8, "abandon")) || static_cast<size_t>(suffix - a) >= sizeof(body))
            return refuse15(f, "explicit_undo_retain_or_abandon_action_required");
        memcpy(body, a, static_cast<size_t>(suffix - a)); action = suffix + 8; a = body;
    }
    unsigned pid = 0; unsigned long long root = 0, serial = 0;
    if (!parsePlanControl(a, "receipt_id", pid, root, serial) || pid != GetCurrentProcessId() || drc.serial != serial || drc.root != static_cast<uintptr_t>(root) || !drc.serial)
        return refuse15(f, "expected_PID_root_owned_receipt_mismatch_no_control");
    const bool undo = !strcmp(action, "undo"), retain = !strcmp(action, "retain"), abandon = !strcmp(action, "abandon");
    if (undo && !needLevel(f, 11)) return;
    static Registry g; static History h;
    const bool active = !hostCallRefusal() && guardedRegistry(g) && g.activeRoot == drc.root;
    const bool historyExact = active && guardedHistory(h, drc.root) && receiptHistoryTop(drc, h);
    const bool tree312=active && readTree(pNow,drc.root);
    const bool exact312=tree312 && pNow.token==drc.afterToken;
    const bool stable312=tree312 && (exact312 || (!undo && boundToken312(pNow)==drc.retain312))
        && musicMatches(drc.musicAfter,drc.ids,drc.n,true,true);
    const bool afterExact=exact312 && stable312;
    const bool undoEligible = drc.applied && !drc.undoAttempted && active && historyExact && afterExact;
    const bool retainEligible = drc.applied && drc.verified && !drc.undoAttempted && active && historyExact && stable312;
    const bool abandonEligible = drc.unknown && !drc.applied;
    if (inspect) {
        fprintf(f,"\"after_matches_except_selection\":%s,",jb(stable312 && !afterExact));
        fputs("\"targeted_part_refs\":", f); emitPartIds(f, drc.ids, drc.n); fputs(",\"deleted_part_refs\":", f); if (drc.verified) emitPartIds(f, drc.ids, drc.n); else fputs("null", f);
        fprintf(f, ",\"ok\":true,\"read_only\":true,\"receipt_id\":\"%016llx\",\"first_targeted_Part_ref\":\"%llx\",\"submitted_result_unknown\":%s,\"effect_verified\":%s,\"active_owned_root\":%s,\"two_complete_snapshots_stable\":%s,\"exact_owned_history_top_state1\":%s,\"full_after_snapshot_matches\":%s,\"exclusive_pending_owner\":true,\"Undo_eligible\":%s,\"Retain_eligible\":%s,\"history_command_called\":false,\"receipt_modified\":false,\"host_calls_this_request\":0}",
                drc.serial, static_cast<unsigned long long>(drc.ids[0]), jb(drc.unknown), jb(drc.verified), jb(active), jb(stable312), jb(historyExact), jb(afterExact), jb(undoEligible), jb(retainEligible));
        return;
    }
    if (!(undo ? undoEligible : retain ? retainEligible : abandonEligible))
        return refuse15(f, abandon ? "abandon_requires_an_unknown_unapplied_receipt" : !active ? "owned_project_inactive_no_control" : !drc.applied || drc.unknown ? "removal_history_ownership_unknown_no_control" :
                           retain && !drc.verified ? "known_removal_effect_unverified_no_Retain_inspect_owned_Undo_eligibility" : !historyExact ? "owned_history_top_state_changed_no_control" :
                           !afterExact ? "deleted_Parts_or_after_snapshot_changed_no_control" : "other_pending_receipts_no_control");
    if (abandon) {
        const unsigned n = drc.n; const unsigned long long first = drc.ids[0]; rc::resetInPlace(drc); ++acount.released;
        fprintf(f, "\"ok\":true,\"receipt_released\":true,\"history_command_called\":false,\"native_mutation_not_claimed\":true,\"may_have_deleted_the_targeted_Parts\":true,\"targeted_Part_count_at_abandon\":%u,\"first_untracked_target_ref\":\"%llx\",\"owned_project_active_at_abandon\":%s,\"no_automatic_undo\":true,\"no_automatic_retry\":true,\"saved\":false,\"host_calls_this_request\":0}",
                n, first, jb(active));
        return;
    }
    if (retain) { rc::resetInPlace(drc); ++acount.released; fputs("\"ok\":true,\"receipt_released\":true,\"history_command_called\":false,\"project_content_changed\":false,\"saved\":false,\"host_calls_this_request\":0}", f); return; }
    static TransportMemory t;
    if (!guardedTransportMemory(t, drc.root)) return refuse15(f, t.error ? t.error : "transport_memory_unavailable");
    if (const char* busy = userBusy(&t, &h)) return busy15(f, busy);
    gateLogReset();
    const unsigned long long callsBefore = state.hostCalls;
    static CmdRun r; bool faulted = false;
    const PartUndoSubject evidence{&drc, &h, nullptr, drc.serial, true};
    const CommandSubject subject{partUndoStillCurrent, &evidence, "part_delete_content_changed_before_undo"};
    undoTop16(r, faulted, h, t, pNow.token, &subject);
    if (r.attempted) { drc.undoAttempted = true; drc.unknown = true; drc.applied = false; }
    if (faulted) {
        fprintf(f, "\"ok\":false,\"Undo_called\":%s,\"result_unknown\":%s,\"native_Undo_return\":false,\"deleted_Parts_restored_and_original_snapshot_verified\":false,\"receipt_preserved\":true,\"error\":\"read_chain_guarded_fault_during_host_call\",\"host_calls_this_request\":%llu,", jb(r.attempted), jb(r.attempted), state.hostCalls - callsBefore);
        emitLevelMembers(f); fputs(",\"project_touched\":null}", f); return;
    }
    static History h1;
    const bool hBack = r.executed && readSubmittedHistory(11, t, h, h1) && confirmMove(r, h, h1, true, false) && h1.top.entry == drc.previousEntry && h1.top.node == drc.previousNode && h1.redo.entry == drc.entry && sameLabel(h1.redo, drc.label);
    const bool restored = hBack && readTree(pNow, drc.root) && pNow.token == drc.beforeToken && musicMatches(drc.musicBefore, drc.ids, drc.n);
    if (restored && granted(11)) prove(ws.stepRung[11], g.activeRoot);   // the W12 proof: a W11 arrangement edit undone to the exact prior tree
    if (restored) ++acount.undone;
    if (restored) if (Owned* o = ownedEntry(h, h.top)) o->undoWitness = h1.token;
    wuse();
    fprintf(f, "\"ok\":%s,\"Undo_called\":%s,\"native_Undo_return\":%s,\"deleted_Parts_restored_and_original_snapshot_verified\":%s,\"receipt_preserved\":%s,\"automatic_retry\":false,\"saved\":false,\"error\":",
            jb(restored), jb(r.attempted), jb(r.executed), jb(restored), jb(!restored));
    js(f, restored ? nullptr : !r.attempted ?
           (r.why ? r.why : "owned_part_Undo_not_dispatched") : "owned_Undo_result_unknown_or_restore_unverified_no_replay");
    fprintf(f, ",\"undo_route\":\"Edit|Undo command (host native)\",\"history_back_at_previous_entry\":%s,\"host_calls_this_request\":%llu,", jb(hBack), state.hostCalls - callsBefore); emitLevelMembers(f);
    fprintf(f, ",\"result_unknown\":%s,\"project_touched\":%s}", jb(r.attempted && !restored), jb(r.attempted));
    if (restored) rc::resetInPlace(drc);
}

// ── move: by a common delta, per-Part deltas, or one absolute start ──
static bool canonicalDouble(const char* s, size_t n, double& v) {   // 15: strtod + "%.17g" round trip equality
    if (!n || n > 40) return false;
    char b[48] = {}; memcpy(b, s, n);
    char* end = nullptr; v = strtod(b, &end);
    if (end != b + n || !std::isfinite(v)) return false;
    char c[64]; snprintf(c, sizeof(c), "%.17g", v);
    return !strcmp(c, b);
}
static bool admissible(double v) { return std::isfinite(v) && v >= 0 && v <= 1000000; }   // 15 admissiblePosition (move: not signed)
// Both move and slip accept delta_seconds=per_part:parts=path,ref,before,delta[;...]
// under part_delta_rows_v1. Reject missing or noncanonical row deltas before planning.
static bool rowDelta454(const char* s, size_t n, double& d) {
    return canonicalDouble(s, n, d) && d != 0 && std::fabs(d) <= 1000000;
}
static void emitDelta454(FILE* f, double d, bool perPart) {
    if (perPart) fputs(",\"requested_common_delta_seconds\":null,\"part_delta_rows_v1\":true", f);
    else fprintf(f, ",\"requested_common_delta_seconds\":%.17g", d);
}
// returns 0 parse error, 1 ok, 2 more targets than 16 takes
static int parseMoveDelta(const char* a, unsigned& pid, unsigned long long& root, double& delta) {
    unsigned long long r = 0; int used = 0;
    if (!a || strlen(a) > 3500 || strpbrk(a, " \t\r\n") ||
        sscanf_s(a, "expected_pid=%u:expected_root=%llx:delta_seconds=%n", &pid, &r, &used) != 2 || !used || !pid || !r) return 0;
    char prefix[192]; snprintf(prefix, sizeof(prefix), "expected_pid=%u:expected_root=%llx:delta_seconds=", pid, r);
    if (strncmp(a, prefix, strlen(prefix)) || strlen(prefix) != static_cast<size_t>(used)) return 0;
    const char* value = a + used;
    const char* list = strstr(value, ":parts=");
    if (!list) return 0;
    const bool perPart = list - value == 8 && !memcmp(value, "per_part", 8);
    delta = 0;   // sentinel only for row-wise wires, never accepted for a scalar or row
    if (!perPart && !rowDelta454(value, static_cast<size_t>(list - value), delta)) return 0;
    root = r; rc::resetInPlace(pj);
    const char* s = list + 7; unsigned count = 0;
    if (!*s) return 0;
    for (;;) {
        const char* end = strchr(s, ';'); const size_t len = end ? static_cast<size_t>(end - s) : strlen(s);
        const char* c1 = static_cast<const char*>(memchr(s, ',', len)); if (!c1) return 0;
        const char* c2 = static_cast<const char*>(memchr(c1 + 1, ',', len - static_cast<size_t>(c1 + 1 - s))); if (!c2) return 0;
        const char* c3 = static_cast<const char*>(memchr(c2 + 1, ',', len - static_cast<size_t>(c2 + 1 - s)));
        if (perPart != (c3 != nullptr)) return 0;
        double shift = delta;
        if (perPart && !rowDelta454(c3 + 1, static_cast<size_t>(s + len - (c3 + 1)), shift)) return 0;
        const char* beforeEnd = c3 ? c3 : s + len;
        uint32_t path[tr::kMaxDepth + 2] = {}; unsigned depth = 0; unsigned long long id = 0; double before = 0;
        if (!partPathParse(s, static_cast<size_t>(c1 - s), path, depth) || !markerRef(c1 + 1, static_cast<size_t>(c2 - c1 - 1), id) ||
            !canonicalDouble(c2 + 1, static_cast<size_t>(beforeEnd - (c2 + 1)), before) || !admissible(before) || !admissible(before + shift)) return 0;
        if (count < kPartMax) {
            for (unsigned i = 0; i < count; ++i)
                if (pj.t[i].obj == static_cast<uintptr_t>(id) - ttp::kGeneric || (pj.t[i].depth == depth && !memcmp(pj.t[i].path, path, depth * sizeof(uint32_t)))) return 0;
            PartTarget& t = pj.t[count];
            t.obj = static_cast<uintptr_t>(id) - ttp::kGeneric; t.depth = depth; memcpy(t.path, path, sizeof(path)); t.expected = before; t.hasExpected = true; t.want = before + shift;
        }
        ++count;
        if (!end) break;
        s = end + 1; if (!*s) return 0;
    }
    if (count > kPartMax) return 2;
    pj.n = count; return 1;
}
static int parseGeometry(const char* a, unsigned& pid, unsigned long long& root, char* kind) {   // 0 error, 1 move, 2 another action
    unsigned long long r = 0; int used = 0;
    if (!a || sscanf_s(a, "expected_pid=%u:expected_root=%llx:action=%7[^:]:%n", &pid, &r, kind, 8u, &used) != 3 || !used || !pid || !r) return 0;
    char prefix[160]; snprintf(prefix, sizeof(prefix), "expected_pid=%u:expected_root=%llx:action=%s:", pid, r, kind);
    if (strncmp(a, prefix, strlen(prefix))) return 0;
    root = r;
    if (strcmp(kind, "move")) return !strcmp(kind, "slip") || !strcmp(kind, "size") || !strcmp(kind, "size_r") || !strcmp(kind, "size_rn") ? 2 : 0;
    rc::resetInPlace(pj);
    PartTarget& t = pj.t[0]; bool hp = false, hi = false, hs = false;
    for (const char* s = a + used;;) {
        const char* end = strchr(s, ':'); const size_t len = end ? static_cast<size_t>(end - s) : strlen(s);
        unsigned long long id = 0;
        if (len > 10 && !strncmp(s, "part_path=", 10) && !hp) { if (!partPathParse(s + 10, len - 10, t.path, t.depth)) return 0; hp = true; }
        else if (len > 8 && !strncmp(s, "part_id=", 8) && !hi) { if (!markerRef(s + 8, len - 8, id)) return 0; t.obj = static_cast<uintptr_t>(id) - ttp::kGeneric; hi = true; }
        else if (len > 6 && !strncmp(s, "start=", 6) && !hs) {
            char b[48] = {}; if (len - 6 >= sizeof(b)) return 0; memcpy(b, s + 6, len - 6);
            char* e = nullptr; t.want = strtod(b, &e); if (e == b || *e || !admissible(t.want)) return 0; hs = true;
        } else return 0;
        if (!end) break;
        s = end + 1; if (!*s) return 0;
    }
    if (!hp || !hi || !hs) return 0;
    pj.n = 1; return 1;
}
#include "host16_move_receipt.inc"
static void opMoveParts(FILE* f, const char* op, bool batch) {
    if (!needLevel(f, 11)) return;
    unsigned pid = 0; unsigned long long root = 0; double delta = 0; char kind[8] = {};
    live_ui::Hold hold(op);
    if (!hold.valid) return refuse15(f, "invalid_part_move_interaction_or_history");
    if (batch) {
        const int r = parseMoveDelta(argsOf(hold.args()), pid, root, delta);
        if (r == 2) return refuse15(f, "explicit_unique_one_to_eight_fresh_Part_edge_targets_required");
        if (!r || pid != GetCurrentProcessId()) return refuse15(f, "explicit_unique_one_to_eight_fresh_Part_edge_targets_required");
    } else {
        const int r = parseGeometry(argsOf(hold.args()), pid, root, kind);
        if (!r) return refuse15(f, "explicit_geometry_PID_root_action_required");
        if (r == 2) {
            if (geom16::opSingle(f, kind, argsOf(hold.args()), hold)) return;
            if (!strcmp(kind, "slip")) return refuse15(f, "part_slip_not_wired_on_16(generic slot 27 0x2742530 queues MSizeCommand 0x2717740; the content-origin readback slot 26 0x273fd00 -> 0x2729c10 not decoded against the 15 contentOrigin)",
                                                      "one part slipped by hand: part +0x40 offset against the slot 26 getter with the MIDI track context");
            return refuse15(f, "part_size_needs_non_virtual_command_ctors(MSizeStartCommand 0x2717aa0 / MMoveEndCommand 0x2716550: no qualified row in the fixed-address function table; appendCommand 0x2722540 has one)",
                            "none live: qualify the two constructors offline (tools/fixed_rows16.json)");
        }
        if (pid != GetCurrentProcessId()) return refuse15(f, "noncanonical_or_wrong_geometry_PID");
    }
    static Registry g;
    if (!partScope(f, pid, root, g, "explicit_unique_one_to_eight_fresh_Part_edge_targets_required", "stable_expected_active_root_and_pending0_required")) return;
    if (!requestIdNow) return refuse15(f, "explicit_unique_one_to_eight_fresh_Part_edge_targets_required");
    if (!readTree(pNow, g.activeRoot)) return refuse15(f, pNow.error);
    if (const char* why = resolveAll()) return refuse15(f, "fresh_Part_path_identity_membership_mismatch", why);
    rc::resetInPlace(grc); grc.serial = requestIdNow; grc.pid = pid;
    static wchar_t label[96]; partLabel(label, L"Codex16 Part geometry batch ", requestIdNow);
    partEngine(g.activeRoot, PartAct::Move, label, grc, &hold);
    if (prun.fault) {
        if (hold.bound && prun.submitted) {
            grc.unknown = true; grc.applied = grc.verified = false;
            emitMoveInteraction(f, grc, false);
        } else rc::resetInPlace(grc);
        return partFaultReply(f);
    }
    if (!prun.submitted) {
        rc::resetInPlace(grc);
        if (prun.busy) return busy15(f, prun.why);
        if (prun.refused && !prun.staged && !prun.queued && prun.calls == 0) return refuse15(f, prun.why, prun.gate ? gateResolver(prun.why) : nullptr);   // nothing called
        ++ws.refusals;
        fprintf(f, "\"ok\":false,\"error\":"); js(f, prun.why);
        fprintf(f, ",\"submitted\":false,\"requested_target_count\":%u,\"queued_commands\":%u,\"native_submit_count\":0,\"automatic_retry\":false,\"compensating_Undo_called\":false,\"unsubmitted_aggregate_released_on_exit\":%s", pj.n, prun.queued, jb(run.ledger.aggObtained == run.ledger.aggReleased));
        fprintf(f, ",\"known_precommit_project_unchanged\":%s,\"receipt_preserved\":false", jb(prun.precommitUnchanged));
        emitUnsubmittedPart(f); return;
    }
    if (hold.bound) emitMoveInteraction(f, grc, grc.verified);
    else if (!grc.verified) {
        fputs("\"result_unknown\":true,\"receipt_preserved\":true,", f);
        emitMoveRelease(f,grc,false);
    }
    if (!batch) fputs("\"semantic_action\":\"move\",\"position_role\":\"Part_start\",\"time_basis\":\"project_canonical_seconds\",\"native_child_coordinate_policy\":\"preserve\",", f);
    fprintf(f, "\"ok\":%s,\"submitted\":true,\"native_submit_count\":1,\"single_native_transaction\":true,\"queued_commands\":%u,\"upfront_planned_target_count\":%u,\"precommit_complete_graph_unchanged\":true,\"history_ownership\":%s,\"entry_pin_succeeded\":%s,\"complete_after_graph\":%s,\"effect_verified\":%s,\"undo_available\":%s,\"recovery_only_receipt\":%s,\"unowned_submission\":%s,\"UI_selection_used\":false,\"automatic_retry\":false,\"effect_failure_domain\":",
            jb(grc.verified), prun.queued, pj.n, jb(grc.applied), jb(grc.applied), jb(prun.read), jb(prun.effectOk), jb(hold.bound ? grc.verified : grc.applied && prun.read), jb(grc.applied && !grc.verified), jb(!grc.applied));
    js(f, prun.effect);
    if (batch) fputs(",\"semantic_action\":\"multi_Part_move_by_project_start_delta\"", f);   // R19-I: once per reply, as in 15 (the single move names it above)
    emitDelta454(f, batch ? delta : pj.t[0].want - pj.t[0].prior, batch && delta == 0);
    fprintf(f, ",\"stored_local_event_coordinates_and_lengths\":\"unchanged\",\"constant_child_seconds_shift_promised\":false,\"history_grew_by_one\":%s,\"mutation_request_id\":%llu,\"targets\":[",
            jb(prun.oneStep), grc.serial);
    for (unsigned i = 0; i < pj.n; ++i) {
        const PartTarget& x = pj.t[i];
        fprintf(f, "%s{\"part_id\":\"%llx\",\"part_path\":\"", i ? "," : "", static_cast<unsigned long long>(x.obj + ttp::kGeneric));
        for (unsigned k = 0; k < x.depth; ++k) fprintf(f, "%s%u", k ? "." : "", x.path[k]);
        fprintf(f, "\",\"position_role\":\"Part_start\",\"expected_before_start_seconds\":%.17g,\"requested_start_seconds\":%.17g,\"preserved_native_length\":%.17g,\"preserved_native_offset\":%.17g,\"accepted_start_seconds\":",
                x.hasExpected ? x.expected : x.prior, x.want, x.g[1], x.g[2]);
        if (x.afterOk) fprintf(f, "%.17g,\"accepted_delta_seconds\":%.17g,\"accepted_minus_requested_seconds\":%.17g}", x.after, x.after - x.prior, x.after - x.want);
        else fputs("null,\"accepted_delta_seconds\":null,\"accepted_minus_requested_seconds\":null}", f);
    }
    fputs("],\"label\":", f); jw(f, grc.label);
    fputs(",\"history_controls\":\"existing_owned_geometry_Undo_retain_whole_graph(no_Redo_on_16)\"", f);
    emitPartRun(f); fputs(",\"project_touched\":true}", f);
}
static void opGeometryControl(FILE* f, const char* op, bool undo) {
    live_ui::Hold hold(op);
    if (!moveControlScope(f, op, undo, hold)) return;
    const auto& bound = grc.interaction;
    if (undo && !needLevel(f, 11)) return;
    if (!grc.serial || (undo ? !grc.applied || grc.undoAttempted : !grc.verified || grc.undoAttempted))
        return refuse15(f, undo ? (grc.serial && !grc.afterStable ? "MoveBatch_complete_saved_after_required_no_Undo" : "no_owned_part_geometry_undo_receipt") : "no_verified_part_geometry_state_to_retain");
    static Registry g; static History h;
    const bool owned = !hostCallRefusal() && guardedRegistry(g) && g.activeRoot == grc.root && guardedHistory(h, grc.root) && receiptHistoryTop(grc, h);
    if (!owned) return refuse15(f, undo ? "owned_part_geometry_not_current_undo_top" : "part_geometry_state_changed_before_retain");
    if (!readTree(pNow, grc.root) || (pNow.token!=grc.afterToken && (undo || bound.bound() || boundToken312(pNow)!=grc.retain312)) || !musicMatches(grc.musicAfter, grc.ids, grc.n)) return refuse15(f, undo ? "part_geometry_part_changed_since_receipt" : "part_geometry_state_changed_before_retain");
    if (bound.bound() && !bound.atReceipt(hold, h)) return refuse15(f, "part_move_interaction_or_history_changed_no_control");
    if (!undo) { rc::resetInPlace(grc); ++acount.released; fputs("\"ok\":true,\"retained_state\":\"applied\",\"receipt_released\":true,\"saved\":false,\"project_content_changed\":false,\"history_command_called\":false,\"host_calls_this_request\":0}", f); return; }
    static TransportMemory t;
    if (!guardedTransportMemory(t, grc.root)) return refuse15(f, t.error ? t.error : "transport_memory_unavailable");
    if (const char* busy = userBusy(&t, &h)) return busy15(f, busy);
    gateLogReset();
    const unsigned long long callsBefore = state.hostCalls;
    static CmdRun r; bool faulted = false;
    const PartUndoSubject evidence{&grc, &h, &hold, grc.serial, false};
    const CommandSubject subject{partUndoStillCurrent, &evidence, "part_move_content_or_interaction_changed_before_undo"};
    undoTop16(r, faulted, h, t, pNow.token, &subject,
              nullptr);
    grc.undoAttempted = r.attempted;
    if (!r.attempted && !faulted) {
        fputs("\"error\":",f);
        js(f, r.why ? r.why : "owned_part_Undo_not_dispatched");
        fputc(',',f);
    }
    if (bound.bound()) {
        fprintf(f, "\"interaction_bound\":true,\"mutation_request_id\":%llu,\"automatic_retry\":false,", grc.serial);
    } else fputs("\"automatic_retry\":false,", f);
    if (faulted) {
        if (r.attempted) emitMoveRelease(f,grc,false);
        fprintf(f, "\"ok\":false,\"undo_called\":%s,\"result_unknown\":%s,\"restored_before_snapshot\":false,\"redo_available\":false,\"receipt_preserved\":true,\"error\":\"read_chain_guarded_fault_during_host_call\",\"host_calls_this_request\":%llu,", jb(r.attempted), jb(r.attempted), state.hostCalls - callsBefore);
        emitLevelMembers(f); fputs(",\"project_touched\":null}", f); return;
    }
    static History h1;
    const bool hBack = r.executed && readSubmittedHistory(11, t, h, h1) && confirmMove(r, h, h1, true, false) && h1.top.entry == grc.previousEntry && h1.top.node == grc.previousNode && h1.redo.entry == grc.entry && sameLabel(h1.redo, grc.label);
    const bool restored = hBack && readTree(pNow, grc.root) && pNow.token == grc.beforeToken &&
        musicMatches(grc.musicBefore, grc.ids, grc.n) && bound.restored(hold, h1);
    if (bound.bound()) {
        fprintf(f, "\"interaction_preserved\":%s,", jb(restored));
    }
    if (!restored && r.attempted) emitMoveRelease(f,grc,false);
    if (restored && granted(11)) prove(ws.stepRung[11], g.activeRoot);   // the W12 proof: a W11 arrangement edit undone to the exact prior tree
    if (restored) ++acount.undone;
    if (restored) if (Owned* o = ownedEntry(h, h.top)) o->undoWitness = h1.token;
    wuse();
    fprintf(f, "\"ok\":%s,\"undo_called\":%s,\"restored_before_snapshot\":%s,\"redo_available\":false,\"receipt_preserved\":%s,\"undo_route\":\"Edit|Undo command (host native)\",\"history_back_at_previous_entry\":%s,\"host_calls_this_request\":%llu,",
            jb(restored), jb(r.executed), jb(restored), jb(!restored), jb(hBack), state.hostCalls - callsBefore);
    emitLevelMembers(f); fprintf(f, ",\"result_unknown\":%s,\"project_touched\":%s}", jb(r.attempted && !restored), jb(r.attempted));
    if (restored) rc::resetInPlace(grc);
}

#include "host16_part_geometry16_ops.inc"
// ── the family: its op ids (wired at W11 / refused by name), report rows, ladder listing ──
static constexpr twc::OpRow kArrangeRows[] = {
    {"create_marker", "marker", twc::Wiring::Wired, 11, nullptr, nullptr},
    {"edit_marker", "marker", twc::Wiring::Wired, 11, nullptr, nullptr},
    {"delete_marker", "marker", twc::Wiring::Wired, 11, nullptr, nullptr},
    {"retain_marker_edit", "marker", twc::Wiring::Wired, 11, nullptr, nullptr},
    {"undo_marker_edit", "marker", twc::Wiring::Wired, 11, nullptr, nullptr},
    {"acknowledge_unverified_marker_edit", "marker", twc::Wiring::Wired, 11, nullptr, nullptr},
    {"preview_delete_midi_parts", "midi_part", twc::Wiring::Wired, 11, nullptr, nullptr},
    {"delete_midi_parts", "midi_part", twc::Wiring::Wired, 11, nullptr, nullptr},
    {"inspect_deleted_midi_parts_receipt", "midi_part", twc::Wiring::Wired, 11, nullptr, nullptr},
    {"control_deleted_midi_parts", "midi_part", twc::Wiring::Wired, 11, nullptr, nullptr},
    {"move_midi_parts_by_delta", "midi_part", twc::Wiring::Wired, 11, nullptr, nullptr},
    {"edit_midi_part_geometry", "midi_part", twc::Wiring::Wired, 11, nullptr, nullptr},   // move or geom16 sizing/slip
    {"size_midi_parts_moves_contents", "midi_part", twc::Wiring::Wired, 11, nullptr, nullptr},
    {"slip_midi_parts_by_delta", "midi_part", twc::Wiring::Wired, 11, nullptr, nullptr},
    {"retain_midi_part_slip_delta", "midi_part", twc::Wiring::Wired, 11, nullptr, nullptr},
    {"undo_midi_part_slip_delta", "midi_part", twc::Wiring::Wired, 11, nullptr, nullptr},
    {"acknowledge_unverified_midi_part_slip_delta", "midi_part", twc::Wiring::Wired, 11, nullptr, nullptr},
    {"undo_midi_part_geometry", "midi_part", twc::Wiring::Wired, 11, nullptr, nullptr},
    {"stretch_midi_part_content", "midi_part", twc::Wiring::Wired, 11, nullptr, nullptr},
    {"retain_midi_part_stretch_content", "midi_part", twc::Wiring::Wired, 11, nullptr, nullptr},
    {"undo_midi_part_stretch_content", "midi_part", twc::Wiring::Wired, 11, nullptr, nullptr},
    {"glue_midi_parts", "midi_part", twc::Wiring::Wired, 11, nullptr, nullptr},
    {"duplicate_shared_midi_part", "midi_part", twc::Wiring::Wired, 11, nullptr, nullptr},
    {"make_midi_part_independent", "midi_part", twc::Wiring::Wired, 11, nullptr, nullptr},
    {"split_midi_part", "midi_part", twc::Wiring::Wired, 11, nullptr, nullptr},
    {"set_project_midi_part_selection", "midi_part", twc::Wiring::Wired, 11, nullptr, nullptr},
    {"inspect_project_selected_objects", "midi_part", twc::Wiring::Wired, 0, nullptr, nullptr},
    {"undo_midi_part_split", "midi_part", twc::Wiring::Wired, 11, nullptr, nullptr},
    {"retain_midi_part_split", "midi_part", twc::Wiring::Wired, 11, nullptr, nullptr},
    {"inspect_midi_part_split_receipt", "midi_part", twc::Wiring::Wired, 11, nullptr, nullptr},
    {"reconcile_midi_part_split", "midi_part", twc::Wiring::Wired, 11, nullptr, nullptr},
    {"retain_midi_part_geometry", "midi_part", twc::Wiring::Wired, 11, nullptr, nullptr},
    {"redo_midi_part_geometry", "midi_part", twc::Wiring::Refused, 0, "part_geometry_redo_not_wired_on_16(the receipt has no redo state; execute_16_command Edit|Redo moves the step)",
     "Edit|Redo seen restoring a Codex16 part geometry entry exactly (history top back on our label, the tree token equal to the after token)"},
    {"create_midi_part", "midi_part", twc::Wiring::Wired, 11, nullptr, nullptr},   // host16_part_create33.inc
    // audio events (host16_audio_edit*.inc): refused inside by name until the edit objects and the audio profile are confirmed on 16
    {"inspect_audio_event_geometry_receipt", "audio_event", twc::Wiring::Wired, 11, nullptr, nullptr},
    {"inspect_audio_event_properties_receipt", "audio_event", twc::Wiring::Wired, 11, nullptr, nullptr},
    {"inspect_deleted_audio_events_receipt", "audio_event", twc::Wiring::Wired, 11, nullptr, nullptr},
    {"inspect_duplicate_audio_event_receipt", "audio_event", twc::Wiring::Wired, 11, nullptr, nullptr},
    {"inspect_audio_event_fades_receipt", "audio_event", twc::Wiring::Wired, 11, nullptr, nullptr},
    {"inspect_crossfade_receipt", "audio_event", twc::Wiring::Wired, 11, nullptr, nullptr},
    {"inspect_split_audio_event_receipt", "audio_event", twc::Wiring::Wired, 11, nullptr, nullptr},
    {"edit_audio_event_geometry", "audio_event", twc::Wiring::Wired, 11, nullptr, nullptr},
    {"edit_audio_event_properties", "audio_event", twc::Wiring::Wired, 11, nullptr, nullptr},
    {"delete_audio_events", "audio_event", twc::Wiring::Wired, 11, nullptr, nullptr},
    {"duplicate_audio_event", "audio_event", twc::Wiring::Wired, 11, nullptr, nullptr},
    {"retain_audio_event_geometry", "audio_event", twc::Wiring::Wired, 11, nullptr, nullptr},
    {"retain_audio_event_geometry_owned", "audio_event", twc::Wiring::Wired, 11, nullptr, nullptr},
    {"undo_audio_event_geometry", "audio_event", twc::Wiring::Wired, 11, nullptr, nullptr},
    {"acknowledge_unverified_audio_event_geometry", "audio_event", twc::Wiring::Wired, 11, nullptr, nullptr},
    {"retain_audio_event_properties", "audio_event", twc::Wiring::Wired, 11, nullptr, nullptr},
    {"undo_audio_event_properties", "audio_event", twc::Wiring::Wired, 11, nullptr, nullptr},
    {"acknowledge_unverified_audio_event_properties", "audio_event", twc::Wiring::Wired, 11, nullptr, nullptr},
    {"retain_deleted_audio_events", "audio_event", twc::Wiring::Wired, 11, nullptr, nullptr},
    {"undo_deleted_audio_events", "audio_event", twc::Wiring::Wired, 11, nullptr, nullptr},
    {"acknowledge_unverified_audio_event_delete", "audio_event", twc::Wiring::Wired, 11, nullptr, nullptr},
    {"retain_duplicate_audio_event", "audio_event", twc::Wiring::Wired, 11, nullptr, nullptr},
    {"undo_duplicate_audio_event", "audio_event", twc::Wiring::Wired, 11, nullptr, nullptr},
    {"acknowledge_unverified_audio_event_duplicate", "audio_event", twc::Wiring::Wired, 11, nullptr, nullptr},
    {"edit_audio_event_fades", "audio_event", twc::Wiring::Wired, 11, nullptr, nullptr},
    {"retain_audio_event_fades", "audio_event", twc::Wiring::Wired, 11, nullptr, nullptr},
    {"undo_audio_event_fades", "audio_event", twc::Wiring::Wired, 11, nullptr, nullptr},
    {"acknowledge_unverified_audio_event_fades", "audio_event", twc::Wiring::Wired, 11, nullptr, nullptr},
    {"remove_crossfade", "audio_event", twc::Wiring::Wired, 11, nullptr, nullptr},
    {"create_sampler_track_from_audio_event", "audio_event", twc::Wiring::Wired, 11, nullptr, nullptr},
    {"audio_event_transpose_up", "audio_event", twc::Wiring::Wired, 11, nullptr, nullptr},
    {"audio_event_transpose_down", "audio_event", twc::Wiring::Wired, 11, nullptr, nullptr},
    {"audio_event_close_gaps", "audio_event", twc::Wiring::Wired, 11, nullptr, nullptr},
    {"create_crossfade", "audio_event", twc::Wiring::Wired, 11, nullptr, nullptr},
    {"retain_crossfade", "audio_event", twc::Wiring::Wired, 11, nullptr, nullptr},
    {"undo_crossfade", "audio_event", twc::Wiring::Wired, 11, nullptr, nullptr},
    {"acknowledge_unverified_crossfade", "audio_event", twc::Wiring::Wired, 11, nullptr, nullptr},
    {"split_audio_event", "audio_event", twc::Wiring::Wired, 11, nullptr, nullptr},
    {"retain_split_audio_event", "audio_event", twc::Wiring::Wired, 11, nullptr, nullptr},
    {"undo_split_audio_event", "audio_event", twc::Wiring::Wired, 11, nullptr, nullptr},
    {"acknowledge_unverified_audio_event_split", "audio_event", twc::Wiring::Wired, 11, nullptr, nullptr},
    {"inspect_audio_event_fades", "audio_event", twc::Wiring::Wired, 2, nullptr, nullptr},
};
constexpr size_t kArrangeRowCount = sizeof(kArrangeRows) / sizeof(kArrangeRows[0]);
static bool arrangeOwns(const char* op, size_t n) {   // the wired ids (the refused rows are served by opRefusedTrackOp through familyRow)
    for (const auto& r : kArrangeRows) if (r.wiring == twc::Wiring::Wired && strlen(r.op) == n && !memcmp(r.op, op, n)) return true;
    return false;
}
static bool arrangeDispatch(FILE* f, const char* op, size_t n) {
    if (audioEditDispatch(f, op, n) || geom16::dispatch(f, op, n) || split16::dispatch(f, op, n) || select16::dispatch(f, op, n)) return true;
    auto is = [&](const char* name) { return strlen(name) == n && !memcmp(name, op, n); };
    if (is("create_marker")) { opMarker(f, op, MAction::Create); return true; }
    if (is("edit_marker")) { opMarker(f, op, MAction::Edit); return true; }
    if (is("delete_marker")) { opMarker(f, op, MAction::Delete); return true; }
    if (is("retain_marker_edit")) { opMarkerControl(f, op, MControl::Keep); return true; }
    if (is("undo_marker_edit")) { opMarkerControl(f, op, MControl::Undo); return true; }
    if (is("acknowledge_unverified_marker_edit")) { opMarkerControl(f, op, MControl::Acknowledge); return true; }
    if (is("preview_delete_midi_parts")) { opPreviewDeleteParts(f, op); return true; }
    if (is("delete_midi_parts")) { opDeleteParts(f, op); return true; }
    if (is("inspect_deleted_midi_parts_receipt")) { opDeletedPartsControl(f, op, true); return true; }
    if (is("control_deleted_midi_parts")) { opDeletedPartsControl(f, op, false); return true; }
    if (is("move_midi_parts_by_delta")) { opMoveParts(f, op, true); return true; }
    if (is("edit_midi_part_geometry")) { opMoveParts(f, op, false); return true; }
    if (is("undo_midi_part_geometry")) { opGeometryControl(f, op, true); return true; }
    if (is("retain_midi_part_geometry")) { opGeometryControl(f, op, false); return true; }
    return false;
}
static bool arrangeReport(FILE* f) {   // the report-only rows of rung 11 (no host call)
    const bool rows = freport(f, "arrange", kArrangeTable, tap::kArrangeTargetStage);
    fprintf(f, ",\"arrange_receipt\":{\"marker_edit_pending\":%s,\"part_delete_pending\":%s,\"part_geometry_pending\":%s},\"arrange_counters\":{\"submitted\":%llu,\"verified\":%llu,\"undone\":%llu,\"released\":%llu}",
            jb(mrc.request != 0), jb(drc.serial != 0), jb(grc.serial != 0), acount.submitted, acount.verified, acount.undone, acount.released);
    fprintf(f, ",\"part_setStart_review\":{\"direct_fixed_authorized\":false,\"existing_object_slot_only\":true,\"similarity\":%u,\"calls_15\":%u,\"calls_16\":%u,\"aligned\":%u,\"empty_only\":false,\"scope\":\"attached_part_geometry_preserve_children\",\"detached_create_authorized\":true}",
            pm::kStartSimilarity, pm::kStartCalls15, pm::kStartCalls16, pm::kStartCallsAligned);
    audioJoinReport(f);   // split, fades, crossfade: checked again by each operation before it makes anything
    audioEditReport(f);   // reported on its own: the audio operations check all of these again before their first host call
    return rows;
}
static void arrangeLadderWired(FILE* f, bool& comma) {
    for (size_t i = 0; i < kArrangeTable.count; ++i) if (kArrangeTable.rows[i].role == calls::Role::Call) { if (comma) fputc(',', f); comma = true; js(f, kArrangeTable.rows[i].id); }
}
HOST16_FNTABLE static const TrackFamily kFamilyArrange = {"arrange", 11, true, &arrangeOwns, &arrangeDispatch, &arrangeReport, &arrangeLadderWired, kArrangeRows, kArrangeRowCount};
