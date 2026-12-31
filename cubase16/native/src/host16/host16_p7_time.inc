// Included by host16_timebase_ops.inc within namespace tbr.
// A scope label is produced only for a stable, same-project observation. Never a write credential.
struct P7TimeScope {
    uintptr_t root = 0, manager = 0, project = 0;
    unsigned long long epoch = 0;
};
static P7TimeScope p7Time;
static bool sameTimeFrame(const P7TimeScope& initial) {
    static Registry current;
    if (!guardedRegistry(current)) {
        if (current.identityMismatch) latch("4_registry", current.error);
        return false;
    }
    return initial.root && initial.manager && initial.project &&
        initial.root == current.activeRoot && initial.manager == current.manager &&
        initial.project == current.activeObject && initial.epoch == state.scopeEpoch;
}
static void emitTimeScope(FILE* f) {
    fprintf(f, ",\"timebase_scope\":{\"pid\":%lu,\"root\":\"%llx\",\"scope_epoch\":\"%llu\","
               "\"registry_stable\":true,\"write_authorized\":false}",
            static_cast<unsigned long>(GetCurrentProcessId()), static_cast<unsigned long long>(p7Time.root), p7Time.epoch);
}
// The fixed branch of readTempo returns before map recomputation. ev[i].sec is then
// deliberately unset (zero). The node's project time still uses the fixed converter.
static double nodeProjectSeconds(bool fixed, float bpm, double tick, double mapSeconds) {
    return fixed ? tb::t2sFixed(bpm, tick) : mapSeconds;
}

