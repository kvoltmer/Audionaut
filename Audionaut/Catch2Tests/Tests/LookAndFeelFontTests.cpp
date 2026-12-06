//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>
#include <JuceHeader.h>

#include "Interface/LookAndFeel/AudiumLookAndFeel.h"
#include "Interface/Controls/DraggerControl.h"
#include "Interface/Components/MiddlePanel/ChannelView/ChannelGroupHeaderComponent.h"

using namespace juce;

// Inter is embedded in BinaryData rather than installed on the system, so any
// font the platform is asked to resolve by that name comes back null. JUCE
// renames a font to its typeface's family in Font::setTypeface(), which happens
// during glyph fallback, so fonts do arrive named "Inter" at runtime. Returning
// null for those crashed the app inside TextLayout::draw.
SCENARIO ("AudiumLookAndFeel resolves every font to a real typeface", "[interface][lookandfeel][font]")
{
    const ScopedJuceInitialiser_GUI juceInit;

    AudiumLookAndFeel lookAndFeel;

    GIVEN ("the embedded Inter faces")
    {
        THEN ("each style loads")
        {
            for (const auto flags : { Font::plain, Font::bold, Font::italic,
                                      Font::FontStyleFlags (Font::bold | Font::italic) })
            {
                const Font font (FontOptions (13.0f, flags));
                const auto typeface = lookAndFeel.getTypefaceForFont (font);

                REQUIRE (typeface != nullptr);
                REQUIRE (typeface->getName() == "Inter");
            }
        }
    }

    GIVEN ("a font already named after the embedded family")
    {
        // This is the shape of font that reaches getTypefaceForFont() after
        // JUCE has applied a fallback and renamed it to the resolved family.
        THEN ("it still resolves rather than returning null")
        {
            for (const String style : { "Regular", "Bold", "Italic", "Bold Italic" })
            {
                const Font font (FontOptions {}.withName ("Inter")
                                               .withStyle (style)
                                               .withHeight (13.0f));

                const auto typeface = lookAndFeel.getTypefaceForFont (font);

                REQUIRE (typeface != nullptr);
                REQUIRE (typeface->getName() == "Inter");
                REQUIRE (typeface->getStyle() == style);
            }
        }
    }

    GIVEN ("a font naming a family we do not ship")
    {
        THEN ("resolution is delegated without returning null")
        {
            const Font font (FontOptions {}.withName (Font::getDefaultMonospacedFontName())
                                           .withHeight (13.0f));

            REQUIRE (lookAndFeel.getTypefaceForFont (font) != nullptr);
        }
    }
}

// The layout is built from hardcoded pixel insets and row heights that were
// tuned against the platform default sans. JUCE normalises a font's height to
// ascent + descent, so the embedded face occupies the same vertical box, and
// these bounds hold. If a future font swap breaks one of them the symptom is
// silently clipped text, so assert them rather than trusting inspection.
SCENARIO ("UI text fits the hardcoded layout metrics", "[interface][lookandfeel][font]")
{
    const ScopedJuceInitialiser_GUI juceInit;

    AudiumLookAndFeel lookAndFeel;
    LookAndFeel::setDefaultLookAndFeel (&lookAndFeel);

    GIVEN ("the dragger label")
    {
        THEN ("12pt text clears the 19px dragger strip at its 4px top inset")
        {
            const auto font = DraggerControl::getLabelFont();

            REQUIRE (font.getHeight() == Catch::Approx (DraggerControl::labelFontHeight));
            REQUIRE ((float) DraggerControl::labelTopInset + font.getAscent() + font.getDescent()
                       <= (float) DraggerControl::draggerHeight);
        }
    }

    GIVEN ("a channel strip track name")
    {
        THEN ("the app's own names fit the label between the fold and the menu button")
        {
            // the label's width as the header lays it out; longer, imported names ellipsise there
            const auto budget = (float) ChannelGroupHeaderComponent::nameWidth;
            const auto font = DraggerControl::getLabelFont();

            for (const String name : { "Track 1", "Track 99", "Track 128" })
                REQUIRE (GlyphArrangement::getStringWidth (font, name) <= budget);
        }
    }

    GIVEN ("the table header font")
    {
        THEN ("it fits the header row")
        {
            const Font font (AudiumLookAndFeel::getTableHeaderFontOptions());

            REQUIRE (font.getAscent() + font.getDescent() <= (float) AudiumLookAndFeel::tableHeaderHeight);
        }
    }

    GIVEN ("popup menu and alert window rows")
    {
        THEN ("their text fits the fixed row heights")
        {
            REQUIRE (lookAndFeel.getPopupMenuFont().getHeight()
                       <= (float) AudiumLookAndFeel::popupMenuItemHeight);
            REQUIRE (lookAndFeel.getAlertWindowMessageFont().getHeight()
                       <= (float) lookAndFeel.getAlertWindowButtonHeight());
        }
    }

    // The LookAndFeel destructor asserts if it is still the default one.
    LookAndFeel::setDefaultLookAndFeel (nullptr);
}

