#pragma once
// P9. Only the 15 public inspect grammars. Inputs label objects already found by a trusted walk.
// No native raw geometry field is interpreted as PPQ, seconds or samples.
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <math.h>
namespace host16_audio_scope {
enum class Mode : unsigned char { Properties, Single, Bounds, Placement };
struct Key { uintptr_t id, track; const char* path; unsigned depth; };
struct Scope { uint32_t pid; uintptr_t root; Mode mode; unsigned count; };
inline bool take(const char*& p,const char* what) {
    const size_t n=strlen(what);
    if (!p || strncmp(p,what,n)) return false;
    p+=n; return true;
}
template<class T> inline bool number(const char*& p,unsigned base,T& value) {
    if (!p || !*p) return false;
    const char* first=p; T v=0;
    for (;;++p) {
        const unsigned d=*p>='0' && *p<='9' ? *p-'0' : *p>='a' && *p<='f' ? *p-'a'+10 : 16;
        if (d>=base) break;
        if ((p!=first && *first=='0') || v>(static_cast<T>(~T{0})-d)/base) return false;
        v=static_cast<T>(v*base+d);
    }
    value=v; return p!=first;
}
inline bool path(const char*& p,Key& key) {
    key.path=p;
    do {
        uint32_t index=0;
        if (++key.depth>64 || !number(p,10,index) || index>=(1u<<22)) return false;
    } while (take(p,"."));
    return key.depth>=2;
}
inline bool samePath(const Key& k,const uint32_t* indices,unsigned n) {
    if (k.depth!=n) return false;
    const char* p=k.path;
    for (unsigned i=0;i<n;++i) {
        uint32_t at=0;
        if ((i && !take(p,".")) || !number(p,10,at) || at!=indices[i]) return false;
    }
    return true;
}
template<unsigned N> struct Query {
    // This is the existing per-walk node bound, not a new lower per-operation item limit.
    static_assert(N>0 && !(N&(N-1)),"index table power of two");
    Scope scope;
    bool clipPage;
    Key keys[N];
    unsigned slot[N*2];
    unsigned matched[N]; // matched tree indices in the same path order as 15
    unsigned entry(uintptr_t id) const {
        unsigned i=static_cast<unsigned>((id ^ (id>>19) ^ (id>>39))*0x9e3779b97f4a7c15ull>>(64-logSlots()));
        while (slot[i] && keys[slot[i]-1].id!=id) i=(i+1)&(2*N-1);
        return i;
    }
    static constexpr unsigned logSlots() {
        unsigned n=N,k=1; while(n>1) { ++k;n>>=1; } return k;
    }
    bool parse(const char* p,bool property) {
        clipPage=false; scope={}; memset(slot,0,sizeof(slot));
        if (!take(p,"expected_pid=") || !number(p,10,scope.pid) || !scope.pid ||
            !take(p,":expected_root=") || !number(p,16,scope.root) || !scope.root) return false;
        if (property) scope.mode=Mode::Properties;
        else if (take(p,":bounds=")) scope.mode=Mode::Bounds;
        else if (take(p,":placement=")) scope.mode=Mode::Placement;
        else scope.mode=Mode::Single;
        do {
            if (scope.count>=N) return false;
            Key& k=keys[scope.count]; k=Key{};
            if (scope.mode==Mode::Bounds || scope.mode==Mode::Placement) {
                if (!path(p,k) || !take(p,"@") || !number(p,16,k.track) || !k.track || !take(p,"@")) return false;
            } else {
                if (!property && (!take(p,":event_path=") || !path(p,k))) return false;
                if (!take(p,":event_id=")) return false;
            }
            if (!number(p,16,k.id) || !k.id) return false;
            const unsigned i=entry(k.id);
            if (slot[i]) return false;
            slot[i]=++scope.count;
        } while (scope.mode==Mode::Bounds && take(p,","));
        if (scope.mode==Mode::Bounds && take(p,":clip_frame=1")) clipPage=true;
        return !*p;
    }
    template<class Tree> const char* resolve(const Tree& tree,bool checking) {
        unsigned count=0;
        if (!tree.size() || tree.size()>N) return "audio_tree_unavailable";
        for (unsigned i=1;i<tree.size();++i) {
            const unsigned found=slot[entry(tree.ref(i))];
            if (!found) continue;
            const Key& k=keys[found-1];
            if (!tree.directAudio(i)) return "direct_MAudioEvent_on_audio_track_required";
            if (k.track && tree.parentRef(i)!=k.track) return "audio_parent_track_identity_changed";
            if (k.depth) {
                uint32_t a[64]{};
                if (!tree.pathAt(i,a,k.depth) || !samePath(k,a,k.depth))
                    return "audio_event_path_or_identity_changed";
            }
            if (count>=scope.count || (checking && matched[count]!=i)) return "audio_scope_changed_during_read";
            if (!checking) matched[count]=i;
            ++count;
        }
        return count==scope.count ? nullptr : "requested_audio_event_not_found";
    }
};
struct Raw {
    uintptr_t event,object,track,owner,clip,model,fadeIn,fadeOut,attributes;
    double start,length,offset,snap;
    uint32_t flags,priorityStart,priorityEnd;
    float gain;
    uint16_t audioFlags;
    uint8_t byteA0;
};
template<class Read> inline bool rawFields(Raw& r,Read rd) {
    if (!r.object || r.object>UINTPTR_MAX-0xa8) return false;
    auto get=[&](uintptr_t off,auto& v){ return rd(r.object+off,&v,sizeof(v)); };
    return get(0x28,r.attributes) && get(0x30,r.flags) && get(0x48,r.clip) &&
        get(0x50,r.model) && get(0x58,r.gain) && get(0x60,r.start) && get(0x68,r.length) &&
        get(0x70,r.offset) && get(0x78,r.snap) && get(0x80,r.priorityStart) &&
        get(0x84,r.priorityEnd) && get(0x88,r.audioFlags) && get(0x90,r.fadeIn) &&
        get(0x98,r.fadeOut) && get(0xa0,r.byteA0);
}
inline bool valid(const Raw& v) {
    return v.object && v.object<UINTPTR_MAX-0x20 && v.event==v.object+0x20 && v.owner && v.track &&
        isfinite(v.start) && isfinite(v.length) && v.length>0 && isfinite(v.offset) && isfinite(v.snap) &&
        isfinite(v.gain) && v.gain>=0;
}
template<class T> inline bool sameBits(const T& a,const T& b) { return memcmp(&a,&b,sizeof(T))==0; }
inline bool same(const Raw& a,const Raw& b) {
    return a.event==b.event && a.object==b.object && a.track==b.track && a.owner==b.owner &&
        a.clip==b.clip && a.model==b.model && a.fadeIn==b.fadeIn && a.fadeOut==b.fadeOut &&
        a.attributes==b.attributes && a.flags==b.flags && a.audioFlags==b.audioFlags && a.byteA0==b.byteA0 &&
        a.priorityStart==b.priorityStart && a.priorityEnd==b.priorityEnd && sameBits(a.gain,b.gain) &&
        sameBits(a.start,b.start) && sameBits(a.length,b.length) && sameBits(a.offset,b.offset) && sameBits(a.snap,b.snap);
}
inline bool muted(const Raw& v) { return (v.flags&2)!=0; }
inline double gainDb(const Raw& v) { return 20.0*log10(static_cast<double>(v.gain)); } // only for gain>0
struct Text {
    uintptr_t vtable,data;
    uint32_t flags,count;
    bool wide;
    uint16_t units[4096];
    const char* reason;
};
template<class Read> inline const char* ownText(uintptr_t field,uintptr_t expectedVt,Read read,Text& t) {
    t.count=0; t.wide=false;
    if (!field || field>UINTPTR_MAX-0x18 || !read(field,&t.vtable,8) || t.vtable!=expectedVt ||
        !read(field+8,&t.data,8) || !read(field+0x10,&t.flags,4)) return "audio_own_text_header_unavailable";
    const uint32_t n=t.flags&0x3fffffffu;
    t.wide=(t.flags&0x40000000u)!=0;
    const size_t bytes=n*(t.wide ? 2ull:1ull);
    if (n>4096 || (n && (!t.data || t.data>UINTPTR_MAX-bytes))) return "audio_own_text_storage_unavailable";
    if (n && !read(t.data,t.units,bytes)) return "audio_own_text_content_unavailable";
    uintptr_t v=0,d=0; uint32_t f=0;
    if (!read(field,&v,8) || !read(field+8,&d,8) || !read(field+0x10,&f,4) ||
        t.vtable!=v || d!=t.data || t.flags!=f) return "audio_own_text_header_changed";
    if (!t.wide) {
        const auto* narrow=reinterpret_cast<const unsigned char*>(t.units);
        for (unsigned i=n;i>0;--i) {
            const unsigned char ch=narrow[i-1];
            if (ch>=128) return "audio_own_text_narrow_encoding_unverified";
            t.units[i-1]=ch;
        }
    }
    for (unsigned i=0;i<n;++i) {
        const uint16_t ch=t.units[i];
        if (!ch) return "audio_own_text_embedded_nul";
        if (ch>=0xd800 && ch<=0xdbff) {
            if (++i>=n || t.units[i]<0xdc00 || t.units[i]>0xdfff) return "audio_own_text_invalid_UTF16";
        } else if (ch>=0xdc00 && ch<=0xdfff) return "audio_own_text_invalid_UTF16";
    }
    t.count=n;
    return nullptr;
}
inline bool equalText(const Text& a,const Text& b) {
    if (a.reason || b.reason) return a.reason && b.reason && !strcmp(a.reason,b.reason) && a.flags==b.flags && a.data==b.data;
    return a.vtable==b.vtable && a.data==b.data && a.flags==b.flags && a.count==b.count &&
           a.count<=4096 && !memcmp(a.units,b.units,a.count*2);
}

struct Descriptor { uint32_t kind; uintptr_t provider; uint64_t payload; };
struct Witness { uintptr_t event,owner; Descriptor base,originDesc; double origin; };
inline bool equalDescriptors(const Descriptor& a,const Descriptor& b) {
    return a.kind==b.kind && a.provider==b.provider && a.payload==b.payload;
}
inline bool validContext(const Witness& w,const Raw& e) {
    return w.event && w.event==e.track && w.owner && w.owner==e.owner && w.base.kind==0 &&
           w.base.provider && equalDescriptors(w.base,w.originDesc) && isfinite(w.origin);
}
inline bool joinsTempoOwner(uintptr_t activeTrack, uintptr_t declaredProvider) {
    return activeTrack && activeTrack<=UINTPTR_MAX-0x1a8 && declaredProvider==activeTrack+0x1a8;
}
inline bool sameContext(const Witness& x,const Witness& y) {
    return x.owner==y.owner && x.event==y.event && equalDescriptors(x.base,y.base) &&
           equalDescriptors(x.originDesc,y.originDesc) && sameBits(x.origin,y.origin);
}
struct Timing { double start,length,end; };
inline bool valid(const Timing& s) {
    return isfinite(s.start) && isfinite(s.length) && isfinite(s.end) && s.length>0 && s.end>s.start;
}
struct Clip { int64_t frames; float rate; };
inline bool valid(const Clip& c) { return c.frames>0 && c.frames<(int64_t{1}<<40) && isfinite(c.rate) && c.rate>0; }
struct Record {
    Raw raw; Witness witness; Timing seconds; Clip clip;
};
inline bool sameRecord(const Record& a,const Record& b,bool timing,bool clip) {
    return same(a.raw,b.raw) &&
       (!timing || (sameContext(a.witness,b.witness) && sameBits(a.seconds.start,b.seconds.start) &&
                    sameBits(a.seconds.end,b.seconds.end) && sameBits(a.seconds.length,b.seconds.length))) &&
       (!clip || (a.clip.frames==b.clip.frames && sameBits(a.clip.rate,b.clip.rate)));
}
struct Options { bool timing,clip; };
// One pass over all selected events in tree order. One context per contiguous parent,
// never one per event. A failed item invalidates the projection. Leases are dropped by
// the caller as well when a native exception crosses this boundary. No retries.
template<unsigned N,class Env> inline const char* pass(Query<N>& q,Record (&out)[N],Text& name,Text& scratch,
                                                     Env& env,Options opts,bool checking,unsigned& at) {
    if (!q.scope.count || q.scope.count>N) return "audio_request_missing";
    if (const char* why=env.start()) return why;
    if (const char* why=q.resolve(env,checking)) return why;
    const bool own=q.scope.mode==Mode::Single;
    const char* error=nullptr;
    uintptr_t track=0;
    for (unsigned i=0;i<q.scope.count;++i) {
        at=i;
        Record r{}; const unsigned n=q.matched[i];
        if ((error=env.read(n,r.raw,own?&scratch:nullptr))!=nullptr) break;
        if (!valid(r.raw)) { error="nonfinite_or_invalid_native_audio_fields"; break; }
        if (r.raw.event!=env.ref(n)) { error="audio_reference_changed"; break; }
        if (own) {
            if (checking && !equalText(name,scratch)) { error="audio_own_text_changed"; break; }
            if (!checking) name=scratch;
        }
        if (opts.timing) {
            if (r.raw.track!=track) {
                if (track && (error=env.drop())!=nullptr) { track=0; break; }
                track=0;
                if ((error=env.acquire(n,r.raw))!=nullptr) break;
                track=r.raw.track;
            }
            if ((error=env.context(n,r.raw,r.witness))!=nullptr) break;
            if (!validContext(r.witness,r.raw)) { error="qualified_parent_project_seconds_context_required";break; }
            if ((error=env.times(n,r.raw,r.witness,r.seconds))!=nullptr) break;
            if (!valid(r.seconds)) { error="formal_audio_time_getter_failed";break; }
        }
        if (opts.clip) {
            if (!r.raw.clip) { error="audio_source_clip_missing";break; }
            if ((error=env.statistics(n,r.raw,r.clip))!=nullptr) break;
            if (!valid(r.clip)) { error="audio_clip_rate_or_length_unverified";break; }
        }
        if (opts.timing || opts.clip) {
            Raw check{};
            if ((error=env.read(n,check,nullptr))!=nullptr) break;
            if (!same(check,r.raw)) { error="audio_event_changed_between_its_getters";break; }
        }
        if (checking && !sameRecord(r,out[i],opts.timing,opts.clip)) { error="scoped_audio_snapshots_differ"; break; }
        if (!checking) out[i]=r;
    }
    if (track) if (const char* why=env.drop()) return why;
    if (error) return error;
    return env.finish();
}
} // namespace host16_audio_scope
