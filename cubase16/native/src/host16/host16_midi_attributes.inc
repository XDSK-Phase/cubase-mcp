#pragma once
// A read of all FIntIDAttribute entries, including any strum keys. This is
// independent of the public strum/lyric feature switches. An opaque attribute
// blocks an edit token rather than being silently omitted from verification.
// Unknown Note Expression subtrees are NOT interpreted as attribute lists.
template <class Mem>
static const char* hashAttributes(const Mem& m, uintptr_t list, uint64_t& value) {
    value = 0;
    if (!list) return nullptr;
    if (!mf::vtIsExact(m, list, mf::kOrderedArrayVt)) return "attribute_list_not_a_CmOrderedArray";
    int32_t count = -1;
    uintptr_t items = 0;
    if (!m.rd(list + mf::kArrCount, &count, sizeof(count)) || count < 0 || static_cast<uint32_t>(count) > mf::kMaxAttrs)
        return "attribute_list_count_unqualified";
    if (count && (!m.rd(list + mf::kArrItems, &items, sizeof(items)) || !items ||
        items > UINTPTR_MAX - sizeof(uintptr_t) * static_cast<size_t>(count))) return "attribute_list_items_unreadable";
    if (!count) return nullptr;   // = no list
    mc::Fnv h; h.add(count);
    for (int32_t i = 0; i < count; ++i) {
        uintptr_t item = 0; uint32_t key = 0; uint16_t flags = 0; uint64_t payload = 0;
        if (!m.rd(items + sizeof(uintptr_t) * static_cast<size_t>(i), &item, sizeof(item)) ||
            !mf::vtIsExact(m, item, mf::kIntIdAttrVt)) return "attribute_item_not_a_FIntIDAttribute";
        if (!m.rd(item + mf::kAttrId, &key, sizeof(key)) || !m.rd(item + mf::kAttrFlags, &flags, sizeof(flags)) ||
            !m.rd(item + mf::kAttrValue, &payload, sizeof(payload))) return "attribute_item_unreadable";
        h.add(key); h.add(flags); h.add(payload);
    }
    value = h.h;
    return nullptr;
}
static bool attrChecked = false;
static const char* attrPinsWhy = nullptr;
static const char* captureAttributes(uintptr_t list, uint64_t& hash) {
    if (!list) { hash = 0; return nullptr; }
    FeatMem m; m.base = state.base;
    if (!attrChecked) { attrPinsWhy = mf::pinsOk(m); attrChecked = true; }
    if (attrPinsWhy) return attrPinsWhy;
    return hashAttributes(m, list, hash);
}
static bool attributesUnchanged(const MRow& r) {
    uintptr_t list = 0; uint64_t hash = 0;
    if (!rdv(r.at + mf::kEvAttrList, list) || list != r.attrOwner) return false;
    const char* why = captureAttributes(list, hash);
    if (r.attrWhy) return why && !strcmp(why, r.attrWhy);
    return !why && hash == r.attrHash;
}
