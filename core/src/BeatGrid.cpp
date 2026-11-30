// BeatGrid.cpp - chunking and peak picking of the beat model's output, the hand edits of a
// BeatGrid, and snap. Pure maths on the control thread.
#include "bigtop/BeatGrid.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace bigtop {
namespace {

constexpr double kSameBeat = 1e-6;  // seconds: a stored time this close to a beat is that beat

// Index of the beat at `t`, or -1 when no beat is there (a cleared beat).
int64_t beatIndexAt(const std::vector<double>& beats, double t) {
    auto it = std::lower_bound(beats.begin(), beats.end(), t - kSameBeat);
    if (it == beats.end() || *it > t + kSameBeat) return -1;
    return it - beats.begin();
}

// Peak frames of one logit curve: the maximum of the 7 frames around it and above 0, with
// neighbouring peak frames merged to their mean (beat_this's deduplicate_peaks, width 1).
std::vector<double> peakFrames(std::span<const float> x) {
    const auto n = static_cast<int64_t>(x.size());
    std::vector<double> out;
    double p = 0;
    int64_t count = 0;
    for (int64_t i = 0; i < n; ++i) {
        if (!(x[static_cast<size_t>(i)] > 0)) continue;
        bool isMax = true;
        for (int64_t k = std::max<int64_t>(0, i - 3); k <= std::min(n - 1, i + 3) && isMax; ++k)
            isMax = x[static_cast<size_t>(k)] <= x[static_cast<size_t>(i)];
        if (!isMax) continue;
        if (count == 0) {
            p = static_cast<double>(i);
            count = 1;
        } else if (static_cast<double>(i) - p <= 1) {
            ++count;
            p += (static_cast<double>(i) - p) / static_cast<double>(count);
        } else {
            out.push_back(p);
            p = static_cast<double>(i);
            count = 1;
        }
    }
    if (count > 0) out.push_back(p);
    return out;
}

// Beat indices that start a bar, with the bar length from there (hand bars on cleared beats dropped,
// two on one beat: the later one wins).
struct Start { size_t index; int n; };
std::vector<Start> handStarts(const BeatGrid& g) {
    std::vector<HandBar> sorted = g.handBars;
    std::stable_sort(sorted.begin(), sorted.end(), [](const HandBar& a, const HandBar& b) { return a.at < b.at; });
    std::vector<Start> out;
    for (const HandBar& h : sorted) {
        const int64_t i = beatIndexAt(g.beats, h.at);
        if (i < 0 || h.beatsPerBar < 2 || h.beatsPerBar > 7) continue;
        if (!out.empty() && out.back().index == static_cast<size_t>(i)) out.back().n = h.beatsPerBar;
        else out.push_back({static_cast<size_t>(i), h.beatsPerBar});
    }
    return out;
}

// Downbeats as beat indices (times that are no beat are dropped).
std::vector<size_t> downbeatIndices(const BeatGrid& g) {
    std::vector<size_t> out;
    for (double d : downbeats(g)) {
        const int64_t i = beatIndexAt(g.beats, d);
        if (i >= 0) out.push_back(static_cast<size_t>(i));
    }
    return out;
}

}  // namespace

std::vector<FrameChunk> chunkFrames(int64_t frames, int64_t chunk, int64_t border) {
    std::vector<FrameChunk> out;
    if (frames <= 0) return out;
    // The model sees `border` frames of silence on both sides, so work in those padded frames.
    const int64_t total = frames + 2 * border;
    std::vector<int64_t> starts;
    if (total > chunk) {
        for (int64_t s = 0; s < total - 2 * border; s += chunk - 2 * border) starts.push_back(s);
        starts.back() = total - chunk;  // the last chunk is a full one, moved left to end at the file's end
    } else {
        starts.push_back(0);
    }
    int64_t keptUntil = border;  // padded frame; the earlier chunk wins where two overlap
    for (int64_t s : starts) {
        const int64_t n = std::min(chunk, total - s);
        const int64_t begin = std::max(s + border, keptUntil);
        out.push_back({s - border, n, begin - s, n - border});
        keptUntil = s + n - border;
    }
    return out;
}

Beats pickPeaks(std::span<const float> beat, std::span<const float> downbeat, double fps) {
    Beats r;
    for (double f : peakFrames(beat)) r.beats.push_back(f / fps);
    for (double f : peakFrames(downbeat)) r.downbeats.push_back(f / fps);
    if (!r.beats.empty()) {
        for (double& d : r.downbeats) {
            double best = r.beats.front();
            for (double b : r.beats)
                if (std::abs(b - d) < std::abs(best - d)) best = b;  // first one wins a tie, as numpy's argmin
            d = best;
        }
    }
    std::sort(r.downbeats.begin(), r.downbeats.end());
    r.downbeats.erase(std::unique(r.downbeats.begin(), r.downbeats.end()), r.downbeats.end());
    return r;
}

