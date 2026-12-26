// =============================================================================
// SYNWAVE - include/synwave/service.hpp
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
#pragma once

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <future>
#include <map>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#ifndef SYNWAVE_NO_AAC_ENCODER
#include "synwave/aac_encoder.hpp"
#endif
#include "synwave/aac_stages.hpp"
#include "synwave/audio_input.hpp"
#include "synwave/contribution.hpp"
#include "synwave/dab_pad.hpp"
#include "synwave/external_encoder.hpp"
#include "synwave/fm_processor.hpp"
#include "synwave/levels.hpp"
#include "synwave/mot.hpp"
#include "synwave/mp2_encoder.hpp"
#include "synwave/now_playing.hpp"
#include "synwave/pad_source.hpp"
#include "synwave/slide_fit.hpp"
#include "synwave/pipe_process.hpp"
#include "synwave/processor_settings.hpp"
#include "synwave/rate32.hpp"
#include "synwave/stream_input.hpp"
#include "synwave/text_config.hpp"

namespace synwave::encoder::service {

// The encoder as a service. DAB+ path: every 24 ms one logical frame of a sub-channel, from super frames made here (silent
// audio or audio coded with the AAC LC encoder of its own, with the dynamic label, DL Plus and the slideshow in the PAD) or read
// from an external encoder, written to a file
// and sent to the multiplexer. FM path: PCM at 48 kHz through the audio processor into a file. Both take their audio from the
// inputs of stream_input.hpp; on the DAB+ path it is handed to the external encoder. The label of the PAD comes from the title
// of a stream, a text file or pad_file, alone or in turn with the lines of labels_file. The multiplexer can be reached over
// TCP and UDP, at more than one address. The caller owns the clock and calls tick() every 24 ms (tools/synwave_encoderd.cpp).
// Classic DAB audio is coded by the Layer II encoder of mp2_encoder.hpp (source = mp2).
// The own AAC encoder (source = aac) is AAC LC without SBR unless asked for; it can be left out of a build (SYNWAVE_NO_AAC_ENCODER). Nothing is
// emitted.

using Bytes = std::vector<std::uint8_t>;

constexpr std::int64_t kFrameMs = 24;
constexpr std::size_t kFmFramesPerTick = 1152;  // 24 ms at 48 kHz
constexpr std::size_t kMaxEdiOutputs = 4;

enum class Source { Off, Silence, External, Aac, Mp2 };

// How the two sides are coded. Auto follows the keys `stereo` and `ps`.
enum class ChannelMode { Auto, Mono, Stereo, JointStereo, DualMono, ParametricStereo };

struct Config {
    Source source = Source::Silence;
    unsigned bitrate_kbps = 64;
    bool stereo = true;
    ChannelMode channel_mode = ChannelMode::Auto;  // docs/CODEC_STAGES.md has the support matrix
    unsigned dab_sample_rate = 48000;  // DAB+: 48000, or 32000 (the input stays at 48000 and is converted)
    bool psy_improved = true;          // source = aac: the second psychoacoustic model; psy_model = classic for the first
    bool psy_tuned = false;            // psy_model = tuned (aac and mp2), off unless asked for
    CodingTools tools;                 // source = aac: tns, sbr_harmonics, sbr_transients, sbr_coupling, all off
    unsigned mp2_sample_rate = 48000;  // source = mp2: 48000, or 24000 (frames of 48 ms)
    bool sbr = false;  // source = aac: HE-AAC, off unless asked for; always used at 48 kbit/s and below
    bool ps = false;   // source = aac with sbr: parametric stereo (HE-AAC v2), off unless asked for
    unsigned subchannel_id = 1;
    std::string external_file;  // settings of the external encoder
    std::string pad_file;       // dynamic label and DL Plus (docs/examples/pad.conf); read again when it changes
    std::string slides_dir;     // JPEG and PNG pictures, sent in the order of their names
    std::string state_file;     // remembers the next MOT transport id
    std::string superframe_file;
    std::uint32_t file_max_mb = 100;
    std::vector<contribution::Endpoint> edi_connect;  // TCP, at most kMaxEdiOutputs together with edi_udp
    std::vector<contribution::Endpoint> edi_udp;
    bool edi_dsti = false;   // edi_protocol = dsti: a single stream (STI-D) in place of the DETI items
    bool edi_pft = false;    // UDP only: PFT fragments
    unsigned edi_fec = 0;    // lost fragments that Reed-Solomon can restore, 0 to 5
    unsigned edi_mtu = 1400;
    std::optional<std::uint32_t> edi_timestamp_ms;  // time stamps this far ahead of the clock of the computer
    unsigned edi_tai_utc = 37;                      // seconds between TAI and UTC, for the time stamps
    input::Settings fm_input;
    input::Settings dab_input;   // audio handed to the external encoder on its standard input
    bool dab_input_is_fm = false;  // dab_input = fm: the same audio as the FM path
    std::string dls_file;        // the title of what is playing, first line; read again when it changes
    std::string label_out_file;  // the label that is on, for another program (an external encoder, RDS)
    std::string labels_file;     // more labels, one a line, sent in turn with the title or the text of pad_file
    std::uint32_t label_seconds = 15;
    std::uint32_t slide_seconds = 0;  // the shortest time from one picture to the next
    bool slide_delete = false;        // a picture is removed from slides_dir once it is queued
    bool slide_fit = false;           // a picture too large for a slide is scaled and coded again (libjpeg and libpng)
    int silence_threshold_db = -60;
    unsigned silence_after_s = 30;  // 0: no silence detection
    bool silence_exit = false;      // end the service on silence, for a supervisor to act on
    unsigned stereo_alarm_after_s = 0;  // one side silent or the sides opposed for this long is named; 0: off
    bool dry_run = false;        // --check: read files, open nothing
    std::string fm_output_file;
    std::string processor_file;  // station settings of the processor
    std::string preset_file;
    std::string status_file;
    std::uint32_t status_interval_ms = 1000;
    std::string levels_file;  // the VU meters alone, written more often than the status
    std::uint32_t levels_interval_ms = 100;
    bool realtime = true;
    std::uint64_t max_frames = 0;
};

inline mp2::Header mp2_header(const Config& c) {
    const mp2::Mode mode = !c.stereo                                    ? mp2::Mode::SingleChannel
                           : c.channel_mode == ChannelMode::JointStereo ? mp2::Mode::JointStereo
                           : c.channel_mode == ChannelMode::DualMono    ? mp2::Mode::DualChannel
                                                                        : mp2::Mode::Stereo;
    return {c.mp2_sample_rate, c.bitrate_kbps, mode};
}

// Reads "key = value" lines. An empty string on success; otherwise `config` is left unchanged and the string names the line.
inline std::string parse_config(std::string_view source, Config& config) {
    Config c;
    std::optional<bool> stereo_key;
    std::optional<bool> ps_key;
    for (const text::Line& line : text::lines_of(source)) {
        const std::string where = "line " + std::to_string(line.number) + ": ";
        std::string key;
        std::string_view value;
        if (!text::split_pair(line.content, key, value)) {
            return where + "expected key = value";
        }
        bool ok = true;
        unsigned long whole = 0;
        contribution::Endpoint endpoint;
        input::Settings* in = key.rfind("fm_input", 0) == 0 ? &c.fm_input : key.rfind("dab_input", 0) == 0 ? &c.dab_input : nullptr;
        const std::string option = in == nullptr ? std::string() : key.substr(key.find("input") + 5);
        const auto signed_number = [&](long low, long high, int& out) {
            const bool minus = !value.empty() && value.front() == '-';
            unsigned long magnitude = 0;
            if (!text::to_unsigned(minus ? value.substr(1) : value, 10, 1000UL, magnitude)) {
                return false;
            }
            const long number = minus ? -static_cast<long>(magnitude) : static_cast<long>(magnitude);
            out = static_cast<int>(number);
            return number >= low && number <= high;
        };
        if (key == "source") {
            ok = value == "off" || value == "silence" || value == "external" || value == "aac" || value == "mp2";
            c.source = value == "off" ? Source::Off : value == "external" ? Source::External
                       : value == "aac" ? Source::Aac : value == "mp2" ? Source::Mp2 : Source::Silence;
        } else if (key == "bitrate_kbps") {
            ok = text::to_unsigned(value, 10, 192UL, whole) && dabplus::subchannel_index(static_cast<unsigned>(whole)) != 0;
            c.bitrate_kbps = static_cast<unsigned>(whole);
        } else if (key == "channel_mode") {
            constexpr std::array<std::string_view, 6> names = {"auto", "mono", "stereo", "joint_stereo", "dual_mono",
                                                               "parametric_stereo"};
            const auto found = std::find(names.begin(), names.end(), value);
            ok = found != names.end();
            c.channel_mode = static_cast<ChannelMode>(ok ? found - names.begin() : 0);
        } else if (key == "psy_model") {
            ok = value == "improved" || value == "classic" || value == "tuned";
            c.psy_tuned = value == "tuned";
            c.psy_improved = value != "classic";
        } else if (key == "dab_sample_rate") {
            ok = text::to_unsigned(value, 10, 48000UL, whole) && (whole == 48000 || whole == 32000);
            c.dab_sample_rate = static_cast<unsigned>(whole);
        } else if (key == "mp2_sample_rate") {
            ok = text::to_unsigned(value, 10, 48000UL, whole) && (whole == 48000 || whole == 24000);
            c.mp2_sample_rate = static_cast<unsigned>(whole);
        } else if (key == "stereo") {
            ok = text::to_bool(value, c.stereo);
            stereo_key = c.stereo;
        } else if (key == "sbr") {
            ok = text::to_bool(value, c.sbr);
        } else if (key == "ps_phase") {
            ok = text::to_bool(value, c.tools.phase);
        } else if (key == "tns") {
            ok = text::to_bool(value, c.tools.tns);
        } else if (key == "sbr_harmonics") {
            ok = text::to_bool(value, c.tools.harmonics);
        } else if (key == "sbr_transients") {
            ok = text::to_bool(value, c.tools.transients);
        } else if (key == "sbr_header_once") {
            ok = text::to_bool(value, c.tools.header_once);
        } else if (key == "sbr_coupling") {
            ok = text::to_bool(value, c.tools.coupling);
        } else if (key == "ps") {
            ok = text::to_bool(value, c.ps);
            ps_key = c.ps;
        } else if (key == "subchannel_id") {
            ok = text::to_unsigned(value, 10, 63UL, whole);
            c.subchannel_id = static_cast<unsigned>(whole);
        } else if (key == "external_file") {
            c.external_file = std::string(value);
        } else if (key == "pad_file") {
            c.pad_file = std::string(value);
        } else if (key == "slides_dir") {
            c.slides_dir = std::string(value);
        } else if (key == "state_file") {
            c.state_file = std::string(value);
        } else if (key == "superframe_file") {
            c.superframe_file = std::string(value);
        } else if (key == "file_max_mb") {
            ok = text::to_unsigned(value, 10, 100000UL, whole) && whole >= 1;
            c.file_max_mb = static_cast<std::uint32_t>(whole);
        } else if (key == "edi_connect" || key == "edi_udp") {
            ok = contribution::parse_endpoint(value, endpoint) && c.edi_connect.size() + c.edi_udp.size() < kMaxEdiOutputs;
            (key == "edi_udp" ? c.edi_udp : c.edi_connect).push_back(endpoint);
        } else if (key == "edi_protocol") {
            ok = value == "deti" || value == "dsti";
            c.edi_dsti = value == "dsti";
        } else if (key == "edi_pft") {
            ok = text::to_bool(value, c.edi_pft);
        } else if (key == "edi_fec") {
            ok = text::to_unsigned(value, 10, 5UL, whole);
            c.edi_fec = static_cast<unsigned>(whole);
        } else if (key == "edi_mtu") {
            ok = text::to_unsigned(value, 10, 16383UL, whole) && whole >= 64;
            c.edi_mtu = static_cast<unsigned>(whole);
        } else if (key == "edi_timestamp_ms") {
            ok = text::to_unsigned(value, 10, 60000UL, whole);
            c.edi_timestamp_ms = static_cast<std::uint32_t>(whole);
        } else if (key == "edi_tai_utc") {
            ok = text::to_unsigned(value, 10, 287UL, whole) && whole >= 32;
            c.edi_tai_utc = static_cast<unsigned>(whole);
        } else if (key == "labels_file") {
            c.labels_file = std::string(value);
        } else if (key == "label_seconds") {
            ok = text::to_unsigned(value, 10, 600UL, whole) && whole >= 5;
            c.label_seconds = static_cast<std::uint32_t>(whole);
        } else if (key == "slide_seconds") {
            ok = text::to_unsigned(value, 10, 3600UL, whole);
            c.slide_seconds = static_cast<std::uint32_t>(whole);
        } else if (key == "slide_delete") {
            ok = text::to_bool(value, c.slide_delete);
        } else if (key == "slide_fit") {
            ok = text::to_bool(value, c.slide_fit);
        } else if (key == "silence_threshold_db") {
            ok = signed_number(-100, -10, c.silence_threshold_db);
        } else if (key == "stereo_alarm_after_s") {
            ok = text::to_unsigned(value, 10, 3600UL, whole);
            c.stereo_alarm_after_s = static_cast<unsigned>(whole);
        } else if (key == "silence_after_s") {
            ok = text::to_unsigned(value, 10, 3600UL, whole);
            c.silence_after_s = static_cast<unsigned>(whole);
        } else if (key == "silence_exit") {
            ok = text::to_bool(value, c.silence_exit);
        } else if (in != nullptr && option.empty()) {
            if (key == "dab_input" && value == "fm") {
                c.dab_input_is_fm = true;
            } else {
                ok = input::parse_spec(value, in->spec);
            }
        } else if (in != nullptr && option == "_backup") {
            ok = input::parse_spec(value, in->backup);
        } else if (in != nullptr && option == "_backup_after_s") {
            ok = text::to_unsigned(value, 10, 3600UL, whole) && whole >= 1;
            in->backup_after_s = static_cast<unsigned>(whole);
        } else if (in != nullptr && option == "_backup_return_s") {
            ok = text::to_unsigned(value, 10, 3600UL, whole);
            in->backup_return_s = static_cast<unsigned>(whole);
        } else if (in != nullptr && option == "_format") {
            ok = parse_sample_format(value, in->format.format);
        } else if (in != nullptr && option == "_downmix") {
            ok = text::to_bool(value, in->downmix);
        } else if (in != nullptr && option == "_resample") {
            ok = text::to_bool(value, in->resample);
        } else if (in != nullptr && option == "_rate") {
            ok = text::to_unsigned(value, 10, static_cast<unsigned long>(kHighestInputRate), whole) && whole >= kLowestInputRate;
            in->rate = static_cast<unsigned>(whole);
        } else if (in != nullptr && option == "_channels") {
            ok = text::to_unsigned(value, 10, static_cast<unsigned long>(kMostChannels), whole) && whole >= 1;
            in->format.channels = static_cast<unsigned>(whole);
        } else if (in != nullptr && option == "_drift") {
            ok = value == "auto" || value == "on" || value == "off";
            in->drift = value == "on" ? input::Drift::On : value == "off" ? input::Drift::Off : input::Drift::Auto;
        } else if (in != nullptr && option == "_prefill") {
            ok = value == "auto" || value == "on" || value == "off";
            in->prefill = value == "on" ? input::Drift::On : value == "off" ? input::Drift::Off : input::Drift::Auto;
        } else if (in != nullptr && option == "_buffer_ms") {
            ok = text::to_unsigned(value, 10, 2000UL, whole) && (whole == 0 || whole >= 20);
            in->buffer_ms = static_cast<unsigned>(whole);
        } else if (in != nullptr && option == "_gain_db") {
            ok = signed_number(-24, 24, in->gain_db);
        } else if (in != nullptr && option == "_interface") {
            contribution::Endpoint check;
            ok = contribution::parse_endpoint(std::string(value) + ":1", check);
            in->interface = std::string(value);
        } else if (in != nullptr && option == "_pair") {
            ok = text::to_unsigned(value, 10, 7UL, whole) && whole >= 1;
            in->pair = static_cast<unsigned>(whole);
        } else if (in != nullptr && option == "_decoder") {
            ok = value.size() <= 1024 && text::printable(value);
            in->decoder = std::string(value);
        } else if (key == "dls_file") {
            c.dls_file = std::string(value);
        } else if (key == "label_out_file") {
            c.label_out_file = std::string(value);
        } else if (key == "fm_output_file") {
            c.fm_output_file = std::string(value);
        } else if (key == "processor_file") {
            c.processor_file = std::string(value);
        } else if (key == "preset_file") {
            c.preset_file = std::string(value);
        } else if (key == "status_file") {
            c.status_file = std::string(value);
        } else if (key == "status_interval_ms") {
            ok = text::to_unsigned(value, 10, 60000UL, whole) && whole >= 100;
            c.status_interval_ms = static_cast<std::uint32_t>(whole);
        } else if (key == "levels_file") {
            c.levels_file = std::string(value);
        } else if (key == "levels_interval_ms") {
            ok = text::to_unsigned(value, 10, 5000UL, whole) && whole >= 50;
            c.levels_interval_ms = static_cast<std::uint32_t>(whole);
        } else if (key == "pace") {
            ok = value == "realtime" || value == "fast";
            c.realtime = value != "fast";
        } else if (key == "max_frames") {
            ok = text::to_unsigned(value, 10, 4000000000UL, whole);
            c.max_frames = whole;
        } else {
            return where + "unknown key " + key;
        }
        if (!ok) {
            return where + "bad value for " + key;
        }
    }
    if (c.source == Source::External && c.external_file.empty()) {
        return "source = external needs external_file";
    }
    if (c.edi_fec != 0 && !c.edi_pft) {
        return "edi_fec needs edi_pft = on";
    }
    if (c.channel_mode != ChannelMode::Auto) {
        const bool two = c.channel_mode != ChannelMode::Mono;
        const bool parametric = c.channel_mode == ChannelMode::ParametricStereo;
        if ((stereo_key && *stereo_key != two) || (ps_key && *ps_key != parametric)) {
            return "channel_mode contradicts stereo or ps: leave those keys out";
        }
        c.stereo = two;
        c.ps = parametric;
    }
    if (c.channel_mode == ChannelMode::DualMono && c.source != Source::Mp2) {
        return "channel_mode = dual_mono needs source = mp2: DAB+ (ETSI TS 102 563) has no dual mono mode";
    }
    if (c.channel_mode == ChannelMode::ParametricStereo && c.source == Source::Mp2) {
        return "channel_mode = parametric_stereo needs source = aac: Layer II has no parametric stereo";
    }
    if (c.source == Source::External && c.channel_mode != ChannelMode::Auto && c.channel_mode != ChannelMode::Mono &&
        c.channel_mode != ChannelMode::Stereo) {
        return "source = external: the external encoder chooses how it codes; channel_mode = mono or stereo sets what it is fed";
    }
    if (c.dab_sample_rate != 48000 && c.source != Source::Aac && c.source != Source::Silence) {
        return "dab_sample_rate = 32000 needs source = aac or silence";
    }
    for (const input::Settings* in : {&c.fm_input, &c.dab_input}) {
        if (in->spec.kind != input::Kind::None && in->spec.kind != input::Kind::Sdp && in->format.channels > 2 && !in->downmix) {
            return "an input of more than two channels needs its _downmix = on";
        }
        if (in->backup.kind != input::Kind::None && in->spec.kind == input::Kind::None) {
            return "a _backup needs the input it stands in for";
        }
        if (in->rate != 48000 && !in->resample) {
            return "an input at another rate than 48000 Hz needs its _resample = on";
        }
        if (in->resample && in->spec.kind != input::Kind::None && in->spec.kind != input::Kind::File) {
            return "only a file input can be converted from another rate";
        }
    }
    const bool fm_input = c.fm_input.spec.kind != input::Kind::None;
    const bool dab_input = c.dab_input.spec.kind != input::Kind::None || c.dab_input_is_fm;
#ifdef SYNWAVE_NO_AAC_ENCODER
    if (c.source == Source::Aac) {
        return "source = aac: this build has no AAC encoder";
    }
#endif
    if (dab_input && c.source != Source::External && c.source != Source::Aac && c.source != Source::Mp2) {
        return "dab_input needs source = external, aac or mp2";
    }
    if (c.sbr && c.source != Source::Aac) {
        return "sbr needs source = aac";
    }
    if (c.source != Source::Aac && (c.tools.tns || c.tools.harmonics || c.tools.transients || c.tools.coupling ||
                                     c.tools.phase || c.tools.header_once)) {
        return "tns, sbr_harmonics, sbr_transients, sbr_coupling, sbr_header_once and ps_phase need source = aac";
    }
    const bool high_band = c.sbr || c.bitrate_kbps <= dabplus::kSbrAlwaysKbps;
    if (!high_band && (c.tools.harmonics || c.tools.transients || c.tools.coupling || c.tools.header_once)) {
        return "sbr_harmonics, sbr_transients, sbr_coupling and sbr_header_once need sbr = on (or 48 kbit/s or less)";
    }
    if (c.tools.phase && !c.ps) {
        return "ps_phase needs ps = on";
    }
    if (c.tools.coupling && (!c.stereo || c.ps)) {
        return "sbr_coupling needs two coded channels: stereo = on and ps = off";
    }
    if (c.ps && (c.source != Source::Aac || !(c.sbr || c.bitrate_kbps <= dabplus::kSbrAlwaysKbps) || !c.stereo)) {
        return "ps needs source = aac, stereo = on and sbr = on (or 48 kbit/s or less)";
    }
    if (c.ps && c.bitrate_kbps < 16) {
        return "parametric stereo needs 16 kbit/s or more";
    }
    if (c.source == Source::Aac && !dab_input) {
        return "source = aac needs dab_input";
    }
    if (c.source == Source::Mp2) {
        if (!dab_input) {
            return "source = mp2 needs dab_input";
        }
        const std::string problem = mp2::validate(mp2_header(c));
        if (!problem.empty()) {
            return "source = mp2: " + problem;
        }
    }
    if (c.dab_input_is_fm && (!fm_input || c.dab_input.spec.kind != input::Kind::None)) {
        return "dab_input = fm needs an fm_input";
    }
    if (fm_input != !c.fm_output_file.empty()) {
        return "the FM path needs both fm_input and fm_output_file";
    }
    if (c.source == Source::Off && !fm_input) {
        return "there is nothing to do: source is off and there is no FM path";
    }
    config = c;
    return std::string();
}

// An output file that never grows past its limit: it is then renamed to *.1 and started again.
class RollingFile {
public:
    bool open(const std::string& path, std::uint64_t limit) {
        path_ = path;
        limit_ = limit;
        written_ = 0;
        stream_.open(path, std::ios::binary | std::ios::trunc);
        return static_cast<bool>(stream_);
    }

