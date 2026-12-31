#pragma once
// R18-C pass 2 (2026-12-22): the FIXED-FIELD CHILDREN row of the mixer census (inspect_mixer_scopes) for the
// Synth-channel node VstInstrumentMidiChannel, included by host16/host16_mixer_read.inc inside namespace mx.
// The node is not a CmArray-children class: its @0 slot 31 (0x232cf80) counts the non-null pointers among five fixed
// members and @0 slot 32 (0x232f1e0) returns them by index (0 -> +0x2bb8, 1 -> +0x3100, 2 -> +0x3108, 3 -> +0x3118,
// 4 -> +0x568). The row reproduces that from memory (no call) after: the parent is exactly a VstInstrumentChannel (vt0
// 0x42776a0, RTTI), the node's @0 / @72 vtables and RTTI, slots 31 / 32 -> those bodies, and both body pins + digests.
// Behind synth::kSynthFixedFieldsConfirmed (false): with it false this never emits, and the walk is exactly as before
// (the node counts as unknown). The ONE observation that flips it: on a project with an instrument track, the node at
// index 10 of the VstInstrumentChannel has RTTI VstInstrumentMidiChannel (vt0 0x4278040) -- i.e. its parent in the
// mixer tree is that channel. NOT host-verified.
namespace synthrows {
namespace sy = host16::mixer_write_profile::synth;
#if defined(HOST16_MIXER_SYNTH_TEST_CONFIRMED)
static bool confirmed() { return HOST16_MIXER_SYNTH_TEST_CONFIRMED(); }   // offline harness only
#else
static bool confirmed() { return sy::kSynthFixedFieldsConfirmed; }
#endif
static const char* why = nullptr;   // the last reason a candidate was NOT given the row (diagnostic)
static bool pinsOk() {
    static unsigned char body[256];
    for (const auto& p : sy::kPins) {
        unsigned char want[32] = {}; size_t n = 0;
        if (!::compat16::length(p.hex, sizeof(want), n) || n > p.length) return false;
        if (p.length > sizeof(body) || !rd(state.base + p.rva, body, p.length) || !::compat16::matches(p.hex, body, n) || cg::fnv1a64(body, p.length) != p.fnv) return false;
    }
    return true;
}
static bool isSynthNode(uintptr_t parent, uintptr_t node) {
    why = nullptr;
    if (!confirmed()) { why = "synth_fixed_fields_not_confirmed"; return false; }
    uintptr_t pvt = 0, vt0 = 0, vt72 = 0;
    if (!parent || !node || !rdv(parent, pvt) || pvt != state.base + sy::kParentVt0) { why = "parent_is_not_VstInstrumentChannel"; return false; }
    if (!rdv(node, vt0) || vt0 != state.base + sy::kVt0 || !rdv(node + 72, vt72) || vt72 != state.base + sy::kVt72) { why = "node_vtables_differ"; return false; }
    if (!rc::rttiIs(state.report.image, state.base + sy::kVt0, sy::kClass, 0, Reader{}, nullptr) ||
        !rc::rttiIs(state.report.image, state.base + sy::kParentVt0, sy::kParentClass, 0, Reader{}, nullptr)) { why = "rtti_differs"; return false; }
    if (!slotIs(state.base + sy::kVt0, 31, sy::kPins[0].rva) || !slotIs(state.base + sy::kVt0, 32, sy::kPins[1].rva)) { why = "slot_targets_differ"; return false; }
    if (!pinsOk()) { why = "body_digest_differs"; return false; }
    return true;
}
// The row body (an object, no leading comma): kind, row_format, child_count (non-null members, as slot 31), and per
// index the member's offset, presence and kind (its name when it is a canonical node).
static void emitRow(uintptr_t node) {
    static MixName nm;
    unsigned present = 0; uintptr_t members[5] = {};
    for (unsigned i = 0; i < 5; ++i) if (rdv(node + sy::kChildOffsets[i], members[i]) && members[i]) ++present;
    bprintf("{\"kind\":\"VstInstrumentMidiChannel\",\"row_format\":\"fixed_field_children\",\"child_count\":%u,\"fixed_fields\":[", present);
    for (unsigned i = 0; i < 5; ++i) {
        if (i) bput(",");
        bprintf("{\"index\":%u,\"offset\":\"0x%x\",\"present\":%s,\"kind\":", i, sy::kChildOffsets[i], members[i] ? "true" : "false");
        if (members[i] && classOf(members[i]) >= 0 && readName(members[i], nm)) bscope(nm.text); else bput("null");
        bput("}");
    }
    bput("],\"children_capped\":0,\"source\":\"memory_reproduction_of_slot31_slot32\"}");
}
}  // namespace synthrows
