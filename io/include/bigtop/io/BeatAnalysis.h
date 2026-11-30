/// @file BeatAnalysis.h
/// @brief Beat detection from the app's side: writes a file's audio as the helper's input, runs the
///        helper bigtop-analyze in its own process (the model never loads into the show process) and
///        reads back the beat and downbeat times.
#pragma once

#include <atomic>
#include <string>

#include <juce_core/juce_core.h>

#include "bigtop/BeatGrid.h"

namespace bigtop::io {

/// @brief Writes the audio of a show file as the helper wants it: mono, 22.05 kHz, raw little-endian float32.
/// @param flac The show's FLAC file (48 kHz).
/// @param out The samples file to create; it is deleted again when this fails or is cancelled.
/// @param cancel Optional; when set to true the work stops within a chunk (about 1 s of audio).
/// @return True when the whole file was written.
bool writeAnalysisSamples(const juce::File& flac, const juce::File& out, const std::atomic<bool>* cancel = nullptr);

/// @brief What a helper run came to.
struct AnalysisResult {
    bool ok = false;     ///< @brief True when the helper delivered a grid.
    Beats beats;         ///< @brief The beat and downbeat times in seconds; only meaningful when ok.
    std::string error;   ///< @brief Why it failed ("cancelled" when stopped by the caller); empty when ok.
};

/// @brief Runs the helper on a samples file and reads its answer. Never throws.
/// @param helper The bigtop-analyze executable.
/// @param samples The samples file (see writeAnalysisSamples).
/// @param cancel When set to true the helper is killed; this returns within about a second.
/// @param timeoutSeconds The helper is killed after this long.
/// @return The grid, or the reason it failed.
AnalysisResult runAnalyzer(const juce::File& helper, const juce::File& samples, const std::atomic<bool>& cancel,
                           double timeoutSeconds = 300.0);

/// @brief How long the helper may take for a file: 5 minutes, or half the audio's length when that is longer,
///        so a long file still gets the time the helper needs on a slow show system.
/// @param audioSeconds The length of the file's audio in seconds.
/// @return The timeout in seconds.
double analysisTimeoutSeconds(double audioSeconds);

/// @brief Analyses one show file: writes the samples file, runs the helper (see analysisTimeoutSeconds) and
///        deletes the samples file on every path.
/// @param helper The bigtop-analyze executable.
/// @param flac The show's FLAC file.
/// @param cancel When set to true the work stops within about a second.
/// @param tempDir Where the samples file lives; the system's temp folder by default.
/// @return The grid, or the reason it failed.
AnalysisResult analyseFile(const juce::File& helper, const juce::File& flac, const std::atomic<bool>& cancel,
                           const juce::File& tempDir = juce::File::getSpecialLocation(juce::File::tempDirectory));

/// @brief Where the helper is expected: in the folder beat-detection next to the running executable,
///        with its runtime libraries and model.
/// @return The path of bigtop-analyze (bigtop-analyze.exe on Windows); it may not exist.
juce::File findAnalyzer();

/// @brief Whether beat detection can run: the helper and its model (beat-this.onnx) are both there.
/// @param helper The path from findAnalyzer().
/// @return True when both files exist.
bool analyzerAvailable(const juce::File& helper);

}  // namespace bigtop::io
