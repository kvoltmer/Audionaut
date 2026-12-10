//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#pragma once

#include <vector>
#include <memory>
#include <JuceHeader.h>
#include <nlohmann/json.hpp>

using json = nlohmann::json;

#include "Engine/TimeContext.h"
#include "Engine/PlayList/ClipDynamics.h"
#include "Engine/PlayList/ClipSpeed.h"
#include "Engine/PlayList/StretchMode.h"
#include "Engine/PlayList/PositionableBase.h"
#include "Engine/Selection/Selectable.h"
#include "Engine/Selection/SelectionManager.h"
#include "Engine/Undo/UndoableContainerAction.h"

namespace audium { struct UndoablePlayListItemAction; }

namespace audium {

class AudioRegion;
class PlayListContainer;
class VoiceSource;

/**
 * \class PlayListItem
 * \brief Represents an item in a playlist, managing its position, region, and associated data.
 *
 * The `PlayListItem` class is responsible for handling individual items in a playlist.
 * It provides functionality for managing the item's position, associated audio region,
 * fades, and transport sources. It also supports serialization to and from JSON.
 */
class PlayListItem : public PositionableBase, public audium::Selectable
{
    
public:
    
    PlayListItem(PlayListContainer &owner,
                 std::shared_ptr<AudioRegion> audioRegion,
                 std::shared_ptr<SelectionManager> selectionManager);
    
    ~PlayListItem() override;
    
    void init();
    void deinit();
    void createTransportSources();

    /// Gives the voice sources their stretchers once the clip is in Stretch
    /// mode (they cost ~5 MB per channel and lane; RePitch clips never need
    /// them). Called wherever the mode or the sources change.
    void updateStretcherAllocation();
    
    /// The clip leaves its play list (deleted, or its track goes): its
    /// voices stop now and their sources are retired. Whoever still holds
    /// the item - a component, the selection, an undo step - would
    /// otherwise keep it sounding to its end, with no clip left in the
    /// scheduler's snapshot to stop the voice by.
    void cleanup() override { deinit(); }
    
    std::shared_ptr<AudioRegion> getRegion() const { return audioRegion; }

    /// Points the clip at another region of the same resource group (e.g. a
    /// private copy of a shared region). The voice sources are built from
    /// the group's resources, so they stay as they are.
    void setRegion(std::shared_ptr<AudioRegion> region);
    
    juce::Range<double> getRegionData(audium::TimeContextType context) const override;
    void setRegionData(juce::Range<double> newRegionData, audium::TimeContextType context) override;
    
    /// The clip's timeline duration: source length / speed ratio.
    double getDurationTime(audium::TimeContextType context) const;

    /**
     * The clip's playback speed (re-pitch/varispeed): 2.0 plays double
     * speed one octave up on half the timeline. Clamped to
     * [minSpeedRatio, maxSpeedRatio]; ignored while the clip is recording.
     *
     * A tempo-locked clip derives it instead: project tempo / clip tempo,
     * read live, so the clip stays on the grid when the tempo changes.
     * setSpeedRatio is ignored while locked.
     */
    double getSpeedRatio() const override;
    void setSpeedRatio(double newRatio);

    StretchMode getStretchMode() const { return stretchMode; }

    /// How the speed ratio is realised (varispeed vs pitch-preserving).
    /// No-op while the clip is recording, like setSpeedRatio.
    void setStretchMode(StretchMode newMode);

    /**
     * Tempo lock: the clip follows the project tempo (see getSpeedRatio).
     * Unlocking bakes the derived ratio into the plain speed so the clip
     * does not jump. No-op while recording.
     */
    bool isTempoLocked() const { return tempoLocked; }
    void setTempoLocked(bool shouldLock);

    /// The clip's native tempo in BPM (0 = unknown), clamped to
    /// [ClipSpeed::minClipTempo, maxClipTempo]. Only matters while locked.
    double getClipTempo() const { return clipTempo; }
    void setClipTempo(double bpm);

    /// Speed ratio, stretch mode, tempo lock and clip tempo together - for
    /// every place that derives a new item from an existing one (clone,
    /// split, drop, export items).
    void copySpeedFrom(const PlayListItem& other);

    static constexpr double minSpeedRatio = ClipSpeed::minSpeedRatio;
    static constexpr double maxSpeedRatio = ClipSpeed::maxSpeedRatio;
    
    double getAbsolutePosition(audium::TimeContextType context) const override;

    // the audible tail extension of a fade-out ending past the clip
    // (negative fadeOutEnd offset); 0.0 when the fade stays inside
    double getTailExtension(audium::TimeContextType context) const;
    void setAbsolutePosition(double position, audium::TimeContextType context) override;
    
    PlayListContainer &getPlayListContainer() const { return owner; }
    
    bool writeToJson (json& output);
    bool readFromJson (json& input, bool rebuild);
    
    bool validateData();
    
    const std::vector<std::shared_ptr<VoiceSource>> &getVoiceSources() const { return voiceSources; }
    
    void onDragStart();

    /// Commits the drag/session as one undo transaction. Safe with no
    /// preceding onDragStart (then it is a no-op).
    void onDragEnd(const juce::String& transactionName = "Set Clip Gain");

    /// Rolls the pending drag/session back to the state onDragStart
    /// captured, leaving no undo entry. Safe with no preceding
    /// onDragStart (then it is a no-op).
    void onDragCancel();

    ClipDynamics& getDynamics() { return dynamics; }
    const ClipDynamics& getDynamics() const { return dynamics; }

    bool isRecording() const;

    /// Display-only, never persisted: the clip is the neighbour in a
    /// Shift-drag crossfade, so its fade curves draw although it is not
    /// selected.
    void setCrossfadePartner(bool partner) noexcept { crossfadePartner = partner; }
    bool isCrossfadePartner() const noexcept { return crossfadePartner; }
    
    const double getRecordedLength(audium::TimeContextType context) const;
    
    const double getRecordingStartPosition(audium::TimeContextType context) const;
    
    int getId() const;
    
    // Recording helpers:
    bool needsLengthUpdate = false;
    bool isFirstPartInLoop = false;
    bool isSecondPartInLoop = false;
    
private:
    PlayListContainer &owner;
    std::shared_ptr<AudioRegion> audioRegion;
    std::vector<std::shared_ptr<VoiceSource>> voiceSources;
    
    // The open drag or overlay session (see onDragStart): clip-only, so a
    // replay neither rebuilds voice sources nor restarts other clips
    std::unique_ptr<audium::UndoablePlayListItemAction> undoableAction;
    
    bool crossfadePartner = false;

    // The absolute transport position
    double absolutePositionClocks = 0.0;

    // Playback speed (see getSpeedRatio) and how it is realised.
    double speedRatio = 1.0;

    StretchMode stretchMode = StretchMode::RePitch;

    // Tempo lock (see setTempoLocked): while locked the ratio is derived
    // from clipTempo and the project tempo, and speedRatio is dormant.
    bool tempoLocked = false;
    double clipTempo = 0.0;

    ClipDynamics dynamics{*this};

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (PlayListItem)
};

} // namespace audium
