//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#include <algorithm>
#include <cmath>

#include <JuceHeader.h>
#include "ClipFadeOverlay.h"

#include "Engine/AudiumEngine.h"
#include "Engine/Group/AudioTrack.h"
#include "Engine/Group/ResourceGroup.h"
#include "Engine/Channel/AudioChannel.h"
#include "Engine/PlayList/PlayListContainer.h"
#include "Interface/LookAndFeel/AudiumLookAndFeel.h"
#include "Engine/PlayList/PlayListItem.h"
#include "Engine/Region/AudioRegion.h"
#include "Engine/Resource/AudioResource.h"
#include "Engine/Resource/ChannelMapping.h"
#include "Interface/Handlers/ZoomHandler.h"
#include "Interface/Controls/DraggerControl.h"
#include "Interface/Components/MiddlePanel/ArrangementView/AudioTrackComponent.h"
#include "Interface/Views/FadeInOutView.h"
#include "Interface/Views/WaveFormViewBase.h"
#include "Engine/Resource/audium_AudioThumbnail.h"

using namespace juce;

ClipFadeOverlay::ClipFadeOverlay(std::shared_ptr<audium::AudioTrack> audioTrack_,
                                 std::shared_ptr<audium::AudiumEngine> audiumEngine_,
                                 std::shared_ptr<ZoomHandler> zoomHandler_) :
    audioTrack(audioTrack_),
    audiumEngine(audiumEngine_),
    zoomHandler(zoomHandler_)
{
    // transparent to the mouse itself; the lane-parented fade handles are
    // added as children and take clicks
    setInterceptsMouseClicks(false, true);
}

ClipFadeOverlay::~ClipFadeOverlay()
{
    for (auto& entry : thumbnails)
        entry.second.thumbnail->removeChangeListener(this);
}

void ClipFadeOverlay::changeListenerCallback (juce::ChangeBroadcaster*)
{
    // a ghost thumbnail finished (progressively) loading
    repaint();
}

std::shared_ptr<audium::AudioThumbnail> ClipFadeOverlay::thumbnailFor (
    const juce::String& key, const std::function<std::shared_ptr<audium::AudioThumbnail>()>& get)
{
    if (auto it = thumbnails.find(key); it != thumbnails.end()) {
        it->second.paintPass = paintPass;
        return it->second.thumbnail;
    }

    // not kept when there is none: a recording resource may gain a reader later
    auto thumbnail = get();
    if (thumbnail != nullptr) {
        thumbnail->addChangeListener(this);   // it may still be loading
        thumbnails[key] = { thumbnail, paintPass };
    }
    return thumbnail;
}

std::shared_ptr<audium::AudioThumbnail> ClipFadeOverlay::getOrCreateThumbnail(
    const std::shared_ptr<audium::AudioResource>& resource)
{
    return thumbnailFor(resource->getUrl().toString(true), [&]
    {
        return audiumEngine->getAudioResourceContainer()->getThumbnailForResource(resource);
    });
}

std::shared_ptr<audium::AudioThumbnail> ClipFadeOverlay::getOrCreateFileThumbnail (const juce::File& file)
{
    // under the key a resource of that file has
    return thumbnailFor(juce::URL(file).toString(true), [&]
    {
        return audiumEngine->getAudioResourceContainer()->getThumbnailForFile(file);
    });
}

std::vector<ClipFadeOverlay::ChannelBand> ClipFadeOverlay::channelBands(
    const std::shared_ptr<audium::ResourceGroup>& resourceGroup)
{
    std::vector<ChannelBand> bands;

    auto top = DraggerControl::draggerHeight;   // below the clip's header
    for (auto ch = 0; ch < audioTrack->getNumAudioTrackChannels(); ++ch) {

        auto channel = audioTrack->getChannel(ch);
        if (channel == nullptr)
            break;

        ChannelBand band;
        band.channel = ch;
        band.top = top;
        band.height = static_cast<int>(channel->getChannelHeight());

        if (resourceGroup != nullptr) {
            if (auto resource = resourceGroup->getAudioResourceAtChannel(ch)) {
                const auto sourceChannel = resource->getChannelMapping().getSourceChannel();
                if (sourceChannel >= 0 && sourceChannel < resource->getNumAudioFileChannels()) {
                    if (auto thumbnail = getOrCreateThumbnail(resource)) {
                        if (thumbnail->getTotalLength() > 0.0) {
                            band.resource = resource;
                            band.thumbnail = thumbnail;
                            band.sourceChannel = sourceChannel;
                        }
                    }
                }
            }
        }

        bands.push_back(std::move(band));
        top += bands.back().height;
    }

    return bands;
}

