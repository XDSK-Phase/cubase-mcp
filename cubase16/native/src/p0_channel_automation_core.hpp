#pragma once
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string_view>
#include "host_profile.hpp"   // R1-N1: bridgeSendSlotBound() (8 on the 15 profile)

namespace p0_channel_automation {

// R1-N1: "send<N>_level", N = 0 .. bridgeSendSlotBound()-1, one or two decimal digits, no leading
// zero. On the 15 profile (bound 8) this accepts exactly send0_level..send7_level, as the D156
// single-digit rule did; send8_level..send15_level and every longer form stay refused there.
inline bool sendLevelIndex(std::string_view name, int& index) {
    if (name.size() < 11 || name.size() > 12 || name.substr(0, 4) != "send") return false;
    const size_t digits = name.size() - 10;
    if (name.substr(4 + digits) != "_level") return false;
    int value = 0;
    for (size_t i = 0; i < digits; ++i) {
        const char c = name[4 + i];
        if (c < '0' || c > '9') return false;
        value = value * 10 + (c - '0');
    }
    if (digits == 2 && name[4] == '0') return false;
    if (value >= bridgeSendSlotBound()) return false;
    index = value;
    return true;
}

enum class ParameterFamily { Channel, Panner, Send };
struct Parameter {
    ParameterFamily family;
    const char* symbol;
    uint32_t key;
    uintptr_t member;
    int send = -1;
};

inline bool selectParameter(std::string_view name, Parameter& out) {
    if (name == "volume") out = {ParameterFamily::Channel, "volume", 0x401, 0x988};
    else if (name == "mute") out = {ParameterFamily::Channel, "mute", 0x403, 0x870};
    else if (name == "pan") out = {ParameterFamily::Panner, "panX", 0x1069, 0xab8};
    else if (int send = -1; sendLevelIndex(name, send))
        out = {ParameterFamily::Send, "volume", 0x1001, 0x300, send};
    else return false;
    return true;
}

struct Scope {
    uint32_t pid = 0;
    uintptr_t root = 0;
    uint64_t epoch = 0;
    uint32_t serial = 0;
    char parameterKey[16]{};
    Parameter parameter{};
};

inline bool parseScope(const char* text, Scope& target) {
    if (!text || std::strlen(text) > 144) return false;
    unsigned pid = 0, serial = 0;
    unsigned long long root = 0, epoch = 0;
    int consumed = 0;
    Scope out;
    if (std::sscanf(text, "expected_pid=%u:expected_root=%llx:track_id=%llx-%u:parameter_key=%15[a-z0-9_]%n",
                    &pid, &root, &epoch, &serial, out.parameterKey, &consumed) != 5 ||
        consumed <= 0 || text[consumed] || !pid || !root || !epoch || !serial ||
        !selectParameter(out.parameterKey, out.parameter)) return false;
    char canonical[145]{};
    const int length = std::snprintf(canonical, sizeof(canonical),
                                    "expected_pid=%u:expected_root=%llx:track_id=%llx-%u:parameter_key=%s",
                                    pid, root, epoch, serial, out.parameterKey);
    if (length != consumed ||  compat_pins::compare(text, canonical, length)) return false;
    out.pid = pid;
    out.root = static_cast<uintptr_t>(root);
    out.epoch = epoch;
    out.serial = serial;
    target = out;
    return true;
}

// Make total owner resolution depend on the formal key and canonical symbol.
template<class Reader>
bool exactFormalMember(Reader& read, const Parameter& expected) {
    const int count = read.count();
    if (count < 1 || count > 4096) return false;
    bool found = false;
    for (int i = 0; i < count; ++i) {
        const int key = read.key(i);
        if (key < 0) continue;
        char symbol[128]{};
        const bool matches = read.symbol(key, symbol, sizeof(symbol)) && !std::strcmp(symbol, expected.symbol);
        if (matches != (uint32_t(key) == expected.key)) return false;
        if (!matches) continue;
        if (found) return false;
        found = true;
    }
    return found;
}

} // namespace p0_channel_automation
