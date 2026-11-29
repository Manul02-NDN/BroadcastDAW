#include "ui/IoPatchbayComponent.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "ui/BroadcastLookAndFeel.h"

namespace daw::ui {

namespace {

juce::Colour signalLedColour(float peak) {
    if (peak >= 0.98f) return BroadcastPalette::red;
    if (peak >= 0.50f) return BroadcastPalette::amber;
    if (peak >= 0.005f) return BroadcastPalette::green;
    return BroadcastPalette::border.darker(0.2f);
}

juce::String formatPeakDb(float peak) {
    if (peak <= 1e-5f) return "-inf";
    const float db = std::max(-96.0f, 20.0f * std::log10(peak));
    char b[20];
    std::snprintf(b, sizeof(b), "%.1f dB", db);
    return b;
}

juce::String shortPatchSummary(const daw::audio::InputPatchEntry& e) {
    switch (e.sourceType) {
        case daw::audio::InputSourceType::None: return "OFF";
        case daw::audio::InputSourceType::Hardware:
            return e.stereo ? ("HW " + juce::String(e.leftChannel + 1) + "-" + juce::String(e.rightChannel + 1))
                            : ("HW " + juce::String(e.leftChannel + 1));
        case daw::audio::InputSourceType::CrossLinkRx:
            return e.stereo ? ("CL " + juce::String(e.leftChannel + 1) + "-" + juce::String(e.rightChannel + 1))
                            : ("CL " + juce::String(e.leftChannel + 1));
        case daw::audio::InputSourceType::TestGenerator:
            return "TONE";
    }
    return "OFF";
}

struct OutputBusRowSpec {
    daw::audio::OutputBusSource bus = daw::audio::OutputBusSource::None;
    uint8_t leg = 0;
    juce::String label;
    juce::Colour colour;
};

std::vector<OutputBusRowSpec> buildOutputBusSpecs(int groupIdx, const daw::audio::AudioEngine& engine) {
    std::vector<OutputBusRowSpec> rows;
    if (groupIdx == 0) {
        // Core Broadcast Buses (16 legs = 8 stereo buses: PGM, Cue, Sub 1-4, MM 1-2)
        rows.push_back({daw::audio::OutputBusSource::MasterPgm, 0, "Master PGM L", BroadcastPalette::green});
        rows.push_back({daw::audio::OutputBusSource::MasterPgm, 1, "Master PGM R", BroadcastPalette::green});
        rows.push_back({daw::audio::OutputBusSource::MonitorCue, 0, "Monitor / Cue L", BroadcastPalette::cyan});
        rows.push_back({daw::audio::OutputBusSource::MonitorCue, 1, "Monitor / Cue R", BroadcastPalette::cyan});
        rows.push_back({daw::audio::OutputBusSource::MixMinus1, 0, "Mix-Minus 1 (N-1) L", BroadcastPalette::amber});
        rows.push_back({daw::audio::OutputBusSource::MixMinus1, 1, "Mix-Minus 1 (N-1) R", BroadcastPalette::amber});
        rows.push_back({daw::audio::OutputBusSource::MixMinus2, 0, "Mix-Minus 2 (N-1) L", BroadcastPalette::amber});
        rows.push_back({daw::audio::OutputBusSource::MixMinus2, 1, "Mix-Minus 2 (N-1) R", BroadcastPalette::amber});
        rows.push_back({daw::audio::OutputBusSource::Subgroup1, 0, "Subgroup 1 L", BroadcastPalette::cyan.brighter(0.2f)});
        rows.push_back({daw::audio::OutputBusSource::Subgroup1, 1, "Subgroup 1 R", BroadcastPalette::cyan.brighter(0.2f)});
        rows.push_back({daw::audio::OutputBusSource::Subgroup2, 0, "Subgroup 2 L", BroadcastPalette::cyan.brighter(0.2f)});
        rows.push_back({daw::audio::OutputBusSource::Subgroup2, 1, "Subgroup 2 R", BroadcastPalette::cyan.brighter(0.2f)});
        rows.push_back({daw::audio::OutputBusSource::Subgroup3, 0, "Subgroup 3 L", BroadcastPalette::cyan.brighter(0.2f)});
        rows.push_back({daw::audio::OutputBusSource::Subgroup3, 1, "Subgroup 3 R", BroadcastPalette::cyan.brighter(0.2f)});
        rows.push_back({daw::audio::OutputBusSource::Subgroup4, 0, "Subgroup 4 L", BroadcastPalette::cyan.brighter(0.2f)});
        rows.push_back({daw::audio::OutputBusSource::Subgroup4, 1, "Subgroup 4 R", BroadcastPalette::cyan.brighter(0.2f)});
    } else if (groupIdx == 1) {
        // Aux Buses 1-4 (L/R) + Core PGM/Cue/Mix-Minus for easy co-routing
        rows.push_back({daw::audio::OutputBusSource::Aux1, 0, "Aux 1 L", BroadcastPalette::amber});
        rows.push_back({daw::audio::OutputBusSource::Aux1, 1, "Aux 1 R", BroadcastPalette::amber});
        rows.push_back({daw::audio::OutputBusSource::Aux2, 0, "Aux 2 L", BroadcastPalette::amber});
        rows.push_back({daw::audio::OutputBusSource::Aux2, 1, "Aux 2 R", BroadcastPalette::amber});
        rows.push_back({daw::audio::OutputBusSource::Aux3, 0, "Aux 3 (Talkback) L", BroadcastPalette::amber});
        rows.push_back({daw::audio::OutputBusSource::Aux3, 1, "Aux 3 (Talkback) R", BroadcastPalette::amber});
        rows.push_back({daw::audio::OutputBusSource::Aux4, 0, "Aux 4 (Talkback) L", BroadcastPalette::amber});
        rows.push_back({daw::audio::OutputBusSource::Aux4, 1, "Aux 4 (Talkback) R", BroadcastPalette::amber});
        rows.push_back({daw::audio::OutputBusSource::MasterPgm, 0, "Master PGM L", BroadcastPalette::green});
        rows.push_back({daw::audio::OutputBusSource::MasterPgm, 1, "Master PGM R", BroadcastPalette::green});
        rows.push_back({daw::audio::OutputBusSource::MixMinus1, 0, "Mix-Minus 1 L", BroadcastPalette::red.brighter(0.2f)});
        rows.push_back({daw::audio::OutputBusSource::MixMinus1, 1, "Mix-Minus 1 R", BroadcastPalette::red.brighter(0.2f)});
        rows.push_back({daw::audio::OutputBusSource::MixMinus2, 0, "Mix-Minus 2 L", BroadcastPalette::red.brighter(0.2f)});
        rows.push_back({daw::audio::OutputBusSource::MixMinus2, 1, "Mix-Minus 2 R", BroadcastPalette::red.brighter(0.2f)});
        rows.push_back({daw::audio::OutputBusSource::MonitorCue, 0, "Monitor / Cue L", BroadcastPalette::cyan});
        rows.push_back({daw::audio::OutputBusSource::MonitorCue, 1, "Monitor / Cue R", BroadcastPalette::cyan});
    } else {
        // Direct Out banks of 16 channels: groupIdx 2 => Ch 1..16, ..., groupIdx 9 => Ch 113..128
        const int baseCh = (groupIdx - 2) * 16;
        for (int i = 0; i < 16; ++i) {
            const int ch = baseCh + i;
            if (ch >= daw::audio::kMaxMixerInputs) break;
            rows.push_back({daw::audio::makeDirectInputSource(ch), 0,
                            "Dir Ch " + juce::String(ch + 1) + " (" + juce::String(engine.mixer().inputName(ch)) + ")",
                            BroadcastPalette::textPrimary});
        }
    }
    return rows;
}

}  // namespace

// ============================================================================
// 1. Visual 16x16 Input Crosspoint Matrix (up to 128 HW / 64 CrossLink RX -> 128 Mixer Ch)
// ============================================================================
class IoPatchbayComponent::InputCrosspointGrid final : public juce::Component {
public:
    explicit InputCrosspointGrid(daw::audio::AudioEngine& engine) : engine_(engine) {}

    void setConfig(daw::audio::InputSourceType srcType, int srcBank, int dstBank, bool stereoClick) {
        srcType_ = srcType;
        srcBank_ = srcBank;
        dstBank_ = dstBank;
        stereoClick_ = stereoClick;
        repaint();
    }

    int srcBase() const noexcept { return srcBank_ * 16; }
    int dstBase() const noexcept { return dstBank_ * 16; }

