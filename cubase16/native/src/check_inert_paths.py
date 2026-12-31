"""R11-N11 post-link gate: the INERT path of each bridge file is side-effect free.

Two files are installed side by side and every host creates both. Each file serves only its own hosts; in every
other process it must stay inert: initialize returns OK and nothing else happens. This gate proves, over the DLL's
own call graph (check_frames16.Graph: .pdata frames + capstone call graph + map names), what code CAN run in such a
process, and fails the build when anything with a side effect becomes reachable outside the file's own-host start.

    python check_inert_paths.py --variant 15|16 <dll> <map> [--json out.json]
exit 0 = ok, 1 = violation (the build renames the DLL *.rejected), 2 = gate error (missing map / root / capstone).

ROOTS: every way the host or the loader enters the DLL: the exports (InitDll, ExitDll, GetPluginFactory), DllMain and
the PE entry point (CRT start-up/shut-down), every entry of the CRT initializer / terminator / TLS tables
(__xi_*, __xc_*, __xp_*, __xt_*, __xl_*, read from the image between their map bounds), and the vtables of Service and
ProbeFactory (every factory / service method the host can call).
BOUNDARY (the file's own-host start; the traversal does not enter it):
    16: bridge16Serve (installs the log sinks, starts the identity service) and identity_service::stop;
    15: startBridge and stopBridge (the full 15 bridge).
INERT SET = everything reachable from the roots without entering the boundary. Checks:
  a. the boundary functions exist, and only Service::initialize / Service::terminate have an edge into them;
  b. no forbidden import is called from the inert set (timers, threads, events, file mappings, windows / window
     classes, directory / file creation, rename, delete, module pinning, memory protection, library loading, ...);
  c. no CRT file-open function is in the inert set; CreateFileW is called only by bridgeMeasureFile (read-only open
     of the host exe for its digest). 15 only: logEvent is the frozen 15 log function; its legacy-log write is guarded
     by bridgeIsCubase15() (name Cubase15.exe AND Full since the R11-N11 B1 fix), so checks b/c run on the inert set WITHOUT logEvent's
     subtree, and logEvent's own reach is reported;
  d. 16 only: nothing of identity_service (except the read-only running/ownedBy), host16_read_chain, the log sinks or
     the full 15 bridge is in the inert set.
Named exemptions (each with its reason, reported on every run): CRT_INTERNAL (forbidden imports called by the
statically linked CRT's own internals: lazy API binding, exit and console-error paths) and POINTER_ONLY (an edge that
only stores a function's address in a dynamic initializer; the stored function is called only by the full 15 bridge).
Reported on every run: sizes, the imports the inert set calls, the largest frame and the deepest frame-weighted chain.

R15-I (the gate improvements of the R11-V10 review), each a violation when broken:
  G1  file / console writes (WriteFile, WriteConsole*, FlushFileBuffers, SetFilePointer*, ...) are called from the
      inert set only by the statically linked CRT's own objects (classified by the map's object column, not by name);
      and in the pre-decision call graph (below) no function of this project calls a CRT stdio / lowio write entry
      point (fwrite, fputs, fprintf, _write, fflush, ...).
  G2  Service::initialize, walked instruction by instruction from its entry, calls nothing but logEvent before the
      decision call (16: bridgeHostResolution, whose answer answers16() inspects; 15: supportedHostBinary) and makes
      no indirect call / jump before it. The PRE-DECISION CALL GRAPH = call / tail / funclet / constant-pointer edges
      from every root except initialize / terminate, plus what initialize calls before the decision, plus the
      not-answer branch (bridge16Inert / bridge15Inert). In it, every function of this project that takes or returns
      a host object (BridgeUnknown) and every own indirect call site is named in HOST_OBJECT_ALLOWED /
      INDIRECT_ALLOWED with its reason AND the only callers it may have there (checked). 16: the log-sink pointers
      behind the two allowed indirect log calls are written by bridge16InstallSinks only (whole DLL, checked).
  G3  waits (Sleep, SleepEx, WaitFor*, SleepConditionVariable*, ...) are called from the inert set only by the CRT's
      own objects or by bridgeHostResolutionSlow, whose Sleep arguments are proven bounded (immediates or a read-only
      table indexed by a loop bounded by one compare: at most 3 waits of <= 400 ms). Global writes: every writable
      global that a function of this project in the pre-decision call graph (dynamic initializers excluded: load-time
      construction of this DLL's own globals) stores to or takes the address of is named in GLOBAL_WRITES_ALLOWED.
  15: the frozen 15 logEvent subtree is excluded from G1 / G2b / G3 exactly as from checks b / c.
"""
import json
import re
import struct
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import check_frames16 as cf   # noqa: E402

