//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#include <JuceHeader.h>
#include "AudioTrackListBox.h"

#include "Engine/Group/AudioTrack.h"
#include "Engine/Group/AudioTrackContainer.h"
#include "Engine/AudiumEngine.h"
#include "Engine/Factory/AudioTrackFactory.h"
#include "Engine/Resource/AudioResourceContainer.h"
#include "Engine/Undo/UndoableContainerAction.h"
#include "Engine/PlayList/PlayListScheduler.h"

#include "Interface/Handlers/SnapToGridHandler.h"
#include "Interface/LookAndFeel/AudiumLookAndFeel.h"
#include "Interface/Handlers/ZoomHandler.h"
#include "Interface/Components/MiddlePanel/ArrangementView/PlayListItemComponent.h"
#include "Interface/Controls/DraggerControl.h"
#include "Interface/Controls/RegionLabel.h"
#include "Interface/Models/PlayListTableListBoxItem.h"
#include "Interface/Components/MiddlePanel/ArrangementView/PlayListDropPreview.h"
#include "Interface/Views/ClipFadeOverlay.h"

#include "Engine/Group/ResourceGroup.h"
#include "Engine/Region/AudioRegion.h"
#include "Engine/Resource/AudioResource.h"
#include "Engine/Resource/ChannelMapping.h"
#include "Engine/Resource/audium_AudioThumbnail.h"
#include "Engine/Selection/SelectionManager.h"

//==============================================================================
/**
 * The tracks a drop would add at the end of the list, drawn where their
 * lanes will be: in the list's content, directly below the rows, so they
 * scroll with them. For each track one channel row for each channel it
 * will have, and in them the clips to come with their waveforms.
 */
