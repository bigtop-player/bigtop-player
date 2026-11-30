// WaveformEditor.cpp: the editors' big waveform. Times are kept in seconds (as the step and pad
// store them); the summaries are in 48 kHz frames, the show's rate.
#include "WaveformEditor.h"

#include <algorithm>
#include <cmath>
#include <limits>

#include "Confirm.h"
#include "Language.h"
#include "MarkerLabels.h"
#include "Pointer.h"
#include "RunningSounds.h"  // barLineXs: the same thinning as the running rows

namespace bigtop::app {

namespace {
constexpr double kRate = 48000.0;  // show audio is always 48 kHz (Importer.h)
constexpr int kButtonSize = 36;
constexpr int kRetryWidth = 130;  // "Analyse again", beside the status text
const juce::Colour kPanel(0xff15181b), kWave(0xff8c959c), kInRange(0xff4a9eff), kStart(0xff3ddc84), kEnd(0xffff5c5c),
    kMarker(0xffffd23f);
constexpr int kTapSlopPx = 6;  // a press that moves less than this is a tap
constexpr int kLongPressMs = 600;  // a touch held this long without moving is a right-click
constexpr int kMinTickGapPx = 6;   // beat ticks closer than this are left out: they would be a grey wash
constexpr int kMinBarGapPx = 8;    // the same for bar lines
constexpr float kBeatTickPx = 6.0f;  // beats are short ticks at the bottom edge, not full-height lines
}  // namespace

juce::String beatStatusText(BeatState state) {
    switch (state) {
        case BeatState::Analysing: return tr("Analysing beats...");
        case BeatState::Waiting: return tr("Beats not analysed yet");
        case BeatState::NoneFound: return tr("No beats found");
        case BeatState::Failed: return tr("Beat analysis failed");
        case BeatState::Off: return tr("Beat detection is off");
        default: return {};
    }
}

WaveformEditor::WaveformEditor() {
    zoomIn_.setWantsKeyboardFocus(false);
    zoomOut_.setWantsKeyboardFocus(false);
    zoomIn_.setTooltip(tr("Zoom in"));
    zoomOut_.setTooltip(tr("Zoom out"));
    zoomIn_.onClick = [this] { zoomIn(); };
    zoomOut_.onClick = [this] { zoomOut(); };
    addMarker_.setButtonText(tr("Add marker"));
    addMarker_.setWantsKeyboardFocus(false);
    addMarker_.onClick = [this] {
        if (editable_ && onAddMarker) onAddMarker((viewStart_ + viewEnd_) / 2.0);
    };
    addAndMakeVisible(addMarker_);
    retry_.setComponentID("analyseAgain");
    retry_.setButtonText(tr("Analyse again"));
    retry_.setWantsKeyboardFocus(false);
    retry_.onClick = [this] {
        if (editable_ && onBeatEdit) onBeatEdit({BeatEditRequest::AnalyseAgain, 0, 4});
    };
    addChildComponent(retry_);
    addAndMakeVisible(zoomIn_);
    addAndMakeVisible(zoomOut_);
    longPress_.fire = [this] {
        if (grab_ != Grab::Scroll) return;
        grab_ = Grab::None;  // the press became a menu, not a scroll
        if (const auto beat = beatNear(pressX_)) showBeatMenu(*beat);
    };
}

void WaveformEditor::updateRetry() { retry_.setVisible(failed_ && editable_ && !beats_); }

void WaveformEditor::setBeats(const BeatGrid* grid, juce::String status, bool failed) {
    if (failed == failed_ && status == beatStatus_ && (grid == nullptr ? !beats_ : (beats_ && *beats_ == *grid))) return;
    if (grid != nullptr) {
        beats_ = *grid;
        bars_ = downbeats(*grid);
    } else {
        beats_.reset();
        bars_.clear();
    }
    beatStatus_ = std::move(status);
    failed_ = failed;
    updateRetry();
    repaint();
}

std::optional<size_t> WaveformEditor::beatNear(int x) const {
    if (!beats_) return std::nullopt;
    const auto& b = beats_->beats;
    const auto it = std::lower_bound(b.begin(), b.end(), secondsAt(x));
    std::optional<size_t> best;
    int bestD = kGrabPx + 1;
    for (auto c = it == b.begin() ? it : it - 1; c != b.end() && c <= it; ++c)
        if (const int d = std::abs(x - xOf(*c)); d < bestD) {
            bestD = d;
            best = static_cast<size_t>(c - b.begin());
        }
    return best;
}

void WaveformEditor::chooseBeatEdit(BeatEditRequest request) {
    if (!onBeatEdit) return;
    if (request.kind != BeatEditRequest::AnalyseAgain) {
        onBeatEdit(request);
        return;
    }
    juce::Component::SafePointer<WaveformEditor> self(this);
    confirmAsync(this, tr("Analyse the beats again? Bar changes are dropped."), tr("Analyse again"), tr("Cancel"), [self, request] {
        if (self != nullptr && self->onBeatEdit) self->onBeatEdit(request);
    });
}

void WaveformEditor::showBeatMenu(size_t beat) {
    if (!editable_ || !beats_ || !onBeatEdit) return;
    juce::PopupMenu bars;
    for (int n = 2; n <= 7; ++n) bars.addItem(1000 + n, juce::String(n));
    juce::PopupMenu menu;
    menu.addItem(1, tr("Bar starts here"));
    menu.addSubMenu(tr("Bars of n beats from here"), bars);
    menu.addItem(2, tr("Clear beats to the next bar"));
    if (!beats_->handBars.empty()) menu.addItem(3, tr("Undo bar changes"));
    menu.addSeparator();
    menu.addItem(4, tr("Analyse again"));
    juce::Component::SafePointer<WaveformEditor> self(this);
    const auto at = juce::Rectangle<int>(xOf(beats_->beats[beat]), 0, 1, getHeight());
    menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(this).withTargetScreenArea(localAreaToGlobal(at)),
                       [self, beat](int id) {
                           if (self == nullptr || id == 0) return;
                           if (id > 1000) self->chooseBeatEdit({BeatEditRequest::BarsOfN, beat, id - 1000});
                           else if (id == 1) self->chooseBeatEdit({BeatEditRequest::BarStartsHere, beat, 4});
                           else if (id == 2) self->chooseBeatEdit({BeatEditRequest::ClearToNextBar, beat, 4});
                           else if (id == 3) self->chooseBeatEdit({BeatEditRequest::UndoBarChanges, 0, 4});
                           else self->chooseBeatEdit({BeatEditRequest::AnalyseAgain, 0, 4});
                       });
}

