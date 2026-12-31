// Optional scope of a mixer operation the caller addressed by PROJECT TRACK.
// The client's hex path is comparison data only. Walk the indicated lists from
// the active root, not the content tree, names, selected tracks or other folders.
// Nodes below are local to one guarded dispatch, never a cross-request cache.
struct TrackMixScope {
    uintptr_t root=0;
    unsigned depth=0;
    uintptr_t refs[tr::kMaxDepth]{}, nodes[tr::kMaxDepth]{};

    // Preserve the original canonical grammar, including all field-specific
    // suffixes. The suffix is terminal for the field, volume and solo setters,
    // their mode-g read, and scoped slot inspection / switch operations.
    // A malformed suffix cannot become unscoped.
    bool split(const char*& op, char (&plain)[513]) {
        static constexpr char marker[]=":source_track=";
        const char* at=strstr(op,marker);
        if (!at) return true;
        const auto size=static_cast<size_t>(at-op);
        if (!size || size>=sizeof(plain)) return false;
        memcpy(plain,op,size); plain[size]=0;
        const char* q=at+sizeof(marker)-1;
        auto hex=[&](uintptr_t& id) {
            if (*q=='0') return false;
            const auto digits=strspn(q,"0123456789abcdef");
            if (!digits || digits>16) return false;
            id=0;
            for(size_t i=0;i<digits;++i) {
                const unsigned c=static_cast<unsigned char>(*q++);
                id=(id<<4)+(c<='9'?c-'0':c-'a'+10u);
            }
            return true;
        };
        if (!hex(root) || *q++!='/') return false;
        do {
            if (depth==tr::kMaxDepth || !hex(refs[depth])) return false;
            for(unsigned i=0;i<depth;++i) if(refs[i]==refs[depth]) return false;
            ++depth;
            if (!*q) break;
            if (*q++!='.') return false;
        } while(true);
        op=plain;
        return true;
    }

    uintptr_t ref() const {return depth?refs[depth-1]:0;}
    void emit(FILE* f,bool ok) const {
        if (depth) fprintf(f,",\"source_track_ref\":\"%llx\",\"source_track_verified\":%s",
                          static_cast<unsigned long long>(ref()),jb(ok));
    }

    // First lookup follows the live sibling chain as tr::walk does. Across
    // Begin/Set/End recheck the anchored object's owner, parent and both links.
    bool locate(unsigned k,uintptr_t parent) {
        namespace tp = host16_tracks;
        uintptr_t list=0,first=0,last=0;
        if (!rdv(parent+tp::kContainer,list) || !mr::heapObject(list) ||
            !tr::vtIs(list,0,tp::kTrackListVt,tp::kTrackListClass,0) ||
            !rdv(list+tp::kListFirst,first) || !first || !rdv(list+tp::kListLast,last) || !last) return false;
        const bool held=nodes[k]!=0;
        uintptr_t at=held?nodes[k]:first, prev=0;
        for(unsigned i=0;at && i<tr::kMaxPerList;++i) {
            tr::LinkHead link{};
            if (!mr::heapObject(at) || !rd(at,&link,sizeof(link)) || link.owner!=list ||
                (!held && link.prev!=prev) || ((at==first)!=(link.prev==0)) || ((at==last)!=(link.next==0))) return false;
            if (at+tp::kGeneric==refs[k]) {
                uintptr_t neighbor=0;
                if ((link.prev && (!mr::heapObject(link.prev) || !rdv(link.prev+tp::kNext,neighbor) || neighbor!=at)) ||
                    (link.next && (!mr::heapObject(link.next) || !rdv(link.next+tp::kPrev,neighbor) || neighbor!=at))) return false;
                const int cls=tr::trackClassOf(at,link.vt);
                if (cls<0 || (k+1<depth && tp::kTrackClasses[cls].kids!=tp::Kids::TrackList)) return false;
                nodes[k]=at;
                return true;
            }
            if (held) return false;
            prev=at; at=link.next;
        }
        return false;
    }

    // Called inside the existing guarded read/submit window. The wire path
    // never grants a new kind of join or permits a mismatching owner.
    bool agrees(uintptr_t active,const mx::MixRoot& live,uintptr_t channel) {
        if (!depth) return true;
        if (root!=active || root!=mx::handlesRoot || root<=cg::kRootInPrimary || !channel) return false;
        tr::identityMismatch=false; tr::identityWhy=nullptr; tr::verdictCount=0;
        if (!tr::pinsOk() || mx::ownerPins()) return false;
        const uintptr_t primary=root-cg::kRootInPrimary;
        for (unsigned i=0;i<depth;++i) if (!locate(i,i?nodes[i-1]:primary)) return false;
        const auto track=nodes[depth-1];
        mx::MixJoin j{};
        const bool registered=mx::observedOwner(track,live,j);
        const bool lanes=host16_automation_structure::now().trackJoin;
        if (j.error || (!registered && !lanes) || tr::identityMismatch) return false;
        j.node=track;
        return !mx::ownerResult(mx::ownerCheck(j,live,primary,lanes)) && !mx::mismatch && j.primary==channel;
    }
    bool readScope(const mx::MixRoot& live,uintptr_t channel) {
        if (!depth) return true;
        static Registry g;
        return guardedRegistry(g) && agrees(g.activeRoot,live,channel);
    }
};
