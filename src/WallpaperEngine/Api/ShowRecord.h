#pragma once

#include <nlohmann/json.hpp>
#include <optional>
#include <string>

namespace WallpaperEngine::Api {
// What the daemon remembers about the wallpaper on screen, as plain data with no application
// or GL dependency so a unit test can build it.

/** The show on screen: the wallpaper id, the client's UI id, and the args it was shown with. */
struct ShowRecord {
    std::string id;
    std::string uiId;
    nlohmann::json args = nlohmann::json::object ();
};

/** The wallpaper layer of the fit window, from the show's fit arg or set-fit. */
struct Fit {
    float zoom = 1.0f;
    float panX = 0.0f;
    float panY = 0.0f;
};

nlohmann::json toJson (const ShowRecord& record);
/** A record from a state file: {id, ui_id, args}, or a bare show-args object; an old res word
 *  in the args loads as the two clamp numbers. */
ShowRecord showRecordFromJson (const nlohmann::json& j);
/** a fit from a state-file or show-arg object: missing keys default, bad types default, values clamp */
Fit fitFromJson (const nlohmann::json& j);

/** The title of the wallpaper last shown and the status id it was shown under. */
struct ShownTitle {
    std::string id;
    std::string title;
};

/** Keeps the loaded project's title for `id`, so status can name it after the project is gone; no loaded
 * project keeps nothing. */
void keepTitle (ShownTitle& kept, const std::string& id, const std::optional<std::string>& loaded);

/** The status title for `id`: the loaded project's, else the kept one when it was kept for `id`, else "". */
std::string statusTitle (const ShownTitle& kept, const std::string& id, const std::optional<std::string>& loaded);
} // namespace WallpaperEngine::Api