class AudioTrackListBox::TracksToCome : public juce::Component,
                                        private juce::ChangeListener,
                                        private juce::ScrollBar::Listener,
                                        private juce::Timer
{
public:
    struct Track
    {
        std::vector<PlayListDropGhost> clips;
        juce::Colour colour;   // the one the drop will give it

        bool operator== (const Track&) const = default;
    };

    TracksToCome (std::shared_ptr<audium::AudiumEngine> audiumEngine_,
                  std::shared_ptr<ZoomHandler> zoomHandler_,
                  AudioTrackListBox& list_)
        : audiumEngine (std::move (audiumEngine_)),
          zoomHandler (std::move (zoomHandler_)),
          list (list_)
    {
        setInterceptsMouseClicks (false, false);   // the drag goes on to the list below
        list.getViewport()->getVerticalScrollBar().addListener (this);
    }

    ~TracksToCome() override
    {
        list.getViewport()->getVerticalScrollBar().removeListener (this);
        stopTimer();
        releaseThumbnails();
    }

    void show (std::vector<Track> newTracks)
    {
        stopTimer();
        waitingFor = WaitingFor::nothing;

        if (newTracks != tracks)
        {
            tracks = std::move (newTracks);
            repaint();
        }

        layOut();
        setVisible (true);
        toFront (false);
    }

    void hide()
    {
        stopTimer();
        waitingFor = WaitingFor::nothing;
        setVisible (false);
        tracks.clear();
        caches.clear();
        releaseThumbnails();

        // The room the list was given (layOut) goes shortly: a drag that
        // only moves on to the next lane has them shown again at once,
        // and the list is not laid out twice for it.
        if (list.getAdditionalSpaceAtBottom() > 0)
        {
            waitingFor = WaitingFor::roomToGo;
            startTimer (150);
        }
    }

    /// The drop is made: they stay until the list has the rows of the real
    /// tracks, which is when its rows are higher than they were. Not for
    /// long, should that never come.
    void endWhenRowsChange()
    {
        if (! isVisible())
            return;

        ticksLeft = 30;
        waitingFor = WaitingFor::rows;
        startTimerHz (30);
    }

    void paint (juce::Graphics& g) override
    {
        auto trackTop = 0;
        for (size_t index = 0; index < tracks.size(); ++index)
        {
            const auto height = headerHeight + rowsOf (tracks[index]) * rowHeight;
            paintTrack (g, static_cast<int> (index), { 0, trackTop, getWidth(), height });
            trackTop += height;
        }
    }

private:
    static constexpr int headerHeight = DraggerControl::draggerHeight;
    static constexpr int rowHeight = 100;   // of a new channel (AudioChannelData)

    void paintTrack (juce::Graphics& g, int trackIndex, juce::Rectangle<int> area)
    {
        const auto& track = tracks[static_cast<size_t> (trackIndex)];
        const auto colour = track.colour;

        // the lane, faintly, with a line where it begins and where it ends
        g.setColour (colour.withAlpha (0.06f));
        g.fillRect (area);
        g.setColour (colour.withAlpha (0.35f));
        g.fillRect (area.getX(), area.getY(), area.getWidth(), 1);
        g.fillRect (area.getX(), area.getBottom() - 1, area.getWidth(), 1);

        const auto visibleRange = zoomHandler->getVisibleRange();   // x of the content, as ours is
        auto resources = audiumEngine->getAudioResourceContainer();

        for (size_t index = 0; index < track.clips.size(); ++index)
        {
            const auto& clip = track.clips[index];
            if (clip.lengthClocks <= 0.0)
                continue;

            const auto xRange = zoomHandler->clocksToX (juce::Range<double> (clip.startClocks,
                                                                             clip.startClocks + clip.lengthClocks));
            if (! visibleRange.isEmpty() && ! xRange.intersects (visibleRange))
                continue;

            const auto body = juce::Rectangle<double> (xRange.getStart(), area.getY(), xRange.getLength(), area.getHeight())
                                  .getSmallestIntegerContainer();

            std::vector<ClipFadeOverlay::ClipToComeBand> bands;
            const auto addBand = [&] (int row, std::shared_ptr<audium::AudioThumbnail> thumbnail, int sourceChannel)
            {
                if (thumbnail != nullptr)
                    bands.push_back ({ headerHeight + row * rowHeight, rowHeight, std::move (thumbnail), sourceChannel,
                                       &caches[{ trackIndex, static_cast<int> (index), row }] });
            };

            const auto ofFiles = (clip.region == nullptr);
            if (ofFiles)
            {
                // a row for each channel of each file
                for (size_t row = 0; row < clip.fileChannels.size(); ++row)
                {
                    const auto& file = clip.fileChannels[row].file;
                    addBand (static_cast<int> (row),
                             thumbnailFor (juce::URL (file).toString (true), [&] { return resources->getThumbnailForFile (file); }),
                             clip.fileChannels[row].sourceChannel);
                }
            }
            else if (auto resourceGroup = clip.region->getResourceGroup())
            {
                // the file the region has for each channel, where it has one
                for (auto row = 0; row < rowsOf (clip); ++row)
                {
                    auto resource = resourceGroup->getAudioResourceAtChannel (row);
                    if (resource == nullptr)
                        continue;

                    const auto sourceChannel = resource->getChannelMapping().getSourceChannel();
                    if (sourceChannel < 0 || sourceChannel >= static_cast<int> (resource->getNumAudioFileChannels()))
                        continue;

                    addBand (row,
                             thumbnailFor (resource->getUrl().toString (true), [&] { return resources->getThumbnailForResource (resource); }),
                             sourceChannel);
                }
            }

            ClipFadeOverlay::paintClipToCome (g, body, colour,
                                              ofFiles ? clip.name : clip.region->getName(),
                                              1.0f, visibleRange,
                                              ofFiles ? juce::Range<double> (0.0, clip.fileSeconds)
                                                      : clip.region->getRegionData (audium::seconds),
                                              bands);
        }
    }

    /// The channels a clip brings: of files one per channel of each file,
    /// of a region those its files are mapped to. The copy a drop makes of
    /// a region keeps them (AudioTrack::createNewResourceGroup).
    static int rowsOf (const PlayListDropGhost& clip)
    {
        if (clip.region == nullptr)
            return static_cast<int> (clip.fileChannels.size());

        auto rows = 0;
        if (auto resourceGroup = clip.region->getResourceGroup())
            for (const auto& resource : resourceGroup->getAudioResources())
                rows = std::max (rows, resource->getChannelMapping().getDestinationChannel() + 1);
        return rows;
    }

    /// The channel rows of a track: as many as its clip with the most, and one at least.
    static int rowsOf (const Track& track)
    {
        auto rows = 1;
        for (const auto& clip : track.clips)
            rows = std::max (rows, rowsOf (clip));
        return rows;
    }

    /// Directly below the rows, as high as the lanes will be. The list's
    /// content ends not far below the last row: while these are shown it
    /// is given what they need beyond that, so all of them are there and
    /// the list scrolls to them.
    void layOut()
    {
        auto* content = getParentComponent();
        if (content == nullptr)
            return;

        top = list.getAllRowsHeight();

        auto height = 0;
        for (const auto& track : tracks)
            height += headerHeight + rowsOf (track) * rowHeight;

        list.setAdditionalSpaceAtBottom (std::max (height - spaceBelowRows(), spaceInView()));
        setBounds (0, top, content->getWidth(), height);
    }

    /// The room the list has below its last row by itself.
    int spaceBelowRows() const
    {
        auto* model = list.getModel();
        return model != nullptr ? model->getExtraSpaceAtBottom() : 0;
    }

    /// How much of the room the list was given is in view, as far as the
    /// list is scrolled: taking that away would move the view. None of it
    /// while the list is not scrolled at all: the view stays at the top
    /// then, however short the list gets.
    int spaceInView() const
    {
        auto* viewport = list.getViewport();
        if (viewport->getViewPositionY() <= 0)
            return 0;

        const auto viewBottom = viewport->getViewPositionY() + viewport->getMaximumVisibleHeight();
        return std::max (0, viewBottom - (list.getAllRowsHeight() + spaceBelowRows()));
    }

    std::shared_ptr<audium::AudioThumbnail> thumbnailFor (const juce::String& key,
                                                          const std::function<std::shared_ptr<audium::AudioThumbnail>()>& get)
    {
        if (auto found = thumbnails.find (key); found != thumbnails.end())
            return found->second;

        auto thumbnail = get();
        if (thumbnail != nullptr)
        {
            thumbnail->addChangeListener (this);   // it may still be loading
            thumbnails[key] = thumbnail;
        }
        return thumbnail;
    }

    void releaseThumbnails()
    {
        for (auto& entry : thumbnails)
            entry.second->removeChangeListener (this);
        thumbnails.clear();
    }

    void changeListenerCallback (juce::ChangeBroadcaster*) override
    {
        repaint();
    }

    void timerCallback() override
    {
        if (waitingFor == WaitingFor::rows)
        {
            if (list.getAllRowsHeight() != top || --ticksLeft <= 0)
                hide();
            return;
        }

        // The room the list was given goes, but not from under the view:
        // what of it is scrolled to stays until the list is scrolled back.
        const auto before = list.getAdditionalSpaceAtBottom();
        const auto left = std::min (before, spaceInView());
        list.setAdditionalSpaceAtBottom (left);

        if (left == 0)
        {
            waitingFor = WaitingFor::nothing;
            stopTimer();
        }
        else if (left < before)
        {
            startTimer (100);
        }
        else
        {
            stopTimer();   // the rest goes when the list is scrolled: scrollBarMoved()
        }
    }

    void scrollBarMoved (juce::ScrollBar*, double) override
    {
        if (waitingFor == WaitingFor::roomToGo && ! isTimerRunning())
            startTimer (100);
    }

    std::shared_ptr<audium::AudiumEngine> audiumEngine;
    std::shared_ptr<ZoomHandler> zoomHandler;
    AudioTrackListBox& list;   // its rows end where the tracks to come begin

    std::vector<Track> tracks;
    int top = 0;
    int ticksLeft = 0;
    enum class WaitingFor { nothing, rows, roomToGo };   // what the timer runs for
    WaitingFor waitingFor = WaitingFor::nothing;

    std::map<juce::String, std::shared_ptr<audium::AudioThumbnail>> thumbnails;
    std::map<std::tuple<int, int, int>, audium::AudioThumbnail::DrawCache> caches;   // by track, clip and row

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (TracksToCome)
};

