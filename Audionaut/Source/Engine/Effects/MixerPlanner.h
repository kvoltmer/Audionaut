//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#pragma once

#include <memory>
#include <string>
#include <vector>

#include <JuceHeader.h>

#include "EffectRegistry.h"
#include "EffectSlot.h"
#include "MixPlanContainer.h"
#include "PdcDelay.h"

namespace audium
{

class AudioTrackContainer;
class InsertChain;

/**
 * Builds the mix plan from the model and publishes it. Structure changes
 * (an insert added, removed or moved, a channel or track added or removed,
 * a project loaded) call requestRebuild(), which builds and publishes at
 * once - on the message thread, like the edit itself - so the plan is
 * posted to the render thread right behind the channel data of the same
 * edit and a block never runs one without the other. An edit made of many
 * steps (a project load, a track with its channels) opens a ScopedBatch:
 * the requests inside it fold into one rebuild when the batch closes,
 * after the layout has been committed.
 *
 * The planner also owns the format: prepare() records the sample rate and
 * block size the renderer was prepared with, and every slot enters a plan
 * prepared for that format and its chain's channel count. A slot keeps its
 * instance through every format change - an effect, like a plugin, is
 * prepared again rather than made anew - but never while a plan the render
 * thread may be inside points at it. prepare() runs with the device
 * stopped or bypassed, so there it is done in place; a chain whose channel
 * count changes while the device runs leaves its slots out of the plan
 * until the plans that ran them are freed, then prepares them and builds
 * once more. A slot whose effect moved its latency (a look-ahead turned)
 * goes the same way: out of one plan, prepared for the new figure, back
 * in the next.
 *
 * Every plan also gets its latency compensation (MixPlan::Latency): the
 * slots' latencies summed along each path, the waits at the three summing
 * points worked out from them, and a PdcDelay for every wait. A delay is
 * signal in flight, so a rebuild hands the new plan the previous plan's
 * delay for the same wait - the same track, bus channel, aux or stage, needing
 * the same length - and makes a fresh one only where the wait changed.
 */
class MixerPlanner
{
public:
    MixerPlanner (std::shared_ptr<EffectRegistry> registry_, std::shared_ptr<MixPlanContainer> plans_);
    ~MixerPlanner();

    /// The model the plans are built from; nullptr detaches (the container does that when it goes).
    void setSource (AudioTrackContainer* container) noexcept;

    EffectRegistry& getRegistry() noexcept { return *registry; }
    MixPlanContainer& getPlans() noexcept { return *plans; }

    /// A slot with a new effect of the type, nullptr for an unknown id. Prepared when it enters a plan.
    /// With the insert element it was read from, an unknown id may still get a slot: the registry's
    /// substitute for that element (the same plugin in another format), when it has one.
    std::shared_ptr<EffectSlot> createSlot (const std::string& typeId, const json* insertElement = nullptr) const;

    /// Message thread: a new plan, built and published now - or when the enclosing batch closes.
    void requestRebuild();

    /// Message thread: builds and publishes a plan at once, batch or not.
    void rebuildNow();

    /**
     * Folds the rebuild requests of a multi-step edit into one, made when
     * the outermost batch closes. A null planner makes the batch a no-op,
     * so a container without a planner (tests) needs no special case.
     */
    class ScopedBatch
    {
    public:
        explicit ScopedBatch (MixerPlanner* planner_) noexcept : planner (planner_)
        {
            if (planner != nullptr)
                planner->beginBatch();
        }

        ~ScopedBatch()
        {
            if (planner != nullptr)
                planner->endBatch();
        }

    private:
        MixerPlanner* planner;
        JUCE_DECLARE_NON_COPYABLE (ScopedBatch)
    };

    /**
     * Message thread, with the device stopped or bypassed (nothing renders):
     * the format the renderer was prepared with, no more and no less. The
     * same rate and block size as before, with a plan published, needs
     * nothing; any other block size - smaller as well as larger (a bounce's,
     * the device's own after it) - or another rate prepares every slot
     * again in place and publishes a plan, as is done when there is none
     * yet. (A block shorter than the prepared one renders fine; it is the
     * prepare that keeps the effects' buffers the size of the renderer's.)
     */
    void prepare (double sampleRate, int maxBlockSize);

    /**
     * Message thread, before the prepare() of a bounce and again before the
     * one after it: whether the renders to come are offline. The effects
     * hear of it in that prepare (Effect::setOfflineRendering), which builds
     * a plan even for the same rate and block size, and prepares again the
     * slots whose effect asks for it - a plugin whose format reads the mode
     * only when it is prepared.
     */
    void setOfflineRendering (bool offline) noexcept { offlineRendering = offline; }
    bool isOfflineRendering() const noexcept { return offlineRendering; }

    double getSampleRate() const noexcept { return sampleRate; }
    int getMaxBlockSize() const noexcept { return maxBlockSize; }

    /// How many plans were published (tests).
    int getNumRebuilds() const noexcept { return numRebuilds; }

private:
    void beginBatch() noexcept;
    void endBatch();

    /// Builds and publishes a plan; nothingRenders lets a slot in a live plan be prepared in place.
    void rebuild (bool nothingRenders);

    /// The chain's slots for a plan, each prepared for numChannels; a slot in a live plan whose format changed waits outside.
    void collect (InsertChain& chain, int numChannels, std::vector<EffectSlot*>& into, MixPlan& plan, bool nothingRenders);

    /// Works out the plan's Latency from its slots and gives every signal that has to wait its delay, carried over where it can be.
    void planLatency (MixPlan& plan);

    /**
     * The inputs the channels take from other tracks: which buffer each
     * tapped channel or track writes, which one each taking channel reads,
     * and the level every track renders at, so the tracks that feed it are
     * done by then.
     */
    void planTrackInputs (MixPlan& plan);

    /// What a delay of the previous plan waited for, so the next plan can take it over if it still needs the same wait.
    struct CarriedDelay
    {
        enum class Kind { preFader, directOut, auxReturn, mainDry };
        Kind kind;
        int trackId;    ///< preFader, directOut: the track that waits, or whose channel waits
        int channel;    ///< directOut: the channel within the track; -1 for preFader (the whole track)
        int auxId;      ///< auxReturn: the aux whose return waits
        std::shared_ptr<PdcDelay> delay;
    };

    /// The previous plan's delay for this wait when it fits, else a new one; recorded in `carrying` for the plan after this.
    std::shared_ptr<PdcDelay> delayFor (CarriedDelay::Kind kind, int trackId, int channel, int auxId, int numChannels, int delaySamples,
                                        std::vector<CarriedDelay>& carrying);

    static constexpr double gainRampSeconds = 0.01;   ///< send levels and aux returns ramp like the channel gains

    std::shared_ptr<EffectRegistry> registry;
    std::shared_ptr<MixPlanContainer> plans;
    AudioTrackContainer* audioTrackContainer = nullptr;

    double sampleRate = 0.0;
    int maxBlockSize = 0;
    bool offlineRendering = false;   // what the next prepare() tells the effects
    bool preparedOffline = false;    // what the last one told them
    int batchDepth = 0;
    bool rebuildPending = false;
    bool prepareDeferred = false;   // a slot waits outside the plan for its new format
    int numRebuilds = 0;

    std::vector<CarriedDelay> carriedDelays;   ///< the delays of the plan built last, by what they wait for

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MixerPlanner)
};

} // namespace audium
