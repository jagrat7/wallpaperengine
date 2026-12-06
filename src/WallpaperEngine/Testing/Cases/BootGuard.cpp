#include <catch2/catch_test_macros.hpp>

#include <nlohmann/json.hpp>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "WallpaperEngine/Application/BootGuard.h"
#include "WallpaperEngine/Logging/Log.h"

using namespace WallpaperEngine::Application;

namespace {
nlohmann::json boot (const bool survived) { return { { "t", 1 }, { "survived", survived } }; }

const std::string HELD_SHOW = "Held an automatic show: the restore was refused after two quick crashes.";

BootGuard held () {
    BootGuard guard;
    guard.evaluate (nlohmann::json::array ({ boot (false), boot (false) }));
    return guard;
}

size_t occurrences (const std::string& text, const std::string& line) {
    size_t count = 0;

    for (auto at = text.find (line); at != std::string::npos; at = text.find (line, at + line.size ())) {
	count++;
    }

    return count;
}
} // namespace

TEST_CASE ("two unsurvived boots refuse the restore and set the flag", "[bootguard]") {
    BootGuard pair;
    CHECK (pair.evaluate (nlohmann::json::array ({ boot (false), boot (false) })));
    CHECK (pair.restoreRefused ());

    BootGuard full;
    CHECK (full.evaluate (nlohmann::json::array ({ boot (true), boot (false), boot (false) })));
    CHECK (full.restoreRefused ());
}

TEST_CASE ("a successful show clears the refused flag", "[bootguard]") {
    BootGuard guard;
    REQUIRE (guard.evaluate (nlohmann::json::array ({ boot (false), boot (false) })));
    guard.wallpaperShown ();
    CHECK_FALSE (guard.restoreRefused ());
}

TEST_CASE ("a normal boot history does not refuse the restore", "[bootguard]") {
    CHECK_FALSE (BootGuard {}.restoreRefused ());

    const std::vector<nlohmann::json> histories = {
	nlohmann::json::array (),
	nlohmann::json::array ({ boot (false) }),
	nlohmann::json::array ({ boot (false), boot (true) }),
	nlohmann::json::array ({ boot (true), boot (false) }),
	nlohmann::json::array ({ boot (false), boot (false), boot (true) }),
    };

    for (const auto& history : histories) {
	BootGuard guard;
	CHECK_FALSE (guard.evaluate (history));
	CHECK_FALSE (guard.restoreRefused ());
    }
}

TEST_CASE ("a held boot answers an automatic show as held and logs each one", "[bootguard]") {
    SECTION ("held") {
	auto guard = held ();
	auto* out = new std::ostringstream ();
	sLog.addOutput (out);

	CHECK (guard.holdsShow ({ { "id", "a" }, { "automatic", true } }));
	CHECK (guard.holdsShow ({ { "id", "b" }, { "automatic", true } }));
	CHECK_FALSE (guard.holdsShow ({ { "id", "a" } }));
	CHECK_FALSE (guard.holdsShow ({ { "id", "a" }, { "automatic", false } }));
	const std::string lines = out->str ();
	out->setstate (std::ios::badbit);

	CHECK (occurrences (lines, HELD_SHOW) == 2);
	CHECK (guard.restoreRefused ());
    }

    SECTION ("unheld control") {
	BootGuard guard;
	auto* out = new std::ostringstream ();
	sLog.addOutput (out);

	CHECK_FALSE (guard.holdsShow ({ { "id", "a" }, { "automatic", true } }));
	const std::string lines = out->str ();
	out->setstate (std::ios::badbit);

	CHECK (lines.empty ());
    }
}

TEST_CASE ("a successful show without automatic true releases the hold", "[bootguard]") {
    const std::vector<nlohmann::json> releasing = {
	{ { "id", "a" } },
	{ { "id", "a" }, { "automatic", false } },
    };

    for (const auto& args : releasing) {
	INFO (args.dump ());
	auto guard = held ();
	CHECK (guard.release (args, true));
	CHECK_FALSE (guard.restoreRefused ());
    }
}

TEST_CASE ("a failed show or an automatic one keeps the hold", "[bootguard]") {
    const std::vector<std::pair<nlohmann::json, bool>> kept = {
	{ { { "id", "a" } }, false },
	{ { { "id", "a" }, { "automatic", true } }, true },
	{ { { "id", "a" }, { "automatic", true } }, false },
    };

    for (const auto& [args, ok] : kept) {
	INFO (args.dump () << (ok ? " ok" : " failed"));
	auto guard = held ();
	CHECK_FALSE (guard.release (args, ok));
	CHECK (guard.restoreRefused ());
    }
}

TEST_CASE ("an unheld engine has no hold to release", "[bootguard]") {
    BootGuard guard;
    CHECK_FALSE (guard.release ({ { "id", "a" } }, true));
    CHECK_FALSE (guard.restoreRefused ());
}
