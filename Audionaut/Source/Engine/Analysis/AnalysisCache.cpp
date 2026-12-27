//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#include <iostream>

#include "AnalysisCache.h"

namespace audium {

const char* AnalysisCache::fileName = "AnalysisData.json";

std::string analysisTypeToString(AnalysisType analysisType)
{
    switch (analysisType) {
        case AnalysisType::Segments: return "segments";
        case AnalysisType::Onsets:   return "onsets";
        case AnalysisType::Beats:    return "beats";
    }
    jassertfalse;
    return "unknown";
}

std::optional<AnalysisType> analysisTypeFromString(const std::string& name)
{
    if (name == "segments") return AnalysisType::Segments;
    if (name == "onsets")   return AnalysisType::Onsets;
    if (name == "beats")    return AnalysisType::Beats;

    // the names from the Essentia days
    if (name == "sbic")        return AnalysisType::Segments;
    if (name == "onset")       return AnalysisType::Onsets;
    if (name == "beat_degara") return AnalysisType::Beats;
    if (name == "beat")        return AnalysisType::Beats;

    return std::nullopt;
}

std::string analysisTypesToString(const std::vector<AnalysisType>& types)
{
    std::string csv;
    for (auto type : types)
    {
        if (! csv.empty())
            csv += ",";
        csv += analysisTypeToString(type);
    }
    return csv;
}

std::vector<AnalysisType> analysisTypesFromString(const std::string& csv)
{
    std::vector<AnalysisType> types;
    for (auto token : juce::StringArray::fromTokens(juce::String(csv), ",", {}))
        if (auto type = analysisTypeFromString(token.trim().toStdString()))
            types.push_back(*type);
    return types;
}

std::string AnalysisCache::makeKey(const juce::String& path,
                                   juce::int64 size,
                                   juce::int64 modificationTime,
                                   AnalysisType analysisType)
{
    // Combine the analysis type with the file identity (path + size +
    // modification time) so that a changed file yields a different key and
    // therefore misses any stale entry.
    juce::String key;
    key << (int) analysisType << "|"
        << path << "|"
        << juce::String(size) << "|"
        << juce::String(modificationTime);

    return key.toStdString();
}

std::string AnalysisCache::makeKey(const juce::File& audioFile,
                                   AnalysisType analysisType)
{
    return makeKey(audioFile.getFullPathName(),
                   audioFile.getSize(),
                   audioFile.getLastModificationTime().toMilliseconds(),
                   analysisType);
}

std::optional<std::vector<float>> AnalysisCache::get(const juce::File& audioFile,
                                                     AnalysisType analysisType) const
{
    const std::lock_guard<std::mutex> lock(mutex);

    const auto it = entries.find(makeKey(audioFile, analysisType));
    if (it == entries.end())
        return std::nullopt;

    return it->second.segments;
}

std::optional<float> AnalysisCache::getBpm(const juce::File& audioFile,
                                           AnalysisType analysisType) const
{
    const std::lock_guard<std::mutex> lock(mutex);

    const auto it = entries.find(makeKey(audioFile, analysisType));
    if (it == entries.end())
        return std::nullopt;

    return it->second.bpm;
}

std::unordered_map<std::string, std::vector<float>>
    AnalysisCache::getAll(AnalysisType analysisType) const
{
    const std::lock_guard<std::mutex> lock(mutex);

    std::unordered_map<std::string, std::vector<float>> result;
    for (const auto& [key, entry] : entries)
        if (entry.type == analysisType)
            result[entry.path] = entry.segments;

    return result;
}

void AnalysisCache::put(const juce::File& audioFile,
                        AnalysisType analysisType,
                        std::vector<float> result,
                        float bpm)
{
    const std::lock_guard<std::mutex> lock(mutex);

    Entry entry;
    entry.type = analysisType;
    entry.path = audioFile.getFullPathName().toStdString();
    entry.size = audioFile.getSize();
    entry.modificationTime = audioFile.getLastModificationTime().toMilliseconds();
    entry.segments = std::move(result);
    entry.bpm = bpm;

    entries[makeKey(audioFile, analysisType)] = std::move(entry);
    ++generation;
}

void AnalysisCache::rebaseAudioFolder(const juce::File& newAudioFolder)
{
    const std::lock_guard<std::mutex> lock(mutex);

    // Re-keying changes the map keys, so build a fresh map.
    std::unordered_map<std::string, Entry> rebased;
    rebased.reserve(entries.size());

    for (auto& [key, entry] : entries) {
        const auto newFile = newAudioFolder.getChildFile(juce::File(entry.path).getFileName());
        if (newFile.existsAsFile()) {
            entry.path = newFile.getFullPathName().toStdString();
            entry.size = newFile.getSize();
            entry.modificationTime = newFile.getLastModificationTime().toMilliseconds();
        }

        auto newKey = makeKey(juce::String(entry.path), entry.size,
                              entry.modificationTime, entry.type);
        rebased[std::move(newKey)] = std::move(entry);
    }

    entries = std::move(rebased);
    ++generation;
}

void AnalysisCache::clear()
{
    const std::lock_guard<std::mutex> lock(mutex);
    entries.clear();
    ++generation;
}

void AnalysisCache::copyFrom(const AnalysisCache& other)
{
    if (&other == this)
        return;

    // copied out under the other's lock, then put in under ours: never both at once
    std::unordered_map<std::string, Entry> copied;
    {
        const std::lock_guard<std::mutex> lock(other.mutex);
        copied = other.entries;
    }

    const std::lock_guard<std::mutex> lock(mutex);
    entries = std::move(copied);
    ++generation;
}

void AnalysisCache::mergeFrom(const AnalysisCache& other)
{
    if (&other == this)
        return;

    std::unordered_map<std::string, Entry> copied;
    {
        const std::lock_guard<std::mutex> lock(other.mutex);
        copied = other.entries;
    }

    if (copied.empty())
        return;

    const std::lock_guard<std::mutex> lock(mutex);
    for (auto& [key, entry] : copied)
        entries.insert_or_assign(key, std::move(entry));
    ++generation;
}

size_t AnalysisCache::size() const
{
    const std::lock_guard<std::mutex> lock(mutex);
    return entries.size();
}

bool AnalysisCache::writeToJson(json& output)
{
    const std::lock_guard<std::mutex> lock(mutex);

    output["version"] = dataVersion;

    const bool relative = serializationFolder != juce::File();

    auto records = json::array();
    for (const auto& [key, entry] : entries) {
        // Store paths relative to the project folder so the sidecar survives
        // the whole package being moved on disk.
        const auto storedPath = relative
            ? juce::File(entry.path).getRelativePathFrom(serializationFolder)
            : juce::String(entry.path);

        json record;
        record["type"] = analysisTypeToString(entry.type);
        record["path"] = storedPath.toStdString();
        record["size"] = entry.size;
        record["mtime"] = entry.modificationTime;
        record["segments"] = entry.segments;
        record["bpm"] = entry.bpm;
        records.push_back(std::move(record));
    }
    output["entries"] = std::move(records);

    return true;
}

bool AnalysisCache::readFromJson(json& input, bool /*rebuild*/)
{
    const std::lock_guard<std::mutex> lock(mutex);

    entries.clear();
    ++generation;

    // Results written by another version describe analyses that no longer
    // produce them, so they are dropped rather than trusted - see dataVersion.
    const auto version = input.value("version", 0);

    if (version != dataVersion)
    {
        std::cout << "AnalysisCache: discarding analysis data written by version "
                  << version << " (this build expects " << dataVersion
                  << "); affected files will be analysed again." << std::endl;
        return true;
    }

    if (! input.contains("entries") || ! input["entries"].is_array())
        return true;

    const bool relative = serializationFolder != juce::File();

    for (const auto& record : input["entries"]) {
        if (! record.contains("type") || ! record.contains("path")
            || ! record.contains("segments"))
            continue;

        const auto type = analysisTypeFromString(record["type"].get<std::string>());
        if (! type.has_value())
            continue; // unknown/future analysis type - skip gracefully

        // Resolve the stored (relative) path against the current project folder
        // so the entry points at the file's new location if the package moved.
        const auto storedPath = juce::String(record["path"].get<std::string>());
        const auto absolutePath = relative
            ? serializationFolder.getChildFile(storedPath).getFullPathName()
            : storedPath;

        Entry entry;
        entry.type = *type;
        entry.path = absolutePath.toStdString();
        entry.size = record.value("size", (juce::int64) 0);
        entry.modificationTime = record.value("mtime", (juce::int64) 0);
        entry.segments = record["segments"].get<std::vector<float>>();
        entry.bpm = record.value("bpm", 0.0f);

        // Reconstruct the identity key from the resolved path + stored fields so
        // an unchanged file hits on a later get().
        auto key = makeKey(absolutePath, entry.size,
                           entry.modificationTime, entry.type);
        entries[std::move(key)] = std::move(entry);
    }

    return true;
}

bool AnalysisCache::saveToFolder(const juce::File& projectFolder)
{
    // Nothing to persist - don't create an empty sidecar.
    if (size() == 0)
        return true;

    if (! projectFolder.isDirectory())
        return false;

    const auto file = projectFolder.getChildFile(fileName);

    // Serialise entry paths relative to the project folder.
    serializationFolder = projectFolder;

    bool wrote = false;
    juce::TemporaryFile temp(file);
    if (auto out = std::unique_ptr<juce::FileOutputStream>(temp.getFile().createOutputStream())) {
        json content;
        if (! out->failedToOpen() && writeToJson(content)) {
            writeJsonText(*out, content);
            out->flush();
            wrote = true;
        }
    }
    // The output stream is closed here (out went out of scope) before we swap
    // the temporary file into place.
    const bool success = wrote && temp.overwriteTargetFileWithTemporary();

    serializationFolder = juce::File();
    return success;
}

bool AnalysisCache::loadFromFolder(const juce::File& projectFolder)
{
    clear();

    const auto file = projectFolder.getChildFile(fileName);
    if (! file.existsAsFile() || file.getSize() == 0)
        return true; // no (usable) sidecar - project simply has no analysis data

    juce::FileInputStream in(file);
    if (! in.openedOk())
        return false;

    // Resolve stored relative paths against the current project folder.
    serializationFolder = projectFolder;
    bool success = false;
    try
    {
        const auto text = readJsonText(in);
        if (text.empty())
            throw std::runtime_error("empty input string");

        auto content = json::parse(text);
        success = readFromJson(content, true);
    }
    catch (const std::exception& ex)
    {
        // Derived data only: a truncated or hand-edited sidecar must never
        // block a project open or escape into a timer callback. Drop what was
        // read and let the affected files be analysed again.
        std::cout << "AnalysisCache: ignoring unreadable " << fileName
                  << " (" << ex.what() << ")" << std::endl;
        clear();
    }
    serializationFolder = juce::File();
    return success;
}

} // namespace audium
