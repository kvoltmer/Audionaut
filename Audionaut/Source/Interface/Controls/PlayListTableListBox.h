//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#pragma once

#include <JuceHeader.h>

class PlayListComponent;

class PlayListTableListBox : public juce::TableListBox {
    
    
public:
    PlayListTableListBox(PlayListComponent *owner_) :
        owner(owner_)
    {
    }
    
    ~PlayListTableListBox() override
    {
    }
    
    PlayListComponent *owner;

    /// What a screen reader says for a row; set by the owner of the model.
    std::function<juce::String (int)> nameForRow;

    juce::String getNameForRow (int rowNumber) override
    {
        return nameForRow ? nameForRow (rowNumber) : juce::String();
    }
    
private:
    
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (PlayListTableListBox)
};