//==============================================================================

AudioTrackListBox::AudioTrackListBox (std::shared_ptr<audium::AudiumEngine> audiumEngine,
                                      std::shared_ptr<ZoomHandler> zoomHandler) :
    audium::ListBox("AudioTrackListBox", nullptr),
    audiumEngine(audiumEngine),
    zoomHandler(zoomHandler)
{
    setTitle (TRANS ("Arrangement"));

    // background is transparent
    setColour(ListBox::backgroundColourId, juce::Colours::transparentBlack);
}

AudioTrackListBox::~AudioTrackListBox()
{
}

void AudioTrackListBox::showTrackToCome (std::vector<PlayListDropGhost> clips)
{
    if (clips.empty())
        hideTracksToCome();
    else
        showTracksToCome ({ std::move (clips) });
}

void AudioTrackListBox::showTracksToCome (std::vector<std::vector<PlayListDropGhost>> tracks)
{
    if (tracks.empty())
    {
        hideTracksToCome();
        return;
    }

    if (tracksToCome == nullptr)
    {
        tracksToCome = std::make_unique<TracksToCome> (audiumEngine, zoomHandler, *this);
        getViewport()->getViewedComponent()->addChildComponent (*tracksToCome);
    }

    // each in the colour the drop will give its track
    const auto colours = audiumEngine->getAudioTrackContainer()->peekNewAudioTrackColours (static_cast<int> (tracks.size()));

    std::vector<TracksToCome::Track> shown;
    for (size_t index = 0; index < tracks.size(); ++index)
        shown.push_back ({ std::move (tracks[index]), colours[index] });
    tracksToCome->show (std::move (shown));
}

