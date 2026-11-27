#include "ui/CrossLinkPanelComponent.h"

#include <cstdio>
#include <thread>

#include "ui/BroadcastLookAndFeel.h"

namespace daw::ui {

CrossLinkPanelComponent::CrossLinkPanelComponent(daw::audio::AudioEngine& engine) : engine_(engine) {
    sdkInfoLabel_.setText(
        "CrossLink Audio SDK v" + daw::clink::CrossLinkEngine::sdkVersion() +
            "  |  SIMD: " + daw::clink::CrossLinkEngine::simdInfo() +
            (daw::clink::CrossLinkEngine::checkAbi() ? "  |  ABI OK" : "  |  ABI MISMATCH"),
        juce::dontSendNotification);
    sdkInfoLabel_.setFont(juce::Font(juce::FontOptions(13.0f, juce::Font::bold)));
    sdkInfoLabel_.setColour(juce::Label::textColourId, BroadcastPalette::cyan);
    addAndMakeVisible(sdkInfoLabel_);

    clockStatusLabel_.setFont(juce::Font(juce::FontOptions(12.5f, juce::Font::bold)));
    clockStatusLabel_.setJustificationType(juce::Justification::centredRight);
    addAndMakeVisible(clockStatusLabel_);

    statsDetailLabel_.setFont(juce::Font(juce::FontOptions(12.0f)));
    statsDetailLabel_.setColour(juce::Label::textColourId, BroadcastPalette::textMuted);
    addAndMakeVisible(statsDetailLabel_);

    const auto cfg = engine_.crossLink().config();

    addAndMakeVisible(nodeNameLabel_);
    nodeNameEdit_.setText(cfg.nodeName, false);
    addAndMakeVisible(nodeNameEdit_);

    addAndMakeVisible(rxPortLabel_);
    rxPortEdit_.setText(juce::String(cfg.rxPort), false);
    addAndMakeVisible(rxPortEdit_);

    addAndMakeVisible(destIpLabel_);
    destIpEdit_.setText(cfg.destIp, false);
    addAndMakeVisible(destIpEdit_);

    addAndMakeVisible(destPortLabel_);
    destPortEdit_.setText(juce::String(cfg.txDestPort), false);
    addAndMakeVisible(destPortEdit_);

    addAndMakeVisible(chCountLabel_);
    for (int ch : {2, 4, 8, 16, 32, 64}) chCountBox_.addItem(juce::String(ch) + " ch", ch);
    chCountBox_.setSelectedId(cfg.numRxChannels, juce::dontSendNotification);
    addAndMakeVisible(chCountBox_);

    addAndMakeVisible(srLabel_);
    srBox_.addItem("48000 Hz", 48000);
    srBox_.addItem("96000 Hz", 96000);
    srBox_.setSelectedId(cfg.sampleRate, juce::dontSendNotification);
    addAndMakeVisible(srBox_);

    addAndMakeVisible(codecLabel_);
    codecBox_.addItem("PCM 32-bit Float (Lossless)", 1);
    codecBox_.addItem("PCM 24-bit Packed (Lossless)", 2);
    codecBox_.addItem("PCM 16-bit (Lossless)", 3);
    codecBox_.addItem("Opus CELT 256 kbps/ch", 4);
    codecBox_.addItem("Opus CELT 192 kbps/ch", 5);
    codecBox_.addItem("Opus CELT 128 kbps/ch", 6);
    codecBox_.addItem("Opus CELT 96 kbps/ch", 7);
    codecBox_.addItem("Opus CELT 64 kbps/ch", 8);
    codecBox_.addItem("IMA-ADPCM", 9);
    codecBox_.setSelectedId(cfg.audioCodec + 1, juce::dontSendNotification);
    codecBox_.onChange = [this]() {
        const int profile = std::max(0, codecBox_.getSelectedId() - 1);
        engine_.crossLink().setAudioCodec(profile);
    };
    addAndMakeVisible(codecBox_);

    addAndMakeVisible(latencyLabel_);
    latencySlider_.setSliderStyle(juce::Slider::LinearHorizontal);
    latencySlider_.setTextBoxStyle(juce::Slider::TextBoxRight, false, 62, 22);
    latencySlider_.setRange(2.0, 2000.0, 1.0);
    latencySlider_.setSkewFactorFromMidPoint(40.0);
    latencySlider_.setTextValueSuffix(" ms");
    latencySlider_.setValue(cfg.latencyMs, juce::dontSendNotification);
    latencySlider_.onValueChange = [this]() {
        engine_.crossLink().setLatencyMs(static_cast<uint32_t>(latencySlider_.getValue()));
    };
    addAndMakeVisible(latencySlider_);

    adaptiveJitterToggle_.setToggleState(cfg.adaptiveJitter, juce::dontSendNotification);
    adaptiveJitterToggle_.onClick = [this]() {
        engine_.crossLink().setAdaptiveJitter(adaptiveJitterToggle_.getToggleState());
    };
    addAndMakeVisible(adaptiveJitterToggle_);

    wifiRedundancyToggle_.setToggleState(cfg.wifiRedundancy, juce::dontSendNotification);
    wifiRedundancyToggle_.onClick = [this]() {
        engine_.crossLink().setWifiRedundancy(wifiRedundancyToggle_.getToggleState(), 1500);
    };
    addAndMakeVisible(wifiRedundancyToggle_);

    discoveryAnnounceToggle_.setToggleState(cfg.enableDiscovery, juce::dontSendNotification);
    addAndMakeVisible(discoveryAnnounceToggle_);

    addAndMakeVisible(priNicLabel_);
    addAndMakeVisible(priNicBox_);
    addAndMakeVisible(secNicLabel_);
    addAndMakeVisible(secNicBox_);
    refreshNicsBtn_.onClick = [this]() { refreshInterfaces(); };
    addAndMakeVisible(refreshNicsBtn_);

    auto updateNicsLive = [this]() {
        const auto getIp = [this](const juce::ComboBox& b) -> std::string {
            const int idx = b.getSelectedId() - 2;
            if (idx >= 0 && idx < static_cast<int>(interfaces_.size())) {
                return interfaces_[static_cast<size_t>(idx)].ipv4Address;
            }
            return {};
        };
        engine_.crossLink().setNetworkInterfaces(getIp(priNicBox_), getIp(secNicBox_));
    };
    priNicBox_.onChange = updateNicsLive;
    secNicBox_.onChange = updateNicsLive;

    rxToggleBtn_.onClick = [this]() {
        if (engine_.crossLink().isRxRunning()) {
            engine_.crossLink().stopRx();
            actionStatusLabel_.setText("CrossLink RX stopped.", juce::dontSendNotification);
        } else {
            std::string err;
            if (engine_.crossLink().startRx(buildConfigFromUi(), &err)) {
                actionStatusLabel_.setText("CrossLink RX listening on UDP port " +
                                               juce::String(engine_.crossLink().stats().rxBoundPort),
                                           juce::dontSendNotification);
            } else {
                actionStatusLabel_.setText("RX Error: " + err, juce::dontSendNotification);
            }
        }
    };
    addAndMakeVisible(rxToggleBtn_);

    txToggleBtn_.onClick = [this]() {
        if (engine_.crossLink().isTxRunning()) {
            engine_.crossLink().stopTx();
            actionStatusLabel_.setText("CrossLink TX stopped.", juce::dontSendNotification);
        } else {
            std::string err;
            if (engine_.crossLink().startTx(buildConfigFromUi(), &err)) {
                actionStatusLabel_.setText("CrossLink TX streaming to " + destIpEdit_.getText() + ":" +
                                               destPortEdit_.getText(),
                                           juce::dontSendNotification);
            } else {
                actionStatusLabel_.setText("TX Error: " + err, juce::dontSendNotification);
            }
        }
    };
    addAndMakeVisible(txToggleBtn_);

    loopbackBtn_.onClick = [this]() {
        destIpEdit_.setText("127.0.0.1", false);
        destPortEdit_.setText(rxPortEdit_.getText(), false);
        auto c = buildConfigFromUi();
        std::string err;
        const bool okRx = engine_.crossLink().startRx(c, &err);
        if (okRx) {
            c.txDestPort = engine_.crossLink().stats().rxBoundPort;
            destPortEdit_.setText(juce::String(c.txDestPort), false);
            const bool okTx = engine_.crossLink().startTx(c, &err);
            actionStatusLabel_.setText(
                okTx ? "Local CrossLink 127.0.0.1 Loopback active (RX + TX)!" : ("Loopback TX Error: " + err),
                juce::dontSendNotification);
        } else {
            actionStatusLabel_.setText("Loopback RX Error: " + err, juce::dontSendNotification);
        }
    };
    addAndMakeVisible(loopbackBtn_);

    actionStatusLabel_.setColour(juce::Label::textColourId, BroadcastPalette::cyan);
    actionStatusLabel_.setFont(juce::Font(juce::FontOptions(12.0f)));
    addAndMakeVisible(actionStatusLabel_);

    // Discovery table
    discoveryHeader_.setFont(juce::Font(juce::FontOptions(12.5f, juce::Font::bold)));
    discoveryHeader_.setColour(juce::Label::textColourId, BroadcastPalette::cyan);
    addAndMakeVisible(discoveryHeader_);

    scanBtn_.onClick = [this]() { triggerLanScanAsync(); };
    addAndMakeVisible(scanBtn_);

    applyNodeBtn_.onClick = [this]() {
        const int row = discoveryTable_.getSelectedRow();
        if (row >= 0 && row < static_cast<int>(discoveredNodes_.size())) {
            const auto& node = discoveredNodes_[static_cast<size_t>(row)];
            destIpEdit_.setText(node.ip, false);
            if (node.rxPort > 0) destPortEdit_.setText(juce::String(node.rxPort), false);
            actionStatusLabel_.setText("Target set to " + juce::String(node.name) + " (" +
                                           juce::String(node.ip) + ":" + juce::String(node.rxPort) + ")",
                                       juce::dontSendNotification);
        }
    };
    addAndMakeVisible(applyNodeBtn_);

    discoveryTable_.setModel(this);
    discoveryTable_.setColour(juce::ListBox::backgroundColourId, BroadcastPalette::bgDark);
    discoveryTable_.setColour(juce::ListBox::outlineColourId, BroadcastPalette::border);
    discoveryTable_.setOutlineThickness(1);
    discoveryTable_.getHeader().addColumn("Node Name", 1, 140);
    discoveryTable_.getHeader().addColumn("IP:Port", 2, 130);
    discoveryTable_.getHeader().addColumn("Ch", 3, 44);
    discoveryTable_.getHeader().addColumn("Driver / OS", 4, 120);
    discoveryTable_.getHeader().addColumn("RTT", 5, 56);
    addAndMakeVisible(discoveryTable_);

    refreshInterfaces();
    startTimerHz(10);
}

CrossLinkPanelComponent::~CrossLinkPanelComponent() {
    stopTimer();
}

void CrossLinkPanelComponent::refreshInterfaces() {
    interfaces_ = daw::clink::CrossLinkEngine::listNetworkInterfaces(false);

    auto populate = [this](juce::ComboBox& box, const char* defaultLabel) {
        box.clear(juce::dontSendNotification);
        box.addItem(defaultLabel, 1);
        int id = 2;
        for (const auto& iface : interfaces_) {
            juce::String label(iface.friendlyName.empty() ? iface.systemName : iface.friendlyName);
            label += " (" + juce::String(iface.ipv4Address) + ")";
            if (iface.linkSpeedMbps > 0) label += " [" + juce::String(iface.linkSpeedMbps) + "M]";
            box.addItem(label, id++);
        }
        box.setSelectedId(1, juce::dontSendNotification);
    };

    populate(priNicBox_, "Auto (OS Default Route)");
    populate(secNicBox_, "Disabled (Single NIC)");
}

daw::clink::CrossLinkLinkConfig CrossLinkPanelComponent::buildConfigFromUi() const {
    daw::clink::CrossLinkLinkConfig c{};
    c.nodeName = nodeNameEdit_.getText().toStdString();
    c.rxPort = static_cast<uint16_t>(std::clamp(rxPortEdit_.getText().getIntValue(), 0, 65535));
    c.destIp = destIpEdit_.getText().trim().toStdString();
    c.txDestPort = static_cast<uint16_t>(std::clamp(destPortEdit_.getText().getIntValue(), 1, 65535));
    c.discoveryPort = 5021;

    const int ch = std::clamp(chCountBox_.getSelectedId(), 1, 64);
    c.numRxChannels = ch;
    c.numTxChannels = ch;
    c.sampleRate = (srBox_.getSelectedId() == 96000) ? 96000 : 48000;
    c.audioCodec = std::max(0, codecBox_.getSelectedId() - 1);
    c.latencyMs = static_cast<uint32_t>(latencySlider_.getValue());
    c.adaptiveJitter = adaptiveJitterToggle_.getToggleState();
    c.wifiRedundancy = wifiRedundancyToggle_.getToggleState();
    c.enableDiscovery = discoveryAnnounceToggle_.getToggleState();

    const int priIdx = priNicBox_.getSelectedId() - 2;
    if (priIdx >= 0 && priIdx < static_cast<int>(interfaces_.size())) {
        c.bindIp = interfaces_[static_cast<size_t>(priIdx)].ipv4Address;
    } else {
        c.bindIp = "0.0.0.0";
    }
    const int secIdx = secNicBox_.getSelectedId() - 2;
    if (secIdx >= 0 && secIdx < static_cast<int>(interfaces_.size())) {
        c.secondaryBindIp = interfaces_[static_cast<size_t>(secIdx)].ipv4Address;
    }
    return c;
}

void CrossLinkPanelComponent::triggerLanScanAsync() {
    if (scanInFlight_.exchange(true)) return;
    scanBtn_.setEnabled(false);
    scanBtn_.setButtonText("Scanning...");

    juce::Component::SafePointer<CrossLinkPanelComponent> safe(this);
    std::thread([safe]() {
        auto foundNodes = daw::clink::CrossLinkEngine::discoverNodes(450, 5021);
        juce::MessageManager::callAsync([safe, nodes = std::move(foundNodes)]() mutable {
            if (!safe) return;
            safe->discoveredNodes_ = std::move(nodes);
            safe->discoveryTable_.updateContent();
            safe->discoveryTable_.repaint();
            safe->scanBtn_.setEnabled(true);
            safe->scanBtn_.setButtonText("Scan LAN");
            safe->actionStatusLabel_.setText(
                "Discovery complete: found " + juce::String(safe->discoveredNodes_.size()) + " CrossLink node(s).",
                juce::dontSendNotification);
            safe->scanInFlight_.store(false);
        });
    }).detach();
}

void CrossLinkPanelComponent::timerCallback() {
    if (!isShowing()) return;
    const auto st = engine_.crossLink().stats();

    rxToggleBtn_.setButtonText(st.rxRunning ? ("Stop CrossLink RX (:" + juce::String(st.rxBoundPort) + ")")
                                            : "Start CrossLink RX");
    rxToggleBtn_.setColour(juce::TextButton::buttonColourId,
                           st.rxRunning ? BroadcastPalette::green : BroadcastPalette::stripHeader);
    rxToggleBtn_.setColour(juce::TextButton::textColourOffId,
                           st.rxRunning ? BroadcastPalette::bgDark : BroadcastPalette::textPrimary);

    txToggleBtn_.setButtonText(st.txRunning ? "Stop CrossLink TX" : "Start CrossLink TX");
    txToggleBtn_.setColour(juce::TextButton::buttonColourId,
                           st.txRunning ? BroadcastPalette::cyan : BroadcastPalette::stripHeader);
    txToggleBtn_.setColour(juce::TextButton::textColourOffId,
                           st.txRunning ? BroadcastPalette::bgDark : BroadcastPalette::textPrimary);

    if (st.rxRunning) {
        clockStatusLabel_.setText(
            st.clockSynced ? ("MasterClock: LOCKED  |  RTT: " + juce::String(st.rttUs) + " us  |  Skew: " +
                              juce::String(st.clockSkewPpm, 2) + " ppm")
                           : "MasterClock: WAITING FOR SENDER...",
            juce::dontSendNotification);
        clockStatusLabel_.setColour(juce::Label::textColourId,
                                    st.clockSynced ? BroadcastPalette::green : BroadcastPalette::amber);
    } else {
        clockStatusLabel_.setText("MasterClock: RX Stopped", juce::dontSendNotification);
        clockStatusLabel_.setColour(juce::Label::textColourId, BroadcastPalette::textMuted);
    }

    char buf[320];
    std::snprintf(buf, sizeof(buf),
                  "RX: %.0f kbps (%llu pkts, lost %llu, FEC %llu, NACK %llu, effLat %.1f ms)  |  "
                  "TX: %.0f kbps (%llu pkts, FEC %llu, failover %llu)  |  "
                  "SPSC Fill RX/TX: %u/%u (UR %llu / OR %llu)",
                  st.rxKbps, static_cast<unsigned long long>(st.rxPackets),
                  static_cast<unsigned long long>(st.rxLostPackets),
                  static_cast<unsigned long long>(st.rxFecRecovered),
                  static_cast<unsigned long long>(st.rxNackRecovered),
                  st.effectiveLatencyMs,
                  st.txKbps, static_cast<unsigned long long>(st.txPackets),
                  static_cast<unsigned long long>(st.txFecPackets),
                  static_cast<unsigned long long>(st.failoverPackets),
                  st.rxRingFillFrames, st.txRingFillFrames,
                  static_cast<unsigned long long>(st.rxBridgeUnderruns),
                  static_cast<unsigned long long>(st.txBridgeOverruns));
    statsDetailLabel_.setText(buf, juce::dontSendNotification);
}

int CrossLinkPanelComponent::getNumRows() {
    return static_cast<int>(discoveredNodes_.size());
}

void CrossLinkPanelComponent::paintRowBackground(juce::Graphics& g, int rowNumber, int /*width*/, int /*height*/,
                                                 bool rowIsSelected) {
    if (rowIsSelected) {
        g.fillAll(BroadcastPalette::cyan.withAlpha(0.24f));
    } else {
        g.fillAll((rowNumber % 2 == 0) ? BroadcastPalette::panelBg : BroadcastPalette::stripBg);
    }
}

void CrossLinkPanelComponent::paintCell(juce::Graphics& g, int rowNumber, int columnId, int width, int height,
                                        bool /*rowIsSelected*/) {
    if (rowNumber < 0 || rowNumber >= static_cast<int>(discoveredNodes_.size())) return;
    const auto& n = discoveredNodes_[static_cast<size_t>(rowNumber)];
    juce::String txt;
    switch (columnId) {
        case 1: txt = juce::String(n.name.empty() ? n.hostname : n.name); break;
        case 2: txt = juce::String(n.ip) + ":" + juce::String(n.rxPort); break;
        case 3: txt = juce::String(n.channels); break;
        case 4: txt = juce::String(n.audioDriver.empty() ? "AoIP" : n.audioDriver) + " / " + juce::String(n.os); break;
        case 5: txt = juce::String(n.rttMs) + " ms"; break;
        default: break;
    }
    g.setColour(BroadcastPalette::textPrimary);
    g.setFont(juce::Font(juce::FontOptions(12.0f)));
    g.drawText(txt, 6, 0, width - 10, height, juce::Justification::centredLeft, true);
}

void CrossLinkPanelComponent::cellDoubleClicked(int rowNumber, int /*columnId*/, const juce::MouseEvent&) {
    if (rowNumber >= 0 && rowNumber < static_cast<int>(discoveredNodes_.size())) {
        const auto& n = discoveredNodes_[static_cast<size_t>(rowNumber)];
        destIpEdit_.setText(n.ip, false);
        if (n.rxPort > 0) destPortEdit_.setText(juce::String(n.rxPort), false);
    }
}

void CrossLinkPanelComponent::paint(juce::Graphics& g) {
    g.fillAll(BroadcastPalette::bgDark);
    auto area = getLocalBounds().reduced(10);
    auto topBar = area.removeFromTop(62).toFloat();
    g.setColour(BroadcastPalette::panelBg);
    g.fillRoundedRectangle(topBar, 6.0f);
    g.setColour(BroadcastPalette::border);
    g.drawRoundedRectangle(topBar, 6.0f, 1.0f);

    area.removeFromTop(10);
    auto leftCard = area.removeFromLeft(620).toFloat();
    area.removeFromLeft(10);
    auto rightCard = area.toFloat();

    g.setColour(BroadcastPalette::panelBg);
    g.fillRoundedRectangle(leftCard, 6.0f);
    g.fillRoundedRectangle(rightCard, 6.0f);
    g.setColour(BroadcastPalette::border);
    g.drawRoundedRectangle(leftCard, 6.0f, 1.0f);
    g.drawRoundedRectangle(rightCard, 6.0f, 1.0f);
}

void CrossLinkPanelComponent::resized() {
    auto area = getLocalBounds().reduced(10);
    auto topBar = area.removeFromTop(62).reduced(12, 8);
    auto topLine1 = topBar.removeFromTop(22);
    sdkInfoLabel_.setBounds(topLine1.removeFromLeft(460));
    clockStatusLabel_.setBounds(topLine1);
    topBar.removeFromTop(4);
    statsDetailLabel_.setBounds(topBar);

    area.removeFromTop(10);
    auto left = area.removeFromLeft(620).reduced(14, 12);
    area.removeFromLeft(10);
    auto right = area.reduced(14, 12);

    auto layoutPair = [&](juce::Label& l, juce::Component& c, int rowH = 26) {
        auto row = left.removeFromTop(rowH);
        l.setBounds(row.removeFromLeft(170));
        c.setBounds(row);
        left.removeFromTop(8);
    };

    layoutPair(nodeNameLabel_, nodeNameEdit_);
    layoutPair(rxPortLabel_, rxPortEdit_);
    layoutPair(destIpLabel_, destIpEdit_);
    layoutPair(destPortLabel_, destPortEdit_);
    layoutPair(chCountLabel_, chCountBox_);
    layoutPair(srLabel_, srBox_);
    layoutPair(codecLabel_, codecBox_);
    layoutPair(latencyLabel_, latencySlider_);

    adaptiveJitterToggle_.setBounds(left.removeFromTop(24));
    left.removeFromTop(4);
    wifiRedundancyToggle_.setBounds(left.removeFromTop(24));
    left.removeFromTop(4);
    discoveryAnnounceToggle_.setBounds(left.removeFromTop(24));
    left.removeFromTop(10);

    layoutPair(priNicLabel_, priNicBox_);
    auto secRow = left.removeFromTop(26);
    secNicLabel_.setBounds(secRow.removeFromLeft(170));
    refreshNicsBtn_.setBounds(secRow.removeFromRight(96));
    secRow.removeFromRight(6);
    secNicBox_.setBounds(secRow);
    left.removeFromTop(14);

    auto btnRow = left.removeFromTop(32);
    const int bw = (btnRow.getWidth() - 12) / 3;
    rxToggleBtn_.setBounds(btnRow.removeFromLeft(bw));
    btnRow.removeFromLeft(6);
    txToggleBtn_.setBounds(btnRow.removeFromLeft(bw));
    btnRow.removeFromLeft(6);
    loopbackBtn_.setBounds(btnRow);

    left.removeFromTop(10);
    actionStatusLabel_.setBounds(left.removeFromTop(24));

    // Discovery Panel (right)
    discoveryHeader_.setBounds(right.removeFromTop(24));
    right.removeFromTop(8);
    auto discBtns = right.removeFromTop(28);
    scanBtn_.setBounds(discBtns.removeFromLeft(110));
    discBtns.removeFromLeft(8);
    applyNodeBtn_.setBounds(discBtns.removeFromLeft(190));
    right.removeFromTop(8);
    discoveryTable_.setBounds(right);
}

}  // namespace daw::ui
