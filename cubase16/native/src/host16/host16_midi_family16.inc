#pragma once
// Lane midi, milestone 2: pitch bend, pressure, poly pressure, program and SysEx as 15 edits them (midi-family-existing-insert.inc,
// midi_pitch_bend_command_stage_candidate.inc, midi_pressure_normalized_stage_candidate.inc, sysex-command-native.inc).
// Included by host16_midi_stage.inc; runs inside stageAndSubmit: one aggregate, one Submit, one host undo step.
struct FamilyOps { uint8_t kind; const char *factory, *start, *release; };
static constexpr FamilyOps kFamilyOps[] = {
    {midi_tick::PitchBend, "fac.pitchBend", "d.pitchBend.setStart", "d.pitchBend.typedRelease"},
    {midi_tick::Pressure, "fac.pressure", "d.pressure.setStart", "d.pressure.typedRelease"},
    {midi_tick::PolyPressure, "fac.polyPressure", "d.polyPressure.setStart", "d.polyPressure.typedRelease"},
    {midi_tick::Program, "fac.program", "d.program.setStart", "d.program.typedRelease"},
    {midi_tick::SysEx, "fac.sysex", "d.sysex.setStart", "d.sysex.typedRelease"},
};
static const FamilyOps* familyOps(uint8_t kind) { for (const auto& f : kFamilyOps) if (f.kind == kind) return &f; return nullptr; }
static void releaseFamily(uintptr_t main, uint8_t kind) {
    const uintptr_t t = wtarget(main + 0x40, familyOps(kind)->release);
    if (!t) { ++run.ledger.unreleasable; run.ledger.unreleasableWhy = "detached_event_release_gate_refused"; return; }
    reinterpret_cast<ReleaseFn>(callAddress(t))(reinterpret_cast<void*>(main + 0x40)); wcall(); ++run.calls; ++run.ledger.eventsReleased;
}
// A new event of the family with the one reference the factory gives us; 0 when there is none we may touch.
static uintptr_t makeFamily(uint8_t kind) {
    const uintptr_t make = midiFixed(familyOps(kind)->factory);
    if (!make) { run.why = "family_factory_gate_refused"; return 0; }
    const uintptr_t main = reinterpret_cast<uintptr_t (*)()>(callAddress(make))(); wcall(); ++run.calls;
    if (!main) { run.why = "family_detached_factory_failed"; return 0; }
    ++run.ledger.eventsObtained;
    if (!isKind(main, kind) || !setter_guard::detached(main) || beforeById.at(main + 0x20) >= 0) {
        ++run.ledger.unreleasable; run.ledger.unreleasableWhy = "factory_returned_live_or_aliased_event"; run.why = "detached_event_is_not_fresh"; return 0;
    }
    return main;
}
static bool sysexInto(uintptr_t main, const wc::Row& r) {   // the host's payload setter on an event that is still only ours
    static unsigned char bytes[wc::kMaxSysEx];
    for (size_t i = 0; i < r.hexCount; ++i) bytes[i] = static_cast<unsigned char>(wc::nibble(r.hex[i * 2]) * 16 + wc::nibble(r.hex[i * 2 + 1]));
    const uintptr_t t = wtarget(main + 0x98, "d.sysex.payload");
    if (!t || !setter_guard::detached(main)) { run.why = "sysex_payload_call_gate_refused"; return false; }
    const bool ok = reinterpret_cast<bool (*)(void*, const unsigned char*, int)>(callAddress(t))(reinterpret_cast<void*>(main + 0x98), bytes, static_cast<int>(r.hexCount)); wcall(); ++run.calls;
    static mr::MRow got, want; rc::resetInPlace(got); rc::resetInPlace(want); projectFields(r, want);
    if (!ok || mr::decodeSysex(main, got) || got.payloadWhy || got.sysexCount != want.sysexCount || got.payloadHash != want.payloadHash) {
        run.why = "SysEx_detached_message_exact_readback_failed"; return false;
    }
    return true;
}
static bool bendInto(uintptr_t main, int value14) {   // property 5 of the detached event: the 14-bit value as the host stores it
    const uintptr_t t = wtarget(main + 0x48, "d.pitchBend.propSet");
    if (!t || !setter_guard::detached(main)) { run.why = "pitch_bend_property_gate_refused"; return false; }
    const double value = wc::encode14(value14);
    reinterpret_cast<void (*)(void*, int, const double*)>(callAddress(t))(reinterpret_cast<void*>(main + 0x48), 5, &value); wcall(); ++run.calls;
    return true;
}
static bool stageFamilyInsert(const wc::Row& r, Resolved& x, unsigned row, const PartFrame& pf, uintptr_t ctx, uintptr_t agg, uintptr_t tAdd, const MidiBoundary& boundary, wc::IdIndex& created) {
    namespace mt = midi_tick;
    const uint8_t kind = insertedKind(r);
    if (!boundary.current()) return false;
    const uintptr_t main = makeFamily(kind);
    if (!main) return false;
    const uintptr_t typed = main + 0x40, generic = main + 0x20;
    const setter_guard::Fresh fresh{main, agg};
    if (!setter_guard::claimEvent(main, pf.partEvent, beforeById, created, row)) {
        ++run.ledger.unreleasable; run.ledger.unreleasableWhy = "factory_returned_live_or_aliased_event"; run.why = "detached_event_is_not_fresh"; return false;
    }
    auto integer = [&](const char* id, int v) { return boundary.current() && callInt(typed, id, nullptr, v, nullptr, fresh); };
    bool ok = kind == mt::SysEx || integer(channelId(kind), r.hasChannel ? r.channel : 0);
    if (ok) switch (kind) {
        case mt::SysEx: ok = boundary.current() && sysexInto(main, r); break;
        case mt::PolyPressure: ok = integer("d.polyPressure.setData1", r.number) && integer("d.polyPressure.setValue7", r.value); break;
        case mt::Program: ok = integer("d.program.setData1", r.value); break;
        case mt::Pressure: ok = integer("d.pressure.setValue7", r.value); break;   // writes a detached event; does nothing on a stored one
        default: ok = boundary.current() && bendInto(main, r.value);
    }
    ok = ok && boundary.current() && callTime(generic, familyOps(kind)->start, reinterpret_cast<void*>(ctx), x.startSeconds, nullptr, fresh);
    if (ok && r.hasMute && r.mute) ok = boundary.current() && muteFreshInsert(r, main, pf);
    if (ok && r.hasCurve) ok = initializeCurve458(r, main, fresh, boundary);
    ok = ok && boundary.current() && detachedSnapshot(r, main, pf, x);
    if (ok && wtarget(agg, "w.agg.add") != tAdd) ok = boundary.refuse("aggregate_add_target_changed");
    if (ok && !setter_guard::allowed(main, 0, 0, fresh)) { ok = false; run.why = "aggregate_or_detached_event_changed_before_add"; }
    if (ok) {
        run.lastResult = reinterpret_cast<AddRemoveFn>(callAddress(tAdd))(reinterpret_cast<void*>(agg), reinterpret_cast<void*>(ctx), reinterpret_cast<void*>(typed)); wcall(); ++run.calls;
        if (run.lastResult != 0) { ok = false; run.why = "family_existing_Part_Add_failed"; }
    }
    if (!ok) {
        if (setter_guard::detached(main)) releaseFamily(main, kind);
        else { ++run.ledger.unreleasable; run.ledger.unreleasableWhy = "event_became_attached_or_shared_before_release"; }
        return false;
    }
    ++run.ledger.eventsAdded;   // the host's insert command owns the reference now
    return true;
}
// ── commands for stored events ──
// The part data a queued command names as its owner (context primary +0x30) must be the list that holds the event.
static bool commandOwner(const mr::MRow& row, uintptr_t data, uintptr_t ctx, uintptr_t agg) {
    uintptr_t a = 0, b = 0;
    return data && midiAggregate(agg) && mr::heapObject(data) && wgate(ctx - 0xe0, "d.ctx.owner26", false) && rdv(ctx - 0xe0 + 0x30, a) && a == data && rdv(row.at + mr::kOwner, b) && b == data;
}
// Append an own, filled command: the aggregate takes our reference.
static bool queueCommand(uintptr_t enqueue, uintptr_t agg, uintptr_t cmd) {
    reinterpret_cast<void (*)(void*, void*)>(callAddress(enqueue))(reinterpret_cast<void*>(agg - wf::kAggPrimaryInIface), reinterpret_cast<void*>(cmd)); wcall(); ++run.calls;
    uintptr_t macro = 0;
    if (!modeIsZero(agg) || !rdv(agg + wf::kAggMacro, macro) || !macro) { run.why = "event_command_native_macro_missing"; return false; }
    return true;
}
// An empty command from the host's own factory; nothing is written into it before its class is known.
static uintptr_t makeCommand(const char* factory, const char* pinned, size_t end) {
    const uintptr_t make = midiFixed(factory);
    if (!make) { run.why = "event_command_factory_gate_refused"; return 0; }
    const uintptr_t cmd = reinterpret_cast<uintptr_t (*)()>(callAddress(make))(); wcall(); ++run.calls;
    if (!cmd) { run.why = "event_command_factory_failed"; return 0; }
    unsigned char fields[0x20];
    if (!wgate(cmd, pinned, false) || !rd(cmd + 0x28, fields, end - 0x28)) {
        ++run.ledger.unreleasable; run.ledger.unreleasableWhy = "event_command_identity_unverified"; run.why = "event_command_identity_unverified"; return 0;
    }
    return cmd;
}
// Kinds of MMidiSetValueCommand (R20-D cmd.value.fields): 4 channel pressure, 5 pitch bend. The typed setters cannot do these two:
// slot 9 has no branch for a stored channel pressure event, and it writes 7 bits into a bend.
static bool stageValueCommand(const mr::MRow& row, int kind, double value, uintptr_t data, uintptr_t ctx, uintptr_t agg) {
    const uintptr_t enqueue = midiFixed("fx.curve.enqueue");
    if (!enqueue || !commandOwner(row, data, ctx, agg)) { run.why = "value_command_event_or_owner_unqualified"; return false; }
    const uintptr_t cmd = makeCommand("cmd.value.new", "d.cmd.value.do", 0x48);
    if (!cmd) return false;
    *reinterpret_cast<uintptr_t*>(cmd + 0x28) = row.at; *reinterpret_cast<uintptr_t*>(cmd + 0x30) = data;
    *reinterpret_cast<int32_t*>(cmd + 0x38) = kind; *reinterpret_cast<double*>(cmd + 0x40) = value;
    return queueCommand(enqueue, agg, cmd);
}
static bool stageSysexCommand(const wc::Row& r, const mr::MRow& row, uintptr_t data, uintptr_t ctx, uintptr_t agg) {
    const uintptr_t enqueue = midiFixed("fx.curve.enqueue");
    if (!enqueue || row.payloadWhy || !commandOwner(row, data, ctx, agg)) { run.why = "exact_stored_SysEx_owner_required"; return false; }
    const uintptr_t main = makeFamily(midi_tick::SysEx);
    if (!main) return false;
    uintptr_t chunk = 0, addRef = 0, cmd = 0;
    if (sysexInto(main, r)) {
        if (!rdv(main + mr::kSysexChunk, chunk) || chunk == row.chunk || !(addRef = wtarget(chunk, "d.sysex.chunkAddRef"))) run.why = "sysex_chunk_reference_gate_refused";
        else cmd = makeCommand("cmd.sysex.new", "d.cmd.sysex.do", 0x40);
    }
    if (cmd) {   // the command holds its own reference on the new bytes; executing swaps them with the stored ones, undo swaps back
        reinterpret_cast<ReleaseFn>(callAddress(addRef))(reinterpret_cast<void*>(chunk)); wcall(); ++run.calls;
        *reinterpret_cast<uintptr_t*>(cmd + 0x28) = row.at; *reinterpret_cast<uintptr_t*>(cmd + 0x30) = data; *reinterpret_cast<uintptr_t*>(cmd + 0x38) = chunk;
    }
    releaseFamily(main, midi_tick::SysEx);
    return cmd && queueCommand(enqueue, agg, cmd);
}
// The generic setter queues MMuteCommand on a PProjectEdit in mode 0, the same branch as setName. A setter that wrote at once
// would be seen by the next boundary check, as 15 checks it (midi-note-mute-stage.inc).
static bool stageStoredMute(const mr::MRow& row, bool mute, uintptr_t ctx, uintptr_t agg, const MidiBoundary& boundary) {
    if (row.muted == mute) return true;
    const uintptr_t t = midiAggregate(agg) ? wtarget(row.id, eventTypePin(row.kind)) : 0;
    if (!t || !setter_guard::allowed(row.at, ctx, agg, {})) { run.why = "mute_call_gate_refused"; return false; }
    run.lastResult = reinterpret_cast<int32_t (*)(void*, void*, bool, void*)>(callAddress(t))(reinterpret_cast<void*>(row.id), reinterpret_cast<void*>(ctx), mute, reinterpret_cast<void*>(agg));
    wcall(); ++run.calls;
    if (run.lastResult != 0) { run.why = "host_mute_setter_rejected"; return false; }
    return boundary.current(&row);
}
