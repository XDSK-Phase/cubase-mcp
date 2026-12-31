#pragma once
// P9 lane b2 (2026-12-23): audio source-file reads, the report-only pool read (E-A2) and the headless WAV import with its
// receipts, as on 15 (p0_headless_wav_import_native.inc, audio-source-file-reader.hpp, p0_wav_preflight_operation.inc).
// PURE logic, templated over a Host: the 16 bridge binds the Host to the gated reads / calls (host16_audio_import.inc,
// namespace wr::ai); the offline test binds it to a fake host. The routing (owns / dispatch), the grammar (the 15 parsers,
// reused, not copied), the order of every step, the receipt, the reply shapes and recovery_kind live HERE, so the test
// drives the same code the bridge serves. Included by host16_read_chain.inc at global scope. NOT host-verified.
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <cmath>
#include <string>
#include <string_view>
#include <vector>
#include <unordered_map>
#include <utility>
#include <memory>
#include <algorithm>
#include <chrono>
#include <new>
#include <stdexcept>
// The 15 file and grammar helpers are reused unchanged. In the whole bridge (CODEX_BRIDGE_WHOLE) project-path-native.inc,
// p0_headless_wav_import_*.hpp and riff_pcm_preflight.hpp are already in the translation unit (the headers are #pragma once;
// driveAbsolute comes from project-path-native.inc). A standalone build (offline test, syntax probe) gets the one
// driveAbsolute the 15 file helper needs, copied byte-for-byte from project-path-native.inc.
#if !defined(CODEX_BRIDGE_WHOLE) && !defined(HOST16_IMPORT_PATH_NATIVE_PRESENT)
namespace project_path_native {
static bool driveAbsolute(std::wstring_view path) {
    if (path.size() < 4) return false;
    return ((path[0] >= L'A' && path[0] <= L'Z') || (path[0] >= L'a' && path[0] <= L'z')) &&
           path[1] == L':' && path[2] == L'\\';
}
}  // namespace project_path_native
#endif
#include "../p0_headless_wav_import_core.hpp"   // 15: Request / Control grammar, matchesSeconds
#include "../p0_headless_wav_import_file.hpp"   // 15: Input (RIFF integer PCM and IEEE float, wide preflight)
#include "host16_audio_wav_copy.hpp"             // 15 copyAudio (create-new, never overwrite) with its buffers on the heap

