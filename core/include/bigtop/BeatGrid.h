/// @file BeatGrid.h
/// @brief Beat and bar positions of an audio file: how the model's frame curves become beat times
///        (chunkFrames, pickPeaks), the grid a file stores (BeatGrid) with its hand edits, and snap.
///
/// Pure data and maths with no JUCE and no audio-thread use; all of it runs on the control thread.
#pragma once
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace bigtop {

/// @brief One run of the beat model over a part of a file; all numbers are in model frames.
///
/// The model sees `border` frames of silence before the file and after it, so the first chunk's
/// `start` is negative (-border) and the last chunk may end past the file by `border` frames.
struct FrameChunk {
    int64_t start;      ///< @brief First frame the model is run on (may be negative: silence before the file).
    int64_t length;     ///< @brief Number of frames the model is run on.
    int64_t keepBegin;  ///< @brief First frame of the chunk's output to keep, relative to start.
    int64_t keepEnd;    ///< @brief One past the last frame to keep, relative to start; kept frames are [start+keepBegin, start+keepEnd).
};

/// @brief Splits a file of `frames` model frames into chunks the model can run on.
///
/// Follows the chunking of beat_this's minimal post-processing path (as ported in
/// tools/build-beat-model.py): chunks of `chunk` frames overlap by 2 * `border`, the last one is moved
/// left to end at the file's end, and where two chunks overlap the earlier one wins. Every frame
/// of the file is kept exactly once.
/// @param frames Length of the file in model frames; 0 or less gives no chunks.
/// @param chunk Frames per model run.
/// @param border Frames at each chunk edge that the model sees but whose output is dropped.
/// @return The chunks in file order.
std::vector<FrameChunk> chunkFrames(int64_t frames, int64_t chunk = 1500, int64_t border = 6);

/// @brief Beat and downbeat times found in the model's output, in seconds.
struct Beats {
    std::vector<double> beats;      ///< @brief Beat times, ascending.
    std::vector<double> downbeats;  ///< @brief Downbeat times, ascending; each equals one of `beats`.
};

/// @brief Turns the model's per-frame beat and downbeat logits into times.
///
/// Follows beat_this's minimal post-processing: a frame is a peak when it is the maximum of the
/// 7 frames around it and above 0; neighbouring peak frames merge to their mean frame; each
/// downbeat moves to the nearest beat (duplicates dropped).
/// @param beat Beat logit per frame.
/// @param downbeat Downbeat logit per frame.
/// @param fps Frames per second of the logits.
/// @return Beat and downbeat times in seconds.
Beats pickPeaks(std::span<const float> beat, std::span<const float> downbeat, double fps = 50.0);

/// @brief A bar length set by hand: from the beat at `at` on, every `beatsPerBar`-th beat starts a bar.
struct HandBar {
    double at;        ///< @brief Time in seconds of the beat that starts the first bar.
    int beatsPerBar;  ///< @brief Beats in each bar, 2 to 7.
    /// @brief Member-wise equality.
    /// @param other Hand bar to compare with.
    /// @return True if both fields are equal.
    bool operator==(const HandBar& other) const = default;
};

/// @brief Beats of a file plus the bar structure: the model's downbeats and the hand edits on top.
struct BeatGrid {
    std::vector<double> beats;           ///< @brief Beat times in seconds, ascending.
    std::vector<double> modelDownbeats;  ///< @brief Downbeats the model found, ascending, each one of `beats`.
    std::vector<HandBar> handBars;       ///< @brief Hand edits; each overrides the model from its beat to the next hand bar.
    /// @brief Member-wise equality.
    /// @param other Grid to compare with.
    /// @return True if all fields are equal.
    bool operator==(const BeatGrid& other) const = default;
};

/// @brief The downbeats that count: the model's, replaced from each hand bar on by every n-th beat.
///
/// A hand bar whose time is not a beat of the grid (the beat was cleared) is ignored.
/// @param g The grid.
/// @return Downbeat times in seconds, ascending.
std::vector<double> downbeats(const BeatGrid& g);

/// @brief Makes bars of `n` beats from the beat at `beatIndex` on, up to the next hand bar.
///
/// A hand bar already on that beat is replaced.
/// @param g The grid to edit.
/// @param beatIndex Index into g.beats; out of range changes nothing.
/// @param n Beats per bar; outside 2 to 7 changes nothing.
void barsOfN(BeatGrid& g, size_t beatIndex, int n);

/// @brief Starts a bar on the beat at `beatIndex`, as long as the bar before it.
///
/// The length is that of the bar before the one the beat is in (the bar before it when the beat
/// already starts one); with no such bar, or a length outside 2 to 7, it is 4.
/// @param g The grid to edit.
/// @param beatIndex Index into g.beats; out of range changes nothing.
void barStartsHere(BeatGrid& g, size_t beatIndex);

/// @brief Removes the beats from `beatIndex` to the end of its bar, so a pause in the music has no beats.
///
/// The beat that starts the next bar becomes a hand bar of the length that bar had. In the last
/// bar everything up to the end of the file is removed.
/// @param g The grid to edit.
/// @param beatIndex Index into g.beats; out of range changes nothing.
void clearBeats(BeatGrid& g, size_t beatIndex);

/// @brief Drops every hand bar, so the downbeats are the model's again (cleared beats stay cleared).
/// @param g The grid to edit.
void resetHandEdits(BeatGrid& g);

/// @brief What a moved or dragged position snaps to.
enum class Snap { Off, Beat, Bar };

/// @brief Beats further apart than this (seconds) are a pause: nothing snaps inside the gap.
inline constexpr double kSnapGapSeconds = 2.0;

/// @brief Snaps a time to the nearest beat or bar start.
///
/// No snap inside a gap of more than kSnapGapSeconds between beats, nor more than one beat
/// interval before the first beat or after the last one.
/// @param g The grid, or nullptr for a file without one.
/// @param seconds Time to snap.
/// @param snap What to snap to.
/// @return The snapped time, or `seconds` when it does not snap.
double snapped(const BeatGrid* g, double seconds, Snap snap);

}  // namespace bigtop
