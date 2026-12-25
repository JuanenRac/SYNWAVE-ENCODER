// =============================================================================
// SYNWAVE - include/synwave/pipe_process.hpp
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#ifndef _WIN32
#include <cerrno>
#include <csignal>
#include <fcntl.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace synwave::encoder::io {

// A program of the user run as a process of its own, with bytes written to its standard input and read from its standard
// output without ever blocking. The command is handed to /bin/sh, so only the operator of the machine should be able to write
// it. Linux only: on other systems start() says so.
class PipeProcess {
public:
    PipeProcess() = default;
    PipeProcess(const PipeProcess&) = delete;
    PipeProcess& operator=(const PipeProcess&) = delete;
    ~PipeProcess() { stop(); }

#ifdef _WIN32
    std::string start(const std::string&, const std::string&) { return "running a program with a pipe needs Linux"; }
    bool running() const { return false; }
    std::size_t write(const std::uint8_t*, std::size_t) { return 0; }
    void read(std::vector<std::uint8_t>&, std::size_t) {}
    void stop() {}
#else
    // Runs `command` in `directory`. An empty string on success; a command that does not exist is only seen when it ends.
    std::string start(const std::string& command, const std::string& directory) {
        stop();
        if (command.empty()) {
            return "the command is empty";
        }
        int in[2] = {-1, -1};
        int out[2] = {-1, -1};
        if (pipe(in) != 0) {
            return "no pipe can be made";
        }
        if (pipe(out) != 0) {
            close(in[0]);
            close(in[1]);
            return "no pipe can be made";
        }
        std::signal(SIGPIPE, SIG_IGN);  // a program that ends must not end the service
        const pid_t child = fork();
        if (child == 0) {
            setpgid(0, 0);
            dup2(in[0], 0);
            dup2(out[1], 1);
            for (int fd = 3; fd < 1024; ++fd) {  // no socket or output file of the service goes to the program
                close(fd);
            }
            std::signal(SIGPIPE, SIG_DFL);
            if (!directory.empty() && chdir(directory.c_str()) != 0) {
                _exit(127);
            }
            execl("/bin/sh", "sh", "-c", command.c_str(), static_cast<char*>(nullptr));
            _exit(127);
        }
        close(in[0]);
        close(out[1]);
        if (child < 0) {
            close(in[1]);
            close(out[0]);
            return "the program could not be started";
        }
        setpgid(child, child);
        child_ = child;
        to_ = in[1];
        from_ = out[0];
        fcntl(to_, F_SETFL, fcntl(to_, F_GETFL, 0) | O_NONBLOCK);
        fcntl(from_, F_SETFL, fcntl(from_, F_GETFL, 0) | O_NONBLOCK);
#ifdef F_SETPIPE_SZ
        // Some seconds of audio instead of a third of one: a service that comes late on a loaded computer does not hold the
        // program back, and a sound card behind it does not overrun. The system may refuse it; the small pipe then stays.
        fcntl(from_, F_SETPIPE_SZ, 1 << 20);
#endif
        return std::string();
    }

    // False before start(), after stop() and once the program has closed its output.
    bool running() const { return from_ >= 0; }

    // Gives the program as much as it takes now; returns the number of bytes taken.
    std::size_t write(const std::uint8_t* data, std::size_t size) {
        std::size_t done = 0;
        while (to_ >= 0 && done < size) {
            const ssize_t n = ::write(to_, data + done, size - done);
            if (n > 0) {
                done += static_cast<std::size_t>(n);
            } else {
                if (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) {
                    close(to_);
                    to_ = -1;
                }
                break;
            }
        }
        return done;
    }

    // Appends what the program has written, while `out` holds less than `limit` bytes.
    void read(std::vector<std::uint8_t>& out, std::size_t limit) {
        std::uint8_t buffer[4096];
        while (from_ >= 0 && out.size() < limit) {
            const ssize_t n = ::read(from_, buffer, sizeof buffer);
            if (n > 0) {
                out.insert(out.end(), buffer, buffer + n);
                continue;
            }
            if (n == 0 || (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)) {
                close(from_);
                from_ = -1;
            }
            break;
        }
    }

    // Closes the pipes and ends the program and what it started.
    void stop() {
        if (to_ >= 0) {
            close(to_);
            to_ = -1;
        }
        if (from_ >= 0) {
            close(from_);
            from_ = -1;
        }
        if (child_ <= 0) {
            return;
        }
        int status = 0;
        for (int i = 0; i < 50; ++i) {  // half a second to end by itself
            if (waitpid(child_, &status, WNOHANG) != 0) {
                kill(-child_, SIGKILL);  // what the shell may have left behind
                child_ = -1;
                return;
            }
            usleep(10000);
        }
        kill(-child_, SIGKILL);
        waitpid(child_, &status, 0);
        child_ = -1;
    }

private:
    pid_t child_ = -1;
    int to_ = -1;
    int from_ = -1;
#endif
};

}  // namespace synwave::encoder::io