    void paint(juce::Graphics& g) override {
        auto bounds = getLocalBounds();
        g.fillAll(BroadcastPalette::bgDark);
        if (bounds.getWidth() < 300 || bounds.getHeight() < 180) return;

        const int leftColW = 205;
        const int topHdrH = 54;
        const int numRows = 16;
        const int numCols = (srcType_ == daw::audio::InputSourceType::TestGenerator) ? 1 : 16;
        const float cellW = static_cast<float>(bounds.getWidth() - leftColW) / static_cast<float>(numCols);
        const float cellH = static_cast<float>(bounds.getHeight() - topHdrH) / static_cast<float>(numRows);

        // Top-left corner legend
        auto corner = juce::Rectangle<int>(0, 0, leftColW, topHdrH);
        g.setColour(BroadcastPalette::panelBg);
        g.fillRect(corner);
        g.setColour(BroadcastPalette::border);
        g.drawRect(corner);
        g.setColour(BroadcastPalette::textMuted);
        g.setFont(juce::Font(juce::FontOptions(10.5f, juce::Font::bold)));
        g.drawText("MIXER CH (ROWS)  \\  SOURCES (COLS)\nClick: Patch  |  Shift/Stereo: L+R",
                   corner.reduced(6, 4), juce::Justification::centredLeft);

        const int detHwIn = engine_.detectedHardwareInputCount();
        const int activeMixerCh = engine_.mixer().activeInputCount();

        // Column headers (Sources with live signal LEDs & real device port names)
        for (int c = 0; c < numCols; ++c) {
            const int srcIdx = srcBase() + c;
            const auto colRect = juce::Rectangle<float>(
                static_cast<float>(leftColW) + static_cast<float>(c) * cellW, 0.0f, cellW, static_cast<float>(topHdrH));
            const bool hovered = (c == hoverCol_);
            g.setColour(hovered ? BroadcastPalette::stripHeader.brighter(0.2f) : BroadcastPalette::stripHeader);
            g.fillRect(colRect);
            g.setColour(BroadcastPalette::border);
            g.drawRect(colRect, 1.0f);

            float peak = 0.0f;
            juce::String topTitle;
            juce::String subTitle;
            bool portPresent = true;
            if (srcType_ == daw::audio::InputSourceType::Hardware) {
                peak = engine_.hwInputPeak(srcIdx);
                portPresent = (detHwIn == 0) || (srcIdx < detHwIn);
                topTitle = "HW " + juce::String(srcIdx + 1);
                subTitle = juce::String(engine_.patchbay().hardwareInputAlias(srcIdx));
            } else if (srcType_ == daw::audio::InputSourceType::CrossLinkRx) {
                peak = engine_.clRxPeak(srcIdx);
                portPresent = (srcIdx < engine_.crossLink().config().numRxChannels);
                topTitle = "CL " + juce::String(srcIdx + 1);
                subTitle = juce::String(engine_.patchbay().crossLinkRxAlias(srcIdx));
            } else {
                topTitle = "TEST TONE";
                subTitle = "Broadcast Gen";
            }

            // Live signal LED at top of column header
            g.setColour(signalLedColour(peak));
            g.fillEllipse(colRect.getCentreX() - 4.0f, 5.0f, 8.0f, 8.0f);

            g.setColour(portPresent ? BroadcastPalette::textPrimary : BroadcastPalette::textMuted.withAlpha(0.5f));
            g.setFont(juce::Font(juce::FontOptions(10.5f, juce::Font::bold)));
            g.drawText(topTitle, colRect.withTrimmedTop(14.0f).removeFromTop(16.0f).reduced(2.0f, 0.0f),
                       juce::Justification::centred, true);

            g.setColour(BroadcastPalette::textMuted);
            g.setFont(juce::Font(juce::FontOptions(9.0f)));
            g.drawText(subTitle, colRect.withTrimmedTop(31.0f).reduced(2.0f, 0.0f),
                       juce::Justification::centred, true);
        }

        // Rows (Mixer Input Channels) & Crosspoint Cells
        for (int r = 0; r < numRows; ++r) {
            const int ch = dstBase() + r;
            if (ch >= daw::audio::kMaxMixerInputs) break;

            const float y = static_cast<float>(topHdrH) + static_cast<float>(r) * cellH;
            const auto rowHdr = juce::Rectangle<float>(0.0f, y, static_cast<float>(leftColW), cellH);
            const bool isActiveCh = (ch < activeMixerCh);
            const bool rowHovered = (r == hoverRow_);

            g.setColour(rowHovered ? BroadcastPalette::stripHeader.brighter(0.18f)
                                   : ((r % 2 == 0) ? BroadcastPalette::panelBg : BroadcastPalette::stripBg));
            g.fillRect(rowHdr);
            g.setColour(BroadcastPalette::border);
            g.drawRect(rowHdr, 1.0f);

            const auto patch = engine_.patchbay().getMixerInputPatch(ch);
            const auto mSnap = engine_.mixer().inputMeter(ch).peek();
            const float chPeak = std::max(mSnap.peakL, mSnap.peakR);

            // Live channel signal indicator
            g.setColour(signalLedColour(chPeak));
            g.fillRoundedRectangle(5.0f, y + 4.0f, 4.0f, cellH - 8.0f, 2.0f);

            g.setColour(isActiveCh ? BroadcastPalette::textPrimary : BroadcastPalette::textMuted.withAlpha(0.45f));
            g.setFont(juce::Font(juce::FontOptions(11.0f, juce::Font::bold)));
            g.drawText(juce::String::formatted("%03d ", ch + 1) + juce::String(engine_.mixer().inputName(ch)),
                       rowHdr.withTrimmedLeft(13.0f).withTrimmedRight(62.0f),
                       juce::Justification::centredLeft, true);

            // Current patch summary badge
            auto badge = rowHdr.withTrimmedLeft(static_cast<float>(leftColW - 58)).reduced(3.0f, 4.0f);
            juce::Colour bCol = BroadcastPalette::stripHeader;
            if (patch.sourceType == daw::audio::InputSourceType::Hardware) bCol = BroadcastPalette::green.withAlpha(0.28f);
            else if (patch.sourceType == daw::audio::InputSourceType::CrossLinkRx) bCol = BroadcastPalette::cyan.withAlpha(0.28f);
            else if (patch.sourceType == daw::audio::InputSourceType::TestGenerator) bCol = BroadcastPalette::amber.withAlpha(0.32f);
            g.setColour(bCol);
            g.fillRoundedRectangle(badge, 3.0f);
            g.setColour(patch.sourceType == daw::audio::InputSourceType::None ? BroadcastPalette::textMuted : BroadcastPalette::textPrimary);
            g.setFont(juce::Font(juce::FontOptions(9.5f, juce::Font::bold)));
            g.drawText(shortPatchSummary(patch), badge, juce::Justification::centred, true);

            // Crosspoint cells
            for (int c = 0; c < numCols; ++c) {
                const int srcIdx = srcBase() + c;
                const auto cell = juce::Rectangle<float>(
                    static_cast<float>(leftColW) + static_cast<float>(c) * cellW, y, cellW, cellH);

                const bool isCrossHover = (r == hoverRow_ && c == hoverCol_);
                const bool isLineHover = (r == hoverRow_ || c == hoverCol_);
                const bool isDiag = (r == c && srcBank_ == dstBank_);

                juce::Colour bg = (r % 2 == 0) ? BroadcastPalette::bgDark : BroadcastPalette::panelBg.darker(0.15f);
                if (isDiag) bg = bg.brighter(0.05f);
                if (isLineHover) bg = BroadcastPalette::cyan.withAlpha(0.09f);
                if (isCrossHover) bg = BroadcastPalette::cyan.withAlpha(0.24f);
                g.setColour(bg);
                g.fillRect(cell);
                g.setColour(BroadcastPalette::border.withAlpha(0.55f));
                g.drawRect(cell, 0.7f);

                bool matchL = false;
                bool matchR = false;
                if (patch.sourceType == srcType_) {
                    if (srcType_ == daw::audio::InputSourceType::TestGenerator) {
                        matchL = true;
                    } else {
                        matchL = (patch.leftChannel == srcIdx);
                        matchR = (patch.stereo && patch.rightChannel == srcIdx);
                    }
                }

                if (matchL || matchR) {
                    const juce::Colour dotCol =
                        (srcType_ == daw::audio::InputSourceType::Hardware) ? BroadcastPalette::green
                        : ((srcType_ == daw::audio::InputSourceType::CrossLinkRx) ? BroadcastPalette::cyan
                                                                                  : BroadcastPalette::amber);
                    auto pill = cell.reduced(4.0f, 3.0f);
                    g.setColour(dotCol);
                    g.fillRoundedRectangle(pill, 4.0f);
                    g.setColour(BroadcastPalette::bgDark);
                    g.setFont(juce::Font(juce::FontOptions(10.0f, juce::Font::bold)));
                    const juce::String glyph = (matchL && matchR) ? "LR"
                                               : (patch.stereo ? (matchL ? "L" : "R") : "IN");
                    g.drawText(glyph, pill, juce::Justification::centred);
                }
            }
        }
    }

    void mouseMove(const juce::MouseEvent& e) override {
        updateHover(e.getPosition());
    }

    void mouseExit(const juce::MouseEvent&) override {
        hoverRow_ = -1;
        hoverCol_ = -1;
        repaint();
    }

    void mouseDown(const juce::MouseEvent& e) override {
        updateHover(e.getPosition());
        if (hoverRow_ < 0 || hoverRow_ >= 16) return;
        const int ch = dstBase() + hoverRow_;
        if (ch < 0 || ch >= daw::audio::kMaxMixerInputs) return;

        if (e.mods.isPopupMenu()) {
            engine_.patchbay().setMixerInputPatch(ch, daw::audio::InputPatchEntry{});
            repaint();
            return;
        }

        if (hoverCol_ < 0) return;
        const int srcIdx = srcBase() + hoverCol_;
        const auto cur = engine_.patchbay().getMixerInputPatch(ch);

        // Clicking an already-active crosspoint toggles it OFF
        if (cur.sourceType == srcType_ &&
            (srcType_ == daw::audio::InputSourceType::TestGenerator || cur.leftChannel == srcIdx)) {
            engine_.patchbay().setMixerInputPatch(ch, daw::audio::InputPatchEntry{});
        } else {
            daw::audio::InputPatchEntry next{};
            next.sourceType = srcType_;
            next.leftChannel = static_cast<int16_t>(srcIdx);
            const bool wantStereo = (stereoClick_ || e.mods.isShiftDown()) &&
                                    (srcType_ != daw::audio::InputSourceType::TestGenerator);
            const int maxSrc = (srcType_ == daw::audio::InputSourceType::CrossLinkRx)
                                   ? daw::audio::kMaxCrossLinkIoChannels
                                   : daw::audio::kMaxHwChannels;
            if (wantStereo && srcIdx + 1 < maxSrc) {
                next.stereo = true;
                next.rightChannel = static_cast<int16_t>(srcIdx + 1);
            } else {
                next.stereo = false;
                next.rightChannel = -1;
            }
            engine_.patchbay().setMixerInputPatch(ch, next);
            // Auto-expand mixer active input count if user patches a channel beyond current count
            if (ch >= engine_.mixer().activeInputCount()) {
                engine_.mixer().setActiveInputCount(std::min(daw::audio::kMaxMixerInputs, ((ch / 16) + 1) * 16));
            }
        }
        repaint();
    }

private:
    void updateHover(juce::Point<int> pt) {
        const int leftColW = 205;
        const int topHdrH = 54;
        const int numCols = (srcType_ == daw::audio::InputSourceType::TestGenerator) ? 1 : 16;
        const float cellW = static_cast<float>(getWidth() - leftColW) / static_cast<float>(numCols);
        const float cellH = static_cast<float>(getHeight() - topHdrH) / 16.0f;

        int nr = -1, nc = -1;
        if (pt.y >= topHdrH && cellH > 1.0f) {
            nr = std::clamp(static_cast<int>(static_cast<float>(pt.y - topHdrH) / cellH), 0, 15);
        }
        if (pt.x >= leftColW && cellW > 1.0f) {
            nc = std::clamp(static_cast<int>(static_cast<float>(pt.x - leftColW) / cellW), 0, numCols - 1);
        }
        if (nr != hoverRow_ || nc != hoverCol_) {
            hoverRow_ = nr;
            hoverCol_ = nc;
            repaint();
        }
    }

    daw::audio::AudioEngine& engine_;
    daw::audio::InputSourceType srcType_ = daw::audio::InputSourceType::Hardware;
    int srcBank_ = 0;
    int dstBank_ = 0;
    bool stereoClick_ = false;
    int hoverRow_ = -1;
    int hoverCol_ = -1;
};

// ============================================================================
// 2. Visual 1-to-Many Output Crosspoint Matrix (Buses & Directs -> 128 HW Out / 64 CrossLink TX)
// ============================================================================
class IoPatchbayComponent::OutputCrosspointGrid final : public juce::Component {
public:
    explicit OutputCrosspointGrid(daw::audio::AudioEngine& engine) : engine_(engine) {}

    void setConfig(bool isCrossLinkTx, int destBank, int busGroupIdx) {
        isCrossLinkTx_ = isCrossLinkTx;
        destBank_ = destBank;
        busGroupIdx_ = busGroupIdx;
        repaint();
    }

    int destBase() const noexcept { return destBank_ * 16; }

