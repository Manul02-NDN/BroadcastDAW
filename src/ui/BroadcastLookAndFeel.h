#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

namespace daw::ui {

struct BroadcastPalette {
    static inline const juce::Colour bgDark      {0xff101318};
    static inline const juce::Colour panelBg     {0xff171c24};
    static inline const juce::Colour stripBg     {0xff1d232d};
    static inline const juce::Colour stripHeader {0xff252c38};
    static inline const juce::Colour border      {0xff2c3545};
    static inline const juce::Colour cyan        {0xff2ec4e6};
    static inline const juce::Colour green       {0xff22c55e};
    static inline const juce::Colour amber       {0xfff59e0b};
    static inline const juce::Colour red         {0xffef4444};
    static inline const juce::Colour textPrimary {0xffedf2f7};
    static inline const juce::Colour textMuted   {0xff94a3b8};
};

class BroadcastLookAndFeel final : public juce::LookAndFeel_V4 {
public:
    BroadcastLookAndFeel();

    void drawLinearSlider(juce::Graphics& g, int x, int y, int width, int height,
                          float sliderPos, float minSliderPos, float maxSliderPos,
                          juce::Slider::SliderStyle style, juce::Slider& slider) override;

    void drawRotarySlider(juce::Graphics& g, int x, int y, int width, int height,
                          float sliderPosProportional, float rotaryStartAngle,
                          float rotaryEndAngle, juce::Slider& slider) override;

    void drawButtonBackground(juce::Graphics& g, juce::Button& button,
                              const juce::Colour& backgroundColour,
                              bool shouldDrawButtonAsHighlighted,
                              bool shouldDrawButtonAsDown) override;

    juce::Font getTextButtonFont(juce::TextButton&, int buttonHeight) override;
};

}  // namespace daw::ui