    void write(const void* data, std::size_t size) {
        if (path_.empty()) {
            return;
        }
        if (!stream_ || (written_ != 0 && written_ + size > limit_)) {
            if (!stream_) {
                ++errors_;
            }
            stream_.close();
            std::error_code ignored;
            std::filesystem::rename(path_, path_ + ".1", ignored);
            stream_.clear();
            stream_.open(path_, std::ios::binary | std::ios::trunc);
            written_ = 0;
        }
        stream_.write(static_cast<const char*>(data), static_cast<std::streamsize>(size));
        stream_.flush();
        written_ += size;
    }

    std::size_t errors() const { return errors_; }

private:
    std::string path_;
    std::ofstream stream_;
    std::uint64_t limit_ = 0;
    std::uint64_t written_ = 0;
    std::size_t errors_ = 0;
};

class Service {
public:
    // `directory` is where relative paths start. An empty string on success.
    std::string open(const Config& config, const std::string& directory) {
        config_ = config;
        directory_ = directory;
        const std::uint64_t limit = static_cast<std::uint64_t>(config.file_max_mb) << 20;
        params_ = dabplus::AudioParams{};
        params_.sbr = config.sbr || config.bitrate_kbps <= dabplus::kSbrAlwaysKbps;  // the silence of this service too
        params_.dac_48k = config.dab_sample_rate == 48000;
        params_.stereo = config.stereo && !config.ps;
        params_.ps = config.ps;
        if (!config.superframe_file.empty() && !superframes_.open(path(config.superframe_file), limit)) {
            return "cannot write " + config.superframe_file;
        }
        for (const contribution::Endpoint& endpoint : config.edi_connect) {
            senders_.push_back(std::make_unique<contribution::TcpSender>());
            if (!senders_.back()->open(endpoint)) {
                return "edi_connect cannot be used";
            }
        }
        std::optional<pft::Options> fragments;
        if (config.edi_pft) {
            fragments.emplace();
            fragments->fec = config.edi_fec != 0;
            fragments->recoverable = config.edi_fec;
            fragments->mtu = config.edi_mtu;
        }
        for (const contribution::Endpoint& endpoint : config.edi_udp) {
            datagrams_.push_back(std::make_unique<contribution::UdpSender>());
            if (!datagrams_.back()->open(endpoint, fragments)) {
                return "edi_udp cannot be used";
            }
        }
        config_.fm_input.backup_threshold_db = config_.dab_input.backup_threshold_db = config.silence_threshold_db;
        dab_meter_.configure(config.silence_threshold_db, config.silence_after_s,
                             config.dab_input_is_fm ? config.fm_input.gain_db : config.dab_input.gain_db);
        fm_meter_.configure(config.silence_threshold_db, config.silence_after_s, config.fm_input.gain_db);
        dab_meter_.configure_stereo(config.stereo_alarm_after_s);
        fm_meter_.configure_stereo(config.stereo_alarm_after_s);
        if (config.source == Source::External) {
            std::string text;
            if (!read_file(path(config.external_file), text)) {
                return "cannot read " + config.external_file;
            }
            const std::string problem = external::parse_settings(text, external_settings_);
            if (!problem.empty()) {
                return config.external_file + ": " + problem;
            }
            if (!external_settings_.enabled || external_settings_.bitrate_kbps != config.bitrate_kbps) {
                return "the external encoder must be enabled and have the same bit rate";
            }
        }
        feeds_encoder_ = config.source == Source::External &&
                         (config.dab_input.spec.kind != input::Kind::None || config.dab_input_is_fm);
        if (config.dab_input.spec.kind != input::Kind::None) {
            dab_source_ = std::make_unique<input::Source>();
            const std::string problem = dab_source_->open(config_.dab_input, directory_, config.dry_run);
            if (!problem.empty()) {
                return "dab_input: " + problem;
            }
        }
#ifndef SYNWAVE_NO_AAC_ENCODER
        if (config.source == Source::Aac) {
            const std::string problem = own_.configure(config.dab_sample_rate, config.stereo, config.bitrate_kbps, config.sbr, config.ps,
                                                      config.channel_mode != ChannelMode::Stereo, config.psy_improved,
                                                      config.psy_tuned, config.tools);
            resampler_.reset();
            if (!problem.empty()) {
                return "source = aac: " + problem;
            }
        }
#endif
        if (config.source == Source::Mp2) {
            const std::string problem = mp2_.configure(mp2_header(config), config.psy_tuned);
            if (!problem.empty()) {
                return "source = mp2: " + problem;
            }
        }
        const std::string label_problem = load_pad();
        if (!label_problem.empty()) {
            return label_problem;
        }
        if (config.source == Source::Silence || config.source == Source::Aac || config.source == Source::Mp2) {
            load_transport_id();
            if (!config.slides_dir.empty() && !std::filesystem::is_directory(path(config.slides_dir))) {
                return "slides_dir is not a directory";
            }
            if (config.slide_fit && !pad::slide_fit_available) {
                return "slide_fit: this build cannot convert pictures, it was made without libjpeg and libpng";
            }
        }
        return open_fm(limit);
    }

