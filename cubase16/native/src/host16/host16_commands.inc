// R20-A, §4. Observe registered ordinary commands, never pass user strings to
// the command service. A hit in the registration table, isEnabled and an effect
// are three different facts. No generic execution or query of unknown names.
namespace p7 {
struct Name { const char* category; const char* name; };
static constexpr Name ordinary[] = {
    {"Transport","Stop"}, {"Transport","To Left Locator"}, {"Transport","To Right Locator"},
    {"Transport","Return to Zero"}, {"Transport","Cycle"},
    {"Edit","Undo"}, {"Edit","Redo"},
    {"Zoom","Undo Zoom"}, {"Zoom","Redo Zoom"}, {"Zoom","Zoom In"}, {"Zoom","Zoom Out"},
#define P7_MARKER(i) {"Transport","To Marker " #i}, {"Transport","To Cycle Marker " #i}
    P7_MARKER(1), P7_MARKER(2), P7_MARKER(3), P7_MARKER(4), P7_MARKER(5),
    P7_MARKER(6), P7_MARKER(7), P7_MARKER(8), P7_MARKER(9)
#undef P7_MARKER
};
constexpr size_t kOrdinaryCount = sizeof(ordinary)/sizeof(ordinary[0]);
static constexpr const char* kCategories[] = {"Transport","Edit","Zoom"};
static int nameIndex(Text category, Text name) {
    for (size_t i = 0; i < kOrdinaryCount; ++i)
        if (category == ordinary[i].category && name == ordinary[i].name) return static_cast<int>(i);
    return -1;
}
static int categoryIndex(Text category) {
    for (int i = 0; i < 3; ++i) if (category == kCategories[i]) return i;
    return -1;
}
struct Inventory {
    int categories = 0, scanned = 0, found = 0;
    int positions[3] = {-1,-1,-1};
    int counts[3] = {};
    int names[kOrdinaryCount] = {}; // one-based index into the host category, zero = absent
    bool same(const Inventory& other) const {
        return categories == other.categories && scanned == other.scanned && found == other.found &&
               !memcmp(positions, other.positions, sizeof(positions)) && !memcmp(counts, other.counts, sizeof(counts)) &&
               !memcmp(names, other.names, sizeof(names));
    }
};
struct Catalog {
    Scope q; Cmd manager;
    int filter = -1, which = -1, raw = -1;
    bool query = false, completed = false, checked = false;
    Inventory observed;
};
static bool parseCatalog(Catalog& r, Text args) {
    Text value;
    if (!parseScope(args, r.q)) return false;
    if (!r.query && args.empty()) return true;
    char category[64] = {}, name[96] = {};
    if (!p0_transport::take(args, "category=", value) || !wc::percentDecode(value.data(),value.size(),category,sizeof(category))) return false;
    r.filter = categoryIndex(category);
    if (r.filter < 0) return false;
    if (r.query) {
        if (!p0_transport::take(args,"name=",value) || !wc::percentDecode(value.data(),value.size(),name,sizeof(name))) return false;
        r.which = nameIndex(category, name);
        if (r.which < 0) return false;
    }
    return args.empty();
}
// Only the manager's identity and the established W2 creator proof are shared.
// The dispatch slot is neither needed nor used here. The query slot is checked for state only.
static bool registryManager(Cmd& manager) {
    if (!rdv(state.base + wf::kCommandSingletonRva, manager.primary) || !manager.primary) {
        manager.why = "command_manager_not_created"; return false;
    }
    ObjectCheck check;
    if (!checkObject(check, "command_manager", manager.primary, wf::kCommandPrimaryVtRva, wf::kCommandClass, 0) ||
        !wbodiesOf(2)) { manager.why = "command_manager_identity_unverified"; return false; }
    manager.iface = manager.primary + wf::kCommandIfaceInPrimary;
    manager.why = nullptr;
    return true;
}
static bool sameManager(const Catalog& r) {
    uintptr_t now = 0;
    return rdv(state.base + wf::kCommandSingletonRva, now) && now && now == r.manager.primary &&
        r.manager.iface == now + wf::kCommandIfaceInPrimary &&
        permitted(r.q, r.query ? Access::Query : Access::List, r.manager.iface);
}
static uintptr_t entry(const Catalog& r, const char* id) {
    if (!sameManager(r)) return 0;
    return ftarget(catalogGate, r.manager.iface, id);
}
static bool nameBytes(const char* p, char* out, size_t n) {
    const auto start = reinterpret_cast<uintptr_t>(p);
    if (!p || start > UINTPTR_MAX - n) return false;
    for (size_t j = 0; j < n; ++j) {
        if (!rdv(start+j,out[j])) return false;
        if (!out[j]) return j > 0;
    }
    return false;
}
static const char* scan(const Catalog& r, Inventory& result) {
    // Same four signatures as expanded_operations.inc::listNativeCommands in 15.
    using Count = int32_t (*)(void*);
    using Category = int32_t (*)(void*, int32_t, const char**);
    using Members = int32_t (*)(void*, int32_t);
    using Member = int32_t (*)(void*, int32_t, int32_t, const char**);
    void* self = reinterpret_cast<void*>(r.manager.iface);
    const auto n = entry(r, "p7.cmd.categoryCount");
    if (!n) return "command_registry_category_count_gate_refused";
    wcall();
    result.categories = reinterpret_cast<Count>(callAddress(n))(self);
    if (result.categories < 0 || result.categories > 512) return "command_category_count_out_of_bounds";
    for (int i = 0; i < result.categories; ++i) {
        if (!(i % 32)) if (const char* why = scope(r.q)) return why;
        const auto c = entry(r,"p7.cmd.categoryName");
        if (!c) return "command_registry_category_gate_refused";
        const char* text = nullptr;
        char category[256] = {};
        wcall();
        if (reinterpret_cast<Category>(callAddress(c))(self,i,&text) != 0 || !nameBytes(text,category,sizeof(category)))
            return "native_category_name_unreadable";
        const auto cat = categoryIndex(category);
        if (cat < 0 || (r.filter >= 0 && cat != r.filter)) continue;
        if (result.positions[cat] != -1) return "duplicate_command_category";
        result.positions[cat] = i;
        const auto m = entry(r,"p7.cmd.memberCount");
        if (!m) return "command_registry_member_count_gate_refused";
        wcall();
        const int count = reinterpret_cast<Members>(callAddress(m))(self,i);
        if (count < 0 || count > 10000 || count > 16384 - result.scanned) return "command_member_count_out_of_bounds";
        result.counts[cat] = count;
        result.scanned += count;
        for (int j = 0; j < count; ++j) {
            if (!(j % 32)) if (const char* why = scope(r.q)) return why;
            const auto a = entry(r,"p7.cmd.memberName");
            if (!a) return "command_registry_member_gate_refused";
            const char* command = nullptr;
            char member[512] = {};
            wcall();
            if (reinterpret_cast<Member>(callAddress(a))(self, i, j, &command) != 0 || !nameBytes(command,member,sizeof(member)))
                return "native_member_name_unreadable";
            const int idx = nameIndex(category,member);
            if (idx < 0) continue;
            if (result.names[idx]) return "duplicate_registered_command";
            result.names[idx] = j + 1; ++result.found;
        }
    }
    return sameManager(r) ? nullptr : "command_manager_changed";
}
static const char* inspect(Catalog& r) {
    if (const char* why = bind(r.q, 2)) return why;
    // The names and the enabled answer do not depend on the playhead or the history (15 reads neither): a take or an edit meanwhile is no reason.
    auto stable = [&]() -> const char* {
        if (const char* why = scope(r.q)) return why;
        return sameManager(r) ? nullptr : "command_target_or_project_changed";
    };
    const char* error = nullptr;
    auto work = [&] {
        NativeRegionCacheScope regions;
        if (!registryManager(r.manager)) { error = r.manager.why ? r.manager.why : "command_manager_unavailable"; return; }
        if ((error = approve(r.q, r.query ? Access::Query : Access::List, r.manager.iface))) return;
        if ((error = scan(r, r.observed)) || (error = stable())) return;
        if (r.query && r.observed.names[r.which]) {
            const auto& name = ordinary[r.which];
            const auto method = wtarget(r.manager.iface, "w.cmd.isEnabled");
            if (!method || !sameManager(r)) { error = "command_state_query_gate_refused"; return; }
            using Enabled = int32_t (*)(void*,const char*,const char*);
            wcall();
            r.raw = reinterpret_cast<Enabled>(callAddress(method))(reinterpret_cast<void*>(r.manager.iface),name.category,name.name);
            r.checked = true;
            if ((error = stable())) return;
        }
        Inventory second;
        if ((error = scan(r, second)) || (error = stable())) return;
        if (!r.observed.same(second)) { error = "registered_ordinary_commands_changed"; return; }
        r.completed = true;
    };
    if (!H16_GUARD(work, "p7_command_catalog")) { fault("p7_command_catalog"); return "command_catalog_read_fault"; }
    return r.completed ? nullptr : error ? error : "command_catalog_incomplete";
}
static void catalog(FILE* f, const char* args, bool query) {
    Catalog r; r.query = query;
    if (!requireLevel(f, r.q, 2)) return;
    const char* why = parseCatalog(r,args) ? inspect(r) : "ordinary_command_query_name_or_scope_invalid";
    head(f, r.q, query ? "query_command_state":"list_native_commands",why,true,false);
    if (why) return tail(f);
    const auto& inv = r.observed;
    fprintf(f, ",\"observed_twice\":true,\"catalog_scope\":\"ordinary_names_only\",\"live_category_count\":%d,"
               "\"members_inspected\":%d,\"registered_ordinary_count\":%d,\"execution_verified\":false",
            inv.categories,inv.scanned,inv.found);
    if (query) {
        const auto& obj = ordinary[r.which];
        fputs(",\"category\":", f); js(f,obj.category); fputs(",\"command\":",f); js(f,obj.name);
        fprintf(f, ",\"registered\":%s,\"enabled_queried\":%s,\"enabled\":%s,\"raw_tresult\":",
                jb(inv.names[r.which] != 0),jb(r.checked),r.checked && (r.raw == 0 || r.raw == 1) ? jb(r.raw == 0) : "null");
        if (r.checked) fprintf(f,"%d",r.raw); else fputs("null",f);
        fputs(",\"cycle_state_inferred_from_enabled\":false",f);
    } else {
        fputs(",\"categories\":[",f);
        bool comma = false;
        for (int k = 0; k < 3; ++k) {
            if (inv.positions[k] == -1) continue;
            if (comma) fputc(',', f);
            comma = true;
            fprintf(f, "{\"index\":%d,\"name\":",inv.positions[k]); js(f,kCategories[k]);
            fprintf(f, ",\"reported_count\":%d,\"commands\":[",inv.counts[k]);
            bool sub = false;
            for (int j = 1; j <= inv.counts[k]; ++j) for (size_t i = 0; i < kOrdinaryCount; ++i) if (inv.names[i] == j && !strcmp(kCategories[k],ordinary[i].category)) {
                if (sub) fputc(',', f);
                sub = true; js(f,ordinary[i].name);
            }
            fputs("]}",f);
        }
        fputs("]",f);
    }
    tail(f);
}
} // namespace p7

