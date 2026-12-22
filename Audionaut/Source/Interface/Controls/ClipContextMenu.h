//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#pragma once

#include <JuceHeader.h>
#include "Engine/AudiumEngine.h"
#include "Engine/Export/PlayListItemExport.h"
#include "Engine/PlayList/PlayListItem.h"
#include "Engine/Region/AudioRegion.h"
#include "Engine/Resource/AudioResource.h"
#include "Interface/Controls/LevelMeter.h"
#include "Interface/Dialogs/AudioFileLocator.h"
#include "Interface/LookAndFeel/AudiumLookAndFeel.h"

/**
 * The context menu of a clip - the clip header in the arrangement and the
 * clip's row in the playlist table show the same one: "Export...", and for
 * each audio file the clip plays "Locate Audio File..." while the file is
 * missing, "Replace Audio File..." while it is there. Owns the export while
 * the file chooser and the export run, so it lives as long as the component
 * showing it.
 */
class ClipContextMenu
{
public:
    /**
     * Shows the menu for a right click on owner. The clip is looked up when
     * the menu opens, for its files, and again once "Export..." is chosen
     * (nullptr: nothing to export).
     */
    void show (juce::Component& owner,
               std::shared_ptr<audium::AudiumEngine> audiumEngine,
               std::function<std::shared_ptr<audium::PlayListItem>()> clip)
    {
        juce::PopupMenu m;
        m.addItem (TRANS ("Export..."), [this,
                                         safeOwner = juce::Component::SafePointer<juce::Component> (&owner),
                                         audiumEngine,
                                         clip]
        {
            if (safeOwner == nullptr)
                return;
            if (auto item = clip()) {
                exporter = std::make_unique<audium::PlayListItemExport> (audiumEngine, item, true);
                exporter->exportItem();
            }
        });

        addFileItems (m, clip());

        m.setLookAndFeel (&owner.getLookAndFeel());
        m.showMenuAsync (juce::PopupMenu::Options().withStandardItemHeight (AudiumLookAndFeel::popupMenuItemHeight));
    }

private:
    struct ClipFile
    {
        juce::File file;
        bool missing = false;
    };

    /// The files the clip plays, each once, in channel order; none while it is being recorded.
    static std::vector<ClipFile> filesOf (const std::shared_ptr<audium::PlayListItem>& item)
    {
        std::vector<ClipFile> files;
        if (item == nullptr || item->getRegion() == nullptr)
            return files;

        for (const auto& resource : item->getRegion()->getAudioResources()) {
            if (resource == nullptr || resource->isRecording())
                continue;

            const auto file = resource->getLocalFile();
            if (file == juce::File())
                continue;

            const auto known = std::any_of (files.begin(), files.end(),
                                            [&file] (const ClipFile& other) { return other.file == file; });
            if (! known)
                files.push_back ({ file, resource->isMissing() });
        }
        return files;
    }

    /// "Locate Audio File..." / "Replace Audio File..."; a clip of several files names each.
    static void addFileItems (juce::PopupMenu& m, const std::shared_ptr<audium::PlayListItem>& item)
    {
        const auto files = filesOf (item);
        if (files.empty())
            return;

        m.addSeparator();
        for (const auto& clipFile : files) {
            auto text = clipFile.missing ? TRANS ("Locate Audio File...") : TRANS ("Replace Audio File...");
            if (files.size() > 1)
                text = (clipFile.missing ? TRANS ("Locate") : TRANS ("Replace")) + " " + clipFile.file.getFileName() + "...";

            juce::PopupMenu::Item menuItem (text);
            menuItem.setAction ([file = clipFile.file]
            {
                // the application owns the file chooser; there is none in a headless build
                if (auto* locator = dynamic_cast<AudioFileLocator*> (juce::JUCEApplication::getInstance()))
                    locator->askUserToLocateAudioFile (file);
            });

            // a missing file stands out in the menu
            if (clipFile.missing)
                menuItem.setColour (MeterColours::red);

            m.addItem (std::move (menuItem));
        }
    }

    std::unique_ptr<audium::PlayListItemExport> exporter;
};
