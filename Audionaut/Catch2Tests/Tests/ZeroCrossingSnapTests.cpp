//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#include <catch2/catch_approx.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/catch_test_macros.hpp>

#include "Engine/Group/AudioRegionAdapter.h"
#include "Engine/Group/AudioTrack.h"
#include "Engine/Group/AudioTrackContainer.h"
#include "Engine/PlayList/PlayListContainer.h"
#include "Engine/PlayList/PlayListItem.h"
#include "Engine/PlayList/ZeroCrossingSnap.h"
#include "Engine/Region/AudioRegion.h"

#include "TestEngine.h"
#include "TestUtils.h"

// Edit > Snap to Zero Crossings: the search for the best cut in a window
// (ZeroCrossing::findBestCut, on plain vectors) and the clip edit built on
// it (snapClipsToZeroCrossings), which trims the edges of unstretched clips
// as one undo step and leaves the audio where it is on the timeline.

using namespace audium;

namespace {

/// A sine of 100 samples per cycle, half a sample off the grid: sample n is
/// negative just before every multiple of 100 and positive from it on, so
/// the rising crossings are cuts at 0, 100, 200, ... and the falling ones
/// at 50, 150, ...
float gridSine(int n)
{
    return static_cast<float>(std::sin(juce::MathConstants<double>::twoPi * (n + 0.5) / 100.0));
}

constexpr int halfWindow = 220;

/// The window findBestCut takes for an edge at sample @p centre: the sample
/// before the first candidate, then one per candidate.
std::vector<float> windowAround(int centre, float gain = 1.0f)
{
    std::vector<float> samples;
    for (auto n = centre - halfWindow - 1; n < centre + halfWindow; ++n)
        samples.push_back(gain * gridSine(n));
    return samples;
}

/// The source sample a candidate index of windowAround() cuts at.
int sampleOfCandidate(int centre, int candidate)
{
    return centre - halfWindow + candidate;
}

/// A 2 s stereo file at 44.1 kHz: silence on the left, a 440 Hz sine on
/// the right.
juce::File createSilenceAndSineStereoFile()
{
    const auto sampleRate = 44100.0;
    auto file = testOutputDirectory().getChildFile("zero-crossing-stereo.wav");
    file.deleteFile();

    std::unique_ptr<juce::OutputStream> stream(file.createOutputStream());
    REQUIRE(stream != nullptr);

    juce::WavAudioFormat wav;
    auto options = juce::AudioFormatWriter::Options{}.withSampleRate(sampleRate)
        .withNumChannels(2)
        .withBitsPerSample(32)
        .withSampleFormat(juce::AudioFormatWriterOptions::SampleFormat::floatingPoint);
    auto writer = wav.createWriterFor(stream, options);
    REQUIRE(writer != nullptr);

    juce::AudioBuffer<float> buffer(2, static_cast<int>(2.0 * sampleRate));
    buffer.clear();
    for (auto s = 0; s < buffer.getNumSamples(); ++s)
        buffer.setSample(1, s, static_cast<float>(std::sin(juce::MathConstants<double>::twoPi * 440.0 * s / sampleRate)));

    REQUIRE(writer->writeFromAudioSampleBuffer(buffer, 0, buffer.getNumSamples()));
    writer.reset();
    return file;
}

struct Fixture {
    TestEngine engine;
    juce::AudioBuffer<float> source;
    double sourceRate;

    explicit Fixture(const juce::File& audioFile, double fileSampleRate = 44100.0)
        : source(audioFileToAudioBuffer(audioFile)), sourceRate(fileSampleRate)
    {
        REQUIRE(audioFile.existsAsFile());
        REQUIRE(engine.open(audioFile));
        REQUIRE(item() != nullptr);
        undoManager()->beginNewTransaction();
    }

    std::shared_ptr<PlayListContainer> playList() const { return engine.track(0)->getPlayListContainer(); }
    std::shared_ptr<PlayListItem> item(int index = 0) const { return playList()->getPlayListItem(index); }
    std::shared_ptr<juce::UndoManager> undoManager() const { return engine->getUndoManager(); }

