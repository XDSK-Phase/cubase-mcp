// Included by host16_tracks_write_transport.inc inside host16_read_chain::wr.
// A scoped observation can authorize only a single, explicitly requested action.
// No foreground changes, command synthesis or transport compensation.
namespace p7 {
using Text = std::string_view;
enum class Access { None, Cycle, List, Query };
struct Scope {
    uint32_t pid = 0;
    uintptr_t root = 0, project = 0, manager = 0;
    unsigned long long epoch = 0, raised = 0, calls = 0;
    unsigned level = 0;
    Access authorized = Access::None;
    uintptr_t subject = 0;
};
static bool parseScope(Text& s, Scope& q) {
    Text v;
    return s.size() <= 512 && p0_transport::take(s, "expected_pid=", v) && p0_transport::number(v, q.pid) && q.pid &&
        p0_transport::take(s, "expected_root=", v) && p0_transport::number(v, q.root, 16) && q.root;
}
static const char* scope(const Scope& q) {
    if (GetCurrentProcessId() != q.pid || !granted(q.level) || q.epoch != ws.scopeEpoch || q.raised != ws.raisedAtMs ||
        state.scopeEpoch != q.epoch || scopeRoot() != q.root || !freshProject(q.root, q.epoch)) return "active_project_or_grant_changed";
    static Registry now;
    if (!guardedRegistry(now) || now.manager != q.manager || now.activeObject != q.project || now.activeRoot != q.root) {
        if (now.identityMismatch) latch("4_registry", now.error);
        return "active_project_or_registry_changed";
    }
    if (const char* why = hostCallRefusal()) return why;
    return userBusy(nullptr, nullptr);
}
static const char* bind(Scope& q, unsigned level) {
    q.level = level; q.epoch = ws.scopeEpoch; q.raised = ws.raisedAtMs;
    if (GetCurrentProcessId() != q.pid) return "expected_pid_is_not_this_process";
    if (const char* why = hostCallRefusal()) return why;
    static Registry owner;
    if (!guardedRegistry(owner) || !owner.activeObject || !owner.manager || owner.activeRoot != q.root) {
        if (owner.identityMismatch) latch("4_registry", owner.error);
        return "expected_root_is_not_the_active_project";
    }
    q.manager = owner.manager; q.project = owner.activeObject;
    gateLogReset();
    return scope(q);
}
static const char* current(const Scope& q, TransportMemory& t) {   // the cycle flag is no history entry: 15 reads no history for it, during a take neither
    if (const char* why = scope(q)) return why;
    if (!guardedTransportMemory(t, q.root) || !t.ok || !t.main || !t.api) {
        if (t.identityMismatch) latch("7_transport", t.error);
        return "transport_state_unavailable";
    }
    return scope(q);
}
static void fault(const char* step) {
    state.hostFault = true; latch(step, "read_chain_guarded_fault_during_host_call"); wdrop("host_fault");
}
// Additional approval is *per operation in this request*, not a new project-wide privilege.
// No approval is persisted across requests. Every individual use still gates the actual live method.
static bool permitted(const Scope& q, Access mode, uintptr_t object) {
    return mode != Access::None && q.authorized == mode && q.subject && object == q.subject &&
        q.level == (mode == Access::Cycle ? 5u : 2u) && GetCurrentProcessId() == q.pid &&
        ws.scopeEpoch == q.epoch && state.scopeEpoch == q.epoch && ws.raisedAtMs == q.raised &&
        scopeRoot() == q.root && granted(q.level);
}
static const char* approve(Scope& q, Access mode, uintptr_t object) {
    if (q.authorized != Access::None || mode == Access::None || !object || q.level != (mode == Access::Cycle ? 5u : 2u))
        return "p7_wrong_request_for_approval";
    if (const char* why = scope(q)) return why;
    const auto& table = mode == Access::Cycle ? cycleGate : catalogGate;
    bool matched = false;
    auto check = [&] {
        NativeRegionCacheScope regions;
        for (size_t i = 0; i < table.count; ++i)
            if (!ftarget(table, object, table.rows[i].id)) return;
        if (mode == Access::Cycle && !gatedTarget(object, "transport.api.slot16")) return;
        if (mode == Access::Query && !wtarget(object, "w.cmd.isEnabled")) return;
        matched = true;
    };
    if (!H16_GUARD(check, "p7_subject_gate")) { fault("p7_subject_gate"); return "p7_subject_read_fault"; }
    if (!matched) return "p7_request_target_gate_refused";
    if (const char* why = scope(q)) return why;
    q.authorized = mode; q.subject = object;
    return nullptr;
}
static void head(FILE* f, const Scope& q, const char* op, const char* why, bool ro, bool submitted) {
    if (why) ++ws.refusals;
    else wuse();
    fprintf(f, "\"ok\":%s,\"operation\":", jb(!why)); js(f, op);
    fprintf(f, ",\"expected_pid\":%u,\"expected_root\":\"%llx\",\"read_only\":%s,\"submitted\":%s,\"submit_count\":%u,"
               "\"command_dispatched\":false,\"project_touched\":%s,\"host_verified_on_build\":false,\"host_calls_this_request\":%llu,"
               "\"automatic_retry_allowed\":false,\"error\":",
        q.pid, static_cast<unsigned long long>(q.root), jb(ro), jb(submitted), submitted ? 1u : 0u, submitted ? "null" : "false", state.hostCalls - q.calls);
    js(f, why);
    fprintf(f, ",\"request_gate_checked\":%s,\"approval_reusable\":false,\"request_gate\":",
            jb(q.authorized != Access::None));
    js(f, q.authorized == Access::Cycle ? "scoped_cycle" : q.authorized == Access::List ? "command_registration" :
          q.authorized == Access::Query ? "command_state" : nullptr);
}
static void tail(FILE* f) { fputc(',',f); emitLevelMembers(f); fputc('}',f); }
static bool requireLevel(FILE* f, Scope& q, unsigned n) {
    q.calls = state.hostCalls;
    return needLevel(f, n);
}
} // namespace p7

