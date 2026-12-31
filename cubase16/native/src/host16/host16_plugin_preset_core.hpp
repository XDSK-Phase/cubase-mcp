#pragma once
// ABI and stream used only by the public plug-in SDK read adapter (no Cubase addresses).
// Mirrors plugin-parameter-values-core.hpp, instrument-state-reader-native.inc and
// strip_state_stream.inc. Windows x64, COM-compatible TUID order.
#include <bcrypt.h>
#pragma comment(lib,"bcrypt.lib")
namespace host16_preset {
struct UnitInfo { int32_t id, parentUnitId; char16_t name[128]; int32_t programListId; };
struct ProgramListInfo { int32_t id; char16_t name[128]; int32_t programCount; };
static_assert(sizeof(UnitInfo) == 268, "VST3 UnitInfo layout");
static_assert(sizeof(ProgramListInfo) == 264, "VST3 ProgramListInfo layout");
struct Iid { unsigned char b[16]; };
constexpr Iid makeIid(uint32_t l1, uint32_t l2, uint32_t l3, uint32_t l4) {
    return Iid{{(unsigned char)(l1), (unsigned char)(l1 >> 8), (unsigned char)(l1 >> 16), (unsigned char)(l1 >> 24),
                (unsigned char)(l2 >> 16), (unsigned char)(l2 >> 24), (unsigned char)(l2), (unsigned char)(l2 >> 8),
                (unsigned char)(l3 >> 24), (unsigned char)(l3 >> 16), (unsigned char)(l3 >> 8), (unsigned char)(l3),
                (unsigned char)(l4 >> 24), (unsigned char)(l4 >> 16), (unsigned char)(l4 >> 8), (unsigned char)(l4)}};
}
constexpr Iid unitInfoIid = makeIid(0x3D4BD6B5, 0x913A4FD2, 0xA886E768, 0xA5EB92C1);
constexpr Iid midiMappingIid = makeIid(0xDF0FF9F7, 0x49B74669, 0xB63AB732, 0x7ADBF5E5);
constexpr Iid componentIid = makeIid(0xE831FF31, 0xF2D54301, 0x928EBBEE, 0x25697802);
constexpr Iid unknownIid = makeIid(0,0,0xC0000000,0x46);
constexpr Iid streamIid = makeIid(0xC3BF6EA2,0x30994752,0x9B6BF990,0x1EE33E9B);
constexpr int32_t notImplemented = static_cast<int32_t>(0x80004001u);
constexpr int32_t noInterface = static_cast<int32_t>(0x80004002u);
constexpr int32_t invalid = static_cast<int32_t>(0x80070057u);
constexpr size_t maxState = 16 * 1024 * 1024;
using Bytes = std::vector<unsigned char>;

// A borrowed IBStream during getState. A plugin retaining an extra reference never
// makes its in-progress data visible. Releasing the caller's reference from within
// getState is an error, not permission to delete a still-active object.
class Stream final {
    volatile LONG refs=1;
    bool borrowed=true, bad=false;
    size_t offset=0;
    Bytes bytes;
    int32_t reject() noexcept { bad=true; return invalid; }
    ~Stream()=default;
public:
    Stream()=default;
    Stream(const Stream&)=delete;
    Stream& operator=(const Stream&)=delete;
    virtual int32_t query(const unsigned char* iid,void** p) noexcept {
        if (!p || !iid) return reject();
        *p=nullptr;
        if (memcmp(iid,streamIid.b,16) && memcmp(iid,unknownIid.b,16)) return noInterface;
        addRef(); *p=this; return 0;
    }
    virtual uint32_t addRef() noexcept {return uint32_t(InterlockedIncrement(&refs));}
    virtual uint32_t release() noexcept {
        if (borrowed && refs==1) {bad=true;return 1;}
        const LONG r=InterlockedDecrement(&refs);
        if (r==0) delete this;
        return uint32_t(r);
    }
    virtual int32_t read(void* dst,int32_t n,int32_t* done) noexcept {
        if (done) *done=0;
        if (n<0 || (n && !dst) || offset>bytes.size()) return reject();
        const size_t count=(std::min)(bytes.size()-offset,size_t(n));
        if (count) memcpy(dst,bytes.data()+offset,count);
        offset+=count;
        if (done) *done=static_cast<int32_t>(count);
        return 0; // Short reads report the number of bytes, as in the 15 stream.
    }
    virtual int32_t write(void* src,int32_t n,int32_t* done) noexcept {
        if (done) *done=0;
        if (n<0 || (n && !src) || offset>maxState || size_t(n)>maxState-offset) return reject();
        if (!n) return 0;
        const size_t end=offset+size_t(n);
        if (end>bytes.size()) {
            try { bytes.resize(end); }
            catch (...) {return reject();}
        }
        memcpy(bytes.data()+offset,src,size_t(n));
        offset=end;
        if (done) *done=n;
        return 0;
    }
    virtual int32_t seek(int64_t by,int32_t origin,int64_t* out) noexcept {
        const int64_t base=origin==0 ? 0 : origin==1 ? int64_t(offset) : origin==2 ? int64_t(bytes.size()) : -1;
        if (base<0 || by< -base || by>int64_t(maxState)-base) return reject();
        offset=size_t(base+by);
        if (out) *out=int64_t(offset);
        return 0;
    }
    virtual int32_t tell(int64_t* out) noexcept {
        if (!out) return reject();
        *out=int64_t(offset);return 0;
    }
    // complete is meaningful only when DLL reported success. Clean E_NOTIMPL must
    // leave a previously empty stream both empty and at its initial position.
    bool take(Bytes& out, bool& pristine) noexcept {
        if (refs!=1 || bad) return false;
        pristine=bytes.empty() && !offset;
        out=std::move(bytes);return true;
    }
    void detach() noexcept { borrowed=false; release(); }
};
struct Sink {
    Stream* const stream=new Stream;
    Sink()=default;
    ~Sink(){stream->detach();}
    Sink(const Sink&)=delete;
    Sink& operator=(const Sink&)=delete;
};
inline bool digest(const Bytes& b,char (&out)[65]) {
    BCRYPT_ALG_HANDLE alg=nullptr; BCRYPT_HASH_HANDLE hash=nullptr;
    unsigned char d[32]={};
    const bool ok=BCryptOpenAlgorithmProvider(&alg,BCRYPT_SHA256_ALGORITHM,nullptr,0)>=0 &&
        BCryptCreateHash(alg,&hash,nullptr,0,nullptr,0,0)>=0 &&
        (b.empty() || BCryptHashData(hash,const_cast<unsigned char*>(b.data()),static_cast<ULONG>(b.size()),0)>=0) &&
        BCryptFinishHash(hash,d,sizeof(d),0)>=0;
    if (hash) BCryptDestroyHash(hash);
    if (alg) BCryptCloseAlgorithmProvider(alg,0);
    if (!ok) return false;
    constexpr char digits[]="0123456789abcdef";
    for (size_t i=0;i<sizeof(d);++i) {
        out[2*i]=digits[d[i]>>4]; out[2*i+1]=digits[d[i]&15];
    }
    out[64]=0; return true;
}
// Stream in bounded batches (no second large copy in the bridge).
inline void emitPayload(FILE* f,const Bytes& b) {
    constexpr char alphabet[]="ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    char buf[4096]; size_t at=0;
    fputc('"',f);
    for (size_t i=0;i<b.size();i+=3) {
        const bool two=i+1<b.size(),three=i+2<b.size();
        const unsigned v=(unsigned(b[i])<<16)|(two ? unsigned(b[i+1])<<8 : 0u)|(three ? b[i+2] : 0u);
        buf[at++]=alphabet[(v>>18)&63];buf[at++]=alphabet[(v>>12)&63];
        buf[at++]=two ? alphabet[(v>>6)&63] : '=';
        buf[at++]=three ? alphabet[v&63] : '=';
        if (at==sizeof(buf)) {fwrite(buf,1,at,f); at=0;}
    }
    if (at) fwrite(buf,1,at,f);
    fputc('"',f);
}
} // namespace host16_preset