void WaveformEditor::setFile(std::shared_ptr<const io::Peaks> coarse, double lengthSeconds) {
    if (coarse == coarse_ && lengthSeconds == length_) return;
    const bool newFile = lengthSeconds != length_;
    coarse_ = std::move(coarse);
    length_ = std::max(lengthSeconds, 0.0);
    fine_.reset();  // a new summary (or file): the detail is read again for it
    if (newFile) setView(0.0, length_);
    startTimer(kFineDelayMs);
    repaint();
}

void WaveformEditor::setRange(double startSeconds, std::optional<double> endSeconds) {
    if (startSeconds == start_ && endSeconds == endSeconds_) return;
    start_ = startSeconds;
    endSeconds_ = endSeconds;
    repaint();
}

void WaveformEditor::setMarkers(std::vector<Marker> markers) {
    if (markers == markers_) return;
    markers_ = std::move(markers);
    if (grab_ == Grab::Marker && grabbedMarker_ >= markers_.size()) grab_ = Grab::None;
    repaint();
}

void WaveformEditor::setPlayhead(std::optional<double> seconds) {
    if (seconds == playhead_) return;
    playhead_ = seconds;
    // Zoomed in, the view turns the page when the playhead leaves it (a tenth of the view stays
    // before it), so the running position stays in sight. Not while a finger moves the view.
    const double span = visibleSeconds();
    if (playhead_ && grab_ != Grab::Scroll && span < length_ && (*playhead_ < viewStart_ || *playhead_ >= viewEnd_))
        setView(*playhead_ - span * 0.1, *playhead_ + span * 0.9);
    repaint();
}

void WaveformEditor::setEditable(bool editable) {
    editable_ = editable;
    addMarker_.setEnabled(editable);
    updateRetry();
    if (!editable && (grab_ == Grab::Start || grab_ == Grab::End)) grab_ = Grab::None;
    repaint();
}

void WaveformEditor::setView(double start, double end) {
    const double minSpan = std::min(kMinSpanSeconds, length_);
    double span = std::clamp(end - start, minSpan, length_);
    start = std::clamp(start, 0.0, std::max(length_ - span, 0.0));
    if (start == viewStart_ && start + span == viewEnd_) return;
    viewStart_ = start;
    viewEnd_ = start + span;
    // Wait until the view rests (a scroll sends many steps), then read the detail once.
    startTimer(kFineDelayMs);
    repaint();
}

void WaveformEditor::zoomIn() {
    const double mid = (viewStart_ + viewEnd_) / 2.0, half = visibleSeconds() / 4.0;
    setView(mid - half, mid + half);
}

