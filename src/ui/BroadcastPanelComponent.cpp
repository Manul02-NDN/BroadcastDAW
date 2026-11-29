#include "ui/BroadcastPanelComponent.h"

#include <algorithm>
#include <cstdio>

#include "ui/BroadcastLookAndFeel.h"

namespace daw::ui {

namespace {

void styleCardHeader(juce::Label& l, juce::Colour c) {
    l.setFont(juce::Font(juce::FontOptions(12.0f, juce::Font::bold)));
    l.setColour(juce::Label::textColourId, c);
}

void styleMiniPill(juce::TextButton& b, const juce::String& text, juce::Colour onColour) {
    b.setButtonText(text);
    b.setClickingTogglesState(true);
    b.setColour(juce::TextButton::buttonColourId, BroadcastPalette::stripHeader);
    b.setColour(juce::TextButton::buttonOnColourId, onColour);
    b.setColour(juce::TextButton::textColourOffId, BroadcastPalette::textMuted);
    b.setColour(juce::TextButton::textColourOnId, BroadcastPalette::bgDark);
}

}  // namespace

BroadcastPanelComponent::BroadcastPanelComponent(daw::audio::AudioEngine& engine,
                                                 daw::project::SceneManager& sceneManager)
    : engine_(engine), sceneManager_(sceneManager) {
    // ---- Card 1: Loudness ----
    styleCardHeader(loudnessHeader_, BroadcastPalette::cyan);
    addAndMakeVisible(loudnessHeader_);

    targetLufsBox_.addItem("-14 LUFS (Stream / YouTube)", 1);
    targetLufsBox_.addItem("-16 LUFS (Podcast / Web)", 2);
    targetLufsBox_.addItem("-23 LUFS (EBU R128 TV)", 3);
    targetLufsBox_.addItem("-24 LKFS (ATSC A/85)", 4);
    targetLufsBox_.setSelectedId(1, juce::dontSendNotification);
    targetLufsBox_.onChange = [this]() {
        static constexpr float kTargets[] = {-14.0f, -16.0f, -23.0f, -24.0f};
        const int idx = std::clamp(targetLufsBox_.getSelectedId() - 1, 0, 3);
        targetLufs_ = kTargets[idx];
        repaint();
    };
    addAndMakeVisible(targetLufsBox_);

    resetLoudnessBtn_.onClick = [this]() { engine_.mixer().masterLoudnessMeter().requestReset(); };
    addAndMakeVisible(resetLoudnessBtn_);

    // ---- Card 2: Mix-Minus & Talkback ----
    styleCardHeader(mixMinusHeader_, BroadcastPalette::amber);
    addAndMakeVisible(mixMinusHeader_);

    for (int b = 0; b < 8; ++b) {
        mmBankBox_.addItem("Ch " + juce::String(b * 16 + 1) + "-" + juce::String((b + 1) * 16), b + 1);
    }
    mmBankBox_.setSelectedId(1, juce::dontSendNotification);
    mmBankBox_.onChange = [this]() {
        mmBankOffset_ = std::max(0, mmBankBox_.getSelectedId() - 1) * 16;
        syncMixMinusButtons();
    };
    addAndMakeVisible(mmBankBox_);

    mm1Label_.setFont(juce::Font(juce::FontOptions(11.5f, juce::Font::bold)));
    mm2Label_.setFont(juce::Font(juce::FontOptions(11.5f, juce::Font::bold)));
    addAndMakeVisible(mm1Label_);
    addAndMakeVisible(mm2Label_);

    auto setupMmControls = [this](int mmIdx, juce::TextButton& muteBtn, juce::Slider& fader,
                                  std::array<juce::TextButton, 16>& exclBtns) {
        muteBtn.setClickingTogglesState(true);
        muteBtn.setColour(juce::TextButton::buttonOnColourId, BroadcastPalette::red);
        muteBtn.onClick = [this, mmIdx, &muteBtn]() {
            engine_.mixer().mixMinusParams(mmIdx).mute.store(muteBtn.getToggleState(), std::memory_order_relaxed);
        };
        addAndMakeVisible(muteBtn);

        fader.setSliderStyle(juce::Slider::LinearHorizontal);
        fader.setTextBoxStyle(juce::Slider::TextBoxRight, false, 48, 20);
        fader.setRange(-60.0, 6.0, 0.5);
        fader.setTextValueSuffix(" dB");
        fader.onValueChange = [this, mmIdx, &fader]() {
            engine_.mixer().mixMinusParams(mmIdx).faderDb.store(
                static_cast<float>(fader.getValue()), std::memory_order_relaxed);
        };
        addAndMakeVisible(fader);

        for (int slot = 0; slot < 16; ++slot) {
            auto& b = exclBtns[static_cast<size_t>(slot)];
            styleMiniPill(b, juce::String(slot + 1), BroadcastPalette::red);
            b.onClick = [this, mmIdx, slot, &b]() {
                const int ch = mmBankOffset_ + slot;
                engine_.mixer().mixMinusParams(mmIdx).setExcluded(ch, b.getToggleState());
            };
            addAndMakeVisible(b);
        }
    };
    setupMmControls(0, mm1MuteBtn_, mm1Fader_, mm1ExclBtns_);
    setupMmControls(1, mm2MuteBtn_, mm2Fader_, mm2ExclBtns_);

    talkbackBtn_.setClickingTogglesState(true);
    talkbackBtn_.setColour(juce::TextButton::buttonColourId, BroadcastPalette::stripHeader);
    talkbackBtn_.setColour(juce::TextButton::buttonOnColourId, BroadcastPalette::red);
    talkbackBtn_.onClick = [this]() {
        engine_.mixer().talkbackParams().active.store(talkbackBtn_.getToggleState(), std::memory_order_relaxed);
    };
    addAndMakeVisible(talkbackBtn_);

    addAndMakeVisible(tbSrcLabel_);
    for (int i = 0; i < 16; ++i) {
        tbSrcBox_.addItem("Ch " + juce::String(i + 1) + " (" + juce::String(engine_.mixer().inputName(i)) + ")", i + 1);
    }
    tbSrcBox_.onChange = [this]() {
        const int ch = std::max(0, tbSrcBox_.getSelectedId() - 1);
        engine_.mixer().talkbackParams().sourceInputCh.store(ch, std::memory_order_relaxed);
    };
    addAndMakeVisible(tbSrcBox_);

    tbGainSlider_.setSliderStyle(juce::Slider::LinearHorizontal);
    tbGainSlider_.setTextBoxStyle(juce::Slider::TextBoxRight, false, 48, 20);
    tbGainSlider_.setRange(-18.0, 12.0, 0.5);
    tbGainSlider_.setTextValueSuffix(" dB");
    tbGainSlider_.onValueChange = [this]() {
        engine_.mixer().talkbackParams().gainDb.store(static_cast<float>(tbGainSlider_.getValue()),
                                                      std::memory_order_relaxed);
    };
    addAndMakeVisible(tbGainSlider_);

    tbAutoDimBtn_.onClick = [this]() {
        engine_.mixer().talkbackParams().autoDimMonitor.store(tbAutoDimBtn_.getToggleState(),
                                                              std::memory_order_relaxed);
    };
    addAndMakeVisible(tbAutoDimBtn_);

    auto wireTbDest = [this](juce::ToggleButton& btn, uint8_t bit) {
        btn.onClick = [this, &btn, bit]() {
            auto& atom = engine_.mixer().talkbackParams().destMask;
            uint8_t m = atom.load(std::memory_order_relaxed);
            if (btn.getToggleState()) {
                m = static_cast<uint8_t>(m | bit);
            } else {
                m = static_cast<uint8_t>(m & ~bit);
            }
            atom.store(m, std::memory_order_relaxed);
        };
        addAndMakeVisible(btn);
    };
    wireTbDest(tbDestCueBtn_, daw::audio::kTalkbackDestMonitor);
    wireTbDest(tbDestMm1Btn_, daw::audio::kTalkbackDestMixMinus1);
    wireTbDest(tbDestMm2Btn_, daw::audio::kTalkbackDestMixMinus2);
    wireTbDest(tbDestAux3Btn_, daw::audio::kTalkbackDestAux3);
    wireTbDest(tbDestAux4Btn_, daw::audio::kTalkbackDestAux4);

    // ---- Card 3: CrossLink Personal Monitor Bus Server ----
    styleCardHeader(monitorHeader_, BroadcastPalette::green);
    addAndMakeVisible(monitorHeader_);

    addAndMakeVisible(monPortLabel_);
    monPortEdit_.setText("5020", false);
    addAndMakeVisible(monPortEdit_);

    addAndMakeVisible(monChLabel_);
    monChBox_.addItem("8", 8);
    monChBox_.addItem("16", 16);
    monChBox_.addItem("24", 24);
    monChBox_.addItem("32", 32);
    monChBox_.setSelectedId(16, juce::dontSendNotification);
    addAndMakeVisible(monChBox_);

    monWifiRedBtn_.onClick = [this]() {
        engine_.monitorServer().setWifiRedundancy(monWifiRedBtn_.getToggleState(), 1500);
    };
    addAndMakeVisible(monWifiRedBtn_);

    monFlowBtn_.setToggleState(true, juce::dontSendNotification);
    monFlowBtn_.onClick = [this]() {
        engine_.monitorServer().setMultichannelFlow(monFlowBtn_.getToggleState(), 2);
    };
    addAndMakeVisible(monFlowBtn_);

    monStartStopBtn_.onClick = [this]() {
        if (engine_.monitorServer().isRunning()) {
            engine_.monitorServer().stop();
        } else {
            daw::clink::MonitorServerConfig cfg;
            cfg.bindPort = static_cast<uint16_t>(std::clamp(monPortEdit_.getText().getIntValue(), 0, 65535));
            const auto snap = engine_.telemetry().snapshot();
            cfg.sampleRate = static_cast<uint32_t>(snap.sampleRate > 0.0 ? snap.sampleRate : 48000.0);
            cfg.numChannels = static_cast<uint32_t>(std::max(2, monChBox_.getSelectedId()));
            cfg.wifiRedundancy = monWifiRedBtn_.getToggleState();
            cfg.multichannelFlow = monFlowBtn_.getToggleState();
            std::string err;
            if (engine_.monitorServer().start(cfg, &err)) {
                const int nIn = engine_.mixer().activeInputCount();
                for (int i = 0; i < nIn; ++i) {
                    engine_.monitorServer().setChannelName(i, engine_.mixer().inputName(i));
                }
                engine_.monitorServer().setChannelName(nIn, "PGM L");
                engine_.monitorServer().setChannelName(nIn + 1, "PGM R");
            } else {
                monStatusLabel_.setText("Monitor Server Error: " + juce::String(err), juce::dontSendNotification);
            }
        }
        refreshFromEngine();
    };
    addAndMakeVisible(monStartStopBtn_);

    sendControlSyncBtn_.onClick = [this]() {
        const auto clCfg = engine_.crossLink().config();
        CL_ControlSyncState cs{};
        cs.revision = static_cast<uint64_t>(juce::Time::currentTimeMillis());
        cs.origin_id = 0x42444157u;
        cs.audio_channels = static_cast<uint16_t>(clCfg.numTxChannels);
        cs.audio_bitrate_kbps = static_cast<uint16_t>(clCfg.audioBitrateKbps);
        cs.target_buffer_ms = static_cast<uint16_t>(clCfg.latencyMs);
        cs.latency_mode = clCfg.adaptiveJitter ? 1 : 0;
        cs.midi_only = engine_.crossLink().isMidiOnlyMode() ? 1 : 0;
        cs.active_preset_id = static_cast<int8_t>(std::max(-1, sceneManager_.activeSceneIndex()));
        cs.master_gain_cb = static_cast<int16_t>(
            std::lround(engine_.mixer().masterParams().faderDb.load(std::memory_order_relaxed) * 10.0f));
        cs.audio_codec = static_cast<uint8_t>(clCfg.audioCodec);
        const bool ok = engine_.crossLink().sendControlSync(cs);
        controlSyncStatusLabel_.setText(ok ? "ControlSync TX: sent (preset " + juce::String(cs.active_preset_id) + ")"
                                           : "ControlSync TX: start CrossLink RX/TX first",
                                        juce::dontSendNotification);
    };
    addAndMakeVisible(sendControlSyncBtn_);

    monStatusLabel_.setFont(juce::Font(juce::FontOptions(11.5f)));
    monStatusLabel_.setColour(juce::Label::textColourId, BroadcastPalette::cyan);
    addAndMakeVisible(monStatusLabel_);

    controlSyncStatusLabel_.setFont(juce::Font(juce::FontOptions(11.0f)));
    controlSyncStatusLabel_.setColour(juce::Label::textColourId, BroadcastPalette::textMuted);
    addAndMakeVisible(controlSyncStatusLabel_);

    for (int i = 0; i < 8; ++i) {
        auto& b = clientMuteBtns_[static_cast<size_t>(i)];
        b.setButtonText("Mute");
        b.setClickingTogglesState(true);
        b.setColour(juce::TextButton::buttonOnColourId, BroadcastPalette::red);
        b.setVisible(false);
        b.onClick = [this, i, &b]() {
            if (i < static_cast<int>(cachedClients_.size())) {
                engine_.monitorServer().setClientMute(cachedClients_[static_cast<size_t>(i)].slot,
                                                      b.getToggleState());
            }
        };
        addChildComponent(b);
    }

    // ---- Card 4: Broadcast Scenes & Recall Safe ----
    styleCardHeader(scenesHeader_, BroadcastPalette::cyan);
    addAndMakeVisible(scenesHeader_);

    sceneNameEdit_.setTextToShowWhenEmpty("Scene name (e.g. News Intro, Interview)...", BroadcastPalette::textMuted);
    addAndMakeVisible(sceneNameEdit_);

    captureSceneBtn_.setColour(juce::TextButton::buttonColourId, BroadcastPalette::green.darker(0.35f));
    captureSceneBtn_.onClick = [this]() {
        const auto name = sceneNameEdit_.getText().trim().toStdString();
        const int idx = sceneManager_.captureScene(name, engine_.mixer());
        sceneNameEdit_.clear();
        sceneListBox_.updateContent();
        sceneListBox_.selectRow(idx);
    };
    addAndMakeVisible(captureSceneBtn_);

    overwriteSceneBtn_.onClick = [this]() {
        const int row = sceneListBox_.getSelectedRow();
        if (row >= 0) {
            sceneManager_.overwriteScene(row, engine_.mixer());
            sceneListBox_.repaint();
        }
    };
    addAndMakeVisible(overwriteSceneBtn_);

    recallSceneBtn_.setColour(juce::TextButton::buttonColourId, BroadcastPalette::cyan.darker(0.3f));
    recallSceneBtn_.onClick = [this]() {
        const int row = sceneListBox_.getSelectedRow();
        if (row >= 0) {
            sceneManager_.recallScene(row, engine_.mixer(), &engine_.crossLink());
            syncMixMinusButtons();
            sceneListBox_.repaint();
        }
    };
    addAndMakeVisible(recallSceneBtn_);

    deleteSceneBtn_.setColour(juce::TextButton::buttonColourId, BroadcastPalette::red.darker(0.4f));
    deleteSceneBtn_.onClick = [this]() {
        const int row = sceneListBox_.getSelectedRow();
        if (row >= 0 && sceneManager_.removeScene(row)) {
            sceneListBox_.updateContent();
        }
    };
    addAndMakeVisible(deleteSceneBtn_);

    sceneListBox_.setModel(this);
    sceneListBox_.setRowHeight(24);
    sceneListBox_.setColour(juce::ListBox::backgroundColourId, BroadcastPalette::bgDark);
    sceneListBox_.setColour(juce::ListBox::outlineColourId, BroadcastPalette::border);
    sceneListBox_.setOutlineThickness(1);
    addAndMakeVisible(sceneListBox_);

    auto updateRecallSafe = [this]() {
        auto s = sceneManager_.recallSafe();
        s.masterSafe = safeMasterBtn_.getToggleState();
        s.pluginsSafe = safePluginsBtn_.getToggleState();
        s.routingSafe = safeRoutingBtn_.getToggleState();
        for (int slot = 0; slot < 16; ++slot) {
            const int ch = safeBankOffset_ + slot;
            if (ch < daw::audio::kMaxMixerInputs) {
                s.inputSafe[static_cast<size_t>(ch)] = safeChBtns_[static_cast<size_t>(slot)].getToggleState();
            }
        }
        sceneManager_.setRecallSafe(s);
    };

    safeMasterBtn_.onClick = updateRecallSafe;
    safePluginsBtn_.onClick = updateRecallSafe;
    safeRoutingBtn_.onClick = updateRecallSafe;
    addAndMakeVisible(safeMasterBtn_);
    addAndMakeVisible(safePluginsBtn_);
    addAndMakeVisible(safeRoutingBtn_);

    for (int b = 0; b < 8; ++b) {
        safeBankBox_.addItem("Ch " + juce::String(b * 16 + 1) + "-" + juce::String((b + 1) * 16), b + 1);
    }
    safeBankBox_.setSelectedId(1, juce::dontSendNotification);
    safeBankBox_.onChange = [this]() {
        safeBankOffset_ = std::max(0, safeBankBox_.getSelectedId() - 1) * 16;
        syncRecallSafeButtons();
    };
    addAndMakeVisible(safeBankBox_);

    safeChLabel_.setFont(juce::Font(juce::FontOptions(11.0f)));
    safeChLabel_.setColour(juce::Label::textColourId, BroadcastPalette::textMuted);
    addAndMakeVisible(safeChLabel_);

    for (int slot = 0; slot < 16; ++slot) {
        auto& b = safeChBtns_[static_cast<size_t>(slot)];
        styleMiniPill(b, juce::String(slot + 1), BroadcastPalette::amber);
        b.onClick = updateRecallSafe;
        addAndMakeVisible(b);
    }

    refreshFromEngine();
    startTimerHz(20);
}

BroadcastPanelComponent::~BroadcastPanelComponent() {
    stopTimer();
    sceneListBox_.setModel(nullptr);
}

void BroadcastPanelComponent::refreshFromEngine() {
    syncMixMinusButtons();
    syncTalkbackControls();
    syncRecallSafeButtons();
    sceneListBox_.updateContent();

    const bool running = engine_.monitorServer().isRunning();
    monStartStopBtn_.setButtonText(running ? "Stop Monitor Server" : "Start Monitor Server");
    monStartStopBtn_.setColour(juce::TextButton::buttonColourId,
                               running ? BroadcastPalette::red.darker(0.25f) : BroadcastPalette::green.darker(0.35f));
    const auto cfg = engine_.monitorServer().config();
    monWifiRedBtn_.setToggleState(cfg.wifiRedundancy, juce::dontSendNotification);
    monFlowBtn_.setToggleState(cfg.multichannelFlow, juce::dontSendNotification);
}

void BroadcastPanelComponent::notifyRemoteControlSync(const CL_ControlSyncState& st) {
    char buf[160];
    std::snprintf(buf, sizeof(buf), "ControlSync RX: rev=%llu | preset=%d | master=%.1f dB",
                  static_cast<unsigned long long>(st.revision),
                  static_cast<int>(st.active_preset_id),
                  static_cast<double>(st.master_gain_cb) * 0.1);
    controlSyncStatusLabel_.setText(buf, juce::dontSendNotification);
}

void BroadcastPanelComponent::syncMixMinusButtons() {
    auto syncOne = [this](int mmIdx, juce::TextButton& muteBtn, juce::Slider& fader,
                          std::array<juce::TextButton, 16>& exclBtns) {
        const auto& p = engine_.mixer().mixMinusParams(mmIdx);
        muteBtn.setToggleState(p.mute.load(std::memory_order_relaxed), juce::dontSendNotification);
        fader.setValue(p.faderDb.load(std::memory_order_relaxed), juce::dontSendNotification);
        for (int slot = 0; slot < 16; ++slot) {
            const int ch = mmBankOffset_ + slot;
            auto& b = exclBtns[static_cast<size_t>(slot)];
            b.setButtonText(juce::String(ch + 1));
            b.setToggleState(p.isExcluded(ch), juce::dontSendNotification);
            b.setTooltip("Exclude Ch " + juce::String(ch + 1) + " (" + juce::String(engine_.mixer().inputName(ch)) + ") from MM" + juce::String(mmIdx + 1));
        }
    };
    syncOne(0, mm1MuteBtn_, mm1Fader_, mm1ExclBtns_);
    syncOne(1, mm2MuteBtn_, mm2Fader_, mm2ExclBtns_);
}

void BroadcastPanelComponent::syncTalkbackControls() {
    const auto& tb = engine_.mixer().talkbackParams();
    tbSrcBox_.clear(juce::dontSendNotification);
    const int nIn = engine_.mixer().activeInputCount();
    for (int i = 0; i < nIn; ++i) {
        tbSrcBox_.addItem("Ch " + juce::String(i + 1) + " (" + juce::String(engine_.mixer().inputName(i)) + ")", i + 1);
    }
    talkbackBtn_.setToggleState(tb.active.load(std::memory_order_relaxed), juce::dontSendNotification);
    tbSrcBox_.setSelectedId(std::clamp(tb.sourceInputCh.load(std::memory_order_relaxed) + 1, 1, nIn),
                            juce::dontSendNotification);
    tbGainSlider_.setValue(tb.gainDb.load(std::memory_order_relaxed), juce::dontSendNotification);
    tbAutoDimBtn_.setToggleState(tb.autoDimMonitor.load(std::memory_order_relaxed), juce::dontSendNotification);
    const uint8_t m = tb.destMask.load(std::memory_order_relaxed);
    tbDestCueBtn_.setToggleState((m & daw::audio::kTalkbackDestMonitor) != 0, juce::dontSendNotification);
    tbDestMm1Btn_.setToggleState((m & daw::audio::kTalkbackDestMixMinus1) != 0, juce::dontSendNotification);
    tbDestMm2Btn_.setToggleState((m & daw::audio::kTalkbackDestMixMinus2) != 0, juce::dontSendNotification);
    tbDestAux3Btn_.setToggleState((m & daw::audio::kTalkbackDestAux3) != 0, juce::dontSendNotification);
    tbDestAux4Btn_.setToggleState((m & daw::audio::kTalkbackDestAux4) != 0, juce::dontSendNotification);
}

void BroadcastPanelComponent::syncRecallSafeButtons() {
    const auto s = sceneManager_.recallSafe();
    safeMasterBtn_.setToggleState(s.masterSafe, juce::dontSendNotification);
    safePluginsBtn_.setToggleState(s.pluginsSafe, juce::dontSendNotification);
    safeRoutingBtn_.setToggleState(s.routingSafe, juce::dontSendNotification);
    for (int slot = 0; slot < 16; ++slot) {
        const int ch = safeBankOffset_ + slot;
        auto& b = safeChBtns_[static_cast<size_t>(slot)];
        b.setButtonText(juce::String(ch + 1));
        b.setToggleState(ch < daw::audio::kMaxMixerInputs && s.inputSafe[static_cast<size_t>(ch)],
                         juce::dontSendNotification);
        b.setTooltip("Protect Ch " + juce::String(ch + 1) + " from Scene Recall");
    }
}

void BroadcastPanelComponent::timerCallback() {
    if (!isVisible()) return;
    lastLoudness_ = engine_.mixer().masterLoudnessMeter().snapshot();

    const bool srvOn = engine_.monitorServer().isRunning();
    if (srvOn) {
        cachedClients_ = engine_.monitorServer().connectedClients();
        char buf[160];
        std::snprintf(buf, sizeof(buf), "Monitor Server: LIVE on UDP %u | Clients: %zu/8 | Bridge Overruns: %llu",
                      static_cast<unsigned>(engine_.monitorServer().boundPort()),
                      cachedClients_.size(),
                      static_cast<unsigned long long>(engine_.monitorServer().bridgeOverruns()));
        monStatusLabel_.setText(buf, juce::dontSendNotification);
        monStatusLabel_.setColour(juce::Label::textColourId, BroadcastPalette::green);
    } else {
        cachedClients_.clear();
        monStatusLabel_.setText("Monitor Server: STOPPED (UDP " + monPortEdit_.getText() + ")",
                                juce::dontSendNotification);
        monStatusLabel_.setColour(juce::Label::textColourId, BroadcastPalette::textMuted);
    }

    const int rowH = 22;
    for (int i = 0; i < 8; ++i) {
        auto& btn = clientMuteBtns_[static_cast<size_t>(i)];
        if (i < static_cast<int>(cachedClients_.size())) {
            btn.setVisible(true);
            btn.setToggleState(cachedClients_[static_cast<size_t>(i)].muted, juce::dontSendNotification);
            const int y = monitorClientListArea_.getY() + 20 + i * rowH;
            btn.setBounds(monitorClientListArea_.getRight() - 56, y, 52, rowH - 2);
        } else {
            btn.setVisible(false);
        }
    }

    repaint();
}

int BroadcastPanelComponent::getNumRows() {
    return sceneManager_.sceneCount();
}

void BroadcastPanelComponent::paintListBoxItem(int rowNumber, juce::Graphics& g,
                                               int width, int height, bool rowIsSelected) {
    const bool isActive = (rowNumber == sceneManager_.activeSceneIndex());
    if (rowIsSelected) {
        g.fillAll(BroadcastPalette::cyan.withAlpha(0.22f));
    } else if (isActive) {
        g.fillAll(BroadcastPalette::green.withAlpha(0.14f));
    } else {
        g.fillAll((rowNumber % 2 == 0) ? BroadcastPalette::bgDark : BroadcastPalette::stripBg.withAlpha(0.5f));
    }

    g.setColour(isActive ? BroadcastPalette::green : BroadcastPalette::textPrimary);
    g.setFont(juce::Font(juce::FontOptions(12.0f, isActive ? juce::Font::bold : juce::Font::plain)));
    juce::String txt = juce::String::formatted("%02d  ", rowNumber + 1) +
                       juce::String(sceneManager_.sceneName(rowNumber));
    if (isActive) txt += "  [ACTIVE]";
    g.drawText(txt, 8, 0, width - 16, height, juce::Justification::centredLeft, true);
}

void BroadcastPanelComponent::listBoxItemDoubleClicked(int row, const juce::MouseEvent&) {
    if (row >= 0) {
        sceneManager_.recallScene(row, engine_.mixer(), &engine_.crossLink());
        syncMixMinusButtons();
        sceneListBox_.repaint();
    }
}

void BroadcastPanelComponent::paint(juce::Graphics& g) {
    g.fillAll(BroadcastPalette::bgDark);

    auto drawCard = [&g](const juce::Rectangle<int>& r) {
        g.setColour(BroadcastPalette::panelBg);
        g.fillRoundedRectangle(r.toFloat(), 6.0f);
        g.setColour(BroadcastPalette::border);
        g.drawRoundedRectangle(r.toFloat(), 6.0f, 1.0f);
    };
    drawCard(loudnessCardRect_);
    drawCard(mixMinusCardRect_);
    drawCard(monitorCardRect_);
    drawCard(scenesCardRect_);

    // ---- Paint Card 1: Custom EBU R128 Readouts, Loudness Bar & Phase Correlator ----
    if (!loudnessGaugeArea_.isEmpty()) {
        auto area = loudnessGaugeArea_;
        auto metricsRow = area.removeFromTop(78);
        const int colW = metricsRow.getWidth() / 6;

        auto drawMetricBox = [&](juce::Rectangle<int> box, const juce::String& title,
                                 const juce::String& value, const juce::String& unit, juce::Colour valCol) {
            box = box.reduced(3, 2);
            g.setColour(BroadcastPalette::bgDark);
            g.fillRoundedRectangle(box.toFloat(), 4.0f);
            g.setColour(BroadcastPalette::border);
            g.drawRoundedRectangle(box.toFloat(), 4.0f, 1.0f);

            g.setColour(BroadcastPalette::textMuted);
            g.setFont(juce::Font(juce::FontOptions(10.5f, juce::Font::bold)));
            g.drawText(title, box.removeFromTop(18), juce::Justification::centred);

            g.setColour(valCol);
            g.setFont(juce::Font(juce::FontOptions(18.0f, juce::Font::bold)));
            g.drawText(value, box.removeFromTop(32), juce::Justification::centred);

            g.setColour(BroadcastPalette::textMuted);
            g.setFont(juce::Font(juce::FontOptions(10.0f)));
            g.drawText(unit, box, juce::Justification::centred);
        };

        auto lufsCol = [this](float v) {
            if (v > targetLufs_ + 1.5f) return BroadcastPalette::red;
            if (v >= targetLufs_ - 2.0f) return BroadcastPalette::green;
            return BroadcastPalette::cyan;
        };
        auto tpCol = [](float tp) {
            if (tp > -1.0f) return BroadcastPalette::red;
            if (tp > -2.5f) return BroadcastPalette::amber;
            return BroadcastPalette::green;
        };

        drawMetricBox(metricsRow.removeFromLeft(colW), "MOMENTARY",
                      juce::String(lastLoudness_.momentaryLufs, 1), "LUFS (400ms)",
                      lufsCol(lastLoudness_.momentaryLufs));
        drawMetricBox(metricsRow.removeFromLeft(colW), "SHORT-TERM",
                      juce::String(lastLoudness_.shortTermLufs, 1), "LUFS (3s)",
                      lufsCol(lastLoudness_.shortTermLufs));
        drawMetricBox(metricsRow.removeFromLeft(colW), "INTEGRATED",
                      juce::String(lastLoudness_.integratedLufs, 1), "LUFS (Gate)",
                      lufsCol(lastLoudness_.integratedLufs));
        drawMetricBox(metricsRow.removeFromLeft(colW), "LRA",
                      juce::String(lastLoudness_.loudnessRangeLu, 1), "LU",
                      BroadcastPalette::textPrimary);
        drawMetricBox(metricsRow.removeFromLeft(colW), "TRUE PEAK",
                      juce::String(lastLoudness_.truePeakDbtp, 1), "dBTP (4x)",
                      tpCol(lastLoudness_.truePeakDbtp));
        drawMetricBox(metricsRow, "MAX PEAK",
                      juce::String(lastLoudness_.maxTruePeakDbtp, 1), "dBTP Hold",
                      tpCol(lastLoudness_.maxTruePeakDbtp));

        area.removeFromTop(10);

        // Short-Term LUFS Bar (-50 .. 0 LUFS) with Target Marker
        auto lufsBarRow = area.removeFromTop(26);
        g.setColour(BroadcastPalette::textMuted);
        g.setFont(juce::Font(juce::FontOptions(11.0f, juce::Font::bold)));
        g.drawText("LUFS BAR", lufsBarRow.removeFromLeft(74), juce::Justification::centredLeft);

        auto barRect = lufsBarRow.reduced(0, 4);
        g.setColour(BroadcastPalette::bgDark);
        g.fillRoundedRectangle(barRect.toFloat(), 3.0f);

        const float normLufs = std::clamp((lastLoudness_.momentaryLufs + 50.0f) / 50.0f, 0.0f, 1.0f);
        auto fillRect = barRect.withWidth(static_cast<int>(static_cast<float>(barRect.getWidth()) * normLufs));
        g.setColour(lufsCol(lastLoudness_.momentaryLufs));
        g.fillRoundedRectangle(fillRect.toFloat(), 3.0f);

        // Draw Target marker line
        const float targetNorm = std::clamp((targetLufs_ + 50.0f) / 50.0f, 0.0f, 1.0f);
        const float targetX = static_cast<float>(barRect.getX()) +
                              static_cast<float>(barRect.getWidth()) * targetNorm;
        g.setColour(BroadcastPalette::amber);
        g.drawVerticalLine(static_cast<int>(targetX), static_cast<float>(barRect.getY() - 2),
                           static_cast<float>(barRect.getBottom() + 2));

        area.removeFromTop(10);

        // Stereo Phase Correlation Bar (-1.0 .. 0.0 .. +1.0)
        auto corrRow = area.removeFromTop(26);
        g.setColour(BroadcastPalette::textMuted);
        g.drawText("PHASE CORR", corrRow.removeFromLeft(74), juce::Justification::centredLeft);

        auto corrValArea = corrRow.removeFromRight(52);
        const float c = std::clamp(lastLoudness_.phaseCorrelation, -1.0f, 1.0f);
        const juce::Colour corrCol = (c < 0.0f) ? BroadcastPalette::red
                                                : (c < 0.3f ? BroadcastPalette::amber : BroadcastPalette::green);
        g.setColour(corrCol);
        g.drawText(juce::String(c, 2), corrValArea, juce::Justification::centredRight);

        auto corrBar = corrRow.reduced(4, 5);
        g.setColour(BroadcastPalette::bgDark);
        g.fillRoundedRectangle(corrBar.toFloat(), 3.0f);
        const int midX = corrBar.getCentreX();
        g.setColour(BroadcastPalette::border);
        g.drawVerticalLine(midX, static_cast<float>(corrBar.getY()), static_cast<float>(corrBar.getBottom()));
        const int halfW = corrBar.getWidth() / 2;
        const int span = static_cast<int>(std::abs(c) * static_cast<float>(halfW));
        auto cFill = (c >= 0.0f) ? juce::Rectangle<int>(midX, corrBar.getY(), span, corrBar.getHeight())
                                 : juce::Rectangle<int>(midX - span, corrBar.getY(), span, corrBar.getHeight());
        g.setColour(corrCol);
        g.fillRoundedRectangle(cFill.toFloat(), 2.0f);
    }

    // ---- Paint Card 3: Connected Smartphone IEM Client List ----
    if (!monitorClientListArea_.isEmpty()) {
        auto r = monitorClientListArea_;
        g.setColour(BroadcastPalette::bgDark);
        g.fillRoundedRectangle(r.toFloat(), 4.0f);
        g.setColour(BroadcastPalette::border);
        g.drawRoundedRectangle(r.toFloat(), 4.0f, 1.0f);

        auto hdr = r.removeFromTop(20);
        g.setColour(BroadcastPalette::stripHeader);
        g.fillRect(hdr);
        g.setColour(BroadcastPalette::textMuted);
        g.setFont(juce::Font(juce::FontOptions(10.5f, juce::Font::bold)));
        g.drawText("SLOT   CLIENT NAME          IP ADDRESS          BITRATE   LAT     PKTS TX          CTRL",
                   hdr.reduced(6, 0), juce::Justification::centredLeft);

        if (cachedClients_.empty()) {
            g.setColour(BroadcastPalette::textMuted);
            g.setFont(juce::Font(juce::FontOptions(11.5f)));
            g.drawText("No smartphone CrossLink IEM clients connected. Start Monitor Server (UDP 5020) and connect from CrossLink Mobile.",
                       r.reduced(8), juce::Justification::centred);
        } else {
            const int rowH = 22;
            g.setFont(juce::Font(juce::FontOptions(11.5f)));
            for (size_t i = 0; i < cachedClients_.size() && i < 8; ++i) {
                const auto& cli = cachedClients_[i];
                auto rowR = r.removeFromTop(rowH);
                if (i % 2 == 1) {
                    g.setColour(BroadcastPalette::stripBg.withAlpha(0.4f));
                    g.fillRect(rowR);
                }
                g.setColour(cli.muted ? BroadcastPalette::amber : BroadcastPalette::textPrimary);
                char line[192];
                std::snprintf(line, sizeof(line), "#%d     %-18.18s   %-17.17s   %3uk     %3ums   %-10llu",
                              cli.slot, cli.name.c_str(), cli.address.c_str(),
                              static_cast<unsigned>(cli.bitrateKbps),
                              static_cast<unsigned>(cli.latencyMs),
                              static_cast<unsigned long long>(cli.packetsTx));
                g.drawText(line, rowR.reduced(6, 0).withTrimmedRight(60), juce::Justification::centredLeft);
            }
        }
    }
}

void BroadcastPanelComponent::resized() {
    auto area = getLocalBounds().reduced(10);
    const int leftW = static_cast<int>(static_cast<float>(area.getWidth()) * 0.49f);
    auto leftCol = area.removeFromLeft(leftW);
    area.removeFromLeft(10);
    auto rightCol = area;

    // ---- Left Top: Loudness Card ----
    loudnessCardRect_ = leftCol.removeFromTop(230);
    {
        auto c = loudnessCardRect_.reduced(10, 8);
        auto hdrRow = c.removeFromTop(24);
        resetLoudnessBtn_.setBounds(hdrRow.removeFromRight(96));
        hdrRow.removeFromRight(6);
        targetLufsBox_.setBounds(hdrRow.removeFromRight(190));
        hdrRow.removeFromRight(6);
        loudnessHeader_.setBounds(hdrRow);
        c.removeFromTop(8);
        loudnessGaugeArea_ = c;
    }

    leftCol.removeFromTop(10);

    // ---- Left Bottom: Mix-Minus & Talkback Card ----
    mixMinusCardRect_ = leftCol;
    {
        auto c = mixMinusCardRect_.reduced(10, 8);
        auto hdrR = c.removeFromTop(24);
        mmBankBox_.setBounds(hdrR.removeFromRight(105));
        hdrR.removeFromRight(6);
        mixMinusHeader_.setBounds(hdrR);
        c.removeFromTop(6);

        auto layoutMm = [](juce::Rectangle<int>& areaRef, juce::Label& lbl, juce::TextButton& muteBtn,
                           juce::Slider& fader, std::array<juce::TextButton, 16>& btns) {
            auto r1 = areaRef.removeFromTop(24);
            lbl.setBounds(r1.removeFromLeft(78));
            muteBtn.setBounds(r1.removeFromLeft(54));
            r1.removeFromLeft(6);
            fader.setBounds(r1);
            areaRef.removeFromTop(4);

            auto r2 = areaRef.removeFromTop(24);
            const int bw = std::max(24, r2.getWidth() / 16);
            for (int ch = 0; ch < 16; ++ch) {
                btns[static_cast<size_t>(ch)].setBounds(r2.removeFromLeft(bw).reduced(1, 0));
            }
            areaRef.removeFromTop(10);
        };
        layoutMm(c, mm1Label_, mm1MuteBtn_, mm1Fader_, mm1ExclBtns_);
        layoutMm(c, mm2Label_, mm2MuteBtn_, mm2Fader_, mm2ExclBtns_);

        c.removeFromTop(4);
        auto tbRow1 = c.removeFromTop(32);
        talkbackBtn_.setBounds(tbRow1.removeFromLeft(116));
        tbRow1.removeFromLeft(8);
        tbSrcLabel_.setBounds(tbRow1.removeFromLeft(34));
        tbSrcBox_.setBounds(tbRow1.removeFromLeft(140));
        tbRow1.removeFromLeft(8);
        tbGainSlider_.setBounds(tbRow1);

        c.removeFromTop(8);
        auto tbRow2 = c.removeFromTop(24);
        tbAutoDimBtn_.setBounds(tbRow2.removeFromLeft(136));
        tbRow2.removeFromLeft(8);
        tbDestCueBtn_.setBounds(tbRow2.removeFromLeft(58));
        tbDestMm1Btn_.setBounds(tbRow2.removeFromLeft(62));
        tbDestMm2Btn_.setBounds(tbRow2.removeFromLeft(62));
        tbDestAux3Btn_.setBounds(tbRow2.removeFromLeft(62));
        tbDestAux4Btn_.setBounds(tbRow2.removeFromLeft(62));
    }

    // ---- Right Top: CrossLink Personal Monitor Bus Server ----
    monitorCardRect_ = rightCol.removeFromTop(300);
    {
        auto c = monitorCardRect_.reduced(10, 8);
        monitorHeader_.setBounds(c.removeFromTop(22));
        c.removeFromTop(6);

        auto r1 = c.removeFromTop(24);
        monPortLabel_.setBounds(r1.removeFromLeft(38));
        monPortEdit_.setBounds(r1.removeFromLeft(60));
        r1.removeFromLeft(8);
        monChLabel_.setBounds(r1.removeFromLeft(26));
        monChBox_.setBounds(r1.removeFromLeft(58));
        r1.removeFromLeft(8);
        monWifiRedBtn_.setBounds(r1.removeFromLeft(88));
        monFlowBtn_.setBounds(r1.removeFromLeft(94));
        r1.removeFromLeft(6);
        monStartStopBtn_.setBounds(r1);

        c.removeFromTop(6);
        auto r2 = c.removeFromTop(24);
        sendControlSyncBtn_.setBounds(r2.removeFromRight(128));
        r2.removeFromRight(8);
        monStatusLabel_.setBounds(r2);

        c.removeFromTop(2);
        controlSyncStatusLabel_.setBounds(c.removeFromTop(18));
        c.removeFromTop(6);
        monitorClientListArea_ = c;
    }

    rightCol.removeFromTop(10);

    // ---- Right Bottom: Scenes & Recall Safe ----
    scenesCardRect_ = rightCol;
    {
        auto c = scenesCardRect_.reduced(10, 8);
        scenesHeader_.setBounds(c.removeFromTop(22));
        c.removeFromTop(6);

        auto r1 = c.removeFromTop(26);
        deleteSceneBtn_.setBounds(r1.removeFromRight(62));
        r1.removeFromRight(4);
        recallSceneBtn_.setBounds(r1.removeFromRight(66));
        r1.removeFromRight(4);
        overwriteSceneBtn_.setBounds(r1.removeFromRight(66));
        r1.removeFromRight(4);
        captureSceneBtn_.setBounds(r1.removeFromRight(72));
        r1.removeFromRight(6);
        sceneNameEdit_.setBounds(r1);

        c.removeFromTop(8);
        auto safeChRow = c.removeFromBottom(24);
        c.removeFromBottom(4);
        auto safeFlagsRow = c.removeFromBottom(24);
        c.removeFromBottom(6);
        sceneListBox_.setBounds(c);

        safeMasterBtn_.setBounds(safeFlagsRow.removeFromLeft(110));
        safePluginsBtn_.setBounds(safeFlagsRow.removeFromLeft(112));
        safeRoutingBtn_.setBounds(safeFlagsRow.removeFromLeft(112));
        safeBankBox_.setBounds(safeFlagsRow.removeFromRight(105));

        safeChLabel_.setBounds(safeChRow.removeFromLeft(62));
        const int bw = std::max(22, safeChRow.getWidth() / 16);
        for (int ch = 0; ch < 16; ++ch) {
            safeChBtns_[static_cast<size_t>(ch)].setBounds(safeChRow.removeFromLeft(bw).reduced(1, 0));
        }
    }
}

}  // namespace daw::ui
