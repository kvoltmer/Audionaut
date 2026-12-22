//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#pragma once

#include <JuceHeader.h>

#include "Engine/AudiumEngine.h"
#include "Engine/Link/LinkAudioDevice.h"
#include "Engine/Playback/AudioBusInterface.h"
#include "Engine/Playback/RenderThreadPool.h"
#include "Interface/LookAndFeel/AudiumLookAndFeel.h"
#include "Util/Preferences.h"

/**
 * The Settings dialog's Processing tab: how many threads render the live
 * mix. Tracks render in parallel on real-time threads inside the audio
 * callback; the setting is the thread count including the audio thread
 * itself, so 1 is the serial path. "Default" leaves a core for the interface
 * and disk reads. Stored immediately, like the other tabs, and applied to
 * the running device at once; the static reader hands the stored value to
 * the engine at startup.
 *
 * Below it, read-only, the latency compensation of the mix as it runs: how
 * many samples the effect chains hold the output back, followed while the
 * tab is showing.
 */
class ProcessingSettingsComponent : public juce::Component,
                                    private juce::Timer
{
public:
    ProcessingSettingsComponent (std::shared_ptr<audium::AudiumEngine> engine_, audium::Preferences& preferences_) :
        engine (std::move (engine_)),
        preferences (preferences_)
    {
        // the label keeps the look and feel's label font, the size the other tabs' controls use
        threadsLabel = std::make_unique<juce::Label> (juce::String{}, TRANS ("Processing threads"));
        addAndMakeVisible (threadsLabel.get());

        threadsBox = std::make_unique<juce::ComboBox>();
        threadsBox->setTitle (TRANS ("Processing threads"));
        threadsBox->addItem (TRANS ("Default") + " (" + juce::String (audium::RenderThreadPool::defaultNumWorkers() + 1) + ")", defaultItemId);
        for (auto threads = 1; threads <= maxThreads(); ++threads)
            threadsBox->addItem (juce::String (threads), threadsItemId (threads));
        threadsBox->onChange = [this] { applyAndStore(); };
        addAndMakeVisible (threadsBox.get());

        threadsHint = std::make_unique<juce::Label> (juce::String{},
                                                     TRANS ("Tracks render in parallel on real-time threads inside the audio callback.\n"
                                                            "Default leaves a core for the interface and disk reads; 1 renders everything on the audio thread.\n"
                                                            "View > Processing Load shows what each thread carries."));
        threadsHint->setFont (juce::FontOptions (AudiumLookAndFeel::defaultFontSize));
        threadsHint->setAlpha (0.6f);
        threadsHint->setMinimumHorizontalScale (1.0f);
        addAndMakeVisible (threadsHint.get());

        latencyLabel = std::make_unique<juce::Label> (juce::String{}, TRANS ("Latency compensation"));
        addAndMakeVisible (latencyLabel.get());

        latencyValue = std::make_unique<juce::Label>();
        latencyValue->setTitle (TRANS ("Latency compensation"));
        addAndMakeVisible (latencyValue.get());

        latencyHint = std::make_unique<juce::Label> (juce::String{},
                                                     TRANS ("How much later the mix leaves the engine because of effects that need time to work.\n"
                                                            "Every track waits for the slowest chain, so they all stay aligned."));
        latencyHint->setFont (juce::FontOptions (AudiumLookAndFeel::defaultFontSize));
        latencyHint->setAlpha (0.6f);
        latencyHint->setMinimumHorizontalScale (1.0f);
        addAndMakeVisible (latencyHint.get());

        updateLatency();

        setSize (500, 200);
    }

    /**
     * The stored worker count for AudioBusInterface::setNumRenderThreads:
     * -1 (default) unless a thread count was chosen, then that count minus the
     * audio thread.
     */
    static int readNumRenderThreads (audium::Preferences& preferences)
    {
        const auto stored = preferences.getValue (audium::PreferenceKeys::processingThreads, "auto");
        if (stored == "auto")
            return -1;

        const auto threads = juce::String (stored).getIntValue();
        return juce::jlimit (0, maxThreads() - 1, threads - 1);
    }

    void refreshFromPreferences()
    {
        const auto workers = readNumRenderThreads (preferences);
        threadsBox->setSelectedId (workers < 0 ? defaultItemId : threadsItemId (workers + 1), juce::dontSendNotification);

        // the dialog is about to open: no callback tells a tab page that its
        // window came up, so the timer starts here and waits for it
        followLatency();
    }

    void visibilityChanged() override
    {
        if (isVisible())
            followLatency();
    }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (findColour (juce::ResizableWindow::backgroundColourId));
    }

    void resized() override
    {
        auto r = getLocalBounds().reduced (10, 10);
        const auto h = 23;
        const auto labelWidth = 150;
        auto row = r.removeFromTop (h);
        threadsLabel->setBounds (row.removeFromLeft (labelWidth));
        threadsBox->setBounds (row.removeFromLeft (120));
        r.removeFromTop (6);
        threadsHint->setBounds (r.removeFromTop (3 * h));

        r.removeFromTop (10);
        row = r.removeFromTop (h);
        latencyLabel->setBounds (row.removeFromLeft (labelWidth));
        latencyValue->setBounds (row);
        r.removeFromTop (6);
        latencyHint->setBounds (r.removeFromTop (2 * h));
    }

