#pragma once
// Stretching the content of a MIDI Part by one of its edges (lane "partgeo"): switch, layout and the reading of the queued commands.
// 15 reference: baseline-D156/native/stretch-operation.inc, stretch-native-stage.inc, stretch-command-plan.hpp, stretch-frame.inc.
#include <cmath>
#include <cstdint>
#include <cstring>
#include "host16_part_stretch16_rows.hpp"
namespace host16_part_stretch {
namespace rows = host16::part_stretch_profile;
constexpr bool kStretch = true;   // cluster199a: both edges, notes and CC, independent undo.
#ifdef HOST16_PART_STRETCH_TEST_OPEN
inline bool testStretch() { return HOST16_PART_STRETCH_TEST_OPEN(); }
#else
constexpr bool testStretch() { return false; }
#endif
inline const host16::fixed::FixedTarget* row(const char* id) { return host16::fixed::find(rows::kFixed, id); }
inline bool stretchOpen() {
    const auto* target = row("g.methods.stretch");
    // host16_part_stretch16.inc verifies the 2155-byte body, method class, slot and plan.
    return testStretch() || (kStretch && target && host16::fixed::recordedPair(*target) && target->callable);
}
constexpr const char kOff[] = "part_stretch_not_wired_on_16";
constexpr const char kResolver[] = "live items S1 to S3 of lane partgeo: one Part stretched by each edge, read back and undone";
constexpr uint32_t kMacroBytes = 0x58, kMacroVt = 0x41b8810, kMacroVt16 = 0x41b8920, kMacroList = 0x30;   // MMacroCommand
constexpr uint32_t kMacroListVt = 0x423f878;  // MacroCommand::commands, CmDLinkedList
constexpr uint32_t kListVt = 0x4192350, kListCount = 0x10, kListHead = 0x18, kListTail = 0x20, kNodeNext = 0, kNodeItem = 8;
constexpr unsigned kDepth = 4;

struct Child { uintptr_t at = 0; double start = 0, length = 0; uint8_t kind = 0; bool hasLength = false, expression = false; };
struct Times { double start = 0, length = 0, offset = 0; };
inline bool bits(double a, double b) { return !std::memcmp(&a, &b, sizeof(a)); }

// What the queued commands will store. The caller fills part/children with the present values; the walk replaces what a command sets.
struct Plan {
    uintptr_t part = 0; Times partValue{};
    Child* children = nullptr; unsigned count = 0;
    unsigned commands = 0, visited = 0, limit = 0, last = 0, otherChildValues = 0;
    const char* why = nullptr;
};
inline bool no(Plan& p, const char* why) { p.why = why; return false; }
inline Child* child(Plan& p, uintptr_t at) {   // the commands come in the order of the events: start at the last hit
    for (unsigned i = 0; i < p.count; ++i) { const unsigned k = (p.last + i) % p.count; if (p.children[k].at == at) { p.last = k; return &p.children[k]; } }
    return nullptr;
}
// Mem: rd(address, out, bytes), base(), sizeCommand(vtable) = the vtable is that of MSizeCommand.
template <class Mem> bool walk(Plan& p, const Mem& m, uintptr_t object, unsigned depth) {
    if (depth > kDepth || ++p.visited > p.limit) return no(p, "Stretch_command_tree_cap");
    uintptr_t vt = 0;
    if (!m.rd(object, &vt, 8)) return no(p, "Stretch_command_vtable_unreadable");
    if (vt == m.base() + kMacroVt) {
        const uintptr_t list = object + kMacroList; uintptr_t lv = 0, at = 0, tail = 0, previous = 0; int32_t count = 0, seen = 0;
        if (!m.rd(list, &lv, 8) || lv != m.base() + kMacroListVt || !m.rd(list + kListCount, &count, 4) || count < 0 || !m.rd(list + kListHead, &at, 8) || !m.rd(list + kListTail, &tail, 8))
            return no(p, "Stretch_MMacroCommand_list_profile");
        for (; at; ++seen) {
            uintptr_t next = 0, item = 0;
            if (seen >= count) return no(p, "Stretch_macro_count_mismatch");
            if (!m.rd(at + kNodeNext, &next, 8) || !m.rd(at + kNodeItem, &item, 8)) return no(p, "Stretch_command_vtable_unreadable");
            if (!walk(p, m, item, depth + 1)) return false;
            previous = at; at = next;
        }
        return (seen == count && previous == tail) || no(p, "Stretch_macro_tail_mismatch");
    }
    if (!m.sizeCommand(vt)) return no(p, "Stretch_factory_queued_unsupported_native_command");
    unsigned char b[0x60]; uint16_t flags = 0; double start = 0, length = 0, offset = 0, factor = 0; uintptr_t target = 0;
    if (!m.rd(object, b, sizeof(b))) return no(p, "Stretch_size_command_payload_unreadable");
    std::memcpy(&flags, b + 0x20, 2); std::memcpy(&start, b + 0x28, 8); std::memcpy(&length, b + 0x30, 8); std::memcpy(&offset, b + 0x38, 8); std::memcpy(&factor, b + 0x40, 8); std::memcpy(&target, b + 0x50, 8);
    if (!(flags & 1) || (flags & ~0x1f) || !(flags & 0x1e)) return no(p, "Stretch_size_command_flags_unassessed");
    if (((flags & 2) && !std::isfinite(start)) || ((flags & 4) && (!std::isfinite(length) || length < 0)) || ((flags & 8) && !std::isfinite(offset)) || ((flags & 16) && !std::isfinite(factor)))
        return no(p, "Stretch_command_nonfinite_active_payload");
    ++p.commands;
    if (target == p.part) {
        if (flags & 2) p.partValue.start = start;
        if (flags & 4) p.partValue.length = length;
        if (flags & 8) p.partValue.offset = offset;
        return true;
    }
    Child* c = child(p, target);
    if (!c) return no(p, "Stretch_command_target_or_owner_not_in_explicit_frame");
    if (flags & 2) c->start = start;
    if ((flags & 4) && c->hasLength) c->length = length;
    if (((flags & 8) && offset != 0) || (flags & 16)) ++p.otherChildValues;   // an event stores neither; reported, not judged
    return true;
}
}  // namespace host16_part_stretch