void AudioTrackListBox::hideTracksToCome()
{
    if (tracksToCome != nullptr)
        tracksToCome->hide();
}

void AudioTrackListBox::keepTracksToComeUntilRowsChange()
{
    if (tracksToCome != nullptr)
        tracksToCome->endWhenRowsChange();
}

std::vector<std::vector<PlayListDropGhost>> AudioTrackListBox::tracksOfFiles (const juce::StringArray& files, double startClocks,
                                                                              bool onTracksEach)
{
    auto* dragged = DraggedAudioFiles::of (*this);
    if (dragged == nullptr)
        return {};

    // read once per drag, shared with the lanes
    auto clip = dragged->asClipAt (files, *audiumEngine->getAudioResourceContainer(), *zoomHandler, startClocks);
    if (clip.fileChannels.empty())
        return {};

    // a clip for each file: one behind the other on one track, or with
    // the command key each on a track of its own
    if (! onTracksEach)
        return { dragged->asClipsInSequenceAt (*zoomHandler, startClocks) };

    std::vector<std::vector<PlayListDropGhost>> tracks;
    for (auto& fileClip : dragged->asClipsOnTracksAt (*zoomHandler, startClocks))
        tracks.push_back ({ std::move (fileClip) });
    return tracks;
}

std::vector<std::shared_ptr<audium::AudioRegion>> AudioTrackListBox::selectedRegions() const
{
    // A new track knows none of them, so its drop keeps them as they are
    // selected (AudioTrack::getSelectedAudioRegionsById).
    std::vector<std::shared_ptr<audium::AudioRegion>> regions;
    for (const auto& object : audiumEngine->getAudioTrackContainer()->getSelectionManager()->getSelectedObjects())
        if (auto region = std::dynamic_pointer_cast<audium::AudioRegion> (object))
            regions.push_back (region);
    return regions;
}

bool AudioTrackListBox::isOverRuler (int y) const
{
    return y < AudiumLookAndFeel::transportPositionControlHeight;
}

void AudioTrackListBox::setNewGroupColour(std::shared_ptr<audium::AudioTrack> audioTrack)
{
    if (audioTrack->getViewState().getColour() == juce::Colours::pink)
    {
        audioTrack->getViewState().setColour(audiumEngine->getAudioTrackContainer()->getNewAudioTrackColour());
    }
}

