#pragma once

namespace wallflow {

// Keeps the video engine from retrying broken or deleted videos forever.
//
// Why it exists (v0.5.3 bug): the video on screen was deleted. Its loop restart opens the file
// again, which failed at once, and the engine answered every failure by loading the same loop
// start again: thousands of failed loads a second, one CPU core busy, the picture frozen.
//
// Rules:
// - If the loop start of the video on screen fails to load, that file is gone (or broken): the
//   loop cannot restart, so what comes next must be another video (must_switch()).
// - At most kMax failed loads in a row. Then stop loading anything (stopped()) and hold the
//   last frame, until retry() (the folder or the settings changed) or a switch succeeds.
// - A successful switch to another video starts the count again.
class LoadFailures {
public:
    static constexpr int kMax = 10;

    enum class Next {
        LoadAgain,  // load something else (the next video)
        Stop,       // too many failures in a row: load nothing more for now
    };

    // The waiting player could not load. `was_loop_start`: it held the loop start of the video
    // on screen (not the next video).
    Next waiting_failed(bool was_loop_start);

    // The player on screen could not load its video (the first one, or after a failed one).
    Next shown_failed();

    // There is nothing to switch to (no other video), but the video on screen cannot loop.
    void stop() noexcept { stopped_ = true; }

    // Another video is now on screen.
    void switched() noexcept;

    // Something changed that may help (files added, settings changed): try again. Keeps
    // must_switch(): the file on screen is still gone.
    void retry() noexcept;

    [[nodiscard]] bool must_switch() const noexcept { return shown_gone_; }
    [[nodiscard]] bool stopped() const noexcept { return stopped_; }
    [[nodiscard]] int in_a_row() const noexcept { return in_a_row_; }

private:
    Next count();

    int in_a_row_ = 0;
    bool shown_gone_ = false;
    bool stopped_ = false;
};

}  // namespace wallflow