VARIANTS = {
    16: {'boundary': ('?bridge16Serve@@', '?stop@identity_service@@')},
    15: {'boundary': ('?startBridge@@', '?stopBridge@@')},
}
ALLOWED_INTO_BOUNDARY = ('?initialize@Service@@', '?terminate@Service@@')
VTABLES = ('??_7Service@@6B@', '??_7ProbeFactory@@6B@')
EXPORT_ROOTS = ('InitDll', 'ExitDll', 'GetPluginFactory', 'DllMain')
CRT_TABLES = (('__xi_a', '__xi_z'), ('__xc_a', '__xc_z'), ('__xp_a', '__xp_z'), ('__xt_a', '__xt_z'), ('__xl_a', '__xl_z'))
FORBIDDEN_IMPORTS = (
    'SetTimer', 'SetCoalescableTimer', 'CreateTimerQueueTimer', 'timeSetEvent', 'CreateWaitableTimer',
    'CreateThread', 'CreateRemoteThread', 'QueueUserWorkItem', 'CreateThreadpool', 'TrySubmitThreadpoolCallback',
    'CreateEventW', 'CreateEventA', 'CreateEventExW', 'CreateMutexW', 'CreateMutexA', 'CreateSemaphoreW',
    'CreateFileMappingW', 'CreateFileMappingA', 'OpenFileMappingW', 'MapViewOfFile',
    'RegisterClassExW', 'RegisterClassW', 'RegisterClassExA', 'CreateWindowExW', 'CreateWindowExA', 'SetWindowsHookExW',
    'PostMessageW', 'PostThreadMessageW', 'SendMessageW',
    'CreateDirectoryW', 'CreateDirectoryA', 'RemoveDirectoryW', 'MoveFileExW', 'MoveFileW', 'ReplaceFileW', 'CopyFileW',
    'DeleteFileW', 'DeleteFileA', 'SetFileAttributesW', 'SetEndOfFile',
    'GetModuleHandleExW', 'GetModuleHandleExA', 'LoadLibraryW', 'LoadLibraryA', 'LoadLibraryExW', 'LoadLibraryExA',
    'VirtualProtect', 'VirtualAlloc', 'WriteProcessMemory', 'OpenProcess', 'CreateProcessW', 'ShellExecuteW',
    'RegSetValueExW', 'RegCreateKeyExW', 'midiOutOpen', 'midiInOpen',
)
CRT_FILE_OPEN = re.compile(r'^(_w?fsopen|_w?fopen(_s)?|fopen(_s)?|_w?sopen(_s|_nolock|_dispatch)?|_w?open|_wfreopen(_s)?|freopen(_s)?|tmpfile(_s)?|_tempnam|_wtempnam)$')
CREATEFILE_CALLERS = ('?bridgeMeasureFile@@',)
FORBIDDEN_16 = ('@host16_read_chain@@', '?bridge16InstallSinks@@', '?bridgeServeLine16@@', '?bridgeServeFlush16@@',
                '?bridgeProfileLogHandled@@', '?bridgeLegacyLine16@@', '?bridgeUseProfileLog@@', '?startBridge@@',
                '?stopBridge@@', '?bridgeTick@@')
IDENTITY_READONLY = ('?running@identity_service@@', '?ownedBy@identity_service@@')
# The statically linked CRT's own internals (Microsoft UCRT / VCRuntime, not this project's code). A forbidden import
# CALLED BY one of these is allowed and reported; the same import called by any other function fails the gate.
CRT_INTERNAL = {
    '?try_get_function_slow@@': 'UCRT binds a newer kernel32 export on first use (e.g. LCMapStringEx for _wcsicmp): '
                                'LoadLibraryExW of a system api-set DLL already in the process; no file, no thread',
    '?try_cor_exit_process@@': 'UCRT process-exit path (abort / _exit) only: asks whether mscoree.dll is loaded',
    '__dcrt_lowio_ensure_console_output_initialized': 'UCRT console output (CONOUT$), reached only from CRT abort / '
                                                      'error reporting and stdio flushing of a console stream',
    '__dcrt_write_console': 'UCRT console output, as above',
}
# Edges that only STORE a function's address (no call): a dynamic initializer that installs a hook pointer. The edge
# from the initializer to the stored function is not traversed; the stored pointer's callers are indirect calls of
# the full 15 bridge. Each entry names who calls the pointer. Reported on every run.
POINTER_ONLY = {
    ('??__EcensusHookInstalled@plugin_file_drop_native@@', '?pluginOwnedForCensus@plugin_file_drop_native@@'):
        'plugin-file-drop-operation.inc: `static const bool censusHookInstalled = (hostControlPluginOwnedHook = '
        '&pluginOwnedForCensus, true);` -- the pointer is called only by the host-dialog census (inspect_host_dialogs), '
        'a mailbox operation of the full 15 bridge (behind startBridge); the same initializer runs in f97a in every host',
}


# ---- R15-I (R11-V10 review, gate improvements G1..G3) -------------------------------------------------------------
# Which statically linked library an object of the map belongs to ('<lib>:<obj>' in the map's last column). Only these
# count as "the CRT's own use"; template instantiations of std compiled into this project's object are OWN code.
CRT_LIBS = ('libucrt', 'libvcruntime', 'LIBCMT', 'libcmt', 'libcpmt', 'msvcrt', 'ucrt', 'vcruntime', 'libconcrt')
# G1: file / console writes. Called from the inert set only by the CRT's own internals (by map object, not by name).
WRITE_IMPORTS = ('WriteFile', 'WriteFileEx', 'WriteFileGather', 'WriteConsoleW', 'WriteConsoleA', 'FlushFileBuffers',
                 'SetFilePointer', 'SetFilePointerEx', 'SetFileInformationByHandle', 'SetFileTime', 'NtWriteFile',
                 'DeviceIoControl', 'WritePrivateProfileStringW', 'WritePrivateProfileStringA')
# G1: this project's code must not call a CRT stdio / lowio write entry point from the inert set at all.
CRT_WRITE_ENTRY = re.compile(r'^(fwrite|_fwrite_nolock|fputs|fputws|fputc|fputwc|putc|putwc|_fputc_nolock|puts|_putws|'
                             r'fprintf(_s)?|fwprintf(_s)?|vfprintf(_s)?|vfwprintf(_s)?|printf(_s)?|wprintf(_s)?|'
                             r'__stdio_common_vf\w*|_write|_write_nolock|fflush|_fflush_nolock|_flushall|_commit)$')
# G3: waits. Called from the inert set only by the CRT's own internals, or by the named bounded functions below.
SLEEP_IMPORTS = ('Sleep', 'SleepEx', 'WaitForSingleObject', 'WaitForSingleObjectEx', 'WaitForMultipleObjects',
                 'WaitForMultipleObjectsEx', 'SleepConditionVariableSRW', 'SleepConditionVariableCS', 'SwitchToThread',
                 'MsgWaitForMultipleObjects', 'MsgWaitForMultipleObjectsEx', 'SignalObjectAndWait', 'WaitOnAddress')