    // One logical frame of each path. `now_ms` is any steady clock in milliseconds.
    void tick(std::int64_t now_ms) {
        std::vector<float> fm_audio;
        if (processor_ && !fm_source_->read(now_ms, kFmFramesPerTick, fm_audio)) {
            ++fm_starved_;
        }
        if (processor_) {
            fm_meter_.push(fm_audio);
        }
        if (frames_ % 5 == 0) {
            update_label(now_ms);
        }
        if (config_.source != Source::Off) {
            if (config_.source == Source::Aac) {
                code_audio(now_ms, fm_audio);
            } else if (config_.source == Source::Mp2) {
                code_layer_two(now_ms, fm_audio);
            } else if (feeds_encoder_) {
                feed_encoder(now_ms, fm_audio);
            } else if (pending_.empty()) {
                if (config_.source == Source::Silence) {
                    make_super_frame();
                } else {
                    read_external(now_ms);
                }
            }
            // A Layer II frame at 24 kHz is two logical frames, and the first must go in an even one (ETSI TS 103 466): the
            // pairs are pushed whole, so an even number waiting means that the next is a first half.
            const bool wait = config_.source == Source::Mp2 && config_.mp2_sample_rate == 24000 && !pending_.empty() &&
                              pending_.size() % 2 == 0 && frames_ % 2 != 0;
            if (!pending_.empty() && !wait) {
                const Bytes& frame = pending_.front();
                superframes_.write(frame.data(), frame.size());
                send(frame, now_ms);
                pending_.pop_front();
                ++frames_sent_;
            } else {
                underruns_ += wait ? 0 : 1;
                for (const auto& sender : senders_) {
                    sender->flush(now_ms);
                }
            }
        }
        if (processor_) {
            process_fm(fm_audio);
        }
        ++frames_;
    }

