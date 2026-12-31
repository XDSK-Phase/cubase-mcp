// R21, optional extension of inspect_plugin_state_binding only.
// This is a fingerprint of an already bound object. It is not a call gate.
// No target is returned, no arguments are constructed, no selection is queried.
namespace slot_evidence {
struct Reference {
    const char* id;
    const char* cls;
    unsigned slot, offset, tableRva, targetRva, length;
    const char* prefix;
    uint64_t fnv;
};
// Restricted to the two documented *data rows* from R20-F. Their semantics
// remain unqualified. In particular the base is 378 per mille and the synth
// wrapper depends on the same base. Do not add these entries to CallTarget.
static constexpr Reference insertRow{
    "F.setfx.insert",".?AVAPluginSlot@Steinberg@@",138,0,0x41aa378,0x1634d50,619,
    "10:d2d32b794763bcade69c4b407a6c5c498a58baea96016717d310fe11031357ec",0xf1624725a493c0c9ull};
static constexpr Reference synthRow{
    "F.setfx.synth",".?AVASynthSlot@Steinberg@@",138,0,0x41b1758,0x165a6d0,217,
    "10:a74e36adfddf23d604075ae2eceebcfa64bf4c322549e3503499d07871ad77f5",0xcdfc73e7aa03b904ull};
static constexpr unsigned maxLength=619;
static_assert(sizeof(uintptr_t)==8 && insertRow.length<=maxLength && synthRow.length<=maxLength);
enum class Step : unsigned {
    None, Binding, Image, Object, Table, Rtti, Entry, Target, Range, Body, Prefix, Digest, Observed
};
static const char* detail(Step s) {
    switch(s) {
        case Step::Binding:return "slot_binding_or_role_unproven";
        case Step::Image:return "image_identity_unavailable";
        case Step::Object:return "slot_object_unreadable";
        case Step::Table:return "slot_table_unqualified";
        case Step::Rtti:return "slot_class_or_this_mismatch";
        case Step::Entry:return "slot_entry_unreadable";
        case Step::Target:return "different_target_not_followed";
        case Step::Range:return "body_not_in_code_section";
        case Step::Body:return "body_unreadable";
        case Step::Prefix:return "prefix_mismatch";
        case Step::Digest:return "complete_body_mismatch";
        case Step::Observed:return nullptr;
        default:return "not_observed";
    }
}
struct Report {
    Step step=Step::None;
    bool instrument=false;
    bool table=false, typed=false, exact=false, complete=false, pin=false, digest=false;
    uint64_t hash=0;
    bool same(const Report& other) const {
        return step==other.step && instrument==other.instrument &&
               table==other.table && typed==other.typed && exact==other.exact &&
               complete==other.complete && pin==other.pin && digest==other.digest && hash==other.hash;
    }
};
static bool within(const rc::ImageMap& image,uintptr_t p,unsigned n,rc::AddressClass cls) {
    if(!n || !p || p>UINTPTR_MAX-(n-1u)) return false;
    for(unsigned i=0;i<n;++i) if(rc::imageClass(image,p+i)!=cls) return false;
    return true;
}
template<class Read>
static Report sample(const lc::Binding& b,bool instrument,const rc::ImageMap& image,
                     uintptr_t base,Read read,const Reference& ref) {
    Report r;
    r.instrument=instrument;
    r.step=Step::Binding;
    if(instrument!=b.instrument || (!b.blank() && !b.occupied()) || ::host16_slot_kind::strip(b.mode,b.category)) return r;
    r.step=Step::Image;
    if(!base || !image.valid || base!=image.base || !image.size || base>UINTPTR_MAX-image.size ||
       ref.tableRva>=image.size || ref.targetRva>=image.size || ref.slot!=138u || ref.offset ||
       ref.length<16 || ref.length>maxLength) return r;
    r.step=Step::Object;
    uintptr_t vt=0;
    if(!objectAddressOk(b.slot) || !read(b.slot,&vt,sizeof vt)) return r;
    r.step=Step::Table;
    if(vt!=base+ref.tableRva || vt<sizeof(uintptr_t) ||
       !within(image,vt-sizeof(uintptr_t),2*sizeof(uintptr_t),rc::AddressClass::ImageReadOnly)) return r;
    r.table=true;
    r.step=Step::Rtti;
    const auto id=rc::rttiOfVtable(image,vt,read);
    if(!id.ok || id.thisOffset!=ref.offset || strcmp(id.name,ref.cls)) return r;
    r.typed=true;
    r.step=Step::Entry;
    constexpr uintptr_t displacement=138*sizeof(uintptr_t);
    uintptr_t target=0;
    if(vt>UINTPTR_MAX-displacement ||
       !within(image,vt+displacement,sizeof target,rc::AddressClass::ImageReadOnly) ||
       !read(vt+displacement,&target,sizeof target)) return r;
    r.step=Step::Target;
    // Never dereference or publish a foreign entry, including a different method
    // in this exact image. No hop through a thunk or a fallback RVA.
    if(target!=base+ref.targetRva) return r;
    r.exact=true;
    r.step=Step::Range;
    if(!within(image,target,ref.length,rc::AddressClass::ImageCode)) return r;
    r.step=Step::Body;
    unsigned char body[maxLength]{},want[16]{};
    size_t size=0;
    if(!::compat16::length(ref.prefix, sizeof want, size) || size!=16 || !read(target,body,ref.length)) return r;
    r.complete=true;
    r.pin=::compat16::matches(ref.prefix, body, size);
    r.hash=cg::fnv1a64(body,ref.length);
    r.digest=r.hash==ref.fnv;
    r.step=!r.pin?Step::Prefix:!r.digest?Step::Digest:Step::Observed;
    return r;
}
static Report inspect(const lc::Binding& b,bool instrument) {
    return sample(b,instrument,state.report.image,state.base,Reader{},instrument?synthRow:insertRow);
}
static void emit(FILE* f,const Report& r) {
    const auto& ref=r.instrument?synthRow:insertRow;
    fputs("\"setfx_observation\":{\"version\":1,\"observation_only\":true,"
          "\"semantic_approval\":false,\"call_permitted\":false,\"method_called\":false,"
          "\"menu_eligibility_proven\":false,\"history_ownership_proven\":false,"
          "\"base_review_pending\":true,\"reference\":",f);
    js(f,ref.id);
    fprintf(f,",\"two_pass_status_match\":true,\"method_slot\":%u,\"vtable_rva\":",ref.slot);
    if(r.table) fprintf(f,"\"0x%x\"",ref.tableRva); else fputs("null",f);
    fputs(",\"rtti\":",f);js(f,r.typed?ref.cls:nullptr);
    fputs(",\"this_offset\":",f);
    if(r.typed) fprintf(f,"%u",ref.offset); else fputs("null",f);
    fputs(",\"target_rva\":",f);
    if(r.exact) fprintf(f,"\"0x%x\"",ref.targetRva); else fputs("null",f);
    fprintf(f,",\"body_bytes\":%u,\"prefix_matches\":%s,\"body_matches\":%s,\"observed_fnv1a64\":",
            r.complete?ref.length:0u,r.complete?jb(r.pin):"null",r.complete?jb(r.digest):"null");
    if(r.complete) fprintf(f,"\"%016llx\"",static_cast<unsigned long long>(r.hash)); else fputs("null",f);
    fprintf(f,",\"profile_match\":%s,\"reason\":",jb(r.step==Step::Observed));js(f,detail(r.step));
    fputs("},",f);
}
} // namespace slot_evidence