void WaveformEditor::zoomOut() {
    const double mid = (viewStart_ + viewEnd_) / 2.0, half = visibleSeconds();
    setView(mid - half, mid + half);
}

double WaveformEditor::secondsAt(int x) const {
    const int w = std::max(getWidth(), 1);
    return viewStart_ + visibleSeconds() * static_cast<double>(std::clamp(x, 0, w)) / static_cast<double>(w);
}

int WaveformEditor::xOf(double seconds) const {
    if (visibleSeconds() <= 0.0) return 0;
    return static_cast<int>(std::lround((seconds - viewStart_) / visibleSeconds() * static_cast<double>(getWidth())));
}

void WaveformEditor::timerCallback() {
    stopTimer();
    requestFine();
}

void WaveformEditor::requestFine() {
    // The coarse summary has kWaveformPoints for the whole file: enough while a point is no wider than
    // a pixel column. Zoomed further, the visible part is read again in one point per column.
    fine_.reset();
    const int cols = getWidth();
    if (!readFine || coarse_ == nullptr || cols <= 0 || length_ <= 0.0) return;
    const double coarsePerCol = static_cast<double>(io::kWaveformPoints) * visibleSeconds() / length_ / cols;
    if (coarsePerCol >= 1.0) return;
    if (fineCancel_ != nullptr) fineCancel_->store(true);  // the older read stops: its part is no longer shown
    fineCancel_ = std::make_shared<std::atomic<bool>>(false);
    const int token = ++fineToken_;
    const double s = viewStart_, e = viewEnd_;
    juce::Component::SafePointer<WaveformEditor> self(this);
    readFine(static_cast<int64_t>(s * kRate), static_cast<int64_t>(e * kRate), cols, fineCancel_, [self, token, s, e](io::Peaks p) {
        if (self == nullptr || token != self->fineToken_ || p.frames == 0) return;  // a newer view asked since
        self->fine_ = std::make_shared<const io::Peaks>(std::move(p));
        self->fineStart_ = s;
        self->fineEnd_ = e;
        self->repaint();
    });
}