namespace host16_audio_import {
namespace wi = p0_headless_wav_import;
using Wave = neon_riff::Wave;

// ── reply helpers (self-contained: the bridge's js / jw live in another namespace) ──
inline const char* tf(bool v) { return v ? "true" : "false"; }
inline void jstr(FILE* f, const char* s) {
    if (!s) { fputs("null", f); return; }
    fputc('"', f);
    for (const unsigned char* p = reinterpret_cast<const unsigned char*>(s); *p; ++p) {
        if (*p == '"' || *p == '\\') { fputc('\\', f); fputc(*p, f); }
        else if (*p < 32 || *p >= 127) fprintf(f, "\\u%04x", *p);
        else fputc(*p, f);
    }
    fputc('"', f);
}
inline void jwide(FILE* f, const wchar_t* s, size_t n) {   // UTF-16 code units, non-ASCII as \u escapes (paths stay exact)
    fputc('"', f);
    for (size_t i = 0; i < n; ++i) {
        const unsigned c = static_cast<unsigned>(s[i]);
        if (c == '"' || c == '\\') { fputc('\\', f); fputc(static_cast<int>(c), f); }
        else if (c < 32 || c >= 127) fprintf(f, "\\u%04x", c);
        else fputc(static_cast<int>(c), f);
    }
    fputc('"', f);
}
inline void jwide(FILE* f, const std::wstring* s) { if (!s || s->empty()) fputs("null", f); else jwide(f, s->data(), s->size()); }
inline bool opIs(const char* op, size_t n, const char* name) { return strlen(name) == n && !memcmp(op, name, n); }
inline const char* argsOf(const char* op, size_t n) { return op[n] == ':' ? op + n + 1 : op + n; }

// ════════════════════════════ 1. source files (MAP §7; 15 audio-source-file-reader.hpp) ════════════════════════════
// inspect_audio_event_source_files:[detail:]expected_pid=<dec>:expected_root=<hex>:event_path=<i.j...>:event_id=<hex>
// The 15 grammar, canonical form only (the 15 parser rebuilds the canonical text and compares it).
constexpr unsigned kMaxPathDepth = 64, kMaxFiles = 64, kMaxFullPath = 8192;
struct SourceRequest { uint32_t pid = 0; uintptr_t root = 0, event = 0; uint32_t path[kMaxPathDepth] = {}; unsigned depth = 0; bool detail = false; };
inline bool decimal(std::string_view s, uint64_t& v, uint64_t limit) {
    if (s.empty() || s.size() > 20 || (s.size() > 1 && s[0] == '0')) return false;
    v = 0;
    for (char c : s) { if (c < '0' || c > '9') return false; const uint64_t d = static_cast<uint64_t>(c - '0'); if (v > (limit - d) / 10) return false; v = v * 10 + d; }
    return v <= limit;
}
inline bool lowerHex(std::string_view s, uint64_t& v) {
    if (s.empty() || s.size() > 16 || (s.size() > 1 && s[0] == '0')) return false;
    v = 0;
    for (char c : s) { const int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1; if (d < 0) return false; v = v << 4 | static_cast<uint64_t>(d); }
    return v != 0;
}
inline bool take(std::string_view& in, std::string_view key, std::string_view& value, bool last) {
    if (in.substr(0, key.size()) != key) return false;
    in.remove_prefix(key.size());
    const size_t end = in.find(':');
    if ((end == std::string_view::npos) != last) return false;
    value = in.substr(0, end); in.remove_prefix(last ? in.size() : end + 1);
    return !value.empty();
}
inline bool parseSource(const char* arg, SourceRequest& r) {
    r = SourceRequest{};
    if (!arg) return false;
    std::string_view in(arg);
    if (in.size() > 760) return false;
    if (in.substr(0, 7) == "detail:") { r.detail = true; in.remove_prefix(7); }
    std::string_view v; uint64_t x = 0;
    if (!take(in, "expected_pid=", v, false) || !decimal(v, x, 0xffffffffull) || !x) return false;
    r.pid = static_cast<uint32_t>(x);
    if (!take(in, "expected_root=", v, false) || !lowerHex(v, x)) return false;
    r.root = static_cast<uintptr_t>(x);
    if (!take(in, "event_path=", v, false) || v.size() > 519) return false;
    for (size_t i = 0; i <= v.size();) {
        const size_t dot = v.find('.', i);
        const std::string_view part = v.substr(i, dot == std::string_view::npos ? std::string_view::npos : dot - i);
        uint64_t k = 0;
        if (r.depth == kMaxPathDepth || !decimal(part, k, 0xffffffffull)) return false;
        r.path[r.depth++] = static_cast<uint32_t>(k);
        if (dot == std::string_view::npos) break;
        i = dot + 1;
        if (i == v.size()) return false;   // a trailing dot
    }
    if (!take(in, "event_id=", v, true) || !lowerHex(v, x)) return false;
    r.event = static_cast<uintptr_t>(x);
    return r.depth >= 1;
}
struct SourceFile { uintptr_t file = 0, path = 0; std::wstring full; };
struct SourceFrame {
    bool complete = false; uintptr_t source = 0, collection = 0; const char* error = "not_read";
    std::vector<SourceFile> rows;
    uintptr_t projectData=0, pool=0;
};
inline bool sameSource(const SourceFrame& a, const SourceFrame& b) {
    if (!a.complete || !b.complete || a.source != b.source || a.collection != b.collection || a.projectData != b.projectData || a.pool != b.pool || a.rows.size() != b.rows.size()) return false;
    for (size_t i = 0; i < a.rows.size(); ++i)
        if (a.rows[i].file != b.rows[i].file || a.rows[i].path != b.rows[i].path || a.rows[i].full != b.rows[i].full) return false;
    return true;
}
inline bool absoluteLocal(const std::wstring& p) { return project_path_native::driveAbsolute(p) && p.size() <= kMaxFullPath && p.find(L'\0') == std::wstring::npos; }
inline void emitSource(FILE* f, const SourceFrame& a) {   // the 15 emit, path_source names the 16 route
    fprintf(f, "{\"complete\":%s,\"source_clip\":\"%llx\",\"original_file_collection\":\"%llx\",\"files\":[", tf(a.complete),
            static_cast<unsigned long long>(a.source), static_cast<unsigned long long>(a.collection));
    for (size_t i = 0; i < a.rows.size(); ++i) {
        const auto& r = a.rows[i];
        if (i) fputc(',', f);
        fprintf(f, "{\"index\":%zu,\"AudioFile\":\"%llx\",\"FPath\":\"%llx\",\"absolute_path\":", i,
                static_cast<unsigned long long>(r.file), static_cast<unsigned long long>(r.path));
        jwide(f, r.full.empty() ? nullptr : &r.full);
        fputs(",\"path_source\":\"FPath_composer_replica_3b16730_memory\",\"disk_contents_hash_verified\":false}", f);
    }
    fputs("],\"error\":", f); jstr(f, a.complete ? nullptr : a.error); fputc('}', f);
}
// What the Host reports about the explicit event (memory: the tree walk and the event's own fields).
struct TrackHop {
    uintptr_t track=0,parent=0;
    int cls=-1;
    bool operator==(const TrackHop& b) const { return track==b.track && parent==b.parent && cls==b.cls; }
};
struct EventView {
    std::vector<TrackHop> ancestors;
    bool found = false; uintptr_t event = 0, object = 0, track = 0, clip = 0;
    uintptr_t owner=0; uint32_t flags=0; int trackClass=-1;
    uint64_t signature = 0;   // the event's own stored fields + its tree place (two reads compare it)
    uint32_t path[kMaxPathDepth] = {}; unsigned depth = 0;
};
struct HistoryMark { bool ok = false; uintptr_t root = 0, history = 0, top = 0, redo = 0; uint64_t token = 0; bool busy = true; };
inline bool sameMark(const HistoryMark& a, const HistoryMark& b) {
    return a.ok && b.ok && !a.busy && !b.busy && a.root == b.root && a.history == b.history && a.top == b.top && a.redo == b.redo && a.token == b.token;
}
// The state token of the detail form is lane b1's (wr::audioEventToken); Host::stateToken answers it or names why not. Without
// b1 in the build the Host answers this text.
constexpr const char kStateTokenHook[] = "audio_event_state_token_not_in_this_build(needs_lane_b1_wr::audioEventToken)";

template <class H> void sourceFiles(FILE* f, const char* arg, H& h) {
    SourceRequest r;
    if (!parseSource(arg, r) || r.pid != h.pid()) {
        fputs("\"ok\":false,\"read_only\":true,\"error\":\"explicit_current_PID_root_path_Audio_event_identity_required\",\"host_calls_this_request\":0,\"host_verified_on_build\":false}", f);
        return;
    }
    const unsigned long long calls0 = h.hostCalls();
    const char* error = nullptr;
    HistoryMark before, middle, after;
    EventView target, closing;
    SourceFrame a, b;
    bool read = false, targetStable = false, historyStable = false;
    auto matches = [&](const EventView& d) {
        return d.found && d.event == r.event && d.object && d.track && d.clip &&
            d.depth == r.depth && d.depth && d.depth <= kMaxPathDepth &&
            !memcmp(d.path, r.path, r.depth * sizeof(r.path[0]));
    };
    if (const char* gate = h.sourceRefusal(r.root)) error = gate;
    else if (!h.historyMark(r.root, before) || !before.ok || before.root != r.root || before.busy) error = "known_idle_history_required";
    else if (const char* why = h.resolveEvent(r, target)) error = why;
    else if (!matches(target)) error = "Audio_target_membership_or_identity_changed";
    else {
        h.captureSource(before, target, a);
        if (!a.complete || a.source != target.clip) error = a.error ? a.error : "source_file_frame_invalid";
        else if (const char* next = h.sourceRefusal(r.root)) error = next;
        else if (!h.historyMark(r.root, middle) || !sameMark(before,middle)) error = "active_project_or_history_changed";
        else {
            // Check the original attachment locally around each call. No new full tree per file.
            h.captureSource(before, target, b);
            if (!b.complete || b.source != target.clip) error = b.error ? b.error : "source_file_frame_invalid";
            else if (!(read = sameSource(a,b))) error = "source_file_frame_changed";
            else if (h.resolveEvent(r, closing) || !matches(closing) || closing.object != target.object ||
                     closing.track != target.track || closing.signature != target.signature ||
                     closing.clip != target.clip || closing.owner != target.owner || closing.trackClass != target.trackClass ||
                     closing.flags != target.flags || closing.ancestors != target.ancestors)
                error = "Audio_target_membership_or_identity_changed";
            else targetStable = true;
        }
    }
    char token[65] = {}; const char* tokenWhy = nullptr;
    if (!error && r.detail && targetStable) tokenWhy = h.stateToken(r.root, r.event, token);
    if (!error) {
        historyStable = h.historyMark(r.root, after) && sameMark(before, after);
        if (!historyStable) error = "active_project_or_history_changed";
    }
    if (const char* prior=h.observationFailure()) error=prior;
    const bool ok = !error && read && targetStable && historyStable;
    if (!ok) { a.complete=false; a.error=error; a.rows.clear(); }
    fprintf(f, "\"ok\":%s,\"read_only\":true,\"live_event_source_file_path_join\":%s,\"two_source_file_frames_identical\":%s,"
               "\"target_audio_frame_unchanged\":%s,\"project_history_unchanged\":%s,\"project_graph_history_unchanged\":null,"
               "\"unrelated_project_content_observed\":false,\"observation_scope\":\"target_audio_source_and_project_history\","
               "\"event_id\":\"%llx\",\"source_files\":",
            tf(ok), tf(ok), tf(read), tf(targetStable), tf(historyStable), static_cast<unsigned long long>(r.event));
    emitSource(f, a);
    if (r.detail && ok) {
        // Formal seconds and clip statistics stay with the a9 profiles (kFormalProfile / kClipProfile): reported as
        // unavailable, never guessed. The token is b1's, or null with the reason.
        fprintf(f, ",\"active_root\":\"%llx\",\"detail\":{\"event_id\":\"%llx\",\"event_path\":[", static_cast<unsigned long long>(r.root),
                static_cast<unsigned long long>(r.event));
        for (unsigned i = 0; i < target.depth; ++i) fprintf(f, "%s%u", i ? "," : "", target.path[i]);
        fputs("],\"state_token\":", f); jstr(f, tokenWhy ? nullptr : token);
        fputs(",\"state_token_unavailable\":", f); jstr(f, tokenWhy);
        fputs(",\"source_sample_rate\":null,\"project_start_seconds\":null,\"project_end_seconds\":null,"
              "\"seconds_unavailable\":\"formal_audio_context_not_independently_enabled(a9 kFormalProfile)\","
              "\"Move_source_units_eligible\":false,\"Trim_source_units_eligible\":false}", f);
    }
    fprintf(f, ",\"file_hash_or_loaded_PCM_verified\":false,\"Pool_browser_membership_verified\":false,\"query_cache_maintenance_possible\":true,"
               "\"setter_called\":false,\"import_or_aggregate_created\":false,\"host_calls_this_request\":%llu,\"host_verified_on_build\":false,\"error\":",
            h.hostCalls() - calls0);
    jstr(f, r.detail && ok ? nullptr : error);
    fputc('}', f);
}

// ════════════════════════════ 2. the pool (E-A2 read; MAP §9 steps 1, 2, 4, 7) ════════════════════════════
// One project frame: history (memory) + project / pool / setup (memory). 15 pool_native::State + the history tops.
struct PoolState {
    uintptr_t project = 0, data = 0, arrangement = 0, setup = 0, pool = 0, tree = 0, rootRow = 0, audioRow = 0;
    uint32_t rate = 0; double pull = 0;
    bool operator==(const PoolState& b) const {
        return project == b.project && data == b.data && arrangement == b.arrangement && setup == b.setup && pool == b.pool &&
               tree == b.tree && rootRow == b.rootRow && audioRow == b.audioRow && rate == b.rate && pull == b.pull;
    }
};
struct Frame {
    bool ok = false; uintptr_t root = 0, history = 0, previous = 0, previousNode = 0, previousRedo = 0; uint64_t historyToken = 0;
    unsigned long long epoch = 0; PoolState pool; bool poolOk = false; const char* poolWhy = "not_read";
};
// Two ways to list the rows under the Audio folder row:
//  - the host's own row iterator, the route of 15 scanPool (level 2 and the import): BridgeHost::iterateRows;
//  - this memory walk (level 0, no host call). +0x30 of a row is a child CONTAINER; its +0x18 is the first child row. The 15
//    iterator constructor reads exactly that (0x480f808 mov rax,[row+0x30]; test; je; 0x480f811 mov rax,[rax+0x18]) and its 16
//    twin 0x35e0db0 has the same displacements. Taking +0x30 for a row is what refused the read twice on the real host
//    (R26 / R27b: pool_row_identity_mismatch at the first child). Next sibling +0x10 has static evidence only.
// The walk: depth first, parent +0x38 (each child's parent must be the row walked), clip +0x28, row vtable +0 exact. ONE bounded
// pass; a cycle, a foreign row, a broken parent link or the bound refuses it.
struct RowLayout { uintptr_t rowVt = 0, clipVt = 0; uint32_t next = 0x10, category = 0x20, clip = 0x28, child = 0x30, parent = 0x38; uint32_t clipPool = 0x188, first = 0x18; };
struct PoolRow {
    uintptr_t row=0, clip=0, clipPool=0;
    uint16_t depth=0;
    bool audioClip=false;
    // Incoming sibling or child, and the parent row index within this complete walk.
    uintptr_t predecessor=0;
    size_t ancestor=static_cast<size_t>(-1);
    bool fromHost=false;     // listed by the host's iterator: `parent` is what row+0x38 said, no sibling link was read
    uintptr_t parent=0;
    uint32_t refs=0;         // the clip's reference count (memory); 0 = no holder known, not read. Not part of sameRows
};
constexpr unsigned kPoolBound=8192;
constexpr const char kSourceLevelRefusal[]="source_file_reads_call_the_host_write_level_2_required";
constexpr size_t kAudioRoot=static_cast<size_t>(-1);
// First child row of `row`: 0 without a container or with an empty one.
template <class Read> bool firstChild(const Read& rd,const RowLayout& L,uintptr_t row,uintptr_t& out) {
    uintptr_t box=0; out=0;
    return rd(row+L.child,&box,sizeof(box)) && (!box || rd(box+L.first,&out,sizeof(out)));
}
template <class Read> const char* walkPool(Read rd, const RowLayout& L, uintptr_t audioRow, std::vector<PoolRow>& out,
                                          unsigned bound=kPoolBound) {
    out.clear();
    auto word=[&](uintptr_t a,uintptr_t& v){return rd(a,&v,sizeof(v));};
    uintptr_t vt=0;
    if (!audioRow || !word(audioRow,vt) || vt!=L.rowVt) return "pool_audio_row_identity_mismatch";
    std::vector<size_t> stack;
    uintptr_t prev=0,at=0;
    if (!firstChild(rd,L,audioRow,at)) return "pool_row_unreadable";
    for (;;) {
        if (!at) {
            if (stack.empty()) break;
            prev=out[stack.back()].row;
            stack.pop_back();
            if (!word(prev+L.next,at)) return "pool_row_unreadable";
            continue;
        }
        if (out.size()>=bound || out.size()>=kPoolBound) return "pool_census_bound_exceeded";
        uintptr_t rv=0,parent=0,clip=0,child=0;
        if (!word(at,rv) || rv!=L.rowVt) return "pool_row_identity_mismatch";
        const size_t index=stack.empty()?kAudioRoot:stack.back();
        if (!word(at+L.parent,parent) || parent!=(index==kAudioRoot?audioRow:out[index].row)) return "pool_row_parent_link_mismatch";
        if (!word(at+L.clip,clip) || !firstChild(rd,L,at,child)) return "pool_row_unreadable";
        PoolRow row;
        row.row=at; row.clip=clip; row.depth=static_cast<uint16_t>(stack.size()+1);
        row.ancestor=index; row.predecessor=prev;
        if (clip) {
            uintptr_t cv=0;
            if (!word(clip,cv)) return "pool_clip_unreadable";
            row.audioClip=cv==L.clipVt;
            if (row.audioClip && !word(clip+L.clipPool,row.clipPool)) return "pool_clip_unreadable";
        }
        out.push_back(row);
        if (child) {stack.push_back(out.size()-1);prev=0;at=child;continue;}
        prev=at;
        if (!word(prev+L.next,at)) return "pool_row_unreadable";
    }
    // A clip may stand in more than one row; only the wanted source must be unique, as on 15 (p0_headless_wav_import_pool.hpp:133: census()).
    std::vector<uintptr_t> rows;
    rows.reserve(out.size());
    for (const auto& r:out) rows.push_back(r.row);
    std::sort(rows.begin(),rows.end());
    if (std::adjacent_find(rows.begin(),rows.end())!=rows.end()) return "pool_row_listed_twice";
    return nullptr;
}
// Depth and ancestor index of rows listed by the host, from their parent words. The order is the host's; nothing is refused here
// (15 checks the row role and the clip only): a parent that is not in the list leaves depth 0 = unknown.
inline void placeRows(std::vector<PoolRow>& rows,uintptr_t audioRow) {
    std::unordered_map<uintptr_t,size_t> index; index.reserve(rows.size());
    for (size_t i=0;i<rows.size();++i) index.emplace(rows[i].row,i);
    std::vector<size_t> chain;
    for (size_t i=0;i<rows.size();++i) {
        chain.clear();
        size_t at=i; unsigned base=0; bool known=false;
        while (chain.size()<=rows.size()) {
            if (rows[at].depth) { base=rows[at].depth; known=true; break; }
            chain.push_back(at);
            if (rows[at].parent==audioRow) { known=true; break; }
            const auto up=index.find(rows[at].parent);
            if (up==index.end()) break;
            rows[at].ancestor=up->second; at=up->second;
        }
        if (known) for (size_t k=chain.size();k--;) rows[chain[k]].depth=static_cast<uint16_t>(++base);
    }
}
// A host-listed row right before / after a host call on its clip: the row role and the parent words up to the Audio row.
template <class Read> bool rowStillPlaced(Read rd,const RowLayout& L,uintptr_t audioRow,const std::vector<PoolRow>& rows,size_t at) {
    auto eq=[&](uintptr_t a,uintptr_t expected) { uintptr_t v=0;return rd(a,&v,sizeof(v)) && v==expected; };
    for (size_t left=rows.size();left && at<rows.size();--left) {
        const auto& r=rows[at];
        if (!r.row || !eq(r.row,L.rowVt) || !eq(r.row+L.parent,r.parent)) return false;
        if (r.parent==audioRow || r.ancestor==kAudioRoot) return true;
        at=r.ancestor;
    }
    return false;
}
struct PoolTarget { const std::vector<PoolRow>& rows; size_t at; };
template <class Read> bool stillAttached(Read rd,const RowLayout& L,uintptr_t audioRow,const PoolTarget& t) {
    auto eq=[&](uintptr_t a,uintptr_t expected) { uintptr_t v=0;return rd(a,&v,sizeof(v)) && v==expected; };
    if (!audioRow || !eq(audioRow,L.rowVt) || t.at>=t.rows.size()) return false;
    if (t.rows[t.at].fromHost) return rowStillPlaced(rd,L,audioRow,t.rows,t.at);
    auto current=t.at;
    unsigned remaining=t.rows[current].depth;
    while (remaining) {
        const auto& r=t.rows[current];
        if (r.depth!=remaining || !r.row || !eq(r.row,L.rowVt)) return false;
        const bool top=r.ancestor==kAudioRoot;
        if (!top && r.ancestor>=current) return false;
        uintptr_t parent=top?audioRow:t.rows[r.ancestor].row;
        if (!parent || !eq(r.row+L.parent,parent)) return false;
        if (r.predecessor) {
            if (r.predecessor==r.row || !eq(r.predecessor,L.rowVt) || !eq(r.predecessor+L.parent,parent) ||
                !eq(r.predecessor+L.next,r.row)) return false;
        } else { uintptr_t first=0; if (!firstChild(rd,L,parent,first) || first!=r.row) return false; }
        --remaining;
        if (top) return !remaining;
        current=r.ancestor;
    }
    return false;
}
inline bool sameRows(const std::vector<PoolRow>& a, const std::vector<PoolRow>& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i)
        if (a[i].row != b[i].row || a[i].clip != b[i].clip || a[i].clipPool != b[i].clipPool || a[i].depth != b[i].depth || a[i].audioClip != b[i].audioClip ||
            a[i].predecessor!=b[i].predecessor || a[i].ancestor!=b[i].ancestor || a[i].fromHost!=b[i].fromHost || a[i].parent!=b[i].parent) return false;
    return true;
}
// One pool clip's file identity for the census (the Host reads it: source files + clip statistics).
// stats: clip frames / rate (PAudioClip slots 67 / 68) and file bits / channels (AudioFile@16 slots 11 / 7). The AudioFile rate /
// frames getters (slots 8 / 9) are below the bar on 16 (sim 811 / 796, calls 4/4/3): never called; the clip-level pair replaces them.
struct ClipFacts { bool complete = false, statsRead = false; std::vector<std::wstring> paths; int64_t clipFrames = -1; float rate = 0; int bits = 0, channels = 0; };
struct Match { uintptr_t clip = 0, row = 0, parent = 0; };
// One clip's file list as the census keeps it: read ONCE per request through the host (count + getAt), afterwards compared in
// memory only (the clip's collection, each AudioFile, its FPath object).
struct ClipKey { uintptr_t clip = 0, collection = 0; std::vector<std::pair<uintptr_t, uintptr_t>> files; std::vector<std::wstring> paths; };
struct PoolIndex { struct Entry { ClipKey key; bool hit = false; }; std::wstring path; std::unordered_map<uintptr_t, Entry> known; };
// The 15 scanPool decision over the walked rows: a clip whose source file path equals the input (case-insensitive, as 15) is a hit
// only if it is the ONLY such clip, points back to this pool, has exactly one file and the same metadata; anything else refuses.
// A same name at another path is never a hit. One bounded pass.
template <class H> bool census(H& h, const Frame& fr, const wi::Input& in, Match& out, struct Cost& c);
template <class H> bool joined(H& h, const Frame& fr, const wi::Input& in, uintptr_t clip, struct Cost& c) {
    Match m; return clip && census(h, fr, in, m, c) && m.clip == clip;
}

