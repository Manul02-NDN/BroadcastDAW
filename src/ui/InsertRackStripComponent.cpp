#include "ui/InsertRackStripComponent.h"

#include <cstdio>
#include <map>

#include "ui/BroadcastLookAndFeel.h"

namespace daw::ui {

class InsertRackStripComponent::SlotButton final : public juce::TextButton {
public:
    std::function<void(bool isRightClick)> onSlotMouseDown;

    void mouseUp(const juce::MouseEvent& e) override {
        if (e.mods.isPopupMenu()) {
            if (onSlotMouseDown) onSlotMouseDown(true);
            return;
        }
        if (getLocalBounds().contains(e.getPosition())) {
            if (onSlotMouseDown) onSlotMouseDown(false);
        }
    }
};

InsertRackStripComponent::InsertRackStripComponent(daw::audio::AudioEngine& engine,
                                                   daw::plugins::PluginWindowManager& windowManager,
                                                   daw::plugins::InsertRack& rack,
                                                   std::string rackKeyPrefix,
                                                   std::string rackDisplayTitle)
    : engine_(engine),
      windowManager_(windowManager),
      rack_(rack),
      rackKeyPrefix_(std::move(rackKeyPrefix)),
      rackDisplayTitle_(std::move(rackDisplayTitle)) {
    bankBtn_.setColour(juce::TextButton::buttonColourId, BroadcastPalette::bgDark);
    bankBtn_.setColour(juce::TextButton::textColourOffId, BroadcastPalette::textMuted);
    bankBtn_.onClick = [this]() {
        bankOffset_ = (bankOffset_ == 0) ? 4 : 0;
        bankBtn_.setButtonText(bankOffset_ == 0 ? "INS 1-4" : "INS 5-8");
        tickStatus();
    };
    addAndMakeVisible(bankBtn_);

    for (int i = 0; i < kVisibleSlots; ++i) {
        auto btn = std::make_unique<SlotButton>();
        btn->setButtonText("+");
        btn->onSlotMouseDown = [this, i](bool isRight) { handleSlotClick(i, isRight); };
        addAndMakeVisible(*btn);
        slotButtons_[static_cast<size_t>(i)] = std::move(btn);
    }

    tickStatus();
}

InsertRackStripComponent::~InsertRackStripComponent() = default;

std::string InsertRackStripComponent::windowKeyForSlot(int slotIndex) const {
    return rackKeyPrefix_ + "_slot_" + std::to_string(slotIndex);
}

void InsertRackStripComponent::tickStatus() {
    for (int i = 0; i < kVisibleSlots; ++i) {
        const int slotIdx = bankOffset_ + i;
        const auto st = rack_.slotStatus(slotIdx);
        auto& btn = *slotButtons_[static_cast<size_t>(i)];

        if (!st.occupied) {
            if (btn.getButtonText() != "+") btn.setButtonText("+");
            btn.setColour(juce::TextButton::buttonColourId, BroadcastPalette::bgDark);
            btn.setColour(juce::TextButton::textColourOffId, BroadcastPalette::textMuted.withAlpha(0.55f));
            btn.setTooltip("Slot " + juce::String(slotIdx + 1) + ": Click to insert VST3 / AU plugin");
            continue;
        }

        juce::String label(st.name);
        if (st.watchdogBypassed) {
            label = "[ERR] " + label;
            btn.setColour(juce::TextButton::buttonColourId, BroadcastPalette::red.withAlpha(0.35f));
            btn.setColour(juce::TextButton::textColourOffId, BroadcastPalette::textPrimary);
        } else if (st.lowLatencyBypassed) {
            label = "[LL] " + label;
            btn.setColour(juce::TextButton::buttonColourId, BroadcastPalette::amber.withAlpha(0.32f));
            btn.setColour(juce::TextButton::textColourOffId, BroadcastPalette::amber.brighter(0.25f));
        } else if (st.bypassed) {
            btn.setColour(juce::TextButton::buttonColourId, BroadcastPalette::stripHeader.darker(0.3f));
            btn.setColour(juce::TextButton::textColourOffId, BroadcastPalette::textMuted);
        } else {
            btn.setColour(juce::TextButton::buttonColourId, BroadcastPalette::cyan.withAlpha(0.24f));
            btn.setColour(juce::TextButton::textColourOffId, BroadcastPalette::textPrimary);
        }

        if (btn.getButtonText() != label) btn.setButtonText(label);

        const double sr = engine_.telemetry().snapshot().sampleRate;
        const double latMs = sr > 0.0 ? (static_cast<double>(st.latencySamples) / sr) * 1000.0 : 0.0;
        char tip[192];
        std::snprintf(tip, sizeof(tip), "%s (%s) | Lat: %d smp (%.1f ms) | CPU: %.1f%% | Mix: %.0f%%",
                      st.name.c_str(), st.format.c_str(), st.latencySamples, latMs,
                      st.cpuLoadPercent, st.wetDryMix * 100.0f);
        btn.setTooltip(tip);
    }
}

void InsertRackStripComponent::handleSlotClick(int visibleIdx, bool isRightClick) {
    const int slotIdx = bankOffset_ + visibleIdx;
    auto slotPtr = rack_.slot(slotIdx);
    auto* target = slotButtons_[static_cast<size_t>(visibleIdx)].get();

    if (!slotPtr) {
        showLoadPluginMenu(slotIdx, target);
        return;
    }

    if (isRightClick) {
        showSlotContextMenu(slotIdx, target);
    } else {
        const std::string title = "[" + rackDisplayTitle_ + " | Slot " + std::to_string(slotIdx + 1) + "] " +
                                  slotPtr->description().name.toStdString();
        windowManager_.openOrFocusWindow(windowKeyForSlot(slotIdx), title, slotPtr, true);
    }
}

void InsertRackStripComponent::showLoadPluginMenu(int slotIndex, juce::Component* target) {
    const auto plugins = engine_.pluginHost().knownPlugins();
    juce::PopupMenu menu;

    if (plugins.empty()) {
        menu.addItem(1, "No plugins scanned yet — open Plugins tab & click Scan", false, false);
        menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(target));
        return;
    }