    void paint(juce::Graphics& g) override {
        auto bounds = getLocalBounds();
        g.fillAll(BroadcastPalette::bgDark);
        if (bounds.getWidth() < 300 || bounds.getHeight() < 180) return;

        const auto rows = buildOutputBusSpecs(busGroupIdx_, engine_);
        const int numRows = static_cast<int>(rows.size());
        if (numRows == 0) return;

        const int leftColW = 205;
        const int topHdrH = 58;
        const int numCols = 16;
        const float cellW = static_cast<float>(bounds.getWidth() - leftColW) / static_cast<float>(numCols);
        const float cellH = static_cast<float>(bounds.getHeight() - topHdrH) / static_cast<float>(numRows);

        auto corner = juce::Rectangle<int>(0, 0, leftColW, topHdrH);
        g.setColour(BroadcastPalette::panelBg);
        g.fillRect(corner);
        g.setColour(BroadcastPalette::border);
        g.drawRect(corner);
        g.setColour(BroadcastPalette::textMuted);
        g.setFont(juce::Font(juce::FontOptions(10.0f, juce::Font::bold)));
        g.drawText("BUS / DIRECT (ROWS) -> OUTS (COLS)\nClick header: Port ON/OFF | Cell: Route",
                   corner.reduced(6, 4), juce::Justification::centredLeft);

        const int detHwOut = engine_.detectedHardwareOutputCount();

        // Column headers (Output Ports with ON/OFF badge & live output signal LED)
        for (int c = 0; c < numCols; ++c) {
            const int outIdx = destBase() + c;
            const auto colRect = juce::Rectangle<float>(
                static_cast<float>(leftColW) + static_cast<float>(c) * cellW, 0.0f, cellW, static_cast<float>(topHdrH));

            const bool portEn = isCrossLinkTx_ ? true : engine_.patchbay().isHardwareOutputEnabled(outIdx);
            const float peak = isCrossLinkTx_ ? engine_.clTxPeak(outIdx) : engine_.hwOutputPeak(outIdx);
            const bool present = isCrossLinkTx_ ? (outIdx < engine_.crossLink().config().numTxChannels)
                                                : ((detHwOut == 0) || (outIdx < detHwOut));

            g.setColour((c == hoverCol_) ? BroadcastPalette::stripHeader.brighter(0.2f) : BroadcastPalette::stripHeader);
            g.fillRect(colRect);
            g.setColour(BroadcastPalette::border);
            g.drawRect(colRect, 1.0f);

            g.setColour(signalLedColour(peak));
            g.fillEllipse(colRect.getCentreX() - 4.0f, 4.0f, 8.0f, 8.0f);

            g.setColour(present ? BroadcastPalette::textPrimary : BroadcastPalette::textMuted.withAlpha(0.5f));
            g.setFont(juce::Font(juce::FontOptions(10.0f, juce::Font::bold)));
            g.drawText(isCrossLinkTx_ ? ("TX " + juce::String(outIdx + 1)) : ("OUT " + juce::String(outIdx + 1)),
                       colRect.withTrimmedTop(13.0f).removeFromTop(14.0f), juce::Justification::centred);

            const juce::String alias = isCrossLinkTx_ ? juce::String(engine_.patchbay().crossLinkTxAlias(outIdx))
                                                      : juce::String(engine_.patchbay().hardwareOutputAlias(outIdx));
            g.setColour(BroadcastPalette::textMuted);
            g.setFont(juce::Font(juce::FontOptions(8.5f)));
            g.drawText(alias, colRect.withTrimmedTop(27.0f).removeFromTop(13.0f).reduced(2.0f, 0.0f),
                       juce::Justification::centred, true);

            if (!isCrossLinkTx_) {
                auto pill = colRect.withTrimmedTop(41.0f).reduced(5.0f, 2.0f);
                g.setColour(portEn ? BroadcastPalette::green.withAlpha(0.32f) : BroadcastPalette::red.withAlpha(0.35f));
                g.fillRoundedRectangle(pill, 2.5f);
                g.setColour(portEn ? BroadcastPalette::green : BroadcastPalette::red.brighter(0.25f));
                g.setFont(juce::Font(juce::FontOptions(8.5f, juce::Font::bold)));
                g.drawText(portEn ? "ON" : "MUTE", pill, juce::Justification::centred);
            }
        }

        // Rows & Crosspoints
        for (int r = 0; r < numRows; ++r) {
            const auto& spec = rows[static_cast<size_t>(r)];
            const float y = static_cast<float>(topHdrH) + static_cast<float>(r) * cellH;
            const auto rowHdr = juce::Rectangle<float>(0.0f, y, static_cast<float>(leftColW), cellH);

            g.setColour((r == hoverRow_) ? BroadcastPalette::stripHeader.brighter(0.18f)
                                         : ((r % 2 == 0) ? BroadcastPalette::panelBg : BroadcastPalette::stripBg));
            g.fillRect(rowHdr);
            g.setColour(BroadcastPalette::border);
            g.drawRect(rowHdr, 1.0f);

            g.setColour(spec.colour);
            g.fillRect(3.0f, y + 3.0f, 4.0f, cellH - 6.0f);
            g.setColour(BroadcastPalette::textPrimary);
            g.setFont(juce::Font(juce::FontOptions(11.0f, juce::Font::bold)));
            g.drawText(spec.label, rowHdr.withTrimmedLeft(12.0f).reduced(2.0f, 0.0f),
                       juce::Justification::centredLeft, true);

            for (int c = 0; c < numCols; ++c) {
                const int outIdx = destBase() + c;
                const auto cell = juce::Rectangle<float>(
                    static_cast<float>(leftColW) + static_cast<float>(c) * cellW, y, cellW, cellH);

                const bool crossHover = (r == hoverRow_ && c == hoverCol_);
                const bool lineHover = (r == hoverRow_ || c == hoverCol_);
                juce::Colour bg = (r % 2 == 0) ? BroadcastPalette::bgDark : BroadcastPalette::panelBg.darker(0.15f);
                if (lineHover) bg = BroadcastPalette::cyan.withAlpha(0.09f);
                if (crossHover) bg = BroadcastPalette::cyan.withAlpha(0.24f);
                g.setColour(bg);
                g.fillRect(cell);
                g.setColour(BroadcastPalette::border.withAlpha(0.55f));
                g.drawRect(cell, 0.7f);

                const auto route = isCrossLinkTx_ ? engine_.patchbay().getCrossLinkTxRoute(outIdx)
                                                  : engine_.patchbay().getHardwareOutputRoute(outIdx);
                if (route.enabled && route.bus == spec.bus && route.leg == spec.leg) {
                    auto pill = cell.reduced(4.0f, 3.0f);
                    g.setColour(spec.colour);
                    g.fillRoundedRectangle(pill, 4.0f);
                    g.setColour(BroadcastPalette::bgDark);
                    g.setFont(juce::Font(juce::FontOptions(9.5f, juce::Font::bold)));
                    g.drawText(spec.leg == 0 ? "L" : "R", pill, juce::Justification::centred);
                }
            }
        }
    }

    void mouseMove(const juce::MouseEvent& e) override { updateHover(e.getPosition()); }
    void mouseExit(const juce::MouseEvent&) override {
        hoverRow_ = -1;
        hoverCol_ = -1;
        repaint();
    }

    void mouseDown(const juce::MouseEvent& e) override {
        const int leftColW = 205;
        const int topHdrH = 58;
        const float cellW = static_cast<float>(getWidth() - leftColW) / 16.0f;

        // Clicking top header toggles Hardware Output Port Enable/Mute
        if (e.y < topHdrH && e.x >= leftColW && !isCrossLinkTx_ && cellW > 1.0f) {
            const int c = std::clamp(static_cast<int>(static_cast<float>(e.x - leftColW) / cellW), 0, 15);
            const int outIdx = destBase() + c;
            engine_.patchbay().setHardwareOutputEnabled(outIdx, !engine_.patchbay().isHardwareOutputEnabled(outIdx));
            repaint();
            return;
        }

        updateHover(e.getPosition());
        const auto rows = buildOutputBusSpecs(busGroupIdx_, engine_);
        if (hoverRow_ < 0 || hoverRow_ >= static_cast<int>(rows.size()) || hoverCol_ < 0 || hoverCol_ >= 16) return;

        const auto& spec = rows[static_cast<size_t>(hoverRow_)];
        const int outIdx = destBase() + hoverCol_;
        const auto cur = isCrossLinkTx_ ? engine_.patchbay().getCrossLinkTxRoute(outIdx)
                                        : engine_.patchbay().getHardwareOutputRoute(outIdx);

        daw::audio::OutputRouteEntry next{};
        if (cur.enabled && cur.bus == spec.bus && cur.leg == spec.leg) {
            next.enabled = false;
            next.bus = daw::audio::OutputBusSource::None;
        } else {
            next.enabled = true;
            next.bus = spec.bus;
            next.leg = spec.leg;
        }

        if (isCrossLinkTx_) {
            engine_.patchbay().setCrossLinkTxRoute(outIdx, next);
        } else {
            if (next.enabled) engine_.patchbay().setHardwareOutputEnabled(outIdx, true);
            engine_.patchbay().setHardwareOutputRoute(outIdx, next);
        }
        repaint();
    }

private:
    void updateHover(juce::Point<int> pt) {
        const int leftColW = 205;
        const int topHdrH = 58;
        const float cellW = static_cast<float>(getWidth() - leftColW) / 16.0f;
        const float cellH = static_cast<float>(getHeight() - topHdrH) / 16.0f;
        int nr = -1, nc = -1;
        if (pt.y >= topHdrH && cellH > 1.0f) {
            nr = std::clamp(static_cast<int>(static_cast<float>(pt.y - topHdrH) / cellH), 0, 15);
        }
        if (pt.x >= leftColW && cellW > 1.0f) {
            nc = std::clamp(static_cast<int>(static_cast<float>(pt.x - leftColW) / cellW), 0, 15);
        }
        if (nr != hoverRow_ || nc != hoverCol_) {
            hoverRow_ = nr;
            hoverCol_ = nc;
            repaint();
        }
    }