std::vector<double> downbeats(const BeatGrid& g) {
    const std::vector<Start> hand = handStarts(g);
    std::vector<double> out;
    // The model's downbeats count until the first hand bar.
    const double firstHand = hand.empty() ? 0.0 : g.beats[hand.front().index];
    for (double d : g.modelDownbeats) {
        if (!hand.empty() && d > firstHand - kSameBeat) break;
        out.push_back(d);
    }
    for (size_t k = 0; k < hand.size(); ++k) {
        const size_t end = k + 1 < hand.size() ? hand[k + 1].index : g.beats.size();
        for (size_t j = hand[k].index; j < end; j += static_cast<size_t>(hand[k].n)) out.push_back(g.beats[j]);
    }
    return out;
}

void barsOfN(BeatGrid& g, size_t beatIndex, int n) {
    if (beatIndex >= g.beats.size() || n < 2 || n > 7) return;
    const double at = g.beats[beatIndex];
    std::erase_if(g.handBars, [&](const HandBar& h) { return std::abs(h.at - at) <= kSameBeat; });
    g.handBars.push_back({at, n});
    std::sort(g.handBars.begin(), g.handBars.end(), [](const HandBar& a, const HandBar& b) { return a.at < b.at; });
}

void barStartsHere(BeatGrid& g, size_t beatIndex) {
    if (beatIndex >= g.beats.size()) return;
    const std::vector<size_t> d = downbeatIndices(g);
    // d0: start of the bar the beat is in; the bar before that one gives the length.
    const auto above = std::upper_bound(d.begin(), d.end(), beatIndex);
    int n = 4;
    if (above != d.begin()) {
        const size_t d0 = *(above - 1);
        const size_t end = d0 == beatIndex ? beatIndex : d0;  // a beat that starts a bar: the bar before it
        const auto cur = std::lower_bound(d.begin(), d.end(), end);
        if (cur != d.begin()) {
            const size_t len = end - *(cur - 1);
            if (len >= 2 && len <= 7) n = static_cast<int>(len);
        }
    }
    barsOfN(g, beatIndex, n);
}

void clearBeats(BeatGrid& g, size_t beatIndex) {
    if (beatIndex >= g.beats.size()) return;
    const std::vector<size_t> d = downbeatIndices(g);
    const auto next = std::upper_bound(d.begin(), d.end(), beatIndex);
    const size_t stop = next == d.end() ? g.beats.size() : *next;  // first beat that stays
    // The bar in force before the gap: from the downbeat at or before beatIndex to the one after the gap.
    int n = 4;
    if (next != d.end() && next != d.begin()) {
        const size_t len = stop - *(next - 1);
        if (len >= 2 && len <= 7) n = static_cast<int>(len);
    }
    const double from = g.beats[beatIndex];
    const double to = g.beats[stop - 1];
    const auto inside = [&](double t) { return t >= from - kSameBeat && t <= to + kSameBeat; };
    std::erase_if(g.modelDownbeats, inside);
    std::erase_if(g.handBars, [&](const HandBar& h) { return inside(h.at); });
    g.beats.erase(g.beats.begin() + static_cast<std::ptrdiff_t>(beatIndex), g.beats.begin() + static_cast<std::ptrdiff_t>(stop));
    if (next != d.end()) barsOfN(g, beatIndex, n);  // that beat is now at beatIndex
}

void resetHandEdits(BeatGrid& g) { g.handBars.clear(); }

double snapped(const BeatGrid* g, double seconds, Snap snap) {
    if (!g || snap == Snap::Off || g->beats.empty()) return seconds;
    const std::vector<double>& b = g->beats;
    const double interval = b.size() > 1 ? b[1] - b[0] : kSnapGapSeconds;
    const double lastInterval = b.size() > 1 ? b.back() - b[b.size() - 2] : kSnapGapSeconds;
    if (seconds < b.front() - interval || seconds > b.back() + lastInterval) return seconds;
    const auto hi = std::lower_bound(b.begin(), b.end(), seconds);
    if (hi != b.begin() && hi != b.end() && *hi - *(hi - 1) > kSnapGapSeconds) return seconds;  // a pause
    // Only the run of beats without a pause that holds `seconds` counts, so a snap never crosses a pause.
    size_t l = hi == b.end() ? b.size() - 1 : static_cast<size_t>(hi - b.begin());
    size_t r = l;
    while (l > 0 && b[l] - b[l - 1] <= kSnapGapSeconds) --l;
    while (r + 1 < b.size() && b[r + 1] - b[r] <= kSnapGapSeconds) ++r;
    const std::vector<double> bars = snap == Snap::Bar ? downbeats(*g) : std::vector<double>{};
    const std::vector<double>& list = snap == Snap::Bar ? bars : b;
    auto first = std::lower_bound(list.begin(), list.end(), b[l] - kSameBeat);
    auto last = std::upper_bound(list.begin(), list.end(), b[r] + kSameBeat);
    if (first == last) return seconds;
    const auto up = std::lower_bound(first, last, seconds);
    if (up == first) return *up;
    if (up == last) return *(last - 1);
    return seconds - *(up - 1) <= *up - seconds ? *(up - 1) : *up;
}

}  // namespace bigtop
