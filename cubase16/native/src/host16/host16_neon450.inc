// Native track presets and project Expression Maps for Cubase 16.0.5.174.
namespace neon450 {
namespace am = ::host16_read_chain::mw::p4::map386;
namespace pf = ::host16::project_profile::facts;

struct PinRow {
    const char* id;
    uintptr_t rva;
    const char* prefixDigest;
    uint32_t length;
    uint64_t fnv;
};

static constexpr PinRow kPinExprSetMap   = {"n450.expr.setMap",    0x22728a0, "10:6b0d1c0127cdd76b263d98511dfbfa8954302ccc5bb50c132915ff5f3ccb93ed",  326, 0x6fcb26d4b47d28a2ull};
static constexpr PinRow kPinExprImport   = {"n450.expr.import",    0x1b6baf0, "10:efc05e3e1b5078d4627240b6d17fb363bd6d7f1c0296b3eeb7f4953903883199",  359, 0x58f3e2a441a215abull};
static constexpr PinRow kPinOpNew        = {"n450.alloc.new",      0x3b9b244, "10:db459c7764896729a17b710773f2292080b30b112fc9173214d0a8d45022bc26",   53, 0x8ca19d311262aeb6ull};
static constexpr PinRow kPinFNPathCtor   = {"n450.fnpath.ctor",    0x3b0c8f0, "10:09cd23d78fe8d8bcf0d2da68640454557506aeba9f16187f6d652930ff88c2cb",  112, 0xda5896a4bee1a49eull};
static constexpr PinRow kPinMgrGet       = {"n450.tt.mgrGet",      0x1f7f600, "10:5ef855d2a4b4466b26e75ac51aaca0a76fab4195cf123f1bca468352e6390629",  137, 0xa93370edb693d1abull};
static constexpr PinRow kPinMgrLoad      = {"n450.tt.mgrLoad",     0x1f7f450, "10:5caba2090e2bbe99a4f33b01763c9028f650893e8a4f58a4118a0b3eac4f5949",  428, 0x2073c3b88aca5361ull};
static constexpr PinRow kPinFileCtor     = {"n450.tt.fileCtor",    0x1f86190, "10:6ab678c17f2f75464f699826951a04ee0abd1a0be7e4bfa5f2493d91df93c43f",   72, 0x7b097f992948ec7dull};
static constexpr PinRow kPinFileWrite    = {"n450.tt.fileWrite",   0x1f89b80, "10:dd81a0e75c6c6a0ad95e2d7feb62003dabea7ed714304c02cc47d867b04c63f2", 1024, 0x6e16f50e6ef27f3bull};
static constexpr PinRow kPinListBaseCtor = {"n450.cm.listBase",    0x3a873d0, "10:b1fc5b8c15a228bb0fc82b0d6877feb9a204c4a3769bce5bb9baea0effbf6fb8",   59, 0xe18fdd4319a3df3bull};
static constexpr PinRow kPinListAdd      = {"n450.cm.listAdd",     0x3a87ff0, "10:83f8d80f21cf0f28487fbaf6c98ed0f366891d4a6b729a97f03f766c4491342c",  128, 0x4911aa6fcd6acd0dull};
static constexpr PinRow kPinGActCtor     = {"n450.gact.ctor",      0x35dda80, "10:2a8677b164152fe84aebe72e7019a500913d0529fde8565117642cb8fd8559a0",  294, 0x9a18dfaa1692ecd5ull};
static constexpr PinRow kPinGActSetObj   = {"n450.gact.setObj",    0x35ddcc0, "10:1bbe32afb008d8c0a379eb1610817813d7b355b67d2348766d6d0c7da7137848",   85, 0xf8cf0d41a7363d8dull};
static constexpr PinRow kPinGActDispatch = {"n450.gact.dispatch",  0x35de670, "10:3b90eca2d7691c001e3881276fb52a2d7d5c57110eb7d158ab0434667955fe32",  178, 0x04ed37fabc29ba54ull};
static constexpr PinRow kPinFObjAddRef   = {"n450.fobj.addRef",    0x15c8390, "0e:5bb5a08488dd6d96e4d10c996dedfec49b75eca6a8f062a13b7363e3f4746b0a",       14, 0x29f18e1a731064b7ull};
static constexpr PinRow kPinFObjRelease  = {"n450.fobj.release",   0x3b89d20, "10:b704259208d8bcf2b85a754006347063b67813d4ee9c8c6c1ccc01f5e4af3755",   65, 0x7f46e2ffe1fec733ull};

static constexpr uintptr_t kCmLinkedListVtRva   = 0x4192350;
static constexpr uintptr_t kTrackTemplateVtRva  = 0x4359580;
static constexpr uintptr_t kHookRegistryVtRva   = 0x4358310;
static constexpr uintptr_t kGActionVtRva        = 0x41991b0;
static constexpr uintptr_t kGAction16VtRva      = 0x4199280;
static constexpr uintptr_t kFObjAddRefThunkRva  = 0x15c2c00;
static constexpr uintptr_t kFObjReleaseThunkRva = 0x15c31c0;
static constexpr size_t    kCmLinkedListSize    = 0x28;
static constexpr size_t    kTrackTemplateSize   = 0x30;
static constexpr size_t    kGActionSize         = 0xc0;

static bool pinOk(const PinRow& p, const char*& why) {
    if (!state.exactIdentity || !state.report.passed || state.hostFault || state.latchedForGood()) {
        why = "host_identity_or_chain_not_ready";
        return false;
    }
    if (!p.rva || !p.length || p.length > 1024) { why = "pin_malformed"; return false; }
    const uintptr_t at = state.base + p.rva;
    if (rc::imageClass(state.report.image, at) != rc::AddressClass::ImageCode ||
        rc::imageClass(state.report.image, at + p.length - 1) != rc::AddressClass::ImageCode) {
        why = "pin_not_in_image_code";
        return false;
    }
    unsigned char got[32] = {};
    size_t n = 0;
    if (!::compat16::length(p.prefixDigest, sizeof(got), n) || n < 5 || n > p.length) {
        why = "pin_prologue_malformed";
        return false;
    }
    if (!rd(at, got, n) || !::compat16::matches(p.prefixDigest, got, n)) {
        why = "pin_prologue_mismatch";
        return false;
    }
    static unsigned char body[1024];
    if (!rd(at, body, p.length) || cg::fnv1a64(body, p.length) != p.fnv) {
        why = "pin_body_digest_mismatch";
        return false;
    }
    return true;
}

static bool vtableRttiOk(uintptr_t vtRva, const char* cls, unsigned off) {
    const char* why = nullptr;
    return rc::rttiIs(state.report.image, state.base + vtRva, cls, off, Reader{}, &why);
}

static bool hexVal(char c, unsigned& out) {
    if (c >= '0' && c <= '9') { out = static_cast<unsigned>(c - '0'); return true; }
    if (c >= 'a' && c <= 'f') { out = static_cast<unsigned>(c - 'a' + 10); return true; }
    if (c >= 'A' && c <= 'F') { out = static_cast<unsigned>(c - 'A' + 10); return true; }
    return false;
}

static bool parseU64(const char* p, size_t n, unsigned base, uint64_t& out) {
    if (!p || !n || n > 20) return false;
    uint64_t v = 0;
    for (size_t i = 0; i < n; ++i) {
        unsigned d = 0;
        if (!hexVal(p[i], d) || d >= base) return false;
        if (v > (UINT64_MAX - d) / base) return false;
        v = v * base + d;
    }
    out = v;
    return true;
}

static bool decodeHexUtf8(const char* p, size_t n, std::string& out, size_t maxBytes = 4096) {
    out.clear();
    if (!p || (n & 1u) != 0 || n == 0 || (n / 2) > maxBytes) return false;
    out.reserve(n / 2);
    for (size_t i = 0; i < n; i += 2) {
        unsigned hi = 0, lo = 0;
        if (!hexVal(p[i], hi) || !hexVal(p[i + 1], lo)) { out.clear(); return false; }
        const char ch = static_cast<char>((hi << 4) | lo);
        if (ch == '\0') { out.clear(); return false; }
        out.push_back(ch);
    }
    return true;
}

static bool utf8ToWideStrict(const std::string& utf8, std::wstring& out) {
    out.clear();
    if (utf8.empty()) return false;
    const int needed = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    if (needed <= 0 || needed > 2048) return false;
    out.resize(static_cast<size_t>(needed));
    const int wrote = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8.data(), static_cast<int>(utf8.size()), out.data(), needed);
    if (wrote != needed || out.find(L'\0') != std::wstring::npos) { out.clear(); return false; }
    return true;
}

