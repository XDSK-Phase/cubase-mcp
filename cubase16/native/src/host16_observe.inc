#pragma once
// R5-N6 (2026-12-18): inspect_object_graph -- the level-0 OBSERVATION facility of the 16 read chain. Built and
// offline-tested; NOT host-verified. Included by host16_read_chain.inc inside namespace host16_read_chain (it uses the
// chain's guarded reads, address classes, RTTI reader, registry and gates).
//
// What it is: a table-driven description of the host object graph reachable from VALIDATED anchors (project registry
// -> active root -> root track list -> track -> its containers / parts -> events), by memory reads only.
//   * ZERO host calls (no gatedCall, no callAddress; host_calls_this_request is the counter delta, asserted by tests),
//     nothing written to host memory, every read through H16_READ (span check + SEH copy) inside H16_GUARD with a
//     NativeRegionCacheScope, exactly like the other level-0 reads (registry, transport memory, report pass).
//   * NO ADDRESS FROM THE MAILBOX. The request names a SHAPE compiled into this file and small decimal indices
//     (track index in the root track list, part index in discovery order, page start). There is no argument that is,
//     or can be turned into, an address, an offset or a length: no arbitrary read primitive exists.
//   * FOLLOWING is whitelisted twice: (1) a pointer is followed only to an object whose EXACT vtable is a row of
//     host16/host16_observation_classes.hpp (111 rows: 68 R3-N4 MIDI RTTI vtables, the R4-N5 track/root/list classes,
//     the 26 MDataNode-family name-node classes; R8-N9: 168 rows, + 57 vtables of the MMidiEvent-derived classes: 4 lane
//     classes as Event, 5 as EventLeaf) AND whose live RTTI (class + this-offset) equals that row; (2) only to
//     the ROLES the shape allows (track: Container/Part; part: Container/Event). Every other class met is reported by
//     name and vtable RVA (as a field, or as a bounded leaf whose fields are described but never followed).
//   * A pointer is dereferenced only after it is validated: 8-aligned, committed private RW memory or image writable
//     data (objectAddressOk), and the qword there must be a vtable in image read-only data with a well-formed MSVC
//     Complete Object Locator (rttiOfVtable). Anything else is reported by its region class only ("ptr") and counted
//     as refused; it is never read.
//   * Output carries no heap address: objects are numbered (id = BFS discovery order); fields are decimal numbers,
//     doubles, class references, image RVAs, or region classes. Getter decoding reads the 16 exe's own code bytes and
//     reports only the decoded shape (e.g. "f64@+88"), never bytes.
//   * Bounds (all compile-time): depth, discovered objects, emitted objects per page, unknown-class leaves, classes,
//     vector elements, reply bytes, and a QueryPerformanceCounter time budget checked between objects and every 64
//     vector elements. Cycles: a visited set keyed by canonical object start. See R5-N6-observation.md §4.
namespace obs {
namespace ho = host16_observe;

constexpr unsigned kMaxDepth = 4;              // role-changing edges from the start object (same-role sibling edges free)
constexpr unsigned kMaxVisit = 2048;           // objects discovered per request (emitted or not)
constexpr unsigned kMaxEmit = 96;              // objects described per page
constexpr unsigned kMaxLeaves = 32;            // unknown-class objects described as leaves per request
constexpr unsigned kMaxClasses = 128;          // distinct vtables seen per request
constexpr unsigned kMaxFieldEdges = 64;        // edges followed from the fields of one object
constexpr unsigned kMaxVectorElements = 512;   // elements followed from one validated vector / array
constexpr unsigned kMaxVectorsPerObject = 4;
constexpr size_t kSizeBudget = 196608;         // reply bytes for the objects array
constexpr size_t kOutCapacity = 262144;        // static buffer: objects + classes + stats
// R6-N7 (review R5-V5 F4): an object of a table class is read up to ITS OWN allocation size (the `size` column:
// sized delete in the class's scalar deleting destructor in the 16 exe file = sizeof the class of that exact vtable),
// rounded down to whole qwords and capped at kWindowMax, never past it into the adjacent heap chunk.
// R7-N8 (review R6-V6 G3): an object whose size cannot be proven -- every unknown-class leaf, and a table class
// without a known size -- is read for its VTABLE POINTER ONLY (8 bytes, already proven to be the object's first qword
// by the validation that classified it): the class is reported, no field is read. R6 read a fixed 64 bytes there,
// which for a 16-32 byte object reached into the next heap block. The host heap's block size is not knowable from
// memory reads (no heap call is made: HeapSize on a pointer of another heap is undefined), and VirtualQuery bounds a
// region, not an allocation, so nothing larger is provable.
constexpr unsigned kWindowMax = 0x400;         // largest window (MMidiPartEvent is 1016 bytes)
constexpr unsigned kWindowLeaf = 0x8;          // R7-N8 (G3): was 0x40; the vtable pointer only
constexpr unsigned kWindowKnown = kWindowMax;  // (R5 name kept for the limits reply)
constexpr unsigned kGetterSlots = 96;          // vtable slots decoded per described class
constexpr unsigned kHashSlots = 4096;          // visited set (2 x kMaxVisit)
static_assert(kHashSlots >= 2 * kMaxVisit, "visited set load factor");
static_assert(kWindowKnown % 8 == 0 && kWindowLeaf % 8 == 0 && kWindowKnown >= kWindowLeaf, "windows are qword multiples");

enum Shape : unsigned { kAnchors, kRootTracks, kTrack, kPart, kShapeCount };
static const char* const kShapeNames[kShapeCount] = {"anchors", "root_tracks", "track", "part"};   // stack-bound: indexed only by Request::shape, which parse() sets from this table's own loop (i < kShapeCount)
constexpr unsigned roleBit(ho::Role r) { return 1u << static_cast<unsigned>(r); }

// ── bounded JSON builder over a static buffer (the reply is written to the FILE only after the guarded body) ───
static char outBuf[kOutCapacity];
struct Out {
    size_t n = 0; bool overflow = false;
    void raw(const char* s, size_t len) { if (overflow || n + len >= kOutCapacity) { overflow = true; return; } memcpy(outBuf + n, s, len); n += len; outBuf[n] = 0; }
    void s(const char* t) { raw(t, strlen(t)); }
    void f(const char* fmt, ...) {
        if (overflow) return;
        va_list a; va_start(a, fmt);
        const int k = vsnprintf(outBuf + n, kOutCapacity - n, fmt, a);
        va_end(a);
        if (k < 0 || n + static_cast<size_t>(k) >= kOutCapacity) { overflow = true; if (n < kOutCapacity) outBuf[n] = 0; return; }
        n += static_cast<size_t>(k);
    }
    void str(const char* t) {
        if (!t) { s("null"); return; }
        char c[8]; raw("\"", 1);
        for (const unsigned char* p = reinterpret_cast<const unsigned char*>(t); *p; ++p) {
            if (*p == '"' || *p == '\\') { c[0] = '\\'; c[1] = static_cast<char>(*p); raw(c, 2); }
            else if (*p < 0x20 || *p >= 0x7f) { snprintf(c, sizeof(c), "\\u%04x", *p); raw(c, 6); }
            else raw(reinterpret_cast<const char*>(p), 1);
        }
        raw("\"", 1);
    }
    void hex(uintptr_t v) { f("\"0x%llx\"", static_cast<unsigned long long>(v)); }
};

// ── classes seen in this request (one RTTI read per distinct vtable) ─────────────────────────────────────────
struct ClassInfo {
    uintptr_t vt = 0; char name[128] = {}; uint32_t thisOffset = 0;
    const ho::ObservedClass* row = nullptr; bool rowOk = false;   // exact vtable row AND live RTTI == row
    bool described = false, referenced = false;
};
static ClassInfo classes[kMaxClasses];   // stack-bound: indexed only by ids classOf() returned (< classCount <= kMaxClasses; classOf refuses when full)
static unsigned classCount = 0; static bool classOverflow = false;
// -1: not a vtable with a well-formed locator (or the class table is full)
static int classOf(uintptr_t vt) {
    for (unsigned i = 0; i < classCount && i < kMaxClasses; ++i) if (classes[i].vt == vt) return static_cast<int>(i);
    if (!vtableAddressOk(vt)) return -1;
    const auto v = rc::rttiOfVtable(state.report.image, vt, Reader{});
    if (!v.ok) return -1;
    if (classCount >= kMaxClasses) { classOverflow = true; return -1; }
    ClassInfo& c = classes[classCount];
    rc::resetInPlace(c); c.vt = vt; copyName(c.name, sizeof(c.name), v.name); c.thisOffset = v.thisOffset;
    for (const auto& r : ho::kClasses) {
        if (state.base + r.vtableRva != vt) continue;
        c.row = &r; c.rowOk = !strcmp(r.rttiClass, v.name) && r.thisOffset == v.thisOffset;
        break;
    }
    return static_cast<int>(classCount++);
}
static const char* roleName(ho::Role r) {
    switch (r) {
        case ho::Role::Event: return "event"; case ho::Role::Part: return "part"; case ho::Role::Container: return "container";
        case ho::Role::Track: return "track"; case ho::Role::Root: return "root";
        case ho::Role::EventLeaf: return "event_leaf";   // R8-N9
        case ho::Role::Element: return "element"; case ho::Role::Lane: return "lane"; case ho::Role::Aux: return "aux";   // R14-B: the R13 roles
        case ho::Role::History: return "history"; case ho::Role::Channel: return "channel";
        default: return "other";
    }
}
// R8-N9: an event-shaped table row (Event, or EventLeaf: an MMidiEvent-derived class that is described with the
// MMidiEvent base window and never expanded, except for its validated +16 next link).
static bool eventRole(ho::Role r) { return r == ho::Role::Event || r == ho::Role::EventLeaf; }
// R8-N9: the event chain layout of a part, as read in the R6 live observation replies (part A/B/C, two reads each;
// NOT host-verified): MMidiPart +176 first event, +184 last event; every event +16 next (0 at the last), +24 previous
// (0 at the first), +56 owning MMidiPart. Notes, controllers and lane events share this one time-ordered list.
constexpr uint32_t kPartFirstEvent = 176, kPartLastEvent = 184, kEventNext = 16, kEventPrev = 24, kEventOwner = 56;
constexpr uint32_t kEventChannelByte = 96;   // R8-N9: u8 channel @+96, u16 pitch/controller @+98 (slot 47 getter); byte 97 and bytes 100..103 are never emitted
static const char kMidiPartClass[] = ".?AVMMidiPart@Steinberg@@";

// ── pointer classification: validated object / image address / refused (never read) / number ────────────────
enum class PK : uint8_t { Null, Number, Object, SubObject, ImageVtable, ImageAddress, Refused };
struct Ptr { PK kind = PK::Null; int cls = -1; uintptr_t base = 0; uint32_t at = 0; const char* region = nullptr; uintptr_t rva = 0; };
static unsigned long long refusedPointers = 0, userRangeFreeNumbers = 0, tornObjects = 0, tornFields = 0;
static Ptr classify(uintptr_t q) {
    Ptr p;
    if (!q) return p;
    const auto ic = rc::imageClass(state.report.image, q);
    if (ic != rc::AddressClass::OutsideImage) {
        if (ic == rc::AddressClass::ImageReadOnly && !(q & 7)) {
            const int c = classOf(q);
            if (c >= 0) { p.kind = PK::ImageVtable; p.cls = c; return p; }
        }
        p.kind = PK::ImageAddress; p.rva = q - state.base; p.region = rc::addressClassName(ic); return p;
    }
    if (q < 0x10000 || q > 0x7ffffffeffffull) { p.kind = PK::Number; return p; }
    const char* region = regionClass(q);
    // R6-N7 (review R5-V5 F3): a user-range value is emitted as a NUMBER only when it points into FREE address space
    // (MEM_FREE: no reservation, so it addresses nothing - typically packed small fields). Inside a reservation that
    // is not committed (a heap segment's reserve: a dangling pointer), a guard/no-access page, or an unqueryable
    // range, it is reported by category only ("ptr":"reserved_not_committed" ...), never as a number.
    if (!strcmp(region, "not_committed")) {
        MEMORY_BASIC_INFORMATION m{};
        if (countedVirtualQuery(reinterpret_cast<const void*>(q), &m) && m.State == MEM_FREE) { p.kind = PK::Number; ++userRangeFreeNumbers; return p; }
        p.kind = PK::Refused; p.region = "reserved_not_committed"; ++refusedPointers; return p;
    }
    if (!strcmp(region, "unqueryable") || !strcmp(region, "guard_or_noaccess")) { p.kind = PK::Refused; p.region = region; ++refusedPointers; return p; }
    p.region = region;
    uintptr_t vt = 0;
    if (!objectAddressOk(q) || !rdv(q, vt)) { p.kind = PK::Refused; ++refusedPointers; return p; }
    const int c = classOf(vt);
    if (c < 0) { p.kind = PK::Refused; ++refusedPointers; return p; }
    // A sub-object (this-offset k > 0): the object starts k bytes before; it must carry a vtable of the SAME class
    // with this-offset 0 there, else the pointer is reported (class) but never followed.
    const uint32_t k = classes[c].thisOffset;
    if (k) {
        uintptr_t base = q - k, bvt = 0;
        int bc = -1;
        if (q >= k && objectAddressOk(base) && rdv(base, bvt)) bc = classOf(bvt);
        if (bc >= 0 && !classes[bc].thisOffset && !strcmp(classes[bc].name, classes[c].name)) { p.kind = PK::Object; p.cls = bc; p.base = base; p.at = k; return p; }
        p.kind = PK::SubObject; p.cls = c; p.at = k; return p;
    }
    p.kind = PK::Object; p.cls = c; p.base = q; return p;
}

// ── the traversal ──────────────────────────────────────────────────────────────────────────────────────────────
struct Node {
    uintptr_t base = 0; int cls = -1; unsigned depth = 0; int parent = -1; uint32_t viaOffset = 0; int viaElement = -1;
    int partIndex = -1; bool leaf = false; bool start = false;
};
static Node nodes[kMaxVisit];   // stack-bound: indexed only by ids addNode() returned (< nodeCount <= kMaxVisit; addNode refuses at kMaxVisit)
static unsigned nodeCount = 0;
static uintptr_t visitKey[kHashSlots]; static int visitId[kHashSlots];   // stack-bound: indexed by h = hash & (kHashSlots - 1), probe loop < kHashSlots
static int visited(uintptr_t base) {
    size_t h = static_cast<size_t>((base >> 3) * 0x9e3779b97f4a7c15ull >> 52) & (kHashSlots - 1);
    for (unsigned probe = 0; probe < kHashSlots; ++probe, h = (h + 1) & (kHashSlots - 1)) {
        if (!visitKey[h]) return -1;
        if (visitKey[h] == base) return visitId[h];
    }
    return -1;
}
static void remember(uintptr_t base, int id) {
    size_t h = static_cast<size_t>((base >> 3) * 0x9e3779b97f4a7c15ull >> 52) & (kHashSlots - 1);
    for (unsigned probe = 0; probe < kHashSlots; ++probe, h = (h + 1) & (kHashSlots - 1)) if (!visitKey[h]) { visitKey[h] = base; visitId[h] = id; return; }
}
struct Run {
    Shape shape = kAnchors; unsigned followMask = 0; bool leaves = false; unsigned from = 0;
    int stopAtPart = -1; int foundPart = -1;            // part shape, phase 1: the node id of part `stopAtPart`
    unsigned parts = 0, leafCount = 0, emitted = 0, cyclesSkipped = 0, maxDepth = 0, depthRefused = 0, visitRefused = 0;
    const char* truncated = nullptr; int nextFrom = -1; bool emit = true;
    LARGE_INTEGER t0{}, freq{};
    uintptr_t requestPart = 0;      // R9-N10 (R8-V8 N3): part shape: the MMidiPart of the requested part (an event-leaf link must be owned by it)
};
static unsigned long long elapsedUs(const Run& r) {
    LARGE_INTEGER t{}; QueryPerformanceCounter(&t);
    return r.freq.QuadPart ? static_cast<unsigned long long>((t.QuadPart - r.t0.QuadPart) * 1000000 / r.freq.QuadPart) : 0;
}
static int addNode(Run& r, uintptr_t base, int cls, unsigned depth, int parent, uint32_t off, int element, bool leaf) {
    const int seen = visited(base);
    if (seen >= 0) { ++r.cyclesSkipped; return seen; }
    if (nodeCount >= kMaxVisit) { ++r.visitRefused; if (!r.truncated) r.truncated = "visit_bound"; return -1; }
    Node& n = nodes[nodeCount];
    rc::resetInPlace(n); n.base = base; n.cls = cls; n.depth = depth; n.parent = parent; n.viaOffset = off; n.viaElement = element; n.leaf = leaf;
    if (!leaf && classes[cls].row && classes[cls].row->role == ho::Role::Part) {
        n.partIndex = static_cast<int>(r.parts++);
        if (r.stopAtPart >= 0 && n.partIndex == r.stopAtPart && r.foundPart < 0) r.foundPart = static_cast<int>(nodeCount);
    }
    if (depth > r.maxDepth) r.maxDepth = depth;
    remember(base, static_cast<int>(nodeCount));
    return static_cast<int>(nodeCount++);
}
// Follow decision for an edge parent -> object of class `cls`. Returns the node id (new or already seen) or -1.
static int consider(Run& r, int parentId, const Ptr& p, uint32_t off, int element) {
    if (p.kind != PK::Object) return -1;
    const ClassInfo& c = classes[p.cls];
    const Node& parent = nodes[parentId];
    // R8-N9: an EventLeaf row is followed wherever events are (it is an event of the part's chain, not an unknown leaf:
    // it does not count against kMaxLeaves); event -> event-leaf -> event edges are same-role sibling edges.
    const bool allowed = c.rowOk && ((r.followMask & roleBit(c.row->role)) ||
                                     (c.row->role == ho::Role::EventLeaf && (r.followMask & roleBit(ho::Role::Event))));
    if (allowed) {
        const ho::Role pr = classes[parent.cls].row ? classes[parent.cls].row->role : ho::Role::Other;
        const bool sibling = (pr == c.row->role && pr == ho::Role::Part) || (eventRole(pr) && eventRole(c.row->role));
        const unsigned depth = parent.depth + (sibling ? 0u : 1u);
        if (depth > kMaxDepth) { if (visited(p.base) < 0) ++r.depthRefused; return visited(p.base); }
        return addNode(r, p.base, p.cls, depth, parentId, off, element, false);
    }
    if (!c.rowOk && r.leaves && r.leafCount < kMaxLeaves && visited(p.base) < 0) {
        ++r.leafCount;
        return addNode(r, p.base, p.cls, parent.depth + 1, parentId, off, element, true);
    }
    return visited(p.base);
}
static bool plausibleDouble(uint64_t bits, double& d) {
    memcpy(&d, &bits, 8);
    if (!std::isfinite(d) || d == 0.0) return false;
    const double a = d < 0 ? -d : d;
    return a >= 1e-9 && a <= 1e12;
}
// One vtable slot's target, decoded when it is a trivial accessor of `this` (rcx). Reads only the 16 exe's code.
static bool decodeGetter(uintptr_t target, char* out, size_t cap) {
    unsigned char b[16] = {};   // stack-bound: constant indices only, the largest b[l.len + 5] = b[8] and d32 at +5..+8 (l.len <= 3)
    if (rc::imageClass(state.report.image, target) != rc::AddressClass::ImageCode || !rd(target, b, sizeof(b))) return false;
    auto d8 = [&](int i) { return static_cast<int>(static_cast<signed char>(b[i])); };
    auto d32 = [&](int i) { int32_t v; memcpy(&v, b + i, 4); return static_cast<int>(v); };
    struct P { unsigned char op[4]; unsigned len; const char* kind; };
    static const P loads[] = {
        {{0xf2, 0x0f, 0x10, 0}, 3, "f64"}, {{0xf3, 0x0f, 0x10, 0}, 3, "f32"}, {{0x48, 0x8b, 0, 0}, 2, "u64"}, {{0x8b, 0, 0, 0}, 1, "u32"},
        {{0x0f, 0xb7, 0, 0}, 2, "u16"}, {{0x0f, 0xbf, 0, 0}, 2, "i16"}, {{0x0f, 0xb6, 0, 0}, 2, "u8"}, {{0x0f, 0xbe, 0, 0}, 2, "i8"},
        {{0x48, 0x8d, 0, 0}, 2, "lea"}, {{0x48, 0x63, 0, 0}, 2, "i32"}};
    for (const auto& l : loads) {
        if (memcmp(b, l.op, l.len)) continue;
        const unsigned m = b[l.len];   // ModRM: reg any of rax/eax/xmm0 (reg field 0), base rcx (rm 1)
        if ((m & 0x3f) != 0x01) continue;
        if ((m >> 6) == 1 && b[l.len + 2] == 0xc3) { snprintf(out, cap, "%s@+%d", l.kind, d8(static_cast<int>(l.len) + 1)); return true; }
        if ((m >> 6) == 2 && b[l.len + 5] == 0xc3) { snprintf(out, cap, "%s@+%d", l.kind, d32(static_cast<int>(l.len) + 1)); return true; }
        if ((m >> 6) == 0 && b[l.len + 1] == 0xc3) { snprintf(out, cap, "%s@+0", l.kind); return true; }
        // mov eax,[rcx+d8]; shr eax,n; and al,1; ret  (a flag bit)
        if (!strcmp(l.kind, "u32") && (m >> 6) == 1 && b[3] == 0xd1 && b[4] == 0xe8 && b[5] == 0x24 && b[6] == 0x01 && b[7] == 0xc3) { snprintf(out, cap, "bit1@+%d", d8(2)); return true; }
        if (!strcmp(l.kind, "u32") && (m >> 6) == 1 && b[3] == 0xc1 && b[4] == 0xe8 && b[6] == 0x24 && b[7] == 0x01 && b[8] == 0xc3) { snprintf(out, cap, "bit%u@+%d", b[5], d8(2)); return true; }
    }
    if (b[0] == 0x48 && b[1] == 0x83 && (b[2] == 0xe9 || b[2] == 0xc1) && b[4] == 0xe9) { snprintf(out, cap, "this%c%d_jmp", b[2] == 0xe9 ? '-' : '+', b[3]); return true; }
    if (b[0] == 0x48 && b[1] == 0x81 && (b[2] == 0xe9 || b[2] == 0xc1) && b[7] == 0xe9) { snprintf(out, cap, "this%c%d_jmp", b[2] == 0xe9 ? '-' : '+', d32(3)); return true; }
    if ((b[0] == 0x32 || b[0] == 0x33) && b[1] == 0xc0 && b[2] == 0xc3) { snprintf(out, cap, "const0"); return true; }
    if (b[0] == 0xb0 && b[2] == 0xc3) { snprintf(out, cap, "const%u", b[1]); return true; }
    if (b[0] == 0xb8 && b[5] == 0xc3) { uint32_t v; memcpy(&v, b + 1, 4); snprintf(out, cap, "const%u", v); return true; }
    if (b[0] == 0xc3) { snprintf(out, cap, "ret"); return true; }
    return false;
}

// Describe one node into `o` (bounded) and enqueue its whitelisted edges.
static void describe(Run& r, Out& o, int id, bool emitIt) {
    Node& n = nodes[id];
    const ClassInfo& c = classes[n.cls];
    // R6-N7 (F4): the class's own size (rounded down to whole qwords), capped; unknown size / leaf: the small window.
    // R7-N8 (G3): size unknown (leaf, or a table class without a size) -> kWindowLeaf = the vtable pointer only.
    // R8-N9: an EventLeaf row is read with the MMidiEvent base window (152 bytes, <= its own class size), never past it.
    const bool eventLeaf = !n.leaf && c.rowOk && c.row->role == ho::Role::EventLeaf;
    const bool eventShaped = !n.leaf && c.rowOk && eventRole(c.row->role);
    uint32_t known = (!n.leaf && c.rowOk && c.row->size) ? (c.row->size & ~7u) : 0u;
    if (eventLeaf && known > (ho::kEventBaseWindow & ~7u)) known = ho::kEventBaseWindow & ~7u;
    const unsigned window = known ? (known < kWindowMax ? known : kWindowMax) : kWindowLeaf;
    uint64_t q[kWindowMax / 8] = {};    // stack-bound: have < window / 8 and window <= kWindowMax; k < have
    uint64_t q2[kWindowMax / 8] = {};   // stack-bound: same bound as q (the second read of the same window)
    unsigned have = 0;
    if (rd(n.base, q, window)) have = window / 8;
    else for (; have < window / 8; ++have) if (!rdv(n.base + 8ull * have, q[have])) break;
    // R6-N7 (review R5-V5 recommendation): read the window a second time; a qword that differs was changed by another
    // host thread while it was read (audio/MIDI/autosave) -> the field is marked "torn" and the object counted.
    unsigned torn = 0;
    if (have && rd(n.base, q2, have * 8ull)) { for (unsigned k = 0; k < have; ++k) if (q2[k] != q[k]) ++torn; }
    else if (have) torn = have;   // the second read failed: every field is unconfirmed
    if (torn) { ++tornObjects; tornFields += torn; }
    if (emitIt) {
        classes[n.cls].described = true;
        o.f("{\"id\":%d,\"c\":%d,\"depth\":%u,\"leaf\":%s,\"via\":", id, n.cls, n.depth, jb(n.leaf));
        if (n.parent < 0) o.s("null"); else if (n.viaElement >= 0) o.f("{\"from\":%d,\"offset\":%u,\"element\":%d}", n.parent, n.viaOffset, n.viaElement);
        else o.f("{\"from\":%d,\"offset\":%u}", n.parent, n.viaOffset);
        if (n.partIndex >= 0) o.f(",\"part_index\":%d", n.partIndex);
        o.f(",\"window\":%u,\"window_source\":\"%s\",\"read\":%u,\"torn_fields\":%u,\"fields\":[", window,
            eventLeaf && known ? "event_base_window" : known ? "class_size" : (n.leaf ? "leaf_vtable_only" : "class_size_unknown_vtable_only"), have * 8, torn);   // R7-N8 (G3): names say what was read
    }
    unsigned fieldEdges = 0, vectors = 0;
    const bool expand = !n.leaf && !eventLeaf;   // R8-N9: an EventLeaf is not expanded (only its validated next link below)
    for (unsigned k = 0; k < have; ++k) {
        const uint32_t off = 8 * k;
        const Ptr p = classify(q[k]);
        // R8-N9: the qword at +96 of an event-shaped object is DATA (channel byte, an unwritten byte, the pitch /
        // controller word, 4 leftover bytes): never followed as a pointer, never emitted whole (see the emission below).
        const bool q96 = eventShaped && off == kEventChannelByte;
        int to = -1;
        if (expand && !q96 && p.kind == PK::Object && fieldEdges < kMaxFieldEdges) { to = consider(r, id, p, off, -1); if (to >= 0) ++fieldEdges; }
        // R8-N9: a leaf must not break the chain. The +16 next link of an EventLeaf is followed when the link fields
        // validate: the target is a validated object START of an Event/EventLeaf row, its +24 previous is this object
        // and its +56 owner equals this object's +56 owner (non-null). Otherwise the field is reported, not followed.
        const char* link = nullptr;
        if (eventLeaf && off == kEventNext && p.kind == PK::Object) {
            uintptr_t prev = 0, owner = 0;
            const ClassInfo& tc = classes[p.cls];
            const bool ok = !p.at && tc.rowOk && eventRole(tc.row->role) && have > kEventOwner / 8 && q[kEventOwner / 8] &&
                            rdv(p.base + kEventPrev, prev) && rdv(p.base + kEventOwner, owner) && prev == n.base && owner == q[kEventOwner / 8] &&
                            (!r.requestPart || owner == r.requestPart);   // R9-N10 (R8-V8 N3): the owner is the part of the request when it is known
            if (ok) { to = consider(r, id, p, off, -1); link = "validated"; } else link = "not_validated";
        }
        if (!q96 && (p.kind == PK::Object || p.kind == PK::SubObject || p.kind == PK::ImageVtable)) classes[p.cls].referenced = true;
        // A validated vector / array of object pointers: {begin, end, capacity} or {data, count, capacity}.
        int vecCount = -1, vecFollowed = 0, vecClass = -1;
        if (expand && !q96 && vectors < kMaxVectorsPerObject && k + 2 < have && p.kind == PK::Refused) {
            const uint64_t a = q[k], b = q[k + 1], cc = q[k + 2];
            uint64_t count = 0;
            if (b >= a && cc >= b && !((b - a) & 7) && !((cc - a) & 7) && b > a && (b - a) / 8 <= (1u << 20) && (cc - a) <= (64ull << 20)) count = (b - a) / 8;
            else if (b && b <= (1u << 20) && cc >= b && cc <= (1u << 20)) count = b;
            if (count && objectAddressOk(static_cast<uintptr_t>(a))) {
                uintptr_t e0 = 0;
                if (rdv(static_cast<uintptr_t>(a), e0)) {
                    const Ptr p0 = classify(e0);
                    if (p0.kind == PK::Object) {
                        ++vectors; vecCount = static_cast<int>(count); vecClass = p0.cls; classes[p0.cls].referenced = true;
                        const uint64_t lim = count < kMaxVectorElements ? count : kMaxVectorElements;
                        for (uint64_t i = 0; i < lim; ++i) {
                            uintptr_t e = 0;
                            if (!rdv(static_cast<uintptr_t>(a + 8 * i), e)) break;
                            const Ptr pe = i ? classify(e) : p0;
                            if (consider(r, id, pe, off, static_cast<int>(i)) >= 0) ++vecFollowed;
                        }
                    }
                }
            }
        }
        if (!emitIt) continue;
        if (k) o.s(",");
        o.f("{\"o\":%u", off);
        if (q96) {
            // R8-N9: only the channel byte (+96) and the pitch / controller word (+98), as two small numbers. The 16 code
            // writes these bytes only as a byte store at +0x60 and word stores at +0x62 (every MMidiEvent-derived class,
            // results/r8-native/tools/event96_static16.json); byte 97 (never written: stale) and bytes 100..103 (leftover,
            // seen live as the high half of a heap pointer) are NEVER emitted: the qword is withheld ("q96"), or reported
            // by its pointer category when it classifies as an unvalidated pointer (the F3 rule for the whole qword).
            o.f(",\"p96\":{\"u8\":%u,\"u16_98\":%u}", static_cast<unsigned>(q[k] & 0xffu), static_cast<unsigned>((q[k] >> 16) & 0xffffu));
            if (p.kind == PK::Refused) { o.s(",\"ptr\":"); o.str(p.region); } else o.s(",\"q96\":\"withheld\"");
            if (torn && q2[k] != q[k]) o.s(",\"torn\":true");
            o.s("}");
            continue;
        }
        switch (p.kind) {
            case PK::Null: o.s(",\"n\":\"0\""); break;
            case PK::Number: {
                o.f(",\"n\":\"%llu\"", static_cast<unsigned long long>(q[k]));
                double d = 0; if (plausibleDouble(q[k], d)) o.f(",\"d\":%.17g", d);
                break;
            }
            case PK::ImageVtable: o.f(",\"vt\":%d", p.cls); break;
            case PK::ImageAddress: o.s(",\"img\":"); o.hex(p.rva); o.s(",\"sec\":"); o.str(p.region); break;
            case PK::Object: o.f(",\"obj\":%d", p.cls); if (p.at) o.f(",\"at\":%u", p.at); if (to >= 0) o.f(",\"to\":%d", to); break;
            case PK::SubObject: o.f(",\"sub\":%d,\"at\":%u", p.cls, p.at); break;
            case PK::Refused: o.s(",\"ptr\":"); o.str(p.region); break;
        }
        if (vecCount >= 0) o.f(",\"vec\":{\"count\":%d,\"c\":%d,\"followed\":%d}", vecCount, vecClass, vecFollowed);
        if (link) o.f(",\"next_link\":\"%s\"", link);   // R8-N9
        if (torn && q2[k] != q[k]) o.s(",\"torn\":true");
        o.s("}");
    }
    if (emitIt) o.s("]}");
    (void)c;
}
// BFS from `start` (already node 0 of this run). Emits nodes [r.from, r.from + kMaxEmit) when r.emit.
static void bfs(Run& r, Out& o, size_t budgetStart) {
    unsigned head = 0;
    bool firstEmitted = true;
    while (head < nodeCount) {
        if (r.stopAtPart >= 0 && r.foundPart >= 0) return;
        const unsigned id = head++;
        const bool inPage = r.emit && id >= r.from && id < r.from + kMaxEmit;
        if (r.emit && id >= r.from + kMaxEmit) { r.nextFrom = static_cast<int>(id); return; }
        const size_t before = o.n;
        if (inPage && !firstEmitted) o.s(",");
        describe(r, o, static_cast<int>(id), inPage);
        if (inPage) {
            if (o.overflow || o.n - budgetStart > kSizeBudget) {   // this object does not fit: cut it, stop the page here
                o.n = before; o.overflow = false; outBuf[o.n] = 0;
                if (!r.truncated) r.truncated = "size_budget";
                r.nextFrom = static_cast<int>(id); return;
            }
            firstEmitted = false; ++r.emitted;
        }
    }
}

// ── R8-N9: event chain audit (per MMidiPart met by the walk; memory reads only, no node added) ───────────────────
// From the part's first event (+176) along +16 next to its last event (+184). Every step validates the event: a
// validated object START (committed private/image-writable memory, vtable with a well-formed locator, this-offset 0)
// of an Event/EventLeaf row whose live RTTI equals the row, +24 previous == the event before (0 at the first), +56
// owner == the part. The walk stops at the first step that fails (named) and is bounded by kMaxChainEvents and the
// request's time budget. Reads go through the same guarded reads; refusal counters of the walk are not touched.
constexpr unsigned kMaxChains = 16;           // parts audited per request
constexpr unsigned kMaxChainEvents = 4096;    // events walked per part
constexpr unsigned kChainClassKinds = 16;     // distinct event classes counted per part
struct ChainClassCount { const char* name = nullptr; unsigned count = 0; };
struct Chain {
    int partNode = -1; bool complete = false; unsigned walked = 0, discovered = 0, inPage = 0;
    const char* stop = "not_run"; const char* stoppedAtClass = nullptr;
    unsigned kinds = 0; bool kindsOverflow = false;
    ChainClassCount perClass[kChainClassKinds];   // stack-bound: indexed by i < kinds <= kChainClassKinds (countChainClass)
};
static Chain chains[kMaxChains];   // stack-bound: indexed by chainCount < kMaxChains (auditChains) and i < chainCount (emitChains)
static unsigned chainCount = 0; static bool chainOverflow = false;
static int chainObject(uintptr_t at) {
    if (!at || (at & 7) || rc::imageClass(state.report.image, at) != rc::AddressClass::OutsideImage || !objectAddressOk(at)) return -1;
    uintptr_t vt = 0;
    if (!rdv(at, vt)) return -1;
    const int c = classOf(vt);
    return (c >= 0 && !classes[c].thisOffset) ? c : -1;
}
static void countChainClass(Chain& ch, const char* name) {
    for (unsigned i = 0; i < ch.kinds && i < kChainClassKinds; ++i) if (ch.perClass[i].name == name) { ++ch.perClass[i].count; return; }
    if (ch.kinds >= kChainClassKinds) { ch.kindsOverflow = true; return; }
    ch.perClass[ch.kinds].name = name; ch.perClass[ch.kinds].count = 1; ++ch.kinds;
}
static void auditChains(Run& r) {
    chainCount = 0; chainOverflow = false;
    const unsigned pageEnd = r.from + r.emitted;
    for (unsigned id = 0; id < nodeCount && id < kMaxVisit; ++id) {
        const Node& part = nodes[id];
        if (part.leaf || !classes[part.cls].rowOk || strcmp(classes[part.cls].name, kMidiPartClass)) continue;
        if (chainCount >= kMaxChains) { chainOverflow = true; break; }
        Chain& ch = chains[chainCount++];
        rc::resetInPlace(ch); ch.partNode = static_cast<int>(id);
        uintptr_t head = 0, tail = 0;
        if (!rdv(part.base + kPartFirstEvent, head) || !rdv(part.base + kPartLastEvent, tail)) { ch.stop = "part_links_unreadable"; continue; }
        if (!head) { ch.complete = !tail; ch.stop = tail ? "first_null_last_set" : "empty_part"; continue; }
        uintptr_t prev = 0, at = head;
        for (;;) {
            if (ch.walked >= kMaxChainEvents) { ch.stop = "chain_bound"; break; }
            const int c = chainObject(at);
            if (c < 0) { ch.stop = "link_target_not_a_validated_object"; break; }
            const ClassInfo& ec = classes[c];
            if (!ec.rowOk || !eventRole(ec.row->role)) { ch.stop = "link_target_not_an_event_row"; ch.stoppedAtClass = ec.name; break; }
            uintptr_t ep = 0, eo = 0, en = 0;
            if (!rdv(at + kEventPrev, ep) || !rdv(at + kEventOwner, eo) || !rdv(at + kEventNext, en)) { ch.stop = "event_links_unreadable"; ch.stoppedAtClass = ec.name; break; }
            if (ep != prev) { ch.stop = "previous_link_mismatch"; ch.stoppedAtClass = ec.name; break; }
            if (eo != part.base) { ch.stop = "owner_is_not_this_part"; ch.stoppedAtClass = ec.name; break; }
            ++ch.walked; countChainClass(ch, ec.name);
            const int seen = visited(at);
            if (seen >= 0) { ++ch.discovered; if (static_cast<unsigned>(seen) >= r.from && static_cast<unsigned>(seen) < pageEnd) ++ch.inPage; }
            if (at == tail) { if (en) ch.stop = "last_event_has_next"; else { ch.complete = true; ch.stop = "last_event_reached"; } break; }
            if (!en) { ch.stop = "null_next_before_last_event"; break; }
            prev = at; at = en;
        }
        if (!strcmp(ch.stop, "chain_bound") && !r.truncated) r.truncated = "event_chain_cut_at_bound";
    }
    // the part shape describes a part's events: a chain longer than what the walk discovered (no page cut, no other
    // truncation) says so instead of looking complete
    if (r.shape == kPart && !r.truncated && r.nextFrom < 0)
        for (unsigned i = 0; i < chainCount && i < kMaxChains; ++i)
            if (chains[i].discovered < chains[i].walked) { r.truncated = "event_chain_not_fully_discovered"; break; }
}
static void emitChains(FILE* f) {
    fprintf(f, ",\"event_chains\":{\"layout\":{\"part_first\":%u,\"part_last\":%u,\"next\":%u,\"previous\":%u,\"owner\":%u,\"source\":\"R6 live observation replies, not host-verified\"},"
               "\"max_parts\":%u,\"max_events\":%u,\"parts_overflow\":%s,\"parts\":[",
            kPartFirstEvent, kPartLastEvent, kEventNext, kEventPrev, kEventOwner, kMaxChains, kMaxChainEvents, jb(chainOverflow));
    for (unsigned i = 0; i < chainCount && i < kMaxChains; ++i) {
        const Chain& ch = chains[i];
        if (i) fputc(',', f);
        fprintf(f, "{\"part_node\":%d,\"chain_complete\":%s,\"events_walked\":%u,\"events_discovered\":%u,\"events_in_page\":%u,\"stop\":",
                ch.partNode, jb(ch.complete), ch.walked, ch.discovered, ch.inPage);
        js(f, ch.stop); fputs(",\"stopped_at_class\":", f); js(f, ch.stoppedAtClass);
        fputs(",\"per_class\":{", f);
        for (unsigned k = 0; k < ch.kinds && k < kChainClassKinds; ++k) { if (k) fputc(',', f); js(f, ch.perClass[k].name); fprintf(f, ":%u", ch.perClass[k].count); }
        fprintf(f, "},\"per_class_overflow\":%s}", jb(ch.kindsOverflow));
    }
    fputs("]}", f);
}

// ── anchors: registry -> active root -> root primary -> track list (the census's pinned layout, gated) ─────────
struct Anchors {
    bool ok = false, latch = false; const char* error = "not_read"; Registry* g = nullptr;
    uintptr_t rootPrimary = 0, trackList = 0; unsigned trackCount = 0; bool trackListComplete = false;
    uintptr_t tracks[kMaxCensus] = {}; const calls::CallTarget* trackEntry[kMaxCensus] = {};   // stack-bound: filled while trackCount < kMaxCensus; opObserve indexes it by i < trackCount && i < kMaxCensus, or by q.track after q.track < trackCount && q.track < kMaxCensus
};
static Anchors anchors;
static void readAnchors(Anchors& a) {
    a.ok = false; a.latch = false; a.error = "not_read"; a.rootPrimary = a.trackList = 0; a.trackCount = 0; a.trackListComplete = false;
    if (!a.g->activeRoot) { a.error = "no_current_project"; return; }
    a.rootPrimary = a.g->activeRoot - cg::kRootInPrimary;
    if (!gateOk(a.rootPrimary, "root.primary.slot70(internal,memory getter)", false)) { a.error = "anchor_gate_refused"; a.latch = true; return; }
    if (!rdv(a.rootPrimary + cg::kTrackListInRootPrimary, a.trackList) || !objectAddressOk(a.trackList)) { a.error = "track_list_unreadable"; a.latch = true; return; }
    if (!gateOk(a.trackList, "trackList.accessorFactory(internal)", false)) { a.error = "anchor_gate_refused"; a.latch = true; return; }
    if (!gateBody("trackList.accessorCtor") || !gateImageVtable("iterator.primary.next(internal)") || !gateImageVtable("iterator.next")) {
        a.error = "track_list_layout_code_differs"; a.latch = true; return;
    }
    uintptr_t node = 0;
    if (!rdv(a.trackList + cg::kListHead, node)) { a.error = "track_list_head_unreadable"; a.latch = true; return; }
    while (node) {
        if (a.trackCount >= kMaxCensus) { a.error = "track_list_longer_than_bound"; a.ok = true; return; }
        for (unsigned i = 0; i < a.trackCount; ++i) if (a.tracks[i] == node) { a.error = "track_list_cycle"; a.latch = true; return; }
        uintptr_t next = 0, gvt = 0;
        if (!objectAddressOk(node) || !rdv(node + cg::kNodeNext, next) || !rdv(node + cg::kChildGenericInNode, gvt)) { a.error = "track_list_node_unreadable"; a.latch = true; return; }
        a.tracks[a.trackCount] = node; a.trackEntry[a.trackCount] = cg::childClassByGenericVtable(state.base, gvt);
        ++a.trackCount; node = next;
    }
    a.trackListComplete = true; a.ok = true; a.error = nullptr;
}

// ── request grammar: inspect_object_graph:<shape>[:track=<n>][:part=<n>][:from=<n>] (decimal, <= 99999) ────────
struct Request { Shape shape = kShapeCount; long track = -1, part = -1, from = 0; const char* error = nullptr; };
static Request parse(const char* arg) {
    Request q;
    if (!arg || *arg != ':') { q.error = "observation_shape_required"; return q; }
    ++arg;
    size_t len = 0; while (arg[len] && arg[len] != ':') ++len;
    for (unsigned s = 0; s < kShapeCount; ++s) if (strlen(kShapeNames[s]) == len && !strncmp(arg, kShapeNames[s], len)) q.shape = static_cast<Shape>(s);
    if (q.shape == kShapeCount) { q.error = "observation_shape_not_in_whitelist"; return q; }
    const char* p = arg + len;
    bool seenTrack = false, seenPart = false, seenFrom = false;
    while (*p == ':') {
        ++p;
        long* target = nullptr; bool* seen = nullptr;
        if (!strncmp(p, "track=", 6)) { target = &q.track; seen = &seenTrack; p += 6; }
        else if (!strncmp(p, "part=", 5)) { target = &q.part; seen = &seenPart; p += 5; }
        else if (!strncmp(p, "from=", 5)) { target = &q.from; seen = &seenFrom; p += 5; }
        else { q.error = "observation_argument_not_in_grammar"; return q; }
        if (*seen) { q.error = "observation_argument_repeated"; return q; }
        *seen = true;
        long v = 0; unsigned digits = 0;
        while (*p >= '0' && *p <= '9') { if (++digits > 5) { q.error = "observation_index_out_of_range"; return q; } v = v * 10 + (*p - '0'); ++p; }
        if (!digits) { q.error = "observation_index_not_decimal"; return q; }
        *target = v;
    }
    if (*p) { q.error = "observation_request_malformed"; return q; }
    const bool needTrack = q.shape == kTrack || q.shape == kPart;
    if (needTrack != seenTrack) { q.error = needTrack ? "observation_shape_requires_track" : "observation_shape_takes_no_track"; return q; }
    if ((q.shape == kPart) != seenPart) { q.error = q.shape == kPart ? "observation_shape_requires_part" : "observation_shape_takes_no_part"; return q; }
    if (seenFrom && q.shape == kAnchors) { q.error = "observation_shape_takes_no_from"; return q; }
    return q;
}

static void emitClasses(Out& o) {
    o.s(",\"classes\":[");
    bool comma = false; bool slotsSkippedForSize = false;
    for (unsigned i = 0; i < classCount && i < kMaxClasses; ++i) {
        const ClassInfo& c = classes[i];
        if (!c.described && !c.referenced) continue;
        if (comma) o.s(","); comma = true;
        o.f("{\"c\":%u,\"class\":", i); o.str(c.name); o.f(",\"this_offset\":%u,\"vtable_rva\":", c.thisOffset); o.hex(c.vt - state.base);
        o.s(",\"table_role\":"); o.str(c.row ? roleName(c.row->role) : nullptr);
        o.f(",\"rtti_matches_table\":%s,\"described\":%s", jb(c.rowOk), jb(c.described));
        if (!c.described) { o.s("}"); continue; }
        // over the budget: the slot scan is skipped (reported), the objects already walked are kept; this does not mark
        // the object walk truncated (no object is missing), so `truncated`/`next_from` keep their meaning
        // size: one class's slots + getters is < 4 KB; below that much room the slot scan is skipped (reported), so the
        // class section can never overflow the reply buffer (objects <= kSizeBudget, headers < 128 x ~400 bytes)
        if (o.n + 4096 > kOutCapacity) { slotsSkippedForSize = true; o.s(",\"slots\":null}"); continue; }
        // Slot targets (RVA numbers) and the decoded trivial accessors among the first kGetterSlots slots.
        o.s(",\"slots\":{");
        bool sc = false;
        char getters[2048] = {}; size_t gl = 0;
        for (unsigned s = 0; s < kGetterSlots; ++s) {
            uintptr_t t = 0;
            if (!rdv(c.vt + 8ull * s, t) || rc::imageClass(state.report.image, t) != rc::AddressClass::ImageCode) continue;
            static const unsigned kListed[] = {0, 1, 2, 3, 26, 27, 28, 29, 30, 31, 43, 55, 70};
            bool listed = false; for (unsigned x : kListed) listed = listed || x == s;
            if (listed) { if (sc) o.s(","); sc = true; o.f("\"%u\":", s); o.hex(t - state.base); }
            char g[48] = {};
            if (decodeGetter(t, g, sizeof(g))) {
                const int k = snprintf(getters + gl, sizeof(getters) - gl, "%s\"%u\":\"%s\"", gl ? "," : "", s, g);
                if (k > 0 && gl + static_cast<size_t>(k) < sizeof(getters)) gl += static_cast<size_t>(k);
            }
        }
        o.s("},\"getters\":{"); o.s(getters); o.s("}}");
    }
    o.f("],\"slots_skipped_for_size\":%s", jb(slotsSkippedForSize));
}

// R6-N7 (review R5-V5 F4, my call): the test-project marker. The track/part shapes describe raw bytes of event
// objects; they run only in a project carrying a root track named exactly this (the observation test project's
// Chinese MIDI track, results/r6-native/tools/test_project_spec.json). A path basename is not available from memory
// without an unproven layout; a track name is (the census's gated name read, no host call).
static const wchar_t kTestProjectMarker[] = L"观测MIDI";   // 观测MIDI
// R7-N8 (review R6-V6 G6): why each root track is not the marker, so a copy whose name was stored narrow under another
// code page, a renamed track or an unreadable name node can be told apart. Names themselves are never emitted.
constexpr unsigned kMarkerWhyEmitted = 64;
struct MarkerTrack { const char* why = nullptr; bool narrow = false; uint32_t length = 0; };
static MarkerTrack markerTracks[kMaxCensus];   // stack-bound: indexed by i < anchors.trackCount && i < kMaxCensus (opObserve's marker loop and emitMarker)
static unsigned markerTrackCount = 0;
static void emitMarker(FILE* f, int markerTrack, unsigned checked) {
    fputs("{\"required_for_shapes\":[\"track\",\"part\"],\"track_name\":\"\\u89c2\\u6d4bMIDI\",\"found_at_track\":", f);
    if (markerTrack >= 0) fprintf(f, "%d", markerTrack); else fputs("null", f);
    fprintf(f, ",\"tracks_checked\":%u", checked);
    if (markerTrack < 0) {
        fprintf(f, ",\"narrow_names_converted_with_code_page\":%u,\"tracks\":[", GetACP());
        for (unsigned i = 0; i < markerTrackCount && i < kMaxCensus && i < kMarkerWhyEmitted; ++i) {
            const MarkerTrack& t = markerTracks[i];
            if (i) fputc(',', f);
            fprintf(f, "{\"index\":%u,\"why\":", i); js(f, t.why ? t.why : "not_checked");
            if (t.why && !strcmp(t.why, "name_differs")) fprintf(f, ",\"stored\":\"%s\",\"length\":%u", t.narrow ? "narrow" : "wide", t.length);
            fputc('}', f);
        }
        fprintf(f, "],\"tracks_listed_max\":%u", kMarkerWhyEmitted);
    }
    fputc('}', f);
}

}  // namespace obs

