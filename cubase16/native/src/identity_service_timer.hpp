#pragma once
// R7-N8 (2026-12-18, review R6-V6 G2 and its note on reply write time). The identity service's timer-callback
// counters: written by identity_service::tick / serveMain / serveUi (host_minimal_service.inc), reported by the 16 read
// chain's diagnostic (host16_read_chain.inc, which is compiled before the service, hence this header). Built and
// offline-tested; NOT host-verified.
//
//   nested_ticks_refused  a tick that started while another tick of the same thread was still running (something
//                         below the outer tick pumped messages) returned at once: no request file read, no shared
//                         request buffer touched, no reply temp file opened, no read-chain tick (idle drop) run.
//   stale_guards_cleared  the guard flag was found set by a tick that is no longer on the stack (it did not return
//                         normally); the flag was cleared and the tick served.
//   previous_reply        timing of the last reply the service published (any lane), reported in the NEXT
//                         diagnostic because a reply cannot contain its own write time:
//                           handler_us  the dispatch (the operation's reads and its formatting; every write of the
//                                       reply goes into a static stdio buffer, so no file write happens here);
//                           write_us    fclose (the reply's file write, in one piece) + MoveFileExW (publication);
//                           serve_us    request-file open to publication: all the time the request held the host's
//                                       UI thread. An observation's own `elapsed_us` covers its walk only.
#include <windows.h>
#include <stdio.h>
namespace identity_service_timer {
struct ReplyTiming {
    bool valid = false, published = false; const char* lane = nullptr;
    unsigned long long id = 0, bytes = 0, handlerUs = 0, writeUs = 0, serveUs = 0;
};
struct Counters { unsigned long long ticks = 0, nestedRefused = 0, staleGuardsCleared = 0; ReplyTiming last; };
static Counters counters;
// R30. Same single UI-thread writer as counters.last. No acquisition, allocation, IO or new timer.
struct Recent {
    struct Sample {
        unsigned long long id, tick, serve, handler, publication;
        bool published, ui;
    };
    static constexpr unsigned cap = 64;
    Sample data[cap]{};
    unsigned used = 0, next = 0;
    void put(const ReplyTiming& r, unsigned long long tick) noexcept {
        if (next >= cap || used > cap) { next=0; used=0; }
        data[next] = {r.id, tick, r.serveUs, r.handlerUs, r.writeUs, r.published, r.lane && r.lane[0]=='u'};
        next = (next + 1u) % cap;
        if (used < cap) ++used;
    }
    const Sample& at(unsigned ordinal) const noexcept {
        return data[(next+cap-used+ordinal)%cap];
    }
    void print(FILE* f) const {
        if (!used || used > cap || next >= cap) return;
        fputs(",\"recent_columns\":[\"id\",\"tick\",\"serve_us\",\"handler_us\",\"write_us\",\"published\",\"lane\"],\"recent\":[",f);
        for (unsigned i=0;i<used;++i) {
            const auto& v=at(i);
            fprintf(f,"%s[%llu,%llu,%llu,%llu,%llu,%s,\"%s\"]",i?",":"",v.id,v.tick,v.serve,v.handler,v.publication,
                    v.published?"true":"false",v.ui?"ui":"main");
        }
        fputc(']',f);
    }
};
static Recent recent;

static unsigned long long now() { LARGE_INTEGER t{}; QueryPerformanceCounter(&t); return static_cast<unsigned long long>(t.QuadPart); }
static unsigned long long micros(unsigned long long from, unsigned long long to) {
    static LARGE_INTEGER f{};
    if (!f.QuadPart) QueryPerformanceFrequency(&f);
    return (f.QuadPart && to >= from) ? (to - from) * 1000000ull / static_cast<unsigned long long>(f.QuadPart) : 0ull;
}
static void record(const char* lane, unsigned long long id, long long bytes, unsigned long long t0, unsigned long long t1, unsigned long long t2,
                   unsigned long long t3, bool published) {
    ReplyTiming& r = counters.last;
    r.valid = true; r.published = published; r.lane = lane; r.id = id; r.bytes = bytes > 0 ? static_cast<unsigned long long>(bytes) : 0ull;
    r.handlerUs = micros(t1, t2); r.writeUs = micros(t2, t3); r.serveUs = micros(t0, t3);
    recent.put(r,counters.ticks);
}
static void emit(FILE* f) {
    fprintf(f, "{\"ticks\":%llu,\"nested_ticks_refused\":%llu,\"stale_guards_cleared\":%llu,\"previous_reply\":", counters.ticks, counters.nestedRefused,
            counters.staleGuardsCleared);
    const ReplyTiming& r = counters.last;
    if (!r.valid) fputs("null", f);
    else fprintf(f, "{\"lane\":\"%s\",\"id\":%llu,\"bytes\":%llu,\"handler_us\":%llu,\"write_us\":%llu,\"serve_us\":%llu,\"published\":%s}",
                 r.lane ? r.lane : "", r.id, r.bytes, r.handlerUs, r.writeUs, r.serveUs, r.published ? "true" : "false");
    recent.print(f);
    fputs(",\"timing\":\"handler_us = dispatch (reads + formatting into a static stdio buffer); write_us = fclose (the file write) + MoveFileExW;"
          " serve_us = request file open to publication, all on the host UI thread; an observation's elapsed_us is its walk only\"}", f);
}
}  // namespace identity_service_timer
