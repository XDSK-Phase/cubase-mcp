#pragma once
// Two parts of 15's strip parameter edit, included in pp before opSet: the plan of a whole request (at the end), and the EQ resync.
// The strip EQ after a parameter write. Port of 15 strip-eq-reactivate.inc (build 57/58): while the transport
// is stopped the EQ keeps its fast bypass although its state already changed, so a written value is not audible until IComponent::setState
// runs. 15 waits for the changed state (5 ms steps, 250 ms at most) and gives the same bytes back. No power switch, no automation point.
namespace eqsync {
using Bytes = host16_preset::Bytes;
struct Run {
    Controller comp; Bytes before; bool on = false, captured = false, done = false, drained = false, changed = false, tracks = false, flagsKnown = false;
    uint32_t flags = 0; unsigned long long waitMs = 0; const char* why = nullptr;
};
static uintptr_t held(const Node& n) {   // the component the device holds: [[node+5A8h]+28h], seen on 16 for instruments. 15 reaches it by [[[node+5B8h]+F8h]+28h] (p0_insert_power_profile.hpp:120-126). Borrowed; 0 unless the wrapper is of the known class
    uintptr_t wrapper = 0, vt = 0, found = 0; const char* why = nullptr; bool ok = false;
    auto look = [&] { NativeRegionCacheScope regions; namespace is = ::host16_instrument_state;
        ok = rdv(n.node + 0x5a8, wrapper) && mx::heapObject(wrapper) && rdv(wrapper, vt) && vt == state.base + is::kComponentWrapperVt &&
             rc::rttiIs(state.report.image, vt, is::kComponentWrapperClass, 0, Reader{}, &why) && rdv(wrapper + 0x28, found) && mx::heapObject(found); };
    return H16_GUARD(look, "host16_strip_eq_component") && ok ? found : 0;
}
static bool ask(uintptr_t object, Controller& out) {
    rc::resetInPlace(out); void* p = nullptr; using Qi = int32_t (*)(void*, const unsigned char*, void**);
    if (!object || !contained("queryInterface(IComponent)", [&] { out.qiResult = vslot<Qi>(object, pc::kQi)(reinterpret_cast<void*>(object), host16_preset::componentIid.b, &p); }) || out.qiResult != 0 || !p) return false;
    out.ec = reinterpret_cast<uintptr_t>(p); out.owned = true; return true;
}
// On 16 the EQ's controller is not its component (c-03, 119-T5: strip_eq_component_qi_unavailable): the device's own component first.
static bool component(const Node& n, const Controller& c, Controller& out) { return ask(held(n), out) || (!pcalls.fault && ask(c.ec, out)); }
static bool state(const Controller& comp, Bytes& out) {
    host16_preset::Sink sink; int32_t r = -1; bool pristine = false; out.clear();
    return contained("IComponent::getState", [&] { r = vslot<int32_t (*)(void*, void*)>(comp.ec, 13)(reinterpret_cast<void*>(comp.ec), sink.stream); }) && r == 0 && sink.stream->take(out, pristine) && !out.empty();
}
static bool power(const Node& n) {
    uint32_t flags = 0; bool on = false; auto look = [&] { on = rdv(n.node + mf::kEffectOnValue + mf::kFlags, flags) && (flags >> mf::kBoolBit & 1u); };
    return H16_GUARD(look, "host16_strip_eq_power") && on;
}
static void queue(const Node& n, Run& r) {   // the adapter's queue counters, when it keeps them (bit 0x40)
    uintptr_t adapter = 0; uint32_t queued = 0, flushed = 1; r.drained = false;
    auto look = [&] { r.flagsKnown = rdv(n.node + 0x5b8, adapter) && mx::heapObject(adapter) && rdv(adapter + 0x210, r.flags) && rdv(adapter + 0x208, queued) && rdv(adapter + 0x20c, flushed); };
    if (!H16_GUARD(look, "host16_strip_eq_queue")) r.flagsKnown = false;
    r.tracks = r.flagsKnown && (r.flags & 0x40u); r.drained = r.tracks && queued == flushed;
}
static void begin(const Node& n, const Controller& c, Run& r) {
    r.on = power(n); if (!r.on) return;
    if (component(n, c, r.comp)) r.captured = state(r.comp, r.before);
}
static void finish(const Node& n, Run& r, bool written) {
    auto body = [&]() -> const char* {
        if (!r.on) return "module_was_off_left_unchanged";
        if (!r.comp.owned) return "strip_eq_component_qi_unavailable";
        if (!written) return "strip_eq_write_not_verified_no_resync";
        Bytes now; const unsigned long long t0 = nowMs(); bool complete = false;
        for (int k = 0; k < 50; ++k) {
            queue(n, r); complete = state(r.comp, now); if (pcalls.fault) return "host_fault_during_eq_get_state_resync";
            r.changed = complete && r.captured && now != r.before; r.waitMs = nowMs() - t0;
            if (complete && (r.captured ? r.changed && (!r.tracks || r.drained) : r.drained)) break;
            if (r.waitMs >= 250) break;
            Sleep(5);
        }
        if (!complete) return "strip_eq_after_state_capture_failed";
        if (r.captured && !r.changed) return "strip_eq_state_unchanged_before_resync";
        if (!r.captured && !r.drained) return "strip_eq_prewrite_state_missing_and_queue_not_drained";
        host16_preset::Sink sink; int32_t put = 0, result = -1;
        if (sink.stream->write(now.data(), int32_t(now.size()), &put) || size_t(put) != now.size() || sink.stream->seek(0, 0, nullptr)) return "strip_eq_state_not_staged";
        if (!contained("IComponent::setState", [&] { result = vslot<int32_t (*)(void*, void*)>(r.comp.ec, 12)(reinterpret_cast<void*>(r.comp.ec), sink.stream); })) return "host_fault_during_eq_set_state_resync";
        if (result != 0) return "strip_eq_set_state_returned_error";
        r.done = power(n); return r.done ? nullptr : "module_not_on_after_eq_set_state_resync";
    };
    try { r.why = body(); } catch (const std::bad_alloc&) { r.why = "read_chain_allocation_failed"; }
    releaseController(r.comp);
}
static void emit(FILE* f, const Run& r) {
    fprintf(f, ",\"reactivated_module\":%s,\"may_glitch\":false,\"reactivation_route\":\"channel_eq_processor_set_state_resync\",\"resync_state_drained\":%s,\"resync_state_changed\":%s,\"resync_wait_ms\":%llu,\"resync_adapter_tracks_drain\":%s,\"reactivation_error\":",
            jb(r.done), jb(r.drained), jb(r.changed), r.waitMs, jb(r.tracks)); js(f, r.why);
}
}  // namespace eqsync

