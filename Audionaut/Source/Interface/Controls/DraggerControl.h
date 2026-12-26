//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#pragma once

#include <JuceHeader.h>

#include "Interface/Handlers/ZoomHandler.h"
#include "Interface/Handlers/SnapToGridHandler.h"
#include "Interface/Controls/RegionSelector.h"
#include "Engine/Resource/AudioResource.h"
#include "Interface/ColourIds.h"
#include "Interface/LookAndFeel/AudiumLookAndFeel.h"
#include "Engine/Group/AudioTrack.h"
#include "Engine/Group/AudioTrackContainer.h"
#include "Engine/Undo/UndoablePlayListItemAction.h"
#include "Engine/AudiumEngine.h"
#include "Engine/Region/AudioRegion.h"
#include "Engine/PlayList/PositionableBase.h"
#include "Interface/Accessibility/AccessibleControls.h"

class DraggerControl  : public juce::Component,
                        public juce::ChangeBroadcaster,
                        public juce::KeyListener
{
public:
    DraggerControl(std::shared_ptr<audium::AudiumEngine> audiumEngine_,
                   std::shared_ptr<ZoomHandler> zoomHandler_,
                   juce::Colour colour_,
                   std::shared_ptr<RegionSelector> regionSelector_) :
        audiumEngine(audiumEngine_),
        zoomHandler(zoomHandler_),
        colour(colour_),
        regionSelector(regionSelector_)
    {
        addKeyListener(this);
        setWantsKeyboardFocus(true);
    }

    virtual ~DraggerControl() override
    {
        removeKeyListener(this);
    }
    
    // Label metrics. paintLabel() draws the label at labelLeftInset and the
    // suffix immediately after it, separated by labelSuffixGap. Subclasses that
    // decide whether text fits have to measure against exactly these values, so
    // they live here rather than being restated at each call site.
    static constexpr float labelFontHeight = 12.0f;
    static constexpr float labelLeftInset  = 5.0f;
    static constexpr float labelSuffixGap  = 4.0f;

    // Centres the label in the draggerHeight strip: (19 - 12) / 2 = 3.5, rounded up.
    static constexpr int labelTopInset = 4;

    static juce::Font getLabelFont() { return juce::Font (juce::FontOptions (labelFontHeight)); }

    /// The label, with the ellipsis in the middle when the control is too narrow for it.
    void paintLabel (juce::Graphics& g, const juce::String fullLabel, const juce::String suffix = {})
    {
        g.setFont (getLabelFont());

        // shortening measures the text several times over, so it is done once per text and width and kept:
        // a paint of the arrangement draws every clip in sight, most of them unchanged
        if (shownLabel.fullLabel != fullLabel || shownLabel.controlWidth != getWidth())
        {
            shownLabel.fullLabel = fullLabel;
            shownLabel.controlWidth = getWidth();
            shownLabel.label = AudiumLookAndFeel::withMiddleEllipsis (fullLabel, g.getCurrentFont(),
                                                                      (float) getWidth() - 2.0f * labelLeftInset);
            shownLabel.labelWidth = GlyphArrangement::getStringWidth (g.getCurrentFont(), shownLabel.label);
        }

        const auto& label = shownLabel.label;
        const auto labelWidth = shownLabel.labelWidth;

        juce::Rectangle<int> bonds((int) labelLeftInset,
                                   labelTopInset,
                                   labelWidth,
                                   g.getCurrentFont().getHeight());

        g.setColour (getLabelColour());
        g.drawFittedText (label, bonds, juce::Justification::topLeft, 1);

        if (suffix.isNotEmpty())
        {
            juce::Rectangle<int> suffixBonds((int) (labelLeftInset + labelWidth + labelSuffixGap),
                                             labelTopInset,
                                             GlyphArrangement::getStringWidth (g.getCurrentFont(), suffix),
                                             g.getCurrentFont().getHeight());

            // A subtler alpha than the main label so the suffix reads as
            // secondary/auxiliary information.
            g.setColour (getLabelColour().withAlpha (0.75f));
            g.drawFittedText (suffix, suffixBonds, juce::Justification::topLeft, 1);
        }
    }

    void paint (juce::Graphics& g) override
    {
        auto colour = Colours::white;
        if (isSelected())
        {
            g.setColour (colour.withAlpha(0.8f));
        }
        else
        {
            g.setColour (colour.withAlpha(0.3f));
        }

        g.drawRect (getLocalBounds(), 1);   // draw an outline around the component

        if (not isRecording())
            paintLabel(g, getLabelString(), getLabelSuffix());

    }

    enum Edge
    {
        leftEdge,
        rightEdge,
        middleEdge,
        outsideEdge
    };
        
    void mouseDown (const juce::MouseEvent& e) override;
    void mouseUp (const juce::MouseEvent& e) override;
    void mouseDrag (const juce::MouseEvent& e) override;
    void mouseMove (const juce::MouseEvent& e) override;
    void mouseEnter (const MouseEvent& e) override;
    void mouseExit (const MouseEvent& e) override;
    
    bool keyPressed (const KeyPress& key, Component* originatingComponent) override;

    /// Cmd+Alt (Ctrl+Alt on Windows/Linux) turns an edge drag into a
    /// stretch. Plain Cmd, Shift and plain Alt are taken by selection and
    /// drag-and-drop, and Ctrl+click is the macOS right-click emulation -
    /// it must stay free for the clip context menu.
    static bool isStretchModifier (const juce::ModifierKeys& mods)
    {
        return mods.isCommandDown() && mods.isAltDown();
    }

    /// While the stretch overlay is open on this very clip, the clip is in
    /// stretch mode: plain edge drags stretch too, no modifiers needed.
    bool overlayStretchActive() const;

    void updateMouseZone (const juce::MouseEvent& e)
    {
        const auto stretching = isStretchModifier(e.mods) || overlayStretchActive();
        switch (getDragMode(e.getPosition().getX())) {
            case leftEdge:
                setMouseCursor (stretching ? juce::MouseCursor::LeftRightResizeCursor
                                           : juce::MouseCursor::LeftEdgeResizeCursor);
                break;
            case rightEdge:
                setMouseCursor (stretching ? juce::MouseCursor::LeftRightResizeCursor
                                           : juce::MouseCursor::RightEdgeResizeCursor);
                break;
            case middleEdge:
                setMouseCursor (juce::MouseCursor::DraggingHandCursor);
                break;
            default:
                break;
        }
    }

    const Edge getDragMode(int x) const
    {
        auto w = getWidth();
        
        // edge case if width is very small
        if (w < 5)
            return middleEdge;
    
        auto border = std::min(getWidth() / 3, borderSize);
        
        if (x < border)
        {
            return leftEdge;
        }
        else if (getWidth() - x < border)
        {
            return rightEdge;
        }
        else
        {
            return middleEdge;
        }
    }
    
    void commitRangeToEngine(juce::Range<double> rangeInClocks)
    {
        // commit values to engine
        commitData(rangeInClocks, audium::clocks);
    }
    
    void commitData(const juce::Range<double> newData, audium::TimeContextType context);
    
    bool commitPositionData(const audium::PositionableBase &positionableBase,
                            const juce::Range<double> newRange,
                            const audium::TimeContextType context);
    
    virtual bool isSelected() const = 0;
    
    virtual void setSelected(bool bSelected, bool deselectOthers) = 0;
    
    virtual void shiftSelect() = 0;
    
    virtual const juce::String getLabelString() const = 0;

    /// What a screen reader says for the control. A click gives it the keyboard focus, and without a name it
    /// was read as "unknown".
    virtual juce::String getSpokenName() const { return getLabelString(); }

    std::unique_ptr<juce::AccessibilityHandler> createAccessibilityHandler() override
    {
        return audium::accessibleControls::makeText (*this, [this] { return getSpokenName(); });
    }

    /** @brief Secondary label text drawn after the main label at a reduced alpha. */
    virtual const juce::String getLabelSuffix() const { return {}; }

    virtual const juce::Colour getLabelColour() const = 0;
    
    virtual bool validateData() = 0;
    
    virtual bool isRecording() = 0;

    /// Called once per drag, before the first change lands: adds any clips
    /// the drag may change besides the selected ones to the undo snapshot.
    virtual void beginDragCommit (std::vector<std::shared_ptr<audium::PlayListItem>>&) {}

    /// Called once per drag, right after the undo snapshot is taken and
    /// before the first change lands - changes made here are part of the
    /// drag's undo step.
    virtual void beforeFirstCommit() {}

    /// Called after every position commit of a drag (live and at mouse-up).
    /// Returns true while the drag has changed clips beyond their position.
    virtual bool afterPositionCommit() { return false; }

    /// Called at mouse-up once the drag's undo step is recorded.
    virtual void endDragCommit() {}

    void setComponentToDrag(juce::Component* comp);
    
    void setPositionableObject(std::shared_ptr<audium::PositionableBase> object);
    
    static constexpr int draggerHeight = 19;

    /// How far from where it was grabbed a dragged clip's picture reaches: beyond that it has faded out.
    static constexpr int dragImageReach = 400;

    /// What a drag to another track shows under the mouse.
    struct DragImage
    {
        juce::ScaledImage image;
        juce::Point<int> offsetFromMouse;   ///< where the picture's top left is, seen from the mouse
    };

    /**
     * The picture of a component being dragged, as JUCE would make it by
     * default - a snapshot fading out around the point it was grabbed at -
     * but of the part within dragImageReach of that point only. JUCE takes
     * the whole component: of a clip some minutes long that is a picture
     * hundreds of megabytes large, and one too wide for the stack of the
     * software renderer it then falls to (#343).
     */
    static DragImage createDragImage (juce::Component& source, juce::Point<int> grabbedAt);

    juce::Point<float> mouseDownOffset;
    
    juce::Point<int> autoScrollOffset;
    
protected:
    
    juce::Component* componentToDrag = nullptr;
    
    std::shared_ptr<audium::AudiumEngine> audiumEngine;
    std::shared_ptr<ZoomHandler> zoomHandler;
    juce::Colour colour;
    std::shared_ptr<RegionSelector> regionSelector;
    std::shared_ptr<audium::PositionableBase> positionableObject;
    
    Edge currentDragMode = outsideEdge;

    // True while an edge drag is a stretch (Ctrl+Alt): the source window
    // stays fixed and the drag sets the clip's speed ratio instead of
    // trimming.
    bool stretchDrag = false;
    
    const int borderSize = 10;
    const int minimumWidth = 2;

    juce::Rectangle<int> originalBounds;

    // Recorded lazily on the first commit of a drag, for the clips selected
    // at that point; mouseUp hands it to the undo manager unless nothing
    // moved. Clip-only on purpose: a whole-container snapshot rebuilt every
    // clip's voice sources on replay (a DSP spike per drop).
    std::unique_ptr<audium::UndoablePlayListItemAction> undoableAction;

    // Result of the last afterPositionCommit() - names the undo step.
    bool crossfaded = false;

    // The label as paintLabel() last drew it, for the text and the width of the control it was shortened to.
    struct ShownLabel
    {
        juce::String fullLabel, label;
        int controlWidth = -1;
        float labelWidth = 0.0f;
    };
    ShownLabel shownLabel;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (DraggerControl)
};
