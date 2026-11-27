#include "ui/PluginBrowserComponent.h"

#include <cstdio>

#include "ui/BroadcastLookAndFeel.h"

namespace daw::ui {

class PluginBrowserComponent::BlacklistModel final : public juce::TableListBoxModel {
public:
    explicit BlacklistModel(const std::vector<daw::plugins::BlacklistedPlugin>& items) : items_(items) {}

    int getNumRows() override { return static_cast<int>(items_.size()); }

    void paintRowBackground(juce::Graphics& g, int rowNumber, int /*w*/, int /*h*/, bool sel) override {
        g.fillAll(sel ? BroadcastPalette::red.withAlpha(0.25f)
                      : ((rowNumber % 2 == 0) ? BroadcastPalette::panelBg : BroadcastPalette::stripBg));
    }

    void paintCell(juce::Graphics& g, int rowNumber, int colId, int w, int h, bool /*sel*/) override {
        if (rowNumber < 0 || rowNumber >= static_cast<int>(items_.size())) return;
        const auto& b = items_[static_cast<size_t>(rowNumber)];
        juce::String txt;
        if (colId == 1) txt = juce::String(b.format);
        else if (colId == 2) txt = juce::File(b.fileOrIdentifier).getFileName();
        else if (colId == 3) txt = juce::String(b.reason);
        g.setColour(colId == 3 ? BroadcastPalette::amber : BroadcastPalette::textPrimary);
        g.setFont(juce::Font(juce::FontOptions(11.5f)));
        g.drawText(txt, 6, 0, w - 10, h, juce::Justification::centredLeft, true);
    }

private:
    const std::vector<daw::plugins::BlacklistedPlugin>& items_;
};

PluginBrowserComponent::PluginBrowserComponent(daw::audio::AudioEngine& engine,
                                               daw::plugins::PluginWindowManager& windowManager)
    : engine_(engine), windowManager_(windowManager) {
    scanBtn_.setColour(juce::TextButton::buttonColourId, BroadcastPalette::cyan);
    scanBtn_.setColour(juce::TextButton::textColourOffId, BroadcastPalette::bgDark);
    scanBtn_.onClick = [this]() { engine_.pluginHost().startAsyncScan(false); };
    addAndMakeVisible(scanBtn_);

    fullRescanBtn_.onClick = [this]() { engine_.pluginHost().startAsyncScan(true); };
    addAndMakeVisible(fullRescanBtn_);

    cancelScanBtn_.setEnabled(false);
    cancelScanBtn_.onClick = [this]() { engine_.pluginHost().cancelScan(); };
    addAndMakeVisible(cancelScanBtn_);

    addFolderBtn_.onClick = [this]() { addCustomFolderAsync(); };
    addAndMakeVisible(addFolderBtn_);

    scanStatusLabel_.setFont(juce::Font(juce::FontOptions(12.0f)));
    scanStatusLabel_.setColour(juce::Label::textColourId, BroadcastPalette::textMuted);
    addAndMakeVisible(scanStatusLabel_);

    // PDC & Low-Latency controls
    pdcToggle_.setToggleState(engine_.mixer().isPdcEnabled(), juce::dontSendNotification);
    pdcToggle_.onClick = [this]() {
        engine_.mixer().setPdcEnabled(pdcToggle_.getToggleState());
    };
    addAndMakeVisible(pdcToggle_);

    lowLatToggle_.setToggleState(engine_.mixer().isLowLatencyMode(), juce::dontSendNotification);
    lowLatToggle_.onClick = [this]() {
        engine_.mixer().setLowLatencyMode(lowLatToggle_.getToggleState());
    };
    addAndMakeVisible(lowLatToggle_);

    addAndMakeVisible(lowLatThreshLabel_);
    lowLatThreshSlider_.setSliderStyle(juce::Slider::LinearHorizontal);
    lowLatThreshSlider_.setTextBoxStyle(juce::Slider::TextBoxRight, false, 56, 22);
    lowLatThreshSlider_.setRange(0.5, 20.0, 0.5);
    lowLatThreshSlider_.setTextValueSuffix(" ms");
    lowLatThreshSlider_.setValue(engine_.mixer().lowLatencyThresholdMs(), juce::dontSendNotification);
    lowLatThreshSlider_.onValueChange = [this]() {
        engine_.mixer().setLowLatencyThresholdMs(static_cast<float>(lowLatThreshSlider_.getValue()));
    };
    addAndMakeVisible(lowLatThreshSlider_);

    pdcSummaryLabel_.setFont(juce::Font(juce::FontOptions(12.0f, juce::Font::bold)));
    pdcSummaryLabel_.setJustificationType(juce::Justification::centredRight);
    pdcSummaryLabel_.setColour(juce::Label::textColourId, BroadcastPalette::cyan);
    addAndMakeVisible(pdcSummaryLabel_);

    // Filter controls
    searchEdit_.setTextToShowWhenEmpty("Search plugin name, vendor, or category...", BroadcastPalette::textMuted);
    searchEdit_.onTextChange = [this]() { applyFilters(); };
    addAndMakeVisible(searchEdit_);

    formatFilterBox_.addItem("All Formats", 1);
    formatFilterBox_.addItem("AudioUnit", 2);
    formatFilterBox_.addItem("VST3", 3);
    formatFilterBox_.setSelectedId(1, juce::dontSendNotification);
    formatFilterBox_.onChange = [this]() { applyFilters(); };
    addAndMakeVisible(formatFilterBox_);

    favOnlyToggle_.onClick = [this]() { applyFilters(); };
    addAndMakeVisible(favOnlyToggle_);

    addAndMakeVisible(targetLabel_);
    int id = 1;
    for (int i = 0; i < engine_.mixer().activeInputCount(); ++i) {
        targetChannelBox_.addItem("Ch " + juce::String(i + 1) + " (" + engine_.mixer().inputName(i) + ")", id++);
    }
    for (int sg = 0; sg < daw::audio::kNumSubgroups; ++sg) {
        targetChannelBox_.addItem(engine_.mixer().subgroupName(sg), 100 + sg);
    }
    for (int a = 0; a < daw::audio::kNumAuxBuses; ++a) {
        targetChannelBox_.addItem(engine_.mixer().auxName(a), 200 + a);
    }
    targetChannelBox_.addItem("Master Broadcast PGM", 300);
    targetChannelBox_.setSelectedId(1, juce::dontSendNotification);
    addAndMakeVisible(targetChannelBox_);

    insertNowBtn_.onClick = [this]() { loadSelectedPluginToTarget(); };
    addAndMakeVisible(insertNowBtn_);

    // Catalog table
    catalogHeader_.setFont(juce::Font(juce::FontOptions(12.0f, juce::Font::bold)));
    catalogHeader_.setColour(juce::Label::textColourId, BroadcastPalette::cyan);
    addAndMakeVisible(catalogHeader_);

    pluginTable_.setModel(this);
    pluginTable_.setColour(juce::ListBox::backgroundColourId, BroadcastPalette::bgDark);
    pluginTable_.setColour(juce::ListBox::outlineColourId, BroadcastPalette::border);
    pluginTable_.setOutlineThickness(1);
    pluginTable_.getHeader().addColumn("*", 1, 30);
    pluginTable_.getHeader().addColumn("Plugin Name", 2, 230);
    pluginTable_.getHeader().addColumn("Vendor", 3, 160);
    pluginTable_.getHeader().addColumn("Format", 4, 88);
    pluginTable_.getHeader().addColumn("Category", 5, 110);
    pluginTable_.getHeader().addColumn("I/O", 6, 70);
    addAndMakeVisible(pluginTable_);

    // Blacklist table
    blacklistHeader_.setFont(juce::Font(juce::FontOptions(12.0f, juce::Font::bold)));
    blacklistHeader_.setColour(juce::Label::textColourId, BroadcastPalette::amber);
    addAndMakeVisible(blacklistHeader_);

    clearBlacklistBtn_.onClick = [this]() {
        engine_.pluginHost().clearBlacklist();
        refreshCatalog();
    };
    addAndMakeVisible(clearBlacklistBtn_);

    blacklistModel_ = std::make_unique<BlacklistModel>(blacklistItems_);
    blacklistTable_.setModel(blacklistModel_.get());
    blacklistTable_.setColour(juce::ListBox::backgroundColourId, BroadcastPalette::bgDark);
    blacklistTable_.setColour(juce::ListBox::outlineColourId, BroadcastPalette::border);
    blacklistTable_.setOutlineThickness(1);
    blacklistTable_.getHeader().addColumn("Fmt", 1, 68);
    blacklistTable_.getHeader().addColumn("Bundle", 2, 125);
    blacklistTable_.getHeader().addColumn("Failure Reason", 3, 160);
    addAndMakeVisible(blacklistTable_);

    refreshCatalog();
    startTimerHz(10);
}

PluginBrowserComponent::~PluginBrowserComponent() {
    stopTimer();
    blacklistTable_.setModel(nullptr);
    pluginTable_.setModel(nullptr);
}

void PluginBrowserComponent::refreshCatalog() {
    blacklistItems_ = engine_.pluginHost().blacklist();
    blacklistTable_.updateContent();
    blacklistTable_.repaint();
    applyFilters();
}

void PluginBrowserComponent::applyFilters() {
    const auto all = engine_.pluginHost().knownPlugins();
    const juce::String query = searchEdit_.getText().trim().toLowerCase();
    const int fmtId = formatFilterBox_.getSelectedId();
    const bool favOnly = favOnlyToggle_.getToggleState();

    filteredPlugins_.clear();
    for (const auto& p : all) {
        if (fmtId == 2 && p.pluginFormatName != "AudioUnit") continue;
        if (fmtId == 3 && p.pluginFormatName != "VST3") continue;
        if (favOnly && !engine_.pluginHost().isFavorite(daw::plugins::PluginHostManager::makePluginKey(p))) {
            continue;
        }
        if (query.isNotEmpty()) {
            const bool match = p.name.toLowerCase().contains(query) ||
                               p.manufacturerName.toLowerCase().contains(query) ||
                               p.category.toLowerCase().contains(query);
            if (!match) continue;
        }
        filteredPlugins_.push_back(p);
    }

    catalogHeader_.setText("VERIFIED PLUGINS (" + juce::String(filteredPlugins_.size()) + " / " +
                               juce::String(all.size()) + ")",
                           juce::dontSendNotification);
    pluginTable_.updateContent();
    pluginTable_.repaint();
}

void PluginBrowserComponent::addCustomFolderAsync() {
    folderChooser_ = std::make_unique<juce::FileChooser>(
        "Select Custom VST3 / AU Plugin Directory",
        juce::File("/Library/Audio/Plug-Ins"));
    juce::Component::SafePointer<PluginBrowserComponent> safe(this);
    folderChooser_->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
                                [safe](const juce::FileChooser& fc) {
                                    if (!safe) return;
                                    const auto dir = fc.getResult();
                                    if (!dir.isDirectory()) return;
                                    safe->engine_.pluginHost().addCustomSearchDir(dir.getFullPathName().toStdString());
                                    safe->scanStatusLabel_.setText("Added folder: " + dir.getFullPathName(),
                                                                   juce::dontSendNotification);
                                });
}

