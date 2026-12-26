//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#pragma once

#include <atomic>
#include <thread>
#include <vector>

#include <JuceHeader.h>

/// What the test plugin is and does; outside the class so a constructor can default to it.
struct TestPluginOptions
{
    juce::String name = "Test Gain";
    juce::String manufacturer = "Audionaut Tests";
    juce::String format = "TestA";
    int uid = 0x1234;
    bool stereoOnly = false;   ///< refuses every layout but stereo
    int maxChannels = 8;       ///< refuses more channels than this
    bool fixedSidechain = false;   ///< a second stereo input bus the plugin will not switch off
    double tail = 0.0;
    int midiControllers = 0;   ///< stand-ins for MIDI controllers ("MIDI CC 0|n"), declared between the gain and the mute as a VST3 built with JUCE declares them
};

/// A hosted parameter of the test plugin: a range, a default, the plugin's own text.
class TestParameter final : public juce::AudioPluginInstance::HostedParameter
{
public:
    TestParameter (juce::String id_, juce::String name_, float min_, float max_, float default_, bool boolean_ = false) :
        id (std::move (id_)), name (std::move (name_)), min (min_), max (max_), def (default_), boolean (boolean_),
        normalised ((default_ - min_) / (max_ - min_))
    {
    }

    /// The value in its own units, as the plugin reads it.
    float get() const noexcept { return min + normalised.load() * (max - min); }

    juce::String getParameterID() const override { return id; }
    float getValue() const override { return normalised.load(); }
    void setValue (float newValue) override { normalised.store (boolean ? (newValue >= 0.5f ? 1.0f : 0.0f) : juce::jlimit (0.0f, 1.0f, newValue)); }
    float getDefaultValue() const override { return (def - min) / (max - min); }
    juce::String getName (int maximumStringLength) const override { return name.substring (0, maximumStringLength); }
    juce::String getLabel() const override { return boolean ? juce::String() : "x"; }
    bool isBoolean() const override { return boolean; }
    bool isAutomatable() const override { return automatable; }
    bool automatable = true;
    juce::String getText (float value, int) const override { return juce::String (min + value * (max - min), 3); }
    float getValueForText (const juce::String& text) const override { return (text.getFloatValue() - min) / (max - min); }

private:
    juce::String id, name;
    float min, max, def;
    bool boolean;
    std::atomic<float> normalised;
};

/**
 * A plugin for the hosting tests, in-process: a gain with a mute, a state
 * chunk of its own, a latency it can be told to report, and a channel
 * layout rule. What a real plugin would do through its format, this does
 * from a constructor, so the hosted effect and the host are tested without
 * a plugin installed.
 */
class TestPluginInstance final : public juce::AudioPluginInstance
{
public:
    using Options = TestPluginOptions;

    explicit TestPluginInstance (Options options_ = {}) :
        AudioPluginInstance (busesFor (options_)),
        options (std::move (options_))
    {
        auto gainParameter = std::make_unique<TestParameter> ("gain", "Gain", 0.0f, 2.0f, 1.0f);
        auto muteParameter = std::make_unique<TestParameter> ("mute", "Mute", 0.0f, 1.0f, 0.0f, true);
        gain = gainParameter.get();
        mute = muteParameter.get();
        addHostedParameter (std::move (gainParameter));
        for (auto controller = 0; controller < options.midiControllers; ++controller)
        {
            auto proxy = std::make_unique<TestParameter> (juce::String (1000 + controller), "MIDI CC 0|" + juce::String (controller), 0.0f, 1.0f, 0.0f);
            proxy->automatable = false;
            addHostedParameter (std::move (proxy));
        }
        addHostedParameter (std::move (muteParameter));
        ++instances();
    }

    ~TestPluginInstance() override { --instances(); }

    static BusesProperties busesFor (const Options& options)
    {
        auto buses = BusesProperties().withInput ("Input", juce::AudioChannelSet::stereo())
                                      .withOutput ("Output", juce::AudioChannelSet::stereo());
        return options.fixedSidechain ? buses.withInput ("Sidechain", juce::AudioChannelSet::stereo()) : buses;
    }

    /// How many are alive: a test that must not load a plugin checks this stays put.
    static std::atomic<int>& instances() { static std::atomic<int> count { 0 }; return count; }   // a test format may create on a thread of its own

