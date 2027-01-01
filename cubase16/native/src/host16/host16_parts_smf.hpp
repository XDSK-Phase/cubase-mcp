#pragma once
#include <cmath>
#include <cstdint>
#include "host16_write_core.hpp"
#include "../midi-tick-core.hpp"
#include "../p0_smf.hpp"

// C-O5. Same 15 SMF reader/writer, release conversion and storage scope.
// No implicit expansion of curves, mute, note expression or played timing.
namespace host16_parts_smf {
namespace mt = midi_tick;
namespace wc = host16_write_core;
namespace smf = p0_smf;
struct Counts {
    unsigned families[8] = {};
    unsigned rounded = 0, muted = 0, expressions = 0, curved = 0;
    unsigned failedRow = 0; uintptr_t failedId = 0;
    unsigned noteAttributes = 0;
    bool noteAttributesKnown = true;
    double maxTickRoundingError = 0;
};
struct Product {
    Counts stats{};
    smf::Track track{};
    smf::Bytes bytes{};
    double origin = 0;
    template<class RoundTrip> bool tick(double native, smf::Tick& result, RoundTrip& conversion) {
        if (!std::isfinite(native) || native <= -0.5 || native >= 0x1.0p53) return false;
        const double whole = std::round(native);
        if (whole < 0 || whole >= 0x1.0p53 || !conversion(native, whole)) return false;
        const double errorTicks = std::abs(native - whole);
        if (errorTicks > 1e-9) {
            ++stats.rounded;
            stats.maxTickRoundingError = (std::max)(stats.maxTickRoundingError, errorTicks);
        }
        result = static_cast<smf::Tick>(whole); return true;
    }
    template<class RoundTrip> bool begin(double start, double offset, double length, RoundTrip& conversion) {
        origin = start - offset;
        return std::isfinite(origin) && std::isfinite(length) && length >= 0 && tick(start + length, track.end, conversion);
    }
    template<class Row, class RoundTrip>
    const char* add(const Row& r, const unsigned char* payload, size_t size, RoundTrip& conversion) {
        smf::Event e{};
        const double absolute = origin + r.local;
        if (!tick(absolute, e.tick, conversion)) return "smf_unverified_or_negative_event_tick";
        if (r.kind == mt::SysEx) {
            if (!payload || size < 2 || size > wc::kMaxSysEx || payload[0] != 0xf0 || payload[size - 1] != 0xf7) return "smf_incomplete_sysex";
            e.status = 0xf0; e.data.assign(payload + 1, payload + size);
        } else {
            if (r.channel < 0 || r.channel > 15) return "smf_midi_channel_out_of_range";
            if (!std::isfinite(r.norm) || r.norm < 0 || r.norm > 1) return "smf_value_out_of_range";
            const uint8_t channel = static_cast<uint8_t>(r.channel);
            const uint8_t key = static_cast<uint8_t>(r.word);
            const uint8_t data = static_cast<uint8_t>(wc::decode7(r.norm));
            switch (r.kind) {
                case mt::Note: {
                    smf::Tick end = 0;
                    if (r.word > 127 || !data || !r.hasLength || !std::isfinite(r.releaseNorm) || r.releaseNorm < 0 || r.releaseNorm > 1 ||
                        !tick(absolute + r.length, end, conversion) || end <= e.tick) return "smf_invalid_note_velocity_release_or_end";
                    const uint8_t rel = static_cast<uint8_t>(wc::decode7(r.releaseNorm)); // 15: releaseVelocity from +0xe8
                    e.status = static_cast<uint8_t>(0x90 | channel); e.data = {key, data};
                    track.events.push_back({end, static_cast<uint8_t>(0x80 | channel), 0, {key, rel}});
                    track.end = (std::max)(track.end, end);
                    break;
                }
                case mt::CC:
                    if (r.word > 127) return "smf_invalid_cc_number";
                    e.status = static_cast<uint8_t>(0xb0 | channel); e.data = {key, data}; break;
                case mt::Program:
                    if (r.word > 127) return "smf_noncanonical_program";
                    e.status = static_cast<uint8_t>(0xc0 | channel); e.data = {key}; break;
                case mt::Pressure: case mt::PolyPressure:
                    if (wc::encode7(data) != r.norm) return "smf_noncanonical_pressure";
                    if (r.kind == mt::PolyPressure) {
                        if (r.word > 127) return "smf_invalid_poly_pressure_key";
                        e.status = static_cast<uint8_t>(0xa0 | channel); e.data = {key, data};
                    } else { e.status = static_cast<uint8_t>(0xd0 | channel); e.data = {data}; }
                    break;
                case mt::PitchBend: {
                    const int v = wc::decode14(r.norm);
                    if (wc::encode14(v) != r.norm) return "smf_noncanonical_pitch_bend";
                    e.status = static_cast<uint8_t>(0xe0 | channel);
                    e.data = {static_cast<uint8_t>(v & 127), static_cast<uint8_t>(v >> 7)}; break;
                }
                default: return "smf_unrepresented_midi_event_class";
            }
        }
        ++stats.families[r.kind];
        if (r.muted) ++stats.muted;
        if (r.expression) ++stats.expressions;
        if (r.curveOwner) ++stats.curved;
        track.end = (std::max)(track.end, e.tick);
        track.events.push_back(std::move(e));
        return nullptr;
    }
    const char* encode() {
        std::stable_sort(track.events.begin(), track.events.end(), [](const smf::Event& a, const smf::Event& b) {
            if (a.tick != b.tick) return a.tick < b.tick;
            return (a.status & 0xf0) == 0x80 && (b.status & 0xf0) != 0x80;
        });
        smf::File file{0,480,{}}, decoded{};
        file.tracks.emplace_back(std::move(track));
        if (!smf::write(file, bytes) || !smf::read(smf::view(bytes), decoded) || !(file == decoded)) {
            bytes.clear(); return "smf_roundtrip_or_delta_encoding_failed";
        }
        track = std::move(file.tracks.front());
        return nullptr;
    }
};
struct Domain {
    bool fieldReviewed = false, midiVerified = false, instrumentVerified = false;
    const char* why(bool instrument, int observed) const {
        if (!fieldReviewed) return "midi_track_timebase_field_unconfirmed_on_build";
        if (observed != 0) return "linear_or_unknown_track_timebase_requires_independent_endpoint_readback";
        if (instrument && !instrumentVerified) return "instrument_track_musical_tick_endpoints_unconfirmed";
        if (!instrument && !midiVerified) return "midi_track_musical_tick_endpoints_unconfirmed";
        return nullptr;
    }
};
} // namespace host16_parts_smf
