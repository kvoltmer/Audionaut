//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#pragma once

#include <vector>
#include <memory>
#include <JuceHeader.h>

#include "Engine/Region/AudioRegion.h"
#include "Engine/Streamable.h"
#include "Engine/Selection/SelectableObjectContainer.h"
#include "Engine/PlayList/PlayListItem.h"


namespace audium {

class AudioRegionContainer;
class VoiceSourceContainer;
class AudioChannel;

/**
 * @brief Where an item goes in a play list, relative to another item.
 *
 * The play list reads as a row of clips and the gaps between them, and a
 * gap is an element of that row like a clip:
 *
 * - beforeItem: directly in front of the item, ending where it starts. A
 *   gap in front of the item shrinks by the new item's length and nothing
 *   moves.
 * - afterItem: directly behind the item. A gap behind the item shrinks by
 *   the new item's length and nothing moves.
 * - intoGapBeforeItem: in place of the gap in front of the item. It starts
 *   where the gap starts, and the item and everything behind it follow it
 *   directly: they move left by what is left of the gap.
 *
 * In all three, a gap shorter than the new item (or none at all) is used
 * up, and everything behind moves right by what it lacks. Whatever moves,
 * moves by the same amount, so the other gaps keep their width.
 */
enum class PlayListPlace
{
    beforeItem,
    afterItem,
    intoGapBeforeItem
};

/**
 * \class PlayListContainer
 * \brief Manages a collection of playlist items for an audio track.
 *
 * This class provides functionality to create, delete, move, and manage playlist items
 * associated with an audio track. It also supports serialization to and from JSON.
 */
class PlayListContainer : public audium::Streamable
{
    
public:
    PlayListContainer(const AudioTrack &audioTrack_,
                      std::shared_ptr<TempoProvider> tempoProvider_,
                      std::shared_ptr<VoiceSourceContainer> voiceSourceContainer_,
                      std::shared_ptr<SelectionManager> selectionManager_) :
        audioTrack(audioTrack_),
        tempoProvider(tempoProvider_),
        voiceSourceContainer(voiceSourceContainer_),
        selectionManager(selectionManager_)
    {
    }
    
    ~PlayListContainer() override;
    
    // called from UI
    std::shared_ptr<PlayListItem> createPlayListItemAtPositionUI(std::shared_ptr<AudioRegion> audioRegion,
                                                                 double position,
                                                                 audium::TimeContextType context);
    /// Places a new item of the region; see PlayListPlace.
    std::shared_ptr<PlayListItem> createPlayListItemUI(std::shared_ptr<AudioRegion> region,
                                                       PlayListPlace place,
                                                       int itemIndex);
    /// In front of the item with this index, behind the last one for an
    /// index past the end.
    std::shared_ptr<PlayListItem> createPlayListItemUI(std::shared_ptr<AudioRegion> region,
                                                       int indexOfItemToPlaceBefore);
    
    std::shared_ptr<PlayListItem> clonePlayListItem(std::shared_ptr<PlayListItem> item);
    
    /**
     * @brief Moves an item to another place of the play list; see PlayListPlace.
     *
     * The item leaves no gap where it was: everything behind it moves left
     * by its length first. Indices are those before the move.
     * @return False when the item is where it was (a place relative to itself).
     */
    bool movePlayListItem(int currentIndex, PlayListPlace place, int itemIndex);
    /// In front of the item with this index, behind the last one for an
    /// index past the end.
    void movePlayListItemBefore(int currentIndex, int indexOfItemToPlaceBefore);

    /**
     * @brief Closes the gap in front of an item: the item and everything
     *        behind it move left by the time no item covers in front of it
     *        (from the begin of the timeline for the first item).
     * @return False when there is no gap there.
     */
    bool closeGapBefore(int itemIndex);

    /**
     * @brief The furthest end of the items in front of an item (0 for the
     *        first): where the gap in front of it begins, if there is one.
     *
     * Not simply the end of the item before it: an item in front may
     * reach further than its successors (a short clip inside a long one).
     */
    double getFurthestEndBefore(int itemIndex, audium::TimeContextType context) const;

