#pragma once

#include <functional>
#include <map>
#include <memory>
#include <string>

#include <juce_gui_basics/juce_gui_basics.h>

#include "plugins/InsertRack.h"

namespace daw::plugins {

// Manages native floating plugin GUI windows (VST3 / AU) with pin-on-top support,
// GenericAudioProcessorEditor fallback, and guaranteed safe teardown when slots are removed.
class PluginWindowManager {
public:
    PluginWindowManager();
    ~PluginWindowManager();

    PluginWindowManager(const PluginWindowManager&) = delete;
    PluginWindowManager& operator=(const PluginWindowManager&) = delete;

    // Opens or brings to front the native editor window for `slot`.
    void openOrFocusWindow(const std::string& windowKey,
                           const std::string& title,
                           const std::shared_ptr<PluginSlot>& slot,
                           bool alwaysOnTop = true);

    void closeWindow(const std::string& windowKey);
    void closeAllWindows();
    bool isWindowOpen(const std::string& windowKey) const;

private:
    class PluginEditorWindow;
    std::map<std::string, std::unique_ptr<PluginEditorWindow>> windows_;
};

}  // namespace daw::plugins
