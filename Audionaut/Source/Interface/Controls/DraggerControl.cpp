//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#include "Interface/Controls/DraggerControl.h"
#include "Interface/Components/MiddlePanel/ArrangementView/PlayListItemComponent.h"
#include "Engine/PlayList/PlayListItem.h"
#include "Engine/PlayList/PlayListContainer.h"
#include "Engine/Provider/TempoProvider.h"
#include "Engine/Selection/ClipOverlayTarget.h"

void DraggerControl::mouseDown (const juce::MouseEvent& e)
{
    
    currentDragMode = getDragMode(e.getPosition().getX());
    stretchDrag = (isStretchModifier(e.mods) || overlayStretchActive())
                  && (currentDragMode == leftEdge || currentDragMode == rightEdge);
    
    originalBounds = componentToDrag->getBounds();
    
    if (e.mods.isShiftDown()) {
        shiftSelect();
    }
    else if (stretchDrag) {
        // a stretch acts on the selection: make sure this clip is in it
        // without toggling anything (on Windows Ctrl doubles as Command)
        setSelected(true, !isSelected());
    }
    else {
        bool deselectOthers = !isSelected() && !e.mods.isAnyModifierKeyDown();
        setSelected(e.mods.isCommandDown() ? !isSelected() : true, deselectOthers);
    }
    auto rangeInClocks = zoomHandler->xToClocks(componentToDrag->getBounds().toDouble().getHorizontalRange());
    zoomHandler->getSnapToGridHandler()->publishRange(rangeInClocks, true);
    
    mouseDownOffset = getLocalPoint (this, e.position);
    
    autoScrollOffset = juce::Point<int>(0, 0);
    
    repaint();
}

void DraggerControl::mouseUp (const juce::MouseEvent& e)
{
    // a drag that returned to its start still has to commit: its last live
    // step may have left the clips (or their crossfades) off the start state
    if (std::abs(e.getOffsetFromDragStart().getX()) > 0 || undoableAction != nullptr) {
        auto rangeInClocks = zoomHandler->xToClocks(componentToDrag->getBounds().toDouble().getHorizontalRange());
        zoomHandler->snapToGrid(rangeInClocks);
        commitRangeToEngine(rangeInClocks);
        validateData();
        if (undoableAction != nullptr) {
            undoableAction->storeNewState();
            if (! undoableAction->isNoOp()) {
                auto transactionName = crossfaded ? "Crossfade Clips"
                                     : stretchDrag ? "Stretch Clip"
                                     : currentDragMode == middleEdge ? "Move Clip" : "Trim Clip";
                audiumEngine->getUndoManager()->perform(undoableAction.release(), transactionName);
                audiumEngine->getUndoManager()->beginNewTransaction();
            }
            undoableAction = nullptr;
        }
        endDragCommit();
        crossfaded = false;
        sendChangeMessage();
    }

    stretchDrag = false;
    zoomHandler->getSnapToGridHandler()->clearRange();
}

void DraggerControl::mouseDrag (const juce::MouseEvent& e)
{
    if (isRecording()) {
        // no dragging while recording!
        return;
    }
    
    auto container = juce::DragAndDropContainer::findParentDragContainerFor(componentToDrag);
    auto dragActive = (container != nullptr && container->isDragAndDropActive());
    auto dragVertrically = (std::abs(e.getDistanceFromDragStartY()) > 20 && std::abs(e.getDistanceFromDragStartX()) < 20);
    
    beginDragAutoRepeat(40);
    autoScrollOffset += zoomHandler->autoScroll(e);

    if (!stretchDrag &&
        (e.mods.isAltDown() || dragVertrically)) {

        if (container != nullptr) {
            // componentToDrag has PlayListItemComponent as a child.
            // see: dragger->setComponentToDrag(getParentComponent());
            for (auto* child : componentToDrag->getChildren()) {
                if (auto playListComp = dynamic_cast<PlayListItemComponent*> (child)) {
                    if (! container->isDragAndDropActive()) {
                        // a picture of our own: JUCE's is of the whole clip, however long (#343)
                        const auto grabbedAt = playListComp->getLocalPoint (e.eventComponent, e.getMouseDownPosition());
                        const auto dragImage = createDragImage (*playListComp, grabbedAt);
                        container->startDragging ("DraggerControl", playListComp, dragImage.image, false, &dragImage.offsetFromMouse);
                    }
                    break;
                }
            }
        }
    }
    else if (!dragActive)
    {
        auto distance = e.getOffsetFromDragStart() + autoScrollOffset;
        
        distance.setY(0); // drag vertically only
        if (std::abs(distance.getX()) > 0)
        {
            auto bounds = originalBounds;
            
            switch (currentDragMode) {
                case leftEdge:
                    bounds.setLeft(juce::jmin(originalBounds.getRight() - minimumWidth, originalBounds.getX() + distance.getX()));
                    break;
                case rightEdge:
                    bounds.setRight(juce::jmax(originalBounds.getX() + minimumWidth, originalBounds.getRight() + distance.getX()));
                    break;
                case middleEdge:
                    bounds += distance;
                    break;
                default:
                    jassertfalse;
                    break;
            }
            
            componentToDrag->setBounds (bounds);
            
            auto rangeInClocks = zoomHandler->xToClocks(componentToDrag->getBounds().toDouble().getHorizontalRange());
            zoomHandler->getSnapToGridHandler()->publishRange(rangeInClocks, true);
            commitRangeToEngine(rangeInClocks);
        }
    }
}