static bool endsWithInsensitive(const std::wstring& s, const wchar_t* suffix) {
    const size_t sl = wcslen(suffix);
    if (s.size() < sl) return false;
    return _wcsicmp(s.c_str() + (s.size() - sl), suffix) == 0;
}

static bool isAbsoluteWinPath(const std::wstring& s) {
    if (s.size() < 4) return false;
    const wchar_t c0 = s[0];
    const bool drive = ((c0 >= L'A' && c0 <= L'Z') || (c0 >= L'a' && c0 <= L'z')) && s[1] == L':' && s[2] == L'\\';
    const bool unc = s[0] == L'\\' && s[1] == L'\\' && s[2] != L'\\';
    if (!drive && !unc) return false;
    if (s.find(L'*') != std::wstring::npos || s.find(L'?') != std::wstring::npos || s.find(L'"') != std::wstring::npos) return false;
    if (s.find(L"\\..\\") != std::wstring::npos || s.find(L"\\..") == s.size() - 3) return false;
    return true;
}

static std::wstring normalizeBackslashes(std::wstring s) {
    for (auto& ch : s) if (ch == L'/') ch = L'\\';
    return s;
}

static std::wstring parentDirectoryOf(const std::wstring& p) {
    const size_t pos = p.find_last_of(L'\\');
    if (pos == std::wstring::npos || pos < 2) return {};
    if (pos == 2 && p[1] == L':') return p.substr(0, 3);
    return p.substr(0, pos);
}

// Parse colon-delimited key=value wire parameters after the op name (each key appears at most once).
struct WireField { std::string key; const char* val; size_t len; };
static bool parseWireFields(const char* op, std::vector<WireField>& out) {
    out.clear();
    const char* colon = strchr(op, ':');
    if (!colon || !colon[1]) return false;
    const char* p = colon + 1;
    while (*p) {
        const char* next = strchr(p, ':');
        const char* end = next ? next : (p + strlen(p));
        const char* eq = static_cast<const char*>(memchr(p, '=', static_cast<size_t>(end - p)));
        if (!eq || eq == p || eq + 1 >= end) return false;
        std::string key(p, static_cast<size_t>(eq - p));
        for (const auto& existing : out) if (existing.key == key) return false;
        out.push_back({std::move(key), eq + 1, static_cast<size_t>(end - (eq + 1))});
        if (!next) break;
        p = next + 1;
        if (!*p) return false;
    }
    return !out.empty();
}

static const WireField* findField(const std::vector<WireField>& fields, const char* key) {
    for (const auto& f : fields) if (f.key == key) return &f;
    return nullptr;
}

static void emitRefusal(FILE* f, const char* op, const char* why, DWORD pid = 0, uintptr_t root = 0) {
    ++ws.refusals;
    fputs("\"ok\":false,\"operation\":", f); js(f, op);
    fputs(",\"submitted\":false,\"executed\":false,\"project_touched\":false,\"host_calls_this_request\":0,\"error\":", f);
    js(f, why);
    if (pid) fprintf(f, ",\"expected_pid\":%lu", static_cast<unsigned long>(pid));
    if (root) fprintf(f, ",\"active_root\":\"%llx\"", static_cast<unsigned long long>(root));
    fputc('}', f);
}

// Allocate & construct a validated native FNPath* for an absolute Windows path.
// Caller owns 1 refcount and must release via releaseFObject().
static bool buildFNPath(const std::wstring& path, uintptr_t& outAddr, unsigned& calls, const char*& why) {
    outAddr = 0;
    using AllocFn = void* (__fastcall*)(size_t);
    using CtorFn  = void* (__fastcall*)(void*, const wchar_t*, int);
    using RelFn   = uint32_t (__fastcall*)(void*);
    suspendNativeRegionCache();
    void* storage = reinterpret_cast<AllocFn>(callAddress(state.base + kPinOpNew.rva))(pf::kFileSize);
    wcall(); ++calls;
    if (!storage) { why = "fnpath_allocation_failed"; return false; }
    void* file = reinterpret_cast<CtorFn>(callAddress(state.base + kPinFNPathCtor.rva))(storage, path.c_str(), 0);
    wcall(); ++calls;
    const uintptr_t addr = reinterpret_cast<uintptr_t>(storage);
    uintptr_t vt0 = 0, vt16 = 0, slotRel = 0;
    uint16_t kind = 1;
    int32_t refs = 0;
    std::wstring readback;
    const char* readWhy = nullptr;
    const bool layoutOk = file == storage &&
                          rdv(addr, vt0) && vt0 == state.base + pf::kFNPathVtRva &&
                          rdv(addr + 0x10, vt16) && vt16 == state.base + pf::kFNPath16VtRva &&
                          rdv(addr + pf::kFileKind, kind) && kind == 0 &&
                          rdv(addr + pf::kFileRefCount, refs) && refs == 1 &&
                          rdv(vt0 + 0x10, slotRel) && (slotRel == state.base + kFObjReleaseThunkRva || slotRel == state.base + kPinFObjRelease.rva);
    const bool ok = layoutOk && pr::readFilePath(addr, readback, readWhy) && readback == path;
    if (!ok) {
        if (layoutOk) {
            suspendNativeRegionCache();
            reinterpret_cast<RelFn>(callAddress(slotRel))(storage);
            wcall(); ++calls;
        }
        why = readWhy ? readWhy : "fnpath_construction_readback_mismatch";
        return false;
    }
    outAddr = addr;
    return true;
}

static bool addRefFObject(uintptr_t addr, unsigned& calls) {
    if (!addr) return false;
    uintptr_t vt = 0, slot = 0;
    if (!rdv(addr, vt) || !vt || !rdv(vt + 0x08, slot)) return false;
    if (slot != state.base + kFObjAddRefThunkRva && slot != state.base + kPinFObjAddRef.rva) return false;
    using RefFn = uint32_t (__fastcall*)(void*);
    suspendNativeRegionCache();
    reinterpret_cast<RefFn>(callAddress(slot))(reinterpret_cast<void*>(addr));
    wcall(); ++calls;
    return true;
}

static bool releaseFObject(uintptr_t addr, unsigned& calls) {
    if (!addr) return true;
    uintptr_t vt = 0, slot = 0;
    if (!rdv(addr, vt) || !vt || !rdv(vt + 0x10, slot)) return false;
    if (slot != state.base + kFObjReleaseThunkRva && slot != state.base + kPinFObjRelease.rva) return false;
    using RelFn = uint32_t (__fastcall*)(void*);
    suspendNativeRegionCache();
    reinterpret_cast<RelFn>(callAddress(slot))(reinterpret_cast<void*>(addr));
    wcall(); ++calls;
    return true;
}

// Allocate & construct a native CmLinkedList* (ownershipMode: 0=non-owning, 1=take-ownership/release-on-dtor).
static bool buildCmLinkedList(uint16_t ownershipMode, uintptr_t& outAddr, unsigned& calls, const char*& why) {
    outAddr = 0;
    if (!vtableRttiOk(kCmLinkedListVtRva, ".?AVCmLinkedList@Steinberg@@", 0)) {
        why = "cmlinkedlist_vtable_rtti_mismatch";
        return false;
    }
    using AllocFn = void* (__fastcall*)(size_t);
    using BaseCtorFn = void* (__fastcall*)(void*);
    suspendNativeRegionCache();
    void* mem = reinterpret_cast<AllocFn>(callAddress(state.base + kPinOpNew.rva))(kCmLinkedListSize);
    wcall(); ++calls;
    if (!mem) { why = "cmlinkedlist_allocation_failed"; return false; }
    suspendNativeRegionCache();
    reinterpret_cast<BaseCtorFn>(callAddress(state.base + kPinListBaseCtor.rva))(mem);
    wcall(); ++calls;
    auto* raw = static_cast<unsigned char*>(mem);
    const uintptr_t vt = state.base + kCmLinkedListVtRva;
    const uintptr_t zero = 0;
    memcpy(raw + 0x00, &vt, sizeof(vt));
    memcpy(raw + 0x14, &ownershipMode, sizeof(ownershipMode));
    memcpy(raw + 0x18, &zero, sizeof(zero));
    memcpy(raw + 0x20, &zero, sizeof(zero));
    outAddr = reinterpret_cast<uintptr_t>(mem);
    return true;
}

