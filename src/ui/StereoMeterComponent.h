#pragma once

#include <algorithm>
#include <cmath>
#include <functional>

#include <juce_gui_basics/juce_gui_basics.h>

#include "core/AtomicMeters.h"
#include "ui/BroadcastLookAndFeel.h"

namespace daw::ui {

// 60 Hz Broadcast Stereo Peak + RMS + Peak-Hold + Clip LED meter.
class StereoMeterComponent final : public juce::Component {
public:
    StereoMeterComponent() = default;

    void setOnClipClicked(std::function<void()> cb) { onClipClicked_ = std::move(cb); }

    void updateFromSnapshot(const daw::core::AtomicStereoMeter::Snapshot& snap) {
        constexpr float decay = 0.86f;
        constexpr float holdDecay = 0.965f;

        const float pkDbL = daw::core::linearToDb(snap.peakL, -60.0f);
        const float pkDbR = daw::core::linearToDb(snap.peakR, -60.0f);
        const float rmsDbL = daw::core::linearToDb(snap.rmsL, -60.0f);
        const float rmsDbR = daw::core::linearToDb(snap.rmsR, -60.0f);

        const float normPkL = dbToNorm(pkDbL);
        const float normPkR = dbToNorm(pkDbR);
        const float normRmsL = dbToNorm(rmsDbL);
        const float normRmsR = dbToNorm(rmsDbR);

        displayPeakL_ = (normPkL > displayPeakL_) ? normPkL : displayPeakL_ * decay;
        displayPeakR_ = (normPkR > displayPeakR_) ? normPkR : displayPeakR_ * decay;
        displayRmsL_ = (normRmsL > displayRmsL_) ? normRmsL : displayRmsL_ * 0.88f;
        displayRmsR_ = (normRmsR > displayRmsR_) ? normRmsR : displayRmsR_ * 0.88f;

        if (normPkL >= holdL_) {
            holdL_ = normPkL;
            holdTicksL_ = 30;
        } else if (holdTicksL_ > 0) {
            --holdTicksL_;
        } else {
            holdL_ *= holdDecay;
        }

        if (normPkR >= holdR_) {
            holdR_ = normPkR;
            holdTicksR_ = 30;
        } else if (holdTicksR_ > 0) {
            --holdTicksR_;
        } else {
            holdR_ *= holdDecay;
        }

        clipped_ = snap.clipped;
        repaint();
    }

    void paint(juce::Graphics& g) override {
        auto area = getLocalBounds().toFloat();
        g.setColour(BroadcastPalette::bgDark);
        g.fillRoundedRectangle(area, 2.0f);

        // Top Clip LED
        const auto clipArea = area.removeFromTop(6.0f).reduced(1.0f);
        g.setColour(clipped_ ? BroadcastPalette::red : BroadcastPalette::border.darker(0.3f));
        g.fillRoundedRectangle(clipArea, 1.5f);

        area.removeFromTop(2.0f);
        area = area.reduced(1.0f);
        const float gap = 2.0f;
        const float barW = std::max(2.0f, (area.getWidth() - gap) * 0.5f);

        drawChannelBar(g, area.withWidth(barW), displayPeakL_, displayRmsL_, holdL_);
        drawChannelBar(g, area.withX(area.getX() + barW + gap).withWidth(barW), displayPeakR_, displayRmsR_, holdR_);
    }

    void mouseDown(const juce::MouseEvent&) override {
        if (onClipClicked_) onClipClicked_();
    }

private:
    static float dbToNorm(float db) noexcept {
        return std::clamp((db + 60.0f) / 60.0f, 0.0f, 1.0f);
    }

    static void drawChannelBar(juce::Graphics& g, juce::Rectangle<float> r,
                               float peakNorm, float rmsNorm, float holdNorm) {
        g.setColour(BroadcastPalette::panelBg);
        g.fillRect(r);

        const float h = r.getHeight();
        const float yGreenTop = r.getBottom() - h * dbToNorm(-12.0f);
        const float yAmberTop = r.getBottom() - h * dbToNorm(-3.0f);

        auto drawLevel = [&](float norm, float alpha) {
            if (norm <= 0.001f) return;
            const float levelY = r.getBottom() - h * norm;

            // Green zone (-60 .. -12 dB)
            const float gTop = std::max(levelY, yGreenTop);
            if (gTop < r.getBottom()) {
                g.setColour(BroadcastPalette::green.withAlpha(alpha));
                g.fillRect(r.getX(), gTop, r.getWidth(), r.getBottom() - gTop);
            }
            // Amber zone (-12 .. -3 dB)
            if (levelY < yGreenTop) {
                const float aTop = std::max(levelY, yAmberTop);
                g.setColour(BroadcastPalette::amber.withAlpha(alpha));
                g.fillRect(r.getX(), aTop, r.getWidth(), yGreenTop - aTop);
            }
            // Red zone (-3 .. 0 dB)
            if (levelY < yAmberTop) {
                g.setColour(BroadcastPalette::red.withAlpha(alpha));
                g.fillRect(r.getX(), levelY, r.getWidth(), yAmberTop - levelY);
            }
        };

        drawLevel(peakNorm, 0.55f);
        drawLevel(rmsNorm, 0.95f);

        if (holdNorm > 0.01f) {
            const float hy = r.getBottom() - h * holdNorm;
            g.setColour(holdNorm > dbToNorm(-3.0f) ? BroadcastPalette::red : BroadcastPalette::textPrimary);
            g.fillRect(r.getX(), hy, r.getWidth(), 1.5f);
        }
    }

    float displayPeakL_ = 0.0f, displayPeakR_ = 0.0f;
    float displayRmsL_ = 0.0f, displayRmsR_ = 0.0f;
    float holdL_ = 0.0f, holdR_ = 0.0f;
    int holdTicksL_ = 0, holdTicksR_ = 0;
    bool clipped_ = false;
    std::function<void()> onClipClicked_;
};

}  // namespace daw::ui
