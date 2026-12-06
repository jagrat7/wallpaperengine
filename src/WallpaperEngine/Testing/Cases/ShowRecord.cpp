#include <catch2/catch_test_macros.hpp>

#include <nlohmann/json.hpp>
#include <optional>
#include <string>

#include "WallpaperEngine/Api/ShowRecord.h"

using namespace WallpaperEngine::Api;

namespace {
nlohmann::json parse (const char* text) { return nlohmann::json::parse (text); }
} // namespace

TEST_CASE ("a show record round-trips through json", "[show]") {
    const ShowRecord record { .id = "222", .uiId = "p9", .args = { { "id", "222" }, { "speed", 1.5 } } };
    const auto back = showRecordFromJson (toJson (record));

    CHECK (back.id == "222");
    CHECK (back.uiId == "p9");
    CHECK (back.args == record.args);
}

TEST_CASE ("the show on screen loads from a state file that still carries lane fields", "[show]") {
    const auto state = parse (
	R"({"version":2,"current":{"id":"222","ui_id":"222","args":{"id":"222","speed":1.5}},)"
	R"("rotation":{"entries":[],"interval_s":900,"order":"shuffle","enabled":true},)"
	R"("lanes":[{"id":"all","playlist":"default","walk":["111"],"cursor":0}],)"
	R"("playlists":[{"slug":"default","entries":[]}],"groups":[],"schedule":{"enabled":false}})"
    );
    const auto current = showRecordFromJson (state.at ("current"));

    CHECK (current.id == "222");
    CHECK (current.uiId == "222");
    CHECK (current.args == parse (R"({"id":"222","speed":1.5})"));
}

TEST_CASE ("a bare show-args object and a malformed record load without throwing", "[show]") {
    const auto bare = showRecordFromJson (parse (R"({"id":"5","speed":2})"));
    CHECK (bare.id == "5");
    CHECK (bare.args == parse (R"({"id":"5","speed":2})"));

    CHECK (showRecordFromJson (nlohmann::json ()).id.empty ());
    CHECK (showRecordFromJson (parse ("[1,2]")).args.empty ());
    CHECK (showRecordFromJson (parse (R"({"id":"7","args":"nope"})")).args.empty ());
}

TEST_CASE ("a persisted res word in show args loads as the two clamp numbers", "[show]") {
    CHECK (
	showRecordFromJson (parse (R"({"id":"1","args":{"id":"1","res":"sharpfx","speed":2}})")).args
	== parse (R"({"id":"1","speed":2,"ssfactor":1.0,"clampcomposites":0.0})")
    );
    CHECK (
	showRecordFromJson (parse (R"({"id":"2","res":"wallpaper"})")).args
	== parse (R"({"id":"2","ssfactor":0.0,"clampcomposites":0.0})")
    );
    CHECK (
	showRecordFromJson (parse (R"({"id":"3","args":{"id":"3","res":"screen"}})")).args
	== parse (R"({"id":"3","ssfactor":1.0,"clampcomposites":1.0})")
    );
    CHECK (
	showRecordFromJson (parse (R"({"id":"5","args":{"res":"wallpaper","ssfactor":2}})")).args
	== parse (R"({"res":"wallpaper","ssfactor":2})")
    );
    CHECK (showRecordFromJson (parse (R"({"id":"6","args":{"id":"6","res":"half"}})")).args == parse (R"({"id":"6"})"));
}

TEST_CASE ("a fit from a hand-edited value cannot escape the contract", "[show]") {
    const auto fit = fitFromJson (parse (R"({"zoom":1.5,"pan_x":0.25,"pan_y":-0.5})"));
    CHECK (fit.zoom == 1.5f);
    CHECK (fit.panX == 0.25f);
    CHECK (fit.panY == -0.5f);

    // out of range clamps, a wrong type is the default, a missing block is identity
    const auto clamped = fitFromJson (parse (R"({"zoom":9.0,"pan_x":-3.0,"pan_y":"up"})"));
    CHECK (clamped.zoom == 2.0f);
    CHECK (clamped.panX == -1.0f);
    CHECK (clamped.panY == 0.0f);

    const auto mistyped = fitFromJson (parse ("3"));
    CHECK (mistyped.zoom == 1.0f);
    CHECK (mistyped.panX == 0.0f);
    CHECK (mistyped.panY == 0.0f);
}

TEST_CASE ("the title kept at a release names the wallpaper while no project is loaded", "[show]") {
    ShownTitle kept;
    REQUIRE (statusTitle (kept, "1505438974", std::nullopt).empty ());

    keepTitle (kept, "1505438974", std::string ("Deep Space"));
    REQUIRE (statusTitle (kept, "1505438974", std::nullopt) == "Deep Space");
    REQUIRE (statusTitle (kept, "2105138680", std::nullopt).empty ());
    REQUIRE (statusTitle (kept, "1505438974", std::string ("Loaded")) == "Loaded");

    // a release with nothing loaded keeps the earlier title
    keepTitle (kept, "2105138680", std::nullopt);
    REQUIRE (statusTitle (kept, "1505438974", std::nullopt) == "Deep Space");
}