// inspect_audio_pool_state:expected_pid=<dec>:expected_root=<hex>[:files=1]   (E-A2; level 0, memory only; files=1: level 2)
inline bool parsePoolRequest(const char* arg, uint32_t& pid, uintptr_t& root, bool& files) {
    files = false;
    if (!arg) return false;
    std::string_view in(arg);
    if (in.size() > 96) return false;
    const std::string_view tail = ":files=1";
    if (in.size() > tail.size() && in.substr(in.size() - tail.size()) == tail) { files = true; in.remove_suffix(tail.size()); }
    std::string_view v; uint64_t x = 0;
    if (!take(in, "expected_pid=", v, false) || !decimal(v, x, 0xffffffffull) || !x) return false;
    pid = static_cast<uint32_t>(x);
    if (!take(in, "expected_root=", v, true) || !lowerHex(v, x)) return false;
    root = static_cast<uintptr_t>(x);
    return true;
}
constexpr unsigned kPoolListed = 512;   // rows listed in one reply (the counts cover every row)
constexpr const char kPoolRecord[] = "audio_pool_read";
constexpr const char kPoolRefusal[] = "audio_pool_read_not_recorded(E-A2)";
constexpr const char kPoolResolver[] =
    "E-A2 on a sandbox copy at a visible screen: inspect_audio_pool_state (memory only) on a project with two audio files in the Pool, "
    "one in a subfolder; the row count, clip pointers, depths and (files=1, level 2) absolute paths equal the Pool window, PPool+0x138 equals "
    "the active project, project folder + \\Audio exists, the project rate equals the Project Setup dialog; then record audio_pool_read and a new build";

