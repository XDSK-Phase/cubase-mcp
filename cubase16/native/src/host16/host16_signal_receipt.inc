// Lane "signal": which load put the side-chain receiver in its slot. Included after lane load, whose record of the last 16 verified loads it reads.
namespace mw {
namespace p4 {
static bool ownLoad(uint64_t epoch, uint64_t number, const Request& q, uintptr_t node) {
    if (epoch != q.epoch || !number) return false;
    for (const auto& m : pl::select::made)
        if (m.number == number && m.scope.root == q.root && m.scope.epoch == q.epoch && m.scope.serial == q.serial && !m.scope.instrument &&
            m.scope.slot == static_cast<int>(q.slot) && m.node == node) return true;
    return false;
}
} // namespace p4
} // namespace mw
