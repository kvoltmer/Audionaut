//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#pragma once

#include <JuceHeader.h>
#include "Engine/AudiumEngine.h"
#include "Engine/AutoEdit/AutoEdit.h"
#include "Interface/Components/MainComponent.h"
#include "Application/AltKeyTap.h"

class NewRegionDialog;
class ExportAudioDialog;
class NewAudioTrackDialog;
class AssembleDialog;
class StemSeparationDialog;

//==============================================================================
/*
    This class implements the desktop window that contains an instance of
    our MainComponent class.
*/
class AudiumMainWindow    : public juce::DocumentWindow, public juce::ApplicationCommandTarget
{
public:
    AudiumMainWindow (juce::String name, std::shared_ptr<audium::AudiumEngine> audiumEngine);
    ~AudiumMainWindow() override;

    void closeButtonPressed() override;
    
    std::shared_ptr<audium::AudiumEngine> getEngine() const { return audiumEngine; }
    
    ApplicationCommandTarget* getNextCommandTarget() override;
    void getAllCommands (Array <CommandID>& result) override;
    void getCommandInfo (CommandID commandID, ApplicationCommandInfo& result) override;
    bool perform (const InvocationInfo& info) override;

    void modifierKeysChanged (const juce::ModifierKeys& modifiers) override;
    bool keyPressed (const juce::KeyPress& key) override;
    
private:
    // One entry per command: getAllCommands(), getCommandInfo() and perform()
    // all read this table.
    struct Command
    {
        juce::CommandID id;
        juce::String name;
        juce::String description;
        juce::String category;
        juce::Array<juce::KeyPress> keys;
        std::function<bool()> isActive;             // empty: always active
        std::function<bool()> isTicked;             // empty: never ticked
        std::function<juce::String()> currentName;  // empty: name
        std::function<void()> perform;
    };

    std::vector<Command> makeCommands();
    const Command* findCommand (juce::CommandID commandID) const;

    std::vector<Command> commands;

    bool anythingSelected();
    bool canPaste();

    // Starts an auto edit as an in-arrangement preview - the previewed clip
    // shows the overlay control (see AutoEditOverlayControl) - or cancels the
    // pending one. Replaces the old Auto Edit dialog.
    void toggleAutoEditPreview();

    // Whether the Auto Edit command is available: always while an edit is
    // pending (the command is also the cancel), otherwise only when the
    // target clip would yield at least one segment at the entry measure
    // value - a clip too short for a single cut greys the command out.
    bool canToggleAutoEditPreview();

    // Asks for the sequence length (see AssembleDialog), then rebuilds the
    // target track's playlist as a song assembled from its regions in the
    // given mode (see AutoEdit::invokeAssemble). The mode comes from the
    // menu item picked in the Assemble sub menu.
    void invokeAssemble(audium::AssembleConfig::Mode mode);

    // Whether the Assemble commands are available: the target track needs at
    // least one region with audio to arrange.
    bool canAssemble();

    // Whether Separate Stems is available: a build with Demucs, exactly one
    // clip selected, transport stopped. The model itself is checked (and
    // offered for download) when the command runs.
    bool canSeparateStems();

    // Splits the selected clip into stem tracks - see StemSeparationDialog.
    void invokeSeparateStems();

    // Whether the Stretch Clip overlay can be toggled: an open overlay can
    // always be dismissed; otherwise a clip must be selected.
    bool canToggleStretchOverlay();

    // Opens the stretch overlay on the selected clip, or dismisses an open
    // one (which commits its pending edit as one undo step).
    void toggleStretchOverlay();

    // Makes the selected range (see RegionSelector) the transport loop and
    // turns the loop on. Reachable from the Edit menu, Cmd+L and the
    // selection's context menu.
    void loopSelectedRange();
    void snapSelectedRangeToZeroCrossings();
    void splitAtZeroCrossing();

    // Moves the play position to toSeconds when the transport is stopped and
    // the position sits at fromClocks - how it follows an edit that moved the
    // place it marked.
    void movePlayPosition (double fromClocks, double toSeconds);

    // Opens the first menu of the window's menu bar, from where the arrow
    // keys reach every menu and item. Does nothing where the menu bar is the
    // system's (macOS).
    void openMenuBar();

    // Keys and mouse presses that turn a held Alt into a modifier - see AltKeyTap.
    struct AltTapSpoiler : public juce::KeyListener, public juce::MouseListener
    {
        explicit AltTapSpoiler (audium::AltKeyTap& tapToSpoil) : tap (tapToSpoil) {}

        bool keyPressed (const juce::KeyPress&, juce::Component*) override { tap.otherInput(); return false; }
        void mouseDown (const juce::MouseEvent&) override { tap.otherInput(); }

        audium::AltKeyTap& tap;
    };

    // The same for a key that the focused control uses itself (a letter typed with Alt in a name field, Alt and
    // an arrow in a list): such a key never comes by the window, but a control's key listeners hear it before
    // the control does. So this one listens at whatever has the focus, and tells the tap when the focus moves.
    struct FocusedKeySpoiler : public juce::KeyListener, public juce::FocusChangeListener
    {
        explicit FocusedKeySpoiler (audium::AltKeyTap& tapToSpoil) : tap (tapToSpoil) {}
        ~FocusedKeySpoiler() override { listenAt (nullptr); }

        bool keyPressed (const juce::KeyPress&, juce::Component*) override { tap.otherInput(); return false; }

        void globalFocusChanged (juce::Component* focused) override
        {
            listenAt (focused);
            tap.focusChanged (juce::ModifierKeys::getCurrentModifiersRealtime().isAltDown());
        }

        void listenAt (juce::Component* component)
        {
            if (watched != nullptr)
                watched->removeKeyListener (this);
            watched = component;
            if (watched != nullptr)
                watched->addKeyListener (this);
        }

        audium::AltKeyTap& tap;
        juce::Component::SafePointer<juce::Component> watched;
    };

    audium::AltKeyTap altKeyTap;
    AltTapSpoiler altTapSpoiler { altKeyTap };
    FocusedKeySpoiler focusedKeySpoiler { altKeyTap };

    std::shared_ptr<audium::AudiumEngine> audiumEngine;
    std::shared_ptr<MainComponent> mainComponent;

    std::unique_ptr<NewRegionDialog> newRegionDialog;
    std::unique_ptr<ExportAudioDialog> exportAudioDialog;
    std::unique_ptr<NewAudioTrackDialog> newAudioTrackDialog;
    std::unique_ptr<AssembleDialog> assembleDialog;
    std::unique_ptr<StemSeparationDialog> stemSeparationDialog;
        
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (AudiumMainWindow)
};