    std::uint64_t frames() const { return frames_; }

    // True when silence_exit is on and an input of the service has been silent for silence_after_s.
    bool silent_exit_due() const { return config_.silence_exit && (dab_meter_.silent() || (processor_ && fm_meter_.silent())); }

    std::string status() const {
        std::ostringstream out;
        out << "{\"service\":\"synwave-encoderd\",\"frames\":" << frames_ << ",\"dab\":{\"source\":\""
            << (config_.source == Source::Off ? "off" : config_.source == Source::Silence ? "silence"
                : config_.source == Source::Aac ? "aac" : config_.source == Source::Mp2 ? "mp2" : "external")
            << "\",\"frames_sent\":" << frames_sent_ << ",\"underruns\":" << underruns_
            << ",\"pad_inserted\":" << (pad_on_ ? "true" : "false") << ",\"pad_skipped\":" << pad_skipped_
            << ",\"slides_sent\":" << slides_ << ",\"slides_refused\":" << slides_refused_ << ",\"pad_errors\":" << pad_errors_
            << ",\"connected\":" << (connected() ? "true" : "false") << ",\"packets_dropped\":" << dropped()
            << ",\"external_restarts\":" << external_restarts_ << ",\"input\":" << input_status(dab_source_.get())
            << ",\"level\":" << level_status(dab_meter_, feeds_audio())
            << "},\"label\":\"" << label_source_ << "\",\"fm\":{\"on\":" << (processor_ ? "true" : "false")
            << ",\"starved_frames\":" << fm_starved_ << ",\"silent_frames\":" << fm_silent_ << ",\"peak\":" << fm_peak_
            << ",\"input\":" << input_status(fm_source_.get()) << ",\"level\":" << level_status(fm_meter_, processor_ != nullptr)
            << ",\"processor\":" << processor_status()
            << "},\"output_errors\":" << superframes_.errors() + fm_output_.errors() << "}\n";
        return out.str();
    }

    // The VU meters of both paths, null for a path without audio.
    std::string levels() const {
        return "{\"service\":\"synwave-encoderd\",\"frames\":" + std::to_string(frames_) +
               ",\"dab\":" + level_status(dab_meter_, feeds_audio()) + ",\"fm\":" + level_status(fm_meter_, processor_ != nullptr) +
               "}\n";
    }

    // The same as lines for a terminal.
    std::vector<std::string> meter_lines() const {
        std::vector<std::string> lines;
        if (processor_) {
            lines.push_back(fm_meter_.bar("FM  "));
        }
        if (feeds_audio()) {
            lines.push_back(dab_meter_.bar("DAB+"));
        }
        return lines;
    }

