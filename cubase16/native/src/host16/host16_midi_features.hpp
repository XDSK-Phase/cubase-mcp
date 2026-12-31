#pragma once
// R19-N3 (2026-12-22): Cubase 16 MIDI-editor features (new in 16.0.5.174, evidence handoff/notes/R19-N3-midi-features.md):
// memory-only READS of lyric events and of per-note strum offsets, and the WRITE rows (strum / lyric text) with the gate
// state each one has. Built and offline-tested; NOT host-verified.
//
// FLAGS (compile-time or live record; an ordinary read recognises pinned lyric headers separately):
//   HOST16_R19_LYRIC_READ  read_midi_parts serves lyric text on explicit request for MScoreEvent type 0x3e;
//                          by them; with `lyrics=1` they are returned in the trailing `lyrics` member (never in `rows`).
//   HOST16_R19_STRUM_READ  read_midi_parts `strum=1`: per-note strum offsets ('STSt' / 'STLe' attributes) in the trailing
//                          `strum_offsets` member.
//   R19-I: lyrics=audit / strum=audit serve the same reads on any build, marked as unconfirmed (the live window compares them).
//   Off: lyrics=1 is not a served capability. An exact lyric header is still counted and does not grant write scope.
//
// Every read here is a plain memory read (the caller's guarded H16_READ inside H16_GUARD): ZERO host calls. Each field is
// the one the pinned host getter reads (kCodePins / kSlotPins below, checked in the LIVE image before the first read);
// every object is identified by its exact vtable; counts and string lengths are bounded; each value is read twice.
// The WRITE rows are data only (kWriteRows): none is callable on this build; each names its blocker and the single
// observation that settles it.
#include <stdint.h>
#include <string.h>

#ifndef HOST16_R19_LYRIC_READ
#define HOST16_R19_LYRIC_READ 0
#endif
#ifndef HOST16_R19_STRUM_READ
#define HOST16_R19_STRUM_READ 0
#endif

#include "host16_live_records.hpp"
#include "host16_fixed_profile.hpp"

