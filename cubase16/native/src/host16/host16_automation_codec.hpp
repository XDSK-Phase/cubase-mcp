#pragma once
// R18-A pass 2 (2026-12-22): the automation VALUE codecs of the Cubase 15 bridge, replicated for Cubase 16 (pure arithmetic,
// nothing called). Included by host16_automation_profile.hpp. NOT host-verified.
//
// Gain law (A5): the 15 bridge converts DAWproject linear gain <-> the stored volume-lane float through the host converter
// service (automation-formal-gain-converter-v5.inc: slot 3 forward 15 0x44edd30, slot 4 inverse 0x44edf00 -> 0x44ee6b0).
// On 16 the same functions are VolumeHelper slot 3 0x39e5b30 / slot 4 0x39e6090 -> 0x39e60a0, bodies equal to 15 after
// normalisation (constants compared by value); they never read `this` and call only the CRT math imports, so they are
// replicated here in the binary's own operation order (multiply by k, never divide by 32767). The bridge checks the four
// bodies' digests (kGainLawBodies) and the slot entries (kAutoReadPins) before using this replica.
// Mode 0 only (the default law, "VST Mixer" setting 2.0 or unread; 16 memory [[0x5943ad0]+0xc40] != 4.0); mode 1 has no
// oracle and is refused by name. Checked offline against the 15 oracle L-vol points: forward bit-equal, inverse exact.
//
// Plugin codec (O10). A CONTINUOUS parameter's lane stores the played value itself, 0..1, although the parameter's native range is
// 0..32767. The 15 bridge multiplies by 32767 (plugin-lane-continuous-value-codec.hpp:15-19) and the 15 client cancels that by sending
// normalized / 32767 (client core/automation.py:1212-1236, measured: every stored value above 1 plays as 1.0); it reports the stored
// value as `normalized` (:820-838). There is no such pair on 16: the wire value is the played value, so nothing is scaled here.
// Live on 16, key 4267, range 0..32767, mode 2: astra-live22b packet 46 and astra-live30 packet 43 store 0.015625 .. 0.984375, the ten
// values 15 reports as `normalized` for the same project (r16-native/fixtures/live-L12/oracle15-main-v2-reopened.json).
// A STEPPED parameter (mode 1 / 3) stores its native value, n = (v - min) / (max - min) in binary32 (key 4266: 1, 1, 23, 23, 0 of 0..23
// is 1/23, 1/23, 1, 1, 0 on 15). Writing follows 15 build 53 (plugin-lane-continuous-value-codec.hpp:20-34). 15 asks the controller for the
// step count N; Cubase stored it in the range when it made the parameter: N > 0 -> 0..N, mode 1 when N is 1, else 3 (15 0x2c5a510 and
// 16 0x2098510, r18-automation/pass2/plugin/FINDINGS.json vpv.rangeFromStepCount), so the range names N.
#include <math.h>
#include <stdint.h>
#include "host16_automation_rows.hpp"