private:
    static constexpr int latencyRefreshHz = 5;
    static constexpr int defaultItemId = 1;
    static int threadsItemId (int threads) { return threads + 1; }
    /// The most threads offered: one per physical core, at most the pool's limit (a persisted higher value is clamped on read).
    static int maxThreads() { return juce::jlimit (1, audium::RenderThreadPool::maxWorkers + 1, juce::SystemStats::getNumPhysicalCpus()); }

    void applyAndStore()
    {
        const auto selected = threadsBox->getSelectedId();
        const auto workers = selected == defaultItemId ? -1 : selected - 2;
        preferences.setValue (audium::PreferenceKeys::processingThreads,
                              workers < 0 ? std::string ("auto") : std::to_string (workers + 1));
        preferences.synchronize();

        engine->getAudioBusInterface()->setNumRenderThreads (workers);
        if (auto device = engine->getLinkAudioDevice())
            device->restartRenderThreads();
    }

    void timerCallback() override
    {
        // runs from the dialog's opening or the tab's selection until the page
        // was on screen and is not any more (another tab, the dialog closed)
        if (isShowing())
        {
            wasShowing = true;
            updateLatency();
        }
        else if (wasShowing)
        {
            stopTimer();
        }
    }

    void followLatency()
    {
        wasShowing = false;
        updateLatency();
        startTimerHz (latencyRefreshHz);
    }

    /// The running mix's compensation in samples, and in milliseconds while a device says at which rate.
    void updateLatency()
    {
        const auto samples = engine->getAudioBusInterface()->getOutputLatencySamples();
        auto text = samples == 1 ? TRANS ("1 sample") : TRANS ("NUM samples").replace ("NUM", juce::String (samples));

        auto* device = engine->getAudioDeviceManager()->getCurrentAudioDevice();
        const auto sampleRate = device != nullptr ? device->getCurrentSampleRate() : 0.0;
        if (samples > 0 && sampleRate > 0.0)
            text << " (" << juce::String (1000.0 * samples / sampleRate, 1) << " ms)";

        latencyValue->setText (text, juce::dontSendNotification);
    }

    std::shared_ptr<audium::AudiumEngine> engine;
    audium::Preferences& preferences;

    std::unique_ptr<juce::Label> threadsLabel;
    std::unique_ptr<juce::ComboBox> threadsBox;
    std::unique_ptr<juce::Label> threadsHint;
    std::unique_ptr<juce::Label> latencyLabel;
    std::unique_ptr<juce::Label> latencyValue;
    std::unique_ptr<juce::Label> latencyHint;
    bool wasShowing = false;   ///< the page was on screen since the timer started

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ProcessingSettingsComponent)
};
