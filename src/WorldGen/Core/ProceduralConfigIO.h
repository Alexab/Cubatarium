#pragma once

#include "WorldGen/Core/ProceduralSettings.h"
#include <nlohmann/json_fwd.hpp>

namespace cutum
{

ProceduralSettings ParseProceduralSettings(const nlohmann::json &root);
/// Global template: generator + seed only; tuning/heights come from generator defaults.
ProceduralSettings ParseProceduralTemplateFromConfig(const nlohmann::json &root);
void WriteProceduralSettings(nlohmann::json &root,
                             const ProceduralSettings &settings);
void WriteProceduralTemplateConfig(nlohmann::json &root,
                                   const ProceduralSettings &settings);

} // namespace cutum