// ============================================================================
// Task B1: assign_track_expression_map
//   assign_track_expression_map:expected_pid=<dec>:expected_root=<hex>:track_ref=<hex>
//     [:parents=<hex>.<hex>]:pool_ordinal=<0..N>[:expected_map_hex=<utf8hex>]
// ============================================================================
static void opAssignTrackExpressionMap(FILE* f, const char* op) {
    static constexpr const char* kOp = "assign_track_expression_map";
    if (!needLevel(f, 4)) return;
    std::vector<WireField> fields;
    if (!parseWireFields(op, fields)) return emitRefusal(f, kOp, "invalid_wire_arguments");
    for (const auto& fd : fields) {
        if (fd.key != "expected_pid" && fd.key != "expected_root" && fd.key != "track_ref" &&
            fd.key != "parents" && fd.key != "pool_ordinal" && fd.key != "expected_map_hex")
            return emitRefusal(f, kOp, "unexpected_wire_argument");
    }
    const auto* fPid = findField(fields, "expected_pid");
    const auto* fRoot = findField(fields, "expected_root");
    const auto* fTrack = findField(fields, "track_ref");
    const auto* fOrd = findField(fields, "pool_ordinal");
    const auto* fParents = findField(fields, "parents");
    const auto* fExpectedMap = findField(fields, "expected_map_hex");
    uint64_t pidV = 0, rootV = 0, trackV = 0, ordV = 0;
    if (!fPid || !fRoot || !fTrack || !fOrd ||
        !parseU64(fPid->val, fPid->len, 10, pidV) ||
        !parseU64(fRoot->val, fRoot->len, 16, rootV) ||
        !parseU64(fTrack->val, fTrack->len, 16, trackV) ||
        !parseU64(fOrd->val, fOrd->len, 10, ordV) ||
        pidV != GetCurrentProcessId() || rootV <= cg::kRootInPrimary || trackV <= 32 || ordV > 4096)
        return emitRefusal(f, kOp, "invalid_scope_track_or_pool_ordinal");

    std::string expectedMapName;
    if (fExpectedMap) {
        if (ordV == 0) return emitRefusal(f, kOp, "expected_map_hex_invalid_for_unassign");
        if (!decodeHexUtf8(fExpectedMap->val, fExpectedMap->len, expectedMapName, 512))
            return emitRefusal(f, kOp, "invalid_expected_map_hex");
    }

    mw::TrackMixScope path{};
    path.root = static_cast<uintptr_t>(rootV);
    if (fParents) {
        const char* p = fParents->val;
        const char* end = fParents->val + fParents->len;
        while (p < end) {
            const char* dot = static_cast<const char*>(memchr(p, '.', static_cast<size_t>(end - p)));
            const char* segEnd = dot ? dot : end;
            uint64_t refV = 0;
            if (path.depth + 1 >= tr::kMaxDepth || !parseU64(p, static_cast<size_t>(segEnd - p), 16, refV) || refV <= 32)
                return emitRefusal(f, kOp, "invalid_parents_path");
            for (unsigned k = 0; k < path.depth; ++k)
                if (path.refs[k] == static_cast<uintptr_t>(refV)) return emitRefusal(f, kOp, "duplicate_parent_ref");
            if (refV == trackV) return emitRefusal(f, kOp, "parent_matches_track_ref");
            path.refs[path.depth++] = static_cast<uintptr_t>(refV);
            if (!dot) break;
            p = dot + 1;
            if (p >= end) return emitRefusal(f, kOp, "invalid_parents_path");
        }
    }
    path.refs[path.depth++] = static_cast<uintptr_t>(trackV);

    if (const char* refusal = hostCallRefusal()) return emitRefusal(f, kOp, refusal, static_cast<DWORD>(pidV), path.root);
    if (const char* busy = hostBusyReason()) return wbusy(f, busy);

    static Registry reg0, reg1;
    if (!guardedRegistry(reg0)) {
        if (reg0.identityMismatch) latch("4_registry", reg0.error);
        return emitRefusal(f, kOp, reg0.error ? reg0.error : "registry_unavailable", static_cast<DWORD>(pidV), path.root);
    }
    if (!reg0.activeRoot || reg0.activeRoot != path.root)
        return emitRefusal(f, kOp, "active_project_identity_mismatch", static_cast<DWORD>(pidV), reg0.activeRoot);

    const char* pinWhy = nullptr;
    if (!pinOk(kPinExprSetMap, pinWhy)) return emitRefusal(f, kOp, pinWhy, static_cast<DWORD>(pidV), path.root);

    static History hBefore, hAfter;
    const bool histBeforeOk = guardedHistory(hBefore, path.root);

    am::Frame beforeF, beforeF2, afterF, afterF2;
    am::Detail391 beforeD, beforeD2, afterD, afterD2;
    const char* err = nullptr;
    const char* busyWhy = nullptr;
    uintptr_t targetMap = 0;
    std::string targetMapName;
    bool submitted = false, nativeOk = false, alreadyAtTarget = false, effectVerified = false, faulted = false;
    unsigned calls = 0;

    auto body = [&]() {
        NativeRegionCacheScope regions;
        if ((err = am::snapshot(path, beforeF))) return;
        am::read391(beforeF, beforeD);
        if ((err = am::snapshot(path, beforeF2))) return;
        am::read391(beforeF2, beforeD2);
        if (!(beforeF == beforeF2) || !(beforeD == beforeD2)) { err = "expression_map_changed_during_preflight"; return; }

        if (ordV > 0) {
            if (!beforeD.poolIssue.empty()) { err = beforeD.poolIssue.c_str(); return; }
            if (ordV > beforeF.references.size() || ordV > beforeD.names.size()) {
                err = "pool_ordinal_out_of_range";
                return;
            }
            targetMap = beforeF.references[static_cast<size_t>(ordV - 1)];
            targetMapName = beforeD.names[static_cast<size_t>(ordV - 1)].text;
            if (!am::role(targetMap, 0, 0x4279208, ".?AVExpressionMap@Steinberg@@")) {
                err = "target_map_role_unverified";
                return;
            }
            if (fExpectedMap && targetMapName != expectedMapName) {
                err = "expected_map_name_mismatch";
                return;
            }
            if (beforeF.link == "typed_track_map_name" && beforeF.map == targetMap &&
                beforeF.project == "same_object_once" && beforeD.ordinal == ordV) {
                alreadyAtTarget = true;
                afterF = beforeF;
                afterD = beforeD;
                effectVerified = true;
                return;
            }
        } else {
            targetMap = 0;
            if (beforeF.device == 0 && beforeF.link == "device_link_null_unverified") {
                alreadyAtTarget = true;
                afterF = beforeF;
                afterD = beforeD;
                effectVerified = true;
                return;
            }
        }

        if (!freshProject(path.root, ws.scopeEpoch)) { err = "active_project_changed_before_call"; return; }
        if (const char* b = hostBusyReason()) { busyWhy = b; err = "host_busy"; return; }

        using SetExprMapFn = bool (__fastcall*)(void*, void*);
        submitted = true;
        suspendNativeRegionCache();
        nativeOk = reinterpret_cast<SetExprMapFn>(callAddress(state.base + kPinExprSetMap.rva))(
            reinterpret_cast<void*>(beforeF.data), reinterpret_cast<void*>(targetMap));
        wcall(); ++calls;

        if (!freshProject(path.root, ws.scopeEpoch)) { err = "active_project_changed_after_call"; return; }
        if ((err = am::snapshot(path, afterF))) return;
        am::read391(afterF, afterD);
        if ((err = am::snapshot(path, afterF2))) return;
        am::read391(afterF2, afterD2);
        if (!(afterF == afterF2) || !(afterD == afterD2)) { err = "expression_map_changed_during_readback"; return; }

        if (ordV > 0) {
            effectVerified = (afterF.link == "typed_track_map_name" &&
                              afterF.map == targetMap &&
                              afterF.project == "same_object_once" &&
                              afterD.ordinal == ordV &&
                              afterF.name.ok && afterF.name.text == targetMapName);
        } else {
            effectVerified = (afterF.device == 0 && afterF.link == "device_link_null_unverified");
        }
        if (!nativeOk) err = "set_expression_map_returned_false";
        else if (!effectVerified) err = "expression_map_readback_mismatch";
    };

    if (!H16_GUARD(body, "host16_assign_track_expression_map")) {
        faulted = true;
        state.hostFault = true;
        latch("n450_expr_assign", "read_chain_guarded_fault_during_host_call");
        wdrop("host_fault");
        err = "read_chain_guarded_fault_during_host_call";
    }
    const bool stillCurrent = !faulted && !err && guardedRegistry(reg1) && reg1.activeRoot == path.root;
    if (!err && !stillCurrent) err = submitted ? "active_project_changed_after_call" : "active_project_changed_before_call";
    const bool histAfterOk = stillCurrent && guardedHistory(hAfter, path.root);
    const bool oneStep = histBeforeOk && histAfterOk && oneNewStep(hBefore, hAfter);
    const bool histChanged = histBeforeOk && histAfterOk && (hBefore.token != hAfter.token);
    const bool ok = !faulted && !err && effectVerified && (!submitted || nativeOk);
    if (submitted && !faulted) ++ws.editsSubmitted;
    wuse();

    fprintf(f, "\"ok\":%s,\"operation\":", jb(ok)); js(f, kOp);
    fprintf(f, ",\"submitted\":%s,\"executed\":%s,\"native_return\":%s,\"already_at_target\":%s,"
               "\"changed\":%s,\"effect_verified\":%s,\"project_touched\":%s,"
               "\"expected_pid\":%lu,\"active_root\":\"%llx\",\"track_ref\":\"%llx\",\"track_kind\":",
            jb(submitted), jb(submitted && !faulted), submitted ? jb(nativeOk) : "null",
            jb(alreadyAtTarget), jb(submitted && !faulted && effectVerified && nativeOk), jb(effectVerified),
            submitted ? "true" : "false",
            static_cast<unsigned long>(pidV),
            static_cast<unsigned long long>(path.root),
            static_cast<unsigned long long>(trackV));
    js(f, beforeF.data ? (beforeF.instrument ? "instrument" : "midi") : nullptr);
    fprintf(f, ",\"requested_pool_ordinal\":%llu,\"target_map_name\":", static_cast<unsigned long long>(ordV));
    js(f, ordV > 0 && !targetMapName.empty() ? targetMapName.c_str() : nullptr);
    fprintf(f, ",\"host_calls_this_request\":%u,\"one_host_undo_step\":%s,\"history_changed\":%s,\"history_observed\":%s",
            calls, histBeforeOk && histAfterOk ? jb(oneStep) : "null",
            histBeforeOk && histAfterOk ? jb(histChanged) : "null", jb(histBeforeOk && histAfterOk));
    fputs(",\"before\":{\"link\":", f); js(f, beforeF.link.empty() ? nullptr : beforeF.link.c_str());
    fputs(",\"project_pool_relation\":", f); js(f, beforeF.project.empty() ? nullptr : beforeF.project.c_str());
    fputs(",\"observed_name\":", f); js(f, beforeF.link == "typed_track_map_name" ? beforeF.name.text.c_str() : nullptr);
    if (beforeD.ordinal) fprintf(f, ",\"pool_ordinal\":%u}", static_cast<unsigned>(beforeD.ordinal));
    else fputs(",\"pool_ordinal\":null}", f);
    fputs(",\"after\":{\"link\":", f); js(f, afterF.link.empty() ? nullptr : afterF.link.c_str());
    fputs(",\"project_pool_relation\":", f); js(f, afterF.project.empty() ? nullptr : afterF.project.c_str());
    fputs(",\"observed_name\":", f); js(f, afterF.link == "typed_track_map_name" ? afterF.name.text.c_str() : nullptr);
    if (afterD.ordinal) fprintf(f, ",\"pool_ordinal\":%u", static_cast<unsigned>(afterD.ordinal));
    else fputs(",\"pool_ordinal\":null", f);
    fprintf(f, ",\"articulation_count\":%u}", static_cast<unsigned>(afterD.articulations.size()));
    if (!ok) {
        if (busyWhy) { fputs(",\"busy\":true,\"busy_reason\":", f); js(f, busyWhy); }
        fputs(",\"error\":", f); js(f, err ? err : "expression_map_assign_failed");
        if (submitted) fputs(",\"result_unknown\":true,\"automatic_retry_allowed\":false", f);
    }
    fputc('}', f);
}