void ClipFadeOverlay::paint (juce::Graphics& g)
{
    if (audioTrack == nullptr || zoomHandler == nullptr)
        return;

    auto container = audioTrack->getPlayListContainer();
    if (container == nullptr)
        return;

    const auto visibleRange = zoomHandler->getVisibleRange();

    // the lane's laid-out clip rects are the geometry truth: deriving x from
    // a fresh clocksToX rounds differently than the integer component bounds
    // and jitters against the clips while zooming
    auto* lane = dynamic_cast<AudioTrackComponent*>(getParentComponent());

    ++paintPass;

    const auto& items = container->getPlayListItems();
    for (size_t itemIndex = 0; itemIndex < items.size(); ++itemIndex) {

        const auto& item = items[itemIndex];
        if (item == nullptr)
            continue;

        auto& dynamics = item->getDynamics();
        auto startFrac = dynamics.getFadeInStart();
        auto endFrac = dynamics.getFadeOutEnd();

        // only ramp parts outside the clip are drawn here
        if (startFrac >= 0.0 && endFrac >= 0.0)
            continue;

        auto clipRange = lane != nullptr
            ? lane->getItemXRange(static_cast<int>(itemIndex))
            : zoomHandler->clocksToX(item->getAbsolutePositionRange(audium::clocks));

        // cull against the visible range, extended by the outside ramps
        auto extended = clipRange;
        if (startFrac < 0.0)
            extended.setStart(clipRange.getStart() + startFrac * clipRange.getLength());
        if (endFrac < 0.0)
            extended.setEnd(clipRange.getEnd() - endFrac * clipRange.getLength());

        // a clip shown off its place (a preview of a drop) takes its
        // extensions with it: they are worked out where the clip is laid
        // out, as its waveform is, and drawn moved
        const auto shownOffset = lane != nullptr ? lane->getItemOffset(static_cast<int>(itemIndex)) : 0.0f;

        if (! visibleRange.isEmpty() && ! (extended + static_cast<double>(shownOffset)).intersects(visibleRange))
            continue;

        auto& caches = ghostCaches[item.get()];
        caches.paintPass = paintPass;

        juce::Graphics::ScopedSaveState state (g);
        if (shownOffset != 0.0f)
            g.addTransform(juce::AffineTransform::translation(shownOffset, 0.0f));
        paintItemExtensions(g, *item, clipRange, caches);
    }

    // drop the caches of clips this pass did not draw
    for (auto it = ghostCaches.begin(); it != ghostCaches.end();) {
        if (it->second.paintPass != paintPass)
            it = ghostCaches.erase(it);
        else
            ++it;
    }

    paintDropGhosts(g, visibleRange);
}

