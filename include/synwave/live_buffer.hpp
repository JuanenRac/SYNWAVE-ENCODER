// =============================================================================
// SYNWAVE - include/synwave/live_buffer.hpp
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

#include "synwave/async_resampler.hpp"
#include "synwave/drift_loop.hpp"

namespace synwave::encoder::input {

// The buffer between a live source, which runs on its own clock, and the service, which takes audio on the clock of this
// computer. The level of the buffer is held at its target by resampling a few hundred parts per million faster or slower
// (at most 500), so that neither side ever has to drop or repeat audio while the two clocks differ. Stereo floats at 48 kHz.
class LiveBuffer {
public:
    static constexpr std::size_t kCapacityFrames = 48000 * 4;
    static constexpr unsigned kReadsPerUpdate = 4;  // 96 ms of 24 ms reads: the interval of the drift loop

    explicit LiveBuffer(unsigned target_ms)
        : target_(static_cast<double>(target_ms) * 48.0), loop_(static_cast<double>(target_ms)),
          resampler_(std::make_unique<AsyncResampler>(2, 48000.0, 48000.0, kCapacityFrames)) {}

    void push(const float* stereo, std::size_t frames) {
        const std::size_t taken = resampler_->push(stereo, frames);
        overflow_ += frames - taken;
    }

    // The next `frames` frames. False when they are not there yet: `out` is then silence and the buffer fills up to its
    // target before audio goes out again.
    bool read(std::size_t frames, std::vector<float>& out) {
        out.assign(frames * 2, 0.0F);
        double level = resampler_->waiting_frames();
        const double wanted = target_ + static_cast<double>(frames);
        if (!running_) {
            if (level < wanted) {
                return false;
            }
            running_ = true;
            drop_to(wanted);
            level = resampler_->waiting_frames();
        } else if (level > wanted + std::max(3.0 * target_, 24000.0)) {
            ++overruns_;  // far more than the loop can work off: an outage or a burst
            drop_to(wanted);
            level = resampler_->waiting_frames();
        }
        if (resampler_->available() < frames) {
            running_ = false;
            ++underruns_;
            loop_.reset(loop_.ppm());  // the clock difference that was learnt stays
            sum_ = 0.0;
            reads_ = 0;
            return false;
        }
        resampler_->read(out.data(), frames);
        sum_ += (level - static_cast<double>(frames)) / 48.0;
        if (++reads_ == kReadsPerUpdate) {
            resampler_->set_trim_ppm(loop_.update(sum_ / kReadsPerUpdate));
            sum_ = 0.0;
            reads_ = 0;
        }
        return true;
    }

    double level_ms() const { return resampler_->waiting_frames() / 48.0; }
    double ppm() const { return loop_.ppm(); }
    bool drift_alarm() const { return loop_.drift_alarm(); }
    std::size_t underruns() const { return underruns_; }
    std::size_t overruns() const { return overruns_; }
    std::size_t overflow_frames() const { return overflow_; }

private:
    void drop_to(double frames) {
        float scratch[2 * 480];
        while (resampler_->waiting_frames() >= frames + 480.0 && resampler_->read(scratch, 480) == 480) {
        }
    }

    double target_;
    DriftLoop loop_;
    std::unique_ptr<AsyncResampler> resampler_;
    double sum_ = 0.0;
    unsigned reads_ = 0;
    bool running_ = false;
    std::size_t underruns_ = 0;
    std::size_t overruns_ = 0;
    std::size_t overflow_ = 0;
};

}  // namespace synwave::encoder::input
