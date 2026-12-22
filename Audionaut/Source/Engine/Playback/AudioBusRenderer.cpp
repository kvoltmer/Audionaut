//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#include "AudioBusRenderer.h"
#include "Engine/AudiumEngine.h"
#include "Engine/Recording/AudioRecorder.h"
#include "Engine/AudioSources/RenderTiming.h"
#include "Engine/Effects/MixPlanContainer.h"

namespace audium
{

template <class SampleType>
AudioBusRenderer<SampleType>::AudioBusRenderer(std::shared_ptr<audium::Playback> playback_,
                                               std::shared_ptr<Recording> recording_,
                                               std::shared_ptr<RenderThreadPool> renderThreadPool_,
                                               std::shared_ptr<MixPlanContainer> mixPlans_) :
    playback(playback_),
    recording(recording_),
    renderThreadPool(std::move(renderThreadPool_)),
    mixPlans(std::move(mixPlans_))
{
    setMasterGain(1.f);
    dryGain.setGainLinear (static_cast<SampleType> (1));   // at unity from the first block, not ramped up to it
    for (auto& cost : jobCost)
        cost.store (0.0f, std::memory_order_relaxed);
}

template <class SampleType>
void AudioBusRenderer<SampleType>::setNumAudioBusChannels(int numChannels)
{
    // called per block from the audio thread: only narrows the view over
    // the MAX_AUDIO_CHANNELS allocation prepareToPlay made (avoidReallocating)
    if (numChannels != audioBus.getNumChannels()) {
        audioBus.setSize(numChannels, audioBus.getNumSamples(), false, false, true);

        // whether any channel is soloed depends on which channels the bus renders
        applyMuteAndSoloGains();
    }
}

template <class SampleType>
void AudioBusRenderer<SampleType>::prepareToPlay (int samplesPerBlockExpected, double sampleRate_)
{
    sampleRate = sampleRate_;
    recording->setSampleRate(sampleRate);
    // sized once for every channel the bus can carry; setNumAudioBusChannels
    // then never allocates on the audio thread. The channel count is
    // re-narrowed on the next block.
    audioBus.setSize(MAX_AUDIO_CHANNELS, samplesPerBlockExpected);
    
    mainMixBuffer.setSize(2, samplesPerBlockExpected);
    // a partial per job: at most one job per channel
    trackOutput.setSize(2 * MAX_AUDIO_CHANNELS, samplesPerBlockExpected);
    panOutput.setSize(2 * maxWorkerSlots, samplesPerBlockExpected);
    voiceOutput.setSize(maxWorkerSlots, samplesPerBlockExpected);
    sendScratch.setSize(2 * maxWorkerSlots, samplesPerBlockExpected);

    juce::dsp::ProcessSpec spec;
    spec.maximumBlockSize    = samplesPerBlockExpected;
    spec.sampleRate          = sampleRate;
    
    for (auto i = 0; i < MAX_AUDIO_CHANNELS; ++i) {
        
        spec.numChannels = 2;
        panners[i].prepare(spec);
        tapPanners[i].prepare(spec);
        
        spec.numChannels = 1;
        gains[i].setRampDurationSeconds(0.01);
        gains[i].prepare(spec); 
        tapGains[i].setRampDurationSeconds(0.01);
        tapGains[i].prepare(spec);
    }
    
    spec.numChannels = 2;
    dryGain.setRampDurationSeconds(0.01);
    dryGain.prepare(spec);
    for (auto& side : masterGain) {
        side.setRampDurationSeconds (0.01);
        side.prepare (spec);
    }
}

template <class SampleType>
void AudioBusRenderer<SampleType>::process (const ProcessContextNonReplacing<SampleType>& context) noexcept
{
    auto outputBlock = context.getOutputBlock();
    outputBlock.clear();
    const auto outputChannels = static_cast<int> (outputBlock.getNumChannels());

    // the buffers are sized by prepareToPlay; a device handing over a
    // longer block than announced is clamped, never read out of bounds
    jassert (static_cast<int> (outputBlock.getNumSamples()) <= audioBus.getNumSamples());
    const auto numSamples = std::min (static_cast<int> (outputBlock.getNumSamples()), audioBus.getNumSamples());

    const auto audioBusChannels = audioBus.getNumChannels();
    if (audioBusChannels <= 0 || numSamples <= 0)
        return;

    // every view below covers this block's length, not the prepared one
    auto audioBusBlock = AudioBlock<SampleType> (audioBus).getSubBlock (0, static_cast<size_t> (numSamples));
    audioBusBlock.clear();

    buildJobTable (audioBusChannels);
    bucketVoices (audioBusChannels);

    BlockContext ctx;
    ctx.input = context.getInputBlock();

    // the latest plan, if its slots were prepared for this format; effects
    // are float only, so the double instantiation runs none
    if constexpr (std::is_same_v<SampleType, float>)
    {
        if (mixPlans != nullptr)
        {
            // adopted by a command the commander ran just before this
            const auto* plan = mixPlans->getAdopted();
            if (plan != nullptr && plan->hasWork() && plan->sampleRate == sampleRate && numSamples <= plan->maxBlockSize)
                ctx.plan = plan;
            else if (plan != nullptr)
                for (const auto& aux : plan->auxes)   // a skipped plan renders no return: its meters fall
                    aux.state->level[0].store (0.0f, std::memory_order_relaxed), aux.state->level[1].store (0.0f, std::memory_order_relaxed);
        }

        if (ctx.plan != nullptr)
        {
            // the plan's buffers, viewed once here: a job writes its own
            // pairs through the views and never touches the buffers
            if (ctx.plan->numSendPairs > 0)
            {
                ctx.sendOutput = AudioBlock<float> (ctx.plan->sendOutput).getSubBlock (0, static_cast<size_t> (numSamples));
                ctx.sendOutput.clear();   // a send whose channel the bus does not render this block stays silent
            }
            if (! ctx.plan->auxes.empty())
                ctx.auxOutput = AudioBlock<float> (ctx.plan->auxOutput).getSubBlock (0, static_cast<size_t> (numSamples));
            if (ctx.plan->numTapChannels > 0)
            {
                ctx.tapOutput = AudioBlock<float> (ctx.plan->tapOutput).getSubBlock (0, static_cast<size_t> (numSamples));
                ctx.tapOutput.clear();   // a tap whose track the bus does not render this block is silent
            }
            ctx.anyAuxSolo = ctx.plan->anyAuxSolo();
        }
    }
    orderJobs (ctx.plan);

    ctx.audioBus = audioBusBlock;
    ctx.sendScratch = AudioBlock<float> (sendScratch).getSubBlock (0, static_cast<size_t> (numSamples));
    ctx.trackOutput = AudioBlock<SampleType> (trackOutput).getSubBlock (0, static_cast<size_t> (numSamples));
    ctx.panOutput = AudioBlock<SampleType> (panOutput).getSubBlock (0, static_cast<size_t> (numSamples));
    ctx.voiceOutput = AudioBlock<float> (voiceOutput).getSubBlock (0, static_cast<size_t> (numSamples));
    ctx.numSamples = numSamples;
    ctx.stereoMain = outputChannels >= 2 && ! stemExport.load();
    ctx.monoMain = outputChannels == 1 && ! stemExport.load();

    if (sampleRate > 0.0)
        ctx.blockTicks = static_cast<juce::int64> (numSamples / sampleRate * static_cast<double> (juce::Time::getHighResolutionTicksPerSecond()));

    if (ctx.blockTicks > 0 && trackJobSharesEnabled.load (std::memory_order_relaxed))
    {
        ctx.shareTable = 1 - publishedShareTable.load (std::memory_order_relaxed);
        jobShareTables[ctx.shareTable].sequence.fetch_add (1, std::memory_order_relaxed);   // odd: being filled
        std::atomic_thread_fence (std::memory_order_release);   // ... and visibly so before any store into it
        for (auto& slot : jobShareTables[ctx.shareTable].share)
            for (auto j = 0; j < numJobs; ++j)
                slot[j].store (0.0f, std::memory_order_relaxed);
    }

   #if JUCE_DEBUG
    ++blockCounter;
   #endif

    // stage A: one job per track, heaviest first - level by level where a
    // track takes another one as its input, so it finds that one rendered
    auto levelBegin = 0;
    auto trackJob = [this, &ctx, &levelBegin] (int slot, int workerId) noexcept
    {
        const auto job = jobOrder[levelBegin + slot];
        renderTrack (jobs[job], job, workerId, ctx);
    };

    // the pool serves the device callback; a bounce renders serially on
    // the thread that drives it (same code, same samples)
    const auto pooled = renderThreadPool != nullptr && renderThreadPool->isRunning() && ! RenderTiming::isOffline();
    while (levelBegin < numJobs)
    {
        auto levelEnd = levelBegin + 1;
        while (levelEnd < numJobs && jobLevel[jobOrder[levelEnd]] == jobLevel[jobOrder[levelBegin]])
            ++levelEnd;

        if (pooled)
            renderThreadPool->run (levelEnd - levelBegin, trackJob);
        else
            for (auto slot = 0; slot < levelEnd - levelBegin; ++slot)
                trackJob (slot, 0);

        levelBegin = levelEnd;
    }

    // stage B: one job per aux bus, once every send pair is written
    if constexpr (std::is_same_v<SampleType, float>)
    {
        if (ctx.plan != nullptr && (ctx.stereoMain || ctx.monoMain) && ! ctx.plan->auxes.empty())
        {
            const auto numAuxes = static_cast<int> (ctx.plan->auxes.size());
            auto auxJob = [this, &ctx] (int aux, int workerId) noexcept { renderAux (aux, workerId, ctx); };
            if (pooled && numAuxes > 1)
                renderThreadPool->run (numAuxes, auxJob);
            else
                for (auto aux = 0; aux < numAuxes; ++aux)
                    auxJob (aux, 0);
        }
    }

    if (ctx.shareTable >= 0)
    {
        jobShareTables[ctx.shareTable].numJobs.store (numJobs, std::memory_order_relaxed);
        jobShareTables[ctx.shareTable].sequence.fetch_add (1, std::memory_order_release);   // even: complete
        publishedShareTable.store (ctx.shareTable, std::memory_order_release);
    }
    else
    {
        jobShareTables[publishedShareTable.load (std::memory_order_relaxed)].numJobs.store (0, std::memory_order_relaxed);
    }

    // stage C: the mix, in track order
    renderMaster (outputBlock, outputChannels, ctx);
}

template <class SampleType>
int AudioBusRenderer<SampleType>::readTrackJobShares (TrackJobShare* out, int capacity) const noexcept
{
    for (auto attempt = 0; attempt < 4; ++attempt)
    {
        const auto& table = jobShareTables[publishedShareTable.load (std::memory_order_acquire)];
        const auto sequence = table.sequence.load (std::memory_order_acquire);
        if (sequence & 1u)
            continue;   // the audio thread came back to it: the other one is published by now

        const auto count = std::min (table.numJobs.load (std::memory_order_relaxed), capacity);
        for (auto j = 0; j < count; ++j)
        {
            out[j].trackId = table.trackId[j].load (std::memory_order_relaxed);
            for (auto slot = 0; slot < RenderLoadMeter::maxThreadSlots; ++slot)
                out[j].share[slot] = table.share[slot][j].load (std::memory_order_relaxed);
        }

        std::atomic_thread_fence (std::memory_order_acquire);
        if (table.sequence.load (std::memory_order_relaxed) == sequence)
            return count;
    }

    return 0;
}

template <class SampleType>
void AudioBusRenderer<SampleType>::setPan(const int channelNumber, const SampleType newPan)
{
    if (channelNumber >= 0 && channelNumber < MAX_AUDIO_CHANNELS) {
        panners[channelNumber].setPan(newPan);
        tapPanners[channelNumber].setPan(newPan);
    }
}

template <class SampleType>
void AudioBusRenderer<SampleType>::setGain(const int channelNumber, const SampleType newGain)
{
    if (channelNumber >= 0 && channelNumber < MAX_AUDIO_CHANNELS) {
        if (audioChannelData[channelNumber].solo)
            gains[channelNumber].setGainLinear(newGain);
        else if (!audioChannelData[channelNumber].mute)
            gains[channelNumber].setGainLinear(newGain);

        audioChannelData[channelNumber].gain = newGain;
        applyTapGain(channelNumber);
    }
}

template <class SampleType>
void AudioBusRenderer<SampleType>::applyTapGain(const int channelNumber) noexcept
{
    const auto& data = audioChannelData[channelNumber];
    tapGains[channelNumber].setGainLinear((data.mute && !data.solo) ? 0.f : data.gain);
}

template <class SampleType>
void AudioBusRenderer<SampleType>::setMute(const int channelNumber, const bool bMute)
{
    if (channelNumber >= 0 && channelNumber < MAX_AUDIO_CHANNELS) {
        audioChannelData[channelNumber].mute = bMute;
        if (!audioChannelData[channelNumber].solo)
            gains[channelNumber].setGainLinear(bMute ? 0.f : audioChannelData[channelNumber].gain);
        applyTapGain(channelNumber);
    }
}

template <class SampleType>
void AudioBusRenderer<SampleType>::setSolo(const int channelNumber, const bool bSolo)
{
    if (channelNumber >= 0 && channelNumber < MAX_AUDIO_CHANNELS) {
        audioChannelData[channelNumber].solo = bSolo;
        applyMuteAndSoloGains();
    }
}

template <class SampleType>
void AudioBusRenderer<SampleType>::applyMuteAndSoloGains()
{
    auto anySolo = false;
    for (auto c = 0; c < audioBus.getNumChannels(); ++c) {
        if (audioChannelData[c].solo) {
            anySolo = true;
            break;
        }
    }

    for (auto c = 0; c < MAX_AUDIO_CHANNELS; ++c) {
        if (anySolo) {
            if (audioChannelData[c].solo)
                gains[c].setGainLinear(audioChannelData[c].gain);
            else
                gains[c].setGainLinear(0.f);
        }
        else {
            // mute stats apply
            gains[c].setGainLinear(audioChannelData[c].mute ? 0.f : audioChannelData[c].gain);
        }

        // the solo is not for the tracks that take the channel as input
        applyTapGain(c);
    }
}

template <class SampleType>
void AudioBusRenderer<SampleType>::setChannelData(const int channelNumber, const AudioChannelData data)
{
    if (channelNumber >= 0 && channelNumber < MAX_AUDIO_CHANNELS) {
        audioChannelData[channelNumber] = data;
        setPan(channelNumber, data.pan);
        
        setGain(channelNumber, data.gain);
        setMute(channelNumber, data.mute);
        setSolo(channelNumber, data.solo);
    }
}

template <class SampleType>
const AudioChannelData AudioBusRenderer<SampleType>::getChannelData(const int channelNumber) const
{
    if (channelNumber >= 0 && channelNumber < MAX_AUDIO_CHANNELS) {
        return audioChannelData[channelNumber];
    }
    return AudioChannelData();
}

template <class SampleType>
void AudioBusRenderer<SampleType>::setMasterGain(const float newGain)
{
    masterGainValue = newGain;
    applyMasterGains (false);   // the block re-applies them knowing whether the main mix is mono
}

template <class SampleType>
void AudioBusRenderer<SampleType>::setMasterPan (const float newPan)
{
    masterPanValue = newPan;
    applyMasterGains (false);
}

template <class SampleType>
void AudioBusRenderer<SampleType>::setMasterMute (const bool mute)
{
    masterMuted = mute;
    applyMasterGains (false);
}

template <class SampleType>
void AudioBusRenderer<SampleType>::applyMasterGains (const bool monoMain) noexcept
{
    // the aux returns' balance law: the far side stays at the gain, the near one drops; a mono main mix takes
    // the gain alone, its two sides being one
    const auto level = masterMuted ? static_cast<SampleType> (0) : static_cast<SampleType> (masterGainValue);
    const auto balance = monoMain ? static_cast<SampleType> (0) : static_cast<SampleType> (masterPanValue);
    masterGain[0].setGainLinear (level * juce::jmin (static_cast<SampleType> (1), static_cast<SampleType> (1) - balance));
    masterGain[1].setGainLinear (level * juce::jmin (static_cast<SampleType> (1), static_cast<SampleType> (1) + balance));
}

template <class SampleType>
const float AudioBusRenderer<SampleType>::getChannelLevel(const int channelNumber) const
{
    if (channelNumber >= 0 && channelNumber < MAX_AUDIO_CHANNELS)
        return channelLevel[channelNumber].load();

    return 0.f;
}

template <class SampleType>
const float AudioBusRenderer<SampleType>::getRecordingLevel(const int channelNumber) const
{
    if (channelNumber >= 0 && channelNumber < MAX_AUDIO_CHANNELS)
        return recordingLevel[channelNumber].load();

    return 0.f;
}

template <class SampleType>
const float AudioBusRenderer<SampleType>::getMasterLevel(const int channelNumber) const
{
    if (channelNumber >= 0 && channelNumber < 2)
        return masterLevel[channelNumber].load();

    return 0.f;
}

template <class SampleType>
void AudioBusRenderer<SampleType>::resetGains()
{
    // stupid code to avoid smoothing when start processing (start playing)
    for (auto i = 0; i < MAX_AUDIO_CHANNELS; ++i) {
        auto rampDuration = gains[i].getRampDurationSeconds();
        gains[i].setRampDurationSeconds(0.0);
        gains[i].setGainLinear(gains[i].getGainLinear());
        gains[i].setRampDurationSeconds(rampDuration);

        tapGains[i].setRampDurationSeconds(0.0);
        tapGains[i].setGainLinear(tapGains[i].getGainLinear());
        tapGains[i].setRampDurationSeconds(rampDuration);
    }
    
    for (auto& side : masterGain) {
        auto rampDuration = side.getRampDurationSeconds();
        side.setRampDurationSeconds (0.0);
        side.setGainLinear (side.getGainLinear());
        side.setRampDurationSeconds (rampDuration);
    }
}

template <class SampleType>
void AudioBusRenderer<SampleType>::buildJobTable (int audioBusChannels) noexcept
{
    numJobs = 0;
    for (auto busChannel = 0; busChannel < audioBusChannels; ++busChannel)
    {
        if (busChannel == 0 || audioChannelData[busChannel].trackId != audioChannelData[busChannel - 1].trackId)
        {
            auto& job = jobs[numJobs++];
            job.firstChannel = busChannel;
            job.numChannels = 0;
        }
        ++jobs[numJobs - 1].numChannels;
        channelToJob[busChannel] = numJobs - 1;
    }
}

template <class SampleType>
void AudioBusRenderer<SampleType>::orderJobs (const MixPlan* plan) noexcept
{
    for (auto j = 0; j < numJobs; ++j)
    {
        jobLevel[j] = 0;
        if (plan != nullptr)
        {
            const auto trackIndex = plan->trackAtChannel[static_cast<size_t> (jobs[j].firstChannel)];
            if (trackIndex >= 0 && plan->tracks[static_cast<size_t> (trackIndex)].numChannels == jobs[j].numChannels)
                jobLevel[j] = plan->tracks[static_cast<size_t> (trackIndex)].level;
        }
    }

    // insertion sort by level, then by cost, descending: the order is nearly
    // stable from block to block, so this is a pass over the table
    const auto runsBefore = [this] (int a, int b) noexcept
    {
        if (jobLevel[a] != jobLevel[b])
            return jobLevel[a] < jobLevel[b];
        return jobCost[jobs[a].firstChannel].load (std::memory_order_relaxed) > jobCost[jobs[b].firstChannel].load (std::memory_order_relaxed);
    };

    for (auto j = 0; j < numJobs; ++j)
    {
        auto i = j;
        while (i > 0 && runsBefore (j, jobOrder[i - 1]))
        {
            jobOrder[i] = jobOrder[i - 1];
            --i;
        }
        jobOrder[i] = j;
    }
}

template <class SampleType>
const MixPlan::Track* AudioBusRenderer<SampleType>::planTrackOf (const TrackJob& job, const BlockContext& ctx) noexcept
{
    if (ctx.plan == nullptr)
        return nullptr;

    const auto trackIndex = ctx.plan->trackAtChannel[static_cast<size_t> (job.firstChannel)];
    if (trackIndex < 0 || ctx.plan->tracks[static_cast<size_t> (trackIndex)].numChannels != job.numChannels)
        return nullptr;

    return &ctx.plan->tracks[static_cast<size_t> (trackIndex)];
}

template <class SampleType>
void AudioBusRenderer<SampleType>::bucketVoices (int audioBusChannels) noexcept
{
    // Each voice's channel is read once: the message thread may move a
    // voice to another channel (VoiceSource::applyChannelMapping) at any
    // time, and the fill pass must count the voice where the count pass did.
    int count[MAX_AUDIO_CHANNELS] = {};   // per job

    for (auto v = 0; v < MAX_VOICES; ++v)
    {
        auto busChannel = playback->getActiveVoiceChannel (v);

        if (busChannel >= audioBusChannels)
        {
            playback->stopVoiceNow (v);   // see the declaration
            busChannel = -1;
        }

        voiceChannel[v] = busChannel;
        if (busChannel >= 0)
            ++count[channelToJob[busChannel]];
    }

    auto begin = 0;
    for (auto j = 0; j < numJobs; ++j)
    {
        jobs[j].voiceBegin = begin;
        jobs[j].voiceCount = 0;
        begin += count[j];
    }

    for (auto v = 0; v < MAX_VOICES; ++v)
    {
        if (voiceChannel[v] < 0)
            continue;

        auto& job = jobs[channelToJob[voiceChannel[v]]];
        voiceOrder[job.voiceBegin + job.voiceCount++] = v;
    }
}

template <class SampleType>
void AudioBusRenderer<SampleType>::addVoiceOutput (SampleType* busChannel, const float* output, int numSamples) noexcept
{
    if constexpr (std::is_same_v<SampleType, float>)
        juce::FloatVectorOperations::add (busChannel, output, numSamples);
    else
        for (auto s = 0; s < numSamples; ++s)
            busChannel[s] += static_cast<SampleType> (output[s]);
}

template <class SampleType>
void AudioBusRenderer<SampleType>::renderTrack (TrackJob& job, int jobIndex, int workerId, const BlockContext& ctx) noexcept
{
    const auto startTicks = juce::Time::getHighResolutionTicks();
    const auto& audioBusBlock = ctx.audioBus;
    const auto channelEnd = job.firstChannel + job.numChannels;

    renderInput (job, workerId, ctx, audioBusBlock);

    // the track's voices, each into the worker's voice output row, added to its bus channel
    auto* output = ctx.voiceOutput.getChannelPointer (static_cast<size_t> (workerId));
    for (auto i = 0; i < job.voiceCount; ++i)
    {
        const auto busChannel = playback->renderVoice (voiceOrder[job.voiceBegin + i], output, ctx.numSamples);
        if (busChannel >= job.firstChannel && busChannel < channelEnd)
            addVoiceOutput (audioBusBlock.getChannelPointer (static_cast<size_t> (busChannel)), output, ctx.numSamples);
    }

    // the track's inserts, over all of its bus channels at once
    if constexpr (std::is_same_v<SampleType, float>)
    {
        if (const auto* plan = ctx.plan)
        {
            const auto trackIndex = plan->trackAtChannel[static_cast<size_t> (job.firstChannel)];
            if (trackIndex >= 0 && plan->tracks[static_cast<size_t> (trackIndex)].numChannels == job.numChannels)
            {
                const auto& track = plan->tracks[static_cast<size_t> (trackIndex)];
                auto trackBlock = audioBusBlock.getSubsetChannelBlock (static_cast<size_t> (job.firstChannel), static_cast<size_t> (job.numChannels));
                for (auto* slot : track.inserts)
                    slot->process (trackBlock);

                // the fader point: a track quicker than the latest one waits here
                if (auto* delay = track.preFaderDelay.get())
                    delay->process (trackBlock);
            }

            // the pre-fader sends tap here: after the inserts, before the gain
            if ((ctx.stereoMain || ctx.monoMain) && plan->numSendPairs > 0)
                tapSends (job, workerId, ctx, audioBusBlock, true);

            // ... and so do the tracks that take this one as input, through gains of their own
            if (plan->numTapChannels > 0)
                if (const auto* track = planTrackOf (job, ctx))
                    writeTaps (job, *track, workerId, ctx, audioBusBlock);
        }
    }

    // gain and metering per channel
    for (auto k = job.firstChannel; k < channelEnd; ++k) {
        auto channelBlock = audioBusBlock.getSingleChannelBlock (static_cast<size_t> (k));
        ProcessContextReplacing<SampleType> gainContext( channelBlock );
        gains[k].process(gainContext);
        channelLevel[k] = std::abs(channelBlock.findMinAndMax().getEnd());
    }

    if (ctx.stereoMain)
        panIntoPartial (job, jobIndex, workerId, ctx, audioBusBlock);
    else if (ctx.monoMain && ctx.plan != nullptr && ctx.plan->numSendPairs > 0)
        tapSends (job, workerId, ctx, audioBusBlock, false);   // post-fader, unpanned like the mono main mix

   #if JUCE_DEBUG
    burnSimulatedLoad (job, ctx);
   #endif

    // the cost that orders the next block's jobs: a running average, so
    // one slow block (a stretch voice priming) does not reorder everything
    const auto elapsed = static_cast<float> (juce::Time::getHighResolutionTicks() - startTicks);
    auto& cost = jobCost[job.firstChannel];
    cost.store (cost.load (std::memory_order_relaxed) * 0.8f + elapsed * 0.2f, std::memory_order_relaxed);

    if (ctx.shareTable >= 0)
    {
        auto& table = jobShareTables[ctx.shareTable];
        table.share[workerId][jobIndex].store (elapsed / static_cast<float> (ctx.blockTicks), std::memory_order_relaxed);
        table.trackId[jobIndex].store (audioChannelData[job.firstChannel].trackId, std::memory_order_relaxed);
    }
}

template <class SampleType>
void AudioBusRenderer<SampleType>::renderInput (const TrackJob& job, int workerId, const BlockContext& ctx, const AudioBlock<SampleType>& audioBusBlock) noexcept
{
    const auto inputChannels = static_cast<int> (ctx.input.getNumChannels());
    const auto channelEnd = job.firstChannel + job.numChannels;

    // each bus channel is fed by its effective hardware input, or by the
    // track it takes as input: what that one wrote for it a level earlier
    const auto* planTrack = planTrackOf (job, ctx);
    auto silenceReady = false;

    for (auto k = job.firstChannel; k < channelEnd; ++k) {
        AudioBlock<const SampleType> input;

        if (audioChannelData[k].hasTrackInput()) {
            if constexpr (std::is_same_v<SampleType, float>) {
                // the plan knows where the source writes. Silence where it
                // does not (a layout change in flight, a loop of inputs)
                // and in a bounce, which has no input of any kind: an
                // armed channel still records its block, so a take keeps
                // its length
                const auto tap = planTrack != nullptr && ! RenderTiming::isOffline() ? ctx.plan->channels[static_cast<size_t> (k)].inputTap : -1;
                if (tap >= 0) {
                    input = ctx.tapOutput.getSingleChannelBlock (static_cast<size_t> (tap));
                }
                else {
                    // the worker's voice output row, which the voices use only after this
                    auto silence = ctx.voiceOutput.getSingleChannelBlock (static_cast<size_t> (workerId));
                    if (! silenceReady)
                        silence.clear();
                    silenceReady = true;
                    input = silence;
                }
            }
            else {
                continue;   // the taps are float, like the plan that carries them
            }
        }
        else {
            const auto effectiveInput = AudioChannelData::effectiveInputChannel(audioChannelData[k]);
            if (effectiveInput < 0 || effectiveInput >= inputChannels)
                continue;

            input = ctx.input.getSingleChannelBlock (static_cast<size_t> (effectiveInput));
        }

        if (audioChannelData[k].monitor) {
            audioBusBlock.getSingleChannelBlock (static_cast<size_t> (k)).add (input);
        }

        if (audioChannelData[k].record) {
            recordingLevel[k] = std::abs (input.findMinAndMax().getEnd());

            if (auto* recorder = recording->getAudioThreadRecorder(k)) {
                if constexpr (std::is_same_v<SampleType, float>) {
                    auto output = audioBusBlock.getSingleChannelBlock (static_cast<size_t> (k));
                    ProcessContextNonReplacing<float> recContext(input, output);
                    recorder->process( recContext );
                }
                else {
                    // the recorder writes float: convert into the worker's
                    // voice output row, which the voices use only after this
                    auto* recorderInput = ctx.voiceOutput.getChannelPointer (static_cast<size_t> (workerId));
                    const auto* src = input.getChannelPointer (0);
                    for (auto s = 0; s < ctx.numSamples; ++s)
                        recorderInput[s] = static_cast<float> (src[s]);
                    float* channels[] = { recorderInput };
                    AudioBlock<float> recorderBlock (channels, 1, static_cast<size_t> (ctx.numSamples));
                    ProcessContextReplacing<float> recContext (recorderBlock);
                    recorder->process (recContext);
                }
            }
        }
    }
}

template <class SampleType>
void AudioBusRenderer<SampleType>::panIntoPartial (const TrackJob& job, int jobIndex, int workerId, const BlockContext& ctx, const AudioBlock<SampleType>& audioBusBlock) noexcept
{
    const auto channelEnd = job.firstChannel + job.numChannels;

    auto partial = ctx.trackOutput.getSubsetChannelBlock (static_cast<size_t> (2 * jobIndex), 2);
    partial.clear();
    auto panned = ctx.panOutput.getSubsetChannelBlock (static_cast<size_t> (2 * workerId), 2);

    for (auto k = job.firstChannel; k < channelEnd; ++k) {
        const auto toMain = audioChannelData[k].isRoutedToMain();   // a direct out is taken post-gain in stage C, an internal-only channel by nobody but the tracks it feeds

        // the post-fader sends of the channel, if the plan has any
        const std::vector<MixPlan::Send>* sends = nullptr;
        if constexpr (std::is_same_v<SampleType, float>)
        {
            if (ctx.plan != nullptr && k < static_cast<int> (ctx.plan->channels.size()))
            {
                for (const auto& send : ctx.plan->channels[static_cast<size_t> (k)].sends)
                {
                    if (! send.state->preFader.load (std::memory_order_relaxed))
                    {
                        sends = &ctx.plan->channels[static_cast<size_t> (k)].sends;
                        break;
                    }
                }
            }
        }

        if (! toMain && sends == nullptr)
            continue;

        auto channelBlock = audioBusBlock.getSingleChannelBlock (static_cast<size_t> (k));
        panned.clear();
        ProcessContextNonReplacing<SampleType> panContext (channelBlock, panned);
        panners[k].process (panContext);
        if (toMain)
            partial.add (panned);

        if constexpr (std::is_same_v<SampleType, float>)
        {
            if (sends != nullptr)
            {
                // what the main mix gets, scaled by the send's level, into
                // the send's own pair
                auto scratch = ctx.sendScratch.getSubsetChannelBlock (static_cast<size_t> (2 * workerId), 2);
                for (const auto& send : *sends)
                {
                    if (send.state->preFader.load (std::memory_order_relaxed))
                        continue;
                    scratch.copyFrom (panned);
                    send.gain.setGainLinear (MixPlan::sendGainOf (*send.state));
                    ProcessContextReplacing<float> sendContext (scratch);
                    send.gain.process (sendContext);
                    ctx.sendOutput.getSubsetChannelBlock (static_cast<size_t> (2 * send.pair), 2).add (scratch);
                }
            }
        }
    }
}

template <class SampleType>
void AudioBusRenderer<SampleType>::writeTaps (const TrackJob& job, const MixPlan::Track& track, int workerId, const BlockContext& ctx, const AudioBlock<SampleType>& audioBusBlock) noexcept
{
    if constexpr (std::is_same_v<SampleType, float>)
    {
        const auto channelEnd = std::min (job.firstChannel + job.numChannels, static_cast<int> (ctx.plan->channels.size()));
        const auto hasStereoTap = track.stereoTap >= 0;

        auto stereo = hasStereoTap ? ctx.tapOutput.getSubsetChannelBlock (static_cast<size_t> (track.stereoTap), 2) : AudioBlock<float>();
        if (hasStereoTap)
            stereo.clear();

        // a channel nobody takes on its own still goes into the stereo
        // output: through the worker's voice output row, free once the voices are in
        auto scratch = ctx.voiceOutput.getSingleChannelBlock (static_cast<size_t> (workerId));
        auto panned = ctx.panOutput.getSubsetChannelBlock (static_cast<size_t> (2 * workerId), 2);

        for (auto k = job.firstChannel; k < channelEnd; ++k)
        {
            const auto monoTap = ctx.plan->channels[static_cast<size_t> (k)].monoTap;
            const auto inStereo = hasStereoTap && ! audioChannelData[k].isDirectOut();   // a direct out is not part of the track's stereo output
            if (monoTap < 0 && ! inStereo)
                continue;

            auto tapped = monoTap >= 0 ? ctx.tapOutput.getSingleChannelBlock (static_cast<size_t> (monoTap)) : scratch;
            ProcessContextNonReplacing<float> gainContext (audioBusBlock.getSingleChannelBlock (static_cast<size_t> (k)), tapped);
            tapGains[k].process (gainContext);

            if (inStereo)
            {
                panned.clear();
                ProcessContextNonReplacing<float> panContext (tapped, panned);
                tapPanners[k].process (panContext);
                stereo.add (panned);
            }
        }
    }
    else
    {
        juce::ignoreUnused (job, track, workerId, ctx, audioBusBlock);
    }
}

template <class SampleType>
void AudioBusRenderer<SampleType>::tapSends (const TrackJob& job, int workerId, const BlockContext& ctx, const AudioBlock<SampleType>& audioBusBlock, bool preFader) noexcept
{
    if constexpr (std::is_same_v<SampleType, float>)
    {
        const auto* plan = ctx.plan;
        const auto channelEnd = std::min (job.firstChannel + job.numChannels, static_cast<int> (plan->channels.size()));
        auto scratch = ctx.sendScratch.getSubsetChannelBlock (static_cast<size_t> (2 * workerId), 2);

        for (auto k = job.firstChannel; k < channelEnd; ++k)
        {
            const auto& sends = plan->channels[static_cast<size_t> (k)].sends;
            if (sends.empty())
                continue;

            // the panner's balanced rule, without its ramp; a mono main mix
            // has no pan, so the send is the channel on both sides
            auto leftGain = 1.0f;
            auto rightGain = 1.0f;
            if (ctx.stereoMain)
            {
                const auto normalisedPan = 0.5f * (audioChannelData[k].pan + 1.0f);
                leftGain = 2.0f * juce::jmin (0.5f, 1.0f - normalisedPan);
                rightGain = 2.0f * juce::jmin (0.5f, normalisedPan);
            }
            auto channelBlock = audioBusBlock.getSingleChannelBlock (static_cast<size_t> (k));

            for (const auto& send : sends)
            {
                if (send.state->preFader.load (std::memory_order_relaxed) != preFader)
                    continue;
                scratch.getSingleChannelBlock (0).replaceWithProductOf (channelBlock, leftGain);
                scratch.getSingleChannelBlock (1).replaceWithProductOf (channelBlock, rightGain);
                send.gain.setGainLinear (MixPlan::sendGainOf (*send.state));
                ProcessContextReplacing<float> sendContext (scratch);
                send.gain.process (sendContext);
                ctx.sendOutput.getSubsetChannelBlock (static_cast<size_t> (2 * send.pair), 2).add (scratch);
            }
        }
    }
    else
    {
        juce::ignoreUnused (job, workerId, ctx, audioBusBlock, preFader);
    }
}

template <class SampleType>
void AudioBusRenderer<SampleType>::renderAux (int auxIndex, int workerId, const BlockContext& ctx) noexcept
{
    juce::ignoreUnused (workerId);
    if constexpr (std::is_same_v<SampleType, float>)
    {
        const auto& aux = ctx.plan->auxes[static_cast<size_t> (auxIndex)];
        auto out = ctx.auxOutput.getSubsetChannelBlock (static_cast<size_t> (2 * auxIndex), 2);

        // the sends into this bus, in track order
        out.clear();
        for (const auto pair : aux.pairs)
            out.add (ctx.sendOutput.getSubsetChannelBlock (static_cast<size_t> (2 * pair), 2));

        for (auto* slot : aux.inserts)
            slot->process (out);

        // a quicker aux chain waits for the latest one, so the returns join
        // the main mix together
        if (aux.returnDelay != nullptr)
            aux.returnDelay->process (out);

        // the return: gain and pan per side, silence while muted or
        // while another aux is soloed
        float left = 0.0f, right = 0.0f;
        if (ctx.monoMain)
            left = right = MixPlan::auxGainOf (*aux.state, ctx.anyAuxSolo);   // no sides to pan between
        else
            MixPlan::auxGainsOf (*aux.state, ctx.anyAuxSolo, left, right);
        aux.gainLeft.setGainLinear (left);
        aux.gainRight.setGainLinear (right);
        auto leftBlock = out.getSingleChannelBlock (0);
        auto rightBlock = out.getSingleChannelBlock (1);
        ProcessContextReplacing<float> leftContext (leftBlock);
        ProcessContextReplacing<float> rightContext (rightBlock);
        aux.gainLeft.process (leftContext);
        aux.gainRight.process (rightContext);

        aux.state->level[0].store (std::abs (leftBlock.findMinAndMax().getEnd()), std::memory_order_relaxed);
        aux.state->level[1].store (std::abs (rightBlock.findMinAndMax().getEnd()), std::memory_order_relaxed);
    }
    else
    {
        juce::ignoreUnused (auxIndex, ctx);
    }
}

#if JUCE_DEBUG
template <class SampleType>
void AudioBusRenderer<SampleType>::burnSimulatedLoad (const TrackJob& job, const BlockContext& ctx) noexcept
{
    const auto trackId = audioChannelData[job.firstChannel].trackId;
    if (trackId < 0 || trackId >= MAX_AUDIO_CHANNELS)
        return;

    const auto share = simulatedLoad[trackId].load (std::memory_order_relaxed);
    if (share <= 0.0f)
        return;

    // a bursty load lands on one block in eight
    if (simulatedLoadBursty[trackId].load (std::memory_order_relaxed) && (blockCounter & 7u) != 0)
        return;

    const auto until = juce::Time::getHighResolutionTicks() + static_cast<juce::int64> (share * static_cast<float> (ctx.blockTicks));
    while (juce::Time::getHighResolutionTicks() < until)
        ;
}
#endif

template <class SampleType>
void AudioBusRenderer<SampleType>::renderMaster (AudioBlock<SampleType>& outputBlock, int outputChannels, const BlockContext& ctx) noexcept
{
    const auto numSamples = static_cast<size_t> (ctx.numSamples);
    const auto audioBusChannels = static_cast<int> (ctx.audioBus.getNumChannels());
    const auto& audioBusBlock = ctx.audioBus;

    if (stemExport.load()) {
        // offline bounce: identity copy, one output channel per bus channel
        for (auto c = 0; c < std::min (outputChannels, audioBusChannels); c++) {
            outputBlock.getSingleChannelBlock (static_cast<size_t> (c)).add (audioBusBlock.getSingleChannelBlock (static_cast<size_t> (c)));
        }
        return;
    }

    // a one-channel output (a mono device, a mono bounce) gets the main mix
    // summed without pan, through the same master chain as the stereo one
    const auto monoMain = ctx.monoMain;

    auto mainMixBlock = AudioBlock<SampleType> (mainMixBuffer).getSubBlock (0, numSamples);
    if (ctx.stereoMain) {
        mainMixBlock.clear();
        for (auto j = 0; j < numJobs; ++j)
            mainMixBlock.add (ctx.trackOutput.getSubsetChannelBlock (static_cast<size_t> (2 * j), 2));
    }
    else if (monoMain) {
        mainMixBlock.clear();
    }

    for (auto i = 0; i < audioBusChannels; i++) {
        auto channelBlock = audioBusBlock.getSingleChannelBlock (static_cast<size_t> (i));
        const auto destination = audioChannelData[i].outputChannel;
        auto delayed = false;

        if (audioChannelData[i].isRoutedToMain()) {
            if (monoMain) {
                // mono device: the main mix is the plain sum of its channels
                mainMixBlock.getSingleChannelBlock (0).add (channelBlock);
            }
        }
        else if (destination >= 0 && destination < outputChannels) {
            // direct mono out: post channel-gain, no pan, no master gain -
            // but as late as the main mix, whose aux and master stages it skips
            if constexpr (std::is_same_v<SampleType, float>)
            {
                if (ctx.plan != nullptr && i < static_cast<int> (ctx.plan->channels.size()))
                {
                    if (auto* delay = ctx.plan->channels[static_cast<size_t> (i)].directOutDelay.get())
                    {
                        if (! directOutDelayed[i])
                            delay->reset();   // routed here just now: nothing old in the line
                        delay->process (channelBlock);
                        delayed = true;
                    }
                }
            }
            outputBlock.getSingleChannelBlock (static_cast<size_t> (destination)).add (channelBlock);
        }
        // else: routed beyond the current device's outputs, or internal only -> dropped
        if (ctx.plan != nullptr)
            directOutDelayed[i] = delayed;   // a block the plan sat out says nothing about the line
    }

    if (ctx.stereoMain || monoMain) {
        // the master chain and master gain are prepared for the stereo main
        // mix: a mono mix runs through them as two identical channels, of
        // which the first reaches the output
        if (monoMain)
            mainMixBlock.getSingleChannelBlock (1).copyFrom (mainMixBlock.getSingleChannelBlock (0));

        // the dry mix waits for the latest aux chain, so the returns it
        // meets below carry the same moment
        if constexpr (std::is_same_v<SampleType, float>)
            if (ctx.plan != nullptr && ctx.plan->mainDryDelay != nullptr)
                ctx.plan->mainDryDelay->process (mainMixBlock);

        // the dry mix gives way while an aux return is soloed, then the aux
        // returns join it, in strip order; a mono mix takes a return's first
        // side (the sides are the same: unpanned sends, no pan)
        dryGain.setGainLinear (ctx.anyAuxSolo ? static_cast<SampleType> (0) : static_cast<SampleType> (1));
        ProcessContextReplacing<SampleType> dryContext (mainMixBlock);
        if (ctx.anyAuxSolo || dryGain.isSmoothing())   // at unity and settled the multiply is a no-op, so it is skipped
            dryGain.process (dryContext);

        if constexpr (std::is_same_v<SampleType, float>)
        {
            if (ctx.plan != nullptr)
            {
                for (size_t a = 0; a < ctx.plan->auxes.size(); ++a)
                {
                    if (monoMain)
                    {
                        auto side = ctx.auxOutput.getSingleChannelBlock (2 * a);
                        mainMixBlock.getSingleChannelBlock (0).add (side);
                        mainMixBlock.getSingleChannelBlock (1).add (side);
                    }
                    else
                    {
                        mainMixBlock.add (ctx.auxOutput.getSubsetChannelBlock (2 * a, 2));
                    }
                }
            }
        }

        // the master inserts, then master gain + level metering, apply to the main mix only
        if constexpr (std::is_same_v<SampleType, float>)
            if (ctx.plan != nullptr)
                for (auto* slot : ctx.plan->master)
                    slot->process (mainMixBlock);

        // master gain by balance, or silence while muted, per side
        applyMasterGains (monoMain);
        for (size_t m = 0; m < 2; ++m) {
            auto side = mainMixBlock.getSingleChannelBlock (m);
            ProcessContextReplacing<SampleType> gainContext (side);
            masterGain[m].process (gainContext);
        }

        const auto mainOutputs = monoMain ? 1 : 2;
        for (auto m = 0; m < 2; ++m) {
            auto minmax = mainMixBlock.getSingleChannelBlock (static_cast<size_t> (m)).findMinAndMax();
            masterLevel[m].store( std::abs(minmax.getEnd()) );
            if (m < mainOutputs)
                outputBlock.getSingleChannelBlock (static_cast<size_t> (m)).add (mainMixBlock.getSingleChannelBlock (static_cast<size_t> (m)));
        }
    }
}

template <class SampleType>
void AudioBusRenderer<SampleType>::resetInserts() noexcept
{
    if (mixPlans == nullptr)
        return;
    if (const auto* plan = mixPlans->getAdopted())
        plan->resetState();
    for (auto& ran : directOutDelayed)
        ran = false;
}

template <class SampleType>
int AudioBusRenderer<SampleType>::getOutputLatencySamples() const noexcept
{
    if (mixPlans == nullptr)
        return 0;
    if (const auto* plan = mixPlans->getAdopted())
        return plan->latency.atOutput (stemExport.load());
    return 0;
}

template <class SampleType>
int AudioBusRenderer<SampleType>::getPreFaderLatencySamples() const noexcept
{
    if (mixPlans == nullptr)
        return 0;
    if (const auto* plan = mixPlans->getAdopted())
        return plan->latency.preFader;
    return 0;
}

template <class SampleType>
double AudioBusRenderer<SampleType>::getEffectTailSeconds() const noexcept
{
    if (mixPlans == nullptr)
        return 0.0;
    if (const auto* plan = mixPlans->getAdopted())
        return plan->tailSeconds (stemExport.load());
    return 0.0;
}

template class AudioBusRenderer<float>;
template class AudioBusRenderer<double>;

} // namespace audium
