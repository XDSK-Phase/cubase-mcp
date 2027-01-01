// Lane "filters": key range, velocity range and transpose of each Instrument Stack layer; its on switch is read only. Included inside mw after host16_signal_midi.inc.
//   inspect_stack_layer_filters:<scope>                                             level 0, memory only
//   set_stack_layer_filters:<scope>:folder=R:layers=R,R,..:edits=0.kh.59,1.kl.60    mixer level 1; fields kl kh vl vh tr
// The filter belongs to the slot = the layer's place among the instrument / sampler / drum children, which is the order tr::sceneRead gives.
// layers= is the order the caller read. Another order now: refused, nothing called. Nothing else is judged here: Cubase clamps, the reply shows what it kept.
// Only the first eight layers have a slot: layers= names those.
// Cubase limits the low and high end of a range by each other, so the end that makes room goes first.
namespace p4 { namespace sf {
namespace sp = host16_stack_filters;
static bool readOpen() {
#ifdef HOST16_STACK_FILTERS_TEST_OPEN
    return (HOST16_STACK_FILTERS_TEST_OPEN() & 1) != 0;   // offline harness only
#else
    return sp::kReadObserved;
#endif
}
static bool setOpen() {
#ifdef HOST16_STACK_FILTERS_TEST_OPEN
    return (HOST16_STACK_FILTERS_TEST_OPEN() & 2) != 0;   // offline harness only
#else
    return sp::kSetObserved;
#endif
}
static bool setDerivedOpen() {   // a stack that plays through VstInstrumentMidiChannel: its own flag, on top of setOpen
#ifdef HOST16_STACK_FILTERS_TEST_OPEN
    return setOpen() && (HOST16_STACK_FILTERS_TEST_OPEN() & 4) != 0;   // offline harness only
#else
    return sp::kSetDerivedObserved;
#endif
}
static bool editOpen() {
#ifdef HOST16_STACK_FILTERS_TEST_OPEN
    return setOpen() && (HOST16_STACK_FILTERS_TEST_OPEN() & 8) != 0;   // offline harness only
#else
    return sp::kEditObserved;
#endif
}
static bool repairOpen() {
#ifdef HOST16_STACK_FILTERS_TEST_OPEN
    return editOpen() && (HOST16_STACK_FILTERS_TEST_OPEN() & 16) != 0;   // offline harness only
#else
    return sp::kRepairObserved;
#endif
}
enum Field : unsigned { KeyLow, KeyHigh, VelocityLow, VelocityHigh, Transpose, On, kFields };   // up to On: can be set
static constexpr const char* const kNames[kFields] = {"key_low", "key_high", "velocity_low", "velocity_high", "transpose", "on"};
static constexpr const char* const kWire[On] = {"kl", "kh", "vl", "vh", "tr"};
constexpr unsigned kSlots = host16_stack::kMaxLayers;
// The first class check that failed: what was there instead. Numbers relative to the module only, never an address.
struct Seen { const char *hop, *field, *pointer; uint32_t classRva, offset; };      // hop null = no check failed; classRva 0 = not in the image; offset = where in the object, 0 = its start
struct Layer {      // compared as bytes: no padding, always cleared first
    uintptr_t track, effect, value[kFields], target[2];
    const char* why[kFields];       // null = the number is read and means what the name says
    int32_t number[kFields], targets[2], active, raw;   // raw: bit k = number[k] was read though the range acts on something else
    Seen seen;
};
static_assert(sizeof(Seen) == 32 && sizeof(Layer) == 8 * (2 + kFields + 2 + kFields) + 4 * (kFields + 4) + sizeof(Seen), "Layer has no padding");
enum ChannelSet : uint32_t { NoChannel, MidiChannel, InstrumentMidiChannel };      // sp::kChannels, + 1
struct Marks { const char *owner, *parent; int32_t bypass, automation[1 + kSlots], inUse[kSlots]; uint32_t inUseRead, spare; };   // reported only, never a reason to refuse or to stop. -1 = not read. automation: the channel, then each layer's effect; 1 = has an automation object
// What a filter value says about the way Cubase ends an edit: whom it tells, and whether it uses the functions the mixer path of this bridge is pinned to. Read from
// its table and its fields only. Nothing here is an expectation: no answer refuses or closes anything.
constexpr unsigned kEditSlots[] = {1, 2, 10, 44, 45, 46, 47, 57, 59, 60}, kValues = 11;
constexpr unsigned kAllSlots = (1u << sizeof(kEditSlots) / sizeof(kEditSlots[0])) - 1;
struct ValueFacts { uint8_t cls, owner, face, flag, depth; uint16_t value, proxy, unread; };      // value, proxy, unread: one bit per kEditSlots. The others: 0 = not read, then the words of emitFacts. unread counts for a known class only
enum FactOwner : uint8_t { OwnerUnread, OwnerEffect, OwnerNull, OwnerProxy, OwnerOther };
struct Stack { uintptr_t folder, channel; const char* why; uint32_t layers, count, set, spare; Seen seen; Layer layer[kSlots]; Marks marks; ValueFacts facts[kSlots][kValues]; };   // marks last: same() leaves them out
static_assert(offsetof(Stack, marks) > offsetof(Stack, layer) && offsetof(Stack, facts) > offsetof(Stack, marks), "what same() leaves out is last");
// An all-stacks read follows the track scene. A set takes snapshots of just its own folder.
// Handles stay outside the SEH guards, including failed/aborted captures.
struct Frame {
    uint32_t stacks = 0;
    Stack* stack = nullptr;
    uintptr_t target = 0;
    explicit Frame(uintptr_t folder = 0) : target(folder) {}
    Frame(const Frame&) = delete;
    Frame& operator=(const Frame&) = delete;
    ~Frame() { if (stack) HeapFree(GetProcessHeap(), 0, stack); }
    bool prepare(unsigned rows) {
        if (stack) { HeapFree(GetProcessHeap(), 0, stack); stack = nullptr; }
        stacks = 0;
        if (!rows) return true;
        stack = static_cast<Stack*>(HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(Stack) * (target ? 1u : rows)));
        return stack != nullptr;
    }
};
static bool same(const Frame& a, const Frame& b) {
    if (a.target != b.target || a.stacks != b.stacks) return false;
    for (unsigned i = 0; i < a.stacks; ++i) if (memcmp(&a.stack[i], &b.stack[i], offsetof(Stack, marks))) return false;
    return true;
}

static bool codeOk() {
    for (const auto& c : sp::kCode) {
        unsigned char want[16] = {}, got[16] = {}; size_t n = 0;
        if (!::compat16::length(c.hex, sizeof(want), n) || !n || !rd(state.base + c.rva, got, n) || !::compat16::matches(c.hex, got, n)) return false;
    }
    for (const auto& g : sp::kGetters) if (!slotIs(g.vt, g.slot, g.rva)) return false;
    for (const auto& c : sp::kChannels) for (unsigned i = 0; i < 3; ++i) if (!rc::rttiIs(state.report.image, state.base + c.vt[i], c.rtti, sp::kFaces[i], Reader{}, nullptr)) return false;
    return true;
}
// The semitones the layer's note filter holds now. It can differ from the stored transpose. Reported only, never a reason to refuse.
static bool inUseOk() {
    for (const auto& c : sp::kInUseCode) {
        unsigned char want[16] = {}, got[16] = {}; size_t n = 0;
        if (!::compat16::length(c.hex, sizeof(want), n) || !n || !rd(state.base + c.rva, got, n) || !::compat16::matches(c.hex, got, n)) return false;
    }
    return true;
}
static void readInUse(Stack& s, bool ok) {
    s.marks.inUseRead = 0;
    for (unsigned n = 0; ok && !s.why && n < s.layers; ++n) if (s.layer[n].effect && rdv(s.layer[n].effect + sp::kTransposeInUse, s.marks.inUse[n])) s.marks.inUseRead |= 1u << n;
}
static void emitInUse(FILE* f, const Stack& s, unsigned n) { if (s.marks.inUseRead >> n & 1) fprintf(f, "%d", s.marks.inUse[n]); else fputs("null", f); }
static void seenObject(Seen& s, const char* hop, const char* field, bool got, uintptr_t p) {   // the first failure of a row is kept
    if (s.hop) return;
    uintptr_t vt = 0;
    s.hop = hop; s.field = field; s.pointer = !got ? "unreadable" : !p ? "null" : object(p) && rdv(p, vt) ? "ok" : "unreadable";
    s.classRva = static_cast<uint32_t>(rvaOf(vt));
}
static void seenAt(Seen& s, const char* hop, const char* field, uintptr_t at) { uintptr_t p = 0; const bool got = rdv(at, p); seenObject(s, hop, field, got, p); }
static void emitSeen(FILE* f, const Seen& s) {
    if (!s.hop) return;
    fputs(",\"seen\":{\"hop\":", f); js(f, s.hop); fputs(",\"field\":", f); js(f, s.field); fputs(",\"pointer\":", f); js(f, s.pointer);
    if (s.classRva) fprintf(f, ",\"class_rva\":\"%x\"", s.classRva); else fputs(",\"class_rva\":null", f);
    if (s.offset) fprintf(f, ",\"offset\":\"%x\"", s.offset);
    fputc('}', f);
}
static constexpr struct { uint32_t vt; const char* name; } kFactClasses[] = {{0, "other"}, {sp::kIntDefVt, "IntDefValue"}, {sp::kIntVt, "IntValue"}, {sp::kNoteVt, "PMidiNoteValue"}, {sp::kListVt, "StringListValue"}, {sp::kRangeVt, "PTPRangeValue"}};
static const calls::CallTarget* mixerRow(uintptr_t vt, unsigned slot) { for (const auto& r : mp::kTargets) if (r.vtableRva == vt && r.slot == slot) return &r; return nullptr; }
static void slotFacts(uintptr_t table, ValueFacts& v) {      // the form is found, not assumed: every table is compared with both
    uintptr_t at = 0;
    for (unsigned i = 0; i < sizeof(kEditSlots) / sizeof(kEditSlots[0]); ++i) {
        const unsigned slot = kEditSlots[i]; const uint16_t bit = static_cast<uint16_t>(1u << i);
        const auto *a = mixerRow(sp::kValueVt, slot), *b = mixerRow(host16::mixer_values::kVtValueProxy0, slot);
        if (!a || !b || !rdv(table + 8ull * slot, at)) { v.unread |= bit; continue; }
        if (at == state.base + a->targetRva) v.value |= bit;
        if (at == state.base + b->targetRva) v.proxy |= bit;
        if (slot == 47) for (const auto& r : mp::kTargets) if (!strcmp(r.id, "mw.Param@0.slot47") && at == state.base + r.targetRva) v.value |= bit;      // a jump to the same function
    }
}
static ValueFacts valueFacts(uintptr_t value, uintptr_t effect, uintptr_t proxy = 0) {      // proxy: the range proxy this value stands behind
    ValueFacts v{}; uintptr_t vt = 0, at = 0, owner = 0, face = 0; uint32_t flags = 0; int32_t depth = 0;
    if (!object(value) || !rdv(value, vt)) return v;
    v.cls = 1; for (unsigned c = 1; c < sizeof(kFactClasses) / sizeof(kFactClasses[0]); ++c) if (vt == state.base + kFactClasses[c].vt) v.cls = static_cast<uint8_t>(c + 1);
    if (v.cls == 1) return v;      // an unknown class: its table and its fields are not judged
    slotFacts(vt, v);
    if (rdv(value + mf::kIface, face)) {
        const auto* row = mixerRow(sp::kValueFaceVt, 15);
        if (!rvaOf(face)) v.face = 1; else if (row && rdv(face + 8ull * 15, at)) v.face = at == state.base + row->targetRva ? 3 : 2;
    }
    if (rdv(value + mf::kOwner, owner)) v.owner = !owner ? OwnerNull : owner == effect ? OwnerEffect : proxy && owner == proxy ? OwnerProxy : OwnerOther;
    if (rdv(value + mf::kFlags, flags)) v.flag = flags & 0x200000u ? 2 : 1;
    if (vt != state.base + sp::kRangeVt || (rdv(value + sp::kInner, value) && object(value))) if (rdv(value + mf::kEditDepth, depth)) v.depth = depth ? 2 : 1;      // a range proxy hands the edit to its inner value
    return v;
}
static void layerFacts(const Layer& x, ValueFacts (&v)[kValues]) {      // the pointers are read again here: a value of a class the read does not take is to be told as "other"
    auto at = [](uintptr_t from, uint32_t offset) { uintptr_t p = 0; return from && rdv(from + offset, p) ? p : 0; };
    if (!x.effect) return;
    unsigned n = 0; v[n++] = valueFacts(at(x.effect, sp::kTranspose), x.effect);
    for (unsigned k = KeyLow; k <= VelocityHigh; ++k) {
        const uintptr_t range = at(x.effect, sp::kRange[k]);
        v[n++] = valueFacts(range, x.effect);
        v[n++] = vtIs(range, sp::kRangeVt) ? valueFacts(at(range, sp::kInner), x.effect, range) : ValueFacts{};
    }
    for (unsigned r = 0; r < 2; ++r) v[n++] = valueFacts(at(x.effect, sp::kTarget[r]), x.effect);
}
static bool factsControl() { ValueFacts v{}; slotFacts(state.base + sp::kValueVt, v); return v.value == kAllSlots; }      // Binding::Value must know its own functions. If not, the read is wrong
static void emitFacts(FILE* f, const Stack& s) {      // words and slot numbers only. No address, no offset, no difference of two
    static constexpr const char* const kValue[kValues] = {"transpose", "key_low", "key_low_inner", "key_high", "key_high_inner", "velocity_low", "velocity_low_inner", "velocity_high", "velocity_high_inner", "key_target", "velocity_target"};
    static constexpr const char* const kOwners[] = {"not_read", "layer_effect", "null", "range_proxy", "other"};
    static constexpr const char* const kFace[] = {"not_read", "not_found", "false", "true"};
    static constexpr const char* const kFlag[] = {"not_read", "clear", "set"};
    static constexpr const char* const kDepth[] = {"not_read", "zero", "not_zero"};
    static constexpr const char* const kLists[] = {"value_slots", "proxy_slots", "unread_slots"};
    fputs(",\"value_facts\":[", f);
    for (unsigned n = 0; n < s.layers; ++n) {
        fprintf(f, "%s{\"slot\":%u", n ? "," : "", n);
        for (unsigned i = 0; i < kValues; ++i) {
            const ValueFacts& v = s.facts[n][i]; const unsigned unread = v.cls > 1 ? v.unread : kAllSlots, bits[] = {v.value, v.proxy, unread};
            fprintf(f, ",\"%s\":{\"class\":\"%s\",\"form\":\"%s\"", kValue[i], v.cls ? kFactClasses[v.cls - 1].name : "not_read", unread ? "not_read" : v.value == kAllSlots ? "value" : v.proxy == kAllSlots ? "proxy" : "neither");
            for (unsigned list = 0; list < 3; ++list) {
                bool any = false; fprintf(f, ",\"%s\":[", kLists[list]);
                for (unsigned b = 0; b < sizeof(kEditSlots) / sizeof(kEditSlots[0]); ++b) if (bits[list] >> b & 1) { fprintf(f, "%s%u", any ? "," : "", kEditSlots[b]); any = true; }
                fputc(']', f);
            }
            fprintf(f, v.face > 1 ? ",\"edit_call_same\":%s" : ",\"edit_call_same\":\"%s\"", kFace[v.face]);
            fprintf(f, ",\"owner\":\"%s\",\"flag_200000\":\"%s\",\"edit_depth\":\"%s\"}", kOwners[v.owner], kFlag[v.flag], kDepth[v.depth]);
        }
        fputc('}', f);
    }
    fputc(']', f);
}
static void readRange(Layer& x, unsigned range) {
    const char* why = nullptr;
    if (!rdv(x.effect + sp::kTarget[range], x.target[range]) || !vtIs(x.target[range], sp::kListVt) || !rdv(x.target[range] + sp::kNumber, x.targets[range])) { seenAt(x.seen, "target", kNames[range * 2], x.effect + sp::kTarget[range]); x.target[range] = 0; why = "range_target_unreadable"; }
    else if (x.targets[range] != sp::kWanted[range]) why = range ? "range_2_does_not_act_on_the_velocity" : "range_1_does_not_act_on_the_key";
    for (unsigned end = 0; end < 2; ++end) {
        const unsigned k = range * 2 + end; uintptr_t inner = 0;
        x.why[k] = why;
        if (!rdv(x.effect + sp::kRange[k], x.value[k]) || !vtIs(x.value[k], sp::kRangeVt)) { seenAt(x.seen, "range", kNames[k], x.effect + sp::kRange[k]); x.value[k] = 0; x.why[k] = "range_value_class_unknown"; continue; }
        // The number sits at another offset in each of the two classes: the class decides, never the target alone.
        const bool got = rdv(x.value[k] + sp::kInner, inner), note = got && vtIs(inner, sp::kNoteVt);
        const bool read = got && (note || vtIs(inner, sp::kIntVt)) && rdv(inner + (note ? sp::kNoteNumber : sp::kNumber), x.number[k]);
        if (!read || (!why && note != (range == 0))) seenAt(x.seen, "inner", kNames[k], x.value[k] + sp::kInner);
        if (why) { if (read) x.raw |= 1 << k; }   // shown under its own name, never as a key or a velocity
        else if (!read || note != (range == 0)) { x.number[k] = 0; x.why[k] = "range_inner_value_class_unknown"; }
    }
}
static void readLayer(uintptr_t channel, unsigned slot, Layer& x) {   // x: cleared, track set
    if (!rdv(channel + sp::kEffects + 8ull * slot, x.effect) || !vtIs(x.effect, sp::kEffectVt)) {
        seenAt(x.seen, "effect", nullptr, channel + sp::kEffects + 8ull * slot);
        x.effect = 0; for (unsigned k = 0; k < On; ++k) x.why[k] = "no_MIDI_Modifiers_in_this_layer_slot";
    } else {
        readRange(x, 0); readRange(x, 1);
        if (!rdv(x.effect + sp::kTranspose, x.value[Transpose]) || !vtIs(x.value[Transpose], sp::kIntDefVt) || !rdv(x.value[Transpose] + sp::kNumber, x.number[Transpose])) { seenAt(x.seen, "transpose", kNames[Transpose], x.effect + sp::kTranspose); x.value[Transpose] = 0; x.why[Transpose] = "transpose_value_class_unknown"; }
    }
    const uintptr_t v = channel + sp::kSwitches + sp::kSwitchStride * slot; uint32_t flags = 0; unsigned char active = 0;
    if (!vtIs(v, sp::kValueVt) || !vtIs(v + sp::kSwitchFace, sp::kValueFaceVt) || !rdv(v + sp::kSwitchState, flags) || !rdv(channel + sp::kActive + slot, active)) { seenObject(x.seen, "switch", kNames[On], true, v); x.why[On] = "layer_switch_class_unknown"; return; }
    x.value[On] = v; x.number[On] = (flags & sp::kSwitchBit) != 0; x.active = active != 0;
}
// P211 forge211a found the derived playback channel at the established hidden stack path.
namespace play217 = host16::mixer_forward;
static_assert(play217::kVtMidiChannel0 == sp::kChannels[1].vt[0] && play217::kVtMidiChannel64 == sp::kChannels[1].vt[1] && play217::kVtMidiChannel72 == sp::kChannels[1].vt[2] &&
              host16::mixer_write_profile::synth::kVt0 == sp::kChannels[1].vt[0] && host16::mixer_write_profile::synth::kVt72 == sp::kChannels[1].vt[2], "playback class pins");
static int32_t automationOf(uintptr_t node) { uintptr_t p = 0; return node && rdv(node + sp::kAutomation, p) ? p != 0 : -1; }
static const char* parentOf(uintptr_t channel) {
    static constexpr struct { const char *rtti, *word; } kWords[] = {{".?AVVstInstrumentChannel@Steinberg@@", "instrument_channel"},
        {".?AVVstSamplerChannel@Steinberg@@", "sampler_channel"}, {".?AVVstDrumChannel@DrumTrack@Steinberg@@", "drum_channel"}};
    uintptr_t p = 0, vt = 0;
    if (!rdv(channel + mx::kDeviceParent, p)) return "unreadable";
    if (!p) return "none";
    if (!object(p) || !rdv(p, vt)) return "unreadable";
    for (const auto& c : host16::mixer::kNodeClasses) if (vt == state.base + c.vt0) for (const auto& w : kWords) if (!strcmp(c.rtti, w.rtti)) return w.word;
    return "other";
}
// Null = the filters of this channel can be set: one complete class set and its flag, nothing else (coordinator's ruling on r2, 2026-12-28).
static const char* notSettable(uint32_t set) {
    if (set == MidiChannel) return nullptr;
    if (set != InstrumentMidiChannel) return "stack_MIDI_channel_unavailable";
    return setDerivedOpen() ? nullptr : "filter_set_not_open_for_this_channel_class";
}
// Proves the channel anew on every call: null = one complete class set, so the offsets hold and the values can be read. marks: for the reply only.
static const char* channelOf(uintptr_t midiRef, uintptr_t& channel, uint32_t& set, Marks* marks = nullptr, Seen* seen = nullptr) {
    channel = 0; set = NoChannel;
    if (midiRef <= tr::tp::kGeneric) return "stack_MIDI_track_unavailable";
    const uintptr_t track = midiRef - tr::tp::kGeneric; uintptr_t data = 0;
    static_assert(tr::tp::kData == sp::kData && host16_stack::kStackMidiTrack == 0x1e8, "the map's path");
    if (!vtIs(track, sp::kMidiTrackVt)) { if (seen) seenObject(*seen, "track", nullptr, true, track); return "stack_MIDI_track_data_unavailable"; }
    if (!rdv(track + sp::kData, data) || !vtIs(data, sp::kTrackDataVt)) { if (seen) seenAt(*seen, "data", nullptr, track + sp::kData); return "stack_MIDI_track_data_unavailable"; }
    const char* why = "stack_MIDI_channel_unavailable"; uint32_t face = 0;
    if (rdv(data + sp::kChannel, channel)) for (unsigned c = 0; c < 2; ++c) {
        const auto& cls = sp::kChannels[c];
        if (!vtIs(channel, cls.vt[0])) continue;
        if (!vtIs(channel + sp::kFaces[1], cls.vt[1]) || !vtIs(channel + sp::kFaces[2], cls.vt[2])) {
            why = c ? "stack_playback_channel_secondary_class_unavailable" : "stack_MIDI_channel_secondary_class_unavailable";
            face = sp::kFaces[vtIs(channel + sp::kFaces[1], cls.vt[1]) ? 2 : 1]; break;
        }
        set = c + 1;
        if (marks) {
            uintptr_t owner = 0; unsigned char bypass = 0;
            marks->owner = !rdv(channel + sp::kOwner, owner) ? "unreadable" : !owner ? "none" : owner == data ? "this_track" : "other";
            marks->parent = parentOf(channel); marks->bypass = rdv(channel + sp::kBypass, bypass) ? bypass != 0 : -1; marks->automation[0] = automationOf(channel);
        }
        return nullptr;
    }
    if (seen && face) { seenObject(*seen, "channel", nullptr, true, channel + face); seen->offset = face; }   // the mark that failed, not the good one at +0
    else if (seen) seenAt(*seen, "channel", nullptr, data + sp::kChannel);
    channel = 0; return why;
}
static const char* capture(uintptr_t root, Frame& m, bool facts = false) {
    static tr::StackScene scene;
    if (!codeOk()) return "stack_filter_offsets_differ_in_live_image";
    if (!tr::sceneRead(scene, root)) {
        if (tr::identityMismatch) mx::setMismatch(tr::identityWhy ? tr::identityWhy : "tracks_read_identity_mismatch");
        return scene.why ? scene.why : "track_tree_not_read";
    }
    if (!m.prepare(scene.stackRows)) return "stack_filter_snapshot_allocation_failed";
    const bool inUse = inUseOk();
    for (unsigned i = 0; i < scene.stackRows; ++i) {
        const auto& from = scene.stack[i];
        if (m.target && static_cast<uintptr_t>(from.folder) != m.target) continue;
        if (m.target && m.stacks) return "stack_folder_identity_repeated";
        Stack& s = m.stack[m.stacks++];
        s.folder = static_cast<uintptr_t>(from.folder); s.count = from.layers; s.layers = from.layers < kSlots ? from.layers : kSlots;
        s.why = channelOf(static_cast<uintptr_t>(from.midiRef), s.channel, s.set, &s.marks, &s.seen);
        for (unsigned n = 0; n < s.layers; ++n) {
            Layer& x = s.layer[n]; x.track = static_cast<uintptr_t>(from.layer[n]);
            if (s.why) for (auto& w : x.why) w = s.why; else { readLayer(s.channel, n, x); if (facts) layerFacts(x, s.facts[n]); s.marks.automation[1 + n] = automationOf(x.effect); }
        }
        readInUse(s, inUse);
    }
    return nullptr;
}
static void emitValues(FILE* f, const Layer& x) {
    for (unsigned k = 0; k < kFields; ++k) {
        fprintf(f, "%s\"%s\":", k ? "," : "", kNames[k]);
        if (x.why[k]) fputs("null", f); else if (k == On) fputs(jb(x.number[k] != 0), f); else fprintf(f, "%d", x.number[k]);
    }
    if (!x.why[On]) fprintf(f, ",\"on_active\":%s", jb(x.active != 0));
    bool any = false;
    for (unsigned k = 0; k < kFields; ++k) if (x.why[k]) { fputs(any ? "," : ",\"unavailable\":{", f); any = true; fprintf(f, "\"%s\":", kNames[k]); js(f, x.why[k]); }
    if (any) fputc('}', f);
    emitSeen(f, x.seen);
    any = false;
    for (unsigned r = 0; r < 2; ++r) if (x.target[r] && x.targets[r] != sp::kWanted[r]) {
        fprintf(f, "%s{\"range\":%u,\"target\":%d", any ? "," : ",\"other_ranges\":[", r + 1, x.targets[r]); any = true;
        for (unsigned end = 0; end < 2; ++end) { fputs(end ? ",\"high\":" : ",\"low\":", f); if (x.raw >> (r * 2 + end) & 1) fprintf(f, "%d", x.number[r * 2 + end]); else fputs("null", f); }
        fputc('}', f);
    }
    if (any) fputc(']', f);
}
static void emitMarks(FILE* f, const Stack& s) {   // words only, no address. A channel without playback_channel is the ordinary PMidiChannel
    if (s.set == NoChannel) return;
    const char* closed = notSettable(s.set);
    if (s.set == InstrumentMidiChannel) fprintf(f, ",\"playback_channel\":\"VstInstrumentMidiChannel\",\"filter_access\":\"%s\"", closed ? "read_only" : "read_write");
    fputs(",\"filter_panel_verified\":false", f);      // both classes: no number set here was compared with Cubase's panel yet
    if (closed) { fputs(",\"filter_set_closed_by\":", f); js(f, closed); }
    fprintf(f, ",\"channel_marks\":{\"owner\":\"%s\",\"parent\":\"%s\"},\"sends_bypassed\":%s", s.marks.owner, s.marks.parent, s.marks.bypass < 0 ? "null" : jb(s.marks.bypass != 0));
    auto word = [&](int32_t v) { return v < 0 ? "unreadable" : v ? "present" : "none"; };
    fprintf(f, ",\"automation_object\":{\"channel\":\"%s\",\"layers\":[", word(s.marks.automation[0]));
    for (unsigned n = 0; n < s.layers; ++n) fprintf(f, "%s\"%s\"", n ? "," : "", word(s.marks.automation[1 + n]));
    fputs("]}", f);
}
static void inspect(FILE* f, Text wire) {
    static constexpr char name[] = "inspect_stack_layer_filters";
    Request q;
    if (!readOpen()) return refusal(f, sp::kReadClosed);
    if (!scope(wire, q)) return refusal(f, "expected_pid_and_root_only");
    const bool facts = take(wire, ":values=1");      // for the bridge's own upkeep: the client never asks for it
    if (!wire.empty()) return refusal(f, "expected_pid_and_root_only");
    Frame a, b;
    auto read = [&]() -> const char* {
        if (const char* e = capture(q.root, a)) return e;
#ifdef HOST16_READ_CHAIN_TEST_STEP
        HOST16_READ_CHAIN_TEST_STEP("stack_filters_between_snapshots");
#endif
        if (const char* e = capture(q.root, b, facts)) return e;
        return same(a, b) ? nullptr : "stack_filters_changed_during_read";
    };
    if (!observe(f, q, read)) return;
    header(f, q, name);
    if (facts) fprintf(f, ",\"value_facts_read\":\"%s\"", factsControl() ? "control_ok" : "read_not_trustworthy");
    fputs(",\"active_root_unchanged\":true,\"complete\":true,\"stacks\":[", f);
    for (unsigned i = 0; i < b.stacks; ++i) {
        const Stack& s = b.stack[i];
        fprintf(f, "%s{\"folder_ref\":\"%llx\",\"layer_count\":%u,\"why\":", i ? "," : "", static_cast<unsigned long long>(s.folder), s.count); js(f, s.why); emitMarks(f, s); emitSeen(f, s.seen); if (facts) emitFacts(f, s);
        fputs(",\"layers\":[", f);
        for (unsigned n = 0; n < s.layers; ++n) { fprintf(f, "%s{\"slot\":%u,\"track_ref\":\"%llx\",", n ? "," : "", n, static_cast<unsigned long long>(s.layer[n].track)); emitValues(f, s.layer[n]); fputs(",\"transpose_in_use\":", f); emitInUse(f, s, n); fputc('}', f); }
        fputs("]}", f);
    }
    fputs("]}", f);
}

// ── the write ──
struct Ask { bool any, has[kFields], retarget[2]; int32_t want[kFields]; };
static bool number(Text& s, int32_t& to) {
    const bool minus = take(s, "-"); uint32_t n = 0;
    if (!digits(s, n, 10, !minus) || n > (minus ? 0x80000000u : 0x7fffffffu)) return false;
    to = minus ? static_cast<int32_t>(0u - n) : static_cast<int32_t>(n); return true;
}
static bool parse(Text wire, Request& q, uintptr_t& folder, uintptr_t (&order)[kSlots], unsigned& layers, Ask (&ask)[kSlots]) {
    if (!scope(wire, q) || !take(wire, ":folder=") || !digits(wire, folder, 16) || !take(wire, ":layers=")) return false;
    do { if (layers >= kSlots || !digits(wire, order[layers++], 16)) return false; } while (take(wire, ","));
    if (!take(wire, ":edits=")) return false;
    do {
        unsigned slot = 0, k = 0;
        if (!digits(wire, slot, 10, true) || slot >= layers || !take(wire, ".")) return false;
        while (k < On && !take(wire, kWire[k])) ++k;
        if (k == On || !take(wire, ".") || ask[slot].has[k] || !number(wire, ask[slot].want[k])) return false;
        ask[slot].any = ask[slot].has[k] = true;
    } while (take(wire, ","));
    return wire.empty();
}
static const Stack* find(const Frame& m, uintptr_t folder) { for (unsigned i = 0; i < m.stacks; ++i) if (m.stack[i].folder == folder) return &m.stack[i]; return nullptr; }
static bool ordered(const Stack* s, const uintptr_t (&order)[kSlots], unsigned layers) {
    if (!s || s->layers != layers) return false;
    for (unsigned n = 0; n < layers; ++n) if (s->layer[n].track != order[n]) return false;
    return true;
}
static uintptr_t target(uintptr_t object, sp::Row row) { return gated(object, sp::kTargets[row].id, &sp::kTargets[row]); }
static bool innerOk(const Layer& x, unsigned k) {   // the class behind the range proxy, whose setter the proxy forwards to
    const auto& row = sp::kTargets[k < VelocityLow ? sp::Note : sp::Int]; uintptr_t inner = 0; ++gateLog.checked;
    const bool ok = rdv(x.value[k] + sp::kInner, inner) && object(inner) && cg::check(state.report.image, state.base, inner, &row, false, Reader{}).ok;
    if (!ok && !gateLog.id) { gateLog.id = row.id; gateLog.why = "range_inner_value_refused"; gateLog.object = inner; }
    return ok;
}
// A setter may call back into Cubase. The frame proves the order before
// dispatch. Recheck only this folder's own track list after a setter, before
// reading another parameter, including on the final setter. No project walk.
struct Bound205 {
    const Request& request;
    const Stack& stack;
    const Ask* ask;
    uintptr_t owner = 0, midi = 0, group = 0;
    bool checkOwner(bool bind) {
        if (!midiMayCall(request, false) || stack.folder <= tr::tp::kGeneric) return false;
        const uintptr_t folder = stack.folder - tr::tp::kGeneric;
        uintptr_t nowOwner = 0, nowMidi = 0, nowGroup = 0, channel = 0; uint32_t set = NoChannel;
        if (!vtIs(folder, host16_stack::kFolderVt0Rva) ||
            !rdv(folder + tr::tp::kOwner, nowOwner) || !vtIs(nowOwner, tr::tp::kTrackListVt) ||
            !rdv(folder + host16_stack::kStackMidiTrack, nowMidi) ||
            !rdv(folder + host16_stack::kGroupTrack, nowGroup) || !object(nowMidi) ||
            channelOf(nowMidi + tr::tp::kGeneric, channel, set) || channel != stack.channel || set != stack.set) return false;   // the same object AND the same class as read
        if (bind) {
            owner = nowOwner; midi = nowMidi; group = nowGroup;
            return true;  // capture and same have just proved the full scene
        }
        if (owner != nowOwner || midi != nowMidi || group != nowGroup) return false;
        uintptr_t list = 0, first = 0, last = 0;
        if (!rdv(folder + tr::tp::kContainer, list) || !vtIs(list, tr::tp::kTrackListVt) ||
            !rdv(list + tr::tp::kListFirst, first) || !rdv(list + tr::tp::kListLast, last)) return false;
        uintptr_t prev = 0;
        unsigned slot = 0, count = 0;
        bool sawMidi = false;
        for (uintptr_t at = first; at; ) {
            tr::LinkHead link{};
            if (++count > tr::kMaxPerList || !object(at) || !rd(at, &link, sizeof(link)) ||
                link.owner != list || link.prev != prev || (at == last) != !link.next) return false;
            if (at == midi) sawMidi = true;
            else if (at != group) {
                // Match the exact layer classes used by tr::sceneFrom. Opaque
                // non-layer children are not extra filter slots.
                const int cls = tr::trackClassOf(at, link.vt);
                if (cls == -2 || tr::identityMismatch) return false;
                if (cls >= 0) {
                    tr::TNode n{};
                    n.kind = tr::Kind::Track; n.cls = static_cast<int8_t>(cls); n.obj = at;
                    if (tr::isLayerClass(n)) {
                        if (slot < stack.layers && stack.layer[slot].track != at + tr::tp::kGeneric) return false;
                        ++slot;
                    }
                }
            }
            prev = at; at = link.next;
        }
        if (!sawMidi || prev != last || slot != stack.count) return false;
        for (unsigned n = 0; n < stack.layers; ++n) if (ask[n].any) {
            uintptr_t effect = 0;
            if (!rdv(channel + sp::kEffects + 8ull * n, effect) || effect != stack.layer[n].effect) return false;
        }
        return true;
    }
};
static bool setNumber(Bound205& guard, uintptr_t object, sp::Row row, int32_t v) {
    const uintptr_t fn = target(object, row); if (!fn) { wCall.gate = true; return false; }
    if (!wCall.called) { wCall.called = true; ++ms.setterCalls; }
    ++wCall.calls; mcall(); reinterpret_cast<sp::SetInt>(callAddress(fn))(reinterpret_cast<void*>(object), v);
    if (!guard.checkOwner(false)) { wCall.stale = true; return false; }
    return true;
}
// ── a transpose as one edit ── The set alone stores the number; the note filter kept the old one (layer251a, tune251a). The end of an edit is what tells the layer's effect.
// Ranges and targets stay on the plain setter, which acts.
enum EditUse : uint8_t { EditNotAsked, EditNothing, EditClosed, EditRows, EditOwner, EditFlag, EditUsed };
static constexpr const char* const kEditWords[] = {"not_reached", "nothing_to_send", "not_open_in_this_build", "edit_functions_not_recognized", "owner_is_not_the_layer_effect", "value_does_not_report_edits", "used"};
struct EditState { const char* stop; uint32_t slot, field; bool open, sent, unended; uint8_t use[kSlots], repair[kSlots]; };
static EditState edit254;
static bool stopAt(const char* why, unsigned slot, unsigned field) { edit254.stop = why; edit254.slot = slot; edit254.field = field; return false; }
static constexpr char kHeld[] = "this_layer_filter_is_being_edited_in_cubase", kMoved[] = "a_layer_filter_value_changed_meanwhile", kMovedAtBegin[] = "the_value_changed_while_the_edit_began";
static bool mixerCode(const calls::CallTarget* r) { return r && cg::check(state.report.image, state.base, 0, r, r->role == calls::Role::Call, Reader{}, state.base + r->vtableRva).ok; }
// The functions an edit of this value reaches are the ones the mixer path is pinned to: the cells by valueFacts, the code by the mixer's own rows.
// begin and end also take and drop a reference (slots 1 and 2).
static bool editRows(uintptr_t value, const ValueFacts& v) {
    constexpr unsigned kAll = (1u << sizeof(kEditSlots) / sizeof(kEditSlots[0])) - 1;
    uintptr_t vt = 0, at = 0;
    if (v.unread || v.value != kAll || v.face != 3 || !rdv(value, vt) || !mixerCode(mixerRow(sp::kValueFaceVt, 15))) return false;
    for (unsigned slot : {1u, 2u}) { const auto* r = mixerRow(sp::kValueVt, slot); if (!r || !rdv(vt + 8ull * slot, at) || at != state.base + r->targetRva || !mixerCode(r)) return false; }
    for (unsigned slot : kEditSlots) if (!mixerCode(mixerRow(sp::kValueVt, slot))) return false;
    if (!rdv(vt + 8ull * 47, at)) return false;
    if (at != state.base + mixerRow(sp::kValueVt, 47)->targetRva) for (const auto& r : mp::kTargets) if (!strcmp(r.id, "mw.Param@0.slot47")) return mixerCode(&r);
    return true;
}
// How this value is written. Anything but EditUsed keeps the plain set, which stores the number as before: no answer here refuses a set.
static EditUse editUse(const Layer& x) {
    if (!editOpen()) return EditClosed;
    const ValueFacts v = valueFacts(x.value[Transpose], x.effect);
    return !editRows(x.value[Transpose], v) ? EditRows : v.owner != OwnerEffect ? EditOwner : v.flag != 1 ? EditFlag : EditUsed;
}
static bool heldNow(const Layer& x) { int32_t depth = 0; return x.value[Transpose] && rdv(x.value[Transpose] + mf::kEditDepth, depth) && depth; }
// The stored number is right and the note filter holds another one, as every set without an edit left it.
static bool repairs(const Layer& x, int32_t want) {
    int32_t used = 0;
    return repairOpen() && !x.why[Transpose] && x.number[Transpose] == want && inUseOk() && rdv(x.effect + sp::kTransposeInUse, used) && used != want && editUse(x) == EditUsed;
}
static bool editTranspose(Bound205& guard, uintptr_t channel, unsigned slot, const Layer& now, int32_t want) {
    const uintptr_t object = now.value[Transpose], face = object + mf::kIface, editCall = state.base + mixerRow(sp::kValueFaceVt, 15)->targetRva, fn = target(object, sp::Transpose);
    if (!fn) { wCall.gate = true; return false; }
    // The end goes to the same object at the same place, of the same class and with the same edit call, as the mixer path's close(). Nothing else may keep us from ending our own edit.
    auto stands = [&] { uintptr_t p = 0, table = 0, at = 0; return vtIs(now.effect, sp::kEffectVt) && rdv(now.effect + sp::kTranspose, p) && p == object && vtIs(object, sp::kIntDefVt) && rdv(face, table) && rdv(table + 8ull * 15, at) && at == editCall; };
    auto tell = [&](bool on) { ++wCall.calls; mcall(); reinterpret_cast<void (*)(void*, bool)>(callAddress(editCall))(reinterpret_cast<void*>(face), on); };
    auto close = [&] { if (!stands()) { edit254.unended = true; wCall.stale = true; return; } tell(false); edit254.open = false; };
    edit254.slot = slot; edit254.field = Transpose; edit254.open = true; edit254.sent = false;
    if (!wCall.called) wCall.called = true;
    tell(true);
#ifdef HOST16_READ_CHAIN_TEST_STEP
    HOST16_READ_CHAIN_TEST_STEP("stack_filters_after_begin");
#endif
    // The begin may pump messages. checkOwner asks for the grant, the project, the stack and the layer order; then the number and the depth are read again.
    if (!guard.checkOwner(false) || !stands() || target(object, sp::Transpose) != fn) { wCall.stale = true; close(); return false; }
    static Layer again; memset(&again, 0, sizeof(again)); readLayer(channel, slot, again);
    int32_t depth = 0; const bool alone = rdv(object + mf::kEditDepth, depth) && depth == 1;
    if (again.why[Transpose] || again.number[Transpose] != now.number[Transpose] || !alone) { close(); return stopAt(alone ? kMovedAtBegin : kHeld, slot, Transpose); }
    // Begin can rebind this very value without changing the effect's forward link.
    // Stop the set, but leave the matching End on the original, still proven interface.
    if (again.effect != now.effect || again.value[Transpose] != object || editUse(again) != EditUsed) {
        wCall.stale = true; close(); return false;
    }
    edit254.sent = true; ++ms.setterCalls; ++wCall.calls; mcall(); reinterpret_cast<sp::SetInt>(callAddress(fn))(reinterpret_cast<void*>(object), want);
    close();
    if (edit254.unended || !guard.checkOwner(false)) { wCall.stale = true; return false; }
    return true;
}
static bool setField(Bound205& guard, uintptr_t channel, unsigned slot, unsigned k, const Layer& before, bool coupled, const Ask& a) {      // coupled: this call already changed what this value depends on
    static Layer now; memset(&now, 0, sizeof(now)); readLayer(channel, slot, now);   // the inner objects are replaced by a target, so nothing is kept over a call
    if (now.why[k]) { wCall.gate = true; if (!gateLog.id) { gateLog.id = kNames[k]; gateLog.why = now.why[k]; } return false; }
    const bool repair = k == Transpose && repairs(now, a.want[k]);
    if (now.number[k] == a.want[k] && !repair) return true;
    if (k == Transpose && now.value[k] != before.value[k]) { wCall.stale = true; return false; }
    if (!coupled && now.number[k] != before.number[k]) return stopAt(kMoved, slot, k);      // somebody else changed it after the snapshot
    if (k == Transpose) {
        const EditUse use = editUse(now); edit254.use[slot] = use;
        if (use != EditUsed) return setNumber(guard, now.value[k], sp::Transpose, a.want[k]);
        if (heldNow(now)) return stopAt(kHeld, slot, k);
        // Begin can pump messages and stop before SetInt. Only report a
        // repeat that actually reached the setter, never the repair intent.
        edit254.sent = false;
        const bool completed = editTranspose(guard, channel, slot, now, a.want[k]);
        edit254.repair[slot] = repair && edit254.sent;
        return completed;
    }
    if (!innerOk(now, k)) { wCall.gate = true; return false; }
    return setNumber(guard, now.value[k], sp::Range, a.want[k]);
}
static bool gatesOk(const Layer& x, const Ask& a) {
    for (unsigned r = 0; r < 2; ++r) if (a.retarget[r] && !target(x.target[r], sp::Target)) return false;
    for (unsigned k = 0; k <= Transpose; ++k) {
        if (!a.has[k] || (x.number[k] == a.want[k] && !(k < Transpose && a.retarget[k / 2]))) continue;
        if (!target(x.value[k], k == Transpose ? sp::Transpose : sp::Range) || (k < Transpose && !a.retarget[k / 2] && !innerOk(x, k))) return false;
    }
    return true;
}
static bool setLayer(Bound205& guard, uintptr_t channel, unsigned slot, const Layer& before, const Ask& a) {
    for (unsigned r = 0; r < 2; ++r) if (a.retarget[r]) {
        // Changing one target can replace inner objects. Do not dispatch
        // through a target pointer retained over an earlier callback.
        Layer now{}; readLayer(channel, slot, now);
        if (!now.target[r] || now.target[r] != before.target[r] || now.targets[r] != before.targets[r]) {
            wCall.stale = true; return false;
        }
        if (!setNumber(guard, now.target[r], sp::Target, sp::kWanted[r])) return false;
    }
    for (unsigned r = 0; r < 2; ++r) {
        const unsigned low = r * 2, high = low + 1; unsigned order[2] = {low, high};
        if (a.has[low] && a.has[high]) {
            static Layer now; memset(&now, 0, sizeof(now)); readLayer(channel, slot, now);
            if (!now.why[high] && a.want[low] > now.number[high]) { order[0] = high; order[1] = low; }   // upwards: the high end makes room
        }
        bool coupled = a.retarget[r];
        for (unsigned k : order) if (a.has[k]) {
            const auto calls265 = wCall.calls;
            if (!setField(guard, channel, slot, k, before, coupled, a)) return false;
            if (wCall.calls != calls265) coupled = true;  // only a real setter can have limited the other end
        }
    }
    return !a.has[Transpose] || setField(guard, channel, slot, Transpose, before, false, a);
}
static const char* guardedCapture(uintptr_t root, Frame& m) {
    const char* why = nullptr;
    auto body = [&] { NativeRegionCacheScope regions; mx::resetRequest(); why = capture(root, m); };
    if (!H16_GUARD(body, "host16_stack_filters_read")) why = "read_chain_guarded_read_fault";
    if (mx::mismatch) { latch("mixer_write", mx::mismatchWhy ? mx::mismatchWhy : "mixer_read_identity_mismatch"); mdrop("mixer_identity_mismatch"); }
    return why;
}
static void emitJournal(FILE* j, const Request& q, unsigned long long id, const char* kind, const Stack& s, const Ask (&ask)[kSlots]) {
    fprintf(j, "{\"request\":%llu,\"kind\":\"%s\",\"host\":\"cubase16\",\"phase\":\"before\",\"pid\":%u,\"root\":\"%llx\",\"folder\":\"%llx\",\"layers\":[", id, kind, q.pid,
            static_cast<unsigned long long>(q.root), static_cast<unsigned long long>(s.folder));
    bool comma = false;
    for (unsigned n = 0; n < s.layers; ++n) if (ask[n].any) { fprintf(j, "%s{\"slot\":%u,", comma ? "," : "", n); comma = true; emitValues(j, s.layer[n]); fputc('}', j); }
    fputs("]}\n", j);
}
static void set(FILE* f, Text wire, unsigned long long id) {
    static constexpr char kind[] = "stack_layer_filters", kProject[] = "expected_active_project_mismatch";
    if (!setOpen()) return mrefuse(f, sp::kSetClosed, sp::kSetResolver, ",\"submitted\":false");
    if (!needMixerLevel(f)) return;
    Request q; uintptr_t folder = 0, order[kSlots] = {}; unsigned layers = 0; Ask ask[kSlots] = {};
    if (!parse(wire, q, folder, order, layers, ask)) return mrefuse(f, "stack_folder_layer_order_and_edits_required", nullptr, ",\"submitted\":false");
    if (!midiEnter(f, q, kProject, false)) return;
    if (const char* busy = hostBusyReason()) return mbusy(f, busy);   // a menu, a dialog, a window move, or the project list has just changed: try later, as the mixer value writes. A held mouse button is not seen here
    Frame before(folder), fresh(folder), after(folder);
    if (const char* why = guardedCapture(q.root, before)) return refuseWhy(f, "stack_layer_filters_unavailable", why);
    const Stack* s = find(before, folder);
    if (!ordered(s, order, layers)) return mrefuse(f, "the_layers_of_the_stack_changed", nullptr, ",\"submitted\":false,\"stale\":true");
    if (const char* why = s->why ? s->why : notSettable(s->set)) return refuseWhy(f, "the_filters_of_this_stack_cannot_be_set", why);
    bool any = false; edit254 = EditState{};
    for (unsigned n = 0; n < layers; ++n) for (unsigned k = 0; k < kFields; ++k) {
        if (!ask[n].has[k]) continue;
        const Layer& x = s->layer[n];
        // A range that acts on something else is set to key / velocity first. Cubase's own reset does that too and also sets
        // postTranspose to 1 (row 0x27b7d0c). That value is neither read nor set here: its offset has no checked code row yet.
        const bool other = k < Transpose && x.value[k] && x.target[k / 2] && x.targets[k / 2] != sp::kWanted[k / 2];
        if (other) ask[n].retarget[k / 2] = true;
        else if (x.why[k]) { char extra[256]; snprintf(extra, sizeof(extra), ",\"submitted\":false,\"why\":\"%s\",\"slot\":%u,\"field\":\"%s\"", x.why[k], n, kNames[k]); return mrefuse(f, "a_layer_filter_value_is_unavailable", nullptr, extra); }
        bool change = other || x.number[k] != ask[n].want[k];
        if (k == Transpose) {
            change = change || repairs(x, ask[n].want[k]); if (!change) edit254.use[n] = EditNothing;
            // Before the first call of the whole request: a control somebody holds is left to them.
            if (change && editUse(x) == EditUsed && heldNow(x)) return mbusy(f, kHeld);
        }
        any = any || change;
    }
    // The two histories and the project's changed mark are observed, not required: the receipt says whether Cubase made an Undo step.
    static wr::History h0, h1; uint64_t mix0 = 0, mix1 = 0;
    const bool had = wr::guardedHistory(h0, q.root); if (any) mix0 = wr::aw::readMix();
    bool known = true, durable = true, asAsked = true;
    if (any) {
        const wchar_t* jp = journalPath(); FILE* j = nullptr;   // as the MIDI routing writes: a missing journal is reported and stops nothing
        if (!jp || _wfopen_s(&j, jp, L"ab") || !j) { ++ms.journalFailures; durable = false; if (_wfopen_s(&j, L"NUL", L"ab") || !j) return mrefuse(f, "p4_snapshot_allocation_failed", nullptr, ",\"submitted\":false"); }
        emitJournal(j, q, id, kind, *s, ask); durable = journalCommit(j) && durable;
        wCall = Call{};
        auto body = [&] {
            NativeRegionCacheScope regions;
#ifdef HOST16_READ_CHAIN_TEST_STEP
            HOST16_READ_CHAIN_TEST_STEP("mixer_write_before_calls");
#endif
            if (!midiMayCall(q, false) || capture(q.root, fresh) || mx::mismatch || !same(before, fresh)) { wCall.stale = true; return; }
            Bound205 guard{q, *s, ask};
            if (!guard.checkOwner(true)) { wCall.stale = true; return; }
            for (unsigned n = 0; n < layers; ++n) if (ask[n].any && !gatesOk(s->layer[n], ask[n])) { wCall.gate = true; return; }      // every setter of the request before its first call
            for (unsigned n = 0; n < layers; ++n) if (ask[n].any && !setLayer(guard, s->channel, n, s->layer[n], ask[n])) return;
        };
        if (!H16_GUARD(body, "host16_stack_filters_call")) {
            char members[256];      // an edit that was begun and not ended is told, and what of it was sent. Nothing is sent again
            if (edit254.open) snprintf(members, sizeof(members), "%s,\"edit_closed\":false,\"edit_slot\":%u,\"number_sent\":%s", kMidiFault, edit254.slot, jb(edit254.sent));
            return callFault(f, j, kind, id, edit254.open ? members : wCall.called ? kMidiFault : kMidiNoCall);
        }
        if (!wCall.called) return notCalled(f, j, kind, id, edit254.stop ? edit254.stop : "the_stack_or_its_filters_changed_before_the_call");
        ++ms.writes;
        known = !wCall.stale && wr::freshProject(q.root, ms.grantEpoch) && !guardedCapture(q.root, after)
                && ordered(find(after, folder), order, layers) && find(after, folder)->channel == s->channel
                && wr::freshProject(q.root, ms.grantEpoch);
        durable = journalDone(j, id, kind, known) && durable;
    }
    const Stack* now = !any ? s : known ? find(after, folder) : nullptr;
    for (unsigned n = 0; now && n < layers; ++n) for (unsigned k = 0; k < kFields; ++k) if (ask[n].has[k] && (now->layer[n].why[k] || now->layer[n].number[k] != ask[n].want[k])) asAsked = false;
    if (any && edit254.unended) mdrop("layer_filter_edit_was_not_ended");      // as the mixer path: no further mixer write on this grant
    const bool stopped = any && (wCall.gate || edit254.stop), good = known && !stopped;
    if (any && good && asAsked) ++ms.verified;
    const bool seen = had && (!any || (known && wr::guardedHistory(h1, q.root)));
    const char* history = !any ? "true" : !seen ? "null" : jb(h0.token == h1.token);
    if (any && known) mix1 = wr::aw::readMix();
    fprintf(f, "\"ok\":%s,\"operation\":\"set_stack_layer_filters\",\"active_root\":\"%llx\",\"active_root_unchanged\":%s,\"effect_verified\":%s,\"attempted\":%s,\"submitted\":%s,\"mutation_submitted\":%s,\"noop\":%s,"
               "\"result_unknown\":%s,\"journal_complete\":%s,\"history_unchanged\":%s,\"mixer_history_unchanged\":%s,\"project_modified_before\":%s,\"project_modified_after\":%s,\"folder_ref\":\"%llx\",\"layers\":[",
            jb(good), static_cast<unsigned long long>(q.root), jb(known), jb(good && asAsked), jb(any), jb(any), jb(any), jb(!any), jb(!known), jb(durable), history,
            !any ? "true" : !mix0 || !mix1 ? "null" : jb(mix0 == mix1), !had || h0.modified < 0 ? "null" : jb(h0.modified != 0), !seen || (any ? h1 : h0).modified < 0 ? "null" : jb((any ? h1 : h0).modified != 0),
            static_cast<unsigned long long>(folder));
    bool comma = false;
    for (unsigned n = 0; n < layers; ++n) {
        if (!ask[n].any) continue;
        fprintf(f, "%s{\"slot\":%u,\"track_ref\":\"%llx\",\"before\":{", comma ? "," : "", n, static_cast<unsigned long long>(order[n])); comma = true;
        emitValues(f, s->layer[n]); fputs("},\"after\":", f);
        if (now) { fputc('{', f); emitValues(f, now->layer[n]); fputc('}', f); } else fputs("null", f);
        if (ask[n].has[Transpose]) {      // beside before / after, not inside: those two are compared as the stored numbers
            fprintf(f, ",\"transpose_edit\":{\"way\":\"%s\",\"sent_again\":%s}", kEditWords[edit254.use[n]], jb(edit254.repair[n] != 0));
            fputs(",\"transpose_in_use\":{\"before\":", f); emitInUse(f, *s, n); fputs(",\"after\":", f);
            if (now) emitInUse(f, *now, n); else fputs("null", f);
            fputc('}', f);
        }
        if (ask[n].retarget[0] || ask[n].retarget[1]) fprintf(f, ",\"targets_before\":{\"range1\":%d,\"range2\":%d}", s->layer[n].targets[0], s->layer[n].targets[1]);
        fputc('}', f);
    }
    fputc(']', f); emitMarks(f, now ? *now : *s);      // as they are after the set, where it could be read back
    if (!good) { fputs(",\"error\":", f); js(f, !known ? (edit254.unended ? "layer_filter_edit_was_not_ended" : wCall.stale ? "stack_layer_binding_changed_during_set" : "stack_layer_filters_not_read_back") : edit254.stop ? edit254.stop : "stopped_part_way_by_a_gate"); }
    if (any && edit254.stop) fprintf(f, ",\"stopped_at\":{\"slot\":%u,\"field\":\"%s\"}", edit254.slot, kNames[edit254.field]);
    if (any && wCall.gate) { fputs(",\"gate\":", f); emitGateLog(f, true); }
    if (any) for (unsigned n = 0; n < layers; ++n) if (edit254.use[n] == EditUsed) { fprintf(f, ",\"edit_closed\":%s", jb(!edit254.unended)); break; }
    fprintf(f, ",\"native_Undo_claimed\":false,\"host_calls_this_request\":%u,", any ? wCall.calls : 0u); emitLevel(f); fprintf(f, ",\"project_touched\":%s,\"host_verified_on_build\":false}", jb(any));
}
static bool dispatch(FILE* f, const char* op, size_t n, unsigned long long& serial) {
    const Text key(op, n), args(op + n);
    if (key == "inspect_stack_layer_filters") { inspect(f, args); return true; }
    if (key == "set_stack_layer_filters") { set(f, args, ++serial); return true; }
    return false;
}
} } // namespace p4::sf