    daw::audio::AudioEngine& engine_;
    bool isCrossLinkTx_ = false;
    int destBank_ = 0;
    int busGroupIdx_ = 0;
    int hoverRow_ = -1;
    int hoverCol_ = -1;
};

// ============================================================================
// 3. Audio Channel Auto-Sync Console (Time/Phase FFT Aligner + Drift ASRC + Device Layout Sync)
// ============================================================================
class IoPatchbayComponent::AutoSyncView final : public juce::Component,
                                                private juce::TableListBoxModel {
public:
    explicit AutoSyncView(daw::audio::AudioEngine& engine) : engine_(engine) {
        alignHeader_.setFont(juce::Font(juce::FontOptions(12.0f, juce::Font::bold)));
        alignHeader_.setColour(juce::Label::textColourId, BroadcastPalette::cyan);
        addAndMakeVisible(alignHeader_);

        addAndMakeVisible(refChLbl_);
        addAndMakeVisible(refChBox_);

        addAndMakeVisible(maxLagLbl_);
        maxLagBox_.addItem("+/- 10 ms", 480);
        maxLagBox_.addItem("+/- 25 ms", 1200);
        maxLagBox_.addItem("+/- 50 ms (Default)", 2400);
        maxLagBox_.addItem("+/- 100 ms", 4800);
        maxLagBox_.setSelectedId(2400, juce::dontSendNotification);
        addAndMakeVisible(maxLagBox_);

        autoPhaseToggle_.setToggleState(true, juce::dontSendNotification);
        addAndMakeVisible(autoPhaseToggle_);

        continuousToggle_.onClick = [this]() {
            engine_.mixer().autoAligner().setContinuousEnabled(continuousToggle_.getToggleState());
        };
        addAndMakeVisible(continuousToggle_);

        analyzeBtn_.setColour(juce::TextButton::buttonColourId, BroadcastPalette::green.darker(0.3f));
        analyzeBtn_.onClick = [this]() { triggerAlignCapture(); };
        addAndMakeVisible(analyzeBtn_);

        resetDelaysBtn_.onClick = [this]() {
            engine_.mixer().resetAllAlignmentDelays();
            alignStatusLbl_.setText("All per-channel alignment delays reset to 0 samples.", juce::dontSendNotification);
            resultsTable_.repaint();
        };
        addAndMakeVisible(resetDelaysBtn_);

        alignStatusLbl_.setFont(juce::Font(juce::FontOptions(11.5f)));
        alignStatusLbl_.setColour(juce::Label::textColourId, BroadcastPalette::cyan);
        addAndMakeVisible(alignStatusLbl_);

        resultsTable_.setModel(this);
        resultsTable_.setColour(juce::ListBox::backgroundColourId, BroadcastPalette::bgDark);
        resultsTable_.setColour(juce::ListBox::outlineColourId, BroadcastPalette::border);
        resultsTable_.setOutlineThickness(1);
        resultsTable_.getHeader().addColumn("Ch", 1, 52);
        resultsTable_.getHeader().addColumn("Name", 2, 140);
        resultsTable_.getHeader().addColumn("Source", 3, 95);
        resultsTable_.getHeader().addColumn("RMS Level", 4, 88);
        resultsTable_.getHeader().addColumn("Measured Offset", 5, 130);
        resultsTable_.getHeader().addColumn("Applied Delay", 6, 130);
        resultsTable_.getHeader().addColumn("Phase", 7, 75);
        resultsTable_.getHeader().addColumn("Correlation", 8, 92);
        resultsTable_.getHeader().addColumn("Status", 9, 130);
        addAndMakeVisible(resultsTable_);

        // Bottom Left: Clock Drift ASRC
        clockHeader_.setFont(juce::Font(juce::FontOptions(12.0f, juce::Font::bold)));
        clockHeader_.setColour(juce::Label::textColourId, BroadcastPalette::green);
        addAndMakeVisible(clockHeader_);

        driftAsrToggle_.setToggleState(engine_.crossLink().isDriftAutoSyncEnabled(), juce::dontSendNotification);
        driftAsrToggle_.onClick = [this]() {
            engine_.crossLink().setDriftAutoSyncEnabled(driftAsrToggle_.getToggleState());
        };
        addAndMakeVisible(driftAsrToggle_);

        clockTelemetryLbl_.setFont(juce::Font(juce::FontOptions(11.5f)));
        clockTelemetryLbl_.setColour(juce::Label::textColourId, BroadcastPalette::textPrimary);
        addAndMakeVisible(clockTelemetryLbl_);

        // Bottom Right: Device I/O Auto-Sync
        ioSyncHeader_.setFont(juce::Font(juce::FontOptions(12.0f, juce::Font::bold)));
        ioSyncHeader_.setColour(juce::Label::textColourId, BroadcastPalette::amber);
        addAndMakeVisible(ioSyncHeader_);

        syncExpandToggle_.setToggleState(true, juce::dontSendNotification);
        syncPatchToggle_.setToggleState(true, juce::dontSendNotification);
        syncNamesToggle_.setToggleState(true, juce::dontSendNotification);
        syncSrToggle_.setToggleState(true, juce::dontSendNotification);
        addAndMakeVisible(syncExpandToggle_);
        addAndMakeVisible(syncPatchToggle_);
        addAndMakeVisible(syncNamesToggle_);
        addAndMakeVisible(syncSrToggle_);

        runIoSyncBtn_.setColour(juce::TextButton::buttonColourId, BroadcastPalette::cyan.darker(0.3f));
        runIoSyncBtn_.onClick = [this]() {
            const auto rep = engine_.syncIoWithDevices(
                syncExpandToggle_.getToggleState(),
                syncPatchToggle_.getToggleState(),
                syncNamesToggle_.getToggleState(),
                syncSrToggle_.getToggleState());
            ioSyncStatusLbl_.setText(rep.summary, juce::dontSendNotification);
            refreshFromEngine();
        };
        addAndMakeVisible(runIoSyncBtn_);

        ioSyncStatusLbl_.setFont(juce::Font(juce::FontOptions(11.5f)));
        ioSyncStatusLbl_.setColour(juce::Label::textColourId, BroadcastPalette::amber);
        addAndMakeVisible(ioSyncStatusLbl_);

        refreshFromEngine();
    }

    ~AutoSyncView() override { resultsTable_.setModel(nullptr); }

    void refreshFromEngine() {
        const int curSel = std::max(1, refChBox_.getSelectedId());
        refChBox_.clear(juce::dontSendNotification);
        const int nIn = engine_.mixer().activeInputCount();
        for (int i = 0; i < nIn; ++i) {
            refChBox_.addItem("Ch " + juce::String(i + 1) + " (" + juce::String(engine_.mixer().inputName(i)) + ")", i + 1);
        }
        refChBox_.setSelectedId(std::min(curSel, nIn), juce::dontSendNotification);
        driftAsrToggle_.setToggleState(engine_.crossLink().isDriftAutoSyncEnabled(), juce::dontSendNotification);
        continuousToggle_.setToggleState(engine_.mixer().autoAligner().isContinuousEnabled(), juce::dontSendNotification);
        cachedResults_ = engine_.mixer().autoAligner().lastResults();
        resultsTable_.updateContent();
    }

    void triggerAlignCapture() {
        const int refCh = std::max(0, refChBox_.getSelectedId() - 1);
        const int nIn = engine_.mixer().activeInputCount();
        std::vector<int> targets;
        for (int ch = 0; ch < nIn; ++ch) {
            if (ch == refCh) continue;
            if (engine_.patchbay().getMixerInputPatch(ch).sourceType != daw::audio::InputSourceType::None) {
                targets.push_back(ch);
            }
        }
        if (targets.empty()) {
            alignStatusLbl_.setText("Patch at least 2 audio channels (or assign Test Tone/HW/CrossLink) to auto-align.",
                                    juce::dontSendNotification);
            return;
        }
        const int maxLag = std::max(256, maxLagBox_.getSelectedId());
        if (engine_.mixer().autoAligner().beginCapture(refCh, targets, maxLag)) {
            alignStatusLbl_.setText("Capturing 170 ms window across " + juce::String(targets.size() + 1) + " channels...",
                                    juce::dontSendNotification);
        }
    }

    void tick() {
        auto& aligner = engine_.mixer().autoAligner();
        const auto st = aligner.state();
        if (st == daw::dsp::ChannelAutoAligner::CaptureState::Capturing) {
            const int pct = static_cast<int>(aligner.captureProgress() * 100.0f);
            alignStatusLbl_.setText("Capturing multi-channel audio for FFT sync... " + juce::String(pct) + "%",
                                    juce::dontSendNotification);
        } else if (st == daw::dsp::ChannelAutoAligner::CaptureState::Ready) {
            std::vector<daw::dsp::ChannelAlignMeasurement> res;
            std::string summary;
            const bool fixPhase = autoPhaseToggle_.getToggleState();
            if (aligner.analyze(fixPhase, res, &summary)) {
                engine_.mixer().applyAutoAlignResults(res, fixPhase);
                cachedResults_ = std::move(res);
                resultsTable_.updateContent();
                resultsTable_.repaint();
            }
            alignStatusLbl_.setText(summary, juce::dontSendNotification);
        } else if (aligner.isContinuousEnabled()) {
            if (++continuousCounter_ >= 30) {  // ~2 sec @ 15 Hz
                continuousCounter_ = 0;
                triggerAlignCapture();
            }
        }

        const auto cl = engine_.crossLink().stats();
        char cbuf[260];
        std::snprintf(cbuf, sizeof(cbuf),
                      "ASRC Drift Sync: %s  |  Ratio: %.6fx (%+.1f ppm)\n"
                      "CrossLink Clock: %s  |  RTT: %u us  |  Net Skew: %.2f ppm  |  RX Fill: %u smp (UR %llu)",
                      cl.driftAutoSyncEnabled ? "ACTIVE" : "BYPASSED",
                      cl.driftSyncRatio, cl.driftSyncPpm,
                      cl.rxRunning ? (cl.clockSynced ? "LOCKED" : "SYNCING") : "IDLE",
                      cl.rttUs, cl.clockSkewPpm, cl.rxRingFillFrames,
                      static_cast<unsigned long long>(cl.rxBridgeUnderruns));
        clockTelemetryLbl_.setText(cbuf, juce::dontSendNotification);
    }

    int getNumRows() override { return static_cast<int>(cachedResults_.size()); }

    void paintRowBackground(juce::Graphics& g, int row, int, int, bool sel) override {
        g.fillAll(sel ? BroadcastPalette::cyan.withAlpha(0.22f)
                      : ((row % 2 == 0) ? BroadcastPalette::panelBg : BroadcastPalette::stripBg));
    }

    void paintCell(juce::Graphics& g, int row, int col, int w, int h, bool) override {
        if (row < 0 || row >= static_cast<int>(cachedResults_.size())) return;
        const auto& m = cachedResults_[static_cast<size_t>(row)];
        juce::String txt;
        juce::Colour c = BroadcastPalette::textPrimary;
        switch (col) {
            case 1: txt = juce::String(m.channel + 1); break;
            case 2: txt = juce::String(engine_.mixer().inputName(m.channel)); break;
            case 3: txt = shortPatchSummary(engine_.patchbay().getMixerInputPatch(m.channel)); break;
            case 4: txt = juce::String(m.rmsDb, 1) + " dB"; break;
            case 5: txt = juce::String::formatted("%+d smp (%+.2f ms)", m.measuredLagSamples, m.measuredLagMs); break;
            case 6: txt = juce::String::formatted("%d smp (%.2f ms)", m.appliedDelaySamples, m.appliedDelayMs);
                    if (m.appliedDelaySamples > 0) c = BroadcastPalette::cyan;
                    break;
            case 7: txt = m.polarityInverted ? "INV (Ø)" : "Normal";
                    if (m.polarityInverted) c = BroadcastPalette::amber;
                    break;
            case 8: txt = juce::String(static_cast<int>(m.correlation * 100.0f)) + "%";
                    c = m.correlation >= 0.7f ? BroadcastPalette::green : (m.correlation >= 0.35f ? BroadcastPalette::amber : BroadcastPalette::red);
                    break;
            case 9: txt = juce::String(m.status);
                    c = m.synced ? BroadcastPalette::green : BroadcastPalette::textMuted;
                    break;
            default: break;
        }
        g.setColour(c);
        g.setFont(juce::Font(juce::FontOptions(11.5f)));
        g.drawText(txt, 6, 0, w - 10, h, juce::Justification::centredLeft, true);
    }

    void paint(juce::Graphics& g) override {
        g.fillAll(BroadcastPalette::bgDark);
        auto drawCard = [&g](const juce::Rectangle<int>& r) {
            g.setColour(BroadcastPalette::panelBg);
            g.fillRoundedRectangle(r.toFloat(), 6.0f);
            g.setColour(BroadcastPalette::border);
            g.drawRoundedRectangle(r.toFloat(), 6.0f, 1.0f);
        };
        drawCard(topCard_);
        drawCard(botLeftCard_);
        drawCard(botRightCard_);
    }

    void resized() override {
        auto area = getLocalBounds();
        auto bot = area.removeFromBottom(165);
        area.removeFromBottom(8);
        topCard_ = area;
        botLeftCard_ = bot.removeFromLeft(bot.getWidth() / 2 - 4);
        bot.removeFromLeft(8);
        botRightCard_ = bot;

        auto tc = topCard_.reduced(10, 8);
        alignHeader_.setBounds(tc.removeFromTop(20));
        tc.removeFromTop(6);
        auto r1 = tc.removeFromTop(26);
        refChLbl_.setBounds(r1.removeFromLeft(56));
        refChBox_.setBounds(r1.removeFromLeft(165));
        r1.removeFromLeft(8);
        maxLagLbl_.setBounds(r1.removeFromLeft(66));
        maxLagBox_.setBounds(r1.removeFromLeft(135));
        r1.removeFromLeft(8);
        autoPhaseToggle_.setBounds(r1.removeFromLeft(142));
        continuousToggle_.setBounds(r1.removeFromLeft(168));
        resetDelaysBtn_.setBounds(r1.removeFromRight(118));
        r1.removeFromRight(6);
        analyzeBtn_.setBounds(r1);

        tc.removeFromTop(6);
        alignStatusLbl_.setBounds(tc.removeFromTop(20));
        tc.removeFromTop(6);
        resultsTable_.setBounds(tc);

        auto bl = botLeftCard_.reduced(10, 8);
        clockHeader_.setBounds(bl.removeFromTop(22));
        bl.removeFromTop(6);
        driftAsrToggle_.setBounds(bl.removeFromTop(24));
        bl.removeFromTop(8);
        clockTelemetryLbl_.setBounds(bl);

        auto br = botRightCard_.reduced(10, 8);
        ioSyncHeader_.setBounds(br.removeFromTop(22));
        br.removeFromTop(6);
        auto srow = br.removeFromTop(24);
        syncExpandToggle_.setBounds(srow.removeFromLeft(155));
        syncPatchToggle_.setBounds(srow.removeFromLeft(160));
        syncNamesToggle_.setBounds(srow.removeFromLeft(120));
        syncSrToggle_.setBounds(srow);
        br.removeFromTop(8);
        auto bRow = br.removeFromTop(28);
        runIoSyncBtn_.setBounds(bRow.removeFromLeft(230));
        br.removeFromTop(6);
        ioSyncStatusLbl_.setBounds(br);
    }

private:
    daw::audio::AudioEngine& engine_;
    std::vector<daw::dsp::ChannelAlignMeasurement> cachedResults_;
    int continuousCounter_ = 0;

    juce::Rectangle<int> topCard_, botLeftCard_, botRightCard_;

    juce::Label alignHeader_{{}, "MULTI-CHANNEL TIME & PHASE AUTO-SYNCHRONIZER (FFT CROSS-CORRELATION, UP TO 128 CH)"};
    juce::Label refChLbl_{{}, "Ref Ch:"};
    juce::ComboBox refChBox_;
    juce::Label maxLagLbl_{{}, "Window:"};
    juce::ComboBox maxLagBox_;
    juce::ToggleButton autoPhaseToggle_{"Auto-Fix Polarity (Ø)"};
    juce::ToggleButton continuousToggle_{"Continuous Sync (2s)"};
    juce::TextButton analyzeBtn_{"Analyze & Auto-Sync Channels"};
    juce::TextButton resetDelaysBtn_{"Reset Delays"};
    juce::Label alignStatusLbl_{{}, "Select Reference channel and press Analyze & Auto-Sync to align acoustic/network latency & phase."};
    juce::TableListBox resultsTable_;

    juce::Label clockHeader_{{}, "CLOCK DOMAIN & CROSSLINK DRIFT AUTO-SYNC (FRACTIONAL ASRC)"};
    juce::ToggleButton driftAsrToggle_{"Enable Real-Time Fractional Clock-Drift Auto-Sync (Zero-Click ASRC)"};
    juce::Label clockTelemetryLbl_;

    juce::Label ioSyncHeader_{{}, "AUTOMATIC DEVICE & CHANNEL LAYOUT SYNC"};
    juce::ToggleButton syncExpandToggle_{"Auto-Expand to 128 Ch"};
    juce::ToggleButton syncPatchToggle_{"Auto-Patch HW+CL 1:1"};
    juce::ToggleButton syncNamesToggle_{"Sync Names"};
    juce::ToggleButton syncSrToggle_{"Sync Sample Rate"};
    juce::TextButton runIoSyncBtn_{"Sync All Channels with Devices Now"};
    juce::Label ioSyncStatusLbl_{{}, "Automatically matches channel count, 1:1 patching, CoreAudio port names, and sample rate."};
};

// ============================================================================
// 4. Detailed Devices & Ports Inspector
// ============================================================================
class IoPatchbayComponent::DeviceInspectorView final : public juce::Component {
public:
    explicit DeviceInspectorView(daw::audio::AudioEngine& engine) : engine_(engine) {
        devHeader_.setFont(juce::Font(juce::FontOptions(12.0f, juce::Font::bold)));
        devHeader_.setColour(juce::Label::textColourId, BroadcastPalette::cyan);
        addAndMakeVisible(devHeader_);

        devModel_ = std::make_unique<DevTableModel>(devices_);
        devTable_.setModel(devModel_.get());
        devTable_.setColour(juce::ListBox::backgroundColourId, BroadcastPalette::bgDark);
        devTable_.setColour(juce::ListBox::outlineColourId, BroadcastPalette::border);
        devTable_.setOutlineThickness(1);
        devTable_.getHeader().addColumn("Audio Device / Network", 1, 210);
        devTable_.getHeader().addColumn("Direction", 2, 80);
        devTable_.getHeader().addColumn("In / Out Ch", 3, 85);
        devTable_.getHeader().addColumn("SR / Buf", 4, 95);
        devTable_.getHeader().addColumn("Status", 5, 80);
        addAndMakeVisible(devTable_);

        portHeader_.setFont(juce::Font(juce::FontOptions(12.0f, juce::Font::bold)));
        portHeader_.setColour(juce::Label::textColourId, BroadcastPalette::green);
        addAndMakeVisible(portHeader_);

        portDomainBox_.addItem("Hardware Inputs (1..128)", 1);
        portDomainBox_.addItem("Hardware Outputs (1..128)", 2);
        portDomainBox_.addItem("CrossLink RX (1..64)", 3);
        portDomainBox_.addItem("CrossLink TX (1..64)", 4);
        portDomainBox_.setSelectedId(1, juce::dontSendNotification);
        portDomainBox_.onChange = [this]() { refreshPorts(); };
        addAndMakeVisible(portDomainBox_);

        for (int b = 0; b < 8; ++b) {
            portBankBox_.addItem("Ch " + juce::String(b * 16 + 1) + "-" + juce::String((b + 1) * 16), b + 1);
        }
        portBankBox_.setSelectedId(1, juce::dontSendNotification);
        portBankBox_.onChange = [this]() { refreshPorts(); };
        addAndMakeVisible(portBankBox_);

        aliasEdit_.setTextToShowWhenEmpty("Select port row & enter custom alias...", BroadcastPalette::textMuted);
        addAndMakeVisible(aliasEdit_);

        applyAliasBtn_.onClick = [this]() {
            const int row = portTable_.getSelectedRow();
            const int ch = (portBankBox_.getSelectedId() - 1) * 16 + row;
            const auto txt = aliasEdit_.getText().trim().toStdString();
            if (row < 0 || txt.empty()) return;
            const int dom = portDomainBox_.getSelectedId();
            if (dom == 1) engine_.patchbay().setHardwareInputAlias(ch, txt);
            else if (dom == 2) engine_.patchbay().setHardwareOutputAlias(ch, txt);
            else if (dom == 3) engine_.patchbay().setCrossLinkRxAlias(ch, txt);
            else if (dom == 4) engine_.patchbay().setCrossLinkTxAlias(ch, txt);
            refreshPorts();
        };
        addAndMakeVisible(applyAliasBtn_);

        togglePortBtn_.onClick = [this]() {
            const int row = portTable_.getSelectedRow();
            if (row < 0) return;
            const int ch = (portBankBox_.getSelectedId() - 1) * 16 + row;
            const int dom = portDomainBox_.getSelectedId();
            if (dom == 1) engine_.patchbay().setHardwareInputEnabled(ch, !engine_.patchbay().isHardwareInputEnabled(ch));
            else if (dom == 2) engine_.patchbay().setHardwareOutputEnabled(ch, !engine_.patchbay().isHardwareOutputEnabled(ch));
            refreshPorts();
        };
        addAndMakeVisible(togglePortBtn_);

        portModel_ = std::make_unique<PortTableModel>(engine_, portDomain_, portBank_);
        portTable_.setModel(portModel_.get());
        portTable_.setColour(juce::ListBox::backgroundColourId, BroadcastPalette::bgDark);
        portTable_.setColour(juce::ListBox::outlineColourId, BroadcastPalette::border);
        portTable_.setOutlineThickness(1);
        portTable_.getHeader().addColumn("Port #", 1, 64);
        portTable_.getHeader().addColumn("Port Name / Alias", 2, 220);
        portTable_.getHeader().addColumn("State", 3, 76);
        portTable_.getHeader().addColumn("Live Peak", 4, 96);
        addAndMakeVisible(portTable_);

        refreshAll();
    }

