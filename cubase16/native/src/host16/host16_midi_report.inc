#pragma once
// P1. Additional targets are prerequisites for W3/W4, never a source of
// authority. In particular a positive static report cannot replace either
// editsConfirmed() or a currently granted rung. No call into the host here.
static void midiTargetReport(FILE* f, bool* stageOk) {
    fputs(",\"midi_extended_targets\":[", f);
    bool comma = false;
    auto emit = [&](const char* id, unsigned stage, bool ok, const char* role, bool callable, const char* reason) {
        if (!ok) stageOk[stage] = false;
        if (comma) fputc(',', f);
        comma = true;
        fputs("{\"id\":", f); js(f, id);
        fprintf(f, ",\"stage\":%u,\"gate_ok\":%s,\"callable\":%s,\"role\":", stage, jb(ok), jb(callable));
        js(f, role); fputs(",\"why\":", f); js(f, reason); fputc('}', f);
    };
    auto inspect = [&](const char* id, unsigned stage) {
        const auto* t = wentry(id);
        cg::GateResult result;
        auto body = [&] {
            NativeRegionCacheScope regions;
            result = cg::check(state.report.image, state.base, 0, t, t->role == calls::Role::Call, Reader{}, state.base + t->vtableRva);
        };
        if (!state.report.passed) result.why = "read_chain_self_check_failed";
        else if (!t) result.why = "midi_virtual_row_missing";
        else if (!H16_GUARD(body, "host16_midi_report_virtual")) {
            rc::resetInPlace(result); result.why = "read_chain_guarded_read_fault";
        }
        emit(id, stage, result.ok, t ? cg::roleName(t->role) : nullptr, t && t->callable, result.why);
    };
    for (size_t i = 0; i < sizeof(kMidiStages) / sizeof(*kMidiStages); ++i) inspect(kMidiTargets[i].id, kMidiStages[i]);
    inspect("w.curve.simpleRelease", 4); inspect("w.curve.bezierRelease", 4);
    for (const char* id : midiCurveFns) {
        host16::fixed::FixedResult result{};
        auto body = [&] { NativeRegionCacheScope regions; result = midiCheckFixed(id); };
        if (!state.report.passed) result.why = "read_chain_self_check_failed";
        else if (!H16_GUARD(body, "host16_midi_report_fixed")) {
            rc::resetInPlace(result); result.why = "read_chain_guarded_read_fault";
        }
        emit(id, 4, result.ok, "fixed", true, result.why);
    }
    fputc(']', f);
}
