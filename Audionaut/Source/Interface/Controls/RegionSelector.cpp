//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#include <iostream>

#include "RegionSelector.h"
#include "Interface/Handlers/ZoomHandler.h"
#include "Interface/Handlers/SnapToGridHandler.h"
#include "Engine/Region/AudioRegionContainer.h"
#include "Engine/Group/AudioTrackContainer.h"
#include "Engine/PlayList/PlayListScheduler.h"
#include "Interface/LookAndFeel/AudiumLookAndFeel.h"
#include "Application/AudiumApplication.h"

void RegionSelector::paint (Graphics& g)
{
    auto thumbArea = getLocalBounds().reduced(expandedWidth, 0);
    g.setColour (Colours::white.withAlpha(0.75f));
    g.drawRoundedRectangle (thumbArea.toFloat(), 3.0f, 0.75f);
    g.setColour (Colours::white.withAlpha(0.125f));
    g.fillRoundedRectangle (thumbArea.toFloat(), 3.0f);
}

void RegionSelector::mouseDown (const juce::MouseEvent& e)
{
    shiftClickAnchor.reset();

    if (isEnabled())
    {
        
        /// click outside -> reset current selection
        auto parentPosition = e.getEventRelativeTo(owner.get()).getPosition();
        
        /// filter mouse postion to avoid scrollbar conflict
        /// TODO: get rid of this workaround: maybe attach mouse listener to the viewport
        if (owner->getHeight() - parentPosition.getY() < 10 ||
            parentPosition.getY() < owner->getHeaderComponent()->getHeight())
        {
            avoidDragging = true;
            return;
        }

        if (owner->getWidth() - parentPosition.getX() < 10)
        {
            avoidDragging = true;
            return;
        }
        
        avoidDragging = false;

        if (e.mods.isShiftDown() && ! e.mods.isPopupMenu() && extendSelectionTo (parentPosition.getX()))
        {
            moveStartPos = parentPosition;
            return;
        }
        
        /// click outside the selection?
        if (!getBoundsInParent().contains(parentPosition))
        {
            cancelSelection();
            dragStartPos = e.getEventRelativeTo(owner.get()).getMouseDownPosition();
            currentDragMode = RegionSelector::outsideEdge;
        }
        else /// click inside -> modify current selection
        {
            if (e.mods.isPopupMenu())
            {
                showContextMenu();
                avoidDragging = true;
                return;
            }

            moveStartPos = e.getEventRelativeTo(owner.get()).getMouseDownPosition();
            currentDragMode = getDragMode(e.getPosition().getX());
        }
    }
}

void RegionSelector::mouseDrag (const juce::MouseEvent& e)
{
    if (isEnabled())
    {
        // filter mouse postion to avoid scrollbar conflict
        /// TODO: maybe attach mouse listener to the viewport
        auto parentPosition = e.getEventRelativeTo(owner.get()).getPosition();
        if (avoidDragging ||
            owner->getHeight() - parentPosition.getY() < 10)
        {
            return;
        }
        
        // near the left or right edge the view scrolls on, also while the mouse rests there
        beginDragAutoRepeat(40);
        const auto scrolled = zoomHandler->autoScroll(e, true).getX();
        if (scrolled != 0)
        {
            // both ends keep their place on the timeline, so they move in the view
            if (audiumEngine->getAudioTrackContainer()->getAudioRegionAdapter().getSelectedRange(audium::clocks).isEmpty())
                dragStartPos.setX(dragStartPos.getX() - scrolled);   // nothing selected yet: only the point the drag began at
            else
                updateFromEngine();
        }

        // the mouse moved along the timeline by what the view scrolled, too
        auto delta =  e.getEventRelativeTo(owner.get()).getPosition().getX() - moveStartPos.getX() + scrolled;
        moveStartPos = e.getEventRelativeTo(owner.get()).getPosition();
        
        switch (currentDragMode) {
            case RegionSelector::leftEdge:
                if (dragStartPos.getX() < dragEndPos.getX())
                {
                    dragStartPos.setX(dragStartPos.getX() + delta);
                }
                else
                {
                    dragEndPos.setX(dragEndPos.getX() + delta);
                }
                break;
            case RegionSelector::rightEdge:
                if (dragStartPos.getX() < dragEndPos.getX())
                {
                    dragEndPos.setX(dragEndPos.getX() + delta);
                }
                else
                {
                    dragStartPos.setX(dragStartPos.getX() + delta);
                }
                break;
            case RegionSelector::middleEdge:
                dragStartPos.setX(dragStartPos.getX() + delta);
                dragEndPos.setX(dragEndPos.getX() + delta);
                break;
            case RegionSelector::outsideEdge:
                dragEndPos = e.getEventRelativeTo(owner.get()).getPosition();
                break;
                
            default:
                break;
        }
        
        if (createRectangleAndSetBonds()) {
            
            auto start = zoomHandler->xToClocksWithOffset(dragStartPos.getX());
            auto end = zoomHandler->xToClocksWithOffset(dragEndPos.getX());
            
            // calc engine values
            Range<double> rangeInClocks(start, end);
            if (end < start)
            {
                rangeInClocks = Range<double>(end, start);
            }
            zoomHandler->getSnapToGridHandler()->publishRange(rangeInClocks);
            
            // set value in the engine
            audiumEngine->getAudioTrackContainer()->getAudioRegionAdapter().setSelectedRange(rangeInClocks, audium::clocks);
        }
    }
}

