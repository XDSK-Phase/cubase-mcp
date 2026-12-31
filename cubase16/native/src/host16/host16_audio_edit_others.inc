#pragma once
// 15 nonTargetSame (audio-event-geometry-frame.inc:333-335): the complete content of every audio event and MIDI Part the request does not
// name, compared before and after. The audio fields are those of 15 payloadSame / same (audio-event-payload.hpp:62-63), or of sameContent
// (:76-77) where 15 allows it: Cubase may have made the fade, curve and attribute objects anew. Memory only, no host call. Inside wr::ae.
// Differs from 15 (audio-event-geometry-frame.inc:190-193 refuses the request there): an audio event, a MIDI Part or an object on a music
// track that cannot be read completely stops no edit. Before and after, the tree still compares its identity, parent, class, name and times;
// its content is not compared and the reply names it. What could be read before and no longer can is a change.
// Also differs: fingerprints are kept instead of whole frames; the selected bit is Cubase's view and is left out.
enum class OtherKind : uint8_t { Audio, Midi, Object };
struct OtherRow { uintptr_t object = 0; uint64_t raw = 0, exact = 0, content = 0; const char *kind = nullptr, *why = nullptr; OtherKind of = OtherKind::Audio; };   // why: not read completely
struct Others { host16_rows::Table<OtherRow> row; unsigned count = 0, audio = 0, midi = 0, unread = 0; bool read = false; };
static Others othersBefore, othersAfter, othersNow;   // the pending receipt uses the first two; no new edit starts while it is open
static Index otherAt;
static const Others* othersLast = nullptr;   // the last read of this request, for the reply
static bool addOther(Others& o, OtherRow& r, OtherKind of, const char* kind, const char* why) {
    if (!o.row.room(o.count + size_t{1})) return fail("complete_project_graph_allocation_failed");
    r.of = of; r.kind = kind; r.why = why; o.row[o.count++] = r; ++(why ? o.unread : of == OtherKind::Midi ? o.midi : o.audio); return true;
}
struct PairWatch {
    uintptr_t left, right, track;
    bool incoming(const ac::Frame& f) const {
        if (f.raw.object == left || f.raw.object == right) return false;
        for (int i = 0; i < f.attributes; ++i) {
            const auto& a = f.attribute[i];
            if ((a.key == ac::kLinkNext || a.key == ac::kLinkPrevious) &&
                (a.raw == left || a.raw == right)) return true;
        }
        return false;
    }
};
static const char* audioOther(uintptr_t object, uintptr_t track, OtherRow& o, const PairWatch* pair = nullptr) {
    static ac::Frame f; memset(&f, 0, sizeof(f)); o = OtherRow{}; o.object = object;
    ac::scope::Raw& r = f.raw; r.object = object; r.event = object + ttp::kGeneric; r.track = track;
    if (!rdv(object, f.vt) || !rdv(object + ttp::kOwner, r.owner) || !ac::scope::rawFields(r, Reader{})) return "native_audio_fields_unavailable";
    wc::Fnv raw; ac::otherFields(raw, f); o.raw = raw.h;
    const char* const outer = failed; failed = nullptr; const char* why = nullptr;
    ac::scope::Raw again = r;
    if (!readFade(r.fadeIn, 0, f.fade[0]) || !readFade(r.fadeOut, 1, f.fade[1]) || !readOwnText(object + 0xa8, f.text) || !readAttributes(f)) why = failure();
    else if (!ac::scope::rawFields(again, Reader{}) || !ac::scope::same(r, again)) why = "audio_event_changed_between_its_getters";
    failed = outer;
    if (pair && !why && pair->incoming(f)) return "another_audio_event_links_to_the_crossfade";
    wc::Fnv exact, content; ac::otherContent(exact, f, true); ac::otherContent(content, f, false); o.exact = exact.h; o.content = content.h; return why;
}
static const char* midiOther(uintptr_t object, uintptr_t track, const double* geometry, OtherRow& o) {   // the reader of the Part edits
    mr::DirPart part{}; pm::Item item{}; o = OtherRow{}; o.object = object;
    const char* why = concretePart(object, track, geometry, part, item, false, true);
    if (why && item.id) {   // every event was read. 15 compares no attribute list of a MIDI event, so one that is unknown here is no reason
        for (unsigned i = 0; i < item.count; ++i) {
            mr::MRow& r = mr::midiRows()[i];
            if (r.attrWhy) { wc::Fnv h; h.bytes(r.attrWhy, strlen(r.attrWhy)); r.attrHash = h.h; r.attrWhy = nullptr; }
        }
        why = mr::contentToken(item.id, part.data, part.start, part.offset, part.length, mr::midiRows(), item.count, item.music);
    }
    o.raw = part.data; o.exact = o.content = item.music; return why;
}
// Of the tree readTree just walked, in the scope of 15 walk() (audio-event-geometry-frame.inc:133-139, 154-193).
static bool readOthers(Others& o, const PairWatch* pair = nullptr) {   // false: no memory for the rows
    o.row.restart(); o.count = o.audio = o.midi = o.unread = 0; o.read = false; othersLast = &o;
    const tr::Snapshot& s = tr::snaps[1]; OtherRow r{}; bool begun = false;
    for (unsigned n = 1; n < s.count && n < tr::kMaxNodes; ++n) {
        const tr::TNode& x = tr::nodeAt(s, n);
        if (x.kind == tr::Kind::Track || x.trackSlot || x.kind == tr::Kind::Root) continue;
        const tr::TNode& k = tr::nodeAt(s, tr::parentIndex(x));
        const bool known = x.kind == tr::Kind::Element && x.cls >= 0; const ttp::Elem e = known ? ttp::kElementClasses[x.cls].elem : ttp::Elem::Marker;
        if (pair && !known && pair->track == k.obj) return fail("unresolved_crossfade_track_peer");
        if (known && e == ttp::Elem::AudioEvent) {
            const char* const why = audioOther(x.obj, k.obj, r, pair);
            if (pair && why && (pair->track == k.obj || !strcmp(why, "another_audio_event_links_to_the_crossfade")))
                return fail(why);
            if (!addOther(o, r, OtherKind::Audio, "audio_event", why)) return false;
        } else if (known && e == ttp::Elem::MidiPart) {
            const char* why = begun && !mr::identityMismatch ? nullptr : beginPartContent(); begun = true; r = OtherRow{}; r.object = x.obj;
            if (!why) why = x.geometry ? midiOther(x.obj, k.obj, x.g, r) : "part_geometry_unreadable";
            if (!addOther(o, r, OtherKind::Midi, "midi_part", why)) return false;
        } else {   // music tracks hold nothing else on 15 (musicTrackClass, :136-139, :193); other tracks may
            if (!pair && known && e==ttp::Elem::AudioPart && job.parts) {
                unsigned i=0; while (i<job.parts && job.part[i].object!=x.obj) ++i;
                if (i<job.parts) continue;
            }
            if (k.cls < 0 || !*ttp::kTrackClasses[k.cls].kind15) continue;
            r = OtherRow{}; r.object = x.obj;
            if (!addOther(o, r, OtherKind::Object, known ? ttp::kElementClasses[x.cls].kind15 : "unknown_class", "the_events_inside_it_cannot_be_compared")) return false;
        }
    }
    return o.read = true;
}
// Additions and removals are the tree's business (treeEffect); targets are compared by their own frames.
static const char* othersDiffer(const Others& b, const Others& a, bool content) {
    if (!b.read || !a.read) return "other_events_unreadable";
    otherAt.clear(); for (unsigned i = 0; i < a.count; ++i) otherAt.put(a.row[i].object, i);
    targetAt.clear(); for (unsigned i = 0; i < job.targets; ++i) targetAt.put(job.target[i].id - ttp::kGeneric, i);
    for (unsigned i = 0; i < b.count; ++i) {
        const OtherRow& x = b.row[i]; const bool midi = x.of == OtherKind::Midi;
        if (x.why || (!midi && targetAt.at(x.object) >= 0)) continue;
        const int at = otherAt.at(x.object);
        if (at < 0) return midi ? "a_midi_part_disappeared" : "another_audio_event_disappeared";
        const OtherRow& y = a.row[at];
        if (y.why) return midi ? "a_midi_part_can_no_longer_be_read" : "another_audio_event_can_no_longer_be_read";
        const bool equal = x.exact == y.exact || (content && x.content == y.content);
        if (x.raw != y.raw || !equal)
            return midi ? "the_content_of_a_midi_part_changed" : "the_content_of_another_audio_event_changed";
    }
    return nullptr;
}
static bool othersAre(const Others& want) {   // around an undo: 15 takes equal content there (audio-event-geometry-operation.inc:306, 310)
    if (!readOthers(othersNow)) return false;
    const char* why = othersDiffer(want, othersNow, true); return !why || fail(why);
}
static void emitOthers(FILE* f) {
    const Others& o = othersBefore; const unsigned direct=job.targets-job.children, named=o.audio<direct?o.audio:direct;
    fprintf(f, ",\"other_content_compared\":{\"audio_events\":%u,\"midi_parts\":%u}", o.audio - named, o.midi);
}
static void emitUnread(FILE* f) {   // what the last read of this request could not compare
    if (!othersLast || !othersLast->unread) return;
    const Others& o = *othersLast; unsigned listed = 0;
    fprintf(f, ",\"objects_not_compared\":%u,\"not_compared\":[", o.unread);
    for (unsigned i = 0; i < o.count && listed < 64; ++i) {
        const OtherRow& x = o.row[i]; if (!x.why) continue;
        fprintf(f, "%s{\"event_ref\":\"%llx\",\"kind\":", listed++ ? "," : "", static_cast<unsigned long long>(x.object + ttp::kGeneric)); js(f, x.kind);
        fputs(",\"why\":", f); js(f, x.why); fputc('}', f);
    }
    fputc(']', f);
}
