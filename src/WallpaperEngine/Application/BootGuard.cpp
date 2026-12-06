#include "BootGuard.h"

#include "WallpaperEngine/Logging/Log.h"

namespace WallpaperEngine::Application {
namespace {
bool automatic (const nlohmann::json& args) { return args.contains ("automatic") && args["automatic"] == true; }
} // namespace

bool BootGuard::evaluate (const nlohmann::json& history) {
    const size_t n = history.size ();
    this->m_restoreRefused = n >= 2 && history[n - 1].is_object () && history[n - 2].is_object ()
	&& !history[n - 1].value ("survived", true) && !history[n - 2].value ("survived", true);
    return this->m_restoreRefused;
}

void BootGuard::wallpaperShown () { this->m_restoreRefused = false; }

bool BootGuard::restoreRefused () const { return this->m_restoreRefused; }

bool BootGuard::holdsShow (const nlohmann::json& args) {
    if (!this->m_restoreRefused || !automatic (args)) {
	return false;
    }

    sLog.out ("Held an automatic show: the restore was refused after two quick crashes.");
    return true;
}

bool BootGuard::release (const nlohmann::json& args, const bool ok) {
    if (!this->m_restoreRefused || !ok || automatic (args)) {
	return false;
    }

    this->wallpaperShown ();
    return true;
}
} // namespace WallpaperEngine::Application
