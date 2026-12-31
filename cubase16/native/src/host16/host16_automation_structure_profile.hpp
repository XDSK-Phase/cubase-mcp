#pragma once
#include "host16_trial.hpp"
// Automation structure on 16: which forms this build serves beyond the trunk's. Data, and what this session has seen.
// A form is served when its switch is true (a build made after the live observation, docs/live-checklist.md) OR when this session saw the
// same evidence itself. Session evidence is about the program, not about a project; it ends when the bridge is unloaded. It changes no write
// level, gate row, confirmation flag or live record.
//   ticket   :audit=1 reports everything there is to compare and a ticket; the same request with :observed=<ticket> admits the route, if a
//            fresh walk still gives the same ticket (as in host16_automation_read.inc, au::Admission).
//   by itself  what the bridge can judge alone: an edit whose effect was verified and which one native undo restored exactly, and a host
//            lookup that returned the very lane the memory walk had found.
namespace host16_automation_structure {
// No switch any more, because they ran on Cubase 16 (results/astra-values/int): new, moved and deleted points and the parameter route of a plug-in
// lane (w1/live/a-01, w2/live/c-03, w2b/live/c-01), the lane lookup with the identifier built from memory (w2b/live/c-01/packets-03-autolane/039).
// daily165a 014..017, Serum 2: stable IDs and times, linear to Bezier and back with native Undo.
// Includes the interaction/expected-history suffix, already used by a session after its first qualified undo.
constexpr bool kCurveObserved = true;
constexpr bool kLaneOwnerChannelObserved = false; // the owners of a track's lanes name its mixer channel, on every track class
constexpr bool kSendLaneObserved = false;         // a send level lane belongs to the send slot of the track's channel
constexpr bool kPanLaneObserved = false;          // the pan lane belongs to the panner of the track's channel (O8 on the write path)
struct Switches { bool pointRows, curves, pluginLaneCreate, trackJoin, pluginRoute, sendLanes, panLanes, laneLookup; };
enum Undone : unsigned { kAdded = 1, kMoved = 2, kDeleted = 4, kAddedTogether = 8, kRowForms = 15, kCurved = 16 };
struct TrackFieldRule { unsigned long long vtable = 0; bool itself = false; };   // class of [track +0x50], and whether it holds the channel or is it
struct Session {
    TrackFieldRule fields[8]; unsigned fieldCount = 0;   // observed on tracks whose lanes name the channel; used for tracks of that class without lanes
    const TrackFieldRule* fieldOf(unsigned long long vt) const { for (unsigned i = 0; vt && i < fieldCount; ++i) if (fields[i].vtable == vt) return &fields[i]; return nullptr; }
    void admitField(unsigned long long vt, bool itself) { if (vt && !fieldOf(vt) && fieldCount < 8) fields[fieldCount++] = {vt, itself}; }
    Switches on{}; unsigned undone = 0; uint64_t issued[8] = {}; unsigned next = 0;
    bool knows(uint64_t t) const { for (const uint64_t x : issued) if (t && x == t) return true; return false; }
    void issue(uint64_t t) { if (t && !knows(t)) issued[next++ % 8] = t; }
    void restored(unsigned forms) { undone |= forms; on.pointRows = on.pointRows || (undone & kRowForms) == kRowForms; on.curves = on.curves || (undone & kCurved); }
};
inline Session& session() { static Session s; return s; }
#ifdef HOST16_AUTOMATION_TEST_CURVES   // the overrides are defined together, by the test files only
inline Switches built() { return {true, HOST16_AUTOMATION_TEST_CURVES, true, HOST16_AUTOMATION_TEST_LANE_CHANNEL, true, HOST16_AUTOMATION_TEST_SEND_LANE, HOST16_AUTOMATION_TEST_PAN_LANE, true}; }
#else
constexpr Switches built() { return {true, kCurveObserved, true, kLaneOwnerChannelObserved, true, kSendLaneObserved, kPanLaneObserved, true}; }
#endif
#ifdef HOST16_AUTOMATION_TEST_CURVES
inline bool& scopedDeviceTest202() { static bool enabled = false; return enabled; }
inline bool scopedDevice202() { return scopedDeviceTest202(); }
#else
// mod281a/009, mod281c/009: qualified lane owners only.
constexpr bool kScopedDeviceObserved202 = true;
constexpr bool scopedDevice202() { return kScopedDeviceObserved202; }
#endif
inline Switches now() {
    const Switches b = built(), s = session().on;
    return {b.pointRows || s.pointRows, b.curves || s.curves, b.pluginLaneCreate || s.pluginLaneCreate, b.trackJoin || s.trackJoin, b.pluginRoute || s.pluginRoute, b.sendLanes || s.sendLanes || scopedDevice202(), b.panLanes || s.panLanes || scopedDevice202(), b.laneLookup || s.laneLookup || b.pluginLaneCreate || s.pluginLaneCreate};
}
constexpr unsigned kDetachedCalls = 1;   // one broker lookup per new point (acquireAutomationPoint)
}  // namespace host16_automation_structure
