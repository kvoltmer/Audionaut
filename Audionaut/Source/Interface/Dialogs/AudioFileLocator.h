//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#pragma once

#include <JuceHeader.h>

/**
 * Lets interface components ask the application for another file to stand in
 * for one of the project's audio files without linking against it (the test
 * target leaves the app shell out): dynamic_cast
 * juce::JUCEApplication::getInstance() to this.
 */
class AudioFileLocator
{
public:
    virtual ~AudioFileLocator() = default;

    /** asks for an audio file and makes the project play it in place of
        currentFile: a missing file is located, one that is there is replaced.
        While several files are missing, they can be chosen together. */
    virtual void askUserToLocateAudioFile(const juce::File& currentFile) = 0;
};
