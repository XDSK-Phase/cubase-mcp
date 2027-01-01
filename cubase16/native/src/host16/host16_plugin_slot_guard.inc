// Inside mw. PP3/F3 observation + strengthened identity on the existing control path.
// A class identifies a type only. A request always names the particular device.
struct SlotIdentity {
    uintptr_t channel=0,slot=0,node=0,wrapper=0,controller=0;
    host16_plugin_load_core::ClassID cid;
    int32_t mode=0;
    bool hardware=false,instrument=false,instrumentQualified=false,strips=false,modulator=false;
    bool same(const SlotIdentity& b) const {
        return channel==b.channel && slot==b.slot && node==b.node && wrapper==b.wrapper &&
               controller==b.controller && mode==b.mode && hardware==b.hardware && instrument==b.instrument &&
               instrumentQualified==b.instrumentQualified && modulator==b.modulator && cid==b.cid;
    }
    const char* expected(const char* hex,uintptr_t device,uintptr_t ctrl,bool checkController) const {
        if (!node || !device || node!=device) return "insert_slot_instance_changed_no_setter";
        if (checkController && controller!=ctrl) return "slot_controller_changed_no_setter";
        if (instrument && !instrumentQualified) return "instrument_slot_observation_pending_for_channel_class";
        if (hardware) {
            // External hardware is a different kind of slot, with no VST processor FUID.
            // Preserve the old client's no-CID sentinel only for the exact hardware node.
            return hex && !strcmp(hex,"00000000000000000000000000000000") ? nullptr :
                "external_hardware_has_no_vst_class_id";
        }
        host16_plugin_load_core::ClassID claimed;
        if (!cid.present()) return "slot_class_id_unavailable_no_setter";
        if (!hex || !claimed.parse(hex) || !(claimed==cid)) return "slot_class_id_changed_no_setter";
        return nullptr;
    }
};
static const char* readSlotIdentity(const Target& t,bool instrument,SlotIdentity& out);
static const char* getInstrumentSlot(uintptr_t channel,uintptr_t& slot);
static bool sameSwitchTarget(const Target& a,const Target& b) {
    if (a.modulator!=b.modulator || !a.effect || a.effect!=b.effect || a.channel!=b.channel || a.slotNode!=b.slotNode ||
        a.member!=b.member || a.value!=b.value || a.holder!=b.holder || a.valueOwner!=b.valueOwner ||
        a.channelClass!=b.channelClass || a.valueOwnerClass!=b.valueOwnerClass ||
        a.vc!=b.vc || a.mc!=b.mc || a.proxyCount!=b.proxyCount || a.proxyCount>2) return false;
    for (unsigned i=0;i<a.proxyCount;++i) if (a.proxies[i]!=b.proxies[i]) return false;
    return true;
}
static void emitSwitchIdentity(FILE* f,const SlotIdentity& id,const char* why=nullptr) {
    char cid[33]{};
    id.cid.print(cid);
    fputs(",\"plugin_class_id\":",f);
    js(f,!why && id.cid.present()?cid:nullptr);
    fputs(",\"plugin_class_id_why\":",f);
    js(f,why ? why : id.hardware ? "external_hardware_no_vst_processor" : nullptr);
    fprintf(f,",\"section\":\"%s\",\"external_hardware\":%s,\"class_is_instance\":false,"
        "\"slot_identity_token\":\"%llx\",\"controller_identity_token\":",
        id.modulator?"Modulators":id.instrument?"Instrument":id.strips?"Strips":"Inserts",jb(id.hardware),static_cast<unsigned long long>(id.slot));
    if (!why && id.controller) fprintf(f,"\"%llx\"",static_cast<unsigned long long>(id.controller));
    else fputs("null",f);
    fprintf(f,",\"scope_identity_v1\":true,\"instrument_class_qualified\":%s",id.instrument?jb(id.instrumentQualified):"null");
}
