#pragma once
// R14-D (2026-12-21): the mixer group's operations on the 16 read chain that are NOT served on this build, each with
// the named reason (static reading of the 16 exe; R14-D-mixer.md section 4). Routed by the read chain (owns / dispatch)
// so the refusal carries the reason instead of the identity service's generic one. Never listed as enabled.
#include <cstddef>
#include <cstring>
namespace host16 { namespace mixer_ops {
struct Unavailable { const char* operation; const char* reason; };
static constexpr Unavailable kUnavailable[] = {
    // The channel PARAMETER route (15: node @72 slot 8 parameter(name) + parameter slots 17/28/29) is not read-only on 16:
    // @64 slot 4 copies the key into a new FString (allocates), allocates for "disableAutomation" and stores [node+0x118],
    // and dispatches to primary slot 114 (per class); the wrapper 0x3a910e0 AddRefs. Slot 17 formats into a heap FString.
    {"inspect_mixer_field_raw", "use_set_channel_parameter_mode_g_on_16(it reads the profiled keys from memory at any level; the host lookup itself allocates and is not called)"},
    // inspect_mixer_routing_destinations and inspect_insert_slot_controls: served from memory since R18-C (host16_mixer_write.inc)
    {"inspect_insert_slot_power", "use_inspect_insert_slot_controls_on_16(it reads power and bypass from memory at any level)"},
};
inline const char* unavailable(const char* op, size_t n) {
    for (const auto& u : kUnavailable) if (strlen(u.operation) == n && !memcmp(u.operation, op, n)) return u.reason;
    return nullptr;
}
}}  // namespace host16::mixer_ops
