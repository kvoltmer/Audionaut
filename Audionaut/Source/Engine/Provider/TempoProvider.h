//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#pragma once
#include <JuceHeader.h>

#include "Engine/Link/LinkEngine.hpp"
#include "Engine/ActionMessages.h"

namespace audium {

/**
 * @class TempoProvider
 * @brief Provides and manages the current tempo for the application.
 *
 * The `TempoProvider` class handles tempo-related operations, including conversions
 * between time units (seconds, beats, clocks, etc.) and broadcasting tempo changes.
 */
class TempoProvider : public juce::ActionBroadcaster
{
public:
    /**
     * @brief Constructs a `TempoProvider` with the specified `LinkEngine`.
     * @param linkEngine_ A shared pointer to the `LinkEngine`.
     */
    TempoProvider(std::shared_ptr<audium::LinkEngine> linkEngine_) :
        linkEngine(linkEngine_)
    {
        if (linkEngine != nullptr) {
            linkEngine->getLink()->setTempoCallback([this](const double p) { onTempoChange(p); });
            linkEngine->getLink()->enable(false);
            linkEngine->setTempo(tempoBPM);
        }
    }
    
    /**
     * @brief Sets the tempo in beats per minute (BPM).
     * @param newTempo The new tempo value.
     */
    void setTempo(double newTempo)
    {
        tempoBPM = std::max(30.0, newTempo);
        if (linkEngine != nullptr)
        {
            linkEngine->setTempo(tempoBPM);
        }
        
        sendActionMessage (tempoChanged);
    }
    
    /**
     * @brief Retrieves the current tempo in beats per minute (BPM).
     * @return The current tempo.
     */
    double getTempo() const
    {
        return tempoBPM;
    }
    
    /**
     * @brief Whether Ableton Link is on, and the tempo with it the Link session's.
     */
    bool isLinkEnabled() const
    {
        return linkEngine != nullptr && linkEngine->isEnabled();
    }

    /**
     * @brief Handles changes to the tempo.
     * @param newTempo The new tempo value.
     */
    void onTempoChange(double newTempo)
    {
        tempoBPM = newTempo;
        sendActionMessage (tempoChanged);
    }
    
    /**
     * @brief Converts seconds to clocks based on the tempo.
     * @param seconds The time in seconds.
     * @return The equivalent time in clocks.
     */
    static double secondsToClocks(double tempo, double seconds)
    {
        return tempo * 0.4 * seconds;
    }
    
    /**
     * @brief Converts clocks to seconds based on the tempo.
     * @param clocks The time in clocks.
     * @return The equivalent time in seconds.
     */
    static double clocksToSeconds(double tempo, double clocks)
    {
        jassert(tempo > 0.0);
        return clocks / (tempo * 0.4);
    }
    
    /**
     * @brief Converts seconds to clocks based on the tempo.
     * @param seconds The time in seconds.
     * @return The equivalent time in clocks.
     */
    double secondsToClocks(double seconds) const
    {
        return secondsToClocks(getTempo(), seconds);
    }
    
    /**
     * @brief Converts clocks to seconds based on the tempo.
     * @param clocks The time in clocks.
     * @return The equivalent time in seconds.
     */
    double clocksToSeconds(double clocks) const
    {
        return clocksToSeconds(getTempo(), clocks);
    }
    
    /**
     * @brief Converts a range of seconds to clocks.
     * @param rangeInSeconds The range in seconds.
     * @return The equivalent range in clocks.
     */
    juce::Range<double> secondsToClocks(juce::Range<double> rangeInSeconds) const
    {
        const auto start = secondsToClocks(rangeInSeconds.getStart());
        const auto end = secondsToClocks(rangeInSeconds.getEnd());
        return juce::Range<double>(start, end);
    }
    
    /**
     * @brief Converts a range of clocks to seconds.
     * @param rangeInClocks The range in clocks.
     * @return The equivalent range in seconds.
     */
    juce::Range<double> clocksToSeconds(juce::Range<double> rangeInClocks) const
    {
        const auto start = clocksToSeconds(rangeInClocks.getStart());
        const auto end = clocksToSeconds(rangeInClocks.getEnd());
        return juce::Range<double>(start, end);
    }
    
    /**
     * @brief Converts beats to clocks.
     * @param beats The time in beats.
     * @return The equivalent time in clocks.
     */
    static double beatsToClocks(double beats)
    {
        // 4th * 24 = 96th
        return beats * 24.0;
    }
    
    /**
     * @brief Converts clocks to beats.
     * @param clocks The time in clocks.
     * @return The equivalent time in beats.
     */
    static double clocksToBeats(double clocks)
    {
        // 96th / 24 = 4th
        return clocks / 24.0;
    }
    
    /**
     * @brief Converts clicks to clocks.
     * @param clicks The time in clicks.
     * @return The equivalent time in clocks.
     */
    static double clicksToClocks(double clicks)
    {
        return clicks * 6.0;
    }
    
