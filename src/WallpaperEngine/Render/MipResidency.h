#pragma once

#include <string>

namespace WallpaperEngine::Data::Model {
class Scene;
}

namespace WallpaperEngine::Render {
class RenderContext;
}

namespace WallpaperEngine::Render::MipResidency {

bool enabled ();
/** the detail switch for the scene being loaded: true caps, false keeps the authored chain */
void setEnabled (bool on);

int capDimension (int liveOutputMax);

/** Largest single-output dimension from live viewports; 0 when unavailable.
 *  Same source as CScene::clampToCap's largestOutputSize - max across outputs,
 *  never per-output (mixed-resolution fleets size to the biggest panel). */
int largestOutputDimension (const RenderContext& context);

void buildReferenceMap (const Data::Model::Scene& scene);

bool cappable (const std::string& textureName);
}
