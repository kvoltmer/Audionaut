//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#pragma once

#include <nlohmann/json.hpp>

namespace audium {

class EffectSlot;
class InsertChain;
class AuxBus;
class AuxBusContainer;
struct SendState;

class AudiumEngine;
class AudioChannelData;

namespace cli {

/**
 * @brief Walks the engine's containers into a compact JSON summary.
 *
 * Unlike AudiumEngine::writeToJson (the full persistence format), this is a
 * stable, human/agent-oriented digest: tempo, tracks, their clips (position,
 * duration, region and source file) and the loaded audio resources. Reused
 * by `info` and intended for reuse by a future MCP wrapper.
 */
nlohmann::json makeProjectSummary (AudiumEngine& engine);

/**
 * One insert as the summary and the insert verbs report it: index, type,
 * name, enabled flag and state. One shape for both, so an agent reads the
 * same object from `info` and from `add-insert`.
 */
nlohmann::json describeInsert (const EffectSlot& slot, int index);

/** A chain as an array of describeInsert(). */
nlohmann::json describeInserts (const InsertChain& chain);

/** One send as the summary and set-send report it: aux id, level, preFader, mute. */
nlohmann::json describeSend (int auxId, const SendState& state);

/**
 * Where a channel strip takes its input from, as the summary and track-input
 * report it: {"kind":"device","channel":N} (with "default":true when the strip
 * follows its own number), or {"kind":"track","track":A} with "channel":N or
 * "side":"left"|"right".
 */
nlohmann::json describeChannelInput (const AudioChannelData& data);

/** Where a channel strip goes, as the summary and track-output report it: {"kind":"main"}, {"kind":"internal"} or {"kind":"device","channel":N}. */
nlohmann::json describeChannelOutput (const AudioChannelData& data);

/** An aux bus as the summary and the aux verbs report it: id, name, gain, pan, mute, solo, inserts. */
nlohmann::json describeAux (const AuxBus& bus);

/** The aux buses in strip order, each describeAux(). */
nlohmann::json describeAuxBuses (const AuxBusContainer& buses);

} // namespace cli
} // namespace audium
