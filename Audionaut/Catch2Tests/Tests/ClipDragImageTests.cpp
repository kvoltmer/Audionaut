//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#include <catch2/catch_test_macros.hpp>
#include <JuceHeader.h>

#include "Interface/Controls/DraggerControl.h"

using namespace juce;

namespace
{
    /// Stands in for a clip: filled edge to edge, and counts how much of it was asked to paint.
    struct FilledComponent final : public Component
    {
        void paint (Graphics& g) override
        {
            widestPaint = jmax (widestPaint, g.getClipBounds().getWidth());
            g.fillAll (Colours::red);
        }

        int widestPaint = 0;
    };
}

// A clip dragged to another track is shown as a picture under the mouse. JUCE's
// own picture is of the whole component at twice its size: for a clip of some
// minutes that is hundreds of megabytes, too wide for Direct2D, and in the
// software renderer it falls back to, wider than the stack has room for - the
// crash of #343.
SCENARIO ("the picture of a dragged clip does not grow with the clip", "[interface][arrangement][drag]")
{
    const ScopedJuceInitialiser_GUI juceInit;

    const auto reach = DraggerControl::dragImageReach;

    GIVEN ("a clip a quarter of an hour wide at the default zoom")
    {
        FilledComponent clip;
        clip.setSize (135000, 170);

        WHEN ("it is grabbed in its middle")
        {
            const auto dragImage = DraggerControl::createDragImage (clip, { 60000, 10 });

            THEN ("the picture is of the part around the mouse only")
            {
                const auto bounds = dragImage.image.getScaledBounds();
                REQUIRE (bounds.getWidth() == 2.0 * reach);
                REQUIRE (bounds.getHeight() == 170.0);
                REQUIRE (dragImage.image.getImage().getWidth() == 4 * reach);
                REQUIRE (clip.widestPaint <= 2 * reach);
            }

            THEN ("the point grabbed is under the mouse, and opaque enough to see")
            {
                REQUIRE (dragImage.offsetFromMouse == Point<int> (-reach, -10));
                const auto image = dragImage.image.getImage();
                REQUIRE (image.getPixelAt (2 * reach, 20).getAlpha() > 100);
            }

            THEN ("it has faded out where it ends")
            {
                const auto image = dragImage.image.getImage();
                REQUIRE (image.getPixelAt (2, 20).getAlpha() < 10);
                REQUIRE (image.getPixelAt (image.getWidth() - 3, 20).getAlpha() < 10);
            }
        }

        WHEN ("it is grabbed near its start")
        {
            const auto dragImage = DraggerControl::createDragImage (clip, { 30, 10 });

            THEN ("the picture starts where the clip does")
            {
                REQUIRE (dragImage.image.getScaledBounds().getWidth() == 30.0 + reach);
                REQUIRE (dragImage.offsetFromMouse == Point<int> (-30, -10));
            }
        }
    }

    GIVEN ("a short clip")
    {
        FilledComponent clip;
        clip.setSize (300, 170);

        THEN ("the picture is of all of it")
        {
            const auto dragImage = DraggerControl::createDragImage (clip, { 50, 10 });
            REQUIRE (dragImage.image.getScaledBounds().getWidth() == 300.0);
            REQUIRE (dragImage.image.getScaledBounds().getHeight() == 170.0);
            REQUIRE (dragImage.offsetFromMouse == Point<int> (-50, -10));
        }

        THEN ("a point outside it is taken to its nearest edge")
        {
            const auto dragImage = DraggerControl::createDragImage (clip, { 900, -40 });
            REQUIRE (dragImage.image.getScaledBounds().getWidth() == 300.0);
            REQUIRE (dragImage.offsetFromMouse.y == 0);
        }
    }

    GIVEN ("a clip with no size")
    {
        FilledComponent clip;

        THEN ("there is no picture, and JUCE makes its own")
        {
            REQUIRE (DraggerControl::createDragImage (clip, {}).image.getImage().isNull());
        }
    }
}
