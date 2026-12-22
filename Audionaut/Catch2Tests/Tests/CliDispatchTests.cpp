#include <algorithm>

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include "Cli/CliDispatch.h"

using namespace audium;

namespace {

juce::ArgumentList makeArgs (const juce::String& commandLine)
{
    return juce::ArgumentList ("audionaut-cli", commandLine);
}

} // namespace

SCENARIO ("cli dispatch fall-through and matching", "[cli]")
{
    cli::CliContext context;
    context.quiet = true;

    GIVEN ("inputs that name no verb") {
        THEN ("dispatch returns the not-performed sentinel") {
            REQUIRE (cli::performCliCommand (makeArgs (""), context) == cli::cliCommandNotPerformed);
            REQUIRE (cli::performCliCommand (makeArgs ("frobnicate"), context) == cli::cliCommandNotPerformed);
            REQUIRE (cli::performCliCommand (makeArgs ("--json"), context) == cli::cliCommandNotPerformed);
            // a file path, as passed when double-clicking / `Audionaut foo.audium`
            REQUIRE (cli::performCliCommand (makeArgs ("/tmp/somewhere/foo.audium"), context)
                     == cli::cliCommandNotPerformed);
        }
    }

    GIVEN ("an unknown verb reported in --json mode") {
        nlohmann::json envelope;
        context.envelopeSink = [&envelope] (const nlohmann::json& e) { envelope = e; };

        THEN ("the standard error envelope names the verb and the known commands") {
            REQUIRE (cli::failUnknownCommand (makeArgs ("frobnicate foo.audium"), context) == cli::exitUsage);
            REQUIRE (envelope["ok"] == false);
            REQUIRE (envelope["error"]["code"] == "unknown_command");
            const auto message = envelope["error"]["message"].get<std::string>();
            REQUIRE (message.find ("frobnicate") != std::string::npos);
            REQUIRE (message.find ("move-clip") != std::string::npos);

            REQUIRE (cli::failUnknownCommand (makeArgs (""), context) == cli::exitUsage);
            REQUIRE (envelope["error"]["code"] == "unknown_command");
        }
    }

    GIVEN ("a known verb with unusable arguments") {
        THEN ("the command runs and reports a usage error, not the sentinel") {
            REQUIRE (cli::performCliCommand (makeArgs ("info"), context) == cli::exitUsage);
            REQUIRE (cli::performCliCommand (makeArgs ("export /nope/missing.audium"), context)
                     == cli::exitUsage);
        }
    }

    GIVEN ("the command table") {
        THEN ("all verbs are present with handlers and help text") {
            auto& commands = cli::getCliCommands();
            REQUIRE (commands.size() == 40);

            for (auto verb : { "info", "create", "import", "export", "analyze", "auto-edit", "assemble",
                               "split", "create-region", "set-region",
                               "remove-clip", "move-clip", "place-clip", "cleanup-regions",
                               "clip-gain", "clip-fades", "clip-speed",
                               "remove-track", "remove-channel", "track-pan", "track-volume",
                               "track-input", "track-output",
                               "create-track", "set-track", "set-tempo", "transport", "set-main-gain",
                               "add-insert", "remove-insert", "set-insert", "list-effects",
                               "scan-plugins", "scan-plugin",
                               "add-aux", "remove-aux", "set-aux", "set-send", "remove-send", "separate" }) {
                auto found = std::find_if (commands.begin(), commands.end(),
                                           [verb] (auto& spec) { return spec.verb == verb; });
                REQUIRE (found != commands.end());
                REQUIRE (found->run != nullptr);
                REQUIRE (found->usage.isNotEmpty());
                REQUIRE (found->shortHelp.isNotEmpty());
            }
        }
    }
}