    // Favorites section at top
    juce::PopupMenu favMenu;
    int favCount = 0;
    for (size_t i = 0; i < plugins.size(); ++i) {
        const auto& p = plugins[i];
        if (engine_.pluginHost().isFavorite(daw::plugins::PluginHostManager::makePluginKey(p))) {
            favMenu.addItem(static_cast<int>(i) + 1,
                            p.name + "  [" + p.pluginFormatName + "]");
            ++favCount;
        }
    }
    if (favCount > 0) {
        menu.addSubMenu("Favorites", favMenu);
        menu.addSeparator();
    }

    // Group by Format -> Vendor -> Plugin Name
    std::map<std::string, std::map<std::string, std::vector<size_t>>> tree;
    for (size_t i = 0; i < plugins.size(); ++i) {
        const auto& p = plugins[i];
        const std::string fmt = p.pluginFormatName.toStdString();
        const std::string vendor = p.manufacturerName.isEmpty() ? "Other" : p.manufacturerName.toStdString();
        tree[fmt][vendor].push_back(i);
    }

    for (const auto& [fmt, vendors] : tree) {
        juce::PopupMenu fmtMenu;
        for (const auto& [vendor, indices] : vendors) {
            juce::PopupMenu vMenu;
            for (size_t idx : indices) {
                vMenu.addItem(static_cast<int>(idx) + 1, plugins[idx].name);
            }
            fmtMenu.addSubMenu(vendor, vMenu);
        }
        menu.addSubMenu(fmt, fmtMenu);
    }

    juce::Component::SafePointer<InsertRackStripComponent> safe(this);
    menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(target),
                       [safe, slotIndex, plugins](int res) {
                           if (!safe || res <= 0) return;
                           const size_t idx = static_cast<size_t>(res - 1);
                           if (idx < plugins.size()) {
                               safe->loadPluginIntoSlot(slotIndex, plugins[idx]);
                           }
                       });
}

