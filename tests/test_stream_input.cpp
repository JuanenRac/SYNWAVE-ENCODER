// =============================================================================
// SYNWAVE - tests/test_stream_input.cpp
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
// The audio inputs and the label of what is playing: files in a temporary directory and the loopback address only. The parts
// that run a program need Linux and are left out elsewhere.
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
using input::Bytes;

namespace {

void save(const std::filesystem::path& file, const std::string& data) {
    std::ofstream out(file, std::ios::binary);
    out << data;
}

std::string load(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

void put(std::string& out, std::uint32_t value, int bytes) {
    for (int i = 0; i < bytes; ++i) {
        out.push_back(static_cast<char>((value >> (8 * i)) & 0xFFU));
    }
}

// A WAV file of 16-bit samples that all have the value `sample`.
std::string wav(unsigned channels, std::uint32_t rate, std::size_t frames, int sample) {
    std::string data;
    for (std::size_t i = 0; i < frames * channels; ++i) {
        put(data, static_cast<std::uint32_t>(sample) & 0xFFFFU, 2);
    }
    std::string out = "RIFF";
    put(out, static_cast<std::uint32_t>(36 + data.size()), 4);
    out += "WAVEfmt ";
    put(out, 16, 4);
    put(out, 1, 2);
    put(out, channels, 2);
    put(out, rate, 4);
    put(out, rate * channels * 2, 4);
    put(out, channels * 2, 2);
    put(out, 16, 2);
    out += "data";
    put(out, static_cast<std::uint32_t>(data.size()), 4);
    return out + data;
}

Bytes rtp(std::uint16_t sequence, const Bytes& payload, std::uint32_t source = 7) {
    Bytes out = {0x80, 96, static_cast<std::uint8_t>(sequence >> 8), static_cast<std::uint8_t>(sequence & 0xFF), 0, 0, 0, 0, 0, 0, 0,
                 static_cast<std::uint8_t>(source)};
    out.insert(out.end(), payload.begin(), payload.end());
    return out;
}

int test_specs() {
    input::Spec s;
    CHECK(input::parse_spec("file:a.wav", s) && s.kind == input::Kind::File && s.target == "a.wav");
    CHECK(input::parse_spec("rtp:239.1.1.1:5004", s) && s.kind == input::Kind::Rtp && s.endpoint.port == 5004);
    CHECK(input::parse_spec("http://radio.example:8000/live", s) && s.host == "radio.example" && s.endpoint.port == 8000 &&
          s.target == "/live");
    CHECK(input::parse_spec("http://radio.example", s) && s.endpoint.port == 80 && s.target == "/");
    CHECK(input::parse_spec("command:my-program -x", s) && s.kind == input::Kind::Command);
    for (const char* bad : {"", "file:", "tcp:name:1", "rtp:1.2.3.4", "https://a/b", "http://", "http://a b/", "http://u@host/",
                            "http://host:0/", "http://host:70000/", "a.wav"}) {
        CHECK(!input::parse_spec(bad, s));
    }
    CHECK(s.kind == input::Kind::Command);  // a refused value changes nothing
    service::Config c;
    CHECK(service::parse_config("source = external\nexternal_file = e\ndab_input = file:a\n", c).empty());
    CHECK(!service::parse_config("source = silence\ndab_input = file:a\n", c).empty());
    CHECK(!service::parse_config("source = external\nexternal_file = e\ndab_input = fm\n", c).empty());
    CHECK(!service::parse_config("fm_input = file:a\nfm_output_file = b\nfm_input_channels = 3\n", c).empty());
    return 0;
}

int test_wav() {
    const auto parse = [](const std::string& file, AudioFormat& format, std::size_t& size) {
        std::size_t begin = 0;
        return input::parse_wav(Bytes(file.begin(), file.end()), format, begin, size);
    };
    AudioFormat format;
    std::size_t size = 0;
    CHECK(parse(wav(1, 48000, 10, 100), format, size).empty() && format.channels == 1 && size == 20);
    CHECK(!parse(wav(2, 44100, 10, 100), format, size).empty());
    CHECK(!parse(wav(2, 48000, 0, 100), format, size).empty());
    CHECK(!parse("RIFF....WAVE", format, size).empty());
    CHECK(!parse(wav(2, 48000, 10, 100).substr(0, 30), format, size).empty());
    return 0;
}

int test_file_loop(const std::filesystem::path& dir) {
    save(dir / "short.wav", wav(1, 48000, 100, 16384));
    input::Settings settings;
    CHECK(input::parse_spec("file:short.wav", settings.spec));
    input::Source source;
    CHECK(source.open(settings, dir.string(), false).empty());
    std::vector<float> stereo;
    CHECK(source.read(0, 1152, stereo));  // many times around the file
    CHECK(stereo.size() == 2304 && stereo.front() == 0.5F && stereo.back() == 0.5F);
    settings.spec.target = "missing.wav";
    input::Source missing;
    CHECK(!missing.open(settings, dir.string(), false).empty());
    return 0;
}

// A file at another rate is taken only when asked, and comes out at 48 kHz.
int test_file_resample(const std::filesystem::path& dir) {
    save(dir / "other.wav", wav(2, 44100, 4410, 16384));
    input::Settings settings;
    CHECK(input::parse_spec("file:other.wav", settings.spec));
    input::Source refused;
    CHECK(!refused.open(settings, dir.string(), false).empty());
    settings.resample = true;
    input::Source source;
    CHECK(source.open(settings, dir.string(), false).empty());
    std::vector<float> stereo;
    CHECK(source.read(0, 4800, stereo) && stereo.size() == 9600);
    CHECK(stereo[4800] > 0.49F && stereo[4800] < 0.51F && stereo[4801] > 0.49F && stereo[4801] < 0.51F);
    // Raw PCM says its rate in the settings.
    std::string raw;
    for (int i = 0; i < 2 * 3200; ++i) {
        put(raw, 8192, 2);
    }
    save(dir / "other.raw", raw);
    settings.spec.target = "other.raw";
    settings.rate = 32000;
    input::Source headerless;
    CHECK(headerless.open(settings, dir.string(), false).empty());
    CHECK(headerless.read(0, 4800, stereo) && stereo[4800] > 0.24F && stereo[4800] < 0.26F);
    service::Config c;
    CHECK(service::parse_config("source = aac\ndab_input = file:a.raw\ndab_input_resample = on\ndab_input_rate = 44100\n", c).empty());
    CHECK(c.dab_input.resample && c.dab_input.rate == 44100);
    CHECK(!service::parse_config("source = aac\ndab_input = file:a.raw\ndab_input_rate = 44100\n", c).empty());
    CHECK(!service::parse_config("source = aac\ndab_input = file:a.raw\ndab_input_resample = on\ndab_input_rate = 4000\n", c).empty());
    CHECK(!service::parse_config("source = aac\ndab_input = rtp:5004\ndab_input_resample = on\n", c).empty());
    return 0;
}

int test_rtp_order() {
    input::RtpReorder r;
    Bytes out;
    CHECK(r.push(rtp(65534, {1}).data(), 13, out));
    CHECK(r.push(rtp(0, {3}).data(), 13, out));       // early
    CHECK(out == Bytes({1}));
    CHECK(r.push(rtp(65535, {2}).data(), 13, out));   // across the wrap of the numbers
    CHECK(out == Bytes({1, 2, 3}));
    CHECK(r.push(rtp(0, {9}).data(), 13, out) && r.late() == 1);
    out.clear();
    for (std::uint16_t n = 2; n <= 10; ++n) {  // number 1 never comes
        CHECK(r.push(rtp(n, {static_cast<std::uint8_t>(n)}).data(), 13, out));
    }
    CHECK(out.size() == 9 && out.front() == 2 && r.lost() == 1);
    const Bytes junk = {0x00, 1, 2};
    CHECK(!r.push(junk.data(), junk.size(), out));
    Bytes padded = rtp(11, {5, 0, 2});
    padded[0] = 0xA0;
    out.clear();
    CHECK(r.push(padded.data(), padded.size(), out) && out == Bytes({5}));
    return 0;
}

int test_rtp_socket() {
    input::Settings settings;
    CHECK(input::parse_spec("rtp:127.0.0.1:39492", settings.spec));
    settings.drift = input::Drift::Off;  // the samples as they came; the drift buffer has its own tests
    input::Source source;
    CHECK(source.open(settings, ".", false).empty());
    CHECK(contribution::detail::tcp_socket_ready());
    const contribution::Handle sender = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    sockaddr_in to{};
    CHECK(sender != contribution::kNone && contribution::to_address(settings.spec.endpoint, to));
    Bytes payload;
    for (int i = 0; i < 240; ++i) {  // 5 ms of L16 stereo, most significant byte first: 0x4000 is half of full scale
        payload.insert(payload.end(), {0x40, 0x00, 0x40, 0x00});
    }
    for (std::uint16_t n = 0; n < 6; ++n) {
        const Bytes packet = rtp(n, payload);
        CHECK(sendto(sender, reinterpret_cast<const char*>(packet.data()), static_cast<int>(packet.size()), 0,
                     reinterpret_cast<const sockaddr*>(&to), sizeof(to)) > 0);
    }
    std::vector<float> stereo;
    bool got = false;
    for (int i = 0; i < 100 && !got; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        got = source.read(i * 24, 1152, stereo);
    }
    contribution::Handle closing = sender;
    contribution::detail::shut(closing);
    CHECK(got && stereo.size() == 2304 && stereo[0] == 0.5F && stereo[2303] == 0.5F);
    return 0;
}

int test_titles() {
    input::IcyParser icy;
    icy.reset(4);
    std::string stream = "abcd";
    const std::string text = "StreamTitle='Caf\xC3\xA9 - It's here';StreamUrl='';";
    stream.push_back(static_cast<char>((text.size() + 15) / 16));
    stream += text + std::string((16 - text.size() % 16) % 16, '\0') + "efgh" + std::string(1, '\0') + "ij";
    Bytes audio;
    for (const char c : stream) {  // one byte at a time
        const auto byte = static_cast<std::uint8_t>(c);
        icy.push(&byte, 1, audio);
    }
    CHECK(std::string(audio.begin(), audio.end()) == "abcdefghij");
    CHECK(icy.title() == "Caf\xC3\xA9 - It's here");

    CHECK(pad::clean_title("\xEF\xBB\xBF  A\t\r\n  B  ") == "A B");
    CHECK(pad::clean_title("Caf\xE9") == "Caf\xC3\xA9");  // ISO Latin 1
    CHECK(pad::clean_title(" \x01 ").empty());
    // Windows 1252: quotes and a dash in codes that ISO Latin 1 leaves to control characters.
    CHECK(pad::clean_title("\x93Uno\x94 \x96 Dos\x81") == "\xE2\x80\x9CUno\xE2\x80\x9D \xE2\x80\x93 Dos");
    {
        input::IcyParser inside;
        inside.reset(1);
        std::string text = "StreamTitle='Guns N';' Roses';StreamUrl='';";
        text.resize((text.size() + 15) / 16 * 16, '\0');
        const std::string block = "a" + std::string(1, static_cast<char>(text.size() / 16)) + text;
        Bytes heard;
        inside.push(reinterpret_cast<const std::uint8_t*>(block.data()), block.size(), heard);
        CHECK(inside.title() == "Guns N';' Roses");
    }
    const std::string cut = pad::clean_title(std::string(127, 'a') + "\xC3\xA9");
    CHECK(cut == std::string(127, 'a'));

    const pad::Message m = pad::title_message("Caf\xC3\xA9 - Song", true, true);
    CHECK(m.tags.size() == 2 && m.tags[0].content_type == pad::kItemArtistType && m.tags[0].start == 0 && m.tags[0].length == 3);
    CHECK(m.tags[1].content_type == pad::kItemTitleType && m.tags[1].start == 7 && m.tags[1].length == 3);
    CHECK(pad::validate_tags(m.tags, 11).empty());
    CHECK(pad::title_message("No dash here", true, false).tags.empty());
    CHECK(pad::title_message("A - B", false, false).tags.empty());
    return 0;
}

int test_label_file(const std::filesystem::path& dir) {
    save(dir / "pad.conf", "text = Station name\n");
    save(dir / "dls.txt", "First - Song\nsecond line\n");
    service::Config c;
    CHECK(service::parse_config("pad_file = pad.conf\ndls_file = dls.txt\nlabel_out_file = label.txt\n", c).empty());
    service::Service s;
    CHECK(s.open(c, dir.string()).empty());
    s.tick(0);
    CHECK(load(dir / "label.txt") == "First - Song\n");
    CHECK(s.status().find("\"label\":\"file\"") != std::string::npos);
    save(dir / "dls.txt", "");  // nothing is playing: the text of pad_file
    for (int i = 1; i <= 5; ++i) {
        s.tick(i * 24);
    }
    CHECK(load(dir / "label.txt") == "Station name\n");
    CHECK(s.status().find("\"label\":\"pad\"") != std::string::npos);
    CHECK(s.status().find("\"pad_errors\":0") != std::string::npos);
    return 0;
}

#ifndef _WIN32

// An HTTP server of one connection on the loopback address, driven by the test loop.
struct StreamServer {
    int listener = -1;
    int client = -1;
    unsigned port = 0;
    std::string request;
    std::string reply;

    bool open() {
        listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        sockaddr_in local{};
        local.sin_family = AF_INET;
        local.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        socklen_t length = sizeof(local);
        if (bind(listener, reinterpret_cast<const sockaddr*>(&local), length) != 0 || listen(listener, 1) != 0 ||
            getsockname(listener, reinterpret_cast<sockaddr*>(&local), &length) != 0) {
            return false;
        }
        fcntl(listener, F_SETFL, O_NONBLOCK);
        port = ntohs(local.sin_port);
        return true;
    }
    void poll() {
        if (client < 0) {
            client = accept(listener, nullptr, nullptr);
            if (client >= 0) {
                fcntl(client, F_SETFL, O_NONBLOCK);
            }
            return;
        }
        char buffer[1024];
        const auto got = recv(client, buffer, sizeof buffer, 0);
        if (got > 0) {
            request.append(buffer, static_cast<std::size_t>(got));
        }
        if (!reply.empty() && request.find("\r\n\r\n") != std::string::npos &&
            send(client, reply.data(), reply.size(), MSG_NOSIGNAL) == static_cast<long>(reply.size())) {
            reply.clear();
        }
    }
    ~StreamServer() {
        close(client);
        close(listener);
    }
};

// An http input: the audio goes through the decoder program (here cat, as the stream is raw PCM) into the FM path, and the
// title becomes the label.
int test_http(const std::filesystem::path& dir) {
    StreamServer server;
    CHECK(server.open());
    std::string meta = "StreamTitle='The Band - The Song';";
    meta.resize((meta.size() + 15) / 16 * 16, '\0');
    server.reply = "ICY 200 OK\r\nicy-metaint: 9600\r\n\r\n";
    for (int i = 0; i < 4; ++i) {
        server.reply += std::string(9600, '\x20') + static_cast<char>(meta.size() / 16) + meta;
    }
    service::Config c;
    CHECK(service::parse_config("fm_input = http://127.0.0.1:" + std::to_string(server.port) +
                                    "/live\nfm_input_decoder = cat\nfm_input_buffer_ms = 50\nfm_output_file = http.f32\nlabel_out_file = http.txt\n",
                                c)
              .empty());
    service::Service s;
    CHECK(s.open(c, dir.string()).empty());
    bool heard = false;
    for (int i = 0; i < 400 && !heard; ++i) {
        server.poll();
        s.tick(i * 24);
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        heard = load(dir / "http.txt") == "The Band - The Song\n" && s.status().find("\"peak\":0,") == std::string::npos;
    }
    CHECK(heard);
    CHECK(server.request.find("GET /live HTTP/1.0\r\n") == 0 && server.request.find("Icy-MetaData: 1") != std::string::npos);
    CHECK(s.status().find("\"label\":\"stream\"") != std::string::npos);
    service::Config bad;
    CHECK(service::parse_config("fm_input = http://127.0.0.1:9/\nfm_output_file = x\n", bad).empty());
    service::Service refused;
    CHECK(!refused.open(bad, dir.string()).empty());  // no decoder
    return 0;
}

// A redirection to another path of the configured host is followed; one to another machine of this computer is not.
int test_redirect() {
    CHECK(!input::internet_ipv4(0x7F000001U) && !input::internet_ipv4(0xC0A80101U) && !input::internet_ipv4(0xA9FEA9FEU));
    CHECK(!input::internet_ipv4(0x0A000001U) && !input::internet_ipv4(0xAC1F0001U) && !input::internet_ipv4(0xE0000001U));
    CHECK(input::internet_ipv4(0x5DB8D822U) && input::internet_ipv4(0xAC200001U));
    for (const bool allowed : {true, false}) {
        StreamServer first;
        StreamServer second;
        CHECK(first.open() && second.open());
        const std::string host = allowed ? "127.0.0.1" : "127.0.0.2";
        first.reply = "HTTP/1.0 302 Found\r\nLocation: http://" + host + ":" + std::to_string(second.port) + "/there\r\n\r\n";
        second.reply = "HTTP/1.0 200 OK\r\n\r\naudio";
        input::Spec spec;
        CHECK(input::parse_spec("http://127.0.0.1:" + std::to_string(first.port) + "/here", spec));
        input::HttpStream stream;
        CHECK(stream.open(spec));
        Bytes audio;
        for (int i = 0; i < 100 && audio.size() < 5; ++i) {
            stream.poll(i * 10, audio, 100);
            first.poll();
            second.poll();
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        CHECK((std::string(audio.begin(), audio.end()) == "audio") == allowed);
        CHECK((second.request.find("GET /there ") == 0) == allowed);
    }
    return 0;
}

// gst:, vlc: and jack: become the command of a program; every word of the setting is one quoted argument.
int test_program_inputs(const std::filesystem::path& dir) {
    input::Spec s;
    const AudioFormat pcm{};
    CHECK(input::parse_spec("gst:audiotestsrc is-live=true ! level;reboot", s) && s.kind == input::Kind::Gst);
    const std::string gst = input::program_for(s, pcm);
    CHECK(gst.find("exec gst-launch-1.0 -q 'audiotestsrc' 'is-live=true' '!' 'level;reboot' !") == 0);
    CHECK(gst.find("format=S16LE,rate=48000,channels=2") != std::string::npos && gst.find("fdsink fd=1 sync=true") != std::string::npos);
    CHECK(input::parse_spec("gst:rtsp://camera.example/audio", s));
    CHECK(input::program_for(s, pcm).find("uridecodebin 'uri=rtsp://camera.example/audio'") != std::string::npos);
    CHECK(input::parse_spec("vlc:https://radio.example/live.m3u8", s) && s.kind == input::Kind::Vlc);
    const std::string vlc = input::program_for(s, AudioFormat{48000, 1, SampleFormat::S24});
    CHECK(vlc.find("exec cvlc ") == 0 && vlc.find("acodec=s24l,channels=1,samplerate=48000") != std::string::npos);
    CHECK(vlc.find(" 'https://radio.example/live.m3u8' vlc://quit") != std::string::npos);
    CHECK(input::parse_spec("jack:synwave", s) && s.kind == input::Kind::Jack);
    CHECK(input::program_for(s, pcm).find("jackaudiosrc connect=none 'client-name=synwave'") != std::string::npos);
    for (const char* bad : {"gst:", "gst:   ", "gst:a 'b'", "gst:-v", "vlc:", "vlc:a'b", "vlc:--extraintf=x", "jack:", "jack:a b", "jack:a:b"}) {
        CHECK(!input::parse_spec(bad, s));
    }
    service::Config c;
    CHECK(service::parse_config("source = aac\ndab_input = jack:synwave\ndab_input_prefill = off\n", c).empty());
    CHECK(!service::parse_config("source = aac\ndab_input = jack:synwave\ndab_input_prefill = maybe\n", c).empty());
#ifndef _WIN32
    // A program that sends in two parts with a pause: nothing goes out until 200 ms wait, then what it sent goes out whole.
    save(dir / "half.pcm", std::string(48000, '\x11'));  // 250 ms of 16-bit stereo
    input::Settings held;
    CHECK(input::parse_spec("command:head -c 19200 half.pcm; sleep 1; cat half.pcm; sleep 30", held.spec));
    input::Source source;
    CHECK(source.open(held, dir.string(), false).empty() && source.prefilled());
    std::vector<float> stereo;
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    CHECK(!source.read(0, 1152, stereo));  // 100 ms are there, 200 are wanted
    std::this_thread::sleep_for(std::chrono::milliseconds(1300));
    int whole = 0;
    while (whole < 100 && source.read(1600, 1152, stereo)) {
        ++whole;
    }
    CHECK(whole == 14);  // (19200 + 48000) bytes are 14 ticks of 4608
    CHECK(source.underruns() == 1);
    // Without the prefill the first 100 ms go out as they arrive.
    held.prefill = input::Drift::Off;
    input::Source direct;
    CHECK(direct.open(held, dir.string(), false).empty() && !direct.prefilled());
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    CHECK(direct.read(0, 1152, stereo));
#else
    static_cast<void>(dir);
#endif
    return 0;
}

// The external encoder gets the audio on its standard input. The stand-in writes super frames made before and keeps what it
// is given.
int test_external_feed(const std::filesystem::path& dir) {
    service::Config made;
    CHECK(service::parse_config("superframe_file = frames.dabp\n", made).empty());
    {
        service::Service silence;
        CHECK(silence.open(made, dir.string()).empty());
        for (int i = 0; i < 25; ++i) {
            silence.tick(i * 24);
        }
    }
    save(dir / "external.conf", "enabled = on\ncommand = cat frames.dabp; cat > got.pcm\n");
    save(dir / "tone.wav", wav(2, 48000, 480, 1000));
    service::Config c;
    CHECK(service::parse_config("source = external\nexternal_file = external.conf\ndab_input = file:tone.wav\n"
                                "superframe_file = fed.dabp\n",
                                c)
              .empty());
    {
        service::Service s;
        CHECK(s.open(c, dir.string()).empty());
        for (int i = 0; i < 400; ++i) {
            s.tick(i * 24);
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
            if (i > 20 && load(dir / "fed.dabp").size() >= 25U * 192U) {
                break;
            }
        }
        CHECK(s.status().find("\"external_restarts\":0") != std::string::npos);
    }
    CHECK(load(dir / "fed.dabp") == load(dir / "frames.dabp"));
    const std::string pcm = load(dir / "got.pcm");
    CHECK(pcm.size() >= 20U * 4608U);  // 24 ms of 16-bit stereo for each tick
    CHECK(static_cast<std::uint8_t>(pcm[0]) == 0xE8 && static_cast<std::uint8_t>(pcm[1]) == 0x03);
    return 0;
}

#endif

}  // namespace

int main() {
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "synwave_encoder_input_test";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    int result = test_specs();
    result = result != 0 ? result : test_wav();
    result = result != 0 ? result : test_file_loop(dir);
    result = result != 0 ? result : test_file_resample(dir);
    result = result != 0 ? result : test_rtp_order();
    result = result != 0 ? result : test_rtp_socket();
    result = result != 0 ? result : test_titles();
    result = result != 0 ? result : test_label_file(dir);
    result = result != 0 ? result : test_program_inputs(dir);
#ifndef _WIN32
    result = result != 0 ? result : test_http(dir);
    result = result != 0 ? result : test_redirect();
    result = result != 0 ? result : test_external_feed(dir);
#endif
    std::filesystem::remove_all(dir);
    return result;
}
