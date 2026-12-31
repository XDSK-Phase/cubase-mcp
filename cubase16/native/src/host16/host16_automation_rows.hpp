#pragma once
// Growing rows for the automation reads and writes. 15 keeps them in vectors bounded by bridge-collection-ceiling.hpp:25-27 (1,048,576
// items, 64 MiB of request); the ceilings here are the same. Address space is reserved once for the ceiling, memory is committed as rows
// arrive: a row never moves, nothing throws on the host thread, and a full machine is a named refusal, not a fault.
#include <windows.h>
#include <stdint.h>
#include <string.h>
#include <type_traits>

namespace host16_automation_rows {
constexpr size_t kItems = size_t(1) << 20;       // 15 bridge_ceiling::kRequestItems
constexpr size_t kWireBytes = size_t(64) << 20;  // 15 bridge_ceiling::kWireBytes
constexpr const char* kNoMemory = "automation_batch_out_of_memory";   // 15's name

template <class T, size_t Ceiling = kItems> struct Rows {
    static_assert(std::is_trivially_copyable<T>::value, "rows are copied as memory");
    T* at = nullptr; size_t have = 0;   // new rows are zero bytes; an owner of Rows is never reset in place (the pages would leak)
    Rows() = default; Rows(const Rows&) = delete; Rows& operator=(const Rows&) = delete;
    bool room(size_t n) {
        if (n <= have) return true;
        if (n > Ceiling) return false;
        if (!at && !(at = static_cast<T*>(VirtualAlloc(nullptr, Ceiling * sizeof(T), MEM_RESERVE, PAGE_READWRITE)))) return false;
        size_t want = have ? 2 * have : 256; if (want < n) want = n; if (want > Ceiling) want = Ceiling;
        if (!VirtualAlloc(at, want * sizeof(T), MEM_COMMIT, PAGE_READWRITE)) { want = n; if (!VirtualAlloc(at, want * sizeof(T), MEM_COMMIT, PAGE_READWRITE)) return false; }
        have = want; return true;
    }
    bool copy(const Rows& from, size_t n) { if (!room(n)) return false; if (n) memcpy(static_cast<void*>(at), from.at, n * sizeof(T)); return true; }
    T& operator[](size_t i) { return at[i]; }
    const T& operator[](size_t i) const { return at[i]; }
};

// The objects one list walk has seen: the cycle check costs the same for every object.
struct Seen {
    struct Slot { uintptr_t at; uint32_t walk; };
    Rows<Slot, 4 * kItems> table[2]; unsigned cur = 0; size_t size = 0, used = 0; uint32_t walk = 0;
    void begin() { used = 0; if (!++walk) { for (auto& t : table) if (t.have) memset(static_cast<void*>(t.at), 0, t.have * sizeof(Slot)); walk = 1; } }
    int insert(uintptr_t p) {   // 1 new, 0 already there, -1 no memory
        if (2 * (used + 1) > size) {
            const size_t more = size ? 2 * size : 4096; Rows<Slot, 4 * kItems>& to = table[1 - cur];
            if (!to.room(more)) return -1;
            memset(static_cast<void*>(to.at), 0, more * sizeof(Slot));
            for (size_t i = 0; i < size; ++i) if (table[cur][i].walk == walk) put(to.at, more, table[cur][i].at);
            cur = 1 - cur; size = more;
        }
        if (!put(table[cur].at, size, p)) return 0;
        ++used; return 1;
    }
private:
    bool put(Slot* t, size_t n, uintptr_t p) const {
        for (size_t i = ((p >> 4) * 0x9e3779b97f4a7c15ull >> 32) % n;; i = (i + 1) % n) {
            if (t[i].walk != walk) { t[i].at = p; t[i].walk = walk; return true; }
            if (t[i].at == p) return false;
        }
    }
};
}  // namespace host16_automation_rows
