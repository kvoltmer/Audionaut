//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#pragma once
#include <JuceHeader.h>
#include "Interface/Widgets/audium_ListBox.h"
#include "Engine/AudiumEngine.h"

class ZoomHandler;
class PlayListItemDraggerControl;
class SubGroupDraggerControl;

class RegionSelector :  public juce::Component,
                        public juce::KeyListener
{
        
public:
    enum Edge
    {
        leftEdge,
        rightEdge,
        middleEdge,
        outsideEdge
    };
    
    RegionSelector (std::shared_ptr<audium::ListBox> lb,
                    std::shared_ptr<ZoomHandler> zoomHandler,
                    std::shared_ptr<audium::AudiumEngine> audiumEngine) :
        owner (lb),
        zoomHandler(zoomHandler),
        audiumEngine(audiumEngine)
    {
        owner->addMouseListener (this, true);
        addKeyListener(this);
        setWantsKeyboardFocus(true);
    }
    
    ~RegionSelector() override
    {
        owner->removeMouseListener (this);
        removeKeyListener(this);
        jassert(playListItemDraggerControls.size() == 0);
    }
    
    void paint (Graphics& g) override;
    
    void mouseMove (const juce::MouseEvent& e) override;
    
    void mouseDown (const juce::MouseEvent& e) override;

    void mouseDrag (const juce::MouseEvent& e) override;

    void mouseUp (const juce::MouseEvent&) override;
    
    void mouseWheelMove (const MouseEvent&, const MouseWheelDetails&) override;
    
    bool keyPressed (const KeyPress& key,
                     Component* originatingComponent) override;
    
    void updateMouseZone (const juce::MouseEvent& e);

    const Edge getDragMode(int x) const;

    void updateFromEngine();

    /** @brief Dismisses the selection rectangle and clears the engine's
     *         selected range, as a click outside the selection would. */
    void cancelSelection();

    /** @brief Right-click inside the selection: offers the commands that act
     *         on the selected range (Loop Selection, Snap Selection to Zero
     *         Crossings). */
    void showContextMenu();
    
    // play list dragger controls
    std::vector<PlayListItemDraggerControl*> playListItemDraggerControls;
    
    // sub group dragger controls
    std::vector<SubGroupDraggerControl*> subGroupDraggerControls;
        
private:
    
    std::shared_ptr<audium::ListBox> owner;
    std::shared_ptr<ZoomHandler> zoomHandler;
    std::shared_ptr<audium::AudiumEngine> audiumEngine;
    
    const int borderSize = 10;
    const int expandedWidth = 2;
    
    Point<int> dragStartPos;
    Point<int> dragEndPos;
    Point<int> moveStartPos;
    
    Edge currentDragMode = outsideEdge;
    
    bool avoidDragging = true;
    
    bool createRectangleAndSetBonds();

    /** @brief Shift-click: takes the selection's nearer end to x, or, with
     *         nothing selected, selects from the start position (where
     *         playback begins) to x. A drag that follows moves the same end on.
     *  @param x The clicked position, in the list box.
     *  @return False, with nothing changed, when that leaves a range too
     *          narrow to show. */
    bool extendSelectionTo (int x);

    /// During a shift-click gesture: the end of the range that stays where it
    /// is, in clocks. Only the other end snaps to the grid on release.
    std::optional<double> shiftClickAnchor;
    
    
};