    int snap(const std::vector<std::shared_ptr<PlayListItem>>& items) const
    {
        return snapClipsToZeroCrossings(*engine.tracks(), items);
    }

    /// The source sample index an edge lies on; fails when it is off the grid.
    int sampleIndex(double seconds) const
    {
        const auto index = seconds * sourceRate;
        REQUIRE(std::abs(index - std::round(index)) < 1.0e-6);
        return static_cast<int>(std::round(index));
    }

    /// A cut at sample @p index of @p channel is an upward crossing: the
    /// sample before is not above zero, the sample itself is not below it
    /// and at most one sample step of a 440 Hz sine away from it.
    void requireRisingCrossing(int index, int channel = 0) const
    {
        REQUIRE(index > 0);
        REQUIRE(index < source.getNumSamples());
        REQUIRE(source.getSample(channel, index - 1) <= 1.0e-6f);
        REQUIRE(source.getSample(channel, index) >= -1.0e-6f);
        REQUIRE(source.getSample(channel, index) <= 0.07f);
    }
};

} // namespace

SCENARIO("the best cut in a window is the nearest upward zero crossing", "[engine][zerocrossing]")
{
    GIVEN("one channel and an edge 30 samples after an upward crossing")
    {
        const auto centre = 1030;
        const auto best = ZeroCrossing::findBestCut({ windowAround(centre) }, halfWindow, halfWindow);

        THEN("the cut is that crossing, not the equally good ones further away")
        {
            REQUIRE(best.has_value());
            REQUIRE(sampleOfCandidate(centre, *best) == 1000);
        }
    }

    GIVEN("an edge 10 samples before a downward and 40 after an upward crossing")
    {
        const auto centre = 1040;
        const auto best = ZeroCrossing::findBestCut({ windowAround(centre) }, halfWindow, halfWindow);

        THEN("the upward crossing wins although it is further away")
        {
            REQUIRE(best.has_value());
            REQUIRE(sampleOfCandidate(centre, *best) == 1000);
        }
    }

    GIVEN("an edge that already sits on an upward crossing")
    {
        const auto centre = 1000;
        const auto best = ZeroCrossing::findBestCut({ windowAround(centre) }, halfWindow, halfWindow);

        THEN("the cut is the edge itself")
        {
            REQUIRE(best.has_value());
            REQUIRE(*best == halfWindow);
        }
    }

    GIVEN("two channels in opposite phase")
    {
        const auto centre = 1030;
        const auto best = ZeroCrossing::findBestCut({ windowAround(centre), windowAround(centre, -1.0f) },
                                                    halfWindow, halfWindow);

        THEN("there is one cut for both: the nearest crossing, upward for one channel and downward for the other")
        {
            REQUIRE(best.has_value());
            REQUIRE(sampleOfCandidate(centre, *best) == 1050);
        }
    }

    GIVEN("digital silence")
    {
        const std::vector<float> silence(static_cast<size_t>(2 * halfWindow + 1), 0.0f);
        const auto best = ZeroCrossing::findBestCut({ silence }, halfWindow, halfWindow);

        THEN("every cut is clean and the edge stays where it is")
        {
            REQUIRE(best.has_value());
            REQUIRE(*best == halfWindow);
        }
    }

    GIVEN("a signal that never crosses zero")
    {
        const std::vector<float> dc(static_cast<size_t>(2 * halfWindow + 1), 0.9f);

        THEN("there is no cut, with one channel or with two")
        {
            REQUIRE_FALSE(ZeroCrossing::findBestCut({ dc }, halfWindow, halfWindow).has_value());
            REQUIRE_FALSE(ZeroCrossing::findBestCut({ dc, dc }, halfWindow, halfWindow).has_value());
        }
    }

    GIVEN("no channels, or no candidates")
    {
        THEN("there is no cut")
        {
            REQUIRE_FALSE(ZeroCrossing::findBestCut({}, 0, halfWindow).has_value());
            REQUIRE_FALSE(ZeroCrossing::findBestCut({ { 0.0f } }, 0, halfWindow).has_value());
        }
    }
}