SLEEP_ALLOWED = {
    ('?bridgeHostResolutionSlow@@', 'Sleep'):
        'R11-N11 (Neon B2): the host-resolution retry, bounded: at most 3 waits with immediate 25 / 100 / 400 ms '
        '(checked below: every Sleep in it takes an immediate <= SLEEP_MAX_MS), only when the first answer was "not yet"',
}
SLEEP_MAX_MS = 400
SLEEP_MAX_CALLS = 3
# G2: the answer / not-answer decision in Service::initialize. Before it (on every path from the entry), the only
# direct calls allowed are these, and there is no indirect call or jump (the host's context is not touched).
DECISION = {16: ('?bridgeHostResolution@@',), 15: ('?supportedHostBinary@@',)}
PRE_DECISION_CALLS = ('?logEvent@@',)
INERT_BRANCH = {16: ('?bridge16Inert@@',), 15: ('?bridge15Inert@@',)}
# Callers in the pre-decision call graph that may reach an allowed function (checked: every caller there matches).
_UNWIND = ('?dtor$', '??1', '??_G', '?_Tidy@', '??$_Destroy_range@', '?_Decref@', '??$_Destroy_in_place@', '??$destroy@')
# G2: functions of this project that take or return a host object, or are members of BridgeUnknown, and are in
# the pre-decision call graph. Each: (why it cannot reach the host there, the only callers it may have there).
HOST_OBJECT_ALLOWED = {
    '?release@BridgeUnknown@@': (
        'the non-virtual front of every release (bridge-host-ref-gate.hpp). Before the decision its only caller is '
        'ProbeFactory::createInstance releasing the Service it has just created with new (this DLL\'s own object, '
        'vtable ??_7Service): no host object exists in the DLL before initialize. Second caller (R15-I, seen once members '
        'of BridgeUnknown were counted): the deleter of unique_ptr<BridgeUnknown, p0_track_rename::Release>, reached only '
        'as the unwind destructor of a still-null member of a global under construction (its own entry below): null, '
        'the deleter does not run',
        ('?createInstance@ProbeFactory@@', '??1?$unique_ptr@UBridgeUnknown@@URelease@p0_track_rename@@')),
    '?bridgeHostReleaseGuarded@@': ('the guarded slot-2 call behind BridgeUnknown::release (above)', ('?release@BridgeUnknown@@',)),
    '?filt$0@?0??bridgeHostReleaseGuarded@@': ('the SEH filter of bridgeHostReleaseGuarded (no call into the host)',
                                               ('?bridgeHostReleaseGuarded@@',)),
    '??$uninitialized_fill@PEAV?$_List_unchecked_iterator@V?$_List_val@U?$_List_simple_types@U?$pair@QEAUBridgeUnknown@@': (
        'std::unordered_map<BridgeUnknown*, ...> bucket set-up in the dynamic initializer of an empty global map: '
        'pointer keys, no call through them', ('??__E',)),
    '??1?$_Hash_vec@V?$allocator@V?$_List_unchecked_iterator@V?$_List_val@U?$_List_simple_types@U?$pair@QEAUBridgeUnknown@@': (
        'its unwind destructor (exception during that initializer): frees memory only', _UNWIND),
    '??1?$list@U?$pair@QEAUBridgeUnknown@@': ('its unwind destructor, as above: frees list nodes only', _UNWIND),
    '??1?$shared_ptr@UBridgeUnknown@@': (
        'unwind destructor of a member of a global receipt under construction (exception in its dynamic initializer): '
        'the member is still null there, nothing is released', _UNWIND),
    '??1?$unique_ptr@UBridgeUnknown@@': ('unwind destructor of a still-null member, as above', _UNWIND),
}
# G2: own-code indirect calls in the pre-decision call graph: name pattern -> (why, the only callers it may have there).
_SHARED_CB = ('std::shared_ptr control-block virtual calls (_Destroy / _Delete_this, `call [rax]` / `[rax+8]`) in '
              'destructors reached only as exception-unwind funclets of this DLL\'s dynamic initializers: the members '
              'are null / empty while their global is being constructed; the control blocks would be this DLL\'s own')
INDIRECT_ALLOWED = {
    '??$_Destroy_range@': (_SHARED_CB, _UNWIND),
    '??1?$shared_ptr@': (_SHARED_CB, _UNWIND),
    '??1Audio@audio_event_geometry@@': (_SHARED_CB, _UNWIND),
    '??1EpiFrame@@': (_SHARED_CB, _UNWIND),
    '?bridgeHostReleaseGuarded@@': ('the slot-2 call of BridgeUnknown::release on the DLL\'s own Service (see '
                                    'HOST_OBJECT_ALLOWED)', ('?release@BridgeUnknown@@',)),
    '?bridgeRouteLine16@@': ('16: calls the installed line sink bridgeLineSink16 when set; the sink globals are written '
                             'only by bridge16InstallSinks (checked: SINK_GLOBALS), reached only from bridge16Serve',
                             ('?logEvent@@', '?bridgeLog16@@', '?bridgeFlushPendingLog@@')),
    '?bridgeFlushPendingLog@@': ('16: calls the installed flush sink bridgeFlushSink16 when set (as above)',
                                 ('ExitDll', '?bridge15Inert@@', '?logEvent@@')),
}
# 16: the log-sink pointers the two indirect calls above go through; anywhere in the DLL, only these write them.
SINK_GLOBALS = {16: {'?bridgeLineSink16@@': ('?bridge16InstallSinks@@',), '?bridgeFlushSink16@@': ('?bridge16InstallSinks@@',)},
                15: {}}