DraggerControl::DragImage DraggerControl::createDragImage (juce::Component& source, juce::Point<int> grabbedAt)
{
    const auto bounds = source.getLocalBounds();
    if (bounds.isEmpty())
        return {};

    // what JUCE's own picture shows: nothing further than the reach from the point grabbed
    const auto centre = bounds.getConstrainedPoint (grabbedAt);
    const auto area = juce::Rectangle<int> (centre.x - dragImageReach, centre.y - dragImageReach,
                                            2 * dragImageReach, 2 * dragImageReach).getIntersection (bounds);
    if (area.isEmpty())
        return {};

    const auto scaleFactor = 2.0f;
    auto image = source.createComponentSnapshot (area, true, scaleFactor).convertedToFormat (juce::Image::ARGB);
    image.multiplyAllAlphas (0.6f);

    const auto type = image.getPixelData()->createType();
    juce::Image fade (juce::Image::SingleChannel, image.getWidth(), image.getHeight(), true, *type);
    {
        juce::Graphics fadeContext (fade);

        juce::ColourGradient gradient;
        gradient.isRadial = true;
        gradient.point1 = (centre - area.getPosition()).toFloat() * scaleFactor;
        gradient.point2 = gradient.point1 + juce::Point<float> (0.0f, scaleFactor * (float) dragImageReach);
        gradient.addColour (0.0, juce::Colours::white);
        gradient.addColour (0.375, juce::Colours::white);
        gradient.addColour (1.0, juce::Colours::transparentWhite);

        fadeContext.setGradientFill (gradient);
        fadeContext.fillAll();
    }

    juce::Image composite (juce::Image::ARGB, image.getWidth(), image.getHeight(), true, *type);
    {
        juce::Graphics compositeContext (composite);
        compositeContext.reduceClipRegion (fade, {});
        compositeContext.drawImageAt (image, 0, 0);
    }

    return { juce::ScaledImage (composite, scaleFactor), area.getPosition() - centre };
}

void DraggerControl::mouseMove (const juce::MouseEvent& e)
{
    updateMouseZone (e);
}

void DraggerControl::mouseEnter (const MouseEvent& e)
{
    if (regionSelector != nullptr)
        regionSelector->setEnabled(false);
}

void DraggerControl::mouseExit (const MouseEvent& e)
{
    if (regionSelector != nullptr)
        regionSelector->setEnabled(true);
}

bool DraggerControl::keyPressed (const KeyPress& key, Component* originatingComponent)
{
    if (key.isKeyCode (KeyPress::deleteKey) || key.isKeyCode (KeyPress::backspaceKey))
    {
        audiumEngine->getAudioTrackContainer()->deleteSelectedObjects();
        return true;
    }
    else
    {
        // send update to redraw
        audiumEngine->getAudioTrackContainer()->sendActionMessage(audium::updateArrangementAction);
        return false;
    }
}

