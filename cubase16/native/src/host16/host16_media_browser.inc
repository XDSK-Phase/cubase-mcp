#pragma once
// MediaBay: search text, result rows, the selected file, selection and view (15: media-browser-*-operation.inc), and the commands
// "Open MediaBay" and "Create Track" as a job (15: track-preset-native.inc). Wires and reply members are those of 15.
//
// The host may dispatch messages during an IFPath or view call. Re-read just the
// requested rows/selection, using the same stable path comparisons as 15.
// Refusals and their 15 source: docs/refusals.json.
namespace mb {
namespace hx = host16_media;
namespace sp = ::media_browser_selected_path;
namespace rs = ::media_browser_results;
namespace se = ::media_browser_search;
namespace at = hx::at;
namespace vt = hx::vt;
namespace lf = host16_lifecycle;
namespace hm = host16::mixer;
using Str = audio_event_string::Snapshot;
constexpr const char* const kOps[] = {"inspect_media_browser_search", "inspect_media_browser_results", "inspect_media_browser_selected_path", "inspect_media_browser_interaction", "inspect_track_preset_job",
                                         "set_media_browser_search", "set_media_browser_result_selection", "track_preset_native"};
static bool owns(std::string_view name) { for (const char* k : kOps) if (name == k) return true; return false; }

static unsigned long long hostCalls = 0;
static bool inCall = false;

// Nothing here raises a level. Capture before any query that could re-enter the UI.
struct WriteScope {
    unsigned long long epoch = 0, reads = 0, w1 = 0, m1 = 0;
    static WriteScope capture() { return {state.scopeEpoch, state.drops, wr::ws.w1Drops, mw::ms.m1Drops}; }
    bool current() const {
        return !state.shuttingDown && epoch == state.scopeEpoch && reads == state.drops &&
               w1 == wr::ws.w1Drops && m1 == mw::ms.m1Drops && wr::granted(1) && mw::ms.level >= 1 && mw::ms.grantEpoch == epoch;
    }
};

// ── memory ──
static bool ptr(uintptr_t a, uintptr_t& v) { return a && rdv(a, v); }
static bool is(uintptr_t object, uintptr_t table) { uintptr_t v = 0; return ptr(object, v) && v == state.base + table; }
static Str string(uintptr_t a) {
    Str s; uintptr_t table = 0;
    if (!ptr(a, table) || table != state.base + hm::kFStringVt || !rdv(a + hm::kStrBuffer, s.data) || !rdv(a + hm::kStrFlags, s.flags)) { s.error = "native_String_unavailable"; return s; }
    s.vt = table; s.count = s.flags & hm::kStrLength; s.wide = (s.flags & hm::kStrWide) != 0;
    if (!s.data) s.count = 0;
    if (s.count > 0x8000) { s.error = "native_String_too_long"; return s; }
    s.bytes.resize(static_cast<size_t>(s.count) * (s.wide ? 2 : 1));
    if (!s.bytes.empty() && !rd(s.data, s.bytes.data(), s.bytes.size())) { s.error = "native_String_content_unreadable"; return s; }
    s.complete = true; s.error = nullptr; return s;
}
static bool find(uintptr_t manager, const char* key, bool component, uintptr_t& object) { return se::find(manager, key, component, Reader{}, object); }
static bool array(uintptr_t list, unsigned limit, sp::MediumArray& s, const char*& error) {   // 15 media-browser-selected-path.hpp array()
    s = {};
    if (!ptr(list + at::kArray, s.container) || !is(s.container, vt::kArray)) { error = "native_MediaList_GObjectArray_role_unverified"; return false; }
    if (!rdv(s.container + 0x10, s.capacity) || !rdv(s.container + 0x1c, s.count) || !rdv(s.container + 0x20, s.storage) || s.count < 0 || s.count > s.capacity || (s.count && !s.storage)) {
        error = "native_MediaList_GObjectArray_bounds_unverified"; return false;
    }
    const unsigned wanted = static_cast<unsigned>(s.count) < limit ? static_cast<unsigned>(s.count) : limit;
    for (unsigned k = 0; k < wanted; ++k) {
        uintptr_t object = 0, medium = 0;
        if (!rdv(s.storage + 8ull * k, object) || !object || !rdv(object + at::kMedium, medium) || !medium) { error = "native_MediaList_array_item_Medium_unreadable"; return false; }
        s.objects.push_back(object); s.media.push_back(medium);
    }
    error = nullptr; return true;
}

// ── host calls ──
static uintptr_t callee(hx::Fixed i) {   // 0: the pinned code differs
    const auto& t = hx::kFixed[i]; ++gateLog.checked;
    const auto r = host16::fixed::check(state.base, &t, [](uintptr_t a) { return rc::imageClass(state.report.image, a) == rc::AddressClass::ImageCode; }, Reader{});
    if (!r.ok) { if (!gateLog.id) { gateLog.id = t.id; gateLog.why = r.why; gateLog.object = 0; } return 0; }
    return callAddress(state.base + t.rva);
}
template <class Call> static auto host(Call call) { ++hostCalls; inCall = true; auto r = call(); inCall = false; return r; }
struct Paths {   // the file path of a Medium, held until the reply is written, as 15 does
    std::vector<uintptr_t> held;
    static bool role(uintptr_t iface) { return iface > at::kIface && ((is(iface - at::kIface, vt::kPath) && is(iface, vt::kPathIface)) || (is(iface - at::kIface, vt::kNamedPath) && is(iface, vt::kNamedPathIface))); }
    bool count(uintptr_t path, unsigned slot, hx::Fixed i) {
        uintptr_t table = 0, entry = 0;
        if (!ptr(path, table) || !rdv(table + slot * sizeof(uintptr_t), entry) || entry != state.base + hx::kFixed[i].rva) return false;
        const uintptr_t to = callee(i);
        if (to) host([&] { return reinterpret_cast<uint32_t (*)(void*)>(to)(reinterpret_cast<void*>(path)); });
        return to != 0;
    }
    rs::Path of(uintptr_t medium) {
        rs::Path p; uintptr_t table = 0; const uintptr_t to = callee(hx::PathOf);
        if (!to) { p.error = "MediaBay_call_gate_refused"; return p; }
        if (!ptr(medium, table) || !table) { p.error = "native_result_Medium_interface_unreadable"; return p; }
        p.iface = host([&] { return reinterpret_cast<uintptr_t (*)(void*)>(to)(reinterpret_cast<void*>(medium)); });
        if (p.iface <= at::kIface) { p.error = "Medium_formal_FilePath_unavailable"; return p; }
        const uintptr_t main = p.iface - at::kIface;
        if (!role(p.iface) || !count(main, 1, hx::AddRef)) { p.error = "Medium_FilePath_exact_FPath_or_FNPath_role_unverified"; return p; }
        held.push_back(main);
        p.parts = sp::composePathParts(string(main + at::kLeaf), string(main + at::kParent));
        p.canonical = p.parts.full; p.stable = p.parts.captured; p.ok = p.stable && p.parts.absolute; p.error = p.ok ? nullptr : p.parts.error;
        return p;
    }
    static bool verify(uintptr_t medium, const rs::Path& first) {
        if (!first.parts.captured || !role(first.iface)) return false;
        const uintptr_t to = callee(hx::PathOf);
        if (!to) return false;
        const auto again = host([&] { return reinterpret_cast<uintptr_t (*)(void*)>(to)(reinterpret_cast<void*>(medium)); });
        if (again != first.iface || !role(again)) return false;
        return sameText(first);
    }
    static bool sameText(const rs::Path& first) {
        if (!role(first.iface)) return false;
        const auto main = first.iface - at::kIface;
        return sp::samePathParts(first.parts, sp::composePathParts(string(main + at::kLeaf), string(main + at::kParent)));
    }
    void release() {
        while (!held.empty()) {
            const auto path = held.back();
            held.pop_back(); // a guarded fault on the next release must not release this one twice
            count(path, 2, hx::Release);
        }
    }
};

// ── the MediaBay of a window ──
struct Owner { uintptr_t browser = 0, window = 0; const char* error = nullptr; };
static uintptr_t browserOf(uintptr_t token) {
    const uintptr_t main = is(token, vt::kOwnerIface) && token > at::kIface ? token - at::kIface : token;
    return is(main, vt::kOwner) && is(main + at::kIface, vt::kOwnerIface) ? main : 0;
}
#ifdef HOST16_UI_TEST_WINDOWS   // the shared harness replaces the system function for other scenarios
static DWORD threadOf(HWND h, DWORD* pid) { return harnessUiThread(h, pid); }
#else
static DWORD threadOf(HWND h, DWORD* pid) { return GetWindowThreadProcessId(h, pid); }
#endif
template <class Each> static const char* browsers(Each each) {   // each(browser, window object, HWND) for every MediaBay window of the host
    static lf::Item rows[lf::maxWindows]; wr::pr::life16::Memory m; uintptr_t desktop = 0; int count = 0;
    if (!m.word(state.base + lf::desktopSlot, desktop) || !m.is(desktop, lf::desktopType)) return "native_window_manager_unavailable";
    if (!lf::list(m, desktop + lf::windowsAt, count, rows)) return "native_window_container_invalid";
    for (int i = 0; i < count; ++i) {
        uintptr_t token = 0, st = 0, back = 0;
        if ((rows[i].vt != state.base + vt::kWindow && rows[i].vt != state.base + vt::kDocWindow) || !ptr(rows[i].object + lf::ownerAt, token) || !token) continue;
        const uintptr_t browser = browserOf(token);
        if (!browser || !ptr(rows[i].object + lf::stateAt, st) || !ptr(st, back) || back != rows[i].object) continue;
        const uintptr_t to = callee(hx::WindowHandle);
        if (!to) return "MediaBay_call_gate_refused";
        each(browser, rows[i].object, host([&] { return reinterpret_cast<uintptr_t (*)(void*)>(to)(reinterpret_cast<void*>(rows[i].object)); }));
    }
    return nullptr;
}
static bool linkedWindow(const Owner& o, unsigned pid, uintptr_t hwnd) {
    const HWND h = reinterpret_cast<HWND>(hwnd);
    DWORD process = 0;
    uintptr_t token = 0, st = 0, back = 0;
    return o.browser && o.window && IsWindow(h) && threadOf(h, &process) == GetCurrentThreadId() && process == pid &&
           (is(o.window, vt::kWindow) || is(o.window, vt::kDocWindow)) &&
           ptr(o.window + lf::ownerAt, token) && token && browserOf(token) == o.browser &&
           ptr(o.window + lf::stateAt, st) && ptr(st, back) && back == o.window;
}
static Owner ownerOf(unsigned pid, uintptr_t hwnd) {
    Owner o; const HWND h = reinterpret_cast<HWND>(hwnd); DWORD process = 0;
    if (pid != GetCurrentProcessId() || !IsWindow(h)) { o.error = "fresh_expected_PID_and_existing_HWND_required"; return o; }
    if (threadOf(h, &process) != GetCurrentThreadId() || process != pid) { o.error = "MediaBrowser_HWND_PID_or_thread_mismatch"; return o; }
    unsigned hits = 0;
    o.error = browsers([&](uintptr_t browser, uintptr_t window, uintptr_t its) { if (its == hwnd) { ++hits; o.browser = browser; o.window = window; } });
    if (o.error) { o.browser = o.window = 0; return o; }
    if (hits != 1) { o.browser = o.window = 0; o.error = hits ? "native_MediaBrowser_owner_ambiguous" : "no_direct_exact_native_MediaBrowser_owner_for_HWND"; }
    else if (!linkedWindow(o, pid, hwnd)) { o.browser = o.window = 0; o.error = "MediaBay_window_owner_changed_during_lookup"; }
    return o;
}

static bool sameWindow(const Owner& o, unsigned pid, uintptr_t hwnd) {
    const uintptr_t to = callee(hx::WindowHandle);
    if (!to || !linkedWindow(o, pid, hwnd)) return false;
    const auto actual = host([&] { return reinterpret_cast<uintptr_t (*)(void*)>(to)(reinterpret_cast<void*>(o.window)); });
    return actual == hwnd && linkedWindow(o, pid, hwnd);
}

// ── search ──
struct Hash { uint64_t v = 14695981039346656037ull; void add(const void* p, size_t n) { for (size_t k = 0; k < n; ++k) { v ^= static_cast<const unsigned char*>(p)[k]; v *= 1099511628211ull; } } };
static se::Context searchOf(uintptr_t owner) {   // 15 media-browser-search.hpp capture()
    se::Context s; s.owner = owner; uintptr_t iface = 0;
    auto fail = [&](const char* e) { s.error = e; return s; };
    if (!ptr(owner + at::kFilter, s.filter) || !is(s.filter, vt::kFilter) || !find(owner + at::kParts, "filter", true, iface) || iface != s.filter + at::kIface) return fail("exact_existing_Browser_filter_ownership_required");
    if (!ptr(s.filter + at::kEdit, s.edit) || !s.edit) return fail("existing_filter_edit_context_required_no_factory");
    if (!is(s.edit, vt::kEditMain) && !is(s.edit, vt::kEditDetail) && !is(s.edit, vt::kEditCategory)) return fail("existing_filter_edit_concrete_class_unverified_no_factory");
    if (!find(s.edit + at::kEditParts, "extraMultiAttributeFilter", true, iface) || iface <= at::kIface) return fail("existing_toolbar_extraMultiAttributeFilter_required");
    s.extra = iface - at::kIface;
    if (!is(s.extra, vt::kExtra) || !is(iface, vt::kExtraIface) || !ptr(s.extra + at::kParameter, s.parameter) || !find(s.extra + at::kExtraParams, "searchString", false, iface) || iface != s.parameter ||
        !is(s.parameter, vt::kString) || !is(s.parameter + at::kIface, vt::kStringSet)) return fail("exact_toolbar_searchString_parameter_role_required");
    s.query = string(s.parameter + at::kText);
    if (!sp::decodedTextAvailable(s.query)) return fail("toolbar_query_String_unqualified");
    for (const char* key : {"isBusy", "anyWorkInProgress", "setupInProgress"}) {
        uintptr_t p = 0; uint32_t flags = 0;
        if (!find(owner + at::kBusy, key, false, p) || !is(p, vt::kValue) || !rdv(p + at::kValueFlags, flags)) return fail("native_MediaBay_busy_state_unavailable");
        s.busy = s.busy || (flags >> 8 & 1);
    }
    Hash h; for (uintptr_t x : {s.owner, s.filter, s.edit, s.extra, s.parameter}) h.add(&x, 8);
    const std::string q = se::hex(s.query); h.add(q.data(), q.size());
    s.state = h.v; s.ok = true; s.error = nullptr; return s;
}

// ── results ──
static rs::Snapshot rowsOf(uintptr_t owner, unsigned limit) {   // 15 media-browser-results.hpp collect()
    rs::Snapshot s; s.owner = owner; auto fail = [&](const char* e) { s.error = e; return s; };
    if (!ptr(owner + at::kList, s.controller) || !is(s.controller, vt::kListController)) return fail("exact_Browser_owned_MediaListController_required");
    if (!ptr(s.controller + at::kResults, s.results) || !s.results) return fail("displayed_results_not_present");
    if (!(is(s.results, vt::kResults) && is(s.results + at::kIface, vt::kResultsIface)) && !(is(s.results, vt::kResultsImp) && is(s.results + at::kIface, vt::kResultsImpIface))) return fail("exact_displayed_MediaList_role_unverified");
    s.query = string(s.results + at::kQuery);
    if (!sp::decodedTextAvailable(s.query)) return fail("current_query_String_unqualified");
    sp::MediumArray items; if (!array(s.results, limit, items, s.error)) return s;
    s.container = items.container; s.totalCount = items.count; s.head = items.storage; s.tail = items.storage + (items.count ? static_cast<uintptr_t>(items.count - 1) * 8 : 0);
    for (size_t k = 0; k < items.media.size(); ++k) {
        rs::Row r; r.node = items.storage + 8 * k; r.object = items.objects[k]; r.medium = items.media[k];
        if (!ptr(r.medium, r.mediumVT)) return fail("native_result_Medium_interface_unreadable");
        s.rows.push_back(r);
    }
    s.truncated = static_cast<size_t>(s.totalCount) > s.rows.size(); s.ok = true; s.error = nullptr; return s;
}
// Constant-time check of a single slot. Never call PathOf on a row left over
// from a re-entrant path lookup. No other database or project list is consulted.
static bool rowStill(const rs::Snapshot& a, size_t i) {
    if (!a.ok || i >= a.rows.size()) return false;
    const auto& r = a.rows[i]; uintptr_t v = 0; int count = 0;
    return ptr(a.owner + at::kList, v) && v == a.controller && is(v, vt::kListController) &&
           ptr(a.controller + at::kResults, v) && v == a.results &&
           ptr(a.results + at::kArray, v) && v == a.container && is(v, vt::kArray) &&
           rdv(a.container + 0x1c, count) && count > 0 && i < static_cast<size_t>(count) &&
           ptr(a.container + 0x20, v) && v == a.head && ptr(r.node, v) && v == r.object &&
           ptr(r.object + at::kMedium, v) && v == r.medium && ptr(r.medium, v) && v == r.mediumVT;
}
static bool sameRows(const rs::Snapshot& a, const rs::Snapshot& b) {
    return b.ok && a.owner == b.owner && a.controller == b.controller && a.results == b.results &&
           a.container == b.container && a.head == b.head && a.tail == b.tail && a.totalCount == b.totalCount &&
           a.rows == b.rows && audio_event_string::same(a.query, b.query);
}
static rs::Listing listing(uintptr_t owner, unsigned limit, Paths& paths) {
    rs::Listing out; out.graph = rowsOf(owner, limit);
    if (!out.graph.ok) { out.error = out.graph.error; return out; }
    const auto& a = out.graph;
    out.pathsComplete = true;
    // An unqualified item stays visible. A path that changed while observed is
    // a different matter: do not advertise any entry as an exact path match.
    for (size_t i = 0; i < a.rows.size(); ++i) {
        if (!rowStill(a, i)) { out.error = "MediaBay_displayed_results_or_query_changed_during_URI_read"; return out; }
        out.paths.push_back(paths.of(a.rows[i].medium));
        out.pathsComplete = out.pathsComplete && out.paths.back().ok;
    }
    for (size_t i = 0; i < a.rows.size(); ++i) {
        if (!rowStill(a, i)) { out.error = "MediaBay_displayed_results_or_query_changed_during_URI_read"; return out; }
        const auto& item = out.paths[i];
        if (item.parts.captured && !Paths::verify(a.rows[i].medium, item)) {
            out.error = "MediaBay_result_FilePath_changed_during_listing"; return out;
        }
    }
    for (const auto& item : out.paths) if (item.parts.captured && !Paths::sameText(item)) {
        out.error = "MediaBay_result_FilePath_changed_during_listing"; return out;
    }
    paths.release();
    if (!sameRows(a, rowsOf(owner, limit))) {
        out.error = "MediaBay_displayed_results_or_query_changed_during_URI_read"; return out;
    }
    out.ok = true; out.error = nullptr; return out;
}

// ── selection ──
static bool selectionOf(uintptr_t controller, unsigned limit, uintptr_t& list, sp::MediumArray& items, const char*& error) {
    items = {}; error = nullptr;
    if (!ptr(controller + at::kSelected, list)) { error = "no_selected_medium_list"; return false; }
    if (!list) return true;
    if (!is(list, vt::kSelected) || !is(list + at::kIface, vt::kSelectedIface)) { error = "selected_ListMedium_class_unverified"; return false; }
    return array(list, limit, items, error);
}
static sp::Snapshot selectedObject(uintptr_t owner) {
    sp::Snapshot s; auto& x = s.selection; x.owner = owner; sp::MediumArray items;
    if (!ptr(owner + at::kList, x.list) || !x.list) { s.error = "Browser_MediaList_not_present"; return s; }
    if (!is(x.list, vt::kListController)) { s.error = "owned_MediaList_class_unverified"; return s; }
    if (!selectionOf(x.list, 1, x.selected, items, s.error)) return s;
    if (!x.selected) { s.error = "no_selected_medium_list"; return s; }
    x.container = items.container; x.count = items.count;
    if (x.count != 1) { s.error = x.count ? "exactly_one_selected_medium_required" : "selection_empty"; return s; }
    x.head = x.tail = items.storage; x.nodeObject = items.objects[0]; x.medium = items.media[0];
    if (!ptr(x.medium, x.mediumVT) || !x.mediumVT) { s.error = "single_selected_Medium_interface_unreadable"; return s; }
    s.ok = true; s.error = nullptr; return s;
}
static sp::Snapshot selectedPath(uintptr_t owner, Paths& paths, uintptr_t expected = 0,
                                 const Owner* window = nullptr, unsigned pid = 0, uintptr_t hwnd = 0) {
    auto s = selectedObject(owner);
    if (!s.ok) return s;
    const auto& x = s.selection;
    s.ok = false;
    if (expected && x.medium != expected) { s.error = "track_preset_selected_medium_changed"; return s; }
    const rs::Path p = paths.of(x.medium);
    const auto unchanged = [&]() {
        const auto again = selectedObject(owner);
        return again.ok && x == again.selection;
    };
    if (!unchanged()) { s.error = "selected_Medium_changed_during_FilePath_read"; return s; }
    if (window && (!sameWindow(*window, pid, hwnd) || !unchanged())) {
        s.error = "track_preset_media_browser_or_selection_changed"; return s;
    }
    if (p.parts.captured && !Paths::verify(x.medium, p)) {
        s.error = "selected_Medium_FilePath_attribute_changed"; return s;
    }
    if (!window) paths.release();
    if (window && !linkedWindow(*window, pid, hwnd)) { s.error = "track_preset_media_browser_changed"; return s; }
    if (!unchanged()) { s.error = "selected_Medium_changed_during_FilePath_read"; return s; }
    s.pathInterface = p.iface; s.pathPrimary = p.iface > at::kIface ? p.iface - at::kIface : 0; s.parts = p.parts; s.canonical = p.canonical; s.nativeCache = p.parts.parent;
    s.nativeCacheComplete = p.parts.parent.complete; s.stable = p.stable; s.ok = p.ok; s.error = p.error; return s;
}

// ── interaction ──
struct View { uintptr_t object = 0, table = 0, select = 0, clear = 0; char name[128]{}; };
struct Interaction {   // the members of 15's Context that its reply writes
    bool ok = false, audio = false, playing = false, paused = false; uintptr_t owner = 0, controller = 0, preview = 0, active = 0; View view;
    uint64_t state = 0; int autoplay = -1, transportSync = -1, cycle = -1, resultCount = 0; std::vector<uintptr_t> selected; se::Context search;
    int selectedTotal = 0;
    const char* error = "not_attempted"; const char* viewWhy = nullptr; const char* previewWhy = nullptr;
};
static const char* viewOf(uintptr_t controller, View& v) {   // the existing list view in the controller's own dictionary; nothing is created
    const uintptr_t map = controller + at::kViews; uintptr_t node = 0; int count = 0; unsigned hits = 0;
    if (!is(map, vt::kViews) || !rdv(map + 0x18, count) || count < 1 || count > 512 || !rdv(map + 0x20, node)) return "existing_native_results_UListView_required";
    for (int k = 0; k < count; ++k) {
        uintptr_t next = 0, value = 0; int key = -1;
        if (!node || !rdv(node, next) || !rdv(node + 8, key) || !rdv(node + 0x10, value)) return "existing_native_results_UListView_required";
        if (!key && value) { v.object = value; ++hits; }
        node = next;
    }
    if (node || hits != 1 || !ptr(v.object, v.table) || !vtableAddressOk(v.table) || !rdv(v.table + at::kSelectSlot * 8ull, v.select) || !rdv(v.table + at::kClearSlot * 8ull, v.clear)) return "existing_native_results_UListView_required";
    const auto r = rc::rttiOfVtable(state.report.image, v.table, Reader{});
    if (r.ok) strncpy_s(v.name, r.name, _TRUNCATE);
    return nullptr;
}
static const char* previewOf(Interaction& c) {   // the audition part of 15's capture(); a track preset has none, so it never fails the read
    uintptr_t iface = 0;
    if (!ptr(c.owner + at::kPreview, c.preview) || !is(c.preview, vt::kPreview) || !find(c.owner + at::kParts, "mediaPreview", true, iface) || iface != c.preview + at::kIface || !ptr(c.preview + at::kPreviewActive, c.active)) return "exact_existing_MediaBay_PreviewerContainer_required";
    struct Want { const char* key; int id; int* out; };
    for (const Want& w : {Want{"autoplay", 0x42d2, &c.autoplay}, Want{"transportSync", 0x42d3, &c.transportSync}, Want{"cycle", 0x42cf, &c.cycle}}) {
        uintptr_t value = 0; int id = 0, now = -1;
        if (!find(c.preview + at::kPreviewParams, w.key, false, value) || !is(value, vt::kValue) || !rdv(value + at::kValueId, id) || id != w.id || !rdv(value + at::kValueInt, now)) return "preview_transport_parameter_role_unverified";
        *w.out = now;
    }
    if (c.active && is(c.active, vt::kAudioIface) && is(c.active - 0x28, vt::kAudio)) {
        const uintptr_t playing = callee(hx::Playing), paused = callee(hx::Paused);
        if (!playing || !paused) return "MediaBay_call_gate_refused";
        c.playing = host([&] { return reinterpret_cast<bool (*)(void*)>(playing)(reinterpret_cast<void*>(c.active)); });
        c.paused = host([&] { return reinterpret_cast<bool (*)(void*)>(paused)(reinterpret_cast<void*>(c.active)); });
        c.audio = true;
    }
    return nullptr;
}
static Interaction interactionOf(uintptr_t owner) {   // 15 media-browser-interaction.hpp capture()
    Interaction c; c.owner = owner; auto fail = [&](const char* e) { c.error = e; return c; };
    c.search = searchOf(owner);
    if (!c.search.ok) return fail(c.search.error);
    if (c.search.busy) return fail("MediaBay_search_not_idle_and_parameter_readable");
    const rs::Snapshot rows = rowsOf(owner, 128);
    if (!rows.ok) return fail(rows.error);
    c.controller = rows.controller; c.resultCount = rows.totalCount;
    uintptr_t list = 0; sp::MediumArray items; const char* why = nullptr;
    if (!selectionOf(c.controller, 512, list, items, why)) return fail("MediaBay_current_selection_graph_unqualified");
    c.selected = items.media; c.selectedTotal = items.count; c.viewWhy = viewOf(c.controller, c.view); c.previewWhy = previewOf(c);
    Hash h; for (uintptr_t v : {c.owner, c.controller, c.view.object, c.view.table, c.view.select, c.view.clear, c.preview, c.active, rows.results, rows.container, rows.head, rows.tail}) h.add(&v, 8);
    h.add(&c.search.state, 8); h.add(&rows.totalCount, 4); const std::string q = se::hex(rows.query); h.add(q.data(), q.size());
    for (const auto& r : rows.rows) { h.add(&r.medium, 8); h.add(&r.mediumVT, 8); }
    for (uintptr_t v : c.selected) h.add(&v, 8);
    for (int v : {c.autoplay, c.transportSync, c.cycle, int(c.playing), int(c.paused)}) h.add(&v, 4);
    c.state = h.v; c.ok = true; c.error = nullptr; return c;
}

// ── replies ──
static unsigned long long u(uintptr_t v) { return static_cast<unsigned long long>(v); }
static void head(FILE* f) { fprintf(f, "\"host_calls_this_request\":%llu,\"project_touched\":false,\"gate\":", hostCalls); emitGateLog(f, true); fputc(',', f); }
static void fail(FILE* f, const char* why) { head(f); fputs("\"ok\":false,\"read_only\":true,\"error\":", f); js(f, why); fputc('}', f); }
static void emitSearch(FILE* f, const se::Context& c, const rs::Listing* rows, const char* error, bool attempted = false, bool confirmed = false) {   // 15 mediaBrowserSearchReply()
    head(f);
    fprintf(f, "\"ok\":%s,\"read_only\":%s,\"scope\":\"actual_MediaBay_toolbar_text_search_under_existing_filters\",\"set_attempted\":%s,\"query_parameter_readback_confirmed\":%s,"
               "\"native_idle_and_parameter_readback\":%s,\"search_state\":\"%016llx\",\"browser_owner\":\"%llx\",\"search_owner\":\"%llx\",\"search_parameter\":\"%llx\",\"parameter_notification_contract_verified\":false,\"native_busy\":%s,"
               "\"existing_filter_operator_preserved\":true,\"independent_filter_model_readback\":false,\"actual_filtering_independently_proven\":false,\"legacy_operator_claim_removed\":\"unassessed\",\"existing_attribute_scope\":\"preserved_unassessed\",\"toolbar_query\":",
            jb(!error && c.ok), jb(!attempted), jb(attempted), jb(confirmed), jb(c.ok && !c.busy && rows && rows->ok), static_cast<unsigned long long>(c.state), u(c.owner), u(c.extra), u(c.parameter), jb(c.busy));
    if (c.ok) sp::text(f, c.query); else fputs("null", f);
    fprintf(f, ",\"toolbar_query_utf16le_hex\":\"%s\",\"results_query_semantics\":\"nested current_query is the internal MediaList name-filter string, independent of toolbar_query\",\"displayed_results\":", c.ok ? se::hex(c.query).c_str() : "");
    if (rows) { fputc('{', f); rs::emit(f, *rows); } else fputs("null", f);
    fputs(",\"project_mutated\":false,\"factory_or_clone_called\":false,\"automatic_write_retry_allowed\":false,\"error\":", f); js(f, error); fputc('}', f);
}
static void emitInteraction(FILE* f, const Interaction& c, const char* error, const char* action = "inspect", bool attempted = false, bool confirmed = false) {   // 15 mediaBrowserInteractionReply()
    auto rva = [](uintptr_t a) { return a > state.base ? u(a - state.base) : 0ull; };
    head(f);
    fprintf(f, "\"ok\":%s,\"scope\":\"existing_MediaBay_native_results_selection_and_audio_audition\",\"read_only\":%s,\"action\":\"%s\",\"write_attempted\":%s,\"independent_readback_confirmed\":%s,"
               "\"interaction_state\":\"%016llx\",\"browser_owner\":\"%llx\",\"MediaListController\":\"%llx\",\"results_UListView\":\"%llx\",\"results_view_class\":",
            jb(!error && c.ok), jb(!strcmp(action, "inspect")), action, jb(attempted), jb(confirmed), static_cast<unsigned long long>(c.state), u(c.owner), u(c.controller), u(c.view.object));
    js(f, c.view.name[0] ? c.view.name : nullptr);
    fprintf(f, ",\"results_view_class_rva\":\"0x%llx\",\"results_view_select_rva\":\"0x%llx\",\"results_view_clear_rva\":\"0x%llx\",\"results_view_error\":", rva(c.view.table), rva(c.view.select), rva(c.view.clear)); js(f, c.viewWhy);
    fprintf(f, ",\"audio_previewer_exact\":%s,\"audio_previewer\":\"%llx\",\"preview_error\":", jb(c.audio), u(c.active)); js(f, c.previewWhy);
    fprintf(f, ",\"playing\":%s,\"paused\":%s,\"preview_Medium_matches_single_selection\":null,\"preview_list_count\":null,\"preview_Medium_session_ref\":null,\"preview_selection_join\":\"not_read\",\"autoplay\":%d,\"native_wait_for_project_play\":%d,\"native_cycle\":%d,\"selected_Medium_session_refs\":[",
            c.audio ? jb(c.playing) : "null", c.audio ? jb(c.paused) : "null", c.autoplay, c.transportSync, c.cycle);
    for (size_t k = 0; k < c.selected.size(); ++k) fprintf(f, "%s\"%llx\"", k ? "," : "", u(c.selected[k]));
    fprintf(f, "],\"selected_total\":%d,\"native_result_count\":%d,\"toolbar_query\":", c.selectedTotal, c.resultCount);
    if (c.search.ok) sp::text(f, c.search.query); else fputs("null", f);
    fputs(",\"selection_may_trigger_native_autoplay\":true,\"project_edit_command_sent\":false,\"project_unchanged_independently_verified\":false,\"direct_factory_or_clone_call\":false,\"automatic_write_retry_allowed\":false,\"error\":", f); js(f, error); fputc('}', f);
}

static const char* faulted(Paths& paths) {   // after a guarded fault: the paths taken so far go back, unless the host itself failed
    if (!inCall) {
        auto back = [&] { NativeRegionCacheScope regions; paths.release(); };
        if (H16_GUARD(back, "host16_media_browser_release")) return "read_chain_guarded_read_fault";
        if (!inCall) return "read_chain_guarded_read_fault";
    }
    inCall = false; state.hostFault = true; latch("media_browser", "read_chain_guarded_fault_during_host_call"); wr::wdrop("host_fault");
    return "read_chain_guarded_fault_during_host_call";
}

static void inFlight(FILE* f) {   // 15 track-preset-native.inc:34-39 busyFields()
    const auto& j = hx::presetJob(); head(f);
    fprintf(f, "\"ok\":false,\"busy\":true,\"error\":\"track_preset_job_in_flight\",\"job_id\":%llu,\"state\":\"%s\",\"executed\":false,\"write_attempted\":false,\"mutation_submitted\":false,\"outcome\":\"not_submitted\"}",
            j.id, track_preset_job::name(j.phase));
}
// ── the track preset job (15 track-preset-native.inc emit(), query()) ──
namespace job {
namespace tj = track_preset_job;
static tj::Job& current() { return hx::presetJob(); }
static WriteScope submittedScope{};
static constexpr const char* lostScope = "track_preset_write_scope_changed_before_dispatch";
static void emit(FILE* f, bool read) {
    const auto& j = current();
    fprintf(f, "\"ok\":true,\"read_only\":%s,\"job_id\":%llu,\"action\":\"%s\",\"state\":\"%s\",\"category\":\"Media\",\"command\":\"%s\",\"dispatch_attempted\":%s,\"native_result\":",
            jb(read), j.id, j.request.action == tj::Action::Open ? "open" : "create", tj::name(j.phase), tj::command(j.request.action), jb(j.attempted));
    if (j.resultKnown) fprintf(f, "%d", j.result); else fputs("null", f);
    fputs(",\"native_command_state_before\":", f); if (j.stateKnown) fprintf(f, "%d", j.commandState); else fputs("null", f);
    fputs(",\"automatic_retry_allowed\":false,\"effect_verified\":false,\"verified_live\":false,\"error\":", f); js(f, j.error); fputc('}', f);
}

struct Window { HWND active = nullptr, focusRoot = nullptr; bool shown = false, minimized = false, enabled = false; unsigned disabledShown = 0; };
static Window look(HWND h, bool includeOthers = true) {
    (void)includeOthers;
#ifdef HOST16_MEDIA_TEST_WINDOW   // the test process has no visible window that could be active
    Window w; HOST16_MEDIA_TEST_WINDOW(h, w.active, w.focusRoot, w.shown, w.minimized, w.enabled, w.disabledShown); return w;
#else
    Window w; w.active = GetActiveWindow(); const HWND focus = GetFocus(); w.focusRoot = focus ? GetAncestor(focus, GA_ROOT) : nullptr;
    w.shown = h && IsWindow(h) && IsWindowVisible(h) && GetAncestor(h, GA_ROOT) == h; w.minimized = h && IsIconic(h); w.enabled = h && IsWindowEnabled(h);
    if (includeOthers) w.disabledShown = threadEvidence().disabledVisible;
    return w;
#endif
}
static const char* windowReady(HWND h, bool includeOthers = true) {   // 15 track-preset-native.inc:69-76
    DWORD process = 0; const Window w = look(h, includeOthers);
    if (!w.shown || threadOf(h, &process) != GetCurrentThreadId() || process != GetCurrentProcessId() || w.active != h || w.minimized || !w.enabled) return "track_preset_window_not_active";
    if (w.focusRoot && w.focusRoot != h) return "track_preset_focus_changed";
    return w.disabledShown ? "host_or_plugin_modal_dialog_up_write_refused" : nullptr;
}
static bool sameProject(uintptr_t root) { static Registry g; return guardedRegistry(g) && g.activeRoot == root; }
static bool othersOpen() { hx::checkingOthers = true; const bool open = wr::moves11::peerPending(); hx::checkingOthers = false; return open; }
// 15 track-preset-native.inc:77-87. If the Project remains active, its
// HWND and the distinct MediaBay are BOTH required. Keep the legacy active
// browser path and all ordinary observations out of the extra lookup.
struct Recipient {
    uintptr_t view = 0, root = 0;
    lf::Window selected{};

