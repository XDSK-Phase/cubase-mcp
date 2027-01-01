#pragma once
// P1. At most one request row per existing identity. Compare complete Part
// snapshots in native order; only a requested move may change an old ordinal.
static bool sameContent(const mr::MRow& a, const mr::MRow& b, bool allowPositionNoise = false, bool allowLengthNoise = false,
                        bool beforeZero = false, MidiDifference* first = nullptr) {
    auto mismatch = [first](const char* key, double expected = NAN, double actual = NAN) {
        if (first) first->record(key, expected, actual);
        return false;
    };
    if (a.kind != b.kind) return mismatch("kind", a.kind, b.kind);
    if (a.channel != b.channel) return mismatch("channel_zero_based", a.channel, b.channel);
    if (a.word != b.word) return mismatch(a.kind == midi_tick::Note ? "pitch" : "data1", a.word, b.word);
    if (!tickBits(a.norm, b.norm)) return mismatch(a.kind == midi_tick::Note ? "velocity_normalized" : "data2_normalized", a.norm, b.norm);
    if (a.hasLength != b.hasLength) return mismatch("has_length", a.hasLength, b.hasLength);
    if (a.muted != b.muted) return mismatch("muted", a.muted, b.muted);
    if (a.releaseByte != b.releaseByte) return mismatch("release_byte", a.releaseByte, b.releaseByte);
    if (!tickBits(a.releaseNorm, b.releaseNorm)) return mismatch("release_normalized", a.releaseNorm, b.releaseNorm);
    if (a.attrWhy || b.attrWhy) return mismatch("attributes_unreadable");
    if (a.attrHash != b.attrHash) return mismatch("attributes");
    if (a.expression != b.expression) return mismatch("note_expression", a.expression, b.expression);
    if (a.expressionOwner != b.expressionOwner) return mismatch("note_expression_owner");
    if (!mr::expr::same(a.nested,b.nested)) return mismatch("note_expression_contents");
    if (a.sysex != b.sysex) return mismatch("sysex", a.sysex, b.sysex);
    if (a.sysexCount != b.sysexCount) return mismatch("sysex_count", a.sysexCount, b.sysexCount);
    if (a.payloadWhy || b.payloadWhy) return mismatch("payload_unreadable");
    if (a.payloadHash != b.payloadHash) return mismatch("payload");
    if (a.curveWhy || b.curveWhy) return mismatch("curve_unreadable");
    if (!a.curve.same(b.curve)) {
        if (a.curve.shape != b.curve.shape)
            return mismatch("curve_shape", static_cast<int>(a.curve.shape), static_cast<int>(b.curve.shape));
        for (int i = 0; i < 3; ++i) if (memcmp(&a.curve.xyw[i], &b.curve.xyw[i], sizeof(float)))
            return mismatch(i == 0 ? "curve_x" : i == 1 ? "curve_y" : "curve_w", a.curve.xyw[i], b.curve.xyw[i]);
        return mismatch("curve");
    }
    if (!beforeZero && wc::crossedOrigin(b.local, a.local)) return mismatch("local", a.local, b.local);
    if (!tickBits(a.local, b.local) && !(allowPositionNoise && std::fabs(a.local - b.local) <= midi_time::noise))
        return mismatch("local", a.local, b.local);
    if (a.hasLength && !tickBits(a.length, b.length) && !(allowLengthNoise && std::fabs(a.length - b.length) <= midi_time::noise))
        return mismatch("length", a.length, b.length);
    return true;
}

