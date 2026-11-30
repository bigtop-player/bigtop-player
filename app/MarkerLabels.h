// MarkerLabels.h: where marker labels go so they never print over each other.
#pragma once

#include <vector>

#include <juce_graphics/juce_graphics.h>

namespace bigtop::app {

/// @brief Gives each marker label a text line so that no two labels on one line overlap.
/// Labels are taken left to right (sorted here, results in the caller's order); a label takes the first line whose last label ends before it
/// starts, so crowded labels alternate between the lines.
/// @param labels The labels' rectangles, in any order (a dragged marker may pass its neighbour); only their horizontal extent counts.
/// @param rows How many text lines there are room for (at least 1).
/// @return In the caller's order, per label its line, 0 to rows - 1, or -1 when it fits on none (leave its text out).
std::vector<int> markerLabelRows(const std::vector<juce::Rectangle<int>>& labels, int rows);

/// @brief Measures and places marker labels the way the editor and the running rows draw them.
/// @param xs Each marker's x in pixels.
/// @param texts Each marker's label (same count as xs).
/// @param font The label font.
/// @param xOffset Pixels between a marker's x and the start of its label.
/// @param rows How many text lines there are room for.
/// @param top Top of the first line.
/// @param rowHeight Height of one line.
/// @return Per marker the rectangle its label is drawn in, or an empty rectangle when it is left out.
std::vector<juce::Rectangle<int>> placeMarkerLabels(const std::vector<int>& xs, const std::vector<juce::String>& texts,
                                                    const juce::FontOptions& font, int xOffset, int rows, int top, int rowHeight);

}  // namespace bigtop::app
