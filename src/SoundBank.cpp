#include "../include/SoundBank.h"
#include "ResourceIO.h"

#include <nlohmann/json.hpp>

namespace Orpheus {

Status SoundBank::LoadFromJsonFile(const std::string &jsonPath) {
  auto text = Detail::ReadResourceText(jsonPath, provider_);
  if (!text)
    return text.GetError();
  auto status = LoadFromJson(text.Value());
  if (!status)
    return Error(status.GetError().Code(),
                 "Bank '" + jsonPath + "': " + status.GetError().Message());
  return status;
}

Status SoundBank::LoadFromJson(const std::string &text) {
  try {
    nlohmann::json j = nlohmann::json::parse(text);

    if (!j.is_array())
      return Error(ErrorCode::InvalidFormat, "Sound bank must be a JSON array");
    SoundBank staged;
    for (const auto &eventJson : j) {
      auto result = staged.RegisterEventFromJson(eventJson.dump());
      if (!result)
        return result;
    }
    for (auto &[name, event] : staged.events)
      events[name] = std::move(event);
    return Ok();
  } catch (const std::exception &e) {
    return Error(ErrorCode::JsonParseError, e.what());
  }
}

Status SoundBank::RegisterEventFromJson(const std::string &jsonString) {
  try {
    nlohmann::json j = nlohmann::json::parse(jsonString);

    EventDescriptor ed;
    ed.name = j.value("name", "");
    ed.path = j.value("sound", "");
    ed.bus = j.value("bus", "Master");

    if (j.contains("volume") && j["volume"].is_array() &&
        j["volume"].size() >= 2) {
      ed.volumeMin = j["volume"][0].get<float>();
      ed.volumeMax = j["volume"][1].get<float>();
    } else if (j.contains("volume") && j["volume"].is_number()) {
      ed.volumeMin = ed.volumeMax = j["volume"].get<float>();
    }

    if (j.contains("pitch") && j["pitch"].is_array() &&
        j["pitch"].size() >= 2) {
      ed.pitchMin = j["pitch"][0].get<float>();
      ed.pitchMax = j["pitch"][1].get<float>();
    } else if (j.contains("pitch") && j["pitch"].is_number()) {
      ed.pitchMin = ed.pitchMax = j["pitch"].get<float>();
    }

    ed.stream = j.value("stream", false);
    ed.priority = static_cast<uint8_t>(j.value("priority", 128));
    ed.maxDistance = j.value("maxDistance", 100.0f);
    ed.startDelay = j.value("startDelay", 0.0f);
    ed.interval = j.value("interval", 0.0f);
    ed.loopPlaylist = j.value("loopPlaylist", false);

    if (j.contains("sounds") && j["sounds"].is_array()) {
      for (const auto &sound : j["sounds"]) {
        ed.sounds.push_back(sound.get<std::string>());
      }
    }

    std::string modeStr = j.value("playlistMode", "Single");
    if (modeStr == "Sequential")
      ed.playlistMode = PlaylistMode::Sequential;
    else if (modeStr == "Shuffle")
      ed.playlistMode = PlaylistMode::Shuffle;
    else if (modeStr == "Random")
      ed.playlistMode = PlaylistMode::Random;
    else
      ed.playlistMode = PlaylistMode::Single;

    if (j.contains("parameters") && j["parameters"].is_object()) {
      for (auto &[key, value] : j["parameters"].items()) {
        ed.parameters[key] = value.get<std::string>();
      }
    }

    if (ed.name.empty()) {
      return Error(ErrorCode::InvalidFormat, "Event missing 'name' field");
    }

    RegisterEvent(ed);
    return Ok();
  } catch (const std::exception &e) {
    return Error(ErrorCode::JsonParseError, e.what());
  }
}

void SoundBank::RegisterEvent(const EventDescriptor &ed) {
  events[ed.name] = ed;
}

Result<EventDescriptor> SoundBank::FindEvent(const std::string &name) {
  auto it = events.find(name);
  if (it == events.end()) {
    return Error(ErrorCode::EventNotFound, "Event not found: " + name);
  }
  return it->second;
}

} // namespace Orpheus
