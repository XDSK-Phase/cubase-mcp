// Minimal VST-MA Service lifecycle probe. No DSP, MIDI, UI, injection or writes to host objects.
#include "bridge-trivial-bytes.hpp"   // build 46a (R46)
#include <windows.h>
#include "compat-pins.hpp"
#include "compat16.hpp"
#include "desktop-mailbox.hpp"
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <atomic>
#include <intrin.h>
#include <math.h>
#include <float.h>
#include <io.h>
// R11-N11 (two files): CODEX_BRIDGE_VARIANT 15 = CodexMultiBridge.dll, the FROZEN Cubase 15 bridge (the default, so
// every existing build command still builds it); 16 = CodexMultiBridge16.dll, the Cubase 16 / identity bridge
// (multi_bridge16.cpp defines it). Each file serves only its own hosts and is inert (initialize OK, no file, no timer)
// everywhere else; exactly one of them answers in a Cubase process (bridge_answerer.hpp, handoff R11-N11).
#ifndef CODEX_BRIDGE_VARIANT
#define CODEX_BRIDGE_VARIANT 15
#endif
#if CODEX_BRIDGE_VARIANT!=15&&CODEX_BRIDGE_VARIANT!=16
#error CODEX_BRIDGE_VARIANT must be 15 or 16
#endif

