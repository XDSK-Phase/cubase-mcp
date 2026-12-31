// F3/F4 read-only. No selection-service query, no menu population and no editor
// operations. Return null for an untyped link instead of guessing from the index.
struct SlotObservation {
    uintptr_t onValue=0,editValue=0;
    bool selectorTyped=false;
    int on=-1,edit=-1;
    bool same(const SlotObservation& b) const {
        return selectorTyped==b.selectorTyped && onValue==b.onValue && editValue==b.editValue &&
               on==b.on && edit==b.edit;
    }
};
static bool typedSelector(uintptr_t slot) {
    constexpr auto cls=".?AVVstEffectTypeValue@Steinberg@@";
    const uintptr_t base=slot+0x5a8; // F.slot.table, F.slot.selected (index is not a normalized value)
    uintptr_t vt=0,owner=0;
    uint32_t tag=0;
    const char* why=nullptr;
    return exactClass(base,0x4380b50,cls) && rdv(base+mf::kIface,vt) && vt==state.base+0x4380d98 &&
           rc::rttiIs(state.report.image,vt,cls,16,Reader{},&why) &&
           rdv(base+mf::kOwner,owner) && owner==slot && rdv(base+mf::kTag,tag) && tag==0x101d;
}
static void observeSlot(const lc::Binding& b,SlotObservation& out,bool powerOnly=false) {
    if (!b.slot || !b.rolePresent || ::host16_slot_kind::strip(b.mode,b.category) || b.slot>UINTPTR_MAX-0x620) return;
    if (!powerOnly) out.selectorTyped=typedSelector(b.slot);
    if (!b.occupied()) return;
    namespace MP=host16::mixer_write_profile;
    // The editor *switch* is not proof of a visible editor window.
    static constexpr MP::Field edit={"editor_switch",nullptr,MP::Owner::Channel,0x3e8,MP::kClassValue,0,0u,0,
                                      MP::Kind::Switch,MP::Path::Proxy,0,0,MP::kClassProxy,0x1005,false};
    auto probe=[&](const MP::Field& def,uintptr_t& bound,int& value){
        mw::Target t;
        uint32_t tag=0;
        int32_t depth=-1;
        if (!mw::bindMember(t,b.slot,&def,1u<<MP::kClassValue) || t.proxyCount || t.valueOwner!=b.node ||
            !rdv(t.value+mf::kEditDepth,depth) || depth!=0 || !rdv(t.value+mf::kTag,tag) || tag!=def.memberTag) return;
        if (&def==&mw::kInsertOnField && t.value!=b.node+mf::kEffectOnValue) return;
        const float observed=mw::memberBool(t.value);
        if (observed==0.0f || observed==1.0f) {bound=t.value;value=int(observed);}
    };
    probe(mw::kInsertOnField,out.onValue,out.on);
    if (!powerOnly) probe(edit,out.editValue,out.edit);
}