void WaveformEditor::paint(juce::Graphics& g) {
    const auto area = getLocalBounds().toFloat();
    g.setColour(kPanel);
    g.fillRoundedRectangle(area, 4.0f);
    const int cols = getWidth();
    const float mid = area.getCentreY(), half = area.getHeight() / 2.0f - 3.0f;
    const bool fineFits = showsFine();
    // Bar lines, drawn before the wave so the wave stays on top and readable: full height but faint,
    // thinned so they never hatch over it.
    // Only data in memory.
    if (beats_ && cols > 0) {
        g.setColour(juce::Colours::white.withAlpha(0.22f));
        for (const int x : barLineXs(bars_, viewStart_, viewEnd_, cols, kMinBarGapPx))
            g.fillRect(static_cast<float>(x), 0.0f, 1.0f, area.getHeight());
    }
    if (cols > 0 && (fineFits || coarse_ != nullptr)) {
        if (fineFits) {
            io::peakRange(*fine_, 0, fine_->frames, cols, lo_, hi_);
        } else {
            io::peakRange(*coarse_, static_cast<int64_t>(viewStart_ * kRate), static_cast<int64_t>(viewEnd_ * kRate), cols, lo_, hi_);
        }
        for (int c = 0; c < cols; ++c) {
            const double t = secondsAt(c);
            g.setColour(t >= start_ && t <= end() ? kInRange : kWave);  // the part that plays stands out
            const float top = mid - hi_[static_cast<size_t>(c)] * half, bottom = mid - lo_[static_cast<size_t>(c)] * half;
            g.fillRect(static_cast<float>(c), top, 1.0f, std::max(bottom - top, 1.0f));
        }
    }
    // Beats: short ticks along the bottom edge, over the wave but too short to hide it.
    if (beats_ && cols > 0) {
        g.setColour(juce::Colours::white.withAlpha(0.5f));
        for (const int x : barLineXs(beats_->beats, viewStart_, viewEnd_, cols, kMinTickGapPx))
            g.fillRect(static_cast<float>(x), area.getHeight() - kBeatTickPx, 1.0f, kBeatTickPx);
    }
    if (!beats_ && beatStatus_.isNotEmpty()) {
        g.setColour(juce::Colour(0xffb0b8bf));
        g.setFont(juce::FontOptions(12.0f));
        const float right = retry_.isVisible() ? static_cast<float>(retry_.getX() - 6) : area.getWidth() - 8.0f;
        g.drawText(beatStatus_, juce::Rectangle<float>(area.getWidth() * 0.4f, 4.0f, right - area.getWidth() * 0.4f, 16.0f),
                   juce::Justification::centredRight, true);
    }
    // Handles: a full-height line and a grip at the top; the one being dragged follows the finger.
    const auto handle = [&](double seconds, juce::Colour colour, bool dragged) {
        const float x = static_cast<float>(xOf(dragged ? dragSeconds_ : seconds));
        g.setColour(editable_ ? colour : colour.withAlpha(0.5f));
        g.fillRect(x - 1.0f, 0.0f, 2.0f, area.getHeight());
        if (editable_) g.fillRoundedRectangle(x - 7.0f, 0.0f, 14.0f, 18.0f, 3.0f);
    };
    handle(start_, kStart, grab_ == Grab::Start);
    handle(end(), kEnd, grab_ == Grab::End);
    if (playhead_) {  // the playing position, as in the running rows
        g.setColour(juce::Colours::white);
        g.fillRect(static_cast<float>(xOf(*playhead_)) - 1.5f, 0.0f, 3.0f, area.getHeight());
    }
    // Markers: a thin line and, in the bottom strip, a grip with the label beside it. Labels that
    // would print over each other alternate between two lines; one that fits on neither is left out.
    const auto markerFont = juce::FontOptions(13.0f);
    g.setFont(markerFont);
    const float stripTop = area.getHeight() - static_cast<float>(kMarkerStrip);
    constexpr int kLabelRows = 2;
    const float rowHeight = static_cast<float>(kMarkerStrip) / kLabelRows;
    std::vector<int> xs;
    std::vector<juce::String> texts;
    for (size_t i = 0; i < markers_.size(); ++i) {
        const int x = xOf(grab_ == Grab::Marker && grabbedMarker_ == i ? dragSeconds_ : markers_[i].seconds);
        if (x < -1 || x > static_cast<int>(area.getWidth()) + 1) continue;
        xs.push_back(x);
        texts.push_back(juce::String::fromUTF8(markers_[i].label.c_str()));
    }
    const auto placed = placeMarkerLabels(xs, texts, markerFont, 6, kLabelRows, static_cast<int>(stripTop), static_cast<int>(rowHeight));
    for (size_t k = 0; k < xs.size(); ++k) {
        const float x = static_cast<float>(xs[k]);
        g.setColour(kMarker.withAlpha(0.7f));
        g.fillRect(x - 0.5f, 0.0f, 1.0f, stripTop);
        g.setColour(kMarker);
        g.fillRoundedRectangle(x - 4.0f, stripTop + 4.0f, 8.0f, static_cast<float>(kMarkerStrip) - 8.0f, 2.0f);
        if (!placed[k].isEmpty()) g.drawText(texts[k], placed[k].toFloat(), juce::Justification::centredLeft, true);
    }
}

void WaveformEditor::resized() {
    addMarker_.setBounds(getLocalBounds().reduced(4).removeFromTop(32).removeFromLeft(110));
    auto r = getLocalBounds().reduced(4).withTrimmedBottom(kMarkerStrip);
    retry_.setBounds(getWidth() - 8 - kRetryWidth, 2, kRetryWidth, 28);
    zoomIn_.setBounds(r.removeFromRight(kButtonSize).removeFromBottom(kButtonSize));
    r.removeFromRight(4);
    zoomOut_.setBounds(r.removeFromRight(kButtonSize).removeFromBottom(kButtonSize));
    startTimer(kFineDelayMs);
}

void WaveformEditor::mouseDown(const juce::MouseEvent& e) {
    const int finger = pointerIndex(e);
    if (grab_ != Grab::None) {
        // A second finger while one scrolls: pinch from here.
        if (grab_ == Grab::Scroll && finger != grabSource_) {
            pinchSource_ = finger;
            pinchStartDistance_ = 0.0f;
            pinchStartSpan_ = visibleSeconds();
        }
        return;
    }
    grabSource_ = finger;
    pressX_ = e.x;
    pressViewStart_ = viewStart_;
    pressViewEnd_ = viewEnd_;
    // Right-click on a beat: the correction menu (Edit mode); a plain tap stays free.
    if (e.mods.isPopupMenu()) {
        if (const auto beat = beatNear(e.x)) showBeatMenu(*beat);
        return;
    }
    // The bottom strip belongs to the markers: the nearest one within reach is grabbed (moved
    // only in Edit mode; a tap reports it in any mode).
    if (e.y >= getHeight() - kMarkerStrip && !markers_.empty()) {
        size_t best = 0;
        int bestD = std::numeric_limits<int>::max();
        for (size_t i = 0; i < markers_.size(); ++i)
            if (const int d = std::abs(e.x - xOf(markers_[i].seconds)); d < bestD) {
                best = i;
                bestD = d;
            }
        if (bestD <= kGrabPx) {
            grab_ = Grab::Marker;
            grabbedMarker_ = best;
            dragSeconds_ = markers_[best].seconds;
            repaint();
            return;
        }
    }
    const int dStart = std::abs(e.x - xOf(start_)), dEnd = std::abs(e.x - xOf(end()));
    // The nearer handle wins, so start and end close together can both be reached.
    if (editable_ && std::min(dStart, dEnd) <= kGrabPx) {
        grab_ = dStart <= dEnd ? Grab::Start : Grab::End;
        dragSeconds_ = grab_ == Grab::Start ? start_ : end();
    } else {
        grab_ = Grab::Scroll;
        scrollFrom_ = secondsAt(e.x);
        if (editable_ && beatNear(e.x)) longPress_.startTimer(kLongPressMs);  // a held touch = right-click
    }
    repaint();
}