void ClipFadeOverlay::paintClipToCome (juce::Graphics& g,
                                       juce::Rectangle<int> body,
                                       juce::Colour colour,
                                       const juce::String& name,
                                       float opacity,
                                       juce::Range<double> visibleRange,
                                       juce::Range<double> seconds,
                                       const std::vector<ClipToComeBand>& bands)
{
    if (body.isEmpty() || opacity <= 0.0f)
        return;

    // a layer only for a clip that is fading: shown in full, the colours
    // carry all there is to its dimness
    const auto fading = opacity < 1.0f;

    juce::Graphics::ScopedSaveState state (g);
    g.reduceClipRegion(body);
    if (fading)
        g.beginTransparencyLayer(opacity);

    // the body of a clip, dimmed: it is not there yet
    g.setColour(colour.withAlpha(0.2f));
    g.fillRoundedRectangle(body.toFloat(), 3.0f);
    g.setColour(colour.withAlpha(0.5f));
    g.drawRoundedRectangle(body.toFloat().reduced(0.5f), 3.0f, 1.0f);

    g.setColour(juce::Colours::white.withAlpha(0.7f));
    g.setFont(12.0f);
    g.drawText(name,
               body.withHeight(DraggerControl::draggerHeight).reduced(4, 0),
               juce::Justification::centredLeft, true);

    // The waveform, only the part in view: the time at a pixel goes with
    // the pixel's share of the body.
    auto drawn = body;
    if (! visibleRange.isEmpty()) {
        const auto left  = jmax(body.getX(), static_cast<int>(std::floor(visibleRange.getStart())));
        const auto right = jmin(body.getRight(), static_cast<int>(std::ceil(visibleRange.getEnd())));
        drawn = drawn.withLeft(left).withRight(jmax(left, right));
    }

    const auto secondsAtX = [&] (int x)
    {
        return seconds.getStart() + seconds.getLength() * (x - body.getX()) / static_cast<double>(body.getWidth());
    };

    if (! drawn.isEmpty()) {
        for (const auto& band : bands) {

            if (band.thumbnail == nullptr || band.cache == nullptr || band.thumbnail->getTotalLength() <= 0.0)
                continue;

            // for every band: drawing one leaves another colour behind
            g.setColour(colour.withAlpha(0.7f));
            band.thumbnail->drawChannel(g,
                                        drawn.withY(body.getY() + band.top).withHeight(band.height),
                                        secondsAtX(drawn.getX()),
                                        secondsAtX(drawn.getRight()),
                                        band.sourceChannel,
                                        AudiumLookAndFeel::waveformScale,
                                        nullptr,
                                        *band.cache);
        }
    }

    if (fading)
        g.endTransparencyLayer();
}

