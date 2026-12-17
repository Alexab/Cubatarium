#pragma once

#include "Render/Engine/RenderImageStorage.h"

namespace cutum
{
inline std::uint64_t ObservedTextureBytes(const RenderImageSnapshot &snapshot,
                                          RenderImageRole role, GLuint name)
{
  if (!snapshot.contextAvailable || snapshot.failedQueries || snapshot.overflow || !name)
    return 0;
  const auto mask = std::uint32_t{1} << static_cast<std::size_t>(role);
  for (const auto &image : snapshot.images)
    if (image.name == name && image.target == GL_TEXTURE_2D && (image.roles & mask))
      return image.logicalBytes;
  return 0;
}
} // namespace cutum
