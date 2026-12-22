//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#include "MixerPlanner.h"

#include <algorithm>

#include "InsertChain.h"
#include "Engine/Channel/AudioChannel.h"
#include "Engine/Core/MessageThreadAssert.h"
#include "Engine/Group/AudioTrack.h"
#include "Engine/Group/AudioTrackContainer.h"
#include "Engine/Playback/AudioBusInterface.h"

namespace audium
{

MixerPlanner::MixerPlanner (std::shared_ptr<EffectRegistry> registry_, std::shared_ptr<MixPlanContainer> plans_) :
    registry (std::move (registry_)),
    plans (std::move (plans_))
{
    // a retired plan freed by the timer may have been the last to run a
    // slot that waits for its new format
    plans->onRetiredReleased = [this]
    {
        if (prepareDeferred)
            requestRebuild();
    };
}

MixerPlanner::~MixerPlanner()
{
    plans->onRetiredReleased = nullptr;
}

void MixerPlanner::setSource (AudioTrackContainer* container) noexcept
{
    audioTrackContainer = container;
}

std::shared_ptr<EffectSlot> MixerPlanner::createSlot (const std::string& typeId, const json* insertElement) const
{
    auto effect = registry->create (typeId);
    if (effect == nullptr && insertElement != nullptr)
        if (const auto substitute = registry->resolveSubstitute (*insertElement); ! substitute.empty())
            effect = registry->create (substitute);
    if (effect == nullptr)
        return nullptr;
    return std::make_shared<EffectSlot> (std::move (effect));
}

void MixerPlanner::requestRebuild()
{
    AUDIUM_ASSERT_MESSAGE_THREAD   // the model and the plans are the message thread's: a rebuild from another thread races with one here
    if (audioTrackContainer == nullptr)
        return;

    if (batchDepth > 0)
    {
        rebuildPending = true;
        return;
    }

    rebuildNow();
}

void MixerPlanner::beginBatch() noexcept
{
    ++batchDepth;
}

void MixerPlanner::endBatch()
{
    jassert (batchDepth > 0);
    if (--batchDepth == 0 && rebuildPending)
        rebuildNow();
}

void MixerPlanner::prepare (double sampleRate_, int maxBlockSize_)
{
    AUDIUM_ASSERT_MESSAGE_THREAD   // an export thread prepares under the message manager's lock
    if (sampleRate_ <= 0.0 || maxBlockSize_ <= 0)
        return;

    // the format is the one the renderer was prepared with, no more: another
    // block size, smaller as well as larger (a bounce's, the device's own
    // after it), or another rate makes every slot's format stale and the
    // rebuild prepares them again - in place: nothing renders now
    // ... as does the change between a bounce and live rendering
    const auto unchanged = sampleRate == sampleRate_ && maxBlockSize == maxBlockSize_ && preparedOffline == offlineRendering;
    if (unchanged && plans->getCurrent() != nullptr)
        return;

    maxBlockSize = maxBlockSize_;
    sampleRate = sampleRate_;
    preparedOffline = offlineRendering;
    rebuild (true);
}

void MixerPlanner::rebuildNow()
{
    rebuild (false);
}

void MixerPlanner::rebuild (bool nothingRenders)
{
    AUDIUM_ASSERT_MESSAGE_THREAD
    rebuildPending = false;
    if (audioTrackContainer == nullptr)
        return;

    prepareDeferred = false;
    auto plan = std::make_unique<MixPlan>();
    plan->sampleRate = sampleRate;
    plan->maxBlockSize = maxBlockSize;

    const auto prepared = sampleRate > 0.0 && maxBlockSize > 0;
    juce::dsp::ProcessSpec stereoSpec { sampleRate, static_cast<juce::uint32> (juce::jmax (1, maxBlockSize)), 2 };

    // a gain that starts at its target: prepare() resets the ramp to it
    const auto seedGain = [&] (juce::dsp::Gain<float>& gain, float target)
    {
        gain.setRampDurationSeconds (gainRampSeconds);
        gain.setGainLinear (target);
        if (prepared)
            gain.prepare (stereoSpec);
    };

    // the aux buses first: the sends refer to them by index
    const auto anyAuxSolo = [&]
    {
        for (const auto& bus : audioTrackContainer->getAuxBuses().getBuses())
            if (bus->getSolo())
                return true;
        return false;
    }();

    for (const auto& bus : audioTrackContainer->getAuxBuses().getBuses())
    {
        MixPlan::Aux entry;
        entry.id = bus->getId();
        entry.state = bus->getState().get();
        plan->keepAliveAuxes.push_back (bus->getState());
        collect (bus->getInserts(), 2, entry.inserts, *plan, nothingRenders);
        float left = 0.0f, right = 0.0f;
        MixPlan::auxGainsOf (*entry.state, anyAuxSolo, left, right);
        seedGain (entry.gainLeft, left);
        seedGain (entry.gainRight, right);
        plan->auxes.push_back (std::move (entry));
    }

    const auto auxIndexOf = [&plan] (int auxId)
    {
        for (size_t a = 0; a < plan->auxes.size(); ++a)
            if (plan->auxes[a].id == auxId)
                return static_cast<int> (a);
        return -1;
    };

    auto busChannel = 0;
    for (const auto& track : audioTrackContainer->getAudioTracks())
    {
        const auto numChannels = track->getNumAudioTrackChannels();

        for (const auto& channel : track->audioChannelContainer->getObjects())
        {
            if (busChannel >= MAX_AUDIO_CHANNELS)
                break;
            MixPlan::Channel entry;

            // one send buffer pair per send into a bus that exists, handed
            // out in bus channel order, which is track order: the aux sums
            // its pairs in that order
            for (const auto& send : channel->sends.getEntries())
            {
                const auto aux = auxIndexOf (send.auxId);
                if (aux < 0 || send.state == nullptr)
                    continue;
                MixPlan::Send planned;
                planned.aux = aux;
                planned.pair = plan->numSendPairs++;
                planned.state = send.state.get();
                seedGain (planned.gain, MixPlan::sendGainOf (*planned.state));
                plan->keepAliveSends.push_back (send.state);
                plan->auxes[static_cast<size_t> (aux)].pairs.push_back (planned.pair);
                entry.sends.push_back (std::move (planned));
            }

            plan->channels.push_back (std::move (entry));
            ++busChannel;
        }

        if (numChannels > 0 && busChannel <= MAX_AUDIO_CHANNELS)
        {
            MixPlan::Track entry;
            entry.id = track->getId();
            entry.firstChannel = busChannel - numChannels;
            entry.numChannels = numChannels;
            collect (track->getTrackInserts(), numChannels, entry.inserts, *plan, nothingRenders);
            plan->trackAtChannel[static_cast<size_t> (entry.firstChannel)] = static_cast<int> (plan->tracks.size());
            plan->tracks.push_back (std::move (entry));
        }
    }

    collect (audioTrackContainer->getMasterInserts(), 2, plan->master, *plan, nothingRenders);

    planTrackInputs (*plan);

    // the buffers between the stages, sized now so the render thread
    // allocates nothing: what the sends write, what the aux returns are
    if (prepared)
    {
        if (plan->numSendPairs > 0)
            plan->sendOutput.setSize (2 * plan->numSendPairs, maxBlockSize);
        if (! plan->auxes.empty())
            plan->auxOutput.setSize (2 * static_cast<int> (plan->auxes.size()), maxBlockSize);
        if (plan->numTapChannels > 0)
            plan->tapOutput.setSize (plan->numTapChannels, maxBlockSize);

        planLatency (*plan);
    }

    // the render thread takes the plan over at the top of a block, behind
    // whatever channel data the same edit posted before it
    const auto* published = plans->commit (std::move (plan));
    auto* container = plans.get();
    audioTrackContainer->getAudioBusInterface()->postCommand ([container, published] { container->adopt (published); });

    // pumped on the spot where no device runs: the previous plan is free
    // already; otherwise the container's timer frees it after the adoption
    plans->releaseRetired();
    ++numRebuilds;

    // a slot that waited for the previous plan to go is free now: once
    // more, with it prepared (the timer's release comes back through
    // onRetiredReleased otherwise)
    if (prepareDeferred && plans->getNumRetired() == 0)
        rebuild (nothingRenders);
}

void MixerPlanner::planTrackInputs (MixPlan& plan)
{
    // the plan's tracks are the model's tracks that have channels, in the
    // same order: a track id (a position in the model) to its plan entry
    const auto& tracks = audioTrackContainer->getAudioTracks();
    std::vector<int> planTrackOf (tracks.size(), -1);
    for (size_t t = 0; t < plan.tracks.size(); ++t)
        if (juce::isPositiveAndBelow (plan.tracks[t].id, static_cast<int> (tracks.size())))
            planTrackOf[static_cast<size_t> (plan.tracks[t].id)] = static_cast<int> (t);

    // what each bus channel asks for: the source's plan track and channel
    struct Request { int channel = 0; int track = 0; int sourceTrack = 0; int sourceChannel = 0; };
    std::vector<Request> requests;
    std::vector<std::vector<int>> sourcesOf (plan.tracks.size());   // per plan track: the plan tracks that feed it

    for (size_t t = 0; t < plan.tracks.size(); ++t)
    {
        const auto& track = plan.tracks[t];
        const auto& channels = tracks[static_cast<size_t> (track.id)]->audioChannelContainer->getObjects();
        for (auto c = 0; c < track.numChannels && c < static_cast<int> (channels.size()); ++c)
        {
            const auto& data = channels[static_cast<size_t> (c)]->data;
            if (! data.hasTrackInput() || ! juce::isPositiveAndBelow (data.inputTrack, static_cast<int> (tracks.size())))
                continue;
            const auto source = planTrackOf[static_cast<size_t> (data.inputTrack)];
            if (source < 0)
                continue;
            const auto isSide = data.inputTrackChannel == AudioChannelData::trackOutputLeft || data.inputTrackChannel == AudioChannelData::trackOutputRight;
            if (! isSide && ! juce::isPositiveAndBelow (data.inputTrackChannel, plan.tracks[static_cast<size_t> (source)].numChannels))
                continue;   // a channel the source does not have: silence
            requests.push_back ({ track.firstChannel + c, static_cast<int> (t), source, data.inputTrackChannel });
            sourcesOf[t].push_back (source);
        }
    }

    if (requests.empty())
        return;

    // the levels: a track renders one level after the latest track that
    // feeds it. Settled level by level; what is left when nothing settles
    // any more feeds itself in a loop (the model refuses those, a project
    // file edited by hand may still hold one) and takes no track input
    constexpr auto unsettled = -1;
    std::vector<int> level (plan.tracks.size(), unsettled);
    for (auto settledAny = true; settledAny;)
    {
        settledAny = false;
        for (size_t t = 0; t < plan.tracks.size(); ++t)
        {
            if (level[t] != unsettled)
                continue;
            auto highest = -1;
            auto ready = true;
            for (const auto source : sourcesOf[t])
            {
                ready = ready && level[static_cast<size_t> (source)] != unsettled;
                highest = std::max (highest, level[static_cast<size_t> (source)]);
            }
            if (ready)
            {
                level[t] = highest + 1;
                settledAny = true;
            }
        }
    }

    for (size_t t = 0; t < plan.tracks.size(); ++t)
    {
        plan.tracks[t].level = std::max (0, level[t]);
        plan.numLevels = std::max (plan.numLevels, plan.tracks[t].level + 1);
    }

    // the taps: one buffer channel per tapped bus channel, one pair per
    // tapped track, shared by everything that takes it
    for (const auto& request : requests)
    {
        // in a loop, or fed out of one: no order to render the two in
        if (level[static_cast<size_t> (request.track)] == unsettled || level[static_cast<size_t> (request.sourceTrack)] == unsettled)
            continue;

        auto& taker = plan.channels[static_cast<size_t> (request.channel)];
        auto& source = plan.tracks[static_cast<size_t> (request.sourceTrack)];
        if (request.sourceChannel >= 0)
        {
            auto& tapped = plan.channels[static_cast<size_t> (source.firstChannel + request.sourceChannel)];
            if (tapped.monoTap < 0)
                tapped.monoTap = plan.numTapChannels++;
            taker.inputTap = tapped.monoTap;
        }
        else
        {
            if (source.stereoTap < 0)
            {
                source.stereoTap = plan.numTapChannels;
                plan.numTapChannels += 2;
            }
            taker.inputTap = source.stereoTap + (request.sourceChannel == AudioChannelData::trackOutputRight ? 1 : 0);
        }
    }
}

void MixerPlanner::planLatency (MixPlan& plan)
{
    // latency adds along a path; where paths meet, each waits for the latest
    const auto latencyOf = [] (const std::vector<EffectSlot*>& slots)
    {
        auto samples = 0;
        for (const auto* slot : slots)
            samples += slot->getLatencySamples();
        return samples;
    };

    // the fader point: every track is as late as its inserts, and all of
    // them wait for the latest
    std::vector<int> trackLatency (plan.tracks.size(), 0);
    std::vector<int> channelOwner (plan.channels.size(), -1);   // index into plan.tracks
    for (size_t t = 0; t < plan.tracks.size(); ++t)
    {
        const auto& track = plan.tracks[t];
        trackLatency[t] = latencyOf (track.inserts);
        for (auto k = track.firstChannel; k < track.firstChannel + track.numChannels && k < static_cast<int> (plan.channels.size()); ++k)
            channelOwner[static_cast<size_t> (k)] = static_cast<int> (t);
    }
    auto& latency = plan.latency;
    latency.preFader = trackLatency.empty() ? 0 : *std::max_element (trackLatency.begin(), trackLatency.end());

    // the aux returns: the dry main mix and the quicker returns wait for the latest aux chain
    std::vector<int> auxLatency (plan.auxes.size(), 0);
    for (size_t a = 0; a < plan.auxes.size(); ++a)
        auxLatency[a] = latencyOf (plan.auxes[a].inserts);
    latency.aux = auxLatency.empty() ? 0 : *std::max_element (auxLatency.begin(), auxLatency.end());

    latency.master = latencyOf (plan.master);

    // the waits, each on the job that owns the waiting signal; none where
    // there is nothing to wait for, so a plan without latency has no delays.
    // What this plan waits for is recorded for the plan after it
    std::vector<CarriedDelay> carrying;
    for (size_t t = 0; t < plan.tracks.size(); ++t)
    {
        auto& track = plan.tracks[t];
        track.preFaderDelay = delayFor (CarriedDelay::Kind::preFader, track.id, -1, -1, track.numChannels, latency.preFader - trackLatency[t], carrying);
    }
    const auto afterFader = latency.aux + latency.master;   // what a direct out skips
    for (size_t k = 0; k < plan.channels.size(); ++k)
    {
        const auto owner = channelOwner[k];
        const auto trackId = owner >= 0 ? plan.tracks[static_cast<size_t> (owner)].id : -1;
        const auto channelInTrack = owner >= 0 ? static_cast<int> (k) - plan.tracks[static_cast<size_t> (owner)].firstChannel : static_cast<int> (k);
        plan.channels[k].directOutDelay = delayFor (CarriedDelay::Kind::directOut, trackId, channelInTrack, -1, 1, afterFader, carrying);
    }
    for (size_t a = 0; a < plan.auxes.size(); ++a)
        plan.auxes[a].returnDelay = delayFor (CarriedDelay::Kind::auxReturn, -1, -1, plan.auxes[a].id, 2, latency.aux - auxLatency[a], carrying);
    plan.mainDryDelay = delayFor (CarriedDelay::Kind::mainDry, -1, -1, -1, 2, latency.aux, carrying);

    carriedDelays = std::move (carrying);
}

std::shared_ptr<PdcDelay> MixerPlanner::delayFor (CarriedDelay::Kind kind, int trackId, int channel, int auxId, int numChannels, int delaySamples,
                                                  std::vector<CarriedDelay>& carrying)
{
    if (delaySamples <= 0)
        return nullptr;

    std::shared_ptr<PdcDelay> delay;
    for (const auto& carried : carriedDelays)
    {
        if (carried.kind == kind && carried.trackId == trackId && carried.channel == channel && carried.auxId == auxId
            && carried.delay->matches (numChannels, delaySamples, maxBlockSize))
        {
            delay = carried.delay;   // the same wait as before: the signal in flight goes on
            break;
        }
    }
    if (delay == nullptr)
        delay = std::make_shared<PdcDelay> (numChannels, delaySamples, maxBlockSize);

    carrying.push_back ({ kind, trackId, channel, auxId, delay });
    return delay;
}

void MixerPlanner::collect (InsertChain& chain, int numChannels, std::vector<EffectSlot*>& into, MixPlan& plan, bool nothingRenders)
{
    const auto prepared = sampleRate > 0.0 && maxBlockSize > 0;

    for (auto i = 0; i < chain.size(); ++i)
    {
        auto slot = chain.getSlot (i);

        // offline or live, as the last prepare() said: told where nothing can
        // be rendering the effect - in that prepare, or to a slot new to the plans
        if (nothingRenders || ! slot->isInAPlan())
            slot->getEffect().setOfflineRendering (preparedOffline);

        if (prepared && ! slot->isPreparedFor (sampleRate, maxBlockSize, numChannels))
        {
            if (slot->isInAPlan() && ! nothingRenders)
            {
                // the render thread may be inside it: the slot sits this
                // plan out and is prepared once the plans that ran it are gone
                prepareDeferred = true;
                continue;
            }
            slot->prepare (sampleRate, maxBlockSize, numChannels);
        }

        if (! slot->isPrepared())
            continue;   // no format yet (no device, no bounce): nothing to run

        into.push_back (slot.get());
        plan.retain (slot);
    }
}

} // namespace audium