SCENARIO("snapping a clip moves both edges to upward zero crossings", "[engine][zerocrossing]")
{
    GIVEN("a clip of a 440 Hz sine, trimmed to edges off the crossings")
    {
        Fixture fixture(createSineAudioFile(440.0, 2.0));
        auto item = fixture.item();

        const juce::Range<double> trimmed(0.3003, 1.7001);
        item->setRegionData(trimmed, seconds);
        item->setAbsolutePosition(1.0, seconds);

        const auto undoableBefore = fixture.undoManager()->canUndo();
        REQUIRE(canSnapToZeroCrossings(*item));

        WHEN("the clip is snapped")
        {
            REQUIRE(fixture.snap({ item }) == 1);
            const auto snapped = item->getRegionData(seconds);

            THEN("both edges moved, by less than half the window, onto upward crossings on the sample grid")
            {
                REQUIRE(snapped.getStart() != Catch::Approx(trimmed.getStart()).margin(1.0e-7));
                REQUIRE(snapped.getEnd() != Catch::Approx(trimmed.getEnd()).margin(1.0e-7));
                REQUIRE(std::abs(snapped.getStart() - trimmed.getStart()) <= ZeroCrossing::windowSeconds / 2.0);
                REQUIRE(std::abs(snapped.getEnd() - trimmed.getEnd()) <= ZeroCrossing::windowSeconds / 2.0);

                fixture.requireRisingCrossing(fixture.sampleIndex(snapped.getStart()));
                fixture.requireRisingCrossing(fixture.sampleIndex(snapped.getEnd()));
            }

            THEN("the audio stays where it was on the timeline")
            {
                REQUIRE(item->getAbsolutePosition(seconds)
                        == Catch::Approx(1.0 + snapped.getStart() - trimmed.getStart()).margin(1.0e-9));
            }

            THEN("one undo takes both edges back and redo snaps them again")
            {
                REQUIRE(fixture.undoManager()->undo());
                REQUIRE(item->getRegionData(seconds).getStart() == Catch::Approx(trimmed.getStart()).margin(1.0e-9));
                REQUIRE(item->getRegionData(seconds).getEnd() == Catch::Approx(trimmed.getEnd()).margin(1.0e-9));
                REQUIRE(item->getAbsolutePosition(seconds) == Catch::Approx(1.0).margin(1.0e-9));
                REQUIRE(fixture.undoManager()->canUndo() == undoableBefore);

                REQUIRE(fixture.undoManager()->redo());
                REQUIRE(item->getRegionData(seconds).getStart() == Catch::Approx(snapped.getStart()).margin(1.0e-9));
                REQUIRE(item->getRegionData(seconds).getEnd() == Catch::Approx(snapped.getEnd()).margin(1.0e-9));
            }

            THEN("a clip already on its crossings is left alone, without an undo step")
            {
                // the first snap may not have picked the cut a search from
                // the new position prefers; from the second on nothing moves
                fixture.snap({ item });
                const auto settled = item->getRegionData(seconds);
                fixture.undoManager()->clearUndoHistory();

                REQUIRE(fixture.snap({ item }) == 0);
                REQUIRE(item->getRegionData(seconds) == settled);
                REQUIRE_FALSE(fixture.undoManager()->canUndo());
            }
        }
    }

    GIVEN("a clip at the start of the timeline whose nearest crossing lies before its start edge")
    {
        Fixture fixture(createSineAudioFile(440.0, 2.0));
        auto item = fixture.item();

        // 13 samples after an upward crossing: unlimited, the start would
        // move outwards and the clip with it, to before zero
        const juce::Range<double> trimmed(0.3003, 1.7001);
        item->setRegionData(trimmed, seconds);

        const auto position = GENERATE(0.0, 0.0001);
        item->setAbsolutePosition(position, seconds);

        WHEN("the clip is snapped")
        {
            REQUIRE(fixture.snap({ item }) == 1);
            const auto snapped = item->getRegionData(seconds);

            THEN("the start moves outwards no further than the timeline goes, and the audio stays where it was")
            {
                REQUIRE(snapped.getStart() >= trimmed.getStart() - position - 1.0e-9);
                REQUIRE(item->getAbsolutePosition(seconds) >= 0.0);
                REQUIRE(item->getAbsolutePosition(seconds)
                        == Catch::Approx(position + snapped.getStart() - trimmed.getStart()).margin(1.0e-9));
            }
        }
    }

    GIVEN("a clip of a file at 48 kHz")
    {
        Fixture fixture(createSineAudioFile(440.0, 2.0, 0.0, 48000.0), 48000.0);
        auto item = fixture.item();
        item->setRegionData({ 0.3003, 1.7001 }, seconds);

        WHEN("the clip is snapped")
        {
            REQUIRE(fixture.snap({ item }) == 1);

            THEN("the edges lie on that file's sample grid")
            {
                const auto snapped = item->getRegionData(seconds);
                fixture.requireRisingCrossing(fixture.sampleIndex(snapped.getStart()));
                fixture.requireRisingCrossing(fixture.sampleIndex(snapped.getEnd()));
            }
        }
    }

    GIVEN("a stereo clip with silence on the left and a sine on the right")
    {
        Fixture fixture(createSilenceAndSineStereoFile());
        auto item = fixture.item();
        item->setRegionData({ 0.3003, 1.7001 }, seconds);

        WHEN("the clip is snapped")
        {
            REQUIRE(fixture.snap({ item }) == 1);

            THEN("the right channel's crossings decide")
            {
                const auto snapped = item->getRegionData(seconds);
                fixture.requireRisingCrossing(fixture.sampleIndex(snapped.getStart()), 1);
                fixture.requireRisingCrossing(fixture.sampleIndex(snapped.getEnd()), 1);
            }
        }
    }
}

