#include "wallflow/load_failures.hpp"

namespace wallflow {

LoadFailures::Next LoadFailures::count() {
    if (++in_a_row_ >= kMax) {
        stopped_ = true;
    }
    return stopped_ ? Next::Stop : Next::LoadAgain;
}

LoadFailures::Next LoadFailures::waiting_failed(bool was_loop_start) {
    if (was_loop_start) {
        shown_gone_ = true;
    }
    return count();
}

LoadFailures::Next LoadFailures::shown_failed() {
    return count();
}

void LoadFailures::switched() noexcept {
    in_a_row_ = 0;
    shown_gone_ = false;
    stopped_ = false;
}

void LoadFailures::retry() noexcept {
    in_a_row_ = 0;
    stopped_ = false;
}

}  // namespace wallflow
