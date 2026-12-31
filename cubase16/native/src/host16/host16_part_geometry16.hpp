#pragma once
// MIDI Part geometry besides the move (lane "partgeo"): slip, and the two sizing modes of the arrow tool on both edges. Data and arithmetic.
// 15 reference: baseline-D156/native/part-geometry-core.inc (plan, stage, effect), sizing-moves-left-native.inc, sizing-moves-right-native.inc,
// normal-left-native-stage.inc, part-geometry-batch-operation.inc (grammar, reply).
#include <cmath>
#include <cstring>
#include <cstdint>
#include "host16_part_geometry16_rows.hpp"
namespace host16_part_geometry {
namespace rows = host16::part_geometry_profile;
// Each opens after its own live items (docs/live-checklist.md). No request can change them.
// W2e/p-04 G1..G6 and G9. Resize uses the existing edge commands. Slip uses the guarded Part slot only.
constexpr bool kResize = true;
constexpr bool kSlip = true;
#ifdef HOST16_PART_RESIZE_TEST_OPEN
inline bool testResize() { return HOST16_PART_RESIZE_TEST_OPEN(); }
#else
constexpr bool testResize() { return false; }
#endif
#ifdef HOST16_PART_SLIP_TEST_OPEN
inline bool testSlip() { return HOST16_PART_SLIP_TEST_OPEN(); }
#else
constexpr bool testSlip() { return false; }
#endif
inline const host16::fixed::FixedTarget* row(const char* id) { return host16::fixed::find(rows::kFixed, id); }
inline bool resizeOpen() { return kResize || testResize(); }
// The original fixed row remains below the bar. It is NEVER called. W2e used kSetOffset on
// the actual Part, with fgate and ftarget checking the live class, vtable, slot and body.
// Reject a changed mapping until the observation is requalified for that build.
inline bool qualifiedSlipSlot() {
    const auto& slot = rows::kSetOffset[0];
    const auto* prior = row("g.part.setOffset");
    return prior && prior->closureClean && !prior->redReach16 && !prior->redReach15 &&
           slot.id && !std::strcmp(slot.id, prior->id) && slot.role == host16::calls::Role::Call &&
           slot.callable && !slot.blocker && slot.confidence == host16::Confidence::High &&
           slot.rttiClass && !std::strcmp(slot.rttiClass, ".?AVMMidiPartEvent@Steinberg@@") &&
           slot.thisOffset == 32 && slot.vtableRva == 0x43dc258 && slot.slot == 27 &&
           slot.targetRva == 0x2742530 && slot.targetRva == prior->rva && slot.bodyRva == prior->rva &&
           slot.body15Rva == prior->rva15 && slot.bodyLength == 494 && slot.bodyLength == prior->bodyLength &&
           slot.bodyFnv == 0x1accb9405b4203a9ull && slot.bodyFnv == prior->bodyFnv &&
           slot.pinHex && prior->prologueHex && !std::strcmp(slot.pinHex, prior->prologueHex);
}
inline bool slipOpen() { return testSlip() || (kSlip && qualifiedSlipSlot()); }
constexpr const char kSlipOff[] = "part_slip_not_wired_on_16";
constexpr const char kSizeOff[] = "part_size_needs_non_virtual_command_ctors";
constexpr const char kSlipResolver[] = "live items G4 to G6 of lane partgeo: one Part slipped, read back and undone";
constexpr const char kSizeResolver[] = "live items G1 to G3 of lane partgeo: one Part sized on each edge, read back and undone";

enum class Kind : uint8_t { None, Slip, NormalLeft, Left, Right, StretchLeft, StretchRight, NormalRight };   // Left and Right: the content follows the edge
inline bool sizingRight(Kind k) { return k == Kind::Right || k == Kind::NormalRight; }
inline const char* sideName(Kind k) {
    return k == Kind::NormalLeft ? "normal_left" : k == Kind::NormalRight ? "normal_right" : k == Kind::Right ? "right" : "left";
}
struct Raw { double start = 0, length = 0, offset = 0; };            // as stored in the Part
struct Seconds { double start = 0, end = 0, origin = 0; };           // as the time context of its track answers
struct Plan {
    Kind kind = Kind::None;
    double requested = 0, expected = 0, expectedEnd = 0;             // the request; expected values only where the wire carries them
    bool hasExpected = false;
    double native = 0, canonical = 0;                                // the target in the domain of the Part, and that value in seconds
    bool sameDomain = true;                                          // the content is stored in the domain of the track
    Raw before{}, after{};
    Seconds was{}, is{};
    unsigned flags = 0;
    bool read = false;
    double accepted() const { return kind == Kind::Slip ? is.origin : sizingRight(kind) || kind == Kind::StretchRight ? is.end : is.start; }
    double prior() const { return kind == Kind::Slip ? was.origin : sizingRight(kind) || kind == Kind::StretchRight ? was.end : was.start; }
};
inline bool bits(double a, double b) { return !std::memcmp(&a, &b, sizeof(a)); }
inline bool position(double v, bool origin) { return std::isfinite(v) && v >= (origin ? -1000000 : 0) && v <= 1000000; }   // 15 admissiblePosition

// A time descriptor of the host: kind, then a provider and a payload (kind 0) or one factor. 15 normalLeftDescriptorEqual.
struct Descriptor { int32_t kind = 0, pad = 0; uint64_t a = 0, b = 0; };
inline bool sameDomain(const Descriptor& x, const Descriptor& y) {
    double p = 0, q = 0; std::memcpy(&p, &x.a, 8); std::memcpy(&q, &y.a, 8);
    return x.kind == y.kind && (x.kind ? p == q : x.a == y.a && x.b == y.b);
}
// Normal right sizing keeps the exact stored offset. Following preserves the distance to the right edge.
inline void rightEdge(Plan& p) {
    p.after.start = p.before.start;
    p.after.length = p.native - p.before.start;
    p.after.offset = p.kind == Kind::NormalRight ? p.before.offset : p.before.offset + (p.before.start + p.before.length) - p.native;
}
// The same when the content has its own time domain: every end is first converted there (values already converted by the host).
inline void rightEdgeConverted(Plan& p, double start, double oldEnd, double newEnd) {
    p.after.start = p.before.start;
    p.after.length = newEnd - start;
    p.after.offset = p.kind == Kind::NormalRight ? p.before.offset : p.before.offset + oldEnd - newEnd;
}
// The left edge with the content following it: the right edge stays and so does the distance from the content to the left edge.
inline void leftEdge(Plan& p) { p.after = {p.native, p.before.length + (p.before.start - p.native), p.before.offset}; }
inline void leftEdgeConverted(Plan& p, double oldEnd, double newStart) { p.after = {p.native, oldEnd - newStart, p.before.offset}; }
inline bool usable(const Raw& r) { return std::isfinite(r.start) && std::isfinite(r.length) && r.length > 0 && std::isfinite(r.offset); }
inline bool same(const Raw& a, const Raw& b) { return a.start == b.start && a.length == b.length && a.offset == b.offset; }
}  // namespace host16_part_geometry
