// =============================================================================
// SYNWAVE - tests/test_service.cpp
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
// The service on a simulated clock: files in a temporary directory and the loopback address only.
#include <chrono>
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

int test_settings() {
    service::Config c;
    CHECK(service::parse_config("source = silence\n", c).empty());
    for (const char* bad : {"source = off", "source = external", "bitrate_kbps = 7", "fm_output_file = x", "edi_connect = name:1",
                            "nothing = 1", "subchannel_id = 64"}) {
        CHECK(!service::parse_config(bad, c).empty());
    }
    return 0;
}

int test_dab(const std::filesystem::path& dir) {
    save(dir / "pad.conf", "subfield_bytes = 16\ntext = Hello\n");
    std::filesystem::create_directories(dir / "slides");
    save(dir / "slides" / "a.png", std::string("\x89PNG\r\n\x1a\n", 8) + std::string(600, 'x') + std::string("IEND\xAE\x42\x60\x82", 8));
    save(dir / "slides" / "b.jpg", "not a picture");
    service::Config c;
    CHECK(service::parse_config("bitrate_kbps = 64\npad_file = pad.conf\nslides_dir = slides\nstate_file = state\n"
                                "superframe_file = out.dabp\nstatus_file = status.json\n",
                                c)
              .empty());
    service::Service s;
    CHECK(s.open(c, dir.string()).empty());
    for (int i = 0; i < 100; ++i) {  // twenty super frames
        s.tick(i * 24);
    }
    CHECK(s.write_status());
    const std::string out = load(dir / "out.dabp");
    CHECK(out.size() == 100 * 192);
    for (std::size_t at = 0; at < out.size(); at += 960) {
        dabplus::SuperFrame frame;
        CHECK(dabplus::read_super_frame(Bytes(out.begin() + static_cast<std::ptrdiff_t>(at),
                                              out.begin() + static_cast<std::ptrdiff_t>(at + 960)),
                                        64, frame)
                  .empty());
        CHECK(frame.aus.size() == 6);
        CHECK(frame.aus[0].bytes[0] == 0x80);  // a data_stream_element carries the PAD
    }
    const std::string status = load(dir / "status.json");
    CHECK(status.find("\"frames_sent\":100") != std::string::npos && status.find("\"pad_inserted\":true") != std::string::npos);
    CHECK(status.find("\"slides_refused\":0") == std::string::npos);  // b.jpg is not a picture
    CHECK(std::stoi(load(dir / "state")) == 2);                       // one picture, one transport id
    return 0;
}

int test_network_and_fm(const std::filesystem::path& dir) {
    std::string pcm;
    for (int i = 0; i < 4800; ++i) {
        const auto v = static_cast<std::int16_t>(i % 48 < 24 ? 8000 : -8000);
        for (int channel = 0; channel < 2; ++channel) {
            pcm.push_back(static_cast<char>(v & 0xFF));
            pcm.push_back(static_cast<char>((v >> 8) & 0xFF));
        }
    }
    save(dir / "programme.raw", pcm);
    service::Config c;
    CHECK(service::parse_config("edi_connect = 127.0.0.1:39491\nsubchannel_id = 5\nfm_input = file:programme.raw\n"
                                "fm_output_file = processed.f32\n",
                                c)
              .empty());
    contribution::TcpListener multiplexer;
    CHECK(multiplexer.open({"127.0.0.1", 39491}));
    service::Service s;
    CHECK(s.open(c, dir.string()).empty());
    Bytes received;
    for (int i = 0; i < 20; ++i) {
        s.tick(i * 24);
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        multiplexer.poll(received, 1U << 20);
    }
    CHECK(s.status().find("\"connected\":true") != std::string::npos);
    CHECK(received.size() >= 10 * 192 && received[0] == 'A' && received[1] == 'F');
    const Bytes first = contribution::af_packet(0, 5, Bytes(192, 0));
    CHECK(first.size() > 192 + 12);
    CHECK(load(dir / "processed.f32").size() == 20U * service::kFmFramesPerTick * 4 * 2 * sizeof(float));
    const std::string status = s.status();
    CHECK(status.find("\"processor\":{\"preset\":\"neutral\",\"preemphasis_us\":50,") != std::string::npos);
    CHECK(status.find("\"band_reduction_db\":[") != std::string::npos && status.find("\"clip_percent\":") != std::string::npos);
    return 0;
}

