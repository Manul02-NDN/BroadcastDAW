#pragma once

#include <memory>
#include <vector>

#include <juce_gui_basics/juce_gui_basics.h>

#include "audio/io/AudioEngine.h"

namespace daw::ui {

class IoPatchbayComponent final : public juce::Component {
public:
    explicit IoPatchbayComponent(daw::audio::AudioEngine& engine);
    ~IoPatchbayComponent() override;

    void refreshFromEngine();
    void paint(juce::Graphics& g) override;
    void resized() override;

private:
    class InputPatchRow;
    class OutputRouteRow;

    void populateDeviceBoxes();
    void rebuildPatchRows();
    void saveProfileAsync();
    void loadProfileAsync();

    daw::audio::AudioEngine& engine_;

    // Hardware & Clock Controls
    juce::ToggleButton aoipOnlyToggle_{"CrossLink AoIP-Only Clock (No Soundcard)"};
    juce::Label inDevLabel_{{}, "Input Device:"};
    juce::ComboBox inDevBox_;
    juce::Label outDevLabel_{{}, "Output Device:"};
    juce::ComboBox outDevBox_;
    juce::Label srLabel_{{}, "Sample Rate:"};
    juce::ComboBox srBox_;
    juce::Label bsLabel_{{}, "Buffer Size:"};
    juce::ComboBox bsBox_;

    // Broadcast Signal Generator
    juce::Label sigGenLabel_{{}, "Test Signal:"};
    juce::ComboBox sigTypeBox_;
    juce::ComboBox sigLevelBox_;
    juce::ToggleButton sigMasterToggle_{"Inject to Master"};

    // Profile Buttons
    juce::TextButton saveProfileBtn_{"Save I/O Profile"};
    juce::TextButton loadProfileBtn_{"Load I/O Profile"};
    juce::TextButton resetPatchBtn_{"Reset Defaults"};
    juce::Label statusLabel_;

    // Patchbay Panels
    juce::Label inputPatchHeader_{{}, "MIXER INPUT PATCH (Hardware + CrossLink RX + Tone)"};
    juce::Viewport inputPatchViewport_;
    juce::Component inputPatchContainer_;
    std::vector<std::unique_ptr<InputPatchRow>> inputRows_;

    juce::Label hwOutHeader_{{}, "HARDWARE OUTPUT MATRIX (1-to-Many)"};
    juce::Viewport hwOutViewport_;
    juce::Component hwOutContainer_;
    std::vector<std::unique_ptr<OutputRouteRow>> hwOutRows_;

    juce::Label clTxHeader_{{}, "CROSSLINK AoIP TX MATRIX (1-to-Many)"};
    juce::Viewport clTxViewport_;
    juce::Component clTxContainer_;
    std::vector<std::unique_ptr<OutputRouteRow>> clTxRows_;

    std::unique_ptr<juce::FileChooser> activeChooser_;
};

}  // namespace daw::ui
