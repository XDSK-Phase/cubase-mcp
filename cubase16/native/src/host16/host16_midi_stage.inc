#pragma once
// P1. Only reached via stageAndSubmit's existing acquisition / level / ownership
// checks. No field of a stored event is assigned by this bridge. Mutations use native setters
// or a queued native command (R18-A constructor, or an empty command from the host's factory
// whose parameters 15 fills in the same way). Nothing here touches UI.
namespace mawp = host16::automation_write_profile;
namespace mwf = host16::automation_write_profile::facts;
static constexpr const char* midiCurveFns[] = {"fx.curve.factory", "fx.curve.bezierSet", "fx.curve.alloc", "fx.curve.ctor", "fx.curve.enqueue",
    "fac.pitchBend", "fac.pressure", "fac.polyPressure", "fac.program", "fac.sysex", "cmd.value.new", "cmd.sysex.new"};   // every fixed function of level 4: in the report and in the plan
static const char* eventTypePin(uint8_t kind) {
    namespace mt = midi_tick;
    switch (kind) {
        case mt::Note: return "d.note.setMuted";
        case mt::CC: return "d.cc.setMuted";
        case mt::Program: return "d.program.setMuted";
        case mt::PitchBend: return "d.pitchBend.setMuted";
        case mt::PolyPressure: return "d.polyPressure.setMuted";
        case mt::Pressure: return "d.pressure.setMuted";
        case mt::SysEx: return "d.sysex.setMuted";
        default: return nullptr;
    }
}
static uint8_t insertedKind(const wc::Row& r) {
    namespace mt = midi_tick;
    if (r.op == wc::RowOp::InsertNote) return mt::Note;
    if (r.op == wc::RowOp::InsertCC) return mt::CC;
    if (r.op == wc::RowOp::InsertSysex) return mt::SysEx;
    return r.family == wc::Family::Bend ? mt::PitchBend : r.family == wc::Family::Pressure ? mt::Pressure : r.family == wc::Family::Poly ? mt::PolyPressure : mt::Program;
}
static bool isKind(uintptr_t main, uint8_t kind) {
    if (kind == midi_tick::SysEx) return mr::isSysex(main);
    const auto* c = mr::eventClass(main); return c && c->kind == kind;
}
static void projectFields(const wc::Row& r, mr::MRow& x);   // host16_midi_verify.inc
static bool detachedSnapshot(const wc::Row& r, uintptr_t main, const PartFrame& pf, Resolved& x);
static const char* channelId(uint8_t kind) {
    namespace mt = midi_tick;
    switch (kind) {
        case mt::Note: return "w.note.setChannel";
        case mt::CC: return "w.cc.setChannel";
        case mt::Program: return "d.program.setChannel";
        case mt::PitchBend: return "d.pitchBend.setChannel";
        case mt::PolyPressure: return "d.polyPressure.setChannel";
        case mt::Pressure: return "d.pressure.setChannel";
        default: return nullptr;
    }
}
// PProjectEdit @0/@16 (R12-Midi aggregate twins): the aggregate native commands are queued on.
static bool midiAggregate(uintptr_t agg) {
    return agg > wf::kAggPrimaryInIface && modeIsZero(agg) &&
           wgate(agg, "w.agg.setMode", false) &&
           mr::vtIs(agg - wf::kAggPrimaryInIface, 0, 0x446d3b8, ".?AVPProjectEdit@Steinberg@@", 0);
}
// Only for an event that is not in a part yet; stageStoredMute mutes stored ones.
static bool muteFreshInsert(const wc::Row& r, uintptr_t main, const PartFrame& pf) {
    const uint8_t kind = insertedKind(r);
    uintptr_t owner = 1; uint32_t refs = 0;
    if (!r.inserting() || r.id || !main || !r.hasMute || !r.mute || !isKind(main, kind) || pf.partEvent == main ||
        beforeById.at(main + 0x20) >= 0 || !rdv(main + mr::kOwner, owner) || owner ||
        !rdv(main + wf::kRefCountInPrimary, refs) || refs != 1) {
        run.why = "mute_requires_a_fresh_detached_insert"; return false;
    }
    const uintptr_t generic = main + 0x20;
    const uintptr_t t = wtarget(generic, eventTypePin(kind));
    if (!t) { run.why = "mute_call_gate_refused"; return false; }
    using Mute = int32_t (*)(void*, void*, bool, void*);
    run.lastResult = reinterpret_cast<Mute>(callAddress(t))(reinterpret_cast<void*>(generic), nullptr, true, nullptr);
    wcall(); ++run.calls;
    if (run.lastResult != 0) { run.why = "host_mute_setter_rejected"; return false; }
    return true;
}
static const host16::fixed::FixedTarget* midiFixedRow(const char* id) {
    const auto* t = host16::fixed::find(host16::fixed::kRows, id);
    return t ? t : host16::fixed::find(host16::midi_family16::kFixed, id);
}
static host16::fixed::FixedResult midiCheckFixed(const char* id) {
    const auto* t = midiFixedRow(id);
    return host16::fixed::check(state.base, t, [](uintptr_t a) { return rc::imageClass(state.report.image, a) == rc::AddressClass::ImageCode; }, Reader{});
}
static uintptr_t midiFixed(const char* id) {
    const auto r = midiCheckFixed(id);
    if (r.ok) return state.base + midiFixedRow(id)->rva;
    if (!gateLog.id) { gateLog.id = id; gateLog.why = r.why; }
    return 0;
}
static bool sameCurveCommand(uintptr_t cmd, uintptr_t point, uintptr_t owner, uintptr_t curve) {
    uintptr_t vt = 0, iface = 0, p = 0, s = 0, recipient = 0, c = 0, undo = 0;
    return wgate(cmd, "d.cmd.curve.do", false) &&
           rdv(cmd, vt) && vt == state.base + mwf::kCurveCmdVtRva && rdv(cmd + 0x10, iface) && iface == state.base + mwf::kCurveCmdIfaceVtRva &&
           rdv(vt + 8 * 26, undo) && undo == state.base + mwf::kCurveCmdUndoRva &&
           rdv(cmd + mwf::kCmdPoint, p) && p == point && rdv(cmd + mwf::kCmdShapeIface, s) && s == point + 0x98 &&
           rdv(cmd + mwf::kCmdRecipient, recipient) && recipient == owner && rdv(cmd + mwf::kCmdCurve, c) && c == curve;
}
static bool curveRecipient(const mr::MRow& row, uintptr_t data, uintptr_t ctx) {
    // Same native notification owner via both original routes (R20 D, §3).
    const uintptr_t cp = ctx - 0xe0;
    namespace mt = midi_tick;
    uintptr_t vt = 0, getter = 0, a = 0, b = 0;
    const char* get = row.kind == mt::CC ? "d.cc.curveGet" : row.kind == mt::PitchBend ? "d.pitchBend.curveGet" : row.kind == mt::Pressure ? "d.pressure.curveGet" : row.kind == mt::PolyPressure ? "d.polyPressure.curveGet" : nullptr;
    const char* set = row.kind == mt::CC ? "d.cc.curveSet" : row.kind == mt::PitchBend ? "d.pitchBend.curveSet" : row.kind == mt::Pressure ? "d.pressure.curveSet" : "d.polyPressure.curveSet";
    if (!get || !isKind(row.at, row.kind)) return false;
    return data && mr::heapObject(data) && wgate(cp, "d.ctx.owner26", false) && rdv(cp + 0x30, a) &&
           wgate(row.at + 0x98, get, false) && wgate(row.at + 0x98, set, false) && rdv(row.at, vt) &&
           rdv(vt + 8 * 75, getter) && getter == state.base + 0x15f5e20 && mr::bytesAt(0x15f5e20, "05:20079dcb13f6f722cbd484a7ab5f1afc081ce44433d165cfd9f3a95d2d319332") &&
           rdv(row.at + mr::kOwner, b) && a == data && b == data;
}
static bool stageMidiCurve(const mr::MRow& row, const wc::Curve& shape, uintptr_t data, uintptr_t ctx, uintptr_t agg) {
    auto fail = [](const char* why) { run.why = why; return false; };
    if (!row.curveOwner || row.curveWhy || !midiAggregate(agg) || !curveRecipient(row, data, ctx) || !mr::curveUnchanged(row))
        return fail("curve_event_interface_owner_or_original_shape_unqualified");
    if (shape.same(row.curve)) return true;
    const uintptr_t make = midiFixed(midiCurveFns[0]), set = midiFixed(midiCurveFns[1]), alloc = midiFixed(midiCurveFns[2]),
                    ctor = midiFixed(midiCurveFns[3]), enqueue = midiFixed(midiCurveFns[4]);
    if (!make || !set || !alloc || !ctor || !enqueue) return fail("curve_fixed_target_gate_refused");
    const bool bezier = shape.shape == wc::Shape::Bezier;
    const char* releaseId = bezier ? "w.curve.bezierRelease" : "w.curve.simpleRelease";
    uintptr_t raw = 0;
    using Make = uintptr_t* (*)(uintptr_t*, int);
    const uintptr_t* slot = reinterpret_cast<Make>(callAddress(make))(&raw, static_cast<int>(shape.shape)); wcall(); ++run.calls;
    if (!raw) return fail("curve_factory_returned_null");
    auto unreleasable = [](const char* reason) {
        ++run.ledger.unreleasable; run.ledger.unreleasableWhy = reason;
        run.why = reason; return false;
    };
    if (slot != &raw || !wgate(raw, releaseId, true) || raw == row.curveOwner) return unreleasable("curve_factory_returned_unverified_object");
    auto release = [&]() {
        const uintptr_t t = wtarget(raw, releaseId);
        if (!t) return unreleasable("curve_release_gate_refused");
        reinterpret_cast<ReleaseFn>(callAddress(t))(reinterpret_cast<void*>(raw)); wcall(); ++run.calls; return true;
    };
    // A mutable detached Bezier must not alias any captured original.
    if (bezier) {
        uint32_t references = 0;
        if (!rdv(raw + wf::kRefCountInPrimary, references) || references != 1) { release(); return fail("curve_factory_not_detached"); }
        reinterpret_cast<void (*)(void*, const float*)>(callAddress(set))(reinterpret_cast<void*>(raw), shape.xyw); wcall(); ++run.calls;
    }
    wc::Curve observed;
    if (mr::curveSnapshot(raw, observed) || !shape.same(observed) || !curveRecipient(row, data, ctx) || !midiAggregate(agg)) {
        release(); return fail("curve_factory_effect_or_owner_unverified");
    }
    using Allocate = void* (*)(size_t);
    using Construct = void* (*)(void*, void*, void*, void*, const uintptr_t*);
    using Enqueue = void (*)(void*, void*);
    void* mem = reinterpret_cast<Allocate>(callAddress(alloc))(mwf::kCurveCmdSize); wcall(); ++run.calls;
    if (!mem) { release(); return fail("curve_command_allocation_failed"); }
    void* cmd = reinterpret_cast<Construct>(callAddress(ctor))(mem, reinterpret_cast<void*>(row.at), reinterpret_cast<void*>(row.at + 0x98),
                                                     reinterpret_cast<void*>(data), &raw); wcall(); ++run.calls;
    if (cmd != mem || !sameCurveCommand(reinterpret_cast<uintptr_t>(cmd), row.at, data, raw))
        return unreleasable("curve_command_identity_unverified");
    reinterpret_cast<Enqueue>(callAddress(enqueue))(reinterpret_cast<void*>(agg - wf::kAggPrimaryInIface), cmd); wcall(); ++run.calls;
    if (!release()) return false;
    uintptr_t macro = 0;
    if (!modeIsZero(agg) || !rdv(agg + wf::kAggMacro, macro) || !macro) return fail("curve_native_macro_missing");
    return true;
}
// Initialize a curve only on the new private event, while its sole reference
// still belongs to this insertion. Add remains the only history command.
static bool initializeCurve458(const wc::Row& r, uintptr_t main, const setter_guard::Fresh& fresh,
                               const MidiBoundary& boundary) {
    namespace mt = midi_tick;
    const uint8_t kind = insertedKind(r);
    auto owns = [&]() {
        return setter_guard::allowed(main, 0, 0, fresh) && isKind(main, kind) &&
               beforeById.at(main + 0x20) < 0 && main != boundary.part.partEvent;
    };
    if (!boundary.current()) return false;
    if (!r.inserting() || r.id || !r.hasCurve || !mr::canCurve(kind) || !owns())
        return boundary.refuse("curve_requires_a_fresh_detached_insert");
    const char* set = kind == mt::CC ? "d.cc.curveSet" : kind == mt::PitchBend ? "d.pitchBend.curveSet" :
                      kind == mt::Pressure ? "d.pressure.curveSet" : "d.polyPressure.curveSet";
    mr::MRow row{};
    row.at = main; row.kind = kind;
    if (mr::readCurveOwner(row, row.curveOwner, row.curve))
        return boundary.refuse("detached_curve_initial_shape_unknown");
    if (r.curve.same(row.curve)) return true;
    const bool bezier = r.curve.shape == wc::Shape::Bezier;
    const char* drop = bezier ? "w.curve.bezierRelease" : "w.curve.simpleRelease";
    const uintptr_t make = midiFixed(midiCurveFns[0]);
    const uintptr_t points = bezier ? midiFixed(midiCurveFns[1]) : 0;
    if (!make || (bezier && !points) || !owns())
        return boundary.refuse("detached_curve_factory_gate_refused");
    uintptr_t raw = 0;
    using Make = uintptr_t* (*)(uintptr_t*, int);
    const uintptr_t* slot = reinterpret_cast<Make>(callAddress(make))(&raw, static_cast<int>(r.curve.shape));
    wcall(); ++run.calls;
    if (!raw) return boundary.refuse("detached_curve_factory_failed");
    auto unknown = [&](const char* why) {
        ++run.ledger.unreleasable; run.ledger.unreleasableWhy = why;
        return boundary.refuse(why);
    };
    if (slot != &raw || raw == row.curveOwner || !wgate(raw, drop, true))
        return unknown("detached_curve_factory_identity_unknown");
    auto release = [&](const char* slotType, uintptr_t installed) {
        const uintptr_t target = wtarget(raw, slotType);
        if (!target) return unknown("detached_curve_release_unverified");
        uint32_t refs = 0;
        if (!rdv(raw + wf::kRefCountInPrimary, refs) || refs < (raw == installed ? 2u : 1u))
            return unknown("detached_curve_slot_ownership_unverified");
        reinterpret_cast<ReleaseFn>(callAddress(target))(reinterpret_cast<void*>(raw));
        wcall(); ++run.calls;
        return true;
    };
    auto abandon = [&](const char* why) {
        if (!release(drop, 0)) return false;
        return why ? boundary.refuse(why) : false;
    };
    if (bezier) {
        uint32_t refs = 0;
        if (!rdv(raw + wf::kRefCountInPrimary, refs) || refs != 1)
            return abandon("detached_bezier_not_private");
        reinterpret_cast<void (*)(void*, const float*)>(callAddress(points))(reinterpret_cast<void*>(raw), r.curve.xyw);
        wcall(); ++run.calls;
    }
    wc::Curve made;
    if (mr::curveSnapshot(raw, made) || !r.curve.same(made))
        return abandon("detached_curve_factory_shape_mismatch");
    if (!boundary.current()) return abandon(nullptr);
    const uintptr_t target = wtarget(main + 0x98, set);
    if (!target || !owns() || !mr::curveUnchanged(row)) return abandon("detached_curve_target_changed");
    // Same writable strong-reference slot as MChangeCurveCommand's execute
    // method. Its result is the slot after the call, never a return register.
    // The original event's owner here is borrowed and never released by us.
    const uintptr_t offered = raw;
    using SetCurve = void (*)(void*, uintptr_t*);
    reinterpret_cast<SetCurve>(callAddress(target))(reinterpret_cast<void*>(main + 0x98), &raw);
    wcall(); ++run.calls;
    uintptr_t installed = 0;
    if (!owns() || !rdv(main + 0xa0, installed) ||
        (raw && raw != offered && raw != row.curveOwner))
        return unknown("detached_curve_slot_result_unknown");
    if (raw) {
        // Drop only the reference still held by our slot. An exchanged
        // reference must pass its own class gate. A cleared slot owns none.
        const char* slotType = raw == offered ? drop :
            row.curve.shape == wc::Shape::Bezier ? "w.curve.bezierRelease" : "w.curve.simpleRelease";
        if (!release(slotType, installed)) return false;
    }
    // Existing detachedSnapshot independently verifies the requested shape
    // after dropping the factory reference. verify() matches the event's
    // actual ID and curve following the one aggregate submission.
    return installed == offered || boundary.refuse("detached_curve_not_installed");
}
#include "host16_midi_family16.inc"
// A stored note in Cubase 16.0.5.174 queues an OffVelocity command whose
// value is old_byte / 127 (P380/009), even for a different requested byte.
// Keep the host's command, event and ownership. Populate only the new
// staged value in our mode-zero edit, as in 15's normalized command path.
// Nothing in the Part, history or previous commands is written here.
namespace release381 {
namespace m=host16_part_stretch;
struct End { uintptr_t macro=0,head=0,tail=0; int32_t count=0; };
static bool readEnd(uintptr_t agg,End& out) {
    if (!agg || !modeIsZero(agg) || !rdv(agg+wf::kAggMacro,out.macro)) return false;
    if (!out.macro) return true;
    uintptr_t v=0; uint16_t policy=0;
    const char* why=nullptr;
    if (!mr::heapObject(out.macro) || out.macro>UINTPTR_MAX-m::kMacroBytes ||
        !rdv(out.macro,v) || v!=state.base+m::kMacroVt || !vtableAddressOk(v) ||
        !rc::rttiIs(state.report.image,v,".?AVMMacroCommand@Steinberg@@",0,Reader{},&why) ||
        !rdv(out.macro+16,v) || v!=state.base+m::kMacroVt16 || !vtableAddressOk(v) ||
        !rc::rttiIs(state.report.image,v,".?AVMMacroCommand@Steinberg@@",16,Reader{},&why)) return false;
    const auto list=out.macro+m::kMacroList;
    if (!rdv(list,v) || v!=state.base+m::kMacroListVt ||
        !rdv(list+0x14,policy) || policy!=1 || !rdv(list+m::kListCount,out.count) ||
        !rdv(list+m::kListHead,out.head) || !rdv(list+m::kListTail,out.tail)) return false;
    if (!out.count) return !out.head && !out.tail;
    return out.count>0 && out.head && (out.count==1)==(out.head==out.tail) &&
        mr::heapObject(out.tail) && out.tail<=UINTPTR_MAX-0x18 && rdv(out.tail+m::kNodeNext,v) && !v;
}
// R12 dual RTTI views of MMidiSetOffVelocityCommand. Independent matches
// for its do in R12 and R20. It is never called by the bridge.
static bool views380(uintptr_t child,uintptr_t& primary) {
    const char* tag=".?AVMMidiSetOffVelocityCommand@Steinberg@@";
    uintptr_t at=0,vt=0,vt16=0,do25=0;
    if (!mr::heapObject(child) || !rdv(child,at)) return false;
    if (at==state.base+0x42949a0) primary=child;
    else if (at==state.base+0x4294ab0 && child>=16) primary=child-16;
    else return false;
    const char* w1=nullptr; const char* w2=nullptr;
    return primary && primary<=UINTPTR_MAX-0x48 && mr::heapObject(primary) &&
        rdv(primary,vt) && vt==state.base+0x42949a0 && vtableAddressOk(vt) &&
        rdv(primary+16,vt16) && vt16==state.base+0x4294ab0 && vtableAddressOk(vt16) &&
        rc::rttiIs(state.report.image,vt,tag,0,Reader{},&w1) &&
        rc::rttiIs(state.report.image,vt16,tag,16,Reader{},&w2) &&
        rdv(vt+25*sizeof(uintptr_t),do25) && do25==state.base+0x2213c90;
}
static bool bind(const End& prev,uintptr_t agg,const mr::MRow& row,uintptr_t data,int requested) {
    End current;
    uintptr_t oldTail=0,next=0,item=0,cmd=0,ev=0,owner=0;
    int32_t kind=0; double slot=0;
    if (!readEnd(agg,current) || current.count<=0 || current.count-1!=prev.count ||
        (prev.macro && prev.macro!=current.macro) ||
        (prev.count && (prev.head!=current.head || !rdv(prev.tail+m::kNodeNext,next) || next!=current.tail)) ||
        !rdv(current.tail+0x10,oldTail) || oldTail!=prev.tail ||
        !rdv(current.tail+m::kNodeItem,item) || !views380(item,cmd) ||
        !rdv(cmd+0x28,ev) || ev!=row.at || !rdv(cmd+0x30,owner) || owner!=data ||
        !rdv(cmd+0x38,kind) || kind!=1 || !rdv(cmd+0x40,slot)) return false;
    const double wanted=wc::encode7(requested);
    if (slot==wanted) return true;
    if (slot!=row.releaseByte/127.0 && slot!=row.releaseNorm && slot!=requested/127.0) return false;
    // The freshly enqueued command owns this scalar. Submit and undo both
    // remain native. The event and all of its per-note data retain their IDs.
    memcpy(reinterpret_cast<void*>(cmd+0x40),&wanted,sizeof(wanted));
    return rdv(cmd+0x40,slot) && slot==wanted;
}
static bool stage(const mr::MRow& row, int value, uintptr_t data, uintptr_t ctx,
                  uintptr_t agg,const MidiBoundary& boundary) {
    End before;
    if (!boundary.current(&row)) return false;
    if (!readEnd(agg,before)) { run.why="note_release_queue_unavailable"; return false; }
    if (!callInt(row.at+0x40,"d.note.setRelease",reinterpret_cast<void*>(ctx),value,reinterpret_cast<void*>(agg)))
        return false;
    if (!bind(before,agg,row,data,value)) { run.why="note_release_command_not_bound"; return false; }
    return true;
}
} // namespace release381

