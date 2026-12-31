#pragma once
// R19-I (2026-12-22): the ONE implementation of the gate kind "fixed-address function" (from R18-A pass 3; replaces the
// lane-local versions). Rows: host16_fixed_profile.hpp, generated and qualified by tools/gen_fixed_rows16.py. NOT host-verified.
//
// A fixed-address target is a non-virtual host function the bridge calls by its RVA (the 16 exe has no ASLR relocation of
// code: DllCharacteristics 0x8120). There is no object, class or vtable to check, so the conjunction is:
//   1. the row exists (id lookup in the generated table);
//   2. base + rva and the whole body window lie in the image's executable section;
//   3. the WHOLE prologue (every byte up to the first call / jmp, 8..32 bytes) equals the pinned bytes;
//   4. the FNV-1a 64 of the body window (<= kMaxBody bytes, the generator's fn_end rule) equals the pinned digest;
//   5. the bar (meetsBar): similarity with the 15 body >= 800 permille, equal call counts, every call aligned, and a direct
//      call closure that is walked completely (red-line reach: below) -- or, for a function new in 16, a recorded live observation.
// The RED LINE ranges are not in this file: the generator walks the closure (no range literal appears in code); the static test
// recomputes every row. closureClean = walked completely, and either nothing on it is the product-feature query or the function
// is an ordinary host function that performs that query itself exactly as its 15 twin does (redReach16 && redReach15). User
// decision 2026-12-22: such a function may be called; the query itself is never a call target, never read, never changed.
#include <stdint.h>
#include <string.h>
#include "host16_trial.hpp"