# 15: logEvent is the frozen 15 log function (checks b/c run without its subtree, see c. above); G1 and G3 do the same.
LOG_15 = ('?logEvent@@',)
# G3: own-code global writes (direct RIP-relative stores to a writable section, or the address of a writable global
# taken: it may be written through) in functions the pre-decision set / not-answer branch CALLS. Dynamic initializers
# (CRT initializer tables) are load-time static construction of this DLL's own globals, identical in every process:
# they are not in this census (their imports are under checks b/c and G1/G3 like everything else).
_RES = 'the host-resolution of the decision itself (memory only: the resolved profile, its publication and retry counters, its lock)'
GLOBAL_WRITES_ALLOWED = {
    '?active@?1??activeSlot@host_profile@@': _RES,
    '?bridgeResolutionAttempts@@': _RES,
    '?bridgeResolutionPublished@@': _RES,
    '?bridgeResolutionLock@@': _RES,
    '?path@?1??bridgeMeasureHost@@': 'the host exe path buffer of the resolution (GetModuleFileNameW, memory only)',
    '?buffer@?1??bridgeMeasureFile@@': 'the read buffer of the host exe digest (read-only open of the exe, memory only)',
    '?module@@': 'DllMain records this DLL\'s own HMODULE',
    '?bridgeHeld@@': '16: the held log lines (memory only, at most 32), the one thing a line does before the decision',
    '?bridgeHeldCount@@': '16: count of held lines (memory only; bridge16Inert clears it)',
    '?bridgeHeldDropped@@': '16: count of lines beyond 32 (memory only; bridge16Inert clears it)',
    '?bridgeLogLock@@': 'the SRW lock of the log state (memory only)',
    # R15-I: the 15 "is this Cubase15.exe" cache (bridgeCubase15Known / bridgeExeLock / bridgeDetectCubase15::exe) is
    # written only inside the frozen 15 logEvent subtree, which G3 excludes (LOG_15): no allowance needed, none kept
    # (every key here must be used by the 15 or the 16 file: v10_gates.allowances_used, checked by the R15 tests)
}
CALL_KINDS = ('call', 'tail', 'eh_funclet', 'via_data')


def map_objects(mapfile):
    obj = {}
    for line in Path(mapfile).read_text(encoding='utf-8', errors='replace').splitlines():
        m = re.match(r'\s*[0-9a-fA-F]{4}:[0-9a-fA-F]{8}\s+(\S+)\s+[0-9a-fA-F]{16}\s+f?\s*i?\s+(\S+)\s*$', line)
        if m:
            obj.setdefault(m.group(1), m.group(2))
    return obj


def is_crt(objname):
    return ':' in objname and objname.split(':', 1)[0] in CRT_LIBS


def starts(name, prefixes):
    return any(name.startswith(p) if p.startswith('?') else (p in name) for p in prefixes)


def crt_table_entries(g, lo, hi):
    a, b = g.byname.get(lo), g.byname.get(hi)
    if a is None or b is None or b <= a:
        return []
    out = []
    for r in range(a, b, 8):
        v = g.im.u64(r)
        if v and v - g.im.base in g.fstarts:
            out.append(v - g.im.base)
    return out


def entry_point(g):
    data = g.im.img
    pe = struct.unpack_from('<I', data, 0x3c)[0]
    return struct.unpack_from('<I', data, pe + 24 + 16)[0]


def imp_name(s):
    return s.split('!', 1)[1] if '!' in s else s


def _calls_of(g, f):
    """Every instruction of f, in address order (all its .pdata chunks)."""
    out = []
    for (b, e) in sorted(g.chunks.get(f, [])):
        out.extend(g.md.disasm(bytes(g.im.img[b:e]), g.im.base + b))
    return out


def decision_first(g, variant, init):
    """G2a: walk Service::initialize's control flow from its entry; stop each path at the decision call. Returns
    (direct callees before the decision, indirect sites before the decision, decision reached on some path)."""
    x86 = g.x86
    ins = _calls_of(g, init)
    at = {i.address: k for k, i in enumerate(ins)}
    callees, indirect, decided, seen = set(), [], False, set()
    todo = [ins[0].address] if ins else []
    while todo:
        a = todo.pop()
        if a in seen or a not in at:
            continue
        seen.add(a)
        i = ins[at[a]]
        nxt = i.address + i.size
        op = i.operands[0] if i.operands else None
        imm = op.imm if op is not None and op.type == x86.X86_OP_IMM else None
        if i.mnemonic == 'call':
            if imm is None:
                indirect.append(f'0x{i.address - g.im.base:x} call {i.op_str}')
                todo.append(nxt)
                continue
            t = imm - g.im.base
            f = g.fn_containing(t)
            n = g.nm(f if f is not None else t)
            if starts(n, DECISION[variant]):
                callees.add(n); decided = True
                continue   # the decision: what follows is the answer / not-answer
            callees.add(n)
            todo.append(nxt)
        elif i.mnemonic == 'jmp':
            if imm is None:
                indirect.append(f'0x{i.address - g.im.base:x} jmp {i.op_str}')
            elif imm in at:
                todo.append(imm)
            else:
                t = imm - g.im.base; f = g.fn_containing(t); callees.add(g.nm(f if f is not None else t))
        elif i.mnemonic.startswith('j'):
            if imm is not None:
                todo.append(imm)
            todo.append(nxt)
        elif i.mnemonic in ('ret', 'int3', 'ud2'):
            continue
        else:
            todo.append(nxt)
    return callees, indirect, decided


def reach_kinds(g, roots, stop, kinds):
    seen, todo = set(), list(roots)
    while todo:
        x = todo.pop()
        if x in seen or x in stop:
            continue
        seen.add(x); g.analyse(x)
        todo.extend(y for y in g.edges[x] if g.kinds[x].get(y) in kinds and y not in seen and y not in stop)
    return seen