void PluginBrowserComponent::loadSelectedPluginToTarget() {
    const int row = pluginTable_.getSelectedRow();
    if (row < 0 || row >= static_cast<int>(filteredPlugins_.size())) return;

    const auto& desc = filteredPlugins_[static_cast<size_t>(row)];
    const int targetId = targetChannelBox_.getSelectedId();

    daw::plugins::InsertRack* rack = nullptr;
    std::string keyPrefix;
    std::string displayTitle;

    if (targetId >= 1 && targetId < 100) {
        const int ch = targetId - 1;
        rack = &engine_.mixer().inputRack(ch);
        keyPrefix = "in_" + std::to_string(ch);
        displayTitle = engine_.mixer().inputName(ch);
    } else if (targetId >= 100 && targetId < 200) {
        const int sg = targetId - 100;
        rack = &engine_.mixer().subgroupRack(sg);
        keyPrefix = "sg_" + std::to_string(sg);
        displayTitle = engine_.mixer().subgroupName(sg);
    } else if (targetId >= 200 && targetId < 300) {
        const int aux = targetId - 200;
        rack = &engine_.mixer().auxRack(aux);
        keyPrefix = "aux_" + std::to_string(aux);
        displayTitle = engine_.mixer().auxName(aux);
    } else if (targetId == 300) {
        rack = &engine_.mixer().masterRack();
        keyPrefix = "master";
        displayTitle = "Master PGM";
    }

    if (!rack) return;

    int freeSlot = -1;
    for (int s = 0; s < daw::plugins::kMaxInsertSlots; ++s) {
        if (!rack->slot(s)) {
            freeSlot = s;
            break;
        }
    }
    if (freeSlot < 0) {
        scanStatusLabel_.setText("All 8 insert slots are full on " + juce::String(displayTitle),
                                 juce::dontSendNotification);
        return;
    }

    const auto snap = engine_.telemetry().snapshot();
    std::string err;
    auto inst = engine_.pluginHost().createPluginInstance(
        desc, snap.sampleRate > 0.0 ? snap.sampleRate : 48000.0, std::max(128, snap.bufferSize), &err);
    if (!inst) {
        scanStatusLabel_.setText("Load failed: " + juce::String(err), juce::dontSendNotification);
        return;
    }

    auto slotPtr = rack->setPlugin(freeSlot, std::move(inst), desc);
    if (slotPtr) {
        const std::string title = "[" + displayTitle + " | Slot " + std::to_string(freeSlot + 1) + "] " +
                                  desc.name.toStdString();
        windowManager_.openOrFocusWindow(keyPrefix + "_slot_" + std::to_string(freeSlot), title, slotPtr, true);
        scanStatusLabel_.setText("Loaded " + desc.name + " into " + juce::String(displayTitle) +
                                     " Slot " + juce::String(freeSlot + 1),
                                 juce::dontSendNotification);
    }
}