    bool write_status() const { return config_.status_file.empty() || replace_file(path(config_.status_file), status()); }

    bool write_levels() const { return config_.levels_file.empty() || replace_file(path(config_.levels_file), levels()); }

private:
    std::string path(const std::string& name) const {
        return (std::filesystem::path(directory_) / std::filesystem::path(name)).string();
    }

    static bool read_file(const std::string& name, std::string& out) {
        std::ifstream in(name, std::ios::binary);
        if (!in) {
            return false;
        }
        std::ostringstream data;
        data << in.rdbuf();
        out = data.str();
        return true;
    }

    // Whether the DAB+ path codes or hands on real audio.
    bool feeds_audio() const { return feeds_encoder_ || config_.source == Source::Aac || config_.source == Source::Mp2; }

    bool connected() const {
        return !senders_.empty() && std::all_of(senders_.begin(), senders_.end(), [](const auto& s) { return s->connected(); });
    }

    std::size_t dropped() const {
        std::size_t total = 0;
        for (const auto& sender : senders_) {
            total += sender->dropped();
        }
        for (const auto& sender : datagrams_) {
            total += sender->dropped();
        }
        return total;
    }

    void send(const Bytes& frame, std::int64_t now_ms) {
        if (senders_.empty() && datagrams_.empty()) {
            return;
        }
        contribution::AfOptions options;
        options.dsti = config_.edi_dsti;
        if (config_.edi_timestamp_ms) {
            // The clock of the computer gives the first stamp; after that each frame is 24 ms later than the one before.
            if (!stamp_started_) {
                const auto unix_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                                         std::chrono::system_clock::now().time_since_epoch())
                                         .count();
                stamp_base_ms_ = static_cast<std::int64_t>(unix_ms) + *config_.edi_timestamp_ms -
                                 static_cast<std::int64_t>(frames_) * kFrameMs;
                stamp_started_ = true;
            }
            options.time = contribution::timestamp_of(stamp_base_ms_ + static_cast<std::int64_t>(frames_) * kFrameMs,
                                                      config_.edi_tai_utc);
        }
        const Bytes packet = contribution::af_packet(frames_, config_.subchannel_id, frame, options);
        for (const auto& sender : senders_) {
            sender->send(packet, now_ms);
        }
        for (const auto& sender : datagrams_) {
            sender->send(packet);
        }
    }

    // The meters of the audio processor, over the last tenth of a second or more; null before the first reading.
    std::string processor_status() const {
        if (!processor_ || !processor_metered_) {
            return "null";
        }
        const ProcessorMeters& m = processor_meters_;
        std::ostringstream out;
        const auto list = [&out](const std::array<double, kBands>& values) {
            for (std::size_t b = 0; b < kBands; ++b) {
                out << (b == 0 ? "[" : ",") << values[b];
            }
            out << "]";
        };
        out << "{\"preset\":\"";
        for (const char c : processor_->preset().name) {  // a name is printable ASCII
            out << (c == '"' || c == '\\' ? "\\" : "") << c;
        }
        out << "\",\"preemphasis_us\":" << processor_preemphasis_us_ << ",\"latency_ms\":" << processor_->latency_ms()
            << ",\"chain\":\"" << (m.mode == ChainMode::Full ? "full" : "minimal") << "\",\"input_peak\":" << m.input_peak
            << ",\"output_peak\":" << m.output_peak << ",\"agc_gain_db\":" << m.agc_gain_db << ",\"band_agc_gain_db\":";
        list(m.band_agc_gain_db);
        out << ",\"band_reduction_db\":";
        list(m.band_reduction_db);
        out << ",\"hf_reduction_db\":" << m.hf_reduction_db << ",\"clip_percent\":" << m.clip_percent
            << ",\"bad_samples\":" << m.bad_samples << "}";
        return out.str();
    }

    static std::string level_status(const LevelMeter& meter, bool on) { return on ? meter.json() : "null"; }

    static std::string input_status(const input::Source* source) {
        if (source == nullptr) {
            return "null";
        }
        std::ostringstream out;
        out << "{\"kind\":\"" << source->kind_name() << "\",\"starved_frames\":" << source->starved()
            << ",\"lost_packets\":" << source->lost_packets() << ",\"dropped_bytes\":" << source->dropped_bytes()
            << ",\"restarts\":" << source->restarts();
        if (source->prefilled()) {
            out << ",\"underruns\":" << source->underruns();
        }
        if (const input::LiveBuffer* live = source->live()) {
            out << ",\"drift_ppm\":" << live->ppm() << ",\"buffer_ms\":" << live->level_ms() << ",\"underruns\":" << live->underruns()
                << ",\"overruns\":" << live->overruns() << ",\"drift_alarm\":" << (live->drift_alarm() ? "true" : "false");
        }
        if (const input::Source* spare = source->backup()) {
            out << ",\"backup\":{\"kind\":\"" << spare->kind_name() << "\",\"active\":" << (source->on_backup() ? "true" : "false")
                << ",\"switches\":" << source->backup_switches() << "}";
        }
        out << "}";
        return out.str();
    }

    // Reads pad_file when it is new or has changed. A damaged file keeps the settings and the label that were on.
    std::string load_pad() {
        const bool titles = !config_.dls_file.empty() || config_.fm_input.spec.kind == input::Kind::Http ||
                            config_.dab_input.spec.kind == input::Kind::Http;
        if (config_.pad_file.empty()) {
            if (!pad_on_ && (titles || !config_.slides_dir.empty() || !config_.labels_file.empty())) {
                pad_settings_.dl_plus = titles;
                pad_on_ = schedule_.configure(pad_settings_).empty();
            }
            return std::string();
        }
        std::error_code error;
        const auto changed = std::filesystem::last_write_time(path(config_.pad_file), error);
        if (!error && pad_loaded_ && changed == pad_time_) {
            return std::string();
        }
        std::string text;
        if (error || !read_file(path(config_.pad_file), text)) {
            return "cannot read " + config_.pad_file;
        }
        pad_time_ = changed;
        pad::PadSettings settings;
        pad::Message message;
        const std::string problem = pad::parse_pad(text, settings, message);
        if (!problem.empty()) {
            return config_.pad_file + ": " + problem;
        }
        if (!pad_loaded_ || settings.xpad != pad_settings_.xpad || settings.subfield_bytes != pad_settings_.subfield_bytes ||
            settings.subfields != pad_settings_.subfields ||
            settings.charset != pad_settings_.charset || settings.dl_plus != pad_settings_.dl_plus) {
            pad_settings_ = settings;
            schedule_.configure(settings);
        }
        pad_message_ = message;
        pad_loaded_ = true;
        pad_on_ = true;
        return std::string();
    }

    // Up to 4096 bytes of a text file; empty when there is none.
    std::string small_file(const std::string& name) const {
        if (name.empty()) {
            return std::string();
        }
        std::ifstream in(path(name), std::ios::binary);
        std::string data(4096, '\0');
        in.read(data.data(), static_cast<std::streamsize>(data.size()));
        data.resize(static_cast<std::size_t>(in.gcount()));
        return data;
    }

    // What dls_file says is playing: lines of artist, title or text, a StreamTitle block or one line, as parse_now_playing
    // reads them; of anything else the first line. `clear = on` asks receivers to remove the label.
    std::string file_title(bool& clear) const {
        const std::string data = small_file(config_.dls_file);
        const std::string_view first = text::trim(std::string_view(data).substr(0, data.find('\n')));
        clear = first == "clear = on";
        if (clear) {
            return std::string();
        }
        pad::NowPlaying now;
        if (pad::parse_now_playing(data, now).empty()) {
            return pad::clean_title(pad::message_of(now, false).text);
        }
        return pad::clean_title(data.substr(0, data.find('\n')));
    }

    // The lines of labels_file that say something, at most 32. A line that starts with '#' is a comment.
    std::vector<std::string> extra_labels() const {
        std::vector<std::string> out;
        const std::string data = small_file(config_.labels_file);
        for (const text::Line& line : text::lines_of(data)) {
            std::string label = pad::clean_title(std::string(line.content));
            if (!label.empty() && out.size() < 32) {
                out.push_back(std::move(label));
            }
        }
        return out;
    }