inline bool sameReadOwner(const Frame& a, const Frame& b) {
    return a.ok && b.ok && a.root && a.root == b.root && a.poolOk && b.poolOk && a.pool.pool &&
        a.pool == b.pool && a.history && a.history == b.history && a.historyToken == b.historyToken &&
        a.epoch == b.epoch && a.previous == b.previous && a.previousNode == b.previousNode &&
        a.previousRedo == b.previousRedo;
}
constexpr const char kAttachRefusal[] = "wav_pool_attach_not_independently_qualified";
constexpr const char kAttachResolver[] = "A verified Pool read does not qualify Cubase's add-to-Pool operation.";
// Which route listed the rows. A host without the member (the carried fakes) walks memory only.
template <class H> auto emitRowRoute(FILE* f, H& h, int) -> decltype(h.rowRoute(f)) { return h.rowRoute(f); }
template <class H> void emitRowRoute(FILE* f, H&, long) { fputs("\"rows_source\":\"memory_walk\",", f); }
// Fills PoolRow::refs. A host without the member (the carried fakes) reports none.
template <class H> auto references(H& h, const Frame& fr, std::vector<PoolRow>& rows, int) -> decltype(h.references(fr, rows)) { return h.references(fr, rows); }
template <class H> void references(H&, const Frame&, std::vector<PoolRow>&, long) {}
template <class H> void poolState(FILE* f, const char* arg, H& h) {
    uint32_t pid = 0; uintptr_t root = 0; bool files = false;
    if (!parsePoolRequest(arg, pid, root, files) || pid != h.pid()) {
        fputs("\"ok\":false,\"read_only\":true,\"observation\":\"E-A2\",\"error\":\"explicit_current_PID_and_root_required\",\"host_calls_this_request\":0,\"host_verified_on_build\":false}", f);
        return;
    }
    const auto calls0=h.hostCalls();
    Frame fr;
    const char* why=h.frame(root, fr);
    if (!why && !fr.poolOk) why=fr.poolWhy ? fr.poolWhy : "qualified_project_Pool_and_unity_pull_project_setup_required";
    if (!why && (fr.root!=root || !sameReadOwner(fr,fr))) why="incomplete_pool_or_history_identity";
    std::vector<PoolRow> a,b;
    if (!why) why=h.poolRows(fr,a);
    if (!why) why=h.poolRows(fr,b);
    const bool walked=!why && sameRows(a,b);
    if (!why && !walked) why="pool_rows_changed_between_walks";
    const bool releaseRows=!why && h.releaseRows();
    auto current=[&]() -> const char* {
        Frame now;
        if (const char* err=h.frame(root,now)) return err;
        return sameReadOwner(fr,now) ? nullptr : "active_project_history_or_pool_changed_during_read";
    };
    std::wstring folder;
    bool folderRead=false,folderExists=false;
    if (!why) {
        folderRead=h.audioFolder(fr,folder);
        folderExists=folderRead && h.directoryExists(folder);
    }
    const size_t n=std::min<size_t>(b.size(),kPoolListed);
    const char* filesWhy=nullptr;
    std::vector<ClipFacts> facts;
    size_t done=0;
    if (files && !why) {
        // Qualify the WHOLE census first. No calls through a clip from another Pool, even in row one.
        if (!releaseRows) why="pool_release_rows_not_qualified";
        for (const auto& r:b) if (!why && r.audioClip && (!r.row || !r.clip || r.clipPool!=fr.pool.pool))
            why="audio_clip_not_owned_by_this_pool";
        if (!why) why=current();
        if (!why) {
            filesWhy=h.sourceRefusal(root);
            // A W0 census can still report the memory-only portion. No fallback after starting the source read.
            if (filesWhy && strcmp(filesWhy,kSourceLevelRefusal)) why=filesWhy;
        }
        if (!why && !filesWhy) {
            facts.resize(n);
            for (size_t i=0; !why && i<n; ++i) {
                const PoolRow& r=b[i];
                if (!r.audioClip) continue;
                if ((why=h.userBusy()) || (why=current()) || (why=h.sourceRefusal(root))) break;
                auto& dst=facts[i];
                if (!h.poolFiles(fr,PoolTarget{b,i},dst) || !dst.complete || dst.paths.empty() || dst.paths.size()>kMaxFiles) {
                    why=h.observationFailure();
                    if (!why) why="pool_source_file_read_failed";
                    break;
                }
                for (const auto& path:dst.paths) if (!absoluteLocal(path)) { why="invalid_pool_source_path"; break; }
                if (!why) ++done;
            }
            if (!why) why=h.userBusy();
            if (!why) why=h.sourceRefusal(root);
            if (!why) why=current();
            if (!why && done) {
                // One final linear pass after native calls, never one whole-pool walk per clip.
                a.clear(); why=h.poolRows(fr,a);
                if (!why && !sameRows(a,b)) why="pool_rows_changed_during_source_read";
            }
        }
    }
    if (!why) why=current();
    if (!why) references(h,fr,b,0);
    if (files && why) filesWhy=why;
    const bool complete=files && !why && !filesWhy && n==b.size();
    fprintf(f,"\"files_complete\":%s,\"rows_with_paths_read\":%zu,\"paths_truncated\":%s,",
        files ? tf(complete) : "null", done,tf(files && !why && !filesWhy && n<b.size()));
    unsigned clips = 0, audioClips = 0, poolOk = 0, folders = 0;
    for (const auto& r : b) { if (r.clip) ++clips; else ++folders; if (r.audioClip) { ++audioClips; if (r.clipPool == fr.pool.pool) ++poolOk; } }
    fprintf(f, "\"ok\":%s,\"read_only\":true,\"observation\":\"E-A2\",\"record\":\"%s\",\"recorded_in_this_build\":%s,\"two_walks_identical\":%s,",
            tf(!why), kPoolRecord, tf(h.poolReadRecorded()), tf(walked));
    if (!why) {
        fprintf(f, "\"project\":{\"active_root\":\"%llx\",\"project_object\":\"%llx\",\"pool\":\"%llx\",\"pool_project_backlink_0x138_matches\":true,"
                   "\"project_sample_rate\":%u,\"pull_factor\":%.17g,\"audio_folder\":",
                static_cast<unsigned long long>(root), static_cast<unsigned long long>(fr.pool.project), static_cast<unsigned long long>(fr.pool.pool),
                fr.pool.rate, fr.pool.pull);
        jwide(f, folderRead ? &folder : nullptr);
        fprintf(f, ",\"audio_folder_exists\":%s},\"rows_total\":%zu,\"folder_rows\":%u,\"clip_rows\":%u,\"audio_clip_rows\":%u,"
                   "\"audio_clips_pointing_back_to_this_pool\":%u,\"bound\":%u,\"rows_listed\":%zu,\"rows\":[",
                tf(folderExists), b.size(), folders, clips, audioClips, poolOk, kPoolBound, std::min<size_t>(b.size(), kPoolListed));
        for (size_t i = 0; i < b.size() && i < kPoolListed; ++i) {
            const auto& r = b[i];
            fprintf(f, "%s{\"depth\":%u,\"row\":\"%llx\",\"clip\":", i ? "," : "", r.depth, static_cast<unsigned long long>(r.row));
            if (r.clip) fprintf(f, "\"%llx\",\"PAudioClip\":%s,\"clip_pool_is_this_pool\":%s", static_cast<unsigned long long>(r.clip), tf(r.audioClip), tf(r.audioClip && r.clipPool == fr.pool.pool));
            else fputs("null,\"PAudioClip\":false,\"clip_pool_is_this_pool\":false", f);
            if (r.audioClip && r.refs) fprintf(f, ",\"clip_references\":%u", r.refs);
            else if (r.audioClip) fputs(",\"clip_references\":null", f);   // its count reads 0: the clip is gone, or going
            if (i < facts.size() && r.audioClip) {
                fprintf(f, ",\"files_read\":%s,\"source_files\":%zu,\"absolute_paths\":[", tf(facts[i].complete), facts[i].paths.size());
                for (size_t k = 0; facts[i].complete && k < facts[i].paths.size(); ++k) { if (k) fputc(',', f); jwide(f, &facts[i].paths[k]); }
                fputc(']', f);
            }
            fputc('}', f);
        }
        fputs("],", f);
    }
    emitRowRoute(f, h, 0);
    fprintf(f, "\"release_rows_match_image\":%s,", tf(releaseRows));
    fputs("\"names_paths_rates\":", f);
    jstr(f, files && !filesWhy ? "paths_by_the_source_file_reads(level_2);_clip_rates_stay_with_a9_kClipProfile" : "not_read_by_the_memory_walk(add :files=1 at write level 2)");
    fputs(",\"files_unavailable\":", f); jstr(f, files ? filesWhy : nullptr);
    fprintf(f, ",\"pass_criteria\":\"rows, clip pointers, depths, paths equal the Pool window; backlink true; audio_folder_exists true; rate equals Project Setup; release_rows_match_image true\","
               "\"lifts_when_recorded\":[],\"separate_attach_qualification_required\":true,"
               "\"also_needs\":\"qualified native Pool attach, edit_object_acquisition and write level 11\",\"native_mutation_calls\":0,\"host_calls_this_request\":%llu,"
               "\"host_verified_on_build\":false,\"error\":", h.hostCalls() - calls0);
    jstr(f, why); fputc('}', f);
}