void DraggerControl::commitData(const juce::Range<double> newData, audium::TimeContextType context)
{
    // undo: snapshot the clips this drag acts on (see commitPositionData)
    // before the first change lands
    if (undoableAction == nullptr)
    {
        auto container = audiumEngine->getAudioTrackContainer();
        auto items = container->getSelectionManager()->selectedClips();

        beginDragCommit(items);
        undoableAction = std::make_unique<audium::UndoablePlayListItemAction>(*container, items);
        beforeFirstCommit();
    }
 
    commitPositionData(*positionableObject.get(), newData, context);

    crossfaded = afterPositionCommit();
}

bool DraggerControl::commitPositionData(const audium::PositionableBase &positionableBase,
                                        const juce::Range<double> newRange,
                                        const audium::TimeContextType context)
{
    // apply for all selected items
    auto selectedItems = audiumEngine->getAudioTrackContainer()->getSelectionManager()->getSelectedObjects();
    auto diff = 0.0;
    
    if (stretchDrag && (currentDragMode == leftEdge || currentDragMode == rightEdge))
    {
        // stretch: keep every clip's source window and derive the speed
        // from the dragged timeline length; all selected clips take the
        // same resulting ratio
        const auto newLength = newRange.getLength();
        const auto anchorSource = positionableBase.getRegionData(context).getLength();

        if (newLength <= 0.0 || anchorSource <= 0.0)
            return false;

        const auto ratio = anchorSource / newLength;
        auto changed = false;

        for (auto item : selectedItems) {
            if (auto playItem = dynamic_cast<audium::PlayListItem*>(item.get())) {
                const auto oldRange = playItem->getAbsolutePositionRange(context);

                // a tempo-locked clip owns no ratio: the drag edits the
                // tempo the ratio is derived from
                if (playItem->isTempoLocked())
                    playItem->setClipTempo(playItem->getPlayListContainer().getTempoProvider()->getTempo() / ratio);
                else
                    playItem->setSpeedRatio(ratio);

                // a left-edge stretch keeps the right edge anchored
                if (currentDragMode == leftEdge)
                    playItem->setAbsolutePosition(oldRange.getEnd()
                                                  - playItem->getAbsolutePositionRange(context).getLength(),
                                                  context);
                changed = true;
            }
        }

        if (changed)
            audiumEngine->getAudioTrackContainer()->sendActionMessage(audium::updateArrangementAction);

        return changed;
    }

    switch (currentDragMode)
    {
        case leftEdge:
            diff = newRange.getStart() - positionableBase.getAbsolutePosition(context);
            if (std::abs(diff) > 0.0) {
                for (auto item : selectedItems) {
                    if (auto pItem = dynamic_cast<audium::PositionableBase*>(item.get()))
                        pItem->moveAbsoluteStartPosition(diff, context);
                }
            }
            break;
        case rightEdge:
            // move timeline length (a re-pitched clip's extent differs from
            // its source window)
            diff = newRange.getLength() - positionableBase.getAbsolutePositionRange(context).getLength();
            if (std::abs(diff) > 0.0) {
                for (auto item : selectedItems) {
                    if (auto pItem = dynamic_cast<audium::PositionableBase*>(item.get()))
                        pItem->moveLength(diff, context);
                }
            }
            break;
        case middleEdge:
            // move position
            diff = newRange.getStart() - positionableBase.getAbsolutePosition(context);
            if (std::abs(diff) > 0.0) {
                for (auto item : selectedItems) {
                    if (auto pItem = dynamic_cast<audium::PositionableBase*>(item.get()))
                        pItem->moveAbsolutePosition(diff, context);
                }
            }
            break;
        default:
            break;
    }
    
    if (std::abs(diff) > 0.0)
    {
        audiumEngine->getAudioTrackContainer()->sendActionMessage(audium::updateArrangementAction);
        return true;
    }
    
    return false;
}

bool DraggerControl::overlayStretchActive() const
{
    auto target = audiumEngine->getAudioTrackContainer()->getClipOverlayTarget();

    if (! target->isActive())
        return false;

    // Only the clip the overlay is open on is in stretch mode; the loop
    // dragger and other positionables are unaffected.
    if (auto item = std::dynamic_pointer_cast<audium::PlayListItem>(positionableObject))
        return target->matches(item->getRegion()->getAudioTrack()->getId(), item->getId());

    return false;
}

void DraggerControl::setComponentToDrag(juce::Component* comp)
{
    componentToDrag = comp;
}

void DraggerControl::setPositionableObject(std::shared_ptr<audium::PositionableBase> object)
{
    positionableObject = object;
}
