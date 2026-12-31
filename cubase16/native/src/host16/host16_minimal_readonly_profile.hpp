#pragma once
// =====================================================================================================
// STATICALLY DERIVED, UNVERIFIED ON HOST.  Cubase 16.0.5.174 ("Cubase 16.exe") profile for the MINIMAL
// READ-ONLY CHAIN: inspect_project -> inspect_native_project_activation -> inspect_root_track_names ->
// inspect_native_transport_positions (Inspect only).  Mirrors the 15.0.30.287 tables in
// project-activation-readonly.hpp, project-reference-profile.hpp, p0_transport_profiles.hpp,
// p0_transport_operations.inc, transport_native.inc (kTransportLayouts), project-track-type-map.hpp.
// Generated 2026-12-18 by results/r1-static16/gen_host16_headers.py from chain_minimal_readonly.map16.json.
// Source image (read as a file only): SHA-256 3efae856c8565c11bd1198d76d4703d6d55c34abd0cae389ea4d13445de6b422, TimeDateStamp 0x6adf121b, SizeOfImage 0x6264000.
// NOTHING here has run on a live Cubase 16.  NOT wired into any build input.  Every value must be
// treated as a hypothesis until host16::selfCheck() passes on the real image AND the live read-only
// verification steps in handoff/notes/R1-N2-static16.md have been performed by a user-approved session.
// Confidence per entry: High / Medium / Low / NotFound (see the note for the grading rules).
// =====================================================================================================
#ifndef CUBASE16_STATIC_PROFILE_OPT_IN
#error "host16 profile is statically derived and unverified on host; see handoff/notes/R1-N2-static16.md"
#endif
#include <stddef.h>
#include <stdint.h>
#include <string.h>

