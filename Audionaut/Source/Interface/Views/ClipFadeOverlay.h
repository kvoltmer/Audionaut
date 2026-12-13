//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#pragma once

#include <map>
#include <memory>
#include <JuceHeader.h>

#include "Engine/Resource/audium_AudioThumbnail.h"

namespace audium {
class AudiumEngine;
class AudioTrack;
class AudioRegion;
class AudioResource;
class PlayListItem;
class ResourceGroup;
}

class ZoomHandler;

/**
 * Lane-wide overlay above a track's clip components. Draws the parts of a
 * clip's fade ramps that lie outside the clip rect (negative fade-in start /
 * fade-out end offsets - the fade extends the audible material), plus a
 * dimmed ghost waveform of the extended source material, which the
 * clip-local FadeInOutView cannot paint because children are clipped to
 * their parent. Also hosts the lane-parented bottom fade handles as
 * children; it is transparent to the mouse itself.
 *
 * It also draws the clips a drop would add (PlayListDropGhost, kept by the
 * lane, see AudioTrackComponent::getDropGhosts()): there is no play list
 * item to give a clip component yet.
 */
class ClipFadeOverlay : public juce::Component, public juce::ChangeListener
{
public:
    ClipFadeOverlay(std::shared_ptr<audium::AudioTrack> audioTrack,
                    std::shared_ptr<audium::AudiumEngine> audiumEngine,
                    std::shared_ptr<ZoomHandler> zoomHandler);
    ~ClipFadeOverlay() override;

    void paint (juce::Graphics&) override;

    void changeListenerCallback (juce::ChangeBroadcaster*) override;

    /// A channel row of a clip to come: where it is below the clip's top,
    /// and the audio drawn in it, from the caller's own draw cache.
    struct ClipToComeBand
    {
        int top = 0;
        int height = 0;
        std::shared_ptr<audium::AudioThumbnail> thumbnail;
        int sourceChannel = 0;
        audium::AudioThumbnail::DrawCache* cache = nullptr;
    };

    /**
     * Draws a clip that is not there yet: its body, dimmed, the name in its
     * header band and the waveform of `seconds` in each band, of which only
     * the part in `visibleRange` (x, in the coordinates of `body`) is worked
     * out. For a lane's overlay and for whoever shows a clip where there is
     * no lane (a track to come).
     */
    static void paintClipToCome (juce::Graphics& g,
                                 juce::Rectangle<int> body,
                                 juce::Colour colour,
                                 const juce::String& name,
                                 float opacity,
                                 juce::Range<double> visibleRange,
                                 juce::Range<double> seconds,
                                 const std::vector<ClipToComeBand>& bands);

private:
    // The draw caches of one clip's ghost extensions: the thumbnail is
    // shared per file, so each extension keeps its own columns. Both channel
    // rows of a side share one (a cache holds all channels of its range).
    struct GhostCaches
    {
        audium::AudioThumbnail::DrawCache fadeIn, fadeOut;
        juce::uint32 paintPass = 0;   // the last paint() that drew this clip
    };

    void paintItemExtensions (juce::Graphics& g,
                              const audium::PlayListItem& item,
                              juce::Range<double> clipRange,
                              GhostCaches& caches);

    // The clips a drop onto the play list would add, each with the region's
    // waveform; see AudioTrackComponent::setDropGhosts().
    void paintDropGhosts (juce::Graphics& g, juce::Range<double> visibleRange);

    // One draw cache per channel band: a cache is of one thumbnail, and
    // the bands of a region may each draw from another file.
    struct DropGhostCache
    {
        std::map<int, audium::AudioThumbnail::DrawCache> bands;
        juce::uint32 paintPass = 0;
    };
    // by the region, or without one by the first of the clip's files:
    // several files dragged in are a clip each
    std::map<std::pair<const audium::AudioRegion*, juce::String>, DropGhostCache> dropGhostCaches;

    // A channel row of the lane, below a clip's header, and what a region
    // has to draw in it: the file mapped to that channel. No thumbnail
    // where there is none, or nothing of it to draw yet.
    struct ChannelBand
    {
        int channel = 0;
        int top = 0;
        int height = 0;
        std::shared_ptr<audium::AudioResource> resource;
        std::shared_ptr<audium::AudioThumbnail> thumbnail;
        int sourceChannel = 0;
    };
    std::vector<ChannelBand> channelBands (const std::shared_ptr<audium::ResourceGroup>& resourceGroup);

    // Thumbnails for the dimmed waveforms, one per source file (keyed by
    // URL; the heavy data is shared through the engine's AudioThumbnailCache).
    // Each is kept while a paint pass draws from it, and no longer: one of
    // a region or file that was only dragged past does not stay.
    struct ThumbnailEntry
    {
        std::shared_ptr<audium::AudioThumbnail> thumbnail;
        juce::uint32 paintPass = 0;   // the last paint() that drew from it
    };
    std::map<juce::String, ThumbnailEntry> thumbnails;

    std::shared_ptr<audium::AudioThumbnail> thumbnailFor (
        const juce::String& key, const std::function<std::shared_ptr<audium::AudioThumbnail>()>& get);
    std::shared_ptr<audium::AudioThumbnail> getOrCreateThumbnail(
        const std::shared_ptr<audium::AudioResource>& resource);
    std::shared_ptr<audium::AudioThumbnail> getOrCreateFileThumbnail (const juce::File& file);

    std::shared_ptr<audium::AudioTrack> audioTrack;
    std::shared_ptr<audium::AudiumEngine> audiumEngine;
    std::shared_ptr<ZoomHandler> zoomHandler;

    // keyed by the clip; entries a paint pass did not draw are dropped at its
    // end, so removed clips don't accumulate (an address reused by a new clip
    // simply misses on its parameters and refills)
    std::map<const audium::PlayListItem*, GhostCaches> ghostCaches;
    juce::uint32 paintPass = 0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ClipFadeOverlay)
};