SCENARIO("clips without a usable zero crossing are not snapped", "[engine][zerocrossing]")
{
    GIVEN("a clip of constant DC")
    {
        Fixture fixture(generateDcOffsetAudioFile(2.0));
        auto item = fixture.item();

        const juce::Range<double> trimmed(0.5, 1.5);
        item->setRegionData(trimmed, seconds);
        const auto positionBefore = item->getAbsolutePosition(seconds);
        const auto undoableBefore = fixture.undoManager()->canUndo();

        THEN("it is eligible, but nothing moves and there is no undo step")
        {
            REQUIRE(canSnapToZeroCrossings(*item));
            REQUIRE(fixture.snap({ item }) == 0);
            REQUIRE(item->getRegionData(seconds) == trimmed);
            REQUIRE(item->getAbsolutePosition(seconds) == positionBefore);
            REQUIRE(fixture.undoManager()->canUndo() == undoableBefore);
        }
    }

    GIVEN("a clip shorter than the search window")
    {
        Fixture fixture(createSineAudioFile(440.0, 2.0));
        auto item = fixture.item();

        const juce::Range<double> trimmed(0.3003, 0.3003 + ZeroCrossing::windowSeconds / 2.0);
        item->setRegionData(trimmed, seconds);

        THEN("it is not eligible and stays as it is")
        {
            REQUIRE_FALSE(canSnapToZeroCrossings(*item));
            REQUIRE(fixture.snap({ item }) == 0);
            REQUIRE(item->getRegionData(seconds).getStart() == Catch::Approx(trimmed.getStart()).margin(1.0e-12));
            REQUIRE(item->getRegionData(seconds).getEnd() == Catch::Approx(trimmed.getEnd()).margin(1.0e-12));
        }
    }
}

