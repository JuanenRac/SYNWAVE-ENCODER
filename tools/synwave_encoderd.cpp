// =============================================================================
// SYNWAVE - tools/synwave_encoderd.cpp
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================

// The encoder service: synwave-encoderd --config FILE [--check] [--meter]. It runs until SIGINT or SIGTERM (or max_frames). --check
// reads the configuration and the files it names and stops. --meter
// draws the VU meters on standard error. Exit code 3 when silence_exit is on and an input has gone
// silent. See docs/RUNNING.md.

#include <chrono>
#include <csignal>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <thread>

#include "synwave/service.hpp"

namespace {

volatile std::sig_atomic_t stop_requested = 0;

void request_stop(int) { stop_requested = 1; }

// Without SA_RESTART, so that a read from a silent external encoder ends when the service is asked to stop.
void catch_signal(int number) {
#ifdef _WIN32
    std::signal(number, request_stop);
#else
    struct sigaction action {};
    action.sa_handler = request_stop;
    sigemptyset(&action.sa_mask);
    sigaction(number, &action, nullptr);
#endif
}

std::int64_t steady_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

}  // namespace

int main(int argc, char** argv) {
    using namespace synwave::encoder;
    std::string file;
    bool check_only = false;
    bool meter = false;
    for (int i = 1; i < argc; ++i) {
        const std::string argument = argv[i];
        if (argument == "--config" && i + 1 < argc) {
            file = argv[++i];
        } else if (argument == "--check") {
            check_only = true;
        } else if (argument == "--meter") {
            meter = true;
        } else {
            file.clear();
            break;
        }
    }
    if (file.empty()) {
        std::fprintf(stderr, "usage: synwave-encoderd --config FILE [--check] [--meter]\n");
        return 2;
    }
    std::ifstream input(file, std::ios::binary);
    std::ostringstream text;
    text << input.rdbuf();
    if (!input) {
        std::fprintf(stderr, "synwave-encoderd: cannot read %s\n", file.c_str());
        return 2;
    }
    service::Config config;
    std::string problem = service::parse_config(text.str(), config);
    service::Service encoder;
    if (problem.empty()) {
        std::string directory = std::filesystem::path(file).parent_path().string();
        if (check_only) {  // open nothing: no sockets, no output files
            config.superframe_file.clear();
            config.edi_connect.clear();
            config.edi_udp.clear();
            config.fm_output_file.clear();
            config.label_out_file.clear();
            config.dry_run = true;
        }
        problem = encoder.open(config, directory.empty() ? "." : directory);
    }
    if (!problem.empty()) {
        std::fprintf(stderr, "synwave-encoderd: %s\n", problem.c_str());
        return 1;
    }
    if (check_only) {
        std::printf("configuration ok\n");
        return 0;
    }
    catch_signal(SIGINT);
    catch_signal(SIGTERM);

    std::int64_t start = steady_ms();
    std::int64_t next_report = 0;
    std::int64_t next_levels = 0;
    std::size_t drawn = 0;  // lines of the meter on the screen
    bool levels_failed = false;
    while (stop_requested == 0 && (config.max_frames == 0 || encoder.frames() < config.max_frames)) {
        std::int64_t due = start + static_cast<std::int64_t>(encoder.frames()) * service::kFrameMs;
        if (config.realtime) {
            const std::int64_t wait = due - steady_ms();
            if (wait > 0) {
                std::this_thread::sleep_for(std::chrono::milliseconds(wait));
                continue;
            }
            if (wait < -1000) {  // the computer slept or was very slow: go on from now, without a burst
                start -= wait;
                due -= wait;
            }
        }
        encoder.tick(due);
        if (encoder.silent_exit_due()) {
            encoder.write_status();
            std::fprintf(stderr, "synwave-encoderd: the input has gone silent\n");
            return 3;
        }
        if ((meter || !config.levels_file.empty()) && steady_ms() >= next_levels) {
            next_levels = steady_ms() + config.levels_interval_ms;
            if (!encoder.write_levels() && !levels_failed) {
                levels_failed = true;
                std::fprintf(stderr, "synwave-encoderd: cannot write the levels file\n");
            }
            if (meter) {
                if (drawn != 0) {
                    std::fprintf(stderr, "\x1b[%zuA", drawn);  // back to the first line of the meter
                }
                const auto lines = encoder.meter_lines();
                for (const std::string& line : lines) {
                    std::fprintf(stderr, "\r%s\x1b[K\n", line.c_str());
                }
                drawn = lines.size();
            }
        }
        if (steady_ms() >= next_report) {
            next_report = steady_ms() + config.status_interval_ms;
            if (!encoder.write_status()) {
                std::fprintf(stderr, "synwave-encoderd: cannot write the status file\n");
            }
        }
    }
    encoder.write_status();
    encoder.write_levels();
    std::fprintf(stderr, "synwave-encoderd: stopped after %llu frames\n", static_cast<unsigned long long>(encoder.frames()));
    return 0;
}
