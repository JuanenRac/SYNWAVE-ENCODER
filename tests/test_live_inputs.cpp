// =============================================================================
// SYNWAVE - tests/test_live_inputs.cpp
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
// Live inputs, drift compensation, levels, the EDI outputs and the label and picture handling of the service. Simulated
// sources and clocks, temporary files and the loopback address only.
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <thread>
#include <vector>

#include "synwave/service.hpp"

#include "check.hpp"

using namespace synwave::encoder;
using service::Bytes;

namespace {

void save(const std::filesystem::path& file, const std::string& text) {
    std::ofstream out(file, std::ios::binary);
    out << text;
}

std::string load(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

// A source whose clock is `ppm` away from that of the service, for five minutes: the buffer must learn the difference and
// stay near its target without ever running dry or over.
int test_drift(double ppm) {
    input::LiveBuffer buffer(100);
    std::vector<float> block(2 * 1300, 0.25F);
    std::vector<float> out;
    double due = 0.0;
    std::size_t silent = 0;
    for (int tick = 0; tick < 12500; ++tick) {
        due += 1152.0 * (1.0 + ppm * 1e-6);
        const auto frames = static_cast<std::size_t>(due);
        due -= static_cast<double>(frames);
        buffer.push(block.data(), frames);
        silent += buffer.read(1152, out) ? 0U : 1U;
        CHECK(out.size() == 2304);
    }
    CHECK(silent <= 6);  // the filling at the start
    CHECK(buffer.underruns() == 0 && buffer.overruns() == 0 && buffer.overflow_frames() == 0 && !buffer.drift_alarm());
    CHECK(buffer.ppm() > ppm - 60.0 && buffer.ppm() < ppm + 60.0);
    CHECK(buffer.level_ms() > 75.0 && buffer.level_ms() < 125.0);
    CHECK(out[0] > 0.249F && out[0] < 0.251F);
    // The source stops: silence, one underrun, and it fills again before audio comes back.
    for (int tick = 0; tick < 10; ++tick) {
        buffer.read(1152, out);
    }
    CHECK(buffer.underruns() == 1 && out[0] == 0.0F);
    buffer.push(block.data(), 1152);
    CHECK(!buffer.read(1152, out));
    return 0;
}

int test_sdp() {
    input::SdpStream s;
    const std::string description =
        "v=0\r\no=- 1 1 IN IP4 192.168.1.5\r\ns=Studio\r\nc=IN IP4 239.69.1.2/32\r\nt=0 0\r\nm=audio 5004 RTP/AVP 97\r\n"
        "a=rtpmap:97 L24/48000/8\r\na=ptime:1\r\na=ts-refclk:ptp=IEEE1588-2008:00-00-00-00-00-00-00-00:0\r\nm=video 6000 RTP/AVP 96\r\n"
        "c=IN IP4 239.1.1.1/32\r\n";
    CHECK(input::parse_sdp(description, s).empty());
    CHECK(s.address == "239.69.1.2" && s.port == 5004 && s.payload_type == 97 && s.bits == 24 && s.channels == 8);
    CHECK(input::parse_sdp("m=audio 5004 RTP/AVP 98\nc=IN IP4 127.0.0.1\na=rtpmap:98 L16/48000\n", s).empty() && s.channels == 1);
    for (const char* bad : {"", "m=audio 5004 RTP/AVP 97\na=rtpmap:97 L24/48000/2\n",
                            "c=IN IP4 239.0.0.1\nm=audio 5004 RTP/AVP 97\na=rtpmap:97 L24/44100/2\n",
                            "c=IN IP4 239.0.0.1\nm=audio 5004 RTP/AVP 97\na=rtpmap:97 opus/48000/2\n",
                            "c=IN IP6 ff02::1\nm=audio 5004 RTP/AVP 97\n"}) {
        CHECK(!input::parse_sdp(bad, s).empty());
    }
    return 0;
}

// An AES67 stream of four channels, L24, 1 ms packets, over the loopback address: the second pair is taken.
int test_aes67(const std::filesystem::path& dir) {
    save(dir / "studio.sdp", "c=IN IP4 127.0.0.1\nm=audio 39493 RTP/AVP 97\na=rtpmap:97 L24/48000/4\n");
    input::Settings settings;
    CHECK(input::parse_spec("sdp:studio.sdp", settings.spec) && settings.spec.kind == input::Kind::Sdp);
    settings.pair = 3;
    settings.buffer_ms = 20;
    input::Source source;
    CHECK(source.open(settings, dir.string(), false).empty());
    CHECK(source.live() != nullptr && std::string(source.kind_name()) == "aes67");
    input::Settings wrong = settings;
    wrong.pair = 4;
    input::Source refused;
    CHECK(!refused.open(wrong, dir.string(), true).empty());
    const contribution::Handle sender = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    sockaddr_in to{};
    CHECK(sender != contribution::kNone && contribution::to_address({"127.0.0.1", 39493}, to));
    const auto packet = [](std::uint16_t n, std::uint8_t type) {
        Bytes p = {0x80, type, static_cast<std::uint8_t>(n >> 8), static_cast<std::uint8_t>(n), 0, 0, 0, 0, 1, 2, 3, 4};
        for (int i = 0; i < 48; ++i) {
            for (const std::uint8_t level : {std::uint8_t{0x70}, std::uint8_t{0x70}, std::uint8_t{0x20}, std::uint8_t{0xE0}}) {
                p.insert(p.end(), {level, 0x00, 0x00});  // channels 3 and 4: a quarter and minus a quarter
            }
        }
        return p;
    };
    std::vector<float> stereo;
    std::uint16_t n = 0;
    bool got = false;
    for (int i = 0; i < 100 && !got; ++i) {
        for (int k = 0; k < 24; ++k, ++n) {
            const Bytes p = packet(n, 97);
            const Bytes other = packet(n, 96);  // another payload type is not ours
            for (const Bytes* b : {&p, &other}) {
                sendto(sender, reinterpret_cast<const char*>(b->data()), static_cast<int>(b->size()), 0,
                       reinterpret_cast<const sockaddr*>(&to), sizeof(to));
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
        got = source.read(i * 24, 1152, stereo);
    }
    contribution::Handle closing = sender;
    contribution::detail::shut(closing);
    CHECK(got && stereo.size() == 2304);
    CHECK(stereo[2000] > 0.249F && stereo[2000] < 0.251F && stereo[2001] < -0.249F && stereo[2001] > -0.251F);
    CHECK(source.lost_packets() == 0);
    return 0;
}

int test_levels_and_silence(const std::filesystem::path& dir) {
    LevelMeter meter;
    meter.configure(-60, 2);
    const std::vector<float> loud(2304, 0.5F);
    const std::vector<float> quiet(2304, 0.0001F);
    for (int i = 0; i < 42; ++i) {
        meter.push(loud);
    }
    CHECK(meter.peak_db(0) > -6.1 && meter.peak_db(0) < -5.9 && meter.rms_db(1) > -6.1 && !meter.silent());
    for (int i = 0; i < 84; ++i) {
        meter.push(quiet);
    }
    CHECK(meter.silent() && meter.silent_seconds() == 2 && meter.peak_db(0) < -79.0);
    meter.push(loud);
    CHECK(!meter.silent());
    CHECK(!meter.clipping(0) && meter.clip_samples() == 0);

    // VU meter: channels apart, the peak is held for 2 s after the window of 312 ms has moved on, full scale is flagged.
    LevelMeter vu;
    vu.configure(-60, 0);
    CHECK(vu.peak_db(0) == LevelMeter::kFloorDb && vu.rms_db(1) == LevelMeter::kFloorDb);
    std::vector<float> one_side(2304, 0.0F);
    for (std::size_t i = 0; i < one_side.size(); i += 2) {
        one_side[i] = 1.0F;
    }
    vu.push(one_side);
    CHECK(vu.clipping(0) && !vu.clipping(1) && vu.clip_samples() == 1152);
    const std::vector<float> nothing(2304, 0.0F);
    for (int i = 0; i < 20; ++i) {
        vu.push(nothing);
    }
    CHECK(vu.peak_db(0) == LevelMeter::kFloorDb && vu.hold_db(0) > -0.1 && vu.clipping(0));
    CHECK(vu.json().find("\"clip\":[true,false]") != std::string::npos);
    CHECK(vu.bar("FM").find("CLIP") != std::string::npos);
    for (int i = 0; i < 70; ++i) {
        vu.push(nothing);
    }
    CHECK(vu.hold_db(0) == LevelMeter::kFloorDb && !vu.clipping(0) && !vu.silent());
    LevelMeter lowered;
    lowered.configure(-60, 0, -6);
    lowered.push(std::vector<float>(2304, 0.501F));
    CHECK(lowered.clipping(1));  // 0.501 is full scale at the input when the gain is -6 dB

    save(dir / "quiet.raw", std::string(4800 * 4, '\0'));
    service::Config c;
    CHECK(service::parse_config("fm_input = file:quiet.raw\nfm_input_gain_db = -3\nfm_output_file = q.f32\nsilence_after_s = 1\n"
                                "silence_threshold_db = -50\nsilence_exit = on\n",
                                c)
              .empty());
    CHECK(c.fm_input.gain_db == -3 && c.silence_threshold_db == -50);
    service::Service s;
    CHECK(s.open(c, dir.string()).empty());
    for (int i = 0; i < 43; ++i) {
        s.tick(i * 24);
    }
    CHECK(s.silent_exit_due() && s.status().find("\"silent\":true") != std::string::npos);
    CHECK(s.levels().find("\"dab\":null,\"fm\":{\"peak_dbfs\":[-120.0,-120.0]") != std::string::npos);
    CHECK(s.meter_lines().size() == 1 && s.meter_lines()[0].find("SILENT") != std::string::npos);
    c.levels_file = "levels.json";
    service::Service again;
    CHECK(again.open(c, dir.string()).empty() && again.write_levels() && std::filesystem::exists(dir / "levels.json"));
    for (const char* bad : {"fm_input_gain_db = 40", "fm_input_drift = yes", "fm_input_buffer_ms = 5", "fm_input_pair = 0",
                            "fm_input_interface = name", "silence_threshold_db = 0", "fm_input = alsa:a;b", "fm_input = alsa:-x",
                            "edi_fec = 1", "edi_udp = name:1", "edi_protocol = zmq", "label_seconds = 1"}) {
        CHECK(!service::parse_config(std::string(bad) + "\n", c).empty());
    }
    CHECK(service::parse_config("fm_input = alsa:plughw:CARD=Device,DEV=0\nfm_output_file = x\n", c).empty());
    return 0;
}

#ifndef _WIN32
// The sound card input runs arecord. A stand-in of that name records what it was asked for and writes a constant level.
int test_alsa(const std::filesystem::path& dir) {
    save(dir / "arecord", "#!/bin/sh\necho \"$@\" > asked.txt\nwhile true; do head -c 4096 /dev/zero | tr '\\0' ' '; sleep 0.02; done\n");
    std::filesystem::permissions(dir / "arecord", std::filesystem::perms::owner_all);
    const std::string before = std::getenv("PATH");
    setenv("PATH", (dir.string() + ":" + before).c_str(), 1);
    input::Settings settings;
    CHECK(input::parse_spec("alsa:hw:1,0", settings.spec));
    input::Source source;
    CHECK(source.open(settings, dir.string(), false).empty());
    setenv("PATH", before.c_str(), 1);
    std::vector<float> stereo;
    bool got = false;
    for (int i = 0; i < 300 && !got; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        got = source.read(i * 24, 1152, stereo);
    }
    CHECK(got && stereo[100] > 0.25F && stereo[100] < 0.252F);  // 0x2020
    CHECK(load(dir / "asked.txt") == "-q -D hw:1,0 -t raw -f S16_LE -r 48000 -c 2 --period-time=10000 --buffer-time=500000\n");
    return 0;
}
#endif

int test_edi(const std::filesystem::path& dir) {
    const Bytes data(192, 0x5A);
    contribution::AfOptions options;
    options.dsti = true;
    options.time = contribution::timestamp_of(946684800000LL + 10500, 37);
    CHECK(options.time->utco == 5 && options.time->seconds == 15 && options.time->tsta == 8192000);
    const Bytes packet = contribution::af_packet(251, 9, data, options);
    const std::string text(packet.begin(), packet.end());
    CHECK(text.find("DSTI") != std::string::npos && text.find(std::string("ss\0\1", 4)) != std::string::npos);
    const std::size_t at = text.find("dsti");
    CHECK(at != std::string::npos && packet[at + 7] == 80);  // 10 bytes: flags and time stamp
    CHECK(packet[at + 8] == 0x41 && packet[at + 9] == 1 && packet[at + 10] == 5 && packet[at + 14] == 15);
    const Bytes deti = contribution::af_packet(0, 9, data, {false, options.time});
    const std::string other(deti.begin(), deti.end());
    CHECK(deti[other.find("deti") + 8] == 0x80 && other.find("est\1") != std::string::npos);

    // Over UDP, cut into PFT fragments with Reed-Solomon.
    const contribution::Handle receiver = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    sockaddr_in local{};
    CHECK(contribution::detail::tcp_socket_ready() && receiver != contribution::kNone);
    CHECK(contribution::to_address({"127.0.0.1", 39494}, local) &&
          bind(receiver, reinterpret_cast<const sockaddr*>(&local), sizeof(local)) == 0);
    contribution::detail::non_blocking(receiver);
    service::Config c;
    CHECK(service::parse_config("edi_udp = 127.0.0.1:39494\nedi_pft = on\nedi_fec = 2\nedi_mtu = 200\nedi_timestamp_ms = 1000\n", c)
              .empty());
    service::Service s;
    CHECK(s.open(c, dir.string()).empty());
    for (int i = 0; i < 5; ++i) {
        s.tick(i * 24);
    }
    std::size_t fragments = 0;
    char buffer[2048];
    for (int i = 0; i < 100; ++i) {
        const auto got = recv(receiver, buffer, sizeof buffer, 0);
        if (got > 0) {
            CHECK(got <= 200 && buffer[0] == 'P' && buffer[1] == 'F' && (static_cast<std::uint8_t>(buffer[10]) & 0x80) != 0);
            ++fragments;
        } else {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    }
    contribution::Handle closing = receiver;
    contribution::detail::shut(closing);
    CHECK(fragments >= 10 && fragments % 5 == 0);
    CHECK(s.status().find("\"packets_dropped\":0") != std::string::npos);
    return 0;
}

int test_labels_and_slides(const std::filesystem::path& dir) {
    const auto picture = [](char fill) { return std::string("\xFF\xD8\xFF\xE0", 4) + std::string(100, fill) + "\xFF\xD9"; };
    std::filesystem::create_directories(dir / "carousel");
    save(dir / "carousel" / "b.jpg", picture('b'));
    save(dir / "carousel" / "b.jpg.params", "category = 1\nslide = 1\ncategory_title = News\n");
    save(dir / "carousel" / "half.jpg", std::string("\xFF\xD8\xFF\xE0", 4) + "still being written");
    save(dir / "title.txt", "artist = The Band\ntitle = The Song\n");
    save(dir / "labels.txt", "# station messages\nListen to us\nCall us\n");
    service::Config c;
    CHECK(service::parse_config("dls_file = title.txt\nlabels_file = labels.txt\nlabel_seconds = 5\nslides_dir = carousel\n"
                                "slide_delete = on\nlabel_out_file = label.txt\n",
                                c)
              .empty());
    service::Service s;
    CHECK(s.open(c, dir.string()).empty());
    s.tick(0);
    CHECK(load(dir / "label.txt") == "The Band - The Song\n");
    std::int64_t at = 0;
    const auto run_to = [&](std::int64_t end) {
        for (; at <= end; at += 24) {
            s.tick(at);
        }
    };
    at = 24;
    run_to(7000);
    CHECK(load(dir / "label.txt") == "Listen to us\n" && s.status().find("\"label\":\"labels\"") != std::string::npos);
    run_to(12000);
    CHECK(load(dir / "label.txt") == "Call us\n");
    run_to(17000);
    CHECK(load(dir / "label.txt") == "The Band - The Song\n");
    // The finished picture went and was removed with its parameters; the unfinished one waits.
    CHECK(!std::filesystem::exists(dir / "carousel" / "b.jpg") && !std::filesystem::exists(dir / "carousel" / "b.jpg.params"));
    CHECK(std::filesystem::exists(dir / "carousel" / "half.jpg"));
    CHECK(s.status().find("\"slides_sent\":1,\"slides_refused\":0") != std::string::npos);
    save(dir / "carousel" / "half.jpg", picture('h'));
    save(dir / "title.txt", "clear = on\n");
    run_to(19000);
    CHECK(s.status().find("\"slides_sent\":2") != std::string::npos && s.status().find("\"label\":\"none\"") != std::string::npos);
    return 0;
}

// Test signals made by the encoder, and a backup source that takes over from a silent one and gives it back.
int test_signals() {
    input::TestSignal signal;
    CHECK(signal.parse("tone") && signal.parse("tone:440") && signal.parse("sweep") && signal.parse("noise") && signal.parse("channels"));
    CHECK(!signal.parse("tone:5") && !signal.parse("tone:x") && !signal.parse("square"));
    input::Spec spec;
    CHECK(input::parse_spec("test:tone:997", spec) && spec.kind == input::Kind::Test);
    CHECK(!input::parse_spec("test:buzz", spec) && !input::parse_spec("test:", spec));
    std::vector<float> out;
    CHECK(signal.parse("tone:1000"));
    signal.read(48000, out);
    float peak = 0.0F;
    double sum = 0.0;
    for (std::size_t i = 0; i < out.size(); i += 2) {
        CHECK(out[i] == out[i + 1]);
        peak = std::max(peak, std::fabs(out[i]));
        sum += static_cast<double>(out[i]) * out[i];
    }
    CHECK(peak > 0.1255F && peak < 0.1260F);
    CHECK(std::fabs(std::sqrt(sum / 48000.0) - 0.12589 / std::sqrt(2.0)) < 0.0005);
    CHECK(signal.parse("channels"));
    input::TestSignal pair;
    CHECK(pair.parse("channels"));
    pair.read(96000, out);
    CHECK(out[2 * 100] != 0.0F && out[2 * 100 + 1] == 0.0F);
    CHECK(out[2 * 48100] == 0.0F && out[2 * 48100 + 1] != 0.0F);
    return 0;
}

int test_backup(const std::filesystem::path& folder) {
    // ten seconds of silence, then ten of a level, as raw 16-bit stereo
    std::string raw(48000 * 4 * 10, '\0');
    for (int i = 0; i < 48000 * 10; ++i) {
        raw += std::string("\x00\x20\x00\x20", 4);
    }
    save(folder / "main.raw", raw);
    input::Settings settings;
    CHECK(input::parse_spec("file:main.raw", settings.spec) && input::parse_spec("test:tone", settings.backup));
    settings.backup_after_s = 2;
    settings.backup_return_s = 1;
    input::Source source;
    CHECK(source.open(settings, folder.string(), false).empty());
    CHECK(source.backup() != nullptr && !source.on_backup());
    std::vector<float> out;
    const auto run = [&](int seconds) {
        for (int i = 0; i < seconds * 50; ++i) {
            source.read(i, 960, out);
        }
    };
    run(1);
    CHECK(!source.on_backup() && out[10] == 0.0F);
    run(2);
    CHECK(source.on_backup() && source.backup_switches() == 1);
    CHECK(std::any_of(out.begin(), out.end(), [](float v) { return std::fabs(v) > 0.05F; }));
    run(7);  // ten seconds: the first source still has nothing
    CHECK(source.on_backup());
    run(2);  // it has had sound for more than a second
    CHECK(!source.on_backup() && source.backup_switches() == 1);
    CHECK(std::fabs(out[10] - 0.25F) < 0.001F);
    input::Settings broken = settings;
    CHECK(input::parse_spec("file:missing.raw", broken.backup));
    input::Source other;
    CHECK(other.open(broken, folder.string(), false).rfind("backup: ", 0) == 0);

    service::Config config;
    CHECK(service::parse_config("source = mp2\nbitrate_kbps = 128\ndab_input = test:tone\ndab_input_backup = test:noise\n"
                                "dab_input_backup_after_s = 3\ndab_input_backup_return_s = 0\nstereo_alarm_after_s = 5\n"
                                "superframe_file = x\n", config).empty());
    CHECK(config.dab_input.backup.kind == input::Kind::Test && config.dab_input.backup_after_s == 3 && config.dab_input.backup_return_s == 0);
    CHECK(config.stereo_alarm_after_s == 5);
    CHECK(!service::parse_config("fm_input_backup = test:tone\n", config).empty());
    CHECK(!service::parse_config("fm_input = test:tone\nfm_input_backup_after_s = 0\n", config).empty());
    return 0;
}

int test_stereo_alarm() {
    const auto feed = [](LevelMeter& meter, float left, float right) {
        std::vector<float> block;
        for (int i = 0; i < 1152; ++i) {
            const float v = std::sin(static_cast<float>(i) * 0.13F);
            block.push_back(left * v);
            block.push_back(right * v);
        }
        for (int i = 0; i < 100; ++i) {
            meter.push(block);
        }
    };
    LevelMeter off;
    off.configure(-60, 30);
    feed(off, 0.5F, 0.0F);
    CHECK(off.stereo_fault() == nullptr && off.json().find("stereo_fault") == std::string::npos);
    const struct {
        float left, right;
        const char* fault;
    } cases[] = {{0.5F, 0.0F, "right_silent"}, {0.0F, 0.5F, "left_silent"}, {0.5F, -0.5F, "out_of_phase"}, {0.5F, 0.5F, ""}, {0.0F, 0.0F, ""}};
    for (const auto& c : cases) {
        LevelMeter meter;
        meter.configure(-60, 30);
        meter.configure_stereo(2);
        feed(meter, c.left, c.right);
        const std::string found = meter.stereo_fault() ? meter.stereo_fault() : "";
        CHECK(found == c.fault);
        CHECK(meter.json().find(found.empty() ? "\"stereo_fault\":null" : "\"stereo_fault\":\"" + found + "\"") != std::string::npos);
        feed(meter, 0.5F, 0.5F);
        CHECK(meter.stereo_fault() == nullptr);
    }
    return 0;
}

}  // namespace


int main() {
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "synwave_encoder_live_test";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    int result = test_drift(200.0);
    result = result != 0 ? result : test_drift(-200.0);
    result = result != 0 ? result : test_sdp();
    result = result != 0 ? result : test_aes67(dir);
    result = result != 0 ? result : test_levels_and_silence(dir);
#ifndef _WIN32
    result = result != 0 ? result : test_alsa(dir);
#endif
    result = result != 0 ? result : test_edi(dir);
    result = result != 0 ? result : test_labels_and_slides(dir);
    result = result != 0 ? result : test_signals();
    result = result != 0 ? result : test_backup(dir);
    result = result != 0 ? result : test_stereo_alarm();
    std::filesystem::remove_all(dir);
    return result;
}