    /**
     * @brief The gap in front of every item, in play list order: its start
     *        less getFurthestEndBefore(). Zero or negative where an item
     *        in front still covers the item's start.
     */
    std::vector<double> getGapsBefore(audium::TimeContextType context) const;
    
    void deletePlayListItem(int atIndex);
    bool deletePlayListItem(PlayListItem* playListItem, bool deleteRegion);
    
    bool deleteAssociatedItems(const AudioRegion* audioRegion);
    bool exitsInPlayList(const AudioRegion* audioRegion);

    // Gives item a private copy of its region when other clips use that
    // region too, so trimming item leaves them alone. The copy is named like
    // a split piece (getUniqueName). Returns true if it made a copy.
    bool detachSharedRegion(PlayListItem& item);
    
    const std::vector<std::shared_ptr<PlayListItem>> &getPlayListItems() const;
    int getNumItems(std::shared_ptr<AudioTrack> track = nullptr) const;
    
    bool writeToJson (json& output) override;
    bool readFromJson (json& input, bool rebuild) override;
    // writes the playlist items with the given channel's clip gain as "channel_clip_gain";
    // nullptr writes them as writeToJson() does
    bool writeChannelToJson(json& output, AudioChannel* audioChannel);
    void mergeFromJson(json& input, int destinationChannel = -1);
    std::shared_ptr<PlayListItem> findExistingItem(std::shared_ptr<PlayListItem> item) const;
    std::shared_ptr<PlayListItem> createPlayListItemFromJson (json& jsonItem);
    
    
    
    std::shared_ptr<PlayListItem> getPlayListItem(int index) const;
    int getPlayListItemIndex(PlayListItem* item) const;
    
    PlayListItem* itemAtAbsolutePosition(double position, audium::TimeContextType context) const;
    PlayListItem* itemIntersectingRange(juce::Range<double> range, audium::TimeContextType context) const;
    PlayListItem* itemContainingRange(juce::Range<double> range, audium::TimeContextType context) const;
    
    const std::vector<PlayListItem*> itemsAtAbsoluteRange(juce::Range<double> range, audium::TimeContextType context) const;
    
    void sortByPosition();
    bool sortedByPosition() const;
    
    double findNextFreePosition(double position, audium::TimeContextType context) const;
    
    // Puts an item that is not in the list at a place of it and makes
    // way for it; returns its index.
    int placeItem(std::shared_ptr<PlayListItem> item, PlayListPlace place, int itemIndex);

    // Gives each of selectedItemsIn a symmetric crossfade with the neighbour
    // it partially overlaps on either side: the left clip fades out and the
    // right clip fades in over exactly the overlap (fade offsets reset to
    // the clip edges). Clips that contain one another are left alone. Finds
    // neighbours by position, so it works on an unsorted playlist (mid-drag).
    // Returns every clip whose fades were set (both sides of each joint);
    // empty if there was no overlap to crossfade.
    std::vector<PlayListItem*> crossfadeOverlappingNeighbours(const std::vector<PlayListItem*>& selectedItemsIn);
    
    // selection:
    void selectPlayListItemWithRegion(std::shared_ptr<AudioRegion> region);
    
    double getTotalLength(audium::TimeContextType context) const;
    
    const AudioTrack &getAudioTrack() const { return audioTrack; }
    
    std::shared_ptr<TempoProvider> getTempoProvider() const noexcept { return tempoProvider; }
    
    // the container
    audium::SelectableObjectContainer<PlayListItem> playListItems;
    
private:
    
    // called internally
    std::shared_ptr<PlayListItem> createPlayListItem(std::shared_ptr<AudioRegion> audioRegion, int insertIndex);
    
    
    const AudioTrack &audioTrack;
    std::shared_ptr<TempoProvider> tempoProvider;
    std::shared_ptr<VoiceSourceContainer> voiceSourceContainer;
    std::shared_ptr<SelectionManager> selectionManager;
    
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (PlayListContainer)
};

} // namespace audium
