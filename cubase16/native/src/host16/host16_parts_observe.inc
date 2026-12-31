#pragma once
// The class entry a MIDI Part comes from, and what a Part fresh from it looks like. Memory only.
// Included in wr after the tracks and project groups.
namespace p5 {
namespace pp = host16::p5_profile;
static constexpr GateTable kTable = {pp::kParts, sizeof(pp::kParts) / sizeof(pp::kParts[0]),
                                     pp::kPinned, sizeof(pp::kPinned) / sizeof(pp::kPinned[0])};
static uintptr_t broker() { return state.base + calls::facts::kStaticContextRva + wf::kBrokerInContext; }
// Never call a creator, constructor, query, or a fixed address. The only
// invocation path is a gated broker lookup followed by typed slots 7 and 2.
static const char* evidence() {
    unsigned char iid[16] = {}; uintptr_t creator = 0;
    if (!state.report.passed || !wbodiesOf(3) || !fbodies(kTable) || !wtarget(broker(), "w.broker.lookup"))
        return "part_broker_or_body_pins_unverified";
    if (!rd(state.base + pp::kEntry + wf::kRegIid, iid, sizeof(iid)) || memcmp(iid, pp::kIID, sizeof(iid)))
        return "detached_part_entry_iid_unregistered_or_changed";
    if (!rdv(state.base + pp::kEntry + wf::kRegCreator, creator) || creator != state.base + pp::kCreator)
        return "detached_part_entry_creator_unregistered_or_changed";
    for (const auto& row : pp::kParts) if (!twImageGate(row)) return "detached_part_typed_interface_unverified";
    return nullptr;
}
// The Part the factory handed out: ours alone (one reference, no owner, no neighbour), without content, with the slots we call.
static bool freshPart(uintptr_t typed) {
    if (!typed || typed <= 104 || !mr::isPartEvent(typed - 104)) return false;
    const uintptr_t at = typed - 104; uintptr_t owner = 1, next = 1, prev = 1, data = 1; uint32_t refs = 0;
    return !nodeOfObj(at) && refsOf(at, refs) && refs == 1 && rdv(at + mr::kOwner, owner) && !owner && rdv(at + mr::kNext, next) && !next &&
           rdv(at + mr::kPrev, prev) && !prev && rdv(at + mr::kPeData, data) && !data &&
           ftarget(kTable, typed, "c.part.releaseInit") && ftarget(kTable, typed, "c.part.init");
}

} // namespace p5
