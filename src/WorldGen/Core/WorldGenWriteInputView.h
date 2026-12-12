#pragma once
#include "WorldGen/Core/ProceduralSettings.h"
#include <string>

namespace cutum
{
class UBlockRegistry;
class UObjectLibrary;
struct ObjectFeatureConfig;

// Borrow only the actual resolved input. The caller keeps its immutable
// content and library version stable for this operation. In particular,
// Features is the effective override/pinned catalog, not a global reread.
// No world or pipeline is available to an input-only write-domain provider.
struct WorldGenWriteInputView
{
  const ProceduralSettings &Settings;
  const UBlockRegistry &Registry;
  const UObjectLibrary *Objects;
  const ObjectFeatureConfig &Features;
  const std::string &WorldgenOwnerPackId;
};
}