void InsertRackStripComponent::showSlotContextMenu(int slotIndex, juce::Component* target) {
    auto slotPtr = rack_.slot(slotIndex);
    if (!slotPtr) return;

    const auto st = slotPtr->status();
    const double sr = engine_.telemetry().snapshot().sampleRate;
    const double latMs = sr > 0.0 ? (static_cast<double>(st.latencySamples) / sr) * 1000.0 : 0.0;

    char header[160];
    std::snprintf(header, sizeof(header), "%s [%s] | %d smp (%.1f ms) | CPU %.1f%%",
                  st.name.c_str(), st.format.c_str(), st.latencySamples, latMs, st.cpuLoadPercent);

    juce::PopupMenu menu;
    menu.addSectionHeader(header);
    menu.addItem(1, "Open Plugin Window");
    menu.addItem(2, "Bypass", true, st.bypassed);
    if (st.watchdogBypassed) {
        menu.addItem(3, "Reset Safety Watchdog (NaN Tripped)");
    }

    // Wet/Dry Parallel Mix submenu
    juce::PopupMenu mixMenu;
    mixMenu.addItem(10, "100% Wet", true, st.wetDryMix >= 0.99f);
    mixMenu.addItem(11, "75% Wet", true, st.wetDryMix >= 0.70f && st.wetDryMix < 0.80f);
    mixMenu.addItem(12, "50% Parallel", true, st.wetDryMix >= 0.45f && st.wetDryMix < 0.55f);
    mixMenu.addItem(13, "25% Wet", true, st.wetDryMix >= 0.20f && st.wetDryMix < 0.30f);
    mixMenu.addItem(14, "0% Dry", true, st.wetDryMix <= 0.01f);
    menu.addSubMenu("Wet / Dry Mix", mixMenu);

    // Sidechain Routing submenu (banked for up to 128 input channels)
    juce::PopupMenu scMenu;
    scMenu.addItem(200, "None", st.supportsSidechain,
                   st.sidechainType == daw::plugins::SidechainSourceType::None);
    const int activeIn = engine_.mixer().activeInputCount();
    for (int bankStart = 0; bankStart < activeIn; bankStart += 32) {
        const int bankEnd = std::min(activeIn, bankStart + 32);
        juce::PopupMenu bankMenu;
        for (int ch = bankStart; ch < bankEnd; ++ch) {
            const bool sel = (st.sidechainType == daw::plugins::SidechainSourceType::InputChannel &&
                              st.sidechainIndex == ch);
            bankMenu.addItem(1000 + ch,
                             "Input " + juce::String(ch + 1) + " (" + engine_.mixer().inputName(ch) + ")",
                             st.supportsSidechain, sel);
        }
        scMenu.addSubMenu("Inputs " + juce::String(bankStart + 1) + "-" + juce::String(bankEnd), bankMenu);
    }
    for (int sg = 0; sg < daw::audio::kNumSubgroups; ++sg) {
        const bool sel = (st.sidechainType == daw::plugins::SidechainSourceType::Subgroup &&
                          st.sidechainIndex == sg);
        scMenu.addItem(2000 + sg, engine_.mixer().subgroupName(sg), st.supportsSidechain, sel);
    }
    menu.addSubMenu(st.supportsSidechain ? "Sidechain Source" : "Sidechain (Not Supported)", scMenu);

    menu.addSeparator();
    menu.addItem(20, "Move Slot Up", slotIndex > 0);
    menu.addItem(21, "Move Slot Down", slotIndex + 1 < daw::plugins::kMaxInsertSlots);
    menu.addItem(22, "Replace Plugin...");
    menu.addSeparator();
    menu.addItem(99, "Remove Plugin");

    juce::Component::SafePointer<InsertRackStripComponent> safe(this);
    menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(target),
                       [safe, slotIndex, target](int res) {
                           if (!safe || res == 0) return;
                           auto s = safe->rack_.slot(slotIndex);
                           if (!s) return;

                           if (res == 1) {
                               const std::string title = "[" + safe->rackDisplayTitle_ + " | Slot " +
                                                         std::to_string(slotIndex + 1) + "] " +
                                                         s->description().name.toStdString();
                               safe->windowManager_.openOrFocusWindow(safe->windowKeyForSlot(slotIndex), title, s, true);
                           } else if (res == 2) {
                               s->setBypassed(!s->isBypassed());
                           } else if (res == 3) {
                               s->resetWatchdog();
                           } else if (res >= 10 && res <= 14) {
                               static constexpr float vals[] = {1.0f, 0.75f, 0.5f, 0.25f, 0.0f};
                               s->setWetDryMix(vals[res - 10]);
                           } else if (res == 200) {
                               s->setSidechainSource(daw::plugins::SidechainSourceType::None, 0);
                           } else if (res >= 1000 && res < 1000 + daw::audio::kMaxMixerInputs) {
                               s->setSidechainSource(daw::plugins::SidechainSourceType::InputChannel, res - 1000);
                           } else if (res >= 2000 && res < 2000 + daw::audio::kNumSubgroups) {
                               s->setSidechainSource(daw::plugins::SidechainSourceType::Subgroup, res - 2000);
                           } else if (res == 20) {
                               safe->windowManager_.closeWindow(safe->windowKeyForSlot(slotIndex));
                               safe->windowManager_.closeWindow(safe->windowKeyForSlot(slotIndex - 1));
                               safe->rack_.moveSlot(slotIndex, slotIndex - 1);
                           } else if (res == 21) {
                               safe->windowManager_.closeWindow(safe->windowKeyForSlot(slotIndex));
                               safe->windowManager_.closeWindow(safe->windowKeyForSlot(slotIndex + 1));
                               safe->rack_.moveSlot(slotIndex, slotIndex + 1);
                           } else if (res == 22) {
                               safe->showLoadPluginMenu(slotIndex, target);
                           } else if (res == 99) {
                               safe->windowManager_.closeWindow(safe->windowKeyForSlot(slotIndex));
                               safe->rack_.removePlugin(slotIndex);
                           }
                           safe->tickStatus();
                       });
}

