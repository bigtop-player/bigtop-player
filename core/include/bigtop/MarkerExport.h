/// @file MarkerExport.h
/// @brief Markers to and from the Reaper region/marker CSV, which Onyx imports as timecode cuelists.
///
/// The format: a header "#,Name,Start,End,Length", then region rows ("R1,Name,start,end,length")
/// each followed by its marker rows ("M1,Name,time,,"). Onyx's "Import CSV" in the cuelist view
/// makes one timecode cuelist per region and one cue per marker after it. Times are written as
/// HH:MM:SS:FF timecode; reading also takes seconds ("95", "1:05.5", "0:01:05.5").
#pragma once

#include <functional>
#include <string>
#include <string_view>
#include <vector>

#include "bigtop/Show.h"

namespace bigtop {

/// @brief The CSV for every step that has a timecode start and markers inside its range.
///
/// One region per such step, named after it, from its timecode start for the length of its
/// range (start point to end point, or the file's end); each marker inside the range becomes a
/// marker row at the step's timecode start plus (marker time - start point), at the show's fps.
/// @param show The show.
/// @param fileSeconds A file's length in seconds (for steps without an end point).
/// @return The CSV text, "\n" line ends; only the header when no step qualifies.
std::string onyxMarkerCsv(const Show& show, const std::function<double(FileId)>& fileSeconds);

/// @brief What importMarkerCsv() read.
struct MarkerImport {
    std::vector<Marker> markers;  ///< @brief File positions, in the order read.
    int skipped = 0;              ///< @brief Marker rows outside the file.
    std::string error;            ///< @brief Non-empty: the text is no marker list (nothing read).
};

/// @brief Reads the marker rows of a Reaper/Onyx CSV for one step's file.
///
/// From a list with several regions (a whole-show export) only the step's own region is read:
/// the one at the step's timecode start, else the one named like the step; the other regions'
/// markers count as skipped. A list with one region is that region.
/// A marker after a region counts from that region's start, onto the step's start point:
/// position = start point + (time - region start). So an exported list comes back where it was,
/// and one song of a DAW project lands on the step that plays it. Without a region, timecode
/// counts from the step's timecode start when it has one; anything else is a file position.
/// @param csv The text.
/// @param step The step whose file gets the markers.
/// @param fileSeconds The file's length; markers outside [0, fileSeconds] are skipped.
/// @param fps The show's timecode fps.
/// @return The markers, the count skipped, or an error.
MarkerImport importMarkerCsv(std::string_view csv, const Step& step, double fileSeconds, int fps);

/// @brief Adds markers to a file, skipping any already there (same label within 10 ms).
/// @param file The file.
/// @param markers The markers to add (positions inside the file).
/// @return How many were added.
int mergeMarkers(AudioFile& file, const std::vector<Marker>& markers);

}  // namespace bigtop
