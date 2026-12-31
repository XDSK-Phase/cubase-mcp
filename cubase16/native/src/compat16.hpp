#pragma once
#include "compat-pins.hpp"

// A reference is two hexadecimal length digits, a colon, and a SHA-256 digest.
// This describes an existing version check. It contains no copy of the reference
// data. The check is local to the current observation, including on mismatch.
namespace compat16 {
inline bool length(const char* ref, size_t limit, size_t& n) {
    n = 0;
    if (!ref || strlen(ref) != 67 || ref[2] != ':') return false;
    auto digit = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        return -1;
    };
    const int hi = digit(ref[0]), lo = digit(ref[1]);
    if (hi < 0 || lo < 0) return false;
    const size_t value = size_t(hi * 16 + lo);
    if (!value || value > limit) return false;
    n = value;
    return true;
}
inline bool matches(const char* ref, const void* value, size_t n) {
    size_t checked = 0;
    return length(ref, n, checked) && checked == n && ::compat_pins::matches(value, n, ref + 3);
}
} // namespace compat16
