// MarkerExport.cpp: the Reaper region/marker CSV that Onyx turns into timecode cuelists.
// Written with HH:MM:SS:FF times; read leniently, since Reaper writes whatever time format its
// ruler shows (timecode, h:m:s or seconds).
#include "bigtop/MarkerExport.h"
#include "bigtop/Text.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <optional>

#include "bigtop/ShowEdits.h"
#include "bigtop/Timecode.h"

namespace bigtop {

namespace {

std::string tcText(const Timecode& t) {
    char buf[16];
    std::snprintf(buf, sizeof buf, "%02d:%02d:%02d:%02d", t.h, t.m, t.s, t.f);
    return buf;
}

// A CSV field: quoted when it holds a comma, a quote or a line break; quotes doubled.
std::string field(const std::string& s) {
    if (s.find_first_of(",\"\r\n") == std::string::npos) return s;
    std::string out = "\"";
    for (const char c : s) {
        if (c == '"') out += '"';
        out += c;
    }
    return out + "\"";
}

// Splits one CSV line into fields ("" inside quotes is a quote).
std::vector<std::string> splitCsv(std::string_view line) {
    std::vector<std::string> out(1);
    bool quoted = false;
    for (size_t i = 0; i < line.size(); ++i) {
        const char c = line[i];
        if (quoted) {
            if (c == '"' && i + 1 < line.size() && line[i + 1] == '"') {
                out.back() += '"';
                ++i;
            } else if (c == '"') {
                quoted = false;
            } else {
                out.back() += c;
            }
        } else if (c == '"') {
            quoted = true;
        } else if (c == ',') {
            out.emplace_back();
        } else {
            out.back() += c;
        }
    }
    return out;
}

std::optional<double> parseNumber(std::string_view s) {
    double v = 0.0;
    const auto [end, ec] = std::from_chars(s.data(), s.data() + s.size(), v);
    if (ec != std::errc() || end != s.data() + s.size() || !std::isfinite(v) || v < 0.0) return std::nullopt;
    return v;
}

struct Time {
    double seconds = 0.0;
    bool timecode = false;  // HH:MM:SS:FF, as opposed to seconds or h:m:s
};

// "01:00:05:00" (timecode), "1:05.5" or "0:01:05.5" (h:m:s), "95" (seconds).
std::optional<Time> parseTime(const std::string& text, int fps) {
    std::vector<std::string_view> parts;
    std::string_view rest(text);
    for (size_t at; (at = rest.find(':')) != std::string_view::npos; rest.remove_prefix(at + 1)) parts.push_back(rest.substr(0, at));
    parts.push_back(rest);
    if (parts.empty() || parts.size() > 4) return std::nullopt;
    std::vector<double> v;
    for (const auto p : parts) {
        const auto n = parseNumber(p);
        if (!n) return std::nullopt;
        v.push_back(*n);
    }
    if (v.size() == 4) {
        if (fps <= 0 || v[3] >= fps) return std::nullopt;
        return Time{((v[0] * 60.0 + v[1]) * 60.0 + v[2]) + v[3] / fps, true};
    }
    double s = 0.0;
    for (const double x : v) s = s * 60.0 + x;
    return Time{s, false};
}

double tcSeconds(const Timecode& t, int fps) { return (t.h * 60.0 + t.m) * 60.0 + t.s + (fps > 0 ? static_cast<double>(t.f) / fps : 0.0); }

}  // namespace

std::string onyxMarkerCsv(const Show& show, const std::function<double(FileId)>& fileSeconds) {
    std::string out = "#,Name,Start,End,Length\n";
    const int fps = show.settings.timecodeFps;
    int region = 0, marker = 0;
    for (const Step& st : show.steps) {
        if (!st.sound || !st.sound->timecodeStart) continue;
        const Sound& s = *st.sound;
        const auto file = std::find_if(show.files.begin(), show.files.end(), [&](const AudioFile& f) { return f.id == s.file; });
        if (file == show.files.end()) continue;
        const double end = s.endSeconds ? *s.endSeconds : fileSeconds(s.file);
        std::vector<const Marker*> inside;
        for (const auto& m : file->markers)
            if (m.seconds >= s.startSeconds && m.seconds <= end) inside.push_back(&m);
        if (inside.empty() || end <= s.startSeconds) continue;
        const Timecode start = *s.timecodeStart;
        out += "R" + std::to_string(++region) + "," + field(st.name) + "," + tcText(timecodeAt(start, 0.0, fps)) + "," +
               tcText(timecodeAt(start, end - s.startSeconds, fps)) + "," + tcText(timecodeAt({}, end - s.startSeconds, fps)) + "\n";
        for (const Marker* m : inside)
            out += "M" + std::to_string(++marker) + "," + field(m->label) + "," + tcText(timecodeAt(start, m->seconds - s.startSeconds, fps)) + ",,\n";
    }
    return out;
}

MarkerImport importMarkerCsv(std::string_view csv, const Step& step, double fileSeconds, int fps) {
    MarkerImport out;
    const Sound* sound = step.sound ? &*step.sound : nullptr;
    struct Row {
        bool region = false;
        std::string name;
        Time time;
    };
    // First every row, so the step's own region can be chosen before anything is imported.
    std::vector<Row> rows;
    int line = 0;
    while (!csv.empty()) {
        const auto nl = csv.find('\n');
        std::string_view text = csv.substr(0, nl);
        csv.remove_prefix(nl == std::string_view::npos ? csv.size() : nl + 1);
        ++line;
        if (!text.empty() && text.back() == '\r') text.remove_suffix(1);
        if (text.empty()) continue;
        const auto f = splitCsv(text);
        if (f.size() >= 3 && f[0] == "#") continue;  // the header
        if (f.size() < 3 || f[0].empty() || (f[0][0] != 'M' && f[0][0] != 'R'))
            return {{}, 0, msg("Line %1 is not a marker list row", {std::to_string(line)})};
        const auto t = parseTime(f[2], fps);
        if (!t) return {{}, 0, msg("Line %1: cannot read the time \"%2\"", {std::to_string(line), f[2]})};
        rows.push_back({f[0][0] == 'R', f[1], *t});
    }
    if (rows.empty()) return {{}, 0, msg("No markers found")};

    // A whole-show list has one region per step: take the step's own, found by its timecode
    // start (within half a frame) or else by its name; a list with one region is that region.
    std::vector<size_t> regions;
    for (size_t r = 0; r < rows.size(); ++r)
        if (rows[r].region) regions.push_back(r);
    std::optional<size_t> mine;
    if (sound != nullptr && sound->timecodeStart) {
        const double tc = tcSeconds(*sound->timecodeStart, fps);
        for (const size_t r : regions)
            if (std::abs(rows[r].time.seconds - tc) <= 0.5 / std::max(fps, 1)) mine = r;
    }
    if (!mine)
        for (const size_t r : regions)
            if (rows[r].name == step.name) mine = r;
    if (!mine && regions.size() == 1) mine = regions[0];

    const double startPoint = sound != nullptr ? sound->startSeconds : 0.0;
    std::optional<size_t> current;  // the region the following markers belong to
    for (size_t r = 0; r < rows.size(); ++r) {
        const Row& row = rows[r];
        if (row.region) {
            current = r;
            continue;
        }
        double pos = row.time.seconds;
        if (current) {
            if (current != mine) {  // another step's markers
                ++out.skipped;
                continue;
            }
            pos = startPoint + (row.time.seconds - rows[*current].time.seconds);  // counted from its region's start
        } else if (row.time.timecode && sound != nullptr && sound->timecodeStart) {
            pos = startPoint + (row.time.seconds - tcSeconds(*sound->timecodeStart, fps));
        }
        if (pos < 0.0 || pos > fileSeconds) {
            ++out.skipped;
            continue;
        }
        out.markers.push_back({pos, row.name});
    }
    return out;
}

int mergeMarkers(AudioFile& file, const std::vector<Marker>& markers) {
    int added = 0;
    for (const auto& m : markers) {
        const bool there = std::any_of(file.markers.begin(), file.markers.end(), [&](const Marker& x) {
            return x.label == m.label && std::abs(x.seconds - m.seconds) <= 0.010;
        });
        if (there) continue;
        // The positions are already inside the file; addMarker keeps the time order.
        addMarker(file, m.seconds, m.label, std::max(m.seconds, 0.0));
        ++added;
    }
    return added;
}

}  // namespace bigtop