static void projectFields(const wc::Row& r, mr::MRow& x) {
    namespace mt = midi_tick;
    if (r.hasNumber) x.word = static_cast<uint16_t>(r.number);
    if (r.hasValue) {
        if (x.kind == mt::Program) x.word = static_cast<uint16_t>(r.value);
        else x.norm = x.kind == mt::PitchBend ? wc::encode14(r.value) : wc::encode7(r.value);
    }
    if (r.hasChannel) x.channel = static_cast<int8_t>(r.channel);
    if (r.hasRelease) { x.releaseByte = r.release; x.releaseNorm = wc::encode7(r.release); }
    if (r.hasMute) x.muted = r.mute;
    if (r.hasTick) x.local = static_cast<double>(r.tick);
    if (r.hasLength) x.length = static_cast<double>(r.length);
    if (r.hasCurve) x.curve = r.curve;
    if (r.hex) {
        x.sysexCount = static_cast<int32_t>(r.hexCount);
        x.word = static_cast<uint16_t>(r.hexCount > 0xffff ? 0xffff : r.hexCount);
        wc::Fnv h;
        for (size_t i = 0; i < r.hexCount; ++i) {
            const uint8_t b = static_cast<uint8_t>(wc::nibble(r.hex[i * 2]) * 16 + wc::nibble(r.hex[i * 2 + 1])); h.add(b);
        }
        x.payloadHash = h.h;
    }
}
static bool samePartGeometry(const PartFrame& left, const PartFrame& right) {
    return left.cohort.complete == right.cohort.complete && left.binding.complete == left.cohort.complete &&
           right.binding.complete == right.cohort.complete && left.partId == right.partId && left.data == right.data && left.binding == right.binding && tickBits(left.origin, right.origin) &&
           tickBits(left.start, right.start) && tickBits(left.offset, right.offset) && tickBits(left.length, right.length);
}
// Only reached after *all* requested and unrequested MIDI rows matched.
// One actual note transition can explain at most one original lyric at its
// exact stored onset. A retained lyric needs no explanation. A deletion
// uses old==new, impossible for a real move. Never match by displayed tick.
struct ScoreStep305 {
    double from, to;
    bool operator<(const ScoreStep305& b) const {
        const int first=memcmp(&from,&b.from,sizeof(from));
        return first ? first<0 : memcmp(&to,&b.to,sizeof(to))<0;
    }
};
struct LyricDelta420 { unsigned oldIndex; int newIndex; };
static host16_rows::Table<LyricDelta420> lyricDelta420;
static void emitLyrics420(FILE* f, const Verdict& v) {
    if (!v.details420) return;
    const unsigned count=v.lyricsMoved305+v.lyricsDeleted305;
    fputs(",\"lyric_event_changes\":[",f);
    for (unsigned j=0;j<count;++j) {
        const auto row=lyricDelta420[j];
        const auto& old=scoreCapture305[0].rows[row.oldIndex];
        if (j) fputc(',',f);
        fprintf(f,"[\"%llx\",",static_cast<unsigned long long>(old.at+0x20));
        const double start=frames[0].clock.at(old.local);
        if (std::isfinite(start)) mr::emitTick(f,start); else fputs("null",f);
        if (row.newIndex<0) fputs(",null]",f);
        else {
            const double end=frames[1].clock.at(scoreCapture305[1].rows[row.newIndex].local);
            fputc(',',f);
            if (std::isfinite(end)) mr::emitTick(f,end); else fputs("null",f);
            fputc(']',f);
        }
    }
    fputc(']',f);
}
static bool followScore305(const EditReq& e, const PartFrame& before, const PartFrame& after,
                           const mr::MRow* a, const wc::IdIndex& afterById, wc::IdIndex& scratch, Verdict& v) {
    const auto& was=scoreCapture305[0];
    const auto& now=scoreCapture305[1];
    if (!was.complete || !now.complete || !was.count || was.count!=before.siblings303.count ||
        now.count!=after.siblings303.count || now.count>was.count) return false;

    static host16_rows::Table<ScoreStep305> steps;
    steps.restart();
    size_t allowed=0;
    for (size_t k=0;k<e.count;++k) {
        const auto& row=reqRows[k];
        const auto* target=resolved[k].target;
        if (row.inserting() || !target || target->kind!=midi_tick::Note) continue;
        double end=target->local;
        if (row.op!=wc::RowOp::Delete) {
            if (!row.hasTick) continue;
            const int pos=afterById.at(target->id);
            if (pos<0) return false;
            end=a[pos].local;
            if (tickBits(end,target->local)) continue;
        }
        if (!steps.room(allowed+1)) return false;
        steps[allowed++]={target->local,end};
    }
    if (!allowed || was.count-now.count>allowed) return false;
    // The ordinary verification pass has finished using its request index.
    scratch.clear();
    for (unsigned j=0;j<now.count;++j) if (!scratch.add(now.rows[j].at,j)) return false;
    int last=-1;
    size_t total=allowed;
    unsigned moved=0,deleted=0;
    lyricDelta420.restart();
    bool details420=true;
    for (unsigned i=0;i<was.count;++i) {
        const auto& old=was.rows[i];
        const int pos=scratch.at(old.at);
        double end=old.local;
        if (pos>=0) {
            const auto& cur=now.rows[pos];
            if (cur.type!=old.type || cur.muted!=old.muted) return false;
            if (tickBits(cur.local,old.local)) {
                // Stationary lyrics and all non-lyric score events retain
                // their original order, even when other lyrics cross them.
                if (pos<=last) return false;
                last=pos;
                continue;
            }
            end=cur.local;
            ++moved;
        } else ++deleted;
        if (old.type!=mr::mf::kLyricType || total-allowed>=allowed || !steps.room(total+1)) return false;
        if (details420) {
            const auto j=total-allowed;
            if (lyricDelta420.room(j+1)) lyricDelta420[j]={i,pos};
            else details420=false;
        }
        steps[total++]={old.local,end};
    }
    // A new/replaced identity cannot be explained by a simultaneous removal.
    if (now.count+deleted!=was.count || total==allowed) return false;
    ScoreStep305* first=steps;
    std::sort(first,first+allowed);
    std::sort(first+allowed,first+total);
    if (!std::includes(first,first+allowed,first+allowed,first+total)) return false;
    v.details420=details420;
    v.lyricsMoved305=moved;
    v.lyricsDeleted305=deleted;
    return true;
}
static Verdict verify(const EditReq& e, const PartFrame& before, const mr::MRow* b, const PartFrame& after, const mr::MRow* a) {
    Verdict v;
    if (!before.ok || !after.ok || !samePartGeometry(before, after)) { v.why = "part_geometry_or_owner_changed"; return v; }
    if (before.count > mr::kMaxPartEvents || after.count > mr::kMaxPartEvents || e.count > wc::kMaxRows) { v.why = "verification_read_bound"; return v; }
    static wc::IdIndex afterById, requestById; afterById.clear(); requestById.clear();
    static host16_rows::Table<unsigned char> used; used.restart(); newIds.restart();
    if (!used.room(after.count) || !newIds.room(e.count)) { v.why = host16_rows::kNoMemory; return v; }
    for (unsigned i = 0; i < after.count; ++i) {
        used[i] = false;
        if (!afterById.add(a[i].id, i)) { v.why = "duplicate_or_null_event_id_after_edit"; return v; }
    }
    for (unsigned i = 0; i < e.count; ++i) {
        if (reqRows[i].id && !requestById.add(reqRows[i].id, i)) { v.why = "duplicate_event_id_in_request"; return v; }
    }
    int previous = -1;
    for (unsigned i = 0; i < before.count; ++i) {
        const mr::MRow& x = b[i]; const int req = requestById.at(x.id);
        const wc::Row* row = req < 0 ? nullptr : &reqRows[req]; const int pos = afterById.at(x.id);
        if (row && row->op == wc::RowOp::Delete) {
            if (pos >= 0) { v.why = "deleted_event_still_present"; return v; }
            ++v.deleted; continue;
        }
        if (pos < 0 || used[pos]) { v.why = "existing_event_missing_after_edit"; return v; }
        used[pos] = true;
        mr::MRow want = x;
        if (row) { projectFields(*row, want); ++v.changed; v.tail458.note(static_cast<unsigned>(pos)); }
        const bool moved = row && row->hasTick && !tickBits(want.local, x.local);
        if (!moved) {
            if (pos <= previous) { v.why = "stationary_event_order_changed"; return v; }
            previous = pos;
        }
        const bool crossed = wc::crossedOrigin(a[pos].local, want.local);
        if (crossed || !sameContent(want, a[pos], moved, row && row->hasLength, false, &v.first) ||
            x.attrOwner != a[pos].attrOwner || ((!row || !row->hasCurve) && x.curveOwner != a[pos].curveOwner)) {
            if (crossed) v.first.record("local", want.local, a[pos].local);
            else if (!v.first.field) v.first.record(x.attrOwner != a[pos].attrOwner ? "attribute_owner" : "curve_owner");
            v.first.capture(req, x, want, a[pos], before.clock, row && row->hasTick ? resolved[req].startSeconds : NAN);
            v.why = crossed ? "stored_tick_before_part_origin" :
                    row ? "edited_event_differs_from_request" : "untouched_event_changed"; return v;
        }
        if (row && !ticksExactOf(want, a[pos])) v.ticksExact = false;
    }
    for (size_t k = 0; k < e.count; ++k) {
        const wc::Row& r = reqRows[k];
        if (!r.inserting()) continue;
        // The detached event was independently decoded and compared to the request
        // before Add. Never match a different object merely because its pitches match.
        const mr::MRow& want = resolved[k].inserted;
        const int pos = afterById.at(want.id);
        if (pos >= 0 && a[pos].local < 0 && !r.beforeZero) { v.why = "stored_tick_before_part_origin"; return v; }
        if (pos < 0 || used[pos] || !sameContent(want, a[pos], true, r.hasLength, r.beforeZero)) {
            v.why = "inserted_event_not_found_with_the_requested_content"; return v;
        }
        if (!ticksExactOf(want, a[pos])) v.ticksExact = false;
        used[pos] = true; ++v.inserted; v.tail458.note(static_cast<unsigned>(pos));
    }
    for (unsigned i = 0; i < after.count; ++i) if (!used[i]) { v.why = "unexpected_event_after_edit"; return v; }
    if (v.deleted + v.inserted + v.changed != e.count) { v.why = "request_row_not_observed"; return v; }
    if (!before.siblings303.same(after.siblings303) &&
        !followScore305(e,before,after,a,afterById,requestById,v)) {
        v.why="score_sibling_changed_during_midi_edit"; return v;
    }
    for (unsigned i = 0; i < after.count; ++i) if (beforeById.at(a[i].id) < 0) newIds[v.newCount++] = a[i].id;
    if (v.newCount != v.inserted) { v.newCount = 0; v.why = "insert_count_or_identity_mismatch"; return v; }
    v.ok = true; return v;
}
// = 15 framesEqual (midi-tick-core.hpp:22-25, 248-252): the same ids with the same contents. Attribute lists and the
// address of a curve object are not compared: no edit of ours changes them, and a save may (live p-01, packets 065 / 072: only the token moved).
static bool framesEqualExact(const PartFrame& x, const mr::MRow* a, const PartFrame& y, const mr::MRow* b) {
    if (x.count != y.count || !x.siblings303.same(y.siblings303) || !samePartGeometry(x, y)) return false;
    if (x.siblings303.count && x.siblings303.links.h!=y.siblings303.links.h) return false;
    for (unsigned i = 0; i < x.count; ++i) {
        if (a[i].id != b[i].id) return false;
        static mr::MRow want; want = a[i]; want.attrHash = b[i].attrHash;
        if (!sameContent(want, b[i])) return false;
    }
    return true;
}
// Why an undo that gave the content back is not called exact; it stays a success.
static const char* notExactWhy(const PartFrame& x, const mr::MRow* a, const PartFrame& y, const mr::MRow* b, bool allRead) {
    if (!allRead) return "note_expression_not_fully_read";
    if (!samePartGeometry(x, y)) return "part_position_or_shared_copies_differ";
    // The same tick may return in a different order. Count exact ID matches
    // on displaced rows only, in this same pass. The common swap needs no index.
    if (x.count != y.count) return "event_details_differ";
    bool reordered = false;
    static wc::IdIndex oldIds, liveIds;
    unsigned moved = 0, paired = 0;
    for (unsigned i = 0; i < x.count; ++i) {
        if (a[i].id == b[i].id) continue;
        reordered = true;
        if (i+1 < x.count && a[i].id == b[i+1].id && b[i].id == a[i+1].id) { ++i; continue; }
        if (!oldIds.add(a[i].id, i) || !liveIds.add(b[i].id, i)) {
            oldIds.clear(); liveIds.clear(); return "event_details_differ";
        }
        ++moved;
        if (oldIds.at(b[i].id) >= 0) ++paired;
        if (liveIds.at(a[i].id) >= 0) ++paired;
    }
    if (moved) { oldIds.clear(); liveIds.clear(); }
    if (moved != paired) return "events_have_new_ids";
    if (reordered) return "event_order_changed";
    if (x.count==y.count && x.siblings303.count && x.siblings303.same(y.siblings303) &&
        x.siblings303.links.h!=y.siblings303.links.h) return "score_sibling_order_changed";
    return "event_details_differ";
}
static bool framesEqualContent(const PartFrame& x, const mr::MRow* a, const PartFrame& y, const mr::MRow* b) {
    if (x.count != y.count || !x.siblings303.same(y.siblings303) || !samePartGeometry(x, y)) return false;
    for (unsigned i = 0; i < x.count; ++i) if (!sameContent(a[i], b[i])) return false;
    return true;
}
