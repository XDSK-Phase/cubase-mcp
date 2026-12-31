#pragma once
// Called inside the existing native guard. No host call, walk, or allocation.
// edit==0 is *never* the fallback for a missing aggregate. It is a distinct
// constructor route requiring a freshly qualified, still unlinked event.
namespace setter_guard {
struct Fresh { uintptr_t primary = 0, aggregate = 0; };
static bool detached(uintptr_t p) {
    uintptr_t owner = 1, previous = 1, next = 1;
    uint32_t refs = 0;
    return p && mr::heapObject(p) && rdv(p + wf::kRefCountInPrimary, refs) && refs == 1 &&
           rdv(p + mr::kOwner, owner) && !owner && rdv(p + mr::kPrev, previous) && !previous &&
           rdv(p + mr::kNext, next) && !next;
}
static bool claimEvent(uintptr_t p, uintptr_t part, const wc::IdIndex& before, wc::IdIndex& created, unsigned row) {
    return p && p != part && detached(p) && before.at(p + 0x20) < 0 && created.add(p + 0x20, row);
}
static bool claimMarker(uintptr_t p, bool listed) { return !listed && detached(p); }
static bool mode0(uintptr_t aggregate) {
    uintptr_t vt = 0;
    return aggregate > wf::kAggPrimaryInIface && rdv(aggregate, vt) && vt == state.base + wf::kAggIfaceVtRva &&
           modeIsZero(aggregate);
}
static bool allowed(uintptr_t primary, uintptr_t ctx, uintptr_t edit, Fresh fresh) {
    if (!primary) return false;
    if (fresh.primary || fresh.aggregate)
        return !edit && primary == fresh.primary && detached(primary) && mode0(fresh.aggregate);
    return ctx && mode0(edit);
}
} // namespace setter_guard
