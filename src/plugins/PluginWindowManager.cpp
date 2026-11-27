#include "plugins/PluginWindowManager.h"

namespace daw::plugins {

class PluginWindowManager::PluginEditorWindow final : public juce::DocumentWindow {
public:
    PluginEditorWindow(const juce::String& title,
                       std::shared_ptr<PluginSlot> slot,
                       bool alwaysOnTop,
                       std::function<void()> onClose)
        : juce::DocumentWindow(title,
                               juce::Colour(0xff141820),
                               juce::DocumentWindow::minimiseButton | juce::DocumentWindow::closeButton),
          slot_(std::move(slot)),
          onClose_(std::move(onClose)) {
        setUsingNativeTitleBar(true);
        setAlwaysOnTop(alwaysOnTop);

        if (slot_ && slot_->instance()) {
            auto* inst = slot_->instance();
            juce::AudioProcessorEditor* ed = inst->hasEditor() ? inst->createEditorAndMakeActive() : nullptr;
            if (!ed) {
                ed = new juce::GenericAudioProcessorEditor(*inst);
            }
            setContentOwned(ed, true);
            setResizable(ed->isResizable(), false);
        } else {
            setSize(420, 260);
        }

        centreWithSize(getWidth(), getHeight());
        setVisible(true);
    }

    ~PluginEditorWindow() override {
        clearContentComponent();
    }

    void closeButtonPressed() override {
        if (onClose_) onClose_();
    }

private:
    std::shared_ptr<PluginSlot> slot_;
    std::function<void()> onClose_;
};

PluginWindowManager::PluginWindowManager() = default;

PluginWindowManager::~PluginWindowManager() {
    closeAllWindows();
}

void PluginWindowManager::openOrFocusWindow(const std::string& windowKey,
                                            const std::string& title,
                                            const std::shared_ptr<PluginSlot>& slot,
                                            bool alwaysOnTop) {
    if (!slot || !slot->instance()) return;

    if (auto it = windows_.find(windowKey); it != windows_.end() && it->second) {
        it->second->setName(title);
        it->second->setAlwaysOnTop(alwaysOnTop);
        it->second->toFront(true);
        return;
    }

    auto win = std::make_unique<PluginEditorWindow>(
        title,
        slot,
        alwaysOnTop,
        [this, windowKey]() {
            // Defer removal slightly so closeButtonPressed returns cleanly
            juce::MessageManager::callAsync([this, windowKey]() { closeWindow(windowKey); });
        });
    windows_[windowKey] = std::move(win);
}

void PluginWindowManager::closeWindow(const std::string& windowKey) {
    windows_.erase(windowKey);
}

void PluginWindowManager::closeAllWindows() {
    windows_.clear();
}

bool PluginWindowManager::isWindowOpen(const std::string& windowKey) const {
    return windows_.find(windowKey) != windows_.end();
}

}  // namespace daw::plugins