void PluginBrowserComponent::timerCallback() {
    if (!isShowing()) return;

    const auto p = engine_.pluginHost().progress();
    const bool scanning = p.scanning;
    scanBtn_.setEnabled(!scanning);
    fullRescanBtn_.setEnabled(!scanning);
    cancelScanBtn_.setEnabled(scanning);

    if (scanning) {
        scanStatusLabel_.setText("Scanning [" + juce::String(p.completed) + "/" + juce::String(p.total) +
                                     "] Found: " + juce::String(p.foundCount) +
                                     " | Blacklisted: " + juce::String(p.blacklistedCount) +
                                     " — " + juce::File(p.currentItem).getFileName(),
                                 juce::dontSendNotification);
        wasScanning_ = true;
    } else if (wasScanning_) {
        wasScanning_ = false;
        refreshCatalog();
        scanStatusLabel_.setText("Scan complete: " + juce::String(engine_.pluginHost().knownPlugins().size()) +
                                     " plugins ready, " + juce::String(blacklistItems_.size()) + " blacklisted.",
                                 juce::dontSendNotification);
    }

    lowLatToggle_.setToggleState(engine_.mixer().isLowLatencyMode(), juce::dontSendNotification);
    const auto t = engine_.telemetry().snapshot();
    char pdcBuf[96];
    std::snprintf(pdcBuf, sizeof(pdcBuf), "Total PDC: %d smp (%.2f ms)",
                  t.pdcLatencySamples, t.pdcLatencyMs);
    pdcSummaryLabel_.setText(pdcBuf, juce::dontSendNotification);
}

