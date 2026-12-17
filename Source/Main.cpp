#include "UI/MainComponent.h"
#include <juce_gui_basics/juce_gui_basics.h>

namespace brassboard {

class BrassBoardApplication : public juce::JUCEApplication
{
public:
    const juce::String getApplicationName() override       { return "BrassBoard"; }
    const juce::String getApplicationVersion() override    { return "0.1.0"; }
    bool moreThanOneInstanceAllowed() override             { return false; }

    void initialise(const juce::String&) override
    {
        mainWindow = std::make_unique<MainWindow>("BrassBoard - Live Trumpet FX Pedalboard");
    }

    void shutdown() override
    {
        mainWindow.reset();
    }

    void systemRequestedQuit() override
    {
        quit();
    }

private:
    class MainWindow : public juce::DocumentWindow
    {
    public:
        explicit MainWindow(const juce::String& name)
            : DocumentWindow(name, theme::bgDeep, DocumentWindow::allButtons)
        {
            setUsingNativeTitleBar(true);
            setContentOwned(new MainComponent(), true);
            setResizable(true, true);
            setResizeLimits(1040, 660, 4096, 2560);
            centreWithSize(getWidth(), getHeight());
            setVisible(true);
        }

        void closeButtonPressed() override
        {
            JUCEApplication::getInstance()->systemRequestedQuit();
        }
    };

    std::unique_ptr<MainWindow> mainWindow;
};

} // namespace brassboard

START_JUCE_APPLICATION(brassboard::BrassBoardApplication)