// ════════════════════════════ 3. the headless WAV import and its receipt (15 import / control) ════════════════════════════
struct Track { bool ok = false; uintptr_t ref = 0, object = 0; };
// held: a reference of ours is still to be decided. reused: it is the extra one on a clip that was in the Pool before. listed: the Pool lists the new
// clip, or that could not be read. withPool: the constructor reference of the new clip was left to the Pool.
struct Prepared { uintptr_t clip = 0; bool held = false, reused = false, attachTried = false, attached = false, listed = false, withPool = false; const char* why = nullptr; const char* answer = nullptr; };
// The clip's reference count after each step (memory; 0 = not read). Right after the attach the host holds the clip a few times more for a moment
// (3 seen, 2 after the request), so these numbers do not tell who owns what: the next Pool read does.
// left: what our release call answered. released: we made that call.
struct ClipRefs { unsigned prepared = 0, attached = 0, event = 0, submitted = 0, now = 0, left = 0; bool released = false; };
// How a new clip gets into the Pool. As shipped: the host's own caller of the attach (PProjectAccessor slot 20) and 15's checks.
// A trial request chooses each of the two by itself; 16 = what the build of window W2c did.
//   attach     15: the attach body itself with a null folder (p0_headless_wav_import_pool.hpp:166)   16: slot 20 with our own block
//   checks     15: the clip goes to the Audio row and the attach answers the clip (:165-166)          16: a return code only
// Differs from 15: the constructor reference of a new clip is not given back. The attach of 16 takes it over, it adds none. 15 gives back both
// of its own (p0_headless_wav_import_native.inc:322, 464, 475); on 16 that left the Pool row without a reference: the clip died with the undone
// entry (window W2e i-04, counts 1, 1, dead), while it lived where the reference stayed (W2d b-01, counts 2, 2, 1).
struct Variant { bool chosen = false, body = false, checks = true; };
inline bool takeVariant(std::string& wire, Variant& v) {   // false: an ending that is not exactly one of the four
    static constexpr const char* keys[] = {":trial_attach=", ":trial_checks="};
    const size_t at = wire.find(keys[0]);
    if (at == std::string::npos) return true;
    std::string_view in(wire); in.remove_prefix(at); bool as15[2] = {};
    for (int i = 0; i < 2; ++i) {
        const std::string_view key(keys[i]);
        if (in.substr(0, key.size()) != key) return false;
        in.remove_prefix(key.size());
        const auto value = in.substr(0, 2);
        if (value != "15" && value != "16") return false;
        as15[i] = value == "15"; in.remove_prefix(2);
    }
    if (!in.empty()) return false;
    v = Variant{true, as15[0], as15[1]}; wire.resize(at); return true;
}
struct Staged { uintptr_t event = 0, primary = 0; double rawStart = 0, rawLength = 0; bool made = false; };
struct Receipt {
    uint32_t pid = 0; uintptr_t root = 0; uint64_t id = 0;
    uintptr_t track = 0, event = 0, clip = 0;
    Frame frame;                                   // the plan's project frame (history tops + pool state)
    unsigned long long epoch = 0; uintptr_t history = 0, entry = 0, node = 0, previousNode = 0;   // epoch: the import request only
    EventView retainedEvent;   // observed on the original walk, never an authority for Undo
    uint64_t beforePeers = 0, afterPeers = 0;      // the tree projections before / after (tokens; the Host keeps the frames)
    std::wstring destination; BY_HANDLE_FILE_INFORMATION identity{}; Wave wave{};
    wchar_t label[96] = {};
    ClipRefs refs; Variant variant; const char* attachAnswer = nullptr; bool leased = false, withPool = false;   // leased: our extra reference on a reused clip, given back when the receipt is settled. withPool: the new clip's constructor reference, never given back
    unsigned trackChannels = 0; const char* trackChannelsWhy = nullptr;   // the target's channel count (reported; 0 = not read)
    double expectedStart = 0, expectedDuration = 0, rawStart = 0, rawLength = 0, observedStart = 0, observedEnd = 0;
    bool copyCreated = false, poolAttempted = false, poolCreated = false, poolConfirmed = false, submit = false, verified = false, undoAttempt = false;
    bool owned() const { return entry != 0; }
};
struct Cost {
    unsigned trees = 0, pools = 0, pathReads = 0; double treeMs = 0, poolMs = 0; std::chrono::steady_clock::time_point start;
    const char* kept = nullptr;   // a detached object this request could not release, by name
    PoolIndex index;              // the request's census index: dropped with the request
};
// The first census of a request reads every audio clip's file list once. Each later one walks the rows again (memory), compares
// every known clip in memory, asks the host only for clips that are new or differ (after our attach: one), and always re-reads
// the matched clip in full. So a request costs one host pass over the pool, and each answer still rests on a complete walk.
template <class H> bool census(H& h, const Frame& fr, const wi::Input& in, Match& out, Cost& c) {
    const auto t0 = std::chrono::steady_clock::now();
    ++c.pools; out = Match{};
    PoolIndex& ix = c.index;
    if (ix.path != in.path) { ix.known.clear(); ix.path = in.path; }
    std::vector<PoolRow> rows;
    bool ok = fr.poolOk && !h.poolRows(fr, rows);
    if (ok) {
        std::vector<const ClipKey*> known; std::vector<uintptr_t> ask; std::vector<char> same;
        for (const auto& r : rows) if (r.audioClip) {
            // Like poolState(files): validate all audio owners before using any clip.
            if (!r.row || !r.clip || r.clipPool != fr.pool.pool) { ok = false; break; }
            const auto it = ix.known.find(r.clip);
            if (it == ix.known.end()) ask.push_back(r.clip); else known.push_back(&it->second.key);
        }
        if (ok && !known.empty()) ok = h.clipsUnchanged(known, same) && same.size() == known.size();
        for (size_t i = 0; ok && i < known.size(); ++i) if (!same[i]) ask.push_back(known[i]->clip);
        std::vector<ClipKey> read;
        if (ok && !ask.empty()) { c.pathReads += unsigned(ask.size()); ok = h.clipKeys(ask, read) && read.size() == ask.size(); }
        for (size_t i = 0; ok && i < read.size(); ++i) {
            PoolIndex::Entry x; x.key = std::move(read[i]);
            for (const auto& p : x.key.paths) if (wi::equalPath(p, in.path)) x.hit = true;
            x.key.paths.clear();
            ix.known[ask[i]] = std::move(x);
        }
    }
    for (size_t i = 0; ok && i < rows.size(); ++i) {
        const PoolRow& r = rows[i];
        if (!r.audioClip) continue;
        const PoolIndex::Entry& x = ix.known[r.clip];
        if (!x.hit) continue;
        ClipFacts full;
        if (out.clip || r.clipPool != fr.pool.pool || x.key.files.size() != 1 || !h.clipFacts(r.clip, full, true) || !full.statsRead ||
            full.paths.size() != 1 || !wi::equalPath(full.paths[0], in.path) ||
            full.rate != float(in.wave.sample_rate) || full.clipFrames <= 0 || uint64_t(full.clipFrames) != in.wave.frames ||
            full.bits != int(in.wave.bits) || full.channels != int(in.wave.channels) || !in.stable()) { ok = false; break; }
        out = Match{r.clip, r.row, r.parent};
    }
    c.poolMs += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    if (!ok) out = Match{};
    return ok;
}
struct Engine {
    Receipt receipt; bool busy = false; Cost cost;
    std::vector<uintptr_t> parked;   // reused clips of receipts whose project was closed: our extra reference is given back by the next import request
    bool pending() const { return receipt.id != 0; }
};
// The 15 emit, key for key; the 16 members (host calls, verification) are appended before the closing brace.
inline void emit(FILE* f, const Engine& e, const Receipt* r, const char* error, bool ok, unsigned long long calls,
                 bool undone = false, bool released = false, bool unchanged = false, bool timing = true,
                 bool retainOnly = false, bool currentTop = false) {
    fprintf(f, "\"ok\":%s,\"submitted\":%s,\"effect_verified\":%s,\"pool_attachment_attempted\":%s,"
               "\"timeline_event_undone\":%s,\"receipt_released\":%s,\"file_deleted\":false,"
               "\"headless\":true,\"native_dialog_invoked\":false,\"automatic_retry\":false,\"prior_redo_present\":%s,",
            tf(ok), tf(r && r->submit), tf(ok && r && r->verified), tf(r && r->poolAttempted), tf(undone), tf(released), tf(r && r->frame.previousRedo));
    if (timing) {
        const double elapsed = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - e.cost.start).count();
        fprintf(f, "\"import_timing\":{\"until_reply_ms\":%.3f,\"tree_scans\":%u,\"tree_ms\":%.3f,\"pool_scans\":%u,\"pool_ms\":%.3f,"
                   "\"virtual_queries\":null,\"virtual_query_hits\":null,\"virtual_query_ms\":null},",
                elapsed, e.cost.trees, e.cost.treeMs, e.cost.pools, e.cost.poolMs);
    }
    fputs("\"pool_clip_state\":", f); jstr(f, r && r->poolConfirmed ? (r->poolCreated ? "created" : "reused") : nullptr);
    fputs(",\"dest_audio_path\":", f); jwide(f, r && !r->destination.empty() ? &r->destination : nullptr);
    fputs(",\"sample_rate\":", f);
    if (r && r->poolConfirmed) fprintf(f, "%u,\"bit_depth\":%u,\"source_channels\":%u,\"source_sample_format\":\"%s\"",
        r->wave.sample_rate, unsigned(r->wave.bits), unsigned(r->wave.channels), r->wave.format == 3 ? "float" : "pcm");
    else fputs("null,\"bit_depth\":null,\"source_channels\":null,\"source_sample_format\":null", f);
    fputs(",\"event_ref\":", f);
    if (r && r->verified && r->event) fprintf(f, "\"%llx\",\"start_seconds\":%.17g,\"end_seconds\":%.17g", static_cast<unsigned long long>(r->event), r->observedStart, r->observedEnd);
    else fputs("null,\"start_seconds\":null,\"end_seconds\":null", f);
    fputs(",\"receipt_id\":", f);
    if (r && r->id) fprintf(f, "%llu", static_cast<unsigned long long>(r->id)); else fputs("null", f);
    fprintf(f, ",\"project_audio_copy_created\":%s,\"native_history_owned\":%s,\"pool_clip_retained\":%s,\"recovery_kind\":",
            tf(r && r->copyCreated), tf(r && r->owned() && (!retainOnly || currentTop)), tf(ok && r && r->poolConfirmed));
    jstr(f, retainOnly ? (ok ? "verified_WAV_import_kept" : "WAV_receipt_not_released") :
            r && r->verified ? "native_event_undo_pool_clip_retained" : unchanged ? "no_timeline_event_preserved_observed_pool_state" : r ? "effect_unknown_no_automatic_undo" : nullptr);
    if (retainOnly) fputs(",\"retain_only\":true,\"timing_source\":\"original_import_readback\",\"native_undo_called\":false,\"native_undo_claimed\":false",f);
    fputs(",\"error\":", f); jstr(f, error);
    fputs(",\"target_track_channels\":", f);   // reported only: like 15, the import neither refuses nor changes a track's format
    if (r && r->trackChannels) fprintf(f, "%u", r->trackChannels); else fputs("null", f);
    fputs(",\"target_track_channels_unavailable\":", f); jstr(f, r && !r->trackChannels ? r->trackChannelsWhy : nullptr);
    if (r && (r->refs.prepared || r->leased || r->refs.released)) fprintf(f, ",\"clip_references\":{\"prepared\":%u,\"attached\":%u,\"event_made\":%u,\"submitted\":%u,\"now\":%u,\"after_our_release\":%u},\"our_clip_reference\":\"%s\",\"import_route\":{\"attach\":%d,\"checks\":%d,\"attach_answered\":\"%s\"}",
                                       r->refs.prepared, r->refs.attached, r->refs.event, r->refs.submitted, r->refs.now, r->refs.left,
                                       r->refs.released ? "released" : r->leased ? "held_until_the_receipt_is_settled" : r->withPool ? "stays_with_the_pool_clip" : r->poolAttempted ? "not_released" : "released",
                                       r->variant.body ? 15 : 16, r->variant.checks ? 15 : 16, r->attachAnswer ? r->attachAnswer : "not_asked");
    fprintf(f, ",\"pool_clip_path_reads\":%u,\"native_object_kept\":", e.cost.pathReads); jstr(f, e.cost.kept);
    fprintf(f, ",\"host_calls_this_request\":%llu,\"undo_route_16\":\"Edit|Undo command (host native)\",\"host_verified_on_build\":false}", calls);
}
inline void composeLabel(wchar_t (&out)[96], uint32_t pid, uint64_t id) { swprintf(out, 96, L"Codex WAV import %lu %llu", static_cast<unsigned long>(pid), static_cast<unsigned long long>(id)); }