int PluginBrowserComponent::getNumRows() {
    return static_cast<int>(filteredPlugins_.size());
}

void PluginBrowserComponent::paintRowBackground(juce::Graphics& g, int rowNumber, int /*w*/, int /*h*/,
                                                bool rowIsSelected) {
    g.fillAll(rowIsSelected ? BroadcastPalette::cyan.withAlpha(0.24f)
                            : ((rowNumber % 2 == 0) ? BroadcastPalette::panelBg : BroadcastPalette::stripBg));
}

void PluginBrowserComponent::paintCell(juce::Graphics& g, int rowNumber, int colId, int w, int h,
                                       bool /*rowIsSelected*/) {
    if (rowNumber < 0 || rowNumber >= static_cast<int>(filteredPlugins_.size())) return;
    const auto& p = filteredPlugins_[static_cast<size_t>(rowNumber)];
    const bool fav = engine_.pluginHost().isFavorite(daw::plugins::PluginHostManager::makePluginKey(p));

    juce::String txt;
    switch (colId) {
        case 1: txt = fav ? "*" : ""; break;
        case 2: txt = p.name; break;
        case 3: txt = p.manufacturerName; break;
        case 4: txt = p.pluginFormatName; break;
        case 5: txt = p.category; break;
        case 6: txt = juce::String(p.numInputChannels) + "->" + juce::String(p.numOutputChannels); break;
        default: break;
    }

    g.setColour(colId == 1 ? BroadcastPalette::amber
                           : (colId == 4 ? BroadcastPalette::cyan : BroadcastPalette::textPrimary));
    g.setFont(juce::Font(juce::FontOptions(12.0f, colId == 2 ? juce::Font::bold : juce::Font::plain)));
    g.drawText(txt, 6, 0, w - 10, h, colId == 1 ? juce::Justification::centred : juce::Justification::centredLeft, true);
}

