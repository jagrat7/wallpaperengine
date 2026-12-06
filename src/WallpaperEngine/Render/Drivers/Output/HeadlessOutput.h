#pragma once

#include "Output.h"
#include "WallpaperEngine/Render/Drivers/VideoDriver.h"

namespace WallpaperEngine::Render::Drivers::Output {
/**
 * A single off-screen viewport the size of the requested window, drawn into the driver's
 * pbuffer. It is the only screen, so scenes clamp their render targets to it
 */
class HeadlessOutput final : public Output {
public:
    HeadlessOutput (ApplicationContext& context, VideoDriver& driver, glm::ivec2 size);
    ~HeadlessOutput () override;

    void reset () override;
    bool renderVFlip () const override;
    bool renderMultiple () const override;
    bool haveImageBuffer () const override;
    void* getImageBuffer () const override;
    uint32_t getImageBufferSize () const override;
    void updateRender () const override;
};
} // namespace WallpaperEngine::Render::Drivers::Output