void WaveformEditor::mouseDrag(const juce::MouseEvent& e) {
    const int finger = pointerIndex(e);
    if (finger == pinchSource_ && grab_ == Grab::Scroll) {
        const float d = std::abs(static_cast<float>(e.x) - static_cast<float>(xOf(scrollFrom_)));
        if (pinchStartDistance_ <= 0.0f) {
            pinchStartDistance_ = std::max(d, 1.0f);
            return;
        }
        const double mid = (viewStart_ + viewEnd_) / 2.0;
        const double span = pinchStartSpan_ * static_cast<double>(pinchStartDistance_ / std::max(d, 1.0f));
        setView(mid - span / 2.0, mid + span / 2.0);
        return;
    }
    if (finger != grabSource_) return;
    if (std::abs(e.x - pressX_) >= kTapSlopPx) longPress_.stopTimer();
    if (grab_ == Grab::Start || grab_ == Grab::End || (grab_ == Grab::Marker && editable_)) {
        dragSeconds_ = std::clamp(secondsAt(e.x), 0.0, length_);
        repaint();
    } else if (grab_ == Grab::Scroll) {
        // The time under the finger stays under it.
        const double shift = scrollFrom_ - secondsAt(e.x);
        setView(viewStart_ + shift, viewEnd_ + shift);
    }
}

void WaveformEditor::mouseUp(const juce::MouseEvent& e) {
    const int finger = pointerIndex(e);
    if (finger == pinchSource_) {
        pinchSource_ = -1;
        return;
    }
    if (finger != grabSource_) return;
    longPress_.stopTimer();
    const auto grab = grab_;
    grab_ = Grab::None;
    pinchSource_ = -1;
    if (grab == Grab::Marker) {
        const bool moved = std::abs(e.x - pressX_) >= kTapSlopPx;
        if (!moved) {
            if (onMarkerTapped) onMarkerTapped(grabbedMarker_);
        } else if (editable_ && onMarkerMoved) {
            onMarkerMoved(grabbedMarker_, std::clamp(secondsAt(e.x), 0.0, length_));
        }
        repaint();
        return;
    }
    if (grab == Grab::Start || grab == Grab::End) {
        dragSeconds_ = std::clamp(secondsAt(e.x), 0.0, length_);
        // The owner checks and stores it; setRange() then shows what was kept.
        if (grab == Grab::Start && onStartDragged) onStartDragged(dragSeconds_);
        if (grab == Grab::End && onEndDragged) onEndDragged(dragSeconds_);
    } else if (grab == Grab::Scroll && playhead_ && onSeek && viewStart_ == pressViewStart_ && viewEnd_ == pressViewEnd_) {
        // A tap or a drag that panned nothing: jump there on release. A panning drag is a scroll, not a seek.
        onSeek(std::clamp(secondsAt(e.x), 0.0, length_));
    }
    repaint();
}

void WaveformEditor::mouseWheelMove(const juce::MouseEvent& e, const juce::MouseWheelDetails& w) {
    if (e.mods.isCtrlDown()) {
        if (w.deltaY > 0) zoomIn();
        else if (w.deltaY < 0) zoomOut();
        return;
    }
    const double shift = -static_cast<double>(w.deltaX != 0.0f ? w.deltaX : w.deltaY) * visibleSeconds() * 0.5;
    setView(viewStart_ + shift, viewEnd_ + shift);
}

void WaveformEditor::mouseMagnify(const juce::MouseEvent&, float scale) {
    if (scale <= 0.0f) return;
    const double mid = (viewStart_ + viewEnd_) / 2.0, half = visibleSeconds() / static_cast<double>(scale) / 2.0;
    setView(mid - half, mid + half);
}

}  // namespace bigtop::app
