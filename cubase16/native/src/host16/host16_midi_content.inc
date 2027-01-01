#pragma once
// P1. Included inside mr. All reads from objects remain inside the caller's
// H16_GUARD. Tokens, replies and receipts use copies, never a borrowed byte span.
namespace mc = host16_write_core;
namespace map16 = host16_automation_profile;
static_assert(kSysexMaxBytes == mc::kMaxSysEx, "same SysEx limit as the 15 reader");
static_assert(mc::kMaxRows == kMaxPartEvents, "read and verify capacities must match");
constexpr unsigned kDetailByteBudget = 1u << 20;   // optional hex column only; digests are never partial
static unsigned char detailBytes[kDetailByteBudget];
static unsigned detailUsed = 0;
#include "host16_midi_attributes.inc"
#include "host16_midi_cohort.inc"
static bool wantDetails = false;
static void beginDetails(bool want) {
    attrChecked = false; attrPinsWhy = nullptr;
    wantDetails = want; detailUsed = 0;
}
static bool canCurve(uint8_t kind) {
    return kind == mt::CC || kind == mt::PitchBend || kind == mt::Pressure || kind == mt::PolyPressure;
}
static uintptr_t curveVt(uint8_t kind) {
    // @152 from r8-native/tools/midi_event_classes16.json, verified by exact RTTI when used.
    return kind == mt::CC ? 0x43d9dc0 : kind == mt::PitchBend ? 0x43da3b0 : kind == mt::Pressure ? 0x43d91e0 :
           kind == mt::PolyPressure ? 0x43d8bf0 : 0;
}
static const char* shapeName(mc::Shape shape) {
    return shape == mc::Shape::Linear ? "linear" : shape == mc::Shape::Hold ? "hold" : shape == mc::Shape::Bezier ? "bezier" :
           shape == mc::Shape::Implicit ? "implicit" : "unknown";
}
// Same owner/interpolator checks as the automation reader. A null owner is
// implicit. In particular it is NOT a linear shape or a reversible explicit owner.
static const char* curveSnapshot(uintptr_t owner, mc::Curve& curve) {
    curve = mc::Curve{};
    if (!owner) return nullptr;
    if (!heapObject(owner)) return "curve_owner_not_a_live_object";
    const bool bezier = vtIs(owner, 0, 0x41d5750, map16::kBezierClass, 0);
    if (!bezier && !vtIs(owner, 0, 0x44694d0, map16::kSimpleClass, 0)) return "curve_owner_unrecognized";
    uintptr_t interp = 0;
    if (!rdv(owner + map16::off::kCurveInterp, interp) || !interp || (interp & 7)) return "curve_interpolator_unavailable";
    const char* memory = regionClass(interp);
    if (strcmp(memory, "private_rw") && strcmp(memory, "image_writable_data") && strcmp(memory, "image_readonly_data"))
        return "curve_interpolator_memory_unavailable";
    if (bezier) {
        if (!vtIs(interp, 0, 0x47ab220, map16::kBezierOpClass, 0)) return "bezier_interpolator_unrecognized";
        if (!rd(owner + map16::off::kBezierX, curve.xyw, sizeof(curve.xyw))) return "bezier_parameters_unreadable";
        for (float v : curve.xyw) if (!std::isfinite(v)) return "bezier_parameters_nonfinite";
        curve.shape = mc::Shape::Bezier;
    } else if (vtIs(interp, 0, 0x47ab080, map16::kLinearOpClass, 0)) curve.shape = mc::Shape::Linear;
    else if (vtIs(interp, 0, 0x47ab0c8, map16::kStepOpClass, 0)) curve.shape = mc::Shape::Hold;
    else return "simple_curve_interpolator_unrecognized";
    return nullptr;
}
static const char* readCurveOwner(const MRow& r, uintptr_t& owner, mc::Curve& out) {
    if (!canCurve(r.kind)) return nullptr;
    // [event+a0] = [@152+8] (R20-D). A null pointer alone is not an inferred
    // curve shape. With a non-null owner validate the interior view, getter
    // and exact class before dereferencing any owner fields.
    if (!rdv(r.at + 0xa0, owner)) return "curve_owner_field_unreadable";
    if (!owner) return nullptr;
    const EvClass* ev = nullptr;
    for (const auto& c : kEvClasses) if (c.kind == r.kind) ev = &c;
    const uintptr_t vt = curveVt(r.kind); uintptr_t target = 0;
    if (!ev || !vt || !vtIs(r.at, 152, vt, ev->rtti, 152) || !rdv(state.base + vt + 24, target) ||
        target != state.base + 0x20dda30 || !bytesAt(0x20dda30, "10:845c3ebc626eb7784d6adb549551a4024300bbd717ec6e3e3a49e51db2e3617c") ||
        !bytesAt(0x270c5b0, "10:9e50e5b246f0433f40880ee4514765f683cd6ce2aa25204ef98b3a68cbe93222")) return "curve_interface_or_getter_unqualified";
    return curveSnapshot(owner, out);
}
static bool curveUnchanged(const MRow& r) {
    if (!canCurve(r.kind)) return true;
    uintptr_t owner = 0; mc::Curve current;
    const char* why = readCurveOwner(r, owner, current);
    if (owner != r.curveOwner) return false;
    if (r.curveWhy) return why && !strcmp(why, r.curveWhy);
    return !why && r.curve.same(current);
}
#include "host16_midi_expression.inc"
static uint64_t payloadHash(const unsigned char* bytes, size_t n) {
    mc::Fnv h; h.bytes(bytes, n); return h.h;
}
static bool payloadUnchanged(const MRow& r) {
    if (!r.sysex || r.payloadWhy) return true;
    uintptr_t chunk = 0, data = 0; int32_t count = -1;
    if (!rdv(r.at + kSysexChunk, chunk) || chunk != r.chunk || !heapObject(chunk) ||
        !vtIs(chunk, 0, kSysexChunkVt, kSysexChunkClass, 0) || !rdv(chunk + kChunkData, data) ||
        data != r.sysexData || !rdv(chunk + kChunkCount, count) || count != r.sysexCount ||
        count < 0 || static_cast<unsigned>(count) > kSysexMaxBytes) return false;
    static unsigned char checkBytes[kSysexMaxBytes];
    return (!count || rd(data, checkBytes, static_cast<size_t>(count))) &&
           payloadHash(checkBytes, static_cast<size_t>(count)) == r.payloadHash;
}
static void keepPayload(MRow& r, const unsigned char* b, unsigned count, const ReadScope& scope) {
    r.payloadHash = payloadHash(b, count);
    if (wantDetails && scope.includes(r) && count <= kDetailByteBudget - detailUsed) {
        r.payloadOffset = detailUsed;
        if (count) memcpy(detailBytes + detailUsed, b, count);
        detailUsed += count;
    }
}
// Compare the entire stored state including neighbours, even if no requested
// operation targeted this row. A mutation of a span at a stable address counts.
static bool unchanged(const MRow& r, uintptr_t owner, uintptr_t previous, uintptr_t next, bool compareSelection=false) {
    uintptr_t p = 0, nx = 0, o = 0;
    if (!rdv(r.at + kPrev, p) || !rdv(r.at + kNext, nx) || !rdv(r.at + kOwner, o) || p != previous || nx != next || o != owner) return false;
    uint64_t again[2] = {}; uint32_t fl = 0;
    if (!rd(r.at + kEvStart, again, sizeof(again)) || memcmp(again, r.block, sizeof(again)) ||
        !rdv(r.at + kEvFlags, fl) || (((fl >> 1) & 1) != 0) != r.muted) return false;
    if (compareSelection && ((fl & 1u)!=0)!=r.selected) return false;
    if (!attributesUnchanged(r)) return false;
    if (r.sysex) return payloadUnchanged(r);
    double norm = 0;
    if (!rdv(r.at + kEvNorm, norm) || memcmp(&norm, &r.norm, sizeof(norm))) return false;
    if (r.hasLength) {
        double len = 0, releaseNorm = 0; uint8_t rel = 0; uintptr_t expressionOwner = 0;
        if (!rdv(r.at + kNoteLength, len) || memcmp(&len, &r.length, sizeof(len)) || !rdv(r.at + kNoteRelease, rel) ||
            rel != r.releaseByte || !rdv(r.at + 0xe8, releaseNorm) || memcmp(&releaseNorm, &r.releaseNorm, sizeof(releaseNorm)) ||
            !rdv(r.at + kNoteExpression, expressionOwner) || expressionOwner != r.expressionOwner) return false;
        if (expressionOwner) {
            if (r.nested.provider252Seen) {
                const auto now=expr::readProvider252(expr::Native{},expressionOwner,nullptr,r.id);
                if (!now.complete || !now.provider252Seen || !now.nxp252Seen ||
                    !expr::same(r.nested,now)) return false;
            } else if (!expr::same(r.nested,expr::capture(expr::Native{},expressionOwner))) return false;
        }
    }
    return curveUnchanged(r);
}
// An observation for matching an explicitly separated Part. Never used to
// resolve a setter or as authority to issue an edit. No event or data address.
static uint64_t sharedEventToken(const MRow& r) {
    if (r.attrWhy || r.curveWhy || r.curve.shape == mc::Shape::Unknown ||
        (r.sysex && (r.payloadWhy || r.sysexCount < 0)) || r.lengthKind == kLengthUnread ||
        (r.expression && (!r.nested.complete || r.nested.why || !r.nested.sharedDigest))) return 0;
    mc::Fnv h;
    h.add(r.kind); h.add(r.channel); h.add(r.word); h.add(r.norm);
    h.add(r.local); h.add(r.hasLength); h.add(r.length); h.add(r.lengthKind); h.add(r.lengthPeriod);
    h.add(r.muted); h.add(r.attrHash); h.add(r.releaseByte); h.add(r.releaseNorm);
    h.add(r.expression);
    if (r.expression) { h.add(r.nested.nodes); h.add(r.nested.points); h.add(r.nested.sharedDigest); }
    h.add(r.sysex); h.add(r.sysexCount); h.add(r.payloadHash);
    h.add(r.curve.shape); h.bytes(r.curve.xyw,sizeof(r.curve.xyw));
    return h.h;
}
struct SharedContent {
    mc::Fnv values;
    bool complete = true;
};
static void emitSharedToken(FILE* f, const char* key, uint64_t value) {
    fprintf(f,",\"%s\":",key);
    if (value) fprintf(f,"\"%016llx\"",static_cast<unsigned long long>(value));
    else fputs("null",f);
}
static const char* contentToken(uintptr_t partId, uintptr_t data, double start, double offset, double length, const MRow* events, unsigned count, uint64_t& token, SharedContent* shared=nullptr) {
    if (!data || !partId || count > kMaxPartEvents) return "part_or_data_unavailable_for_verification";
    mc::Fnv h; h.add(partId); h.add(data); h.add(start); h.add(offset); h.add(length); h.add(count);
    if (shared) shared->values.add(count);
    for (unsigned i = 0; i < count; ++i) {
        const MRow& r = events[i];
        if (shared && shared->complete) {
            const uint64_t value = sharedEventToken(r);
            if (!value) shared->complete=false;
            else shared->values.add(value);
        }
        if (r.attrWhy) return r.attrWhy;
        if (r.sysex && (r.payloadWhy || r.sysexCount < 0)) return "full_sysex_payload_needed_for_edit_verification";
        if (r.curveWhy || r.curve.shape == mc::Shape::Unknown) return "full_curve_snapshot_needed_for_edit_verification";
        h.add(r.id); h.add(r.kind); h.add(r.channel); h.add(r.word); h.add(r.norm);
        h.add(r.local); h.add(r.hasLength); h.add(r.length); h.add(r.muted);
        h.add(r.attrHash);
        h.add(r.releaseByte); h.add(r.releaseNorm); h.add(r.expression); h.add(r.expressionOwner);
        if (r.expression) expr::addToken(h,r.nested);
        h.add(r.sysexCount); h.add(r.payloadHash); h.add(r.curve.shape); h.bytes(r.curve.xyw, sizeof(r.curve.xyw));
    }
    token = h.h; return nullptr;
}
static void emitCurve(FILE* f, const MRow& r) {
    fputs(",\"curve\":{\"shape\":", f); js(f, shapeName(r.curve.shape));
    if (r.curveWhy) { fputs(",\"reason\":", f); js(f, r.curveWhy); }
    else if (r.curve.shape == mc::Shape::Bezier) fprintf(f, ",\"x\":%.9g,\"y\":%.9g,\"w\":%.9g", r.curve.xyw[0], r.curve.xyw[1], r.curve.xyw[2]);
    fputc('}', f);
}
static bool payloadReady311(const MRow& r) {
    const bool inside = r.sysexCount >= 0 && r.payloadOffset <= detailUsed && static_cast<unsigned>(r.sysexCount) <= detailUsed - r.payloadOffset;
    return inside && !r.payloadWhy && payloadHash(detailBytes + r.payloadOffset, static_cast<size_t>(r.sysexCount)) == r.payloadHash;
}
static void emitPayload(FILE* f, const MRow& r) {
    if (!payloadReady311(r)) {
        fputs(",\"sysex_hex\":null,\"payload_error\":", f);
        js(f, r.payloadWhy ? r.payloadWhy : "sysex_details_budget_exceeded_request_a_narrower_range"); return;
    }
    const char* hex = "0123456789abcdef";
    fputs(",\"sysex_hex\":\"", f);
    for (int32_t k = 0; k < r.sysexCount; ++k) {
        const unsigned char b = detailBytes[r.payloadOffset + k];
        fputc(hex[b >> 4], f); fputc(hex[b & 15], f);
    }
    fputc('"', f);
}
// A page and its captured children share the same native row order. Skip
// omitted notes once. Never scan the whole Part per returned note.
static void pointRows485(FILE* f,const MRow& r,const expr::Census& c,unsigned& cursor485) {
    const auto& snap=c.present(r.nested);
    if (c.why || snap.why || !snap.points || !snap.nodes) return;
    while (cursor485<c.count && c.points[cursor485].note!=r.id) ++cursor485;
    const unsigned start=cursor485;
    while (cursor485<c.count && c.points[cursor485].note==r.id) ++cursor485;
    if (cursor485-start!=snap.nodes) return;
    bool wrote=false;
    for (unsigned i=start; i<cursor485; ++i) {
        const auto& child=c.points[i];
        if (child.kind!=expr::Kind::Change || child.parent<0 || !std::isfinite(child.native) ||
            !std::isfinite(child.value) || child.value<0 || child.value>1) continue;
        const unsigned parent=static_cast<unsigned>(child.parent);
        if (parent<start || parent>=i) continue;
        const auto& stream=c.points[parent];
        if (stream.kind!=expr::Kind::Stream || stream.parent!=-1 || stream.note!=r.id) continue;
        if (!wrote) fputs(",\"direct_expression_rows\":[",f);
        fprintf(f,"%s[\"%llx\",\"%llx\",%u,%.17g,%.17g]",wrote?",":"",
                static_cast<unsigned long long>(child.event),static_cast<unsigned long long>(stream.event),
                static_cast<unsigned>(child.param),child.native,child.value);
        wrote=true;
    }
    if (wrote) fputc(']',f);
}
static void emitDetail(FILE* f, const MRow& r, double tick, double length, const expr::Census* display252=nullptr, unsigned* cursor485=nullptr) {
    fprintf(f, "{\"event_id\":\"%llx\",\"kind\":\"%s\",\"channel\":%d,\"data1\":", static_cast<unsigned long long>(r.id),
            mt::kindName(r.kind), static_cast<int>(r.channel));
    if (r.sysex && r.payloadWhy) fputs("null", f); else fprintf(f, "%u", static_cast<unsigned>(r.word));
    fprintf(f, ",\"data2\":%d,\"tick\":%.17g", r.kind == mt::PitchBend ? mc::decode14(r.norm) : mc::decode7(r.norm), tick);
    if (r.hasLength) fprintf(f, ",\"length_tick\":%.17g", length);
    fprintf(f, ",\"data2_normalized\":%.17g,\"muted\":%s", r.norm, jb(r.muted));
    if (r.kind == mt::Note) fprintf(f, ",\"release_byte\":%d,\"release_normalized\":%.17g,\"note_expression\":%s", r.releaseByte, r.releaseNorm, jb(r.expression));
    expr::detail(f,r,display252);
    if (cursor485 && r.expression && display252) pointRows485(f,r,*display252,*cursor485);
    emitSharedToken(f,"shared_event_token",sharedEventToken(r));
    if (canCurve(r.kind)) emitCurve(f, r);
    if (r.attrWhy) { fputs(",\"attribute_warning\":", f); js(f, r.attrWhy); }
    if (r.sysex) {
        if (!r.payloadWhy) fprintf(f, ",\"sysex_length\":%d", r.sysexCount);
        emitPayload(f, r);
    }
    fputc('}', f);
}