SCENARIO("stretched clips are not snapped", "[engine][zerocrossing]")
{
    GIVEN("a clip of a sine, trimmed to edges off the crossings")
    {
        Fixture fixture(createSineAudioFile(440.0, 2.0));
        auto item = fixture.item();

        const juce::Range<double> trimmed(0.3003, 1.7001);
        item->setRegionData(trimmed, seconds);

        const auto requireUntouched = [&] {
            REQUIRE_FALSE(canSnapToZeroCrossings(*item));
            REQUIRE(fixture.snap({ item }) == 0);
            REQUIRE(item->getRegionData(seconds).getStart() == Catch::Approx(trimmed.getStart()).margin(1.0e-12));
            REQUIRE(item->getRegionData(seconds).getEnd() == Catch::Approx(trimmed.getEnd()).margin(1.0e-12));
        };

        WHEN("it plays at another speed")
        {
            item->setSpeedRatio(1.5);

            THEN("it is not eligible and stays as it is")
            {
                requireUntouched();
            }
        }

        WHEN("it is tempo-locked")
        {
            item->setTempoLocked(true);
            REQUIRE(item->isTempoLocked());

            THEN("it is not eligible and stays as it is, whatever its present ratio")
            {
                requireUntouched();
            }
        }

        WHEN("it is snapped together with an unstretched clip")
        {
            auto second = fixture.playList()->createPlayListItemAtPositionUI(item->getRegion(), 5.0, seconds);
            REQUIRE(second != nullptr);
            second->init();
            item->setSpeedRatio(1.5);

            THEN("only the unstretched clip is snapped, on a region of its own")
            {
                REQUIRE(fixture.snap({ item, second }) == 1);
                REQUIRE(item->getRegionData(seconds).getStart() == Catch::Approx(trimmed.getStart()).margin(1.0e-12));
                REQUIRE(second->getRegionData(seconds).getStart() != Catch::Approx(trimmed.getStart()).margin(1.0e-7));
            }
        }
    }
}

SCENARIO("snapping a clip leaves other clips of its region alone", "[engine][zerocrossing]")
{
    GIVEN("two clips of one region, trimmed to edges off the crossings")
    {
        Fixture fixture(createSineAudioFile(440.0, 2.0));
        auto item = fixture.item();

        auto second = fixture.playList()->createPlayListItemAtPositionUI(item->getRegion(), 5.0, seconds);
        REQUIRE(second != nullptr);
        second->init();

        const juce::Range<double> trimmed(0.3003, 1.7001);
        item->setRegionData(trimmed, seconds);
        const auto sharedRegion = item->getRegion();
        REQUIRE(second->getRegion() == sharedRegion);

        WHEN("the first is snapped")
        {
            REQUIRE(fixture.snap({ item }) == 1);

            THEN("it has a region of its own and the second clip is as it was")
            {
                REQUIRE(item->getRegion() != sharedRegion);
                REQUIRE(second->getRegion() == sharedRegion);
                REQUIRE(second->getRegionData(seconds).getStart() == Catch::Approx(trimmed.getStart()).margin(1.0e-12));
                REQUIRE(second->getRegionData(seconds).getEnd() == Catch::Approx(trimmed.getEnd()).margin(1.0e-12));
            }

            THEN("undo puts the clip back on the shared region")
            {
                REQUIRE(fixture.undoManager()->undo());
                REQUIRE(item->getRegion() == sharedRegion);
                REQUIRE(item->getRegionData(seconds).getStart() == Catch::Approx(trimmed.getStart()).margin(1.0e-12));
            }
        }
    }
}

SCENARIO("the two pieces of a split snap to the same cut", "[engine][zerocrossing]")
{
    GIVEN("a sine clip split off a crossing")
    {
        Fixture fixture(createSineAudioFile(440.0, 2.0));

        const auto splitAt = 0.7137;
        fixture.engine.tracks()->getAudioRegionAdapter().splitRegions(splitAt, seconds);
        REQUIRE(fixture.playList()->getNumItems() == 2);

        auto left = fixture.item(0);
        auto right = fixture.item(1);

        WHEN("both pieces are snapped")
        {
            REQUIRE(fixture.snap({ left, right }) == 2);

            THEN("the joint moved to an upward crossing and the pieces still meet, in the source and on the timeline")
            {
                const auto joint = right->getRegionData(seconds).getStart();
                REQUIRE(joint != Catch::Approx(splitAt).margin(1.0e-7));
                fixture.requireRisingCrossing(fixture.sampleIndex(joint));

                REQUIRE(left->getRegionData(seconds).getEnd() == Catch::Approx(joint).margin(1.0e-9));
                REQUIRE(left->getAbsolutePositionRange(seconds).getEnd()
                        == Catch::Approx(right->getAbsolutePosition(seconds)).margin(1.0e-9));
            }

            THEN("the outer edges, at the ends of the file, stay")
            {
                REQUIRE(left->getRegionData(seconds).getStart() == Catch::Approx(0.0).margin(1.0e-12));
                REQUIRE(right->getRegionData(seconds).getEnd() == Catch::Approx(2.0).margin(1.0e-9));
            }

            THEN("one undo takes both pieces back")
            {
                REQUIRE(fixture.undoManager()->undo());
                REQUIRE(left->getRegionData(seconds).getEnd() == Catch::Approx(splitAt).margin(1.0e-9));
                REQUIRE(right->getRegionData(seconds).getStart() == Catch::Approx(splitAt).margin(1.0e-9));
            }
        }
    }
}

