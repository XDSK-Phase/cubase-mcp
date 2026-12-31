// Routing writes: the 15 operations assign_mixer_routing_destination and prepare_mixer_routing_destinations.
// Included inside mw after the P4 reads. Same order, names and reply as mixer-routing-assignment-operation.inc and
// mixer-routing-provider.inc on 15. Prepare (M10) and assign (M11, output route) seen live in W2c; both ship closed.
//   * The binding, its owner, current id, role and cached menu come from the H1 reader (host16_routing.inc), read twice.
//   * assign = one VSTBusValue setInt(id, notify=true). No edit gesture, no history entry, no retry, no repair: as on 15.
//   * prepare = rebuild the requested menu. For an occupied send first check a
//     vacant sibling or, on a full rack, at most two same-role peers (as on 15). If the current id has no entry in the new menu the host writes the
//     id itself (0x369e5a0); the reply then says ok false with both ids, 15's answer for a changed route.
//   * After the call the reply reads what the binding holds and reports the rest (owner history, MixConsole History). It does not
//     judge state the host keeps: no MIDI census, no history rule. Both 15 members stay, with a reason where they are null.
namespace p4 {
namespace rp = host16::mixer_routing_profile;
// Optional terminal identity witnesses from the common Project->MixConsole
// map. All wire values are comparison data. The bus option is still chosen
// solely by native ID, menu token and path (the pre-existing Cubase CAS).
// A bus-track witness proves its owner, never the meaning of an option ID.
struct RouteOwners {
    TrackMixScope source{}, bus{};
    bool path(Text& wire, TrackMixScope& member, uintptr_t root) {
        if (!digits(wire, member.root, 16) || root != member.root || !take(wire, "/")) return false;
        do {
            if (member.depth == tr::kMaxDepth || !digits(wire, member.refs[member.depth], 16)) return false;
            for(unsigned i=0; i<member.depth; ++i) if(member.refs[i]==member.refs[member.depth]) return false;
            ++member.depth;
        } while (take(wire, "."));
        return true;
    }
    bool parse(Text& wire, Request& q, bool pair) {
        if (wire.empty()) return true;
        if (take(wire, ":source_track=")) {
            if (!path(wire, source, q.root)) return false;
            q.source = &source;
        }
        if (pair && q.route == "output" && take(wire, ":bus_channel=")) {
            uint64_t epoch = 0;
            if (!digits(wire,epoch,16) || epoch!=q.epoch || !take(wire,"-") || !digits(wire,q.busSerial) ||
                q.busSerial == q.serial || !take(wire,":bus_track=") || !path(wire,bus,q.root) ||
                (q.source && source.ref() == bus.ref())) return false;
            q.bus=&bus;
        }
        return wire.empty();
    }
};
struct Assign { Request q; int32_t expected = 0, target = 0; uint64_t tree = 0; std::string path; };
static bool signedId(Text& s, int32_t& id) {
    const bool minus = take(s, "-"); uint32_t n = 0;
    if (!digits(s, n, 10, !minus) || n > (minus ? 0x80000000u : 0x7fffffffu)) return false;
    id = static_cast<int32_t>(minus ? 0u - n : n); return true;
}
static bool parseAssign(Text wire, Assign& a, RouteOwners* tracks = nullptr) {   // the 15 wire; a path token has at most five digits, no leading zero
    if (wire.size() > 1024 + (tracks ? (tr::kMaxDepth + 1) * 34 : 0) || !routeScope(wire, a.q) || !take(wire, ":expected_id=") || !signedId(wire, a.expected) ||
        !take(wire, ":target_id=") || !signedId(wire, a.target) || !take(wire, ":expected_tree=")) return false;
    size_t n = 0;
    for (; n < wire.size() && n < 17; ++n) {
        const char c = wire[n]; const int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
        if (d < 0) break;
        a.tree = a.tree << 4 | static_cast<unsigned>(d);
    }
    if (!n || n > 16) return false;
    wire.remove_prefix(n);
    if (!take(wire, ":option_path=")) return false;
    a.path = std::string(wire);
    unsigned depth = 0;
    do {
        unsigned index = 0; const size_t before = wire.size();
        if (++depth > kMenuDepth || !digits(wire, index, 10, true) || before - wire.size() > 5) return false;
    } while (take(wire, "."));
    a.path.resize(a.path.size() - wire.size());
    return tracks ? tracks->parse(wire, a.q, true) : wire.empty();
}

// ── gates ──
static const calls::CallTarget* slotRow(const char* id) { for (const auto& t : rp::kSlots) if (!strcmp(t.id, id)) return &t; return nullptr; }
static uintptr_t slotTarget(uintptr_t object, const char* id, bool forCall) {
    const auto* e = slotRow(id); ++gateLog.checked;
    cg::GateResult g; g.why = "callee_object_not_in_committed_memory";
    if (e && object && objectAddressOk(object)) g = cg::check(state.report.image, state.base, object, e, forCall, Reader{});
    if (g.ok) return state.base + e->targetRva;
    if (!gateLog.id) { gateLog.id = id; gateLog.why = g.why; gateLog.object = object; if (g.seen.rttiOk) memcpy(gateLog.rtti, g.seen.rtti, sizeof(gateLog.rtti)); }
    return 0;
}
static bool ownerGated(const Menu& m) {   // the notify reaches the owner's handlers, as for every value write
    char cls[64], prefix[96]; const int c = m.owner == m.ch ? channelClassOf(m.ch) : -1;
    if (m.owner == m.ch && c < 0) return false;
    snprintf(prefix, sizeof(prefix), "mw.owner.%s@0.", shortClass(m.owner == m.ch ? mp::kChannelClasses[c].rtti : mp::kSendSlotClass, cls));
    return mgateAll(m.owner, prefix);
}
static bool selectableId(const Menu& m, int32_t id) {   // 15 hasOriginal: exactly one selectable entry carries the id
    unsigned n = 0; for (const auto& i : m.rows) n += selectable(m, i) && i.id == id; return n == 1;
}

// ── the project around one request (15: the context lambda) ──
struct Names { const char *session, *project, *pending, *history; };
static Registry wReg; static wr::History wH0, wH1;
static bool enter(FILE* f, const Request& q, const Names& n) {
    if (q.pid != GetCurrentProcessId() || q.epoch != mx::epoch) { mrefuse(f, n.session); return false; }
    if (const char* why = hostCallRefusal()) { mrefuse(f, why); return false; }
    gateLogReset();
    if (!guardedRegistry(wReg)) { if (wReg.identityMismatch) latch("4_registry", wReg.error); mrefuse(f, wReg.error ? wReg.error : n.project); return false; }
    if (wReg.activeRoot != q.root || mx::handlesRoot != q.root || !wr::freshProject(q.root, ms.grantEpoch)) { mrefuse(f, n.project); return false; }
    if (wr::moves11::peerPending()) { mrefuse(f, n.pending); return false; }
    if (!wr::guardedHistory(wH0, q.root)) {
        if (wH0.mismatch) latch("w1_history", wH0.error);
        wH0.error && !strcmp(wH0.error, "history_changed_during_read") ? mbusy(f, wH0.error) : mrefuse(f, wH0.error); return false;
    }
    // The class is Take::Refuse, as 15 (mixer-routing-assignment-operation.inc:26, mixer-routing-provider.inc:126): an open history group
    // refuses under 15's own name; that a take or playback runs is no reason.
    if (wH0.busy) { mrefuse(f, n.history); return false; }
    if (const char* busy = hostBusyReason()) { mbusy(f, busy); return false; }
    return true;
}
// 15 2.0 uses the route owner, not an unrelated project history entry.
enum class RouteContext310 { Full, Before, Observed };
static bool contextHeld(const Request& q, RouteContext310 policy = RouteContext310::Full) {
    return q.epoch == mx::epoch && mx::handlesRoot == q.root && wr::freshProject(q.root, ms.grantEpoch) && !wr::moves11::peerPending() &&
           wr::guardedHistory(wH1, q.root) && wH1.history == wH0.history &&
           (policy == RouteContext310::Observed || !wH1.busy) &&
           (policy != RouteContext310::Full || wH1.top.entry == wH0.top.entry);
}
static bool sameBinding310(const Menu& a, const Menu& b) {
    return a.binding == b.binding && a.ch == b.ch && a.owner == b.owner && a.holder == b.holder &&
           a.role == b.role && a.chVt == b.chVt && a.mixer == b.mixer;
}
static bool mayCall(const Request& q, RouteContext310 policy = RouteContext310::Full) {   // before the call also: the rung, and nobody else is at work (the 16 yield)
    mstill();
    return ms.level >= 1 && ms.grantEpoch == state.scopeEpoch && !hostCallRefusal() && contextHeld(q, policy) && !hostBusyReason();
}
static const char* menuTwice(const Request& q, Menu& m) {   // the caller stands inside a guard; two equal reads or a reason
    m = Menu{}; Menu again;
    try {
        mx::resetRequest(); mx::bReset();
        if (const char* why = readMenu(q, m)) return why;
        if (const char* why = readMenu(q, again)) return why;
        m.controls.stable = m.controls == again.controls;
        return m == again ? nullptr : "routing_binding_or_options_changed";
    } catch (...) { return "p4_snapshot_allocation_failed"; }
}
static const char* guardedMenu(const Request& q, Menu& m) {
    const char* why = nullptr;
    auto body = [&] { NativeRegionCacheScope regions; why = menuTwice(q, m); };
    if (!H16_GUARD(body, "host16_routing_write_read")) why = "read_chain_guarded_read_fault";
    if (mx::mismatch) { latch("mixer_write", mx::mismatchWhy ? mx::mismatchWhy : "mixer_read_identity_mismatch"); mdrop("mixer_identity_mismatch"); }
    return why;
}
// 15 names these members after a census of every known MIDI event around the call. The call changes a bus id and no MIDI data,
// so 16 does not read the census; the member stays and says so.
static constexpr char kNoCensus[] = "not_read_a_routing_change_touches_no_MIDI_data";
struct Call { bool stale = false, gate = false, called = false; unsigned calls = 0; };
static Call wCall;
static FILE* journalOpen(FILE* f, const char* why) {
    const wchar_t* jp = journalPath(); FILE* j = nullptr;
    if (!jp || _wfopen_s(&j, jp, L"ab") || !j) { ++ms.journalFailures; mrefuse(f, why); return nullptr; }
    return j;
}
static void callFault(FILE* f, FILE* j, const char* kind, unsigned long long id, const char* members) {
    fprintf(j, "{\"request\":%llu,\"kind\":\"%s\",\"phase\":\"fault\",\"calls\":%u}\n", id, kind, wCall.calls); journalCommit(j); fclose(j);
    state.hostFault = true; latch("mixer_write", "read_chain_guarded_fault_during_host_call"); mdrop("host_fault"); wr::wdrop("host_fault");
    if (wCall.called) ++ms.writes;
    fprintf(f, "\"ok\":false,%s,\"result_unknown\":%s,\"error\":\"read_chain_guarded_fault_during_host_call\",\"automatic_retry_or_compensation\":false,\"host_calls_this_request\":%u,",
            members, jb(wCall.called), wCall.calls);
    emitLevel(f); fputs(",\"latched\":true}", f);
}
// A request that ended before its one call: journal it, then the 15 reason. A failed gate latches, as everywhere on 16.
static void notCalled(FILE* f, FILE* j, const char* kind, unsigned long long id, const char* stale) {
    fprintf(j, "{\"request\":%llu,\"kind\":\"%s\",\"phase\":\"not_submitted\",\"why\":\"%s\"}\n", id, kind, wCall.gate ? "gate" : "changed_before_call");
    journalCommit(j); fclose(j);
    if (wCall.gate) { latch("mixer_write", "mixer_write_call_gate_refused"); mdrop("mixer_write_gate_refused"); }
    ++ms.refusals;
    fputs("\"ok\":false,\"submitted\":false,\"mutation_submitted\":false,\"setter_calls\":0,\"menu_preparation_called\":false,\"effect_verified\":false,\"result_unknown\":false,\"error\":", f);
    js(f, wCall.gate ? "mixer_write_call_gate_refused" : stale);
    if (wCall.gate) { fputs(",\"gate\":", f); emitGateLog(f, true); }
    fprintf(f, ",\"executed\":false,\"host_calls_this_request\":%u,", wCall.calls); emitLevel(f); fputs(",\"project_touched\":false,\"host_verified_on_build\":false}", f);
}
static void refuseWhy(FILE* f, const char* error, const char* why) {
    char extra[256]; snprintf(extra, sizeof(extra), ",\"submitted\":false,\"why\":\"%s\"", why); mrefuse(f, error, nullptr, extra);
}

static void assign(FILE* f, Text wire, unsigned long long id) {
    static constexpr char kind[] = "routing_destination_integer_CAS";
    if (!needMixerLevel(f)) return;
    Assign a;
    static RouteOwners tracks; rc::resetInPlace(tracks);
    if (!parseAssign(wire, a, &tracks)) return mrefuse(f, "explicit_current_ID_option_tree_and_path_required");
    const Request& q = a.q;
    if (!enter(f, q, {"routing_assignment_session_changed_no_setter", "routing_assignment_project_context_changed_no_setter",
                      "finish_pending_receipts_before_routing_assignment", "routing_assignment_history_busy_no_setter"})) return;
    Menu before, fresh, after;
    if (const char* why = guardedMenu(q, before))
        return refuseWhy(f, before.binding ? "routing_assignment_CAS_tree_or_recoverable_current_option_changed_no_setter" : "routing_assignment_channel_unavailable_no_setter", why);
    // setInt 0x2c23980 returns without storing for role 1 and 14..19 (results/r20-map/H-routing/MAP.md section 1)
    if (!roleAllowsSet(before.role)) return mrefuse(f, "routing_assignment_host_ignores_this_role_no_setter");
    // An obsolete bus can be left. Its former position need not be selectable.
    const bool restorable310 = selectableId(before, before.current);
    if (before.current != a.expected || before.token(q) != a.tree || before.truncated || before.rows.empty())
        return refuseWhy(f, "routing_assignment_CAS_tree_or_recoverable_current_option_changed_no_setter",
                         before.current != a.expected ? "current_id" : before.token(q) != a.tree ? "option_tree" : before.truncated ? "menu_truncated" : "no_cached_routing_options");
    unsigned matches = 0;
    for (const auto& i : before.rows) matches += selectable(before, i) && i.path == a.path && i.id == a.target;
    if (matches != 1) return mrefuse(f, "routing_assignment_target_not_unique_native_selectable_option_no_setter");
    if (before.current == a.target) return mrefuse(f, "routing_assignment_target_already_current_no_setter");
    FILE* j = journalOpen(f, "routing_assignment_journal_unavailable_no_setter");
    if (!j) return;
    fprintf(j, "{\"request\":%llu,\"kind\":\"%s\",\"host\":\"cubase16\",\"phase\":\"before\",\"pid\":%u,\"root\":\"%llx\",\"track_id\":\"%llx-%u\",\"route\":\"%s\",\"slot\":%u,\"parameter_key\":\"%s\",\"before_ID\":%d,\"requested_ID\":%d,\"option_tree\":\"%016llx\"}\n",
            id, kind, q.pid, static_cast<unsigned long long>(q.root), static_cast<unsigned long long>(q.epoch), q.serial, std::string(q.route).c_str(), q.slot, parameterKey(q).c_str(), before.current, a.target, static_cast<unsigned long long>(a.tree));
    if (!journalCommit(j)) { fclose(j); ++ms.journalFailures; return mrefuse(f, "routing_assignment_journal_not_durable_no_setter"); }
    wCall = Call{};
    auto body = [&] {
        NativeRegionCacheScope regions;
#ifdef HOST16_READ_CHAIN_TEST_STEP
        HOST16_READ_CHAIN_TEST_STEP("mixer_write_before_calls");
#endif
        auto held = [&] { return mayCall(q, RouteContext310::Before) && !menuTwice(q, fresh) && !mx::mismatch && fresh == before; };
        auto gates = [&] { return slotTarget(before.binding + mf::kIface, "rt.setInt", true) && slotTarget(before.binding, "rt.setInt.primary", false) && ownerGated(before); };
        if (!held()) { wCall.stale = true; return; }
        if (!gates()) { wCall.gate = true; return; }
        const uintptr_t iface = before.binding + mf::kIface, target = slotTarget(iface, "rt.setInt", true);
        if (!target) { wCall.gate = true; return; }
        mixBefore();
        wCall.called = true; ++ms.setterCalls;
        reinterpret_cast<void (*)(void*, int32_t, bool)>(callAddress(target))(reinterpret_cast<void*>(iface), a.target, true); ++wCall.calls; mcall();
    };
    if (!H16_GUARD(body, "host16_routing_assign_call"))
        return callFault(f, j, kind, id, wCall.called ? "\"submitted\":true,\"formal_integer_setter_called\":true,\"mutation_submitted\":true,\"setter_calls\":1" : "\"submitted\":false,\"mutation_submitted\":false,\"setter_calls\":0");
    if (!wCall.called) return notCalled(f, j, kind, id, "routing_assignment_precommit_changed_no_setter");
    ++ms.writes;
    const char* unread = guardedMenu(q, after);
    const bool observed310 = contextHeld(q, RouteContext310::Observed);
    const bool actual = !unread && sameBinding310(before, after);
    const bool ownerSame = actual && observed310;
    const bool historySame310 = observed310 && !wH1.busy && wH1.top.entry == wH0.top.entry;
    const bool good = ownerSame && after.current == a.target;
    if (good) { ++ms.verified; }
    fprintf(j, "{\"request\":%llu,\"kind\":\"%s\",\"phase\":\"after\",\"actual_ID_known\":%s,\"accepted_ID\":%d,\"postconditions_verified\":%s}\n", id, kind, jb(actual), actual ? after.current : 0, jb(good));
    const bool durable = journalCommit(j); fclose(j); muse();
    fprintf(f, "\"ok\":%s,\"operation\":\"assign_mixer_routing_destination\",\"active_root\":\"%llx\",\"track_id\":\"%llx-%u\",\"route\":\"%s\",\"slot\":%u,"
               "\"submitted\":true,\"mutation_submitted\":true,\"setter_calls\":1,\"formal_integer_setter_called\":true,\"standard_notification_requested\":true,\"expected_before_ID\":%d,\"requested_ID\":%d,\"actual_accepted_ID\":",
            jb(good), static_cast<unsigned long long>(q.root), static_cast<unsigned long long>(q.epoch), q.serial, std::string(q.route).c_str(), q.slot, before.current, a.target);
    if (actual) fprintf(f, "%d", after.current); else fputs("null", f);
    fprintf(f, ",\"coerced_to_no_bus\":%s,\"effect_verified\":%s,\"result_unknown\":%s,\"journal_complete\":%s,\"owner_history_unchanged\":%s,\"known_MIDI_unchanged\":null,\"known_MIDI_why\":\"%s\"",
            jb(actual && after.current == rp::kNoBusId && a.target != rp::kNoBusId), jb(good), jb(!ownerSame), jb(durable), jb(historySame310), kNoCensus);
    fprintf(f, ",\"same_route_owner_verified\":%s,\"midi_census_performed\":false,\"original_destination_restorable\":%s,\"history_grouped_after\":%s",
            jb(ownerSame), jb(restorable310), observed310 ? jb(wH1.group != 0) : "null");
    // Same fields as wr::History. "busy" also covers an open group. A
    // nonzero busy count alone says nothing about group membership.
    fprintf(f, ",\"history_busy_after\":%s,\"history_busy_count_after\":", observed310 ? jb(wH1.busy) : "null");
    if (observed310) fprintf(f, "%d", wH1.busyCount); else fputs("null", f);
    if (q.source) q.source->emit(f, actual);
    if (q.bus) fprintf(f, ",\"bus_track_ref\":\"%llx\",\"bus_track_verified\":%s,\"bus_channel_id\":\"%llx-%u\"",
                       static_cast<unsigned long long>(q.bus->ref()),jb(actual),static_cast<unsigned long long>(q.epoch),q.busSerial);
    emitRecording(f); emitMixEffect(f);
    fputs(",\"before\":", f); emitRow(f, q, before);
    fputs(",\"after\":", f); if (unread) fputs("null", f); else emitRow(f, q, after);
    fputs(",\"native_Undo_claimed\":false,\"DSP_route_or_persistence_verified\":false,\"automatic_retry_or_compensation\":false,\"error\":", f);
    js(f, good ? nullptr : actual && after.current != a.target ? "host_integer_setter_rejected_or_redirected_target_inspect_before_compensation" : "routing_assignment_postcondition_unverified_inspect_no_retry");
    fprintf(f, ",\"host_calls_this_request\":%u,", wCall.calls); emitLevel(f); fputs(",\"project_touched\":true,\"host_verified_on_build\":false}", f);
}

// P4 already has all the cells needed for 15's vacant-send check. Zero here is
// the selectable No Bus item of a send (daily156a/020), not the loop coercion ID.
// Only consider handles in this session. A candidate is checked twice again
// through the ordinary reader before any call. Never assign by a witness menu.
static bool vacantOnChannel(const Request& q, const Menu& target, uintptr_t channel, unsigned serial,
                            Request& witness, Menu& initial, unsigned skipPeer=0) {
    unsigned matches = 0;
    const auto folder = mx::sendsFolder(channel, matches);
    if (matches != 1 || mx::mismatch) return false;
    const auto kids = mx::kids(folder);
    if (!kids.ok || kids.count > mx::kMaxSendSlots) return false;
    for (unsigned i = 0; i < kids.count; ++i) {
        if (serial == q.serial && i == q.slot) continue;
        const uintptr_t slot = mx::childAt(kids,i);
        if (slot == target.holder || !vtIs(slot,mp::kSendSlotVt0)) continue;
        const uintptr_t binding = slot + mf::kBusSend;
        int32_t current = -1;
        if (!vtIs(binding,mf::kBusVt0) || !rdv(binding+mf::kBusCurrent,current) || current != 0) continue;
        if (!serial) {
            for (unsigned j=0; j<mx::handleCount; ++j)
                if (mx::handles[j].primary == channel && mx::handles[j].vt0 == target.chVt) {
                    if (serial) return false;
                    serial = mx::handles[j].serial;
                }
            if (!serial || serial == skipPeer || serial == q.serial) return false;
        }
        witness = q; witness.slot = i; witness.serial = serial;
        // The source path stays on q and is checked before both calls.
        witness.source = nullptr;
        const char* why = menuTwice(witness,initial);
        if (mx::mismatch) return false;
        if (!why && initial.ch == channel && initial.chVt == target.chVt && initial.mixer == target.mixer &&
            initial.binding == binding && initial.binding != target.binding && initial.current == 0 &&
            initial.roleMatched() && (initial.flags & 1u) && initial.noBusKnown && initial.noBus) return true;
    }
    return false;
}
static bool vacantSend(const Request& q, const Menu& target, unsigned skipPeer, Request& witness, Menu& initial) {
    if (!skipPeer && vacantOnChannel(q,target,target.ch,q.serial,witness,initial)) return true;
    // Only on a full rack. Walk the current mixer once, never all project tracks.
    static mx::MixRoot live;
    if (mx::mismatch || mixerRoot(live) || live.mixer != target.mixer) return false;
    for (unsigned i=0; i<live.ch.count; ++i) {
        const uintptr_t channel = mx::childAt(live.ch,i);
        uintptr_t vt = 0;
        if (!object(channel) || channel == target.ch || !rdv(channel,vt) || vt != target.chVt) continue;
        if (vacantOnChannel(q,target,channel,0,witness,initial,skipPeer)) return true;
        if (mx::mismatch) return false;
    }
    return false;
}
static void prepare(FILE* f, Text wire, unsigned long long id) {
    static constexpr char kind[] = "routing_UI_cache_prepare";
    if (!needMixerLevel(f)) return;
    Request q;
    static RouteOwners tracks; rc::resetInPlace(tracks);
    if (!routeScope(wire, q) || !tracks.parse(wire, q, false)) return mrefuse(f, "invalid_mixer_routing_destination_request");
    if (!enter(f, q, {"routing_destination_session_changed", "routing_destination_active_project_changed",
                      "finish_pending_receipts_before_UI_cache_prepare", "routing_destination_history_busy"})) return;
    Menu before, fresh, after;
    if (const char* why = guardedMenu(q, before)) return refuseWhy(f, "routing_destination_channel_unavailable", why);
    FILE* j = journalOpen(f, "prepare_journal_unavailable_no_call");
    if (!j) return;
    fprintf(j, "{\"request\":%llu,\"kind\":\"%s\",\"host\":\"cubase16\",\"phase\":\"before\",\"binding_diagnostic\":\"%llx\",\"native_current_id\":%d,\"key\":\"%s\"}\n",
            id, kind, static_cast<unsigned long long>(before.binding), before.current, parameterKey(q).c_str());
    if (!journalCommit(j)) { fclose(j); ++ms.journalFailures; return mrefuse(f, "prepare_write_ahead_not_durable_no_call"); }
    wCall = Call{};
    Prepared p; Menu post;
    const bool occupied = q.route=="send" && before.current!=0;
    auto body = [&] {
        NativeRegionCacheScope regions;
#ifdef HOST16_READ_CHAIN_TEST_STEP
        HOST16_READ_CHAIN_TEST_STEP("mixer_write_before_calls");
#endif
        auto held = [&] { return !mx::mismatch && mayCall(q, RouteContext310::Before) && !menuTwice(q, fresh) && !mx::mismatch && fresh == before; };
        auto gate = [&](const Menu& m) -> uintptr_t {
            const uintptr_t target = slotTarget(m.binding,"rt.prepare",true);
            if (target && slotTarget(m.binding,"rt.setInt.primary",false) && ownerGated(m)) return target;
            wCall.gate = true; return 0;
        };
        auto call = [&](uintptr_t target, const Menu& m) {
            wCall.called = true;
            reinterpret_cast<void (*)(void*)>(callAddress(target))(reinterpret_cast<void*>(m.binding)); ++wCall.calls; mcall();
        };
        if (occupied) {
            // Retain the target's own menu and CAS even if it cannot be refreshed.
            unsigned skip = 0;
            while (p.count < 2) {
                Request witness;
                Menu freeMenu, pre;
                if (!vacantSend(q,before,skip,witness,freeMenu)) {
                    if (!held()) { wCall.stale = true; return; }
                    if (!skip) p.deferred = "no_free_send_for_safe_refresh";
                    return;
                }
                fprintf(j,"{\"request\":%llu,\"kind\":\"%s\",\"phase\":\"free_send_witness\",\"serial\":%u,\"slot\":%u,\"native_current_id\":0}\n",
                        id,kind,witness.serial,witness.slot);
                if (!journalCommit(j)) { ++ms.journalFailures; p.error = "send_witness_journal_failed"; return; }
                if (!held() || menuTwice(witness,pre) || mx::mismatch || !(pre==freeMenu)) { wCall.stale = true; return; }
                // Both gates precede the first call. Check the target again at its commit.
                if (!gate(before)) return;
                const uintptr_t where = gate(pre);
                if (!where) return;
                auto& row = p.probes[p.count++];
                row.serial = witness.serial; row.slot = witness.slot;
                call(where,pre);
                if (menuTwice(witness,post) || mx::mismatch || !(row.stable =
                    post.ch==pre.ch && post.holder==pre.holder && post.binding==pre.binding &&
                    post.owner==pre.owner && post.roleMatched() && post.current==0 && post.mixer==pre.mixer &&
                    post.noBusKnown && post.noBus && post.chVt==pre.chVt && post.sends==pre.sends)) {
                    p.error = "free_send_context_changed_inspect_no_retry"; return;
                }
                row.complete = post.complete() && selectableId(post,0);
                if (!row.complete) { p.deferred = "free_send_menu_incomplete"; return; }
                row.hits = 0;
                for (const auto& option : post.rows) if (selectable(post,option) && option.id==before.current) ++row.hits;
                if (row.hits > 1) { p.deferred = "original_destination_ambiguous"; return; }
                if (row.hits == 1) { p.deferred = nullptr; break; }
                if (witness.serial==q.serial) { p.choiceFilter = &post; p.deferred = "original_destination_not_offered"; return; }
                // This peer may itself be the old destination. Test one other peer at most.
                p.deferred = "unconfirmed_on_peer_send"; skip = witness.serial;
            }
            if (p.deferred) return;
        }
        if (!held()) { wCall.stale = true; return; }
        const uintptr_t target = gate(before);
        if (!target) return;
        p.called = true;
        call(target,before);
    };
    if (!H16_GUARD(body, "host16_routing_prepare_call"))
        return callFault(f,j,kind,id,p.called ? "\"menu_preparation_called\":true,\"routing_setter_called\":false" :
                       p.count ? "\"send_witness_called\":true,\"menu_preparation_called\":false,\"routing_setter_called\":false" :
                                 "\"menu_preparation_called\":false,\"routing_setter_called\":false");
    if (mx::mismatch) { latch("mixer_write", mx::mismatchWhy ? mx::mismatchWhy : "mixer_read_identity_mismatch"); mdrop("mixer_identity_mismatch"); }
    if (!wCall.called && (!p.deferred || wCall.stale || wCall.gate || p.error))
        return notCalled(f,j,kind,id,p.error ? p.error : "prepare_context_or_known_MIDI_precommit_changed_no_call");
    if (wCall.gate) { latch("mixer_write", "mixer_write_call_gate_refused"); mdrop("mixer_write_gate_refused"); }
    if (wCall.called) ++ms.writes;
    p.hostCalls = wCall.calls;
    const char* unread = guardedMenu(q, after);
    const bool sameContext310 = contextHeld(q, RouteContext310::Before);
    p.historySame = sameContext310 && wH1.top.entry == wH0.top.entry;
    p.idBefore = before.current;
    // Report the already-read route and project witnesses for transaction.menu_only (same contract as 15).
    // A fresh menu can have different choices. The source, binding, and its current route must still match.
    p.ownerSame = sameContext310 && !unread && sameBinding310(before, after) && after.current == before.current;
    p.verified = p.ownerSame && !p.error && !wCall.stale && !wCall.gate;
    if (!p.verified && !p.error)
        p.error = unread ? unread : wCall.gate ? "mixer_write_call_gate_refused" : "prepare_current_route_or_context_changed_inspect_no_retry";
    if (p.verified && wCall.called) ++ms.verified;
    fprintf(j, "{\"request\":%llu,\"kind\":\"%s\",\"phase\":\"complete\",\"prepare_called\":%s,\"current_route_and_context_unchanged\":%s,\"witness_count\":%u}\n",
            id,kind,jb(p.called),jb(p.verified),p.count);
    journalCommit(j); fclose(j); muse();
    if (!unread) return emitMenu(f, q, after, &p);
    fprintf(f,"\"ok\":false,\"read_only\":false,\"menu_preparation_called\":%s,\"send_witness_called\":%s,\"routing_setter_called\":false,\"result_unknown\":true,\"preparation_error\":",jb(p.called),jb(p.count!=0)); js(f, unread);
    fputs(",\"error\":", f); js(f, unread); fprintf(f, ",\"host_calls_this_request\":%u,", wCall.calls); emitLevel(f); fputc('}', f);
}

// Part of inspect_mixer_write_targets: the routing rows against the image, no call. They approve nothing.
static void reportRouting(FILE* f) {
    bool all = true, comma = false;
    auto row = [&](const char* id, bool good, const char* why) {
        all = all && good; fputs(comma ? ",{\"id\":" : "{\"id\":", f); comma = true; js(f, id); fprintf(f, ",\"matches\":%s,\"why\":", jb(good)); js(f, why); fputc('}', f);
    };
    fputs(",\"routing_targets\":[", f);
    for (const auto& e : rp::kSlots) {
        cg::GateResult g;
        auto body = [&] { NativeRegionCacheScope regions; g = cg::check(state.report.image, state.base, 0, &e, e.role == calls::Role::Call, Reader{}, state.base + e.vtableRva); };
        if (!state.report.passed || !H16_GUARD(body, "host16_routing_report")) { g.ok = false; g.why = "read_chain_self_check_or_guard_failed"; }
        row(e.id, g.ok, g.why);
    }
    fprintf(f, "],\"routing_targets_match\":%s,\"routing_assignment_open\":%s,\"routing_prepare_open\":%s", jb(all), jb(routingOpen(true)), jb(routingOpen(false)));
}
static bool routingDispatch(FILE* f, const char* op, size_t n, unsigned long long& serial) {
    const Text key(op, n), args(op + n);
    const bool assigns = key == "assign_mixer_routing_destination";
    if (!assigns && key != "prepare_mixer_routing_destinations") return false;
    if (!routingOpen(assigns)) return false;   // closed: the operation answers with its row of kOpsRefused as before
    assigns ? assign(f, args, ++serial) : prepare(f, args, ++serial);
    return true;
}
} // namespace p4
