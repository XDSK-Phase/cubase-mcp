#pragma once
// Rows of one request or one part, on the heap and sized by what is really there, as 15 keeps them (Build 45,
// bridge-collection-ceiling.hpp: "Was 512 (fixed stack arrays)"). The ceilings of 15: 1,048,576 events in a part and items in a
// request. Memory that cannot be had is an ordinary refusal: no C++ exception leaves this file.
#include <stddef.h>
#include <string.h>
#include <stdint.h>
#include <new>
#include <type_traits>
#include <utility>
namespace host16_rows {
constexpr unsigned kCeiling = 1u << 20;             // = bridge_ceiling::kMidiEventsPerPart = kRequestItems of 15
constexpr const char kNoMemory[] = "not_enough_memory_for_the_rows";
constexpr size_t kKeep = 1u << 16;                  // a larger table is given back when the next request starts
// A static table is plain data: constant start values, no constructor and no destructor that would run when the DLL is loaded
// (the inert gate of the product build). So nothing is freed by itself: restart() or drop() does it, and a table is never copied.
template <class T> class Table {
    T* p = nullptr; size_t n = 0;
public:
    constexpr Table() noexcept = default;
    Table(const Table&) = delete; Table& operator=(const Table&) = delete;
    operator T*() { return p; }
    operator const T*() const { return p; }
    size_t size() const { return n; }
    void drop() noexcept { ::operator delete(static_cast<void*>(p)); p = nullptr; n = 0; }
    bool room(size_t rows) noexcept {               // at least that many rows; what is there stays, new ones are blank, addresses may change
        static_assert(std::is_trivially_destructible<T>::value && alignof(T) <= 16, "rows are plain data");
        if (rows <= n) return true;
        size_t want = n * 2; if (want < 1024) want = 1024; if (want < rows) want = rows;
        if (want > SIZE_MAX / sizeof(T)) return false;
        T* q = static_cast<T*>(::operator new(want * sizeof(T), std::nothrow)); if (!q) return false;
        for (size_t i = 0; i < want; ++i) { if (i < n) ::new (static_cast<void*>(q + i)) T(p[i]); else ::new (static_cast<void*>(q + i)) T(); }
        drop(); p = q; n = want; return true;
    }
    void restart() noexcept { if (n > kKeep) drop(); }
    bool copy(const T* from, size_t rows) noexcept {
        if (!room(rows)) return false;
        for (size_t i = 0; i < rows; ++i) p[i] = from[i];
        return true;
    }
    void swap(Table& o) noexcept { std::swap(p, o.p); std::swap(n, o.n); }
};
// Ordinals by event identity. Grows at half load, so a lookup stays short however large the part is.
class IdIndex {
    Table<uint64_t> keys; Table<unsigned> ord; unsigned bits = 0; size_t used = 0;
    size_t start(uint64_t id) const { return static_cast<size_t>((id * 11400714819323198485ull) >> (64 - bits)); }
    void put(uint64_t id, unsigned index) {
        const size_t mask = keys.size() - 1; size_t i = start(id); while (keys[i]) i = (i + 1) & mask;
        keys[i] = id; ord[i] = index; ++used;
    }
    bool grow() noexcept {
        const unsigned next = bits ? bits + 1 : 13; const size_t slots = size_t(1) << next;   // an empty table gets exactly this many rows
        Table<uint64_t> k; Table<unsigned> o;
        if (!k.room(slots) || !o.room(slots)) { k.drop(); o.drop(); return false; }
        k.swap(keys); o.swap(ord); bits = next; used = 0;
        for (size_t i = 0; i < k.size(); ++i) if (k[i]) put(k[i], o[i]);
        k.drop(); o.drop(); return true;
    }
public:
    void clear() noexcept {
        if (keys.size() > 2 * kKeep) { keys.drop(); ord.drop(); bits = 0; }
        else if (used) memset(static_cast<uint64_t*>(keys), 0, keys.size() * sizeof(uint64_t));
        used = 0;
    }
    bool add(uint64_t id, unsigned index) noexcept {   // false: no identity, already there, or no memory
        if (!id || at(id) >= 0) return false;
        if (2 * (used + 1) > keys.size() && !grow()) return false;
        put(id, index); return true;
    }
    int at(uint64_t id) const noexcept {
        if (!id || !used) return -1;
        for (size_t i = start(id), mask = keys.size() - 1; keys[i]; i = (i + 1) & mask) if (keys[i] == id) return static_cast<int>(ord[i]);
        return -1;
    }
};
}
