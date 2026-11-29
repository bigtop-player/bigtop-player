// EventLog.cpp: an append-only text log with limits, so logging can never hurt the show:
// bounded disk use (size cut, file count), bounded rate (repeat counting, per-minute cap),
// and silence instead of an error when the disk refuses.
#include "bigtop/io/EventLog.h"

#include <algorithm>
#include <vector>

namespace bigtop::io {

namespace {
EventLog* g_log = nullptr;

// "bigtop-2026-12-29.log" is part 1, "bigtop-2026-12-29-3.log" part 3; the date sorts as text.
struct Part {
    juce::String date;
    int index = 1;
    juce::File file;
};

std::optional<Part> parsePart(const juce::File& f) {
    const auto name = f.getFileNameWithoutExtension();
    if (!name.startsWith("bigtop-") || !f.hasFileExtension("log")) return std::nullopt;
    const auto rest = name.substring(7);  // "YYYY-MM-DD" or "YYYY-MM-DD-N"
    if (rest.length() < 10) return std::nullopt;
    Part p{rest.substring(0, 10), 1, f};
    if (rest.length() > 11) p.index = rest.substring(11).getIntValue();
    return p;
}
}  // namespace

EventLog::EventLog(juce::File dir, std::function<juce::Time()> now) : dir_(std::move(dir)), now_(std::move(now)) {
    if (!dir_.isDirectory() && !dir_.createDirectory().wasOk()) writable_ = false;
}

void EventLog::write(const juce::String& line) {
    const auto t = now_();
    if (minuteStart_ == juce::Time() || (t - minuteStart_).inMilliseconds() >= 60'000) {
        minuteStart_ = t;
        linesThisMinute_ = 0;
        pausedNoted_ = false;
    }
    if (const auto it = repeats_.find(line); it != repeats_.end()) {
        if ((t - it->second.first).inMilliseconds() < kRepeatWindowMs) {
            ++it->second.count;
            return;
        }
        flushRepeats();  // the window is over: its count goes out before the line itself
    }
    if (linesThisMinute_ >= kMaxLinesPerMinute) {
        if (!pausedNoted_) append("log paused for this minute");
        pausedNoted_ = true;
        return;
    }
    append(line);
    ++linesThisMinute_;
    repeats_[line] = Repeat{t, 0};
    if (repeats_.size() > 256) flushRepeats();  // many different lines: forget the expired ones
}

void EventLog::flushRepeats() {
    const auto t = now_();
    for (auto it = repeats_.begin(); it != repeats_.end();) {
        if ((t - it->second.first).inMilliseconds() < kRepeatWindowMs) {
            ++it;
            continue;
        }
        if (it->second.count > 0) append(it->first + " (repeated " + juce::String(it->second.count) + " times)");
        it = repeats_.erase(it);
    }
}

void EventLog::append(const juce::String& text) {
    const auto t = now_();
    const auto line = t.formatted("%H:%M:%S") + "." + juce::String(t.getMilliseconds()).paddedLeft('0', 3) + " " + text + "\n";
    const auto file = currentFile(static_cast<int64_t>(line.getNumBytesAsUTF8()));
    juce::FileOutputStream out(file);
    if (!out.openedOk() || !out.writeText(line, false, false, nullptr)) {
        writable_ = false;
        return;
    }
    out.flush();
    writable_ = out.getStatus().wasOk();
}

juce::File EventLog::currentFile(int64_t incoming) {
    const auto date = now_().formatted("%Y-%m-%d");
    if (date != date_) {  // first write or a new day: find where that day's files stand (once, not per line)
        date_ = date;
        index_ = 1;
        for (const auto& f : dir_.findChildFiles(juce::File::findFiles, false, "bigtop-" + date + "*.log"))
            if (const auto p = parsePart(f); p && p->date == date) index_ = std::max(index_, p->index);
    }
    const auto name = [&](int i) { return dir_.getChildFile("bigtop-" + date + (i == 1 ? "" : "-" + juce::String(i)) + ".log"); };
    auto file = name(index_);
    const auto size = file.getSize();
    if (size > 0 && size + incoming > kMaxBytes) file = name(++index_);
    if (!file.existsAsFile()) prune();
    return file;
}

void EventLog::prune() {
    std::vector<Part> parts;
    for (const auto& f : dir_.findChildFiles(juce::File::findFiles, false, "bigtop-*.log"))
        if (auto p = parsePart(f)) parts.push_back(*p);
    // One slot for the file about to be started.
    if (static_cast<int>(parts.size()) < kMaxFiles) return;
    std::sort(parts.begin(), parts.end(), [](const Part& a, const Part& b) { return a.date != b.date ? a.date < b.date : a.index < b.index; });
    for (size_t i = 0; i + static_cast<size_t>(kMaxFiles) - 1 < parts.size(); ++i) parts[i].file.deleteFile();
}

EventLog* eventLog() { return g_log; }

void setEventLog(EventLog* log) { g_log = log; }

void logEvent(const juce::String& line) {
    if (g_log != nullptr) g_log->write(line);
}

}  // namespace bigtop::io
