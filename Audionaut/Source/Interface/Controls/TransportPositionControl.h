//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#pragma once

#include <JuceHeader.h>

#include "Engine/PlayList/PlayListScheduler.h"
#include "Engine/PlayList/TransportLoop.h"

#include "Interface/Views/TransportView.h"
#include "Interface/Controls/LoopDraggerControl.h"
#include "Interface/Controls/RectangleMarker.h"
#include "Interface/LookAndFeel/AudiumLookAndFeel.h"

class TransportPositionControl  :   public juce::Component,
                                    private juce::Timer
{
public:
    TransportPositionControl(std::shared_ptr<audium::ListBox> lb,
                             std::shared_ptr<RegionSelector> regionSelector_,
                             std::shared_ptr<ZoomHandler> zoomHandler_,
                             std::shared_ptr<audium::AudiumEngine> audiumEngine_) :
        owner(lb),
        regionSelector(regionSelector_),
        zoomHandler(zoomHandler_),
        audiumEngine(audiumEngine_)
    {
        setOpaque(true);
  

        auto gridColour = findColour (audium::gridColourId);
        
        transportView = std::make_unique<TransportView> (zoomHandler);
        addAndMakeVisible(transportView.get());

        loopRangeMarker.setFill (Colours::white.withAlpha (0.1f));
        loopRangeMarker.setStroke (Colours::white.withAlpha (0.85f), 1.f);

        addAndMakeVisible (loopRangeMarker);
        
        startPositionMarker.setFill (Colours::red.withAlpha (0.85f));
        addAndMakeVisible (startPositionMarker);
        
        mouseOverGridMarker.setFill(gridColour);
        addAndMakeVisible (mouseOverGridMarker);
        

        loopDraggerControl = std::make_unique<LoopDraggerControl>(nullptr,
                                                                  audiumEngine,
                                                                  zoomHandler,
                                                                  gridColour,
                                                                  regionSelector);
        addAndMakeVisible(loopDraggerControl.get());
        loopDraggerControl->toBack();
        
        loopDraggerControl->onDragEnd = [this] () {
            auto transportLoop = audiumEngine->getPlayListScheduler()->getTransportLoop();
            transportLoop->setLoopPositionRange(audiumEngine->getAudioTrackContainer(),
                                                loopDraggerControl->loopRangeInClocks,
                                                audium::clocks);
            updateLoopView();
            
        };
        
        startTimerHz (AudiumLookAndFeel::timerHz);
        updateLoopView();
    }

    ~TransportPositionControl() override
    {
    }

    void paint (juce::Graphics& g) override
    {
        // background
        g.fillAll(findColour(audium::backgroundColourId));
    }

    void resized() override
    {
        transportView->setBounds (getLocalBounds());

        for (auto* marker : { &loopRangeMarker, &startPositionMarker, &mouseOverGridMarker })
            marker->setBounds (getLocalBounds());

        updateLoopView();
    }
    
    void timerCallback() override
    {
        if (auto playListScheduler = audiumEngine->getPlayListScheduler()) {
            auto position = zoomHandler->clocksToX(playListScheduler->getAbsolutePosition(audium::clocks));
            auto start = zoomHandler->clocksToX(playListScheduler->getAbsoluteStartPosition(audium::clocks));
            auto height = static_cast<float>(getHeight());
            startPositionMarker.setRectangle(juce::Rectangle<float>(start - 0.75f, 0.f,
                                                                  1.5f, height));
            startPositionMarker.setVisible(std::abs(position - start) > 0.0);
            
            auto loopActive = playListScheduler->getTransportLoop()->isLoopActive();
            loopRangeMarker.setVisible(loopActive);
            loopDraggerControl->setVisible(loopActive);

            // follow loop changes made elsewhere (Loop Selection, undo) - but
            // not while the user is dragging the loop handles, the dragger
            // owns its bounds until onDragEnd commits them to the engine
            if (loopActive && ! loopDraggerControl->isMouseButtonDown (true))
                updateLoopView();
        }
            
    }
    
    void updateLoopView()
    {
        if (auto playListScheduler = audiumEngine->getPlayListScheduler()) {
            
            auto loopActive = playListScheduler->getTransportLoop()->isLoopActive();

            if (loopActive) {
            
                auto height = static_cast<float>(getHeight());
                auto loopRange = playListScheduler->getTransportLoop()->getLoopPositionRange(audium::clocks);
                auto loopX = zoomHandler->clocksToX(loopRange);
                
                juce::Rectangle<float> loopRect (loopX.getStart(), 0.f, loopX.getLength(), height);
                
                loopRangeMarker.setRectangle(loopRect);
                
                loopDraggerControl->setBounds(loopRect.toNearestInt());
            }
        }
    }
    
    
    void mouseUp (const MouseEvent& e) override
    {
        if (regionSelector->isEnabled()) {
            auto selectedRange = audiumEngine->getAudioTrackContainer()->getAudioRegionAdapter().getSelectedRange(audium::clocks);
            auto relativeEvent = e.getEventRelativeTo(owner.get());
            auto y = relativeEvent.getPosition().getY();
            
            if (selectedRange.isEmpty() ||
                y < AudiumLookAndFeel::transportPositionControlHeight) {
                
                auto x = relativeEvent.getPosition().getX();
                auto clocks = zoomHandler->xToClocksWithOffset(x);
                
                zoomHandler->snapToGrid(clocks);
                
                // set transport position
                audiumEngine->getPlayListScheduler()->setAbsoluteStartPosition(clocks, audium::clocks);
            }
        }
    }
    
    void mouseDown (const MouseEvent& e) override
    {
    }
    
    void mouseDrag (const MouseEvent& e) override
    {
    }
    
    void mouseMove (const MouseEvent& e) override
    {
        auto relativeEvent = e.getEventRelativeTo(owner.get());
        auto x = relativeEvent.getPosition().getX();
        x += zoomHandler->getVisibleRange().getStart();
        
        auto clocks = zoomHandler->xToClocks(x);
        const auto snaps = zoomHandler->snapToGrid(clocks);

        // the grid colour where a click would snap, the play position marker's white under
        // the mouse where it would not
        const auto markerX = snaps ? static_cast<float>(zoomHandler->clocksToX(clocks)) : static_cast<float>(x);

        mouseOverGridMarker.setFill(snaps ? findColour (audium::gridColourId)
                                          : juce::Colours::white.withAlpha (0.5f));
        mouseOverGridMarker.setRectangle (juce::Rectangle<float> (markerX - 0.75f, 0, 1.5f, (float) getHeight()));
        mouseOverGridMarker.setVisible(true);
    }
    
    void mouseEnter (const MouseEvent&) override
    {
        mouseOverGridMarker.setVisible(true);
    }
    void mouseExit (const MouseEvent&) override
    {
        mouseOverGridMarker.setVisible(false);
    }

private:

    std::shared_ptr<audium::ListBox> owner;
    std::shared_ptr<RegionSelector> regionSelector;
    std::shared_ptr<ZoomHandler> zoomHandler;
    std::shared_ptr<audium::AudiumEngine> audiumEngine;
    
    RectangleMarker startPositionMarker;
    RectangleMarker mouseOverGridMarker;
    RectangleMarker loopRangeMarker;
    
    std::unique_ptr<TransportView> transportView;
    std::unique_ptr<LoopDraggerControl> loopDraggerControl;
    
    int counter = 0;
    
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (TransportPositionControl)
};