SCENARIO("snapping the selected range moves its ends to zero crossings of the clips under them", "[engine][zerocrossing]")
{
    GIVEN("a sine clip at 1 s on the timeline and a range inside it, off the crossings")
    {
        Fixture fixture(createSineAudioFile(440.0, 2.0));
        auto item = fixture.item();
        item->setAbsolutePosition(1.0, seconds);

        auto& container = *fixture.engine.tracks();
        auto& adapter = container.getAudioRegionAdapter();

        // the clip plays source second t at 1 + t
        const juce::Range<double> selected(1.3003, 2.7001);
        adapter.setSelectedRange(selected, seconds);

        const auto regionBefore = item->getRegionData(seconds);
        const auto undoableBefore = fixture.undoManager()->canUndo();

        WHEN("the range is snapped")
        {
            REQUIRE(canSnapSelectedRangeToZeroCrossings(container));
            REQUIRE(snapSelectedRangeToZeroCrossings(container));
            const auto snapped = adapter.getSelectedRange(seconds);

            THEN("both ends moved, by less than half the window, onto upward crossings of the clip")
            {
                REQUIRE(snapped.getStart() != Catch::Approx(selected.getStart()).margin(1.0e-7));
                REQUIRE(snapped.getEnd() != Catch::Approx(selected.getEnd()).margin(1.0e-7));
                REQUIRE(std::abs(snapped.getStart() - selected.getStart()) <= ZeroCrossing::windowSeconds / 2.0);
                REQUIRE(std::abs(snapped.getEnd() - selected.getEnd()) <= ZeroCrossing::windowSeconds / 2.0);

                const auto sourceIndex = [&] (double position) {
                    return static_cast<int>(std::llround((position - 1.0) * fixture.sourceRate));
                };
                fixture.requireRisingCrossing(sourceIndex(snapped.getStart()));
                fixture.requireRisingCrossing(sourceIndex(snapped.getEnd()));
            }

            THEN("the clip is untouched and there is no undo step")
            {
                REQUIRE(item->getRegionData(seconds) == regionBefore);
                REQUIRE(item->getAbsolutePosition(seconds) == Catch::Approx(1.0).margin(1.0e-12));
                REQUIRE(fixture.undoManager()->canUndo() == undoableBefore);
            }

            THEN("a split at the snapped start cuts the clip at that crossing")
            {
                adapter.setSelectedRange({}, seconds);
                adapter.splitRegions(snapped.getStart(), seconds);
                REQUIRE(fixture.playList()->getNumItems() == 2);

                const auto cut = fixture.item(1)->getRegionData(seconds).getStart();
                fixture.requireRisingCrossing(static_cast<int>(std::llround(cut * fixture.sourceRate)));
            }
        }

        WHEN("the clip under the range is stretched")
        {
            item->setSpeedRatio(1.5);

            THEN("the range cannot be snapped and stays as it is")
            {
                REQUIRE_FALSE(canSnapSelectedRangeToZeroCrossings(container));
                REQUIRE_FALSE(snapSelectedRangeToZeroCrossings(container));
                REQUIRE(adapter.getSelectedRange(seconds).getStart() == Catch::Approx(selected.getStart()).margin(1.0e-12));
                REQUIRE(adapter.getSelectedRange(seconds).getEnd() == Catch::Approx(selected.getEnd()).margin(1.0e-12));
            }
        }

        WHEN("the range starts inside the clip and ends in the empty timeline after it")
        {
            const juce::Range<double> open(1.3003, 4.5);
            adapter.setSelectedRange(open, seconds);

            THEN("the start snaps and the end stays")
            {
                REQUIRE(snapSelectedRangeToZeroCrossings(container));
                REQUIRE(adapter.getSelectedRange(seconds).getStart() != Catch::Approx(open.getStart()).margin(1.0e-7));
                REQUIRE(adapter.getSelectedRange(seconds).getEnd() == Catch::Approx(open.getEnd()).margin(1.0e-9));
            }
        }

        WHEN("the range lies in the empty timeline")
        {
            adapter.setSelectedRange({ 4.0, 4.5 }, seconds);

            THEN("there is nothing to snap to")
            {
                REQUIRE_FALSE(canSnapSelectedRangeToZeroCrossings(container));
                REQUIRE_FALSE(snapSelectedRangeToZeroCrossings(container));
            }
        }

        WHEN("no range is selected")
        {
            adapter.setSelectedRange({}, seconds);

            THEN("there is nothing to snap")
            {
                REQUIRE_FALSE(canSnapSelectedRangeToZeroCrossings(container));
            }
        }
    }
}

