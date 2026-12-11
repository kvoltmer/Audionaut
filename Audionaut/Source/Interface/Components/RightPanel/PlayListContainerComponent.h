//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#pragma once

#include <JuceHeader.h>
#include "Interface/UIContext.h"

#include "Engine/AudiumEngine.h"

class PlayListComponent;

class PlayListContainerComponent  : public juce::Component
{
public:
    PlayListContainerComponent(std::shared_ptr<audium::AudiumEngine> audiumEngine);
    ~PlayListContainerComponent() override;

    void paint (juce::Graphics&) override;
    void resized() override;
    
    void createComponents();

    void updateUI(UIContext context = RebuildContext);

    /** The play lists follow a change on the timeline (see PlayListComponent::updateRows). */
    void updateRows();

    /**
     * A gap was selected in one track's list by a plain click: the gaps
     * selected in the others go, as clips selected elsewhere do. (A gap is
     * no object of the project, so its selection manager cannot do that.)
     */
    void clearGapSelectionsExcept (const PlayListComponent* keep);
    
private:
    
    std::shared_ptr<audium::AudiumEngine> audiumEngine;
    std::vector<std::shared_ptr<PlayListComponent>> playListComponents;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (PlayListContainerComponent)
};