    ~DeviceInspectorView() override {
        devTable_.setModel(nullptr);
        portTable_.setModel(nullptr);
    }

    void refreshAll() {
        devices_ = engine_.getDetailedDeviceList();
        devTable_.updateContent();
        devTable_.repaint();
        refreshPorts();
    }

    void refreshPorts() {
        portDomain_ = portDomainBox_.getSelectedId();
        const int maxBanks = (portDomain_ >= 3) ? 4 : 8;
        portBank_ = std::clamp(portBankBox_.getSelectedId() - 1, 0, maxBanks - 1);
        portTable_.updateContent();
        portTable_.repaint();
    }

    void tickMeters() { portTable_.repaint(); }

    void paint(juce::Graphics& g) override {
        g.fillAll(BroadcastPalette::bgDark);
        g.setColour(BroadcastPalette::panelBg);
        g.fillRoundedRectangle(leftCard_.toFloat(), 6.0f);
        g.fillRoundedRectangle(rightCard_.toFloat(), 6.0f);
        g.setColour(BroadcastPalette::border);
        g.drawRoundedRectangle(leftCard_.toFloat(), 6.0f, 1.0f);
        g.drawRoundedRectangle(rightCard_.toFloat(), 6.0f, 1.0f);
    }

    void resized() override {
        auto area = getLocalBounds();
        leftCard_ = area.removeFromLeft(static_cast<int>(static_cast<float>(area.getWidth()) * 0.48f));
        area.removeFromLeft(8);
        rightCard_ = area;

        auto lc = leftCard_.reduced(10, 8);
        devHeader_.setBounds(lc.removeFromTop(22));
        lc.removeFromTop(6);
        devTable_.setBounds(lc);

        auto rc = rightCard_.reduced(10, 8);
        portHeader_.setBounds(rc.removeFromTop(22));
        rc.removeFromTop(6);
        auto pr1 = rc.removeFromTop(24);
        portDomainBox_.setBounds(pr1.removeFromLeft(210));
        pr1.removeFromLeft(6);
        portBankBox_.setBounds(pr1.removeFromLeft(110));
        pr1.removeFromLeft(8);
        togglePortBtn_.setBounds(pr1);

        rc.removeFromTop(6);
        auto pr2 = rc.removeFromTop(24);
        applyAliasBtn_.setBounds(pr2.removeFromRight(104));
        pr2.removeFromRight(6);
        aliasEdit_.setBounds(pr2);
        rc.removeFromTop(6);
        portTable_.setBounds(rc);
    }

private:
    class DevTableModel final : public juce::TableListBoxModel {
    public:
        explicit DevTableModel(const std::vector<daw::audio::AudioDeviceDetail>& d) : devs_(d) {}
        int getNumRows() override { return static_cast<int>(devs_.size()); }
        void paintRowBackground(juce::Graphics& g, int r, int, int, bool sel) override {
            g.fillAll(sel ? BroadcastPalette::cyan.withAlpha(0.22f)
                          : ((r % 2 == 0) ? BroadcastPalette::panelBg : BroadcastPalette::stripBg));
        }
        void paintCell(juce::Graphics& g, int r, int col, int w, int h, bool) override {
            if (r < 0 || r >= static_cast<int>(devs_.size())) return;
            const auto& d = devs_[static_cast<size_t>(r)];
            juce::String txt;
            juce::Colour c = BroadcastPalette::textPrimary;
            switch (col) {
                case 1: txt = juce::String(d.name); break;
                case 2: txt = (d.isInput && d.isOutput) ? "DUPLEX" : (d.isInput ? "INPUT" : "OUTPUT"); break;
                case 3: txt = juce::String(d.numInputChannels) + " / " + juce::String(d.numOutputChannels); break;
                case 4: txt = d.sampleRate > 0 ? (juce::String(d.sampleRate * 0.001, 1) + "k / " + juce::String(d.bufferSize)) : "-"; break;
                case 5: txt = d.isActive ? "ACTIVE" : "Ready";
                        c = d.isActive ? BroadcastPalette::green : BroadcastPalette::textMuted;
                        break;
                default: break;
            }
            g.setColour(c);
            g.setFont(juce::Font(juce::FontOptions(11.5f, d.isActive && col == 5 ? juce::Font::bold : juce::Font::plain)));
            g.drawText(txt, 6, 0, w - 10, h, juce::Justification::centredLeft, true);
        }
    private:
        const std::vector<daw::audio::AudioDeviceDetail>& devs_;
    };