int test_aac(const std::filesystem::path& dir) {
    std::string pcm;
    for (int i = 0; i < 48000; ++i) {
        const auto v = static_cast<std::int16_t>(i % 48 < 24 ? 6000 : -6000);
        for (int channel = 0; channel < 2; ++channel) {
            pcm.push_back(static_cast<char>(v & 0xFF));
            pcm.push_back(static_cast<char>((v >> 8) & 0xFF));
        }
    }
    save(dir / "tone.raw", pcm);
    service::Config c;
    CHECK(!service::parse_config("source = aac\n", c).empty());  // no audio
    CHECK(service::parse_config("source = aac\nbitrate_kbps = 128\ndab_input = file:tone.raw\nsuperframe_file = aac.dabp\n", c).empty());
    service::Service s;
    CHECK(s.open(c, dir.string()).empty());
    for (int i = 0; i < 100; ++i) {
        s.tick(i * 24);
    }
    CHECK(s.status().find("\"source\":\"aac\",\"frames_sent\":100,\"underruns\":0") != std::string::npos);
    const std::string out = load(dir / "aac.dabp");
    CHECK(out.size() == 100U * 384U);
    std::size_t different = 0;
    for (std::size_t at = 0; at < out.size(); at += 1920) {
        dabplus::SuperFrame frame;
        CHECK(dabplus::read_super_frame(Bytes(out.begin() + static_cast<std::ptrdiff_t>(at),
                                              out.begin() + static_cast<std::ptrdiff_t>(at + 1920)),
                                        128, frame)
                  .empty());
        CHECK(!frame.params.sbr && frame.aus.size() == 6);
        different += at > 0 && out.compare(at, 1920, out, 0, 1920) != 0 ? 1U : 0U;
    }
    CHECK(different >= 15);  // the audio is in there, not the silent super frame of the start
    // SBR: off unless asked for, and only with the AAC encoder of the service.
    CHECK(!c.sbr);
    CHECK(!service::parse_config("source = silence\nsbr = on\n", c).empty());
    CHECK(service::parse_config("source = aac\nsbr = on\nbitrate_kbps = 48\ndab_input = file:tone.raw\nsuperframe_file = he.dabp\n", c)
              .empty());
    CHECK(c.sbr);
    service::Service he;
    CHECK(he.open(c, dir.string()).empty());
    for (int i = 0; i < 100; ++i) {
        he.tick(i * 24);
    }
    const std::string high = load(dir / "he.dabp");
    CHECK(high.size() == 100U * 144U);
    for (std::size_t at = 0; at < high.size(); at += 720) {
        dabplus::SuperFrame frame;
        CHECK(dabplus::read_super_frame(Bytes(high.begin() + static_cast<std::ptrdiff_t>(at),
                                              high.begin() + static_cast<std::ptrdiff_t>(at + 720)),
                                        48, frame)
                  .empty());
        CHECK(frame.params.sbr && frame.aus.size() == 3);
    }
    // At 48 kbit/s the stream has SBR without being asked for, silent audio too.
    for (const char* text : {"source = aac\nbitrate_kbps = 48\ndab_input = file:tone.raw\nsuperframe_file = rule.dabp\n",
                             "source = silence\nbitrate_kbps = 48\nsuperframe_file = quiet.dabp\n"}) {
        CHECK(service::parse_config(text, c).empty());
        CHECK(!c.sbr);
        service::Service ruled;
        CHECK(ruled.open(c, dir.string()).empty());
        for (int i = 0; i < 20; ++i) {
            ruled.tick(i * 24);
        }
        const std::string bytes = load(dir / (c.source == service::Source::Aac ? "rule.dabp" : "quiet.dabp"));
        CHECK(!bytes.empty() && bytes.size() % 720 == 0);
        dabplus::SuperFrame frame;
        CHECK(dabplus::read_super_frame(Bytes(bytes.begin(), bytes.begin() + 720), 48, frame).empty());
        CHECK(frame.params.sbr && frame.aus.size() == 3);
    }
    CHECK(service::parse_config("source = aac\nbitrate_kbps = 8\ndab_input = file:tone.raw\n", c).empty());
    service::Service low;
    CHECK(!low.open(c, dir.string()).empty());
    return 0;
}

