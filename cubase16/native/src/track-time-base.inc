#pragma once
// Build 55 (Round 22 item 2): the TRACK TIME BASE (musical / linear) of a Part, read from the container that owns it.
// Static evidence (Cubase15.exe 15.0.30, read only):
//   * the event containers MListNode (vt 0x61d79a0), MPartNode (0x61d82b0) and MAudioPart (0x5fa2058) share slot 0xa0 =
//     0x31b9440, the serializer that writes "Name" from [this+0x18] and "Domain" from [this+0x38] (0x318dbe0: `lea
//     rcx,[rbx+0x38]` + `lea r8,"Domain"`), then the container's "Events" list. The TTimeDomain writer 0x3434430 writes
//     "Type" from the first int of the domain (`movsxd rbp,[r14]` at 0x3434474).
//   * the host's domain converter 0x34349b0 treats Type 0 as a domain carrying a tempo-map converter (conversion between
//     two Type-0 domains goes through the map's tick->seconds / seconds->tick slots 0x30 / 0x28, the same slots the
//     bridge's verified tempo mapper uses) -> Type 0 = MUSICAL (ticks); Type 1 = LINEAR (inferred: the other domain the
//     Toggle-Time-Base command switches to; not measured live). Any other value is reported raw.
//   * a Part's owner container = MEditContext::owner (vt 0x61d4d78 slot 0xd0 = 0x1b72c50 `mov rax,[rcx+0x30]; ret`) of the
//     context the Part's time is read through (MidiCensusFind::parentContext) -- the track's list node.
// Primary owner path is read-only. The adjusted edit interface follows
// the existing pinned QI in probeMidiTimeContext, never a guessed offset.
namespace track_time_base {
constexpr uintptr_t kEditContextVt = 0x61d4d78, kOwnerGetter = 0x1b72c50, kContainerSerializer = 0x31b9440;
constexpr uintptr_t kContainers[] = {0x61d79a0, 0x61d82b0, 0x5fa2058};
struct Pin { uintptr_t rva; const unsigned char (&bytes)[14]; size_t n; };
static const Pin kPins[] = {
    {0x1b72c50, ::compat_pins::tokens.k1327, 5},                                                    // owner getter
    {0x318dc16, ::compat_pins::tokens.k1328, 14}, // Domain at +0x38
    {0x31b9452, ::compat_pins::tokens.k1329, 8},                                  // serializer -> 0x318dbe0
    {0x3434474, ::compat_pins::tokens.k1330, 10},                     // Type = first int
};
struct Result { bool ok = false; const char* error = "not_read"; int type = -1; uintptr_t container = 0, containerVt = 0; bool parentDescriptor = false; };
static const char* name(int type) { return type == 0 ? "musical" : type == 1 ? "linear" : nullptr; }
static bool pins(uintptr_t image) {
    for (const auto& p : kPins) {
        unsigned char got[14]{};
        if (p.n > sizeof got || !nativeWindowContextRead(image + p.rva, got, p.n) ||  compat_pins::compare(got, p.bytes, p.n)) return false;
    }
    return true;
}
static Result ofContainer(uintptr_t image, uintptr_t container) {
    Result r; r.container = container; uintptr_t vt = 0, slot = 0;
    if (!container || !nativeWindowContextRead(container, &vt, 8)) { r.error = "owner_container_unreadable"; return r; }
    bool known = false; for (uintptr_t v : kContainers) known = known || vt == image + v;
    r.containerVt = vt ? vt - image : 0;
    if (!known) { r.error = "owner_container_class_not_in_static_map"; return r; }
    if (!nativeWindowContextRead(vt + 0xa0, &slot, 8) || slot != image + kContainerSerializer) { r.error = "owner_container_serializer_slot_mismatch"; return r; }
    int32_t type = -1;
    if (!nativeWindowContextRead(container + 0x38, &type, 4)) { r.error = "domain_type_unreadable"; return r; }
    r.ok = true; r.error = nullptr; r.type = type; return r;
}
static Result ofContext(BridgeUnknown* context) {
    Result r; const uintptr_t image = (uintptr_t)GetModuleHandleW(nullptr);
    if (!context) { r.error = "part_context_unavailable"; return r; }
    if (!pins(image)) { r.error = "time_base_pin_mismatch"; return r; }
    uintptr_t vt = 0, getter = 0, owner = 0;
    if (!nativeWindowContextRead((uintptr_t)context, &vt, 8)) { r.error="edit_context_unreadable"; return r; }
    if (vt!=image+kEditContextVt) {
      // find.parentContext is usually the adjusted interface. Its retained
      // primary gives the owner and the independent native parent descriptor.
      const auto probe=probeMidiTimeContext(context,(const unsigned char*)image);
      if (probe.error || !probe.owner_read) { r.error="edit_context_profile_mismatch"; return r; }
      r=ofContainer(image,probe.owner_id);
      const auto& s=probe.time_snapshot;
      const auto& d=s.legacy.descriptor58; const auto& o=s.origin.descriptor88;
      const bool musical=d.kind==0 && d.kind==o.kind && d.payload8==o.payload8 &&
        d.payload16==o.payload16 && s.descriptor58Payload8.observed;
      if (s.legacy.available && s.origin.observed && s.originLayoutPinned && s.origin.coordinate==0 &&
          (musical || midi_part_tick::linearSecondsProfile(s))) {
        if (r.ok && r.type!=(int)d.kind) { r.ok=false; r.error="parent_time_base_conflict"; return r; }
        if (!r.ok) { r.parentDescriptor=true; r.type=(int)d.kind; r.ok=true; r.error=nullptr; }
      }
      return r;
    }
    if (!nativeWindowContextRead(vt + 0xd0, &getter, 8) || getter != image + kOwnerGetter) { r.error = "edit_context_profile_mismatch"; return r; }
    if (!nativeWindowContextRead((uintptr_t)context + 0x30, &owner, 8)) { r.error = "context_owner_unreadable"; return r; }
    return ofContainer(image, owner);
}
static void emit(FILE* f, const Result& r) {
    if (!r.ok) { fputs("{\"value\":null,\"error\":", f); jsonString(f, r.error); fputc('}', f); return; }
    const char* n = name(r.type);
    fputs("{\"value\":", f); if (n) fprintf(f, "\"%s\"", n); else fputs("null", f);
    if (r.parentDescriptor) {
      fprintf(f,",\"domain_type\":%d,\"source\":\"pinned_parent_edit_context_descriptor\"}",r.type); return;
    }
    fprintf(f, ",\"domain_type\":%d,\"container_vtable_rva\":\"%llx\",\"source\":\"owner container Domain.Type (+0x38); 0=musical, 1=linear\"}",
            r.type, (unsigned long long)r.containerVt);
}
}  // namespace track_time_base