namespace host16 { namespace fixed {

// Evidence of a row (R19-I). StaticMatch15: the numbers of the bar, recomputed from the two exe files by the generator.
// Only16: the function is new in 16; NO static number can enable it, only a recorded live observation (liveRecord names it).
enum class Evidence : unsigned char { StaticMatch15, Only16, PairedHost16 };
struct FixedTarget {
    const char* id; uintptr_t rva; const char* prologueHex; uint32_t bodyLength; uint64_t bodyFnv; uintptr_t rva15;
    uint32_t similarityPermille, calls16, calls15, callsAligned, closureFunctions; bool closureClean;
    Evidence evidence; const char* liveRecord; bool callable; const char* blocker; unsigned rung; bool redReach16 = false, redReach15 = false;
};
constexpr uint32_t kMaxBody = 1024, kMinSimilarity = 800;
constexpr size_t kMinPrologue = 5, kMaxPrologue = 32;   // R19-I: 5 = a whole body shorter than 16 bytes is pinned entirely
// The bar, from the row's own numbers (so a hand-edited "callable" does not compile).
// No change to the static threshold. Each independently observed pair is qualified
// with its original measured discrepancy, exact two-build signature and record.
// Nothing can opt in via a flag, similarity score, free-form label, or slot number.
constexpr bool equalLiveTag(const char* x, const char* y) {
    if (!x || !y) return false;
    for (; *x && *x == *y; ++x,++y) {}
    return *x == *y;
}
constexpr bool recordedPair(const FixedTarget& t) {
    if (equalLiveTag(t.id,"g.methods.stretch"))
        return t.evidence == Evidence::PairedHost16 && t.closureClean && !t.redReach16 && !t.redReach15 &&
            equalLiveTag(t.liveRecord,"cluster199a/023-026") && t.rung == 11 &&
            t.rva == 0x22366a0 && t.rva15 == 0x1b7a270 && t.bodyLength == 2155 &&
            t.bodyFnv == 0xc932019ecc5a3ce9ull && equalLiveTag(t.prologueHex,"10:56b5ce066071a799cd8b2ea4c52ee266df523c17b57dac885e70c116ed50fbfd") &&
            t.similarityPermille == 940 && t.calls16 == 83 && t.calls15 == 84 &&
            t.callsAligned == 82 && t.closureFunctions == 128;
    return t.evidence == Evidence::PairedHost16 && t.closureClean && !t.redReach16 && !t.redReach15 &&
        equalLiveTag(t.id,"fold.move") && equalLiveTag(t.liveRecord,"test169d/027,030,044-045,049-053") &&
        t.rva == 0x35df8a0 && t.rva15 == 0x46abb50 && t.bodyLength == 183 &&
        t.bodyFnv == 0x0f8437ad04757f45ull && equalLiveTag(t.prologueHex,"10:30404ffad987f18e90a857bfac6d3309599cb6b3b94d47e6718d3f5d11689055") &&
        t.similarityPermille == 915 && t.calls16 == 8 && t.calls15 == 8 && t.callsAligned == 7 &&
        t.closureFunctions == 1 && t.rung == 0;
}
constexpr bool meetsBar(const FixedTarget& t) {
    if (t.evidence == Evidence::PairedHost16) return recordedPair(t);
    return t.closureClean && (!t.redReach16 || (t.redReach15 && t.evidence == Evidence::StaticMatch15)) && (t.evidence == Evidence::Only16 ? t.liveRecord != nullptr && !t.rva15
                              : t.rva15 && t.similarityPermille >= kMinSimilarity && t.calls16 == t.calls15 && t.callsAligned == t.calls16);
}
template <size_t N> constexpr bool everyRowMeetsItsBar(const FixedTarget (&rows)[N]) {
    for (size_t i = 0; i < N; ++i) if (rows[i].callable ? !meetsBar(rows[i]) || rows[i].blocker : !rows[i].blocker) return false;
    return true;
}

// Whether a row may be called at all (its data, not the live bytes). The offline harness may exercise the code behind a
// refused row through HOST16_FIXED_TEST_ALLOW(id); the macro is defined nowhere in the native tree.
inline bool usable(const FixedTarget& t) {
#ifdef HOST16_FIXED_TEST_ALLOW
    if (HOST16_FIXED_TEST_ALLOW(t.id)) return true;
#endif
    return t.callable && meetsBar(t);
}

struct FixedResult { bool ok = false; const char* why = "not_checked"; bool codeOk = false, prologueOk = false, bodyOk = false, barOk = false; };

inline uint64_t fnv(const unsigned char* p, size_t n) {
    uint64_t h = 0xcbf29ce484222325ull;
    for (size_t i = 0; i < n; ++i) { h ^= p[i]; h *= 0x100000001b3ull; }
    return h;
}
template <size_t N> inline const FixedTarget* find(const FixedTarget (&rows)[N], const char* id) {
    for (const auto& r : rows) if (id && !strcmp(r.id, id)) return &r;
    return nullptr;
}
// Code(a) -> bool: a is inside the image's executable section. Read(a, out, n) -> bool: a guarded memory read.
template <class Code, class Read>
inline FixedResult check(uintptr_t base, const FixedTarget* t, Code code, Read read) {
    FixedResult r;
    if (!t) { r.why = "fixed_target_not_in_table"; return r; }
    unsigned char want[kMaxPrologue] = {}; size_t n = 0;
    const char* h = t->prologueHex;
    const bool lengthOk = ::compat16::length(h, sizeof(want), n);
    if (!lengthOk || n < kMinPrologue || (n < 8 && n != t->bodyLength) || !t->bodyLength || t->bodyLength > kMaxBody || n > t->bodyLength) { r.why = "fixed_target_row_malformed"; return r; }
    const uintptr_t at = base + t->rva;
    r.codeOk = base && t->rva && code(at) && code(at + t->bodyLength - 1);
    if (!r.codeOk) { r.why = "fixed_target_not_in_image_code"; return r; }
    unsigned char got[kMaxPrologue] = {};
    r.prologueOk = read(at, got, n) && ::compat16::matches(t->prologueHex, got, n);
    if (!r.prologueOk) { r.why = "fixed_target_prologue_mismatch"; return r; }
    static unsigned char body[kMaxBody];   // single-threaded use (the serving thread / the test)
    r.bodyOk = read(at, body, t->bodyLength) && fnv(body, t->bodyLength) == t->bodyFnv;
    if (!r.bodyOk) { r.why = "fixed_target_body_digest_mismatch"; return r; }
    r.barOk = usable(*t);
    if (!r.barOk) { r.why = t->blocker ? t->blocker : "fixed_target_below_bar"; return r; }
    r.ok = true; r.why = nullptr;
    return r;
}

}}  // namespace host16::fixed
