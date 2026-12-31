#pragma once
// R14-C (2026-12-21): the automation-read profile of the Cubase 16.0.5.174 path -- DATA ONLY (no code that reads memory).
// Used by host16_automation_read.inc (inspect_mixer_automation_lane_candidates / inspect_channel_automation_lane on 16).
// Sources: handoff/notes/R12-S2-automation-map.md (static map), results/r12-map/automation/curated16.json, the R8 live
// observations results/r8-live/c16-J05 / J07 (MAutomationNode at track +0x60, its +0x30 = MRoot, lane list head/tail
// +0xb0/+0xb8), and results/r14-automation/tools/pins16.json (derive_pins.py: slot targets and accessor bytes read from the
// installed 16 exe FILE). Nothing here is host-verified.
//
// DATA-DRIVEN GATE. Every field the reader uses has a row in kFields: class, offset, static confidence and a CONFIRMED
// flag. A field below HIGH static confidence is used only when its flag is true; while it is false the reply names it in
// `unavailable_on_build` with the reason given here (and, where the walk can observe it safely, reports the observation
// in the `audit` section so ONE live request answers the question). Flags flip by editing kConfirm below after the live
// observation named in the row (handoff/notes/R14-C-automation.md §5); nothing flips at run time.
//
// RED LINE. The lane's container getter (MAutomationTrackEvent primary slot 70 = 0x18a57e0) branches on lane flag
// 0x80000 into the licence-adjacent capability query 0x3adba30. Neither address, nor any address inside either function,
// appears in this profile or in the reader: the container is read as lane +0x58 directly from memory and the flag word
// Host check.
// tests/r14_section.py (RED LINE checks) proves the built DLL carries no such constant and no call target of the read chain lies there.
#include <stdint.h>
#include "host16_live_records.hpp"   // R19-I (F4)