template <class H> void import(FILE* f, Engine& e, const char* wire, H& h) {
    Receipt& receipt = e.receipt;
    const uint64_t id = h.requestId();
    const unsigned long long calls0 = h.hostCalls();
    auto calls = [&] { return h.hostCalls() - calls0; };
    auto fail = [&](const char* why) { e.cost.kept = h.kept(); emit(f, e, receipt.id == id && id ? &receipt : nullptr, why, false, calls()); };
    wi::Request op;
    Variant variant; std::string request(wire ? wire : "");
    if (h.variants() && !takeVariant(request, variant)) request.clear();
    if (!id || !wire || !wi::parse(request.c_str(), op) || op.pid != h.pid() || op.position > 1000000.0) {
        emit(f, e, nullptr, "explicit_native_WAV_PID_root_Audio_track_seconds_and_three_boolean_policies_required", false, calls()); return;
    }
    if (receipt.id) { emit(f, e, nullptr, "settle_existing_WAV_import_receipt_first", false, calls()); return; }
    if (op.rate || op.depth) { fail("headless_WAV_sample_conversion_not_supported"); return; }
    // ── 16: the named protections before any host call (level W11, E-A2 record, edit acquisition) ──
    if (h.importRefused(f)) return;   // printed by the Host in the 16 refusal shape (no host call was made)
    if (variant.body && !h.bodyOpen()) { fail("pool_attach_body_not_opened_in_this_build"); return; }
    h.releaseParked(e.parked);
    std::unique_ptr<unsigned char[]> buffer;
    if (op.copy && !(buffer = host16_audio_wav_copy::buffers())) { fail("WAV_import_or_readback_allocation_failed"); return; }   // before any host call
    std::wstring sourcePath;
    if (!h.sourcePath(op.sourceHex, sourcePath)) { fail("literal_local_absolute_WAV_source_required"); return; }
    wi::Input source;
    if (!source.open(sourcePath)) { fail("complete_nonreparse_local_RIFF_PCM16_or_PCM24_WAV_required"); return; }
    if (source.wave.channels > 2) { fail("mono_or_stereo_PCM_source_required_for_this_profile"); return; }
    Receipt plan;
    plan.variant = variant; plan.pid = op.pid; plan.root = op.root; plan.id = id; plan.track = op.track;
    if (h.frame(op.root, plan.frame) || h.otherPending()) { fail("qualified_idle_active_project_history_required"); return; }
    if (!plan.frame.poolOk) { fail("qualified_project_Pool_and_unity_pull_project_setup_required"); return; }
    plan.epoch = plan.frame.epoch; plan.history = plan.frame.history; plan.previousNode = plan.frame.previousNode;
    if (source.wave.sample_rate != plan.frame.pool.rate) {
        // Same answer as 15. The verified Pool owns the rate. No file, track or history effect yet.
        fprintf(f, "\"project_sample_rate\":%u,", unsigned(plan.frame.pool.rate));
        fail("WAV_sample_rate_differs_from_active_project_and_conversion_not_supported"); return;
    }
    Track target;
    if (!h.treeBefore(plan, e.cost) || !h.track(plan, op.track, target)) { fail("literal_existing_Audio_track_reference_required_no_fallback"); return; }
    if (!h.editable(target)) { fail("native_Audio_track_currently_not_editable_no_fallback"); return; }
    // 15 never reads the target's channel format: a mono file on a stereo track (or the reverse) is an ordinary Cubase import and the
    // track is not changed. 16 does the same and reports the count when the read is recorded (B-O1).
    plan.trackChannels = h.trackChannels(target, plan.trackChannelsWhy);
    if (const char* busy = h.userBusy()) { h.busyReply(f, busy); return; }   // yield to the user before the first effect
    const auto fresh = [&] { return h.fresh(plan, target, e.cost) && source.stable(); };
    if (!fresh() || h.otherPending()) { fail("active_Audio_target_or_project_changed_before_import"); return; }
    std::unique_ptr<wi::Input> copied;
    const wi::Input* media = &source;
    const char* error = nullptr;
    if (op.copy) {
        std::wstring folder;
        if (!h.audioFolder(plan.frame, folder)) { fail("native_project_Audio_destination_unavailable"); return; }
        receipt = plan;   // 15: a receipt exists while the copy may exist
        copied = host16_audio_wav_copy::copyAudio(source, folder, id, receipt.copyCreated, receipt.destination, error, buffer.get());
        if (!copied) {
            if (!receipt.copyCreated) receipt = Receipt{};
            fail(error ? error : "qualified_project_Audio_copy_failed"); return;
        }
        plan.copyCreated = receipt.copyCreated;
        if (!plan.copyCreated) receipt = Receipt{};
        media = copied.get();
    }
    plan.destination = media->path; plan.identity = media->identity; plan.wave = media->wave;
    plan.expectedStart = op.position;
    plan.expectedDuration = double(media->wave.frames) / double(media->wave.sample_rate);
    composeLabel(plan.label, op.pid, id);
    auto failBeforePool = [&](const char* why) { if (plan.copyCreated) receipt = plan; fail(why); };
    if (!fresh() || !media->stable() || h.otherPending()) { failBeforePool("target_or_source_changed_before_Pool_preflight"); return; }
    Match match;
    if (!census(h, plan.frame, *media, match, e.cost)) { failBeforePool("complete_unambiguous_project_Pool_Audio_census_required"); return; }
    Prepared detached;
    struct Lease { H& h; Prepared& p; ~Lease() { h.discard(p); } } lease{h, detached};   // 15: the caller's reference goes on every path
    if (match.clip) {   // our own reference, as on a new clip: the user may delete it from the Pool while the receipt is open
        if (!h.takeRef(match.clip)) { failBeforePool("existing_Pool_clip_reference_unavailable"); return; }
        plan.clip = detached.clip = match.clip; detached.held = detached.reused = true;   // from here on it goes back on every path
    } else {
        error = nullptr;
        if (!h.prepare(plan.destination, media->wave, detached, error)) {
            h.discard(detached);
            failBeforePool(error ? error : "exact_detached_PCM_clip_readback_required"); return;
        }
        plan.clip = detached.clip; plan.refs.prepared = h.clipRefs(detached.clip);
    }
    auto unchangedChoice = [&] { Match again; return census(h, plan.frame, *media, again, e.cost) && again.clip == match.clip && again.row == match.row; };
    if (!fresh() || h.otherPending() || !media->stable() || !unchangedChoice()) {
        h.discard(detached);
        failBeforePool("target_or_Pool_changed_after_detached_clip_preflight"); return;
    }
    // The receipt is set before the first native mutation (the attach). A failed readback never permits a retry.
    receipt = plan;
    if (match.clip) {
        receipt.leased = true; detached.held = false;
        if (!joined(h, plan.frame, *media, plan.clip, e.cost)) { fail("existing_Pool_clip_path_or_identity_not_joined"); return; }
    } else {
        receipt.poolAttempted = true;
        Match placed;
        const bool answered = h.attach(plan.frame, detached, variant);
        const bool read = detached.attachTried && census(h, plan.frame, *media, placed, e.cost);
        const bool attached = answered && read && placed.clip == plan.clip && (!variant.checks || placed.parent == plan.frame.pool.audioRow);
        receipt.attachAnswer = detached.answer;
        receipt.refs.attached = receipt.refs.now = h.clipRefs(plan.clip);
        detached.listed = detached.attachTried && (!read || placed.clip == plan.clip);
        h.discard(detached, &receipt.refs);   // gives our reference back only when the clip did not reach the Pool
        receipt.withPool = detached.withPool;
        if (!attached) { fail(detached.why ? detached.why : "native_Pool_attachment_or_independent_readback_unverified_no_timeline_submit"); return; }
        receipt.poolCreated = true;
    }
    receipt.poolConfirmed = true;
    Staged staged;
    if (!fresh() || h.otherPending() || !h.makeEvent(receipt, target, op.position, media->wave, staged)) {
        fail("native_audio_event_or_absolute_seconds_unverified_no_timeline_submit"); return;
    }
    receipt.refs.event = h.clipRefs(receipt.clip);
    receipt.event = staged.event; receipt.rawStart = staged.rawStart; receipt.rawLength = staged.rawLength;
    if (const char* why = h.stage(receipt, target, staged)) { fail(why); return; }   // aggregate mode 0 + Add (the host owns the event)
    if (!fresh() || h.otherPending() || !joined(h, plan.frame, *media, plan.clip, e.cost) || !h.originalHistory(receipt)) {
        h.abandonStage();
        fail("queued_event_project_Pool_or_owner_changed_no_timeline_submit"); return;
    }
    receipt.submit = true;   // set BEFORE Submit: an unclear submit is reconciled by reading, never resent
    if (!h.submit(receipt)) {   // the Host's precommit refused: Submit was certainly not called (the aggregate is released)
        receipt.submit = false;
        fail("queued_event_project_Pool_or_owner_changed_no_timeline_submit"); return;
    }
    h.adoptTop(receipt);
    if (receipt.owned()) receipt.refs.submitted = receipt.refs.now = h.clipRefs(receipt.clip);   // the event in the project holds it
    uint64_t firstAfter = 0;   // two independent after-reads, equal (15: after == independent)
    if (h.owned(receipt, true) && h.observed(receipt, e.cost) && (firstAfter = receipt.afterPeers, h.observed(receipt, e.cost)) &&
        receipt.afterPeers == firstAfter && joined(h, plan.frame, *media, plan.clip, e.cost) && h.poolMatches(receipt) && h.owned(receipt, true)) {
        receipt.verified = true;
        h.noteVerified(receipt);
    }
    e.cost.kept = h.kept();
    emit(f, e, &receipt, receipt.verified ? nullptr : "submitted_WAV_import_event_or_native_history_unverified", receipt.verified, calls());
}

