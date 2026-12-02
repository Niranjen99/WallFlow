#include "wallflow/rotation.hpp"

#include <algorithm>

namespace wallflow {

void Rotation::start_video(double now, bool paused, double delay) {
    played_before_ = -std::max(0.0, delay);
    playing_since_.reset();
    if (!paused) {
        playing_since_ = now;
    }
}

void Rotation::set_paused(bool paused, double now) {
    if (paused && playing_since_) {
        played_before_ += std::max(0.0, now - *playing_since_);
        playing_since_.reset();
    } else if (!paused && !playing_since_) {
        playing_since_ = now;
    }
}

double Rotation::played(double now) const {
    return played_before_ + (playing_since_ ? std::max(0.0, now - *playing_since_) : 0.0);
}

bool Rotation::switch_at_loop_end(double now, double remaining) const {
    const double slack = wait_for_loop_end_ ? 0.0 : kLoopEndSlack;
    return interval_ && played(now) + std::max(0.0, remaining) + slack >= *interval_;
}

std::optional<double> Rotation::switch_before_loop_end(double now, double remaining,
                                                      double loop_length) const {
    if (!interval_ || wait_for_loop_end_ || keep_waiting_loaded(loop_length)) {
        return std::nullopt;
    }
    const double due = std::max(0.0, *interval_ - played(now));
    if (due >= remaining) {
        return std::nullopt;  // the loop ends first (or at the same moment): switch there
    }
    return due;
}

double Rotation::preload_delay(double remaining) {
    return std::max(0.0, remaining - kPreloadLead);
}

bool Rotation::keep_waiting_loaded(double loop_length) {
    // Unloading only pays off if the waiting player stays empty for a while: require at least
    // as long empty as it takes to get ready.
    return loop_length <= 2 * kPreloadLead;
}

bool Rotation::can_skip(bool rotating, std::size_t videos_in_folder) {
    return rotating && videos_in_folder >= 2;
}

}  // namespace wallflow