void PluginBrowserComponent::cellClicked(int rowNumber, int columnId, const juce::MouseEvent&) {
    if (columnId == 1 && rowNumber >= 0 && rowNumber < static_cast<int>(filteredPlugins_.size())) {
        const auto key = daw::plugins::PluginHostManager::makePluginKey(
            filteredPlugins_[static_cast<size_t>(rowNumber)]);
        engine_.pluginHost().setFavorite(key, !engine_.pluginHost().isFavorite(key));
        pluginTable_.repaintRow(rowNumber);
    }
}

void PluginBrowserComponent::cellDoubleClicked(int rowNumber, int columnId, const juce::MouseEvent&) {
    if (columnId != 1 && rowNumber >= 0) {
        pluginTable_.selectRow(rowNumber);
        loadSelectedPluginToTarget();
    }
}

void PluginBrowserComponent::paint(juce::Graphics& g) {
    g.fillAll(BroadcastPalette::bgDark);
    auto topCard = getLocalBounds().reduced(10).removeFromTop(104).toFloat();
    g.setColour(BroadcastPalette::panelBg);
    g.fillRoundedRectangle(topCard, 6.0f);
    g.setColour(BroadcastPalette::border);
    g.drawRoundedRectangle(topCard, 6.0f, 1.0f);
}

void PluginBrowserComponent::resized() {
    auto area = getLocalBounds().reduced(10);
    auto topCard = area.removeFromTop(104).reduced(10, 8);

    auto row1 = topCard.removeFromTop(26);
    scanBtn_.setBounds(row1.removeFromLeft(210));
    row1.removeFromLeft(6);
    fullRescanBtn_.setBounds(row1.removeFromLeft(96));
    row1.removeFromLeft(6);
    cancelScanBtn_.setBounds(row1.removeFromLeft(74));
    row1.removeFromLeft(6);
    addFolderBtn_.setBounds(row1.removeFromLeft(130));
    row1.removeFromLeft(12);
    scanStatusLabel_.setBounds(row1);

    topCard.removeFromTop(6);
    auto row2 = topCard.removeFromTop(26);
    pdcToggle_.setBounds(row2.removeFromLeft(185));
    row2.removeFromLeft(8);
    lowLatToggle_.setBounds(row2.removeFromLeft(360));
    row2.removeFromLeft(8);
    lowLatThreshLabel_.setBounds(row2.removeFromLeft(74));
    lowLatThreshSlider_.setBounds(row2.removeFromLeft(170));
    pdcSummaryLabel_.setBounds(row2);

    topCard.removeFromTop(6);
    auto row3 = topCard.removeFromTop(26);
    searchEdit_.setBounds(row3.removeFromLeft(280));
    row3.removeFromLeft(8);
    formatFilterBox_.setBounds(row3.removeFromLeft(120));
    row3.removeFromLeft(8);
    favOnlyToggle_.setBounds(row3.removeFromLeft(120));
    row3.removeFromLeft(16);
    targetLabel_.setBounds(row3.removeFromLeft(74));
    targetChannelBox_.setBounds(row3.removeFromLeft(185));
    row3.removeFromLeft(6);
    insertNowBtn_.setBounds(row3.removeFromLeft(175));

    area.removeFromTop(10);
    auto rightCol = area.removeFromRight(365);
    area.removeFromLeft(0);
    auto leftCol = area.withTrimmedRight(10);

    catalogHeader_.setBounds(leftCol.removeFromTop(22));
    pluginTable_.setBounds(leftCol);

    auto blHeaderRow = rightCol.removeFromTop(22);
    clearBlacklistBtn_.setBounds(blHeaderRow.removeFromRight(105));
    blacklistHeader_.setBounds(blHeaderRow);
    blacklistTable_.setBounds(rightCol);
}

}  // namespace daw::ui
