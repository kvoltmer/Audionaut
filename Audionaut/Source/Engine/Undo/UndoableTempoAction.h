//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#pragma once

#include <memory>

#include <JuceHeader.h>

#include "Engine/Provider/TempoProvider.h"

namespace audium
{

/**
 * Undo step for the project's tempo: the old and the new value, set on the
 * tempo provider, which tells everyone who goes by the tempo.
 *
 * While Ableton Link is on, the tempo is the Link session's: the step then
 * leaves it alone in both directions, as an applied project state does,
 * rather than push an old tempo onto everyone in the session.
 */
class UndoableTempoAction : public juce::UndoableAction
{
public:
    UndoableTempoAction (std::shared_ptr<TempoProvider> tempoProvider_, double oldTempo_, double newTempo_) noexcept :
        tempoProvider (std::move (tempoProvider_)),
        oldTempo (oldTempo_),
        newTempo (newTempo_)
    {
    }

    bool perform() override { return apply (newTempo); }
    bool undo() override { return apply (oldTempo); }
    int getSizeInUnits() override { return 1; }

private:
    bool apply (double tempo)
    {
        if (! tempoProvider->isLinkEnabled())
            tempoProvider->setTempo (tempo);
        return true;
    }

    const std::shared_ptr<TempoProvider> tempoProvider;
    const double oldTempo;
    const double newTempo;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (UndoableTempoAction)
};

} // namespace audium
