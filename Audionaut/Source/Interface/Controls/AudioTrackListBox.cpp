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
 * The track a drop below the last track would make, drawn where its lane
 * will be: in the list's content, directly below the rows, so it scrolls
 * with them. One channel row for each channel the track will have, and in
 * them the clips to come with their waveforms.
 */
class AudioTrackListBox::TrackToCome : public juce::Component,
                                       private juce::ChangeListener,
                                       private juce::Timer
{
public:
    TrackToCome (std::shared_ptr<audium::AudiumEngine> audiumEngine_,
                 std::shared_ptr<ZoomHandler> zoomHandler_,
                 std::function<int()> rowsHeight_)
        : audiumEngine (std::move (audiumEngine_)),
          zoomHandler (std::move (zoomHandler_)),
          rowsHeight (std::move (rowsHeight_))
    {
        setInterceptsMouseClicks (false, false);   // the drag goes on to the list below
    }

    ~TrackToCome() override
    {
        stopTimer();
        releaseThumbnails();
    }

    void show (std::vector<PlayListDropGhost> newClips, juce::Colour newColour)
    {
        stopTimer();

        if (newClips != clips || newColour != colour)
        {
            clips = std::move (newClips);
            colour = newColour;
            repaint();
        }

        layOut();
        setVisible (true);
        toFront (false);
    }

    void hide()
    {
        stopTimer();
        setVisible (false);
        clips.clear();
        caches.clear();
        releaseThumbnails();
    }

    /// The drop is made: it stays until the list has the row of the real
    /// track, which is when its rows are higher than they were. Not for
    /// long, should that never come.
    void endWhenRowsChange()
    {
        if (! isVisible())
            return;

        ticksLeft = 30;
        startTimerHz (30);
    }

    void paint (juce::Graphics& g) override
    {
        const auto rows = numRows();
        if (rows == 0)
            return;

        // the lane, faintly, with a line where it begins and where it ends
        g.setColour (colour.withAlpha (0.06f));
        g.fillRect (getLocalBounds());
        g.setColour (colour.withAlpha (0.35f));
        g.fillRect (0, 0, getWidth(), 1);
        g.fillRect (0, getHeight() - 1, getWidth(), 1);

        const auto rowHeight = (getHeight() - headerHeight) / rows;
        const auto visibleRange = zoomHandler->getVisibleRange();   // x of the content, as ours is
        auto resources = audiumEngine->getAudioResourceContainer();

        for (size_t index = 0; index < clips.size(); ++index)
        {
            const auto& clip = clips[index];
            if (clip.lengthClocks <= 0.0)
                continue;

            const auto xRange = zoomHandler->clocksToX (juce::Range<double> (clip.startClocks,
                                                                             clip.startClocks + clip.lengthClocks));
            if (! visibleRange.isEmpty() && ! xRange.intersects (visibleRange))
                continue;

            const auto body = juce::Rectangle<double> (xRange.getStart(), 0.0, xRange.getLength(), getHeight())
                                  .getSmallestIntegerContainer();

            std::vector<ClipFadeOverlay::ClipToComeBand> bands;
            const auto addBand = [&] (int row, std::shared_ptr<audium::AudioThumbnail> thumbnail, int sourceChannel)
            {
                if (thumbnail != nullptr)
                    bands.push_back ({ headerHeight + row * rowHeight, rowHeight, std::move (thumbnail), sourceChannel,
                                       &caches[{ static_cast<int> (index), row }] });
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

private:
    static constexpr int headerHeight = DraggerControl::draggerHeight;
    static constexpr int defaultRowHeight = 100;   // of a new channel (AudioChannelData)
    static constexpr int leastRowHeight = 16;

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

    /// The channel rows of the track: as many as the clip with the most.
    int numRows() const
    {
        auto rows = 0;
        for (const auto& clip : clips)
            rows = std::max (rows, rowsOf (clip));
        return rows;
    }

    /// Directly below the rows, as high as the lane will be - or as there
    /// is room for: the content ends not far below the last row.
    void layOut()
    {
        auto* content = getParentComponent();
        if (content == nullptr)
            return;

        top = rowsHeight();
        const auto rows = std::max (1, numRows());
        const auto wanted = headerHeight + rows * defaultRowHeight;
        const auto least = headerHeight + rows * leastRowHeight;
        const auto room = content->getHeight() - top;
        setBounds (0, top, content->getWidth(), std::max (least, std::min (wanted, room)));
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
        if (rowsHeight() != top || --ticksLeft <= 0)
            hide();
    }

    std::shared_ptr<audium::AudiumEngine> audiumEngine;
    std::shared_ptr<ZoomHandler> zoomHandler;
    std::function<int()> rowsHeight;   // of the list, where the track to come begins

    std::vector<PlayListDropGhost> clips;
    juce::Colour colour;
    int top = 0;
    int ticksLeft = 0;

    std::map<juce::String, std::shared_ptr<audium::AudioThumbnail>> thumbnails;
    std::map<std::pair<int, int>, audium::AudioThumbnail::DrawCache> caches;   // by clip and row

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (TrackToCome)
};

//==============================================================================

AudioTrackListBox::AudioTrackListBox (std::shared_ptr<audium::AudiumEngine> audiumEngine,
                                      std::shared_ptr<ZoomHandler> zoomHandler) :
    audium::ListBox("AudioTrackListBox", nullptr),
    audiumEngine(audiumEngine),
    zoomHandler(zoomHandler)
{
    // background is transparent
    setColour(ListBox::backgroundColourId, juce::Colours::transparentBlack);
}

AudioTrackListBox::~AudioTrackListBox()
{
}

void AudioTrackListBox::showTrackToCome (std::vector<PlayListDropGhost> clips)
{
    if (clips.empty())
    {
        hideTrackToCome();
        return;
    }

    if (trackToCome == nullptr)
    {
        trackToCome = std::make_unique<TrackToCome> (audiumEngine, zoomHandler, [this] { return getAllRowsHeight(); });
        getViewport()->getViewedComponent()->addChildComponent (*trackToCome);
    }

    // in the colour the drop will give the track
    trackToCome->show (std::move (clips), audiumEngine->getAudioTrackContainer()->peekNewAudioTrackColour());
}

void AudioTrackListBox::hideTrackToCome()
{
    if (trackToCome != nullptr)
        trackToCome->hide();
}

std::vector<PlayListDropGhost> AudioTrackListBox::clipsOfFiles (const juce::StringArray& files, double startClocks)
{
    auto* dragged = DraggedAudioFiles::of (*this);
    if (dragged == nullptr)
        return {};

    // read once per drag, shared with the lanes
    auto clip = dragged->asClipAt (files, *audiumEngine->getAudioResourceContainer(), *zoomHandler, startClocks);
    if (clip.fileChannels.empty())
        return {};

    // a clip for each file, one behind the other, or with the command key
    // all of them as one clip
    if (DraggedAudioFiles::asOneClip())
        return { clip };
    return dragged->asClipsInSequenceAt (*zoomHandler, startClocks);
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
        
        
        // the track to come stays until the list has the real one's row
        if (trackToCome != nullptr)
            trackToCome->endWhenRowsChange();

        // a clip each, one behind the other; with the command key one clip,
        // added in one go
        auto tracks = audiumEngine->getAudioTrackContainer();
        using Placement = audium::AudioTrackContainer::ImportPlacement;
        const auto added = DraggedAudioFiles::placement(false) == Placement::backToBack
                             ? tracks->importAudioFiles(filenames, position, Placement::backToBack, callback, nullptr, undo) > 0
                             : tracks->addAudioFiles(filenames, position, callback, undo);
        if (! added)
            hideTrackToCome();   // nothing came of it
    }
    else {
        hideTrackToCome();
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
        hideTrackToCome();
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

    // the track the drop makes, with the files as its clip; none over the ruler
    auto clips = isOverRuler(y) ? std::vector<PlayListDropGhost>() : clipsOfFiles(files, start);
    const auto end = PlayListDropGhost::endOf(clips, start + 0.01);
    showTrackToCome(std::move(clips));

    if (auto* dragged = DraggedAudioFiles::of (*this))
        dragged->whileHovering([safeThis = juce::Component::SafePointer<AudioTrackListBox>(this), files, x, y]
        {
            if (safeThis != nullptr)
                safeThis->fileDragMove(files, x, y);
        });

    Range<double> rangeInClocks(start, end);
    zoomHandler->getSnapToGridHandler()->publishRange(rangeInClocks);
}

void AudioTrackListBox::fileDragExit (const juce::StringArray& files)
{
    if (auto* dragged = DraggedAudioFiles::of (*this))
        dragged->stopHovering();
    hideTrackToCome();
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
        hideTrackToCome();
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
    // is on the timeline, files as one clip.
    std::vector<PlayListDropGhost> clips;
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
        clips = clipsOfFiles(filenames, start);

        if (auto* dragged = DraggedAudioFiles::of (*this))
            dragged->whileHovering([safeThis = juce::Component::SafePointer<AudioTrackListBox>(this), dragSourceDetails]
            {
                if (safeThis != nullptr)
                    safeThis->itemDragMove(dragSourceDetails);
            });
    }

    const auto end = PlayListDropGhost::endOf(clips, start + 0.01);
    showTrackToCome(std::move(clips));

    Range<double> rangeInClocks(start, end);
    zoomHandler->getSnapToGridHandler()->publishRange(rangeInClocks);
}

void AudioTrackListBox::itemDragExit (const SourceDetails &dragSourceDetails)
{
    if (auto* dragged = DraggedAudioFiles::of (*this))
        dragged->stopHovering();
    hideTrackToCome();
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
    if (trackToCome != nullptr)
        trackToCome->endWhenRowsChange();
    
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
        hideTrackToCome();   // nothing came of it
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

