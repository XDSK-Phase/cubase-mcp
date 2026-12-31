// The pre section of a channel. Included inside mw, before resolve(). Memory reads only.
// preGain, phaseInvert and the two cut switches are members of the channel's VstCtrlInputFilter; the two cut frequencies are found
// as the host finds them: dictionary name -> id, tag 0x1069 + id, the unit nodes below the filter. Every walk must also return the
// four members the host stored itself, or it is refused: a wrong walk cannot reach a value.
static bool stripId(uintptr_t filter, const char* key, int32_t& id, const char*& why) {
    const uintptr_t d = filter + is::kDict; uintptr_t vt = 0, node = 0; uint32_t count = 0; const size_t n = strlen(key);
    why = "input_strip_dictionary_differs_from_profile";
    if (!rdv(d, vt) || vt != state.base + is::kDictVt || !rdv(d + is::kDictCount, count) || count > 64 || !rdv(d + is::kDictHead, node)) return false;
    for (uint32_t i = 0; node && i < count; ++i) {
        uintptr_t text = 0; uint32_t head = 0; char buf[32];
        if (!objectAddressOk(node) || !rdv(node + is::kDictString, vt) || vt != state.base + is::kStringVt || !rdv(node + is::kDictString + 8, text) ||
            !rdv(node + is::kDictString + 0x10, head) || (head & 0x40000000u)) return false;
        if ((head & 0x3fffffffu) == n && n < sizeof(buf) && rd(text, buf, n) && !memcmp(buf, key, n)) return rdv(node + is::kDictId, id);
        if (!rdv(node, node)) return false;
    }
    why = "input_strip_key_not_in_the_filter_dictionary"; return false;
}
static uintptr_t stripInNode(uintptr_t u, uint32_t tag, bool& bad) {   // the node's own hash lookup; 0 with bad unset: not here
    uintptr_t items = 0, itemsEnd = 0, head = 0, buckets = 0, bucketsEnd = 0, first = 0, at = 0, p = 0; uint64_t mask = 0; uint32_t count = 0;
    bad = true;
    if (!rdv(u + is::kUnitItems, items) || !rdv(u + is::kUnitItemsEnd, itemsEnd) || !rdv(u + is::kUnitCount, count) || !rdv(u + is::kUnitListHead, head) ||
        !rdv(u + is::kUnitBuckets, buckets) || !rdv(u + is::kUnitBucketsEnd, bucketsEnd) || !rdv(u + is::kUnitMask, mask) ||
        itemsEnd < items || count > 4096 || count > (itemsEnd - items) / 8 || bucketsEnd < buckets) return 0;
    if (!count) { bad = false; return 0; }
    wc::Fnv h; h.bytes(&tag, sizeof(tag));
    const uint64_t off = (h.h & mask) * 16;
    if (mask > 0xffffff || off + 16 > bucketsEnd - buckets || !rdv(buckets + off, first) || !rdv(buckets + off + 8, at)) return 0;
    if (at == head) { bad = false; return 0; }
    for (unsigned i = 0; i < 4096; ++i) {
        uint32_t got = 0, index = 0;
        if (!at || !rdv(at + 0x10, got)) return 0;
        if (got == tag) {
            if (!rdv(at + 0x14, index) || index >= count || !rdv(items + 8ull * index, p) || !p) return 0;
            bad = false; return p;
        }
        if (at == first) { bad = false; return 0; }
        if (!rdv(at + 8, at)) return 0;
    }
    return 0;
}
static uintptr_t stripUnder(uintptr_t x, uint32_t tag, unsigned depth, uintptr_t& unit, bool& bad) {
    const mx::MixKids k = mx::kids(x);
    if (!k.ok || depth > 8) { bad = true; return 0; }
    for (unsigned i = 0; i < k.count; ++i) {
        const uintptr_t u = mx::childAt(k, i); uintptr_t vt = 0;
        if (!u || !rdv(u, vt) || vt != state.base + is::kUnitNodeVt0) continue;
        uintptr_t p = stripInNode(u, tag, bad);
        if (bad) return 0;
        if (p) { unit = u; return p; }
        p = stripUnder(u, tag, depth + 1, unit, bad);
        if (p || bad) return p;
    }
    return 0;
}
static uintptr_t stripWalk(uintptr_t filter, const char* key, uint32_t& tag, const char*& why) {
    int32_t id = 0; uintptr_t unit = 0, owner = 0; bool bad = false;
    if (!stripId(filter, key, id, why)) return 0;
    tag = is::kFirstTag + static_cast<uint32_t>(id);
    const uintptr_t p = stripUnder(filter, tag, 0, unit, bad);
    why = bad ? "input_strip_unit_nodes_differ_from_profile" : "input_strip_value_not_found_in_the_unit_nodes";
    if (!p || bad) return 0;
    if (!rdv(unit + is::kUnitOwner, owner) || owner != filter) { why = "input_strip_value_owner_is_not_the_input_filter"; return 0; }
    return p;
}
static bool resolveStrip(const is::Strip& s, Target& t) {
    uintptr_t filter = 0, vt = 0;
    t.unavailable = true;
    t.resolver = "one live read: [channel+0x1668] is a VstCtrlInputFilter whose +0xae0 / +0xae8 / +0xaf8 / +0xb00 are VstParamValues";
    if (!rdv(t.channel + mf::kInputFilter, filter) || !filter) { t.why = "no_input_strip_on_this_channel"; t.resolver = nullptr; return false; }
    if (!objectAddressOk(filter) || !rdv(filter, vt) || vt != state.base + mf::kInputFilterVt0) { t.why = "input_filter_class_differs_from_profile"; return false; }
    uintptr_t p = 0; uint32_t tag = 0, want = 0;
    if (s.field.offset) {
        if (!rdv(filter + s.field.offset, p) || !p || !objectAddressOk(p)) { t.why = "input_strip_value_unbound"; return false; }
    } else {
        for (const auto& known : is::kStrip) if (known.field.offset) {
            uintptr_t member = 0;
            const uintptr_t found = stripWalk(filter, known.field.key, tag, t.why);
            if (!found) return false;
            if (!rdv(filter + known.field.offset, member) || member != found) { t.why = "input_strip_walk_does_not_return_the_hosts_own_members"; return false; }
        }
        p = stripWalk(filter, s.field.key, want, t.why);
        if (!p) return false;
    }
    const mp::ValueClass& pc = mp::kValueClasses[mp::kClassParam];
    if (!exactClass(p, pc)) { t.why = "input_strip_value_class_differs_from_profile"; return false; }
    if (!rdv(p + mf::kTag, tag) || tag < is::kFirstTag) { t.why = "input_strip_value_tag_out_of_range"; return false; }
    if (s.tagMember && !rdv(filter + s.tagMember, want)) { t.why = "input_strip_value_unreadable"; return false; }
    if ((s.tagMember || !s.field.offset) && want != tag) { t.why = "input_strip_value_tag_differs_from_the_filter_record"; return false; }
    uintptr_t owner = 0; float lo = 0, hi = 0;
    if (!rdv(p + mf::kOwner, owner) || owner != filter) { t.why = "input_strip_value_owner_is_not_the_input_filter"; return false; }
    if (!rdv(p + mf::kVolMin, lo) || !rdv(p + mf::kVolMax, hi) || !(hi > lo)) { t.why = "input_strip_value_range_invalid"; return false; }
    t.holder = t.valueOwner = filter; t.member = t.value = p; t.mc = t.vc = &pc; t.tag = tag; t.unavailable = false; t.why = t.resolver = nullptr;
    return true;
}