void AudioTrackListBox::filesDropped (const juce::StringArray& filenames, double position, bool undo)
{
    if ( !filenames.isEmpty()) {
                
        zoomHandler->snapToGrid(position);
        
        std::function<void (std::string)> callback = [this](std::string error) {
            juce::NativeMessageBox::showMessageBoxAsync(MessageBoxIconType::WarningIcon,
                                                        "Failed to open File.",
                                                        "Failed to open: " + juce::String(error));
        };
        
        
        // the tracks to come stay until the list has the real ones' rows
        keepTracksToComeUntilRowsChange();

        // a clip each, one behind the other on one new track; with the
        // command key each on a new track of its own
        const auto added = audiumEngine->getAudioTrackContainer()->importAudioFiles(filenames, position,
                                                                                    DraggedAudioFiles::placementAsShown(*this, false),
                                                                                    callback, nullptr, undo);
        if (added == 0)
            hideTracksToCome();   // nothing came of it
    }
    else {
        hideTracksToCome();
    }

    if (auto* dragged = DraggedAudioFiles::of (*this))
        dragged->forget();

    externalDragAndDrop = false;
    repaint();
}

void AudioTrackListBox::filesDropped (const juce::StringArray& filenames, int mouseX, int mouseY)
{
    // the ruler takes no drop, as it shows none and takes none of items
    if (isOverRuler(mouseY)) {
        hideTracksToCome();
        if (auto* dragged = DraggedAudioFiles::of (*this))
            dragged->forget();
        zoomHandler->getSnapToGridHandler()->clearRange();
        externalDragAndDrop = false;
        repaint();
        return;
    }

    auto position = zoomHandler->xToClocksWithOffset(mouseX);
    filesDropped(filenames, position, true);
}

void AudioTrackListBox::fileDragEnter (const juce::StringArray& files, int x, int y)
{
    externalDragAndDrop = true;
    repaint();
}

void AudioTrackListBox::fileDragMove (const StringArray& files, int x, int y)
{
    // where the drop goes: the snapped position
    auto start = zoomHandler->xToClocksWithOffset(x);
    zoomHandler->snapToGrid(start);

    // the tracks the drop makes, with the files as their clips; none over the ruler
    // the key is asked once, so what is shown is what is taken as shown
    const auto onTracksEach = DraggedAudioFiles::onTracksEach();
    const auto overRuler = isOverRuler(y);
    auto tracks = overRuler ? std::vector<std::vector<PlayListDropGhost>>() : tracksOfFiles(files, start, onTracksEach);
    auto end = start + 0.01;
    for (const auto& clips : tracks)
        end = PlayListDropGhost::endOf(clips, end);
    showTracksToCome(std::move(tracks));

    if (auto* dragged = DraggedAudioFiles::of (*this)) {
        if (overRuler) {
            // nothing is read or shown here, so nothing to show again
            dragged->stopHovering();
        }
        else {
            dragged->whileHovering(onTracksEach, [safeThis = juce::Component::SafePointer<AudioTrackListBox>(this), files, x, y]
            {
                if (safeThis != nullptr)
                    safeThis->fileDragMove(files, x, y);
            });
        }
    }

    Range<double> rangeInClocks(start, end);
    zoomHandler->getSnapToGridHandler()->publishRange(rangeInClocks);
}

void AudioTrackListBox::fileDragExit (const juce::StringArray& files)
{
    if (auto* dragged = DraggedAudioFiles::of (*this))
        dragged->stopHovering();
    hideTracksToCome();
    externalDragAndDrop = false;
    zoomHandler->getSnapToGridHandler()->clearRange();
    repaint();
}

