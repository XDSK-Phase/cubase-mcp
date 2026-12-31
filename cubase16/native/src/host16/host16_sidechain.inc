// R20-H §2. The insert's activation binding and the engine switch are different
// observations. Never retain a COM instance or manufacture a 15 receiver lease.
namespace p4 {
struct Side {
    uintptr_t channel = 0, slot = 0, node = 0, wrapper = 0, controller = 0, effect = 0;
    unsigned slots = 0;
    int32_t count = 0;
    bool enabled = false, processing = false;
    bool operator==(const Side& b) const {
        return channel == b.channel && slot == b.slot && node == b.node && wrapper == b.wrapper && controller == b.controller &&
               effect == b.effect && slots == b.slots && count == b.count && enabled == b.enabled && processing == b.processing;
    }
};
static const char* readSide(const Request& q, uintptr_t instance, uintptr_t controller, Side& s) {
    if (const char* e = getChannel(q.serial, s.channel)) return e;
    Target t; t.channel = s.channel;
    s.slot = insertSlotOf(t, static_cast<int>(q.slot)); s.slots = t.liveSlots;
    if (!s.slot) {
        if (t.mismatch) mx::setMismatch(t.why);
        return t.why ? t.why : "insert_slot_unavailable";
    }
    uint32_t mode = 0, category = 0;
    if (!rdv(s.slot + mf::kSlotMode, mode) || !rdv(s.slot + ::host16_slot_kind::kCategoryInSlot, category)) return "insert_slot_unreadable";
    if (::host16_slot_kind::strip(mode, category)) return "sidechain_requires_a_regular_insert";
    if (!rdv(s.slot + mf::kSlotEffect, s.node) || !s.node) return "insert_slot_empty";
    if (instance && instance != s.node) return "insert_slot_instance_changed";
    const auto children = mx::kids(s.slot);
    if (!children.ok || children.count != 1 || mx::childAt(children, 0) != s.node ||
        !vtIs(s.node, mf::kInternalEffectVt0) || mx::classOf(s.node) < 0) return "insert_effect_identity_unverified";
    if (controller) {
        if (!vtIs(s.node + mf::kNodeAccess, mf::kAccessVt) || !rdv(s.node + mf::kNodeAccess + mf::kAccessWrapper, s.wrapper) ||
            !vtIs(s.wrapper, mf::kWrapperVt) || !rdv(s.wrapper + mf::kWrapperController, s.controller) ||
            s.controller != controller || !object(s.controller)) return "insert_controller_identity_changed";
    }
    const uintptr_t value = s.node + 0x8f0;
    uint32_t tag = 0, flags = 0, engine = 0; uintptr_t owner = 0;
    if (!vtIs(value, 0x4825c90) || !vtIs(value + mf::kIface, 0x4825ec8) ||
        !slotIs(0x4825c90, 28, 0x3a916e0) || !slotIs(0x4825ec8, 6, 0x2b2e240) ||
        !rdv(value + mf::kTag, tag) || tag != 0x100b || !rdv(value + mf::kOwner, owner) || owner != s.node ||
        !rdv(value + mf::kFlags, flags)) return "sidechain_activation_binding_unverified";
    if (!slotIs(mf::kInternalEffectVt0, 151, 0x2068d70) || !rdv(s.node + 0x5b8, s.effect) ||
        !vtIs(s.effect, 0x4593660) || !slotIs(0x4593660, 35, 0x2d4da70) || !slotIs(0x4593660, 36, 0x2d4e380) ||
        !rdv(s.effect + 0x158, s.count) || s.count < 0 || s.count > 32 || !rdv(s.effect + 0x210, engine))
        return "sidechain_effect_or_bus_count_unverified";
    s.enabled = (flags & 0x100u) != 0;
    s.processing = (engine & 8u) != 0;
    return nullptr;
}
static void sidechain(FILE* f, const char* op, Text wire) {
    Request q; uintptr_t instance = 0, controller = 0;
    if (!scope(wire, q) || !channel(wire, q) || !take(wire, ":slot=") || !digits(wire, q.slot, 10, true) ||
        q.slot > 0x7fffffffU || (!wire.empty() && (!take(wire, ":expected_instance=") || !digits(wire, instance, 16) ||
        !take(wire, ":expected_controller=") || !digits(wire, controller, 16))) || !wire.empty())
        return refusal(f, "explicit_sidechain_read_scope_required_expected_pid_root_track_id_insert_slot_no_lease");
    Side a, b;
    auto read = [&]() -> const char* {
        if (const char* e = readSide(q, instance, controller, a)) return e;
        if (const char* e = readSide(q, instance, controller, b)) return e;
        return a == b ? nullptr : "sidechain_state_changed_during_read";
    };
    if (!observe(f, q, read)) return;
    header(f, q, op);
    fprintf(f, ",\"read_only_project\":true,\"two_snapshots_equal\":true,\"insert_slot\":%u,\"live_insert_slots\":%u,"
        "\"plugin_instance\":\"%llx\",\"processing_effect\":\"%llx\",\"controller_identity\":",
        q.slot, b.slots, static_cast<unsigned long long>(b.node), static_cast<unsigned long long>(b.effect));
    if (controller) fprintf(f, "\"%llx\"", static_cast<unsigned long long>(b.controller)); else fputs("null", f);
    fprintf(f, ",\"parameter_member_id\":4107,\"formal_boolean_interface_verified\":true,\"source\":\"memory_binding_and_engine_flag\","
        "\"enabled\":%s,\"processing_enabled_flag\":%s,\"activation_matches_processing\":%s,"
        "\"sidechain_count\":%d,\"endpoints_complete\":%s,\"endpoints\":%s,\"endpoint_issue\":",
        jb(b.enabled), jb(b.processing), jb(b.enabled == b.processing), b.count, jb(!b.count), b.count ? "null" : "[]");
    // sc.at jumps to a container accessor. The static map does not prove the
    // indexing representation at +0x140. Never treat it as a pointer array.
    js(f, b.count ? "H2_bus_indexing_unconfirmed_no_destination_ID_join" : nullptr);
    fputs(",\"snapshot\":null,\"snapshot_retains_instance_and_controller\":false,\"menu_match\":null,"
          "\"activation_changed\":false,\"send_level_changed\":false,\"SDK_bus_index_join_verified\":false,"
          "\"audible_route_verified\":false,\"assignment_available\":false}", f);
}
} // namespace p4