    /**
     * @brief Converts clocks to clicks.
     * @param clocks The time in clocks.
     * @return The equivalent time in clicks.
     */
    static double clocksToClicks(double clocks)
    {
        return clocks / 6.0;
    }
    
    /**
     * @brief Converts bars to clocks.
     * @param bars The time in bars.
     * @return The equivalent time in clocks.
     */
    static double barsToClocks(double bars)
    {
        return bars * 96.0;
    }
    
    /**
     * @brief Converts clocks to bars.
     * @param clocks The time in clocks.
     * @return The equivalent time in bars.
     */
    static double clocksToBars(double clocks)
    {
        return clocks / 96.0;
    }
    
    /**
     * @brief Converts seconds to beats based on the tempo.
     * @param tempo The tempo in BPM.
     * @param seconds The time in seconds.
     * @return The equivalent time in beats.
     */
    static double secondsToBeats(double tempo, double seconds)
    {
        return clocksToBeats(secondsToClocks(tempo, seconds));
    }
    
    /**
     * @brief Converts beats to seconds based on the tempo.
     * @param tempo The tempo in BPM.
     * @param beats The time in beats.
     * @return The equivalent time in seconds.
     */
    static double beatsToSeconds(double tempo, double beats)
    {
        jassert(tempo > 0.0);
        return clocksToSeconds(tempo, beatsToClocks(beats));
    }
    
    /**
     * @brief Converts seconds to beats using the current tempo.
     * @param seconds The time in seconds.
     * @return The equivalent time in beats.
     */
    double secondsToBeats(double seconds)
    {
        return secondsToBeats(getTempo(), seconds);
    }
 
    /**
     * @brief Converts beats to seconds using the current tempo.
     * @param beats The time in beats.
     * @return The equivalent time in seconds.
     */
    double beatsToSeconds(double beats)
    {
        return beatsToSeconds(getTempo(), beats);
    }
    
    /**
     * @brief Formats a time value in seconds as a human-readable string.
     * @param timeSec The time in seconds.
     * @return A formatted string representing the time.
     */
    static juce::String secondsToFormattedString(double timeSec)
    {
        int h = static_cast<int>(timeSec / (60.0 * 60.0));
        timeSec -= h * (60 * 60);
        
        int m = static_cast<int>(timeSec / (60.0));
        timeSec -= m * (60);
        
        int s = static_cast<int>(timeSec);
        
        std::ostringstream s1;
        s1 << std::setw(2) << std::setfill('0') << s;
        std::string ss1 = s1.str();
        
        std::ostringstream m1;
        m1 << std::setw(2) << std::setfill('0') << m;
        std::string mm1 = m1.str();
        
        juce::String timeFormated = juce::String(h) + ":" + mm1 + ":" + ss1;
        return timeFormated;
    }

    /**
     * @brief A position as a screen reader should say it.
     *
     * The time in words, then bar and beat counted from one, as the header shows them:
     * "1 minute 23 seconds, bar 12 beat 3". Hours and minutes only from the first one on.
     * @param tempo The tempo in beats per minute.
     * @param clocks The position in clocks.
     */
    static juce::String positionToSpokenString(double tempo, double clocks)
    {
        clocks = juce::jmax(0.0, clocks);
        const auto nudge = 1.0e-6;   // a position meant as a whole second or bar must not fall just short of it

        const auto totalSeconds = static_cast<juce::int64>(std::floor(clocksToSeconds(tempo, clocks) + nudge));
        const auto hours = totalSeconds / 3600;
        const auto minutes = (totalSeconds / 60) % 60;
        const auto seconds = totalSeconds % 60;

        const auto counted = [](juce::int64 number, const char* one, const char* several) {
            return juce::String(number) + " " + (number == 1 ? TRANS(one) : TRANS(several));
        };

        juce::StringArray time;
        if (hours > 0)
            time.add(counted(hours, "hour", "hours"));
        if (hours > 0 || minutes > 0)
            time.add(counted(minutes, "minute", "minutes"));
        time.add(counted(seconds, "second", "seconds"));

        const auto bars = std::floor(clocksToBars(clocks) + nudge);
        const auto beats = std::floor(clocksToBeats(juce::jmax(0.0, clocks - barsToClocks(bars))) + nudge);

        return time.joinIntoString(" ") + ", "
               + TRANS("bar") + " " + juce::String(static_cast<juce::int64>(bars) + 1) + " "
               + TRANS("beat") + " " + juce::String(static_cast<juce::int64>(beats) + 1);
    }

    /** @brief The position at the current tempo, as a screen reader should say it. */
    juce::String positionToSpokenString(double clocks) const
    {
        return positionToSpokenString(getTempo(), clocks);
    }
    
    
private:
    /// A shared pointer to the `LinkEngine`.
    std::shared_ptr<audium::LinkEngine> linkEngine;

    /// The current tempo in beats per minute (BPM). Written from the
    /// message thread and Link's callback thread, read every block on the
    /// audio thread (tempo-locked clips derive their speed from it).
    std::atomic<double> tempoBPM { 120.0 };
    
};

} // namespace audium