bool AudioTrackListBox::isInterestedInDragSource (const SourceDetails &dragSourceDetails)
{
    if (dynamic_cast<PlayListItemComponent*>(dragSourceDetails.sourceComponent.get()) != nullptr)
        return true;

    if (dynamic_cast<RegionLabel*>(dragSourceDetails.sourceComponent.get()) != nullptr)
        return true;
    
    if (dynamic_cast<PlayListTableListBoxItem*>(dragSourceDetails.sourceComponent.get()) != nullptr)
        return true;
    
    if (dynamic_cast<juce::FileTreeComponent*>(dragSourceDetails.sourceComponent.get()) != nullptr) {
        return true;
    }

    return false;
}

void AudioTrackListBox::itemDragEnter (const SourceDetails &dragSourceDetails)
{
    if (dragSourceDetails.localPosition.y < AudiumLookAndFeel::transportPositionControlHeight)
        return;
    
    externalDragAndDrop = true;
    repaint();
}

void AudioTrackListBox::itemDragMove (const SourceDetails &dragSourceDetails)
{
    if (isOverRuler(dragSourceDetails.localPosition.y)) {
        // nothing to show again here when the key changes
        if (auto* dragged = DraggedAudioFiles::of (*this))
            dragged->stopHovering();
        hideTracksToCome();
        return;
    }
    
    auto x = dragSourceDetails.localPosition.x;
    auto* source = dragSourceDetails.sourceComponent.get();

    // a clip is dragged by where it was taken hold of
    auto* playListItemComponent = dynamic_cast<PlayListItemComponent*>(source);
    if (playListItemComponent != nullptr)
        x -= playListItemComponent->getDraggerControl()->mouseDownOffset.getX();

    // where the drop goes: the snapped position
    auto start = zoomHandler->xToClocksWithOffset(x);
    zoomHandler->snapToGrid(start);

    // The track the drop makes, with what is dragged as its clips: regions
    // one behind the other, a clip or a play list row's clip as long as it
    // is on the timeline. Files may make several tracks.
    std::vector<PlayListDropGhost> clips;
    std::vector<std::vector<PlayListDropGhost>> fileTracks;
    if (dynamic_cast<RegionLabel*>(source) != nullptr) {
        clips = PlayListDropGhost::ofRegions(selectedRegions(), start);
    }
    else if (playListItemComponent != nullptr) {
        if (auto item = playListItemComponent->getPlayListItem())
            clips.push_back(PlayListDropGhost::ofItem(*item, start));
    }
    else if (auto* row = dynamic_cast<PlayListTableListBoxItem*>(source)) {
        if (auto item = row->getPlayListItem())
            clips.push_back(PlayListDropGhost::ofItem(*item, start));
    }
    else if (auto* tree = dynamic_cast<juce::FileTreeComponent*>(source)) {
        StringArray filenames;
        for (auto i = 0; i < tree->getNumSelectedFiles(); i++)
            filenames.add (tree->getSelectedFile(i).getFullPathName());
        // the key is asked once, so what is shown is what is taken as shown
        const auto onTracksEach = DraggedAudioFiles::onTracksEach();
        fileTracks = tracksOfFiles(filenames, start, onTracksEach);

        if (auto* dragged = DraggedAudioFiles::of (*this))
            dragged->whileHovering(onTracksEach, [safeThis = juce::Component::SafePointer<AudioTrackListBox>(this), dragSourceDetails]
            {
                if (safeThis != nullptr)
                    safeThis->itemDragMove(dragSourceDetails);
            });
    }

    auto end = PlayListDropGhost::endOf(clips, start + 0.01);
    for (const auto& fileClips : fileTracks)
        end = PlayListDropGhost::endOf(fileClips, end);

    if (fileTracks.empty())
        showTrackToCome(std::move(clips));
    else
        showTracksToCome(std::move(fileTracks));

    Range<double> rangeInClocks(start, end);
    zoomHandler->getSnapToGridHandler()->publishRange(rangeInClocks);
}

void AudioTrackListBox::itemDragExit (const SourceDetails &dragSourceDetails)
{
    if (auto* dragged = DraggedAudioFiles::of (*this))
        dragged->stopHovering();
    hideTracksToCome();
    externalDragAndDrop = false;
    zoomHandler->getSnapToGridHandler()->clearRange();
    repaint();
}

