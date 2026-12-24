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

#ifndef SYNWAVE_NO_AAC_ENCODER
#include "synwave/aac_encoder.hpp"
#endif
#include "synwave/aac_stages.hpp"
#include "synwave/audio_input.hpp"
#include "synwave/contribution.hpp"
#include "synwave/dab_pad.hpp"
#include "synwave/external_encoder.hpp"
#include "synwave/fm_processor.hpp"
#include "synwave/mot.hpp"
#include "synwave/now_playing.hpp"
#include "synwave/pipe_process.hpp"
#include "synwave/processor_settings.hpp"
#include "synwave/stream_input.hpp"
#include "synwave/text_config.hpp"

namespace synwave::encoder::service {

// The encoder as a service. DAB+ path: every 24 ms one logical frame of a sub-channel, from super frames made here (silent
// audio or audio coded with the AAC LC encoder of its own, with the dynamic label, DL Plus and the slideshow in the PAD) or read
// from an external encoder, written to a file
// and sent to the multiplexer. FM path: PCM at 48 kHz through the audio processor into a file. Both take their audio from the
// inputs of stream_input.hpp; on the DAB+ path it is handed to the external encoder. The label of the PAD comes from the title
// of a stream, a text file or pad_file. The caller owns the clock and calls tick() every 24 ms (tools/synwave_encoderd.cpp).
// The own encoder (source = aac) is AAC LC without SBR; it can be left out of a build (SYNWAVE_NO_AAC_ENCODER). Nothing is
// emitted.

using Bytes = std::vector<std::uint8_t>;

constexpr std::int64_t kFrameMs = 24;
constexpr std::size_t kFmFramesPerTick = 1152;  // 24 ms at 48 kHz

enum class Source { Off, Silence, External, Aac };

struct Config {
    Source source = Source::Silence;
    unsigned bitrate_kbps = 64;
    bool stereo = true;
    bool sbr = false;  // source = aac: HE-AAC, off unless asked for
    unsigned subchannel_id = 1;
    std::string external_file;  // settings of the external encoder
    std::string pad_file;       // dynamic label and DL Plus (docs/examples/pad.conf); read again when it changes
    std::string slides_dir;     // JPEG and PNG pictures, sent in the order of their names
    std::string state_file;     // remembers the next MOT transport id
    std::string superframe_file;
    std::uint32_t file_max_mb = 100;
    std::optional<contribution::Endpoint> edi_connect;
    input::Settings fm_input;
    input::Settings dab_input;   // audio handed to the external encoder on its standard input
    bool dab_input_is_fm = false;  // dab_input = fm: the same audio as the FM path
    std::string dls_file;        // the title of what is playing, first line; read again when it changes
    std::string label_out_file;  // the label that is on, for another program (an external encoder, RDS)
    bool dry_run = false;        // --check: read files, open nothing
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
        if (key == "source") {
            ok = value == "off" || value == "silence" || value == "external" || value == "aac";
            c.source = value == "off" ? Source::Off : value == "external" ? Source::External
                       : value == "aac" ? Source::Aac : Source::Silence;
        } else if (key == "bitrate_kbps") {
            ok = text::to_unsigned(value, 10, 192UL, whole) && dabplus::subchannel_index(static_cast<unsigned>(whole)) != 0;
            c.bitrate_kbps = static_cast<unsigned>(whole);
        } else if (key == "stereo") {
            ok = text::to_bool(value, c.stereo);
        } else if (key == "sbr") {
            ok = text::to_bool(value, c.sbr);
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
        } else if (in != nullptr && option.empty()) {
            if (key == "dab_input" && value == "fm") {
                c.dab_input_is_fm = true;
            } else {
                ok = input::parse_spec(value, in->spec);
            }
        } else if (in != nullptr && option == "_format") {
            ok = parse_sample_format(value, in->format.format);
        } else if (in != nullptr && option == "_channels") {
            ok = text::to_unsigned(value, 10, 2UL, whole) && whole >= 1;
            in->format.channels = static_cast<unsigned>(whole);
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
    const bool fm_input = c.fm_input.spec.kind != input::Kind::None;
    const bool dab_input = c.dab_input.spec.kind != input::Kind::None || c.dab_input_is_fm;
#ifdef SYNWAVE_NO_AAC_ENCODER
    if (c.source == Source::Aac) {
        return "source = aac: this build has no AAC encoder";
    }
#endif
    if (dab_input && c.source != Source::External && c.source != Source::Aac) {
        return "dab_input needs source = external or source = aac";
    }
    if (c.sbr && c.source != Source::Aac) {
        return "sbr needs source = aac";
    }
    if (c.source == Source::Aac && !dab_input) {
        return "source = aac needs dab_input";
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
        params_.sbr = config.sbr;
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
        feeds_encoder_ = config.source == Source::External &&
                         (config.dab_input.spec.kind != input::Kind::None || config.dab_input_is_fm);
        if (config.dab_input.spec.kind != input::Kind::None) {
            dab_source_ = std::make_unique<input::Source>();
            const std::string problem = dab_source_->open(config.dab_input, directory_, config.dry_run);
            if (!problem.empty()) {
                return "dab_input: " + problem;
            }
        }
#ifndef SYNWAVE_NO_AAC_ENCODER
        if (config.source == Source::Aac) {
            const std::string problem = own_.configure(48000, config.stereo, config.bitrate_kbps, config.sbr);
            if (!problem.empty()) {
                return "source = aac: " + problem;
            }
        }
#endif
        const std::string label_problem = load_pad();
        if (!label_problem.empty()) {
            return label_problem;
        }
        if (config.source == Source::Silence || config.source == Source::Aac) {
            load_transport_id();
            if (!config.slides_dir.empty() && !std::filesystem::is_directory(path(config.slides_dir))) {
                return "slides_dir is not a directory";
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
        if (frames_ % 5 == 0) {
            update_label(now_ms);
        }
        if (config_.source != Source::Off) {
            if (config_.source == Source::Aac) {
                code_audio(now_ms, fm_audio);
            } else if (feeds_encoder_) {
                feed_encoder(now_ms, fm_audio);
            } else if (pending_.empty()) {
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
            process_fm(fm_audio);
        }
        ++frames_;
    }

    std::uint64_t frames() const { return frames_; }

    std::string status() const {
        std::ostringstream out;
        out << "{\"service\":\"synwave-encoderd\",\"frames\":" << frames_ << ",\"dab\":{\"source\":\""
            << (config_.source == Source::Off ? "off" : config_.source == Source::Silence ? "silence"
                : config_.source == Source::Aac ? "aac" : "external")
            << "\",\"frames_sent\":" << frames_sent_ << ",\"underruns\":" << underruns_
            << ",\"pad_inserted\":" << (pad_on_ ? "true" : "false") << ",\"pad_skipped\":" << pad_skipped_
            << ",\"slides_sent\":" << slides_ << ",\"slides_refused\":" << slides_refused_ << ",\"pad_errors\":" << pad_errors_
            << ",\"connected\":" << (sender_.connected() ? "true" : "false") << ",\"packets_dropped\":" << sender_.dropped()
            << ",\"external_restarts\":" << external_restarts_ << ",\"input\":" << input_status(dab_source_.get())
            << "},\"label\":\"" << label_source_ << "\",\"fm\":{\"on\":" << (processor_ ? "true" : "false")
            << ",\"starved_frames\":" << fm_starved_ << ",\"silent_frames\":" << fm_silent_ << ",\"peak\":" << fm_peak_ << ",\"input\":" << input_status(fm_source_.get())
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

    static std::string input_status(const input::Source* source) {
        if (source == nullptr) {
            return "null";
        }
        std::ostringstream out;
        out << "{\"kind\":\"" << source->kind_name() << "\",\"starved_frames\":" << source->starved()
            << ",\"lost_packets\":" << source->lost_packets() << ",\"dropped_bytes\":" << source->dropped_bytes()
            << ",\"restarts\":" << source->restarts() << "}";
        return out.str();
    }

    // Reads pad_file when it is new or has changed. A damaged file keeps the settings and the label that were on.
    std::string load_pad() {
        const bool titles = !config_.dls_file.empty() || config_.fm_input.spec.kind == input::Kind::Http ||
                            config_.dab_input.spec.kind == input::Kind::Http;
        if (config_.pad_file.empty()) {
            if (!pad_on_ && (titles || !config_.slides_dir.empty())) {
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
            settings.charset != pad_settings_.charset || settings.dl_plus != pad_settings_.dl_plus) {
            pad_settings_ = settings;
            schedule_.configure(settings);
        }
        pad_message_ = message;
        pad_loaded_ = true;
        pad_on_ = true;
        return std::string();
    }

    // The first line of dls_file, cleaned; empty when there is no file or it says nothing.
    std::string file_title() const {
        if (config_.dls_file.empty()) {
            return std::string();
        }
        std::ifstream in(path(config_.dls_file), std::ios::binary);
        std::string line(512, '\0');
        in.read(line.data(), static_cast<std::streamsize>(line.size()));
        line.resize(static_cast<std::size_t>(in.gcount()));
        return pad::clean_title(line.substr(0, line.find('\n')));
    }

    // The label of this moment: the title of a stream, else dls_file, else the text of pad_file. A stream title stays for ten
    // seconds after the connection is lost.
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
        if (title.empty()) {
            title = file_title();
            source = "file";
        }
        pad::Message message;
        if (!title.empty()) {
            if (title != item_) {
                item_ = title;
                item_toggle_ = !item_toggle_;
            }
            message = pad::title_message(title, pad_settings_.dl_plus, item_toggle_);
        } else if (pad_loaded_) {
            message = pad_message_;
            source = "pad";
        } else {
            source = "none";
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
        if (frames_ == 0) {
            make_super_frame();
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
        const std::size_t largest = pad_settings_.xpad == pad::XPad::Short ? 6 : pad_settings_.subfield_bytes + 4;
        std::vector<Bytes> before(units);
        for (unsigned i = 0; i < units; ++i) {
            // PAD never takes more than half of the bytes of an access unit.
            if (pad_on_ && 2 * (largest + 2) <= share) {
                before[i] = pad::data_stream_element(schedule_.next_pad_field());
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
        return std::string();
    }

    // 24 ms of audio through the processor. Audio that is missing is silence.
    void process_fm(const std::vector<float>& samples) {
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
#ifndef SYNWAVE_NO_AAC_ENCODER
    aac::SuperFrameEncoder own_;
    std::vector<float> gathered_;
#endif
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