namespace host16 { namespace midifeat {

constexpr bool kLyricRead = HOST16_R19_LYRIC_READ != 0 || host16_live::lyric_read;   // R19-I: or a recorded live observation
constexpr bool kStrumRead = HOST16_R19_STRUM_READ != 0 || host16_live::strum_read;

// ── classes (16 exe FILE RTTI; vtable RVAs) ──
constexpr uintptr_t kScoreEventVt0 = 0x43441a8, kScoreEventVt32 = 0x4344580, kScoreEventVt64 = 0x4344690;   // .?AVMScoreEvent@Steinberg@@
static const char kScoreEventClass[] = ".?AVMScoreEvent@Steinberg@@";
constexpr uintptr_t kLyricAttribVt = 0x43401c8;      // .?AVScLyricAttrib@NG@Scores@Steinberg@@ (size 0xb8)
constexpr uintptr_t kOrderedArrayVt = 0x4825328;     // .?AVCmOrderedArray@Steinberg@@ (the event attribute list)
constexpr uintptr_t kArrayVt = 0x4825ab8;            // .?AVCmArray@Steinberg@@ (the score-attribute container)
constexpr uintptr_t kIntIdAttrVt = 0x41b5c08;        // .?AVFIntIDAttribute@Steinberg@@
// ── layout (each offset is the operand of a pinned getter instruction, kCodePins) ──
constexpr uint32_t kEvAttrList = 0x28;               // MEvent +0x28 -> CmOrderedArray* (lookup 0x166d130: [rcx]; rcx = event+0x28)
constexpr uint32_t kScoreStart = 0x98, kScoreType = 0xa8, kEvFlagsWord = 0x30;   // MScoreEvent slot 27 / type getter / slot 43
constexpr uint8_t kLyricType = 0x3e;                 // score type of a lyric (getter 0x26cfac0 compares 0x3e)
constexpr uint32_t kArrCount = 0x1c, kArrItems = 0x20;   // CmOrderedArray / CmArray: count, item pointer vector
constexpr uint32_t kAttrValue = 0x10, kAttrFlags = 0x18, kAttrId = 0x20;   // FIntIDAttribute
constexpr uint16_t kAttrIsDouble = 0x4, kAttrIsObject = 0x2;                // value flags (0x3a9b880 / 0x166dc49)
constexpr uint32_t kIdScAr = 0x53634172;             // 'ScAr' (immediate at 0x1ef6a51)
constexpr uint32_t kIdSTSt = 0x74535453, kIdSTLe = 0x654c5453;   // 'STSt' / 'STLe' dwords at .data 0x550b17c / 0x550b180
constexpr uint32_t kLyrText = 0x48, kLyrType = 0x68, kLyrDuration = 0x78, kLyricAttribSize = 0xb8;
constexpr uint32_t kStrSize = 0x10, kStrRes = 0x18, kStrInline = 7;          // MSVC std::u16string: buf(16) / size / capacity
static_assert(kLyrText + 0x20 <= kLyrType && kLyrDuration + 4 <= kLyricAttribSize, "lyric fields inside ScLyricAttrib");
// ── bounds ──
constexpr uint32_t kMaxAttrs = 64, kMaxScoreAttribs = 32, kMaxLyricChars = 256;

// ── pins (re-derived from the exe FILE by tools/gen_r19_pins.py; tests/r19_section.py compares) ──
struct CodePin { const char* what; uintptr_t rva; const char* hex; };
static const CodePin kCodePins[] = {
    {"score.start_slot27", 0x1f160b0, "09:30d76f62d5436242ac119d294bd9d0aa5a334238772b4b48f1fc3043e4aa855d"},
    {"event.mute_slot43", 0x2740cb0, "08:ea4cd1eb0f71bf1ac779231b8f500df84d614bf38d4a8c4669625f46c4c0bf91"},
    {"score.type_getter", 0x1f160c0, "08:a9f0563f42baf50c958ba38fba122a380c2bd13e0e26cd58711a7fb421b2f4e0"},
    {"score.attr_id_ScAr", 0x1ef6a51, "05:ea6cfbee13413387de4431a6f95661e24edceef54a217a6e7fdfc5f576a47a21"},
    {"attr.value_object_flag2", 0x166dc49, "12:6a7c0d3804567ed083a621d24d2477139d808e1cb5088bb86ad8603d880ec296"},
    {"attr.id_compare_slot14", 0x166f2f0, "0a:9d7ae953068e1db5b4e2275ab79d7ad4d1949d6ad9b23678b5d56bd65e7a524b"},
    {"attr.double_getter", 0x3a9b880, "14:488a7459ecb081c35360d1a5f81125fc7da4e987b881a5cdd82ed441b5a577bc"},
    {"ordered.count_1c", 0x3a8a95b, "04:d7e7b70b6b25e4f25d6a035762d297c90b207f130e6f52c1cfb92dbb427291e2"},
    {"ordered.items_20", 0x3a8a980, "04:be3700b0b3d05174eabace0fb9547c3f83f36e4a4270af448d7b24b23e881069"},
    {"array.iter_next", 0x3a90240, "1e:9b65355699140eec9d8c35f36dfce8abd35cf48e8f941cb2d5fbac7b3df1627d"},
    {"lyric.text_48", 0x26cfb48, "04:aa9ae2fa8b6e6b153af24162ca8347441a1eb1ae209fe435e802201d340d83a8"},
    {"lyric.type_68", 0x26cf618, "03:c70c6fc8b407df34dfd2feb536555419ca8bf52e085a1edb0f9eb45ae3bad6e9"},
    {"lyric.duration_78", 0x26ced14, "03:2ea0a17e447e904c6ea2ad3ae7515fc0aaa9b853a04a1e3ac87867b31e22816b"},
    {"lyric.attrib_type_slot25", 0x1ef1d60, "06:531a09bd6cab97032662fb6712b0b7c21822c567bf8a1c007a494b48f6d17026"},
    {"strum.ids_STSt_STLe", 0x550b17c, "08:e72c318ad72442b3e09f37bd93405b4534d378d58b1829cb824d98fbc474b554"},
};
struct SlotPin { uintptr_t vt; unsigned slot; uintptr_t target; };
static const SlotPin kSlotPins[] = {
    {kScoreEventVt0, 27, 0x1f160b0}, {kScoreEventVt0, 43, 0x2740cb0}, {kLyricAttribVt, 25, 0x1ef1d60},
    {kOrderedArrayVt, 34, 0x3a8aa50}, {kIntIdAttrVt, 14, 0x166f2f0}, {0x4825c08, 2, 0x3a90240},
};

// Mem: rd(addr, out, n) -> bool (guarded read); obj(addr) -> bool (8-aligned committed private RW: a heap object);
//      base (image base). vt(addr, rva) is rd of the qword at addr == base + rva.
template <class Mem> inline bool vtIsExact(const Mem& m, uintptr_t a, uintptr_t rva) {
    uintptr_t v = 0; return m.obj(a) && m.rd(a, &v, 8) && v == m.base + rva;
}
inline int nib(char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1; }
// pins: every code pin's bytes and every slot target in the live image (codeRead reads image code / data)
template <class Mem> inline const char* pinsOk(const Mem& m) {
    for (const auto& p : kCodePins) {
        unsigned char want[48] = {}, have[48] = {}; size_t n = 0;
        if (!::compat16::length(p.hex, sizeof(want), n)) return "r19_pin_row_malformed";
        if (!n || !m.image(m.base + p.rva, have, n) || !::compat16::matches(p.hex, have, n)) return "r19_feature_pin_bytes_differ";
    }
    for (const auto& s : kSlotPins) {
        uintptr_t t = 0;
        if (!m.image(m.base + s.vt + 8ull * s.slot, &t, 8) || t != m.base + s.target) return "r19_feature_slot_target_differs";
    }
    return nullptr;
}

// ── attribute list walk (the host's FAttributeList lookup, done as reads: CmOrderedArray of FIntIDAttribute) ──
struct Attr { bool found = false; uint16_t flags = 0; uint64_t value = 0; };
template <class Mem> inline const char* findAttr(const Mem& m, uintptr_t event, uint32_t id, Attr& out) {
    out = Attr{};
    uintptr_t list = 0, list2 = 0;
    if (!m.rd(event + kEvAttrList, &list, 8) || !m.rd(event + kEvAttrList, &list2, 8) || list != list2) return "attribute_list_link_unreadable";
    if (!list) return nullptr;                                            // no attributes: none found
    if (!vtIsExact(m, list, kOrderedArrayVt)) return "attribute_list_not_a_CmOrderedArray";
    int32_t count = -1, count2 = -2; uintptr_t items = 0;
    if (!m.rd(list + kArrCount, &count, 4) || !m.rd(list + kArrCount, &count2, 4) || count != count2 || count < 0) return "attribute_list_count_unreadable";
    if (static_cast<uint32_t>(count) > kMaxAttrs) return "attribute_list_longer_than_bound";
    if (count && (!m.rd(list + kArrItems, &items, 8) || !items)) return "attribute_list_items_unreadable";
    for (int32_t i = 0; i < count; ++i) {
        uintptr_t it = 0; uint32_t aid = 0;
        if (!m.rd(items + 8ull * static_cast<unsigned>(i), &it, 8)) return "attribute_list_items_unreadable";
        if (!vtIsExact(m, it, kIntIdAttrVt)) return "attribute_item_not_a_FIntIDAttribute";
        if (!m.rd(it + kAttrId, &aid, 4)) return "attribute_item_unreadable";
        if (aid != id) continue;
        uint16_t fl = 0, fl2 = 1; uint64_t v = 0, v2 = 1;
        if (!m.rd(it + kAttrFlags, &fl, 2) || !m.rd(it + kAttrValue, &v, 8) || !m.rd(it + kAttrFlags, &fl2, 2) || !m.rd(it + kAttrValue, &v2, 8) || fl != fl2 || v != v2)
            return "attribute_changed_during_read";
        out.found = true; out.flags = fl; out.value = v;
        return nullptr;
    }
    return nullptr;
}

// ── strum offsets of one MMidiNote (the getters 0x2248300 / 0x2247f30: unstrummed start = start - STSt, length - STLe) ──
struct Strum { bool any = false; double start = 0, length = 0; const char* why = nullptr; unsigned stored = 0; };
template <class Mem> inline Strum readStrum(const Mem& m, uintptr_t note) {
    Strum s; Attr a;
    const uint32_t ids[2] = {kIdSTSt, kIdSTLe}; double* dst[2] = {&s.start, &s.length};
    for (int k = 0; k < 2; ++k) {
        if (const char* why = findAttr(m, note, ids[k], a)) { s.why = why; return s; }
        if (!a.found) continue;
        if (!(a.flags & kAttrIsDouble)) { s.why = "strum_offset_not_a_stored_double"; return s; }   // the getter would convert (a call): refused
        double d = 0; memcpy(&d, &a.value, 8);
        if (!(d == d) || d > 1e12 || d < -1e12) { s.why = "strum_offset_not_finite"; return s; }
        *dst[k] = d; s.any = true; s.stored |= 1u << k;
    }
    return s;
}

// ── lyric event (MScoreEvent type 0x3e; text getter 0x26cfac0 -> 0x1ef6a40('ScAr') -> ScLyricAttrib +0x48) ──
template <class Mem> inline bool isScoreEvent(const Mem& m, uintptr_t a) {
    return vtIsExact(m, a, kScoreEventVt0) && vtIsExact(m, a + 32, kScoreEventVt32) && vtIsExact(m, a + 64, kScoreEventVt64);
}
template <class Mem> inline bool isLyricEvent(const Mem& m, uintptr_t a) {
    uint8_t t = 0, t2 = 1;
    return isScoreEvent(m, a) && m.rd(a + kScoreType, &t, 1) && m.rd(a + kScoreType, &t2, 1) && t == t2 && t == kLyricType;
}
// P302. The captured FF05 carrier was Scores::CmAttribCollection.
// Consume the existing CmArray reader only when a zero-adjustment, nonvirtual
// CmArray base is confirmed by its own exact type descriptor. Metadata only.
constexpr uintptr_t kScoreCollection302 = 0x4340928;
static const char kCollectionName302[] = ".?AVCmAttribCollection@Scores@Steinberg@@";
static const char kArrayName302[] = ".?AVCmArray@Steinberg@@";

template<class Mem> inline auto scoreCollection302(const Mem& m, uintptr_t vt, int)
    -> decltype(m.rtti302(vt,kCollectionName302),m.ro302(vt,nullptr,0),bool()) {
    if (vt != m.base + kScoreCollection302 || !m.rtti302(vt,kCollectionName302)) return false;
    const uintptr_t plain = m.base + kArrayVt;
    if (!m.rtti302(plain,kArrayName302)) return false;
    // Existing x64 COL, followed only inside the image's read-only data section.
    struct Locator { uint32_t sig, offset, cd, type, hierarchy, self; };
    auto locator = [&](uintptr_t table, Locator& row) {
        uintptr_t ptr = 0;
        return m.ro302(table - sizeof(ptr), &ptr, sizeof(ptr)) && ptr && !(ptr&3) &&
            m.ro302(ptr,&row,sizeof(row)) && row.sig == 1 && row.offset == 0 && row.cd == 0 &&
            row.type && row.hierarchy && row.self && m.base + row.self == ptr;
    };
    Locator actual{}, array{};
    if (!locator(vt,actual) || !locator(plain,array) || actual.type == array.type) return false;
    struct ClassHierarchy { uint32_t signature, flags, count, bases; } tree{};
    if (!m.ro302(m.base+actual.hierarchy,&tree,sizeof(tree)) || tree.signature ||
        tree.count < 2 || tree.count > 128 || !tree.bases) return false;
    for (unsigned i=0; i < tree.count; ++i) {
        uint32_t next = 0;
        if (!m.ro302(m.base+tree.bases+4ull*i,&next,sizeof(next)) || !next) return false;
        struct Base { uint32_t type, inner; int32_t member, virtualBase, disp; uint32_t flags; } item{};
        if (!m.ro302(m.base+next,&item,sizeof(item))) return false;
        if (!i && item.type!=actual.type) return false;
        if (i && item.type==array.type)
            return item.member==0 && item.virtualBase==-1 && !(item.flags & 0x12u);
    }
    return false;
}
template<class Mem> inline bool scoreCollection302(const Mem&, uintptr_t, long) { return false; }

struct Lyric {
    double local = 0; bool muted = false; uint32_t type = 0; uint32_t durationPpq = 0;
    char16_t text[kMaxLyricChars] = {}; uint32_t chars = 0; bool truncated = false; const char* why = nullptr;
    // P301. Transient identities are for two-pass comparison only. They are never
    // used to replay a read, looked up by caller-supplied address or serialised.
    struct Source301 {
        enum Kind : uint8_t { Header, Array, Ordered, Direct, Unknown, Collection } kind = Header;
        uint16_t flags = 0;
        uintptr_t object = 0, vt = 0, attribute = 0;
    } source301;
};
inline const char* lyricCarrier301(const Lyric& l) {
    switch (l.source301.kind) {
    case Lyric::Source301::Array: return "CmArray";
    case Lyric::Source301::Collection: return "CmAttribCollection";
    case Lyric::Source301::Ordered: return "CmOrderedArray";
    case Lyric::Source301::Direct: return "ScLyricAttrib";
    case Lyric::Source301::Unknown: return "unrecognized_ScAr";
    default: return "header_only";
    }
}
inline bool sameLyricCarrier301(const Lyric& a, const Lyric& b) {
    return a.source301.vt == b.source301.vt && a.source301.kind == b.source301.kind;
}
inline bool sameLyricSource301(const Lyric& a, const Lyric& b) {
    return sameLyricCarrier301(a,b) && a.source301.object == b.source301.object &&
        a.source301.flags == b.source301.flags && a.source301.attribute == b.source301.attribute &&
        ((!a.why && !b.why) || (a.why && b.why && !strcmp(a.why,b.why)));
}
// Only the production guarded reader can attest to the image section. Older
// standalone Mem fixtures lacking this predicate retain a hard unsupported read.
template<class Mem> inline auto carrierReadOnly301(const Mem& m, uintptr_t vt, int)
    -> decltype(m.vtable301(vt)) { return m.vtable301(vt); }
template<class Mem> inline bool carrierReadOnly301(const Mem&, uintptr_t, long) { return false; }
template <class Mem> inline const char* readLyricHeader(const Mem& m, uintptr_t a, Lyric& L) {
    L = Lyric{};
    double t1 = 0, t2 = 1; uint32_t fl = 0, fl2 = 1;
    if (!m.rd(a + kScoreStart, &t1, 8) || !m.rd(a + kScoreStart, &t2, 8) || !(t1 == t2)) return "lyric_tick_unreadable";
    if (!(t1 == t1) || t1 > 1e15 || t1 < -1e15) return "stored_tick_not_finite";
    if (!m.rd(a + kEvFlagsWord, &fl, 4) || !m.rd(a + kEvFlagsWord, &fl2, 4) || fl != fl2) return "event_changed_during_read";
    L.local = t1; L.muted = ((fl >> 1) & 1) != 0;
    return nullptr;
}
template <class Mem> inline const char* readLyric(const Mem& m, uintptr_t a, Lyric& L) {
    if (const char* why = readLyricHeader(m,a,L)) return why;
    Attr at;
    if (const char* why = findAttr(m, a, kIdScAr, at)) return why;
    if (!at.found) return "lyric_without_score_attributes";
    if (!(at.flags & kAttrIsObject)) return "score_attributes_behind_an_interface";   // flag 0x100 path = queryInterface (a call): refused
    const uintptr_t cont = static_cast<uintptr_t>(at.value);
    uintptr_t vt = 0, againVt = 0;
    if (!cont || (cont & 7) || !m.obj(cont) || !m.rd(cont,&vt,sizeof(vt)) || !vt || (vt & 7))
        return "score_attribute_container_unreadable";
    if (!m.rd(cont,&againVt,sizeof(againVt)) || againVt != vt)
        return "score_attribute_container_changed_during_read";
    auto& source = L.source301;
    source.object = cont; source.vt = vt; source.flags = at.flags;
    const bool collection302 = vt == m.base + kScoreCollection302 && scoreCollection302(m,vt,0);
    if (vt != m.base + kArrayVt && !collection302) {
        // No count, item, direct attribute, secondary interface or text reads
        // through this pointer. An exact registered tag is evidence, not a cast.
        if (!carrierReadOnly301(m,vt,0)) return "score_attribute_container_not_a_CmArray";
        source.kind = vt == m.base + kOrderedArrayVt ? Lyric::Source301::Ordered :
                      vt == m.base + kLyricAttribVt ? Lyric::Source301::Direct : Lyric::Source301::Unknown;
        L.why = "score_attribute_container_not_a_CmArray";
        return L.why;
    }
    source.kind = collection302 ? Lyric::Source301::Collection : Lyric::Source301::Array;
    int32_t n = -1, n2 = -2; uintptr_t items = 0;
    if (!m.rd(cont + kArrCount, &n, 4) || !m.rd(cont + kArrCount, &n2, 4) || n != n2 || n < 0) return "score_attribute_container_unreadable";
    if (static_cast<uint32_t>(n) > kMaxScoreAttribs) return "score_attribute_container_longer_than_bound";
    if (n && (!m.rd(cont + kArrItems, &items, 8) || !items)) return "score_attribute_container_unreadable";
    uintptr_t lyr = 0;
    for (int32_t i = 0; i < n && !lyr; ++i) {
        uintptr_t it = 0;
        if (!m.rd(items + 8ull * static_cast<unsigned>(i), &it, 8) || !it || !m.obj(it)) return "score_attribute_item_unreadable";
        if (vtIsExact(m, it, kLyricAttribVt)) lyr = it;
    }
    if (!lyr) return "lyric_attribute_absent";
    L.source301.attribute = lyr;
    uint32_t ty = 0, du = 0; uint64_t size = 0, res = 0, size2 = 1, res2 = 1;
    if (!m.rd(lyr + kLyrType, &ty, 4) || !m.rd(lyr + kLyrDuration, &du, 4)) return "lyric_attribute_unreadable";
    if (!m.rd(lyr + kLyrText + kStrSize, &size, 8) || !m.rd(lyr + kLyrText + kStrRes, &res, 8) ||
        !m.rd(lyr + kLyrText + kStrSize, &size2, 8) || !m.rd(lyr + kLyrText + kStrRes, &res2, 8) || size != size2 || res != res2) return "lyric_text_changed_during_read";
    if (res < kStrInline || size > res) return "lyric_text_layout_not_a_u16string";
    uintptr_t chars = lyr + kLyrText;
    if (res > kStrInline && (!m.rd(lyr + kLyrText, &chars, 8) || !m.obj(chars & ~static_cast<uintptr_t>(7)))) return "lyric_text_buffer_unreadable";
    const uint64_t take = size > kMaxLyricChars ? kMaxLyricChars : size;
    char16_t again[kMaxLyricChars] = {};
    if (take && (!m.rd(chars, L.text, take * 2) || !m.rd(chars, again, take * 2) || memcmp(L.text, again, take * 2))) return "lyric_text_changed_during_read";
    L.chars = static_cast<uint32_t>(take); L.truncated = size > take;
    L.type = ty <= 3 ? ty : 0;   // the host getter 0x26cf5b0 maps [+0x68] 1/2/3 -> 1/2/3, anything else -> 0
    L.durationPpq = du;
    return nullptr;
}
// UTF-16 -> UTF-8 (unpaired surrogates -> U+FFFD); out holds at least 4 * kMaxLyricChars + 1 bytes
inline size_t utf8(const char16_t* s, uint32_t n, char* out, size_t cap) {
    size_t o = 0;
    auto put = [&](uint32_t c) {
        if (c < 0x80) { if (o + 1 < cap) out[o++] = static_cast<char>(c); }
        else if (c < 0x800) { if (o + 2 < cap) { out[o++] = static_cast<char>(0xc0 | (c >> 6)); out[o++] = static_cast<char>(0x80 | (c & 0x3f)); } }
        else if (c < 0x10000) { if (o + 3 < cap) { out[o++] = static_cast<char>(0xe0 | (c >> 12)); out[o++] = static_cast<char>(0x80 | ((c >> 6) & 0x3f)); out[o++] = static_cast<char>(0x80 | (c & 0x3f)); } }
        else if (o + 4 < cap) { out[o++] = static_cast<char>(0xf0 | (c >> 18)); out[o++] = static_cast<char>(0x80 | ((c >> 12) & 0x3f)); out[o++] = static_cast<char>(0x80 | ((c >> 6) & 0x3f)); out[o++] = static_cast<char>(0x80 | (c & 0x3f)); }
    };
    for (uint32_t i = 0; i < n; ++i) {
        uint32_t c = s[i];
        if (c >= 0xd800 && c < 0xdc00 && i + 1 < n && s[i + 1] >= 0xdc00 && s[i + 1] < 0xe000) { c = 0x10000 + ((c - 0xd800) << 10) + (s[i + 1] - 0xdc00); ++i; }
        else if (c >= 0xd800 && c < 0xe000) c = 0xfffd;
        put(c);
    }
    if (cap) out[o < cap ? o : cap - 1] = 0;
    return o;
}

// ── WRITE rows (data only; none callable on this build) ──
// Kind "fixed-address function" (results/r18-automation host16_fixed_gate.hpp): prologue + body digest + bar. Each row's
// bar is NOT met: the functions are new in 16 (no 15 counterpart to match the body against, which the fixed kind's HIGH
// rule requires), and the arguments have an open item each. The rows exist so the integrator's gate and the tests can
// name the exact blocker; the generator (tools/gen_r19_pins.py) re-derives every prologue / length / digest.
enum class Conf { Low, Medium, High };
struct WriteRow {
    const char* id; uintptr_t rva; const char* prologueHex; uint32_t bodyLength; uint64_t bodyFnv;
    Conf confidence; bool callable; const char* blocker; const char* settles;
};
static const WriteRow kWriteRows[] = {
    {"strum.apply_core", 0x2279460, "20:b4987608f3ad90e3744eabc6f42c733290c91b867addf68d2dcbef01ecdcb96b", 116, 0xf1d74913d00bf78bull, Conf::Medium, false,
     "strum_host_function_new_in_16_no_15_counterpart",
     "one hand Apply Strum (Key Editor, 3-note chord, sandbox copy): history +1 labelled Apply Strum, the notes carry STSt/STLe, and the candidate list's context (editor vt+0x18) has vtable 0x446e450"},
    {"strum.group_chords", 0x2278ad0, "20:7bffde7b618e5d43dd898782e462eded5810486c2ed8ff34f1636e2754d1ca7c", 824, 0xb3c1ad88ddc454deull, Conf::Medium, false,
     "strum_grouping_input_list_context_unconfirmed", "same observation (the MEditContext pointer each candidate holds)"},
    {"strum.reset_core", 0x22794e0, "20:3c3ebbb3e4c908f9167f829d680b0ea7713773a4e2c1ccfaf5ee661adbc90f7d", 530, 0x583a8676de741fb2ull, Conf::Medium, false,
     "strum_host_function_new_in_16_no_15_counterpart", "one hand Reset Strum after the Apply Strum above: history +1, STSt/STLe gone, starts restored"},
    {"candidates.add", 0x2730a50, "20:c1257280967a602f878007276daefb51ce354a7844ad942cbebf6794c24c8735", 118, 0x474b5a776fa876a0ull, Conf::Medium, false,
     "edit_candidate_context_interface_unconfirmed", "the editor's slot vt+0x18 return for a note equals MRoot@152 slot 16 (W2) for the same note"},
    {"lyric.set_text_ctor", 0x26c8470, "20:b5beeeddac1db5aff0bc0b16f8724511fc9cb1b8d15326d9bc840b23a509dc1b", 123, 0x66d702a6e7a9d3eaull, Conf::Medium, false,
     "lyric_set_text_command_new_in_16_argument_roles_unconfirmed",
     "one hand Edit Lyric (text change) on a sandbox copy: history +1, the label, and the command's +0x30 recipient compared with the event's part context"},
};
inline const WriteRow* writeRow(const char* id) {
    for (const auto& r : kWriteRows) if (id && !strcmp(r.id, id)) return &r;
    return nullptr;
}
// The refusal a strum / lyric write gets on this build. R19-I: the verdict is the shared fixed-address table's (evidence
// class 16-only: a recorded live observation, never a static number); the fields above stay as the lane's description.
inline const char* writeRefusal(const char* id) {
    if (!writeRow(id)) return "midi_feature_write_target_not_in_table";
    const fixed::FixedTarget* t = fixed::find(fixed::kRows, id);
    if (!t) return "midi_feature_write_target_not_in_the_fixed_function_table";
    return t->callable && fixed::meetsBar(*t) ? nullptr : t->blocker;
}

}}  // namespace host16::midifeat