    bool suffix(const char*& arg, std::string& bare) {
        const char* start = strstr(arg, ":project_view=");
        if (!start) return true;
        std::string_view rest(start);
        if (!hx::enabled() ||
            !tj::number(rest, ":project_view=", 16, view) ||
            !tj::number(rest, ":expected_root=", 16, root) || !rest.empty()) return false;
        bare.assign(arg, static_cast<size_t>(start - arg));
        arg = bare.c_str();
        return true;
    }

    const char* ready(uintptr_t browser, bool includeOthers = true) const {
        if (!view) return nullptr;
        if (!root || !browser || browser == view || !hx::enabled())
            return "track_preset_project_view_unavailable";
        if (const char* why = windowReady(reinterpret_cast<HWND>(view), includeOthers)) return why;
        const Window bay = look(reinterpret_cast<HWND>(browser), false);
        if (!bay.shown || !bay.enabled || bay.minimized || reinterpret_cast<uintptr_t>(bay.active) != view)
            return "track_preset_browser_unavailable";
        return nullptr;
    }

    // Resolve using the same typed window chain and guarded getter as
    // Project selection. No need to walk notes, claim a selection store,
    // check a title or require a single open project.
    template<class Getter>
    const char* identify(const lf::Scan& windows, Getter handle) {
        selected = {};
        if (windows.count < 0 || windows.count > lf::maxWindows)
            return "track_preset_window_list_incomplete";
        for (int i = 0; i < windows.count && i < lf::maxWindows; ++i) {
            const auto& w = windows.windows[i];
            if (w.root != root) continue;
            uintptr_t hwnd = 0;
            if (const char* why = handle(w, hwnd)) return why;
            if (!hwnd) return "track_preset_project_handle_missing";
            if (hwnd != view) continue;
            if (selected.window) return "track_preset_project_view_ambiguous";
            selected = w;
        }
        return selected.window ? nullptr : "track_preset_project_view_unverified";
    }