    class PortTableModel final : public juce::TableListBoxModel {
    public:
        PortTableModel(daw::audio::AudioEngine& eng, int& dom, int& bank)
            : engine_(eng), domain_(dom), bank_(bank) {}
        int getNumRows() override { return 16; }
        void paintRowBackground(juce::Graphics& g, int r, int, int, bool sel) override {
            g.fillAll(sel ? BroadcastPalette::cyan.withAlpha(0.22f)
                          : ((r % 2 == 0) ? BroadcastPalette::panelBg : BroadcastPalette::stripBg));
        }
        void paintCell(juce::Graphics& g, int r, int col, int w, int h, bool) override {
            const int ch = bank_ * 16 + r;
            juce::String txt;
            juce::Colour c = BroadcastPalette::textPrimary;
            if (col == 1) {
                txt = juce::String::formatted("#%03d", ch + 1);
            } else if (col == 2) {
                if (domain_ == 1) txt = juce::String(engine_.patchbay().hardwareInputAlias(ch));
                else if (domain_ == 2) txt = juce::String(engine_.patchbay().hardwareOutputAlias(ch));
                else if (domain_ == 3) txt = juce::String(engine_.patchbay().crossLinkRxAlias(ch));
                else txt = juce::String(engine_.patchbay().crossLinkTxAlias(ch));
            } else if (col == 3) {
                bool on = true;
                if (domain_ == 1) on = engine_.patchbay().isHardwareInputEnabled(ch);
                else if (domain_ == 2) on = engine_.patchbay().isHardwareOutputEnabled(ch);
                txt = on ? "ENABLED" : "MUTED";
                c = on ? BroadcastPalette::green : BroadcastPalette::red;
            } else if (col == 4) {
                float pk = 0.0f;
                if (domain_ == 1) pk = engine_.hwInputPeak(ch);
                else if (domain_ == 2) pk = engine_.hwOutputPeak(ch);
                else if (domain_ == 3) pk = engine_.clRxPeak(ch);
                else pk = engine_.clTxPeak(ch);
                txt = formatPeakDb(pk);
                c = signalLedColour(pk);
            }
            g.setColour(c);
            g.setFont(juce::Font(juce::FontOptions(11.5f)));
            g.drawText(txt, 6, 0, w - 10, h, juce::Justification::centredLeft, true);
        }
    private:
        daw::audio::AudioEngine& engine_;
        int& domain_;
        int& bank_;
    };

    daw::audio::AudioEngine& engine_;
    std::vector<daw::audio::AudioDeviceDetail> devices_;
    int portDomain_ = 1;
    int portBank_ = 0;

    juce::Rectangle<int> leftCard_, rightCard_;
    juce::Label devHeader_{{}, "DETECTED AUDIO INTERFACES & CROSSLINK AoIP NETWORK"};
    std::unique_ptr<DevTableModel> devModel_;
    juce::TableListBox devTable_;

