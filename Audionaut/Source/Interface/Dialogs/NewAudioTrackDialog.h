//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#pragma once

#include <iostream>
#include <JuceHeader.h>
#include "Engine/AudiumEngine.h"
#include "Engine/Group/AudioTrackContainer.h"
#include "Engine/PlayList/PlayListScheduler.h"
#include "Engine/PlayList/PlayListContainer.h"
#include "Interface/Components/MainComponent.h"
#include "Engine/Group/AudioTrack.h"
#include "Engine/Group/ResourceGroup.h"
#include "Engine/Undo/UndoableEdit.h"

using namespace juce;

class NewAudioTrackDialog
{
    
public:
    
    void createNewAudioTrack(std::shared_ptr<audium::AudiumEngine> engine)
    {
        createNewAudioTrackInternal(engine);
    }
    
private:
    
    static String getClassNameFieldName()  { return "Name"; }
    static String getClassNameFieldChannels()  { return "Channels"; }
    
    void createNewAudioTrackInternal(std::shared_ptr<audium::AudiumEngine> engine)
    {
        audiumEngine = engine;
        asyncAlertWindow = std::make_unique<AlertWindow> (TRANS ("Create Audio Track"),
                                                          String(),
                                                          MessageBoxIconType::NoIcon, nullptr);

        

        // Channels
        asyncAlertWindow->addTextBlock ("Number of channels:");
        String channels = "2";
        asyncAlertWindow->addTextEditor (getClassNameFieldChannels(), channels, String(), false);
        if (auto* editor = asyncAlertWindow->getTextEditor (getClassNameFieldChannels()))
            editor->setTitle (TRANS ("Number of channels"));
        
        // Name
        asyncAlertWindow->addTextBlock ("Track name:");
        auto name = juce::String("Track ") + juce::String(engine->getAudioTrackContainer()->getNumItems() + 1);
        asyncAlertWindow->addTextEditor (getClassNameFieldName(), name, String(), false);
        if (auto* editor = asyncAlertWindow->getTextEditor (getClassNameFieldName()))
            editor->setTitle (TRANS ("Track name"));
        
        
        
        asyncAlertWindow->addButton (TRANS ("Create"), 1, KeyPress (KeyPress::returnKey));
        asyncAlertWindow->addButton (TRANS ("Cancel"), 0, KeyPress (KeyPress::escapeKey));
        

        auto resultCallback = [safeThis = WeakReference<NewAudioTrackDialog> { this }, this] (int result)
        {
            if (safeThis == nullptr)
                return;

            auto& aw = *(safeThis->asyncAlertWindow);

            aw.exitModalState (result);
            aw.setVisible (false);

            if (result == 0)
                return;

            auto audioTrackName (aw.getTextEditorContents (getClassNameFieldName()).trim());
            auto numChannels (aw.getTextEditorContents (getClassNameFieldChannels()).trim());


            if (audioTrackName.isNotEmpty() &&
                numChannels.getIntValue() > 0)
            {
                safeThis->create(audioTrackName, numChannels.getIntValue());
                return;
            }

            safeThis->createNewAudioTrackInternal(audiumEngine);
        };

        asyncAlertWindow->enterModalState (true, ModalCallbackFunction::create (std::move (resultCallback)), false);
        auto editor = asyncAlertWindow->getTextEditor(getClassNameFieldChannels());
        if (editor != nullptr)
            editor->toFront(true);
    }
    
    void create(String name, int numChannels)
    {
        // check up front: past MAX_AUDIO_CHANNELS the track would be created
        // with fewer channels than asked for, or none at all
        auto numTotalChannels = audiumEngine->getAudioTrackContainer()->getNumAudioTrackChannels();
        if (numTotalChannels + numChannels > MAX_AUDIO_CHANNELS) {
            auto channelsLeft = juce::jmax(0, MAX_AUDIO_CHANNELS - numTotalChannels);
            juce::String message = "The project already uses " + juce::String(numTotalChannels)
                                 + " of at most " + juce::String(MAX_AUDIO_CHANNELS) + " audio channels, so a track with "
                                 + juce::String(numChannels) + " channels does not fit.";
            message += channelsLeft > 0 ? " At most " + juce::String(channelsLeft) + " channel(s) are left."
                                        : " Remove channels or tracks first.";
            juce::NativeMessageBox::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon,
                                                        "Channel Limit Reached", message);
            return;
        }

        audium::applyAsUndoableEdit(*audiumEngine->getAudioTrackContainer(), [&]
        {
            auto track = audiumEngine->getAudioTrackContainer()->createNewAudioTrack(name);
            track->getViewState().setColour(audiumEngine->getAudioTrackContainer()->getNewAudioTrackColour());
            track->ensureNumChannels(numChannels);
            return true;
        },
        "create track");
    }
    
    std::unique_ptr<AlertWindow> asyncAlertWindow;

    std::shared_ptr<audium::AudiumEngine> audiumEngine;
    
    JUCE_DECLARE_WEAK_REFERENCEABLE (NewAudioTrackDialog)
};