void InsertRackStripComponent::loadPluginIntoSlot(int slotIndex, const juce::PluginDescription& desc) {
    const auto snap = engine_.telemetry().snapshot();
    std::string err;
    auto inst = engine_.pluginHost().createPluginInstance(
        desc, snap.sampleRate > 0.0 ? snap.sampleRate : 48000.0, std::max(128, snap.bufferSize), &err);
    if (!inst) {
        juce::AlertWindow::showMessageBoxAsync(
            juce::MessageBoxIconType::WarningIcon,
            "Failed to Load Plugin",
            "Could not instantiate '" + desc.name + "':\n" + juce::String(err));
        return;
    }

    windowManager_.closeWindow(windowKeyForSlot(slotIndex));
    auto newSlot = rack_.setPlugin(slotIndex, std::move(inst), desc);
    tickStatus();

    if (newSlot) {
        const std::string title = "[" + rackDisplayTitle_ + " | Slot " + std::to_string(slotIndex + 1) + "] " +
                                  desc.name.toStdString();
        windowManager_.openOrFocusWindow(windowKeyForSlot(slotIndex), title, newSlot, true);
    }
}

void InsertRackStripComponent::resized() {
    auto r = getLocalBounds();
    bankBtn_.setBounds(r.removeFromTop(15));
    r.removeFromTop(2);
    const int slotH = std::max(15, (r.getHeight() - (kVisibleSlots - 1) * 2) / kVisibleSlots);
    for (int i = 0; i < kVisibleSlots; ++i) {
        slotButtons_[static_cast<size_t>(i)]->setBounds(r.removeFromTop(slotH));
        r.removeFromTop(2);
    }
}

}  // namespace daw::ui