// ============================================================================
// Task B2: import_expression_map_file
//   import_expression_map_file:expected_pid=<dec>:expected_root=<hex>:path_hex=<utf8hex>
// ============================================================================
static void opImportExpressionMapFile(FILE* f, const char* op) {
    static constexpr const char* kOp = "import_expression_map_file";
    if (!needLevel(f, 4)) return;
    std::vector<WireField> fields;
    if (!parseWireFields(op, fields)) return emitRefusal(f, kOp, "invalid_wire_arguments");
    for (const auto& fd : fields) {
        if (fd.key != "expected_pid" && fd.key != "expected_root" && fd.key != "path_hex")
            return emitRefusal(f, kOp, "unexpected_wire_argument");
    }
    const auto* fPid = findField(fields, "expected_pid");
    const auto* fRoot = findField(fields, "expected_root");
    const auto* fPath = findField(fields, "path_hex");
    uint64_t pidV = 0, rootV = 0;
    std::string pathUtf8;
    std::wstring pathW;
    if (!fPid || !fRoot || !fPath ||
        !parseU64(fPid->val, fPid->len, 10, pidV) ||
        !parseU64(fRoot->val, fRoot->len, 16, rootV) ||
        pidV != GetCurrentProcessId() || rootV <= cg::kRootInPrimary ||
        !decodeHexUtf8(fPath->val, fPath->len, pathUtf8, 2048) ||
        !utf8ToWideStrict(pathUtf8, pathW))
        return emitRefusal(f, kOp, "invalid_scope_or_path");
    pathW = normalizeBackslashes(std::move(pathW));
    if (!isAbsoluteWinPath(pathW) || !endsWithInsensitive(pathW, L".expressionmap"))
        return emitRefusal(f, kOp, "path_must_be_absolute_expressionmap");
    const DWORD attr = GetFileAttributesW(pathW.c_str());
    if (attr == INVALID_FILE_ATTRIBUTES || (attr & FILE_ATTRIBUTE_DIRECTORY) != 0)
        return emitRefusal(f, kOp, "expressionmap_file_not_found");

    const uintptr_t activeRoot = static_cast<uintptr_t>(rootV);
    if (const char* refusal = hostCallRefusal()) return emitRefusal(f, kOp, refusal, static_cast<DWORD>(pidV), activeRoot);
    if (const char* busy = hostBusyReason()) return wbusy(f, busy);

    static Registry reg0, reg1;
    if (!guardedRegistry(reg0)) {
        if (reg0.identityMismatch) latch("4_registry", reg0.error);
        return emitRefusal(f, kOp, reg0.error ? reg0.error : "registry_unavailable", static_cast<DWORD>(pidV), activeRoot);
    }
    if (!reg0.activeRoot || reg0.activeRoot != activeRoot)
        return emitRefusal(f, kOp, "active_project_identity_mismatch", static_cast<DWORD>(pidV), reg0.activeRoot);

    const char* pinWhy = nullptr;
    if (!pinOk(kPinOpNew, pinWhy) || !pinOk(kPinFNPathCtor, pinWhy) || !pinOk(kPinExprImport, pinWhy) || !pinOk(kPinFObjRelease, pinWhy))
        return emitRefusal(f, kOp, pinWhy, static_cast<DWORD>(pidV), activeRoot);

    const uintptr_t rootPrimary = activeRoot - cg::kRootInPrimary;
    mw::p4::Request q{}; q.pid = static_cast<DWORD>(pidV); q.root = activeRoot;
    am::Frame beforeF, afterF;
    am::Detail391 beforeD, afterD;
    const char* err = nullptr;
    const char* busyWhy = nullptr;
    bool submitted = false, nativeOk = false, faulted = false;
    unsigned calls = 0, releaseFailures = 0;

    auto body = [&]() {
        NativeRegionCacheScope regions;
        if (!am::role(rootPrimary, 0, 0x4471c40, ".?AVMRoot@Steinberg@@")) { err = "root_primary_not_verified"; return; }
        if ((err = am::catalogue424(q, 0, beforeF, beforeD))) return;
        const bool poolReadyOrAbsent = beforeD.poolIssue.empty() ||
                                       beforeF.project == "pool_attribute_not_observed" ||
                                       beforeF.project == "empty_pool_observed";
        if (!poolReadyOrAbsent) { err = beforeD.poolIssue.c_str(); return; }
        const size_t beforeCount = beforeD.poolIssue.empty() ? beforeD.names.size() : 0;

        uintptr_t fnpath = 0;
        if (!buildFNPath(pathW, fnpath, calls, err)) return;

        if (!freshProject(activeRoot, ws.scopeEpoch)) {
            if (!releaseFObject(fnpath, calls)) ++releaseFailures;
            err = "active_project_changed_before_import";
            return;
        }
        if (const char* b = hostBusyReason()) {
            if (!releaseFObject(fnpath, calls)) ++releaseFailures;
            busyWhy = b;
            err = "host_busy";
            return;
        }

        using ImportFn = bool (__fastcall*)(void*, void*);
        submitted = true;
        suspendNativeRegionCache();
        nativeOk = reinterpret_cast<ImportFn>(callAddress(state.base + kPinExprImport.rva))(
            reinterpret_cast<void*>(rootPrimary), reinterpret_cast<void*>(fnpath));
        wcall(); ++calls;

        if (!releaseFObject(fnpath, calls)) ++releaseFailures;

        if (!freshProject(activeRoot, ws.scopeEpoch)) { err = "active_project_changed_after_import"; return; }
        if ((err = am::catalogue424(q, 0, afterF, afterD))) return;
        if (!afterD.poolIssue.empty()) { err = afterD.poolIssue.c_str(); return; }
        if (!nativeOk || afterD.names.size() <= beforeCount) { err = "expressionmap_not_added_to_pool"; return; }
    };

    if (!H16_GUARD(body, "host16_import_expression_map_file")) {
        faulted = true;
        state.hostFault = true;
        latch("n450_expr_import", "read_chain_guarded_fault_during_host_call");
        wdrop("host_fault");
        err = "read_chain_guarded_fault_during_host_call";
    }
    if (!faulted && !err && submitted && (!guardedRegistry(reg1) || reg1.activeRoot != activeRoot)) {
        err = "active_project_changed_after_import";
    }
    const bool ok = !faulted && !err && submitted && nativeOk;
    if (submitted && !faulted) ++ws.editsSubmitted;
    wuse();

    fprintf(f, "\"ok\":%s,\"operation\":", jb(ok)); js(f, kOp);
    fprintf(f, ",\"submitted\":%s,\"executed\":%s,\"native_return\":%s,\"project_touched\":%s,"
               "\"expected_pid\":%lu,\"active_root\":\"%llx\",\"host_calls_this_request\":%u,"
               "\"pool_count_before\":%u,\"pool_count_after\":%u",
            jb(submitted), jb(submitted && !faulted), submitted ? jb(nativeOk) : "null",
            jb(submitted), static_cast<unsigned long>(pidV),
            static_cast<unsigned long long>(activeRoot), calls,
            static_cast<unsigned>(beforeD.poolIssue.empty() ? beforeD.names.size() : 0),
            static_cast<unsigned>(afterD.poolIssue.empty() ? afterD.names.size() : 0));
    fputs(",\"project_maps\":", f);
    if (afterD.poolIssue.empty()) {
        fputc('[', f);
        for (size_t i = 0; i < afterD.names.size(); ++i) {
            if (i) fputc(',', f);
            fprintf(f, "{\"pool_ordinal\":%u,\"name\":", static_cast<unsigned>(i + 1));
            js(f, afterD.names[i].text.c_str());
            fputc('}', f);
        }
        fputc(']', f);
    } else {
        fputs("null", f);
    }
    if (releaseFailures) fprintf(f, ",\"cleanup_release_failures\":%u", releaseFailures);
    if (!ok) {
        if (busyWhy) { fputs(",\"busy\":true,\"busy_reason\":", f); js(f, busyWhy); }
        fputs(",\"error\":", f); js(f, err ? err : "expressionmap_import_failed");
        if (submitted) fputs(",\"result_unknown\":true,\"automatic_retry_allowed\":false", f);
    }
    fputc('}', f);
}

