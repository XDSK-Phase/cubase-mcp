#pragma once
#include <stdint.h>
#include <stdio.h>
#include <string.h>
namespace host16_plugin_scope {
struct Owner {
    unsigned long long node = 0, controller = 0;
    bool named() const { return node != 0 && controller != 0; }
    bool operator==(const Owner& rhs) const { return node == rhs.node && controller == rhs.controller; }
};
constexpr size_t kScopeBytes = 224;
inline bool parseOwner(const char* text, size_t length, Owner& dst) {
    dst = {};
    if (!length) return true;
    if (!text || length > 64) return false;
    const char* p = text;
    const char* end = text + length;
    auto token = [&](const char* prefix, unsigned long long& out) {
        const size_t n = strlen(prefix);
        if (static_cast<size_t>(end-p) <= n || memcmp(p, prefix, n)) return false;
        p += n; const char* start = p;
        if (*p == '0') return false;
        for (;p < end && *p != ':'; ++p) {
            if (p - start >= 16) return false;
            const unsigned digit = *p >= '0' && *p <= '9' ? static_cast<unsigned>(*p - '0')
                                 : *p >= 'a' && *p <= 'f' ? static_cast<unsigned>(*p - 'a') + 10u : 16u;
            if (digit > 15) return false;
            out = (out << 4) | digit;
        }
        return out != 0;
    };
    Owner tmp;
    if (!token(":owner_node=",tmp.node) || !token(":owner_controller=",tmp.controller) || p != end) return false;
    dst = tmp; return true;
}
inline void emitOwner(FILE* f, const Owner& o) {
    if (o.named()) fprintf(f, ":owner_node=%llx:owner_controller=%llx", o.node, o.controller);
}
inline bool match(const Owner& request, bool fromPlugin, uintptr_t node, uintptr_t controller) {
    return !request.named() || (fromPlugin && node == request.node && controller == request.controller);
}
// Use this solely to look up the controller's own key in Cubase, never as evidence of a lane.
inline bool lookupKey(uint32_t id, uint32_t bias, uint32_t& key) {
    if (id > UINT32_MAX - bias) return false;
    key = id + bias; return true;
}
}  // namespace host16_plugin_scope
