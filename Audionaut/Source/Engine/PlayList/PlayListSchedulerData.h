//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#pragma once

#include <JuceHeader.h>
#include <nlohmann/json.hpp>

using json = nlohmann::json;

namespace audium {

struct PlayListSchedulerData
{
    // user interface follows transport
    bool followTransport            = true;
    
    // transport position in 96th clocks
    double transportPositionClocks  = 0.0;
    
    // transport start position
    double startPositionClocks      = 0.0;
    
    // armed for recording or not
    bool isRecordingArmed = false;
    
    // recording or not
    bool isRecording = false;
    
    // the position where the recording was started
    double recordingStartPositionClocks = 0.0;

    // ... and where the take of a track that records other tracks goes: no device round trip to take off
    double trackInputRecordingStartPositionClocks = 0.0;
    
};

NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(PlayListSchedulerData,
                                                followTransport,
                                                transportPositionClocks,
                                                startPositionClocks);

}

