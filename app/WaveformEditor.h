/// @file WaveformEditor.h
/// @brief The large waveform in the step and pad editors: start and end handles, zoom, scroll.
#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

#include <juce_gui_basics/juce_gui_basics.h>

#include "bigtop/Show.h"
#include "bigtop/io/Waveform.h"

namespace bigtop::app {

/// @brief Shows a file's waveform with its start and end points as handles to drag.
///
/// A drag that starts on a handle (within kGrabPx) moves it and reports the new time on
/// release; the owner stores it through the same checks as a typed value. A drag elsewhere
/// scrolls a zoomed view. Zoom (zoomIn(), zoomOut(), the +/- buttons, pinch) goes down to
/// kMinSpanSeconds across the width. Zoomed in, the view asks readFine for a finer summary of
/// the part it shows and draws the whole-file summary until that arrives.
/// @note Message thread.
class WaveformEditor : public juce::Component, private juce::Timer {
public:
    static constexpr int kHeight = 120;               ///< @brief Height in the editors.
    static constexpr double kMinSpanSeconds = 1.0;    ///< @brief Narrowest zoom: 1 s across.
    static constexpr int kGrabPx = 16;                ///< @brief A press this close to a handle grabs it (finger size).
    static constexpr int kMarkerStrip = 28;           ///< @brief The bottom strip where markers are grabbed and labelled.
    static constexpr int kFineDelayMs = 150;  ///< @brief The view must rest this long before a detail read starts.           ///< @brief The bottom strip where markers are grabbed and labelled.

    WaveformEditor();

    /// @brief Fired on release of a dragged start handle, with the new start in seconds.
    std::function<void(double)> onStartDragged;
    /// @brief Fired on release of a dragged end handle, with the new end in seconds.
    std::function<void(double)> onEndDragged;
    /// @brief Fired by "Add marker" with the middle of the view, in seconds.
    std::function<void(double)> onAddMarker;
    /// @brief Fired when a marker was dragged along the bottom strip: its index and new time.
    std::function<void(size_t, double)> onMarkerMoved;
    /// @brief Fired when a marker was tapped without moving: its index.
    std::function<void(size_t)> onMarkerTapped;
    /// @brief Reads a finer summary of frames [start, end) in `points` points off the message
    ///        thread and hands it back on the message thread; unset = only the coarse summary.
    ///        `cancel` becomes true when a newer read replaces this one.
    std::function<void(int64_t start, int64_t end, int points, std::shared_ptr<std::atomic<bool>> cancel,
                       std::function<void(io::Peaks)> done)>
        readFine;

    /// @brief The file shown.
    /// @param coarse Its whole-file summary, or null while it is read (a plain bar is drawn).
    /// @param lengthSeconds The file's length.
    void setFile(std::shared_ptr<const io::Peaks> coarse, double lengthSeconds);
    /// @brief The step's or pad's range; empty end = the file's end.
    /// @param startSeconds The start point.
    /// @param endSeconds The end point, or nullopt.
    void setRange(double startSeconds, std::optional<double> endSeconds);
    /// @brief Whether the handles can be dragged (Edit mode); zoom and scroll always work.
    /// @param editable True to allow dragging.
    void setEditable(bool editable);
    /// @brief The file's markers, in time order.
    /// @param markers The markers.
    void setMarkers(std::vector<Marker> markers);
    /// @brief Where the playing sound is, drawn as a white line; nullopt while it does not play.
    /// @param seconds The position in the file.
    void setPlayhead(std::optional<double> seconds);
    /// @brief The playhead shown.
    /// @return Its position, or nullopt.
    std::optional<double> playheadSeconds() const { return playhead_; }
    /// @brief The "Add marker" button, for tests.
    /// @return The button.
    juce::TextButton& addMarkerButton() { return addMarker_; }

    /// @brief Halves the span shown, around its middle, down to kMinSpanSeconds (or the file).
    void zoomIn();
    /// @brief Doubles the span shown, up to the whole file.
    void zoomOut();
    /// @brief The seconds shown across the width.
    /// @return The visible span.
    double visibleSeconds() const { return viewEnd_ - viewStart_; }
    /// @brief The file time under a pixel column.
    /// @param x Column in this component, clamped to it.
    /// @return Seconds.
    double secondsAt(int x) const;
    /// @brief The pixel column of a file time.
    /// @param seconds A time in the file.
    /// @return Its column (may lie outside when not in view).
    int xOf(double seconds) const;
    /// @brief Whether the view draws the finer summary of its part (zoomed in, read done).
    /// @return False while only the whole-file summary is drawn.
    bool showsFine() const { return fine_ != nullptr && fineStart_ == viewStart_ && fineEnd_ == viewEnd_; }

    /// @brief Draws the waveform, the handles and the dimmed parts outside the range.
    /// @param g The graphics context.
    void paint(juce::Graphics& g) override;
    /// @brief Places the zoom buttons.
    void resized() override;
    /// @brief Grabs a handle near the press, or starts a scroll.
    /// @param e The press.
    void mouseDown(const juce::MouseEvent& e) override;
    /// @brief Moves the grabbed handle or scrolls; a second finger pinches.
    /// @param e The drag.
    void mouseDrag(const juce::MouseEvent& e) override;
    /// @brief Reports a moved handle.
    /// @param e The release.
    void mouseUp(const juce::MouseEvent& e) override;
    /// @brief Scrolls, or zooms with Ctrl.
    /// @param e The event.
    /// @param w The wheel movement.
    void mouseWheelMove(const juce::MouseEvent& e, const juce::MouseWheelDetails& w) override;
    /// @brief Trackpad pinch zoom.
    /// @param e The event.
    /// @param scale Above 1 zooms in.
    void mouseMagnify(const juce::MouseEvent& e, float scale) override;

private:
    enum class Grab { None, Start, End, Scroll, Marker };
    void setView(double start, double end);
    void requestFine();
    void timerCallback() override;
    double end() const { return endSeconds_ ? *endSeconds_ : length_; }

    std::shared_ptr<const io::Peaks> coarse_;
    std::shared_ptr<const io::Peaks> fine_;  // the visible part, finer; null when not zoomed or not read yet
    double fineStart_ = 0.0, fineEnd_ = 0.0;
    int fineToken_ = 0;
    std::shared_ptr<std::atomic<bool>> fineCancel_;  // the read in flight, told to stop by a newer one
    double length_ = 0.0;
    double start_ = 0.0;
    std::optional<double> endSeconds_;
    double viewStart_ = 0.0, viewEnd_ = 0.0;
    bool editable_ = true;
    Grab grab_ = Grab::None;
    int grabSource_ = -1;
    double dragSeconds_ = 0.0;
    double scrollFrom_ = 0.0;
    int pinchSource_ = -1;
    float pinchStartDistance_ = 0.0f;
    double pinchStartSpan_ = 0.0;
    std::vector<Marker> markers_;
    std::optional<double> playhead_;
    size_t grabbedMarker_ = 0;
    int pressX_ = 0;
    juce::TextButton addMarker_;
    juce::TextButton zoomIn_{"+"}, zoomOut_{juce::String::fromUTF8("\xe2\x88\x92")};
    std::vector<float> lo_, hi_;
};

}  // namespace bigtop::app
