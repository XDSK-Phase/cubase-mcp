#pragma once
// Selecting MIDI Parts in the Project window (lane "partgeo"): switch and wire. No host access.
// 15 reference: baseline-D156/native/project-part-selection-write.inc, project-part-selection-execute.hpp, project-selection-set-reader.inc.
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>
#include <unordered_set>
#include <vector>
#include "host16_part_select16_rows.hpp"
#include "host16_trial.hpp"
namespace host16_part_select {
namespace rows = host16::part_select_profile;
constexpr bool kSelect = true;  // bind185a 008-013, one active Project store. No new multi-window resolver.
#ifdef HOST16_PART_SELECT_TEST_OPEN
inline bool testSelect() { return HOST16_PART_SELECT_TEST_OPEN(); }
#else
constexpr bool testSelect() { return false; }
#endif
inline bool clipOpen() { return kSelect; }
constexpr bool kMultipleWindowsObserved = false;  // two windows of the same root
// C-O3, merge198c 009-013: the command runs on the one resolved Project selection.
constexpr bool kGlueObserved = true;
inline bool glueOpen() {
#ifdef HOST16_HARNESS_GLUE_UNAVAILABLE
    if (HOST16_HARNESS_GLUE_UNAVAILABLE) return false;
#endif
    return kGlueObserved && clipOpen();
}
inline bool selectOpen() { return kSelect || testSelect() || clipOpen(); }
constexpr const char kOff[] = "part_selection_not_wired_on_16";
constexpr const char kResolver[] = "live items P1 to P3 of lane partgeo: Parts selected by the store, seen in the Project window and given back";
inline const host16::fixed::FixedTarget* row(const char* id) { return host16::fixed::find(rows::kFixed, id); }

struct Target { uint64_t id = 0; std::string path; };
struct Request { unsigned pid = 0; unsigned long long root = 0; std::vector<uint64_t> before; std::vector<Target> want; uintptr_t hwnd=0; };
inline bool hex(const char* s, size_t n, uint64_t& v) {
    if (!n || n > 16) return false;
    v = 0;
    for (size_t i = 0; i < n; ++i) { const char c = s[i]; const int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; if (d < 0) return false; v = v * 16 + static_cast<unsigned>(d); }
    return v != 0;
}
inline bool path(const char* s, size_t n) {
    if (!n || n > 512) return false;   // 15 pssExplicitPath: nesting depth 64 times 8
    bool digit = false;
    for (size_t i = 0; i < n; ++i) { if (s[i] >= '0' && s[i] <= '9') digit = true; else if (s[i] == '.' && digit) digit = false; else return false; }
    return digit;
}
// expected_pid=..:expected_root=..:hwnd=..:expected_selected=ID,ID|none:parts=PATH,ID;PATH,ID|none   (15 operation(); each ID and path once)
inline const char* parse(const char* s, Request& r) {
    static constexpr const char scope[] = "explicit_PID_root_ProjectHWND_expected_set_and_target_set_required", sets[] = "invalid_explicit_Project_MIDI_selection_sets";
    if (!s) return scope;
    auto skip = [&](const char* key) { const size_t k = strlen(key); if (strncmp(s, key, k)) return false; s += k; return true; };
    auto word = [&](const char*& at, size_t& n) { const char* end = strchr(s, ':'); at = s; n = end ? static_cast<size_t>(end - s) : strlen(s); s += n; if (*s == ':') ++s; return n != 0; };
    const char* w = nullptr; size_t n = 0; uint64_t v = 0;
    if (!skip("expected_pid=") || !word(w, n) || n > 10) return scope;
    for (size_t i = 0; i < n; ++i) { if (w[i] < '0' || w[i] > '9') return scope; v = v * 10 + static_cast<unsigned>(w[i] - '0'); }
    if (!v || v > 0xffffffffull) return scope;
    r.pid = static_cast<unsigned>(v);
    if (!skip("expected_root=") || !word(w, n) || !hex(w, n, v)) return scope;
    r.root = v;
    if (!skip("hwnd=") || !word(w, n) || (!(n == 1 && *w == '0') && !hex(w, n, v))) return scope;   // 0: the one window of this project, which is found through its root either way
    r.hwnd=(n==1 && *w=='0') ? 0 : static_cast<uintptr_t>(v);
    if (!skip("expected_selected=") || !word(w, n)) return scope;
    std::unordered_set<uint64_t> ids; std::unordered_set<std::string> paths;
    if (n != 4 || memcmp(w, "none", 4))
        for (const char* end = w + n; w < end;) {
            const char* stop = static_cast<const char*>(memchr(w, ',', static_cast<size_t>(end - w))); const size_t k = static_cast<size_t>((stop ? stop : end) - w);
            if (!hex(w, k, v) || (stop && stop + 1 == end) || !ids.insert(v).second) return sets;
            r.before.push_back(v); w += k + 1;
        }
    if (!skip("parts=") || !*s || strchr(s, ':')) return scope;
    ids.clear();
    if (strcmp(s, "none"))
        for (;;) {
            const char* stop = strchr(s, ';'); const size_t k = stop ? static_cast<size_t>(stop - s) : strlen(s); const char* comma = static_cast<const char*>(memchr(s, ',', k));
            if (!comma || !path(s, static_cast<size_t>(comma - s)) || !hex(comma + 1, k - static_cast<size_t>(comma - s) - 1, v)) return sets;
            Target t; t.id = v; t.path.assign(s, static_cast<size_t>(comma - s));
            if (!ids.insert(v).second || !paths.insert(t.path).second) return sets;
            r.want.push_back(std::move(t)); if (!stop) break;
            s = stop + 1;
        }
    return nullptr;
}
}  // namespace host16_part_select