SCENARIO("splitting at zero crossings cuts at the crossing nearest to where Split would cut", "[engine][zerocrossing]")
{
    GIVEN("a sine clip at 1 s on the timeline")
    {
        Fixture fixture(createSineAudioFile(440.0, 2.0));
        auto item = fixture.item();
        item->setAbsolutePosition(1.0, seconds);

        auto& container = *fixture.engine.tracks();
        auto& adapter = container.getAudioRegionAdapter();
        adapter.setSelectedRange({}, seconds);

        // the clip plays source second t at 1 + t
        const auto sourceIndex = [&] (double position) {
            return static_cast<int>(std::llround((position - 1.0) * fixture.sourceRate));
        };
        const auto undoableBefore = fixture.undoManager()->canUndo();

        WHEN("it is split at a play position off the crossings")
        {
            const auto position = 1.3003;
            REQUIRE(canSplitAtZeroCrossings(container, position));

            const auto cut = splitAtZeroCrossings(container, position);
            REQUIRE(cut.has_value());

            THEN("the cut is an upward crossing less than half the window away")
            {
                REQUIRE(*cut != Catch::Approx(position).margin(1.0e-7));
                REQUIRE(std::abs(*cut - position) <= ZeroCrossing::windowSeconds / 2.0);
                fixture.requireRisingCrossing(sourceIndex(*cut));
            }

            THEN("the two pieces meet at the cut, in the source and on the timeline")
            {
                REQUIRE(fixture.playList()->getNumItems() == 2);

                const auto left = fixture.item(0);
                const auto right = fixture.item(1);
                REQUIRE(left->getRegionData(seconds).getEnd()
                        == Catch::Approx(right->getRegionData(seconds).getStart()).margin(1.0e-9));
                REQUIRE(right->getRegionData(seconds).getStart() == Catch::Approx(*cut - 1.0).margin(1.0e-6));
                REQUIRE(right->getAbsolutePosition(seconds) == Catch::Approx(*cut).margin(1.0e-6));
                // the source sample the right piece starts playing from
                fixture.requireRisingCrossing(static_cast<int>(std::llround(right->getRegionData(seconds).getStart() * fixture.sourceRate)));
            }

            THEN("one undo takes the split back")
            {
                REQUIRE(fixture.undoManager()->undo());
                REQUIRE(fixture.playList()->getNumItems() == 1);
                REQUIRE(fixture.undoManager()->canUndo() == undoableBefore);
            }

            THEN("a second split from the cut finds nothing to split")
            {
                REQUIRE_FALSE(splitAtZeroCrossings(container, *cut).has_value());
                REQUIRE(fixture.playList()->getNumItems() == 2);
            }
        }

        WHEN("it is split with a range selected off the crossings")
        {
            const juce::Range<double> selected(1.3003, 1.7001);
            adapter.setSelectedRange(selected, seconds);
            REQUIRE(canSplitAtZeroCrossings(container, 0.0));

            const auto cut = splitAtZeroCrossings(container, 0.0);
            REQUIRE(cut.has_value());
            const auto snapped = adapter.getSelectedRange(seconds);

            THEN("the range moved onto upward crossings and the clip is cut at both")
            {
                REQUIRE(*cut == Catch::Approx(snapped.getStart()).margin(1.0e-9));
                REQUIRE(snapped.getStart() != Catch::Approx(selected.getStart()).margin(1.0e-7));
                REQUIRE(snapped.getEnd() != Catch::Approx(selected.getEnd()).margin(1.0e-7));
                fixture.requireRisingCrossing(sourceIndex(snapped.getStart()));
                fixture.requireRisingCrossing(sourceIndex(snapped.getEnd()));

                REQUIRE(fixture.playList()->getNumItems() == 3);
                REQUIRE(fixture.item(1)->getAbsolutePosition(seconds) == Catch::Approx(snapped.getStart()).margin(1.0e-6));
                REQUIRE(fixture.item(2)->getAbsolutePosition(seconds) == Catch::Approx(snapped.getEnd()).margin(1.0e-6));
                fixture.requireRisingCrossing(static_cast<int>(std::llround(fixture.item(1)->getRegionData(seconds).getStart() * fixture.sourceRate)));
                fixture.requireRisingCrossing(static_cast<int>(std::llround(fixture.item(2)->getRegionData(seconds).getStart() * fixture.sourceRate)));
            }

            THEN("one undo takes the split back")
            {
                REQUIRE(fixture.undoManager()->undo());
                REQUIRE(fixture.playList()->getNumItems() == 1);
            }
        }

        WHEN("the play position lies a few samples, and a fraction of one, inside an edge of the clip")
        {
            // 20.3 samples from the edge: the candidate that reads as the
            // edge lies 0.3 samples inside the clip
            const auto inset = 20.3 / fixture.sourceRate;
            const auto position = GENERATE_COPY(1.0 + inset, 3.0 - inset);
            REQUIRE(adapter.canSplitAnyRegionAtPosition(position, seconds));

            THEN("the crossing found is the edge itself and no sliver is split off")
            {
                REQUIRE_FALSE(splitAtZeroCrossings(container, position).has_value());
                REQUIRE(fixture.playList()->getNumItems() == 1);
                REQUIRE(fixture.undoManager()->canUndo() == undoableBefore);
            }
        }

        WHEN("a range ends a few samples, and a fraction of one, inside both edges of the clip")
        {
            const auto inset = 20.3 / fixture.sourceRate;
            adapter.setSelectedRange({ 1.0 + inset, 3.0 - inset }, seconds);
            REQUIRE(splitAtZeroCrossings(container, 0.0).has_value());

            THEN("the range lands on the clip's edges exactly and no sliver is split off")
            {
                REQUIRE(fixture.playList()->getNumItems() == 1);
                REQUIRE(adapter.getSelectedRange(clocks) == fixture.item()->getAbsolutePositionRange(clocks));
            }
        }

        WHEN("the clip is stretched")
        {
            item->setSpeedRatio(1.5);

            THEN("Split still works there, but not at zero crossings")
            {
                REQUIRE(adapter.canSplitAnyRegionAtPosition(1.3003, seconds));
                REQUIRE_FALSE(canSplitAtZeroCrossings(container, 1.3003));
                REQUIRE_FALSE(splitAtZeroCrossings(container, 1.3003).has_value());
                REQUIRE(fixture.playList()->getNumItems() == 1);
            }
        }

        WHEN("the play position lies in the empty timeline")
        {
            THEN("there is nothing to split")
            {
                REQUIRE_FALSE(canSplitAtZeroCrossings(container, 0.5));
                REQUIRE_FALSE(splitAtZeroCrossings(container, 0.5).has_value());
                REQUIRE(fixture.playList()->getNumItems() == 1);
            }
        }
    }
}