void AudioTrackListBox::itemDropped (const SourceDetails &dragSourceDetails)
{
    // the ruler takes no drop: the drag ends as one that left
    if (isOverRuler(dragSourceDetails.localPosition.y)) {
        if (auto* dragged = DraggedAudioFiles::of (*this))
            dragged->forget();
        itemDragExit(dragSourceDetails);
        return;
    }
    
    // undo
    auto action = std::make_unique<audium::UndoableContainerAction>(*audiumEngine->getAudioTrackContainer());
    
    auto x = dragSourceDetails.localPosition.x;
    
    // apply x offset
    if (auto playListItemComponent = dynamic_cast<PlayListItemComponent*>(dragSourceDetails.sourceComponent.get()))
        x -= playListItemComponent->getDraggerControl()->mouseDownOffset.getX();
        
    auto pos = zoomHandler->xToClocksWithOffset(x);
    zoomHandler->snapToGrid(pos);
    
    bool success = false;

    // the track to come stays until the list has the real one's row
    keepTracksToComeUntilRowsChange();
    
    if (dynamic_cast<RegionLabel*>(dragSourceDetails.sourceComponent.get()) != nullptr) {
        // no new, empty track when there is nothing to put on it
        if (! audiumEngine->getAudioTrackContainer()->getAudioRegionAdapter().getSelectedAudioRegions().empty()) {
            auto audioTrack = audiumEngine->getAudioTrackContainer()->createNewAudioTrack(juce::String());
            setNewGroupColour(audioTrack);
            success = audioTrack->dropSelectedAudioRegions(pos, audium::clocks);
        }
    }
    else if (auto playListItemComponent = dynamic_cast<PlayListItemComponent*>(dragSourceDetails.sourceComponent.get())) {
        // the clip may be gone since the drag began (an undo, an edit from
        // outside): no new, empty track then
        if (auto item = playListItemComponent->getPlayListItem()) {
            auto audioTrack = audiumEngine->getAudioTrackContainer()->createNewAudioTrack(juce::String());
            setNewGroupColour(audioTrack);
            audioTrack->dropPlayListItem(item, pos, audium::clocks);
            success = true;
        }
    }
    else if (auto playListTableListBoxItem = dynamic_cast<PlayListTableListBoxItem*>(dragSourceDetails.sourceComponent.get())) {
        if (auto item = playListTableListBoxItem->getPlayListItem()) {
            auto audioTrack = audiumEngine->getAudioTrackContainer()->createNewAudioTrack(juce::String());
            setNewGroupColour(audioTrack);
            // a new clip, as on a lane: the row's own clip stays where it is
            audioTrack->dropPlayListItem(item, pos, audium::clocks, true);
            success = true;
        }
    }
    else if (auto tree = dynamic_cast<juce::FileTreeComponent*>(dragSourceDetails.sourceComponent.get())) {
        StringArray filenames;
        for (auto i = 0; i < tree->getNumSelectedFiles(); i++) {
            filenames.add (tree->getSelectedFile(i).getFullPathName());
        }
        filesDropped(filenames, pos, false);
        success = true;
    }
    
    if (success) {
        action->storeNewState();
        auto undoManager = audiumEngine->getAudioTrackContainer()->getUndoManager();
        undoManager->perform(action.release(), "item dropped");
        undoManager->beginNewTransaction();
    }
    else {
        hideTracksToCome();   // nothing came of it
    }
    
    zoomHandler->getSnapToGridHandler()->clearRange();
    externalDragAndDrop = false;
    repaint();
}


void AudioTrackListBox::paint (juce::Graphics& g)
{
    if (externalDragAndDrop) {
        // where the rows end, as far as the list is scrolled
        const auto height = getViewport()->getY() + getAllRowsHeight() - getViewport()->getViewPositionY();
        g.setColour(findColour(audium::secondaryBackgroundColourId).brighter().withAlpha(0.5f));
        g.fillRect(0, height, getWidth(), std::max(0, getHeight() - height));
    }

    
    audium::ListBox::paint(g);
}

