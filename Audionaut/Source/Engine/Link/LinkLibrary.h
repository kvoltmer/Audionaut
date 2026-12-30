//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#pragma once

/**
    The one way to include Ableton Link.

    Link comes in two flavours that build different classes under the same
    names: <ableton/Link.hpp> alone, or <ableton/LinkAudio.hpp>, which adds
    audio sharing. A program has to use one of them in every translation
    unit, so nothing includes the library's headers directly.
*/

// Make sure to define this before <cmath> is included for Windows
#ifndef _USE_MATH_DEFINES
    #define _USE_MATH_DEFINES
#endif

#include <JuceHeader.h>

#if JUCE_MAC
    #ifndef LINK_PLATFORM_MACOSX
        #define LINK_PLATFORM_MACOSX 1
    #endif
#elif JUCE_WINDOWS
    #ifndef LINK_PLATFORM_WINDOWS
        #define LINK_PLATFORM_WINDOWS 1
    #endif
#elif JUCE_LINUX
    #ifndef LINK_PLATFORM_LINUX
        #define LINK_PLATFORM_LINUX 1
    #endif
#else
    #error "define the LINK_PLATFORM for this platform"
#endif

#include <ableton/LinkAudio.hpp>
#include <ableton/link/HostTimeFilter.hpp>