// Classic DAB audio (Layer II) and HE-AAC v2 from a file, through the service.
int test_coded_paths(const std::filesystem::path& dir) {
    std::string raw;
    for (int n = 0; n < 48000 * 2; ++n) {
        const int v = (n / 2 % 48) * 500 - 12000;
        raw.push_back(static_cast<char>(v & 0xFF));
        raw.push_back(static_cast<char>((v >> 8) & 0xFF));
    }
    save(dir / "audio.raw", raw);
    service::Config c;
    for (const char* bad : {"source = mp2", "source = mp2\ndab_input = file:audio.raw\nbitrate_kbps = 80",
                            "source = mp2\ndab_input = file:audio.raw\nmp2_sample_rate = 32000",
                            "source = aac\ndab_input = file:audio.raw\nps = on",
                            "source = aac\ndab_input = file:audio.raw\nsbr = on\nstereo = no\nps = on"}) {
        CHECK(!service::parse_config(bad, c).empty());
    }
    for (const char* rate : {"48000", "24000"}) {
        CHECK(service::parse_config("source = mp2\nbitrate_kbps = 128\ndab_input = file:audio.raw\nsuperframe_file = out.mp2\n"
                                    "pad_file = pad.conf\nmp2_sample_rate = " + std::string(rate) + "\n",
                                    c)
                  .empty());
        service::Service s;
        CHECK(s.open(c, dir.string()).empty());
        for (int i = 0; i < 50; ++i) {
            s.tick(i * 24);
        }
        const std::string out = load(dir / "out.mp2");
        CHECK(out.size() % 384 == 0 && out.size() >= 48 * 384);
        CHECK(static_cast<unsigned char>(out[0]) == 0xFF &&
              static_cast<unsigned char>(out[1]) == (std::string(rate) == "48000" ? 0xFC : 0xF4));
        CHECK(s.status().find("\"source\":\"mp2\"") != std::string::npos);
    }
    // At 24 kHz the first half of a frame goes in an even logical frame: nothing is sent in the second one, which is odd.
    {
        CHECK(service::parse_config("source = mp2\nbitrate_kbps = 128\ndab_input = file:audio.raw\nsuperframe_file = even.mp2\n"
                                    "mp2_sample_rate = 24000\n",
                                    c)
                  .empty());
        service::Service s;
        CHECK(s.open(c, dir.string()).empty());
        s.tick(0);
        s.tick(24);
        CHECK(load(dir / "even.mp2").empty());
        s.tick(48);
        CHECK(load(dir / "even.mp2").size() == 384);
    }
    // Channel modes: what each needs, and what it says in the frames.
    for (const char* bad : {"source = aac\ndab_input = file:audio.raw\nchannel_mode = dual_mono",
                            "source = mp2\ndab_input = file:audio.raw\nchannel_mode = parametric_stereo",
                            "source = mp2\ndab_input = file:audio.raw\nchannel_mode = mono\nstereo = on",
                            "source = aac\ndab_input = file:audio.raw\nchannel_mode = surround",
                            "source = mp2\ndab_input = file:audio.raw\ndab_sample_rate = 32000",
                            "source = mp2\ndab_input = file:audio.raw\ndab_input_channels = 6"}) {
        CHECK(!service::parse_config(bad, c).empty());
    }
    CHECK(service::parse_config("source = aac\ndab_input = file:audio.raw\npsy_model = classic\n", c).empty() && !c.psy_improved);
    CHECK(!service::parse_config("source = aac\ndab_input = file:audio.raw\npsy_model = best\n", c).empty());
    CHECK(service::parse_config("source = aac\ndab_input = file:audio.raw\n", c).empty() && c.psy_improved && !c.psy_tuned);
    CHECK(service::parse_config("source = aac\ndab_input = file:audio.raw\npsy_model = tuned\n", c).empty() && c.psy_tuned);
    for (const auto& [mode, bits] : {std::pair<const char*, int>{"stereo", 0}, {"dual_mono", 2}, {"mono", 3}}) {
        CHECK(service::parse_config("source = mp2\nbitrate_kbps = 128\ndab_input = file:audio.raw\nsuperframe_file = m.mp2\n"
                                    "channel_mode = " + std::string(mode) + "\n",
                                    c)
                  .empty());
        service::Service s;
        CHECK(s.open(c, dir.string()).empty());
        for (int i = 0; i < 10; ++i) {
            s.tick(i * 24);
        }
        const std::string out = load(dir / "m.mp2");
        CHECK(out.size() > 384 && (static_cast<unsigned char>(out[3]) >> 6) == bits);
    }
    // Six channels of input, mixed down.
    CHECK(service::parse_config("source = mp2\nbitrate_kbps = 128\ndab_input = file:audio.raw\nsuperframe_file = six.mp2\n"
                                "dab_input_channels = 6\ndab_input_downmix = on\n",
                                c)
              .empty());
    {
        service::Service s;
        CHECK(s.open(c, dir.string()).empty());
        for (int i = 0; i < 10; ++i) {
            s.tick(i * 24);
        }
        CHECK(!load(dir / "six.mp2").empty());
    }
#ifndef SYNWAVE_NO_AAC_ENCODER
    for (const auto& [mode, stereo] : {std::pair<const char*, bool>{"mono", false}, {"stereo", true}, {"joint_stereo", true}}) {
        CHECK(service::parse_config("source = aac\nbitrate_kbps = 64\ndab_input = file:audio.raw\nsuperframe_file = m.dabp\n"
                                    "dab_sample_rate = 32000\nchannel_mode = " + std::string(mode) + "\n",
                                    c)
                  .empty());
        service::Service s;
        CHECK(s.open(c, dir.string()).empty());
        for (int i = 0; i < 60; ++i) {
            s.tick(i * 24);
        }
        const std::string out = load(dir / "m.dabp");
        CHECK(out.size() >= 960);
        dabplus::SuperFrame frame;
        CHECK(dabplus::read_super_frame(Bytes(out.begin(), out.begin() + 960), 64, frame).empty());
        CHECK(!frame.params.dac_48k && frame.params.stereo == stereo && !frame.params.ps);
    }
    CHECK(service::parse_config("source = aac\nbitrate_kbps = 32\nsbr = on\nps = on\ndab_input = file:audio.raw\n"
                                "superframe_file = v2.dabp\n",
                                c)
              .empty());
    service::Service s;
    CHECK(s.open(c, dir.string()).empty());
    for (int i = 0; i < 100; ++i) {
        s.tick(i * 24);
    }
    const std::string out = load(dir / "v2.dabp");
    CHECK(out.size() >= 2 * 480);
    for (std::size_t at = 0; at + 480 <= out.size(); at += 480) {
        const std::vector<std::uint8_t> frame(out.begin() + static_cast<std::ptrdiff_t>(at),
                                              out.begin() + static_cast<std::ptrdiff_t>(at + 480));
        dabplus::SuperFrame read;
        CHECK(dabplus::read_super_frame(frame, 32, read).empty());
        CHECK(read.params.ps && read.params.sbr && !read.params.stereo);
    }
#endif
    return 0;
}

}  // namespace

int main() {
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "synwave_encoder_service_test";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    int result = test_settings();
    result = result != 0 ? result : test_dab(dir);
    result = result != 0 ? result : test_network_and_fm(dir);
    result = result != 0 ? result : test_aac(dir);
    result = result != 0 ? result : test_coded_paths(dir);
    std::filesystem::remove_all(dir);
    return result;
}
