// P221-1. Included in life16 (trial only). Verify the one sealed R20-I entry
// without enrolling it in any callable table or raising the common body limit.
namespace proof221 {
constexpr calls::CallTarget notifyEntry{
    "a.ctrl.notify", calls::Role::Internal, ".?AVPArrangeController@Steinberg@@", 0, 0x42ddfd8, 22,
    0x1d1e0c0, "10:ad8271c9679f975dd818aabb897e36600fca5f2ff4bd004a22f3ccd0ff8763ce", 0x1d1e0c0, 8189, 0x8eec09b66d3c327bull,
    host16::Confidence::High, false, "observation_only", 0x28e9cd0, "R20-I"};
static_assert(notifyEntry.bodyLength==8189 && notifyEntry.bodyRva==notifyEntry.targetRva &&
              notifyEntry.vtableRva==lc::controllerType.rva && lc::controllerType.adjustment==0 &&
              !notifyEntry.callable && cg::kMaxBody==2048,"dedicated R20-I verifier only");

template<class Read> static cg::GateResult notifyProof(uintptr_t controller,Read read) {
    constexpr auto& t=notifyEntry;
    cg::GateResult g;
    g.entry=&t;
    g.barOk=t.confidence==host16::Confidence::High;
    const auto& m=state.report.image;
    const auto base=state.base;
    auto& o=g.seen;
    o.object=controller;
    if (!base || !controller || !read(controller,&o.vtable,sizeof(o.vtable))) {
        g.why="object_unreadable"; return g;
    }
    o.vtableRead=true;
    g.vtableOk=o.vtable==base+t.vtableRva && rc::imageClass(m,o.vtable)==rc::AddressClass::ImageReadOnly;
    if (!g.vtableOk) { g.why="callee_vtable_differs_from_table"; return g; }
    const auto v=rc::rttiOfVtable(m,o.vtable,read);
    o.rttiOk=v.ok; o.rttiWhy=v.why; o.rttiOffset=v.thisOffset;
    if (v.ok) memcpy(o.rtti,v.name,sizeof(o.rtti));
    g.classOk=v.ok && !strcmp(o.rtti,t.rttiClass) && o.rttiOffset==t.thisOffset;
    if (!g.classOk) { g.why=v.ok?"callee_object_class_mismatch":"callee_object_class_unreadable"; return g; }
    o.targetRead=read(o.vtable+sizeof(uintptr_t)*t.slot,&o.target,sizeof(o.target));
    g.slotOk=o.targetRead && o.target==base+t.targetRva &&
        rc::imageClass(m,o.target)==rc::AddressClass::ImageCode &&
        rc::imageClass(m,o.target+t.bodyLength-1)==rc::AddressClass::ImageCode;
    if (!g.slotOk) { g.why="callee_slot_target_differs_from_table"; return g; }
    unsigned char want[16]={}; size_t length=0;
    if (!::compat16::length(t.pinHex, sizeof(want), length) || length!=sizeof(o.first)) {
        g.why="notification_profile_pin_invalid"; return g;
    }
    // Same read for the pin and digest. No partial read, alternate function or variable length.
    static unsigned char bytes[t.bodyLength];
    if (!read(o.target,bytes,sizeof(bytes))) { g.why="notification_full_body_unreadable"; return g; }
    memcpy(o.first,bytes,sizeof(o.first));
    o.firstLength=sizeof(o.first); o.firstRead=true;
    g.pinOk=::compat16::matches(t.pinHex, o.first, length);
    if (!g.pinOk) { g.why="callee_target_pin_mismatch"; return g; }
    g.bodyOk=cg::fnv1a64(bytes,sizeof(bytes))==t.bodyFnv;
    if (!g.bodyOk) { g.why="callee_body_digest_mismatch"; return g; }
    if (!g.barOk) { g.why=t.blocker; return g; }
    g.ok=true; g.why=nullptr;
    return g;
}
} // proof221
