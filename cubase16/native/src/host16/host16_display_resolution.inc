// D13. inspect_midi_display_resolution on Cubase 16 (level 0, memory only, no host call, no project needed) = 15
// position-wire-native.inc:139-190: same operation, same reply. Addresses: sealed map fable-static/displayppq (SEAL 435ef147).
// One process-wide double holds the display PPQ (ticks per quarter, 480.0 = "1/16 is 120"); stored positions stay at 480.
// To find it again in another build: search the masked patterns of map.json (each is unique), take the address from the operand
// of the getter, and require the setter and the formatter to name the same one. Not a pin: 0x2b2eca8, getter * 0.25 as in 15's
// preference page, but on 16 a borrow step of the TDiffTimeValue formatting.
// Included by host16_read_chain.inc inside namespace host16_read_chain, after host16_midi_read.inc.
namespace display16 {
static constexpr uintptr_t kPpq = 0x5513138;
static constexpr mr::CodePin kPins[] = {
    {0x2b23ac0, "09:7fcf17a7d43e30fdd72dee149b760b94bcfd6ed4634db9f8d04d18f5a1eeb9e3"},                     // getter: movsd xmm0,[kPpq]; ret
    {0x2b24410, "09:2371b7c24a662af987b63f9b3377f9ca693029ac03baa62b5444f3f6250c84ae"},                     // setter: movsd [kPpq],xmm0; ret
    {0x2b2353a, "10:96978723e2d1399e436ca09a085936720f81df0966198914136fb65da62ad778"},       // Bars+Beats formatter: [kPpq] / 480.0
    {0x2b296a9, "12:46d4fb3070e0dd5b45bc583891ffd247f5a19fd7971fe296791a400a7dffe041"},   // the preference is applied: value * 4, to double, setter
};
static_assert(0x2b23ac0 + 8 + 0x029ef670 == kPpq && 0x2b24410 + 8 + 0x029eed20 == kPpq && 0x2b2353a + 8 + 0x029efbf6 == kPpq);
struct Resolution { bool ok = false; const char* error = "not_read"; double ppq = 0; };
static Resolution read() {
    Resolution r;
    for (const auto& p : kPins) if (!mr::bytesAt(p.rva, p.hex)) { r.error = "display_resolution_pin_mismatch"; return r; }
    if (rc::imageClass(state.report.image, state.base + kPpq) != rc::AddressClass::ImageData || !rdv(state.base + kPpq, r.ppq)) { r.error = "display_resolution_unreadable"; return r; }
    if (!position_wire::displayPpqUsable(r.ppq)) { r.error = "display_resolution_value_outside_preference_range"; return r; }
    r.ok = true; r.error = nullptr; return r;
}
// The last SAVED preference (Cubase writes UserPreferences.xml on preference apply / quit); a cross-check only.
static int storedPreference() {
    wchar_t path[MAX_PATH]{}; const DWORD n = GetEnvironmentVariableW(L"APPDATA", path, MAX_PATH);
    if (!n || n >= MAX_PATH - 64) return -1;
    wcscat_s(path, L"\\Steinberg\\Cubase 16_64\\UserPreferences.xml");
    FILE* x = nullptr; if (_wfopen_s(&x, path, L"rb") || !x) return -1;
    std::string text; static char buf[4096]; size_t got = 0;
    while ((got = fread(buf, 1, sizeof(buf), x)) > 0 && text.size() < (1u << 22)) text.append(buf, got);
    fclose(x);
    const size_t at = text.find("name=\"TicksPerBeat\" value=\""); if (at == std::string::npos) return -1;
    return atoi(text.c_str() + at + 27);
}
static void emit(FILE* f, const Resolution& d) {
    fprintf(f, "\"display_resolution\":{\"ok\":%s", d.ok ? "true" : "false");
    if (d.ok) fprintf(f, ",\"ticks_per_sixteenth\":%.17g,\"display_ppq\":%.17g", d.ppq / 4.0, d.ppq);
    else fprintf(f, ",\"ticks_per_sixteenth\":null,\"display_ppq\":null,\"error\":\"%s\"", d.error);
    const int stored = storedPreference();
    if (stored > 0) fprintf(f, ",\"stored_preference_ticks_per_sixteenth\":%d", stored); else fputs(",\"stored_preference_ticks_per_sixteenth\":null", f);
    fputs(",\"source\":\"host global RVA 0x5513138 (display PPQ), pinned getter 0x2b23ac0 + setter 0x2b24410 + formatter 0x2b2353a + preference apply 0x2b296a9\","
          "\"preference\":\"Preferences > MIDI > MIDI Display Resolution (UserPreferences.xml group MIDI, key TicksPerBeat = ticks per 1/16)\","
          "\"internal_ppq\":480,\"internal_ppq_independent_of_display_resolution\":true}", f);
}
}  // namespace display16
static void opDisplayResolution(FILE* f) {
    fputs("\"ok\":true,\"read_only\":true,\"operation\":\"inspect_midi_display_resolution\",", f);
    display16::emit(f, display16::read());
    fputs(",\"display_format\":\"bars.beats.sixteenths.ticks (Cubase Bars+Beats); sixteenths 1-based, ticks 0-based in display ticks\",\"project_touched\":false}", f);
}