    /// The description the format would give for these options.
    static juce::PluginDescription describe (const Options& options)
    {
        juce::PluginDescription description;
        description.name = options.name;
        description.descriptiveName = options.name;
        description.manufacturerName = options.manufacturer;
        description.pluginFormatName = options.format;
        description.fileOrIdentifier = "/test/" + options.name.replaceCharacter (' ', '_') + "." + options.format.toLowerCase();
        description.version = "1.0";
        description.uniqueId = options.uid;
        description.numInputChannels = 2;
        description.numOutputChannels = 2;
        return description;
    }

    void fillInPluginDescription (juce::PluginDescription& description) const override { description = describe (options); }

    //==============================================================================
    const juce::String getName() const override { return options.name; }
    void prepareToPlay (double, int) override { ++prepareCount; preparedOffline = isNonRealtime(); }
    void releaseResources() override { ++releaseCount; }
    double getTailLengthSeconds() const override { return options.tail; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    juce::AudioProcessorEditor* createEditor() override { return nullptr; }
    bool hasEditor() const override { return false; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}

    bool isBusesLayoutSupported (const BusesLayout& layouts) const override
    {
        const auto in = layouts.getMainInputChannelSet();
        const auto out = layouts.getMainOutputChannelSet();
        if (in != out || in.isDisabled())
            return false;
        if (options.fixedSidechain && layouts.getChannelSet (true, 1) != juce::AudioChannelSet::stereo())
            return false;
        if (options.stereoOnly)
            return in == juce::AudioChannelSet::stereo();
        return in.size() >= 1 && in.size() <= options.maxChannels;
    }

    void processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&) override
    {
        // the sidechain's channels come after the main bus's
        const auto mainChannels = getChannelCountOfBus (true, 0);
        sidechainPeak = 0.0f;
        for (auto channel = mainChannels; channel < buffer.getNumChannels(); ++channel)
            sidechainPeak = juce::jmax (sidechainPeak, buffer.getMagnitude (channel, 0, buffer.getNumSamples()));
        for (auto channel = 0; channel < juce::jmin (mainChannels, buffer.getNumChannels()); ++channel)
            buffer.applyGain (channel, 0, buffer.getNumSamples(), mute->get() >= 0.5f ? 0.0f : gain->get());
        ++processCount;
        lastNumChannels = buffer.getNumChannels();
        (isNonRealtime() ? offlineBlocks : liveBlocks) += 1;

        // what the host says about the transport, asked where a plugin asks: inside the block
        if (auto* playHead = getPlayHead())
            if (const auto position = playHead->getPosition())
                positions.push_back (*position);
    }

    /// "gain|mute|generation": deterministic for a given state.
    void getStateInformation (juce::MemoryBlock& destination) override
    {
        const auto text = juce::String (gain->get(), 6) + "|" + (mute->get() >= 0.5f ? "1" : "0") + "|" + juce::String (generation);
        destination.append (text.toRawUTF8(), text.getNumBytesAsUTF8());
    }

    void setStateInformation (const void* data, int sizeInBytes) override
    {
        ++setStateCount;
        const auto text = juce::String::fromUTF8 (static_cast<const char*> (data), sizeInBytes);
        auto parts = juce::StringArray::fromTokens (text, "|", "");
        if (parts.size() < 3)
            return;
        gain->setValueNotifyingHost (parts[0].getFloatValue() / 2.0f);
        mute->setValueNotifyingHost (parts[1] == "1" ? 1.0f : 0.0f);
        generation = parts[2].getIntValue();
    }

    /// A plugin that moves its latency of its own accord: fires audioProcessorChanged (latencyChanged).
    void setReportedLatency (int samples) { setLatencySamples (samples); }

    /// Something in the state that is not a parameter changed (a preset name, say).
    void bumpGeneration() { ++generation; updateHostDisplay (ChangeDetails().withNonParameterStateChanged (true)); }