// ============================================================================
// Task A1: load_track_preset_file (Direct native path -> project tracks, zero MediaBay!)
//   load_track_preset_file:expected_pid=<dec>:expected_root=<hex>:path_hex=<utf8hex>
// ============================================================================
static void opLoadTrackPresetFile(FILE* f, const char* op) {
    static constexpr const char* kOp = "load_track_preset_file";
    if (!needLevel(f, 4)) return;
    std::vector<WireField> fields;
    if (!parseWireFields(op, fields)) return emitRefusal(f, kOp, "invalid_wire_arguments");
    for (const auto& fd : fields) {
        if (fd.key != "expected_pid" && fd.key != "expected_root" && fd.key != "path_hex")
            return emitRefusal(f, kOp, "unexpected_wire_argument");
    }
    const auto* fPid = findField(fields, "expected_pid");
    const auto* fRoot = findField(fields, "expected_root");
    const auto* fPath = findField(fields, "path_hex");
    uint64_t pidV = 0, rootV = 0;
    std::string pathUtf8;
    std::wstring pathW;
    if (!fPid || !fRoot || !fPath ||
        !parseU64(fPid->val, fPid->len, 10, pidV) ||
        !parseU64(fRoot->val, fRoot->len, 16, rootV) ||
        pidV != GetCurrentProcessId() || rootV <= cg::kRootInPrimary ||
        !decodeHexUtf8(fPath->val, fPath->len, pathUtf8, 2048) ||
        !utf8ToWideStrict(pathUtf8, pathW))
        return emitRefusal(f, kOp, "invalid_scope_or_path");
    pathW = normalizeBackslashes(std::move(pathW));
    if (!isAbsoluteWinPath(pathW) || !endsWithInsensitive(pathW, L".trackpreset"))
        return emitRefusal(f, kOp, "path_must_be_absolute_trackpreset");
    const DWORD attr = GetFileAttributesW(pathW.c_str());
    if (attr == INVALID_FILE_ATTRIBUTES || (attr & FILE_ATTRIBUTE_DIRECTORY) != 0)
        return emitRefusal(f, kOp, "trackpreset_file_not_found");

    const uintptr_t activeRoot = static_cast<uintptr_t>(rootV);
    if (const char* refusal = hostCallRefusal()) return emitRefusal(f, kOp, refusal, static_cast<DWORD>(pidV), activeRoot);
    if (const char* busy = hostBusyReason()) return wbusy(f, busy);

    static Registry reg0, reg1;
    if (!guardedRegistry(reg0)) {
        if (reg0.identityMismatch) latch("4_registry", reg0.error);
        return emitRefusal(f, kOp, reg0.error ? reg0.error : "registry_unavailable", static_cast<DWORD>(pidV), activeRoot);
    }
    if (!reg0.activeRoot || reg0.activeRoot != activeRoot)
        return emitRefusal(f, kOp, "active_project_identity_mismatch", static_cast<DWORD>(pidV), reg0.activeRoot);

    const char* pinWhy = nullptr;
    if (!pinOk(kPinOpNew, pinWhy) || !pinOk(kPinFNPathCtor, pinWhy) ||
        !pinOk(kPinMgrGet, pinWhy) || !pinOk(kPinMgrLoad, pinWhy) ||
        !pinOk(kPinListBaseCtor, pinWhy) || !pinOk(kPinGActCtor, pinWhy) ||
        !pinOk(kPinGActSetObj, pinWhy) || !pinOk(kPinGActDispatch, pinWhy) ||
        !pinOk(kPinFObjAddRef, pinWhy) || !pinOk(kPinFObjRelease, pinWhy))
        return emitRefusal(f, kOp, pinWhy, static_cast<DWORD>(pidV), activeRoot);
    if (!vtableRttiOk(kHookRegistryVtRva, ".?AVMTrackTemplateHookRegistry@Steinberg@@", 0) ||
        !vtableRttiOk(kGActionVtRva, ".?AVGAction@Steinberg@@", 0) ||
        !vtableRttiOk(kGAction16VtRva, ".?AVGAction@Steinberg@@", 16))
        return emitRefusal(f, kOp, "trackpreset_load_rtti_mismatch", static_cast<DWORD>(pidV), activeRoot);

    static History hBefore, hAfter;
    const bool histBeforeOk = guardedHistory(hBefore, activeRoot);

    const char* err = nullptr;
    const char* busyWhy = nullptr;
    bool deserialized = false, submitted = false, dispatchOk = false, faulted = false;
    int32_t deserializedCount = 0;
    unsigned calls = 0, releaseFailures = 0;

    auto body = [&]() {
        NativeRegionCacheScope regions;
        const uintptr_t rootPrimary = activeRoot - cg::kRootInPrimary;
        if (!am::role(rootPrimary, 0, 0x4471c40, ".?AVMRoot@Steinberg@@")) { err = "root_primary_not_verified"; return; }

        uintptr_t fnpath = 0, outTracks = 0, gAction = 0;
        auto cleanup = [&]() {
            if (gAction) { if (!releaseFObject(gAction, calls)) ++releaseFailures; gAction = 0; }
            if (outTracks) { if (!releaseFObject(outTracks, calls)) ++releaseFailures; outTracks = 0; }
            if (fnpath) { if (!releaseFObject(fnpath, calls)) ++releaseFailures; fnpath = 0; }
        };

        if (!buildFNPath(pathW, fnpath, calls, err)) return;
        if (!buildCmLinkedList(/*ownershipMode=*/1, outTracks, calls, err)) { cleanup(); return; }

        using MgrGetFn = void* (__fastcall*)();
        using MgrLoadFn = bool (__fastcall*)(void*, void*, void*, bool);
        suspendNativeRegionCache();
        void* mgr = reinterpret_cast<MgrGetFn>(callAddress(state.base + kPinMgrGet.rva))();
        wcall(); ++calls;
        uintptr_t mgrVt = 0;
        if (!mgr || !rdv(reinterpret_cast<uintptr_t>(mgr), mgrVt) || mgrVt != state.base + kHookRegistryVtRva) {
            err = "track_template_manager_unverified";
            cleanup();
            return;
        }

        suspendNativeRegionCache();
        deserialized = reinterpret_cast<MgrLoadFn>(callAddress(state.base + kPinMgrLoad.rva))(
            mgr, reinterpret_cast<void*>(fnpath), reinterpret_cast<void*>(outTracks), false);
        wcall(); ++calls;

        if (!rdv(outTracks + 0x10, deserializedCount) || !deserialized || deserializedCount <= 0) {
            err = "trackpreset_deserialization_failed_or_empty";
            cleanup();
            return;
        }


        using AllocFn = void* (__fastcall*)(size_t);
        using GActCtorFn = void* (__fastcall*)(void*, const char*, const char*);
        using GActSetObjFn = bool (__fastcall*)(void*, const char*, void*, bool);
        using GActDispatchFn = bool (__fastcall*)(void*, bool);

        suspendNativeRegionCache();
        void* actMem = reinterpret_cast<AllocFn>(callAddress(state.base + kPinOpNew.rva))(kGActionSize);
        wcall(); ++calls;
        if (!actMem) { err = "gaction_allocation_failed"; cleanup(); return; }

        suspendNativeRegionCache();
        void* act = reinterpret_cast<GActCtorFn>(callAddress(state.base + kPinGActCtor.rva))(
            actMem, "AddTrack", "From Track Presets");
        wcall(); ++calls;
        const uintptr_t actAddr = reinterpret_cast<uintptr_t>(actMem);
        uintptr_t actVt0 = 0, actVt16 = 0, setSlot = 0;
        if (act != actMem ||
            !rdv(actAddr, actVt0) || actVt0 != state.base + kGActionVtRva ||
            !rdv(actAddr + 0x10, actVt16) || actVt16 != state.base + kGAction16VtRva ||
            !rdv(actVt16 + 0x10, setSlot) || setSlot != state.base + kPinGActSetObj.rva) {
            err = "gaction_construction_unverified";
            cleanup();
            return;
        }
        gAction = actAddr;

        // AddRef(outTracks) -> setObject("Tracks", outTracks, releaseCallerRef=true) -> dispatch -> Release(gAction) -> Release(outTracks).
        if (!addRefFObject(outTracks, calls)) { err = "cmlinkedlist_addref_failed"; cleanup(); return; }
        suspendNativeRegionCache();
        const bool attached = reinterpret_cast<GActSetObjFn>(callAddress(setSlot))(
            reinterpret_cast<void*>(gAction + 0x10), "Tracks", reinterpret_cast<void*>(outTracks), true);
        wcall(); ++calls;
        if (!attached) {
            // setObject did not release caller ref when it returned false; release the extra AddRef now.
            if (!releaseFObject(outTracks, calls)) ++releaseFailures;
            err = "gaction_attach_tracks_failed";
            cleanup();
            return;
        }

        if (!freshProject(activeRoot, ws.scopeEpoch)) { err = "active_project_changed_before_dispatch"; cleanup(); return; }
        if (const char* b = hostBusyReason()) { busyWhy = b; err = "host_busy"; cleanup(); return; }
        submitted = true;
        suspendNativeRegionCache();
        dispatchOk = reinterpret_cast<GActDispatchFn>(callAddress(state.base + kPinGActDispatch.rva))(act, true);
        wcall(); ++calls;

        cleanup();
        if (!dispatchOk) err = "gaction_dispatch_returned_false";
    };

    if (!H16_GUARD(body, "host16_load_track_preset_file")) {
        faulted = true;
        state.hostFault = true;
        latch("n450_tp_load", "read_chain_guarded_fault_during_host_call");
        wdrop("host_fault");
        err = "read_chain_guarded_fault_during_host_call";
    }
    const bool stillCurrent = !faulted && !err && guardedRegistry(reg1) && reg1.activeRoot == activeRoot;
    if (!err && !stillCurrent) err = submitted ? "active_project_changed_after_load" : "active_project_changed_before_dispatch";
    const bool histAfterOk = stillCurrent && guardedHistory(hAfter, activeRoot);
    const bool oneStep = histBeforeOk && histAfterOk && oneNewStep(hBefore, hAfter);
    const bool ok = !faulted && !err && submitted && dispatchOk;
    if (submitted && !faulted) ++ws.editsSubmitted;
    wuse();

    fprintf(f, "\"ok\":%s,\"operation\":", jb(ok)); js(f, kOp);
    fprintf(f, ",\"submitted\":%s,\"executed\":%s,\"deserialized\":%s,\"deserialized_track_count\":%d,"
               "\"gaction_dispatch_ok\":%s,\"native_result\":%d,\"project_touched\":%s,\"expected_pid\":%lu,\"active_root\":\"%llx\","
               "\"host_calls_this_request\":%u,\"one_host_undo_step\":%s,\"history_observed\":%s",
            jb(submitted), jb(submitted && !faulted), jb(deserialized), deserializedCount,
            submitted ? jb(dispatchOk) : "null", (submitted && dispatchOk) ? 0 : -1,
            jb(submitted), static_cast<unsigned long>(pidV),
            static_cast<unsigned long long>(activeRoot), calls, histBeforeOk && histAfterOk ? jb(oneStep) : "null", jb(histBeforeOk && histAfterOk));
    if (oneStep && hAfter.top.label.ok) {
        fputs(",\"history_step_label\":", f); jw(f, hAfter.top.label.text);
    } else {
        fputs(",\"history_step_label\":null", f);
    }
    if (releaseFailures) fprintf(f, ",\"cleanup_release_failures\":%u", releaseFailures);
    if (!ok) {
        if (busyWhy) { fputs(",\"busy\":true,\"busy_reason\":", f); js(f, busyWhy); }
        fputs(",\"error\":", f); js(f, err ? err : "trackpreset_load_failed");
        if (submitted) fputs(",\"result_unknown\":true,\"automatic_retry_allowed\":false", f);
    }
    fputc('}', f);
}