def global_writes(g, fns, own):
    """G3: for each own function, the writable globals it stores to (RIP-relative) or takes the address of."""
    x86 = g.x86
    ks = sorted(g.names)
    import bisect

    def sym(t):
        s = g.names.get(t)
        if s is not None:
            return s
        j = bisect.bisect_right(ks, t) - 1
        return f'{g.names[ks[j]]}+0x{t - ks[j]:x}' if j >= 0 else f'rva 0x{t:x}'
    STORES = {'mov', 'add', 'sub', 'inc', 'dec', 'or', 'and', 'xor', 'xchg', 'cmpxchg', 'xadd', 'not', 'neg', 'btr',
              'bts', 'btc', 'movaps', 'movups', 'movdqa', 'movdqu', 'movq', 'movd', 'movsd', 'movss', 'movapd',
              'movupd', 'vmovaps', 'vmovups', 'vmovdqa', 'vmovdqu', 'vmovq', 'vmovd', 'vmovsd', 'vmovss', 'sete',
              'setne', 'shl', 'shr', 'sar', 'rol', 'ror', 'movntdq', 'movnti'}
    out = {}
    for f in fns:
        if not own(f):
            continue
        for i in _calls_of(g, f):
            ops = i.operands
            if len(ops) < 1:
                continue
            m = None
            if (i.mnemonic in STORES or i.mnemonic.startswith('set')) and ops[0].type == x86.X86_OP_MEM:
                m = ops[0].mem; how = 'store'
            elif i.mnemonic == 'lea' and len(ops) == 2 and ops[1].type == x86.X86_OP_MEM:
                m = ops[1].mem; how = 'address'
            if m is None or m.base != x86.X86_REG_RIP:
                continue
            t = i.address + i.size + m.disp - g.im.base
            name, chars = g.im.section_of(t)
            if not chars & 0x80000000:   # IMAGE_SCN_MEM_WRITE: .data / .bss / ... only
                continue
            s = sym(t)
            out.setdefault(s.split('+0x')[0], {}).setdefault(g.nm(f), set()).add(how)
    return out


def sleep_bounded(g, f):
    """G3: every call of Sleep in f takes an immediate argument <= SLEEP_MAX_MS (mov ecx, imm within 6 instructions
    before the call, no intervening write of ecx); at most SLEEP_MAX_CALLS such calls."""
    x86 = g.x86
    ins = _calls_of(g, f)
    sites, problems = [], []
    for k, i in enumerate(ins):
        if i.mnemonic != 'call' or not i.operands or i.operands[0].type != x86.X86_OP_MEM:
            continue
        m = i.operands[0].mem
        if m.base != x86.X86_REG_RIP:
            continue
        t = i.address + i.size + m.disp - g.im.base
        if imp_name(g.iat.get(t, '')) != 'Sleep':
            continue
        val, how = None, None
        for j in range(k - 1, max(-1, k - 7), -1):
            p = ins[j]
            if p.mnemonic in ('call', 'ret', 'jmp'):
                break
            if p.mnemonic == 'mov' and p.op_str.startswith('ecx, ') and p.operands[1].type == x86.X86_OP_IMM:
                val = [p.operands[1].imm]; how = 'immediate'; break
            if (p.mnemonic == 'mov' and p.op_str.startswith('ecx, dword ptr [') and p.operands[1].type == x86.X86_OP_MEM
                    and p.operands[1].mem.scale == 4):
                # a table of constants: mov ecx, [T + idx*4 + d] with T = lea T, [rip+X] in this function (read-only
                # data) and idx bounded by the loop's `cmp idx, n` / jl (idx counts 1..n-1 into the table)
                mm = p.operands[1].mem
                tab = None
                for q in ins:
                    if (q.mnemonic == 'lea' and q.operands[0].type == x86.X86_OP_REG and q.operands[0].reg == mm.base
                            and q.operands[1].type == x86.X86_OP_MEM and q.operands[1].mem.base == x86.X86_REG_RIP):
                        tab = q.address + q.size + q.operands[1].mem.disp - g.im.base
                bound = [c.operands[1].imm for c in ins if c.mnemonic == 'cmp' and len(c.operands) == 2
                         and c.operands[1].type == x86.X86_OP_IMM and c.operands[0].type == x86.X86_OP_REG
                         and c.op_str.split(',')[0] in ('ebx', 'edi', 'esi', 'ebp', 'r12d', 'r13d', 'r14d', 'r15d')]
                if tab is not None and not g.im.section_of(tab)[1] & 0x80000000 and len(bound) == 1:
                    val = [g.im.u32(tab + mm.disp + 4 * n) for n in range(1, bound[0])]
                    how = f'read-only table at rva 0x{tab:x}, index 1..{bound[0] - 1}'
                break
            if p.op_str.startswith(('ecx,', 'rcx,', 'cx,', 'cl,')):
                break
        sites.append({'rva': f'0x{i.address - g.im.base:x}', 'ms': val, 'how': how})
        if not val or any(v > SLEEP_MAX_MS or v == 0 for v in val) or len(val) > SLEEP_MAX_CALLS:
            problems.append(f'Sleep at 0x{i.address - g.im.base:x} in {g.nm(f)}: argument(s) {val} not bounded by '
                            f'{SLEEP_MAX_CALLS} waits of <= {SLEEP_MAX_MS} ms')
        sites[-1]['waits'] = len(val or [])
    if sum(s['waits'] for s in sites) > SLEEP_MAX_CALLS:
        problems.append(f'{g.nm(f)} can wait {sum(s["waits"] for s in sites)} times (> {SLEEP_MAX_CALLS})')
    return sites, problems


