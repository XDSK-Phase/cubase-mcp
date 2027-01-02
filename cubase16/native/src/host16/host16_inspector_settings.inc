#pragma once
// Native Key Editor Inspector preference controllers on Cubase 16.0.5.174:
//   - transposeModel: PMidiTransposeController (amount, useRange, useScaleCorrection,
//                     topNote, bottomNote, keyNote, scaleNumber, oldRefKeyNote, oldScaleNumber)
//   - lengthModel:    PMidiLengthController (legatoMode writable; legatoSliding & overlap read-only)
//   - scaleModel:     PMidiScaleController (Scale Assistant preferences; never quantizeNotesButton)
// Included inside host16_read_chain::wr::pr::strumBindings in host16_project.inc.
// None of these preference operations execute musical note edits or create Undo steps.
namespace inspectorPrefs {
namespace sf = host16_stack_filters;
namespace facts = host16::mixer_write_profile::facts;

constexpr uint32_t kKeyValueVt = 0x4232498;
constexpr uint32_t kScaleValueVt = 0x43c3b70;
constexpr uint32_t kMenuValueVt = 0x4717de0;
constexpr uint32_t kKeyGetIntRva = 0x18bf270;
constexpr uint32_t kScaleGetMaxRva = 0x22852b0;
constexpr uint32_t kScaleCatalogMaxRva = 0x3a35f20;
constexpr uint32_t kScaleCatalogPtrRva = 0x599a7c8;
constexpr uint32_t kLengthSlot4Rva = 0x1754290;

constexpr uint32_t kIntMinOff = 0x44;
constexpr uint32_t kIntMaxOff = 0x48;
constexpr uint32_t kNoteMinOff = 0x4c;
constexpr uint32_t kNoteMaxOff = 0x50;

constexpr calls::CallTarget kValueSetters[] = {
    {"insp.note.set", calls::Role::Call, ".?AVPMidiNoteValue@Steinberg@@", 0, sf::kNoteVt, 27, 0x21cd6c0,
     "10:f0cad7352578e640ba4fc04441b93fbc05527fca9ed6dda864c4ec57be5ea455",
     0x21cd6c0, 52, 0xe53ecdfdc8194353ull, host16::Confidence::High, true, nullptr, 0, "native_174_inspector"},
    {"insp.key.set", calls::Role::Call, ".?AVPMidiKeyValue@Steinberg@@", 0, kKeyValueVt, 27, 0x2deb1f0,
     "10:f0cad7352578e640ba4fc04441b93fbc05527fca9ed6dda864c4ec57be5ea455",
     0x2deb1f0, 52, 0x81bafd6b23c94293ull, host16::Confidence::High, true, nullptr, 0, "native_174_inspector"},
    {"insp.scale.set", calls::Role::Call, ".?AVPMidiScaleValue@Steinberg@@", 0, kScaleValueVt, 27, 0x3a33aa0,
     "10:046111d25bcda6e008f7284f29c2d81dd096a270a4a46f48c7c596572e4865cb",
     0x3a33aa0, 175, 0x57fb5fd9b2e9649eull, host16::Confidence::High, true, nullptr, 0, "native_174_inspector"},
    {"insp.menu.set", calls::Role::Call, ".?AVUMenuValue@Steinberg@@", 0, kMenuValueVt, 27, 0x2deb1f0,
     "10:f0cad7352578e640ba4fc04441b93fbc05527fca9ed6dda864c4ec57be5ea455",
     0x2deb1f0, 52, 0x81bafd6b23c94293ull, host16::Confidence::High, true, nullptr, 0, "native_174_inspector"},
};
constexpr GateTable kNoteTable{&kValueSetters[0], 1, nullptr, 0};
constexpr GateTable kKeyTable{&kValueSetters[1], 1, nullptr, 0};
constexpr GateTable kScaleTable{&kValueSetters[2], 1, nullptr, 0};
constexpr GateTable kMenuTable{&kValueSetters[3], 1, nullptr, 0};
// Pinned Value::notify (vt0[44] = 0x29f4480): notifies the owning controller's vt0[17]
// just as IValue::setNormalized (@16 slot 29, 0x3a92100) does for Bool toggles.
constexpr calls::CallTarget kValueNotifiers[] = {
    {"insp.note.notify", calls::Role::Call, ".?AVPMidiNoteValue@Steinberg@@", 0, sf::kNoteVt, 44, 0x29f4480,
     "10:79bdfeb3f0d68a429d02642afe9ac848f7f478245fac3a11d453c92604cdbf9e",
     0x29f4480, 98, 0x2219c810bfecf11cull, host16::Confidence::High, true, nullptr, 0, "native_174_inspector"},
    {"insp.key.notify", calls::Role::Call, ".?AVPMidiKeyValue@Steinberg@@", 0, kKeyValueVt, 44, 0x29f4480,
     "10:79bdfeb3f0d68a429d02642afe9ac848f7f478245fac3a11d453c92604cdbf9e",
     0x29f4480, 98, 0x2219c810bfecf11cull, host16::Confidence::High, true, nullptr, 0, "native_174_inspector"},
    {"insp.scale.notify", calls::Role::Call, ".?AVPMidiScaleValue@Steinberg@@", 0, kScaleValueVt, 44, 0x29f4480,
     "10:79bdfeb3f0d68a429d02642afe9ac848f7f478245fac3a11d453c92604cdbf9e",
     0x29f4480, 98, 0x2219c810bfecf11cull, host16::Confidence::High, true, nullptr, 0, "native_174_inspector"},
    {"insp.menu.notify", calls::Role::Call, ".?AVUMenuValue@Steinberg@@", 0, kMenuValueVt, 44, 0x29f4480,
     "10:79bdfeb3f0d68a429d02642afe9ac848f7f478245fac3a11d453c92604cdbf9e",
     0x29f4480, 98, 0x2219c810bfecf11cull, host16::Confidence::High, true, nullptr, 0, "native_174_inspector"},
};
constexpr GateTable kNoteNotifyTable{&kValueNotifiers[0], 1, nullptr, 0};
constexpr GateTable kKeyNotifyTable{&kValueNotifiers[1], 1, nullptr, 0};
constexpr GateTable kScaleNotifyTable{&kValueNotifiers[2], 1, nullptr, 0};
constexpr GateTable kMenuNotifyTable{&kValueNotifiers[3], 1, nullptr, 0};
constexpr auto& kIntDefSetter = sf::kTargets[sf::Transpose];
static_assert(kIntDefSetter.vtableRva == sf::kIntDefVt && kIntDefSetter.thisOffset == 0 &&
              kIntDefSetter.slot == 27 && kIntDefSetter.callable, ".174 IntDefValue");
constexpr GateTable kIntDefTable{&kIntDefSetter, 1, nullptr, 0};

constexpr calls::BodyPin kHelperPins[] = {
    {"insp.scale.getMax", kScaleGetMaxRva, 5,
     "05:79cdd4421cec79adc4cc0855e68aac1fd1f9b47b05d7fc355ac720e6fa98f79e", 0xa1d640f724014b2bull},
    {"insp.scaleCatalog.getMax", kScaleCatalogMaxRva, 18,
     "10:5c28c7aa96c9bc53e9014eff9180324733296accc6c27f7182e688baa2146257", 0x4ec72f5865d260ceull},
    {"insp.length.slot4", kLengthSlot4Rva, 12,
     "0c:d606580d749e6df9fb81c7ecd3b14cd05bb80a8414715c8fea604e63f42ab466", 0x68721fc61cb51a40ull},
};

enum class Kind : unsigned char { Bool, IntDef, Note, Key, Scale, Menu };

static bool getterOk(uintptr_t vt) {
    if (vt == kKeyValueVt || vt == kScaleValueVt || vt == kMenuValueVt)
        return matchSlot(vt, 28, kKeyGetIntRva);
    for (const auto& g : sf::kGetters)
        if (g.vt == vt && g.slot == 28) return matchSlot(g.vt, g.slot, g.rva);
    return false;
}

static bool scaleBoundsOk() {
    return matchSlot(kScaleValueVt, 31, kScaleGetMaxRva) &&
        pr::bodyCheck(&kHelperPins[0], "scale_max_pin").ok &&
        pr::bodyCheck(&kHelperPins[1], "scale_catalog_pin").ok;
}

static uintptr_t editGateFor(Kind kind, uintptr_t p, bool starting) {
    if (kind == Kind::Bool) return ftarget(toggleTable, p + facts::kIface, "mw.Value@16.slot15");
    uintptr_t vt0 = 0;
    const char* rtti = nullptr;
    switch (kind) {
    case Kind::IntDef: vt0 = sf::kIntDefVt; rtti = kIntDefSetter.rttiClass; break;
    case Kind::Note: vt0 = sf::kNoteVt; rtti = kValueSetters[0].rttiClass; break;
    case Kind::Key: vt0 = kKeyValueVt; rtti = kValueSetters[1].rttiClass; break;
    case Kind::Scale: vt0 = kScaleValueVt; rtti = kValueSetters[2].rttiClass; break;
    case Kind::Menu: vt0 = kMenuValueVt; rtti = kValueSetters[3].rttiClass; break;
    default: return 0;
    }
    M m;
    uintptr_t face = 0;
    uint32_t flags = 0;
    if (!m.word(p + facts::kIface, face) || !m.table(face) ||
        !role(p, face - state.base, rtti, facts::kIface) ||
        (starting && (!rdv(p + facts::kFlags, flags) || (flags & 0x200000u)))) return 0;
    unsigned seen = 0;
    uintptr_t edit = 0;
    for (const auto& row : bv::kTargets) {
        const auto slot = row.slot;
        if (row.vtableRva == toggleClass.vt0) {
            if (slot != 1 && slot != 2 && slot != 10 && slot != 44 && slot != 45 &&
                slot != 46 && slot != 47 && slot != 57 && slot != 59 && slot != 60) continue;
            if (!matchSlot(vt0, slot, row.targetRva)) return 0;
            ++seen;
        } else if (row.vtableRva == toggleClass.vt16 && slot == 15 && row.callable) {
            if (!matchSlot(face - state.base, slot, row.targetRva)) return 0;
            edit = state.base + row.targetRva;
        } else {
            continue;
        }
        if (!cg::check(state.report.image, state.base, 0, &row, row.role == calls::Role::Call,
                       Reader{}, state.base + row.vtableRva).ok) return 0;
    }
    return seen == 10 ? edit : 0;
}

static uintptr_t setterGateFor(Kind kind, uintptr_t p) {
    switch (kind) {
    case Kind::Bool:
        return toggleProtocol(p) ? ftarget(toggleTable, p + facts::kIface, "mw.Value@16.slot29") : 0;
    case Kind::IntDef: return ftarget(kIntDefTable, p, kIntDefSetter.id);
    case Kind::Note: return ftarget(kNoteTable, p, kValueSetters[0].id);
    case Kind::Key: return ftarget(kKeyTable, p, kValueSetters[1].id);
    case Kind::Scale: return scaleBoundsOk() ? ftarget(kScaleTable, p, kValueSetters[2].id) : 0;
    case Kind::Menu: return ftarget(kMenuTable, p, kValueSetters[3].id);
    }
    return 0;
}

static uintptr_t notifyGateFor(Kind kind, uintptr_t p) {
    switch (kind) {
    case Kind::Note: return ftarget(kNoteNotifyTable, p, kValueNotifiers[0].id);
    case Kind::Key: return ftarget(kKeyNotifyTable, p, kValueNotifiers[1].id);
    case Kind::Scale: return ftarget(kScaleNotifyTable, p, kValueNotifiers[2].id);
    case Kind::Menu: return ftarget(kMenuNotifyTable, p, kValueNotifiers[3].id);
    default: return 0;
    }
}

struct ValueSample {
    uintptr_t ptr = 0;
    uint32_t depth = 0;
    int32_t value = 0;
    int32_t minVal = 0;
    int32_t maxVal = 0;
};

static bool sampleValue(uintptr_t panel, const Class& panelType, Kind kind, uint32_t expectedTag, ValueSample& row) {
    const auto p = row.ptr;
    M m;
    if (!p || !pair(panel, panelType)) return false;
    Class roleType = toggle;
    if (kind != Kind::Bool) {
        uintptr_t vt = 0, face = 0;
        if (!m.object(p) || !m.word(p, vt) || !m.word(p + facts::kIface, face) || !m.table(face)) return false;
        uintptr_t expectedVt = 0;
        const char* expectedRtti = nullptr;
        switch (kind) {
        case Kind::IntDef: expectedVt = sf::kIntDefVt; expectedRtti = kIntDefSetter.rttiClass; break;
        case Kind::Note: expectedVt = sf::kNoteVt; expectedRtti = kValueSetters[0].rttiClass; break;
        case Kind::Key: expectedVt = kKeyValueVt; expectedRtti = kValueSetters[1].rttiClass; break;
        case Kind::Scale: expectedVt = kScaleValueVt; expectedRtti = kValueSetters[2].rttiClass; break;
        case Kind::Menu: expectedVt = kMenuValueVt; expectedRtti = kValueSetters[3].rttiClass; break;
        default: return false;
        }
        if (vt != state.base + expectedVt) return false;
        roleType = {expectedRtti, expectedVt, face - state.base, 0, 0};
    }
    uint32_t tag = 0;
    if (!pair(p, roleType) || !getterOk(roleType.primary) || !m.same(p + facts::kOwner, panel) ||
        !rdv(p + facts::kTag, tag) || tag != expectedTag || !rdv(p + facts::kEditDepth, row.depth)) return false;
    if (kind == Kind::Bool) {
        uint32_t flags = 0;
        if (!rdv(p + facts::kFlags, flags)) return false;
        row.value = (flags & (1u << facts::kBoolBit)) ? 1 : 0;
        row.minVal = 0;
        row.maxVal = 1;
    } else if (kind == Kind::Note) {
        if (!rdv(p + sf::kNoteNumber, row.value) || !rdv(p + kNoteMinOff, row.minVal) ||
            !rdv(p + kNoteMaxOff, row.maxVal) || row.minVal != 0 || row.maxVal != 127 ||
            row.value < 0 || row.value > 127) return false;
    } else if (kind == Kind::Key) {
        if (!rdv(p + sf::kNumber, row.value) || !rdv(p + kIntMinOff, row.minVal) ||
            !rdv(p + kIntMaxOff, row.maxVal) || row.minVal != 0 || row.maxVal != 11 ||
            row.value < 0 || row.value > 11) return false;
    } else if (kind == Kind::Scale) {
        if (!scaleBoundsOk() || !rdv(p + sf::kNumber, row.value) || !rdv(p + kIntMinOff, row.minVal) ||
            !rdv(p + kIntMaxOff, row.maxVal) || row.minVal != 0) return false;
        uintptr_t cat = 0;
        if (rdv(state.base + kScaleCatalogPtrRva, cat) && cat) {
            uintptr_t beg = 0, end = 0;
            if (rdv(cat + 0x18, beg) && rdv(cat + 0x20, end) && end >= beg && ((end - beg) % 0x58) == 0) {
                const uintptr_t count = (end - beg) / 0x58;
                if (count >= 1 && count <= 4097)
                    row.maxVal = static_cast<int32_t>(count - 1);
            }
        }
        if (row.maxVal < 0 || row.maxVal > 4096 || row.value < 0 || row.value > row.maxVal) return false;
    } else if (kind == Kind::Menu) {
        // PMidiScaleController constructs eventSyncMode as UMenuValue(nullptr, flags=5)
        // before populating 3 menu entries (0..2); updateRange() leaves maxVal=0 while
        // flags bit 0 disables integer range clamping in UMenuValue::clamp (0x369dc80).
        uint32_t menuFlags = 0;
        if (!rdv(p + sf::kNumber, row.value) || !rdv(p + kIntMinOff, row.minVal) ||
            !rdv(p + kIntMaxOff, row.maxVal) || !rdv(p + 0x60, menuFlags) ||
            !(menuFlags & 1u) || row.minVal != 0 || row.maxVal < 0 || row.maxVal > 2 ||
            row.value < 0 || row.value > 2) return false;
        row.maxVal = 2;
    } else {
        if (!rdv(p + sf::kNumber, row.value)) return false;
        row.minVal = INT32_MIN;
        row.maxVal = INT32_MAX;
    }
    return pair(p, roleType) && m.same(p + facts::kOwner, panel) &&
        rdv(p + facts::kTag, tag) && tag == expectedTag;
}

static bool parseSignedInt32(std::string_view v, int32_t& out) {
    if (v.empty()) return false;
    if (v.front() == '+') {
        v.remove_prefix(1);
        if (v.empty() || v.front() == '-') return false;
    }
    const auto last = v.data() + v.size();
    const auto res = std::from_chars(v.data(), last, out);
    return res.ec == std::errc{} && res.ptr == last;
}

static int parseToggleWord(std::string_view v) {
    return v == "keep" ? -1 : v == "on" ? 1 : v == "off" ? 0 : -2;
}

static bool historyUnchanged(const History& a, bool okA, const History& b, bool okB) {
    return okA && okB && a.token == b.token && a.undoCount == b.undoCount &&
        a.redoCount == b.redoCount && saveBoundaryEqual(a, b);
}

static bool openInspector(const Session& s, uintptr_t& primary) {
    M m;
    return sameOwner(s) && m.same(s.b.unit + 632, s.inspector) && linkedPanel(m, s.inspector, midi, primary);
}

static const char* bindController(const Args& scope, const char* childName, const char* groupName,
                                  uintptr_t lookupSlot, uintptr_t lookupEntry, Session& s, Class& type,
                                  const char* missingErr) {
    static Registry reg;
    s = Session{};
    s.root = scope.root;
    s.epoch = ws.scopeEpoch;
    if (!guardedRegistry(reg) || reg.activeRoot != s.root) return "active_project_changed";
    mr::readDirectory(mr::dir, reg);
    if (!mr::dir.ok) return "no_current_part_directory";
    if (auto why = mr::piano::capture(mr::dir, s.b)) return why;
    if (!s.b.primary || s.b.primary > UINTPTR_MAX - 32 || !sameOwner(s)) return "current_part_unavailable";
    const auto part = s.b.primary + 32;
    if (scope.part && scope.part != part) return "editor_target_is_not_current_editor_part";
    M m;
    uintptr_t ins = 0, ref = 0, vt = 0, face = 0;
    if (!m.word(s.b.unit + 632, s.inspector) || !openInspector(s, ins))
        return "open_the_key_editor_inspector_for_this_part";
    if (auto why = child(s, ins, midi, childName, ref)) return why;
    if (!ref) return missingErr;
    if (!openInspector(s, ins) || ref <= facts::kIface || !m.object(ref) || !m.word(ref, face) ||
        !m.table(face)) return missingErr;
    s.panel = ref - facts::kIface;
    if (!role(s.panel, face - state.base, groupName, facts::kIface) ||
        !m.word(s.panel, vt) || !m.table(vt)) return missingErr;
    type = {groupName, vt - state.base, face - state.base, lookupSlot, lookupEntry};
    return nullptr;
}
}  // namespace inspectorPrefs

