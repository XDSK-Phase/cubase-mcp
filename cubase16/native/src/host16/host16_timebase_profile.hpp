#pragma once
// R14-A (2026-12-21): TIME BASE profile of Cubase 16.0.5.174 -- data only (RVAs, offsets, short byte pins, body digests).
// Source: static reading of the 16 exe FILE (results/r14-timebase/tools/derive_timebase16.py -> timebase_pins16.json;
// R12-S5 design.md section 1, only its HIGH rows; the one MEDIUM row, the collection link [T+0x58], is upgraded here by
// code: the host's own slot 6 reads `mov rdx,[rdi-0x150]` (= [T+0x58]) at 0x2770219 and passes it to the tempo-map
// accessor, and the recompute 0x2772e30 starts `mov rsi,[rcx+0x58]; test dword [rsi+0x50],0x200`; both pinned below).
// Nothing here is called. Every row is checked in the LIVE image before a field it justifies is read.
//
// CLASS ROWS FOR THE INTEGRATOR (owned by the class-table implementer, NOT added to host16_observation_classes.hpp by
// R14-A; the timebase read checks these vtables + RTTI itself, kClassRows below):
//   MTempoTrackEvent      0x4475ca8 @0, 0x44761a0 @0x20, 0x44762b0 @0x40, 0x4476318 @0x1a8, 0x4476380 @0x1b0  size 448
//   MTempoTrackNode       0x44767f0 @0                                                                       (size: generic dtor)
//   MEventArray           0x4469ab0 @0 (embedded at MTempoTrackNode + 0x98)
//   MTempoEvent           0x44757b0 @0, 0x4475b58 @0x20, 0x4475c68 @0x40                                     size 104
//   MSignatureTrackEvent  0x4473d40 @0, 0x4474210 @0x20, 0x4474320 @0x40, 0x4474388 @0x1a8, 0x44743f8 @0x1b0  size 440
//   MSignatureTrackNode   0x4474470 @0                                                                       (size: generic dtor)
//   MTimeSignatureEvent   0x4473850 @0, 0x4473bf8 @0x20, 0x4473d08 @0x40                                     size 96
#include <cstdint>