namespace host16 {

enum class Confidence : uint8_t { NotFound = 0, Low = 1, Medium = 2, High = 3 };
constexpr const char* kProfileId = "c16_0_5_174";
constexpr const char* kFileVersion = "16.0.5.174";
constexpr const char* kSha256 = "3efae856c8565c11bd1198d76d4703d6d55c34abd0cae389ea4d13445de6b422";
constexpr uint32_t ntTimestamp = 0x6adf121b;
constexpr uint32_t imageSize = 0x6264000;
constexpr uintptr_t kNotDerived = 0;  // value could not be derived statically; never use

struct Address { const char* id; uintptr_t rva15; uintptr_t rva16; Confidence confidence; bool readPath; };
struct Offset { const char* id; uintptr_t value15; uintptr_t value16; Confidence confidence; bool readPath; const char* status; };
struct BytePin { const char* id; uintptr_t rva15; uintptr_t rva16; const char* hex16; Confidence confidence; bool readPath; };
struct SlotPin { const char* id; uintptr_t table16; unsigned index; uintptr_t target16; Confidence confidence; bool readPath; };
struct RttiPin { const char* id; uintptr_t vtable16; const char* typeName; uint32_t thisOffset; };

namespace activation {
// ---- addresses (RVA in Cubase 16.exe) ----
    constexpr Address managerSlot{"activation.managerSlot", 0x7765200, 0x59110d0, Confidence::High, true};  // project-activation-readonly.hpp image+0x7765200; method: rip-reference-votes
    constexpr Address managerVT{"activation.managerVT", 0x61e6a60, 0x447d378, Confidence::High, true};  // acquire vt!=image+0x61e6a60 / project_reference_profile::managerVT; method: rip-reference-votes
    constexpr Address serviceVT{"activation.serviceVT", 0x61e6b28, 0x447d448, Confidence::High, true};  // acquire manager+0x10 vt 0x61e6b28; brokerRoot; method: rip-reference-votes
    constexpr Address listVT{"activation.listVT", 0x5ede808, 0x4192350, Confidence::Medium, true};  // acquire list vt 0x5ede808; method: rip-reference-votes
    constexpr Address rootVT{"activation.rootVT", 0x61d9160, 0x4472130, Confidence::High, true};  // acquire root vt 0x61d9160 / project_reference_profile::rootVT; method: rip-reference-votes
    constexpr Address currentRootGetter{"activation.expected@3228ff0", 0x3228ff0, 0x279dc30, Confidence::Medium, true};  // brokerRoot: service vt slot 5 == 0x3228ff0; method: strict-masked-signature
    constexpr Address activate{"activation.expected@3227ec0", 0x3227ec0, kNotDerived, Confidence::NotFound, false};  // invoke() 0x3227ec0 (activation call; write path); inferred: Activate() is the activation WRITE call; 15 binary() pins it, a 16 read gate must not; method: no-signature-hit
    constexpr Address managerAdd{"reference.bytes@322a1c0", 0x322a1c0, 0x15c2c00, Confidence::Low, true};  // project_reference_profile::managerAdd; method: vtable-slot+strict-masked-signature
    constexpr Address managerRelease{"reference.bytes@322a9a0", 0x322a9a0, 0x15c31c0, Confidence::Low, true};  // project_reference_profile::managerRelease; method: vtable-slot+strict-masked-signature
    constexpr Address rootQuery{"reference.bytes@31cd924", 0x31cd924, 0x275c3b0, Confidence::Low, true};  // project_reference_profile::rootQuery; method: vtable-slot+strict-masked-signature
    constexpr Address rootAdd{"reference.bytes@31ca804", 0x31ca804, 0x201e1d8, Confidence::Low, true};  // project_reference_profile::rootAdd; method: vtable-slot+strict-masked-signature
    constexpr Address rootRelease{"reference.bytes@31cd974", 0x31cd974, 0x2022d94, Confidence::Low, true};  // project_reference_profile::rootRelease; method: vtable-slot+strict-masked-signature
// ---- struct offsets / indices ----
    constexpr Offset serviceOffset{"activation.serviceOffset", 0x10, 0x10, Confidence::Medium, true, "unchanged(operand literal in strict match) (evidence activation.expected@3229760)"};
    constexpr Offset busyFlag{"activation.busyFlag", 0x70, 0x70, Confidence::Low, true, "inferred: bracketed only by +0x10 service and +0x78 list (both unchanged); Activate() not located statically"};
    constexpr Offset blockedFlag{"activation.blockedFlag", 0x71, 0x71, Confidence::Low, true, "inferred: evidence pin (Activate, 0x3227ec0) not located; same bracketing as busyFlag"};
    constexpr Offset listOffset{"activation.listOffset", 0x78, 0x78, Confidence::High, true, "unchanged(operand literal in strict match) (evidence activation.expected@3227d57)"};
    constexpr Offset activeObject{"activation.activeObject", 0xf8, 0xf8, Confidence::Medium, true, "unchanged(operand literal in strict match) (evidence activation.expected@32280c1)"};
    constexpr Offset otherController{"activation.otherController", 0x100, 0x100, Confidence::Low, true, "inferred: only lower neighbour +0xf8 measured (unchanged); no upper anchor"};
    constexpr Offset listCount{"activation.list.count", 0x10, 0x10, Confidence::High, true, "unchanged(operand literal in strict match) (evidence activation.expected@19b73d0)"};
    constexpr Offset listHead{"activation.list.head", 0x18, 0x18, Confidence::High, true, "unchanged(operand literal in strict match) (evidence activation.expected@3227d57)"};
    constexpr Offset listTail{"activation.list.tail", 0x20, 0x20, Confidence::High, true, "unchanged(operand literal in strict match) (evidence activation.expected@4553c00)"};
    constexpr Offset nodeObject{"activation.node.object", 0x8, 0x8, Confidence::Medium, true, "inferred: CmLinkedList (RTTI-named in 16) slot-33 getAt has the identical displacement set {0x8,0x10,0x18} and the same shape"};
    constexpr Offset objectRoot{"activation.object.root", 0x98, 0x98, Confidence::Medium, true, "unchanged(operand literal in strict match) (evidence activation.expected@3228ff0)"};
}  // namespace activation

namespace transport {
// ---- addresses (RVA in Cubase 16.exe) ----
    constexpr Address transportSlot{"transport.transportSlot", 0x776f100, 0x5931190, Confidence::High, true};  // p0_transport_profiles.hpp transportSlot / kTransportLayouts[1].slot; method: rip-reference-votes
    constexpr Address mainTable{"transport.mainVT", 0x6252628, 0x4533de8, Confidence::High, true};  // p0_transport_profiles.hpp mainTable; inferred: 16 RTTI TransportDevice this-offset 0 (same class as the api vtable @704); stored at [r15+0] by the unique function that publishes transportSlot (0x2b39d41); method: ref-votes(1)+member-slots(0)
    constexpr Address apiTable{"transport.apiVT", 0x6252b70, 0x4534360, Confidence::High, true};  // p0_transport_operations.inc apiTable; method: ref-votes(1)+member-slots(1)
    constexpr Address parameterTable{"transport.parameterVT", 0x6596630, 0x4825c90, Confidence::High, true};  // p0_transport_profiles.hpp parameterTable; method: rip-reference-votes
    constexpr Address parameterBitGetter{"transport.parameterBitCode@4559080", 0x4559080, 0x3a916e0, Confidence::Medium, true};  // p0_transport_profiles.hpp parameterBitGetter; method: strict-masked-signature
    constexpr Address timeTable{"transport.timeModelVT", 0x624c230, 0x452e330, Confidence::High, true};  // p0_transport_operations.inc timeTable; method: rip-reference-votes
    constexpr Address storedTimeTable{"transport.storedTimeVT", 0x624b780, 0x452d860, Confidence::High, true};  // p0_transport_operations.inc storedTimeTable; method: rip-reference-votes
    constexpr Address secondsDescriptor{"transport.seconds_descriptor@75eefc8", 0x75eefc8, 0x5513120, Confidence::High, true};  // kTransportLayouts[1].positionDescriptorRva 75eefc8; method: code-reference-vote+exact-bytes
    constexpr Address metronomeKey{"transport.metronomeKey@6253a50", 0x6253a50, 0x4535520, Confidence::High, true};  // readMetronomeEnabled MetronomeOn key; method: code-reference-vote+exact-bytes
    constexpr Address componentSlot{"transport.componentSlot", 0x77274e0, 0x58a65a8, Confidence::High, false};  // p0_transport_operations.inc componentSlot (write path); method: rip-reference-votes
    constexpr Address componentTable{"transport.componentVT", 0x607c380, kNotDerived, Confidence::NotFound, false};  // p0_transport_operations.inc componentTable (write path); method: None
// ---- struct offsets / indices ----
    constexpr Offset transportApi{"transport.apiOff", 0x2c0, 0x2c0, Confidence::High, true, "inferred: 16 RTTI: api vtable COL this-offset 704 (=0x2c0) of TransportDevice; ctor store [r15+0x2c0] (shape match)"};
    constexpr Offset recordParameter{"transport.recordParameter", 0x3e0, 0x3e8, Confidence::Medium, true, "inferred: +8 shift measured on this field's own reader operand (api vtable located high, RTTI TransportDevice@704); all 9 measured fields between 0x3e0 and 0x2a88 shift by exactly +8, consistent with one new 8-byte member at +0x2d8 seen in the 16 ctor"};
    constexpr Offset cycleParameter{"transport.cycleParameter", 0x4a0, 0x4a8, Confidence::Medium, true, "shifted (evidence transport.cycle_reader@3452bb0)"};
    constexpr Offset punchLinkParameter{"transport.punchLinkParameter", 0x1ad8, 0x1ae0, Confidence::Medium, true, "inferred: bracketed: +0x4a0 cycle and +0x2010 position both measured +8; evidence pin itself not located"};
    constexpr Offset positionModel{"transport.positionModel", 0x2010, 0x2018, Confidence::Medium, true, "inferred: +8 shift measured on this field's own reader operand (api vtable located high, RTTI TransportDevice@704); all 9 measured fields between 0x3e0 and 0x2a88 shift by exactly +8, consistent with one new 8-byte member at +0x2d8 seen in the 16 ctor"};
    constexpr Offset leftModel{"transport.leftModel", 0x2198, 0x21a0, Confidence::Medium, true, "inferred: +8 shift measured on this field's own reader operand (api vtable located high, RTTI TransportDevice@704); all 9 measured fields between 0x3e0 and 0x2a88 shift by exactly +8, consistent with one new 8-byte member at +0x2d8 seen in the 16 ctor"};
    constexpr Offset rightModel{"transport.rightModel", 0x2258, 0x2260, Confidence::Medium, true, "inferred: +8 shift measured on this field's own reader operand (api vtable located high, RTTI TransportDevice@704); all 9 measured fields between 0x3e0 and 0x2a88 shift by exactly +8, consistent with one new 8-byte member at +0x2d8 seen in the 16 ctor"};
    constexpr Offset punchInModel{"transport.punchInModel", 0x23f8, 0x2400, Confidence::Medium, true, "inferred: bracketed: +0x2258 right and +0x2a88 playing flag both measured +8; punch-in reader operand also +8"};
    constexpr Offset punchOutModel{"transport.punchOutModel", 0x24b8, 0x24c0, Confidence::Medium, true, "inferred: bracketed as punchInModel; punch-out reader operand also +8"};
    constexpr Offset locatorBlock{"transport.locatorBlock", 0x2d49, kNotDerived, Confidence::NotFound, false, "evidence_pin_not_located"};
    constexpr Offset boundEngine{"transport.boundEngine", 0x30c8, 0x30d8, Confidence::Low, false, "shifted (evidence transport.normal_engine_binding@34544dd)"};
    constexpr Offset alternateEngine{"transport.alternateEngine", 0x30e0, 0x30f0, Confidence::Low, false, "inferred: write path; boundEngine +0x30c8 measured +0x10, assumed same block"};
    constexpr Offset timeValue{"transport.timeValue", 0x80, 0x80, Confidence::High, true, "unchanged(operand literal in strict match) (evidence transport.time_model_constructor@3439bd0)"};
    constexpr Offset timeDescriptor{"transport.timeDescriptor", 0x98, 0x98, Confidence::High, true, "unchanged(operand literal in strict match) (evidence transport.time_value_constructor@3435030)"};
    constexpr Offset timeBounds{"transport.timeBounds", 0xb0, 0xb0, Confidence::High, true, "unchanged(operand literal in strict match) (evidence transport.time_model_constructor@3439bd0)"};
    constexpr Offset metronomeParameter{"transport.metronomeParameter", 0xe98, 0xea0, Confidence::Medium, true, "shifted (evidence transport.metronomePersistenceReader@345a824)"};
    constexpr Offset parameterBits{"transport.parameterBits", 0x20, 0x20, Confidence::Medium, true, "unchanged(operand literal in strict match) (evidence transport.parameterBitCode@4559080)"};
}  // namespace transport

namespace tracks {
// ---- addresses (RVA in Cubase 16.exe) ----
    constexpr Address rulerTrackGenericVT{"tracks.rulerGenericVT", 0x62cdcf8, 0x45a8eb0, Confidence::Medium, true};  // project-track-tree.inc rulerTrackGenericVT; method: rip-reference-votes
    constexpr Address midiTrackGenericVT{"tracks.midiTrackGenericVT", 0x5f419b0, 0x425d590, Confidence::High, true};  // project-track-type-map.hpp MMidiTrackEvent; method: rip-reference-votes
    constexpr Address audioTrackGenericVT{"tracks.audioTrackGenericVT", 0x5fa2908, 0x41dccb0, Confidence::High, true};  // project-track-type-map.hpp MAudioTrackEvent; method: rip-reference-votes
    constexpr Address folderTrackGenericVT{"tracks.folderTrackGenericVT", 0x61e5e68, 0x4483450, Confidence::High, true};  // project-track-type-map.hpp MFolderTrack; method: rip-reference-votes
    constexpr Address midiTrackPrimaryVT{"tracks.midiTrackPrimaryVT", 0x5f414e8, 0x425d0b8, Confidence::High, true};  // project-track-type-map.hpp MMidiTrackEvent primaryVT; method: rip-reference-votes
    constexpr Address getSelected{"tracks.GetSelected@31a5bb0", 0x31a5bb0, 0x2740d90, Confidence::Low, true};  // project-track-tree.inc readSelection 0x31a5bb0; method: strict-masked-signature
// ---- struct offsets / indices ----
    constexpr Offset genericToPrimary{"tracks.genericToPrimary", 0x20, 0x20, Confidence::Medium, true, "unchanged(operand literal in strict match) (evidence tracktype.p1@1bd10f3)"};
}  // namespace tracks

// ---- vtable slot indices used by the chain (15 index -> 16 index) ----
namespace slots {
    // activation.slot@5ede808[26]: 15 0x5ede808[26] -> 16 0x4192350[26] target 0x15e4310; status unchanged(independent); confidence medium
    // activation.slot@5ede808[30]: 15 0x5ede808[30] -> 16 0x4192350[30] target 0x3a88070; status index_assumed_shape_1.00; confidence medium
    // activation.slot@5ede808[33]: 15 0x5ede808[33] -> 16 0x4192350[33] target 0x3a88160; status unchanged(target located through this slot); confidence low
    // transport.slot@6252b70[5]: 15 0x6252b70[5] -> 16 0x4534360[5] target 0x2b454e0; status unchanged(target located through this slot); confidence medium
    // transport.slot@6252b70[7]: 15 0x6252b70[7] -> 16 0x4534360[7] target 0x2b454c0; status unchanged(target located through this slot); confidence low
    // transport.slot@6252b70[8]: 15 0x6252b70[8] -> 16 0x4534360[8] target 0x2b43070; status unchanged(target located through this slot); confidence low
    // transport.slot@6252b70[9]: 15 0x6252b70[9] -> 16 0x4534360[9] target 0x2b4e650; status index_assumed_shape_0.73; confidence low
    // transport.slot@6252b70[12]: 15 0x6252b70[12] -> 16 0x4534360[12] target 0x2b4dc20; status unchanged(target located through this slot); confidence medium
    // transport.slot@6252b70[13]: 15 0x6252b70[13] -> 16 0x4534360[13] target 0x2b41900; status unchanged(target located through this slot); confidence low
    // transport.slot@6252b70[14]: 15 0x6252b70[14] -> 16 0x4534360[14] target 0x2b431c0; status unchanged(target located through this slot); confidence low
    // transport.slot@6252b70[16]: 15 0x6252b70[16] -> 16 0x4534360[16] target 0x2b45300; status unchanged(independent); confidence medium
    // transport.slot@6252b70[17]: 15 0x6252b70[17] -> 16 0x4534360[17] target 0x2b430d0; status unchanged(target located through this slot); confidence low
    // transport.slot@6252b70[21]: 15 0x6252b70[21] -> 16 0x4534360[21] target 0x2b430a0; status unchanged(target located through this slot); confidence low
    // transport.slot@607c380[7]: 15 0x607c380[7] -> 16 None[None] target None; status None; confidence not_found
    // transport.slot@6596630[28]: 15 0x6596630[28] -> 16 0x4825c90[28] target 0x3a916e0; status unchanged(independent); confidence medium
    // activation.service.currentRoot: 15 0x61e6b28[5] -> 16 0x447d448[5] target 0x279dc30; status unchanged(independent); confidence medium
    // reference.manager.addRef: 15 0x61e6a60[1] -> 16 0x447d378[1] target 0x15c2c00; status unchanged(target located through this slot); confidence low
    // reference.manager.release: 15 0x61e6a60[2] -> 16 0x447d378[2] target 0x15c31c0; status unchanged(target located through this slot); confidence low
    // reference.root.queryInterface: 15 0x61d9160[0] -> 16 0x4472130[0] target 0x275c3b0; status unchanged(target located through this slot); confidence low
    // reference.root.addRef: 15 0x61d9160[1] -> 16 0x4472130[1] target 0x201e1d8; status unchanged(target located through this slot); confidence low
    // reference.root.release: 15 0x61d9160[2] -> 16 0x4472130[2] target 0x2022d94; status unchanged(target located through this slot); confidence low
    // tracks.event.name.slot10[midi]: 15 0x5f419b0[10] -> 16 0x425d590[10] target 0x166e390; status unchanged(independent); confidence medium
    // tracks.event.iterator.slot28[midi]: 15 0x5f419b0[28] -> 16 0x425d590[28] target 0x273f6f0; status unchanged(independent); confidence high
    // tracks.event.name.slot10[audio]: 15 0x5fa2908[10] -> 16 0x41dccb0[10] target 0x166e390; status unchanged(independent); confidence medium
    // tracks.event.iterator.slot28[audio]: 15 0x5fa2908[28] -> 16 0x41dccb0[28] target 0x273f6f0; status unchanged(independent); confidence high
    // tracks.event.name.slot10[folder]: 15 0x61e5e68[10] -> 16 0x4483450[10] target 0x166e390; status unchanged(independent); confidence medium
    // tracks.event.iterator.slot28[folder]: 15 0x61e5e68[28] -> 16 0x4483450[28] target 0x273f6f0; status unchanged(independent); confidence high
    // tracks.event.iterator.slot28[ruler]: 15 0x62cdcf8[28] -> 16 0x45a8eb0[28] target 0x273f6f0; status unchanged(independent); confidence medium
    // tracks.primary.GetSelected.slot40[midi]: 15 0x5f414e8[40] -> 16 0x425d0b8[40] target 0x2740d90; status unchanged(independent); confidence medium
    constexpr unsigned transportApiPlaying = 5, transportApiRecording = 7, transportApiPosition = 8,
                       transportApiLeft = 13, transportApiRight = 14, transportApiCycle = 16,
                       transportApiPunchIn = 17, transportApiPunchOut = 21;  // all: index unchanged per table above
    constexpr unsigned parameterBitGetter = 28;      // parameter vtable +0xe0
    constexpr unsigned eventName = 10, eventIterator = 28, primaryGetSelected = 40;
    constexpr unsigned serviceCurrentRoot = 5;       // project context service (broker lookup slot 3 on the broker: NOT derivable statically)
    constexpr unsigned iteratorNext = 3, iteratorEnd = 4;  // iterator class not identified statically: UNVERIFIED
}  // namespace slots

// ---- runtime self-check data: short 16 byte pins (<= 32 bytes each), slot pins, RTTI names ----
static constexpr BytePin kBytePins[] = {
    {"activation.expected@19b73d0", 0x19b73d0, 0x15e4310, "04:74032ad0e931f3c4730df99da43479f9f5315cc898c7c8614278631cb2c16a62", Confidence::High, true},
    {"activation.expected@3227d57", 0x3227d57, 0x279cff7, "20:d7fc0b26a4d356673b03e53844705ab252d28b3e4235132c4055f49aae000469", Confidence::High, true},
    {"activation.expected@32280a4", 0x32280a4, 0x279e816, "20:3ea7a29177ecc25e4fb0879b349c7efdcec48567f52aeee6ba1b04629380b0d2", Confidence::Medium, true},
    {"activation.expected@32280c1", 0x32280c1, 0x279e833, "07:cec469af6537936425785c81689490a9c08e339b2b8d88466342304039402609", Confidence::Medium, true},
    {"activation.expected@3228fa0", 0x3228fa0, 0x279d930, "0f:973858e3f6fbe9dd471cfce8d304bd81634cb90e8b1446c9abf83d158c028bb3", Confidence::Medium, true},
    {"activation.expected@3228fc0", 0x3228fc0, 0x279dd10, "20:2d31b6d825289e5250ed425d43635925c26ff2d88c35cf7cbafcedd47be6e31b", Confidence::High, true},
    {"activation.expected@3228ff0", 0x3228ff0, 0x279dc30, "18:21fee0c9a302e7e6c677a1ca787df4e8488bdb0505f76bafeabdc6d4eb33d257", Confidence::Medium, true},
    {"activation.expected@3229760", 0x3229760, 0x279d950, "20:ab322d89c3f63272c4956f3d706a00fa1b3c2efa4b74a4d1ee1d901fe90286c3", Confidence::Medium, true},
    {"activation.expected@322a810", 0x322a810, 0x1605600, "1e:101a448ce79db28c6f996fc0aa9738392978f9f7fd4deed6e53ec138cdfa3fc1", Confidence::Medium, true},
    {"activation.expected@4553c00", 0x4553c00, 0x3a889c0, "20:6bc89097b4572f8b133dcd02a3b3cc6fd71b13dfdc7c566040b0c4be9aabfc5c", Confidence::High, true},
    {"activation.expected@4554750", 0x4554750, 0x3a88160, "20:4faba1d99f92946d04f5980b9b6e5ee1d19ecd4277978edab0d61ca275cff507", Confidence::Low, true},
    {"reference.bytes@31ca7f0", 0x31ca7f0, 0x15c2c00, "05:8b01a0d9aed34d9ed8698fdaae3bf0e51b03308ef5500056caade0765826942e", Confidence::Medium, true},
    {"reference.bytes@31ca804", 0x31ca804, 0x201e1d8, "0c:a8231983f309b270fef6930abda5ed9623e1361b598e2e4723a5a2257191c972", Confidence::Low, true},
    {"reference.bytes@31cd924", 0x31cd924, 0x275c3b0, "0c:1ca3eefabc0fc6a4d1dba570ad991be0098f682eb29d2ab9a1967c85eec745fa", Confidence::Low, true},
    {"reference.bytes@31cd960", 0x31cd960, 0x15c31c0, "05:36d9a8465d26cb219ab9f183eeb887a5941e62d0cfbbbded744f5072f89fa20d", Confidence::Medium, true},
    {"reference.bytes@31cd974", 0x31cd974, 0x2022d94, "0c:e49b6b0b627899c23ce5d943ce0100fad1dce98121e497f1d26d463f3a854d97", Confidence::Low, true},
    {"reference.bytes@322a1c0", 0x322a1c0, 0x15c2c00, "05:8b01a0d9aed34d9ed8698fdaae3bf0e51b03308ef5500056caade0765826942e", Confidence::Low, true},
    {"reference.bytes@322a9a0", 0x322a9a0, 0x15c31c0, "05:36d9a8465d26cb219ab9f183eeb887a5941e62d0cfbbbded744f5072f89fa20d", Confidence::Low, true},
    {"slot-target@1b72cb0", 0x1b72cb0, 0x166e390, "10:7ab887a21d259599db59b7c8b956a63efdca8cf428abe19954970ae91a376b5e", Confidence::Medium, true},
    {"slot-target@31a9890", 0x31a9890, 0x273f6f0, "20:3cd83976aba64aefd3f0bb01604493b0bbc8e878c8d1fa7cf78d2fb3ec62a1fb", Confidence::High, true},
    {"tracks.GetSelected@31a5bb0", 0x31a5bb0, 0x2740d90, "07:69945500f3887f0b3b7e6068b180bfc5e5c21efa655f55512540bd87b673c6d7", Confidence::Low, true},
    {"tracktype.p0@1bc34ad", 0x1bc34ad, 0x15db4b9, "15:6b2033dd3dfd089dc7d9d07e4df6133beeb9871d80f477c2502cb4e854e9c47c", Confidence::Low, true},
    {"tracktype.p1@1bd10f3", 0x1bd10f3, 0x2258443, "15:32c6eff959e3fd25cdc32a615d0ff71f86af679caf824e4009aa4504e9e4e42a", Confidence::Medium, true},
    {"tracktype.p2@260d823", 0x260d823, 0x1ae5213, "15:673c1deee30c2bc3b519e7bab910ced0a7497438931da9146332b3b953469134", Confidence::High, true},
    {"tracktype.p3@1e28675", 0x1e28675, 0x166ad15, "15:ff73d83f91cb5d3ec7e6bb075267ff23d0759a905054b7107d36991759f36185", Confidence::High, true},
    {"tracktype.p4@1e831e6", 0x1e831e6, 0x1744196, "15:d080b34f4348b696e88821b8d039211eb8960045f182cd830536e3f19e64d515", Confidence::High, true},
    {"tracktype.p5@1e8b06a", 0x1e8b06a, 0x17471ea, "15:efa1bd5dd8dc5a33ab23099d06d7d5a8e0a7a02e56b5939e1548a07392d9d653", Confidence::High, true},
    {"tracktype.p6@3222dbe", 0x3222dbe, 0x27c056e, "15:f2df9afa2bfce493bc8511c8307cfc6e900045b91c309a90ac33aaccaab9d9ee", Confidence::Medium, true},
    {"transport.cycle_reader@3452bb0", 0x3452bb0, 0x2b45300, "20:fe59ae2f7fe8ac9cfeabaf32a0531c47d471c2ddc6ae381c98b91e4570bfb447", Confidence::Medium, true},
    {"transport.engine_interface_getter@25ffa70", 0x25ffa70, 0x15f5e50, "05:c0151d9feab268cccf5281f8b14121f2c8f7d02892d3177cc3efa49b031e22ec", Confidence::Low, true},
    {"transport.left_locator_reader@3463030", 0x3463030, 0x2b41900, "13:e65b049481b12bf92a555880972378d803661642e67a7d02ab6431a09f3d0f8f", Confidence::Low, true},
    {"transport.metronomeConstructor@3450843", 0x3450843, 0x2b395ab, "0c:b761176dbaa946950839c46f77a647d2a685a932c054f116ea736b0d9f9e4036", Confidence::Low, true},
    {"transport.metronomePersistenceReader@345a824", 0x345a824, 0x2b4fb14, "20:119c5c43dadc506d578c22e02a3a2ab4d8a5d3401a0f3352d831c20400b94c1a", Confidence::Medium, true},
    {"transport.normal_engine_binding@34544dd", 0x34544dd, 0x2b4efdd, "15:59abfb515c5eaa9a57776844456dea4155d3dc635db17ec8776185b2f266d82e", Confidence::Medium, false},
    {"transport.paired_locator_writer@3462fa0", 0x3462fa0, 0x2b4dc20, "20:5027ca10a117484cabd62e8d2c731c3dc1561547b8818fc98053dc9c6a7f8545", Confidence::Medium, false},
    {"transport.parameterBitCode@4559080", 0x4559080, 0x3a916e0, "0a:862b93dfe7e8f1019a79a78ba3247d24e4c9c17ecbc0225c22265e12e7f1d3ee", Confidence::Medium, true},
    {"transport.playing_reader@3451fc0", 0x3451fc0, 0x2b454e0, "08:fc15f545aabeebf41821ee3ecef1c69d5fb20c3e47a204263d311c51f77b899c", Confidence::Medium, true},
    {"transport.position_reader@3462f10", 0x3462f10, 0x2b43070, "13:19d85e7ba33367f45223e2c600688b3644b6c21325823f686022b2c3357db45a", Confidence::Low, true},
    {"transport.punch_in_reader@3463070", 0x3463070, 0x2b430d0, "13:705f3ff3ea6cb24ffe1d625ed46a3dbbfa15a0f34f2bac8a411ce2a1a3f083cd", Confidence::Low, true},
    {"transport.punch_out_reader@34630e0", 0x34630e0, 0x2b430a0, "13:32e2df8a1d3c70e191a822cec8d9364ca0a2a5de034db4a6bb7aba27c9f2ed4f", Confidence::Low, true},
    {"transport.recording_reader@3452750", 0x3452750, 0x2b454c0, "1e:3bc803241d16f8f44ba7e1d8189638582ad781cd5e33b765448c78e66c2d7f2b", Confidence::Low, true},
    {"transport.right_locator_reader@3463050", 0x3463050, 0x2b431c0, "13:7d11c637f2facae2034f342cb9a83be476a22b3d857431d8e93f1f1abb072e1d", Confidence::Low, true},
    {"transport.time_assignment@3439ef0", 0x3439ef0, 0x2b2e6d0, "20:6d4ef2f14f5d117acd8144540b89509dbc7e7ff9d9b0d7972ef3d1a2abe99aba", Confidence::Low, true},
    {"transport.time_conversion@34349b0", 0x34349b0, 0x2b22f70, "20:a7e17e2b061ecef2c338b2c4a7bc4b340b662c2d038413ac257cebef935a2617", Confidence::Medium, true},
    {"transport.time_model_constructor@3439bd0", 0x3439bd0, 0x2b26ef0, "20:aae2b72d78706d7a635580837a7c58f4bf14f9eae7aa9447043d69eecd7976e7", Confidence::High, true},
    {"transport.time_value_constructor@3435030", 0x3435030, 0x2b223e0, "20:fdde4611b29b927244994770ca727df0e98d1990d253b189332ad500d4b0ca6f", Confidence::High, true},
    {"transport.time_value_reader@3435720", 0x3435720, 0x2b22f30, "11:b80e93ad2bf1c7a6ee64e663a6ff2ecf869f6ca97ccddfcba39e41e81d6556d1", Confidence::Medium, true},
    {"transport.transport_api_constructor@3450604", 0x3450604, 0x2b39364, "0e:ebca3f9b0d4b0f19b204cbab5bb0c53f78878bcb1a5a39655a5ece01ae377c07", Confidence::Low, true},
    {"transport.transport_primary_constructor@34505cb", 0x34505cb, 0x2b3932b, "0a:1be19621995b87bee73001a7fb5e33204c218f49dbdc8ded0b4dc5740633239d", Confidence::Low, true},
    {"transport.transport_publication@3450fed", 0x3450fed, 0x2b39d41, "07:ea972bf2733cd1668a8eb57b65e2322d5ccd9aff5ecb6b4441e5670c303af541", Confidence::Medium, true},
};
static constexpr SlotPin kSlotPins[] = {
    {"activation.service.currentRoot", 0x447d448, 5, 0x279dc30, Confidence::Medium, true},
    {"activation.slot@5ede808[26]", 0x4192350, 26, 0x15e4310, Confidence::Medium, true},
    {"activation.slot@5ede808[30]", 0x4192350, 30, 0x3a88070, Confidence::Medium, true},
    {"activation.slot@5ede808[33]", 0x4192350, 33, 0x3a88160, Confidence::Low, true},
    {"reference.manager.addRef", 0x447d378, 1, 0x15c2c00, Confidence::Low, true},
    {"reference.manager.release", 0x447d378, 2, 0x15c31c0, Confidence::Low, true},
    {"reference.root.addRef", 0x4472130, 1, 0x201e1d8, Confidence::Low, true},
    {"reference.root.queryInterface", 0x4472130, 0, 0x275c3b0, Confidence::Low, true},
    {"reference.root.release", 0x4472130, 2, 0x2022d94, Confidence::Low, true},
    {"tracks.event.iterator.slot28[audio]", 0x41dccb0, 28, 0x273f6f0, Confidence::High, true},
    {"tracks.event.iterator.slot28[folder]", 0x4483450, 28, 0x273f6f0, Confidence::High, true},
    {"tracks.event.iterator.slot28[midi]", 0x425d590, 28, 0x273f6f0, Confidence::High, true},
    {"tracks.event.iterator.slot28[ruler]", 0x45a8eb0, 28, 0x273f6f0, Confidence::Medium, true},
    {"tracks.event.name.slot10[audio]", 0x41dccb0, 10, 0x166e390, Confidence::Medium, true},
    {"tracks.event.name.slot10[folder]", 0x4483450, 10, 0x166e390, Confidence::Medium, true},
    {"tracks.event.name.slot10[midi]", 0x425d590, 10, 0x166e390, Confidence::Medium, true},
    {"tracks.primary.GetSelected.slot40[midi]", 0x425d0b8, 40, 0x2740d90, Confidence::Medium, true},
    {"transport.slot@6252b70[12]", 0x4534360, 12, 0x2b4dc20, Confidence::Medium, false},
    {"transport.slot@6252b70[13]", 0x4534360, 13, 0x2b41900, Confidence::Low, true},
    {"transport.slot@6252b70[14]", 0x4534360, 14, 0x2b431c0, Confidence::Low, true},
    {"transport.slot@6252b70[16]", 0x4534360, 16, 0x2b45300, Confidence::Medium, true},
    {"transport.slot@6252b70[17]", 0x4534360, 17, 0x2b430d0, Confidence::Low, true},
    {"transport.slot@6252b70[21]", 0x4534360, 21, 0x2b430a0, Confidence::Low, true},
    {"transport.slot@6252b70[5]", 0x4534360, 5, 0x2b454e0, Confidence::Medium, true},
    {"transport.slot@6252b70[7]", 0x4534360, 7, 0x2b454c0, Confidence::Low, true},
    {"transport.slot@6252b70[8]", 0x4534360, 8, 0x2b43070, Confidence::Low, true},
    {"transport.slot@6252b70[9]", 0x4534360, 9, 0x2b4e650, Confidence::Low, false},
    {"transport.slot@6596630[28]", 0x4825c90, 28, 0x3a916e0, Confidence::Medium, true},
};
static constexpr RttiPin kRttiPins[] = {
    {"activation.listVT", 0x4192350, ".?AVCmLinkedList@Steinberg@@", 0},
    {"activation.managerVT", 0x447d378, ".?AVMProject@Steinberg@@", 0},
    {"activation.rootVT", 0x4472130, ".?AVMRoot@Steinberg@@", 152},
    {"activation.serviceVT", 0x447d448, ".?AVMProject@Steinberg@@", 16},
    {"tracks.audioTrackGenericVT", 0x41dccb0, ".?AVMAudioTrackEvent@Steinberg@@", 32},
    {"tracks.folderTrackGenericVT", 0x4483450, ".?AVMFolderTrack@Steinberg@@", 32},
    {"tracks.midiTrackGenericVT", 0x425d590, ".?AVMMidiTrackEvent@Steinberg@@", 32},
    {"tracks.midiTrackPrimaryVT", 0x425d0b8, ".?AVMMidiTrackEvent@Steinberg@@", 0},
    {"tracks.rulerGenericVT", 0x45a8eb0, ".?AVMTimeScaleTrack@Steinberg@@", 32},
    {"transport.parameterVT", 0x4825c90, ".?AVValue@Binding@Steinberg@@", 0},
    {"transport.storedTimeVT", 0x452d860, ".?AVTTime@Transport@Steinberg@@", 0},
    {"transport.timeModelVT", 0x452e330, ".?AVTTimeValue@Transport@Steinberg@@", 0},
};

// Reader contract: bool read(uintptr_t address, void* out, size_t size) -- guarded, never faults
// (nativeWindowContextRead in the bridge; a file-backed reader for offline tests).
template <class Read>
inline bool selfCheck(uintptr_t base, Read read, const char** failure, bool includeWriteGate = false) {
    auto fail = [&](const char* why) { if (failure) *failure = why; return false; };
    uint16_t dos = 0, machine = 0, magic = 0; uint32_t nt = 0, sig = 0, stamp = 0, size = 0;
    if (!base || !read(base, &dos, 2) || dos != 0x5a4d || !read(base + 0x3c, &nt, 4) || nt < 0x40 || nt > 0x1000 ||
        !read(base + nt, &sig, 4) || sig != 0x4550 || !read(base + nt + 4, &machine, 2) || machine != 0x8664 ||
        !read(base + nt + 8, &stamp, 4) || stamp != ntTimestamp || !read(base + nt + 0x18, &magic, 2) ||
        magic != 0x20b || !read(base + nt + 0x50, &size, 4) || size != imageSize)
        return fail("host16_pe_identity_mismatch");

    for (const auto& p : kBytePins) {
        if (!p.readPath && !includeWriteGate) continue;
        size_t n = 0; unsigned char got[32]{};
        if (!::compat16::length(p.hex16, sizeof(got), n) || !read(base + p.rva16, got, n)) return fail("host16_pin_unreadable");

            if (!::compat16::matches(p.hex16, got, n)) return fail("host16_pin_bytes_mismatch");
    }
    for (const auto& s : kSlotPins) {
        if (!s.readPath && !includeWriteGate) continue;
        uintptr_t v = 0;
        if (!read(base + s.table16 + 8 * s.index, &v, sizeof(v)) || v != base + s.target16) return fail("host16_slot_mismatch");
    }
    for (const auto& r : kRttiPins) {
        uintptr_t col = 0; uint32_t sigc = 0, off = 0, td = 0, self = 0; char name[128]{};
        if (!read(base + r.vtable16 - 8, &col, 8) || col < base || !read(col, &sigc, 4) || sigc != 1 ||
            !read(col + 4, &off, 4) || off != r.thisOffset || !read(col + 12, &td, 4) || !read(col + 20, &self, 4) ||
            base + self != col) return fail("host16_rtti_locator_mismatch");
        size_t n = strlen(r.typeName) + 1;
        if (n > sizeof(name) || !read(base + td + 16, name, n) || memcmp(name, r.typeName, n)) return fail("host16_rtti_name_mismatch");
    }
    if (failure) *failure = nullptr;
    return true;
}

// Usage gate: a caller may read a host16 value only through this, and only on the read path.
// Entries below Medium confidence or kNotDerived are refused even when the self-check passes.
template <class Read>
inline bool usable(const Address& a, uintptr_t base, Read read, const char** failure) {
    if (!selfCheck(base, read, failure)) return false;
    if (!a.readPath || a.rva16 == kNotDerived || a.confidence < Confidence::Medium) { if (failure) *failure = "host16_entry_not_usable"; return false; }
    return true;
}
template <class Read>
inline bool usable(const Offset& o, uintptr_t base, Read read, const char** failure) {
    if (!selfCheck(base, read, failure)) return false;
    if (!o.readPath || o.value16 == kNotDerived || o.confidence < Confidence::Medium) { if (failure) *failure = "host16_entry_not_usable"; return false; }
    return true;
}

}  // namespace host16