enum class Action { Retain, Undo, Reconcile };
// 15 `receipt = {}`: our extra reference on a reused clip goes back with the receipt; that of a new clip is the Pool's (see Variant). Called before the reply, so that the reply can say so.
template <class H> void settle(H& h, Engine& e) { if (e.receipt.leased) h.releaseLease(e.receipt); e.cost.kept = h.kept(); }
template <class H> void control(FILE* f, Engine& e, const char* wire, Action action, H& h) {
    Receipt& receipt = e.receipt;
    const unsigned long long calls0 = h.hostCalls();
    auto calls = [&] { return h.hostCalls() - calls0; };
    wi::Control op;
    if (!wire || !wi::parse(wire, op) || op.pid != h.pid() || !receipt.id || op.root != receipt.root || op.receipt != receipt.id) {
        emit(f, e, nullptr, "exact_WAV_receipt_PID_root_and_receipt_id_required", false, calls()); return;
    }
    if (h.controlRefused(f, action == Action::Undo)) return;   // 16: level W11 + host-call protections (printed by the Host): the readback calls the host
    if (action == Action::Retain) {
        // The import already verified its own Submit, event, file and Pool.
        // Never adopt an entry, rebase a pending Undo, or claim a later edit.
        bool top=false;
        const bool keep=receipt.pid==op.pid && receipt.submit && receipt.verified && receipt.poolConfirmed &&
            !receipt.undoAttempt && receipt.owned() && receipt.node && !h.otherPending() && h.retainTarget314(receipt,top);
        if (keep) settle(h,e);
        emit(f,e,&receipt,keep ? nullptr : "verified_WAV_receipt_or_current_target_not_confirmed",keep,calls(),
             false,keep,false,true,true,keep && top);
        if (keep) receipt=Receipt{};
        return;
    }
    if (!h.sameProject(receipt) || h.otherPending() || !h.poolMatches(receipt)) {
        emit(f, e, &receipt, "WAV_receipt_not_in_its_original_project_or_history_changed", false, calls()); return;
    }
    wi::Input source;
    const bool sourceAvailable = !receipt.destination.empty() && source.open(receipt.destination) && wi::sameFile(source.identity, receipt.identity);
    const bool poolVerified = sourceAvailable && receipt.clip && joined(h, receipt.frame, source, receipt.clip, e.cost) && h.poolMatches(receipt);
    auto observed = [&] { return poolVerified && h.owned(receipt, true) && h.observed(receipt, e.cost) && h.poolMatches(receipt) && h.owned(receipt, true); };
    if (action == Action::Reconcile) {
        if (receipt.undoAttempt && poolVerified && h.owned(receipt, false) && h.treeIsBefore(receipt, e.cost) && h.poolMatches(receipt) && h.owned(receipt, false)) {
            settle(h, e); emit(f, e, &receipt, nullptr, true, calls(), true, true);
            receipt = Receipt{}; return;
        }
        if (receipt.submit && !receipt.owned()) h.adoptTop(receipt);
        if (!receipt.undoAttempt && observed()) {
            receipt.poolConfirmed = true;
            if (receipt.poolAttempted) receipt.poolCreated = true;
            receipt.verified = true;
            h.noteVerified(receipt);
            emit(f, e, &receipt, nullptr, true, calls()); return;
        }
        if (!receipt.undoAttempt && h.originalHistory(receipt) && h.treeIsBefore(receipt, e.cost) && h.originalHistory(receipt)) {
            Match leftover;
            const bool knownPool = !receipt.poolAttempted || (sourceAvailable && census(h, receipt.frame, source, leftover, e.cost) && (!leftover.clip || leftover.clip == receipt.clip));
            if (knownPool && h.poolMatches(receipt)) {
                receipt.poolConfirmed = receipt.poolConfirmed || bool(leftover.clip);
                receipt.poolCreated = receipt.poolCreated || (receipt.poolAttempted && bool(leftover.clip));
                settle(h, e); emit(f, e, &receipt, nullptr, true, calls(), false, true, true);
                receipt = Receipt{}; return;
            }
        }
        emit(f, e, &receipt, "WAV_import_effect_not_reconciled_no_native_retry", false, calls()); return;
    }
    if (!receipt.verified || receipt.undoAttempt || !observed() || !h.treeIsAfter(receipt, e.cost)) {
        emit(f, e, &receipt, "owned_WAV_history_current_event_and_exact_Pool_readback_required", false, calls()); return;
    }
    if (const char* busy = h.userBusy()) { h.busyReply(f, busy); return; }   // yield to the user: nothing called, receipt kept
    receipt.undoAttempt = true;   // set BEFORE the native step: an unclear undo is reconciled, never repeated
    bool called = true;
    const bool native = h.undo(receipt, called);
    if (!called) {   // 16 only: the command route refused before the host's Undo. Nothing happened: the receipt stays usable
        receipt.undoAttempt = false;
        emit(f, e, &receipt, "native_undo_not_called_receipt_kept_retry_later", false, calls()); return;
    }
    receipt.refs.now = receipt.leased || (native && h.owned(receipt, false)) ? h.clipRefs(receipt.clip) : 0;   // we or the undone entry hold it
    const bool restored = native && h.owned(receipt, false) && h.treeIsBefore(receipt, e.cost) &&
                          joined(h, receipt.frame, source, receipt.clip, e.cost) && h.poolMatches(receipt) && h.owned(receipt, false);
    if (restored) settle(h, e);
    emit(f, e, &receipt, restored ? nullptr : "native_WAV_undo_event_or_retained_Pool_clip_unverified", restored, calls(), restored, restored);
    if (restored) receipt = Receipt{};
}

