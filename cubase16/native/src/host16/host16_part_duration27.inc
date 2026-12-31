#pragma once
// Shared, inside wr after host16_project.inc. No target is added or invoked.
// The D156 Part duration converter and the P9 import both use this entry.
// Its 5-byte whole-body match says nothing about a change after the jump.
// Require the existing body pin at its *exact* destination as well. The
// historical body-pin key is not the direction of this entry's operation.
namespace duration27 {
namespace fx=host16::fixed;
constexpr bool eq(const char* a,const char* b) {
    if(!a || !b)return false;
    while(*a && *a==*b){++a;++b;}
    return *a==*b;
}
template<class Row, size_t N> constexpr const Row* only(const Row (&items)[N],const char* key) {
    const Row* found=nullptr;
    for(const auto& item:items)if(eq(item.id,key)) {
        if(found)return nullptr;
        found=&item;
    }
    return found;
}
static constexpr const auto* entry=only(host16::audio_import_profile::kFixed,"i.time.lenFromSeconds");
static constexpr const auto* body=only(host16::audio_scope_profile::kChecks,"e.time.lenToSeconds");
constexpr bool linked(const fx::FixedTarget& x,const host16::calls::BodyPin& target) {
    // R20 E-audio rows time.lenFromSeconds and time.lenToSeconds.
    // Only the entry remains callable. The second row is immutable evidence
    // for this entry via the common fixed-function floor. Never resolve it.
    const fx::FixedTarget proof{target.id,target.rva,target.pinHex,target.length,target.bodyFnv,
        0x3188a80,994,9,9,9,3,true,fx::Evidence::StaticMatch15,nullptr,false,"body_pin_only",11};
    return fx::meetsBar(x) && x.callable && !x.blocker && x.evidence==fx::Evidence::StaticMatch15 &&
           x.rung==11 && x.closureFunctions==4 && !x.redReach16 && !x.redReach15 &&
           x.similarityPermille==1000 && !x.calls15 && !x.calls16 && !x.callsAligned &&
           eq(x.id,"i.time.lenFromSeconds") && x.rva15==0x3187c10 && x.rva==0x2728660 &&
           x.bodyLength==5 && x.bodyFnv==0x1aeb1c7ccc2cc2a5ull && eq(x.prologueHex,"05:052bdd71734ef0b8458d7dd29bb71d1cfe9818929073a37c17efe05aed8d482c") &&
           x.rva15+5+0xe6b==proof.rva15 && x.rva+5+0x27b==target.rva &&
           eq(target.id,"e.time.lenToSeconds") && target.rva==0x27288e0 && target.length==288 &&
           target.bodyFnv==0x0d6c0fd441c32486ull && eq(target.pinHex,"10:ea49fb7e47a479acc892c2044b4566a822d7f34d7e07f75d627d35978155681b") &&
           !proof.callable && fx::meetsBar(proof);
}
static_assert(entry && body && linked(*entry,*body),"duration entry and implementation require a paired review");
// Called from the same protected read section as pr::fixedCheck.
// Verify both ends of the implementation window and the existing entire pin.
// Do not issue a host call, allocate an object, or change any profile flags.
static cg::BodyResult check() {
    auto r=pr::fixedCheck(entry,"duration_entry_missing");
    if(!r.ok)return r;
    if(rc::imageClass(state.report.image,state.base+body->rva+body->length-1)!=rc::AddressClass::ImageCode) {
        r.ok=false;r.bodyOk=false;r.pinOk=false;r.why="duration_body_outside_image_code";return r;
    }
    return pr::bodyCheck(body,"duration_implementation_missing");
}
} // namespace duration27