bool RegionSelector::extendSelectionTo (int x)
{
    auto& regionAdapter = audiumEngine->getAudioTrackContainer()->getAudioRegionAdapter();
    const auto clicked = zoomHandler->xToClocksWithOffset (x);
    auto range = regionAdapter.getSelectedRange (audium::clocks);
    auto movesStart = false;

    if (range.isEmpty())
    {
        // where playback begins, not the playhead: that one moves while it plays
        const auto startPosition = audiumEngine->getPlayListScheduler()->getAbsoluteStartPosition (audium::clocks);
        movesStart = clicked < startPosition;
        range = juce::Range<double>::between (startPosition, clicked);
    }
    else
    {
        // the nearer end: outside the selection that extends it, inside it shortens it
        movesStart = std::abs (clicked - range.getStart()) < std::abs (clicked - range.getEnd());
        range = movesStart ? range.withStart (clicked) : range.withEnd (clicked);
    }

    // a range the rectangle cannot show is none: the commands would act on something unseen
    const auto anchor = movesStart ? range.getEnd() : range.getStart();
    const auto anchorX = zoomHandler->clocksToX (anchor) - zoomHandler->getVisibleRange().getStart();
    if (range.isEmpty() || std::abs (anchorX - x) < 2.0)
        return false;

    regionAdapter.setSelectedRange (range, audium::clocks);
    updateFromEngine();
    shiftClickAnchor = anchor;
    currentDragMode = movesStart ? RegionSelector::leftEdge : RegionSelector::rightEdge;
    return true;
}

bool RegionSelector::createRectangleAndSetBonds()
{
    // create a rectange
    auto rect = juce::Rectangle<int> (dragStartPos, dragEndPos);
    if (rect.getWidth() > 1) {
        auto yOffset = owner->getVerticalScrollBar().getCurrentRangeStart();
        rect.setTop(owner->getBounds().getY() + AudiumLookAndFeel::transportPositionControlHeight);
        rect.setHeight(owner->getAllRowsHeight() - yOffset);
        
        // set the size of this component, the width is expanded to simplify selection dragging
        setBounds(rect.expanded(expandedWidth, 0));
        return true;
    }
    return false;
}

void RegionSelector::mouseUp (const juce::MouseEvent& e)
{
    if (isEnabled()) {
        auto regionAdapter = &audiumEngine->getAudioTrackContainer()->getAudioRegionAdapter();
        if (! regionAdapter->getSelectedRange(audium::clocks).isEmpty())
            grabKeyboardFocus();
        
        auto rangeInClocks = regionAdapter->getSelectedRange(audium::clocks);
        if (! rangeInClocks.isEmpty()) {
            if (shiftClickAnchor.has_value())
            {
                // only the end that was clicked or dragged snaps: the other one stays
                const auto anchorIsStart = std::abs (rangeInClocks.getStart() - *shiftClickAnchor)
                                           <= std::abs (rangeInClocks.getEnd() - *shiftClickAnchor);
                const auto anchor = anchorIsStart ? rangeInClocks.getStart() : rangeInClocks.getEnd();
                auto moved = anchorIsStart ? rangeInClocks.getEnd() : rangeInClocks.getStart();
                zoomHandler->snapToGrid(moved);

                // a grid line on the other end itself would leave nothing selected
                if (moved != anchor)
                    rangeInClocks = juce::Range<double>::between(anchor, moved);
            }
            else
            {
                zoomHandler->snapToGrid(rangeInClocks);
            }
            regionAdapter->setSelectedRange(rangeInClocks, audium::clocks);
            audiumEngine->getPlayListScheduler()->setAbsoluteStartPosition(rangeInClocks.getStart(), audium::clocks);
            updateFromEngine();
        }
        
        zoomHandler->getSnapToGridHandler()->clearRange();
    }

    shiftClickAnchor.reset();
    
#ifndef AUDIONAUT_HEADLESS
    // notify the command manager
    AudiumApplication::getCommandManager().commandStatusChanged();
#endif
}

