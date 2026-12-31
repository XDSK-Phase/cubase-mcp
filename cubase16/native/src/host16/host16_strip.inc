#pragma once
// Channel strip reads of 15 on Cubase 16, included in pl after the selection engine. 15: strip_module_selection_read.inc,
// strip_module_options_operation_candidate.inc, strip_module_options_query_candidate.inc, strip_menu_typed_cid.inc.
//   inspect_strip_module_selection:<epoch>-<serial>:section=Strips:slot=<0..5>
//   inspect_strip_module_options:<epoch>-<serial>:section=Strips:slot=<0..5>:prepare=<0|1>:offset=<n>:limit=<1..8>
// Everything is read from memory. The one host call is the menu fill 15 makes for prepare=1 (slot 70 of the slot's own type value);
// it fills a menu cache and changes no project data, which the two reads around it compare.
namespace strip {
namespace p4 = mw::p4;
namespace sp = host16::strip;
static constexpr const char kSelection[] = "inspect_strip_module_selection", kOptions[] = "inspect_strip_module_options";
static bool owns(lc::Text name) { return name == kSelection || name == kOptions; }
struct Ask { lc::Scope scope; int slot = 0; bool prepare = false; unsigned offset = 0, limit = 8; };
static bool part(lc::Text& text, lc::Text key, unsigned& value) {   // "<key><decimal>" up to the next ':'
    if (!select::take(text, key)) return false;
    const auto end = text.find(':'); const auto word = text.substr(0, end);
    if (!lc::number(word, value)) return false;
    text.remove_prefix(end == lc::Text::npos ? text.size() : end + 1); return true;
}
static bool parse(lc::Text text, bool options, Ask& ask) {
    unsigned slot = 0, prepare = 0;
    if (!select::take(text, ":") || !select::shortTrack(text, ask.scope) || !part(text, "section=Strips:slot=", slot) || slot >= unsigned(::host16_slot_kind::kStripSlots)) return false;
    ask.slot = int(slot); ask.scope.slot = ::host16_slot_kind::kStripBase + ask.slot;
    if (!options) return text.empty();
    if (!part(text, "prepare=", prepare) || prepare > 1 || !part(text, "offset=", ask.offset) || !part(text, "limit=", ask.limit) || !ask.limit || ask.limit > 8) return false;
    ask.prepare = prepare == 1; return text.empty();
}
struct State {   // one slot as it is now
    uintptr_t channel = 0, slot = 0, effect = 0, controller = 0, menu = 0; uint32_t category = 0; int32_t selected = 0, role = 0; unsigned children = 0; bool eq = false, named = false; mx::MixName name;
    bool same(const State& b) const {   /* not the menu: filling it is what prepare=1 does */ return channel == b.channel && slot == b.slot && effect == b.effect && controller == b.controller && category == b.category && selected == b.selected && role == b.role && children == b.children; }
};
static const char* read(const Ask& ask, State& s) {
    s = State{}; const char* why = nullptr;
    s.channel = select::channelOf(ask.scope.serial, why);
    if (!s.channel) return why;
    static mw::Target t; rc::resetInPlace(t); t.channel = s.channel;
    s.slot = mw::insertSlotOf(t, ask.scope.slot);
    if (!s.slot) return t.why ? t.why : "strip_slot_unavailable";
    if (!typedSelector(s.slot)) return "effect_type_abi_unsupported";
    const mx::MixKids k = mx::kids(s.slot); uintptr_t vt = 0, wrapper = 0;
    if (!k.ok) return "strip_module_child_count_invalid";
    s.children = k.count;
    if (!rdv(s.slot + mf::kSlotEffect, s.effect) || !rdv(s.slot + ::host16_slot_kind::kCategoryInSlot, s.category) || !rdv(s.slot + sp::kSelected, s.selected) ||
        !rdv(s.slot + sp::kMenu, s.menu) || !rdv(s.slot + 0x5a8 + 0x68, s.role)) return "strip_slot_unreadable";
    if (s.role != int32_t(s.category)) return "strip_menu_requires_current_stock_strip_binding";
    if (!s.effect) return k.count ? "strip_slot_child_disagrees_with_effect" : nullptr;
    if (k.count != 1 || mx::childAt(k, 0) != s.effect || !rdv(s.effect, vt)) return "strip_slot_child_disagrees_with_effect";
    s.eq = vt == state.base + sp::kEqVt0; s.named = mx::readName(s.effect, s.name);
    if (rdv(s.effect + mf::kNodeAccess + mf::kAccessWrapper, wrapper) && mx::heapObject(wrapper)) rdv(wrapper + mf::kWrapperController, s.controller);
    return nullptr;
}
// The class ID behind a menu id: the descriptor of the category "Audio Module Class" whose index is id - 1 (15 strip_menu_typed_cid.inc).
// The walk of the registry and its checks are those of lc::registry.
// Only the key in the class registry, never a general label decoder. The
// category belongs to this node (not to a menu label or a different CID).
struct ModuleKey {
    bool audio, other;
    const char* evidence;
};
static ModuleKey moduleKey(uintptr_t node) {
    if(!node || node>UINTPTR_MAX-0x40) return {false,false,"strip_descriptor_key_unavailable"};
    const uintptr_t at=node+0x20;
    p4::Label label;
    constexpr char narrow[]="Audio Module Class";
    constexpr char16_t wide[]=u"Audio Module Class";
    if(p4::labelAt(at,label)) return label.text==narrow
        ? ModuleKey{true,false,"registry_fstring_audio_module"}
        : ModuleKey{false,true,"strip_descriptor_not_audio_module"};
    // A map key need not carry the same table as a mixer display value.
    // Accept only the exact fixed-width payload in the already known fields.
    // No virtual call, no alternate offsets and no decoding arbitrary strings.
    uintptr_t table=0, data=0;
    uint32_t header=0;
    if(!p4::object(at) || !rdv(at,table) || !table || (table&7) || !vtableAddressOk(table))
        return {false,false,"strip_descriptor_key_table_unconfirmed"};
    if(table==state.base+mf::kFStringVt)
        return {false,false,"strip_descriptor_fstring_unreadable"};
    if(!rdv(at+8,data) || !rdv(at+16,header) || !data || data>UINTPTR_MAX-sizeof(wide))
        return {false,false,"strip_descriptor_key_payload_unavailable"};
    if((header&0x3fffffffu)!=sizeof(narrow)-1)
        return {false,false,"strip_descriptor_key_length_unconfirmed"};
    const bool utf16=(header&0x40000000u)!=0;
    const size_t bytes=utf16 ? sizeof(wide)-sizeof(wide[0]) : sizeof(narrow)-1;
    const void* expected=utf16 ? static_cast<const void*>(wide) : static_cast<const void*>(narrow);
    for(unsigned pass=0;pass<2;++pass) {
        unsigned char copy[sizeof(wide)]{};
        uintptr_t typeAgain=0, ptrAgain=0;
        uint32_t headAgain=0;
        if(!rd(data,copy,bytes) || !rdv(at,typeAgain) || typeAgain!=table ||
           !rdv(at+8,ptrAgain) || ptrAgain!=data || !rdv(at+16,headAgain) || headAgain!=header)
            return {false,false,"strip_descriptor_key_unstable"};
        if(memcmp(copy,expected,bytes)) return {false,false,"strip_descriptor_key_text_unconfirmed"};
    }
    return {true,false,utf16 ? "registry_utf16_audio_module" : "registry_ascii_audio_module"};
}
struct IndexedModule { int32_t first; lc::ClassID second; const char* key; };
struct Find { std::vector<IndexedModule> rows; unsigned unread = 0; const char* why = nullptr; };
static void classes(Find& out) {
    out = Find{}; const Live m; uintptr_t reg = 0, head = 0, at = 0; uint8_t nil = 0;
    if (!m.registry(reg) || !rdv(reg + 0x78, head) || !m.object(head) || !rdv(head + 0x19, nil) || nil != 1 || !rdv(head + 8, at)) { out.why = "native_module_registry_unavailable"; return; }
    std::vector<uintptr_t> stack; unsigned nodes = 0;
    while (at != head || !stack.empty()) {
        while (at != head) {
            if (stack.size() >= 64 || ++nodes > 4096 || !m.object(at) || !rdv(at + 0x19, nil) || nil) { out.why = "native_module_registry_unavailable"; return; }
            stack.push_back(at); if (!rdv(at, at)) { out.why = "native_module_registry_unavailable"; return; }
        }
        const auto node = stack.back(); stack.pop_back(); uintptr_t begin = 0, end = 0;
        if (!rdv(node + 0x38, begin) || !rdv(node + 0x40, end) || end < begin || ((end - begin) & 7) || end - begin > 8ull * 8192) { out.why = "native_module_registry_unavailable"; return; }
        const auto key=moduleKey(node);
        if (!key.other) for (auto p = begin; p < end; p += 8) {
            uintptr_t d = 0; int32_t index = -1; lc::ClassID id;
            if (!rdv(p, d) || !m.descriptor(d) || !rdv(d + 0x12c, index) || !rdv(d + 0x118, id) || !id.present()) { ++out.unread; continue; }
            if(index < 0 || index == INT32_MAX) { ++out.unread; continue; }
            out.rows.push_back({index + 1, id, key.evidence});
        }
        if (!rdv(node + 16, at)) { out.why = "native_module_registry_unavailable"; return; }
    }
    if (out.rows.empty()) out.why = "native_module_registry_unavailable";
    else if (out.unread) out.why = "native_module_registry_has_unread_descriptors";   // the reason when a row is missing; found rows are served
}
static const lc::ClassID* classOf(const Find& all, int32_t id, const char** evidence=nullptr) {
    const lc::ClassID* found = nullptr;
    for (const auto& r : all.rows) if (r.first == id) {
        if (found) {
            if(evidence) *evidence="strip_descriptor_index_conflict";
            return nullptr;
        }
        if(evidence) *evidence=r.key;
        found=&r.second;
    }
    return found;
}
// The strip EQ carries its class ID like every other device (FUID at +460h; c-03, 106-T4-power-slot: 15's EQ class). Same read as
// host16_plugin_slot_identity.inc.
static const char* eqClass(uintptr_t slot, lc::ClassID& out) {
    const auto one = [&](lc::ClassID& id) { uintptr_t e = 0, vt = 0;
        return rdv(slot + mf::kSlotEffect, e) && e && rdv(e, vt) && vt == state.base + sp::kEqVt0 && Live{}.fuid(e) && rdv(e + 0x468, id) && id.present(); };
    lc::ClassID a, b; if (!one(a)) return "plugin_device_fuid_unreadable_or_unqualified";
    if (!one(b) || !(a == b)) return "plugin_class_id_changed_during_read";
    out = a; return nullptr;
}
static const char* eqBinding(uintptr_t channel, uintptr_t slot, uintptr_t node, uintptr_t controller, uintptr_t wrapper, lc::Binding& b) {   // insertBinding for the EQ; the resolver checked its tables
    b = lc::Binding{}; b.channel = channel; b.slot = slot; b.node = node; b.controller = controller; b.controllerWrapper = wrapper; b.strip = b.rolePresent = b.hasControl = true;
    uint32_t flags = 0; b.editRestrictionKnown = pin(slot, facts::InsertRestricted) && rdv(slot + 0x258, flags); b.editRestricted = b.editRestrictionKnown && (flags & 64u);
    if (const char* why = eqClass(slot, b.cid)) return why;
    b.hasCid = true; return b.occupied() ? nullptr : "plugin_identity_incomplete";
}
static bool begin(FILE* f, const Ask& ask) {
    if (const char* why = hostCallRefusal()) { mw::mrefuse(f, why); return false; }
    gateLogReset(); static Registry g;
    if (!guardedRegistry(g)) { if (g.identityMismatch) latch("4_registry", g.error); mw::mrefuse(f, g.error ? g.error : "no_current_project_identity"); return false; }
    if (ask.scope.epoch != mx::epoch) { mw::mrefuse(f, "stale_session_epoch"); return false; }
    if (!g.activeRoot || g.activeRoot != mx::handlesRoot) { mw::mrefuse(f, "strip_channel_unavailable"); return false; }
    return true;
}
template <class F> static const char* guarded(F&& body) {
    const char* why = nullptr;
    auto run = [&] { NativeRegionCacheScope regions; try { why = body(); } catch (const std::bad_alloc&) { why = "read_chain_allocation_failed"; } };
    if (!H16_GUARD(run, "host16_strip_read")) return "read_chain_guarded_read_fault";
    if (mx::mismatch) { latch("strip", mx::mismatchWhy ? mx::mismatchWhy : "mixer_read_identity_mismatch"); return "mixer_read_identity_mismatch"; }
    return why;
}
static void selection(FILE* f, const Ask& ask) {
    static State a, b; static Find all;
    if (const char* why = guarded([&]() -> const char* { if (const char* w = read(ask, a)) return w; classes(all); if (const char* w = read(ask, b)) return w; return a.same(b) ? nullptr : "strip_module_changed_during_read"; }))
        return mw::mrefuse(f, why);
    const auto* id = a.selected > 0 ? classOf(all, a.selected) : nullptr; lc::ClassID device; bool deviceKnown = false;
    if (a.effect) deviceKnown = a.eq ? !eqClass(a.slot, device) : !lc::readCid(Live{}, a.effect, device);
    const bool differs = id && deviceKnown && !(*id == device);   // the loaded device says what is loaded; the menu's list is then not trusted
    if (deviceKnown) id = &device;
    fprintf(f, "\"ok\":true,\"read_only\":true,\"section\":\"Strips\",\"slot\":%d,\"child_count\":%u,\"current_selection_available\":%s,\"effect_type_parameter_found\":true,\"effect_type_abi_supported\":true,\"selected_item_id\":%d,\"category\":%u,\"actual_name\":",
            ask.slot, a.children, jb(id != nullptr), a.selected, a.category);
    js(f, a.effect && a.named ? a.name.text : nullptr); fputs(",\"selected_class_id\":", f); select::uidOrNull(f, id ? *id : lc::ClassID{});
    fputs(",\"class_id_why\":", f); js(f, differs ? "the_module_list_names_another_class" : id || !a.effect ? nullptr : all.why ? all.why : "native_descriptor_index_unavailable");
    fprintf(f, ",\"status\":\"%s\",\"strip_eq\":%s,\"node_identity_token\":\"%llx\",\"controller_identity_token\":\"%llx\",\"active_root\":\"%llx\",\"host_calls_this_request\":0,\"project_touched\":false}",
            a.effect ? "current_selection_read_only_options_pending" : "empty_selection_confirmed_options_pending", jb(a.eq), static_cast<unsigned long long>(a.effect),
            static_cast<unsigned long long>(a.controller), static_cast<unsigned long long>(mx::handlesRoot));
}
static const char* menuOf(const State& s, p4::Menu& m) {
    m = p4::Menu{}; m.current = s.selected; m.menu = s.menu;
    if (!s.menu) return "option_list_not_prepared_not_zero_options";
    uintptr_t parents[p4::kMenuDepth] = {s.menu}; return p4::walk(m, parents, 0, "", true);
}
// Reuse the slot menu already populated by inspect_strip_module_options.
static const char* menuMismatch(const lc::Scope& scope,const lc::Binding& before,const lc::ClassID& cid) {
    Ask q{}; q.scope=scope;
    static p4::Menu m; unsigned found=0;
    const auto* why=guarded([&]() -> const char* {
        State a;
        if(const auto* w=read(q,a)) return w;
        if(a.slot!=before.slot || a.effect!=before.node ||
           (before.occupied() && (a.controller!=before.controller || a.children!=1)) ||
           a.category!=before.category || a.category==4)
            return "strip_slot_changed_before_submit";
        if(const auto* w=menuOf(a,m)) return w;
        if(m.truncated) return "strip_menu_incomplete";
        const auto& page=registryRead.page;
        const uintptr_t typed=page.firstClassNode, dest=page.firstDescriptor;
        lc::ClassID live;
        if(!typed || !dest || page.matches!=1 || page.returned!=1 || !(page.items[0].cid==cid)
           || dest>UINTPTR_MAX-0x130 || !rdv(dest+0x118,live) || !(live==cid))
            return "strip_descriptor_changed";
        const auto key=moduleKey(typed);
        if(!key.audio) return key.evidence;
        int32_t index=-1; uintptr_t begin=0,end=0;
        if(!rdv(dest+0x12c,index) || index<0 || index==INT32_MAX ||
           !rdv(typed+0x38,begin) || !rdv(typed+0x40,end) || !begin || end<=begin ||
           (begin&7) || (end&7) || (end-begin)/8>lc::kMaxDescriptions)
            return "strip_descriptor_index_unreadable";
        for(const auto& row:m.rows) {
            if(row.kind || row.id!=index+1) continue;
            if(!row.accessible) return "strip_menu_item_disabled";
            ++found;
        }
        if(found!=1) return "strip_menu_item_not_unique";
        unsigned hits=0;
        for(auto p=begin;p<end;p+=8) {
            uintptr_t ptr=0; int32_t other=-1;
            if(!rdv(p,ptr) || !ptr || ptr>UINTPTR_MAX-0x130 || !rdv(ptr+0x12c,other))
                return "strip_descriptor_index_unreadable";
            if(other!=index) continue;
            if(ptr!=dest || ++hits>1) return "strip_descriptor_index_conflict";
        }
        if(hits!=1) return "strip_descriptor_changed";
        return nullptr;
    });
    return why ? why : found==1 ? nullptr : "strip_menu_item_not_unique";
}
static void options(FILE* f, const Ask& ask) {
    static State a, b, now; static p4::Menu m; static Find all; const char* menuWhy = nullptr; bool attempted = false;
    if (const char* why = guarded([&]() -> const char* { return read(ask, a); })) return mw::mrefuse(f, why);
    if (ask.prepare && a.category != 4) {   // the EQ slot has one module and no menu (15 query: role != 4)
        const uintptr_t binding = a.slot + 0x5a8; const auto* row = sp::row("st.menu.prepare"); cg::GateResult g; bool still = false;
        if (const char* why = guarded([&]() -> const char* { g = cg::check(state.report.image, state.base, binding, row, true, Reader{}); if (const char* w = read(ask, now)) return w; still = now.same(a); return nullptr; }))
            return mw::mrefuse(f, why);
        if (!g.ok) { latch("strip", g.why ? g.why : "strip_menu_gate_refused"); return mw::mrefuse(f, "strip_menu_prepare_requires_GUI_owned_verified_binding", nullptr, ",\"latched\":false"); }
        if (!still || hostCallRefusal()) return mw::mrefuse(f, "strip_menu_owner_or_binding_changed_before_prepare");
        attempted = true;
        auto call = [&] { ++state.hostCalls; reinterpret_cast<void (*)(void*)>(callAddress(state.base + row->targetRva))(reinterpret_cast<void*>(binding)); };
        if (!H16_GUARD(call, "host16_strip_menu_prepare")) {
            state.hostFault = true; latch("strip", "read_chain_guarded_fault_during_host_call");
            return mw::mrefuse(f, "read_chain_guarded_fault_during_host_call", nullptr, ",\"ui_cache_preparation_attempted\":true,\"latched\":true");
        }
    }
    if (const char* why = guarded([&]() -> const char* { if (const char* w = read(ask, b)) return w; menuWhy = menuOf(b, m); classes(all); return a.same(b) ? nullptr : "strip_menu_query_changed_controlled_project_state"; }))
        return mw::mrefuse(f, why);
    size_t total = 0, shown = 0; for (const auto& r : m.rows) total += r.kind == 0;
    fprintf(f, "\"ok\":%s,\"read_only_project\":true,\"section\":\"Strips\",\"slot\":%d,\"ui_cache_preparation_attempted\":%s,\"controlled_project_state_unchanged\":true,\"current_item_id\":%d,\"slot_role_filter_diagnostic\":%d,"
               "\"cache_available\":%s,\"cache_truncated\":%s,\"current_matched_in_cache\":%s,\"observed_items\":%zu,\"offset\":%u,\"options\":[", jb(!menuWhy), ask.slot, jb(attempted), b.selected, b.role, jb(!menuWhy), jb(m.truncated), jb(m.hits == 1), total, ask.offset);
    size_t i = 0;
    for (const auto& r : m.rows) {
        if (r.kind) continue;                       // submenus and separators are no modules
        if (i++ < ask.offset || shown >= ask.limit) continue;
        const char* proof=nullptr;
        const auto* id = r.id > 0 && !m.truncated ? classOf(all, r.id, &proof) : nullptr;
        fprintf(f, "%s{\"path\":\"%s\",\"item_id\":%d,\"label\":", shown++ ? "," : "", r.path.c_str(), r.id); js(f, r.label.ok ? r.label.text.c_str() : nullptr);
        fprintf(f, ",\"native_flags\":%u,\"class_id\":", r.flags); select::uidOrNull(f, id ? *id : lc::ClassID{});
        if(proof) { fputs(",\"descriptor_key\":", f); js(f,proof); }
        fputc('}', f);
    }
    fprintf(f, "],\"has_more\":%s,\"status\":", jb(size_t(ask.offset) + shown < total)); js(f, menuWhy ? menuWhy : "read_snapshot_only_selectability_unassessed");
    fputs(",\"error\":", f); js(f, menuWhy); fprintf(f, ",\"host_calls_this_request\":%d,\"project_touched\":false}", attempted ? 1 : 0);
}
static void dispatch(FILE* f, lc::Text name, lc::Text tail) {
    Ask ask; const bool menu = name == kOptions;
    if (!parse(tail, menu, ask)) return mw::mrefuse(f, menu ? "invalid_strip_module_options_request" : "invalid_strip_module_selection_request");
    if (begin(f, ask)) menu ? options(f, ask) : selection(f, ask);
}
}  // namespace strip
