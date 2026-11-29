/// @file EventLog.h
/// @brief The app's event log: one file per day, rotated, with repeats counted and a rate cap.
#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <optional>

#include <juce_core/juce_core.h>

namespace bigtop::io {

/// @brief Writes timestamped lines to bigtop-YYYY-MM-DD.log files in one folder.
///
/// Built so a misbehaving show can never fill the disk or slow the app: a file is cut at
/// kMaxBytes (the next is bigtop-YYYY-MM-DD-2.log, and so on), only the newest kMaxFiles
/// are kept, a line repeated within kRepeatWindowMs is counted instead of written, and
/// past kMaxLinesPerMinute lines in one minute the log pauses with one note until the
/// minute is over. A folder that cannot be written makes the log quiet, never an error.
/// @note Message thread only: it does file I/O and must never run on the audio thread.
class EventLog {
public:
    static constexpr int64_t kMaxBytes = 1'000'000;    ///< @brief A file is cut past this size.
    static constexpr int kMaxFiles = 10;               ///< @brief Log files kept; older ones are deleted.
    static constexpr int kRepeatWindowMs = 10'000;     ///< @brief Same line again within this is only counted.
    static constexpr int kMaxLinesPerMinute = 200;     ///< @brief Lines written per minute at most.

    /// @brief Opens the log in a folder, created if missing.
    /// @param dir The logs folder.
    /// @param now The clock; the app passes juce::Time::getCurrentTime, tests a fake one.
    EventLog(juce::File dir, std::function<juce::Time()> now);

    /// @brief Writes one line, or counts it as a repeat, or drops it past the rate cap.
    /// @param line The text; written after "HH:MM:SS.mmm ".
    void write(const juce::String& line);

    /// @brief Writes "(repeated n times)" for repeats whose window has ended; call once a second.
    void flushRepeats();

    /// @brief Whether the last write reached the disk.
    /// @return False once a write failed (folder missing, read-only, disk full).
    bool writable() const { return writable_; }

    /// @brief The folder the log writes to.
    /// @return The folder given to the constructor.
    const juce::File& folder() const { return dir_; }

private:
    struct Repeat {
        juce::Time first;
        int count = 0;
    };
    void append(const juce::String& text);
    juce::File currentFile(int64_t incoming);
    void prune();

    juce::File dir_;
    std::function<juce::Time()> now_;
    bool writable_ = true;
    std::map<juce::String, Repeat> repeats_;
    juce::Time minuteStart_;
    int linesThisMinute_ = 0;
    bool pausedNoted_ = false;
    juce::String date_;  // the day index_ belongs to
    int index_ = 1;      // the part of that day's log being written
};

/// @brief The app's log, or nullptr when none is open (tests, screenshots).
/// @return The log set by setEventLog().
EventLog* eventLog();

/// @brief Makes a log the app's log.
/// @param log The log, or nullptr to stop logging; the caller keeps ownership.
void setEventLog(EventLog* log);

/// @brief Writes a line to the app's log, if one is open.
/// @param line The text.
/// @note Message thread only.
void logEvent(const juce::String& line);

}  // namespace bigtop::io
