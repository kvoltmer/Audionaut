//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#include "SelectionManager.h"
#include "Selectable.h"
#include "Engine/Group/AudioTrackContainer.h"
#include "Engine/Group/AudioTrack.h"
#include "Engine/Region/AudioRegion.h"
#include "Engine/PlayList/PlayListItem.h"
#include "Engine/Channel/AudioChannel.h"
#include "Engine/PlayList/PlayListContainer.h"
#include "Engine/AudiumEngine.h"
#include "Engine/PlayList/PlayListScheduler.h"
#include "Engine/Undo/UndoableEdit.h"
#include "Engine/Region/AudioRegionContainer.h"

namespace audium {

std::shared_ptr<PlayListItem> SelectionManager::firstSelectedClip() const
{
    for (const auto& object : selectedObjects)
        if (auto item = std::dynamic_pointer_cast<PlayListItem>(object))
            return item;

    return nullptr;
}

std::vector<std::shared_ptr<PlayListItem>> SelectionManager::selectedClips() const
{
    std::vector<std::shared_ptr<PlayListItem>> clips;
    for (const auto& object : selectedObjects)
        if (auto clip = std::dynamic_pointer_cast<PlayListItem>(object))
            clips.push_back(clip);

    return clips;
}

void SelectionManager::deselectAll() {
    auto objects = selectedObjects;
    for (auto object : objects)
        object->setSelected(false);
    
    jassert(selectedObjects.size() == 0);
}

const SelectionContextType SelectionManager::getSelectionContext() const {
    
    if (selectedObjects.size() > 0) {
        auto object = selectedObjects.front();
        if (AudioTrack* track = dynamic_cast<AudioTrack*>(object.get())) {
            return audio_track;
        }
        if (ResourceGroup* subgroup = dynamic_cast<ResourceGroup*>(object.get())) {
            return sub_group;
        }
        else if (AudioChannel* channel = dynamic_cast<AudioChannel*>(object.get())) {
            return audio_channel;
        }
        else if (AudioRegion* region = dynamic_cast<AudioRegion*>(object.get())) {
            return audio_region;
        }
        else if (PlayListItem* playListItem = dynamic_cast<PlayListItem*>(object.get())) {
            return play_list_item;
        }
        else {
            jassertfalse;
        }
    }
    return invalid_context;
}

void SelectionManager::copySelectedToClipboard() {
        
    json jout, json_lola;
    
    switch (auto context = getSelectionContext()) {
        case play_list_item:
            for (auto object : selectedObjects) {
                if (PlayListItem* playListItem = dynamic_cast<PlayListItem*>(object.get())) {
                    json j;
                    playListItem->writeToJson(j);
                    jout["play_list_items"] += j;
                }
            }
            break;
        case audio_track:
            for (auto object : selectedObjects) {
                if (AudioTrack* audioTrack = dynamic_cast<AudioTrack*>(object.get())) {
                    json track;
                    audioTrack->writeToJson(track);
                    jout["audio_tracks"] += track;
                }
            }
            break;

        case audio_region:
            for (auto object : selectedObjects) {
                if (AudioRegion* audioRegion = dynamic_cast<AudioRegion*>(object.get())) {
                    json j;
                    audioRegion->writeToJson(j);
                    jout["audio_regions"] += j;
                }
            }
            break;
            
        default:
            break;
    }
    
    
    json_lola["lola"] = jout;
    
    juce::String jsonText = json_lola.dump(2);
    
    std::cout << jsonText << std::endl;
    
    juce::SystemClipboard::copyTextToClipboard (jsonText);
}


bool SelectionManager::canParseFromClipboard() {
    
    try
    {
        auto txt = juce::SystemClipboard::getTextFromClipboard().toStdString();
        
        if (json::accept(txt))
        {
            json data = json::parse(txt);
            if (data.contains("lola")) {
                return true;
            }
        }
    }
    catch (std::exception &e)
    {
        std::cout << e.what() << std::endl;
    }
    return false;
}

void SelectionManager::pasteFromClipboard(std::shared_ptr<AudiumEngine> audiumEngine,
                                          bool duplicateAction) {
    try {
        json data = json::parse(juce::SystemClipboard::getTextFromClipboard().toStdString());
        std::cout << data.dump(2) << std::endl;
        pasteFromJson(data, audiumEngine, duplicateAction);
    }
    catch (std::exception &e) {
        std::cout << e.what() << std::endl;
    }
}

void SelectionManager::pasteFromJson(const json& data,
                                     std::shared_ptr<AudiumEngine> audiumEngine,
                                     bool duplicateAction) {
    try {
        if (data.contains("lola")) {
            auto lolaData = data["lola"];
            applyAsUndoableEdit(*audiumEngine->getAudioTrackContainer(), [&]
            {
                if (lolaData.contains("play_list_items")) {
                    pastePlayListItems(lolaData, audiumEngine, duplicateAction);
                }
                else if (lolaData.contains("audio_tracks")) {
                    auto jsonTracks = lolaData["audio_tracks"];

                    for (auto& jsonTrack : jsonTracks) {
                        auto audioTrack = audiumEngine->getAudioTrackContainer()->createNewAudioTrack(juce::String());

                        if (audioTrack->readFromJson(jsonTrack, true)) {
                            audioTrack->getViewState().setColour(audiumEngine->getAudioTrackContainer()->getNewAudioTrackColour());
                            audioTrack->setAudioTrackName(audioTrack->getAudioTrackName() + "-cpy");
                        }
                    }
                }
                else if (lolaData.contains("audio_regions")) {
                    auto jsonRegions = lolaData["audio_regions"];

                    for (auto& jsonRegion : jsonRegions) {
                        if (jsonRegion.contains("track_id") &&
                            jsonRegion.contains("resource_group_id")) {
                            // the source track/group may be gone since the copy - skip, don't crash
                            auto track_id = jsonRegion.at("track_id").get<int>();
                            auto audioTrack = audiumEngine->getAudioTrackContainer()->getAudioTrack(track_id);
                            if (audioTrack != nullptr) {
                                auto resourceGroupId = jsonRegion.at("resource_group_id").get<int>();
                                std::shared_ptr<ResourceGroup> resourceGroup;
                                if (audioTrack->resourceGroupContainer->objectExistsAtIndex(resourceGroupId))
                                    resourceGroup = audioTrack->resourceGroupContainer->getObjects()[(size_t) resourceGroupId];
                                if (resourceGroup != nullptr) {
                                    std::string name;
                                    if (jsonRegion.contains("name"))
                                        name = jsonRegion.at("name").get<std::string>();
                                    auto newName = resourceGroup->getAudioRegionContainer()->getUniqueName(name);
                                    auto region = resourceGroup->getAudioRegionContainer()->createRegion(audioTrack, resourceGroup);
                                    region->readFromJson(jsonRegion, false);
                                    region->setName(newName);
                                }
                            }
                        }
                    }
                }
                return true;
            },
            "Paste Objects(s)");
        }
    }
    catch (std::exception &e) {
        std::cout << e.what() << std::endl;
    }
}

void SelectionManager::pastePlayListItems(const json &input,
                                          std::shared_ptr<AudiumEngine> audiumEngine,
                                          bool duplicateAction)
{
    // deselect all and select newly created item below
    deselectAll();
    
    auto jsonPlayListItems = input["play_list_items"];
    if (! jsonPlayListItems.is_array() || jsonPlayListItems.empty())
        return;
    
    // TODO: paste multiple objects
    auto& jsonElement = jsonPlayListItems.front();
    if (jsonElement.contains("track_id")) {
        
        // the source track may have been deleted since the copy
        auto track_id = jsonElement.at("track_id").get<int>();
        auto audioTrack = audiumEngine->getAudioTrackContainer()->getAudioTrack(track_id);
        if (audioTrack == nullptr)
            return;
        
        auto playListContainer = audioTrack->getPlayListContainer();
        if (playListContainer != nullptr) {
            if (auto playListItem = playListContainer->createPlayListItemFromJson(jsonElement)) {
                playListContainer->playListItems.push_back(playListItem);
                
                // adapt position
                auto newPos = audiumEngine->getPlayListScheduler()->getAbsolutePosition(audium::clocks);
                if (duplicateAction)
                    newPos = playListItem->getAbsolutePositionRange(audium::clocks).getEnd();
  
                newPos = playListContainer->findNextFreePosition(newPos, audium::clocks);
                
                playListItem->setAbsolutePosition(newPos, audium::clocks);
                
                playListItem->setSelected(true);
            }
            
            playListContainer->sortByPosition();
        }
    }
}



} // namespace audium