    Options options;
    TestParameter* gain = nullptr;
    TestParameter* mute = nullptr;
    int generation = 0;
    int prepareCount = 0, releaseCount = 0, processCount = 0, setStateCount = 0;
    int lastNumChannels = 0;
    float sidechainPeak = 0.0f;   ///< the loudest sample of the last block's sidechain channels
    bool preparedOffline = false;            ///< the non-realtime flag as the last prepareToPlay found it
    int offlineBlocks = 0, liveBlocks = 0;   ///< blocks processed with the flag set, and without
    std::vector<juce::AudioPlayHead::PositionInfo> positions;   ///< one per block the host gave a position for
};

/**
 * A plugin format the tests give a PluginHost: it "finds" the plugins it
 * was told about and creates TestPluginInstances for them, in-process.
 */
class TestPluginFormat final : public juce::AudioPluginFormat
{
public:
    explicit TestPluginFormat (juce::String name_, std::vector<TestPluginInstance::Options> plugins_ = {}) :
        name (std::move (name_)), plugins (std::move (plugins_))
    {
        for (auto& plugin : plugins)
            plugin.format = name;
    }

    ~TestPluginFormat() override
    {
        for (auto& thread : answering)
            thread.join();
    }

    juce::String getName() const override { return name; }

    void findAllTypesForFile (juce::OwnedArray<juce::PluginDescription>& results, const juce::String& fileOrIdentifier) override
    {
        for (const auto& plugin : plugins)
            if (TestPluginInstance::describe (plugin).fileOrIdentifier == fileOrIdentifier)
            {
                auto* scanned = results.add (new juce::PluginDescription (TestPluginInstance::describe (plugin)));
                scanned->lastInfoUpdateTime = juce::Time::getCurrentTime();   // as every format's scan says
            }
    }

    bool fileMightContainThisPluginType (const juce::String& fileOrIdentifier) override { return fileOrIdentifier.startsWith ("/test/"); }
    juce::String getNameOfPluginFromIdentifier (const juce::String& fileOrIdentifier) override { return fileOrIdentifier; }
    bool pluginNeedsRescanning (const juce::PluginDescription& description) override { return description.lastInfoUpdateTime == juce::Time(); }   // listed without a scan
    bool doesPluginStillExist (const juce::PluginDescription&) override { return true; }
    bool canScanForPlugins() const override { return true; }
    bool isTrivialToScan() const override { return true; }

    juce::StringArray searchPathsForPlugins (const juce::FileSearchPath&, bool, bool) override
    {
        juce::StringArray files;
        for (const auto& plugin : plugins)
            files.add (TestPluginInstance::describe (plugin).fileOrIdentifier);
        return files;
    }

    juce::FileSearchPath getDefaultLocationsToSearch() override { return defaultLocations; }
    juce::FileSearchPath defaultLocations;   ///< none unless a test gives it some: a format that looks in folders
    bool requiresUnblockedMessageThreadDuringCreation (const juce::PluginDescription&) const override { return asyncOnly; }

    bool asyncOnly = false;   ///< behaves like AUv3: refuses synchronous creation
    bool withhold = false;    ///< a creation asked for never answers: the plugin stays on its way
    bool answerOffThread = false;   ///< the creation is answered from a thread of its own, as the system answers for an Audio Unit in a process of its own
    std::function<void()> onCreate;   ///< called when a plugin is about to be created (message thread for an asynchronous one)
    juce::String refuseWith;          ///< not empty: no plugin is created, this is the reason given

private:
    void createPluginInstance (const juce::PluginDescription& description, double, int, PluginCreationCallback callback) override
    {
        if (withhold)
            return;
        if (onCreate)
            onCreate();
        if (answerOffThread)
        {
            answering.emplace_back ([this, description, respond = std::move (callback)] { answer (description, respond); });
            return;
        }
        answer (description, callback);
    }

    void answer (const juce::PluginDescription& description, const PluginCreationCallback& callback) const
    {
        if (refuseWith.isNotEmpty())
        {
            callback (nullptr, refuseWith);
            return;
        }

        for (const auto& plugin : plugins)
        {
            if (TestPluginInstance::describe (plugin).uniqueId == description.uniqueId)
            {
                callback (std::make_unique<TestPluginInstance> (plugin), {});
                return;
            }
        }
        callback (nullptr, "no such test plugin");
    }

    std::vector<std::thread> answering;   // joined when the format goes

    juce::String name;
    std::vector<TestPluginInstance::Options> plugins;
};
