// R21 P9 extended audio census. Same two walks as geometry, only on
// fields=details. Read no file, serialize no event, call no host method.
// The additional evidence is deliberately NOT a writable geometry token.
// R20 E-audio/rows.json ev.copyCtor, ev.clip/model/gain/snap: copy layout
// 998/1000, 17/17/17. Pin the full accessor evidence in the active image.
namespace audio21 {
static bool layout() {
    unsigned char bytes[857];
    return mr::bytesAt(0x166a840,"10:c4f3fe2bf0e55f73220900b1682321c1665bf66397349d2db39683409551462c") &&
           rd(state.base + 0x166a840, bytes, sizeof(bytes)) && fnv64(bytes,sizeof(bytes))==0x71e8c7ffb14f6341ULL;
}
struct Stored {
    uintptr_t clip, model;
    float gain;
    uint32_t padding;
    double geometry[3], snap;
};
static_assert(sizeof(Stored)==56 && offsetof(Stored, gain)==0x10 && offsetof(Stored, geometry)==0x18 &&
              offsetof(Stored, snap)==0x30 && tp::kAudioStart==0x48+offsetof(Stored, geometry), "AudioEvent @48..7f");
struct Details {
    uintptr_t clip, model;
    double snap;
    float gain;
    bool read, clipKnown, modelKnown;
    bool same(const Details& y) const {
        return read==y.read && clipKnown==y.clipKnown && modelKnown==y.modelKnown &&
               clip==y.clip && model==y.model && !memcmp(&snap,&y.snap,sizeof(snap)) &&
               !memcmp(&gain,&y.gain,sizeof(gain));
    }
};
static Details saved[kMaxNodes]; // one bounded array, never on a host stack
static Details& at(unsigned i) { if (i >= kMaxNodes) i = 0; return saved[i]; }
static unsigned phase = 0;
static bool stable = true;
struct Scope {
    explicit Scope(bool on) { phase=on?1:0; stable=true; }
    ~Scope() { phase=0; }
    void second() const { if (phase==1) phase=2; }
};
static Details readStored(const TNode& n) {
    Details d{}; Stored raw{};
    if (rd(n.obj+0x48,&raw,sizeof(raw))) {
        if (n.geometry && memcmp(raw.geometry,n.g,sizeof(n.g))) stable=false;
        d.read=true; d.clip=raw.clip; d.model=raw.model; d.gain=raw.gain; d.snap=raw.snap;
        d.clipKnown=raw.clip && objectAddressOk(raw.clip) && vtIs(raw.clip,0,0x41b7698,".?AVPAudioClip@Steinberg@@",0);
        d.modelKnown=!raw.model || (objectAddressOk(raw.model) &&
                     vtIs(raw.model,0,0x41b6950,".?AVVolumeCurveDataNode@Steinberg@@",0));
    }
    return d;
}
static void sample(Snapshot& s,TNode& n) {
    if (!phase) return;
    const auto idx=static_cast<unsigned>(&n-s.nodes);
    if (idx>=kMaxNodes) { stable=false; return; }
    const Details d=readStored(n);
    if (phase==1) at(idx)=d;
    else if (!at(idx).same(d)) stable=false;
}
static void pointer(FILE* f,uintptr_t p,bool known) {
    if (known && p) fprintf(f,"\"%llx\"",static_cast<unsigned long long>(p));
    else fputs("null",f);
}
static void links(FILE* f, unsigned i) {
    const Details& d=at(i);
    fputs(",\"source_clip\":",f); pointer(f,d.clip,d.clipKnown);
    fputs(",\"auxiliary_model\":",f); pointer(f,d.model,d.modelKnown);
}
static void extra(FILE* f,unsigned i,bool start,bool end) {
    const Details& d=at(i);
    const bool gain=d.read && std::isfinite(d.gain) && d.gain>=0.0f;
    const bool snap=d.read && std::isfinite(d.snap);
    fputs(",\"gain_linear\":",f);
    if (gain) fprintf(f,"%.9g",static_cast<double>(d.gain)); else fputs("null",f);
    fputs(",\"gain_db\":",f);
    if (gain && d.gain>0.0f) fprintf(f,"%.12g",20.0*std::log10(static_cast<double>(d.gain))); else fputs("null",f);
    fputs(",\"snap_raw\":",f);
    if (snap) fprintf(f,"%.17g",d.snap); else fputs("null",f);
    fprintf(f,",\"details_status\":\"%s\",\"clip_identity_verified\":%s,\"model_identity_verified\":%s,\"timing_status\":\"%s\"",
            !d.read?"unavailable":gain && snap && d.clipKnown && d.modelKnown?"observed":"partial",
            jb(d.clipKnown), jb(d.modelKnown), (start && end)?"verified":start?"start_only":"unavailable");
}
} // namespace audio21
