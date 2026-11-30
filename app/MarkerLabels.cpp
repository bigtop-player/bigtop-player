// MarkerLabels.cpp: see MarkerLabels.h.
#include "MarkerLabels.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace bigtop::app {

std::vector<int> markerLabelRows(const std::vector<juce::Rectangle<int>>& labels, int rows) {
    std::vector<size_t> order(labels.size());
    for (size_t i = 0; i < order.size(); ++i) order[i] = i;
    std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) { return labels[a].getX() < labels[b].getX(); });
    std::vector<int> result(labels.size(), -1);
    std::vector<int> rowEnd(static_cast<size_t>(std::max(rows, 0)), std::numeric_limits<int>::lowest());
    for (const size_t i : order)
        for (size_t r = 0; r < rowEnd.size(); ++r)
            if (labels[i].getX() >= rowEnd[r]) {
                result[i] = static_cast<int>(r);
                rowEnd[r] = labels[i].getRight();
                break;
            }
    return result;
}

std::vector<juce::Rectangle<int>> placeMarkerLabels(const std::vector<int>& xs, const std::vector<juce::String>& texts,
                                                    const juce::FontOptions& font, int xOffset, int rows, int top, int rowHeight) {
    std::vector<juce::Rectangle<int>> flat;
    for (size_t i = 0; i < xs.size(); ++i) {
        juce::GlyphArrangement glyphs;
        glyphs.addLineOfText(juce::Font(font), texts[i], 0.0f, 0.0f);
        flat.emplace_back(xs[i] + xOffset, top, static_cast<int>(std::ceil(glyphs.getBoundingBox(0, -1, true).getWidth())) + 4, rowHeight);
    }
    const auto lines = markerLabelRows(flat, rows);
    for (size_t i = 0; i < flat.size(); ++i)
        flat[i] = lines[i] >= 0 ? flat[i].withY(top + lines[i] * rowHeight) : juce::Rectangle<int>();
    return flat;
}

}  // namespace bigtop::app
