//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#include <filesystem>
#include <system_error>

#include "Cli/AgentProtocol.h"
#include "Engine/Project/ProjectFileStore.h"
#include "Util/Preferences.h"

#if JUCE_WINDOWS
 #include <windows.h>
#else
 #include <unistd.h>
#endif

namespace audium {
namespace cli {
namespace agent {

namespace {

int currentProcessId()
{
#if JUCE_WINDOWS
    return (int) GetCurrentProcessId();
#else
    return (int) getpid();
#endif
}

/** Both ends must agree on one spelling of a package path. */
juce::String canonicalKey (const juce::File& projectFileOrPackage)
{
    return projectPackageFor (projectFileOrPackage).getFullPathName().trimCharactersAtEnd ("/\\");
}

std::filesystem::path nativePath (const juce::File& file)
{
   #if JUCE_WINDOWS
    return std::filesystem::path (file.getFullPathName().toWideCharPointer());
   #else
    return std::filesystem::path (file.getFullPathName().toRawUTF8());
   #endif
}

constexpr const char* registryFolderName = "AgentHosts";

juce::File registryEntryFor (const juce::File& registryDirectory, int pid)
{
    return registryDirectory.getChildFile (juce::String (pid) + ".json");
}

} // namespace

juce::File projectPackageFor (const juce::File& projectFileOrPackage)
{
    if (projectFileOrPackage.isDirectory())
        return projectFileOrPackage;

    return projectFileOrPackage.getParentDirectory();
}

juce::File markerFileFor (const juce::File& projectFileOrPackage)
{
    return projectPackageFor (projectFileOrPackage).getChildFile (hostMarkerFileName);
}

bool writeHostMarker (const juce::File& projectFile, int port, std::string& error)
{
    const auto package = projectPackageFor (projectFile);

    if (! package.isDirectory()) {
        error = "no project package to publish the marker in";
        return false;
    }

    json marker = { { "protocol", protocolVersion },
                    { "app",      appIdentifier },
                    { "pid",      currentProcessId() },
                    { "port",     port },
                    { "project",  canonicalKey (projectFile).toStdString() } };

    if (! markerFileFor (projectFile).replaceWithText (marker.dump (2))) {
        error = "could not write " + std::string (hostMarkerFileName);
        return false;
    }

    return true;
}

bool isSameDirectory (const juce::File& first, const juce::File& second)
{
    if (! first.isDirectory() || ! second.isDirectory())
        return false;

    if (first == second)
        return true;

    std::error_code error;
    return std::filesystem::equivalent (nativePath (first), nativePath (second), error) && ! error;
}

void removeHostMarker (const juce::File& projectFile)
{
    markerFileFor (projectFile).deleteFile();
}

std::optional<HostMarker> readHostMarker (const juce::File& projectFile)
{
    const auto file = markerFileFor (projectFile);

    if (! file.existsAsFile())
        return {};

    try {
        const auto parsed = json::parse (file.loadFileAsString().toStdString());

        HostMarker marker;
        marker.protocol = parsed.value ("protocol", 0);
        marker.pid      = parsed.value ("pid", 0);
        marker.port     = parsed.value ("port", 0);
        marker.project  = juce::File (juce::String (parsed.value ("project", std::string())));

        if (parsed.value ("app", std::string()) != appIdentifier)
            return {};

        if (marker.port <= 0 || marker.pid <= 0)
            return {};

        // A crashed app leaves its marker behind; the pid is what separates a
        // live host from the leftovers.
        if (! ProjectFileStore::isProcessAlive (marker.pid))
            return {};

        // it came along with a copy of the package: the original is still
        // where the marker says, and that is the one the host holds
        if (marker.project.isDirectory() && ! isSameDirectory (marker.project, projectPackageFor (projectFile)))
            return {};

        return marker;
    }
    catch (const std::exception&) {
        return {};
    }
}

bool routingDisabled()
{
    return juce::SystemStats::getEnvironmentVariable (routingDisabledEnvVar, "") == "0";
}

juce::File unsavedDocumentFileIn (const juce::File& package)
{
    return package.getChildFile (ProjectFileStore::projectFileName);
}

bool isHeldUnsavedPackage (const juce::File& package)
{
    if (routingDisabled())
        return false;

    if (! package.isDirectory() || ! package.getFileName().endsWith (ProjectFileStore::projectFileExtension))
        return false;

    if (unsavedDocumentFileIn (package).existsAsFile())
        return false;

    return readHostMarker (package).has_value();
}

juce::File hostRegistryDirectory()
{
    return Preferences::applicationDataDirectory().getChildFile (registryFolderName);
}

std::vector<juce::File> hostRegistryDirectories()
{
    if (const auto overridden = juce::SystemStats::getEnvironmentVariable (hostRegistryEnvVar, {});
        overridden.isNotEmpty())
        return { juce::File (overridden) };

    std::vector<juce::File> directories { hostRegistryDirectory() };

   #if JUCE_MAC
    // Inside the sandbox this path lies within the container and does not
    // exist; outside, it is where the sandboxed app publishes.
    const auto inContainer = Preferences::macSandboxLibraryDirectory()
                                 .getChildFile (Preferences::applicationDataDirectory().getFileName())
                                 .getChildFile (registryFolderName);
    if (inContainer != directories.front())
        directories.push_back (inContainer);
   #endif

    return directories;
}

bool writeRegistryEntry (const juce::File& registryDirectory, const juce::File& projectFile,
                         int port, std::string& error)
{
    if (! registryDirectory.isDirectory() && ! registryDirectory.createDirectory()) {
        error = "could not create " + registryDirectory.getFullPathName().toStdString();
        return false;
    }

    // what crashed apps left behind: nobody else will ever remove it
    for (const auto& file : registryDirectory.findChildFiles (juce::File::findFiles, false, "*.json"))
        if (const auto pid = file.getFileNameWithoutExtension().getIntValue();
            pid > 0 && pid != currentProcessId() && ! ProjectFileStore::isProcessAlive (pid))
            file.deleteFile();

    const auto package = projectPackageFor (projectFile);
    const auto saved = projectFile.existsAsFile();

    json entry = { { "protocol", protocolVersion },
                   { "app",      appIdentifier },
                   { "pid",      currentProcessId() },
                   { "port",     port },
                   { "project",  canonicalKey (projectFile).toStdString() },
                   { "name",     (saved ? package.getFileNameWithoutExtension() : juce::String ("Untitled")).toStdString() },
                   { "saved",    saved } };

    if (! registryEntryFor (registryDirectory, currentProcessId()).replaceWithText (entry.dump (2))) {
        error = "could not write the entry in " + registryDirectory.getFullPathName().toStdString();
        return false;
    }

    return true;
}

void removeRegistryEntry (const juce::File& registryDirectory)
{
    registryEntryFor (registryDirectory, currentProcessId()).deleteFile();
}

std::vector<OpenDocument> readOpenDocuments (const std::vector<juce::File>& registryDirectories)
{
    std::vector<OpenDocument> documents;

    for (auto& directory : registryDirectories) {
        for (const auto& file : directory.findChildFiles (juce::File::findFiles, false, "*.json")) {
            try {
                const auto parsed = json::parse (file.loadFileAsString().toStdString());

                if (parsed.value ("app", std::string()) != appIdentifier)
                    continue;

                OpenDocument document;
                document.package = juce::File (juce::String (parsed.value ("project", std::string())));
                document.name    = juce::String (parsed.value ("name", std::string()));
                document.saved   = parsed.value ("saved", false);
                document.pid     = parsed.value ("pid", 0);

                // The marker is what a verb will go by, so it has the last
                // word. The port has to agree as well: after a crash entry and
                // marker both stay, and with the pid reused by some process
                // they would vouch for each other - unless that process is an
                // app of ours, which then wrote a marker with its own port.
                const auto marker = readHostMarker (document.package);
                if (! marker.has_value() || marker->pid != document.pid
                    || marker->port != parsed.value ("port", 0))
                    continue;

                const auto known = std::any_of (documents.begin(), documents.end(), [&document] (const OpenDocument& other) {
                    return other.package == document.package;
                });
                if (! known)
                    documents.push_back (std::move (document));
            }
            catch (const std::exception&) {
                // not an entry of ours
            }
        }
    }

    return documents;
}

json makeHello (const juce::File& project, int hostPid)
{
    return { { "protocol",   protocolVersion },
             { "kind",       "hello" },
             { "app",        appIdentifier },
             { "appVersion", ProjectInfo::versionString },
             { "project",    canonicalKey (project).toStdString() },
             { "hostPid",    hostPid } };
}

json makeCommand (const juce::File& project, const juce::File& workingDirectory,
                  const juce::StringArray& argv, bool stream, const json& group)
{
    auto arguments = json::array();
    for (auto& argument : argv)
        arguments.push_back (argument.toStdString());

    return { { "protocol", protocolVersion },
             { "kind",     "command" },
             { "project",  canonicalKey (project).toStdString() },
             { "cwd",      workingDirectory.getFullPathName().toStdString() },
             { "argv",     arguments },
             { "stream",   stream },
             { "group",    group } };
}

json makeResult (int exitCode, const json& envelope, const juce::StringArray& log)
{
    auto lines = json::array();
    for (auto& line : log)
        lines.push_back (line.toStdString());

    return { { "protocol", protocolVersion },
             { "kind",     "result" },
             { "exitCode", exitCode },
             { "envelope", envelope },
             { "log",      lines } };
}

json makeLog (const juce::String& line)
{
    return { { "protocol", protocolVersion },
             { "kind",     "log" },
             { "line",     line.toStdString() } };
}

json makeProgress (double fraction, const juce::String& message)
{
    return { { "protocol", protocolVersion },
             { "kind",     "progress" },
             { "fraction", fraction },
             { "message",  message.toStdString() } };
}

bool helloMatches (const json& hello, const juce::File& project)
{
    if (! hello.is_object())
        return false;

    if (hello.value ("kind", std::string()) != "hello")
        return false;

    if (hello.value ("app", std::string()) != appIdentifier)
        return false;

    // A host that speaks a newer protocol than we do is not ours to talk to;
    // the caller reports that rather than falling back to writing the file.
    if (hello.value ("protocol", 0) > protocolVersion)
        return false;

    return hello.value ("project", std::string()) == canonicalKey (project).toStdString();
}

json encode (const json& message)
{
    return message;
}

bool decode (const juce::MemoryBlock& block, json& message)
{
    try {
        message = json::parse (std::string (static_cast<const char*> (block.getData()), block.getSize()));
        return message.is_object();
    }
    catch (const std::exception&) {
        return false;
    }
}

juce::MemoryBlock toBlock (const json& message)
{
    const auto text = message.dump();
    return juce::MemoryBlock (text.data(), text.size());
}

} // namespace agent
} // namespace cli
} // namespace audium