using Result=int32_t; using UID=unsigned char[16];
constexpr Result OK=0, NO_INTERFACE=(Result)0x80004002, INVALID=(Result)0x80070057;
static const UID unknownID={0,0,0,0,0,0,0,0,0xc0,0,0,0,0,0,0,0x46};
static const UID baseID={0xdb,0x8d,0x88,0x22,0x6e,0x15,0xae,0x45,0x83,0x58,0xb3,0x48,0x08,0x19,0x06,0x25};
static const UID factory1={0x1c,0x81,0x4d,0x7a,0x11,0x52,0x1f,0x4a,0xae,0xd9,0xd2,0xee,0x0b,0x43,0xbf,0x9f};
#if CODEX_BRIDGE_VARIANT==16
static const UID classID={0xce,0xa3,0x56,0x2e,0x31,0xfd,0x11,0x4c,0xa4,0x89,0x09,0x17,0x8e,0xbb,0x10,0x4c};   // R11-N11: 2E56A3CEFD314C11A48909178EBB104C, CodexMultiBridge16.dll only
#define CODEX_BRIDGE_CLASS_NAME "Codex Cubase 16 Identity Bridge"
#else
static const UID classID={0x37,0x28,0x35,0x6f,0x19,0x7d,0x48,0x4a,0x91,0x12,0x6a,0x8c,0x23,0x81,0x04,0xb2};
#define CODEX_BRIDGE_CLASS_NAME "Codex Readonly Interface Probe"
#endif
static const UID brokerID={0x83,0x96,0xc8,0xee,0xdb,0x80,0x36,0x43,0x91,0x77,0x27,0x3e,0x13,0x8a,0x76,0x3b};
static HMODULE module;
static SRWLOCK bridgeLogLock=SRWLOCK_INIT;
static void bridgeLogString(FILE* f,const char* text){
    fputc('"',f);
    if(text)for(const unsigned char* p=reinterpret_cast<const unsigned char*>(text);*p;++p){
        if(*p=='"'||*p=='\\'){fputc('\\',f);fputc(*p,f);}
        else if(*p<32||*p>=127)fprintf(f,"\\u%04x",*p);
        else fputc(*p,f);
    }
    fputc('"',f);
}
#if CODEX_BRIDGE_VARIANT==15
// R11-N11 (15 file, FROZEN): this file serves Cubase15.exe 15.0.30.287 (Full) only; the 16 file owns every other host.
// logEvent's body below is unchanged (the R2pre body with one inserted line). In a process that is not Cubase15.exe it
// calls bridgeProfileLogHandled, which here drops the line: this file writes no line, holds none, and has no profile
// log, held-line replay or legacy fallback (R3-N4..R9-N10 machinery of the 16 path, now in the 16 file only).
// Neon B1 is fixed in this file too (R11-N11 follow-up): the legacy log is written only when the exe is NAMED
// Cubase15.exe AND the host resolves Full (15.0.30.287 by digest); a non-Full file named Cubase15.exe writes no line.
// Handoff R11-N11 section 7.
static bool bridgeProfileLogHandled(const char*,Result,const unsigned char*,void*){return true;}
// R4-N5 (review R3-V3 §1): the check must not grow logEvent's frame. R3-N4's version (a 64 KB local, not inlined)
// made every logEvent on 15 probe ~64 KB more stack. Now: the hot path is a forced-inline read of a cached value;
// the one-time detection is out of line and uses a static buffer under its own lock (lock order: bridgeLogLock ->
// bridgeExeLock; bridgeExeLock is never held while taking another lock), so its frame is a few dozen bytes.
static volatile long bridgeCubase15Known=-1;
static bool bridgeHostIsFull15();   // R11-N11 (Neon B1): defined after host_fingerprint.inc (bridgeHostResolution().full())
static SRWLOCK bridgeExeLock=SRWLOCK_INIT;
static __declspec(noinline) int bridgeDetectCubase15(){
    static wchar_t exe[32768];
    AcquireSRWLockExclusive(&bridgeExeLock);
    if(bridgeCubase15Known<0){
        exe[0]=0;GetModuleFileNameW(nullptr,exe,32768);exe[32767]=0;
        const wchar_t* name=wcsrchr(exe,L'\\');name=name?name+1:exe;
        // R11-N11 (Neon B1): the name alone no longer decides. A file named Cubase15.exe must also resolve Full (the
        // digest-pinned 15.0.30.287), else it is not "Cubase 15" for the legacy log. The name test comes first, so every
        // other host is decided without measuring here; on Cubase15.exe the one-time host measurement runs at the first
        // log line (InitDll) instead of at initialize -- the same work, once, earlier. Computed into a local and
        // published once, so the unlocked fast path never sees a provisional value. Lock order: bridgeLogLock ->
        // bridgeExeLock -> bridgeResolutionLock (the measurement takes no other lock and writes no log line).
        int cubase15=_wcsicmp(name,L"Cubase15.exe")==0?1:0;
        if(cubase15&&!bridgeHostIsFull15())cubase15=0;
        bridgeCubase15Known=cubase15;
    }
    const int known=static_cast<int>(bridgeCubase15Known);
    ReleaseSRWLockExclusive(&bridgeExeLock);
    return known;
}
static __forceinline int bridgeIsCubase15(){
    const long known=bridgeCubase15Known;
    return known>=0?static_cast<int>(known):bridgeDetectCubase15();
}
static void logEvent(const char* event,Result value=0,const unsigned char* iid=nullptr,void* caller=nullptr) {
    wchar_t path[32768];
    if(!GetModuleFileNameW(module,path,32768))return;
    // A fixed, user-owned workspace log; no host settings or project files.
    AcquireSRWLockExclusive(&bridgeLogLock);
    struct LogGuard{~LogGuard(){ReleaseSRWLockExclusive(&bridgeLogLock);}} logGuard;
    if(!bridgeIsCubase15()&&bridgeProfileLogHandled(event,value,iid,caller))return;   // R3-N4: not Cubase15.exe -> hosts\<profile>\ log
    FILE* f=nullptr;
    const auto home=desktop_mailbox::root();
    if(!*home)return;
    wchar_t fileName[1024]{};
    if(swprintf_s(fileName,L"%lsservice-crud-bridge.jsonl",home)<0)return;
    _wfopen_s(&f,fileName,L"ab");
    if(!f)return;
    wchar_t exe[32768]={};GetModuleFileNameW(nullptr,exe,32768);
    const wchar_t* name=wcsrchr(exe,L'\\'); name=name?name+1:exe;
    char utf8[512]={};WideCharToMultiByte(CP_UTF8,0,name,-1,utf8,512,nullptr,nullptr);
    char id[33]={}; if(iid)for(int i=0;i<16;++i)sprintf_s(id+2*i,3,"%02x",iid[i]);
    fprintf(f,"{\"pid\":%lu,\"thread\":%lu,\"process\":",GetCurrentProcessId(),GetCurrentThreadId());
    bridgeLogString(f,utf8);fputs(",\"event\":",f);bridgeLogString(f,event);
    fprintf(f,",\"result\":%d,\"iid\":\"%s\",\"caller_host_rva\":\"0x%llx\"}\n",value,id,
            caller?(unsigned long long)((uintptr_t)caller-(uintptr_t)GetModuleHandleW(nullptr)):0);
    fclose(f);
}
// R11-N11 (15 file): nothing is held, so there is nothing to flush (f97a replayed held lines into the legacy log here).
static void bridgeFlushPendingLog(){}
#else
// R3-N4 / R11-N11 (16 file): every line goes to this process's profile log (hosts\<profile>\, set by the identity
// service once that directory exists), opened shareable. Until the line sink is installed -- ONLY by bridge16Serve(),
// i.e. in a process this file serves -- a line is held in memory (at most 32) and nothing else happens: no file, in
// any host. A process this file does not serve (Cubase 15 Full, not Cubase, a 15 lookalike) discards the held lines
// (bridge16Inert, ExitDll). Neon B1 is fixed in this file: routing follows the serving decision, never the file name.
static const wchar_t bridgeProfileLogLeaf[]=L"service-crud-bridge.jsonl";
static wchar_t bridgeProfileLogPath[1200]={};
struct BridgeHeldLine{char event[200];Result value;unsigned char iid[16];bool hasIid;void* caller;unsigned long thread;};
static BridgeHeldLine bridgeHeld[32]={};static unsigned bridgeHeldCount=0,bridgeHeldDropped=0;static bool bridgeLegacyFallback=false;
// R5-N6 (review R4-V4 N5): the process name of the profile log line is computed ONCE into a static buffer (the caller
// holds bridgeLogLock; the 16 path never reaches this without it), instead of a 64 KB local per line. The line frame
// is now the id/locals only; the one-time helper's frame is a few dozen bytes (its buffers are static).
static char bridgeProfileProcessUtf8[512]={};static bool bridgeProfileProcessKnown=false;
static __declspec(noinline) const char* bridgeProfileProcessName(){
    if(!bridgeProfileProcessKnown){
        static wchar_t exe[32768];
        exe[0]=0;GetModuleFileNameW(nullptr,exe,32768);exe[32767]=0;
        const wchar_t* name=wcsrchr(exe,L'\\'); name=name?name+1:exe;
        bridgeProfileProcessUtf8[0]=0;WideCharToMultiByte(CP_UTF8,0,name,-1,bridgeProfileProcessUtf8,512,nullptr,nullptr);bridgeProfileProcessUtf8[511]=0;
        bridgeProfileProcessKnown=true;
    }
    return bridgeProfileProcessUtf8;
}
// The line format of logEvent, written to the profile log.
static void bridgeProfileLine(FILE* f,unsigned long thread,const char* event,Result value,const unsigned char* iid,void* caller){
    const char* utf8=bridgeProfileProcessName();
    char id[33]={}; if(iid)for(int i=0;i<16;++i)sprintf_s(id+2*i,3,"%02x",iid[i]);
    fprintf(f,"{\"pid\":%lu,\"thread\":%lu,\"process\":",GetCurrentProcessId(),thread);
    bridgeLogString(f,utf8);fputs(",\"event\":",f);bridgeLogString(f,event);
    fprintf(f,",\"result\":%d,\"iid\":\"%s\",\"caller_host_rva\":\"0x%llx\"}\n",value,id,
            caller?(unsigned long long)((uintptr_t)caller-(uintptr_t)GetModuleHandleW(nullptr)):0);
}
// Memory only (caller holds bridgeLogLock): the one thing a line does before this process is known to be served.
static void bridgeHoldLine16(const char* event,Result value,const unsigned char* iid,void* caller){
    if(bridgeHeldCount>=32){++bridgeHeldDropped;return;}
    BridgeHeldLine& h=bridgeHeld[bridgeHeldCount];
    h=BridgeHeldLine{};
    if(event){size_t n=strlen(event);if(n>sizeof(h.event)-1)n=sizeof(h.event)-1;memcpy(h.event,event,n);}
    h.value=value;h.hasIid=iid!=nullptr;if(iid)memcpy(h.iid,iid,16);h.caller=caller;h.thread=GetCurrentThreadId();
    ++bridgeHeldCount;
}
// f97a's profile-log writer (caller holds bridgeLogLock); reached only through the installed sink. false = write the
// legacy log (a SERVING process whose mailbox directory could not be created, as f97a).
static bool bridgeProfileLogHandled(const char* event,Result value,const unsigned char* iid,void* caller){
    if(bridgeLegacyFallback)return false;
    if(bridgeProfileLogPath[0]){
        FILE* f=_wfsopen(bridgeProfileLogPath,L"ab",_SH_DENYNO);
        if(!f)return true;
        for(unsigned i=0;i<bridgeHeldCount&&i<32;++i){const BridgeHeldLine& h=bridgeHeld[i];bridgeProfileLine(f,h.thread,h.event,h.value,h.hasIid?h.iid:nullptr,h.caller);}
        if(bridgeHeldDropped)fprintf(f,"{\"pid\":%lu,\"event\":\"log.held_lines_dropped\",\"result\":%u}\n",GetCurrentProcessId(),bridgeHeldDropped);
        bridgeHeldCount=0;bridgeHeldDropped=0;
        bridgeProfileLine(f,GetCurrentThreadId(),event,value,iid,caller);
        fclose(f);
        return true;
    }
    bridgeHoldLine16(event,value,iid,caller);
    return true;
}
static void bridgeLegacyLine16(unsigned long thread,const char* event,Result value,const unsigned char* iid,void* caller);   // after crud_bridge.inc (bridgeDir)
// The line sink of a serving process (caller holds bridgeLogLock).
static void bridgeServeLine16(const char* event,Result value,const unsigned char* iid,void* caller){
    if(!bridgeProfileLogHandled(event,value,iid,caller))bridgeLegacyLine16(GetCurrentThreadId(),event,value,iid,caller);
}
// The flush sink of a serving process (caller holds bridgeLogLock): f97a's bridgeFlushPendingLog body. The process will
// not get a profile directory: held lines go to the legacy log, and so does every later line.
static void bridgeServeFlush16(){
    if(!bridgeProfileLogPath[0]&&!bridgeLegacyFallback){
        bridgeLegacyFallback=true;
        const unsigned count=bridgeHeldCount<32?bridgeHeldCount:32;
        for(unsigned i=0;i<count&&i<32;++i){const BridgeHeldLine& h=bridgeHeld[i];bridgeLegacyLine16(h.thread,h.event,h.value,h.hasIid?h.iid:nullptr,h.caller);}
        if(bridgeHeldDropped)bridgeLegacyLine16(GetCurrentThreadId(),"log.held_lines_dropped",static_cast<Result>(bridgeHeldDropped),nullptr,nullptr);
        bridgeHeldCount=0;bridgeHeldDropped=0;
    }
}
// Installed only by bridge16InstallSinks (called only by bridge16Serve). Read under bridgeLogLock.
static void (*bridgeLineSink16)(const char*,Result,const unsigned char*,void*)=nullptr;
static void (*bridgeFlushSink16)()=nullptr;
static __declspec(noinline) void bridgeRouteLine16(const char* event,Result value,const unsigned char* iid,void* caller){
    AcquireSRWLockExclusive(&bridgeLogLock);
    if(bridgeLineSink16)bridgeLineSink16(event,value,iid,caller);else bridgeHoldLine16(event,value,iid,caller);
    ReleaseSRWLockExclusive(&bridgeLogLock);
}
// logEvent of the 16 file: same signature, no legacy literal, no 64 KB locals (the 15 body is not in this file).
static void logEvent(const char* event,Result value=0,const unsigned char* iid=nullptr,void* caller=nullptr){bridgeRouteLine16(event,value,iid,caller);}
// R6-N7 / R7-N8: the logger of the 16 service (small frame; never calls logEvent, so the timer cannot reach it).
#define CODEX_BRIDGE_HAS_LOG16 1
static __declspec(noinline) void bridgeLog16(const char* event,Result value=0){bridgeRouteLine16(event,value,nullptr,nullptr);}
// Called by the identity service once hosts\<profile>\ exists (directory ends with a backslash).
// R7-N8 (G4): a serving process always gets its profile log; the legacy fallback flag is cleared here.
static void bridgeUseProfileLog(const wchar_t* directory){
    AcquireSRWLockExclusive(&bridgeLogLock);
    if(directory&&wcslen(directory)+wcslen(bridgeProfileLogLeaf)+1<sizeof(bridgeProfileLogPath)/sizeof(bridgeProfileLogPath[0])){
        swprintf_s(bridgeProfileLogPath,L"%ls%ls",directory,bridgeProfileLogLeaf);
        bridgeLegacyFallback=false;
    }
    ReleaseSRWLockExclusive(&bridgeLogLock);
}
// Serving process: f97a's flush (sink). Otherwise (not served, or never initialized): the held lines are discarded.
static void bridgeFlushPendingLog(){
    AcquireSRWLockExclusive(&bridgeLogLock);
    if(bridgeFlushSink16)bridgeFlushSink16();else{bridgeHeldCount=0;bridgeHeldDropped=0;}
    ReleaseSRWLockExclusive(&bridgeLogLock);
}
static void bridge16InstallSinks(){
    AcquireSRWLockExclusive(&bridgeLogLock);
    bridgeLineSink16=bridgeServeLine16;bridgeFlushSink16=bridgeServeFlush16;
    ReleaseSRWLockExclusive(&bridgeLogLock);
}
#endif
#include "host_fingerprint.inc"
struct BridgeUnknown {virtual Result query(const unsigned char*,void**)=0;virtual uint32_t addRef()=0;virtual uint32_t release()=0;};
#include "crud_bridge.inc"
#if CODEX_BRIDGE_VARIANT==16
// The fallback destination is dedicated to 16. Never write to the 15 log.
static wchar_t bridgeLegacyLogPath16[1200]={};
static void bridgeLegacyLine16(unsigned long thread,const char* event,Result value,const unsigned char* iid,void* caller){
    if(!bridgeLegacyLogPath16[0]){
        if(!bridgeDir||!*bridgeDir||wcslen(bridgeDir)+wcslen(bridgeProfileLogLeaf)+1>=sizeof(bridgeLegacyLogPath16)/sizeof(bridgeLegacyLogPath16[0]))return;
        swprintf_s(bridgeLegacyLogPath16,L"%lsservice-multi-bridge16.log",bridgeDir);
    }
    FILE* f=_wfsopen(bridgeLegacyLogPath16,L"ab",_SH_DENYNO);
    if(!f)return;
    bridgeProfileLine(f,thread,event,value,iid,caller);
    fclose(f);
}
#include "host16_read_chain.inc"       // R2pre-N3: 16 read-only chain, reached only from the identity service
// 16 has its own copy of the transaction code (host16/host16_batch.inc), bound to its own history host. Were they one, 16 would run the binding of 15.
namespace batch16_copy = host16_read_chain::wr::fold16::batch16::bridge_transaction;
static_assert(&batch16_copy::transaction != &::bridge_transaction::transaction && &batch16_copy::undoHost != &::bridge_transaction::undoHost, "16 is bound to the transaction code of 15");
#include "host_minimal_service.inc"   // R1-N1: identity service for every non-Full host profile
#include "bridge_answerer.hpp"        // R11-N11: which file answers in this process
// R11-N11: the ONLY function that makes this file serve a process (installs the log sinks, starts the identity
// service). Reached only from Service::initialize after bridge_answerer::answers16() said yes (check_inert_paths.py
// fails the build if anything else reaches it). Body = f97a's non-Full branch of initialize.
static __declspec(noinline) Result bridge16Serve(const void* instance,BridgeUnknown* context){
    bridge16InstallSinks();
    if(!context){logEvent("initialize.unsupported_host");return identity_service::inert("identity_service.null_initialize_context");}
    logEvent("initialize.unsupported_host");identity_service::pendingOwner=instance;return identity_service::start(context);
}
// R11-N11: not this file's host (Cubase 15 Full, not a Cubase process, a 15 lookalike): initialize returns OK and
// nothing else happens -- held lines dropped, no file, no directory, no timer, no thread, no module pin.
static __declspec(noinline) Result bridge16Inert(){
    AcquireSRWLockExclusive(&bridgeLogLock);
    bridgeHeldCount=0;bridgeHeldDropped=0;
    ReleaseSRWLockExclusive(&bridgeLogLock);
    return OK;
}
#else
// R11-N11 (15 file): not the Full profile (Cubase 16, unknown, not Cubase): initialize returns OK, inert. No identity
// service, no mailbox, no timer, no file (the line logged goes nowhere: since the B1 fix the legacy log needs a Full host).
static __declspec(noinline) bool bridgeHostIsFull15(){return bridgeHostResolution().full();}   // R11-N11 (Neon B1)
static Result bridge15Inert(const char* reason){logEvent(reason);bridgeFlushPendingLog();return OK;}
#endif
struct PluginBase:BridgeUnknown {virtual Result initialize(BridgeUnknown*)=0;virtual Result terminate()=0;};
struct FactoryInfo {char vendor[64],url[256],email[128];int32_t flags;};
struct ClassInfo {UID cid;int32_t cardinality;char category[32],name[64];};
struct Factory:BridgeUnknown {virtual Result getFactoryInfo(FactoryInfo*)=0;virtual int32_t countClasses()=0;virtual Result getClassInfo(int32_t,ClassInfo*)=0;virtual Result createInstance(const unsigned char*,const unsigned char*,void**)=0;};
static_assert(sizeof(FactoryInfo)==452);static_assert(sizeof(ClassInfo)==116);
class Service final:public PluginBase {
    std::atomic<uint32_t> refs{1};
public:
    Result query(const unsigned char* id,void**out)override {if(!out||!id)return INVALID;logEvent("query.request",0,id,_ReturnAddress());*out=nullptr;if(! compat_pins::compare(id,baseID,16)||! compat_pins::compare(id,unknownID,16)){*out=static_cast<PluginBase*>(this);addRef();return OK;}logEvent("query.unsupported",NO_INTERFACE,id);return NO_INTERFACE;}
    uint32_t addRef()override{return ++refs;}
    uint32_t release()override {auto n=--refs;if(!n)delete this;return n;}
#if CODEX_BRIDGE_VARIANT==16
    // R11-N11 (16 file): OK on every path in every host. Serve iff bridge_answerer::answers16 (a Cubase process that is
    // not the Full 15 profile and not a 15 lookalike); otherwise inert with no side effect.
    Result initialize(BridgeUnknown*context)override {
        logEvent("initialize.enter");
        if(!bridge_answerer::answers16(bridgeHostResolution()))return bridge16Inert();
        return bridge16Serve(this,context);
    }
    Result terminate()override{// R3-N4 (F7): only the instance that started the identity service stops it.
        if(identity_service::running()){if(identity_service::ownedBy(this))identity_service::stop();else logEvent("terminate.identity_service_owned_by_another_instance");}logEvent("terminate");return OK;}
#else
    // R1-D1 (2026-12-18): on a non-Full host (16, unknown) initialize returns OK on every path, inert when it cannot serve.
    Result initialize(BridgeUnknown*context)override {
        logEvent("initialize.enter");if(!context){if(!supportedHostBinary()){logEvent("initialize.unsupported_host");return bridge15Inert("bridge15.null_initialize_context_not_full_host");}return INVALID;}if(!supportedHostBinary()){logEvent("initialize.unsupported_host");return bridge15Inert("bridge15.not_full_host");}
        BridgeUnknown* broker=nullptr;
        Result r=context->query(brokerID,reinterpret_cast<void**>(&broker));
        logEvent("initialize.query_broker",r);
        if(r==OK&&broker){logEvent("initialize.broker_present");startBridge(broker);broker->release();}
        // No private methods, service creation, or project object traversal in this probe.
        logEvent("initialize.complete");return OK;
    }
    Result terminate()override{// R11-N11 (15 file): the identity service is not in this file; the Full (15) path is unchanged (stopBridge when the slot is Full).
        if(host_profile::activeSlot()&&host_profile::activeSlot()->full())stopBridge();/* R9-N10 (R8-V8 N7, Neon B3): startBridge runs only after supportedHostBinary() set a Full slot, so a null slot has no bridge to stop; 15 (slot Full) unchanged */logEvent("terminate");return OK;}
#endif
};
class ProbeFactory final:public Factory {
    std::atomic<uint32_t> refs{1};
public:
    Result query(const unsigned char* id,void**out)override {if(!out||!id)return INVALID;logEvent("query.request",0,id,_ReturnAddress());*out=nullptr;if(! compat_pins::compare(id,factory1,16)||! compat_pins::compare(id,unknownID,16)){*out=static_cast<Factory*>(this);addRef();return OK;}logEvent("query.unsupported",NO_INTERFACE,id);return NO_INTERFACE;}
    uint32_t addRef()override{return ++refs;}
    uint32_t release()override{auto n=--refs;if(!n)delete this;return n;}
    Result getFactoryInfo(FactoryInfo*out)override{logEvent("getFactoryInfo",0,nullptr,_ReturnAddress());if(!out)return INVALID;memset(bridgeTrivialBytes(out),0,sizeof(*out));strcpy_s(out->vendor,"Local Cubase Interface Research");out->flags=16;return OK;}
    int32_t countClasses()override{logEvent("countClasses",1,nullptr,_ReturnAddress());return 1;}
    Result getClassInfo(int32_t index,ClassInfo*out)override{if(index||!out)return INVALID;memset(bridgeTrivialBytes(out),0,sizeof(*out));memcpy(out->cid,classID,16);out->cardinality=1;strcpy_s(out->category,"Service");strcpy_s(out->name,CODEX_BRIDGE_CLASS_NAME);logEvent("getClassInfo",0,nullptr,_ReturnAddress());return OK;}
    Result createInstance(const unsigned char*cid,const unsigned char*iid,void**out)override{if(!out||!cid||!iid)return INVALID;*out=nullptr;if( compat_pins::compare(cid,classID,16))return NO_INTERFACE;logEvent("createInstance",0,iid);auto obj=new Service;auto r=obj->query(iid,out);obj->release();logEvent("createInstance.result",r);return r;}
};
extern "C" __declspec(dllexport) bool InitDll(){logEvent("InitDll");return true;}
extern "C" __declspec(dllexport) bool ExitDll(){logEvent("ExitDll");bridgeFlushPendingLog();return true;}
extern "C" __declspec(dllexport) Factory* GetPluginFactory(){logEvent("GetPluginFactory");return new ProbeFactory;}
BOOL WINAPI DllMain(HINSTANCE h,DWORD reason,LPVOID){if(reason==DLL_PROCESS_ATTACH){module=h;DisableThreadLibraryCalls(h);}return TRUE;}
