#pragma once

#include <array>
#include <string>

#include <juce_gui_basics/juce_gui_basics.h>

#include "audio/io/AudioEngine.h"
#include "plugins/PluginWindowManager.h"

namespace daw::ui {

// Compact 4-visible (bank-switchable 1-4 / 5-8) Insert Rack embedded on every Mixer Strip & Master PGM.
// Left-click empty slot: load VST3/AU plugin from catalog.
// Left-click loaded slot: open/focus native plugin editor window.
// Right-click loaded slot: bypass, wet/dry mix, sidechain source, reorder, latency/CPU info, remove.
class InsertRackStripComponent final : public juce::Component {
public:
    InsertRackStripComponent(daw::audio::AudioEngine& engine,
                             daw::plugins::PluginWindowManager& windowManager,
                             daw::plugins::InsertRack& rack,
                             std::string rackKeyPrefix,
                             std::string rackDisplayTitle);
    ~InsertRackStripComponent() override;

    void tickStatus();
    void resized() override;

private:
    static constexpr int kVisibleSlots = 4;

    void handleSlotClick(int visibleIdx, bool isRightClick);
    void showLoadPluginMenu(int slotIndex, juce::Component* target);
    void showSlotContextMenu(int slotIndex, juce::Component* target);
    void loadPluginIntoSlot(int slotIndex, const juce::PluginDescription& desc);
    std::string windowKeyForSlot(int slotIndex) const;

    daw::audio::AudioEngine& engine_;
    daw::plugins::PluginWindowManager& windowManager_;
    daw::plugins::InsertRack& rack_;
    std::string rackKeyPrefix_;
    std::string rackDisplayTitle_;

    int bankOffset_ = 0;  // 0 (slots 1-4) or 4 (slots 5-8)
    juce::TextButton bankBtn_{"INS 1-4"};

    class SlotButton;
    std::array<std::unique_ptr<SlotButton>, kVisibleSlots> slotButtons_;
};

}  // namespace daw::ui
