#pragma once
// 15's yield to a person who is dragging, before a request is accepted (baseline-D156/native/bridge-runtime-d30.inc:36-105,
// prepare_multi_bridge.py:2468). It only lets Cubase handle its own input first: at most four ticks, at most 150 ms, then the
// request is served. It is never a refusal. A pressed button without a capture, a text caret or the focus do not count.
#include <windows.h>
#include <string.h>
namespace host16_gesture {
#ifdef HOST16_READ_CHAIN_TEST_CALL
static bool testDrag = false;
static bool dragging() { return testDrag; }
#else
static bool dragging() {
    return GetCapture() && ((GetKeyState(VK_LBUTTON) | GetKeyState(VK_RBUTTON) | GetKeyState(VK_MBUTTON)) & 0x8000);
}
#endif
static unsigned long long nowUs() {
    static LARGE_INTEGER f{}; LARGE_INTEGER n{}; QueryPerformanceCounter(&n); if (!f.QuadPart) QueryPerformanceFrequency(&f);
    return f.QuadPart ? static_cast<unsigned long long>(n.QuadPart / f.QuadPart * 1000000ll + n.QuadPart % f.QuadPart * 1000000ll / f.QuadPart) : 0ull;
}
struct Budget {
    unsigned long long key = 0, first = 0; unsigned attempts = 0;
    static bool timely(const char* op) {
        if (!op || !*op) return true;
        for (auto prefix : {"transport_", "set_transport_", "inspect_transport_", "inspect_native_transport_", "cancel_", "poll_", "stop_", "release_",
                            "retain_", "inspect_receipt_", "inspect_native_project_activation_gate", "status", "ui_", "dispatch_command:", "execute_16_command:category=Transport:"})
            if (!strncmp(op, prefix, strlen(prefix))) return true;
        return false;
    }
    bool defer(unsigned long long id, const char* op, unsigned long long now, bool gesture) {
        if (key != id) { key = id; first = now; attempts = 0; }
        if (!now || !gesture || timely(op) || now < first || now - first >= 150000ull || attempts >= 4) return false;
        ++attempts; return true;
    }
};
static Budget budget;
}
