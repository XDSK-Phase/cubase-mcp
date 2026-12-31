#pragma once
// Cubase 16 / PP1. Host-independent value parsing, sampling and report data.
// IEditController read methods only. No setter-based formatter discovery or probe.
#include "host16_plugin_param_core.hpp"
#include "../bridge-collection-ceiling.hpp"
#include "../plugin-target-guard.hpp"
#include <algorithm>
#include <string>
#include <vector>
#include <unordered_map>
#include <utility>
#include <limits>

namespace host16_plugin_values {
namespace pc = host16_plugin_param_core;
constexpr unsigned kFormat = 10, kParse = 11, kPlain = 12;

// BEGIN 15 wire grammar, unchanged from plugin-parameter-values-core.hpp
struct Wire {
    std::string head, section; int slot = -1, child = -1;
    bool all = false; std::vector<uint32_t> ids; int offset = 0, limit = 64; bool limitSeen = false;
    std::vector<std::pair<uint32_t, double>> formats; std::vector<std::pair<uint32_t, std::u16string>> parses; bool steps = false;
    bool listSeen = false; int32_t list = 0;
    plugin_target_guard::Guard guard;   // D151, last member: existing positional uses are unaffected
};
inline bool uintField(const std::string& s, unsigned long long max, unsigned long long& v) {
    if (s.empty() || s.size() > 10) return false;
    v = 0; for (char c : s) { if (c < '0' || c > '9') return false; v = v * 10 + unsigned(c - '0'); }
    return v <= max;
}
inline bool hexField(const std::string& s, size_t maxDigits, unsigned long long& v) {
    if (s.empty() || s.size() > maxDigits) return false;
    v = 0; for (char c : s) { unsigned d = c >= '0' && c <= '9' ? unsigned(c - '0') : c >= 'a' && c <= 'f' ? unsigned(c - 'a' + 10) : 99u; if (d > 15) return false; v = v * 16 + d; }
    return true;
}
inline std::vector<std::string> split(const std::string& s, char sep) {
    std::vector<std::string> out; size_t at = 0;
    while (true) { size_t e = s.find(sep, at); out.push_back(s.substr(at, e == std::string::npos ? std::string::npos : e - at)); if (e == std::string::npos) break; at = e + 1; }
    return out;
}
// programs=true: the program-list wire (no ids/format/parse/steps; list/offset/limit optional).
inline const char* parse(const char* body, Wire& w, bool programs) {
    w = Wire{};
    if (!body || strlen(body) >= bridge_ceiling::kWireBytes) return "wire_exceeds_memory_safety_ceiling_" BRIDGE_CEILING_WIRE_BYTES_TEXT "_bytes"; /* build 52: was 6000 bytes */
    const auto parts = split(body, ':');
    if (parts.size() < 4) return "head_section_slot_child_required";
    w.head = parts[0];
    const size_t dash = w.head.find('-');
    unsigned long long tmp = 0;
    if (dash == std::string::npos || !hexField(w.head.substr(0, dash), 16, tmp) || !tmp || !uintField(w.head.substr(dash + 1), 0xffffffffull, tmp) || !tmp) return "head_must_be_epochhex_dash_serial";
    unsigned seen = 0, guardSeen = 0;
    for (size_t i = 1; i < parts.size(); ++i) {
        const auto& t = parts[i]; const size_t eq = t.find('='); if (eq == std::string::npos) return "field_must_be_name_equals_value";
        const std::string k = t.substr(0, eq), v = t.substr(eq + 1); unsigned bit = 0;
        if (const int taken = plugin_target_guard::field(k, v, w.guard, guardSeen)) {   // D151: expected-target guard member
            if (taken < 0) return plugin_target_guard::malformed;
            continue;
        }
        if (k == "section") { bit = 1; if (v != "Inserts" && v != "Strips" && v != "Instrument" && v != "Modulators") return "section_must_be_Inserts_Strips_Instrument_or_Modulators"; w.section = v; }
        else if (k == "slot") { bit = 2; if (!uintField(v, 15, tmp)) return "slot_0_to_15"; w.slot = int(tmp); }
        else if (k == "child") { bit = 4; if (!uintField(v, 7, tmp)) return "child_0_to_7"; w.child = int(tmp); }
        else if (k == "offset") { bit = 8; if (!uintField(v, 1000000, tmp)) return "offset_out_of_range"; w.offset = int(tmp); }
        else if (k == "limit") { bit = 16; if (!uintField(v, programs ? 512 : 256, tmp) || !tmp) return programs ? "limit_1_to_512" : "limit_1_to_256"; w.limit = int(tmp); w.limitSeen = true; }
        else if (!programs && k == "ids") {
            bit = 32;
            if (v == "all") w.all = true;
            else for (auto& id : split(v, ',')) { if (!uintField(id, 0xffffffffull, tmp)) return "ids_must_be_decimal_list_or_all"; w.ids.push_back(uint32_t(tmp)); if (w.ids.size() > size_t(bridge_ceiling::kRequestItems)) return "ids_exceed_memory_safety_ceiling_" BRIDGE_CEILING_REQUEST_ITEMS_TEXT; /* build 52: was 256 */ }
        } else if (!programs && k == "format") {
            bit = 64;
            for (auto& e : split(v, ',')) {
                const size_t at = e.find('@'); unsigned long long id = 0, bits = 0;
                if (at == std::string::npos || !uintField(e.substr(0, at), 0xffffffffull, id) || !hexField(e.substr(at + 1), 8, bits)) return "format_entries_are_id_at_binary32_hex";
                float f; uint32_t b32 = uint32_t(bits); memcpy(&f, &b32, 4);
                if (!std::isfinite(f) || f < 0.f || f > 1.f) return "format_value_must_be_normalized_0_to_1";
                w.formats.push_back({uint32_t(id), double(f)}); if (w.formats.size() > size_t(bridge_ceiling::kRequestItems)) return "format_entries_exceed_memory_safety_ceiling_" BRIDGE_CEILING_REQUEST_ITEMS_TEXT; /* build 52: was 256 */
            }
        } else if (!programs && k == "parse") {
            bit = 128;
            for (auto& e : split(v, ',')) {
                const size_t at = e.find('@'); unsigned long long id = 0;
                if (at == std::string::npos || !uintField(e.substr(0, at), 0xffffffffull, id)) return "parse_entries_are_id_at_utf16_hex";
                const std::string h = e.substr(at + 1); if (h.empty() || h.size() % 4 || h.size() > 4 * 127) return "parse_text_1_to_127_utf16_units";
                std::u16string text;
                for (size_t k2 = 0; k2 < h.size(); k2 += 4) { unsigned long long u = 0; if (!hexField(h.substr(k2, 4), 4, u) || !u) return "parse_text_must_be_utf16_hex_no_nul"; text.push_back(char16_t(u)); }
                w.parses.push_back({uint32_t(id), text}); if (w.parses.size() > size_t(bridge_ceiling::kRequestItems)) return "parse_entries_exceed_memory_safety_ceiling_" BRIDGE_CEILING_REQUEST_ITEMS_TEXT; /* build 52: was 64 */
            }
        } else if (!programs && k == "steps") { bit = 256; if (v != "1") return "steps_must_be_1"; w.steps = true; }
        else if (programs && k == "list") { bit = 512; long long l = 0; if (v.empty() || v.size() > 11) return "list_id_integer"; size_t j = v[0] == '-' ? 1 : 0; if (j == v.size()) return "list_id_integer"; for (; j < v.size(); ++j) { if (v[j] < '0' || v[j] > '9') return "list_id_integer"; } l = atoll(v.c_str()); if (l < INT32_MIN || l > INT32_MAX) return "list_id_integer"; w.list = int32_t(l); w.listSeen = true; }
        else return "unknown_field";
        if (seen & bit) return "duplicate_field";
        seen |= bit;
    }
    if (const char* e = plugin_target_guard::fieldsComplete(w.guard, guardSeen)) return e;
    if ((seen & 7) != 7) return "section_slot_child_required";
    if (!programs && !(seen & 32)) return "ids_required";
    if (programs && !w.listSeen && (seen & 24)) return "offset_limit_only_with_list";
    if (w.section == "Instrument" && (w.slot != 0 || w.child != 0)) return "Instrument_is_slot_0_child_0";
    if (w.section == "Inserts" && w.child != 0) return "Inserts_child_is_0";
    if (w.section == "Strips" && w.slot > 5) return "Strips_slot_0_to_5";
    if (w.section == "Modulators" && (w.child != 0 || w.slot >= ::host16_slot_kind::kModulatorSlots)) return "Modulators_slot_0_to_15_child_0";
    if (!programs && !w.all && (seen & 24)) return "offset_limit_only_with_ids_all";
    if (!programs && !w.limitSeen && w.all) w.limit = 64;
    return nullptr;
}
// END 15 wire grammar

inline bool utf8(const char16_t* p, size_t len, std::string& out) {
    out.clear();
    for (size_t i=0; i<len; ++i) {
        uint32_t ch=p[i];
        if (!ch) return true;
        if (ch>=0xd800 && ch<0xe000) {
            if (ch>=0xdc00 || ++i>=len || p[i]<0xdc00 || p[i]>=0xe000) { out.clear(); return false; }
            ch=0x10000u+((ch-0xd800u)<<10)+(p[i]-0xdc00u);
        }
        if (ch<128) out.push_back(char(ch));
        else {
            if (ch<2048) out.push_back(char(0xc0|(ch>>6)));
            else {
                if (ch<65536) out.push_back(char(0xe0|(ch>>12)));
                else { out.push_back(char(0xf0|(ch>>18))); out.push_back(char(0x80|((ch>>12)&63))); }
                out.push_back(char(0x80|((ch>>6)&63)));
            }
            out.push_back(char(0x80|(ch&63)));
        }
    }
    out.clear(); return false;  // missing terminator
}

struct Query {
    Wire wire;
    uint64_t epoch=0;
    unsigned serial=0;
    int slot=-1;
};
inline const char* target(Query& q) {
    Wire& w=q.wire;
    if (!w.guard.complete()) return "plugin_target_instance_required";
    unsigned long long a=0,b=0;
    const size_t dash=w.head.find('-');
    if (dash==std::string::npos || !hexField(w.head.substr(0,dash),16,a) ||
        !uintField(w.head.substr(dash+1),0xffffffffull,b)) return "invalid_plugin_target";
    q.epoch=a; q.serial=unsigned(b);
    q.slot=w.section=="Instrument" ? pc::kInstrument : w.section=="Strips" ? ::host16_slot_kind::kStripBase+w.slot : w.section=="Modulators" ? ::host16_slot_kind::kModulatorBase+w.slot : w.slot;
    if (::host16_slot_kind::parametersClosed(q.slot, false)) return ::host16_slot_kind::kModulatorParametersClosed;
    std::string check;
    for (const auto& e:w.parses)
        if (!utf8(e.second.c_str(),e.second.size()+1,check)) return "malformed_utf16_parse_text";
    return nullptr;
}
inline const char* request(const char* op, Query& q) {
    constexpr char key[]="inspect_plugin_parameter_values:";
    if (!op || strncmp(op,key,sizeof(key)-1)) return "invalid_plugin_parameter_values_wire";
    Wire& w=q.wire;
    if (const char* why=parse(op+sizeof(key)-1,w,false)) return why;
    return target(q);
}
inline const char* guard(const Query& q, unsigned long long pid, unsigned long long root, unsigned long long epoch) {
    if (pid!=q.wire.guard.pid || root!=q.wire.guard.root) return plugin_target_guard::projectChanged;
    if (epoch!=q.epoch) return "stale_session_track_id";
    return nullptr;
}
struct Label {
    int32_t result=-1;
    std::string text;
    const char* reason=nullptr;
    bool attempted=false;
    bool ok() const { return attempted && result==0 && !reason && !text.empty(); }
};
struct Row {
    int32_t index=-1;
    pc::ParameterInfo p{};
    double current=NAN, plain=NAN;
    Label display;
    std::string title,shortTitle,units;
    std::vector<Label> choices;
    const char* choicesWhy=nullptr;
    bool wantCurrent=false, wantTarget=false, responsive=false, constant=false, isData=false;
};
struct Formatted { double target=NAN; Label display; };
struct Parsed {
    int32_t result=-1;
    std::string original;
    double parsed=NAN;
    Label display;
};
struct Result {
    int32_t count=-1;
    bool readWholeTable=false;
    size_t entriesScanned=0;
    std::vector<uint32_t> order;
    std::unordered_map<uint32_t,Row> rows;
    std::vector<Formatted> formats;
    std::vector<Parsed> parses;
    std::vector<std::pair<int,const char*>> skipped;   // rows left out, with the reason; the others are served
    std::vector<Row> duplicateInfo310;  // metadata only, not another getNormalized or a selectable ID
    const Row* lookup(uint32_t id) const {
        const auto it=rows.find(id);
        return it==rows.end() || it->second.index<0 ? nullptr : &it->second;
    }
};
inline bool nonblank(const std::string& text) {
    for (unsigned char c:text) if (c>0x20u) return true;
    return false;
}
template<class Sdk> bool label(Sdk& sdk,uint32_t id,double normalized,Label& out) {
    char16_t buf[128]{};
    if (!sdk.format(id,normalized,buf,out.result)) return false;
    out.attempted=true;
    if (out.result!=0) out.reason="formatter_declined";
    else if (!utf8(buf,128,out.text)) out.reason="invalid_or_unterminated_utf16";
    else if (!nonblank(out.text)) out.reason="formatter_empty";
    return true;
}
template<class Sdk> const char* sample(Sdk& sdk, Row& row, bool steps) {
    const auto& p=row.p;
    // A format/parse target may be requested outside an ids=all page. A data
    // cell is not a knob. Keep its row and all reply positions, never pass it
    // through the numeric formatter, parser, or range/step scan.
    if (row.wantCurrent || row.wantTarget) {
        if (!sdk.normalized(p.id,row.current)) return "read_normalized_failed";
        if (pc::dataNumber(row.current)) {
            row.isData=true;
            row.display.reason=row.choicesWhy=pc::kDataParameter;
            return nullptr;
        }
    }
    if (row.wantCurrent) {
        if (pc::normalizedOk(row.current)) {
            if (!label(sdk,p.id,row.current,row.display)) return "current_format_failed";
            if (!sdk.plain(p.id,row.current,row.plain)) return "normalized_to_plain_failed";
        } else row.display.reason="invalid_current_normalized";
    }
    const bool enumerate=steps && row.wantCurrent && p.stepCount>0 && p.stepCount<=128;
    const bool range=steps && row.wantCurrent && p.stepCount==0;
    if (steps && row.wantCurrent && (p.stepCount>128 || p.stepCount<0))
        row.choicesWhy=p.stepCount>128 ? "enumeration_over_128_intervals" : "invalid_step_count";
    if (!range && !enumerate && !row.wantTarget) return nullptr;
    // A controller returning only the current text cannot certify a target or supply an enum.
    // Match 15's opt-in step/range sampling but never use its set/read/restore probe.
    if (row.wantCurrent && !row.display.ok() && !row.wantTarget) {
        row.choicesWhy="current_display_unavailable"; return nullptr;
    }
    const unsigned intervals=enumerate ? unsigned(p.stepCount) : (p.stepCount==1 ? 1u : 2u);
    row.choices.resize(size_t(intervals)+1);
    size_t good=0;
    const std::string* first=nullptr;
    for (unsigned i=0;i<=intervals;++i) {
        Label& value=row.choices[i]; const double norm=double(i)/intervals;
        if (row.wantCurrent && row.current==norm) value=row.display;
        else if (!label(sdk,p.id,norm,value)) return "sample_format_failed";
        if (!value.ok()) continue;
        ++good;
        if (!first) first=&value.text;
        else if (*first!=value.text) row.responsive=true;
    }
    row.constant=!row.responsive && good==row.choices.size();
    if (!row.responsive) row.choicesWhy=row.constant ? "formatter_ignores_requested_value" : "formatter_value_dependence_unverified";
    else if (good!=row.choices.size()) row.choicesWhy="formatter_incomplete";
    return nullptr;
}
template<class Sdk> bool target(Sdk& sdk,const Row& row,double value,Label& out) {
    if (!row.responsive) { out.reason=row.choicesWhy; return true; }
    if (row.wantCurrent && row.current==value) { out=row.display; return true; }
    return label(sdk,row.p.id,value,out);
}
inline bool names(const pc::ParameterInfo& p,Row& row) {
    return utf8(p.title,128,row.title) && utf8(p.shortTitle,128,row.shortTitle) && utf8(p.units,128,row.units);
}
inline bool sameText(const char16_t* a,const char16_t* b) {
    for (int k=0;k<128;++k) { if (a[k]!=b[k]) return false; if (!a[k]) return true; } return false;
}
inline bool sameInfo(const pc::ParameterInfo& a,const pc::ParameterInfo& b) {
    return a.id==b.id && a.unitId==b.unitId && a.flags==b.flags && a.stepCount==b.stepCount &&
        sameText(a.title,b.title) && sameText(a.shortTitle,b.shortTitle) && sameText(a.units,b.units) &&
        !memcmp(&a.defaultNormalizedValue,&b.defaultNormalizedValue,sizeof(double));
}
// ids=all with no auxiliary targets requires only the requested page. An explicit ID set gets one
// metadata scan (no values for unrelated rows) to avoid assuming that a public ID equals an index.
// All snapshots are request-local. Never retain a controller, a title lookup, or normalized values.
template<class Sdk> const char* collect(const Wire& w, Sdk& sdk, Result& r, bool metadataOnly=false) {
    if (metadataOnly && (!w.all || w.steps || !w.formats.empty() || !w.parses.empty()))
        return "instrument_metadata_mode_for_pages_only";
    if (!sdk.count(r.count)) return "parameter_count_failed";
    if (r.count<0 || r.count>pc::kMaxParameterCount) return "parameter_count_out_of_bounds";
    r.order=w.ids;
    // Unknown IDs require only a small mask, never a full ParameterInfo + display record.
    std::unordered_map<uint32_t,unsigned> wanted;
    for (auto id:w.ids) wanted[id]|=1;
    for (const auto& x:w.formats) wanted[x.first]|=2;
    for (const auto& x:w.parses) wanted[x.first]|=2;
    const auto asked=wanted;   // IDs the request names; the rows of a page are added to `wanted` below
    bool declined=false;
    const bool pageOnly=w.all && w.formats.empty() && w.parses.empty();
    const int first=pageOnly ? (std::min)(w.offset,r.count) : 0;
    const int last=pageOnly ? (std::min)(w.offset+w.limit,r.count) : r.count;
    r.readWholeTable=first==0 && last==r.count;
    pc::ParameterInfo p{};
    for (int i=first;i<last;++i) {
        if (!sdk.info(i,p)) {
            if (!sdk.declined()) return "parameter_info_unavailable";   // our own check or a fault, not the plug-in's answer
            declined=true; ++r.entriesScanned; r.skipped.push_back({i,"info_result_nonzero"}); continue;   // the word of inspect_plugin_parameters
        }
        ++r.entriesScanned;
        const bool page=w.all && i>=w.offset && i<w.offset+w.limit;
        auto hit=wanted.find(p.id);
        if (!page && hit==wanted.end()) continue;
        Row& row=r.rows[p.id];
        // An ID the request names has to be there once and readable. On a page nobody named one: the row is left out and said.
        if (row.index>=0) {
            if (asked.count(p.id)) return "duplicate_parameter_id_in_controller";
            // Keep the original coverage and skipped-row contract. A page
            // still knows the second declaration's own SDK index and label.
            r.skipped.push_back({i,"duplicate_parameter_id"});
            auto& extra = r.duplicateInfo310.emplace_back();
            extra.index=i; extra.p=p;
            if (!names(p,extra)) { extra.title.clear(); extra.shortTitle.clear(); extra.units.clear(); }
            continue;
        }
        if (!names(p,row)) { if (asked.count(p.id)) return "invalid_parameter_info_utf16"; r.skipped.push_back({i,"invalid_parameter_info_utf16"}); continue; }
        if (hit!=wanted.end()) { row.wantCurrent=(hit->second&1)!=0; row.wantTarget=(hit->second&2)!=0; }
        row.p=p; row.index=i;
        if (page) { r.order.push_back(p.id); row.wantCurrent=true; wanted[p.id]|=1; }
    }
    if (declined) for (const auto& a:asked) if (!r.lookup(a.first)) return "parameter_info_unavailable";   // it may be the row that did not answer
    if (const char* why=sdk.checkpoint()) return why;
    for (auto& kv:r.rows) if (kv.second.index>=0) {
        if (metadataOnly) {
            // Name matching retains flags, unit and the real normalized source. Display and plain
            // conversions belong to the requested result rows, not every potential search hit.
            if (!sdk.normalized(kv.second.p.id,kv.second.current)) return "read_normalized_failed";
            kv.second.display.reason="metadata_only";
        } else if (const char* why=sample(sdk,kv.second,w.steps)) return why;
    }
    r.formats.resize(w.formats.size());
    for (size_t i=0;i<w.formats.size();++i) {
        const auto& x=w.formats[i]; auto& out=r.formats[i];
        out.target=x.second;
        if (const auto* row=r.lookup(x.first))
            if (!target(sdk,*row,out.target,out.display)) return "target_format_failed";
    }
    r.parses.resize(w.parses.size());
    for (size_t i=0;i<w.parses.size();++i) {
        const auto& x=w.parses[i]; auto& out=r.parses[i];
        if (!utf8(x.second.c_str(),x.second.size()+1,out.original)) return "malformed_utf16_parse_text";
        const auto* row=r.lookup(x.first); if (!row) continue;
        if (row->isData) { out.display.reason=pc::kDataParameter; continue; }
        char16_t buf[128]{};
        memcpy(buf,x.second.data(),x.second.size()*sizeof(char16_t));
        if (!sdk.parse(x.first,buf,out.parsed,out.result)) return "target_parse_failed";
        if (out.result==0 && pc::normalizedOk(out.parsed)) {
            if (!target(sdk,*row,out.parsed,out.display)) return "parsed_format_failed";
        } else out.display.reason=out.result==0 ? "invalid_parsed_normalized" : "parser_declined";
    }
    if (const char* why=sdk.checkpoint()) return why;
    int32_t after=-1;
    if (!sdk.count(after) || r.count!=after) return "plugin_parameter_table_changed";
    for (const auto& kv:r.rows) {
        const Row& row=kv.second;
        if (row.index>=0 && (!sdk.info(row.index,p) || !sameInfo(row.p,p))) return "plugin_parameter_table_changed";
    }
    // Supplemental names and metadata are published too. A changed SDK
    // declaration invalidates this page, including a formerly duplicate ID.
    for (const auto& extra:r.duplicateInfo310)
        if (!sdk.info(extra.index,p) || !sameInfo(extra.p,p)) return "plugin_parameter_table_changed";
    return nullptr;
}
} // host16_plugin_values