    // A Project or MediaBay callback can re-enter. Check the captured chain
    // in memory after it, without another getter or any selection changes.
    const char* current(uintptr_t browser) const {
        if (!view) return nullptr;
        if (const char* why = ready(browser, false)) return why;
        wr::pr::life16::Memory m;
        const auto& w = selected;
        if (!w.window || w.root != root || !sameProject(root) ||
            !m.same(w.node + 8, w.window) || !m.same(w.window, w.vt) ||
            !m.same(w.window + lf::ownerAt, w.owner) || !m.same(w.owner, w.ownerVt) ||
            !m.same(w.window + lf::stateAt, w.state) || !m.same(w.state, w.window) ||
            !m.same(w.state + lf::platformAt, w.platform) || !m.same(w.platform, w.platformVt) ||
            !m.same(w.unitNode + 8, w.unit) || !m.same(w.unit + lf::arrangementAt, w.arrangement) ||
            !m.same(w.arrangement + lf::primaryAt, w.primary))
            return "track_preset_project_view_changed";
        return nullptr;
    }

    const char* bind(uintptr_t browser, bool includeOthers = true) {
        if (!view) return nullptr;
        if (const char* why = ready(browser, includeOthers)) return why;
        static Registry projects;
        static lf::Scan windows;
        if (!guardedRegistry(projects) || projects.activeRoot != root) return "expected_active_project_root_mismatch";
        if (!wr::pr::life16::snapshot(projects, windows, root))
            return windows.error ? windows.error : "track_preset_project_view_unverified";
        NativeRegionCacheScope regions;
        auto handle = [](const lf::Window& w, uintptr_t& h) {
            const auto before = wr::ws.hostCalls;
            inCall = true;
            const char* why = wr::select16::projectHandle(w, h);
            inCall = false;
            hostCalls += wr::ws.hostCalls - before;
            return why;
        };
        if (const char* why = identify(windows, handle)) return why;
        return current(browser);
    }
};
static const char* checkOpen() {   // 15 :77-92
    bool open = false; const char* why = browsers([&](uintptr_t, uintptr_t, uintptr_t h) { open = open || (h && look(reinterpret_cast<HWND>(h)).shown); });
    return why ? why : open ? "media_browser_already_open" : nullptr;
}
static const char* checkSelected(const tj::Request& r, Paths& paths) {   // 15 :93-121
    const Owner o = ownerOf(r.pid, r.hwnd);
    if (o.error) return o.error;
    const sp::Snapshot s = selectedPath(o.browser, paths, r.medium, &o, r.pid, r.hwnd);
    if (s.selection.count == 1 && s.selection.medium != r.medium) return "track_preset_selected_medium_changed";
    if (!s.ok || s.selection.count != 1) return s.error ? s.error : "track_preset_single_native_selection_required";
    if (se::hex(s.canonical) != r.path) return "track_preset_selected_path_changed";
    return nullptr;
}
struct Host {   // what 15's track_preset_job::execute() asks of the host
    Paths held;
    wr::Cmd c; uintptr_t isEnabled = 0, runIt = 0; const char* fault = nullptr;
    void hostFault(const char* where) { state.hostFault = true; latch(where, "read_chain_guarded_fault_during_host_call"); wr::wdrop("host_fault"); }
    const char* check(const tj::Request& r, uintptr_t active) {
        if (state.shuttingDown || GetCurrentProcessId() != r.pid) return "track_preset_host_changed";
        if (state.busy || wr::tcmd::job.armed || wr::tcmd::job.inFlight || bridge_edit::txr().on || othersOpen()) return "another_host_operation_in_flight";
        if (const char* why = hostCallRefusal()) return why;
        if (const char* why = windowReady(reinterpret_cast<HWND>(active))) return why;
        if (!submittedScope.current()) return lostScope;
        if (!sameProject(r.root)) return "expected_active_project_root_mismatch";
        const char* error = nullptr; inCall = false;
        auto body = [&] {
            Recipient recipient;
            if (r.projectView) {
                if (active != r.projectView) { error = "track_preset_project_view_changed"; return; }
                recipient.view = r.projectView; recipient.root = r.root;
                if ((error = recipient.bind(r.hwnd, false))) return;
            }
            NativeRegionCacheScope regions;
            error = r.action == tj::Action::Open ? checkOpen() : checkSelected(r, held);
            if (!error) error = recipient.current(r.hwnd);
        };
        if (!H16_GUARD(body, "track_preset_check")) {
            faulted(held); held.held.clear(); return "track_preset_context_read_interrupted";
        }
        if (error) return error;
        if (const char* why = windowReady(reinterpret_cast<HWND>(active))) return why;
        if (!sameProject(r.root)) return "expected_active_project_root_mismatch";
        return submittedScope.current() ? nullptr : lostScope;
    }
    const char* service() {
        auto body = [&] { NativeRegionCacheScope regions; if (!wr::commandService(c)) return; isEnabled = wr::wtarget(c.iface, "w.cmd.isEnabled"); runIt = wr::wtarget(c.iface, "w.cmd.execute"); };
        return H16_GUARD(body, "track_preset_service") && isEnabled && runIt ? nullptr : "command_service_unavailable";
    }
    int ask(uintptr_t target, const char* category, const char* verb, const char* where, const char* error) {
        int result = -1; wr::wcall();
        auto body = [&] { result = reinterpret_cast<int32_t (*)(void*, const char*, const char*)>(callAddress(target))(reinterpret_cast<void*>(c.iface), category, verb); };
        if (!H16_GUARD(body, where)) { hostFault(where); fault = error; }
        return result;
    }
    int state_(const char* category, const char* verb) { return ask(isEnabled, category, verb, "track_preset_state", "track_preset_context_read_interrupted"); }
    int run(const char* category, const char* verb) { ++wr::ws.commandsExecuted; return ask(runIt, category, verb, "track_preset_run", "track_preset_command_interrupted_do_not_replay"); }
};
struct Asked { Host& h; const char* check(const tj::Request& r, uintptr_t a) { return h.check(r, a); } const char* service() { return h.service(); }
    int state(const char* c, const char* v) { return h.state_(c, v); } int run(const char* c, const char* v) { return h.run(c, v); } };
// 15 posts a message to a window of its own; here it is a timer of the same thread, as the other deferred commands of this bridge. The command
// runs outside the request, so a dialog of the host or of a plug-in stops neither the bridge nor the job query.
static UINT_PTR timer = 0;
static void CALLBACK run(HWND, UINT, UINT_PTR id, DWORD) {
    if (!id || id != timer || state.busy) return;   // busy: a request is being served; the timer comes again
    KillTimer(nullptr, timer); timer = 0;
    Host host; Asked asked{host}; auto& j = current();
    hx::commandRunning = true; tj::execute(j, j.id, asked);
    if (!host.fault && !host.held.held.empty()) {
        auto release = [&] { NativeRegionCacheScope regions; host.held.release(); };
        if (!H16_GUARD(release, "track_preset_release")) faulted(host.held);
    }
    hx::commandRunning = false;
    if (host.fault) { if (j.attempted) { j.resultKnown = false; j.phase = tj::Phase::Returned; } else j.stateKnown = false; j.error = host.fault; }
    if (auto again = std::exchange(hx::stopAgain, nullptr)) again();
}
static void stop() {   // 15 deferStop()
    if (timer) KillTimer(nullptr, timer);
    timer = 0;
    if (current().phase == tj::Phase::Queued) tj::finishError(current(), "track_preset_bridge_stopped_before_dispatch");
}
static bool post(tj::Id) { timer = SetTimer(nullptr, 0, 10, run); hx::stopJob = &stop; return timer != 0; }
static bool pathText(const std::string& hex) {   // 15 mediaBrowserExpectedPathHex(): complete UTF-16, no control characters
    if (hex.empty() || hex.size() > 16384 || hex.size() % 4 || hex.find_first_not_of("0123456789abcdef") != std::string::npos) return false;
    unsigned high = 0;
    for (size_t k = 0; k < hex.size(); k += 4) {
        const unsigned c = tj::digit(hex[k]) << 4 | tj::digit(hex[k + 1]) | tj::digit(hex[k + 2]) << 12 | tj::digit(hex[k + 3]) << 8;
        if (c < 32 || c == 127 || (high ? c < 0xdc00 || c > 0xdfff : c >= 0xdc00 && c <= 0xdfff)) return false;
        high = !high && c >= 0xd800 && c <= 0xdbff ? c : 0;
    }
    return !high;
}
static void begin(FILE* f, const char* arg) {
    if (!hx::enabled()) return mw::mrefuse(f, hx::kNotObserved, hx::kResolver);
    if (bridge_edit::txr().on) return mw::mrefuse(f, "track_preset_needs_standalone_host_ui_request");
    if (current().busy() || hx::commandRunning) return inFlight(f);
    tj::Request r;
    if (!tj::parse(arg, r) || (r.action == tj::Action::Create && !pathText(r.path))) return mw::mrefuse(f, "track_preset_open_or_exact_selected_local_trackpreset_required");
    if (!mw::needMixerLevel(f)) return;
    const WriteScope atSubmit = WriteScope::capture();
    if (const char* why = tj::submit(current(), wr::requestIdNow, std::move(r), GetCurrentProcessId(), reinterpret_cast<uintptr_t>(look(nullptr).active), post)) return mw::mrefuse(f, why);
    submittedScope = atSubmit;
    emit(f, false);
}
}  // namespace job

// ── one request ──
static void unknown(FILE* f, const char* why) {   // a write was sent and its result could not be read
    head(f); fputs("\"ok\":false,\"read_only\":false,\"set_attempted\":true,\"write_attempted\":true,\"result_unknown\":true,\"automatic_write_retry_allowed\":false,\"error\":", f); js(f, why); fputc('}', f);
}
static bool mayWrite(FILE* f) {
    if (hx::presetJob().busy() || hx::commandRunning) return inFlight(f), false;
    if (!mw::needMixerLevel(f)) return false;
    if (const char* why = hostCallRefusal()) return fail(f, why), false;
    return true;
}
static void setSearch(FILE* f, const char* arg, job::Recipient& recipient) {   // 15 media-browser-search-operation.inc, write form
    if (!hx::enabled()) return mw::mrefuse(f, hx::kNotObserved, hx::kResolver);
    unsigned pid = 0, limit = 0; unsigned long long hwnd = 0, expected = 0; int n = 0, m = 0; std::string query, again; std::wstring text; bool ok = false;
    if (sscanf_s(arg, "expected_pid=%u:hwnd=%llx:expected_state=%llx:query_utf16le=%n", &pid, &hwnd, &expected, &n) == 3 && n) if (const char* end = strstr(arg + n, ":limit=")) {
        query.assign(arg + n, end); ok = sscanf_s(end, ":limit=%u%n", &limit, &m) == 1 && !end[m];
        char a[120]{}, z[24]{}; sprintf_s(a, "expected_pid=%u:hwnd=%llx:expected_state=%016llx:query_utf16le=", pid, hwnd, expected); sprintf_s(z, ":limit=%u", limit); again = a + query + z;
    }
    if (!ok || !pid || !hwnd || limit < 1 || limit > 128 || again != arg || !se::decode(query.c_str(), text)) return emitSearch(f, {}, nullptr, "canonical_search_PID_HWND_state_UTF16_and_limit_required");
    if (!mayWrite(f)) return;
    const WriteScope scope = WriteScope::capture();
    se::Context c; rs::Listing rows; Paths paths; const char* error = nullptr; bool attempted = false, confirmed = false;
    auto body = [&] {
        uintptr_t to = 0; Owner o;
        {
            if ((error = recipient.bind(static_cast<uintptr_t>(hwnd)))) return;
            NativeRegionCacheScope regions; o = ownerOf(pid, static_cast<uintptr_t>(hwnd)); if ((error = o.error)) return;
            if (!sameWindow(o, pid, static_cast<uintptr_t>(hwnd))) { error = "MediaBay_window_owner_changed_before_search"; return; }
            c = searchOf(o.browser); if (!c.ok) { error = c.error; return; }
            if (c.state != expected || c.busy) { error = "search_state_conflict_or_previous_search_pending"; return; }
            uintptr_t table = 0, entry = 0;   // slot 4 of the text parameter's second table is the setter 15 calls
            if (!ptr(c.parameter + at::kIface, table) || !rdv(table + 4 * sizeof(uintptr_t), entry) || entry != state.base + hx::kFixed[hx::SetText].rva || !(to = callee(hx::SetText))) { error = "MediaBay_call_gate_refused"; return; }
        }
        if ((error = recipient.current(static_cast<uintptr_t>(hwnd)))) return;
        if (!scope.current()) { error = "MediaBay_write_scope_changed_before_search"; return; }
        const se::Context before = c; attempted = true;
        host([&] { reinterpret_cast<void (*)(void*, const wchar_t*)>(to)(reinterpret_cast<void*>(before.parameter + at::kIface), text.c_str()); return 0; });
        NativeRegionCacheScope regions;
        if (!sameWindow(o, pid, static_cast<uintptr_t>(hwnd))) { c = {}; error = "MediaBay_window_owner_changed_after_operation_do_not_repeat"; return; }
        c = searchOf(o.browser); confirmed = c.ok && se::sameOwner(before, c) && se::hex(c.query) == query;
        if (!confirmed) { error = "search_set_attempted_readback_unconfirmed_do_not_repeat"; return; }
        rows = listing(o.browser, limit, paths); paths.release();
        if (!linkedWindow(o, pid, static_cast<uintptr_t>(hwnd)) ||
            !is(c.parameter, vt::kString) || se::hex(string(c.parameter + at::kText)) != query) {
            c = {}; confirmed = false; error = "search_set_attempted_readback_unconfirmed_do_not_repeat";
        }
    };
    if (!H16_GUARD(body, "host16_media_search")) { const char* why = faulted(paths); return attempted ? unknown(f, why) : fail(f, why); }
    if (attempted) mw::muse();
    emitSearch(f, c, confirmed ? &rows : nullptr, error, attempted, confirmed);
}
static void setSelection(FILE* f, const char* arg, job::Recipient& recipient) {   // 15 media-browser-interaction-operation.inc, mode 1
    if (!hx::enabled()) return mw::mrefuse(f, hx::kNotObserved, hx::kResolver);
    unsigned pid = 0, index = 0; unsigned long long hwnd = 0, expected = 0, medium = 0; int n = 0; std::string want; bool resource = false, ok = false; Interaction c;
    for (const char* key : {"expected_path_utf16le=", "expected_resource_ref="}) {
        n = 0; if (sscanf_s(arg, "expected_pid=%u:hwnd=%llx:expected_state=%llx:expected_medium=%llx:index=%u:%n", &pid, &hwnd, &expected, &medium, &index, &n) != 5 || !n || strncmp(arg + n, key, strlen(key))) continue;
        want = arg + n + strlen(key); resource = key[9] == 'r'; char a[200]{}; sprintf_s(a, "expected_pid=%u:hwnd=%llx:expected_state=%016llx:expected_medium=%llx:index=%u:%s", pid, hwnd, expected, medium, index, key);
        ok = a + want == arg && (resource ? want.size() == 64 && want.find_first_not_of("0123456789abcdef") == std::string::npos : job::pathText(want));
    }
    if (!ok || !pid || !hwnd || !medium || index >= 128) return emitInteraction(f, c, "canonical_MediaBay_interaction_arguments_required", "select");
    if (!mayWrite(f)) return;
    const WriteScope scope = WriteScope::capture();
    Paths paths; const char* error = nullptr; bool attempted = false, confirmed = false;
    const auto chosen = [&] { return c.ok && c.selected.size() == 1 && c.selected[0] == medium; };
    Owner o;
    auto selectRowOperation = [&] {
        uintptr_t clearRow = 0, selectRow = 0;
        {
            if ((error = recipient.bind(static_cast<uintptr_t>(hwnd)))) return;
            NativeRegionCacheScope regions; o = ownerOf(pid, static_cast<uintptr_t>(hwnd)); if ((error = o.error)) return;
            c = interactionOf(o.browser); if (!c.ok) { error = c.error; return; }
            if (c.state != expected) { error = "MediaBay_interaction_CAS_conflict"; return; }
        }
        bool reached = false;
        const auto fresh = [&](bool afterClear) -> const char* {
            NativeRegionCacheScope regions;
            if (!scope.current()) return "MediaBay_write_scope_changed_before_selection";
            if (!linkedWindow(o, pid, static_cast<uintptr_t>(hwnd))) return "MediaBay_window_owner_changed_during_selection";
            const auto rows = rowsOf(o.browser, index + 1);
            if (!rows.ok || rows.controller != c.controller || index >= rows.rows.size() || rows.rows[index].medium != medium)
                return "fresh_displayed_result_Medium_identity_conflict";
            const auto p = paths.of(static_cast<uintptr_t>(medium));
            const bool match = resource ? p.stable && sp::resourceRef(static_cast<uintptr_t>(medium), p.iface, p.parts) == want
                                        : p.ok && se::hex(p.canonical) == want;
            if (!match) return "fresh_result_formal_FilePath_conflict_or_unqualified";
            if (!sameWindow(o, pid, static_cast<uintptr_t>(hwnd))) return "MediaBay_window_owner_changed_during_selection";
            if (!rowStill(rows, index) || !Paths::verify(static_cast<uintptr_t>(medium), p))
                return "fresh_result_formal_FilePath_conflict_or_unqualified";
            if (!linkedWindow(o, pid, static_cast<uintptr_t>(hwnd))) return "MediaBay_window_owner_changed_during_selection";
            if (!scope.current()) return "MediaBay_write_scope_changed_before_selection";
            if (const char* issue = recipient.current(static_cast<uintptr_t>(hwnd))) return issue;
            if (!rowStill(rows, index)) return "fresh_displayed_result_Medium_identity_conflict";
            const auto search = searchOf(o.browser);
            if (!search.ok || search.busy || !se::sameOwner(c.search, search) || search.state != c.search.state)
                return "MediaBay_search_changed_during_selection";
            sp::MediumArray now; uintptr_t list = 0; const char* why = nullptr;
            if (!selectionOf(c.controller, 512, list, now, why)) return "MediaBay_current_selection_graph_unqualified";
            reached = now.count == 1 && now.media.size() == 1 && now.media.front() == medium;
            if (!(afterClear && (now.count == 0 || reached)) && (now.count != c.selectedTotal || now.media != c.selected))
                return "MediaBay_selection_changed_during_operation_do_not_repeat";
            if (reached) return nullptr;
            if (c.viewWhy) return c.viewWhy;
            View v;
            if ((why = viewOf(c.controller, v))) return why;
            if (v.object != c.view.object || v.table != c.view.table || v.clear != c.view.clear || v.select != c.view.select)
                return "MediaBay_results_view_changed_during_selection";
            if (v.clear != state.base + hx::kFixed[hx::ViewClear].rva || v.select != state.base + hx::kFixed[hx::ViewSelect].rva ||
                !(clearRow = callee(hx::ViewClear)) || !(selectRow = callee(hx::ViewSelect))) return "MediaBay_call_gate_refused";
            return nullptr;
        };
        if ((error = fresh(false))) return;
        if (reached) { confirmed = true; return; }
        attempted = true; const View v = c.view;
        host([&] { reinterpret_cast<void (*)(void*)>(clearRow)(reinterpret_cast<void*>(v.object)); return 0; });
        if ((error = fresh(true))) { c = Interaction{}; return; }
        if (!reached) host([&] { reinterpret_cast<void (*)(void*, int)>(selectRow)(reinterpret_cast<void*>(v.object), static_cast<int>(index)); return 0; });
        // 15 then runs the list's idle refresh (0x2435310) at once. Its 16 counterpart is not qualified, so the host runs it from its own idle and
        // the client reads the selection again until it is there.
    };
    auto body = [&] {
        selectRowOperation();
        NativeRegionCacheScope regions;
        paths.release();
        if (error) return;
        confirmed = false;
        if (attempted) {
            const Owner after = ownerOf(pid, static_cast<uintptr_t>(hwnd));
            if (after.browser != o.browser || after.window != o.window) {
                c = {}; error = "MediaBay_window_owner_changed_after_operation_do_not_repeat"; return;
            }
        } else {
            // Already there. Just recheck the one linked medium after Release.
            if (!linkedWindow(o, pid, static_cast<uintptr_t>(hwnd))) {
                c = {}; error = "MediaBay_window_owner_changed_during_selection"; return;
            }
            const auto one = selectedObject(o.browser);
            confirmed = one.ok && one.selection.count == 1 && one.selection.medium == medium;
            if (!confirmed) { c = {}; error = "MediaBay_selection_changed_during_operation_do_not_repeat"; }
            return;
        }
        const auto before = std::move(c);
        c = interactionOf(o.browser);
        if (!c.ok) { error = c.error; return; }
        if (before.controller != c.controller || !se::sameOwner(before.search, c.search) ||
            se::hex(before.search.query) != se::hex(c.search.query)) {
            error = "MediaBay_results_view_changed_after_operation_do_not_repeat"; return;
        }
        confirmed = chosen();
        if (!confirmed) {
            const bool other = c.selectedTotal && (c.selectedTotal != before.selectedTotal || c.selected != before.selected);
            error = other ? "MediaBay_selection_changed_during_operation_do_not_repeat"
                                        : "write_attempted_readback_pending_or_unconfirmed_do_not_repeat";
        }
    };
    if (!H16_GUARD(body, "host16_media_select")) { const char* why = faulted(paths); return attempted ? unknown(f, why) : fail(f, why); }
    if (attempted) mw::muse();
    emitInteraction(f, c, error, "select", attempted, confirmed);
}
static bool wire(const char* arg, unsigned& pid, uintptr_t& hwnd, unsigned* limit) {   // canonical text only, as 15
    unsigned long long h = 0; int n = 0; char again[140]{};
    if (limit) {
        if (sscanf_s(arg, "expected_pid=%u:hwnd=%llx:limit=%u%n", &pid, &h, limit, &n) != 3 || arg[n] || *limit < 1 || *limit > 128) return false;
        sprintf_s(again, "expected_pid=%u:hwnd=%llx:limit=%u", pid, h, *limit);
    } else {
        if (sscanf_s(arg, "expected_pid=%u:hwnd=%llx%n", &pid, &h, &n) != 2 || arg[n]) return false;
        sprintf_s(again, "expected_pid=%u:hwnd=%llx", pid, h);
    }
    hwnd = static_cast<uintptr_t>(h); return pid && hwnd && !strcmp(arg, again);
}
static void dispatch(FILE* f, const char* op, size_t n) {
    const std::string_view name(op, n); const char* arg = op[n] == ':' ? op + n + 1 : op + n;
    hostCalls = 0; inCall = false; gateLogReset();
    if (name == kOps[4]) {
        if (!track_preset_job::inspect(arg, GetCurrentProcessId(), job::current())) return fail(f, "track_preset_job_identity_mismatch");
        return job::emit(f, true);
    }
    job::Recipient recipient;
    std::string bare;
    if ((name == kOps[2] || name == kOps[5] || name == kOps[6]) && !recipient.suffix(arg, bare))
        return fail(f, "track_preset_project_view_scope_invalid");
    if (name == kOps[5]) return setSearch(f, arg, recipient);
    if (name == kOps[6]) return setSelection(f, arg, recipient);
    if (name == kOps[7]) return job::begin(f, arg);
    const bool search = name == kOps[0], results = name == kOps[1], selected = name == kOps[2];
    unsigned pid = 0, limit = 0; uintptr_t hwnd = 0;
    if (!wire(arg, pid, hwnd, search || results ? &limit : nullptr))
        return fail(f, search ? "canonical_search_PID_HWND_state_UTF16_and_limit_required" : results ? "canonical_expected_PID_HWND_and_results_limit_1_to_128_required" : selected ? "canonical_expected_PID_and_MediaBrowser_HWND_required" : "canonical_MediaBay_interaction_arguments_required");
    if (const char* why = hostCallRefusal()) return fail(f, why);
    Owner o; se::Context c; rs::Listing rows; sp::Snapshot one; Interaction all; Paths paths;
    auto body = [&] {
        NativeRegionCacheScope regions;
        if ((o.error = recipient.bind(hwnd))) return;
        o = ownerOf(pid, hwnd);
        if (o.error) return;
        if (search) { c = searchOf(o.browser); if (c.ok) rows = listing(o.browser, limit, paths); }
        else if (results) rows = listing(o.browser, limit, paths);
        else if (selected) one = selectedPath(o.browser, paths);
        else all = interactionOf(o.browser);
        paths.release();
        o.error = recipient.current(hwnd);
    };
    if (!H16_GUARD(body, "host16_media_browser")) return fail(f, faulted(paths));
    if (o.error) return fail(f, o.error);
    if (search) return emitSearch(f, c, c.ok ? &rows : nullptr, c.ok ? nullptr : c.error);
    if (results) { head(f); return rs::emit(f, rows); }
    if (selected) { head(f); return sp::emit(f, one); }
    emitInteraction(f, all, all.ok ? nullptr : all.error);
}
}  // namespace mb
