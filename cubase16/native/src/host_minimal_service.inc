#pragma once
// R1-N1 (2026-12-18). IDENTITY SERVICE: what the bridge runs on every host that is NOT a Full profile
// (today: Cubase 16.0.5.174, and any Cubase build not in host_profile.hpp's table).
//
// WHY A SEPARATE SERVICE INSTEAD OF THE FULL BRIDGE WITH A GATE
// startBridge() installs more than the mailbox timer: the D30 event pickup thread, the D98 archive
// thread, the D149 volume-intent writer thread, and the tick itself runs trackRemoveConfirmationTick,
// hostDialogLeaseTick, p2_ui::laneTick, phrase_transport::tick and the D150 plugin-load preparation on
// every 50 ms; the writeSnapshot wrapper reads the transport (readNativeTransport) and the receipt
// ledger's project root before ANY route. Several of those read 15 addresses. A gate inside
// writeSnapshot would come too late for all of them. So a non-Full host never calls startBridge():
// it gets this service, which
//   * touches no host object: no broker query, no vtable slot, no RVA, no struct offset;
//   * polls ITS OWN mailbox directory (bridgeDir + "hosts\\<profile>\\"), never the 15 directory, so a
//     request addressed to the 15 host can never be consumed here, nor one addressed here by 15;
//   * runs ONE availability check (host_profile::available) before any route, and refuses every
//     operation not enabled for this profile with error "not_available_on_build";
//   * answers `status` with the measured host identity, its mailbox and the availability summary, and
//     writes the same document to bridge-host.json in its directory for discovery without a request.
// Enabling an operation on a profile later = add the profile bit in kOperationAvailability AND route it
// here (or, for operations that need the full machinery, make the full bridge's start/tick/wrapper
// profile-aware first; see handoff/notes/R1-N1-native-impl.md).
#ifdef MIXER_SCENE_BUILD_ID
#define BRIDGE_IDENTITY_BUILD_ID MIXER_SCENE_BUILD_ID
#else
#define BRIDGE_IDENTITY_BUILD_ID "unstamped"
#endif
// R6-N7: the 16 service logs through bridgeLog16 (crud_bridge.cpp; small frame, profile log). Offline test builds
// that provide only a logEvent stub get this forwarding definition instead.
#ifndef CODEX_BRIDGE_HAS_LOG16
#define CODEX_BRIDGE_HAS_LOG16 1
static void bridgeLog16(const char* event, Result value = 0) { logEvent(event, value); }
#endif
#include "host16/host16_reply_pending.hpp"
#include "host16/host16_trial.hpp"
#include "host16/host16_gesture.hpp"
#include "identity_service_timer.hpp"   // R7-N8: tick reentrancy counter + reply timing (reported by the 16 diagnostic)
#ifdef IDENTITY_SERVICE_READ_CHAIN
#include "host16/host16_ui_lane.inc"
#endif
namespace identity_service {
static bool active=false;
static UINT_PTR timer=0;
static DWORD thread=0;
static unsigned long long lastRequest=0,lastUiRequest=0;
static wchar_t directory[1024]={};
static const host_profile::HostProfileResolution* host=nullptr;
// R2pre-N3 / R1-D1: why the service is not running although initialize returned OK (nullptr = running or never started).
static const char* inertReason=nullptr;
// Wake the already running identity service via D30's two auto-reset events.
// The event is just a hint: no extra mailbox, no host pointer or work on the
// thread pool. Losing the hint is harmless. The regular timer stays active.
static void CALLBACK tick(HWND,UINT,UINT_PTR,DWORD);
static bool inTick=false;
namespace wake310 {
static constexpr UINT requestMessage=WM_APP+0x363;
static constexpr UINT_PTR resume=0x316;
static HWND window=nullptr;
static HANDLE request=nullptr,response=nullptr,waiter=nullptr;
static bool postedYield=false;
static unsigned deferred=0;
static unsigned long long lastPublished=0;
static bool allowed(){
    return host && host->id()==host_profile::HostProfileId::Cubase16_0_5_174;
}
static bool enabled(){return waiter!=nullptr;}
static bool timerOnly(const char* op){
    // These two paths explicitly ask for an observation tied to the original
    // WM_TIMER and its live dispatch. Never manufacture that evidence.
    static constexpr char observe[]="inspect_midi_edit_observations";
    return op && (!strncmp(op,observe,sizeof(observe)-1) || strstr(op,":expected_observation=")!=nullptr);
}
static void signal(){
    lastPublished=host16_gesture::nowUs();
    if(response)SetEvent(response);
}
static unsigned pendingInput(){
    const WORD pending=HIWORD(GetQueueStatus(QS_KEY|QS_MOUSEBUTTON|QS_MOUSEMOVE|QS_PAINT));
    if(pending & (QS_KEY|QS_MOUSEBUTTON))return 1;
    if((pending & QS_MOUSEMOVE) && host16_gesture::dragging())return 2;
    if((pending & QS_PAINT) && lastPublished && host16_gesture::nowUs()-lastPublished<12000ull)return 3;
    return 0;
}
static LRESULT CALLBACK dispatch(HWND h,UINT m,WPARAM w,LPARAM l){
    const bool resumed=m==WM_TIMER && w==resume;
    if(m!=requestMessage && !resumed)return DefWindowProcW(h,m,w,l);
    if(!active || !enabled() || h!=window || thread!=GetCurrentThreadId())return 0;
    if(resumed){
        KillTimer(h,resume);
        if(!postedYield)return 0;
        postedYield=false;
    }
    if(inTick || postedYield || InSendMessageEx(nullptr)!=ISMEX_NOSEND)return 0;
    // Like 15, let the real message loop handle pending input and paint. Do
    // not pump recursively or park a decoded request in the message.
    if(!resumed){
        const unsigned hint=pendingInput();
        if(hint && SetTimer(h,resume,USER_TIMER_MINIMUM,nullptr)){
            deferred=hint;postedYield=true;return 0;
        }
    }
    tick(h,m,w,0);
    return 0;
}
static VOID CALLBACK notify(PVOID target,BOOLEAN timeout){
    if(!timeout)PostMessageW(static_cast<HWND>(target),requestMessage,0,0);
}
static void timerTookOver(){
    if(postedYield && window)KillTimer(window,resume);
    postedYield=false;
}
static void stop(){
    // No worker can wait on the caller: notify only posts, never sends.
    // On cancellation failure retain any still-watched handle for process
    // exit, rather than closing an object the pool may still be waiting on.
    if(waiter && !UnregisterWaitEx(waiter,INVALID_HANDLE_VALUE)){
        bridgeLog16("identity_service.wake_unregister_failed",(int)GetLastError());
        request=nullptr;
    }
    waiter=nullptr;
    timerTookOver();deferred=0;lastPublished=0;
    if(window){DestroyWindow(window);window=nullptr;}
    if(request){CloseHandle(request);request=nullptr;}
    if(response){CloseHandle(response);response=nullptr;}
}
static void start(){
    if(!allowed() || !active || !timer || thread!=GetCurrentThreadId() || waiter)return;
    wchar_t off[1120]{};
    swprintf_s(off,L"%lsbridge-event-pickup.off",directory);
    if(GetFileAttributesW(off)!=INVALID_FILE_ATTRIBUTES)return;
    HMODULE module=nullptr;
    if(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                          reinterpret_cast<LPCWSTR>(&dispatch),&module))return;
    constexpr const wchar_t* name=L"CodexMultiBridge16Wake310";
    WNDCLASSEXW wc{};wc.cbSize=sizeof(wc);wc.lpfnWndProc=&dispatch;wc.hInstance=module;wc.lpszClassName=name;
    if(!RegisterClassExW(&wc)){
        WNDCLASSEXW prior{};prior.cbSize=sizeof(prior);
        if(!GetClassInfoExW(module,name,&prior) || prior.lpfnWndProc!=&dispatch)return;
    }
    window=CreateWindowExW(0,name,L"",0,0,0,0,0,HWND_MESSAGE,nullptr,module,nullptr);
    if(!window)return;
    wchar_t key[100]{};
    swprintf_s(key,L"Local\\CodexMultiBridge.%lu.Request",GetCurrentProcessId());
    request=CreateEventW(nullptr,FALSE,FALSE,key);
    swprintf_s(key,L"Local\\CodexMultiBridge.%lu.Response",GetCurrentProcessId());
    response=CreateEventW(nullptr,FALSE,FALSE,key);
    HANDLE registration=nullptr;
    if(!request || !response ||
       !RegisterWaitForSingleObject(&registration,request,notify,window,INFINITE,WT_EXECUTEDEFAULT)){
        stop();return;
    }
    waiter=registration;
    bridgeLog16("identity_service.event_pickup");
}
} // namespace wake310


