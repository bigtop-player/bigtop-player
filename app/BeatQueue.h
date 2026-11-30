/// @file BeatQueue.h
/// @brief The beat analysis queue: one worker thread runs one file at a time, only while the
///        session says so (Edit mode, beat detection on, the helper there), and hands each
///        result back on the message thread.
#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <thread>

#include "bigtop/Show.h"
#include "bigtop/io/BeatAnalysis.h"

namespace bigtop::app {

/// @brief Where a file's beat analysis stands, as the editor shows it.
enum class BeatState {
    Off,          ///< @brief Beat detection is switched off in Settings.
    Unavailable,  ///< @brief This build has no helper or no model.
    Waiting,      ///< @brief Not analysed yet (queued, or waiting for Edit mode).
    Analysing,    ///< @brief The helper runs on it now.
    Done,         ///< @brief The file has a grid with beats.
    NoneFound,    ///< @brief Analysed, and no beats were found.
    Failed,       ///< @brief The analysis failed; not tried again in this session.
};

/// @brief One correction of a file's beat grid, raised by the waveform's menu.
struct BeatEditRequest {
    /// @brief What to do.
    enum Kind {
        BarStartsHere,   ///< @brief A bar starts on `beat`, as long as the bar before it.
        BarsOfN,         ///< @brief Bars of `n` beats from `beat` on.
        ClearToNextBar,  ///< @brief Remove the beats from `beat` to the next bar (a pause in the music).
        UndoBarChanges,  ///< @brief Drop the hand-set bars; the model's downbeats are back.
        AnalyseAgain,    ///< @brief Throw the grid away and analyse the file again.
    } kind;  ///< @brief The correction.
    size_t beat = 0;  ///< @brief Index into the grid's beats (unused by UndoBarChanges and AnalyseAgain).
    int n = 4;        ///< @brief Beats per bar for BarsOfN.
};

/// @brief Analyses files one at a time on its own thread.
/// @note Every member is for the message thread. The runner runs on the worker thread, with no
///       lock of the queue held, so it may take as long as it likes and is stopped only by its
///       cancel flag.
class BeatQueue {
public:
    /// @brief Analyses one file; called on the worker thread.
    /// The flag turns true when the run must stop (leaving Edit mode, another show, quit);
    /// the runner must then return within about a second.
    using Runner = std::function<io::AnalysisResult(FileId, const std::atomic<bool>& cancel)>;

    /// @brief Starts the worker thread, inactive and with nothing queued.
    /// @param run Analyses one file.
    /// @param done Gets every result that was not cancelled, on the message thread; never after
    ///        clear() for a file queued before it, and never after the queue is gone.
    BeatQueue(Runner run, std::function<void(FileId, io::AnalysisResult)> done);

    /// @brief Cancels the running file and joins the worker (within about a second).
    ~BeatQueue();

    BeatQueue(const BeatQueue&) = delete;
    BeatQueue& operator=(const BeatQueue&) = delete;

    /// @brief Lets the queue run, or stops it.
    /// @param active True only in Edit mode with beat detection on and the helper there. False
    ///        cancels the running file and waits (at most 1 s) for it to stop; it goes back to the
    ///        front of the queue and runs again once active.
    void setActive(bool active);

    /// @brief Queues a file.
    /// @param id The file. Ignored when it is queued, running, or failed in this session.
    void enqueue(FileId id);

    /// @brief Forgets one file (its audio is about to be replaced): cancels it if it runs and waits
    ///        (at most 1 s) for it to stop, takes it off the queue, drops its failure and any result
    ///        of it not yet handed back. Queue it again once the new audio is there.
    /// @param id The file.
    void forget(FileId id);

    /// @brief Drops everything (another show): the queue, the failures and the results not yet
    ///        handed back; cancels the running file and returns within 1 s.
    void clear();

    /// @brief Where a file stands in this queue.
    /// @param id The file.
    /// @return Analysing, Waiting (queued, or never seen), Failed, or Done / NoneFound for a
    ///         result handed back since the last clear().
    BeatState state(FileId id) const;

private:
    void work();
    void stopRunning(std::unique_lock<std::mutex>& lock);
    uint64_t fileGeneration(FileId id) const;  // with the lock held

    Runner run_;
    std::function<void(FileId, io::AnalysisResult)> done_;
    mutable std::mutex mutex_;
    std::condition_variable wake_;     // the worker waits here for work, the message thread for a stop
    std::deque<FileId> queue_;
    std::optional<FileId> running_;
    std::set<FileId> failed_;
    std::map<FileId, BeatState> finished_;
    bool active_ = false;
    bool quit_ = false;
    uint64_t generation_ = 0;          // bumped by clear(): older results are dropped
    std::map<FileId, uint64_t> fileGenerations_;  // bumped by forget(): that file's older results are dropped
    std::atomic<bool> cancel_{false};  // the running file's flag
    // Results reach the message thread by callAsync; they act only while this lives.
    std::shared_ptr<int> alive_ = std::make_shared<int>(0);
    std::thread worker_;               // last: started once everything above exists
};

}  // namespace bigtop::app
