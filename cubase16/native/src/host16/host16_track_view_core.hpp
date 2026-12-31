#pragma once
// fable-tracks2 (2026-12-24): the requests of track selection, "new folder from tracks" and the fold / automation view. Pure: no host access.
// 15 keeps these parsers in files that also touch the host, so they are carried over: same grammar, same error texts
// (track-selection-operation.inc:8-61, track-folder-operation.inc:9, track-view-visibility.inc:6-69).
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
namespace host16_track_view {
#pragma warning(push)
#pragma warning(disable : 4996)   // sscanf as in 15
struct Scope { unsigned pid = 0; unsigned long long root = 0, hwnd = 0, plan = 0; };
enum class Unset { Refuse, Keep, Report };   // a track whose selection setter was not reviewed: stop; it may stay selected; and it may stay unselected
struct Select : Scope { std::vector<uintptr_t> current, target; Unset unset = Unset::Refuse; };
struct Folder : Scope { std::vector<uintptr_t> tracks; };
// "-" (none) or canonical lower-case hex, comma separated; ascending when sorted is asked (15 readRefs), otherwise only distinct
inline bool refs(const std::string& s, std::vector<uintptr_t>& out, bool sorted = true) {
    out.clear();
    if (s == "-") return sorted;
    if (s.empty() || s.back() == ',') return false;
    for (size_t at = 0; at < s.size();) {
        size_t end = s.find(',', at); if (end == std::string::npos) end = s.size();
        if (end == at || end - at > 16 || s[at] == '0') return false;
        uintptr_t v = 0;
        for (size_t i = at; i < end; ++i) {
            const char c = s[i]; const unsigned d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : 16;
            if (d > 15) return false;
            v = v * 16 + d;
        }
        if (sorted) { if (!out.empty() && out.back() >= v) return false; }
        else for (uintptr_t old : out) if (old == v) return false;
        out.push_back(v); at = end + 1;
    }
    return true;
}
constexpr const char kPolicy[] = ":side_effect_policy=keep_native_behavior";
// expected_pid=..:expected_root=..:hwnd=..:<key>=; the window is not used on 16 and 0 is accepted. nullptr: not canonical
inline const char* scopeOf(const char* a, Scope& r, const char* key) {
    int used = 0; char head[128];
    if (!a || sscanf(a, "expected_pid=%u:expected_root=%llx:hwnd=%llx%n", &r.pid, &r.root, &r.hwnd, &used) != 3 || !used || !r.pid || !r.root) return nullptr;
    const int n = snprintf(head, sizeof(head), "expected_pid=%u:expected_root=%llx:hwnd=%llx:%s=", r.pid, r.root, r.hwnd, key);
    return strncmp(a, head, static_cast<size_t>(n)) ? nullptr : a + n;
}
inline bool tailOf(const char* t, Scope& r, bool plan) {   // [:expected_plan=<16 hex>]:side_effect_policy=keep_native_behavior
    r.plan = 0;
    if (plan) {
        int n = 0; char text[48];
        if (sscanf(t, ":expected_plan=%16llx%n", &r.plan, &n) != 1 || !r.plan || !n) return false;
        snprintf(text, sizeof(text), ":expected_plan=%016llx", r.plan);
        if (static_cast<size_t>(n) != strlen(text) || strncmp(t, text, static_cast<size_t>(n))) return false;
        t += n;
    }
    return !strcmp(t, kPolicy);
}
inline bool parseSelect(const char* a, Select& r, bool plan) {
    r = Select{};
    const char* current = scopeOf(a, r, "current"); const char* sep = current ? strchr(current, ':') : nullptr;
    if (!sep || strncmp(sep, ":target=", 8)) return false;
    const char* target = sep + 8; const char* end = strchr(target, ':'); const char* tail = end;
    if (tail && !plan && !strncmp(tail, ":unset=keep:", 12)) { r.unset = Unset::Keep; tail += 11; }          // 16 only, for the stack command
    else if (tail && !plan && !strncmp(tail, ":unset=report:", 14)) { r.unset = Unset::Report; tail += 13; }   // and for giving the selection back
    return tail && tailOf(tail, r, plan) && refs(std::string(current, sep), r.current) && refs(std::string(target, end), r.target);
}
inline bool parseFolder(const char* a, Folder& r, bool plan) {
    r = Folder{};
    const char* list = scopeOf(a, r, "selected"); const char* tail = list ? strchr(list, ':') : nullptr;
    return tail && tailOf(tail, r, plan) && refs(std::string(list, tail), r.tracks, false) && !r.tracks.empty();
}
inline uint64_t planToken(const Scope& s, uint64_t tree, uint64_t history, const std::vector<uintptr_t>& ids) {
    uint64_t h = 1469598103934665603ull; auto add = [&](uint64_t v) { h ^= v; h *= 1099511628211ull; };
    add(s.pid); add(s.root); add(tree); add(history); for (uintptr_t id : ids) add(id); add(ids.size());
    return h ? h : 1;
}
enum class Action { ShowUsed, ShowAutomation, HideAutomation, ExpandFolder, CollapseFolder };
enum class Range { Selection, All, Tracks };
struct View { Action action = Action::ShowUsed; Range range = Range::Selection; unsigned pid = 0; unsigned long long root = 0; std::vector<uintptr_t> ids; bool folders() const { return action == Action::ExpandFolder || action == Action::CollapseFolder; } };
inline bool parseView(const char* args, View& r) {
    r = View{}; char action[24]{}, scope[16]{}; int end = 0;
    if (!args || sscanf(args, "expected_pid=%u:expected_root=%llx:action=%23[a-z_]:scope=%15[a-z]%n", &r.pid, &r.root, action, scope, &end) != 4 || !end || !r.root) return false;
    static constexpr const char* kActions[] = {"show_used", "show_automation", "hide_automation", "expand_folder", "collapse_folder"}; static constexpr const char* kRanges[] = {"selection", "all", "tracks"};
    int a = 0, s = 0; while (a < 5 && strcmp(action, kActions[a])) ++a; while (s < 3 && strcmp(scope, kRanges[s])) ++s;
    if (a == 5 || s == 3) return false;
    r.action = static_cast<Action>(a); r.range = static_cast<Range>(s);
    if (r.range != Range::Tracks) return !args[end];
    return !strncmp(args + end, ":tracks=", 8) && refs(args + end + 8, r.ids) && !r.ids.empty();
}
struct Command { const char* category; const char* name; };
inline Command commandOf(Action a, Range s) {   // 15 nativeCommand
    if (s == Range::All) switch (a) {
        case Action::ShowUsed: case Action::ShowAutomation: return {"Automation", "Show All Used Automation"};
        case Action::HideAutomation: return {"Automation", "Hide All Automation"};
        case Action::ExpandFolder: return {"Project", "Folding: Unfold Tracks"};
        case Action::CollapseFolder: return {"Project", "Folding: Fold Tracks"};
    }
    if (s == Range::Selection) switch (a) {
        case Action::ShowUsed: return {"Automation", "Show Used Automation (Selected Tracks)"};
        case Action::ShowAutomation: return {"Automation", "Show Automation"};
        case Action::HideAutomation: return {"Automation", "Hide Automation"};
        default: break;   // folders of the selection have no command: a loop
    }
    return {nullptr, nullptr};
}
#pragma warning(pop)
}