// UTF-8 bytes are emitted as they are (valid JSON); quote, backslash and control bytes are escaped.
static void jsonUtf8(FILE* f,const char* s){
    fputc('"',f);
    if(s)for(const unsigned char* p=reinterpret_cast<const unsigned char*>(s);*p;++p){
        if(*p=='"'||*p=='\\'){fputc('\\',f);fputc(*p,f);}
        else if(*p<0x20)fprintf(f,"\\u%04x",*p);
        else fputc(*p,f);
    }
    fputc('"',f);
}
static void jsonWide(FILE* f,const wchar_t* s){
    static char utf8[4096];utf8[0]=0;
    if(s&&!WideCharToMultiByte(CP_UTF8,0,s,-1,utf8,(int)sizeof(utf8),nullptr,nullptr))utf8[0]=0;
    utf8[sizeof(utf8)-1]=0;jsonUtf8(f,utf8);
}
static void jsonName(FILE* f,const char* op){
    char name[257]={};const size_t n=host_profile::operationNameLength(op);
    if(n<sizeof(name)){memcpy(name,op,n);name[n]=0;}
    jsonUtf8(f,name);
}
static void verifiedOn(FILE* f){
    fputc('[',f);bool comma=false;
    for(size_t i=0;i<host_profile::kHostProfileCount;++i){
        const auto& e=host_profile::kHostProfiles[i];
        if(e.kind!=host_profile::ProfileKind::Full)continue;
        if(comma)fputc(',',f);comma=true;
        fprintf(f,"\"%u.%u.%u.%u\"",unsigned(e.version[0]),unsigned(e.version[1]),unsigned(e.version[2]),unsigned(e.version[3]));
    }
    fputc(']',f);
}
static void hostMembers(FILE* f){
    const auto& r=*host;
    fputs("\"host\":{\"product\":",f);jsonUtf8(f,r.entry?r.entry->product:(r.cubaseProduct?"Cubase":"unknown"));
    fputs(",\"exe\":",f);jsonUtf8(f,r.observed.exeName);
    fputs(",\"file_version\":",f);jsonUtf8(f,r.versionText);
    fputs(",\"sha256\":",f);if(r.observed.hashKnown)jsonUtf8(f,r.sha256Hex);else fputs("null",f);
    char prefix[17]={};if(r.observed.hashKnown)memcpy(prefix,r.sha256Hex,sizeof(prefix)-1);
    fputs(",\"sha256_16\":",f);if(r.observed.hashKnown)jsonUtf8(f,prefix);else fputs("null",f);
    if(r.observed.peKnown)fprintf(f,",\"pe_timestamp\":\"0x%x\",\"image_size\":\"0x%x\"",r.observed.peTimestamp,r.observed.imageSize);
    else fputs(",\"pe_timestamp\":null,\"image_size\":null",f);
    fputs(",\"profile\":",f);jsonUtf8(f,r.profileName);
    fprintf(f,",\"known\":%s,\"profile_kind\":\"%s\"",r.known()?"true":"false",r.known()?"identified":"unknown");
    fputs(",\"unknown_reason\":",f);if(r.reason)jsonUtf8(f,r.reason);else fputs("null",f);
    fputs(",\"pins\":",f);jsonUtf8(f,r.entry?r.entry->pinsStatus:"no_profile_for_this_build");
    fputc('}',f);
}
static void availabilityMembers(FILE* f){
    fputs("\"availability\":{\"mode\":\"identity_service\",\"default_refusal\":\"not_available_on_build\",\"default_reason\":",f);
    jsonUtf8(f,host->known()?"pins_not_verified_for_this_build":"host_build_not_in_profile_table");
    fputs(",\"enabled_operations\":[",f);int enabled=0;
    for(size_t i=0;i<host_profile::kOperationAvailabilityCount;++i){
        const auto& row=host_profile::kOperationAvailability[i];
        if(!(row.profiles&host_profile::profileBit(host->id())))continue;
        if(enabled++)fputc(',',f);jsonUtf8(f,row.operation);
    }
#ifdef IDENTITY_SERVICE_READ_CHAIN
    host16_read_chain::emitEnabledOperations(f,enabled);   // R2pre-N3: runtime-gated rows (self-check, confidence, probe level)
#endif
    fprintf(f,"],\"enabled_count\":%d,\"all_operations_on\":",enabled);verifiedOn(f);fputc('}',f);
}
static void statusMembers(FILE* f){
    fputs("\"ok\":true,\"bridge_variant\":\"multi_candidate_v1\",\"bridge_mode\":\"identity_service\",\"build_id\":\"" BRIDGE_IDENTITY_BUILD_ID "\",\"source_fingerprint\":\"" BRIDGE_IDENTITY_BUILD_ID "\",",f);
#ifdef IDENTITY_SERVICE_READ_CHAIN
    fprintf(f,"\"read_only\":%s,\"broker_queried\":%s,\"host_objects_touched\":%s,",host16_read_chain::writesPerformed()?"false":"true",host16_read_chain::brokerQueried()?"true":"false",host16_read_chain::hostObjectsTouched()?"true":"false");   // R16-W1: false once a write ran
#else
    fputs("\"read_only\":true,\"broker_queried\":false,\"host_objects_touched\":false,",f);
#endif
    hostMembers(f);
    fputs(",\"mailbox\":",f);jsonWide(f,directory);
    fprintf(f,",\"send_slot_bound\":%d,",bridgeSendSlotBound());
    if(wake310::allowed())fprintf(f,"\"event_pickup\":%s,",wake310::enabled()?"true":"false");
    availabilityMembers(f);
#ifdef IDENTITY_SERVICE_READ_CHAIN
    host16_read_chain::statusMember(f);
#endif
}
static void refuse(FILE* f,const char* op,const char* reason){
    fputs("\"ok\":false,\"error\":\"not_available_on_build\",\"operation\":",f);jsonName(f,op);
    fputs(",\"host_version\":",f);jsonUtf8(f,host->versionText);
    fputs(",\"host_profile\":",f);jsonUtf8(f,host->profileName);
    fprintf(f,",\"host_known\":%s,\"reason\":",host->known()?"true":"false");jsonUtf8(f,reason);
    fputs(",\"verified_on\":",f);verifiedOn(f);
    fputs(",\"executed\":false,\"write_attempted\":false,\"mutation_submitted\":false,\"refusal_stage\":\"host_profile_availability_before_dispatch\"}",f);
}
// THE dispatch of this service. The availability check is the first statement; nothing above it.
static void dispatch(FILE* f,const char* op,bool overflow){
    const auto decision=host_profile::available(*host,op);
#ifdef IDENTITY_SERVICE_READ_CHAIN
    if(host->id()==host_profile::HostProfileId::Cubase16_0_5_174&&host16_ui::serves(op)){host16_ui::route(f,op,!overflow,lastRequest);return;}
    // R2pre-N3: the read-chain operations are not rows of kOperationAvailability (they are conditional); on the
    // exact 16 identity they go to the read chain, whose own first statement is its availability decision.
    if(!decision.available&&host->id()==host_profile::HostProfileId::Cubase16_0_5_174&&host16_read_chain::owns(op)){host16_read_chain::dispatch(f,op,overflow,*host);return;}
#endif
    if(!decision.available){refuse(f,op,decision.reason);return;}
    if(overflow){fputs("\"ok\":false,\"error\":\"operation_too_long_or_extra_token\",\"executed\":false}",f);return;}
    if(!strcmp(op,"status")){statusMembers(f);fputc('}',f);return;}
    // Enabled in the table but not routed here: refuse by name, never fall through to another bridge.
    fputs("\"ok\":false,\"error\":\"operation_enabled_but_not_routed_in_identity_service\",\"operation\":",f);jsonName(f,op);
    fputs(",\"executed\":false,\"write_attempted\":false}",f);
}
// R3-N4 (F3): a C++ exception that escaped a handler (possibly thrown by host code) latches the read chain's probe
// level to 0 for the rest of the process and is reported in its diagnostic/status. The reply names it.
#ifdef IDENTITY_SERVICE_READ_CHAIN
// Write directly to a freshly truncated private reply file. The previous stream
// may already contain half a response, or more than the size of replyBuffer.
static FILE* terminalException(FILE* partial, const wchar_t* temp, const char* lane,
                               unsigned long long id, unsigned long long initial) {
    const auto after=host16_read_chain::state.hostCalls;
    host16_read_chain::onHandlerException();
    fclose(partial);
    bridgeLog16("identity_service.handler_exception");
    FILE* f=nullptr;
    if (_wfopen_s(&f,temp,L"wb")!=0 || !f) return nullptr;
    fprintf(f,"{\"id\":%llu,\"pid\":%lu,\"thread\":%lu,\"protocol\":1,",id,GetCurrentProcessId(),GetCurrentThreadId());
    if (!strcmp(lane,"ui")) fputs("\"lane\":\"ui\",",f);
    // Counter is a lower bound. An escaped host call has no reliable return value.
    fputs("\"ok\":false,\"error\":\"identity_service_handler_exception\","
          "\"executed\":null,\"submitted\":null,\"write_attempted\":null,"
          "\"result_unknown\":true,\"automatic_retry_allowed\":false,\"retryable\":false,"
          "\"host_calls_this_request\":null,\"host_calls_counted_before_fault\":",f);
    if (after>=initial) fprintf(f,"%llu",static_cast<unsigned long long>(after-initial));
    else fputs("null",f);
    // Preserve the diagnostic key for older clients. It never grants permission to close a project.
    fputs(",\"read_chain_latched_for_process\":true,\"automatic_close_allowed\":false,"
          "\"manual_recovery_required\":true,\"quit_cubase_without_saving\":true}",f);
    return f;
}
#else
static void handlerException(FILE* out){
#ifdef IDENTITY_SERVICE_READ_CHAIN
    host16_read_chain::onHandlerException();
#endif
    bridgeLog16("identity_service.handler_exception");
    fputs("\"ok\":false,\"error\":\"identity_service_handler_exception\",\"executed\":false,\"read_chain_latched_for_process\":true,\"quit_cubase_without_saving\":true}",out);
}
#endif
static bool publish(const wchar_t* temp,const wchar_t* output,FILE* out){
    const bool good=!ferror(out);const bool closed=fclose(out)==0;
    return good&&closed&&MoveFileExW(temp,output,MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH);
}
// R7-N8 (review R6-V6 note: the reply's file write was not in any reported time). Every reply of a lane is formatted
// into this static buffer (no file write during the handler) and written in one piece by fclose; publication then
// renames it. The handler, the write and the whole request are timed separately and reported in the NEXT diagnostic
// (identity_service_timer.hpp). One buffer serves both lanes: tick() runs them one after the other and never nested.
// Large replies flush on demand. The header timer is filled before private-file publication.
static char replyBuffer[1u<<19];
static host16_reply_pending::Reply mainReply,uiReply;   // one per lane file pair, as 15
static void published(const char* event,unsigned long long id,unsigned attempts){
    bridgeLog16(event,(int)attempts);
    auto& last=identity_service_timer::counters.last;
    if(last.id==id)last.published=true;   // the timing row keeps its own false: the first attempt did fail
}
// The first statement of a lane. true: a reply was waiting, so this tick reads no request, even when the reply went out (15).
static bool deliverPending(host16_reply_pending::Reply& reply,const wchar_t* temp,const wchar_t* output,const char* event){
    if(!reply.pending())return false;
    const auto id=reply.id();
    if(reply.publish(temp,output)){
        published(event,id,reply.attempts());
        if(&reply==&mainReply)wake310::signal();
    }
    return true;
}
// false: the private file could not be opened, nothing ran. The request stays unserved and is taken again on the next tick (15).
static bool answer(host16_reply_pending::Reply& reply,const char* lane,unsigned long long id,const wchar_t* temp,const wchar_t* output,const char* op,bool overflow,const char* readError,unsigned long long t0,const char* openFailEvent,const char* publishFailEvent,bool posted=false){
    FILE* out=nullptr;_wfopen_s(&out,temp,L"w+b");   // read and write, as 15: a wrapper may look at the finished reply
    if(!out){if(openFailEvent)bridgeLog16(openFailEvent,(int)GetLastError());return false;}
    setvbuf(out,replyBuffer,_IOFBF,sizeof(replyBuffer));
    fprintf(out,"{\"id\":%llu,\"pid\":%lu,\"thread\":%lu,\"protocol\":1,",id,GetCurrentProcessId(),GetCurrentThreadId());
    if(!strcmp(lane,"ui"))fputs("\"lane\":\"ui\",",out);
    {unsigned long long earlier=0;unsigned retries=0;
     if(reply.takeReport(earlier,retries))fprintf(out,"\"publish_retries\":%u,\"publish_retries_of\":%llu,",retries,earlier);}
    long long counter=-1;
    if(&reply==&mainReply && wake310::allowed()){
        // Reserve space only in our private response. Existing handlers still
        // own the whole payload and its closing brace, including early exits.
        fprintf(out,"\"timing\":{\"pickup\":\"%s\",\"yield_for_ui\":%u},\"main_thread_us\":",
                posted?"event":"timer",wake310::deferred);
        wake310::deferred=0;
        counter=_ftelli64(out);fprintf(out,"%20s,","null");
    }
    const unsigned long long t1=identity_service_timer::now();
#ifdef IDENTITY_SERVICE_READ_CHAIN
    if(!strcmp(lane,"main"))host16_read_chain::md::waitReport(out,id);
    host16_read_chain::wr::requestIdNow=id;   // R18-B: the 15 track rename receipts carry the request id (mutation_request_id)
#endif
#ifdef IDENTITY_SERVICE_READ_CHAIN
    const auto initial=host16_read_chain::state.hostCalls;
    try{if(readError)fprintf(out,"\"ok\":false,\"error\":\"%s\",\"executed\":false}",readError);else dispatch(out,op,overflow);}catch(...){
        counter=-1;out=terminalException(out,temp,lane,id,initial);
        if(!out){if(publishFailEvent)bridgeLog16(publishFailEvent,(int)GetLastError());return true;}
    }
#else
    try{if(readError)fprintf(out,"\"ok\":false,\"error\":\"%s\",\"executed\":false}",readError);else dispatch(out,op,overflow);}catch(...){handlerException(out);}
#endif
    const unsigned long long t2=identity_service_timer::now();
    const long long bytes=_ftelli64(out);
    bool good=!ferror(out);
    if(good && counter>0 && bytes>counter+20 && _fseeki64(out,counter,SEEK_SET)==0){
        good=fprintf(out,"%20llu",identity_service_timer::micros(t1,t2))==20 && !ferror(out);
    }
    const bool closed=fclose(out)==0;   // an incomplete file is never published (15: result unknown)
    bool sent=false;
    if(good&&closed){reply.hold(id);sent=reply.publish(temp,output);}
    const DWORD error=good&&closed?reply.error():GetLastError();
    identity_service_timer::record(lane,id,bytes,t0,t1,t2,identity_service_timer::now(),sent);
    if(sent && &reply==&mainReply)wake310::signal();
    if(!sent)bridgeLog16(publishFailEvent,(int)error);
    return true;
}
// 16 only, beyond 15: a delete names its tracks one by one. host16_track_lifecycle_core.hpp parseRemove holds no fixed copy of that list.
static bool longOn16(const std::string& name){return name=="edit_midi_lyrics:"||name=="remove_tracks_any:"||name=="preview_remove_tracks_any:";}
// A save during which Cubase shows a window and waits for a person. The timer still runs (a nested tick), so the caller gets one early
// answer under the request's id. The final reply follows under the SAME id when the save returns. Nothing is pressed, no host call is made.
static struct Waiting{unsigned long long id,look;HWND window;bool told;}waiting{};
static bool waitingSave=false;   // the wording of the interim answer only
static bool mayWait(const char* op){return !strncmp(op,"save_project_copy:",18)||!strncmp(op,"save_native_project:",20);}
#ifdef IDENTITY_SERVICE_READ_CHAIN
static void tellWaiting(){
    if(!waiting.id||waiting.told)return;
    namespace cls=host16_read_chain::wr::pr::cls;static cls::Census seen;
    cls::take(seen);
    const cls::Win* q=host16_ui::asks(seen);const unsigned long long t=GetTickCount64();
    if(!q||q->h!=waiting.window){waiting.window=q?q->h:nullptr;waiting.look=t;return;}   // a progress window that comes and goes is no question
    if(t-waiting.look<3000)return;
    wchar_t output[1100],temp[1100];swprintf_s(output,L"%lsbridge-response.json",directory);swprintf_s(temp,L"%lsbridge-response-waiting.tmp",directory);
    FILE* out=nullptr;_wfopen_s(&out,temp,L"wb");if(!out)return;
    fprintf(out,"{\"id\":%llu,\"pid\":%lu,\"thread\":%lu,\"protocol\":1,%s\"ok\":false,\"error\":\"host_window_waits_for_a_person_during_%s\",\"interim\":true,\"final_reply_follows_under_this_id\":true,\"window_title\":",waiting.id,GetCurrentProcessId(),GetCurrentThreadId(),"",waitingSave?"save":"request");
    cls::wide(out,q->title);
    host16_ui::describe(out,q->h,seen);
    fputs(",\"submitted\":null,\"executed\":null,\"result_unknown\":true,\"automatic_retry_allowed\":false,\"host_calls_this_request\":null}",out);
    if(publish(temp,output,out)){waiting.told=true;bridgeLog16("identity_service.save_waits_for_a_person");}
}
#else
static void tellWaiting(){}
#endif
static void serveMain(bool posted=false){
    const unsigned long long t0=identity_service_timer::now();
    wchar_t input[1100],output[1100],temp[1100];
    swprintf_s(input,L"%lsbridge-request.txt",directory);swprintf_s(output,L"%lsbridge-response.json",directory);swprintf_s(temp,L"%lsbridge-response.tmp",directory);
    if(deliverPending(mainReply,temp,output,"identity_service.reply_publish_recovered"))return;
    FILE* req=nullptr;_wfopen_s(&req,input,L"rb");if(!req)return;
    std::string operation;unsigned long long id=0;bool overflow=false;const char* readError=nullptr;
    const int parsed=bridgeReadOperationDynamic<BRIDGE_OP_BUFFER>(req,id,operation,overflow,readError,lastRequest,longOn16);fclose(req);   // 15: its list decides which operations may be long
    const char* op=operation.c_str();
    if(parsed!=2||!id||id<=lastRequest)return;
    if(posted && !readError && !overflow && wake310::timerOnly(op))return;
    if(host16_gesture::budget.defer(id,readError||overflow?nullptr:op,host16_gesture::nowUs(),host16_gesture::dragging()))return;   // the request file stays; the next tick reads it again
#ifdef IDENTITY_SERVICE_READ_CHAIN
    if(host16_read_chain::md::holds(id,readError||overflow?nullptr:op))return;   // Cubase still has a modulation step open; as above, the next tick reads the file again
#endif
    // Pending publication, stale hints, timer-only observations and a human
    // drag return above without resetting scopes or progressing a queued open,
    // close, or phrase stop. Sample project changes on a real request only.
    if(posted){
        ++identity_service_timer::counters.ticks;
#ifdef IDENTITY_SERVICE_READ_CHAIN
        host16_read_chain::tick(0,false);
#endif
    }
    const auto served_before=lastRequest;lastRequest=id;
#ifdef IDENTITY_SERVICE_READ_CHAIN
    host16_read_chain::WindowRequestScope dispatchScope(id);
    host16_read_chain::serveRequestId=id;   // R18-F: the phrase page of transport_phrase_begin binds to this request id (as on 15)
#endif
    waiting={readError||overflow||!strncmp(op,"ui_",3)?0:id,GetTickCount64(),nullptr,false};waitingSave=mayWait(op);
    if(!answer(mainReply,"main",id,temp,output,op,overflow,readError,t0,"identity_service.reply_open_failed","identity_service.reply_publish_failed",posted))lastRequest=served_before;
    waiting.id=0;   // R6 events kept
}
// The UI lane file of the full bridge (bridge-ui-request.txt), same parse rule as p2_ui::laneTick:
// only `ui_` requests are answered there. None is enabled on a non-Full profile, so each is refused.
static void serveUi(){
    const unsigned long long t0=identity_service_timer::now();
    wchar_t input[1100],output[1100],temp[1100];
    swprintf_s(input,L"%lsbridge-ui-request.txt",directory);swprintf_s(output,L"%lsbridge-ui-response.json",directory);swprintf_s(temp,L"%lsbridge-ui-response.tmp",directory);
    if(deliverPending(uiReply,temp,output,"identity_service.ui_publish_recovered"))return;
    FILE* req=nullptr;_wfopen_s(&req,input,L"rb");if(!req)return;
    static char buffer[8300];static char op[8200];
    const size_t n=fread(buffer,1,sizeof(buffer)-1,req);fclose(req);buffer[n<sizeof(buffer)?n:sizeof(buffer)-1]=0;
    unsigned long long id=0;op[0]=0;
    if(sscanf_s(buffer,"%llu %8199s",&id,op,(unsigned)sizeof(op))!=2||!id||id<=lastUiRequest)return;
    const auto served_before=lastUiRequest;lastUiRequest=id;
    if(strncmp(op,"ui_",3))return;
    if(!answer(uiReply,"ui",id,temp,output,op,n>=sizeof(buffer)-1,nullptr,t0,nullptr,"identity_service.ui_publish_failed"))lastUiRequest=served_before;   // R6: an open failure is silent on this lane
}
// R7-N8 (review R6-V6 G2): REENTRANCY GUARD. A WM_TIMER callback runs whenever this thread dispatches messages; if
// anything below a tick pumped (a host call at a raised level, a nested modal loop), a nested tick would re-read the
// request file into the same static op buffer the outer dispatch is using, try to open the reply temp file the outer
// request holds open (the open fails: the nested request id is consumed and its reply lost) and run the read chain's
// idle check in the middle of an authorised operation. A nested tick now returns at once and is counted
// (identity_service_timer: nested_ticks_refused, reported by the diagnostic); the request waits for the next tick.
// A flag left set by an outer tick that never returned normally (a structured exception that the system's WM_TIMER
// dispatch swallowed unwinds without running the scope guard) must not stop the service for good: a tick is NESTED
// only if its frame lies below the frame of the tick that set the flag (the stack grows down); at the same depth or
// above it, that outer tick is gone, so the flag is stale -- it is cleared, counted (stale_guards_cleared) and the
// tick runs. (Assumption: the host does not run this thread's message loop on another stack, e.g. a fiber.)
static uintptr_t inTickFrame=0;
static void CALLBACK tick(HWND cbWindow,UINT cbMessage,UINT_PTR cbTimer,DWORD){
#ifndef IDENTITY_SERVICE_READ_CHAIN
    (void)cbWindow; (void)cbMessage; (void)cbTimer;
#endif
    if(!active||!host||GetCurrentThreadId()!=thread)return;
    volatile char frameMark=0;const uintptr_t here=reinterpret_cast<uintptr_t>(&frameMark);
    if(inTick){
        if(here<inTickFrame){
            ++identity_service_timer::counters.nestedRefused;
#ifdef IDENTITY_SERVICE_READ_CHAIN
            host16_ui::nested(directory,lastUiRequest,uiReply,lastRequest,false);
#endif
            tellWaiting();return;
        }
        ++identity_service_timer::counters.staleGuardsCleared;
    }
    inTick=true;inTickFrame=here;
    struct Leave{~Leave(){inTick=false;inTickFrame=0;}} leave;
    const bool posted=cbWindow && cbWindow==wake310::window;
    struct EndYield { ~EndYield(){wake310::deferred=0;} } endYield;
    if(!posted){wake310::timerTookOver();++identity_service_timer::counters.ticks;}
#ifdef IDENTITY_SERVICE_READ_CHAIN
    host16_read_chain::WindowTickScope dispatchScope(
        cbWindow==nullptr && cbMessage==WM_TIMER && cbTimer!=0 && cbTimer==timer && thread==GetCurrentThreadId());
    if(!posted)host16_ui::unblocked();
    // The native open below may enter a dialog that needs the client's UI lane.
    // If its queue receipt wasn't published yet, let serveMain publish the
    // same bytes this tick before that one open can enter the dialog.
    if(!posted)host16_read_chain::tick(mainReply.id());   // R3-N4: idle drop + registry signature for "safe to call now" (memory only)
#endif

    serveMain(posted);
    if(!posted)serveUi();
}
// R3-N4 (F3): a request file that exists when the service starts was written for an earlier process (or before this
// one could answer). It is never executed: its id becomes the floor, and the main lane answers it with a named refusal.
static void discardLeftoverRequests(){
    wchar_t input[1100],output[1100],temp[1100];
    swprintf_s(input,L"%lsbridge-request.txt",directory);swprintf_s(output,L"%lsbridge-response.json",directory);swprintf_s(temp,L"%lsbridge-response.tmp",directory);
    FILE* req=nullptr;_wfopen_s(&req,input,L"rb");
    if(req){
        static char op[BRIDGE_OP_BUFFER];unsigned long long id=0;bool overflow=false;
        const int parsed=bridgeReadOperation<BRIDGE_OP_BUFFER>(req,id,op,overflow);fclose(req);
        if(parsed==2&&id){
            lastRequest=id;
            FILE* out=nullptr;_wfopen_s(&out,temp,L"wb");
            if(out){
                fprintf(out,"{\"id\":%llu,\"pid\":%lu,\"thread\":%lu,\"protocol\":1,\"ok\":false,\"error\":\"request_left_over_from_before_service_start_not_executed\",\"operation\":",id,GetCurrentProcessId(),GetCurrentThreadId());
                jsonName(out,op);fputs(",\"executed\":false,\"write_attempted\":false}",out);
                if(!publish(temp,output,out))bridgeLog16("identity_service.leftover_publish_failed",(int)GetLastError());
            }
            bridgeLog16("identity_service.leftover_request_refused");
        }
    }
    wchar_t ui[1100];swprintf_s(ui,L"%lsbridge-ui-request.txt",directory);
    FILE* u=nullptr;_wfopen_s(&u,ui,L"rb");
    if(u){char buffer[64]={};const size_t n=fread(buffer,1,sizeof(buffer)-1,u);fclose(u);buffer[n<sizeof(buffer)?n:sizeof(buffer)-1]=0;unsigned long long id=0;
          if(sscanf_s(buffer,"%llu",&id)==1&&id){lastUiRequest=id;bridgeLog16("identity_service.leftover_ui_request_discarded");}}
}
static void writeDiscovery(){
    wchar_t output[1100],temp[1100];
    swprintf_s(output,L"%lsbridge-host.json",directory);swprintf_s(temp,L"%lsbridge-host.tmp",directory);
    FILE* out=nullptr;_wfopen_s(&out,temp,L"wb");if(!out)return;
    fprintf(out,"{\"pid\":%lu,\"thread\":%lu,\"protocol\":1,",GetCurrentProcessId(),GetCurrentThreadId());
    statusMembers(out);fputc('}',out);
    if(!publish(temp,output,out))bridgeLog16("identity_service.discovery_publish_failed",(int)GetLastError());
}
static bool makeDirectory(const host_profile::HostProfileResolution& r){
    wchar_t leaf[160]={};
    if(!MultiByteToWideChar(CP_UTF8,0,r.mailboxLeaf,-1,leaf,(int)(sizeof(leaf)/sizeof(leaf[0]))))return false;
    // Never the legacy directory: only a Full profile with legacyMailbox serves bridgeDir itself.
    if(!leaf[0] || !bridgeDir || !*bridgeDir)return false;
    if(wcslen(bridgeDir)+wcslen(leaf)+1>sizeof(directory)/sizeof(directory[0]))return false;
    wchar_t hosts[1100]={};
    if(wcslen(bridgeDir)+7>sizeof(hosts)/sizeof(hosts[0]))return false;
    swprintf_s(hosts,L"%lshosts",bridgeDir);
    swprintf_s(directory,L"%ls%ls",bridgeDir,leaf);
    // The profile directory is under the desktop user's per-user Cubase MCP root.
    wchar_t parent[1100]={};
    if(wcslen(bridgeDir)+1>sizeof(parent)/sizeof(parent[0]))return false;
    if(wcscpy_s(parent,bridgeDir))return false;
    const size_t n=wcslen(parent);
    if(n<3||parent[n-1]!=L'\\')return false;
    parent[n-1]=0;
    wchar_t* leafStart=wcsrchr(parent,L'\\');
    if(!leafStart||leafStart==parent)return false;
    *leafStart=0;
    if(!CreateDirectoryW(parent,nullptr)&&GetLastError()!=ERROR_ALREADY_EXISTS)return false;
    *leafStart=L'\\';
    if(!CreateDirectoryW(parent,nullptr)&&GetLastError()!=ERROR_ALREADY_EXISTS)return false;
    if(!CreateDirectoryW(hosts,nullptr)&&GetLastError()!=ERROR_ALREADY_EXISTS)return false;
    if(!CreateDirectoryW(directory,nullptr)&&GetLastError()!=ERROR_ALREADY_EXISTS)return false;
    const DWORD attributes=GetFileAttributesW(directory);
    return attributes!=INVALID_FILE_ATTRIBUTES&&(attributes&FILE_ATTRIBUTE_DIRECTORY);
}
static bool running(){return active;}
// R3-N4 (review note F7): the Service instance whose initialize started this service. Only that instance's terminate
// stops it; a second instance (initialize -> already_running) leaves the first one's service alone.
static const void* pendingOwner=nullptr;
static const void* owner=nullptr;
static bool ownedBy(const void* instance){return active&&instance&&owner==instance;}
// R1-D1 (live diagnosis 2026-12-18): Cubase 16 writes Available=0 for a service class into its preferences once that
// class's initialize returns a failure, and never creates the class again. So on every non-Full host this service
// NEVER returns a failure to the host: each failure path logs its named reason, leaves the service inert (no
// timer, no mailbox reply, no host read) and returns OK. The Full (15) path never calls start() (crud_bridge.cpp).
static Result inert(const char* reason,int value=0){inertReason=reason;bridgeLog16(reason,value);bridgeFlushPendingLog();return OK;}
// Called from Service::initialize when supportedHostBinary() is false. hostContext: the initialize argument,
// only remembered (never called here); the read chain uses it at probe level >= 1 only.
static Result start(void* hostContext=nullptr){
    const auto& r=bridgeHostResolution();
    const void* instance=pendingOwner;pendingOwner=nullptr;
    // R9-N10 (Neon B7.1): a second initialize while the service runs logs and returns OK WITHOUT overwriting the
    // running service's inertReason (inert() would report the running service as inert)
    if(active){bridgeLog16("identity_service.already_running",0);bridgeFlushPendingLog();return OK;}
    if(r.full())return inert("identity_service.full_profile_not_served_here");
    if(!r.cubaseProduct)return inert("identity_service.not_a_cubase_process");
    if(!makeDirectory(r))return inert("identity_service.mailbox_unavailable",(int)GetLastError());
    bridgeUseProfileLog(directory);   // R3-N4: this profile's own lifecycle log under hosts\<profile>\ (15's log unchanged)
    HMODULE pinned=nullptr;
    if(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_PIN,reinterpret_cast<LPCWSTR>(&identity_service::inert),&pinned))
        return inert("identity_service.module_pin_failed",(int)GetLastError());
    for(auto* reply:{&mainReply,&uiReply})if(reply->pending()){bridgeLog16("identity_service.reply_pending_discarded_start",(int)reply->error());reply->discard();}   // 15: never revived in another session
    discardLeftoverRequests();
    host=&r;thread=GetCurrentThreadId();active=true;owner=instance;
    timer=SetTimer(nullptr,0,50,tick);
    if(!timer){active=false;host=nullptr;owner=nullptr;return inert("identity_service.timer_failed",(int)GetLastError());}
    inertReason=nullptr;
