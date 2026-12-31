#pragma once
// P6. Only the published track_view_visibility grammar from track-view-visibility.inc:14-35.
// No incoming function, offset, HWND, object address or opaque expression is ever dispatched.
#include <stddef.h>
#include <stdint.h>
#include <string.h>
namespace host16_track_management {
enum class Scope : unsigned char { All, Selection, Tracks };
struct ScopeRoot { uint32_t pid; uintptr_t root; };
struct View { ScopeRoot id; Scope scope; bool expand; unsigned count; };
inline bool take(const char*& p, const char* word) {
    const size_t n = strlen(word);
    if (!p || strncmp(p, word, n)) return false;
    p += n; return true;
}
template<class T> inline bool positive(const char*& p, unsigned base, T& dst) {
    if (!p || !*p || *p == '0') return false;
    const char* old = p;
    T x = 0;
    for (;; ++p) {
        const unsigned d = *p >= '0' && *p <= '9' ? *p - '0' :
                           (*p >= 'a' && *p <= 'f' ? *p - 'a' + 10 : 16);
        if (d >= base) break;
        if (x > (static_cast<T>(~T{0}) - d) / base) return false;
        x = x * base + d;
    }
    dst = x;
    return p != old;
}
inline bool root(const char*& p, ScopeRoot& r) {
    return take(p,"expected_pid=") && positive(p,10,r.pid) &&
           take(p,":expected_root=") && positive(p,16,r.root);
}
inline bool single(const char* p, ScopeRoot& r, uintptr_t& ref) {
    return root(p,r) && take(p,":track_ref=") && positive(p,16,ref) && !*p;
}
template<size_t N> inline bool idSet(const char*& p, uintptr_t (&a)[N], unsigned& n) {
    n = 0;
    for (;;) {
        uintptr_t x = 0;
        if (n == N || !positive(p,16,x) || (n && x <= a[n-1])) return false;
        a[n++] = x;
        if (!take(p,",")) return true;
    }
}
template<size_t N> inline bool view(const char* p, View& q, uintptr_t (&ids)[N]) {
    q.count = 0;
    if (!root(p,q.id) || !take(p,":action=")) return false;
    if (take(p,"expand_folder")) q.expand = true;
    else if (take(p,"collapse_folder")) q.expand = false;
    else return false;
    if (!take(p,":scope=")) return false;
    if (take(p,"all")) q.scope = Scope::All;
    else if (take(p,"selection")) q.scope = Scope::Selection;
    else if (take(p,"tracks:tracks=")) {
        q.scope = Scope::Tracks;
        if (!idSet(p,ids,q.count)) return false;
    } else return false;
    return !*p;
}
inline bool contains(const uintptr_t* a, unsigned n, uintptr_t ref) {
    unsigned first = 0, last = n;
    while (first < last) {
        const unsigned mid = first + ((last - first) >> 1);
        if (a[mid] < ref) first = mid + 1; else last = mid;
    }
    return first < n && a[first] == ref;
}
inline bool expanded(uint32_t flags) { return (flags & 0x200u) != 0; }
inline bool sameFlag(bool aRead, uint32_t a, bool bRead, uint32_t b) {
    return aRead && bRead && expanded(a) == expanded(b);
}
struct Row { unsigned at; bool before, after, attempted, reread; const char* error; };
struct Result {
    unsigned count, attempted, changed;
    const char* error;
};
// A pure, bounded planner. The adapter provides the existing 16 track snapshot plus guarded,
// independently qualified host methods. No id is accepted on the basis of its bit pattern.
template<size_t N, class Env> inline void apply(const View& q, const uintptr_t (&ids)[N],
                                                Row (&rows)[N], Result& r, Env& env) {
    r = Result{};
    if (q.count > N || !env.size() || env.size() > N) { r.error = "track_tree_unavailable"; return; }
    if (q.scope == Scope::Tracks && !q.count) { r.error = "specified_track_required"; return; }
    // Resolve ALL rows before doing any work. The walk already enforces distinct objects.
    for (unsigned i=1; i < env.size(); ++i) {
        if (!env.position(i)) continue;
        if (q.scope == Scope::Tracks && !contains(ids,q.count,env.ref(i))) continue;
        if (!env.knownTrack(i)) { r.error = "target_track_class_or_identity_unavailable"; return; }
        if (!env.folder(i)) {
            if (q.scope == Scope::Tracks) { r.error = "not_a_folder"; return; }
            continue;
        }
        if (q.scope == Scope::Selection) {
            if (!env.selectionKnown(i)) { r.error = "target_track_selection_unavailable"; return; }
            if (!env.selected(i)) continue;
        }
        Row& row = rows[r.count++]; row = Row{}; row.at = i;
        if ((row.error = env.prepare(i,row.before)) != nullptr) { r.error = row.error; return; }
        row.after = row.before;
    }
    if (q.scope == Scope::Tracks && q.count != r.count) {
        r.error = "specified_track_no_longer_exists_refresh_project_overview"; return;
    }
    for (unsigned j=0;j<r.count;++j) {
        Row& row = rows[j];
        if ((row.error=env.guard(row.at,row.before)) != nullptr) { r.error=row.error; break; }
        if (row.before != q.expand) {
            row.attempted = true;
            ++r.attempted;
            if ((row.error = env.set(row.at,q.expand)) != nullptr) { r.error = row.error; break; }
        }
        if ((row.error = env.verify(row.at,row.after)) != nullptr) { r.error = row.error; break; }
        if (row.after != q.expand) { r.error = row.error = "native_folder_state_unconfirmed"; break; }
    }
    // One fresh tree at completion, never a full-tree scan per folder. No retries, no rollback
    // of a UI operation after a reentrant edit or a user takeover.
    if (const char* why = env.finish()) { if (!r.error) r.error = why; return; }
    for (unsigned j=0; j<r.count; ++j) {
        Row& row = rows[j];
        if (const char* why = env.readFinal(row.at,row.after)) {
            if (!r.error) r.error = why;
            if (!row.error) row.error = why;
            continue;
        }
        row.reread = true;
        if (row.before != row.after) ++r.changed;
        if (row.after != q.expand && !r.error) r.error = row.error = "native_folder_state_unconfirmed";
    }
}
} // namespace host16_track_management
