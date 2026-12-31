// P4. Included inside host16_read_chain::mw. All entry points below are memory reads.
// No prepare, menu predicate, setter, controller acquisition, history command or plug-in call.
namespace p4 {
using Text = std::string_view;
struct Request {
    unsigned pid = 0, serial = 0, slot = 0, offset = 0, limit = 0;
    uintptr_t root = 0, track = 0;
    uint64_t epoch = 0;
    Text route;
    TrackMixScope* source = nullptr;
    TrackMixScope* bus = nullptr;
    unsigned busSerial = 0;
};
static bool take(Text& s, Text p) {
    if (s.size() < p.size() || s.substr(0, p.size()) != p) return false;
    s.remove_prefix(p.size());
    return true;
}
template<class T> static bool digits(Text& s, T& dst, unsigned radix = 10, bool zero = false) {
    const size_t size = s.size();
    const T last = static_cast<T>(-1);
    T v = 0;
    while (!s.empty()) {
        const char c = s[0];
        const unsigned d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? 10 + c - 'a' : 16;
        if (d >= radix) break;
        if (v > (last - d) / radix) return false;
        v = v * radix + d;
        s.remove_prefix(1);
        if (size - s.size() == 1 && !v) break;  // require canonical, unpadded wire values
    }
    if (s.size() == size || (!zero && !v)) return false;
    dst = v;
    return true;
}
static bool scope(Text& s, Request& q, bool active = false) {
    return take(s, ":expected_pid=") && digits(s, q.pid) &&
        take(s, active ? ":expected_active_root=" : ":expected_root=") && digits(s, q.root, 16);
}
static bool channel(Text& s, Request& q) {
    return take(s, ":track_id=") && digits(s, q.epoch, 16) && take(s, "-") && digits(s, q.serial);
}
static void refusal(FILE* f, const char* why) {
    fputs("\"ok\":false,\"read_only\":true,\"executed\":false,\"error\":", f);
    js(f, why ? why : "p4_snapshot_unavailable");
    fputs(",\"project_touched\":false,\"host_calls_this_request\":0,\"mutation_submitted\":false,\"writes_performed\":0}", f);
}
static void header(FILE* f, const Request& q, const char* op) {
    fprintf(f, "\"ok\":true,\"read_only\":true,\"operation\":\"%s\",\"expected_pid\":%u,\"active_root\":\"%llx\","
               "\"same_project_verified\":true,\"host_calls_this_request\":0,\"project_touched\":false,\"writes_performed\":0,"
               "\"host_verified_on_build\":false,\"observation_only\":true", op, q.pid, static_cast<unsigned long long>(q.root));
    if (q.serial) fprintf(f, ",\"track_id\":\"%llx-%u\"", static_cast<unsigned long long>(q.epoch), q.serial);
}
// All pairs use the same active project, serial epoch and manager selection, checked again
// before returning any rows. No W1 history walk in this level-zero path.
template<class F> static bool observe(FILE* f, const Request& q, F& read) {
    if (q.pid != GetCurrentProcessId() || (q.serial && q.epoch != mx::epoch)) {
        refusal(f, "mixer_field_session_changed"); return false;
    }
    static Registry start, end;
    RegistrySignature sig;
    if (!mx::begin(f, start, sig)) return false;
    if (q.root != start.activeRoot) { refusal(f, "mixer_field_active_project_changed"); return false; }
    if (q.serial && mx::handlesRoot != q.root) { refusal(f, "mixer_handle_project_changed"); return false; }
    const char* error = nullptr;
    auto body = [&] {
        NativeRegionCacheScope regions;
        mx::resetRequest(); mx::bReset();
        try { error = read(); } catch (...) { error = "p4_snapshot_allocation_failed"; }
    };
    const bool guarded = H16_GUARD(body, "host16_p4_read_only");
    if (!mx::finish(f, guarded, error, sig, "project_changed_during_routing_observation")) return false;
    if (!guardedRegistry(end) || end.activeObject != start.activeObject || end.activeRoot != q.root ||
        end.manager != start.manager || end.count != start.count || (q.serial && (q.epoch != mx::epoch || mx::handlesRoot != q.root))) {
        if (end.identityMismatch) latch("4_registry", end.error);
        refusal(f, "project_changed_during_routing_observation"); return false;
    }
    for (int i = 0; i < start.count; ++i) if (start.projects[i].root != end.projects[i].root ||
        start.projects[i].object != end.projects[i].object || start.projects[i].node != end.projects[i].node) {
        refusal(f, "project_list_changed_during_routing_observation"); return false;
    }
    return true;
}
static bool object(uintptr_t a) { return a && !(a & 7u) && a < UINTPTR_MAX - 0x10000 && objectAddressOk(a); }
static bool vtIs(uintptr_t a, uintptr_t rva) {
    uintptr_t vt = 0;
    return object(a) && rdv(a, vt) && vt == state.base + rva;
}
static bool slotIs(uintptr_t table, unsigned slot, uintptr_t target) {
    uintptr_t got = 0;
    return rdv(state.base + table + 8ull * slot, got) && got == state.base + target;
}
static const char* mixerRoot(mx::MixRoot& root) {
    if (!mx::pinsOk()) { mx::setMismatch(mx::pinFailure); return mx::pinFailure; }
    mx::findRoot(root);
    if (root.error) return root.error;
    return root.channelsMatches == 1 ? nullptr : "ambiguous_mixer_channels_container";
}
static const char* inMixer(const mx::MixRoot& root, unsigned serial, uintptr_t& ch) {
    unsigned hits = 0; ch = 0; uintptr_t vt = 0;
    for (unsigned i = 0; i < mx::handleCount; ++i) if (mx::handles[i].serial == serial) {
        ch = mx::handles[i].primary; vt = mx::handles[i].vt0; ++hits;
    }
    if (hits != 1 || !object(ch)) return "mixer_field_project_or_channel_unavailable";
    hits = 0;
    for (unsigned i = 0; i < root.ch.count; ++i) if (mx::childAt(root.ch, i) == ch) ++hits;
    unsigned char dying = 0;
    uintptr_t now = 0;
    if (hits != 1 || !rdv(ch, now) || now != vt || mx::classOf(ch) < 0 || channelClassOf(ch) < 0 ||
        !rdv(ch + mf::kChannelDying, dying) || (dying & mf::kChannelDyingBit)) return "mixer_field_project_or_channel_unavailable";
    return nullptr;
}
static const char* getChannel(unsigned serial, uintptr_t& ch, uintptr_t* mixer = nullptr,
                              const Request* scopeCheck = nullptr) {
    static mx::MixRoot root;
    if (const char* e = mixerRoot(root)) return e;
    if (mixer) *mixer = root.mixer;
    if (const char* e = inMixer(root, serial, ch)) return e;
    if (!scopeCheck) return nullptr;
    const auto& q = *scopeCheck;
    if (q.source && (!q.source->agrees(q.root,root,ch) || mx::mismatch)) return "routing_source_track_changed";
    if (q.bus) {
        uintptr_t other=0;
        if (inMixer(root,q.busSerial,other) || other==ch || !q.bus->agrees(q.root,root,other) || mx::mismatch)
            return "routing_bus_track_changed";
    }
    return nullptr;
}
struct Hash {
    uint64_t h = 14695981039346656037ull;
    void bytes(const void* p, size_t len) {
        const auto* b = static_cast<const unsigned char*>(p);
        for (size_t i = 0; i < len; ++i) { h ^= b[i]; h *= 1099511628211ull; }
    }
    template<class T> void add(const T& v) { bytes(&v, sizeof(v)); }
    void str(const std::string& s) { add(s.size()); bytes(s.data(), s.size()); }
};
static void jsonName(FILE* f, const std::string& s, bool known) { js(f, known ? s.c_str() : nullptr); }
// Match the 15 MIDI-port reader: UTF-16 or exact ASCII. Never guess a narrow code page.
struct Label {
    std::string text;
    std::string raw;
    bool ok = false, stored = false;
    uint32_t header = 0;
    bool operator==(const Label& b) const { return ok == b.ok && stored == b.stored && header == b.header && raw == b.raw && text == b.text; }
};
static bool labelAt(uintptr_t at, Label& destData) {
    uintptr_t data = 0, check = 0;
    uint32_t header = 0;
    if (!vtIs(at, mf::kFStringVt) || !rdv(at + 8, data) || !rdv(at + 16, destData.header)) return false;
    const bool wide = (destData.header & 0x40000000u) != 0;
    const uint32_t n = destData.header & 0x3fffffffu;
    if (n > 512 || (n && (!data || data > UINTPTR_MAX - 1024))) return false;
    std::string raw(n * (wide ? 2u : 1u), '\0');
    if (n && !rd(data, raw.data(), raw.size())) return false;
    if (!vtIs(at, mf::kFStringVt) || !rdv(at + 8, check) || data != check || !rdv(at + 16, header) || header != destData.header) return false;
    destData.raw = std::move(raw); destData.stored = true;
    if (!wide) {
        for (const unsigned char c : destData.raw) if (!c || c > 127) return false;
        destData.text = destData.raw;
    } else if (n) {
        // Use a real aligned UTF-16 allocation. Embedded NULs cannot be passed to js.
        std::wstring w(n, L'\0');
        memcpy(w.data(), destData.raw.data(), destData.raw.size());
        if (w.find(L'\0') != std::wstring::npos) return false;
        destData.text.resize(n * 3u);
        const int bytes = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, w.data(), static_cast<int>(n),
            destData.text.data(), static_cast<int>(destData.text.size()), nullptr, nullptr);
        if (bytes <= 0) { destData.text.clear(); return false; }
        destData.text.resize(static_cast<size_t>(bytes));
    }
    destData.ok = true;
    return true;
}
} // namespace p4
