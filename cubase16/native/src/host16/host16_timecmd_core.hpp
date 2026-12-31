#pragma once
// fable-timecmd: the 15 grammars and the command deny rule. Pure. Sources: baseline-D156/native p0_tempo_operations.inc:23-104,
// p0_time_signature_operations.inc:24-66, command_dispatch.inc:187-351. The names in host16_timecmd_deny.hpp are copied by script; none is added for 16.
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <string>
#include "host16_timecmd_deny.hpp"
namespace host16_timecmd {
enum class Act { Set, Fixed, Node, AddNode, DeleteNode };
struct TempoRequest { unsigned pid = 0; unsigned long long root = 0; bool hasBpm = false, hasCoordinate = false, seconds = false; double bpm = 0, coordinate = 0; int curve = -1; };
struct SigRequest { unsigned pid = 0; unsigned long long root = 0; long long bar = 0; unsigned num = 0, den = 0; };
enum class SigAct { Add, Edit, Delete };
inline bool scope(const char*& w, unsigned& pid, unsigned long long& root, size_t limit) {
    if (!w || strlen(w) >= limit || strpbrk(w, " \t\r\n")) return false;
    int used = 0; char canonical[64];
    if (sscanf_s(w, "expected_pid=%u:expected_root=%llx%n", &pid, &root, &used) != 2 || !used || w[used] != ':' || !pid || !root) return false;
    if (snprintf(canonical, sizeof(canonical), "expected_pid=%u:expected_root=%llx", pid, root) != used || memcmp(w, canonical, static_cast<size_t>(used))) return false;
    w += used + 1; return *w != 0;
}
inline bool number(const std::string& s, double& out) {
    if (s.empty() || s.size() >= 64 || s.find_first_not_of("0123456789.+-Ee") != s.npos) return false;
    char* end = nullptr; out = strtod(s.c_str(), &end); return end == s.c_str() + s.size() && std::isfinite(out);
}
inline bool parseTempo(const char* w, Act act, TempoRequest& r) {
    r = TempoRequest{}; if (!scope(w, r.pid, r.root, 4096)) return false;
    for (const char* at = w; *at;) {
        const char* end = strchr(at, ':'); if (!end) end = at + strlen(at);
        const char* eq = static_cast<const char*>(memchr(at, '=', static_cast<size_t>(end - at)));
        if (!eq || eq == at || eq + 1 == end) return false;
        const std::string key(at, eq), value(eq + 1, end);
        if (key == "bpm" && act != Act::DeleteNode) {
            if (r.hasBpm || !number(value, r.bpm) || r.bpm < 6 || r.bpm > 60000) return false;
            r.hasBpm = true;
        } else if ((key == "project_tick" || key == "seconds") && act != Act::Set && act != Act::Fixed) {
            if (r.hasCoordinate || !number(value, r.coordinate)) return false;
            r.hasCoordinate = true; r.seconds = key == "seconds";
        } else if (key == "curve_type" && (act == Act::Node || act == Act::AddNode)) {
            if (r.curve >= 0) return false;
            if (value == "jump") r.curve = 0; else if (value == "ramp") r.curve = 1; else return false;
        } else return false;
        if (!*end) break;
        at = end + 1; if (!*at) return false;
    }
    if (act == Act::Node) return r.hasCoordinate && (r.hasBpm || r.curve >= 0);
    if (act == Act::AddNode) return r.hasCoordinate && r.hasBpm && r.curve >= 0;
    return act == Act::DeleteNode ? r.hasCoordinate : r.hasBpm;
}
inline bool parseSignature(const char* w, SigAct act, SigRequest& r) {
    r = SigRequest{}; char canonical[104];
    if (!scope(w, r.pid, r.root, 192)) return false;
    if (act == SigAct::Delete) {
        if (sscanf_s(w, "bar_index=%lld", &r.bar) != 1 || r.bar <= 0) return false;
        snprintf(canonical, sizeof(canonical), "bar_index=%lld", r.bar);
    } else {
        if (sscanf_s(w, "bar_index=%lld:numerator=%u:denominator=%u", &r.bar, &r.num, &r.den) != 3 || r.bar < 0 || (act == SigAct::Add && !r.bar) ||
            !r.num || r.num > 64 || !r.den || r.den > 128 || (r.den & (r.den - 1))) return false;
        snprintf(canonical, sizeof(canonical), "bar_index=%lld:numerator=%u:denominator=%u", r.bar, r.num, r.den);
    }
    return !strcmp(w, canonical);
}
inline float spb(float bpm) { return static_cast<float>(60.0 / static_cast<double>(bpm)); }

struct Command { char category[128] = {}, name[192] = {}; };
inline void percentDecode(char* s) {
    auto hex = [](char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; };
    char* o = s;
    while (*s) { if (*s == '%' && s[1] && hex(s[1]) >= 0 && hex(s[2]) >= 0) { *o++ = static_cast<char>(hex(s[1]) << 4 | hex(s[2])); s += 3; } else *o++ = *s++; }
    *o = 0;
}
inline bool parseCommand(const char* w, Command& c) {
    const char* bar = w ? strchr(w, '|') : nullptr; if (!bar || bar == w || !bar[1]) return false;
    const size_t a = static_cast<size_t>(bar - w), b = strlen(bar + 1); if (a >= sizeof(c.category) || b >= sizeof(c.name)) return false;
    memcpy(c.category, w, a); c.category[a] = 0; memcpy(c.name, bar + 1, b + 1); percentDecode(c.category); percentDecode(c.name); return true;
}
inline bool denied(const char* category, const char* name) {   // command_dispatch.inc:280-306
    if (!*category) return false;
    const std::string pair = std::string(category) + "|" + name;
    for (const char* x : deny::commandDenyExact) if (pair == x) return true;
    for (size_t i = 0; i < std::size(deny::commandDenyExceptionName); ++i) if (!strcmp(category, deny::commandDenyExceptionCategory[i]) && !strcmp(name, deny::commandDenyExceptionName[i])) return false;
    for (size_t i = 0; i < std::size(deny::commandDenyPrefixName); ++i)
        if (!strcmp(category, deny::commandDenyPrefixCategory[i]) && !strncmp(name, deny::commandDenyPrefixName[i], strlen(deny::commandDenyPrefixName[i]))) return true;
    return false;
}
}