namespace host16_automation_profile {

enum class Conf : uint8_t { Low, Medium, High };
enum class StartDomain : uint8_t { Unconfirmed, ProjectSeconds, ProjectTicks480 };

// ── confirmation flags (the only switches; all false = the state of this build) ─────────────────────────────────
// P2 R32 switches (live observations: docs/live-checklist.md of the ownership lane). Off as delivered.
constexpr bool kInstrumentIdsObserved = true;   // items A1 and A2
constexpr bool kInstrumentLaneObserved = true;  // items B1 to B4 and B6
struct Confirm {
    bool pointList;            // MAutoListNode head +0xb0 / tail +0xb8 (point container)                         O1
    bool pointLinks;           // MParamEvent next +0x10 / prev +0x18 / owner +0x38 in an automation container    O1
    bool laneLinks;            // MAutomationTrackEvent prev +0x18 / owner +0x38 inside MAutomationNode           O4
    StartDomain startDomain;   // MParamEvent +0x58 f64 start: seconds or ticks (PPQ 480)                       O3 + twin
    bool valueNormalisation;   // linear_gain (volume) / SDK normalized (plugin) from the native f32             O2
    bool propertyStore;        // MParamEvent +0x28 property store token (15 requires 0)                         O1
    bool descriptorCached;     // lane +0x1d8 cached PAutomationCurve (key +0x30 == lane key)                    O5
    bool laneOwnerKind;        // lane +0x50 owner class -> pan (VstCtrlPanner) ownership                        O6
    bool midiNodeDelegation;   // Host check.
    // R16-N12: per lane KIND restrictions of the two flags above (a plugin lane = key >= kPluginKeyBias; 0x1069 itself is
    // pan OR plugin ParamID 0 and counts as plugin). false = the flag holds for every lane (the R14-C meaning).
    bool pluginStartGated;     // O3 was observed on channel lanes only: plugin lanes keep the start domain unconfirmed
    bool pluginValueGated;     // O2 refuted for a stepped plugin lane (raw = plain step index): plugin lanes return raw only
// R18-A>> two read items (default false; kConfirm below is unchanged and leaves them false)
    bool laneOwnerDevice = false;   // [lane+0x50] is MAutomationTrack (R16-N12 O6); its +0xc8 device decides pan (VstCtrlPanner)   O8
    bool nestedTracks = false;      // a track_ref inside a folder (FX / Group / Instrument children) is resolved through the tracks walk   O9
// R18-A<<
// R18-A>> pass 2 (default false; kConfirm unchanged)
    // R19-I (reviewer F4): the flags above were flipped from ONE audio track and ONE instrument track, volume / plugin lanes.
    bool everyKind = false;         // node route + seconds on every track class (else: TrackNodeClass::seen decides per class)
    bool channelKeysEvery = host16_live::automation_value_other_channel_keys;   // else raw = the 15 value on lane 1025 only
    bool pluginParamRoute = false;  // plugin lane -> [[lane+0x50]+0xc8] VstCtrlInternalEffect -> unit tree -> VstParamValue (+0x24 == key) min / max   O10
// R18-A<<
    // P2 R32 (default false; kConfirm below is unchanged and leaves both false). false = only the :audit=1 observation answers.
    bool instrumentIds = kInstrumentIdsObserved;        // PP1 values of explicit IDs on one exact attached VstInstrumentChannel instance
    bool instrumentOwnerLane = kInstrumentLaneObserved;  // track_id=owner: the one track whose lane has this device, controller and key
};
// R16-N12 (2026-12-21) flipped BY DATA from the live window R15-L12 on build 9cfdefb343682772 (handoff/notes/R15-L12-live.md,
// results/r15-window/run16/c16-S1-C.json; fixtures copied to results/r16-native/fixtures/live-L12/):
//   O1 confirmed: AV L-vol walked 6/6 (head/tail param events, prev18 6, owner38 6, store 0 on every point), AV pan 3/3,
//      OI L-step 5/5, OI L-cont 8 read under the old audit cap (equal to 15's first 8)       -> pointList, pointLinks, propertyStore
//   O4 confirmed: lane prev18 / owner38 agree on all 55 lanes of AV and OI                    -> laneLinks
//   O5 confirmed: descriptor cached + key == lane key on all 55 lanes                         -> descriptorCached
//   O7 confirmed (instrument track OI): 4267 / 4266 sit in the +0x60 node                     -> midiNodeDelegation
//   O3 ticks on the MAIN project's channel lane only (points 4-6 = 13920 / 19680 / 24000; the fixed-tempo twin was not
//      observable)                                                                            -> startDomain = ProjectTicks480, pluginStartGated
//   O2 holds for channel lanes (L-vol, pan to 9 digits) and the continuous plugin lane; REFUTED for the stepped plugin
//      lane (raw 1,1,23,23,0 vs 15 0.0434782617,...,1,0 = step / 23); the step count / range route from a lane to its
//      VstParamValue is not resolved statically                                               -> valueNormalisation, pluginValueGated
//   O6 REFUTED: every lane's +0x50 owner is MAutomationTrack @0 (15 expects VstCtrlPanner @1248 for pan); no other owner
//      signal resolved statically                                                             -> laneOwnerKind stays false (pan refused)
// R17-F1 (2026-12-22) flipped BY DATA from the live window R17-L14 on build ff57dd722459838d (results/r17-window/run16/
//   c16-S1-C.json, audit rows of the instrument track OI): O3 ticks on PLUGIN lanes too -- 4267 points 1-8 start_f64_0x58
//   11700 / 12300 / 12890 / 12900 / 13500 / 14100 / 14700 / 15290 and 4266 points 1-5 16500 / 17090 / 17100 / 18290 / 18300
//   = the 15 oracle's ticks bit for bit (not seconds: the 15 seconds there are 12.2..19.2), the same MParamEvent +0x58 as the
//   channel lanes                                                                             -> pluginStartGated = false
//   (pluginValueGated is unchanged: value normalisation of plugin lanes is the R18 automation lane's work.)
static constexpr Confirm kConfirm = {true, true, true, StartDomain::ProjectTicks480, true, true, true, false, true, false /* R17-F1 */, true};

// ── classes the reader admits (exact vtable RVA + RTTI name + this-offset; size = sized delete in the 16 file) ──────
// For the integrator: these rows are NOT in host16_observation_classes.hpp (owned by the class-table implementer) except
// MAutomationNode@0 / MAutoListNode@0; the reader validates against THIS table (vtable constant AND live RTTI).
struct ClassRow { uintptr_t vtRva; const char* rtti; uint32_t thisOffset; uint32_t size; const char* role; };
constexpr char kNodeClass[] = ".?AVMAutomationNode@Steinberg@@";
constexpr char kLaneClass[] = ".?AVMAutomationTrackEvent@Steinberg@@";
constexpr char kListClass[] = ".?AVMAutoListNode@Steinberg@@";
constexpr char kPointClass[] = ".?AVMParamEvent@Steinberg@@";
constexpr char kDescClass[] = ".?AVPAutomationCurveAllocated@Steinberg@@";
constexpr char kDescBaseClass[] = ".?AVPAutomationCurve@Steinberg@@";
constexpr char kSimpleClass[] = ".?AVMEventCurveSimple@Steinberg@@";
constexpr char kBezierClass[] = ".?AVMParamEventCurveRationalBezier@Steinberg@@";
constexpr char kLinearOpClass[] = ".?AUSegmentOperator@LinearCurve@Curves@Lego@Steinberg@@";
constexpr char kStepOpClass[] = ".?AUSegmentOperator@StepCurve@Curves@Lego@Steinberg@@";
constexpr char kBezierOpClass[] = ".?AUSegmentOperator@RationalBezierCurve@Curves@Lego@Steinberg@@";
static constexpr ClassRow kClassRows[] = {
    {0x4209b38, kNodeClass, 0, 400, "Container"}, {0x4209cd0, kNodeClass, 272, 400, "Container"}, {0x4209d50, kNodeClass, 280, 400, "Container"},
    {0x4209020, kLaneClass, 0, 1112, "Lane"}, {0x42094f8, kLaneClass, 32, 1112, "Lane"}, {0x4209608, kLaneClass, 64, 1112, "Lane"},
    {0x4209670, kLaneClass, 424, 1112, "Lane"}, {0x42096a0, kLaneClass, 432, 1112, "Lane"},
    {0x4209f78, kListClass, 0, 272, "Container"},
    {0x4205e48, kPointClass, 0, 104, "Element"}, {0x42061f0, kPointClass, 32, 104, "Element"}, {0x4206300, kPointClass, 64, 104, "Element"},
    {0x4206360, kPointClass, 80, 104, "Element"},
    {0x420d018, kDescClass, 0, 336, "Aux"}, {0x420d160, kDescClass, 24, 336, "Aux"},
    {0x420ce70, kDescBaseClass, 0, 336, "Aux"}, {0x420cfb8, kDescBaseClass, 24, 336, "Aux"},
    {0x44694d0, kSimpleClass, 0, 24, "Aux"}, {0x41d5750, kBezierClass, 0, 40, "Aux"},
    {0x47ab080, kLinearOpClass, 0, 8, "Aux"}, {0x47ab0c8, kStepOpClass, 0, 8, "Aux"}, {0x47ab220, kBezierOpClass, 0, 64, "Aux"},
};
constexpr uint32_t kNodeSize = 400, kLaneSize = 1112, kListSize = 272, kPointSize = 104, kDescSize = 336, kSimpleSize = 24, kBezierSize = 40;
constexpr uint32_t kSegmentOpWindow = 8;   // SegmentOperator Linear / Step: no sized delete in the file -> vtable-only window (RationalBezier: sized delete 64); only the vtable is read

// ── track classes whose automation node is the field at +0x60 (MEvent slot 123) ─────────────────────────────────────
// Ordinary host entry. Leave internal checks to Cubase. Do not inspect or call the checks directly.



// +0x60 = the lanes 15 lists). Audio: R17-L14 volume lane, ticks AND seconds 6/6 bit-equal. Instrument: R17-L14 lanes 4266 /
// 4267, start 13/13 = the 15 ticks. Every other kind: its own record in tools/live_records16.json, never by analogy.
// atRoot = admitted in the root walk (R18-A: Device / Drum / Sampler are reached through the tracks walk only).
// secondsSeen = the automation SECONDS of this kind were compared (orchestrator ruling 2026-12-22: instrument tracks matched in
// ticks only, so their seconds stay withheld until the record automation_kind_instrument exists).
struct TrackNodeClass { uintptr_t vtRva; const char* rtti; bool delegated; bool seen; bool secondsSeen; bool atRoot; };
static constexpr TrackNodeClass kTrackNodeClasses[] = {
    {0x41dc7e0, ".?AVMAudioTrackEvent@Steinberg@@", false, true, true, true},
    {0x4482f80, ".?AVMFolderTrack@Steinberg@@", false, host16_live::automation_kind_folder, host16_live::automation_kind_folder, true},
    {0x425d0b8, ".?AVMMidiTrackEvent@Steinberg@@", true, host16_live::automation_kind_midi, host16_live::automation_kind_midi, true},
    {0x425d948, ".?AVMInstrumentTrackEvent@Steinberg@@", true, true, host16_live::automation_kind_instrument, true},
// R18-A>> nested track classes (reached only through the tracks walk, kConfirm.nestedTracks): FX / Group channel tracks are
// MDeviceTrackEvent (slot 123 = the same leaf as Audio / Folder); Drum / Sampler tracks use the delegated getter (as MIDI)
    {0x447c3d0, ".?AVMDeviceTrackEvent@Steinberg@@", false, host16_live::automation_kind_device, host16_live::automation_kind_device, false},
    {0x425e1e0, ".?AVMDrumTrackEvent@DrumTrack@Steinberg@@", true, host16_live::automation_kind_drum, host16_live::automation_kind_drum, false},
    {0x4333590, ".?AVMSamplerTrackEvent@Steinberg@@", true, host16_live::automation_kind_sampler, host16_live::automation_kind_sampler, false},
// R19-I (F7): root tracks whose class was "skipped" although slot 123 is the SAME pinned leaf (mov rax,[rcx+60h]; ret):
// marker, ruler, chord, arranger, tempo, signature, transpose, video. Their node is read (normally null = no automation).
    {0x4299b00, ".?AVMMarkerTrackEvent@Steinberg@@", false, false, false, true},
    {0x45a89e0, ".?AVMTimeScaleTrack@Steinberg@@", false, false, false, true},
    {0x4227bd0, ".?AVMChordTrackEvent@Steinberg@@", false, false, false, true},
    {0x42c42d8, ".?AVMPlayRangeTrackEvent@Steinberg@@", false, false, false, true},
    {0x4475ca8, ".?AVMTempoTrackEvent@Steinberg@@", false, false, false, true},
    {0x4473d40, ".?AVMSignatureTrackEvent@Steinberg@@", false, false, false, true},
    {0x435ec40, ".?AVMTransposeTrackEvent@Steinberg@@", false, false, false, true},
    {0x4361cc8, ".?AVMVideoTrackEvent@Video@Steinberg@@", false, false, false, true},
// R18-A<<
};

// ── offsets ─────────────────────────────────────────────────────────────────────────────────────────────────────────
namespace off {
constexpr uint32_t kTrackNode = 0x60;                                  // track primary -> MAutomationNode (slot 123 leaf; live J05/J07)
constexpr uint32_t kNodeRoot = 0x30;                                   // MAutomationNode -> MRoot primary (live J05/J07)
constexpr uint32_t kNodeIface272 = 0x110, kNodeCollection = 0x118;     // @272 / @280 subobjects (15 `collection` = @280)
constexpr uint32_t kListHead = 0xb0, kListTail = 0xb8;                 // CmIDLinkedList embedded at +0x98 (node: live; autolist: gated)
constexpr uint32_t kListIdCounter = 0xa8;                              // NOT a count (J07: 51 with head == tail): audit only
constexpr uint32_t kNext = 0x10, kPrev = 0x18, kOwner = 0x38;          // MEvent element links
constexpr uint32_t kGeneric = 0x20;                                    // @32 generic interface (ids: object + 0x20, as R9)
constexpr uint32_t kLaneOwner = 0x50;                                  // slot 137 leaf `mov rax,[rcx+50h]`
constexpr uint32_t kLaneContainer = 0x58;                              // slot 29 reads [rcx+58h]; NEVER via slot 70
constexpr uint32_t kLaneFlags = 0x78;                                  // Host check.
constexpr uint32_t kLaneLookupIface = 0x1a8;                           // @424: what the 15 collection lookup returns (15 `lane`)
constexpr uint32_t kLaneKey = 0x1b8;                                   // u32 native key (find-by-key compares it)
constexpr uint32_t kLaneDescriptorCached = 0x1d8;
constexpr uint32_t kDescKey = 0x30;
constexpr uint32_t kPointStore = 0x28, kPointFlags = 0x30, kPointShapeIface = 0x40, kPointCurve = 0x48, kPointFloatIface = 0x50;
constexpr uint32_t kPointStart = 0x58, kPointValue = 0x60;
constexpr uint32_t kCurveInterp = 0x10, kBezierX = 0x18, kBezierY = 0x1c, kBezierW = 0x20;
constexpr uint32_t kAltContainerFlag = 0x80000;
constexpr uint32_t kPluginKeyBias = 0x1069;                            // plugin lane key = VST3 ParamID + 0x1069
}  // namespace off
static_assert(off::kLaneDescriptorCached + 8 <= kLaneSize && off::kLaneKey + 4 <= kLaneSize && off::kLaneLookupIface + 8 <= kLaneSize, "lane reads stay inside MAutomationTrackEvent");
static_assert(off::kListTail + 8 <= kNodeSize && off::kNodeCollection + 8 <= kNodeSize && off::kListTail + 8 <= kListSize, "list reads stay inside the node / list");
static_assert(off::kPointValue + 4 <= kPointSize, "point block stays inside MParamEvent");
static_assert(off::kBezierW + 4 <= kBezierSize && off::kCurveInterp + 8 <= kSimpleSize, "curve reads stay inside the curve objects");
static_assert(off::kDescKey + 4 <= kDescSize, "descriptor key inside PAutomationCurve");

// ── field table (the handoff's table is generated from these rows; tests check every used field has one) ────────────
struct FieldRow { const char* id; const char* cls; uint32_t offset; Conf confidence; bool confirmed; const char* reason; const char* observation; };
static constexpr FieldRow kFields[] = {
    {"track.automationNode", "MAudio/MMidi/MInstrumentTrackEvent, MFolderTrack", off::kTrackNode, Conf::High, true, nullptr, "J05/J07 live + slot 123 leaf pin"},
    {"node.root", "MAutomationNode", off::kNodeRoot, Conf::High, true, nullptr, "J05/J07 live (MRoot@0)"},
    {"node.laneHead", "MAutomationNode", off::kListHead, Conf::High, true, nullptr, "J07 live (MAutomationTrackEvent) + iterator ctor pin [rdi+0xb0]"},
    {"node.laneTail", "MAutomationNode", off::kListTail, Conf::High, true, nullptr, "J07 live (MAutomationTrackEvent)"},
    {"lane.next", "MAutomationTrackEvent", off::kNext, Conf::High, true, nullptr, "iterator next pin [rdi+0x10]"},
    {"lane.prev", "MAutomationTrackEvent", off::kPrev, Conf::Medium, kConfirm.laneLinks, "lane_previous_link_unconfirmed", "O4"},
    {"lane.listOwner", "MAutomationTrackEvent", off::kOwner, Conf::Medium, kConfirm.laneLinks, "lane_list_owner_link_unconfirmed", "O4"},
    {"lane.key", "MAutomationTrackEvent", off::kLaneKey, Conf::High, true, nullptr, "find-by-key pin cmp [rbx+0x1b8]"},
    {"lane.container", "MAutomationTrackEvent", off::kLaneContainer, Conf::High, true, nullptr, "slot 29 pin reads [rcx+0x58]"},
    {"lane.flags78", "MAutomationTrackEvent", off::kLaneFlags, Conf::High, true, nullptr, "static: the slot 70 getter tests [rcx+0x78] (never called, not pinned)"},
    {"lane.owner", "MAutomationTrackEvent", off::kLaneOwner, Conf::High, true, nullptr, "slot 137 pin mov rax,[rcx+0x50] (owner CLASS reported; its kind gated)"},
    {"lane.ownerKind", "MAutomationTrackEvent", off::kLaneOwner, Conf::Low, kConfirm.laneOwnerKind, "lane_owner_kind_unconfirmed", "O6 (refuted live R15-L12: owner MAutomationTrack @0 on every lane)"},
    {"lane.descriptorCached", "MAutomationTrackEvent", off::kLaneDescriptorCached, Conf::Medium, kConfirm.descriptorCached, "lane_descriptor_cache_unconfirmed", "O5"},
    {"list.head", "MAutoListNode", off::kListHead, Conf::Medium, kConfirm.pointList, "point_list_head_tail_unconfirmed_on_build", "O1"},
    {"list.tail", "MAutoListNode", off::kListTail, Conf::Medium, kConfirm.pointList, "point_list_head_tail_unconfirmed_on_build", "O1"},
    {"point.next", "MParamEvent", off::kNext, Conf::Medium, kConfirm.pointLinks, "point_links_unconfirmed_on_build", "O1"},
    {"point.prev", "MParamEvent", off::kPrev, Conf::Medium, kConfirm.pointLinks, "point_links_unconfirmed_on_build", "O1"},
    {"point.owner", "MParamEvent", off::kOwner, Conf::High, kConfirm.pointLinks, "point_links_unconfirmed_on_build", "O1 (offset HIGH: slot 75 pin)"},
    {"point.flags", "MParamEvent", off::kPointFlags, Conf::High, true, nullptr, "@64 slot 10 pin reads [rcx-0x10] = +0x30"},
    {"point.propertyStore", "MParamEvent", off::kPointStore, Conf::Medium, kConfirm.propertyStore, "point_property_store_unconfirmed", "O1"},
    {"point.shapeIface", "MParamEvent", off::kPointShapeIface, Conf::High, true, nullptr, "RTTI this-offset 64"},
    {"point.curve", "MParamEvent", off::kPointCurve, Conf::High, true, nullptr, "@64 slot 6 pin [[rcx+8]+0x10]"},
    {"point.start", "MParamEvent", off::kPointStart, Conf::High, true, nullptr, "slot 27 pin movsd [rcx+0x58] (OFFSET only)"},
    {"point.startDomain", "MParamEvent", off::kPointStart, Conf::Medium, kConfirm.startDomain != StartDomain::Unconfirmed, "start_time_domain_unconfirmed", "O3 + twin"},
    {"point.value", "MParamEvent", off::kPointValue, Conf::High, true, nullptr, "@80 slot 3 / @64 slot 7 / slot 47 pins"},
    {"point.valueNormalisation", "MParamEvent", off::kPointValue, Conf::Medium, kConfirm.valueNormalisation, "value_normalisation_unconfirmed", "O2"},
    {"curve.interpolator", "MEventCurveSimple / MParamEventCurveRationalBezier", off::kCurveInterp, Conf::High, true, nullptr, "@64 slot 6 pin"},
    {"curve.bezierXyw", "MParamEventCurveRationalBezier", off::kBezierX, Conf::High, true, nullptr, "slot 20 pin movss [rcx+0x18] / +0x1c / +0x20"},
    {"track.nodeDelegation", "MMidiTrackEvent / MInstrumentTrackEvent", off::kTrackNode, Conf::Medium, kConfirm.midiNodeDelegation, "midi_instrument_track_automation_node_delegate_not_evaluated", "O7"},
};

// ── code pins: slot target + accessor bytes in the LIVE image (tools/pins16.json; checked before every walk) ───────
struct SlotPin { uintptr_t vt; unsigned slot; uintptr_t target; const char* hex; };
static constexpr SlotPin kSlotPins[] = {
    {0x4209f78, 32, 0x1731c30, "05:15339e5f42f2ebe914e6de52f3913b787c35a77e36a6082f8a587b0a27328abf"},   // MAutoListNode: domain = [list+0x38]
    {0x41dc7e0, 123, 0x1a346c0, "05:ca3aab76b94acd7081ad378320443ef2f9a4c3551ec59cde6a86c27d7062522a"}, {0x4482f80, 123, 0x1a346c0, "05:ca3aab76b94acd7081ad378320443ef2f9a4c3551ec59cde6a86c27d7062522a"},
    {0x4299b00, 123, 0x1a346c0, "05:ca3aab76b94acd7081ad378320443ef2f9a4c3551ec59cde6a86c27d7062522a"}, {0x45a89e0, 123, 0x1a346c0, "05:ca3aab76b94acd7081ad378320443ef2f9a4c3551ec59cde6a86c27d7062522a"}, {0x4227bd0, 123, 0x1a346c0, "05:ca3aab76b94acd7081ad378320443ef2f9a4c3551ec59cde6a86c27d7062522a"}, {0x42c42d8, 123, 0x1a346c0, "05:ca3aab76b94acd7081ad378320443ef2f9a4c3551ec59cde6a86c27d7062522a"},   // R19-I (F7)
    {0x4475ca8, 123, 0x1a346c0, "05:ca3aab76b94acd7081ad378320443ef2f9a4c3551ec59cde6a86c27d7062522a"}, {0x4473d40, 123, 0x1a346c0, "05:ca3aab76b94acd7081ad378320443ef2f9a4c3551ec59cde6a86c27d7062522a"}, {0x435ec40, 123, 0x1a346c0, "05:ca3aab76b94acd7081ad378320443ef2f9a4c3551ec59cde6a86c27d7062522a"}, {0x4361cc8, 123, 0x1a346c0, "05:ca3aab76b94acd7081ad378320443ef2f9a4c3551ec59cde6a86c27d7062522a"},   // R19-I (F7)
      // audio / folder: node = [track+0x60]
    {0x425d0b8, 123, 0x2263cb0, "09:de6a7940819676114c24e2e19757a6270f7072c73e9cacfc21c48a48e6af4b2b"}, {0x425d948, 123, 0x2263cb0, "09:de6a7940819676114c24e2e19757a6270f7072c73e9cacfc21c48a48e6af4b2b"},   // midi / instrument (delegate, then the leaf)
    {0x4209020, 29, 0x2778b60, "0a:849836033669c60955286a33810cbd46c1264f17e991885df8172b2b7abe614a"},                                       // lane: [rcx+0x58]
    {0x4209020, 137, 0x166e520, "05:348f66ab6477e09117e6c12cb0678a98b055b77b3de62353f9326ab99e0c27f9"},                                                // lane owner [rcx+0x50]
    {0x4205e48, 27, 0x168af70, "06:4890d41f8c81488eca026c224f6d8138c506f7afa1b07a3fdccf2b34a4a05a3e"},                                               // point start [rcx+0x58]
    {0x4205e48, 75, 0x15f5e20, "05:20079dcb13f6f722cbd484a7ab5f1afc081ce44433d165cfd9f3a95d2d319332"},                                                 // point owner [rcx+0x38]
    {0x4206300, 6, 0x27061f0, "09:a8b3e58c585e70d11d80649e2223a1661f065b324442578d862ce54bd42371c9"},                                          // @64: curve = [this+8] (= +0x48), interpolator [curve+0x10]
    {0x4206300, 7, 0x18844c0, "05:d4df52e1a6d02c72c05376ab52e43bc0ceb77b4a4b5dd329a0a1c2abc972bfb8"},                                                  // @64: value [rcx+0x20] (= +0x60)
    {0x4206300, 10, 0x1884f60, "04:eef721209164961cbe4c45ded32aa3fb3e68595fa8a859c84e367dee3f18676a"},                                                   // @64: flags [rcx-0x10] (= +0x30)
    {0x4206360, 3, 0x1884490, "06:c4cf8b26658a3c5813a3d005045b8cf672e9a71eabae286f4ef237cf45d84876"},                                                // @80: value [rcx+0x10] (= +0x60)
    {0x41d5750, 20, 0x270c5e0, "0f:6d281e4a0bbce5be790f5db0aabab4a5d97b3d84458ffeadd0ed6f271de10c73"},                             // bezier: x [rcx+0x18] first
    {0x420d160, 3, 0x16693c0, "04:38058506e8e859d5be73a33baa621352c08ea01f2224ee170173253757193941"},                                                    // descriptor @24: key [rcx+0x18] (= +0x30)
};
struct InsPin { uintptr_t rva; const char* hex; const char* what; };
static constexpr InsPin kInsPins[] = {
    {0x274e82d, "07:30172ca85898b236ce41a74aff38e75295bdcdc878784b35d2ef16bb0492785d", "lane iterator ctor: first = [list+0xb0]"},
    {0x274fd7b, "04:7b9a4b8a5afa0228cf460008eb959e00214ffdac4978e7cc092a064f5e1acea6", "lane iterator next: [cur+0x10]"},
    {0x18a68de, "06:a9ca73f5a44836284d72371d175f5f0c0b8c14257b4b9b7c37dc3b440f201cb4", "find-by-key: cmp [lane+0x1b8], key"},
    {0x18a68ad, "05:046ba18baeefb7e1b9fcd4e0de972178a4af70dff7aa38957d831f6bcb738da4", "find-by-key: call the lane iterator 0x27848c0"},
};

// ── curve shapes (15 client core/automation.py observed_channel_shapes / host_caps curve_shapes, 16 values) ──────────
struct CurveShape { const char* clientName; uintptr_t rva; int shapeKind; };
static constexpr CurveShape kCurveShapes[] = {
    {"owner_kind1", 0x44694d0, 1}, {"owner_kind2", 0x41d5750, 2}, {"linear", 0x47ab080, 1}, {"step", 0x47ab0c8, 1}, {"bezier_interpolator", 0x47ab220, 2},
};

// ── bounds ──────────────────────────────────────────────────────────────────────────────────────────────────────────
constexpr unsigned kMaxLanesPerNode = 1u << 20;   // lanes of one track
constexpr unsigned kMaxLanes = 1u << 20;          // lanes per walk (all tracks)
constexpr unsigned kMaxPointsPerLane = 1u << 20;  // points of one lane (exact op)
constexpr unsigned kCandidatePoints = 16;     // = 15 inspect_mixer_automation_lane_candidates cap
constexpr unsigned kMaxPoints = 1u << 20;         // point rows per walk
constexpr unsigned kPageLanes = 64;           // lanes per candidates reply (15: 16 and `truncated`)
constexpr unsigned kAuditPoints = 8;          // raw starts reported per lane in audit=1

}  // namespace host16_automation_profile
// R18-A>> pass 2: the value codecs (gain law, plugin normalisation), pure arithmetic
#include "host16_automation_codec.hpp"
// R18-A<<
