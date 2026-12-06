#pragma once

#include <nlohmann/json.hpp>

namespace WallpaperEngine::Application {
class BootGuard {
public:
    bool evaluate (const nlohmann::json& history);
    void wallpaperShown ();
    [[nodiscard]] bool restoreRefused () const;
    /** True when the restore was refused and this show is marked automatic: it is answered as held. */
    bool holdsShow (const nlohmann::json& args);
    /** A successful show not marked automatic ends the hold. Returns true when it did. */
    bool release (const nlohmann::json& args, bool ok);

private:
    bool m_restoreRefused = false;
};
} // namespace WallpaperEngine::Application
