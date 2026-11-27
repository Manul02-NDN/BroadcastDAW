#include "ui/BroadcastLookAndFeel.h"

namespace daw::ui {

BroadcastLookAndFeel::BroadcastLookAndFeel() {
    setColour(juce::ResizableWindow::backgroundColourId, BroadcastPalette::bgDark);
    setColour(juce::DocumentWindow::backgroundColourId, BroadcastPalette::bgDark);
    setColour(juce::Label::textColourId, BroadcastPalette::textPrimary);
    setColour(juce::TextButton::buttonColourId, BroadcastPalette::stripHeader);
    setColour(juce::TextButton::buttonOnColourId, BroadcastPalette::cyan);
    setColour(juce::TextButton::textColourOffId, BroadcastPalette::textPrimary);
    setColour(juce::TextButton::textColourOnId, BroadcastPalette::bgDark);
    setColour(juce::ComboBox::backgroundColourId, BroadcastPalette::stripBg);
    setColour(juce::ComboBox::outlineColourId, BroadcastPalette::border);
    setColour(juce::ComboBox::textColourId, BroadcastPalette::textPrimary);
    setColour(juce::ComboBox::arrowColourId, BroadcastPalette::cyan);
    setColour(juce::PopupMenu::backgroundColourId, BroadcastPalette::panelBg);
    setColour(juce::PopupMenu::textColourId, BroadcastPalette::textPrimary);
    setColour(juce::PopupMenu::highlightedBackgroundColourId, BroadcastPalette::cyan.withAlpha(0.28f));
    setColour(juce::TextEditor::backgroundColourId, BroadcastPalette::bgDark);
    setColour(juce::TextEditor::outlineColourId, BroadcastPalette::border);
    setColour(juce::TextEditor::focusedOutlineColourId, BroadcastPalette::cyan);
    setColour(juce::TextEditor::textColourId, BroadcastPalette::textPrimary);
    setColour(juce::ScrollBar::thumbColourId, BroadcastPalette::border.brighter(0.25f));
    setColour(juce::ToggleButton::textColourId, BroadcastPalette::textPrimary);
    setColour(juce::ToggleButton::tickColourId, BroadcastPalette::cyan);
}

void BroadcastLookAndFeel::drawLinearSlider(juce::Graphics& g, int x, int y, int width, int height,
                                            float sliderPos, float /*minSliderPos*/, float /*maxSliderPos*/,
                                            juce::Slider::SliderStyle style, juce::Slider& slider) {
    if (style != juce::Slider::LinearVertical) {
        juce::LookAndFeel_V4::drawLinearSlider(g, x, y, width, height, sliderPos, 0.0f, 0.0f, style, slider);
        return;
    }

    const float cx = static_cast<float>(x) + static_cast<float>(width) * 0.5f;
    const float trackW = 4.0f;
    const juce::Rectangle<float> trackRect(cx - trackW * 0.5f, static_cast<float>(y) + 6.0f,
                                           trackW, static_cast<float>(height) - 12.0f);

    // Recessed fader slot
    g.setColour(BroadcastPalette::bgDark);
    g.fillRoundedRectangle(trackRect, 2.0f);

    // Tick marks (0 dB reference ~75% up typical -60..+12 / -96..+12 fader)
    g.setColour(BroadcastPalette::border.brighter(0.25f));
    for (int i = 0; i <= 6; ++i) {
        const float ty = trackRect.getY() + trackRect.getHeight() * (static_cast<float>(i) / 6.0f);
        g.drawHorizontalLine(static_cast<int>(ty), cx - 10.0f, cx - 5.0f);
        g.drawHorizontalLine(static_cast<int>(ty), cx + 5.0f, cx + 10.0f);
    }

    // Active fill below thumb
    const float clampedPos = juce::jlimit(trackRect.getY(), trackRect.getBottom(), sliderPos);
    const juce::Colour accent = slider.findColour(juce::Slider::trackColourId, true).isTransparent()
                                    ? BroadcastPalette::cyan
                                    : slider.findColour(juce::Slider::trackColourId);
    g.setColour(accent.withAlpha(0.7f));
    g.fillRoundedRectangle(trackRect.withTop(clampedPos), 2.0f);

    // Console fader cap
    const float capW = std::min(26.0f, static_cast<float>(width) - 2.0f);
    const float capH = 18.0f;
    const juce::Rectangle<float> cap(cx - capW * 0.5f, clampedPos - capH * 0.5f, capW, capH);

    juce::ColourGradient grad(juce::Colour(0xff475569), cap.getTopLeft(),
                              juce::Colour(0xff1e293b), cap.getBottomLeft(), false);
    g.setGradientFill(grad);
    g.fillRoundedRectangle(cap, 3.0f);
    g.setColour(BroadcastPalette::border.brighter(0.45f));
    g.drawRoundedRectangle(cap, 3.0f, 1.0f);

    // Center white reference hairline on fader cap
    g.setColour(BroadcastPalette::textPrimary);
    g.fillRect(cap.getX() + 3.0f, clampedPos - 0.75f, cap.getWidth() - 6.0f, 1.5f);
}

void BroadcastLookAndFeel::drawRotarySlider(juce::Graphics& g, int x, int y, int width, int height,
                                            float sliderPosProportional, float rotaryStartAngle,
                                            float rotaryEndAngle, juce::Slider& slider) {
    const float radius = std::min(static_cast<float>(width), static_cast<float>(height)) * 0.42f;
    const float cx = static_cast<float>(x) + static_cast<float>(width) * 0.5f;
    const float cy = static_cast<float>(y) + static_cast<float>(height) * 0.5f;
    const float angle = rotaryStartAngle + sliderPosProportional * (rotaryEndAngle - rotaryStartAngle);

    // Track arc
    juce::Path bgArc;
    bgArc.addCentredArc(cx, cy, radius, radius, 0.0f, rotaryStartAngle, rotaryEndAngle, true);
    g.setColour(BroadcastPalette::bgDark);
    g.strokePath(bgArc, juce::PathStrokeType(2.5f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

    // Active arc
    const juce::Colour accent = slider.findColour(juce::Slider::rotarySliderFillColourId, true).isTransparent()
                                    ? BroadcastPalette::cyan
                                    : slider.findColour(juce::Slider::rotarySliderFillColourId);
    juce::Path valArc;
    valArc.addCentredArc(cx, cy, radius, radius, 0.0f, rotaryStartAngle, angle, true);
    g.setColour(accent);
    g.strokePath(valArc, juce::PathStrokeType(2.5f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

    // Knob body
    const float bodyR = radius * 0.74f;
    g.setColour(BroadcastPalette::stripHeader);
    g.fillEllipse(cx - bodyR, cy - bodyR, bodyR * 2.0f, bodyR * 2.0f);
    g.setColour(BroadcastPalette::border.brighter(0.3f));
    g.drawEllipse(cx - bodyR, cy - bodyR, bodyR * 2.0f, bodyR * 2.0f, 1.0f);

    // Pointer line
    juce::Path ptr;
    ptr.addRoundedRectangle(-1.2f, -bodyR + 2.0f, 2.4f, bodyR * 0.55f, 1.0f);
    g.setColour(BroadcastPalette::textPrimary);
    g.fillPath(ptr, juce::AffineTransform::rotation(angle).translated(cx, cy));
}

void BroadcastLookAndFeel::drawButtonBackground(juce::Graphics& g, juce::Button& button,
                                                const juce::Colour& backgroundColour,
                                                bool shouldDrawButtonAsHighlighted,
                                                bool shouldDrawButtonAsDown) {
    auto bounds = button.getLocalBounds().toFloat().reduced(0.5f);
    juce::Colour base = backgroundColour;
    if (shouldDrawButtonAsDown) {
        base = base.darker(0.18f);
    } else if (shouldDrawButtonAsHighlighted) {
        base = base.brighter(0.12f);
    }

    g.setColour(base);
    g.fillRoundedRectangle(bounds, 4.0f);
    g.setColour(button.getToggleState() ? base.brighter(0.35f) : BroadcastPalette::border);
    g.drawRoundedRectangle(bounds, 4.0f, 1.0f);
}

juce::Font BroadcastLookAndFeel::getTextButtonFont(juce::TextButton&, int buttonHeight) {
    return juce::Font(juce::FontOptions(std::clamp(static_cast<float>(buttonHeight) * 0.56f, 10.0f, 13.0f),
                                        juce::Font::bold));
}

}  // namespace daw::ui
