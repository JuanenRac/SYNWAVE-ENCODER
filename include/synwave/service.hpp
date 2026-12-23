// =============================================================================
// SYNWAVE - include/synwave/service.hpp
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "synwave/aac_stages.hpp"
#include "synwave/audio_input.hpp"
#include "synwave/contribution.hpp"
#include "synwave/dab_pad.hpp"
#include "synwave/external_encoder.hpp"
#include "synwave/fm_processor.hpp"
#include "synwave/mot.hpp"
#include "synwave/processor_settings.hpp"
#include "synwave/text_config.hpp"

namespace synwave::encoder::service {

// The encoder as a service. DAB+ path: every 24 ms one logical frame of a sub-channel, from super frames made here (silent
// audio, with the dynamic label, DL Plus and the slideshow in the PAD) or read from an external encoder, written to a file
// and sent to the multiplexer. FM path: PCM at 48 kHz through the audio processor into a file. The caller owns the clock
// and calls tick() every 24 ms (tools/synwave_encoderd.cpp). The own encoder codes silence only: there is no audio codec
// here. Nothing is emitted.

using Bytes = std::vector<std::uint8_t>;

constexpr std::int64_t kFrameMs = 24;
constexpr std::size_t kFmFramesPerTick = 1152;  // 24 ms at 48 kHz

enum class Source { Off, Silence, External };

struct Config {
    Source source = Source::Silence;
    unsigned bitrate_kbps = 64;
    bool stereo = true;
    unsigned subchannel_id = 1;
    std::string external_file;  // settings of the external encoder
    std::string pad_file;       // dynamic label and DL Plus (docs/examples/pad.conf); read again when it changes
    std::string slides_dir;     // JPEG and PNG pictures, sent in the order of their names
    std::string state_file;     // remembers the next MOT transport id
    std::string superframe_file;
    std::uint32_t file_max_mb = 100;
    std::optional<contribution::Endpoint> edi_connect;
    std::string fm_input_file;
    std::optional<contribution::Endpoint> fm_input_listen;
    AudioFormat fm_format{};
    std::string fm_output_file;
    std::string processor_file;  // station settings of the processor
    std::string preset_file;
    std::string status_file;
    std::uint32_t status_interval_ms = 1000;
    bool realtime = true;
    std::uint64_t max_frames = 0;
};

// Reads "key = value" lines. An empty string on success; otherwise `config` is left unchanged and the string names the line.
inline std::string parse_config(std::string_view source, Config& config) {
    Config c;
    c.fm_format.sample_rate_hz = 48000;
    c.fm_format.channels = 2;
    c.fm_format.format = SampleFormat::S16;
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
        if (key == "source") {
            ok = value == "off" || value == "silence" || value == "external";
            c.source = value == "off" ? Source::Off : value == "external" ? Source::External : Source::Silence;
        } else if (key == "bitrate_kbps") {
            ok = text::to_unsigned(value, 10, 192UL, whole) && dabplus::subchannel_index(static_cast<unsigned>(whole)) != 0;
            c.bitrate_kbps = static_cast<unsigned>(whole);
        } else if (key == "stereo") {
            ok = text::to_bool(value, c.stereo);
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
        } else if (key == "edi_connect") {
            ok = contribution::parse_endpoint(value, endpoint);
            c.edi_connect = endpoint;
        } else if (key == "fm_input") {
            if (value.rfind("file:", 0) == 0 && value.size() > 5) {
                c.fm_input_file = std::string(value.substr(5));
            } else {
                ok = value.rfind("tcp:", 0) == 0 && contribution::parse_endpoint(value.substr(4), endpoint);
                c.fm_input_listen = endpoint;
            }
        } else if (key == "fm_input_format") {
            ok = parse_sample_format(value, c.fm_format.format);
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
    const bool fm_input = !c.fm_input_file.empty() || c.fm_input_listen.has_value();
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
        params_.sbr = false;
        params_.stereo = config.stereo;
        if (!config.superframe_file.empty() && !superframes_.open(path(config.superframe_file), limit)) {
            return "cannot write " + config.superframe_file;
        }
        if (config.edi_connect && !sender_.open(*config.edi_connect)) {
            return "edi_connect cannot be used";
        }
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
        if (config.source == Source::Silence) {
            std::string problem = load_pad();
            if (!problem.empty()) {
                return problem;
            }
            load_transport_id();
            if (!config.slides_dir.empty() && !std::filesystem::is_directory(path(config.slides_dir))) {
                return "slides_dir is not a directory";
            }
        }
        return open_fm(limit);
    }

    // One logical frame of each path. `now_ms` is any steady clock in milliseconds.
    void tick(std::int64_t now_ms) {
        if (config_.source != Source::Off) {
            if (pending_.empty()) {
                if (config_.source == Source::Silence) {
                    make_super_frame();
                } else {
                    read_external(now_ms);
                }
            }
            if (!pending_.empty()) {
                const Bytes& frame = pending_.front();
                superframes_.write(frame.data(), frame.size());
                sender_.send(contribution::af_packet(frames_, config_.subchannel_id, frame), now_ms);
                pending_.pop_front();
                ++frames_sent_;
            } else {
                ++underruns_;
                sender_.flush(now_ms);
            }
        }
        if (processor_) {
            process_fm();
        }
        ++frames_;
    }

    std::uint64_t frames() const { return frames_; }

    std::string status() const {
        std::ostringstream out;
        out << "{\"service\":\"synwave-encoderd\",\"frames\":" << frames_ << ",\"dab\":{\"source\":\""
            << (config_.source == Source::Off ? "off" : config_.source == Source::Silence ? "silence" : "external")
            << "\",\"frames_sent\":" << frames_sent_ << ",\"underruns\":" << underruns_
            << ",\"pad_inserted\":" << (pad_on_ ? "true" : "false") << ",\"pad_skipped\":" << pad_skipped_
            << ",\"slides_sent\":" << slides_ << ",\"slides_refused\":" << slides_refused_ << ",\"pad_errors\":" << pad_errors_
            << ",\"connected\":" << (sender_.connected() ? "true" : "false") << ",\"packets_dropped\":" << sender_.dropped()
            << ",\"external_restarts\":" << external_restarts_ << "},\"fm\":{\"on\":" << (processor_ ? "true" : "false")
            << ",\"starved_frames\":" << fm_starved_ << ",\"silent_frames\":" << fm_silent_ << ",\"peak\":" << fm_peak_
            << "},\"output_errors\":" << superframes_.errors() + fm_output_.errors() << "}\n";
        return out.str();
    }

    bool write_status() const {
        if (config_.status_file.empty()) {
            return true;
        }
        const std::string target = path(config_.status_file);
        {
            std::ofstream out(target + ".tmp", std::ios::binary | std::ios::trunc);
            out << status();
            if (!out) {
                return false;
            }
        }
        std::error_code error;
        std::filesystem::rename(target + ".tmp", target, error);
        return !error;
    }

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

    // Reads pad_file when it is new or has changed. A damaged file keeps the label that was on.
    std::string load_pad() {
        if (config_.pad_file.empty()) {
            if (!config_.slides_dir.empty()) {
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
        std::string problem = pad::parse_pad(text, settings, message);
        if (!problem.empty()) {
            return config_.pad_file + ": " + problem;
        }
        if (!pad_loaded_ || settings.xpad != pad_settings_.xpad || settings.subfield_bytes != pad_settings_.subfield_bytes ||
            settings.charset != pad_settings_.charset || settings.dl_plus != pad_settings_.dl_plus) {
            pad_settings_ = settings;
            schedule_.configure(settings);
        }
        problem = schedule_.label().set_message(message);
        pad_loaded_ = true;
        pad_on_ = true;
        return problem;
    }

    void load_transport_id() {
        std::string text;
        unsigned long value = 0;
        if (!config_.state_file.empty() && read_file(path(config_.state_file), text) &&
            text::to_unsigned(text::trim(std::string_view(text).substr(0, text.find('\n'))), 10, 65535UL, value)) {
            next_transport_id_ = static_cast<std::uint16_t>(value);
        }
    }

    // Queues the next picture of the directory. The same picture keeps its transport id; a new or changed one gets a new id,
    // also after a restart (state_file).
    void queue_slide() {
        std::vector<std::filesystem::path> files;
        std::error_code error;
        for (std::filesystem::directory_iterator it(path(config_.slides_dir), error), end; !error && it != end; it.increment(error)) {
            const std::string extension = it->path().extension().string();
            if (extension == ".jpg" || extension == ".jpeg" || extension == ".png") {
                files.push_back(it->path());
            }
        }
        if (files.empty()) {
            return;
        }
        std::sort(files.begin(), files.end());
        const std::filesystem::path& file = files[next_slide_++ % files.size()];
        std::string data;
        const std::uintmax_t size = std::filesystem::file_size(file, error);
        if (error || size > pad::kSlideMaxBytes || !read_file(file.string(), data)) {
            ++slides_refused_;
            return;
        }
        const std::vector<std::uint8_t> image(data.begin(), data.end());
        const std::string name = file.filename().string();
        const auto key = std::make_pair(name, std::make_pair(image.size(), dabplus::au_crc(image.data(), image.size())));
        auto known = transport_ids_.find(key);
        const std::uint16_t id = known != transport_ids_.end() ? known->second : next_transport_id_;
        const std::vector<pad::PadGroup> groups = mot_.encode(image, name, id);
        if (groups.empty() || !schedule_.queue(groups)) {
            ++slides_refused_;
            return;
        }
        if (known == transport_ids_.end()) {
            if (transport_ids_.size() >= 1000) {
                transport_ids_.clear();
            }
            transport_ids_[key] = id;
            ++next_transport_id_;
            if (!config_.state_file.empty()) {
                std::ofstream out(path(config_.state_file), std::ios::trunc);
                out << next_transport_id_ << "\n";
            }
        }
        ++slides_;
    }

    // Five logical frames of silent DAB+ audio with the PAD of this moment.
    void make_super_frame() {
        if (!config_.pad_file.empty() && !load_pad().empty()) {
            ++pad_errors_;
        }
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
            const std::size_t largest = pad_settings_.xpad == pad::XPad::Short ? 6 : pad_settings_.subfield_bytes + 4;
            if (pad_on_ && largest + 2 + 7 <= size) {
                au = pad::data_stream_element(schedule_.next_pad_field());
            } else if (pad_on_) {
                ++pad_skipped_;
            }
            const Bytes silence = aac::silent_access_unit(config_.stereo, size - au.size());
            au.insert(au.end(), silence.begin(), silence.end());
            aus.push_back({std::move(au)});
        }
        Bytes frame;
        if (dabplus::build_super_frame(params_, config_.bitrate_kbps, aus, frame).empty()) {
            split(frame);
        }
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
        if (!config_.fm_input_file.empty()) {
            std::string data;
            if (!read_file(path(config_.fm_input_file), data) || data.size() < frame_bytes(config_.fm_format)) {
                return "cannot read " + config_.fm_input_file;
            }
            fm_file_.assign(data.begin(), data.end());
            fm_file_.erase(fm_file_.end() - static_cast<std::ptrdiff_t>(fm_file_.size() % frame_bytes(config_.fm_format)), fm_file_.end());
        } else {
            listener_ = std::make_unique<contribution::TcpListener>();
            if (!listener_->open(*config_.fm_input_listen)) {
                return "cannot listen for the FM input";
            }
        }
        if (!fm_output_.open(path(config_.fm_output_file), limit)) {
            return "cannot write " + config_.fm_output_file;
        }
        processor_ = std::make_unique<FmProcessor>(station, preset);
        return std::string();
    }

    // 24 ms of audio through the processor. Audio that is missing is silence.
    void process_fm() {
        const std::size_t need = kFmFramesPerTick * frame_bytes(config_.fm_format);
        Bytes data;
        if (!fm_file_.empty()) {
            while (data.size() < need) {
                const std::size_t take = std::min(need - data.size(), fm_file_.size() - fm_at_);
                const auto from = fm_file_.begin() + static_cast<std::ptrdiff_t>(fm_at_);
                data.insert(data.end(), from, from + static_cast<std::ptrdiff_t>(take));
                fm_at_ = (fm_at_ + take) % fm_file_.size();
            }
        } else {
            listener_->poll(fm_buffer_, need * 20);  // at most half a second waits; the rest stays in the socket
            if (fm_buffer_.size() >= need) {
                data.assign(fm_buffer_.begin(), fm_buffer_.begin() + static_cast<std::ptrdiff_t>(need));
                fm_buffer_.erase(fm_buffer_.begin(), fm_buffer_.begin() + static_cast<std::ptrdiff_t>(need));
            } else {
                data.assign(need, 0);
                ++fm_starved_;
            }
        }
        std::vector<float> samples;
        if (!decode_audio(config_.fm_format, data.data(), data.size(), samples)) {
            samples.assign(kFmFramesPerTick * 2, 0.0F);
        }
        const bool silent = std::all_of(samples.begin(), samples.end(), [](float v) { return v > -0.001F && v < 0.001F; });
        fm_silent_ = silent ? fm_silent_ + 1 : 0;
        std::vector<float> out;
        processor_->process(samples.data(), samples.size(), out);
        fm_peak_ = 0.0F;
        for (const float v : out) {
            fm_peak_ = std::max(fm_peak_, v < 0 ? -v : v);
        }
        fm_output_.write(out.data(), out.size() * sizeof(float));
    }

    Config config_;
    std::string directory_;
    dabplus::AudioParams params_;
    std::deque<Bytes> pending_;  // logical frames of the super frames still to send
    RollingFile superframes_;
    contribution::TcpSender sender_;

    pad::PadSettings pad_settings_;
    pad::PadSchedule schedule_;
    pad::MotEncoder mot_;
    std::filesystem::file_time_type pad_time_{};
    bool pad_loaded_ = false;
    bool pad_on_ = false;
    std::map<std::pair<std::string, std::pair<std::size_t, std::uint16_t>>, std::uint16_t> transport_ids_;
    std::uint16_t next_transport_id_ = 1;
    std::size_t next_slide_ = 0;

    external::Settings external_settings_;
    std::unique_ptr<external::Process> process_;
    std::int64_t restart_ms_ = 0;

    std::unique_ptr<FmProcessor> processor_;
    std::unique_ptr<contribution::TcpListener> listener_;
    RollingFile fm_output_;
    Bytes fm_file_;
    Bytes fm_buffer_;
    std::size_t fm_at_ = 0;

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