// plan_strip_parameter_group:<epoch>-<serial>:section=Strips:slot=<0..5>:child=0:changes=<id>.<n|p>.<binary64 hex>[,...] (16 at most), the wire of
// 15 strip_parameter_group.inc. Read-only: is each parameter editable, what is it now, which normalized value does the request mean, is it a no-op.
// 15's plan token, receipts and state hashes served its group write; the write here is set_plugin_parameter, which checks instance and value itself.
namespace stripplan {
struct Change { uint32_t id = 0; bool plain = false, seen = false, editable = false, noop = false; double asked = 0, before = NAN, target = NAN, projected = NAN; int32_t steps = 0, flags = 0; };
struct Request { unsigned long long epoch = 0; unsigned serial = 0; int slot = -1; std::vector<Change> rows; };
static bool parse(const char* op, Request& q) {
    std::string_view t(op); constexpr std::string_view name = "plan_strip_parameter_group:", scope = ":section=Strips:slot=", rest = ":child=0:changes=";
    if (t.substr(0, name.size()) != name) return false; t.remove_prefix(name.size());
    const auto at = t.find(scope), dash = t.find('-'); unsigned long long slot = 0, n = 0;
    if (at == t.npos || dash == t.npos || dash > at || !pv::hexField(std::string(t.substr(0, dash)), 16, q.epoch) || !pv::uintField(std::string(t.substr(dash + 1, at - dash - 1)), 0xffffffffull, n) || !n) return false;
    q.serial = unsigned(n); t.remove_prefix(at + scope.size()); const auto c = t.find(rest);
    if (c == t.npos || !pv::uintField(std::string(t.substr(0, c)), 5, slot)) return false;
    q.slot = ::host16_slot_kind::kStripBase + int(slot); t.remove_prefix(c + rest.size());
    for (const auto& e : pv::split(std::string(t), ',')) {
        const auto dot = e.find('.'); unsigned long long id = 0, bits = 0; Change x;
        if (q.rows.size() == 16 || dot == e.npos || e.size() != dot + 19 || (e[dot + 1] != 'n' && e[dot + 1] != 'p') || e[dot + 2] != '.' || !pv::uintField(e.substr(0, dot), 0xffffffffull, id) || !pv::hexField(e.substr(dot + 3), 16, bits)) return false;
        x.id = uint32_t(id); x.plain = e[dot + 1] == 'p'; memcpy(&x.asked, &bits, 8);
        if (!std::isfinite(x.asked) || (!x.plain && !pc::normalizedOk(x.asked))) return false;
        for (const auto& r : q.rows) if (r.id == x.id) return false;
        q.rows.push_back(x);
    }
    return true;
}
static double convert(const Controller& c, unsigned slot, uint32_t id, double v) {
    double out = NAN; contained(slot == 13 ? "plainParamToNormalized" : "normalizedParamToPlain", [&] { out = vslot<double (*)(void*, uint32_t, double)>(c.ec, slot)(reinterpret_cast<void*>(c.ec), id, v); }); return out;
}
static void run(FILE* f, const char* op) {
    if (!needPLevel(f, 1)) return;
    static Request q; q = Request{}; if (!parse(op, q)) return prefuse(f, "invalid_strip_group_plan");
    if (const char* why = hostCallRefusal()) return prefuse(f, why);
    gateLogReset(); rc::resetInPlace(pcalls); const uintptr_t root = mx::handlesRoot;
    if (q.epoch != mx::epoch || !currentRoot(root)) return prefuse(f, "plugin_target_project_changed");
    static Node n, again; bool found = false, gated = false, same = false;
    auto find = [&] { NativeRegionCacheScope regions; found = resolveNode(q.serial, q.slot, n); gated = found && gateNode(n, false); };
    if (!H16_GUARD(find, "host16_strip_plan")) return prefuse(f, "read_chain_guarded_read_fault");
    if (!found) { if (n.mismatch) { latch("plugin_param", n.why); pdrop("identity_mismatch"); } return prefuse(f, n.why, n.resolver); }
    if (!gated) { latch("plugin_param", gateLog.why ? gateLog.why : "plugin_gate_refused"); pdrop("gate_refused"); return prefuse(f, "plugin_call_gate_refused"); }
    static Controller c; if (!acquire(n, c)) return prefuse(f, pcalls.fault ? "controller_fault" : "controller_unavailable");
    int32_t total = -1, r = -1; const char* why = nullptr;
    if (count(c, total) && total >= 0 && total <= pc::kMaxParameterCount) for (int32_t i = 0; i < total && !pcalls.fault; ++i) {
        if (!info(c, i, r) || r) continue;
        for (auto& x : q.rows) if (x.id == pinfo.id) { x.seen = true; x.steps = pinfo.stepCount; x.flags = pinfo.flags;
            x.editable = !(pinfo.flags & (pc::kFlagReadOnly | pc::kFlagHidden | 1 << 15)) && ((pinfo.flags & (pc::kFlagCanAutomate | 1 << 16)) || (pinfo.stepCount == 1 && !pinfo.flags)); }   // 15 stripStandardPolicy: a program selector is not, a bypass is; the last case: the "Live" switches of 15's gate and de-esser
    } else why = "parameter_count_out_of_bounds";
    for (auto& x : q.rows) {
        if (why || pcalls.fault) break;
        if (!x.seen || !x.editable) { why = "strip_group_parameter_not_persistent_editable"; break; }
        if (!getNorm(c, x.id, x.before)) break;
        const double v = x.plain ? convert(c, 13, x.id, x.asked) : x.asked;
        if (!pc::normalizedOk(v)) { why = "strip_group_conversion_outside_normalized_domain"; break; }
        x.target = x.steps > 0 ? std::floor(v * x.steps + .5) / x.steps : v; x.projected = convert(c, 12, x.id, x.target); x.noop = std::fabs(x.target - x.before) <= 1e-6;
    }
    releaseController(c);
    if (pcalls.fault) { fputs("\"ok\":false,\"error\":\"controller_fault\"", f); emitCalls(f); fputc(',', f); emitPLevel(f); fputs("}", f); return; }
    auto look = [&] { NativeRegionCacheScope regions; same = resolveNode(q.serial, q.slot, again) && sameNode(again, n); };
    if (!H16_GUARD(look, "host16_strip_plan_again") || !same) return changedTarget(f, "plugin_target_instance_changed");
    if (why) return prefuse(f, why);
    ++ps.reads; puse(); bool noop = true; for (const auto& x : q.rows) noop = noop && x.noop;
    fprintf(f, "\"ok\":true,\"read_only_project\":true,\"no_op\":%s,\"active_root\":\"%llx\"", jb(noop), static_cast<unsigned long long>(root)); emitSlot(f, q.serial, q.slot); emitNodeMembers(f, n); fputs(",\"parameters\":[", f); bool first = true;
    for (const auto& x : q.rows) { fprintf(f, "%s{\"parameter_id\":%u,\"requested_value\":%.17g,\"requested_units\":\"%s\",\"before_normalized\":%.17g,\"planned_normalized\":%.17g,\"projected_plain\":", first ? "" : ",", x.id, x.asked, x.plain ? "plain" : "normalized", x.before, x.target);
        if (std::isfinite(x.projected)) fprintf(f, "%.17g", x.projected); else fputs("null", f); fprintf(f, ",\"step_count\":%d,\"no_op\":%s}", x.steps, jb(x.noop)); first = false; }
    fputs("]", f); emitCalls(f); fputs(",\"host_calls_this_request\":0,\"project_touched\":false,", f); emitPLevel(f); fputs("}", f);
}
}  // namespace stripplan
