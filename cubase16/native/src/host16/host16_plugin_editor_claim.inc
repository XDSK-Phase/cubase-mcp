// Bind a candidate to the native open call, never to "the last window to appear".
// No window hooks or messages, no titles. Included in pl::editor.
struct EditorWindowKey {
    HWND root = nullptr, owner = nullptr;
    ULONG_PTR atom = 0, module = 0;
    bool valid() const { return root && atom && module; }
    bool matches(HWND h) const {
        DWORD pid = 0;
        return valid() && h == root && GetWindowThreadProcessId(h, &pid) == GetCurrentThreadId() &&
               pid == GetCurrentProcessId() && GetAncestor(h, GA_ROOT) == h &&
               GetWindow(h, GW_OWNER) == owner && GetClassLongPtrW(h, GCW_ATOM) == atom &&
               GetClassLongPtrW(h, GCLP_HMODULE) == module;
    }
};
static EditorWindowKey editorWindowKey(HWND h) {
    if (!h || GetWindowThreadProcessId(h, nullptr) != GetCurrentThreadId()) return {};
    EditorWindowKey key{h, GetWindow(h, GW_OWNER), GetClassLongPtrW(h, GCW_ATOM), GetClassLongPtrW(h, GCLP_HMODULE)};
    return key.matches(h) ? key : EditorWindowKey{};
}
struct EditorArrival {
    EditorWindowKey key;
    HMODULE controllerCode = nullptr;
    HWND controllerChild = nullptr;
    bool hidden = false, reshown = false, ambiguous = false, sawVisible = false;
};
struct OpeningWindows {
    std::vector<HWND> shown, hidden;
    bool complete = false;
    bool contains(HWND h) const {
        return std::binary_search(shown.begin(), shown.end(), h) || std::binary_search(hidden.begin(), hidden.end(), h);
    }
};
static BOOL CALLBACK snapshotWindow(HWND h, LPARAM payload) {
    DWORD pid = 0;
    const auto thread = GetWindowThreadProcessId(h, &pid);
    if (!thread || pid != GetCurrentProcessId() || GetAncestor(h, GA_ROOT) != h) return TRUE;
    auto& windows = *reinterpret_cast<OpeningWindows*>(payload);
    if (IsWindowVisible(h)) {
        if (!systemOverlay(h)) windows.shown.push_back(h);
    } else if (thread == GetCurrentThreadId()) windows.hidden.push_back(h);
    return TRUE;
}
static OpeningWindows openingWindows() {
    OpeningWindows windows;
    windows.complete = EnumWindows(snapshotWindow, reinterpret_cast<LPARAM>(&windows)) != FALSE;
    std::sort(windows.shown.begin(), windows.shown.end());
    std::sort(windows.hidden.begin(), windows.hidden.end());
    return windows;
}
// Same passive evidence as plugin-file-drop.hpp and host16_plugin_drop.inc. The selected
// controller belongs to the bound instance; an arbitrary non-host module is insufficient.
static HMODULE controllerCode(uintptr_t controller) {
    uintptr_t vt = 0, entries[7]{};
    if (!controller || !pfd::readVtable(reinterpret_cast<const void*>(controller), &vt, entries)) return nullptr;
    const auto code = pfd::moduleOf(vt);
    if (!code || reinterpret_cast<uintptr_t>(code) == state.base || pfd::moduleOf(entries[0]) != code) return nullptr;
    return code;
}
struct EditorChildMatch { HMODULE code; HWND found = nullptr; };
static BOOL CALLBACK findControllerWindow(HWND h, LPARAM payload) {
    auto& proof = *reinterpret_cast<EditorChildMatch*>(payload);
    if (GetWindowThreadProcessId(h, nullptr) != GetCurrentThreadId() || !IsWindowVisible(h)) return TRUE;
    if (reinterpret_cast<HMODULE>(GetClassLongPtrW(h, GCLP_HMODULE)) == proof.code ||
        pfd::moduleOf(static_cast<uintptr_t>(GetWindowLongPtrW(h, GWLP_WNDPROC))) == proof.code ||
        pfd::targetOf(h).module == proof.code) {
        proof.found = h;
        return FALSE;
    }
    return TRUE;
}
static HWND controllerWindow(HWND h, HMODULE code) {
    if (!h || !code) return nullptr;
    EditorChildMatch proof{code};
    if (findControllerWindow(h, reinterpret_cast<LPARAM>(&proof))) EnumChildWindows(h, findControllerWindow, reinterpret_cast<LPARAM>(&proof));
    return proof.found;
}
// Freeze the origin once. A previously hidden editor reshown inside the setter needs
// matching controller evidence. A late reveal must be a root born hidden in that exact call,
// with the selected controller's own window code or drop target when it becomes visible.
static EditorArrival openingArrival(const OpeningWindows& before, const OpeningWindows& after, uintptr_t controller) {
    EditorArrival arrived;
    if (!before.complete || !after.complete) return arrived;
    HWND visible = nullptr;
    for (HWND h : after.shown) {
        if (std::binary_search(before.shown.begin(), before.shown.end(), h)) continue;
        if (visible) { arrived.ambiguous = true; return arrived; }
        visible = h;
    }
    if (visible) {
        // The visible root may have been opened by the user while the real
        // editor was born hidden. Do not drive, park, or close either window.
        for (HWND h : after.hidden) {
            if (before.contains(h) || systemOverlay(h)) continue;
            arrived.ambiguous = true;
            return arrived;
        }
        arrived.sawVisible = true;
        arrived.key = editorWindowKey(visible);
        if (arrived.key.valid() && before.contains(visible)) {
            arrived.reshown = true;
            arrived.controllerCode = controllerCode(controller);
            arrived.controllerChild = controllerWindow(visible, arrived.controllerCode);
            if (!arrived.controllerChild) arrived.key = {};
        }
        return arrived;
    }
    HWND hidden = nullptr;
    for (HWND h : after.hidden) {
        if (before.contains(h)) continue;
        if (hidden) return arrived;
        hidden = h;
    }
    if (hidden) {
        arrived.key = editorWindowKey(hidden);
        arrived.hidden = true;
        arrived.controllerCode = controllerCode(controller);
    }
    return arrived;
}
