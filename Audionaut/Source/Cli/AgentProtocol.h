//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#pragma once

#include <optional>
#include <string>
#include <vector>
#include <JuceHeader.h>
#include <nlohmann/json.hpp>

namespace audium {
namespace cli {
namespace agent {

using json = nlohmann::json;

/**
 * The wire contract between a CLI/MCP invocation and a running app that holds
 * the project it addresses.
 *
 * The app writes `Project.json` only when the user saves, so a verb that goes
 * to the file sees the project as last saved - and saving its own work back
 * overwrites a document the user never asked to have written. When the app
 * holds the project, the verb is handed to it instead: state is serialized
 * from the live graph on demand and edits stay in memory until the user saves.
 *
 * Discovery is a marker file rather than a derived port. A port derived from
 * the project path can be occupied by an unrelated process, and then the app
 * holds the project, nobody answers, and the CLI writes the file anyway -
 * exactly the failure this exists to prevent. The marker says who to talk to,
 * and its pid says whether they are still there.
 */

/** Bumped when the message shapes change; the host serves anything <= its own. */
constexpr int protocolVersion = 1;

/** Identifies our own host, so a stale pid belonging to something else is caught. */
constexpr const char* appIdentifier = "Audionaut";

/** The marker a hosting app leaves beside Project.json. */
constexpr const char* hostMarkerFileName = "Host.json";

/** Set to "0" to make every verb ignore a running host and use the file. */
constexpr const char* routingDisabledEnvVar = "AUDIONAUT_AGENT_ROUTING";

/** Set to a directory to look for the running apps' entries there and nowhere
    else (the test suites do). */
constexpr const char* hostRegistryEnvVar = "AUDIONAUT_AGENT_REGISTRY";

/** What a hosting app published about itself. */
struct HostMarker
{
    int protocol = 0;
    int pid = 0;
    int port = 0;
    juce::File project;
};

/** @brief The .audium package holding `projectFileOrPackage`, or the file's own
           directory when it is a loose Project.json. */
juce::File projectPackageFor (const juce::File& projectFileOrPackage);

/** @brief The marker's location for a project file or package. */
juce::File markerFileFor (const juce::File& projectFileOrPackage);

/**
 * @brief Publishes a marker for `projectFile` on `port`.
 * @return False (with `error` set) when the marker could not be written - the
 *         caller must then not consider itself to be hosting.
 */
bool writeHostMarker (const juce::File& projectFile, int port, std::string& error);

/**
 * @brief Whether two paths name the same directory on disk, however each is
 *        spelled (through a symlink, say). False when either does not exist.
 */
bool isSameDirectory (const juce::File& first, const juce::File& second);

/** @brief Removes any marker beside `projectFile`. */
void removeHostMarker (const juce::File& projectFile);

/**
 * @brief Reads the marker beside `projectFile`, if a live host left one.
 *
 * Returns nothing when there is no marker, it does not parse, or its pid is
 * gone - a crashed app leaves its marker behind, so the pid is what separates
 * a host from a leftover. A stale marker whose pid has been recycled survives
 * this check and is caught by the handshake instead.
 *
 * Nothing either for a marker that came along with a copy: a package
 * duplicated while it was open carries the original's marker, and the
 * original, still there under the path the marker names, is the one that is
 * held. (A package renamed while open keeps its marker: what it names is gone,
 * so it cannot be told from the held one, and the client refuses.)
 */
std::optional<HostMarker> readHostMarker (const juce::File& projectFile);

/** @brief Whether routing is switched off for this process. */
bool routingDisabled();

// ==== documents that were never saved ======================================

/**
 * @brief The address of the document in `package` while it was never saved:
 *        the Project.json the package does not have yet.
 *
 * The app keeps a never-saved document in a temp package that holds its audio
 * and its crash-recovery snapshot but no project file. The host is published
 * under this address all the same, so the marker, the handshake and the verbs
 * treat the document like a saved one - only nothing can be read from the file.
 */
juce::File unsavedDocumentFileIn (const juce::File& package);

/**
 * @brief Whether `package` is a never-saved document a running app holds: a
 *        project package without a project file, with a live marker in it.
 *
 * Only the app can answer for such a document. Always false while routing is
 * switched off, as nobody would be asked.
 */
bool isHeldUnsavedPackage (const juce::File& package);

// ==== the registry of running apps ==========================================

/**
 * The marker says who holds a project whose path is known. The registry is
 * for the other direction: which documents are open at all - the only way to
 * a never-saved one, whose temp package nobody outside the app can name. Each
 * hosting app keeps one entry there, named after its pid.
 */

/** What a running app says about the document it holds. */
struct OpenDocument
{
    juce::File package;
    juce::String name;
    bool saved = false;
    int pid = 0;
};

/** @brief Where an app of this process's kind keeps its entry. */
juce::File hostRegistryDirectory();

/**
 * @brief Where to look for the running apps' entries.
 *
 * On macOS that is the app's sandbox container as well: a console binary
 * outside the sandbox resolves the application-data folder differently from
 * the app it is looking for.
 */
std::vector<juce::File> hostRegistryDirectories();

/**
 * @brief Publishes this process's entry for `projectFile` in `registryDirectory`.
 * @return False (with `error` set) when the entry could not be written.
 */
bool writeRegistryEntry (const juce::File& registryDirectory, const juce::File& projectFile,
                         int port, std::string& error);

/** @brief Removes this process's entry from `registryDirectory`. */
void removeRegistryEntry (const juce::File& registryDirectory);

/**
 * @brief The documents the running apps hold, as found in `registryDirectories`.
 *
 * An entry counts only while the marker in its package names the same live
 * process and port: a crashed app leaves its entry behind, and a recycled pid
 * should not bring a document back that nobody holds. (Entry and marker of
 * one crashed app agree with each other; such a document is listed for as
 * long as some process has its pid and its temp package exists, and a verb
 * sent there is refused as unreachable.)
 */
std::vector<OpenDocument> readOpenDocuments (const std::vector<juce::File>& registryDirectories);

// ==== message shapes ========================================================

/** @brief The greeting a host sends as soon as a client connects. */
json makeHello (const juce::File& project, int hostPid);

/**
 * @brief A verb and the client's working directory, for the host to run.
 *
 * `group` says which agent session and task the command belongs to
 * (`{"session", "task"}`, either may be empty): the host groups the edits of
 * one task into one undo step. A host that predates it ignores the field.
 *
 * `stream` asks the host to send the verb's log lines and progress as they
 * happen (makeLog / makeProgress) instead of collecting the log into the
 * result. A host that predates streaming ignores the field and batches, and a
 * client that predates it ignores the extra kinds - so neither end needs a
 * protocol bump to talk to the other.
 */
json makeCommand (const juce::File& project, const juce::File& workingDirectory,
                  const juce::StringArray& argv, bool stream = true,
                  const json& group = json::object());

/** @brief A finished verb: its exit code, its result envelope and its log. */
json makeResult (int exitCode, const json& envelope, const juce::StringArray& log);

/** @brief One log line of a running verb, for a client that asked to stream. */
json makeLog (const juce::String& line);

/** @brief How far a running verb has got, for a client that asked to stream. */
json makeProgress (double fraction, const juce::String& message);

/**
 * @brief Whether `hello` came from a host of ours serving `project`.
 *
 * Guards against a recycled pid, a different application answering on the
 * port, and a host too new to understand us.
 */
bool helloMatches (const json& hello, const juce::File& project);

json encode (const json& message);
bool decode (const juce::MemoryBlock& block, json& message);
juce::MemoryBlock toBlock (const json& message);

} // namespace agent
} // namespace cli
} // namespace audium
