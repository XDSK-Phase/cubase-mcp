// What a MixConsole step changed, read from the controls themselves (memory only).
// Included by host16_mixer_write.inc before opMixHistory.

// ── every control this lane can read, on every channel: the proof of a step that our history read does not show ──
// 15 proves a step by the plug-in in the slot (slot clause) or by a change of the two command states. On 16 both commands answered "enabled"
// before and after (W2d c-02), so there a step that worked would be reported as unproven, and the caller might send it again.
struct StepCell { unsigned serial = 0, slot = 0; const char* what = nullptr; float value = NAN; uintptr_t id = 0; };   // slot: 1-based, 0 = none; id: plug-in or route
using StepCells = std::vector<StepCell>;
// Made at first use: nothing of ours may be constructed when the DLL loads (check_inert_paths.py).
static StepCells& stepA() { static auto* p = new StepCells; return *p; }
static StepCells& stepB() { static auto* p = new StepCells; return *p; }
static void stepPump(DWORD milliseconds) {   // 15 editPumpFor (selection_commands.inc:147): posted messages only, no input
    const ULONGLONG start = GetTickCount64(); MSG m;
    for (;;) {
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE | PM_QS_POSTMESSAGE)) { TranslateMessage(&m); DispatchMessageW(&m); }
        if (GetTickCount64() - start >= milliseconds) return;
        Sleep(5);
    }
}
static bool readStepCells(StepCells& cells) {
    cells.clear();
    static mx::MixRoot root; static Target t; static Obs o;
    mx::resetRequest();
    if (!mx::pinsOk()) return false;
    mx::findRoot(root);
    if (root.error) return false;
    auto add = [&](uintptr_t ch, int cls, unsigned serial, const mp::Field& def, uintptr_t holder, unsigned slot) {
        if (cls >= 0 && (def.absentBit & mp::kChannelClasses[cls].absent)) return;
        uintptr_t panner = 0, vt = 0;
        if (def.hop) { if (!rdv(holder + def.hop, panner) || !panner || !rdv(panner, vt) || vt != state.base + def.hopVt0) return; holder = panner; }
        rc::resetInPlace(t); t.channel = ch; t.channelClass = cls;
        if (bindMember(t, holder, &def, 1u << def.valueClass)) { observe(t, &def, o); if (std::isfinite(o.raw)) cells.push_back({serial, slot, def.name, o.raw, 0}); }
    };
    auto route = [&](unsigned serial, const char* what, uintptr_t binding, unsigned slot) {
        uintptr_t vt = 0; int32_t current = 0;
        if (rdv(binding, vt) && vt == state.base + mf::kBusVt0 && rdv(binding + mf::kBusCurrent, current)) cells.push_back({serial, slot, what, NAN, static_cast<uint32_t>(current)});
    };
    for (unsigned i = 0; i < root.ch.count; ++i) {
        const uintptr_t ch = mx::childAt(root.ch, i);
        const unsigned serial = ch ? mx::serialFor(ch) : 0;
        if (!serial) return false;
        const int cls = channelClassOf(ch);
        for (const auto& def : mp::kFields) if (def.owner == mp::Owner::Channel) add(ch, cls, serial, def, ch, 0);
        if (cls < 0) continue;
        for (const auto& s : is::kStrip) { rc::resetInPlace(t); t.channel = ch; t.channelClass = cls; if (resolveStrip(s, t)) { observe(t, &s.field, o); if (std::isfinite(o.raw)) cells.push_back({serial, 0, s.field.name, o.raw, 0}); } }
        route(serial, "input_route", ch + mf::kBusInput, 0); route(serial, "output_route", ch + mf::kBusOutput, 0);
        unsigned matches = 0; const uintptr_t folder = mx::sendsFolder(ch, matches);
        if (matches == 1) { const mx::MixKids k = mx::kids(folder); if (k.ok) for (unsigned n = 0; n < k.count; ++n) {
            const uintptr_t send = mx::childAt(k, n); uintptr_t vt = 0;
            if (!send || !rdv(send, vt) || vt != state.base + mp::kSendSlotVt0) continue;
            for (const auto& def : mp::kFields) if (def.owner == mp::Owner::Send) add(ch, cls, serial, def, send, n + 1);
            route(serial, "send_route", send + mf::kBusSend, n + 1);
        } }
        for (int n = 0; n < 16; ++n) {
            rc::resetInPlace(t); t.channel = ch; t.channelClass = cls;
            const uintptr_t slot = insertSlotOf(t, n); uintptr_t effect = 0;
            if (!slot) break;
            if (rdv(slot + mf::kSlotEffect, effect)) cells.push_back({serial, static_cast<unsigned>(n + 1), "insert_plugin", NAN, effect});
            if (effect) for (const auto* def : {&kInsertOnField, &kInsertBypassField}) {
                rc::resetInPlace(t); t.channel = ch; t.channelClass = cls;
                if (resolveInsert(def, n, t)) { observe(t, def, o); if (std::isfinite(o.raw)) cells.push_back({serial, static_cast<unsigned>(n + 1), def->name, o.raw, 0}); }
            }
        }
    }
    return true;
}
static bool guardedStepCells(StepCells& cells) {
    bool ok = false;
    auto body = [&] { NativeRegionCacheScope regions; ok = readStepCells(cells); };
    if (!H16_GUARD(body, "host16_mixer_step_cells")) { cells.clear(); return false; }
    return ok;
}
static bool cellMoved(const StepCell& a, const StepCell& b) { return a.id != b.id || !sameCell(a.value, b.value); }
// While the transport runs, playing automation moves the values of a channel whose automation read is on: reported, no proof of a step.
// Solo, record, monitor and the two automation switches are not automated.
static bool automated(const StepCell& c) {
    if (!std::isfinite(c.value)) return false;
    for (const char* n : {"solo", "recordEnable", "monitor", "readEnable", "writeEnable"}) if (!strcmp(c.what, n)) return false;
    return true;
}
struct StepMove { size_t a = 0, b = 0; bool counts = true; };
static std::vector<StepMove>& stepMoves() { static auto* p = new std::vector<StepMove>; return *p; }
// A control that is in one frame only does not count: it may have become readable or gone for another reason.
static unsigned movedCells(bool rolling) {
    stepMoves().clear();
    std::vector<unsigned> reading;   // channels with automation read on, before or after
    if (rolling) for (const auto* all : {&stepA(), &stepB()}) for (const auto& c : *all) if (c.value != 0.0f && !strcmp(c.what, "readEnable")) reading.push_back(c.serial);
    unsigned n = 0; size_t at = 0; const size_t size = stepB().size();
    for (size_t i = 0; i < stepA().size(); ++i) {
        const StepCell& a = stepA()[i];
        for (size_t k = 0; k < size; ++k) {   // from where the last one was found: both frames have the same order
            const size_t j = (at + k) % size; const StepCell& b = stepB()[j];
            if (b.serial != a.serial || b.slot != a.slot || strcmp(b.what, a.what)) continue;
            at = j + 1;
            if (cellMoved(a, b)) {
                const bool counts = !(automated(a) && std::find(reading.begin(), reading.end(), a.serial) != reading.end());
                stepMoves().push_back({i, j, counts}); n += counts;
            }
            break;
        }
    }
    return n;
}
static void emitMovedCells(FILE* f, bool known) {   // after movedCells
    if (!known) { fputs(",\"changed_controls\":null", f); return; }
    fputs(",\"changed_controls\":[", f); bool comma = false;
    for (const StepMove& m : stepMoves()) {
        const StepCell &a = stepA()[m.a], &b = stepB()[m.b];
        if (comma) fputc(',', f);
        comma = true;
        fprintf(f, "{\"track_id\":\"%llx-%u\",\"control\":\"%s\",\"slot\":", static_cast<unsigned long long>(mx::epoch), a.serial, a.what);
        if (a.slot) fprintf(f, "%u", a.slot - 1); else fputs("null", f);
        if (std::isfinite(a.value) || std::isfinite(b.value)) { fputs(",\"before\":", f); num(f, a.value); fputs(",\"after\":", f); num(f, b.value); }
        else fprintf(f, ",\"before\":\"%llx\",\"after\":\"%llx\"", static_cast<unsigned long long>(a.id), static_cast<unsigned long long>(b.id));
        if (!m.counts) fputs(",\"may_be_playing_automation\":true", f);
        fputc('}', f);
    }
    fputc(']', f);
}
