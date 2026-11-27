#pragma once

#include <memory>

#include <juce_gui_basics/juce_gui_basics.h>

#include "audio/io/AudioEngine.h"
#include "plugins/PluginWindowManager.h"
#include "project/SceneManager.h"
#include "ui/BroadcastLookAndFeel.h"

namespace daw::ui {

class MixerConsoleComponent;
class IoPatchbayComponent;
class CrossLinkPanelComponent;
class PluginBrowserComponent;
class MultitrackPanelComponent;
class MidiControlPanelComponent;
class BroadcastPanelComponent;

class MainComponent final : public juce::Component, private juce::Timer {
public:
    MainComponent();
    ~MainComponent() override;

    void paint(juce::Graphics& g) override;
    void resized() override;

private:
    void timerCallback() override;
    void switchTab(int index);
    void saveProjectAsync();
    void loadProjectAsync();

    BroadcastLookAndFeel lookAndFeel_;
    daw::audio::AudioEngine engine_;
    daw::plugins::PluginWindowManager pluginWindowManager_;
    daw::project::SceneManager sceneManager_;
    std::unique_ptr<juce::FileChooser> projectChooser_;
    int autosaveTickCounter_ = 0;

    // Top Broadcast Status Header
    juce::Label titleLabel_;
    juce::TextButton mixerTabBtn_{"Mixer"};
    juce::TextButton ioTabBtn_{"I/O Matrix"};
    juce::TextButton crossLinkTabBtn_{"CrossLink"};
    juce::TextButton pluginsTabBtn_{"Plugins"};
    juce::TextButton recorderTabBtn_{"Recorder"};
    juce::TextButton midiTabBtn_{"MIDI"};
    juce::TextButton broadcastTabBtn_{"Broadcast"};

    juce::Label engineTelemetryLabel_;
    juce::Label crossLinkBadgeLabel_;
    juce::TextButton saveProjectBtn_{"Save"};
    juce::TextButton loadProjectBtn_{"Load"};
    juce::TextButton quickRecBtn_{"REC"};
    juce::TextButton quickMarkerBtn_{"+MKR"};
    juce::TextButton lowLatencyBtn_{"LOW LAT"};
    juce::TextButton clearSoloBtn_{"SOLO"};
    juce::TextButton clearClipBtn_{"CLIP"};

    std::unique_ptr<MixerConsoleComponent> mixerView_;
    std::unique_ptr<IoPatchbayComponent> ioView_;
    std::unique_ptr<CrossLinkPanelComponent> crossLinkView_;
    std::unique_ptr<PluginBrowserComponent> pluginsView_;
    std::unique_ptr<MultitrackPanelComponent> recorderView_;
    std::unique_ptr<MidiControlPanelComponent> midiView_;
    std::unique_ptr<BroadcastPanelComponent> broadcastView_;
    int activeTab_ = 0;
};

}  // namespace daw::ui