#ifdef IDENTITY_SERVICE_READ_CHAIN
    // R2pre-N3: identity + self-check of the 16 read chain, once. Its result only enables or disables
    // operations; it never fails initialize and never stops the identity service.
    host16_read_chain::windowLifetime();
    host16_read_chain::startup(hostContext,r);
#else
    (void)hostContext;
#endif
    wake310::start();
    writeDiscovery();
    bridgeLog16(r.known()?"identity_service.started_identified_profile":"identity_service.started_unknown_host");
    return OK;
}
static void stop(){
    wake310::stop();
    if(timer){KillTimer(nullptr,timer);timer=0;}
#ifdef IDENTITY_SERVICE_READ_CHAIN
    host16_ui::stopCommand();
#endif
    if(directory[0])for(auto* reply:{&mainReply,&uiReply})if(reply->pending()){   // 15: one last attempt, then the delivery is given up
        const bool ui=reply==&uiReply;wchar_t output[1100],temp[1100];const auto id=reply->id();
        swprintf_s(output,L"%ls%ls",directory,ui?L"bridge-ui-response.json":L"bridge-response.json");swprintf_s(temp,L"%ls%ls",directory,ui?L"bridge-ui-response.tmp":L"bridge-response.tmp");
        if(reply->publish(temp,output))published("identity_service.reply_publish_recovered_stop",id,reply->attempts());
        else{bridgeLog16("identity_service.reply_pending_discarded_stop",(int)reply->error());reply->discard();}
    }
#ifdef IDENTITY_SERVICE_READ_CHAIN
    // 15 prepare_multi_bridge.py:2462, track-preset-native.inc:17: a running Create Track returns first. The timer has ended above.
    if(host16_media::deferStop(&stop)){bridgeLog16("identity_service.stop_deferred_active_request",0);return;}
#endif
    active=false;owner=nullptr;
#ifdef IDENTITY_SERVICE_READ_CHAIN
    host16_read_chain::windowLifetime();
    host16_read_chain::shutdown();
#endif
    if(directory[0]){wchar_t discovery[1100];swprintf_s(discovery,L"%lsbridge-host.json",directory);DeleteFileW(discovery);}
    bridgeLog16("identity_service.stopped");
}
}  // namespace identity_service
