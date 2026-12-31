#include <bcrypt.h>
#pragma comment(lib,"bcrypt.lib")
#pragma comment(lib,"version.lib")
#include <vector>
// R1-N1: the single-digest gate became a profile table (host_profile.hpp). This file MEASURES the
// running host once -- whole-exe SHA-256 (the same code and the same stability check as the D156 gate),
// file version, PE TimeDateStamp/SizeOfImage of the mapped main image, exe file name -- and resolves it
// against the table. supportedHostBinary() keeps its name and meaning: true only for a Full profile
// (Cubase15.exe 15.0.30.287, the build whose digest the D156 gate pinned), so every 15 path is gated
// exactly as before. Any other host is NOT full; crud_bridge.cpp then starts the identity service.
// The digests are file-scope objects in host_profile.hpp (auditable by byte search in the DLL).
#include "host_profile.hpp"
// Reads only the PE headers of this process's own main image (always mapped, read-only).
static bool bridgeHostPeHeader(uint32_t& timestamp,uint32_t& imageSize){
    __try{
        const unsigned char* base=reinterpret_cast<const unsigned char*>(GetModuleHandleW(nullptr));
        if(!base)return false;
        const auto* dos=reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
        if(dos->e_magic!=IMAGE_DOS_SIGNATURE||dos->e_lfanew<=0||dos->e_lfanew>0x10000)return false;
        const auto* nt=reinterpret_cast<const IMAGE_NT_HEADERS64*>(base+dos->e_lfanew);
        if(nt->Signature!=IMAGE_NT_SIGNATURE||nt->OptionalHeader.Magic!=IMAGE_NT_OPTIONAL_HDR64_MAGIC)return false;
        timestamp=nt->FileHeader.TimeDateStamp;imageSize=nt->OptionalHeader.SizeOfImage;return true;
    }__except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
static bool bridgeHostFileVersion(const wchar_t* path,uint16_t (&version)[4]){
    DWORD ignored=0;const DWORD size=GetFileVersionInfoSizeW(path,&ignored);
    if(!size||size>(16u<<20))return false;
    std::vector<unsigned char> data(size);
    if(!GetFileVersionInfoW(path,0,size,data.data()))return false;
    VS_FIXEDFILEINFO* info=nullptr;UINT length=0;
    if(!VerQueryValueW(data.data(),L"\\",reinterpret_cast<void**>(&info),&length)||!info||length<sizeof(VS_FIXEDFILEINFO)||info->dwSignature!=0xFEEF04BD)return false;
    version[0]=HIWORD(info->dwFileVersionMS);version[1]=LOWORD(info->dwFileVersionMS);
    version[2]=HIWORD(info->dwFileVersionLS);version[3]=LOWORD(info->dwFileVersionLS);return true;
}
// File half of the identity: name, file version, whole-file digest. Separate from the PE half so the
// offline harness can run this exact code over an exe on disk.
static void bridgeMeasureFile(const wchar_t* path,host_profile::ObservedHostIdentity& o){
    const wchar_t* name=wcsrchr(path,L'\\');name=name?name+1:path;
    if(!WideCharToMultiByte(CP_UTF8,0,name,-1,o.exeName,259,nullptr,nullptr))o.exeName[0]=0;
    o.exeName[259]=0;
    o.versionKnown=bridgeHostFileVersion(path,o.version);
    // The D156 digest loop, unchanged: whole file, sequential, size and mtime equal before and after.
    HANDLE file=CreateFileW(path,GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,FILE_FLAG_SEQUENTIAL_SCAN,nullptr);
    if(file==INVALID_HANDLE_VALUE)return;
    BCRYPT_ALG_HANDLE alg=nullptr;BCRYPT_HASH_HANDLE hash=nullptr;bool ok=false;
    static unsigned char buffer[65536];unsigned char digest[32]={};DWORD count=0;BY_HANDLE_FILE_INFORMATION before={},after={};
    if(GetFileInformationByHandle(file,&before)&&BCryptOpenAlgorithmProvider(&alg,BCRYPT_SHA256_ALGORITHM,nullptr,0)>=0&&BCryptCreateHash(alg,&hash,nullptr,0,nullptr,0,0)>=0){
        ok=true;
        while(true){if(!ReadFile(file,buffer,sizeof(buffer),&count,nullptr)){ok=false;break;}if(!count)break;if(BCryptHashData(hash,buffer,count,0)<0){ok=false;break;}}
        if(ok)ok=BCryptFinishHash(hash,digest,32,0)>=0;
        if(ok)ok=GetFileInformationByHandle(file,&after)&&before.nFileSizeHigh==after.nFileSizeHigh&&before.nFileSizeLow==after.nFileSizeLow&&CompareFileTime(&before.ftLastWriteTime,&after.ftLastWriteTime)==0;
    }
    if(hash)BCryptDestroyHash(hash);if(alg)BCryptCloseAlgorithmProvider(alg,0);CloseHandle(file);
    if(ok){memcpy(o.sha256,digest,sizeof(o.sha256));o.hashKnown=true;}
}
static host_profile::ObservedHostIdentity bridgeMeasureHost(){
    host_profile::ObservedHostIdentity o;
    static wchar_t path[32768];path[0]=0;
    if(!GetModuleFileNameW(nullptr,path,32768))return o;
    bridgeMeasureFile(path,o);
    o.peKnown=bridgeHostPeHeader(o.peTimestamp,o.imageSize);
    return o;
}
// R11-N11 (Neon B2, both files): the exe of a running process does not change, so the resolution is cached for the
// process -- but only a DEFINITIVE one. Before: the first measurement was cached even when the whole-file digest read
// failed transiently (sharing violation, I/O error, size/mtime moved during the read), which left a real Cubase 15
// "unknown_*_nohash" (15 inert, and the 16 file refuses a 15 lookalike) until restart; and the first-use check
// (`static bool measured`) had no lock, so two threads could measure at once (shared static buffers) and one could
// read the resolution half-written. Now:
//  * one-time initialization under bridgeResolutionLock (SRWLOCK_INIT: constant-initialized, no dynamic init); the
//    published flag is read with acquire semantics on the fast path, written with release after activeSlot is set;
//  * a digest read failure is retried INSIDE that one-time initialization, bounded: at most
//    BRIDGE_HASH_ATTEMPTS measurements, Sleep() between them (25, 100, 400 ms; never a spin); the first successful
//    digest is final; only after the last attempt does the failure become the definitive "nohash" result. A process
//    with no exe path at all (nothing measurable) is definitive at once. Why not "retry on a later initialize/tick":
//    the decision is consumed by the first initialize (15: startBridge or inert; 16: serve or inert, and the profile
//    names the mailbox directory), the host calls initialize once per instance, and terminate reads activeSlot();
//    letting the resolution change after the decision would make terminate disagree with initialize or move a
//    running mailbox. So the retry window is before the decision, and the decision never changes afterwards;
//  * nothing else changes: resolve() is the same table lookup, so a failed read never yields a KNOWN profile (an
//    unknown host stays unknown) and a successful read of the real 15 exe is Full as before.
// The measurement and the sleep are test seams (CODEX_FINGERPRINT_MEASURE / CODEX_FINGERPRINT_SLEEP), defaulting to
// bridgeMeasureHost / Sleep; tests\test_fingerprint_retry.cpp injects failures and counts calls.
#ifndef CODEX_FINGERPRINT_MEASURE
#define CODEX_FINGERPRINT_MEASURE bridgeMeasureHost
#endif
#ifndef CODEX_FINGERPRINT_SLEEP
#define CODEX_FINGERPRINT_SLEEP Sleep
#endif
static const int BRIDGE_HASH_ATTEMPTS=4;
static const DWORD bridgeHashRetryDelayMs[BRIDGE_HASH_ATTEMPTS-1]={25,100,400};
static SRWLOCK bridgeResolutionLock=SRWLOCK_INIT;
static volatile LONG bridgeResolutionPublished=0;
static volatile LONG bridgeResolutionAttempts=0;   // measurements made (reported by tests; 1..BRIDGE_HASH_ATTEMPTS)
static __declspec(noinline) const host_profile::HostProfileResolution& bridgeHostResolutionSlow(host_profile::HostProfileResolution& resolution){
    AcquireSRWLockExclusive(&bridgeResolutionLock);
    if(!ReadAcquire(&bridgeResolutionPublished)){
        host_profile::ObservedHostIdentity o=CODEX_FINGERPRINT_MEASURE();
        bridgeResolutionAttempts=1;
        // retry only a failed digest of a process whose exe path was read (exeName set); a missing path is definitive
        for(int attempt=1;attempt<BRIDGE_HASH_ATTEMPTS&&!o.hashKnown&&o.exeName[0];++attempt){
            CODEX_FINGERPRINT_SLEEP(bridgeHashRetryDelayMs[attempt-1]);
            o=CODEX_FINGERPRINT_MEASURE();
            bridgeResolutionAttempts=attempt+1;
        }
        resolution=host_profile::resolve(o);
        host_profile::activeSlot()=&resolution;
        WriteRelease(&bridgeResolutionPublished,1);
    }
    ReleaseSRWLockExclusive(&bridgeResolutionLock);
    return resolution;
}
static const host_profile::HostProfileResolution& bridgeHostResolution(){
    static host_profile::HostProfileResolution resolution;
    if(ReadAcquire(&bridgeResolutionPublished))return resolution;
    return bridgeHostResolutionSlow(resolution);
}
static bool supportedHostBinary(){
#ifdef CUBASE_BRIDGE_TEST
    return true;
#else
    return bridgeHostResolution().full();
#endif
}
