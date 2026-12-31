// H1: inspect the menu Cubase actually cached, not the mixer channel list.
// A cached enabled item is NOT an authorisation to assign. No predicates are invoked here.
namespace p4 {
// Each has its own switch, closed as the package rules ask of a new operation. Both passed live in W2c (M10, M11) and are reviewed,
// so the integrator may open them. A closed operation answers with its row of
// mp::kOpsRefused. A trial build opens both.
static bool routingOpen(bool assign) {
#ifdef HOST16_MIXER_TEST_ASSIGN
    return assign ? HOST16_MIXER_TEST_ASSIGN() : HOST16_MIXER_TEST_PREPARE();   // offline harness only
#else
    return assign ? host16::mixer_routing_profile::kAssignObserved : host16::mixer_routing_profile::kPrepareObserved;
#endif
}
static bool routingServed(const char* op) {
    return (!strcmp(op, "assign_mixer_routing_destination") && routingOpen(true)) || (!strcmp(op, "prepare_mixer_routing_destinations") && routingOpen(false));
}
constexpr unsigned kRows = 2048, kMenuDepth = 16, kMenuCount = 1024;
struct Item {
    uintptr_t node = 0;
    std::string path;
    Label label;
    int32_t id = 0;
    uint32_t flags = 0;
    unsigned kind = 0;
    bool accessible = false;
    bool operator==(const Item& r) const {
        return node == r.node && path == r.path && label == r.label && id == r.id && flags == r.flags &&
               kind == r.kind && accessible == r.accessible;
    }
};
struct SendControls {
    mx::VRead on, level, pre;
    bool stable = false;
    static bool same(const mx::VRead& a, const mx::VRead& b) {
        return a.roleAbsent == b.roleAbsent && a.rawKnown == b.rawKnown && a.textKnown == b.textKnown &&
               (!a.rawKnown || a.raw == b.raw) && (!a.textKnown || !strcmp(a.text, b.text)) &&
               a.reason == b.reason && a.textReason == b.textReason;
    }
    bool operator==(const SendControls& b) const { return same(on, b.on) && same(level, b.level) && same(pre, b.pre); }
};
struct Menu {
    SendControls controls;
    uintptr_t mixer = 0;
    uintptr_t binding = 0, ch = 0, chVt = 0, holder = 0, owner = 0, menu = 0;
    int32_t current = 0, role = 0, expectedRole = 0;
    uint32_t flags = 0;
    unsigned sends = 0, hits = 0, ticks = 0, marked = 0;
    bool truncated = false, labels = true, noBusKnown = false, noBus = false;
    size_t bytes = 0;
    std::vector<Item> rows;
    bool operator==(const Menu& r) const {
        return mixer == r.mixer && binding == r.binding && ch == r.ch && chVt == r.chVt && holder == r.holder &&
               owner == r.owner && menu == r.menu && current == r.current && role == r.role &&
               flags == r.flags && sends == r.sends && truncated == r.truncated &&
               noBusKnown == r.noBusKnown && noBus == r.noBus && rows == r.rows;
    }
    bool idMatched() const { return hits == 1 && ticks == 1 && marked == 1 && !truncated && (flags & 1u); }
    bool roleMatched() const { return expectedRole && role == expectedRole; }
    bool complete() const { return menu && !rows.empty() && labels && idMatched() && roleMatched(); }
    uint64_t token(const Request& q) const {
        Hash h;
        h.add(q.root); h.add(q.epoch); h.add(q.serial); h.add(q.slot); h.add(ch); h.add(binding); h.add(owner);
        h.add(current); h.add(role); h.add(flags); h.add(sends); h.add(noBusKnown); h.add(noBus);
        for (const auto& row : rows) {
            h.str(row.path); h.add(row.id); h.add(row.kind); h.add(row.flags); h.add(row.label.header);
            h.add(row.label.ok); h.add(row.label.stored); h.str(row.label.raw);
        }
        h.add(truncated); h.add(labels);
        return h.h;
    }
};
static int32_t expectedRole(const Request& q, uintptr_t vt) {
    if (q.route == "send") return 0x2713;
    const bool isOutput = q.route == "output";
    switch (vt - state.base) {
    case 0x4557a90: return isOutput ? 0x2714 : 0x2711;          // Audio
    case 0x42750b8: case 0x42776a0: case 0x4337118:
    case 0x425b7f0: return isOutput ? 0x2715 : 1;               // Synth, instrument, sampler, drum
    case 0x4567ae0: return isOutput ? 0x2718 : 0x11;            // FX
    case 0x4569538: return isOutput ? 0x2717 : 0x0e;            // Group
    case 0x456a500: case 0x4571050: return 1;              // Input / output
    default: return 0;
    }
}
static const char* walk(Menu& m, uintptr_t* parents, unsigned depth, const std::string& prefix, bool enabled) {
    const auto menu = parents[depth];
    for (unsigned i = 0; i < depth; ++i) if (menu == parents[i]) return "routing_menu_cycle";
    uintptr_t coll = 0, vec = 0, items = 0; uint64_t bytes = 0;
    if (!vtIs(menu, mf::kMenuVt0) || !rdv(menu + mf::kMenuColl, coll) || !object(coll) ||
        !rdv(coll + mf::kCollVec, vec) || !object(vec) || !rdv(vec + mf::kVecBytes, bytes)) return "routing_menu_collection_unreadable";
    if ((bytes & 7u) || (bytes >> 3) > kMenuCount) return "routing_menu_item_count_out_of_bounds";
    if (bytes && (!rdv(vec + mf::kVecItems, items) || !object(items))) return "routing_menu_item_array_unreadable";
    for (unsigned i = 0; i < (bytes >> 3); ++i) {
        if (m.rows.size() >= kRows || m.bytes > 65536u) { m.truncated = true; break; }
        uintptr_t node = 0, vt = 0;
        if (!rdv(items + 8ull * i, node) || !object(node) || !rdv(node, vt)) return "routing_menu_item_unreadable";
        if (vt != state.base + mf::kMenuVt0 && vt != state.base + mf::kCommandItemVt0 && vt != state.base + mf::kMenuItemVt0)
            return "routing_menu_item_class_not_profiled";
        Item item;
        item.node = node;
        item.path = prefix + std::to_string(i);
        if (!rdv(node + mf::kItemFlags, item.flags)) return "routing_menu_item_unreadable";
        if (!labelAt(node + mf::kItemTitle, item.label)) m.labels = false;
        m.bytes += item.label.raw.size();
        const bool separator = (item.flags & 0x200u) || item.label.text == "~-~";
        if (vt == state.base + mf::kMenuVt0) item.kind = 1;
        else if (separator) item.kind = 2;
        else if (vt == state.base + mf::kMenuItemVt0) item.kind = 3;
        else if (!rdv(node + mf::kItemTag, item.id)) return "routing_menu_item_unreadable";
        item.accessible = enabled && (item.flags & 1u) && !separator;
        if (!item.kind) {
            if (item.flags & 2u) ++m.marked;
            if (item.id == m.current) { ++m.hits; if (item.flags & 2u) ++m.ticks; }
        }
        m.rows.push_back(item);
        if (item.kind == 1) {
            if (depth + 1 >= kMenuDepth) { m.truncated = true; continue; }
            parents[depth + 1] = node;
            if (const char* why = walk(m, parents, depth + 1, item.path + ".", item.accessible)) return why;
        }
    }
    uint64_t sizeNow = 0; uintptr_t current = 0;
    if (!rdv(vec + mf::kVecBytes, sizeNow) || sizeNow != bytes ||
        (bytes && (!rdv(vec + mf::kVecItems, current) || current != items))) return "routing_menu_collection_changed";
    return nullptr;
}
static const char* readMenu(const Request& q, Menu& m) {
    if (const char* why = getChannel(q.serial, m.ch, &m.mixer, &q)) return why;
    if (!rdv(m.ch, m.chVt)) return "routing_channel_class_unreadable";
    m.holder = m.ch;
    if (q.route == "send") {
        unsigned matches = 0;
        const auto folder = mx::sendsFolder(m.ch, matches);
        if (matches != 1) return matches ? "ambiguous_send_container" : "no_send_container_on_channel_role";
        const auto k = mx::kids(folder);
        if (!k.ok) return k.why ? k.why : "routing_sends_folder_unreadable";
        if (k.count > mx::kMaxSendSlots) return "routing_send_count_out_of_bounds";
        m.sends = k.count;
        if (q.slot >= m.sends) return "send_slot_beyond_live_send_count";
        m.holder = mx::childAt(k, q.slot);
        for (unsigned i = 0; i < k.count; ++i)
            if (i != q.slot && mx::childAt(k, i) == m.holder) return "ambiguous_send_slot_identity";
        if (!vtIs(m.holder, mp::kSendSlotVt0) || mx::classOf(m.holder) < 0) return "send_slot_not_an_ASendSlot";
    }
    m.binding = m.holder + (q.route == "send" ? mf::kBusSend : q.route == "input" ? mf::kBusInput : mf::kBusOutput);
    if (!vtIs(m.binding, mf::kBusVt0) || !vtIs(m.binding + mf::kIface, mf::kBusVt16)) return "routing_binding_class_differs_from_profile";
    if (!rdv(m.binding + mf::kBusCurrent, m.current) || !rdv(m.binding + mf::kBusRole, m.role) ||
        !rdv(m.binding + mf::kBusFlags, m.flags) || !rdv(m.binding + mf::kBusOwner, m.owner) || !rdv(m.binding + mf::kBusMenu, m.menu))
        return "routing_binding_unreadable";
    if (!m.owner || (m.owner != m.ch && m.owner != m.holder)) return "routing_binding_owner_changed";
    if (q.route == "send") {
        // Read the existing profiled cells in this same scope. Do not take three
        // unscoped get calls after the menu, or invent a gain law.
        static mx::MixRoot owner; owner.mixer = m.mixer;
        mx::valuesBeginRequest(); mx::valuesWalkStart(owner, false);
        mx::valuesSendRead(m.holder);
        m.controls.on = mx::vsend[mx::hv::smOn]; m.controls.pre = mx::vsend[mx::hv::smPrePost];
        m.controls.level = mx::vsend[mx::hv::smLevel];
    }
    m.expectedRole = expectedRole(q, m.chVt);
    uint8_t noBus = 0;
    m.noBusKnown = rdv(m.binding + 0xa8, noBus);
    m.noBus = m.noBusKnown && noBus != 0;
    if (!m.menu) return nullptr;  // an unprepared cache does not erase the native destination id
    if (!vtIs(m.menu, mf::kMenuVt0)) return "routing_cached_menu_class_differs_from_profile";
    uintptr_t parents[kMenuDepth] = {m.menu};
    return walk(m, parents, 0, "", true);
}
static void optionPath(FILE* f, const std::string& path) {
    fputc('[', f);
    for (char c : path) fputc(c == '.' ? ',' : c, f);
    fputc(']', f);
}
static void sendCell(FILE* f, const mx::VRead& v, bool level) {
    const bool known = v.rawKnown && !v.roleAbsent && !v.reason && std::isfinite(v.raw);
    fputs("{\"raw\":", f);
    if (known) fprintf(f, "%.9g", v.raw); else fputs("null", f);
    fputs(",\"reason\":", f);
    js(f, v.roleAbsent ? "parameter_not_available" : v.reason ? v.reason : known ? nullptr : "value_unavailable");
    if (level) {
        const bool shown = known && mx::valuesConfirm().sendLevelDisplay && v.textKnown;
        fputs(",\"volume_db_text\":", f); js(f, shown ? v.text : nullptr);
        fputs(",\"volume_db_why\":", f);
        js(f, shown ? nullptr : v.textReason ? v.textReason : "send_level_display_unconfirmed");
    }
    fputc('}', f);
}
// 15 answers prepare_ and inspect_ with one shape; the members below are the ones that differ.
struct SendProbe {
    unsigned serial = 0, slot = 0;
    bool stable = false, complete = false;
    int hits = -1;
};
struct Prepared {
    const char* deferred = nullptr;
    SendProbe probes[2]; unsigned count = 0;
    const Menu* choiceFilter = nullptr;
    bool called = false, verified = false, historySame = false, ownerSame = false; int32_t idBefore = 0; const char* error = nullptr; unsigned long long hostCalls = 0; };
static bool selectable(const Menu& m, const Item& i) { return !i.kind && i.accessible && (m.flags & 1u); }
static bool roleAllowsSet(int32_t role) { return role != 1 && !(role >= 14 && role <= 19); }   // setInt 0x2c23980 ignores the rest
static std::string parameterKey(const Request& q) {
    return q.route == "send" ? "Sends[" + std::to_string(q.slot) + "]:outputBus" : std::string(q.route) + "Bus";
}
static void emitRow(FILE* f, const Request& q, const Menu& m);
static void emitMenu(FILE* f, const Request& q, const Menu& m, const Prepared* p = nullptr) {
    const bool allowed = roleAllowsSet(m.role);
    const char* route = q.route == "input" ? "input" : q.route == "output" ? "output" : "send";
    const unsigned long long token = m.token(q);
    if (!p) header(f, q, "inspect_mixer_routing_destinations");
    else {
        fprintf(f, "\"ok\":%s,\"read_only\":false,\"operation\":\"prepare_mixer_routing_destinations\",\"expected_pid\":%u,\"active_root\":\"%llx\",\"track_id\":\"%llx-%u\","
                   "\"host_calls_this_request\":%llu,\"host_verified_on_build\":false,\"ui_cache_preparation_attempted\":%s,\"controlled_project_state_unchanged\":%s,"
                   "\"known_MIDI_payload_snapshot_unchanged\":null,\"midi_census_performed\":false,"
                   "\"same_route_owner_verified\":%s,\"owner_history_unchanged\":%s,\"current_id_before\":%d,\"prepared_parameter_key\":",
                jb(p->verified), q.pid, static_cast<unsigned long long>(q.root), static_cast<unsigned long long>(q.epoch), q.serial, p->hostCalls,
                jb(p->called), jb(p->verified), jb(p->ownerSame), jb(p->historySame), p->idBefore);
        js(f, parameterKey(q).c_str()); fputs(",\"preparation_error\":", f); js(f, p->error); fputs(",\"error\":", f); js(f, p->error);
    }
    fprintf(f, ",\"route\":\"%s\",\"slot\":%u,\"binding\":\"%llx\",\"vt_ok\":true,\"current_id\":%d,"
        "\"role\":%d,\"role_allows_set\":%s,\"id_mode\":%s,\"owner_matches_channel_or_send\":true,"
        "\"cached_menu_items\":%zu,\"truncated\":%s,\"expected_tree\":\"%016llx\",\"current_in_cache\":%s,\"items\":[",
        route, q.slot, static_cast<unsigned long long>(m.binding), m.current, m.role, jb(allowed), jb(m.flags & 1u),
        m.rows.size(), jb(m.truncated), token, jb(m.idMatched()));
    static const char* const kinds[] = {"item", "submenu", "separator", "label"};
    size_t k = 0;
    for (const auto& i : m.rows) {
        fprintf(f, "%s{\"option_path\":\"%s\",\"kind\":\"%s\",\"id\":", k++ ? "," : "", i.path.c_str(), kinds[i.kind]);
        if (!i.kind) fprintf(f, "%d", i.id); else fputs("null", f);
        fputs(",\"title\":", f); jsonName(f, i.label.text, i.label.ok);
        fprintf(f, ",\"enabled\":%s,\"checked\":%s}", jb(i.flags & 1u), jb(i.flags & 2u));
    }
    fprintf(f, "],\"source\":\"memory_cached_menu\",\"menu_may_be_stale\":%s,\"menu_preparation_called\":%s,"
        "\"UI_cache_preparation_requested\":%s,\"routing_setter_called\":false,\"project_writes\":0,"
        "\"same_project_and_history_verified\":%s,\"two_menu_snapshots_equal\":true,\"typed_provider_found\":false,"
        "\"expected_role\":%d,\"role_matches_class\":%s,\"checked_count\":%u,\"current_tag_hits\":%u,\"no_bus_flag\":%s,"
        "\"live_send_count\":%u,\"cached_options_available\":%s,\"enumeration_complete\":%s,"
        "\"destination_assignment_available\":false,\"parameters\":[",
        jb(!p || !p->verified || !p->called), jb(p && p->called), jb(p != nullptr), jb(p && p->historySame),
        m.expectedRole, jb(m.roleMatched()), m.marked, m.hits, m.noBusKnown ? jb(m.noBus) : "null",
        m.sends, jb(m.menu != 0), jb(m.complete()));
    emitRow(f, q, m);
    fputc(']', f);
    if (q.source) q.source->emit(f, true);
    if (q.route == "send") {
        if (p) {
            fputs(",\"guarded_send_menu_v1\":true,\"refresh_deferred\":", f); js(f,p->deferred);
            fprintf(f,",\"send_witness_called\":%s,\"send_witness_checks\":[",jb(p->count != 0));
            bool stable = true;
            for (unsigned i=0; i<p->count; ++i) {
                const auto& w = p->probes[i]; stable = stable && w.stable;
                fprintf(f,"%s{\"channel_id\":\"%llx-%u\",\"slot\":%u,\"same_channel\":%s,\"stable\":%s,\"complete\":%s,\"original_id_hits\":%d}",
                    i ? "," : "", static_cast<unsigned long long>(q.epoch),w.serial,w.slot,jb(q.serial==w.serial),jb(w.stable),jb(w.complete),w.hits);
            }
            fprintf(f,"],\"send_witness_stable\":%s",jb(stable && p->count));
            if (p->choiceFilter) {
                fputs(",\"witness_selectable_ids\":[",f);
                bool comma = false;
                for (const auto& option : p->choiceFilter->rows) if (selectable(*p->choiceFilter,option)) {
                    fprintf(f,"%s%d",comma?",":"",option.id); comma = true;
                }
                fputc(']',f);
            }
        }
        // The exact ASendSlot@0 of both matching snapshots, not the route binding or channel owner.
        fprintf(f,",\"send_slot_identity_token\":\"%llx\",\"send_binding_owner_is_slot\":%s,\"send_automation_lane_verified\":false",
            static_cast<unsigned long long>(m.holder),jb(m.owner==m.holder));
        fprintf(f, ",\"send_number\":%u,\"send_controls\":{\"two_samples_equal\":%s,\"on\":", q.slot + 1, jb(m.controls.stable));
        sendCell(f, m.controls.on, false);
        fputs(",\"level\":", f); sendCell(f, m.controls.level, true);
        fputs(",\"pre\":", f); sendCell(f, m.controls.pre, false);
        fputc('}', f);
    }
    fputs(",\"set\":", f); js(f, routingOpen(true) ? "assign_mixer_routing_destination" : "routing_set_needs_the_live_role_observation_and_formal_predicate"); fputc(',', f);
    emitLevel(f); fputc('}', f);
}
// One row of "parameters": 15 emits the same row as before / after of an assignment.
static void emitRow(FILE* f, const Request& q, const Menu& m) {
    static const char* const kinds[] = {"item", "submenu", "separator", "label"};
    const char* title = nullptr;
    if (m.idMatched()) for (const auto& i : m.rows) if (!i.kind && i.id == m.current && i.label.ok) title = i.label.text.c_str();
    fprintf(f, "{\"key\":\"%s\",\"key_source\":\"logical_member\",\"status\":\"%s\",\"parameter_available\":true,\"wrapper_vtable_rva\":\"%x\","
        "\"native_parameter_key\":null,\"typed_binding_role_verified\":%s,\"formal_provider_acquired\":false,"
        "\"binding_and_cache_stable\":true,\"native_current_id\":%d,\"current_display\":",
        parameterKey(q).c_str(), !(m.flags & 1u) ? "ordinal_value_adapter_not_verified" : !m.menu ? "option_list_not_prepared_not_zero_options" :
            m.rows.empty() ? "cache_empty_not_complete_enumeration" : "read_snapshot_only_selectability_unassessed", static_cast<unsigned>(mf::kBusVt16), jb(m.roleMatched()), m.current);
    js(f, title);
    fprintf(f, ",\"current_display_source\":%s,\"slot_role_filter_diagnostic\":%d,\"native_ID_mode\":%s,"
        "\"cache_prepared\":%s,\"cache_available\":%s,\"cache_truncated\":%s,\"current_matched_in_cache\":%s,"
        "\"option_tree_token\":\"%016llx\",\"options\":[", title ? "\"unique_checked_cached_tag\"" : "null",
        m.role, jb(m.flags & 1u), jb(m.menu && !m.rows.empty()), jb(m.menu != 0), jb(m.truncated), jb(m.idMatched()), static_cast<unsigned long long>(m.token(q)));
    size_t k = 0;
    for (const auto& i : m.rows) {
        fprintf(f, "%s{\"path\":", k++ ? "," : ""); optionPath(f, i.path);
        fputs(",\"native_id\":", f); if (i.kind == 0) fprintf(f, "%d", i.id); else fputs("null", f);
        fputs(",\"display_name\":", f); jsonName(f, i.label.text, i.label.ok);
        fprintf(f, ",\"raw_flags\":%u,\"has_submenu\":%s,\"submenu_known\":true,\"kind\":\"%s\",\"layout\":null,\"native_menu_item_kind\":%d,"
                   "\"separator\":%s,\"enabled\":%s,\"checked\":%s,\"selectable\":%s,"
                   "\"selectability_source\":\"cached_kind_and_enabled_path\",\"native_menu_predicates_verified\":false,\"assignment_available\":false}",
                i.flags, jb(i.kind == 1), kinds[i.kind], i.kind == 1 ? 1 : i.kind == 2 ? 2 : 0, jb(i.kind == 2), jb(i.flags & 1u), jb(i.flags & 2u),
                jb(selectable(m, i)));   // 15 says true only where the menu predicates were asked; 16 does not ask them
    }
    fputs("],\"destination_kind_layout_selectability_verified\":false}", f);
}
// expected_pid : expected_active_root : track_id : route : slot, the common head of inspect_, prepare_ and assign_.
static bool routeScope(Text& wire, Request& q) {
    if (!scope(wire, q, true) || !channel(wire, q) || !take(wire, ":route=")) return false;
    if (take(wire, "send")) q.route = "send";
    else if (take(wire, "input")) q.route = "input";
    else if (take(wire, "output")) q.route = "output";
    return !q.route.empty() && take(wire, ":slot=") && digits(wire, q.slot, 10, true) &&
        q.slot < mx::kMaxSendSlots && (q.route == "send" || !q.slot);
}
static void routeRead(FILE* f, Text wire) {
    Request q;
    if (!routeScope(wire, q)) return refusal(f, "invalid_mixer_routing_request");
    if (!wire.empty()) return refusal(f, "invalid_mixer_routing_request");
    Menu a, b;
    auto read = [&]() -> const char* {
        if (const char* why = readMenu(q, a)) return why;
        if (const char* why = readMenu(q, b)) return why;
        b.controls.stable = a.controls == b.controls;
        return a == b ? nullptr : "routing_binding_or_options_changed";
    };
    if (observe(f, q, read)) emitMenu(f, q, b);
}
} // namespace p4
static void opRouting(FILE* f, const char* op) {
    p4::routeRead(f, op + sizeof("inspect_mixer_routing_destinations") - 1);
}