// ============================================================================
// Task A2: save_track_preset_file (Native multi-track .trackpreset serialization)
//   save_track_preset_file:expected_pid=<dec>:expected_root=<hex>:path_hex=<utf8hex>:tracks=<hex>,<hex>,...[:overwrite=1]
// ============================================================================
static const char* resolveActiveProjectTracks(uintptr_t rootPrimary,
                                              const std::vector<uintptr_t>& wantRefs,
                                              std::vector<uintptr_t>& outPrimaries) {
    namespace tp = tr::tp;
    outPrimaries.clear();
    tr::verdictCount = 0; tr::identityMismatch = false; tr::identityWhy = nullptr;
    if (!tr::pinsOk()) return tr::pinFailure ? tr::pinFailure : "track_tree_pins_failed";
    if (!objectAddressOk(rootPrimary) || !tr::vtIs(rootPrimary, 0, 0x4471c40, ".?AVMRoot@Steinberg@@", 0))
        return "root_primary_not_a_validated_MRoot";
    uintptr_t rootList = 0;
    if (!rdv(rootPrimary + tp::kContainer, rootList)) return "track_list_unreadable";

    struct QueueItem { uintptr_t list; unsigned depth; };
    std::vector<QueueItem> pending{{rootList, 0}};
    std::vector<std::pair<uintptr_t, uintptr_t>> found; // (track_ref, node_primary)
    found.reserve(64);
    unsigned count = 0;
    // Note: tr::visited is a plain uintptr_t array (POD), safe for memset.
    memset(tr::visited, 0, sizeof(tr::visited));
    while (!pending.empty()) {
        const auto job = pending.back();
        pending.pop_back();
        const uintptr_t list = job.list;
        if (!objectAddressOk(list) || !tr::vtIs(list, 0, tp::kTrackListVt, tp::kTrackListClass, 0) ||
            !tr::visit(list) || job.depth > tr::kMaxDepth)
            return "invalid_or_repeated_track_list";
        uintptr_t node = 0, last = 0, prev = 0;
        if (!rdv(list + tp::kListFirst, node) || !rdv(list + tp::kListLast, last) || !node != !last)
            return "track_list_links_invalid";
        unsigned inList = 0;
        while (node) {
            if (++inList > tr::kMaxPerList || ++count >= tr::kMaxNodes || !objectAddressOk(node) || !tr::visit(node))
                return "track_tree_exceeds_bound_or_repeated_identity";
            tr::LinkHead link{};
            if (!rd(node, &link, sizeof(link)) || link.owner != list || link.prev != prev ||
                ((node == last) != !link.next))
                return "track_list_owner_or_links_changed";
            const int cls = tr::trackClassOf(node, link.vt);
            if (cls == -2 || tr::identityMismatch) return "track_type_unverified";
            if (cls >= 0) {
                found.emplace_back(node + tp::kGeneric, node);
                if (tp::kTrackClasses[cls].kids == tp::Kids::TrackList) {
                    uintptr_t nested = 0;
                    if (!rdv(node + tp::kContainer, nested) || !nested) return "folder_track_list_unavailable";
                    pending.push_back({nested, job.depth + 1});
                }
            }
            prev = node;
            node = link.next;
        }
    }

    outPrimaries.reserve(wantRefs.size());
    for (uintptr_t want : wantRefs) {
        uintptr_t match = 0;
        unsigned hits = 0;
        for (const auto& kv : found) {
            if (kv.first == want) { match = kv.second; ++hits; }
        }
        if (hits == 0) return "track_ref_not_in_active_project_tree";
        if (hits > 1) return "track_ref_ambiguous_in_project_tree";
        outPrimaries.push_back(match);
    }
    return nullptr;
}