void ClipFadeOverlay::paintDropGhosts (juce::Graphics& g, juce::Range<double> visibleRange)
{
    auto* lane = dynamic_cast<AudioTrackComponent*>(getParentComponent());

    if (lane != nullptr) {

        const auto colour = audioTrack->getViewState().getColour();

        const auto paintGhosts = [&] (const std::vector<PlayListDropGhost>& ghosts, float opacity)
        {
            if (opacity <= 0.0f)
                return;

            for (const auto& ghost : ghosts) {

                // made of a region, or of files that are none yet
                const auto ofFiles = (ghost.region == nullptr);
                if (ghost.lengthClocks <= 0.0 || (ofFiles && ghost.fileChannels.empty()))
                    continue;

                const auto xRange = zoomHandler->clocksToX(juce::Range<double>(ghost.startClocks,
                                                                               ghost.startClocks + ghost.lengthClocks));
                if (! visibleRange.isEmpty() && ! xRange.intersects(visibleRange))
                    continue;

                // whole pixels, as the clip that takes its place is laid out
                const auto body = juce::Rectangle<double>(xRange.getStart(), 0.0, xRange.getLength(), getHeight())
                                      .getSmallestIntegerContainer();

                auto resourceGroup = ofFiles ? nullptr : ghost.region->getResourceGroup();
                auto& cache = dropGhostCaches[{ ghost.region.get(),
                                                ofFiles ? ghost.fileChannels.front().file.getFullPathName() : juce::String() }];
                cache.paintPass = paintPass;

                // One band per channel of this track, each with the file the
                // region has for that channel, or none: the rows the clip will
                // have. A region of another track comes with its files and
                // their channels as they are (AudioTrack::createNewResourceGroup).
                //
                // Files take the channel rows from the first on, a row for
                // each channel of each file (AudioTrack::addAudioFiles); rows
                // the track gets for them only with the drop are not shown.
                std::vector<ClipToComeBand> bands;
                for (const auto& band : channelBands(resourceGroup)) {

                    auto thumbnail = band.thumbnail;
                    auto sourceChannel = band.sourceChannel;

                    if (ofFiles) {
                        const auto index = static_cast<size_t>(band.channel);
                        if (index >= ghost.fileChannels.size())
                            break;
                        thumbnail = getOrCreateFileThumbnail(ghost.fileChannels[index].file);
                        sourceChannel = ghost.fileChannels[index].sourceChannel;
                    }

                    if (thumbnail != nullptr)
                        bands.push_back({ band.top, band.height, thumbnail, sourceChannel, &cache.bands[band.channel] });
                }

                paintClipToCome(g, body, colour,
                                ofFiles ? ghost.name : ghost.region->getName(),
                                opacity, visibleRange,
                                ofFiles ? juce::Range<double>(0.0, ghost.fileSeconds)
                                        : ghost.region->getRegionData(audium::seconds),
                                bands);
            }
        };

        // those of a drop onto the play list, and those of a drag over
        // the lane itself
        paintGhosts(lane->getDropGhosts(), lane->getDropGhostOpacity());
        paintGhosts(lane->getDraggedGhosts(), 1.0f);
    }

    // The clip a drop goes into: its outline, and over its header what it
    // gets. Where the clip is shown, as its fade extensions are.
    if (lane != nullptr && lane->getDropTargetIndex() >= 0) {

        const auto index = lane->getDropTargetIndex();
        const auto xRange = lane->getItemXRange(index) + static_cast<double>(lane->getItemOffset(index));

        if (visibleRange.isEmpty() || xRange.intersects(visibleRange)) {

            const auto body = juce::Rectangle<double>(xRange.getStart(), 0.0, xRange.getLength(), getHeight())
                                  .getSmallestIntegerContainer();

            g.setColour(juce::Colours::white.withAlpha(0.9f));
            g.drawRoundedRectangle(body.toFloat().reduced(1.0f), 3.0f, 2.0f);

            // the line starts where the clip is in view, so it is read on
            // a clip that begins far to the left
            auto header = body.withHeight(DraggerControl::draggerHeight).reduced(2, 2);
            if (! visibleRange.isEmpty())
                header = header.withLeft(jmax(header.getX(), static_cast<int>(std::ceil(visibleRange.getStart())) + 2));

            g.setColour(juce::Colours::black.withAlpha(0.6f));
            g.fillRoundedRectangle(header.toFloat(), 2.0f);
            g.setColour(juce::Colours::white);
            g.setFont(12.0f);
            g.drawText(lane->getDropTargetLabel(), header.reduced(4, 0), juce::Justification::centredLeft, true);
        }
    }

    // drop the caches of regions this pass did not draw
    for (auto it = dropGhostCaches.begin(); it != dropGhostCaches.end();) {
        if (it->second.paintPass != paintPass)
            it = dropGhostCaches.erase(it);
        else
            ++it;
    }

    // and the thumbnails this pass drew from none of: of a clip that is out
    // of view or gone, of a region or a file that was only dragged past.
    // The engine hands the same one out again while a clip's view holds it.
    for (auto it = thumbnails.begin(); it != thumbnails.end();) {
        if (it->second.paintPass != paintPass) {
            it->second.thumbnail->removeChangeListener(this);
            it = thumbnails.erase(it);
        }
        else {
            ++it;
        }
    }
}