// ── 1. PMidiTransposeController (9 preference fields, backward-compatible 3-field wire) ──
namespace transposeModel {
namespace ip = inspectorPrefs;
namespace sf = host16_stack_filters;
namespace facts = host16::mixer_write_profile::facts;

constexpr char groupName[] = ".?AVPMidiTransposeController@Steinberg@@";
struct FieldSpec { const char* name; uint32_t tag; ip::Kind kind; };
constexpr unsigned kCount = 9;
constexpr FieldSpec fields[kCount] = {
    {"amount", 1000, ip::Kind::IntDef},
    {"useRange", 1003, ip::Kind::Bool},
    {"useScaleCorrection", 1004, ip::Kind::Bool},
    {"topNote", 1001, ip::Kind::Note},
    {"bottomNote", 1002, ip::Kind::Note},
    {"keyNote", 1005, ip::Kind::Key},
    {"scaleNumber", 1006, ip::Kind::Scale},
    {"oldRefKeyNote", 1007, ip::Kind::Key},
    {"oldScaleNumber", 1008, ip::Kind::Scale},
};

struct Request {
    Args scope;
    bool asked[kCount]{};
    int32_t wanted[kCount]{};
    bool extended = false;
};

struct Snapshot {
    Session s;
    Class type{};
    ip::ValueSample item[kCount]{};
};

static const char* request(const char* wire, bool write, Request& out) {
    out = Request{};
    using View = std::string_view;
    View text(wire ? wire : "");
    const auto pos = text.find(":amount=");
    if (write != (pos != View::npos)) return "invalid_transpose_settings_request";
    try {
        const std::string head(text.substr(0, pos));
        if (!parse(head.c_str(), false, out.scope) || !out.scope.anyEvents ||
            out.scope.extended || out.scope.spreadRead) return "expected_part_and_current_editor_events";
    } catch (...) {
        return "transpose_input_unavailable";
    }
    if (!write) return nullptr;
    text.remove_prefix(pos);
    auto field = [&](View k, View& value) {
        if (text.substr(0, k.size()) != k) return false;
        text.remove_prefix(k.size());
        value = text.substr(0, text.find(':'));
        text.remove_prefix(value.size());
        return !value.empty();
    };
    View amount, a, b;
    if (!field(":amount=", amount) || !field(":use_range=", a) ||
        !field(":use_scale_correction=", b)) return "invalid_transpose_settings_fields";
    if (amount != "keep") {
        if (!ip::parseSignedInt32(amount, out.wanted[0])) return "expected_signed_semitones";
        out.asked[0] = true;
    }
    out.wanted[1] = ip::parseToggleWord(a);
    out.wanted[2] = ip::parseToggleWord(b);
    if (out.wanted[1] < -1 || out.wanted[2] < -1) return "invalid_transpose_settings_fields";
    out.asked[1] = out.wanted[1] >= 0;
    out.asked[2] = out.wanted[2] >= 0;
    if (!text.empty()) {
        out.extended = true;
        constexpr View extKeys[6] = {
            ":top_note=", ":bottom_note=", ":key_note=",
            ":scale_number=", ":old_ref_key_note=", ":old_scale_number="
        };
        for (unsigned k = 0; k < 6; ++k) {
            View v;
            if (!field(extKeys[k], v)) return "invalid_transpose_settings_fields";
            if (v == "keep") continue;
            int32_t parsed = 0;
            if (!ip::parseSignedInt32(v, parsed)) return "invalid_transpose_numeric_setting";
            const unsigned idx = k + 3;
            if (idx == 3 || idx == 4) {
                if (parsed < 0 || parsed > 127) return "transpose_pitch_out_of_range";
            } else if (idx == 5 || idx == 7) {
                if (parsed < 0 || parsed > 11) return "transpose_key_out_of_range";
            } else {
                if (parsed < 0 || parsed > 4096) return "transpose_scale_out_of_range";
            }
            out.asked[idx] = true;
            out.wanted[idx] = parsed;
        }
        if (!text.empty()) return "invalid_transpose_settings_fields";
    }
    if (out.asked[3] && out.asked[4] && out.wanted[4] > out.wanted[3])
        return "bottom_note_exceeds_top_note";
    bool anyAsked = false;
    for (unsigned i = 0; i < kCount; ++i) if (out.asked[i]) anyAsked = true;
    if (!anyAsked) return "expected_explicit_transpose_setting";
    return nullptr;
}

static bool live(const Snapshot& x) {
    uintptr_t p = 0;
    return ip::openInspector(x.s, p) && pair(x.s.panel, x.type) &&
        matchSlot(x.type.controller, strum.slot, strum.entry);
}

static bool sample(const Snapshot& x, unsigned i, ip::ValueSample& row) {
    return i < kCount && ip::sampleValue(x.s.panel, x.type, fields[i].kind, fields[i].tag, row);
}

static const char* take(const Request& req, Snapshot& x) {
    x = Snapshot{};
    if (auto why = ip::bindController(req.scope, "transposeController", groupName,
                                      strum.slot, strum.entry, x.s, x.type, "transpose_group_unconfirmed")) {
        if (!strcmp(why, "editor_target_is_not_current_editor_part"))
            return "transpose_target_is_not_current_editor_part";
        return why;
    }
    for (unsigned i = 0; i < kCount; ++i) {
        if (!live(x)) return "transpose_owner_changed";
        if (auto why = child(x.s, x.s.panel, x.type, fields[i].name, x.item[i].ptr)) return why;
    }
    if (!live(x)) return "transpose_owner_changed";
    for (unsigned i = 0; i < kCount; ++i)
        if (!sample(x, i, x.item[i])) return "transpose_control_unconfirmed";
    return live(x) ? nullptr : "transpose_part_changed";
}

static bool sameFrame(const Snapshot& a, const Snapshot& b) {
    if (a.s.root != b.s.root || a.s.epoch != b.s.epoch || !a.s.b.same(b.s.b) ||
        a.s.panel != b.s.panel || a.s.inspector != b.s.inspector ||
        a.type.primary != b.type.primary || a.type.controller != b.type.controller) return false;
    for (unsigned i = 0; i < kCount; ++i)
        if (a.item[i].ptr != b.item[i].ptr) return false;
    return true;
}

static const char* setItem(const Request& req, unsigned i, const Snapshot& old, Snapshot& after, bool& submitted) {
    const auto& v = old.item[i];
    const auto p = v.ptr, iface = p + facts::kIface;
    const auto kind = fields[i].kind;
    const auto edit = ip::editGateFor(kind, p, true);
    const auto set = ip::setterGateFor(kind, p);
    const bool needsNotify = (kind == ip::Kind::Note || kind == ip::Kind::Key || kind == ip::Kind::Scale);
    const auto notify = needsNotify ? ip::notifyGateFor(kind, p) : 0;
    auto exact = [&](unsigned depth) {
        auto now = v;
        return sample(old, i, now) && now.depth == depth && now.value == v.value &&
            ip::editGateFor(kind, p, true) == edit && ip::setterGateFor(kind, p) == set &&
            (!needsNotify || ip::notifyGateFor(kind, p) == notify);
    };
    if (!edit || !set || (needsNotify && !notify) || !live(old) || !exact(0)) return "transpose_control_changed_before_edit";
    auto gesture = [&](bool stateOn) {
        suspendNativeRegionCache();
        wcall();
        reinterpret_cast<void(*)(void*, bool)>(callAddress(edit))(reinterpret_cast<void*>(iface), stateOn);
    };
    auto held = [&] {
        auto now = v;
        return sample(old, i, now) && now.depth == 1 && ip::editGateFor(kind, p, false) == edit;
    };
    submitted = true;
    gesture(true);
    if (!held()) return "transpose_begin_unconfirmed";
    const char* why = live(old) ? take(req, after) : "transpose_editor_changed";
    if (why || !sameFrame(old, after) || !live(old) || !exact(1)) {
        if (held()) gesture(false);
        return why ? why : "transpose_control_changed_during_begin";
    }
    suspendNativeRegionCache();
    wcall();
    if (kind == ip::Kind::Bool) {
        reinterpret_cast<void(*)(void*, float, bool)>(callAddress(set))(
            reinterpret_cast<void*>(iface), static_cast<float>(req.wanted[i]), true);
    } else {
        reinterpret_cast<sf::SetInt>(callAddress(set))(reinterpret_cast<void*>(p), req.wanted[i]);
        if (notify) {
            suspendNativeRegionCache();
            wcall();
            reinterpret_cast<void(*)(void*)>(callAddress(notify))(reinterpret_cast<void*>(p));
        }
    }
    if (!held()) return "transpose_end_unconfirmed";
    gesture(false);
    if (auto reason = take(req, after)) return reason;
    if (!sameFrame(old, after) || after.item[i].depth) return "transpose_context_changed";
    return nullptr;
}

static void emit(FILE* f, const Snapshot& x) {
    fprintf(f, "{\"amount\":%d,\"use_range\":%s,\"use_scale_correction\":%s,"
               "\"top_note\":%d,\"bottom_note\":%d,\"key_note\":%d,\"scale_number\":%d,"
               "\"old_ref_key_note\":%d,\"old_scale_number\":%d,\"scale_count\":%d}",
            static_cast<int>(x.item[0].value),
            jb(x.item[1].value != 0),
            jb(x.item[2].value != 0),
            static_cast<int>(x.item[3].value),
            static_cast<int>(x.item[4].value),
            static_cast<int>(x.item[5].value),
            static_cast<int>(x.item[6].value),
            static_cast<int>(x.item[7].value),
            static_cast<int>(x.item[8].value),
            static_cast<int>(x.item[6].maxVal + 1));
}

static void handle(FILE* f, const char* wire, bool write) {
    Request req;
    if (auto why = request(wire, write, req)) return emitFailure(f, why);
    if (!needLevel(f, pc::kTransportRung)) return;
    if (auto why = hostCallRefusal()) return emitFailure(f, why);
    static Snapshot snaps[kCount + 2];
    static History hBefore, hAfter;
    unsigned last = 0;
    bool submitted = false, hit = true, adjusted = false;
    int32_t observedAmountAfterStep = 0;
    bool amountStepRan = false;
    const char* clampedField = nullptr;
    const char* error = nullptr;
    const bool haveHistBefore = guardedHistory(hBefore, req.scope.root);
    const auto callsBefore = state.hostCalls;
    auto body = [&] {
        if ((error = take(req, snaps[0])) || !write) return;
        for (unsigned i = 0; i < kCount; ++i) {
            const auto& v = snaps[0].item[i];
            if (!req.asked[i]) continue;
            if ((fields[i].kind == ip::Kind::Scale) && (req.wanted[i] < v.minVal || req.wanted[i] > v.maxVal)) {
                error = "transpose_scale_out_of_range";
                return;
            }
            if (req.wanted[i] != v.value &&
                (v.depth || !ip::editGateFor(fields[i].kind, v.ptr, true) || !ip::setterGateFor(fields[i].kind, v.ptr) ||
                 ((fields[i].kind == ip::Kind::Note || fields[i].kind == ip::Kind::Key || fields[i].kind == ip::Kind::Scale) &&
                  !ip::notifyGateFor(fields[i].kind, v.ptr)))) {
                error = "transpose_setting_gesture_unavailable";
                return;
            }
        }
        const int32_t finalTop = req.asked[3] ? req.wanted[3] : snaps[0].item[3].value;
        const int32_t finalBot = req.asked[4] ? req.wanted[4] : snaps[0].item[4].value;
        if ((req.asked[3] || req.asked[4]) && finalBot > finalTop) {
            error = "bottom_note_exceeds_top_note";
            return;
        }
        // Write topNote before bottomNote when raising topNote above current topNote,
        // otherwise bottomNote before topNote so Cubase's range clamp never interferes.
        const bool topFirst = req.asked[3] && req.wanted[3] > snaps[0].item[3].value;
        const unsigned order[kCount] = {0, 1, 2, topFirst ? 3u : 4u, topFirst ? 4u : 3u, 5, 6, 7, 8};
        for (unsigned step = 0; step < kCount; ++step) {
            const unsigned i = order[step];
            const int32_t target = req.wanted[i];
            if (!req.asked[i] || target == snaps[last].item[i].value) continue;
            if (snaps[last].item[i].value != snaps[0].item[i].value) {
                // Only allow a previously requested paired bound to have moved this bound.
                const bool pairedMoved = (i == 3 && req.asked[4]) || (i == 4 && req.asked[3]);
                if (!pairedMoved) { hit = false; return; }
            }
            if ((error = setItem(req, i, snaps[last], snaps[last + 1], submitted))) return;
            ++last;
            if (i == 0) {
                amountStepRan = true;
                observedAmountAfterStep = snaps[last].item[0].value;
            }
            if (snaps[last].item[i].value != target) {
                if (i == 0) adjusted = true;
                else { hit = false; return; }
            }
        }
    };
    if (!H16_GUARD(body, "transpose_configuration")) {
        if (submitted || state.hostCalls != callsBefore) {
            state.hostFault = true;
            latch("transpose_configuration", "read_chain_guarded_fault_during_host_call");
            wdrop("host_fault");
        }
        error = "transpose_access_fault";
    }
    if (error) return emitFailure(f, error, submitted);
    const bool haveHistAfter = guardedHistory(hAfter, req.scope.root);
    const bool histUnchanged = ip::historyUnchanged(hBefore, haveHistBefore, hAfter, haveHistAfter);
    const auto& first = snaps[0];
    const auto& finalState = snaps[last];
    for (unsigned i = 1; i < kCount; ++i)
        if (req.asked[i] && req.wanted[i] != finalState.item[i].value) hit = false;
    if (req.asked[0] && req.wanted[0] != finalState.item[0].value &&
        (!adjusted || !amountStepRan || finalState.item[0].value != observedAmountAfterStep)) hit = false;
    if (adjusted && finalState.item[0].value == req.wanted[0]) hit = false;
    for (unsigned i = 0; i < kCount; ++i) {
        if (req.asked[i] || first.item[i].value == finalState.item[i].value) continue;
        // Cubase keeps bottomNote <= topNote when only one bound is pushed past the other.
        if (i == 4 && req.asked[3] && !req.asked[4] && req.wanted[3] < first.item[4].value &&
            finalState.item[4].value == finalState.item[3].value) {
            clampedField = "bottom_note";
            continue;
        }
        if (i == 3 && req.asked[4] && !req.asked[3] && req.wanted[4] > first.item[3].value &&
            finalState.item[3].value == finalState.item[4].value) {
            clampedField = "top_note";
            continue;
        }
        hit = false;
    }
    bool changed = false;
    for (unsigned i = 0; i < kCount; ++i)
        if (first.item[i].value != finalState.item[i].value) changed = true;
    fprintf(f, "\"ok\":%s,\"operation\":\"%s\",\"project_root\":\"%llx\",\"part_id\":\"%llx\","
               "\"read_only\":%s,\"submitted\":%s,\"changed\":%s,\"target_verified\":%s,"
               "\"history_unchanged\":%s,\"settings_source\":\"native_transpose_model\"",
            jb(hit), write ? "edit_transpose_settings" : "inspect_transpose_settings",
            static_cast<unsigned long long>(req.scope.root),
            static_cast<unsigned long long>(first.s.b.primary + 32),
            jb(!write), jb(submitted), jb(changed), jb(hit && !adjusted), jb(histUnchanged));
    if (clampedField) { fputs(",\"range_clamped_field\":", f); js(f, clampedField); }
    fputs(",\"before\":", f);
    emit(f, first);
    fputs(",\"after\":", f);
    emit(f, finalState);
    if (hit && adjusted) fputs(",\"amount_adjusted\":true", f);
    if (!hit) fputs(",\"error\":\"transpose_target_unconfirmed\",\"result_unknown\":true", f);
    fputc('}', f);
}
}  // namespace transposeModel