    // The label of this moment: the title of a stream, else dls_file, else the text of pad_file; with labels_file those lines
    // take turns with it. A stream title stays for ten seconds after the connection is lost.
    void update_label(std::int64_t now_ms) {
        if (!load_pad().empty()) {
            ++pad_errors_;
        }
        std::string title;
        if (dab_source_) {
            title = pad::clean_title(dab_source_->title());
        }
        if (title.empty() && fm_source_) {
            title = pad::clean_title(fm_source_->title());
        }
        if (!title.empty()) {
            stream_title_ = title;
            stream_title_ms_ = now_ms;
        } else if (!stream_title_.empty() && now_ms - stream_title_ms_ < 10000) {
            title = stream_title_;
        }
        const char* source = "stream";
        bool clear = false;
        if (title.empty()) {
            title = file_title(clear);
            source = "file";
        }
        pad::Message message;
        if (!title.empty()) {
            if (title != item_) {
                item_ = title;
                item_toggle_ = !item_toggle_;
            }
            message = pad::title_message(title, pad_settings_.dl_plus, item_toggle_);
        } else if (pad_loaded_ && !clear) {
            message = pad_message_;
            source = "pad";
        } else {
            source = "none";
        }
        if (!clear && !config_.labels_file.empty()) {
            const std::vector<std::string> extra = extra_labels();
            const std::size_t own = message.text.empty() ? 0 : 1;
            if (!extra.empty()) {
                const std::size_t turn = static_cast<std::size_t>(now_ms / (static_cast<std::int64_t>(config_.label_seconds) * 1000)) %
                                         (extra.size() + own);
                if (turn >= own) {
                    message = pad::Message{extra[turn - own], {}, item_toggle_, true};
                    source = "labels";
                }
            }
        }
        if (pad_on_ && pad_settings_.charset == pad::Charset::EbuLatin) {
            message.text = pad::to_ebu_repertoire(message.text);  // one character for one, so the tags still fit
        }
        label_source_ = source;
        if (pad_on_) {
            if (!message.text.empty()) {
                if (!schedule_.label().set_message(message).empty()) {
                    ++pad_errors_;
                }
            } else if (!label_text_.empty()) {
                schedule_.label().clear_display();
            }
        }
        if (message.text != label_text_) {
            label_text_ = message.text;
            if (!config_.label_out_file.empty() && !config_.dry_run) {
                replace_file(path(config_.label_out_file), label_text_ + "\n");
            }
        }
    }

    // Written aside and renamed, so a reader never sees half a file.
    static bool replace_file(const std::string& target, const std::string& content) {
        {
            std::ofstream out(target + ".tmp", std::ios::binary | std::ios::trunc);
            out << content;
            if (!out) {
                return false;
            }
        }
        std::error_code error;
        std::filesystem::rename(target + ".tmp", target, error);
        return !error;
    }

    // 24 ms of audio to the external encoder as 16-bit PCM, and the super frames it has ready. Nothing blocks.
    void feed_encoder(std::int64_t now_ms, const std::vector<float>& fm_audio) {
        std::vector<float> audio;
        if (dab_source_) {
            dab_source_->read(now_ms, kFmFramesPerTick, audio);
        } else {
            audio = fm_audio;
        }
        dab_meter_.push(audio);
        if (!program_.running()) {
            if (now_ms < restart_ms_) {
                return;
            }
            restart_ms_ = now_ms + 2000;
            if (started_) {
                ++external_restarts_;
            }
            started_ = true;
            frames_in_.clear();
            to_encoder_.clear();
            stream_ = std::make_unique<external::SuperFrameStream>(config_.bitrate_kbps);
            if (!program_.start(external_settings_.command, directory_).empty()) {
                return;
            }
        }
        if (to_encoder_.size() < 192000) {  // a program that does not read loses audio, not the service its memory
            const std::size_t step = config_.stereo ? 1 : 2;
            for (std::size_t i = 0; i + step <= audio.size(); i += step) {
                const float v = config_.stereo ? audio[i] : (audio[i] + audio[i + 1]) / 2.0F;
                const auto s = static_cast<std::int32_t>(std::clamp(v * 32768.0F, -32768.0F, 32767.0F));
                to_encoder_.push_back(static_cast<std::uint8_t>(s & 0xFF));
                to_encoder_.push_back(static_cast<std::uint8_t>((s >> 8) & 0xFF));
            }
        }
        const std::size_t taken = program_.write(to_encoder_.data(), to_encoder_.size());
        to_encoder_.erase(to_encoder_.begin(), to_encoder_.begin() + static_cast<std::ptrdiff_t>(taken));
        frames_in_.clear();
        program_.read(frames_in_, 65536);
        std::vector<Bytes> ready;
        stream_->push(frames_in_.data(), frames_in_.size(), ready);
        for (const Bytes& frame : ready) {
            split(frame);
        }
        while (pending_.size() > 250) {  // six seconds: an encoder that runs ahead is cut back
            pending_.pop_front();
        }
    }

    void load_transport_id() {
        std::string text;
        unsigned long value = 0;
        if (!config_.state_file.empty() && read_file(path(config_.state_file), text) &&
            text::to_unsigned(text::trim(std::string_view(text).substr(0, text.find('\n'))), 10, 65535UL, value)) {
            next_transport_id_ = static_cast<std::uint16_t>(value);
        }
    }

    // Whether a picture that starts as a JPEG or PNG also ends as one: a file that is still being written is left for later.
    static bool complete_image(const std::vector<std::uint8_t>& image) {
        const unsigned subtype = pad::image_subtype(image);
        if (subtype == 1) {
            for (std::size_t i = image.size() - 1; i > 0 && image.size() - i <= 1024; --i) {
                if (image[i] == 0xD9 && image[i - 1] == 0xFF) {
                    return true;
                }
            }
            return false;
        }
        if (subtype == 3) {
            static constexpr std::uint8_t kEnd[] = {'I', 'E', 'N', 'D', 0xAE, 0x42, 0x60, 0x82};
            return image.size() >= 16 && std::equal(std::begin(kEnd), std::end(kEnd), image.end() - 8);
        }
        return true;  // not a picture: refused by the caller
    }

    // The category and links of a picture, from NAME.params beside it: category, slide, category_title, click_url,
    // location_url. A damaged file gives the picture without them and counts as a PAD error.
    pad::SlideInfo slide_info(const std::filesystem::path& picture) {
        std::filesystem::path file = picture;
        file += ".params";
        std::string data;
        pad::SlideInfo info;
        if (!read_file(file.string(), data)) {
            return info;
        }
        bool ok = data.size() <= 4096;
        for (const text::Line& line : text::lines_of(data)) {
            std::string key;
            std::string_view value;
            unsigned long whole = 0;
            if (!ok || !text::split_pair(line.content, key, value)) {
                ok = false;
                break;
            }
            if (key == "category" || key == "slide") {
                ok = text::to_unsigned(value, 10, 255UL, whole);
                (key == "category" ? info.category : info.slide) = static_cast<unsigned>(whole);
            } else if (key == "category_title") {
                info.category_title = std::string(value);
            } else if (key == "click_url") {
                info.click_url = std::string(value);
            } else if (key == "location_url") {
                info.location_url = std::string(value);
            } else {
                ok = false;
            }
        }
        if (!ok || !pad::validate(info).empty()) {
            ++pad_errors_;
            return pad::SlideInfo{};
        }
        return info;
    }

    struct PendingSlide {
        std::string name;
        std::filesystem::path file;
        pad::SlideInfo info;
        std::string data;  // the file as it is
    };