// The operation. Level 0 (memory), enabled on the exact 16 identity after the self-check, latched or not.
static void opObserve(FILE* f, const char* op) {
    using namespace obs;
    const unsigned long long callsBefore = state.hostCalls;
    const Request q = parse(op + host_profile::operationNameLength(op));
    if (q.error) {
        fputs("\"ok\":false,\"error\":", f); js(f, q.error);
        fputs(",\"executed\":false,\"grammar\":\"inspect_object_graph:<anchors|root_tracks|track|part>[:track=<n>][:part=<n>][:from=<n>] (decimal indices only; no address is accepted)\"}", f);
        return;
    }
    // R6-N7 (review R5-V5 §3): after a fault or a C++ exception during a HOST CALL the host may be inconsistent: the
    // observation is refused for the rest of the process (an identity latch keeps it: the anchors are re-gated on
    // every request).
    if (state.processLatched || state.hostFault) {
        fputs("\"ok\":false,\"read_only\":true,\"observation\":true,\"executed\":false,\"host_calls_this_request\":0,\"error\":\"observation_refused_after_host_fault_or_exception\",\"latched\":true}", f);
        return;
    }
    // R6-N7 (review R5-V5 F2): deferred like the census while the host is busy (modal dialog, menu, drag, nested or
    // sent message, shutdown; at a raised level also the per-tick project-list stability): "host_busy", nothing read,
    // no latch. At level 0 (no per-tick signature) the project list is instead compared before and after the walk,
    // and a change discards the reply as host_busy (below).
    if (const char* busy = state.sigTicks >= 2 ? hostBusyReason() : hostUiBusyReason()) { state.lastBusy = busy; ++state.busyDeferrals; emitBusy(f); return; }
    ++state.observations; noteActivity();   // R5-N6 (R2)
    gateLogReset();
    // R7-N8 (review R6-V6 G5): the project-list signature is taken FIRST, before the registry the walk uses, so a change
    // between the two reads is also caught by the before/after comparison below (R6 read the registry, then sigBefore).
    const RegistrySignature sigBefore = readSignature();
    static Registry g;
    if (!guardedRegistry(g)) {
        if (g.identityMismatch) latch("4_registry", g.error);
        fputs("\"ok\":false,\"read_only\":true,\"observation\":true,\"host_calls_this_request\":0,\"error\":", f); js(f, g.error ? g.error : "registry_unavailable");
        fprintf(f, ",\"latched\":%s}", jb(g.identityMismatch)); return;
    }
    anchors.g = &g;
    Run r; r.shape = q.shape; r.from = q.from >= 0 ? static_cast<unsigned>(q.from) : 0u;
    QueryPerformanceFrequency(&r.freq); QueryPerformanceCounter(&r.t0);
    Out o;
    const char* error = nullptr; long startTrack = -1; int partNode = -1;
    int markerTrack = -1; unsigned markerChecked = 0;
    auto walk = [&] {
        classCount = 0; classOverflow = false; nodeCount = 0; refusedPointers = 0; userRangeFreeNumbers = 0; tornObjects = 0; tornFields = 0;
        markerTrackCount = 0;   // R7-N8 (G6): no per-track reason of an earlier request is reported
        chainCount = 0; chainOverflow = false;   // R8-N9: no chain of an earlier request is reported
        memset(visitKey, 0, sizeof(visitKey));
        readAnchors(anchors);
        if (!anchors.ok) { error = anchors.error; return; }
        // R6-N7 (review R5-V5 F4): the TEST PROJECT MARKER. The shapes that read event content (track, part) run only
        // when a root track is named exactly kTestProjectMarker (the spec's Chinese MIDI track), read from memory by
        // the census's own name read (no host call). The observation never latches on this read.
        static NameRead marker;
        markerTrackCount = 0;
        for (unsigned i = 0; i < anchors.trackCount && i < kMaxCensus && markerTrack < 0; ++i) {
            MarkerTrack& mt = markerTracks[i]; rc::resetInPlace(mt); markerTrackCount = i + 1;   // R7-N8 (G6)
            if (!anchors.trackEntry[i]) { mt.why = "track_class_not_in_call_table"; continue; }
            ++markerChecked;
            if (!readTrackName(anchors.tracks[i], anchors.trackEntry[i]->rttiClass, marker)) { mt.why = marker.why ? marker.why : "name_unreadable"; continue; }
            if (!wcscmp(marker.text, kTestProjectMarker)) { markerTrack = static_cast<int>(i); mt.why = "marker"; continue; }
            mt.why = "name_differs"; mt.narrow = !marker.wide; mt.length = marker.length;
        }
        gateLogReset();
        // R9-N10 (Neon B6): root_tracks dumps per-track heap fields too: the test-project marker is required for it as well
        if ((q.shape == kTrack || q.shape == kPart || q.shape == kRootTracks) && markerTrack < 0) { error = "test_project_marker_track_not_found"; return; }
        o.s("\"objects\":[");
        const size_t budgetStart = o.n;
        if (q.shape == kAnchors) {
            r.followMask = 0; r.from = 0;
            uintptr_t vt = 0; int c = -1;
            if (rdv(anchors.rootPrimary, vt) && (c = classOf(vt)) >= 0) { const int id = addNode(r, anchors.rootPrimary, c, 0, -1, 0, -1, false); if (id >= 0) nodes[id].start = true; }
            if (rdv(anchors.trackList, vt) && (c = classOf(vt)) >= 0) addNode(r, anchors.trackList, c, 1, 0, static_cast<uint32_t>(cg::kTrackListInRootPrimary), -1, false);
            bfs(r, o, budgetStart);
        } else if (q.shape == kRootTracks) {
            r.followMask = 0;
            for (unsigned i = 0; i < anchors.trackCount && i < kMaxCensus; ++i) {
                uintptr_t vt = 0; int c = -1;
                if (!rdv(anchors.tracks[i], vt) || (c = classOf(vt)) < 0) { error = "track_node_class_unreadable"; return; }
                if (addNode(r, anchors.tracks[i], c, 0, -1, 0, -1, false) < 0) break;
            }
            bfs(r, o, budgetStart);
        } else {
            startTrack = q.track;
            if (q.track >= static_cast<long>(anchors.trackCount) || q.track >= static_cast<long>(kMaxCensus)) { error = "observation_track_index_out_of_range"; return; }
            const uintptr_t t = anchors.tracks[q.track];
            uintptr_t vt = 0; int c = -1;
            if (!rdv(t, vt) || (c = classOf(vt)) < 0) { error = "track_node_class_unreadable"; return; }
            if (!classes[c].rowOk || classes[c].row->role != ho::Role::Track) { error = "track_class_not_in_observation_table"; return; }
            r.followMask = roleBit(ho::Role::Container) | roleBit(ho::Role::Part); r.leaves = true;
            const int id = addNode(r, t, c, 0, -1, 0, -1, false);
            if (id >= 0) nodes[id].start = true;
            if (q.shape == kTrack) { bfs(r, o, budgetStart); auditChains(r); return; }   // R8-N9: + chain audit
            // part: phase 1 = the track traversal (same rules, same order) until part `q.part` is discovered
            r.emit = false; r.stopAtPart = static_cast<int>(q.part);
            bfs(r, o, budgetStart);
            if (r.foundPart < 0) { error = r.truncated ? "observation_part_not_reached_within_bounds" : "observation_part_index_out_of_range"; return; }
            partNode = r.foundPart;
            const Node part = nodes[partNode];
            const unsigned partsSeen = r.parts;
            // phase 2: a fresh traversal from the part (Container + Event; parts are not followed)
            nodeCount = 0; memset(visitKey, 0, sizeof(visitKey));
            Run r2; r2.shape = kPart; r2.from = r.from; r2.freq = r.freq; r2.t0 = r.t0;
            r2.followMask = roleBit(ho::Role::Container) | roleBit(ho::Role::Event); r2.leaves = true;
            // R9-N10 (R8-V8 N3): the requested part's MMidiPart (its +88, a validated object of that exact class and RTTI);
            // when it cannot be resolved the value 1 makes every event-leaf link fail closed (never followed).
            { uintptr_t mp = 0, mvt = 0; int mc = -1;
              r2.requestPart = (rdv(part.base + 88, mp) && objectAddressOk(mp) && rdv(mp, mvt) && (mc = classOf(mvt)) >= 0 && classes[mc].rowOk && !classes[mc].thisOffset &&
                                !strcmp(classes[mc].name, kMidiPartClass)) ? mp : 1; }
            const int pid = addNode(r2, part.base, part.cls, 0, -1, 0, -1, false);
            if (pid >= 0) { nodes[pid].start = true; nodes[pid].partIndex = static_cast<int>(q.part); }
            r2.parts = partsSeen;
            bfs(r2, o, budgetStart);
            auditChains(r2);   // R8-N9
            r = r2;
        }
    };
    // The class section (slot targets + decoded getters) reads vtables and code bytes too: it runs inside the SAME
    // guard and region cache as the walk, and inside the time accounting (elapsed is taken after it).
    auto body = [&] {
        NativeRegionCacheScope regions;
        walk();
        if (!error && !o.overflow) { o.s("]"); emitClasses(o); }
    };
    const bool guarded = H16_GUARD(body, "host16_read_chain_observation");
    const unsigned long long elapsed = elapsedUs(r);
    const RegistrySignature sigAfter = readSignature();
    const bool stable = sameSignature(sigBefore, sigAfter);
    // R6-N7 (F2): the project list changed while the graph was walked (load / close / switch in progress): what was
    // read may mix two projects -> the reply is discarded as host_busy, nothing latched (whatever the walk found).
    if (!stable) { state.lastBusy = "project_list_changed_during_observation"; ++state.busyDeferrals; emitBusy(f); return; }
    if (!guarded || error || o.overflow) {
        const char* why = !guarded ? "read_chain_guarded_read_fault" : error ? error : "observation_output_overflow";
        // R6-N7 (F2): an anchor gate failure latches only on a project list that was stable across the walk (an
        // unstable one returned host_busy above, before this point).
        const bool anchorFailure = guarded && error && anchors.latch && !anchors.ok && stable;
        if (anchorFailure) latch("observation_anchors", anchors.error);
        fputs("\"ok\":false,\"read_only\":true,\"observation\":true,\"host_verified_on_build\":false,\"error\":", f); js(f, why);
        fprintf(f, ",\"latched\":%s,\"latched_by_this_request\":%s,\"project_list_stable_across_walk\":%s,\"host_calls_this_request\":%llu,\"track_count\":%u",
                jb(state.latchedForGood()), jb(anchorFailure), jb(stable), state.hostCalls - callsBefore, anchors.ok ? anchors.trackCount : 0u);
        fputs(",\"test_project_marker\":", f); emitMarker(f, markerTrack, markerChecked);
        fputs(",\"gate\":", f); emitGateLog(f, true); fputs("}", f);   // R6-N7 (F3): no object address in this reply
        return;
    }
    // outBuf holds "objects":[...],"classes":[...] (closed inside the guard)
    if (o.overflow) { fputs("\"ok\":false,\"read_only\":true,\"observation\":true,\"error\":\"observation_output_overflow\",\"host_calls_this_request\":0}", f); return; }
    fprintf(f, "\"ok\":true,\"read_only\":true,\"observation\":true,\"memory_only\":true,\"host_calls_this_request\":%llu,\"host_writes\":0,\"host_verified_on_build\":false,\"shape\":",
            state.hostCalls - callsBefore);
    js(f, kShapeNames[q.shape]);
    fprintf(f, ",\"args\":{\"track\":%ld,\"part\":%ld,\"from\":%ld}", q.track, q.part, q.from);
    // R6-N7 (F4): what the reply contains, stated where the operator sees it first.
    fputs(",\"test_project_marker\":", f); emitMarker(f, markerTrack, markerChecked);
    // R7-N8 (G3): the R6 text ("unknown classes 64 bytes; never past the object") was not true for small unknown objects.
    fputs(",\"content\":{\"raw_heap_bytes\":true,\"window\":\"a table-class object up to its class size (sized delete of that exact vtable in the 16 exe, whole qwords, at most 1024); an object of unknown size (unknown class, or table class without a size) only its vtable pointer; an event-leaf class (MMidiEvent-derived, not expanded) its MMidiEvent base window of 152 bytes; never past the object\","
          "\"media_and_path_holder_classes\":\"never read\",\"p96\":\"event objects: channel byte +96 and pitch/controller word +98 as numbers; the qword at +96 is withheld (or its pointer category): byte 97 and bytes 100..103 never emitted\",\"addresses\":\"none (objects numbered; image RVAs; unvalidated pointers by category)\",\"keep_in_lab\":true}", f);
    fprintf(f, ",\"limits\":{\"max_depth\":%u,\"max_discovered\":%u,\"max_emitted\":%u,\"max_leaves\":%u,\"max_classes\":%u,\"max_field_edges\":%u,\"max_vector_elements\":%u,"
               "\"size_budget_bytes\":%zu,\"window_max\":%u,\"window_leaf\":%u,\"window_event_leaf\":%u,\"max_chain_parts\":%u,\"max_chain_events\":%u}",
            kMaxDepth, kMaxVisit, kMaxEmit, kMaxLeaves, kMaxClasses, kMaxFieldEdges, kMaxVectorElements, kSizeBudget, kWindowKnown, kWindowLeaf,
            ho::kEventBaseWindow & ~7u, kMaxChains, kMaxChainEvents);   // R8-N9
    fprintf(f, ",\"anchors\":{\"project_present\":true,\"track_count\":%u,\"track_list_complete\":%s,\"tracks\":[", anchors.trackCount, jb(anchors.trackListComplete));
    for (unsigned i = 0; i < anchors.trackCount && i < kMaxCensus; ++i) {
        if (i) fputc(',', f);
        fprintf(f, "{\"index\":%u,\"class\":", i); js(f, anchors.trackEntry[i] ? anchors.trackEntry[i]->rttiClass : nullptr);
        fprintf(f, ",\"in_call_table\":%s}", jb(anchors.trackEntry[i] != nullptr));
    }
    fputs("]}", f);
    fprintf(f, ",\"stats\":{\"discovered\":%u,\"emitted\":%u,\"from\":%u,\"next_from\":", nodeCount, r.emitted, r.from);
    if (r.nextFrom >= 0) fprintf(f, "%d", r.nextFrom); else fputs("null", f);
    fputs(",\"truncated\":", f); js(f, r.truncated);
    fprintf(f, ",\"leaves\":%u,\"parts_discovered\":%u,\"max_depth_reached\":%u,\"depth_refused\":%u,\"visit_refused\":%u,\"cycles_or_repeats_skipped\":%u,"
               "\"refused_pointers\":%llu,\"user_range_numbers_in_free_space\":%llu,\"torn_objects\":%llu,\"torn_fields\":%llu,"
               "\"classes\":%u,\"class_table_full\":%s,\"elapsed_us\":%llu,\"bytes\":%zu,\"registry_stable\":%s}",
            r.leafCount, r.parts, r.maxDepth, r.depthRefused, r.visitRefused, r.cyclesSkipped, refusedPointers, userRangeFreeNumbers, tornObjects, tornFields,
            classCount, jb(classOverflow), elapsed, o.n, jb(stable));
    fputc(',', f);
    fwrite(outBuf, 1, o.n, f);
    emitChains(f);   // R8-N9: per part: chain_complete, events_walked, stopped_at_class (empty for anchors / root_tracks)
    fputs("}", f);
}
