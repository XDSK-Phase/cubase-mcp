#pragma once

#include <charconv>
#include <cmath>
#include <cstdint>
#include <optional>
#include <string_view>

namespace p0_transport {

enum class Action { Inspect, Position, Locators };

struct Request {
    uint32_t pid = 0;
    uintptr_t root = 0;
    double first = 0;
    double second = 0;
};

static bool take(std::string_view& wire, std::string_view key, std::string_view& value) {
    if (wire.substr(0, key.size()) != key) return false;
    wire.remove_prefix(key.size());
    const auto colon = wire.find(':');
    value = wire.substr(0, colon);
    if (colon != std::string_view::npos && colon + 1 == wire.size()) return false;
    wire.remove_prefix(colon == std::string_view::npos ? wire.size() : colon + 1);
    return !value.empty();
}

template<class Value>
static bool number(std::string_view field, Value& result, int base = 10) {
    const auto converted = std::from_chars(field.data(), field.data() + field.size(), result, base);
    return converted.ec == std::errc{} && converted.ptr == field.data() + field.size();
}

static bool seconds(std::string_view field, double& result) {
    const auto converted = std::from_chars(field.data(), field.data() + field.size(), result);
    return converted.ec == std::errc{} && converted.ptr == field.data() + field.size()
        && std::isfinite(result);
}

static bool parse(std::string_view wire, Action action, Request& request) {
    std::string_view field;
    if (wire.size() > 192 ||
        !take(wire, "expected_pid=", field) || !number(field, request.pid) || !request.pid ||
        !take(wire, "expected_root=", field) || !number(field, request.root, 16) || !request.root) {
        return false;
    }
    if (action == Action::Position) {
        if (!take(wire, "seconds=", field) || !seconds(field, request.first)) return false;
    } else if (action == Action::Locators) {
        if (!take(wire, "left_seconds=", field) || !seconds(field, request.first) ||
            !take(wire, "right_seconds=", field) || !seconds(field, request.second) ||
            request.first > request.second) {
            return false;
        }
    }
    return wire.empty();
}

struct Snapshot {
    double position = 0;
    double left = 0;
    double right = 0;
    double punchIn = 0;
    double punchOut = 0;
    bool playing = false;
    bool recording = false;
    bool cycle = false;
    bool punchLinked = false;
    std::optional<bool> metronomeEnabled;
};

// An automatic meter Stop can wait in the mailbox after the last sample.
// The sample and final dispatch use the same native clock. A seek, changed
// locators or new recording invalidates the pass. Ordinary Stop is untouched.
struct MeterAnchor {
    uint64_t tick = 0;
    double at = 0, left = 0, right = 0;
    bool cycle = false;

    bool parse(std::string_view text) {
        auto pop = [&](std::string_view& value) {
            const auto end = text.find(',');
            if (!end || end == text.npos) return false;
            value = text.substr(0, end);
            text.remove_prefix(end + 1);
            return true;
        };
        std::string_view field;
        if (!pop(field) || !number(field, tick) || !tick || !pop(field) || !seconds(field, at) ||
            !pop(field) || (field != "0" && field != "1")) return false;
        cycle = field == "1";
        return pop(field) && seconds(field, left) && seconds(text, right);
    }
    bool agrees(const Snapshot& state, uint64_t now) const {
        if (now < tick || !state.playing || state.recording || cycle != state.cycle ||
            std::abs(state.left-left) > 0.02 || std::abs(state.right-right) > 0.02) return false;
        const double elapsed = (now-tick) / 1000.0;
        const double gap = state.position - at;
        // Allow block-aligned transport updates and small clock drift.
        const double margin = 0.30 + 0.01 * elapsed;
        if (std::abs(gap-elapsed) <= margin) return true;
        if (!cycle || !(right > left) || at > right+margin || at+elapsed+margin < right ||
            state.position < left-margin || state.position > right+margin) return false;
        const double span = right-left;
        const double wraps = std::round((elapsed-gap)/span);
        return wraps >= 1.0 && std::abs(gap + wraps*span - elapsed) <= margin;
    }
};

// Deploy 32: the cursor moves by itself during playback, so position is compared only when both reads are stopped.
static bool sameSnapshot(const Snapshot& a, const Snapshot& b) {
    return (a.playing || b.playing || a.position == b.position) && a.left == b.left && a.right == b.right &&
        a.punchIn == b.punchIn && a.punchOut == b.punchOut && a.playing == b.playing &&
        a.recording == b.recording && a.cycle == b.cycle && a.punchLinked == b.punchLinked;
}

static bool requested(const Snapshot& state, const Request& request, Action action) {
    return action == Action::Position ? state.position == request.first
        : state.left == request.first && state.right == request.second;
}

static bool needsSeparatePunchPoints(const Snapshot& state, const Request& request) {
    return !state.punchLinked && !requested(state, request, Action::Locators)
        && (state.punchIn != request.first || state.punchOut != request.second);
}

static bool verified(const Snapshot& before, const Snapshot& after, const Request& request, Action action) {
    // Deploy 32: positioning and locators during playback are ordinary hand actions. While playing, the cursor
    // read back must lie at or just after the requested seconds (it keeps running); locators stay exact.
    const bool landed = action == Action::Position && after.playing
        ? after.position >= request.first - 1e-6 && after.position - request.first < 2.0
        : requested(after, request, action);
    if (!landed || before.cycle != after.cycle ||
        before.punchLinked != after.punchLinked) {
        return false;
    }
    const bool punchesSame = before.punchIn == after.punchIn && before.punchOut == after.punchOut;
    if (action == Action::Position) {
        return punchesSame && before.left == after.left && before.right == after.right;
    }
    const bool punchesFollowLocators = before.punchLinked && after.punchIn == after.left
        && after.punchOut == after.right;
    // R9-P15: with the real punch values a linked move must carry the punches with the locators (the host's slot 12
    // target 0x3462fa0 -> 0x3452780 -> 0x3452c50 assigns punchIn/Out from left/right synchronously, before it returns);
    // an unlinked move must leave them (it is refused beforehand unless separate punch points hold, or they already
    // equal the request). Was (punchesSame || punchesFollowLocators), which accepted pre/post-roll read as punch.
    return (before.playing || after.playing || before.position == after.position) && (before.punchLinked ? punchesFollowLocators : punchesSame);
}

}  // namespace p0_transport