// ════════════════════════════ routing (the one 16 route; the bridge's writeDispatch calls dispatch) ════════════════════════════
inline bool owns(const char* op, size_t n) {
    return opIs(op, n, "inspect_audio_event_source_files") || opIs(op, n, "inspect_wav_file_preflight") || opIs(op, n, "inspect_audio_pool_state") ||
           opIs(op, n, "import_wav_to_track_headless") || opIs(op, n, "retain_wav_import") || opIs(op, n, "undo_wav_import") || opIs(op, n, "reconcile_wav_import");
}
template <class H> void dispatch(FILE* f, Engine& e, const char* op, size_t n, H& h) {
    const char* args = argsOf(op, n);
    if (opIs(op, n, "inspect_audio_event_source_files")) return sourceFiles(f, args, h);
    if (opIs(op, n, "inspect_audio_pool_state")) return poolState(f, args, h);
    if (opIs(op, n, "inspect_wav_file_preflight")) return h.preflight(f, op[n] == ':' ? args : nullptr);   // the 15 operation, unchanged
    // the import and its receipts: one at a time on the serving thread; allocation failures as on 15
    if (e.busy) { emit(f, e, nullptr, "owning_native_project_thread_required", false, 0, false, false, false, false); return; }
    struct Busy { bool& b; explicit Busy(bool& x) : b(x) { b = true; } ~Busy() { b = false; } } guard(e.busy);
    struct Index { Cost& c; ~Index() { c.index = PoolIndex{}; } } index{e.cost};
    e.cost = Cost{}; e.cost.start = std::chrono::steady_clock::now();
    const bool importing = opIs(op, n, "import_wav_to_track_headless");
    try {
        if (importing) import(f, e, args, h);
        else control(f, e, args, opIs(op, n, "retain_wav_import") ? Action::Retain : opIs(op, n, "undo_wav_import") ? Action::Undo : Action::Reconcile, h);
    } catch (const std::bad_alloc&) {
        emit(f, e, importing && e.receipt.id == h.requestId() && e.receipt.id ? &e.receipt : nullptr, "WAV_import_or_readback_allocation_failed", false, 0);
    } catch (const std::length_error&) {
        emit(f, e, importing && e.receipt.id == h.requestId() && e.receipt.id ? &e.receipt : nullptr, "WAV_import_or_readback_size_not_representable", false, 0);
    }
}
}  // namespace host16_audio_import