// Keep the native dispatch and the shape of every queued command in the
// same code for both production and the isolated command-order regression.
struct StoredCalls {
    uintptr_t data, ctx, agg;
    const MidiBoundary& boundary;
    const mr::MRow& target;
    bool release(int v) const { return release381::stage(target,v,data,ctx,agg,boundary); }
    bool integer(uintptr_t typed, const char* name, int value) const {
        return boundary.current(&target) && callInt(typed, name, reinterpret_cast<void*>(ctx), value, reinterpret_cast<void*>(agg));
    }
    bool time(uintptr_t generic, const char* name, double value) const {
        return boundary.current(&target) && callTime(generic, name, reinterpret_cast<void*>(ctx), value, reinterpret_cast<void*>(agg));
    }
    bool curve(const mr::MRow& row, const wc::Curve& value) const { return boundary.current(&target) && stageMidiCurve(row, value, data, ctx, agg); }
    bool value(const mr::MRow& row, int kind, double normalized) const { return boundary.current(&target) && stageValueCommand(row, kind, normalized, data, ctx, agg); }
    bool sysex(const mr::MRow& row, const wc::Row& r) const { return boundary.current(&target) && stageSysexCommand(r, row, data, ctx, agg); }
    bool mute(const mr::MRow& row, bool on) const { return boundary.current(&target) && stageStoredMute(row, on, ctx, agg, boundary); }
};
template <class Sink>
static bool queueStored(const wc::Row& r, const Resolved& x, Sink& queue) {
    if (!x.target || r.id != x.target->id || x.target->id != x.target->at + 0x20 || !wc::hostRangeOk(r)) {
        run.why = "stored_event_identity_or_range_changed"; return false;
    }
    const auto& target = *x.target;
    if (r.hasTick || r.hasLength) if (const char* why = mr::expr::timingCheck(target)) { run.why = why; return false; }
    const uint8_t kind = target.kind;
    const uintptr_t typed = target.at + 0x40, generic = target.id;
    namespace mt = midi_tick;
    // Existing note moves can reinstate the original pitch. In the
    // v200 mixed editor the pitch command follows the timing commands.
    const bool pitchAfterTime306 = kind == mt::Note && r.hasTick && r.hasNumber;
    if (r.hasNumber && !pitchAfterTime306) {
        const char* id = kind == mt::Note ? "w.note.setNumber" : kind == mt::CC ? "w.cc.setNumber" : kind == mt::PolyPressure ? "d.polyPressure.setData1" : nullptr;
        if (!id) { run.why = "unsupported_event_number_field"; return false; }
        if (!queue.integer(typed, id, r.number)) return false;
    }
    if (r.hasValue && (kind == mt::PitchBend || kind == mt::Pressure)) {
        if (!(kind == mt::PitchBend ? queue.value(target, 5, wc::encode14(r.value)) : queue.value(target, 4, wc::encode7(r.value)))) return false;
    } else if (r.hasValue) {
        const char* id = kind == mt::Note ? "w.note.setValue" : kind == mt::CC ? "w.cc.setValue" : kind == mt::Program ? "d.program.setData1" :
                         kind == mt::PolyPressure ? "d.polyPressure.setValue7" : nullptr;
        if (!id) { run.why = "qualified_native_value_command_unavailable"; return false; }
        if (!queue.integer(typed, id, r.value)) return false;
    }
    if (r.hasRelease && (kind != mt::Note || !queue.release(r.release))) return false;
    if (r.hasChannel) {
        const char* id = channelId(kind);
        if (!id) { run.why = "event_has_no_channel"; return false; }
        if (!queue.integer(typed, id, r.channel)) return false;
    }
    if (r.hasTick) {
        const FamilyOps* family = familyOps(kind);
        if (!queue.time(generic, kind == mt::CC ? "w.cc.setStart" : kind == mt::Note ? "w.note.setStart" : family->start, x.startSeconds)) return false;
    }
    if (r.hasLength && (kind != mt::Note || !queue.time(generic, "w.note.setLength", x.lengthSeconds))) return false;
    if (pitchAfterTime306 && !queue.integer(typed, "w.note.setNumber", r.number)) return false;
    if (r.hasCurve && !queue.curve(target, r.curve)) return false;
    if (r.hex && !queue.sysex(target, r)) return false;
    if (r.hasMute && !queue.mute(target, r.mute)) return false;
    return true;
}
static bool stageStored(const wc::Row& r, const Resolved& x, uintptr_t data, uintptr_t ctx, uintptr_t agg, const MidiBoundary& boundary) {
    if (!ctx || !agg || !data || !modeIsZero(agg)) { run.why = "stored_context_or_aggregate_missing"; return false; }
    StoredCalls queue{data, ctx, agg, boundary, *x.target};
    return queueStored(r, x, queue);
}
static bool detachedSnapshot(const wc::Row& r, uintptr_t main, const PartFrame& pf, Resolved& x) {
    // Pin content and identity BEFORE Add. Never infer a default release velocity
    // or a default controller curve; retain the exact observed values.
    const uint8_t kind = insertedKind(r); const bool sysex = kind == midi_tick::SysEx;
    const auto* cls = sysex ? nullptr : mr::eventClass(main); uintptr_t owner = 1;
    if (!isKind(main, kind) || !rdv(main + mr::kOwner, owner) || owner ||
        beforeById.at(main + 0x20) >= 0 || pf.partEvent == main) { run.why = "detached_event_is_not_fresh"; return false; }
    auto& actual = x.inserted;
    if (const char* why = sysex ? mr::decodeSysex(main, actual) : mr::decode(main, *cls, actual)) { run.why = why; return false; }
    if (actual.local < 0 && !r.beforeZero) { run.why = "stored_tick_before_part_origin"; return false; }
    // The fields the row names, on top of what the event holds (a program change keeps its unused value field, pressure its unused number).
    mr::MRow want = actual; projectFields(r, want);
    if (actual.attrWhy || actual.curveWhy || actual.payloadWhy || actual.expression || (!sysex && actual.channel != (r.hasChannel ? r.channel : 0)) || actual.word != want.word ||
        actual.norm != want.norm || actual.sysexCount != want.sysexCount || actual.payloadHash != want.payloadHash || actual.muted != (r.hasMute && r.mute) ||
        (r.hasCurve && !r.curve.same(actual.curve)) ||
        (r.hasRelease && (actual.releaseByte != r.release || actual.releaseNorm != wc::encode7(r.release))) ||
        std::fabs(actual.local - r.tick) > midi_time::noise ||
        (actual.hasLength && std::fabs(actual.length - r.length) > midi_time::noise)) {
        run.why = "detached_event_does_not_match_request_before_add"; return false;
    }
    actual.local = static_cast<double>(r.tick);
    if (r.hasLength) actual.length = static_cast<double>(r.length);
    return true;
}
// Recheck membership, owner, geometry and all siblings directly, without a new
// project walk. This covers zero-target insert batches, unlike the original loop.
static bool pristineBeforeSubmit(const PartFrame& pf) {
    QueryPerformanceCounter(&mr::t0); // separate bounded read, after staging time
    uintptr_t data = 0, first = 0, last = 0; double g[3] = {};
    const mr::MRow* rows = frameRows[0];
    if (!mr::isPartEvent(pf.partEvent) || !rdv(pf.partEvent + mr::kPeData, data) || data != pf.data ||
        !mr::heapObject(data) || !mr::vtIs(data, 0, mr::kMidiPartVt, mr::kMidiPartClassName, 0) ||
        !rd(pf.partEvent + mr::kPeOffset, g, sizeof(g)) || g[0] != pf.offset || g[1] != pf.start || g[2] != pf.length ||
        !rdv(data + mr::kListFirst, first) || !rdv(data + mr::kListLast, last) ||
        (!pf.siblings303.count && (first != (pf.count ? rows[0].at : 0) || last != (pf.count ? rows[pf.count - 1].at : 0)))) return false;
    const bool mixed303=pf.siblings303.count!=0;
    mr::ScoreSiblings303 current303;
    uintptr_t at303=first, prev303=0;
    for (unsigned i = 0; i < pf.count; ++i) {
        const auto& r = rows[i];
        if (mixed303 && (!current303.gap(at303,prev303,r.at,data,pf.siblings303.count) || prev303!=r.previous)) return false;
        if (r.sysex) { if (!mr::isSysex(r.at)) return false; }
        else { const auto* c = mr::eventClass(r.at); if (!c || c->kind != r.kind) return false; }
        if (mixed303) {
            if (!mr::unchanged(r,data,r.previous,r.next)) return false;
            prev303=r.at; at303=r.next;
        } else if (!mr::unchanged(r, pf.data, i ? rows[i-1].at : 0, i+1 < pf.count ? rows[i+1].at : 0)) return false;
    }
    if (mixed303 && (!current303.gap(at303,prev303,0,data,pf.siblings303.count) || prev303!=last ||
                     !current303.same(pf.siblings303) || current303.links.h!=pf.siblings303.links.h)) return false;
    return !mr::identityMismatch;
}