def strengthened(g, variant, roots, root_names, boundary, strict, mapfile):
    """R15-I: G1 (writes), G2 (decision first), G3 (waits, global writes). Returns (report, violations)."""
    viol, rep = [], {}
    obj = map_objects(mapfile)
    crt = lambda r: is_crt(obj.get(g.nm(r), ''))
    own = lambda r: obj.get(g.nm(r), '').startswith('multi_bridge')
    # ---- G1: file / console writes only by the CRT's own internals; no own call of a CRT write entry point
    w_crt, w_bad = {}, {}
    for f in strict:
        for i in g.importcalls.get(f, ()):
            n = imp_name(i)
            if n in WRITE_IMPORTS:
                (w_crt if crt(f) else w_bad).setdefault(n, set()).add(g.nm(f))
    for n, who in sorted(w_bad.items()):
        viol.append(f'G1: {n} called from the inert set by non-CRT code: ' + ', '.join(sorted(who))[:600])
    rep['g1_write_imports_by_crt'] = {k: sorted(v)[:12] for k, v in sorted(w_crt.items())}
    rep['g1_write_imports_by_own_code'] = {k: sorted(v) for k, v in sorted(w_bad.items())}
    # ---- G2a: the decision comes first in Service::initialize
    inits = [r for r, n in g.names.items() if n.startswith('?initialize@Service@@') and r in g.fstarts]
    terms = [r for r, n in g.names.items() if n.startswith('?terminate@Service@@') and r in g.fstarts]
    # a missing premise is a VIOLATION (exit 1), not an error: the checks a..d above still report what they found (R15-I:
    # the f97a file, which predates the two-file structure, must still show its SetTimer / CreateDirectoryW violations)
    if len(inits) != 1:
        viol.append(f'G2: Service::initialize: {len(inits)} functions in the map (G1..G3 not evaluated)')
        return rep, viol
    callees, ind, decided = decision_first(g, variant, inits[0])
    bad_pre = sorted(n for n in callees if not starts(n, PRE_DECISION_CALLS + DECISION[variant]))
    if not decided:
        viol.append(f'G2: Service::initialize never calls the decision ({", ".join(DECISION[variant])})')
    if bad_pre:
        viol.append('G2: Service::initialize calls before the answer/not-answer decision: ' + ', '.join(bad_pre))
    if ind:
        viol.append('G2: indirect call/jump in Service::initialize before the decision: ' + ', '.join(ind))
    rep['g2_initialize_before_decision'] = {'direct_calls': sorted(callees), 'indirect': ind, 'decision_reached': decided}
    # ---- G2b: the pre-decision set (every other root + what initialize calls before the decision) and the
    #      not-answer branch: no host-object function, no unexplained own indirect call
    byn = {}
    for r, n in g.names.items():
        if r in g.fstarts:
            byn.setdefault(n, r)
    pre_roots = {r for r in roots if r not in inits and r not in terms}
    pre_roots |= {byn[n] for n in callees if n in byn}
    branch = [r for r, n in g.names.items() if r in g.fstarts and starts(n, INERT_BRANCH[variant])]
    if not branch:
        viol.append(f'G2: not-answer branch {INERT_BRANCH[variant]} not found (the pre-decision checks are not evaluated)')
        return rep, viol
    pre_roots |= set(branch)
    stop = set(boundary) | set(inits) | set(terms)
    log15 = set()
    if variant == 15:
        log15 = {r for r, n in g.names.items() if r in g.fstarts and starts(n, LOG_15)}
        pre_roots -= log15
        stop |= log15
    rep['excluded_15_frozen_log'] = sorted(g.nm(r) for r in log15)
    # The CALL graph of the pre-decision set (call / tail / funclet / call-through-a-constant-pointer edges). The
    # address-taken and table edges of the inert set (checks a..d) over-approximate what can run; here a function
    # reached only by its address is accounted for at the INDIRECT call site that would call it, and every own indirect
    # call site in this set must be explained (INDIRECT_ALLOWED).
    pre = reach_kinds(g, sorted(pre_roots), stop, CALL_KINDS)
    own_writes = sorted({f'{g.nm(f)} -> {g.nm(t)}' for f in pre if not crt(f)
                         for t in g.edges.get(f, ()) if CRT_WRITE_ENTRY.match(g.nm(t)) and g.kinds[f].get(t) in CALL_KINDS})
    if own_writes:
        viol.append('G1: this project\'s code calls a CRT write entry point before the decision / on the not-answer '
                    'branch: ' + ', '.join(own_writes)[:800])
    rep['g1_own_calls_of_crt_write_entries'] = own_writes
    callers = {}
    for f in pre:
        for t in g.edges.get(f, ()):
            if t in pre and g.kinds[f].get(t) in CALL_KINDS:
                callers.setdefault(t, set()).add(g.nm(f))

    def explained(name, table, what):
        keys = [k for k in table if starts(name, (k,))]
        if not keys:
            return f'{what}: {name}'
        allowed = table[keys[0]][1]
        r = byn.get(name)
        wrong = sorted(c for c in callers.get(r, ()) if not starts(c, allowed))
        return f'{what}: {name} has caller(s) outside {allowed}: {", ".join(wrong)}' if wrong else None
    # a host object in the signature (UBridgeUnknown@@) OR a member function of BridgeUnknown (@BridgeUnknown@@: e.g.
    # ?release@BridgeUnknown@@QEAAKXZ, whose this-pointer is the object; found by the R15-I negative run that removed its
    # allowance and saw no violation)
    host_fns = sorted(g.nm(f) for f in pre if own(f) and ('UBridgeUnknown@@' in g.nm(f) or '@BridgeUnknown@@' in g.nm(f)))
    for n in host_fns:
        p = explained(n, HOST_OBJECT_ALLOWED, 'G2: function taking / returning a host object before the decision')
        if p:
            viol.append(p[:800])
    own_ind = {g.nm(f): g.indirect[f] for f in pre if own(f) and g.indirect.get(f)}
    for n in sorted(own_ind):
        p = explained(n, INDIRECT_ALLOWED, 'G2: unexplained indirect call in this project\'s code before the decision')
        if p:
            viol.append(p[:800])
    # 16: the sink pointers behind the allowed indirect calls are written only by bridge16InstallSinks (whole DLL)
    sink_writers = {}
    if SINK_GLOBALS[variant]:
        every = [f for f in g.fstarts if own(f)]
        for f in every:
            g.analyse(f)
        allw = global_writes(g, every, own)
        for sname, ok in SINK_GLOBALS[variant].items():
            ws = {fn: sorted(h) for t, v in allw.items() if t.startswith(sname) for fn, h in v.items()}
            sink_writers[sname] = ws
            if not ws:
                viol.append(f'G2: sink global {sname} not found / never written (the check cannot see it)')
            bad = sorted(fn for fn in ws if not starts(fn, ok))   # a store, or its address taken (may be written)
            if bad:
                viol.append(f'G2: sink global {sname} written outside {ok}: {", ".join(bad)}')
    rep['g2_sink_writers'] = sink_writers
    rep['g2_pre_decision'] = {'roots': len(pre_roots), 'reachable': len(pre), 'own': sum(1 for f in pre if own(f)),
                              'host_object_functions': host_fns, 'own_indirect_calls': {k: v[:4] for k, v in sorted(own_ind.items())},
                              'crt_indirect_functions': sorted(g.nm(f) for f in pre if crt(f) and g.indirect.get(f))}
    # ---- G3: waits
    s_ok, s_bad, bounded = {}, {}, {}
    for f in strict:
        for i in g.importcalls.get(f, ()):
            n = imp_name(i)
            if n not in SLEEP_IMPORTS:
                continue
            if crt(f):
                s_ok.setdefault(n, set()).add(g.nm(f))
            elif any(starts(g.nm(f), (p,)) and n == imp for (p, imp) in SLEEP_ALLOWED):
                s_ok.setdefault(n, set()).add(g.nm(f))
                sites, probs = sleep_bounded(g, f)
                bounded[g.nm(f)] = sites; viol.extend('G3: ' + p for p in probs)
            else:
                s_bad.setdefault(n, set()).add(g.nm(f))
    for n, who in sorted(s_bad.items()):
        viol.append(f'G3: wait import {n} called from the inert set by: ' + ', '.join(sorted(who))[:600])
    rep['g3_waits_allowed'] = {k: sorted(v) for k, v in sorted(s_ok.items())}
    rep['g3_sleep_sites'] = bounded
    rep['g3_sleep_reasons'] = {f'{a} {b}': w for (a, b), w in SLEEP_ALLOWED.items()}
    # ---- G3: global writes of the pre-decision set / not-answer branch (call edges; dynamic initializers excluded)
    init_tables = {r for r in roots if '..' in root_names.get(r, '')}
    called = reach_kinds(g, sorted(pre_roots - init_tables), stop | init_tables, CALL_KINDS)
    writes = global_writes(g, called, own)
    bad_w = sorted(t for t in writes if not starts(t, tuple(GLOBAL_WRITES_ALLOWED)))
    if bad_w:
        viol.append('G3: global(s) written on the inert path outside GLOBAL_WRITES_ALLOWED: '
                    + '; '.join(f'{t} <- {sorted(writes[t])}' for t in bad_w)[:1600])
    rep['g3_global_writes'] = {t: {fn: sorted(h) for fn, h in sorted(v.items())} for t, v in sorted(writes.items())}
    rep['g3_global_writes_reasons'] = GLOBAL_WRITES_ALLOWED
    rep['g3_called_set'] = {'functions': len(called), 'own': sum(1 for f in called if own(f)),
                            'dynamic_initializers_excluded': len(init_tables)}
    rep['g2_reasons'] = {'host_object': HOST_OBJECT_ALLOWED, 'indirect': INDIRECT_ALLOWED}
    # R15-I: which allowances this variant actually uses (an allowance no variant uses is dead weight: the R15 tests
    # require every key to be used by the 15 or the 16 file)
    rep['allowances_used'] = {
        'host_object': sorted(k for k in HOST_OBJECT_ALLOWED if any(starts(n, (k,)) for n in host_fns)),
        'indirect': sorted(k for k in INDIRECT_ALLOWED if any(starts(n, (k,)) for n in own_ind)),
        'global_writes': sorted(k for k in GLOBAL_WRITES_ALLOWED if any(starts(t, (k,)) for t in writes)),
        'sleep': sorted(f'{a} {b}' for (a, b) in SLEEP_ALLOWED if any(starts(n, (a,)) for n in bounded)),
    }
    return rep, viol


