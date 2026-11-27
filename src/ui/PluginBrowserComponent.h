#pragma once

#include <memory>
#include <vector>

#include <juce_gui_basics/juce_gui_basics.h>

#include "audio/io/AudioEngine.h"
#include "plugins/PluginWindowManager.h"

namespace daw::ui {

class PluginBrowserComponent final : public juce::Component,
                                     private juce::Timer,
                                     private juce::TableListBoxModel {
public:
    PluginBrowserComponent(daw::audio::AudioEngine& engine,
                           daw::plugins::PluginWindowManager& windowManager);
    ~PluginBrowserComponent() override;

    void refreshCatalog();
    void paint(juce::Graphics& g) override;
    void resized() override;

private:
    class BlacklistModel;

    void timerCallback() override;
    void applyFilters();
    void loadSelectedPluginToTarget();
    void addCustomFolderAsync();

    // Known plugins table model
    int getNumRows() override;
    void paintRowBackground(juce::Graphics& g, int rowNumber, int width, int height, bool rowIsSelected) override;
    void paintCell(juce::Graphics& g, int rowNumber, int columnId, int width, int height, bool rowIsSelected) override;
    void cellClicked(int rowNumber, int columnId, const juce::MouseEvent&) override;
    void cellDoubleClicked(int rowNumber, int columnId, const juce::MouseEvent&) override;

    daw::audio::AudioEngine& engine_;
    daw::plugins::PluginWindowManager& windowManager_;

    // Scanner bar
    juce::TextButton scanBtn_{"Scan Plugins (Out-of-Process)"};
    juce::TextButton fullRescanBtn_{"Full Rescan"};
    juce::TextButton cancelScanBtn_{"Cancel"};
    juce::TextButton addFolderBtn_{"Add Custom Dir..."};
    juce::Label scanStatusLabel_;

    // PDC & Live Low-Latency Controls
    juce::ToggleButton pdcToggle_{"Automatic PDC Enabled"};
    juce::ToggleButton lowLatToggle_{"Live Low-Latency Mode (Auto-Bypass High-Latency Plugins)"};
    juce::Label lowLatThreshLabel_{{}, "Threshold:"};
    juce::Slider lowLatThreshSlider_;
    juce::Label pdcSummaryLabel_;

    // Filters & Quick Insert Target
    juce::TextEditor searchEdit_;
    juce::ComboBox formatFilterBox_;
    juce::ToggleButton favOnlyToggle_{"Favorites Only"};
    juce::Label targetLabel_{{}, "Insert Into:"};
    juce::ComboBox targetChannelBox_;
    juce::TextButton insertNowBtn_{"Insert into Next Free Slot"};

    // Tables
    juce::Label catalogHeader_{{}, "VERIFIED PLUGINS (VST3 / AUDIO UNITS)"};
    juce::TableListBox pluginTable_;
    juce::Label blacklistHeader_{{}, "BLACKLIST (CRASHED / TIMED OUT)"};
    juce::TextButton clearBlacklistBtn_{"Clear Blacklist"};
    juce::TableListBox blacklistTable_;
    std::unique_ptr<BlacklistModel> blacklistModel_;

    std::vector<juce::PluginDescription> filteredPlugins_;
    std::vector<daw::plugins::BlacklistedPlugin> blacklistItems_;
    bool wasScanning_ = false;
    std::unique_ptr<juce::FileChooser> folderChooser_;
};

}  // namespace daw::ui