// Readouts whose digits change while the user watches them use tabular figures.
// Without them Inter's proportional digits shift the surrounding text as values
// tick over: at 13pt a ten-digit string spans 43.7px of ones but 66.5px of eights.
SCENARIO ("live numeric readouts use tabular figures", "[interface][lookandfeel][font]")
{
    const ScopedJuceInitialiser_GUI juceInit;

    AudiumLookAndFeel lookAndFeel;
    LookAndFeel::setDefaultLookAndFeel (&lookAndFeel);

    // Any two equal-length digit strings must measure the same.
    const auto digitsAreUniform = [] (const Font& font)
    {
        const auto reference = GlyphArrangement::getStringWidth (font, "1111111111");

        for (const String digits : { "0000000000", "8888888888", "1234567890" })
            if (GlyphArrangement::getStringWidth (font, digits) != Catch::Approx (reference))
                return false;

        return true;
    };

    GIVEN ("the tabular figures helper")
    {
        THEN ("it makes digit advances uniform")
        {
            REQUIRE (digitsAreUniform (Font (AudiumLookAndFeel::withTabularFigures (FontOptions (13.0f)))));
        }

        THEN ("the untreated font is proportional, so the feature is doing real work")
        {
            REQUIRE_FALSE (digitsAreUniform (Font (FontOptions (13.0f))));
        }
    }

    GIVEN ("slider text boxes, which are numeric by definition")
    {
        THEN ("both the named-font and default-size paths get tabular figures")
        {
            for (const String name : { "Tempo Slider Font 13", "unnamed slider" })
            {
                Slider slider (name);
                const std::unique_ptr<Label> label (lookAndFeel.createSliderTextBox (slider));

                REQUIRE (label != nullptr);
                REQUIRE (digitsAreUniform (label->getFont()));
            }
        }
    }

    LookAndFeel::setDefaultLookAndFeel (nullptr);
}

