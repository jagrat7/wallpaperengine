#include "ShowRecord.h"

#include <algorithm>

using namespace WallpaperEngine::Api;

// the state file is hand-editable: a missing key is the default, a stray type or an
// out-of-range value lands on the contract's bounds instead of throwing
Fit WallpaperEngine::Api::fitFromJson (const nlohmann::json& j) {
    Fit fit;

    if (!j.is_object ()) {
	return fit;
    }

    const auto number = [&j] (const char* key, const float fallback) {
	return j.contains (key) && j[key].is_number () ? j[key].get<float> () : fallback;
    };

    fit.zoom = std::clamp (number ("zoom", 1.0f), 1.0f, 2.0f);
    fit.panX = std::clamp (number ("pan_x", 0.0f), -1.0f, 1.0f);
    fit.panY = std::clamp (number ("pan_y", 0.0f), -1.0f, 1.0f);
    return fit;
}

nlohmann::json WallpaperEngine::Api::toJson (const ShowRecord& record) {
    return { { "id", record.id }, { "ui_id", record.uiId }, { "args", record.args } };
}

namespace {
void migrateRes (nlohmann::json& args) {
    if (!args.contains ("res") || !args["res"].is_string () || args.contains ("ssfactor")
	|| args.contains ("clampcomposites")) {
	return;
    }

    const auto res = args["res"].get<std::string> ();
    args.erase ("res");

    if (res == "wallpaper") {
	args["ssfactor"] = 0.0;
	args["clampcomposites"] = 0.0;
    } else if (res == "screen") {
	args["ssfactor"] = 1.0;
	args["clampcomposites"] = 1.0;
    } else if (res == "sharpfx") {
	args["ssfactor"] = 1.0;
	args["clampcomposites"] = 0.0;
    }
}
} // namespace

ShowRecord WallpaperEngine::Api::showRecordFromJson (const nlohmann::json& j) {
    ShowRecord record;

    if (!j.is_object ()) {
	return record;
    }

    record.id = j.value ("id", "");
    record.uiId = j.value ("ui_id", "");
    record.args = j.contains ("args") && j["args"].is_object () ? j["args"] : nlohmann::json::object ();

    // a bare show-args object carries its identity inline
    if (record.id.empty () && record.args.empty () && j.contains ("id")) {
	record.args = j;
    } else if (record.args.empty () && !j.contains ("args")) {
	record.args = j;
    }

    migrateRes (record.args);
    return record;
}

void WallpaperEngine::Api::keepTitle (
    ShownTitle& kept, const std::string& id, const std::optional<std::string>& loaded
) {
    if (loaded.has_value ()) {
	kept = { .id = id, .title = *loaded };
    }
}

std::string WallpaperEngine::Api::statusTitle (
    const ShownTitle& kept, const std::string& id, const std::optional<std::string>& loaded
) {
    if (loaded.has_value ()) {
	return *loaded;
    }

    return kept.id == id ? kept.title : "";
}