// ── 2. PMidiLengthController (legatoMode writable; legatoSliding & overlap read-only) ──
namespace lengthModel {
namespace ip = inspectorPrefs;
namespace facts = host16::mixer_write_profile::facts;

constexpr char groupName[] = ".?AVPMidiLengthController@Steinberg@@";
constexpr unsigned kCount = 3;
struct FieldSpec { const char* name; uint32_t tag; ip::Kind kind; };
constexpr FieldSpec fields[kCount] = {
    {"legatoMode", 3001, ip::Kind::Bool},
    {"legatoSliding", 3000, ip::Kind::IntDef},
    {"overlap", 3002, ip::Kind::IntDef},
};

struct Request {
    Args scope;
    bool askedLegatoMode = false;
    int32_t wantedLegatoMode = 0;
};

struct Snapshot {
    Session s;
    Class type{};
    ip::ValueSample item[kCount]{};
};

static const char* request(const char* wire, bool write, Request& out) {
    out = Request{};
    using View = std::string_view;
    View text(wire ? wire : "");
    const auto pos = text.find(":legato_mode=");
    if (write != (pos != View::npos)) return "invalid_length_settings_request";
    try {
        const std::string head(text.substr(0, pos));
        if (!parse(head.c_str(), false, out.scope) || !out.scope.anyEvents ||
            out.scope.extended || out.scope.spreadRead) return "expected_part_and_current_editor_events";
    } catch (...) {
        return "length_input_unavailable";
    }
    if (!write) return nullptr;
    const View word = text.substr(pos + 13);
    if (word == "on") { out.askedLegatoMode = true; out.wantedLegatoMode = 1; }
    else if (word == "off") { out.askedLegatoMode = true; out.wantedLegatoMode = 0; }
    else return "invalid_length_settings_fields";
    return nullptr;
}

static bool live(const Snapshot& x) {
    uintptr_t p = 0;
    return ip::openInspector(x.s, p) && pair(x.s.panel, x.type) &&
        matchSlot(x.type.controller, 4, ip::kLengthSlot4Rva) &&
        pr::bodyCheck(&ip::kHelperPins[2], "length_slot4_pin").ok;
}

static bool sample(const Snapshot& x, unsigned i, ip::ValueSample& row) {
    return i < kCount && ip::sampleValue(x.s.panel, x.type, fields[i].kind, fields[i].tag, row);
}

static const char* take(const Request& req, Snapshot& x) {
    x = Snapshot{};
    if (!pr::bodyCheck(&ip::kHelperPins[2], "length_slot4_pin").ok)
        return "length_group_unconfirmed";
    if (auto why = ip::bindController(req.scope, "lengthController", groupName,
                                      4, ip::kLengthSlot4Rva, x.s, x.type, "length_group_unconfirmed")) {
        if (!strcmp(why, "editor_target_is_not_current_editor_part"))
            return "length_target_is_not_current_editor_part";
        return why;
    }
    for (unsigned i = 0; i < kCount; ++i) {
        if (!live(x)) return "length_owner_changed";
        if (auto why = child(x.s, x.s.panel, x.type, fields[i].name, x.item[i].ptr)) return why;
    }
    if (!live(x)) return "length_owner_changed";
    for (unsigned i = 0; i < kCount; ++i)
        if (!sample(x, i, x.item[i])) return "length_control_unconfirmed";
    return live(x) ? nullptr : "length_part_changed";
}

static bool sameFrame(const Snapshot& a, const Snapshot& b) {
    if (a.s.root != b.s.root || a.s.epoch != b.s.epoch || !a.s.b.same(b.s.b) ||
        a.s.panel != b.s.panel || a.s.inspector != b.s.inspector ||
        a.type.primary != b.type.primary || a.type.controller != b.type.controller) return false;
    for (unsigned i = 0; i < kCount; ++i)
        if (a.item[i].ptr != b.item[i].ptr) return false;
    return true;
}

static const char* setLegatoMode(const Request& req, const Snapshot& old, Snapshot& after, bool& submitted) {
    const auto& v = old.item[0];
    const auto p = v.ptr, iface = p + facts::kIface;
    const auto edit = ip::editGateFor(ip::Kind::Bool, p, true);
    const auto set = ip::setterGateFor(ip::Kind::Bool, p);
    auto exact = [&](unsigned depth) {
        auto now = v;
        return sample(old, 0, now) && now.depth == depth && now.value == v.value &&
            ip::editGateFor(ip::Kind::Bool, p, true) == edit && ip::setterGateFor(ip::Kind::Bool, p) == set;
    };
    if (!edit || !set || !live(old) || !exact(0)) return "length_control_changed_before_edit";
    auto gesture = [&](bool stateOn) {
        suspendNativeRegionCache();
        wcall();
        reinterpret_cast<void(*)(void*, bool)>(callAddress(edit))(reinterpret_cast<void*>(iface), stateOn);
    };
    auto held = [&] {
        auto now = v;
        return sample(old, 0, now) && now.depth == 1 && ip::editGateFor(ip::Kind::Bool, p, false) == edit;
    };
    submitted = true;
    gesture(true);
    if (!held()) return "length_begin_unconfirmed";
    const char* why = live(old) ? take(req, after) : "length_editor_changed";
    if (why || !sameFrame(old, after) || !live(old) || !exact(1)) {
        if (held()) gesture(false);
        return why ? why : "length_control_changed_during_begin";
    }
    suspendNativeRegionCache();
    wcall();
    reinterpret_cast<void(*)(void*, float, bool)>(callAddress(set))(
        reinterpret_cast<void*>(iface), static_cast<float>(req.wantedLegatoMode), true);
    if (!held()) return "length_end_unconfirmed";
    gesture(false);
    if (auto reason = take(req, after)) return reason;
    if (!sameFrame(old, after) || after.item[0].depth) return "length_context_changed";
    return nullptr;
}

static void emit(FILE* f, const Snapshot& x) {
    fprintf(f, "{\"legato_mode\":%s,\"legato_sliding\":%d,\"overlap\":%d}",
            jb(x.item[0].value != 0),
            static_cast<int>(x.item[1].value),
            static_cast<int>(x.item[2].value));
}

static void handle(FILE* f, const char* wire, bool write) {
    Request req;
    if (auto why = request(wire, write, req)) return emitFailure(f, why);
    if (!needLevel(f, pc::kTransportRung)) return;
    if (auto why = hostCallRefusal()) return emitFailure(f, why);
    static Snapshot snaps[2];
    static History hBefore, hAfter;
    unsigned last = 0;
    bool submitted = false, hit = true;
    const char* error = nullptr;
    const bool haveHistBefore = guardedHistory(hBefore, req.scope.root);
    const auto callsBefore = state.hostCalls;
    auto body = [&] {
        if ((error = take(req, snaps[0])) || !write) return;
        if (req.wantedLegatoMode == snaps[0].item[0].value) return;
        const auto& v = snaps[0].item[0];
        if (v.depth || !ip::editGateFor(ip::Kind::Bool, v.ptr, true) || !ip::setterGateFor(ip::Kind::Bool, v.ptr)) {
            error = "length_setting_gesture_unavailable";
            return;
        }
        if ((error = setLegatoMode(req, snaps[0], snaps[1], submitted))) return;
        last = 1;
    };
    if (!H16_GUARD(body, "length_configuration")) {
        if (submitted || state.hostCalls != callsBefore) {
            state.hostFault = true;
            latch("length_configuration", "read_chain_guarded_fault_during_host_call");
            wdrop("host_fault");
        }
        error = "length_access_fault";
    }
    if (error) return emitFailure(f, error, submitted);
    const bool haveHistAfter = guardedHistory(hAfter, req.scope.root);
    const bool histUnchanged = ip::historyUnchanged(hBefore, haveHistBefore, hAfter, haveHistAfter);
    const auto& first = snaps[0];
    const auto& finalState = snaps[last];
    if (write && req.wantedLegatoMode != finalState.item[0].value) hit = false;
    if (first.item[1].value != finalState.item[1].value || first.item[2].value != finalState.item[2].value) hit = false;
    const bool changed = first.item[0].value != finalState.item[0].value;
    fprintf(f, "\"ok\":%s,\"operation\":\"%s\",\"project_root\":\"%llx\",\"part_id\":\"%llx\","
               "\"read_only\":%s,\"submitted\":%s,\"changed\":%s,\"target_verified\":%s,"
               "\"history_unchanged\":%s,\"settings_source\":\"native_length_model\","
               "\"readonly_fields\":[\"legato_sliding\",\"overlap\"]",
            jb(hit), write ? "edit_length_settings" : "inspect_length_settings",
            static_cast<unsigned long long>(req.scope.root),
            static_cast<unsigned long long>(first.s.b.primary + 32),
            jb(!write), jb(submitted), jb(changed), jb(hit), jb(histUnchanged));
    fputs(",\"before\":", f);
    emit(f, first);
    fputs(",\"after\":", f);
    emit(f, finalState);
    if (!hit) fputs(",\"error\":\"length_target_unconfirmed\",\"result_unknown\":true", f);
    fputc('}', f);
}
}  // namespace lengthModel