namespace host16_timebase_profile {
struct ClassRow { const char* rtti; uint32_t thisOffset; uintptr_t vtableRva; };
static constexpr const char kTempoTrack[] = ".?AVMTempoTrackEvent@Steinberg@@";
static constexpr const char kTempoNode[] = ".?AVMTempoTrackNode@Steinberg@@";
static constexpr const char kEventArray[] = ".?AVMEventArray@Steinberg@@";
static constexpr const char kTempoEvent[] = ".?AVMTempoEvent@Steinberg@@";
static constexpr const char kSigTrack[] = ".?AVMSignatureTrackEvent@Steinberg@@";
static constexpr const char kSigNode[] = ".?AVMSignatureTrackNode@Steinberg@@";
static constexpr const char kSigEvent[] = ".?AVMTimeSignatureEvent@Steinberg@@";
static constexpr const char kRoot[] = ".?AVMRoot@Steinberg@@";

// ── tempo owner T = [root + 0x60] (root slot 13 0x2758c60: mov rdx,[rcx+60h]; ... lea rax,[rdx+1A8h]) ──
constexpr uintptr_t kTempoTrackVt0 = 0x4475ca8, kTempoTrackVt20 = 0x44761a0, kTempoTrackVt40 = 0x44762b0, kTempoTrackVtMap = 0x4476318, kTempoTrackVtMap2 = 0x4476380;
constexpr uint32_t kTempoInRoot = 0x60, kSigInRoot = 0x68;          // root interface (MRoot @152) + 0x60 / + 0x68
constexpr uint32_t kMapInTrack = 0x1a8, kMap2InTrack = 0x1b0;       // MI bases of the owner (the converter interface)
constexpr uint32_t kFixedBpmInTrack = 0x1b8, kFixedFlagInTrack = 0x1bc;   // = map + 0x10 (f32 BPM) / map + 0x14 (byte; nonzero = fixed)
constexpr uint32_t kNodeInTrack = 0x58;                             // C = [T + 0x58] (both owners: slot 70 0x1d8fc50 = mov rax,[rcx+58h]; ret)
// ── tempo collection C (MTempoTrackNode) ──
constexpr uintptr_t kTempoNodeVt = 0x44767f0, kEventArrayVt = 0x4469ab0;
constexpr uint32_t kCacheFlagsInNode = 0x50; constexpr uint32_t kCacheValidBit = 0x200;   // [C+0x50] & 0x200: cumulative seconds valid
constexpr uint32_t kArrayInNode = 0x98, kCountInNode = 0xb4, kDataInNode = 0xb8;           // MEventArray at +0x98: count [+0x1c], data [+0x20]
// ── MTempoEvent ──
constexpr uintptr_t kTempoEventVt0 = 0x44757b0, kTempoEventVt20 = 0x4475b58, kTempoEventVt40 = 0x4475c68;
constexpr uint32_t kTempoEventSize = 104;
constexpr uint32_t kEvNext = 0x10, kEvSpq = 0x48, kEvSec = 0x50, kEvTick = 0x58, kEvType = 0x60;
// ── signature owner S = [root + 0x68]; node N = [S + 0x58] (MSignatureTrackNode); list head +0xb0, tail +0xb8 ──
constexpr uintptr_t kSigTrackVt0 = 0x4473d40, kSigTrackVt20 = 0x4474210, kSigTrackVt40 = 0x4474320, kSigTrackVtMap = 0x4474388, kSigTrackVtMap2 = 0x44743f8;
constexpr uintptr_t kSigNodeVt = 0x4474470;
constexpr uint32_t kSigHead = 0xb0, kSigTail = 0xb8;
constexpr uintptr_t kSigEventVt0 = 0x4473850, kSigEventVt20 = 0x4473bf8, kSigEventVt40 = 0x4473d08;
constexpr uint32_t kSigEventSize = 96;
constexpr uint32_t kLinkNext = 0x10, kLinkPrev = 0x18, kLinkOwner = 0x38;   // CmIDLink (the 16 midi read's +16 / +24 / +56)
constexpr uint32_t kSigBar = 0x48, kSigNum = 0x50, kSigDen = 0x52, kSigSub1 = 0x54;
// ── root ──
constexpr uintptr_t kRootVt = 0x4472130; constexpr uint32_t kRootThisOffset = 152;

static constexpr ClassRow kClassRows[] = {
    {kTempoTrack, 0, kTempoTrackVt0}, {kTempoTrack, 0x20, kTempoTrackVt20}, {kTempoTrack, 0x40, kTempoTrackVt40}, {kTempoTrack, 0x1a8, kTempoTrackVtMap}, {kTempoTrack, 0x1b0, kTempoTrackVtMap2},
    {kTempoNode, 0, kTempoNodeVt}, {kEventArray, 0, kEventArrayVt},
    {kTempoEvent, 0, kTempoEventVt0}, {kTempoEvent, 0x20, kTempoEventVt20}, {kTempoEvent, 0x40, kTempoEventVt40},
    {kSigTrack, 0, kSigTrackVt0}, {kSigTrack, 0x20, kSigTrackVt20}, {kSigTrack, 0x40, kSigTrackVt40}, {kSigTrack, 0x1a8, kSigTrackVtMap}, {kSigTrack, 0x1b0, kSigTrackVtMap2},
    {kSigNode, 0, kSigNodeVt},
    {kSigEvent, 0, kSigEventVt0}, {kSigEvent, 0x20, kSigEventVt20}, {kSigEvent, 0x40, kSigEventVt40},
};
constexpr unsigned kClassRowCount = sizeof(kClassRows) / sizeof(kClassRows[0]);

// ── slot pins: vtable slot -> target RVA (the target's bytes are pinned below or by a body digest) ──
struct SlotPin { const char* id; uintptr_t vtable; unsigned slot; uintptr_t target; };
static constexpr SlotPin kSlotPins[] = {
    {"root.slot13.tempo_owner", kRootVt, 13, 0x2758c60}, {"root.slot14.signature_owner", kRootVt, 14, 0x2758bd0},
    {"tempo_owner.slot70.node", kTempoTrackVt0, 70, 0x1d8fc50}, {"signature_owner.slot70.node", kSigTrackVt0, 70, 0x1d8fc50},
    {"tempo_map.slot6.t2s", kTempoTrackVtMap, 6, 0x27701b0}, {"tempo_map.slot5.s2t", kTempoTrackVtMap, 5, 0x2771610},
    {"event_array.slot26.count", kEventArrayVt, 26, 0x15eb9a0}, {"event_array.slot33.at", kEventArrayVt, 33, 0x1653970},
    {"tempo_event.iface.slot3.bpm", kTempoEventVt40, 3, 0x276e2c0}, {"tempo_event.iface.slot5.type", kTempoEventVt40, 5, 0x15c4520},
    {"signature_event.iface.slot3.numerator", kSigEventVt40, 3, 0x2765e50}, {"signature_event.iface.slot4.denominator", kSigEventVt40, 4, 0x2765700},
    {"signature_owner.slot19.bar_math", kSigTrackVt0, 19, 0x2764d90},
};
constexpr unsigned kSlotPinCount = sizeof(kSlotPins) / sizeof(kSlotPins[0]);

// ── byte pins (<= 26 bytes each): the single instructions that establish each offset this replica reads ──
struct BytePin { const char* id; uintptr_t rva; const char* hex; };
static constexpr BytePin kBytePins[] = {
    {"root.slot13: [root+0x60]+0x1a8", 0x2758c60, "15:45e2037e7a076490728f88bea3cc377b5d534a278e0af46af7863c6b3a8718e8"},
    {"root.slot14: [root+0x68]+0x1a8", 0x2758bd0, "15:e9db19e678330dc143a96c4edd9e97f30118ec3ebad9a505c2568477f224eec9"},
    {"owner.slot70: mov rax,[rcx+58h]", 0x1d8fc50, "05:091f5e45f0be74d7ee4478154027e057c5c9d8b9d8f3ce62e44700ee355c23de"},
    {"t2s: cmp byte [map+14h],0 (fixed flag)", 0x27701cc, "04:f1e39ebb38a11c8917365363ab9a324a12c73f7b238d16ad633f68fded11aa3f"},
    {"t2s: movss xmm0,[map+10h] (fixed bpm)", 0x27701d2, "05:0d15f7335e0d4fc04dd6e9d24bb48f04b8ed21e77f47053c75dd5d574d01ea58"},
    {"t2s: mov rdx,[map-150h] (= [T+0x58] collection)", 0x2770219, "07:6c7e585827f1d9c7fa3bb94ab02d2d07f2ae567c0e8074906bf5b0cf4055835b"},
    {"recompute: mov rsi,[T+58h]", 0x2772e36, "04:0ef0050b9696fd1942f77d9ddf898b596611db93a003370350ef98fe2065e45c"},
    {"recompute: test dword [C+50h],200h (cache valid)", 0x2772e3a, "07:c6e6c4de108e0a8f9ef3781d0d3a5d2b66e58ce35e4ea34c7056ec0a8f0fc7bd"},
    {"recompute: mov rbx,[ev+10h] (next)", 0x2772ea4, "04:213f5c23657fd0efe0febee3628a6c4b144e880462bba1d6973427d9eaf0e3a1"},
    {"recompute: mov rbx,[rbx+10h] (next)", 0x2772f29, "04:1f2e752cc05b35b615299feded88266ab544bd067be41defcbf80b4797e3c62a"},
    {"array.count: mov eax,[rcx+1ch]", 0x15eb9a0, "04:0b78473b3a56c63ff2a64431fb600078066cbe407d3dee7ea8fd7575bd7f82d5"},
    {"array.at: [rcx+20h][i], bounds [rcx+1ch]", 0x1653970, "15:ef65d503cb2d4c13308d804945a8527d9fb664f791997c3a04c022637e97ea1c"},
    {"tempo_event.type: mov eax,[rcx+20h] (= +0x60)", 0x15c4520, "04:07ad3a50b1c271e07fb57fb47d2f0e77f3342d41bfa410990cb1320a45035fb2"},
    {"signature.numerator: movzx eax,word [rcx+10h] (= +0x50)", 0x2765e50, "05:fba69fad248a21974cd534ca6f69e09304d83803c622f16711b7fd690f467e46"},
    {"signature.denominator: movzx eax,word [rcx+12h] (= +0x52)", 0x2765700, "05:89d1f4a2688d83cc94724d4d155daf2066b98fd1e20b012d5615e18b37084c80"},
    {"signature_node: mov rax,[rdi+0b0h] (list head)", 0x274e82d, "07:30172ca85898b236ce41a74aff38e75295bdcdc878784b35d2ef16bb0492785d"},
    {"signature bar math: num * (0x780 idiv den)", 0x2764e24, "1a:8ca77ed962cbc6081725387ee7efe826634ab842d4f8c6186ec099fd259e0ee5"},
    {"thunk log: jmp [0x41637b0]", 0x3b9c4c6, "06:4dae1c02542d20956fc9d601be1e9ff838951071c83aefd383e040b1e0797706"},
    {"thunk exp: jmp [0x41637a8]", 0x3b9c4c0, "06:e4828196d2f6dd89589601617d5cee21a035c82f7f4883c06f8c4f456d05eb46"},
    {"thunk floor: jmp [0x41636a8]", 0x3b9c43c, "06:aaf19e5244466ec277999a7934033d74d4e560afed18a4a6ab64159d185eceb1"},
};
constexpr unsigned kBytePinCount = sizeof(kBytePins) / sizeof(kBytePins[0]);

// ── body digests (FNV-1a 64 of the whole body): the functions whose ARITHMETIC host16_timebase_core.hpp restates ──
struct BodyPin { const char* id; uintptr_t rva; uint32_t length; unsigned long long fnv; };
static constexpr BodyPin kBodyPins[] = {
    {"t2s_slot6", 0x27701b0, 513, 0x6a93605faeb9b631ull},
    {"s2t_slot5", 0x2771610, 1007, 0xdefb5a5e6410137cull},
    {"ramp", 0x276d5c0, 337, 0x701fc0c1d548f852ull},
    {"recompute", 0x2772e30, 291, 0x3ffe41496ebda486ull},
    {"seek_tick", 0x2710e10, 506, 0x16f1e6c860e0a587ull},
    {"seek_tick_count2", 0x270fc00, 425, 0xb736f6f531ddd1b8ull},
    {"event_bpm_getter", 0x276e2c0, 25, 0x9b50a8a93fee5306ull},
    {"signature_bar_math_slot19", 0x2764d90, 706, 0x07b647dde87fc409ull},
};
constexpr unsigned kBodyPinCount = sizeof(kBodyPins) / sizeof(kBodyPins[0]);

// ── double constants the arithmetic loads (values checked in the live image) ──
struct ConstPin { const char* id; uintptr_t rva; double value; };
static constexpr ConstPin kConstPins[] = {{"60.0", 0x41b5938, 60.0}, {"480.0", 0x41b5948, 480.0}, {"0.5", 0x4190650, 0.5}, {"1e-08", 0x41f2800, 1e-08}, {"1000.0", 0x41b86b0, 1000.0}};
constexpr unsigned kConstPinCount = sizeof(kConstPins) / sizeof(kConstPins[0]);

// ── the host's ucrtbase math imports: IAT slots (api-ms-win-crt-math-l1-1-0 -> ucrtbase.dll) ──
constexpr uintptr_t kIatLog = 0x41637b0, kIatExp = 0x41637a8, kIatFloor = 0x41636a8;

// ── bounds ──
constexpr unsigned kMaxTempoEvents = 4096;      // design 4.3: count 1..4096, else tempo_map_count_out_of_range
constexpr unsigned kMaxSignatureEvents = 1024;  // list walk bound (15: bridge_ceiling::kProjectNodes)
}  // namespace host16_timebase_profile
