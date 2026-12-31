// Lane "signal": the side-chain operations of 15 (plugin-sidechain-endpoints.inc, plugin-sidechain-activation.inc), same names, order and members.
// Included inside mw after the P4 modules; everything here runs on the reader of host16_sidechain.inc and the writers of host16_routing_write.inc.
//   * endpoints: count at effect+0x158, bus pointers at [effect+0x148] (15's pinned accessor 0x371eb90: list+8 items, list+0x18 count; the list is
//     effect+0x140), destination id at bus+0x228, accepted only when the bus class has the id getter 0x1919500 in slot 54. Memory only.
//   * a receiver snapshot holds numbers, no reference to a host object. Every use reads the receiver again and compares.
//   * activation = one setBool on the bound value. The host's own notify switches the engine. No gesture, no history entry, no retry: as on 15.
namespace p4 {
namespace sg = host16::signal_profile;
static bool sidechainWriteOpen() {
#ifdef HOST16_SIGNAL_TEST_SIDECHAIN
    return HOST16_SIGNAL_TEST_SIDECHAIN();   // offline harness only
#else
    return sg::kSidechainObserved;
#endif
}
static const calls::CallTarget* signalRow(const char* id) { for (const auto& t : sg::kSlots) if (!strcmp(t.id, id)) return &t; return nullptr; }
static uintptr_t gated(uintptr_t object, const char* id, const calls::CallTarget* e) {
    ++gateLog.checked;
    cg::GateResult g; g.why = "callee_object_not_in_committed_memory";
    if (e && object && objectAddressOk(object)) g = cg::check(state.report.image, state.base, object, e, true, Reader{});
    if (g.ok) return state.base + e->targetRva;
    if (!gateLog.id) { gateLog.id = id; gateLog.why = g.why; gateLog.object = object; if (g.seen.rttiOk) memcpy(gateLog.rtti, g.seen.rtti, sizeof(gateLog.rtti)); }
    return 0;
}
static uintptr_t signalTarget(uintptr_t object, const char* id) { return gated(object, id, signalRow(id)); }
struct SideBus {
    uintptr_t at = 0, vt = 0; int32_t id = 0; bool enabled = false;
    bool operator==(const SideBus& b) const { return at == b.at && vt == b.vt && id == b.id; }   // the enabled bit follows the activation
};
struct Receiver {
    Side side; std::vector<SideBus> buses; const char* issue = nullptr;
    bool operator==(const Receiver& b) const { return side == b.side && buses == b.buses && !issue == !b.issue; }
    bool sameOwner(const Receiver& b) const {   // the insert, not its two switches
        const Side &x = side, &y = b.side;
        return x.channel == y.channel && x.slot == y.slot && x.node == y.node && x.wrapper == y.wrapper && x.controller == y.controller && x.effect == y.effect;
    }
};
static const char* readBuses(const Side& s, std::vector<SideBus>& found) {
    uintptr_t items = 0;
    if (!s.count) return nullptr;
    if (!rdv(s.effect + 0x148, items) || !object(items)) return "sidechain_bus_list_unavailable";
    for (int32_t i = 0; i < s.count; ++i) {
        SideBus b; uint32_t flags = 0;
        if (!rdv(items + 8ull * i, b.at) || !object(b.at) || !rdv(b.at, b.vt) || !vtableAddressOk(b.vt) || !slotIs(b.vt - state.base, 54, 0x1919500) ||
            !rdv(b.at + 0x228, b.id) || !rdv(b.at + 0x22c, flags)) return "sidechain_bus_identity_unverified";
        for (const auto& p : found) if (p.at == b.at || p.id == b.id) return "sidechain_bus_or_destination_id_not_unique";
        b.enabled = (flags & 1u) != 0; found.push_back(b);
    }
    return nullptr;
}
static const char* readReceiver(const Request& q, uintptr_t node, uintptr_t controller, Receiver& r) {
    r = Receiver{};
    if (!controller) {
        Side s; uintptr_t wrapper = 0;
        if (const char* e = readSide(q, node, 0, s)) return e;
        if (!vtIs(s.node + mf::kNodeAccess, mf::kAccessVt) || !rdv(s.node + mf::kNodeAccess + mf::kAccessWrapper, wrapper) || !vtIs(wrapper, mf::kWrapperVt) ||
            !rdv(wrapper + mf::kWrapperController, controller) || !controller) return "sidechain_exact_retained_controller_owner_required";
        node = s.node;
    }
    if (const char* e = readSide(q, node, controller, r.side)) return e;
    r.issue = readBuses(r.side, r.buses);
    if (r.issue) r.buses.clear();
    return nullptr;
}
static const char* receiverTwice(const Request& q, uintptr_t node, uintptr_t controller, Receiver& r) {
    try {
        Receiver again;
        if (const char* e = readReceiver(q, node, controller, r)) return e;
        if (const char* e = readReceiver(q, node, controller, again)) return e;
        return r == again ? nullptr : "sidechain_state_changed_during_read";
    } catch (...) { return "p4_snapshot_allocation_failed"; }
}
static const char* guardedReceiver(const Request& q, uintptr_t node, uintptr_t controller, Receiver& r) {   // write paths; the reads go through observe()
    const char* why = nullptr;
    auto body = [&] { NativeRegionCacheScope regions; mx::resetRequest(); mx::bReset(); why = receiverTwice(q, node, controller, r); };
    if (!H16_GUARD(body, "host16_signal_receiver_read")) why = "read_chain_guarded_read_fault";
    if (mx::mismatch) { latch("mixer_write", mx::mismatchWhy ? mx::mismatchWhy : "mixer_read_identity_mismatch"); mdrop("mixer_identity_mismatch"); }
    return why;
}

// ── receiver snapshots (15: leases, at most 16) ──
struct Lease { uint64_t id = 0; Request q; Receiver r; };
static std::vector<Lease>& leases() { static std::vector<Lease>* p; if (!p) p = new std::vector<Lease>(); return *p; }   // process lifetime, as on 15; made on first use, nothing runs when the DLL loads
static const Lease* leaseAt(uint64_t id) { for (const auto& l : leases()) if (l.id == id) return &l; return nullptr; }
static constexpr char kUnknownLease[] = "sidechain_snapshot_unknown_or_released";
static bool takeLease(Text& wire, uint64_t& id) { return take(wire, ":receiver_snapshot=") && digits(wire, id, 16); }

static void emitBuses(FILE* f, const Receiver& r) {
    fputc('[', f);
    for (size_t i = 0; i < r.buses.size(); ++i)
        fprintf(f, "%s{\"host_sidechain_ordinal\":%zu,\"native_destination_id\":%d,\"native_port\":\"%llx\",\"SDK_audio_bus_index\":null,\"owner_join_is_native\":true,\"bus_enabled\":%s}",
                i ? "," : "", i, r.buses[i].id, static_cast<unsigned long long>(r.buses[i].at), jb(r.buses[i].enabled));
    fputc(']', f);
}
static void endpoints(FILE* f, Text wire, unsigned long long& serial) {
    Request q; uintptr_t instance = 0, controller = 0;
    if (!scope(wire, q) || !channel(wire, q) || !take(wire, ":slot=") || !digits(wire, q.slot, 10, true) || q.slot > 0x7fffffffU ||
        (!wire.empty() && (!take(wire, ":expected_instance=") || !digits(wire, instance, 16) || !take(wire, ":expected_controller=") || !digits(wire, controller, 16))) || !wire.empty())
        return refusal(f, "fresh_explicit_plugin_sidechain_scope_required");
    const bool retain = !instance;   // the 15 wire; the form with an expected instance is a plain read
    Receiver r;
    auto read = [&]() -> const char* { return receiverTwice(q, instance, controller, r); };
    if (!observe(f, q, read)) return;
    const Side& s = r.side; const bool complete = !r.issue; uint64_t id = 0;
    if (retain && complete) {
        try {
            if (leases().size() >= 16) leases().erase(leases().begin());
            Lease l; l.id = id = ++serial; l.q = q; l.q.route = {}; l.r = r; leases().push_back(std::move(l));
        } catch (...) { return refusal(f, "p4_snapshot_allocation_failed"); }
    }
    header(f, q, "inspect_plugin_sidechain_endpoints");
    fprintf(f, ",\"read_only_project\":true,\"two_snapshots_equal\":true,\"two_full_snapshots_equal\":true,\"insert_slot\":%u,\"live_insert_slots\":%u,\"snapshot\":", q.slot, s.slots);
    if (id) fprintf(f, "\"%llx\"", static_cast<unsigned long long>(id)); else fputs("null", f);
    fprintf(f, ",\"snapshot_retains_instance_and_controller\":%s,\"snapshot_kind\":\"identities_read_again_on_every_use\",\"plugin_instance\":\"%llx\",\"controller_identity\":\"%llx\",\"complete_host_owner\":\"%llx\",\"processing_effect\":\"%llx\","
               "\"parameter_member_id\":4107,\"formal_boolean_interface_verified\":true,\"source\":\"memory_binding_and_engine_flag\",\"enabled\":%s,\"processing_enabled_flag\":%s,\"activation_matches_processing\":%s,"
               "\"sidechain_count\":%d,\"endpoints_complete\":%s,\"endpoints\":",
            jb(id != 0), static_cast<unsigned long long>(s.node), static_cast<unsigned long long>(s.controller), static_cast<unsigned long long>(s.node), static_cast<unsigned long long>(s.effect),
            jb(s.enabled), jb(s.processing), jb(s.enabled == s.processing), s.count, jb(complete));
    if (complete) emitBuses(f, r); else fputs("null", f);
    fputs(",\"endpoint_issue\":", f); js(f, r.issue);
    fprintf(f, ",\"menu_match\":null,\"activation_changed\":false,\"send_level_changed\":false,\"SDK_bus_index_join_verified\":false,"
               "\"ownership_basis\":\"plugin_effect_sidechain_bus_list_and_native_ID\",\"audible_route_verified\":false,\"assignment_available\":%s}", jb(sidechainWriteOpen() && complete && s.count));
}
static void emitActivation(FILE* f, const Side& s) {
    fprintf(f, "\"enabled\":%s,\"processing_enabled_flag\":%s,\"parameter_member_id\":4107,\"parameter_identity\":\"%llx\",\"processing_effect\":\"%llx\","
               "\"activation_action_1016_invoked\":false,\"formal_boolean_interface_verified\":true,\"DSP_signal_verified\":false",
            jb(s.enabled), jb(s.processing), static_cast<unsigned long long>(s.node + 0x8f0), static_cast<unsigned long long>(s.effect));
}
static void activationRead(FILE* f, Text wire) {
    uint64_t id = 0;
    if (!takeLease(wire, id) || !wire.empty()) return refusal(f, "explicit_receiver_snapshot_required");
    const Lease* l = leaseAt(id); if (!l) return refusal(f, kUnknownLease);
    Receiver r; const Request q = l->q;
    auto read = [&]() -> const char* {
        if (const char* e = receiverTwice(q, l->r.side.node, l->r.side.controller, r)) return e;
        return r.sameOwner(l->r) ? nullptr : "sidechain_activation_owner_or_bool_state_unqualified";
    };
    if (!observe(f, q, read)) return;
    header(f, q, "inspect_plugin_sidechain_activation");
    fputs(",\"read_only_project\":true,\"two_snapshots_equal\":true,", f); emitActivation(f, r.side); fputc('}', f);
}
static void releaseLease(FILE* f, Text wire) {
    Request q; uint64_t id = 0;
    if (!scope(wire, q) || !take(wire, ":snapshot=") || !digits(wire, id, 16) || !wire.empty() || q.pid != GetCurrentProcessId())
        return refusal(f, "fresh_sidechain_snapshot_release_scope_required");
    const Lease* l = leaseAt(id);
    if (!l || l->q.root != q.root) return refusal(f, "sidechain_snapshot_unknown_or_scope_changed");
    leases().erase(leases().begin() + (l - leases().data()));
    fputs("\"ok\":true,\"snapshot_released\":true,\"project_edit_called\":false,\"host_calls_this_request\":0}", f);
}
// "none", or <channel epoch, hex>-<mutation_request_id> of the load that put the receiver there (15 ownedReceipt, plugin-sidechain-endpoints.inc:24-25).
// On 15 it lets the write pass that load's own open receipt. On 16 a verified load blocks nothing, so it only has to name the right instance.
static bool ownLoad(uint64_t epoch, uint64_t number, const Request& q, uintptr_t node);   // host16_signal_receipt.inc, after lane load
static bool takeReceipt(Text& wire, Text& receipt) {   // any text, as 15 reads it (%63[^:]); whether it fits is asked after the snapshot
    if (!take(wire, ":receiver_owned_load_receipt=")) return false;
    receipt = wire.substr(0, wire.find(':')); wire.remove_prefix(receipt.size());
    return !receipt.empty() && receipt.size() <= 63;
}
static bool receiptFits(Text receipt, const Lease& l) {
    uint64_t epoch = 0, number = 0;
    return receipt == "none" || (digits(receipt, epoch, 16) && take(receipt, "-") && digits(receipt, number, 10) && receipt.empty() && ownLoad(epoch, number, l.q, l.r.side.node));
}

static void setActivation(FILE* f, Text wire, unsigned long long id) {
    static constexpr char kind[] = "plugin_sidechain_formal_boolean_CAS", kContext[] = "sidechain_activation_project_context_or_foreign_pending_no_setter";
    if (!needMixerLevel(f)) return;
    uint64_t key = 0; unsigned expected = 2, target = 2; Text receipt;
    if (!takeLease(wire, key) || !take(wire, ":expected=") || !digits(wire, expected, 10, true) || !take(wire, ":target=") || !digits(wire, target, 10, true) || expected > 1 || target > 1 || !takeReceipt(wire, receipt) || !wire.empty())
        return mrefuse(f, "explicit_receiver_boolean_CAS_and_load_receipt_required");
    const Lease* found = leaseAt(key); if (!found) return mrefuse(f, kUnknownLease);
    if (!receiptFits(receipt, *found)) return mrefuse(f, "sidechain_owned_load_receipt_receiver_mismatch_no_setter");
    const Lease l = *found; const Request& q = l.q;
    if (!enter(f, q, {kContext, kContext, kContext, "sidechain_activation_idle_history_required_no_setter"})) return;
    Receiver before, fresh, after;
    if (const char* why = guardedReceiver(q, l.r.side.node, l.r.side.controller, before)) return refuseWhy(f, "sidechain_activation_CAS_or_owner_changed_no_setter", why);
    if (!before.sameOwner(l.r) || before.side.enabled != (expected != 0))
        return refuseWhy(f, "sidechain_activation_CAS_or_owner_changed_no_setter", before.sameOwner(l.r) ? "enabled" : "owner");
    if (expected == target) {
        const bool agrees = before.side.processing == (target != 0);
        fprintf(f, "\"ok\":%s,\"submitted\":false,\"mutation_submitted\":false,\"setter_called\":false,\"actual_enabled\":%s,", jb(agrees), jb(before.side.enabled)); emitActivation(f, before.side);
        fputs(",\"error\":", f); js(f, agrees ? nullptr : "sidechain_requested_parameter_already_current_but_processing_flag_disagrees_no_setter");
        fputs(",\"host_calls_this_request\":0,", f); emitLevel(f); fputc('}', f); return;
    }
    if (before.issue || before.buses.empty()) return refuseWhy(f, "native_sidechain_ports_required_no_setter", before.issue ? before.issue : "this_plugin_has_no_sidechain_input");
    FILE* j = journalOpen(f, "sidechain_activation_journal_unavailable_no_setter"); if (!j) return;
    fprintf(j, "{\"request\":%llu,\"kind\":\"%s\",\"host\":\"cubase16\",\"phase\":\"before\",\"pid\":%u,\"root\":\"%llx\",\"receiver_snapshot\":\"%llx\",\"owner\":\"%llx\",\"before\":%s,\"target\":%s}\n",
            id, kind, q.pid, static_cast<unsigned long long>(q.root), static_cast<unsigned long long>(key), static_cast<unsigned long long>(before.side.node), jb(before.side.enabled), jb(target != 0));
    if (!journalCommit(j)) { fclose(j); ++ms.journalFailures; return mrefuse(f, "sidechain_activation_journal_not_durable_no_setter"); }
    wCall = Call{};
    const uintptr_t value = before.side.node + 0x8f0, iface = value + mf::kIface;
    auto body = [&] {
        NativeRegionCacheScope regions;
#ifdef HOST16_READ_CHAIN_TEST_STEP
        HOST16_READ_CHAIN_TEST_STEP("mixer_write_before_calls");
#endif
        if (!mayCall(q)) { wCall.stale = true; return; }
        mx::resetRequest(); mx::bReset();
        if (receiverTwice(q, before.side.node, before.side.controller, fresh) || mx::mismatch || !(fresh == before)) { wCall.stale = true; return; }
        const uintptr_t call = signalTarget(iface, "sc.act.set");
        if (!call || !mgateAll(value, "mw.Value@0.") || !mgateAll(before.side.node, "mw.owner.VstCtrlInternalEffect@0.")) { wCall.gate = true; return; }
        mixBefore();
        wCall.called = true; ++ms.setterCalls;
        reinterpret_cast<void (*)(void*, bool)>(callAddress(call))(reinterpret_cast<void*>(iface), target != 0); ++wCall.calls; mcall();
    };
    if (!H16_GUARD(body, "host16_sidechain_activation_call"))
        return callFault(f, j, kind, id, wCall.called ? "\"submitted\":true,\"setter_called\":true,\"mutation_submitted\":true" : "\"submitted\":false,\"setter_called\":false,\"mutation_submitted\":false");
    if (!wCall.called) return notCalled(f, j, kind, id, "sidechain_activation_precommit_changed_no_setter");
    ++ms.writes;
    const bool observed = !guardedReceiver(q, before.side.node, before.side.controller, after) && after.sameOwner(before), same = contextHeld(q);
    const bool stored = observed && after.side.enabled == (target != 0), good = stored && after.side.processing == (target != 0);
    if (good) { ++ms.verified; }
    fprintf(j, "{\"request\":%llu,\"kind\":\"%s\",\"phase\":\"after\",\"observed\":%s,\"actual_enabled\":%s,\"processing_enabled_flag\":%s,\"postconditions_verified\":%s}\n",
            id, kind, jb(observed), observed ? jb(after.side.enabled) : "null", observed ? jb(after.side.processing) : "null", jb(good));
    const bool durable = journalCommit(j); fclose(j); muse();
    // The host may switch its engine after this request (it stops and restarts the plug-in): then the value is stored and the flag follows.
    // The value itself may still be the old one here (c-07: on -> off). The host can store it through its update handler (r20 map, H-routing 2.3), so this reply does not judge: read again.
    fprintf(f, "\"ok\":%s,\"submitted\":true,\"mutation_submitted\":true,\"setter_called\":true,\"setter_calls\":1,\"expected_before\":%s,\"requested\":%s,\"actual_enabled\":%s,\"owner_history_unchanged\":%s,"
               "\"known_MIDI_unchanged\":null,\"known_MIDI_why\":\"%s\",\"after_journal_durable\":%s,\"automatic_retry_or_compensation\":false,\"native_Undo_claimed\":false,\"partial\":%s,\"activation_stored\":%s,\"result_unknown\":%s,",
            jb(good), jb(expected != 0), jb(target != 0), observed ? jb(after.side.enabled) : "null", jb(same), kNoCensus, jb(durable), jb(!good), jb(stored), jb(!observed));
    if (observed) emitActivation(f, after.side); else fputs("\"enabled\":null,\"processing_enabled_flag\":null,\"formal_boolean_interface_verified\":false", f);
    emitMixEffect(f);
    fputs(",\"error\":", f); js(f, good ? nullptr : stored ? "sidechain_activation_stored_processing_flag_not_yet_equal_read_again" : observed ? "sidechain_activation_value_unchanged_when_the_call_returned_read_again" : "sidechain_activation_postconditions_unverified_inspect_no_retry");
    fprintf(f, ",\"may_follow_after_this_reply\":%s,\"read_again_with\":", jb(observed && !good)); if (observed && !good) fprintf(f, "\"inspect_plugin_sidechain_activation:receiver_snapshot=%llx\"", static_cast<unsigned long long>(key)); else fputs("null", f);
    fprintf(f, ",\"host_calls_this_request\":%u,", wCall.calls); emitLevel(f); fputs(",\"project_touched\":true,\"host_verified_on_build\":false}", f);
}
// The sender side is the mixer's own prepare and assign; here the receiver is proven again first, in the same request.
static bool receiverHeld(FILE* f, const Lease& l, const char* changed) {
    Receiver now;
    const char* why = guardedReceiver(l.q, l.r.side.node, l.r.side.controller, now);
    if (!why && now.sameOwner(l.r) && !now.issue && now.buses == l.r.buses) return true;
    refuseWhy(f, changed, why ? why : now.issue ? now.issue : now.sameOwner(l.r) ? "sidechain_inputs" : "owner"); return false;
}
static void prepareSender(FILE* f, Text wire, unsigned long long id) {
    if (!needMixerLevel(f)) return;
    uint64_t key = 0; Request q; Text receipt;
    if (!takeLease(wire, key) || !takeReceipt(wire, receipt) || !take(wire, ":sender=prepare_mixer_routing_destinations")) return mrefuse(f, "explicit_receiver_and_sender_prepare_required");
    const Lease* l = leaseAt(key); if (!l) return mrefuse(f, kUnknownLease);
    Text rest = wire;
    static RouteOwners owner; rc::resetInPlace(owner);
    if (!routeScope(rest, q) || !owner.parse(rest, q, false) || q.route != "send" || q.pid != l->q.pid || q.root != l->q.root) return mrefuse(f, "sidechain_exact_sender_send_scope_required");
    if (!receiptFits(receipt, *l)) return mrefuse(f, "sidechain_receiver_or_load_receipt_changed_no_prepare");
    if (!receiverHeld(f, *l, "sidechain_receiver_or_load_receipt_changed_no_prepare")) return;
    fputs("\"sidechain_owner_guard_verified\":true,", f); prepare(f, wire, id);
}
static void assignSender(FILE* f, Text wire, unsigned long long id, bool restore) {
    if (!needMixerLevel(f)) return;
    uint64_t key = 0; unsigned ordinal = 0; Assign a; Text receipt;
    if (!takeLease(wire, key) || !take(wire, ":receiver_bus=") || !digits(wire, ordinal, 10, true) || !takeReceipt(wire, receipt) || !take(wire, ":sender=assign_mixer_routing_destination"))
        return mrefuse(f, "explicit_retained_sidechain_receiver_required");
    const Lease* l = leaseAt(key); if (!l) return mrefuse(f, kUnknownLease);
    static RouteOwners owner; rc::resetInPlace(owner);
    if (!parseAssign(wire, a, &owner) || a.q.route != "send" || a.q.pid != l->q.pid || a.q.root != l->q.root || ordinal >= l->r.buses.size() ||
        (!restore && (a.target != l->r.buses[ordinal].id || !a.target))) return mrefuse(f, "sidechain_receiver_changed_no_assignment");
    if (!receiverHeld(f, *l, "sidechain_receiver_changed_no_assignment")) return;
    if (!receiptFits(receipt, *l)) return mrefuse(f, "sidechain_owned_load_receipt_receiver_mismatch_no_assignment");
    fprintf(f, "\"sidechain_owner_guard_verified\":true,\"sidechain_receiver_snapshot\":\"%llx\",\"sidechain_ordinal\":%u,\"sidechain_destination_id\":%d,", static_cast<unsigned long long>(key), ordinal, a.target);
    assign(f, wire, id);
}
} // namespace p4