namespace host16_automation_codec {

// ── the gain law, mode 0 (15 0x44edd30 / 0x44ee6b0 = 16 0x39e5b30 / 0x39e60a0) ──
namespace gain {
constexpr double kK = 3.051850947599719e-05;   // 1/32767 as the binary stores it (bits 3f00002000400080)
constexpr double kFull = 32767.0;
inline double forward0(double x, bool clamp = true) {
    if (0.5 > x) { const double y = x * 698482688.0; return (y >= 0 ? sqrt(y) : NAN) * kK; }
    if (1.0 > x) return (x + 0.80357142857) * 14336.0 * kK;
    if (x > 2.0 && clamp) return kFull * kK;
    if (x == 1.0) return 25856.0 * kK;
    return ((x + 2.74128201418) * 6911.0 + 1e-07) * kK;
}
inline double inverse0(double v) {
    const double y = v * kFull;
    if (18688.0 > y) return y * (y * 1.43167471e-09);
    if (0.001 > fabs(y - 25856.0)) return 1.0;
    if (25856.0 > y) return y * 6.975446428e-05 - 0.80357142857;
    if (y == kFull) return 2.0;
    return y * 0.00014469686 - 2.74128201418;
}
// 15 automationLinearGainToNativeV5: finite, >= 0; the bridge stores (float)result
inline bool encode(double linearGain, float& raw) {
    if (!isfinite(linearGain) || linearGain < 0) return false;
    const double r = forward0(linearGain, true);
    if (!isfinite(r)) return false;
    raw = static_cast<float>(r);
    return isfinite(raw) != 0;
}
// 15 automationNativeToLinearGainV5: finite and >= 0
inline bool decode(float native, double& linear) {
    if (!isfinite(native)) return false;
    linear = inverse0(static_cast<double>(native));
    return isfinite(linear) && linear >= 0;
}
}  // namespace gain

// ── the plugin parameter codec (15 build 53) ──
namespace plugin {
enum : uint32_t { kModeToggle = 1, kModeContinuous = 2, kModeStepped = 3 };   // VstParamValue [+0x20] & 0xf (ctor)
struct Range { bool ok = false; float min = 0, max = 0; uint32_t mode = 0; };
inline bool rangeOk(const Range& r) { return r.ok && isfinite(r.min) && isfinite(r.max) && r.min < r.max; }
// 15 qualifies a continuous lane by the native range 0..32767 (its refusal name below); a range of 0..1 has the same meaning either way.
inline const char* rangeWhy(const Range& r) {
    if (r.mode != kModeContinuous || (r.min == 0 && (r.max == 32767 || r.max == 1))) return nullptr;
    return "continuous_native_parameter_range_not_observed_0_32767";
}
// A continuous point above 1 was written with the factor by an old client; it plays as 1.0 (15 core/automation.py:838, 922-924).
inline bool abovePlayed(const Range& r, float v) { return r.mode == kModeContinuous && v > 1; }
inline bool decode(const Range& r, float v, float& n) {
    if (!rangeOk(r) || rangeWhy(r) || !isfinite(v) || v < r.min || v > r.max) return false;
    if (r.mode == kModeContinuous) { n = v < 1 ? v : 1.0f; return true; }
    const float span = r.max - r.min;
    n = (v - r.min) / span;
    return isfinite(n) != 0;
}
inline bool steppedMode(const Range& r) { return r.mode == kModeToggle || r.mode == kModeStepped; }
inline bool encodeContinuous(const Range& r, double normalized, float& raw) {
    if (!rangeOk(r) || r.mode != kModeContinuous || rangeWhy(r) || !isfinite(normalized) || normalized < 0 || normalized > 1) return false;
    raw = normalized == 0 ? 0.0f : static_cast<float>(normalized);
    return true;
}
// 0: the range does not name a step count (never seen; then nothing is written)
inline int stepsOf(const Range& r) {
    if (!rangeOk(r) || !steppedMode(r) || r.min != 0 || r.max < 1 || r.max > 1e6f || r.max != floorf(r.max) || (r.mode == kModeToggle && r.max != 1)) return 0;
    return static_cast<int>(r.max);
}
// 15 pluginLaneStepOfNormalized + pluginLaneStepEncode + the read-back of encodeValue (plugin-point-write-backend.hpp:54-64)
inline bool encodeStep(const Range& r, double normalized, float& raw) {
    const int steps = stepsOf(r);
    if (!steps || !isfinite(normalized) || normalized < 0 || normalized > 1) return false;
    double k = floor(normalized * (steps + 1.0)); if (k > steps) k = steps;
    const volatile float n = static_cast<float>(k / steps), span = r.max - r.min, product = n * span;
    raw = product + r.min;
    float back = 0;
    return decode(r, raw, back) && fabs(static_cast<double>(back) * steps - k) <= 0.25;
}
}  // namespace plugin
}  // namespace host16_automation_codec