    juce::Label portHeader_{{}, "PHYSICAL & AoIP PORT INSPECTOR (ALIASES, ENABLE & LIVE PEAK)"};
    juce::ComboBox portDomainBox_;
    juce::ComboBox portBankBox_;
    juce::TextButton togglePortBtn_{"Enable / Mute Port"};
    juce::TextEditor aliasEdit_;
    juce::TextButton applyAliasBtn_{"Set Alias"};
    std::unique_ptr<PortTableModel> portModel_;
    juce::TableListBox portTable_;
};

// ============================================================================
// IoPatchbayComponent
// ============================================================================
IoPatchbayComponent::IoPatchbayComponent(daw::audio::AudioEngine& engine) : engine_(engine) {
    aoipOnlyToggle_.onClick = [this]() {
        engine_.setAoipOnlyMode(aoipOnlyToggle_.getToggleState(), 48000.0, 128);
        if (engine_.isAutoSyncIoEnabled()) engine_.syncIoWithDevices();
        refreshFromEngine();
    };
    addAndMakeVisible(aoipOnlyToggle_);

    addAndMakeVisible(inDevLabel_);
    inDevBox_.onChange = [this]() {
        if (inDevBox_.getSelectedId() > 0 && !engine_.isAoipOnlyMode()) {
            std::string err;
            if (engine_.setInputDevice(inDevBox_.getText().toStdString(), &err) && engine_.isAutoSyncIoEnabled()) {
                engine_.syncIoWithDevices();
            }
            refreshFromEngine();
        }
    };
    addAndMakeVisible(inDevBox_);

    addAndMakeVisible(outDevLabel_);
    outDevBox_.onChange = [this]() {
        if (outDevBox_.getSelectedId() > 0 && !engine_.isAoipOnlyMode()) {
            std::string err;
            if (engine_.setOutputDevice(outDevBox_.getText().toStdString(), &err) && engine_.isAutoSyncIoEnabled()) {
                engine_.syncIoWithDevices(false, false, true, false);
            }
            refreshFromEngine();
        }
    };
    addAndMakeVisible(outDevBox_);

    addAndMakeVisible(srLabel_);
    srBox_.onChange = [this]() {
        if (srBox_.getSelectedId() > 0) {
            engine_.setSampleRate(srBox_.getText().getDoubleValue());
            updateDeviceSummaryStrip();
        }
    };
    addAndMakeVisible(srBox_);

    addAndMakeVisible(bsLabel_);
    bsBox_.onChange = [this]() {
        if (bsBox_.getSelectedId() > 0) {
            engine_.setBufferSize(bsBox_.getText().getIntValue());
            updateDeviceSummaryStrip();
        }
    };
    addAndMakeVisible(bsBox_);

    addAndMakeVisible(chCountLabel_);
    for (int cnt : {16, 32, 48, 64, 96, 128}) {
        chCountBox_.addItem(juce::String(cnt) + " ch", cnt);
    }
    chCountBox_.setSelectedId(engine_.mixer().activeInputCount(), juce::dontSendNotification);
    chCountBox_.onChange = [this]() {
        const int cnt = std::clamp(chCountBox_.getSelectedId(), 16, daw::audio::kMaxMixerInputs);
        engine_.mixer().setActiveInputCount(cnt);
        refreshFromEngine();
    };
    addAndMakeVisible(chCountBox_);

    rescanBtn_.onClick = [this]() { refreshFromEngine(); };
    addAndMakeVisible(rescanBtn_);

    autoSyncIoToggle_.setToggleState(engine_.isAutoSyncIoEnabled(), juce::dontSendNotification);
    autoSyncIoToggle_.onClick = [this]() {
        engine_.setAutoSyncIoEnabled(autoSyncIoToggle_.getToggleState());
    };
    addAndMakeVisible(autoSyncIoToggle_);

    syncNowBtn_.setColour(juce::TextButton::buttonColourId, BroadcastPalette::cyan.darker(0.3f));
    syncNowBtn_.onClick = [this]() {
        const auto rep = engine_.syncIoWithDevices(true, true, true, true);
        deviceTelemetryLabel_.setText(rep.summary, juce::dontSendNotification);
        refreshFromEngine();
    };
    addAndMakeVisible(syncNowBtn_);

    addAndMakeVisible(sigGenLabel_);
    sigTypeBox_.addItem("Off", 1);
    sigTypeBox_.addItem("1 kHz Ref", 2);
    sigTypeBox_.addItem("440 Hz", 3);
    sigTypeBox_.addItem("Pink Noise", 4);
    sigTypeBox_.addItem("White Noise", 5);
    sigTypeBox_.setSelectedId(1, juce::dontSendNotification);
    sigTypeBox_.onChange = [this]() {
        engine_.signalGenerator().setType(
            static_cast<daw::audio::TestSignalType>(std::max(0, sigTypeBox_.getSelectedId() - 1)));
    };
    addAndMakeVisible(sigTypeBox_);

    sigLevelBox_.addItem("-20 dBFS", 1);
    sigLevelBox_.addItem("-18 dBFS", 2);
    sigLevelBox_.addItem("-12 dBFS", 3);
    sigLevelBox_.addItem("-6 dBFS", 4);
    sigLevelBox_.setSelectedId(1, juce::dontSendNotification);
    sigLevelBox_.onChange = [this]() {
        static constexpr float kLvls[] = {-20.0f, -18.0f, -12.0f, -6.0f};
        engine_.signalGenerator().setLevelDb(kLvls[std::clamp(sigLevelBox_.getSelectedId() - 1, 0, 3)]);
    };
    addAndMakeVisible(sigLevelBox_);

    sigMasterToggle_.onClick = [this]() {
        engine_.signalGenerator().setRouteToMaster(sigMasterToggle_.getToggleState());
    };
    addAndMakeVisible(sigMasterToggle_);

    saveProfileBtn_.onClick = [this]() { saveProfileAsync(); };
    loadProfileBtn_.onClick = [this]() { loadProfileAsync(); };
    resetPatchBtn_.onClick = [this]() {
        engine_.patchbay().resetToDefaults();
        refreshFromEngine();
    };
    addAndMakeVisible(saveProfileBtn_);
    addAndMakeVisible(loadProfileBtn_);
    addAndMakeVisible(resetPatchBtn_);

    deviceTelemetryLabel_.setFont(juce::Font(juce::FontOptions(11.5f, juce::Font::bold)));
    deviceTelemetryLabel_.setColour(juce::Label::textColourId, BroadcastPalette::cyan);
    addAndMakeVisible(deviceTelemetryLabel_);

    // ---- Sub-tabs ----
    auto wireTab = [this](juce::TextButton& b, int id) {
        b.onClick = [this, id]() { switchSubTab(id); };
        addAndMakeVisible(b);
    };
    wireTab(tabInputMatrixBtn_, 0);
    wireTab(tabOutputMatrixBtn_, 1);
    wireTab(tabAutoSyncBtn_, 2);
    wireTab(tabInspectorBtn_, 3);

    // ---- Input Matrix Pane ----
    addChildComponent(inputMatrixPane_);
    inputMatrixPane_.addAndMakeVisible(inSrcTypeLbl_);
    inSrcTypeBox_.addItem("Hardware Inputs (1-128)", 1);
    inSrcTypeBox_.addItem("CrossLink AoIP RX (1-64)", 2);
    inSrcTypeBox_.addItem("Broadcast Test Tone", 3);
    inSrcTypeBox_.setSelectedId(1, juce::dontSendNotification);

    auto syncInputGridCfg = [this]() {
        const auto st = (inSrcTypeBox_.getSelectedId() == 2)
                            ? daw::audio::InputSourceType::CrossLinkRx
                            : ((inSrcTypeBox_.getSelectedId() == 3) ? daw::audio::InputSourceType::TestGenerator
                                                                    : daw::audio::InputSourceType::Hardware);
        const int maxSrcBanks = (st == daw::audio::InputSourceType::CrossLinkRx) ? 4 : 8;
        inSrcBankBox_.setEnabled(st != daw::audio::InputSourceType::TestGenerator);
        const int sb = std::clamp(inSrcBankBox_.getSelectedId() - 1, 0, maxSrcBanks - 1);
        const int db = std::clamp(inDstBankBox_.getSelectedId() - 1, 0, 7);
        inputGrid_->setConfig(st, sb, db, inStereoModeToggle_.getToggleState());
    };
    inSrcTypeBox_.onChange = syncInputGridCfg;
    inputMatrixPane_.addAndMakeVisible(inSrcTypeBox_);

    inputMatrixPane_.addAndMakeVisible(inSrcBankLbl_);
    for (int b = 0; b < 8; ++b) {
        inSrcBankBox_.addItem(juce::String(b * 16 + 1) + "-" + juce::String((b + 1) * 16), b + 1);
        inDstBankBox_.addItem("Ch " + juce::String(b * 16 + 1) + "-" + juce::String((b + 1) * 16), b + 1);
    }
    inSrcBankBox_.setSelectedId(1, juce::dontSendNotification);
    inDstBankBox_.setSelectedId(1, juce::dontSendNotification);
    inSrcBankBox_.onChange = syncInputGridCfg;
    inDstBankBox_.onChange = syncInputGridCfg;
    inputMatrixPane_.addAndMakeVisible(inSrcBankBox_);
    inputMatrixPane_.addAndMakeVisible(inDstBankLbl_);
    inputMatrixPane_.addAndMakeVisible(inDstBankBox_);

    inStereoModeToggle_.onClick = syncInputGridCfg;
    inputMatrixPane_.addAndMakeVisible(inStereoModeToggle_);

    inDiagPatchBtn_.setColour(juce::TextButton::buttonColourId, BroadcastPalette::green.darker(0.35f));
    inDiagPatchBtn_.onClick = [this]() {
        const auto st = (inSrcTypeBox_.getSelectedId() == 2)
                            ? daw::audio::InputSourceType::CrossLinkRx
                            : daw::audio::InputSourceType::Hardware;
        const int srcStart = std::max(0, inSrcBankBox_.getSelectedId() - 1) * 16;
        const int dstStart = std::max(0, inDstBankBox_.getSelectedId() - 1) * 16;
        engine_.patchbay().autoPatchDiagonalInputs(dstStart, 16, st, srcStart, inStereoModeToggle_.getToggleState());
        if (dstStart + 16 > engine_.mixer().activeInputCount()) {
            engine_.mixer().setActiveInputCount(std::min(daw::audio::kMaxMixerInputs, dstStart + 16));
        }
        inputGrid_->repaint();
    };
    inputMatrixPane_.addAndMakeVisible(inDiagPatchBtn_);

    inAutoPatchAllBtn_.onClick = [this]() {
        const auto st = (inSrcTypeBox_.getSelectedId() == 2)
                            ? daw::audio::InputSourceType::CrossLinkRx
                            : daw::audio::InputSourceType::Hardware;
        const int cnt = (st == daw::audio::InputSourceType::CrossLinkRx)
                            ? std::min(engine_.mixer().activeInputCount(), daw::audio::kMaxCrossLinkIoChannels)
                            : engine_.mixer().activeInputCount();
        engine_.patchbay().autoPatchDiagonalInputs(0, cnt, st, 0, false);
        inputGrid_->repaint();
    };
    inputMatrixPane_.addAndMakeVisible(inAutoPatchAllBtn_);

    inClearBankBtn_.setColour(juce::TextButton::buttonColourId, BroadcastPalette::red.darker(0.45f));
    inClearBankBtn_.onClick = [this]() {
        const int dstStart = std::max(0, inDstBankBox_.getSelectedId() - 1) * 16;
        engine_.patchbay().clearMixerInputRange(dstStart, 16);
        inputGrid_->repaint();
    };
    inputMatrixPane_.addAndMakeVisible(inClearBankBtn_);

    inputGrid_ = std::make_unique<InputCrosspointGrid>(engine_);
    inputMatrixPane_.addAndMakeVisible(*inputGrid_);

    // ---- Output Matrix Pane ----
    addChildComponent(outputMatrixPane_);
    outputMatrixPane_.addAndMakeVisible(outDestTypeLbl_);
    outDestTypeBox_.addItem("Hardware Outputs (1-128)", 1);
    outDestTypeBox_.addItem("CrossLink AoIP TX (1-64)", 2);
    outDestTypeBox_.setSelectedId(1, juce::dontSendNotification);

    auto syncOutputGridCfg = [this]() {
        const bool isCl = (outDestTypeBox_.getSelectedId() == 2);
        const int maxB = isCl ? 4 : 8;
        const int db = std::clamp(outDestBankBox_.getSelectedId() - 1, 0, maxB - 1);
        const int bg = std::max(0, outBusGroupBox_.getSelectedId() - 1);
        outputGrid_->setConfig(isCl, db, bg);
    };
    outDestTypeBox_.onChange = syncOutputGridCfg;
    outputMatrixPane_.addAndMakeVisible(outDestTypeBox_);

    outputMatrixPane_.addAndMakeVisible(outDestBankLbl_);
    for (int b = 0; b < 8; ++b) {
        outDestBankBox_.addItem("Out " + juce::String(b * 16 + 1) + "-" + juce::String((b + 1) * 16), b + 1);
    }
    outDestBankBox_.setSelectedId(1, juce::dontSendNotification);
    outDestBankBox_.onChange = syncOutputGridCfg;
    outputMatrixPane_.addAndMakeVisible(outDestBankBox_);

    outputMatrixPane_.addAndMakeVisible(outBusGroupLbl_);
    outBusGroupBox_.addItem("Broadcast Buses (PGM / Cue / MM / Sub 1-4)", 1);
    outBusGroupBox_.addItem("Aux 1-4 & Mix-Minus / PGM", 2);
    for (int b = 0; b < 8; ++b) {
        outBusGroupBox_.addItem("Direct Out Ch " + juce::String(b * 16 + 1) + "-" + juce::String((b + 1) * 16), b + 3);
    }
    outBusGroupBox_.setSelectedId(1, juce::dontSendNotification);
    outBusGroupBox_.onChange = syncOutputGridCfg;
    outputMatrixPane_.addAndMakeVisible(outBusGroupBox_);

    outQuickPgmBtn_.setColour(juce::TextButton::buttonColourId, BroadcastPalette::green.darker(0.35f));
    outQuickPgmBtn_.onClick = [this]() {
        const int base = std::max(0, outDestBankBox_.getSelectedId() - 1) * 16;
        if (outDestTypeBox_.getSelectedId() == 2) {
            engine_.patchbay().routeStereoBusToCrossLinkTx(daw::audio::OutputBusSource::MasterPgm, base, base + 1);
        } else {
            engine_.patchbay().routeStereoBusToHardware(daw::audio::OutputBusSource::MasterPgm, base, base + 1);
        }
        outputGrid_->repaint();
    };
    outputMatrixPane_.addAndMakeVisible(outQuickPgmBtn_);

    outDiagDirectBtn_.onClick = [this]() {
        const bool isCl = (outDestTypeBox_.getSelectedId() == 2);
        const int outBase = std::max(0, outDestBankBox_.getSelectedId() - 1) * 16;
        const int bg = outBusGroupBox_.getSelectedId();
        const int chBase = (bg >= 3) ? ((bg - 3) * 16) : outBase;
        for (int i = 0; i < 16; ++i) {
            const int ch = chBase + i;
            if (ch >= daw::audio::kMaxMixerInputs) break;
            daw::audio::OutputRouteEntry e{daw::audio::makeDirectInputSource(ch), 0, true};
            if (isCl) engine_.patchbay().setCrossLinkTxRoute(outBase + i, e);
            else {
                engine_.patchbay().setHardwareOutputEnabled(outBase + i, true);
                engine_.patchbay().setHardwareOutputRoute(outBase + i, e);
            }
        }
        outputGrid_->repaint();
    };
    outputMatrixPane_.addAndMakeVisible(outDiagDirectBtn_);

    outClearBankBtn_.setColour(juce::TextButton::buttonColourId, BroadcastPalette::red.darker(0.45f));
    outClearBankBtn_.onClick = [this]() {
        const int base = std::max(0, outDestBankBox_.getSelectedId() - 1) * 16;
        if (outDestTypeBox_.getSelectedId() == 2) engine_.patchbay().clearCrossLinkTxRange(base, 16);
        else engine_.patchbay().clearHardwareOutputsRange(base, 16);
        outputGrid_->repaint();
    };
    outputMatrixPane_.addAndMakeVisible(outClearBankBtn_);

    outputGrid_ = std::make_unique<OutputCrosspointGrid>(engine_);
    outputMatrixPane_.addAndMakeVisible(*outputGrid_);

    // ---- Auto-Sync & Device Inspector ----
    autoSyncView_ = std::make_unique<AutoSyncView>(engine_);
    addChildComponent(*autoSyncView_);

    inspectorView_ = std::make_unique<DeviceInspectorView>(engine_);
    addChildComponent(*inspectorView_);

    switchSubTab(0);
    refreshFromEngine();
    startTimerHz(15);
}

IoPatchbayComponent::~IoPatchbayComponent() {
    stopTimer();
}

void IoPatchbayComponent::switchSubTab(int tab) {
    activeSubTab_ = tab;
    inputMatrixPane_.setVisible(tab == 0);
    outputMatrixPane_.setVisible(tab == 1);
    autoSyncView_->setVisible(tab == 2);
    inspectorView_->setVisible(tab == 3);

    auto styleTab = [tab](juce::TextButton& b, int id) {
        const bool on = (tab == id);
        b.setColour(juce::TextButton::buttonColourId, on ? BroadcastPalette::cyan : BroadcastPalette::stripHeader);
        b.setColour(juce::TextButton::textColourOffId, on ? BroadcastPalette::bgDark : BroadcastPalette::textPrimary);
    };
    styleTab(tabInputMatrixBtn_, 0);
    styleTab(tabOutputMatrixBtn_, 1);
    styleTab(tabAutoSyncBtn_, 2);
    styleTab(tabInspectorBtn_, 3);

    if (tab == 2) autoSyncView_->refreshFromEngine();
    if (tab == 3) inspectorView_->refreshAll();
    resized();
}

void IoPatchbayComponent::populateDeviceBoxes() {
    const bool aoip = engine_.isAoipOnlyMode();
    aoipOnlyToggle_.setToggleState(aoip, juce::dontSendNotification);

    inDevBox_.clear(juce::dontSendNotification);
    outDevBox_.clear(juce::dontSendNotification);
    inDevBox_.setEnabled(!aoip);
    outDevBox_.setEnabled(!aoip);

    if (!aoip) {
        const auto curIn = engine_.getCurrentInputDeviceName();
        int id = 1;
        for (const auto& name : engine_.getAvailableInputDeviceNames()) {
            inDevBox_.addItem(name, id);
            if (name == curIn) inDevBox_.setSelectedId(id, juce::dontSendNotification);
            ++id;
        }
        const auto curOut = engine_.getCurrentOutputDeviceName();
        id = 1;
        for (const auto& name : engine_.getAvailableOutputDeviceNames()) {
            outDevBox_.addItem(name, id);
            if (name == curOut) outDevBox_.setSelectedId(id, juce::dontSendNotification);
            ++id;
        }
    } else {
        inDevBox_.addItem("CrossLink AoIP Virtual Clock", 1);
        inDevBox_.setSelectedId(1, juce::dontSendNotification);
        outDevBox_.addItem("CrossLink AoIP Virtual Clock", 1);
        outDevBox_.setSelectedId(1, juce::dontSendNotification);
    }

    const auto snap = engine_.telemetry().snapshot();
    srBox_.clear(juce::dontSendNotification);
    int id = 1;
    for (double sr : engine_.getAvailableSampleRates()) {
        srBox_.addItem(juce::String(sr, 0), id);
        if (std::abs(sr - snap.sampleRate) < 1.0) srBox_.setSelectedId(id, juce::dontSendNotification);
        ++id;
    }

    bsBox_.clear(juce::dontSendNotification);
    id = 1;
    for (int bs : engine_.getAvailableBufferSizes()) {
        bsBox_.addItem(juce::String(bs), id);
        if (bs == snap.bufferSize) bsBox_.setSelectedId(id, juce::dontSendNotification);
        ++id;
    }

    const int activeCh = engine_.mixer().activeInputCount();
    if (chCountBox_.getSelectedId() != activeCh) {
        chCountBox_.setSelectedId(activeCh, juce::dontSendNotification);
    }
    autoSyncIoToggle_.setToggleState(engine_.isAutoSyncIoEnabled(), juce::dontSendNotification);
}

void IoPatchbayComponent::updateDeviceSummaryStrip() {
    const auto dev = engine_.getActiveDeviceDetail();
    const auto cl = engine_.crossLink().stats();
    const auto clCfg = engine_.crossLink().config();
    char buf[300];
    std::snprintf(buf, sizeof(buf),
                  "Device: %s  |  HW I/O: %d In / %d Out (In %.1f ms / Out %.1f ms)  |  "
                  "CrossLink AoIP: %s (%d/%d ch, Drift %+.1f ppm)  |  Active Mixer: %d / 128 ch",
                  dev.name.empty() ? "None" : dev.name.c_str(),
                  dev.numInputChannels, dev.numOutputChannels,
                  dev.inputLatencyMs, dev.outputLatencyMs,
                  (cl.rxRunning || cl.txRunning) ? (cl.clockSynced ? "LOCKED" : "LIVE") : "IDLE",
                  clCfg.numRxChannels, clCfg.numTxChannels, cl.driftSyncPpm,
                  engine_.mixer().activeInputCount());
    deviceTelemetryLabel_.setText(buf, juce::dontSendNotification);
}

void IoPatchbayComponent::refreshFromEngine() {
    populateDeviceBoxes();
    updateDeviceSummaryStrip();
    autoSyncView_->refreshFromEngine();
    inspectorView_->refreshAll();
    inputGrid_->repaint();
    outputGrid_->repaint();
}

void IoPatchbayComponent::timerCallback() {
    if (!isShowing()) return;
    updateDeviceSummaryStrip();
    if (activeSubTab_ == 0) inputGrid_->repaint();
    else if (activeSubTab_ == 1) outputGrid_->repaint();
    else if (activeSubTab_ == 2) autoSyncView_->tick();
    else if (activeSubTab_ == 3) inspectorView_->tickMeters();
}

void IoPatchbayComponent::saveProfileAsync() {
    activeChooser_ = std::make_unique<juce::FileChooser>(
        "Save BroadcastDAW I/O Profile",
        juce::File::getSpecialLocation(juce::File::userDocumentsDirectory).getChildFile("broadcast_io_profile.json"),
        "*.json");
    juce::Component::SafePointer<IoPatchbayComponent> safe(this);
    activeChooser_->launchAsync(juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles,
                                [safe](const juce::FileChooser& fc) {
                                    if (!safe) return;
                                    const auto f = fc.getResult();
                                    if (f == juce::File()) return;
                                    safe->engine_.patchbay().saveProfileToFile(f.getFullPathName().toStdString());
                                });
}

void IoPatchbayComponent::loadProfileAsync() {
    activeChooser_ = std::make_unique<juce::FileChooser>(
        "Load BroadcastDAW I/O Profile",
        juce::File::getSpecialLocation(juce::File::userDocumentsDirectory),
        "*.json");
    juce::Component::SafePointer<IoPatchbayComponent> safe(this);
    activeChooser_->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                                [safe](const juce::FileChooser& fc) {
                                    if (!safe) return;
                                    const auto f = fc.getResult();
                                    if (!f.existsAsFile()) return;
                                    safe->engine_.patchbay().loadProfileFromFile(f.getFullPathName().toStdString());
                                    safe->refreshFromEngine();
                                });
}

