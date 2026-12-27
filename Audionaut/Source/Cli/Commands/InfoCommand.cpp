//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#include <iostream>

#include "Cli/Commands/Commands.h"
#include "Engine/Project/ProjectSerializer.h"
#include "Engine/Project/ProjectFileStore.h"
#include "Cli/AgentProtocol.h"
#include "Cli/CommandSession.h"
#include "Cli/ProjectSummary.h"

namespace audium {
namespace cli {

int runInfo (const juce::ArgumentList& args, CliContext& context)
{
    auto projectFile = resolveProjectFile (args);
    if (projectFile == juce::File())
        return context.fail (exitUsage, "usage", "info requires an existing <project.audium>");

    // Installed before the session so engine prints during construction,
    // the command and teardown all land on stderr in --json mode. The result
    // envelope is immune - CliContext captured the real stdout at startup.
    ScopedCoutToStderr guard (context.json);
    int openFailure = exitFailure;
    auto session = openProjectSession (projectFile, CommandAccess::readOnly, context, openFailure);
    if (! session)
        return openFailure;

    nlohmann::json result;
    if (args.containsOption ("--raw")) {
        json full;
        session->getProjectSerializer()->writeToJson (full);
        result = full;
    }
    else {
        result = makeProjectSummary (*session.get());
    }

    if (context.json)
        return context.ok (result);

    std::cout << result.dump (2) << std::endl;
    return exitOk;
}

int runOpenDocuments (const juce::ArgumentList&, CliContext& context)
{
    // Read from what the running apps published; none of them is asked, so
    // this answers while an app is busy with a verb or a render too.
    auto documents = nlohmann::json::array();
    for (const auto& document : agent::readOpenDocuments (agent::hostRegistryDirectories()))
        documents.push_back ({ { "project", document.package.getFullPathName().toStdString() },
                               { "name",    document.name.toStdString() },
                               { "saved",   document.saved } });

    context.log (juce::String (static_cast<int> (documents.size())) + " open documents");
    return context.ok ({ { "documents", documents } });
}

} // namespace cli
} // namespace audium