void ClipFadeOverlay::paintItemExtensions (juce::Graphics& g,
                                           const audium::PlayListItem& item,
                                           juce::Range<double> clipRange,
                                           GhostCaches& caches)
{
    auto& dynamics = item.getDynamics();

    auto startFrac  = static_cast<float>(dynamics.getFadeInStart());
    auto fadeInFrac = static_cast<float>(dynamics.getFadeIn());
    auto endFrac    = static_cast<float>(dynamics.getFadeOutEnd());
    auto fadeOutFrac = static_cast<float>(dynamics.getFadeOut());
    auto fadeInCurve  = static_cast<float>(dynamics.getFadeInCurve());
    auto fadeOutCurve = static_cast<float>(dynamics.getFadeOutCurve());

    auto clipX = static_cast<float>(clipRange.getStart());
    auto clipW = static_cast<float>(clipRange.getLength());
    auto clipRight = clipX + clipW;

    // ghost waveform context: the extension pulls source material from
    // outside the region window
    auto region = item.getRegion();
    auto resourceGroup = region != nullptr ? region->getResourceGroup() : nullptr;
    auto regionSeconds = region != nullptr ? region->getRegionData(audium::seconds)
                                           : juce::Range<double>();
    auto regionLenSeconds = regionSeconds.getLength();

    // The ghost shares the clip view's pixel anchoring (see
    // WaveFormViewBase::paint): the file time drawn at a timeline pixel is
    // regionStart + xToSeconds(px) - absoluteStart, and columns are whole
    // timeline pixels. Scaling by regionLength / clipW instead rounded with
    // the clip's integer width and anchored the region start to the clip's
    // integer x, so the ghost jittered against the clip's own waveform while
    // the start edge was trimmed.
    // Timeline distances are scaled by the clip's speed ratio on the way to
    // file time (a re-pitched clip covers speedRatio times as much source
    // per timeline second), matching the clip view.
    const auto absoluteStart = item.getAbsolutePosition(audium::seconds);
    const auto speedRatio    = item.getSpeedRatio();
    const auto fileTimeAtX = [&] (double timelineX)
    {
        return regionSeconds.getStart() + (zoomHandler->xToSeconds(timelineX) - absoluteStart) * speedRatio;
    };
    const auto timelineXAtFileTime = [&] (double fileTime)
    {
        return zoomHandler->secondsToX(absoluteStart + (fileTime - regionSeconds.getStart()) / speedRatio);
    };

    // the envelope tapering the ghost, in clip-local pixel space - gainAt
    // handles x outside [0, totalWidth]. Passed unconditionally: isActive()
    // is false for a zero-length ramp fully outside the clip.
    audium::WaveformEnvelope envelope;
    envelope.totalWidth       = clipW;
    envelope.fadeInWidth      = fadeInFrac * clipW;
    envelope.fadeOutWidth     = fadeOutFrac * clipW;
    envelope.fadeInStartWidth = startFrac * clipW;
    envelope.fadeOutEndWidth  = endFrac * clipW;
    envelope.fadeInCurve      = fadeInCurve;
    envelope.fadeOutCurve     = fadeOutCurve;

    auto ghostColour = audioTrack->getViewState().getColour().withAlpha(0.4f);

    // the curves are editing UI, drawn only while the clip is selected; the
    // ghost waveform always shows since it represents audible material
    auto itemSelected = item.isSelected() || item.isCrossfadePartner();

    // one continuation band per channel row, so each row's FadeInOutView
    // ramp reads as an unbroken curve across the clip edge
    for (const auto& band : channelBands(resourceGroup)) {

        const auto ch = band.channel;
        auto bandTop = static_cast<float>(band.top);
        auto bandHeight = static_cast<float>(band.height);
        auto bandBottom = bandTop + bandHeight;

        // GHOST WAVEFORM of the extended material, dimmed, under the ramps.
        // The band's resource is the one mapped to this destination channel,
        // drawn with the same source channel / gain as the clip's row view.
        if (band.thumbnail != nullptr && clipW > 0.f) {

            const auto& resource = band.resource;
            const auto& thumbnail = band.thumbnail;
            const auto sourceChannel = band.sourceChannel;

            auto gain = static_cast<float>(dynamics.getGain(ch)) * AudiumLookAndFeel::waveformScale;   // as the clip's row view draws it

            g.saveState();
            // clip-local x space, so the envelope applies
            // unchanged
            g.addTransform(AffineTransform::translation(clipX, 0.f));
            g.setColour(ghostColour);

            // fade-in extension: material before the region
            // window, ending at the clip's own left column (whose
            // file time the clip view draws from). The left column
            // is kept inside the file - negative start times leave
            // stale cache columns on the zoomed-in thumbnail path.
            if (startFrac < 0.f) {
                auto rawStart     = regionSeconds.getStart() + startFrac * regionLenSeconds;
                auto clampedStart = std::max(0.0, rawStart);
                auto leftX        = std::floor(timelineXAtFileTime(clampedStart));
                if (fileTimeAtX(leftX) < 0.0)
                    leftX += 1.0;
                auto widthPx      = static_cast<int>(std::round(clipX - leftX));
                auto startSeconds = fileTimeAtX(leftX);
                auto endSeconds   = fileTimeAtX(clipX);
                if (widthPx > 0 && endSeconds > startSeconds)
                    thumbnail->drawChannel(g,
                                           juce::Rectangle<int>(-widthPx,
                                                          static_cast<int>(bandTop),
                                                          widthPx,
                                                          static_cast<int>(bandHeight)),
                                           startSeconds,
                                           endSeconds,
                                           sourceChannel,
                                           gain,
                                           &envelope,
                                           caches.fadeIn);
            }

            // fade-out extension: material after the region
            // window, starting at the clip's right column and
            // clamped to the file end (missing material = silence
            // = simply not drawn)
            if (endFrac < 0.f) {
                auto rawEnd       = regionSeconds.getEnd() - endFrac * regionLenSeconds;
                auto clampedEnd   = std::min(resource->getFileLength(audium::seconds), rawEnd);
                auto rightX       = std::floor(timelineXAtFileTime(clampedEnd));
                auto widthPx      = static_cast<int>(std::round(rightX - clipRight));
                auto startSeconds = fileTimeAtX(clipRight);
                auto endSeconds   = fileTimeAtX(rightX);
                if (widthPx > 0 && endSeconds > startSeconds)
                    thumbnail->drawChannel(g,
                                           juce::Rectangle<int>(static_cast<int>(clipW),
                                                          static_cast<int>(bandTop),
                                                          widthPx,
                                                          static_cast<int>(bandHeight)),
                                           startSeconds,
                                           endSeconds,
                                           sourceChannel,
                                           gain,
                                           &envelope,
                                           caches.fadeOut);
            }

            g.restoreState();
        }

        // FADE IN continuation: ramp from (rampStartX, silence) rising over
        // [rampStartX, clipX]; the inside part is drawn by the row's
        // FadeInOutView
        if (startFrac < 0.f && itemSelected) {
            auto rampStartX = clipX + startFrac * clipW;
            auto rampEndX   = clipX + fadeInFrac * clipW;
            auto rampWidth  = rampEndX - rampStartX;

            // outside the clip only the curve is drawn - the attenuation
            // darkening stops at the clip edge (FadeInOutView shades the
            // inside part); the bend handle draws its own circle on top
            FadeRampGeometry ramp { rampStartX, rampWidth, false, fadeInCurve, bandBottom, bandHeight };
            auto curve = ramp.makePath(rampStartX, bandBottom, clipX, ramp.yAt(clipX));

            g.setColour(Colours::white.withAlpha(0.5f));
            g.strokePath(curve.createPathWithRoundedCorners(4), PathStrokeType(2.f));
        }

        // FADE OUT continuation: ramp falling to silence over
        // [clipRight, rampEndX]
        if (endFrac < 0.f && itemSelected) {
            auto rampStartX = clipRight - fadeOutFrac * clipW;
            auto rampEndX   = clipRight - endFrac * clipW;
            auto rampWidth  = rampEndX - rampStartX;

            // outside the clip only the curve is drawn - the attenuation
            // darkening stops at the clip edge (FadeInOutView shades the
            // inside part); the bend handle draws its own circle on top
            FadeRampGeometry ramp { rampStartX, rampWidth, true, fadeOutCurve, bandBottom, bandHeight };
            auto curve = ramp.makePath(clipRight, ramp.yAt(clipRight), rampEndX, bandBottom, false);

            g.setColour(Colours::white.withAlpha(0.5f));
            g.strokePath(curve.createPathWithRoundedCorners(4), PathStrokeType(2.f));
        }

    }
}