void IoPatchbayComponent::paint(juce::Graphics& g) {
    g.fillAll(BroadcastPalette::bgDark);
    auto topCard = getLocalBounds().reduced(10).removeFromTop(98).toFloat();
    g.setColour(BroadcastPalette::panelBg);
    g.fillRoundedRectangle(topCard, 6.0f);
    g.setColour(BroadcastPalette::border);
    g.drawRoundedRectangle(topCard, 6.0f, 1.0f);
}

void IoPatchbayComponent::resized() {
    auto area = getLocalBounds().reduced(10);
    auto topCard = area.removeFromTop(98).reduced(10, 6);

    auto r1 = topCard.removeFromTop(24);
    aoipOnlyToggle_.setBounds(r1.removeFromLeft(130));
    r1.removeFromLeft(6);
    inDevLabel_.setBounds(r1.removeFromLeft(24));
    inDevBox_.setBounds(r1.removeFromLeft(190));
    r1.removeFromLeft(8);
    outDevLabel_.setBounds(r1.removeFromLeft(30));
    outDevBox_.setBounds(r1.removeFromLeft(190));
    r1.removeFromLeft(8);
    srLabel_.setBounds(r1.removeFromLeft(26));
    srBox_.setBounds(r1.removeFromLeft(84));
    r1.removeFromLeft(6);
    bsLabel_.setBounds(r1.removeFromLeft(30));
    bsBox_.setBounds(r1.removeFromLeft(68));
    r1.removeFromLeft(8);
    chCountLabel_.setBounds(r1.removeFromLeft(66));
    chCountBox_.setBounds(r1.removeFromLeft(78));
    r1.removeFromLeft(6);
    rescanBtn_.setBounds(r1.removeFromLeft(70));

    topCard.removeFromTop(6);
    auto r2 = topCard.removeFromTop(24);
    autoSyncIoToggle_.setBounds(r2.removeFromLeft(118));
    r2.removeFromLeft(4);
    syncNowBtn_.setBounds(r2.removeFromLeft(132));
    r2.removeFromLeft(12);
    sigGenLabel_.setBounds(r2.removeFromLeft(40));
    sigTypeBox_.setBounds(r2.removeFromLeft(105));
    r2.removeFromLeft(4);
    sigLevelBox_.setBounds(r2.removeFromLeft(88));
    r2.removeFromLeft(4);
    sigMasterToggle_.setBounds(r2.removeFromLeft(74));

    resetPatchBtn_.setBounds(r2.removeFromRight(62));
    r2.removeFromRight(4);
    loadProfileBtn_.setBounds(r2.removeFromRight(72));
    r2.removeFromRight(4);
    saveProfileBtn_.setBounds(r2.removeFromRight(72));

    topCard.removeFromTop(6);
    deviceTelemetryLabel_.setBounds(topCard);

    // Sub-tab bar
    area.removeFromTop(8);
    auto tabBar = area.removeFromTop(28);
    tabInputMatrixBtn_.setBounds(tabBar.removeFromLeft(225));
    tabBar.removeFromLeft(5);
    tabOutputMatrixBtn_.setBounds(tabBar.removeFromLeft(190));
    tabBar.removeFromLeft(5);
    tabAutoSyncBtn_.setBounds(tabBar.removeFromLeft(190));
    tabBar.removeFromLeft(5);
    tabInspectorBtn_.setBounds(tabBar.removeFromLeft(195));

    area.removeFromTop(8);

    // Sub-tab contents
    inputMatrixPane_.setBounds(area);
    {
        auto c = inputMatrixPane_.getLocalBounds();
        auto bar = c.removeFromTop(26);
        inSrcTypeLbl_.setBounds(bar.removeFromLeft(52));
        inSrcTypeBox_.setBounds(bar.removeFromLeft(175));
        bar.removeFromLeft(8);
        inSrcBankLbl_.setBounds(bar.removeFromLeft(64));
        inSrcBankBox_.setBounds(bar.removeFromLeft(76));
        bar.removeFromLeft(8);
        inDstBankLbl_.setBounds(bar.removeFromLeft(76));
        inDstBankBox_.setBounds(bar.removeFromLeft(94));
        bar.removeFromLeft(8);
        inStereoModeToggle_.setBounds(bar.removeFromLeft(166));

        inClearBankBtn_.setBounds(bar.removeFromRight(84));
        bar.removeFromRight(4);
        inAutoPatchAllBtn_.setBounds(bar.removeFromRight(136));
        bar.removeFromRight(4);
        inDiagPatchBtn_.setBounds(bar.removeFromRight(126));

        c.removeFromTop(6);
        inputGrid_->setBounds(c);
    }

    outputMatrixPane_.setBounds(area);
    {
        auto c = outputMatrixPane_.getLocalBounds();
        auto bar = c.removeFromTop(26);
        outDestTypeLbl_.setBounds(bar.removeFromLeft(52));
        outDestTypeBox_.setBounds(bar.removeFromLeft(175));
        bar.removeFromLeft(8);
        outDestBankLbl_.setBounds(bar.removeFromLeft(64));
        outDestBankBox_.setBounds(bar.removeFromLeft(90));
        bar.removeFromLeft(8);
        outBusGroupLbl_.setBounds(bar.removeFromLeft(80));
        outBusGroupBox_.setBounds(bar.removeFromLeft(240));

        outClearBankBtn_.setBounds(bar.removeFromRight(102));
        bar.removeFromRight(4);
        outDiagDirectBtn_.setBounds(bar.removeFromRight(110));
        bar.removeFromRight(4);
        outQuickPgmBtn_.setBounds(bar.removeFromRight(146));

        c.removeFromTop(6);
        outputGrid_->setBounds(c);
    }

    autoSyncView_->setBounds(area);
    inspectorView_->setBounds(area);
}

}  // namespace daw::ui