void RegionSelector::mouseMove (const juce::MouseEvent& e)
{
    if (isEnabled())
    {
        updateMouseZone (e);
    }
}

void RegionSelector::mouseWheelMove (const MouseEvent& e, const MouseWheelDetails& details)
{
    owner->mouseWheelMove(e, details);
}

bool RegionSelector::keyPressed (const KeyPress& key, Component* originatingComponent)
{
    const auto pos = audiumEngine->getAudioTrackContainer()->getAudioRegionAdapter().getSelectedRange(audium::clocks);
    if (!pos.isEmpty())
    {
        if (key.isKeyCode (KeyPress::leftKey))
        {
            zoomHandler->centerView(pos.getStart(), 0.5);
            return true;
        }
        else if (key.isKeyCode (KeyPress::rightKey))
        {
            zoomHandler->centerView(pos.getEnd(), 0.5);
            return true;
        }
        if (key.isKeyCode (KeyPress::upKey))
        {
            // visible center position in clocks
            auto clocks = zoomHandler->xToClocksWithOffset(zoomHandler->getVisibleRange().getLength() * 0.5);
            zoomHandler->zoomIn();
            owner->setMinimumContentWidth(zoomHandler->getContentWidth());
            zoomHandler->centerView(clocks, 0.5);
            // last: our position depends on the scroll offset centerView changed
            updateFromEngine();
            return true;
        }
        else if (key.isKeyCode (KeyPress::downKey))
        {
            // visible center position in clocks
            auto clocks = zoomHandler->xToClocksWithOffset(zoomHandler->getVisibleRange().getLength() * 0.5);
            zoomHandler->zoomOut();
            owner->setMinimumContentWidth(zoomHandler->getContentWidth());
            zoomHandler->centerView(clocks, 0.5);
            // last: our position depends on the scroll offset centerView changed
            updateFromEngine();
            return true;
        }
        else if (key.isKeyCode (KeyPress::escapeKey))
        {
            // clear selection
            audiumEngine->getAudioTrackContainer()->getAudioRegionAdapter().setSelectedRange(juce::Range<double>(), audium::seconds);
            updateFromEngine();
            return true;
        }
    }
    
    return false;
}

void RegionSelector::showContextMenu()
{
#ifndef AUDIONAUT_HEADLESS
    PopupMenu m;
    m.addCommandItem (&AudiumApplication::getCommandManager(), CommandIDs::loopSelection);
    m.addCommandItem (&AudiumApplication::getCommandManager(), CommandIDs::snapSelectionToZeroCrossings);
    m.setLookAndFeel (&getLookAndFeel());
    m.showMenuAsync (PopupMenu::Options().withStandardItemHeight (AudiumLookAndFeel::popupMenuItemHeight));
#endif
}

void RegionSelector::cancelSelection()
{
    setSize (0, 0);
    audiumEngine->getAudioTrackContainer()->getAudioRegionAdapter().setSelectedRange(juce::Range<double>(), audium::seconds);
}

void RegionSelector::updateFromEngine()
{
    auto pos = audiumEngine->getAudioTrackContainer()->getAudioRegionAdapter().getSelectedRange(audium::seconds);
    if (pos.isEmpty())
    {
        setSize(0, 0);
    }
    else
    {
        auto start = juce::roundToInt(zoomHandler->secondsToXWithOffset(pos.getStart()));
        auto end = juce::roundToInt(zoomHandler->secondsToXWithOffset(pos.getEnd()));

        // a selection dragged out to the left keeps its start on the right:
        // the view scrolls during the drag, and the drag goes on from here
        if (dragStartPos.getX() > dragEndPos.getX())
            std::swap(start, end);

        dragStartPos.setX(start);
        dragEndPos.setX(end);
        createRectangleAndSetBonds();
    }
}

void RegionSelector::updateMouseZone (const juce::MouseEvent& e)
{
    
    switch (getDragMode(e.getPosition().getX())) {
        case RegionSelector::leftEdge:
            setMouseCursor (MouseCursor::LeftEdgeResizeCursor);
            break;
        case RegionSelector::rightEdge:
            setMouseCursor (MouseCursor::RightEdgeResizeCursor);
            break;
        case RegionSelector::middleEdge:
            setMouseCursor (MouseCursor::DraggingHandCursor);
            break;
        default:
            break;
    }
}

const RegionSelector::Edge RegionSelector::getDragMode(int x) const
{
    if (x < borderSize)
    {
        return RegionSelector::leftEdge;
    }
    else if (getWidth() - x < borderSize)
    {
        return RegionSelector::rightEdge;
    }
    else
    {
        return RegionSelector::middleEdge;
    }
}