// ── 3. PMidiScaleController (Scale Assistant preferences; never quantizeNotesButton) ──
namespace scaleModel {
namespace ip = inspectorPrefs;
namespace sf = host16_stack_filters;
namespace facts = host16::mixer_write_profile::facts;

constexpr char groupName[] = ".?AVPMidiScaleController@Steinberg@@";
constexpr unsigned kWritable = 7;
constexpr unsigned kCount = 8;
struct FieldSpec { const char* name; uint32_t tag; ip::Kind kind; };
constexpr FieldSpec fields[kCount] = {
    {"rootkey", 108, ip::Kind::Key},
    {"scale", 109, ip::Kind::Scale},
    {"scaleNoteIndicateOnOff", 103, ip::Kind::Bool},
    {"scaleNoteSnapOnOff", 102, ip::Kind::Bool},
    {"scaleMapMidiThru", 113, ip::Kind::Bool},
    {"eventSyncOnOff", 104, ip::Kind::Bool},
    {"eventSyncMode", 107, ip::Kind::Menu},
    {"scaleNoteEditAssistActive", 101, ip::Kind::Bool},
};

struct Request {
    Args scope;
    bool asked[kWritable]{};
    int32_t wanted[kWritable]{};
};

struct Snapshot {
    Session s;
    Class type{};
    ip::ValueSample item[kCount]{};
};

static const char* request(const char* wire, bool write, Request& out) {
    out = Request{};
    using View = std::string_view;
    View text(wire ? wire : "");
    const auto pos = text.find(":root_key=");
    if (write != (pos != View::npos)) return "invalid_scale_settings_request";
    try {
        const std::string head(text.substr(0, pos));
        if (!parse(head.c_str(), false, out.scope) || !out.scope.anyEvents ||
            out.scope.extended || out.scope.spreadRead) return "expected_part_and_current_editor_events";
    } catch (...) {
        return "scale_input_unavailable";
    }
    if (!write) return nullptr;
    text.remove_prefix(pos);
    auto field = [&](View k, View& value) {
        if (text.substr(0, k.size()) != k) return false;
        text.remove_prefix(k.size());
        value = text.substr(0, text.find(':'));
        text.remove_prefix(value.size());
        return !value.empty();
    };
    constexpr View keys[kWritable] = {
        ":root_key=", ":scale_number=", ":show_scale_guides=", ":snap_pitch_editing=",
        ":snap_live_input=", ":use_chord_track=", ":chord_track_mode="
    };
    bool anyAsked = false;
    for (unsigned i = 0; i < kWritable; ++i) {
        View v;
        if (!field(keys[i], v)) return "invalid_scale_settings_fields";
        if (v == "keep") continue;
        if (fields[i].kind == ip::Kind::Bool) {
            const int opt = ip::parseToggleWord(v);
            if (opt < 0) return "invalid_scale_settings_fields";
            out.wanted[i] = opt;
        } else {
            int32_t parsed = 0;
            if (!ip::parseSignedInt32(v, parsed)) return "invalid_scale_numeric_setting";
            if (i == 0 && (parsed < 0 || parsed > 11)) return "scale_root_key_out_of_range";
            if (i == 1 && (parsed < 0 || parsed > 4096)) return "scale_number_out_of_range";
            if (i == 6 && (parsed < 0 || parsed > 2)) return "scale_chord_track_mode_out_of_range";
            out.wanted[i] = parsed;
        }
        out.asked[i] = true;
        anyAsked = true;
    }
    if (!text.empty()) return "invalid_scale_settings_fields";
    if (!anyAsked) return "expected_explicit_scale_setting";
    return nullptr;
}

static bool live(const Snapshot& x) {
    uintptr_t p = 0;
    return ip::openInspector(x.s, p) && pair(x.s.panel, x.type) &&
        matchSlot(x.type.controller, strum.slot, strum.entry);
}

static bool sample(const Snapshot& x, unsigned i, ip::ValueSample& row) {
    return i < kCount && ip::sampleValue(x.s.panel, x.type, fields[i].kind, fields[i].tag, row);
}

static const char* take(const Request& req, Snapshot& x) {
    x = Snapshot{};
    if (auto why = ip::bindController(req.scope, "scaleController", groupName,
                                      strum.slot, strum.entry, x.s, x.type, "scale_assistant_unavailable")) {
        if (!strcmp(why, "editor_target_is_not_current_editor_part"))
            return "scale_target_is_not_current_editor_part";
        return why;
    }
    for (unsigned i = 0; i < kCount; ++i) {
        if (!live(x)) return "scale_owner_changed";
        if (auto why = child(x.s, x.s.panel, x.type, fields[i].name, x.item[i].ptr)) return why;
    }
    if (!live(x)) return "scale_owner_changed";
    for (unsigned i = 0; i < kCount; ++i)
        if (!sample(x, i, x.item[i])) return "scale_control_unconfirmed";
    return live(x) ? nullptr : "scale_part_changed";
}

static bool sameFrame(const Snapshot& a, const Snapshot& b) {
    if (a.s.root != b.s.root || a.s.epoch != b.s.epoch || !a.s.b.same(b.s.b) ||
        a.s.panel != b.s.panel || a.s.inspector != b.s.inspector ||
        a.type.primary != b.type.primary || a.type.controller != b.type.controller) return false;
    for (unsigned i = 0; i < kCount; ++i)
        if (a.item[i].ptr != b.item[i].ptr) return false;
    return true;
}

static const char* setItem(const Request& req, unsigned i, const Snapshot& old, Snapshot& after, bool& submitted) {
    const auto& v = old.item[i];
    const auto p = v.ptr, iface = p + facts::kIface;
    const auto kind = fields[i].kind;
    const auto edit = ip::editGateFor(kind, p, true);
    const auto set = ip::setterGateFor(kind, p);
    const bool needsNotify = (kind != ip::Kind::Bool);
    const auto notify = needsNotify ? ip::notifyGateFor(kind, p) : 0;
    auto exact = [&](unsigned depth) {
        auto now = v;
        return sample(old, i, now) && now.depth == depth && now.value == v.value &&
            ip::editGateFor(kind, p, true) == edit && ip::setterGateFor(kind, p) == set &&
            (!needsNotify || ip::notifyGateFor(kind, p) == notify);
    };
    if (!edit || !set || (needsNotify && !notify) || !live(old) || !exact(0)) return "scale_control_changed_before_edit";
    auto gesture = [&](bool stateOn) {
        suspendNativeRegionCache();
        wcall();
        reinterpret_cast<void(*)(void*, bool)>(callAddress(edit))(reinterpret_cast<void*>(iface), stateOn);
    };
    auto held = [&] {
        auto now = v;
        return sample(old, i, now) && now.depth == 1 && ip::editGateFor(kind, p, false) == edit;
    };
    submitted = true;
    gesture(true);
    if (!held()) return "scale_begin_unconfirmed";
    const char* why = live(old) ? take(req, after) : "scale_editor_changed";
    if (why || !sameFrame(old, after) || !live(old) || !exact(1)) {
        if (held()) gesture(false);
        return why ? why : "scale_control_changed_during_begin";
    }
    suspendNativeRegionCache();
    wcall();
    if (kind == ip::Kind::Bool) {
        reinterpret_cast<void(*)(void*, float, bool)>(callAddress(set))(
            reinterpret_cast<void*>(iface), static_cast<float>(req.wanted[i]), true);
    } else {
        reinterpret_cast<sf::SetInt>(callAddress(set))(reinterpret_cast<void*>(p), req.wanted[i]);
        if (notify) {
            suspendNativeRegionCache();
            wcall();
            reinterpret_cast<void(*)(void*)>(callAddress(notify))(reinterpret_cast<void*>(p));
        }
    }
    if (!held()) return "scale_end_unconfirmed";
    gesture(false);
    if (auto reason = take(req, after)) return reason;
    if (!sameFrame(old, after) || after.item[i].depth) return "scale_context_changed";
    return nullptr;
}

static void emit(FILE* f, const Snapshot& x) {
    fprintf(f, "{\"root_key\":%d,\"scale_number\":%d,\"scale_count\":%d,"
               "\"show_scale_guides\":%s,\"snap_pitch_editing\":%s,\"snap_live_input\":%s,"
               "\"use_chord_track\":%s,\"chord_track_mode\":%d,\"active\":%s}",
            static_cast<int>(x.item[0].value),
            static_cast<int>(x.item[1].value),
            static_cast<int>(x.item[1].maxVal + 1),
            jb(x.item[2].value != 0),
            jb(x.item[3].value != 0),
            jb(x.item[4].value != 0),
            jb(x.item[5].value != 0),
            static_cast<int>(x.item[6].value),
            jb(x.item[7].value != 0));
}

static void handle(FILE* f, const char* wire, bool write) {
    Request req;
    if (auto why = request(wire, write, req)) return emitFailure(f, why);
    if (!needLevel(f, pc::kTransportRung)) return;
    if (auto why = hostCallRefusal()) return emitFailure(f, why);
    static Snapshot snaps[kWritable + 2];
    static History hBefore, hAfter;
    unsigned last = 0;
    bool submitted = false, hit = true;
    const char* error = nullptr;
    const bool haveHistBefore = guardedHistory(hBefore, req.scope.root);
    const auto callsBefore = state.hostCalls;
    auto body = [&] {
        if ((error = take(req, snaps[0])) || !write) return;
        for (unsigned i = 0; i < kWritable; ++i) {
            const auto& v = snaps[0].item[i];
            if (!req.asked[i]) continue;
            if (fields[i].kind == ip::Kind::Scale && (req.wanted[i] < v.minVal || req.wanted[i] > v.maxVal)) {
                error = "scale_number_out_of_range";
                return;
            }
            if (fields[i].kind == ip::Kind::Menu && (req.wanted[i] < v.minVal || req.wanted[i] > v.maxVal)) {
                error = "scale_chord_track_mode_out_of_range";
                return;
            }
            if (req.wanted[i] != v.value &&
                (v.depth || !ip::editGateFor(fields[i].kind, v.ptr, true) || !ip::setterGateFor(fields[i].kind, v.ptr) ||
                 (fields[i].kind != ip::Kind::Bool && !ip::notifyGateFor(fields[i].kind, v.ptr)))) {
                error = "scale_setting_gesture_unavailable";
                return;
            }
        }
        // Apply use_chord_track first if requested, then mode, then editor scale & display/snap switches.
        constexpr unsigned order[kWritable] = {5, 6, 0, 1, 2, 3, 4};
        for (unsigned step = 0; step < kWritable; ++step) {
            const unsigned i = order[step];
            const int32_t target = req.wanted[i];
            if (!req.asked[i] || target == snaps[last].item[i].value) continue;
            if ((error = setItem(req, i, snaps[last], snaps[last + 1], submitted))) return;
            ++last;
            if (snaps[last].item[i].value != target) { hit = false; return; }
        }
    };
    if (!H16_GUARD(body, "scale_configuration")) {
        if (submitted || state.hostCalls != callsBefore) {
            state.hostFault = true;
            latch("scale_configuration", "read_chain_guarded_fault_during_host_call");
            wdrop("host_fault");
        }
        error = "scale_access_fault";
    }
    if (error) return emitFailure(f, error, submitted);
    const bool haveHistAfter = guardedHistory(hAfter, req.scope.root);
    const bool histUnchanged = ip::historyUnchanged(hBefore, haveHistBefore, hAfter, haveHistAfter);
    const auto& first = snaps[0];
    const auto& finalState = snaps[last];
    for (unsigned i = 0; i < kWritable; ++i) {
        if (req.asked[i]) {
            if (req.wanted[i] != finalState.item[i].value) hit = false;
        } else if (first.item[i].value != finalState.item[i].value) {
            // Note: switching use_chord_track may let Cubase update rootkey/scale from Chord Track.
            if (!((i == 0 || i == 1) && req.asked[5])) hit = false;
        }
    }
    bool changed = false;
    for (unsigned i = 0; i < kCount; ++i)
        if (first.item[i].value != finalState.item[i].value) changed = true;
    fprintf(f, "\"ok\":%s,\"operation\":\"%s\",\"project_root\":\"%llx\",\"part_id\":\"%llx\","
               "\"read_only\":%s,\"submitted\":%s,\"changed\":%s,\"target_verified\":%s,"
               "\"history_unchanged\":%s,\"settings_source\":\"native_scale_model\"",
            jb(hit), write ? "edit_scale_settings" : "inspect_scale_settings",
            static_cast<unsigned long long>(req.scope.root),
            static_cast<unsigned long long>(first.s.b.primary + 32),
            jb(!write), jb(submitted), jb(changed), jb(hit), jb(histUnchanged));
    fputs(",\"before\":", f);
    emit(f, first);
    fputs(",\"after\":", f);
    emit(f, finalState);
    if (!hit) fputs(",\"error\":\"scale_target_unconfirmed\",\"result_unknown\":true", f);
    fputc('}', f);
}
}  // namespace scaleModel
