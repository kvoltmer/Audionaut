//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#pragma once

#include <JuceHeader.h>
#include "Engine/AudiumEngine.h"
#include "Interface/Controls/CollapsiblePanel.h"
#include "Interface/Controls/PanelResizerBar.h"
#include "Interface/Components/MiddlePanel/ArrangementView/PlayListDropPreview.h"

using namespace juce;

class MiddlePanelComponent;
class RightPanelComponent;
class HeaderComponent;
namespace audium::keyboardFocus { class FocusRing; }
namespace audium { class TransportAnnouncer; }

class MainComponent :   public juce::Component,
                        public juce::DragAndDropContainer,
                        public PlayListDropPreviewHost,
                        private juce::ActionListener,
                        private juce::ChangeListener
{
public:
    MainComponent (std::shared_ptr<audium::AudiumEngine> audiumEngine);
    ~MainComponent() override;

    void actionListenerCallback (const String& message) override;
    void changeListenerCallback (ChangeBroadcaster* source) override;
    void updateUI();
    void rebuildUI();
    void updateWindowTitle();

    /// captures / restores the view state that is persisted with the project
    void writeUiState(json& uiState);
    void readUiState(const json& uiState);

    void zoomIn();
    void zoomOut();

    void pageLeft();
    void pageRight();

    //==============================================================================
    // The keyboard's way through the window - see Interface/Accessibility/KeyboardFocus.h.

    /// F6 / Shift+F6: the focus goes to the first control of the next (or previous) panel.
    void focusPanel (bool forwards);

    /// A Tab that no control used. With the focus in a panel JUCE moves it on, and this returns false; with it
    /// on the window itself, where a start leaves it and Tab has nowhere to go, it enters the first panel
    /// (Shift+Tab: the last) and this returns true.
    bool tabPressed (bool forwards);

    /// Says the play position, time and bar, for a screen reader's user - see TransportAnnouncer.
    void announcePosition();
    
    void selectAll();
    void duplicate();
    void copy();
    void paste();
    
    void paint (juce::Graphics& g) override;
    void resized() override;

    /// DragAndDropContainer override
    bool shouldDropFilesWhenDraggedExternally (const juce::DragAndDropTarget::SourceDetails& sourceDetails,
                                               juce::StringArray& files,
                                               bool& canMoveFiles) override;

    //==============================================================================
    // Panel layout: the right panel's width and whether the mixer is open are
    // the user's, set at the seams and kept as app preferences.

    static constexpr int minRightPanelWidth = 200;
    static constexpr int defaultRightPanelWidth = 254;
    static constexpr int minMiddlePanelWidth = 400;

    /// The window's limits: the middle panel at its minimum beside an open right panel at its minimum and
    /// their seam; enough height for the header and the mixer's header bar over some arrangement.
    static constexpr int minimumWidth = minMiddlePanelWidth + PanelResizerBar::seamThickness + minRightPanelWidth;
    static constexpr int minimumHeight = 480;

    void setRightPanelVisible (bool visible) { rightPanel.setOpen (visible); }
    bool isRightPanelVisible() const noexcept { return rightPanel.isOpen(); }

    PlayListDropPreview& getPlayListDropPreview() override;

    void setMixerVisible (bool visible);
    bool isMixerVisible() const;

    // The mixer's aux bus strips, an app preference the mixer keeps (View > Aux Buses).
    void setAuxBusesVisible (bool visible);
    bool areAuxBusesVisible() const;

private:

    void readLayoutPreferences();
    void writeLayoutPreferences();
    void updatePanelToggles();

    std::shared_ptr<audium::AudiumEngine> audiumEngine;

    std::unique_ptr<HeaderComponent> headerComponent;
    std::unique_ptr<MiddlePanelComponent> middlePanelComponent;
    std::unique_ptr<RightPanelComponent> rightPanelComponent;
    std::unique_ptr<PanelResizerBar> rightPanelResizerBar;
    CollapsiblePanel rightPanel { minRightPanelWidth, defaultRightPanelWidth };
    std::unique_ptr<audium::TransportAnnouncer> transportAnnouncer;   ///< says what the transport does, to a screen reader
    std::unique_ptr<audium::keyboardFocus::FocusRing> focusRing;   ///< the outline of the focused control, after a key moved the focus

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MainComponent)
};