// Text too wide for its place keeps its start and its end, the ellipsis in the
// middle: of "Guitar DI take 12" and "Guitar DI take 13" the ends tell them apart.
SCENARIO ("Text too wide gets its ellipsis in the middle", "[interface][lookandfeel][ellipsis]")
{
    const ScopedJuceInitialiser_GUI juceInit;

    AudiumLookAndFeel lookAndFeel;
    LookAndFeel::setDefaultLookAndFeel (&lookAndFeel);

    const Font font (FontOptions (13.0f));
    const String ellipsis (CharPointer_UTF8 ("\xe2\x80\xa6"));
    const String text ("Guitar DI through the old amplifier take 12");
    const auto fullWidth = GlyphArrangement::getStringWidth (font, text);

    GIVEN ("room for the whole text")
    {
        THEN ("it stays as it is")
        {
            REQUIRE (AudiumLookAndFeel::withMiddleEllipsis (text, font, fullWidth) == text);
            REQUIRE (AudiumLookAndFeel::withMiddleEllipsis ({}, font, 0.0f).isEmpty());
        }
    }

    GIVEN ("less room than the text needs")
    {
        THEN ("the start and the end stay, as much of them as fits")
        {
            for (const auto share : { 0.9f, 0.6f, 0.4f, 0.2f })
            {
                const auto maxWidth = fullWidth * share;
                const auto shortened = AudiumLookAndFeel::withMiddleEllipsis (text, font, maxWidth);

                REQUIRE (GlyphArrangement::getStringWidth (font, shortened) <= maxWidth);

                const auto head = shortened.upToFirstOccurrenceOf (ellipsis, false, false);
                const auto tail = shortened.fromFirstOccurrenceOf (ellipsis, false, false);

                REQUIRE (shortened.contains (ellipsis));
                REQUIRE (head.isNotEmpty());
                REQUIRE (tail.isNotEmpty());
                REQUIRE (text.startsWith (head));
                REQUIRE (text.endsWith (tail));
                REQUIRE (std::abs (head.length() - tail.length()) <= 2);   // even halves, but for a dropped space
                REQUIRE (head == head.trimEnd());
                REQUIRE (tail == tail.trimStart());

                // no room left for much more: a few characters added at each end are too many
                const auto longer = text.substring (0, head.length() + 3) + ellipsis + text.getLastCharacters (tail.length() + 3);
                REQUIRE (GlyphArrangement::getStringWidth (font, longer) > maxWidth);
            }
        }
    }

    GIVEN ("room for the ellipsis and no more")
    {
        THEN ("the ellipsis alone is left")
        {
            const auto ellipsisWidth = GlyphArrangement::getStringWidth (font, ellipsis);

            REQUIRE (AudiumLookAndFeel::withMiddleEllipsis (text, font, ellipsisWidth) == ellipsis);
        }
    }

    GIVEN ("no room even for the ellipsis")
    {
        THEN ("nothing is left, so nothing is drawn beyond the place")
        {
            REQUIRE (AudiumLookAndFeel::withMiddleEllipsis (text, font, 1.0f).isEmpty());
            REQUIRE (AudiumLookAndFeel::withMiddleEllipsis (text, font, 0.0f).isEmpty());
            REQUIRE (AudiumLookAndFeel::withMiddleEllipsis (text, font, -5.0f).isEmpty());
        }
    }

    GIVEN ("a label of one line that is too narrow for its text")
    {
        const Colour textColour (Colours::white);

        Label label ({}, text);
        label.setFont (font);
        label.setColour (Label::textColourId, textColour);
        label.setColour (Label::backgroundColourId, Colours::transparentBlack);   // the text is all that is drawn
        label.setColour (Label::outlineColourId, Colours::transparentBlack);
        label.setJustificationType (Justification::centredLeft);
        label.setSize (roundToInt (fullWidth * 0.5f), 20);

        const auto textArea = label.getBorderSize().subtractedFrom (label.getLocalBounds());

        const auto snapshot = [&label] { return label.createComponentSnapshot (label.getLocalBounds(), true, 1.0f); };

        // what the label has to look like: the given text drawn in its text area
        const auto drawn = [&] (const String& line, bool endEllipsis)
        {
            Image image (Image::ARGB, label.getWidth(), label.getHeight(), true);
            Graphics g (image);
            g.setColour (textColour);
            g.setFont (font);
            g.drawText (line, textArea, Justification::centredLeft, endEllipsis);
            return image;
        };

        const auto same = [] (const Image& a, const Image& b)
        {
            if (a.getBounds() != b.getBounds())
                return false;

            for (int y = 0; y < a.getHeight(); ++y)
                for (int x = 0; x < a.getWidth(); ++x)
                    if (a.getPixelAt (x, y) != b.getPixelAt (x, y))
                        return false;
            return true;
        };

        const auto blank = Image (Image::ARGB, label.getWidth(), label.getHeight(), true);
        const auto middleCut = drawn (AudiumLookAndFeel::withMiddleEllipsis (text, font, (float) textArea.getWidth()), false);
        const auto endCut = drawn (text, true);

        REQUIRE_FALSE (same (middleCut, blank));
        REQUIRE_FALSE (same (middleCut, endCut));

        THEN ("it shows the text with the ellipsis in the middle, not cut at the end")
        {
            REQUIRE (same (snapshot(), middleCut));
        }

        WHEN ("it is a value label")
        {
            label.getProperties().set (AudiumLookAndFeel::valueLabelProperty, true);

            THEN ("its text is not cut in the middle")
            {
                const auto image = snapshot();

                REQUIRE_FALSE (same (image, blank));
                REQUIRE_FALSE (same (image, middleCut));
            }
        }
    }

    LookAndFeel::setDefaultLookAndFeel (nullptr);
}