def run(variant, dll, mapfile):
    g = cf.Graph(dll, mapfile)
    spec = VARIANTS[variant]
    exports = g.im.exports()
    roots = set()
    root_names = {}
    for e in EXPORT_ROOTS:
        rs = [r for r, n in g.names.items() if n == e and r in g.fstarts] or ([exports[e]] if e in exports else [])
        if e != 'DllMain' and not rs:
            raise LookupError(f'export root {e} not found')
        for r in rs:
            roots.add(r); root_names[r] = e
    ep = entry_point(g)
    if ep:
        f = g.fn_containing(ep)
        roots.add(f if f is not None else ep); root_names[f if f is not None else ep] = 'PE entry point'
    for v in VTABLES:
        ents = g.vtable_entries(v)
        if not ents:
            raise LookupError(f'vtable {v} not found')
        for r in ents:
            roots.add(r); root_names[r] = v
    crt = []
    for lo, hi in CRT_TABLES:
        for r in crt_table_entries(g, lo, hi):
            roots.add(r); root_names[r] = f'{lo}..{hi}'; crt.append(g.nm(r))
    boundary = {r for r, n in g.names.items() if r in g.fstarts and starts(n, spec['boundary'])}
    missing = [p for p in spec['boundary'] if not any(g.nm(r).startswith(p) for r in boundary)]
    if missing:
        raise LookupError('boundary function(s) not found in the map: ' + ', '.join(missing))
    cut = []
    for (src, dst), why in POINTER_ONLY.items():
        for s in [r for r, n in g.names.items() if n.startswith(src) and r in g.fstarts]:
            g.analyse(s)
            for d in [x for x in g.edges[s] if g.nm(x).startswith(dst)]:
                if g.kinds[s].get(d) != 'address_taken':
                    raise LookupError(f'POINTER_ONLY edge {src} -> {dst} is a {g.kinds[s].get(d)}, not an address store')
                g.edges[s].discard(d); cut.append(f'{g.nm(s)} -> {g.nm(d)}')
    inert = g.reach(sorted(roots), boundary)
    viol = []
    # a. who enters the boundary
    into = sorted({g.nm(f) for f in inert if g.edges[f] & boundary})
    bad_into = [n for n in into if not starts(n, ALLOWED_INTO_BOUNDARY)]
    if bad_into:
        viol.append('boundary entered from outside Service::initialize / Service::terminate: ' + ', '.join(bad_into))
    if not into:
        viol.append('no edge into the boundary at all (the file could never serve its own host)')
    # 15: logEvent (frozen, legacy-log write guarded by bridgeIsCubase15) is reported, its subtree excluded from b/c
    log_rvas = {r for r in inert if g.nm(r).startswith('?logEvent@@')}
    if variant == 15:
        strict = g.reach(sorted(roots), boundary | log_rvas)
        log_only = sorted({g.nm(x) for x in inert - strict})
    else:
        strict, log_only = inert, []
    # b. forbidden imports
    calls = {}
    for f in strict:
        for i in g.importcalls.get(f, ()):
            calls.setdefault(imp_name(i), set()).add(g.nm(f))
    crt_allowed = {}
    for name in FORBIDDEN_IMPORTS + ('CreateFileW',):
        for caller in sorted(calls.get(name, ())):
            if starts(caller, tuple(CRT_INTERNAL)):
                crt_allowed.setdefault(name, []).append(caller)
                calls[name].discard(caller)
        if name in calls and not calls[name]:
            del calls[name]
    for name in FORBIDDEN_IMPORTS:
        if name in calls:
            viol.append(f'forbidden import {name} called from the inert set by: ' + ', '.join(sorted(calls[name]))[:600])
    # c. file opens
    opens = sorted(g.nm(f) for f in strict if CRT_FILE_OPEN.match(g.nm(f)))
    if opens:
        viol.append('CRT file-open function(s) reachable on the inert path: ' + ', '.join(opens))
    cfw = sorted(n for n in calls.get('CreateFileW', ()) if not starts(n, CREATEFILE_CALLERS))
    if cfw:
        viol.append('CreateFileW called on the inert path outside bridgeMeasureFile: ' + ', '.join(cfw))
    if 'CreateFileA' in calls:
        viol.append('CreateFileA called on the inert path: ' + ', '.join(sorted(calls['CreateFileA'])))
    # d. 16: nothing of the serving machinery
    if variant == 16:
        bad = sorted(g.nm(r) for r in inert if (starts(g.nm(r), FORBIDDEN_16) or '@identity_service@@' in g.nm(r))
                     and not starts(g.nm(r), IDENTITY_READONLY))
        if bad:
            viol.append('serving machinery reachable on the inert path: ' + ', '.join(bad)[:800])
    # R15-I: G1..G3 (R11-V10 review)
    v10, v10_viol = strengthened(g, variant, roots, root_names, boundary, strict, mapfile)
    viol.extend(v10_viol)
    largest = max(strict, key=g.frame_of) if strict else None
    depth, chain, cycles = g.deepest(sorted(roots), boundary | (log_rvas if variant == 15 else set()))
    return {
        'variant': variant, 'dll': str(dll), 'method': 'reachability (pdata frames + capstone call graph + map names)',
        'roots': len(roots), 'root_kinds': sorted(set(root_names.values())), 'crt_table_entries': crt,
        'boundary': sorted(g.nm(r) for r in boundary), 'boundary_entered_from': into,
        'inert_reachable': len(inert), 'strict_reachable': len(strict), 'log_event_subtree_only_15': log_only,
        'imports_called': {k: sorted(v)[:20] for k, v in sorted(calls.items())},
        'largest_frame': {'name': g.nm(largest), 'frame': g.frame_of(largest)} if largest is not None else None,
        'deepest_chain': {'total': depth, 'chain': chain[:60], 'cycles_cut': cycles[:20]},
        'crt_internal_import_calls_allowed': crt_allowed, 'crt_internal_reasons': CRT_INTERNAL,
        'pointer_only_edges_cut': cut, 'pointer_only_reasons': {f'{a} -> {b}': w for (a, b), w in POINTER_ONLY.items()},
        'indirect_calls_in_inert_set': {g.nm(f): v for f in strict if (v := g.indirect.get(f))},
        'v10_gates': v10,
        'violations': viol,
    }


