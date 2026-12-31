#pragma once
// P6: source-typed data reads only. Mirrors unified-track-channel-config.hpp:7-30,
// including ordering, channel layouts, first equal native position set, and scope token.
#include "host16_track_management_core.hpp"
namespace host16_track_management {
static constexpr unsigned kLayouts=97;
static constexpr uintptr_t kSpeakerStart=0x54e2f20, kSpeakerEnd=0x54e4150;
static_assert(kSpeakerStart+0x30*kLayouts==kSpeakerEnd,"registry geometry changed");
struct Speaker {
    int32_t id;
    unsigned length,count;
    uint16_t label[128];
    int32_t codes[64];
};
struct Catalog { Speaker rows[kLayouts]; };
inline bool kind(const char* p, ScopeRoot& id,const char*& type) {
    if (!root(p,id) || !take(p,":kind=")) return false;
    type=p;
    return !strcmp(p,"group") || !strcmp(p,"fx") || !strcmp(p,"audio");
}
template<class Read> inline bool catalog(uintptr_t base,Read read,Catalog& c) {
    if (base>UINTPTR_MAX-kSpeakerEnd) return false;
    for (unsigned i=0;i<kLayouts;++i) {
        const uintptr_t p=base+kSpeakerStart+0x30ULL*i;
        Speaker& s=c.rows[i];
        uintptr_t label=0,beg=0,end=0;
        if (!read(p,&s.id,4) || !read(p+8,&label,8) || !read(p+0x18,&beg,8) ||
            !read(p+0x20,&end,8) || !label || label>UINTPTR_MAX-sizeof(s.label) ||
            end<beg || (end-beg)%4 || end-beg>sizeof(s.codes)) return false;
        s.length=0;
        for (unsigned j=0;j<128;++j) {
            if (!read(label+2ULL*j,&s.label[j],2)) return false;
            if (!s.label[j]) break;
            ++s.length;
        }
        if (!s.length || s.length>=128) return false;
        s.count=static_cast<unsigned>((end-beg)/4);
        if (s.count && (!beg || !read(beg,s.codes,s.count*4))) return false;
        for (unsigned k=0;k<i;++k) if (s.id==c.rows[k].id) return false;
    }
    return true;
}
inline bool sameCatalog(const Catalog& a,const Catalog& b) {
    for (unsigned i=0;i<kLayouts;++i) {
        const Speaker& x=a.rows[i]; const Speaker& y=b.rows[i];
        if (x.id!=y.id || x.count!=y.count || x.length!=y.length || x.count>64 || x.length>=128 ||
            memcmp(x.label,y.label,x.length*2) || memcmp(x.codes,y.codes,x.count*4)) return false;
    }
    return true;
}
inline uint64_t configurationToken(const Catalog& c,const ScopeRoot& scope) {
    uint64_t h=14695981039346656037ull;
    auto add=[&](uint64_t x) { for (unsigned i=0;i<8;++i) { h^=static_cast<unsigned char>(x>>(8*i)); h*=1099511628211ull; } };
    add(scope.pid); add(scope.root); add(1);
    for (const auto& s:c.rows) {
        add(static_cast<uint32_t>(s.id)); add(s.length);
        for (unsigned j=0;j<s.length;++j) add(s.label[j]);
        add(s.count);
        for (unsigned j=0;j<s.count;++j) add(static_cast<uint32_t>(s.codes[j]));
    }
    return h;
}
inline bool sameLayout(const Speaker& a,const Speaker& b) {
    if (a.count!=b.count || a.count>64) return false;
    // Match as a multiset; the registry also has aliases with permuted codes.
    uint64_t used=0;
    for (unsigned k=0;k<a.count;++k) {
        unsigned j=0;
        for (;j<b.count;++j) if (!(used&(1ull<<j)) && b.codes[j]==a.codes[k]) { used|=1ull<<j; break; }
        if (j==b.count) return false;
    }
    return true;
}
inline bool choice(const Catalog& c,unsigned at,bool audio) {
    if (at>=kLayouts) return false;
    const auto& s=c.rows[at];
    if (s.id<0 || !s.count || s.count>64) return false;
    if (audio && !((s.id==0 && s.count==1 && s.codes[0]==0) ||
                   (s.id==1 && s.count==2 && s.codes[0]==1 && s.codes[1]==2))) return false;
    for (unsigned j=0;j<at;++j) if (sameLayout(c.rows[j],s)) return false;
    return true;
}
} // namespace host16_track_management