    // Queues the next picture of the watched directory: one that is new or has changed goes first, else the one after the
    // last by name, round and round. The same picture keeps its transport id; a new or changed one gets a new id, also after
    // a restart (state_file).
    void queue_slide() {
        if (fitting_.valid()) {
            send_fitted();
            return;
        }
        const std::int64_t now = static_cast<std::int64_t>(frames_) * kFrameMs;
        if (slide_queued_ && now - slide_ms_ < static_cast<std::int64_t>(config_.slide_seconds) * 1000) {
            return;
        }
        std::map<std::string, std::pair<std::filesystem::path, std::filesystem::file_time_type>> files;
        std::error_code error;
        for (std::filesystem::directory_iterator it(path(config_.slides_dir), error), end; !error && it != end; it.increment(error)) {
            std::string extension = it->path().extension().string();
            std::transform(extension.begin(), extension.end(), extension.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            if (extension == ".jpg" || extension == ".jpeg" || extension == ".png") {
                std::error_code unknown;
                files.emplace(it->path().filename().string(), std::make_pair(it->path(), it->last_write_time(unknown)));
            }
        }
        if (files.empty()) {
            return;
        }
        auto chosen = files.end();
        for (auto it = files.begin(); it != files.end() && chosen == files.end(); ++it) {
            const auto seen = shown_.find(it->first);
            if (seen == shown_.end() || seen->second != it->second.second) {
                chosen = it;
            }
        }
        if (chosen == files.end()) {
            chosen = files.upper_bound(last_slide_);
            if (chosen == files.end()) {
                chosen = files.begin();
            }
        }
        const std::string name = chosen->first;
        const std::filesystem::path file = chosen->second.first;
        std::string data;
        const std::uintmax_t size = std::filesystem::file_size(file, error);
        const bool readable = !error && size <= (config_.slide_fit ? pad::kSourceMaxBytes : pad::kSlideMaxBytes) && read_file(file.string(), data);
        const std::vector<std::uint8_t> image(data.begin(), data.end());
        if (readable && !complete_image(image)) {
            last_slide_ = name;  // not marked as shown: it goes as soon as it is whole
            return;
        }
        if (shown_.size() >= 1000) {
            shown_.clear();
        }
        shown_[name] = chosen->second.second;
        last_slide_ = name;
        if (!readable) {
            ++slides_refused_;
            return;
        }
        PendingSlide slide;
        slide.name = name;
        slide.file = file;
        slide.info = slide_info(file);
        slide.data = std::move(data);
        if (!config_.slide_fit) {
            send_slide(slide, std::vector<std::uint8_t>(slide.data.begin(), slide.data.end()));
            return;
        }
        // Converting a large picture takes longer than a frame: it is done aside, except when nothing paces the service.
        slide_pending_ = std::move(slide);
        fitting_ = std::async(std::launch::async, [source = std::vector<std::uint8_t>(slide_pending_.data.begin(), slide_pending_.data.end())] {
            pad::FittedSlide fitted;
            static_cast<void>(pad::fit_slide(source, fitted));  // no bytes when it cannot be done
            return fitted.bytes;
        });
        if (!config_.realtime) {
            send_fitted();
        }
    }

    void send_fitted() {
        if (config_.realtime && fitting_.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
            return;
        }
        const std::vector<std::uint8_t> image = fitting_.get();
        if (image.empty()) {
            ++slides_refused_;
            return;
        }
        send_slide(slide_pending_, image);
    }

    // Puts a picture on the X-PAD. `image` is what is sent; `slide.data` is the file it comes from.
    void send_slide(const PendingSlide& slide, const std::vector<std::uint8_t>& image) {
        const std::int64_t now = static_cast<std::int64_t>(frames_) * kFrameMs;
        const std::string& name = slide.name;
        const pad::SlideInfo& info = slide.info;
        const std::string& data = slide.data;
        const std::filesystem::path& file = slide.file;
        std::error_code error;
        std::string identity = name + '\n' + info.category_title + '\n' + info.click_url + '\n' + info.location_url + '\n' +
                               std::to_string(info.category * 256 + info.slide) + '\n' + data;
        const auto key = std::make_pair(identity.size(), dabplus::au_crc(reinterpret_cast<const std::uint8_t*>(identity.data()),
                                                                         identity.size()));
        auto known = transport_ids_.find({name, key});
        const std::uint16_t id = known != transport_ids_.end() ? known->second : next_transport_id_;
        const std::vector<pad::PadGroup> groups = mot_.encode(image, name, id, info);
        if (groups.empty() || !schedule_.queue(groups)) {
            ++slides_refused_;
            return;
        }
        if (known == transport_ids_.end()) {
            if (transport_ids_.size() >= 1000) {
                transport_ids_.clear();
            }
            transport_ids_[{name, key}] = id;
            ++next_transport_id_;
            if (!config_.state_file.empty()) {
                std::ofstream out(path(config_.state_file), std::ios::trunc);
                out << next_transport_id_ << "\n";
            }
        }
        ++slides_;
        slide_queued_ = true;
        slide_ms_ = now;
        if (config_.slide_delete) {
            std::filesystem::remove(file, error);
            std::filesystem::path params = file;
            params += ".params";
            std::filesystem::remove(params, error);
            shown_.erase(name);
        }
    }

    // The most X-PAD sub-fields, up to those of the settings, whose PAD field fits in `room` bytes; 0 when not even one does.
    unsigned pad_subfields(std::size_t room) const {
        unsigned count = pad_settings_.subfields;
        while (count != 0 && pad::largest_pad_field(pad_settings_, count) > room) {
            --count;
        }
        return count;
    }

    // Five logical frames of silent DAB+ audio with the PAD of this moment.
    void make_super_frame() {
        if (pad_on_ && !config_.slides_dir.empty() && schedule_.pending_groups() == 0) {
            queue_slide();
        }
        const unsigned units = dabplus::access_units(params_);
        const std::size_t total = dabplus::au_payload_bytes(params_, config_.bitrate_kbps);
        std::vector<AccessUnit> aus;
        for (unsigned i = 0; i < units; ++i) {
            const std::size_t size = total / units + (i < total % units ? 1 : 0);
            Bytes au;
            // Only when the largest possible PAD field leaves room for the audio; otherwise nothing is taken from the schedule.
            const unsigned fit = pad_subfields(size < 9 ? 0 : size - 9);
            if (pad_on_ && fit != 0) {
                au = pad::data_stream_element(schedule_.next_pad_field(fit));
            } else if (pad_on_) {
                ++pad_skipped_;
            }
            const Bytes silence = aac::silent_access_unit(params_.stereo, size - au.size());
            au.insert(au.end(), silence.begin(), silence.end());
            aus.push_back({std::move(au)});
        }
        Bytes frame;
        if (dabplus::build_super_frame(params_, config_.bitrate_kbps, aus, frame).empty()) {
            split(frame);
        }
    }

    // Audio of the input through the AAC encoder of this service. A silent super frame goes first, so that there is always one
    // on its way while the next five frames of audio are gathered.
    void code_audio(std::int64_t now_ms, const std::vector<float>& fm_audio) {
#ifndef SYNWAVE_NO_AAC_ENCODER
        std::vector<float> audio;
        if (dab_source_) {
            dab_source_->read(now_ms, kFmFramesPerTick, audio);
        } else {
            audio = fm_audio;
        }
        audio.resize(kFmFramesPerTick * 2, 0.0F);
        dab_meter_.push(audio);
        if (frames_ == 0) {
            make_super_frame();
        }
        if (config_.dab_sample_rate == 32000) {
            audio = resampler_.process(audio);  // 48 to 32 kHz
        }
        for (std::size_t i = 0; i + 1 < audio.size(); i += 2) {
            if (config_.stereo) {
                gathered_.push_back(audio[i]);
                gathered_.push_back(audio[i + 1]);
            } else {
                gathered_.push_back((audio[i] + audio[i + 1]) / 2.0F);
            }
        }
        const std::size_t wanted = own_.samples() * (config_.stereo ? 2 : 1);
        if (gathered_.size() < wanted) {
            return;
        }
        if (pad_on_ && !config_.slides_dir.empty() && schedule_.pending_groups() == 0) {
            queue_slide();
        }
        const unsigned units = dabplus::access_units(params_);
        const std::size_t share = dabplus::au_payload_bytes(params_, config_.bitrate_kbps) / units;
        const unsigned fit = pad_subfields(share < 4 ? 0 : share / 2 - 2);  // PAD never takes more than half of an access unit
        std::vector<Bytes> before(units);
        for (unsigned i = 0; i < units; ++i) {
            if (pad_on_ && fit != 0) {
                before[i] = pad::data_stream_element(schedule_.next_pad_field(fit));
            } else if (pad_on_) {
                ++pad_skipped_;
            }
        }
        Bytes frame;
        if (own_.encode(gathered_.data(), std::move(before), frame).empty()) {
            split(frame);
        }
        gathered_.erase(gathered_.begin(), gathered_.begin() + static_cast<std::ptrdiff_t>(wanted));
#else
        static_cast<void>(now_ms);
        static_cast<void>(fm_audio);
#endif
    }

    // Audio of the input through the Layer II encoder: a frame for every 24 ms of audio (two logical frames every 48 ms at
    // 24 kHz), each with the PAD of this moment. The encoder is one frame behind its input.
    void code_layer_two(std::int64_t now_ms, const std::vector<float>& fm_audio) {
        std::vector<float> audio;
        if (dab_source_) {
            dab_source_->read(now_ms, kFmFramesPerTick, audio);
        } else {
            audio = fm_audio;
        }
        audio.resize(kFmFramesPerTick * 2, 0.0F);
        dab_meter_.push(audio);
        for (std::size_t i = 0; i + 1 < audio.size(); i += 2) {
            if (config_.stereo) {
                gathered_.push_back(audio[i]);
                gathered_.push_back(audio[i + 1]);
            } else {
                gathered_.push_back((audio[i] + audio[i + 1]) / 2.0F);
            }
        }
        const std::size_t wanted = mp2_.input_samples() * mp2_.channels();
        if (gathered_.size() < wanted) {
            return;
        }
        if (pad_on_ && !config_.slides_dir.empty() && schedule_.pending_groups() == 0) {
            queue_slide();
        }
        Bytes field;
        const unsigned fit = pad_subfields(mp2::frame_bytes(mp2_.header()) / 2);  // PAD never takes more than half of a frame
        if (pad_on_ && fit != 0) {
            field = schedule_.next_pad_field(fit);
        } else if (pad_on_) {
            ++pad_skipped_;
        }
        Bytes frame;
        if (mp2_.encode(gathered_.data(), field, frame).empty()) {
            split(frame);
        }
        gathered_.erase(gathered_.begin(), gathered_.begin() + static_cast<std::ptrdiff_t>(wanted));
    }

    void split(const Bytes& super_frame) {
        const std::size_t size = static_cast<std::size_t>(config_.bitrate_kbps) * 3U;
        for (std::size_t at = 0; at + size <= super_frame.size(); at += size) {
            const auto from = super_frame.begin() + static_cast<std::ptrdiff_t>(at);
            pending_.emplace_back(from, from + static_cast<std::ptrdiff_t>(size));
        }
    }

    // Reading blocks until the program has written; a program that ends is started again after two seconds.
    void read_external(std::int64_t now_ms) {
        if (!process_) {
            if (now_ms < restart_ms_) {
                return;
            }
            process_ = std::make_unique<external::Process>();
            if (!process_->start(external_settings_).empty()) {
                process_.reset();
                restart_ms_ = now_ms + 2000;
                return;
            }
        }
        std::vector<Bytes> frames;
        const bool alive = process_->read(frames);
        for (const Bytes& frame : frames) {
            split(frame);
        }
        if (!alive) {
            process_.reset();
            restart_ms_ = now_ms + 2000;
            ++external_restarts_;
        }
    }

    std::string open_fm(std::uint64_t limit) {
        if (config_.fm_output_file.empty()) {
            return std::string();
        }
        ProcessorStation station;
        ProcessorPreset preset;
        std::string text;
        if (!config_.processor_file.empty()) {
            if (!read_file(path(config_.processor_file), text)) {
                return "cannot read " + config_.processor_file;
            }
            const std::string problem = parse_station(text, station);
            if (!problem.empty()) {
                return config_.processor_file + ": " + problem;
            }
        }
        if (!config_.preset_file.empty()) {
            if (!read_file(path(config_.preset_file), text)) {
                return "cannot read " + config_.preset_file;
            }
            const std::string problem = parse_preset(text, preset);
            if (!problem.empty()) {
                return config_.preset_file + ": " + problem;
            }
        }
        fm_source_ = std::make_unique<input::Source>();
        const std::string input_problem = fm_source_->open(config_.fm_input, directory_, config_.dry_run);
        if (!input_problem.empty()) {
            return "fm_input: " + input_problem;
        }
        if (!fm_output_.open(path(config_.fm_output_file), limit)) {
            return "cannot write " + config_.fm_output_file;
        }
        processor_ = std::make_unique<FmProcessor>(station, preset);
        processor_preemphasis_us_ = station.preemphasis_us;
        return std::string();
    }

    // 24 ms of audio through the processor. Audio that is missing is silence.
    void process_fm(const std::vector<float>& samples) {
        const bool silent = std::all_of(samples.begin(), samples.end(), [](float v) { return v > -0.001F && v < 0.001F; });
        fm_silent_ = silent ? fm_silent_ + 1 : 0;
        std::vector<float> out;
        processor_->process(samples.data(), samples.size(), out);
        processor_metered_ = processor_->take_meters(processor_meters_) || processor_metered_;
        fm_peak_ = 0.0F;
        for (const float v : out) {
            fm_peak_ = std::max(fm_peak_, v < 0 ? -v : v);
        }
        fm_output_.write(out.data(), out.size() * sizeof(float));
    }

    Config config_;
    std::string directory_;
    dabplus::AudioParams params_;
#ifndef SYNWAVE_NO_AAC_ENCODER
    aac::SuperFrameEncoder own_;
    To32k resampler_;  // dab_sample_rate = 32000
#endif
    std::vector<float> gathered_;
    mp2::Encoder mp2_;
    std::deque<Bytes> pending_;  // logical frames of the super frames still to send
    RollingFile superframes_;
    std::vector<std::unique_ptr<contribution::TcpSender>> senders_;
    std::vector<std::unique_ptr<contribution::UdpSender>> datagrams_;
    bool stamp_started_ = false;
    std::int64_t stamp_base_ms_ = 0;
    LevelMeter dab_meter_;
    LevelMeter fm_meter_;

    pad::PadSettings pad_settings_;
    pad::PadSchedule schedule_;
    PendingSlide slide_pending_;
    std::future<std::vector<std::uint8_t>> fitting_;
    pad::MotEncoder mot_;
    std::filesystem::file_time_type pad_time_{};
    bool pad_loaded_ = false;
    bool pad_on_ = false;
    std::map<std::pair<std::string, std::pair<std::size_t, std::uint16_t>>, std::uint16_t> transport_ids_;
    std::uint16_t next_transport_id_ = 1;
    std::map<std::string, std::filesystem::file_time_type> shown_;  // pictures already queued, with their time of writing
    std::string last_slide_;
    bool slide_queued_ = false;
    std::int64_t slide_ms_ = 0;

    external::Settings external_settings_;
    std::unique_ptr<external::Process> process_;
    std::int64_t restart_ms_ = 0;

    std::unique_ptr<FmProcessor> processor_;
    ProcessorMeters processor_meters_;
    bool processor_metered_ = false;
    double processor_preemphasis_us_ = 0.0;
    std::unique_ptr<input::Source> fm_source_;
    RollingFile fm_output_;

    std::unique_ptr<input::Source> dab_source_;
    bool feeds_encoder_ = false;
    bool started_ = false;
    io::PipeProcess program_;  // the external encoder when audio is handed to it
    std::unique_ptr<external::SuperFrameStream> stream_;
    Bytes to_encoder_;
    Bytes frames_in_;

    pad::Message pad_message_;  // what pad_file says
    std::string label_text_;
    const char* label_source_ = "none";
    std::string stream_title_;
    std::int64_t stream_title_ms_ = 0;
    std::string item_;
    bool item_toggle_ = true;

    std::uint64_t frames_ = 0;
    std::uint64_t frames_sent_ = 0;
    std::size_t underruns_ = 0;
    std::size_t pad_skipped_ = 0;
    std::size_t pad_errors_ = 0;
    std::size_t slides_ = 0;
    std::size_t slides_refused_ = 0;
    std::size_t external_restarts_ = 0;
    std::size_t fm_starved_ = 0;
    std::size_t fm_silent_ = 0;
    float fm_peak_ = 0.0F;
};

}  // namespace synwave::encoder::service