def main(argv):
    if '--variant' not in argv:
        print('usage: check_inert_paths.py --variant 15|16 <dll> <map> [--json out.json]'); return 2
    variant = int(argv[argv.index('--variant') + 1])
    skip = {argv.index('--variant'), argv.index('--variant') + 1}
    out = None
    if '--json' in argv:
        out = argv[argv.index('--json') + 1]; skip |= {argv.index('--json'), argv.index('--json') + 1}
    pos = [a for k, a in enumerate(argv[1:], 1) if k not in skip]
    if variant not in VARIANTS or len(pos) != 2:
        print('usage: check_inert_paths.py --variant 15|16 <dll> <map> [--json out.json]'); return 2
    try:
        res = run(variant, pos[0], pos[1])
    except Exception as e:   # fails closed
        print(f'inert-path gate ERROR ({variant}): {type(e).__name__}: {e}'); return 2
    if out:
        Path(out).write_text(json.dumps(res, indent=1), encoding='utf-8')
    print(f'inert-path gate {variant}: roots {res["roots"]}, inert set {res["inert_reachable"]} functions '
          f'(strict {res["strict_reachable"]}), boundary {res["boundary"]} entered from {res["boundary_entered_from"]}')
    if res['largest_frame']:
        print(f'  largest frame {res["largest_frame"]["frame"]} B {cf.readable(res["largest_frame"]["name"])}; '
              f'deepest chain {res["deepest_chain"]["total"]} B')
    print('  imports called: ' + ', '.join(sorted(res['imports_called'])))
    if res['violations']:
        print('inert-path gate FAILED:')
        print('\n'.join('  ' + v for v in res['violations']))
        return 1
    print(f'inert-path gate ok ({variant})')
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv))