static void opSaveTrackPresetFile(FILE* f, const char* op) {
    static constexpr const char* kOp = "save_track_preset_file";
    if (!needLevel(f, 4)) return;
    std::vector<WireField> fields;
    if (!parseWireFields(op, fields)) return emitRefusal(f, kOp, "invalid_wire_arguments");
    for (const auto& fd : fields) {
        if (fd.key != "expected_pid" && fd.key != "expected_root" && fd.key != "path_hex" &&
            fd.key != "tracks" && fd.key != "overwrite")
            return emitRefusal(f, kOp, "unexpected_wire_argument");
    }
    const auto* fPid = findField(fields, "expected_pid");
    const auto* fRoot = findField(fields, "expected_root");
    const auto* fPath = findField(fields, "path_hex");
    const auto* fTracks = findField(fields, "tracks");
    const auto* fOverwrite = findField(fields, "overwrite");
    uint64_t pidV = 0, rootV = 0;
    std::string pathUtf8;
    std::wstring pathW;
    if (!fPid || !fRoot || !fPath || !fTracks ||
        !parseU64(fPid->val, fPid->len, 10, pidV) ||
        !parseU64(fRoot->val, fRoot->len, 16, rootV) ||
        pidV != GetCurrentProcessId() || rootV <= cg::kRootInPrimary ||
        !decodeHexUtf8(fPath->val, fPath->len, pathUtf8, 2048) ||
        !utf8ToWideStrict(pathUtf8, pathW))
        return emitRefusal(f, kOp, "invalid_scope_path_or_tracks");
    bool overwrite = false;
    if (fOverwrite) {
        if (fOverwrite->len == 1 && fOverwrite->val[0] == '1') overwrite = true;
        else if (fOverwrite->len == 1 && fOverwrite->val[0] == '0') overwrite = false;
        else return emitRefusal(f, kOp, "invalid_overwrite_flag");
    }

    pathW = normalizeBackslashes(std::move(pathW));
    if (!isAbsoluteWinPath(pathW) || !endsWithInsensitive(pathW, L".trackpreset"))
        return emitRefusal(f, kOp, "path_must_be_absolute_trackpreset");
    const std::wstring parentDir = parentDirectoryOf(pathW);
    const DWORD parentAttr = parentDir.empty() ? INVALID_FILE_ATTRIBUTES : GetFileAttributesW(parentDir.c_str());
    if (parentAttr == INVALID_FILE_ATTRIBUTES || (parentAttr & FILE_ATTRIBUTE_DIRECTORY) == 0)
        return emitRefusal(f, kOp, "target_parent_directory_missing");
    const DWORD targetAttr = GetFileAttributesW(pathW.c_str());
    if (targetAttr != INVALID_FILE_ATTRIBUTES) {
        if ((targetAttr & FILE_ATTRIBUTE_DIRECTORY) != 0)
            return emitRefusal(f, kOp, "target_path_is_a_directory");
        if (!overwrite)
            return emitRefusal(f, kOp, "target_trackpreset_already_exists");
    }

    std::vector<uintptr_t> wantRefs;
    {
        const char* p = fTracks->val;
        const char* end = fTracks->val + fTracks->len;
        while (p < end) {
            const char* comma = static_cast<const char*>(memchr(p, ',', static_cast<size_t>(end - p)));
            const char* segEnd = comma ? comma : end;
            uint64_t refV = 0;
            if (!parseU64(p, static_cast<size_t>(segEnd - p), 16, refV) || refV <= 32 || wantRefs.size() >= 256)
                return emitRefusal(f, kOp, "invalid_track_ref_list");
            for (uintptr_t prev : wantRefs) if (prev == static_cast<uintptr_t>(refV))
                return emitRefusal(f, kOp, "duplicate_track_ref_in_list");
            wantRefs.push_back(static_cast<uintptr_t>(refV));
            if (!comma) break;
            p = comma + 1;
            if (p >= end) return emitRefusal(f, kOp, "invalid_track_ref_list");
        }
    }
    if (wantRefs.empty()) return emitRefusal(f, kOp, "tracks_list_empty");

    const uintptr_t activeRoot = static_cast<uintptr_t>(rootV);
    if (const char* refusal = hostCallRefusal()) return emitRefusal(f, kOp, refusal, static_cast<DWORD>(pidV), activeRoot);
    if (const char* busy = hostBusyReason()) return wbusy(f, busy);

    static Registry reg0, reg1;
    if (!guardedRegistry(reg0)) {
        if (reg0.identityMismatch) latch("4_registry", reg0.error);
        return emitRefusal(f, kOp, reg0.error ? reg0.error : "registry_unavailable", static_cast<DWORD>(pidV), activeRoot);
    }
    if (!reg0.activeRoot || reg0.activeRoot != activeRoot)
        return emitRefusal(f, kOp, "active_project_identity_mismatch", static_cast<DWORD>(pidV), reg0.activeRoot);

    const char* pinWhy = nullptr;
    if (!pinOk(kPinOpNew, pinWhy) || !pinOk(kPinFNPathCtor, pinWhy) ||
        !pinOk(kPinListBaseCtor, pinWhy) || !pinOk(kPinListAdd, pinWhy) ||
        !pinOk(kPinFileCtor, pinWhy) || !pinOk(kPinFileWrite, pinWhy) ||
        !pinOk(kPinFObjAddRef, pinWhy) || !pinOk(kPinFObjRelease, pinWhy))
        return emitRefusal(f, kOp, pinWhy, static_cast<DWORD>(pidV), activeRoot);
    if (!vtableRttiOk(kTrackTemplateVtRva, ".?AVPTrackTemplateFile@Steinberg@@", 0))
        return emitRefusal(f, kOp, "trackpreset_file_rtti_mismatch", static_cast<DWORD>(pidV), activeRoot);

    const char* err = nullptr;
    const char* busyWhy = nullptr;
    bool submitted = false, nativeOk = false, faulted = false;
    unsigned calls = 0, releaseFailures = 0;
    std::vector<uintptr_t> primaries;

    auto body = [&]() {
        NativeRegionCacheScope regions;
        const uintptr_t rootPrimary = activeRoot - cg::kRootInPrimary;
        if ((err = resolveActiveProjectTracks(rootPrimary, wantRefs, primaries))) return;

        uintptr_t fnpath = 0, trackList = 0, ttf = 0;
        auto cleanup = [&]() {
            if (ttf) { if (!releaseFObject(ttf, calls)) ++releaseFailures; ttf = 0; }
            if (trackList) { if (!releaseFObject(trackList, calls)) ++releaseFailures; trackList = 0; }
            if (fnpath) { if (!releaseFObject(fnpath, calls)) ++releaseFailures; fnpath = 0; }
        };

        if (!buildFNPath(pathW, fnpath, calls, err)) return;
        // ownershipMode = 0 (kNonOwning): never AddRef or Release live project tracks!
        if (!buildCmLinkedList(/*ownershipMode=*/0, trackList, calls, err)) { cleanup(); return; }

        using ListAddFn = bool (__fastcall*)(void*, void*);
        for (uintptr_t node : primaries) {
            suspendNativeRegionCache();
            const bool added = reinterpret_cast<ListAddFn>(callAddress(state.base + kPinListAdd.rva))(
                reinterpret_cast<void*>(trackList), reinterpret_cast<void*>(node));
            wcall(); ++calls;
            if (!added) { err = "cmlinkedlist_add_failed"; cleanup(); return; }
        }
        int32_t listCount = 0;
        if (!rdv(trackList + 0x10, listCount) || static_cast<size_t>(listCount) != primaries.size()) {
            err = "cmlinkedlist_count_mismatch";
            cleanup();
            return;
        }

        if (!freshProject(activeRoot, ws.scopeEpoch)) { err = "active_project_changed_before_save"; cleanup(); return; }
        if (const char* b = hostBusyReason()) { busyWhy = b; err = "host_busy"; cleanup(); return; }

        using AllocFn = void* (__fastcall*)(size_t);
        using FileCtorFn = void* (__fastcall*)(void*, int32_t, void*);
        using FileWriteFn = bool (__fastcall*)(void*, void*);

        if (!addRefFObject(fnpath, calls)) {
            err = "fnpath_addref_failed";
            cleanup();
            return;
        }
        suspendNativeRegionCache();
        void* ttfMem = reinterpret_cast<AllocFn>(callAddress(state.base + kPinOpNew.rva))(kTrackTemplateSize);
        wcall(); ++calls;
        if (!ttfMem) {
            if (!releaseFObject(fnpath, calls)) ++releaseFailures;
            err = "track_template_file_alloc_failed";
            cleanup();
            return;
        }

        suspendNativeRegionCache();
        void* ttfObj = reinterpret_cast<FileCtorFn>(callAddress(state.base + kPinFileCtor.rva))(
            ttfMem, /*mode=write*/ 1, reinterpret_cast<void*>(fnpath));
        wcall(); ++calls;
        const uintptr_t ttfAddr = reinterpret_cast<uintptr_t>(ttfMem);
        uintptr_t ttfVt = 0;
        if (ttfObj != ttfMem || !rdv(ttfAddr, ttfVt) || ttfVt != state.base + kTrackTemplateVtRva) {
            err = "track_template_file_ctor_unverified";
            if (!releaseFObject(fnpath, calls)) ++releaseFailures;
            cleanup();
            return;
        }
        ttf = ttfAddr;
        if (!freshProject(activeRoot, ws.scopeEpoch)) { err = "active_project_changed_before_save"; cleanup(); return; }
        std::vector<uintptr_t> current;
        if ((err = resolveActiveProjectTracks(rootPrimary, wantRefs, current))) { cleanup(); return; }
        if (current != primaries) { err = "save_target_tracks_changed"; cleanup(); return; }
        if (!overwrite && GetFileAttributesW(pathW.c_str()) != INVALID_FILE_ATTRIBUTES) {
            err = "target_trackpreset_already_exists"; cleanup(); return;
        }

        submitted = true;
        suspendNativeRegionCache();
        nativeOk = reinterpret_cast<FileWriteFn>(callAddress(state.base + kPinFileWrite.rva))(
            ttfObj, reinterpret_cast<void*>(trackList));
        wcall(); ++calls;

        cleanup();
        if (!nativeOk) err = "track_template_file_write_returned_false";
    };

    if (!H16_GUARD(body, "host16_save_track_preset_file")) {
        faulted = true;
        state.hostFault = true;
        latch("n450_tp_save", "read_chain_guarded_fault_during_host_call");
        wdrop("host_fault");
        err = "read_chain_guarded_fault_during_host_call";
    }
    if (!faulted && !err && submitted && (!guardedRegistry(reg1) || reg1.activeRoot != activeRoot)) {
        err = "active_project_changed_after_save";
    }

    uint64_t fileBytes = 0;
    bool fileExists = false;
    bool fileNonEmpty = false;
    if (!faulted && submitted) {
        WIN32_FILE_ATTRIBUTE_DATA fad{};
        if (GetFileAttributesExW(pathW.c_str(), GetFileExInfoStandard, &fad) &&
            (fad.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0) {
            fileExists = true;
            fileBytes = (static_cast<uint64_t>(fad.nFileSizeHigh) << 32) | fad.nFileSizeLow;
            fileNonEmpty = fileBytes > 0;
        }
        if (!err && !fileNonEmpty) err = "saved_trackpreset_missing_or_empty";
    }
    const bool ok = !faulted && !err && submitted && nativeOk && fileNonEmpty;
    if (submitted && !faulted) ++ws.editsSubmitted;
    wuse();

    fprintf(f, "\"ok\":%s,\"operation\":", jb(ok)); js(f, kOp);
    fprintf(f, ",\"submitted\":%s,\"executed\":%s,\"native_return\":%s,\"project_touched\":false,"
               "\"expected_pid\":%lu,\"active_root\":\"%llx\",\"track_count\":%u,"
               "\"file_exists\":%s,\"file_bytes\":%llu,\"host_calls_this_request\":%u",
            jb(submitted), jb(submitted && !faulted), submitted ? jb(nativeOk) : "null",
            static_cast<unsigned long>(pidV), static_cast<unsigned long long>(activeRoot),
            static_cast<unsigned>(wantRefs.size()), jb(fileExists),
            static_cast<unsigned long long>(fileBytes), calls);
    if (releaseFailures) fprintf(f, ",\"cleanup_release_failures\":%u", releaseFailures);
    if (!ok) {
        if (busyWhy) { fputs(",\"busy\":true,\"busy_reason\":", f); js(f, busyWhy); }
        fputs(",\"error\":", f); js(f, err ? err : "trackpreset_save_failed");
        if (submitted) fputs(",\"result_unknown\":true,\"automatic_retry_allowed\":false", f);
    }
    fputc('}', f);
}

}  // namespace neon450
