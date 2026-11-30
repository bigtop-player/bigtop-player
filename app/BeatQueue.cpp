// BeatQueue.cpp: one worker thread, one file at a time. The lock guards only the queue's own
// fields; the runner always runs without it, so a long or hung helper never blocks the UI.
#include "BeatQueue.h"

#include <algorithm>
#include <chrono>
#include <utility>

#include <juce_events/juce_events.h>

namespace bigtop::app {

namespace {
// A stop waits this long for the runner; the helper is killed within a second of its flag.
constexpr auto kStopWait = std::chrono::milliseconds(1000);
}  // namespace

BeatQueue::BeatQueue(Runner run, std::function<void(FileId, io::AnalysisResult)> done)
    : run_(std::move(run)), done_(std::move(done)), worker_([this] { work(); }) {}

BeatQueue::~BeatQueue() {
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        quit_ = true;
        cancel_ = true;
    }
    wake_.notify_all();
    worker_.join();
}

void BeatQueue::stopRunning(std::unique_lock<std::mutex>& lock) {
    if (!running_) return;
    const FileId id = *running_;
    cancel_ = true;
    // Waiting releases the lock, so the worker can finish and say so; it may start the next file
    // at once, so the wait is for this one. Past the limit the run is left to end on its own: its
    // result is cancelled and dropped either way.
    wake_.wait_for(lock, kStopWait, [this, id] { return running_ != id; });
}

void BeatQueue::setActive(bool active) {
    std::unique_lock<std::mutex> lock(mutex_);
    active_ = active;
    if (!active) stopRunning(lock);  // the worker puts the file back at the front
    lock.unlock();
    wake_.notify_all();
}

void BeatQueue::enqueue(FileId id) {
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        if (failed_.contains(id) || running_ == id || std::find(queue_.begin(), queue_.end(), id) != queue_.end()) return;
        finished_.erase(id);
        queue_.push_back(id);
    }
    wake_.notify_all();
}

void BeatQueue::forget(FileId id) {
    std::unique_lock<std::mutex> lock(mutex_);
    ++fileGenerations_[id];  // the running run is not put back, and a result already posted is dropped
    std::erase(queue_, id);
    failed_.erase(id);
    finished_.erase(id);
    if (running_ == id) stopRunning(lock);
}

uint64_t BeatQueue::fileGeneration(FileId id) const {
    const auto it = fileGenerations_.find(id);
    return it != fileGenerations_.end() ? it->second : 0;
}

void BeatQueue::clear() {
    std::unique_lock<std::mutex> lock(mutex_);
    ++generation_;  // the running file is not put back, and results already posted are dropped
    queue_.clear();
    failed_.clear();
    finished_.clear();
    stopRunning(lock);
}

BeatState BeatQueue::state(FileId id) const {
    const std::lock_guard<std::mutex> lock(mutex_);
    if (running_ == id) return BeatState::Analysing;
    if (failed_.contains(id)) return BeatState::Failed;
    if (const auto it = finished_.find(id); it != finished_.end()) return it->second;
    return BeatState::Waiting;
}

void BeatQueue::work() {
    std::unique_lock<std::mutex> lock(mutex_);
    for (;;) {
        wake_.wait(lock, [this] { return quit_ || (active_ && !queue_.empty()); });
        if (quit_) return;
        const FileId id = queue_.front();
        queue_.pop_front();
        running_ = id;
        cancel_ = false;
        const uint64_t generation = generation_;
        const uint64_t fileGen = fileGeneration(id);
        lock.unlock();
        auto result = run_(id, cancel_);
        lock.lock();
        running_.reset();
        const bool cancelled = cancel_.load();
        const bool current = generation == generation_ && fileGen == fileGeneration(id);
        if (cancelled && current && !quit_)
            queue_.push_front(id);  // left Edit mode: it runs again first when Edit mode returns
        wake_.notify_all();         // a stop waiting in stopRunning()
        if (cancelled || !current) continue;
        if (!result.ok) failed_.insert(id);
        else finished_[id] = result.beats.beats.empty() ? BeatState::NoneFound : BeatState::Done;
        juce::MessageManager::callAsync([this, alive = std::weak_ptr<int>(alive_), id, generation, fileGen, result = std::move(result)] {
            if (alive.lock() == nullptr) return;  // the queue is gone (quit)
            {
                const std::lock_guard<std::mutex> guard(mutex_);
                if (generation != generation_ || fileGen != fileGeneration(id)) return;  // another show, or new audio, since
            }
            done_(id, result);
        });
    }
}

}  // namespace bigtop::app
