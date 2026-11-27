#include <memory>

#include <juce_gui_basics/juce_gui_basics.h>

#include "ui/MainComponent.h"

namespace {

class MainWindow final : public juce::DocumentWindow {
public:
    explicit MainWindow(const juce::String& name)
        : juce::DocumentWindow(name,
                               juce::Colour(0xff101318),
                               juce::DocumentWindow::allButtons) {
        setUsingNativeTitleBar(true);
        setContentOwned(new daw::ui::MainComponent(), true);
        setResizable(true, true);
        setResizeLimits(1024, 680, 4096, 2160);
        centreWithSize(getWidth(), getHeight());
        setVisible(true);
    }

    void closeButtonPressed() override {
        juce::JUCEApplication::getInstance()->systemRequestedQuit();
    }
};

class BroadcastDawApplication final : public juce::JUCEApplication {
public:
    const juce::String getApplicationName() override { return "BroadcastDAW"; }
    const juce::String getApplicationVersion() override { return JUCE_APPLICATION_VERSION_STRING; }
    bool moreThanOneInstanceAllowed() override { return false; }

    void initialise(const juce::String&) override {
        mainWindow_ = std::make_unique<MainWindow>("BroadcastDAW — Real-Time Broadcast Console & CrossLink AoIP");
    }

    void shutdown() override {
        mainWindow_.reset();
    }

    void systemRequestedQuit() override {
        quit();
    }

private:
    std::unique_ptr<MainWindow> mainWindow_;
};

}  // namespace

START_JUCE_APPLICATION(BroadcastDawApplication)
