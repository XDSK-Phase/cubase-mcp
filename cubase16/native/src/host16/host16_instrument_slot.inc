// P2 shared, included inside mx. The pointer comes only from a channel enumerated in this project.
// R20 F section 2, G section 0. Raw findings are visible at :audit=1, independently of the switch.
// Evidence is per channel class: proof on an instrument is not proof for the drum or sampler variants.
namespace inst {
namespace fi = host16::mixer_write_profile::facts;
constexpr uintptr_t kInstrumentClass = 0x42776a0, kSamplerClass = 0x4337118, kDrumClass = 0x425b7f0;
constexpr uintptr_t kRackClass = 0x42750b8, kSynthSlotClass = 0x41b1758;
constexpr uint32_t kSynthSlot = 0x1708;
constexpr bool kInstrumentVerified = false, kSamplerVerified = false, kDrumVerified = false;
static bool supported(uintptr_t kind) {
    return kind == kInstrumentClass || kind == kSamplerClass || kind == kDrumClass;
}
static bool verified(uintptr_t kind) {
    return (kind == kInstrumentClass && kInstrumentVerified) || (kind == kSamplerClass && kSamplerVerified)
        || (kind == kDrumClass && kDrumVerified);
}
struct Link {
    uintptr_t kind = 0, slot = 0, effect = 0, wrapper = 0, controller = 0;
    bool member = false, occupied = false, bound = false;
};
static const char* inspect(uintptr_t channel, Link& out) {
    out = {};
    uintptr_t vt = 0;
    if (!channel || classOf(channel) < 0 || !rdv(channel, vt)) return "instrument_channel_not_live";
    out.kind = vt - state.base;
    if (out.kind == kRackClass) return "rack_instrument_has_another_slot_route";
    if (!supported(out.kind)) return "not_an_instrument_channel";
    uint8_t dying = 0;
    if (!rdv(channel + fi::kChannelDying, dying) || (dying & fi::kChannelDyingBit)) return "instrument_channel_detaching";
    if (!rdv(channel + kSynthSlot, out.slot) || !out.slot || classOf(out.slot) < 0 ||
        !rdv(out.slot, vt) || vt != state.base + kSynthSlotClass) return "instrument_slot_unavailable";
    const MixKids k = kids(channel);
    if (!k.ok) return "instrument_children_unavailable";
    unsigned hits = 0;
    for (unsigned i = 0; i < k.count; ++i) if (childAt(k,i) == out.slot) ++hits;
    if (hits != 1) return "instrument_slot_attachment_disagrees";
    out.member = true;
    const MixKids nested = kids(out.slot);
    if (!nested.ok || !rdv(out.slot + fi::kSlotEffect,out.effect)) return "instrument_slot_effect_unreadable";
    if (!out.effect && !nested.count) return nullptr;
    if (!out.effect || nested.count != 1 || childAt(nested,0) != out.effect) return "instrument_child_disagrees_with_effect";
    out.occupied = true;
    if (classOf(out.effect) < 0 || !rdv(out.effect,vt) || vt != state.base + fi::kInternalEffectVt0)
        return "instrument_effect_class_unavailable";
    if (!rdv(out.effect + fi::kNodeHandler,vt) || vt != state.base+fi::kHandlerVt ||
        !rdv(out.effect + fi::kNodeAccess,vt) || vt != state.base+fi::kAccessVt ||
        !rdv(out.effect + fi::kNodeAccess + fi::kAccessWrapper,out.wrapper) || !heapObject(out.wrapper) ||
        !rdv(out.wrapper,vt) || vt != state.base+fi::kWrapperVt ||
        !rdv(out.wrapper + fi::kWrapperController,out.controller) || !objectAddressOk(out.controller) ||
        !rdv(out.controller,vt) || !vt) return "instrument_controller_unavailable";
    if (vt >= state.base && vt < state.base + state.report.image.size) return "instrument_missing_or_host_stand_in";
    out.bound = true; return nullptr;
}
static void audit(uintptr_t ch, uintptr_t vt) {
    if (!supported(vt-state.base)) return;
    Link link;
    const char* why = inspect(ch,link);
    bprintf(",\"instrument_slot\":{\"channel_class_rva\":\"%llx\",\"slot_class_verified\":%s,"
            "\"member_unique\":%s,\"child_matches_effect\":%s,\"controller_bound\":%s,"
            "\"enabled_in_build\":%s,\"why\":", static_cast<unsigned long long>(link.kind),
            jb(link.member),jb(link.member),jb(link.occupied),jb(link.bound),jb(verified(link.kind)));
    if (why) bjs(why); else bput("null");
    // Slot only after unique membership, wrapper only after live class checks.
    if (link.member) bprintf(",\"slot_identity_token\":\"%llx\"",static_cast<unsigned long long>(link.slot));
    if (link.bound) {
        bprintf(",\"controller_wrapper_identity_token\":\"%llx\"",static_cast<unsigned long long>(link.wrapper));
        bprintf(",\"node_identity_token\":\"%llx\",\"controller_identity_token\":\"%llx\",\"identifier\":",
                static_cast<unsigned long long>(link.effect),static_cast<unsigned long long>(link.controller));
        static MixName name; if (readName(link.effect,name)) bjs(name.text); else bput("null");
    }
    bput("}");
}
}  // namespace inst
