//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#pragma once

#include <JuceHeader.h>
#include "../JuceLibraryCode/BinaryData.h"
#include "Engine/AudiumEngine.h"
#include "Interface/Handlers/ZoomHandler.h"
#include "Interface/Controls/AudioTrackListBox.h"
#include "Engine/Group/AudioTrackContainer.h"
#include "Engine/PlayList/PlayListItem.h"

class DragZoomControl  : public juce::Component, public juce::ChangeBroadcaster
{
public:
    DragZoomControl(std::shared_ptr<AudioTrackListBox> audioTrackListBox,
                    std::shared_ptr<audium::AudiumEngine> audiumEngine,
                    std::shared_ptr<ZoomHandler> zoomHandler) :
        audioTrackListBox(audioTrackListBox),
        audiumEngine(audiumEngine),
        zoomHandler(zoomHandler)
    {
        updateFromEngine();
        

        // load svg and apply zoom cursor
        drawable = juce::Drawable::createFromImageData (BinaryData::zoomininv_svg, BinaryData::zoomininv_svgSize);
        juce::Rectangle<int> rect(0, 0, 18, 18);

        // The picture is drawn at twice the cursor's size and passed on with
        // that factor. On Windows JUCE resizes it to the monitor's cursor
        // size, 1.5 times as large at 150 % display scaling, and enlarging an
        // 18 pixel picture leaves it blurred; this way it is only ever
        // reduced up to 200 %. macOS uses the extra pixels on a Retina
        // display. On Linux JUCE reduces the picture back to 18 pixels
        // before it reaches Xcursor, which gains nothing and would blend
        // the edge pixels after the correction below instead of before it,
        // so there the picture is drawn at its final size.
       #if JUCE_LINUX || JUCE_BSD
        const auto pixelsPerPoint = 1;
       #else
        const auto pixelsPerPoint = 2;
       #endif

        const auto pixelRect = rect * pixelsPerPoint;
        cursorImage = juce::Image(Image::PixelFormat::ARGB, pixelRect.getWidth(), pixelRect.getHeight(), true);
        {
            auto g = juce::Graphics(cursorImage);
            drawable->drawWithin(g, pixelRect.toFloat(), RectanglePlacement::centred, 1.f);
        }

       #if JUCE_LINUX || JUCE_BSD
        // Xcursor expects premultiplied ARGB, but JUCE hands it the straight
        // colour of each pixel, which turns every antialiased edge pixel into
        // a much too bright one. Scaling the colour by its alpha here makes
        // the values JUCE passes on the premultiplied ones.
        for (int y = 0; y < cursorImage.getHeight(); ++y)
        {
            for (int x = 0; x < cursorImage.getWidth(); ++x)
            {
                const auto c = cursorImage.getPixelAt (x, y);
                const auto a = c.getFloatAlpha();
                cursorImage.setPixelAt (x, y, juce::Colour ((juce::uint8) juce::roundToInt (c.getRed()   * a),
                                                            (juce::uint8) juce::roundToInt (c.getGreen() * a),
                                                            (juce::uint8) juce::roundToInt (c.getBlue()  * a),
                                                            c.getAlpha()));
            }
        }
       #endif

        // The hotspot is the top left corner of the magnifier, the place the
        // arrow has its tip, so the picture stays where the arrow was when
        // one cursor replaces the other. The glyph and its outline start
        // 36.5 units into the svg's 256.
        const auto hotspot = juce::roundToInt (rect.getWidth() * 36.5f / 256.0f);
        zoomCursor = juce::MouseCursor(cursorImage, hotspot, hotspot, (float) pixelsPerPoint);
        
    }

    ~DragZoomControl() override
    {
    }

    void paint (juce::Graphics& g) override
    {
        g.setColour (juce::Colours::white);
        g.drawRect (visibleRectangle, 1.f);
    }
    

    void resized() override
    {
        updateFromEngine();
    }
    
    void updateFromEngine()
    {
        auto bounds = getLocalBounds().toFloat();
        
        auto contentWidth = zoomHandler->getContentWidth();
        jassert(contentWidth > 0.0);
        auto visibleRange = zoomHandler->getVisibleRange();
        
        auto x = (visibleRange.getStart() / contentWidth) * bounds.getWidth();
        auto y = bounds.getY();
        auto w = (visibleRange.getLength() / contentWidth) * bounds.getWidth();
        
        w = std::min((float)w, bounds.getWidth());
        w = std::max((float)w, 10.f);
        
        auto h = bounds.getHeight();
        
        visibleRectangle = juce::Rectangle<float> (x, y, w, h).reduced (1.f, 2.f);
        repaint();
    }
    
    
    
    void mouseDown (const juce::MouseEvent& e) override
    {
        // set follow transport off
        followTransportWasActive = audiumEngine->getPlayListScheduler()->getFollowTransport();
        audiumEngine->getPlayListScheduler()->setFollowTransport(false);
        
        mouseDownFactor = zoomHandler->getZoomFactor();
        mouseDrag(e);
    }

    void mouseDrag (const juce::MouseEvent& e) override
    {
        // zoom in - zoom out
        auto newFactor = mouseDownFactor;
        auto f = 0.0;
        auto y = static_cast<double>(e.getOffsetFromDragStart().getY());
        if (std::abs(y) >= 2.0)
        {
            if (y > 0.0)
            {
                // eg: with 50 pixel distance the zoom will double
                f = std::pow(2.0, y * 0.02);
            }
            else
            {
                f = std::pow(0.5, std::abs(y) * 0.02);
            }
            
            newFactor = mouseDownFactor * f;
        }

        // deliberately NOT applied here: the factor takes effect in the
        // change listener together with the content resize and re-centring.
        // Applied synchronously, any paint before the (async, coalesced)
        // change message - the playhead timer guarantees them - would render
        // the grid and ruler with the new zoom against the old scroll,
        // misplacing them for a frame per zoom step (visible jitter).
        targetZoomFactor = newFactor;

        // where the visible range should end up centred, as a fraction of the
        // content width - the change listener applies it after resizing the
        // content, since the centring needs the new content width in place
        targetCenterFraction = e.position.getX() / getLocalBounds().toFloat().getWidth();

        // asynchronous and coalesced: a pending change message swallows
        // further ones, so a burst of drag events causes one content rebuild
        // per message-loop pass instead of one per event
        sendChangeMessage();
    }

    double getTargetCenterFraction() const noexcept { return targetCenterFraction; }
    double getTargetZoomFactor() const noexcept { return targetZoomFactor; }

    void mouseUp (const juce::MouseEvent& e) override
    {
        updateFromEngine();
        
        // reactivate
        audiumEngine->getPlayListScheduler()->setFollowTransport(followTransportWasActive);
    }

    void mouseMove (const juce::MouseEvent& e) override
    {
        setMouseCursor (zoomCursor);
    }

private:
    juce::Rectangle<float>                      visibleRectangle;
    std::shared_ptr<AudioTrackListBox>          audioTrackListBox;
    std::shared_ptr<audium::AudiumEngine>               audiumEngine;
    std::shared_ptr<ZoomHandler>                zoomHandler;
    
    double mouseDownFactor = 1.0;
    double targetZoomFactor = 1.0;

    double targetCenterFraction = 0.5;
    
    // cursor stuff:
    juce::MouseCursor zoomCursor;
    std::unique_ptr<juce::Drawable> drawable;
    juce::Image cursorImage;
    
    // follow transport conflics with the drag zoom control
    bool followTransportWasActive;
    
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (DragZoomControl)
};
