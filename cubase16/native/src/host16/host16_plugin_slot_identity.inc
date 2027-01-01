// Included after the existing F1/F2 memory readers. Slot power changes do not
// acquire the SDK controller, open an editor or consult the selection service.
namespace mw {
static const char* getInstrumentSlot(uintptr_t channel,uintptr_t& slot) {
    mx::inst::Link live;
    if (const char* why=mx::inst::inspect(channel,live)) return why;
    if (!live.occupied || !live.bound) return "instrument_slot_empty_or_controller_not_bound";
    if (const char* why=pl::pinsForChannel(channel,live.kind)) return why;
    if (!pl::pin(live.slot,pl::facts::SynthDevice)) return "instrument_slot_device_getter_unqualified";
    slot=live.slot;
    return nullptr;
}
static const char* readSlotIdentity(const Target& t,bool instrument,SlotIdentity& id) {
    id={};
    id.node=t.effect; id.channel=t.channel; id.slot=t.slotNode; id.instrument=instrument; id.strips=t.strip;
    uintptr_t vt=0,current=0;
    uint32_t category=0;
    if (!t.effect || !t.channel || !t.slotNode || !rdv(t.effect,vt) ||
        !rdv(t.slotNode+mf::kSlotMode,id.mode) || !rdv(t.slotNode+::host16_slot_kind::kCategoryInSlot,category) ||
        (!t.strip && ::host16_slot_kind::strip(static_cast<uint32_t>(id.mode),category)) ||
        !rdv(t.slotNode+mf::kSlotEffect,current) || current!=t.effect)
        return "slot_effect_changed";
    id.modulator=t.modulator;
    if (t.modulator && (instrument || t.strip || vt!=state.base+mf::kInternalEffectVt0 ||
        !::host16_slot_kind::modulator(static_cast<uint32_t>(id.mode),category)))
        return "modulator_slot_role_changed";
    if (!instrument && !pl::pin(t.slotNode,pl::facts::InsertDevice)) return "insert_slot_device_getter_unqualified";
    if (!instrument && vt==state.base+mf::kExternalEffectVt0) {id.hardware=true;return nullptr;}
    const bool eq=t.strip && vt==state.base+host16::strip::kEqVt0;
    if (!eq && vt!=state.base+mf::kInternalEffectVt0) return "slot_effect_not_internal_vst";
    if (eq) {if (!pl::Live{}.fuid(t.effect) || !rdv(t.effect+0x468,id.cid) || !id.cid.present()) return "plugin_device_fuid_unreadable_or_unqualified";}
    else if (const char* why=pl::lc::readCid(pl::Live{},t.effect,id.cid)) return why;
    if (instrument) {
        mx::inst::Link link;
        if (const char* why=mx::inst::inspect(t.channel,link)) return why;
        if (link.slot!=t.slotNode || link.effect!=t.effect || !link.bound || !link.occupied)
            return "instrument_slot_binding_changed";
        if (!rdv(link.controller,vt) || !vt || vt==state.base+mf::kMissingControllerVt)
            return "slot_controller_binding_unavailable";
        id.wrapper=link.wrapper;id.controller=link.controller;
        // field251b/035 + audit-ordinary (2, 7, 16): the primary slot, its own
        // On value and the same bound controller on VstInstrumentChannel.
        // kInstrumentVerified also selects the *unscoped* SDK path. Leave it alone.
        id.instrumentQualified=link.kind==mx::inst::kInstrumentClass;
    } else {
        // Match PP1's exact access wrapper (including stock effects where the
        // controller implementation is in the host). Never treat it as callable.
        if (!rdv(t.effect+mf::kNodeHandler,vt) || vt!=state.base+(eq?host16::strip::kEqHandlerVt:mf::kHandlerVt) ||
            !rdv(t.effect+mf::kNodeAccess,vt) || vt!=state.base+(eq?host16::strip::kEqAccessVt:mf::kAccessVt) ||
            !rdv(t.effect+mf::kNodeAccess+mf::kAccessWrapper,id.wrapper) || !mx::heapObject(id.wrapper) ||
            !rdv(id.wrapper,vt) || vt!=state.base+mf::kWrapperVt ||
            !rdv(id.wrapper+mf::kWrapperController,id.controller) || !objectAddressOk(id.controller) ||
            !rdv(id.controller,vt) || !vt || vt==state.base+mf::kMissingControllerVt) return "slot_controller_binding_unavailable";
    }
    return nullptr;
}
} // namespace mw
