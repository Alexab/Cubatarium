#pragma once

#include "World/Chunks/ChunkBuffer.h"
#include "World/IO/ChunkStorageTypes.h"
#include "World/IO/IoCodecStorage.h"
#include <glm/glm.hpp>

namespace cutum
{

class UBlockRegistry;
class UChunk;

class IUChunkSerializer
{
public:
  virtual ~IUChunkSerializer() = default;

  virtual ChunkDiskFormat GetFormat() const = 0;
  virtual const char *FileExtension() const = 0;
  virtual SerializedChunk Serialize(glm::ivec3 chunkCoord, const UChunk &chunk,
                                    const IoCodecProbe *probe = nullptr) const = 0;
  SerializedChunk Serialize(glm::ivec3 chunkCoord, const UChunk &chunk,
                            UBlockRegistry &, const IoCodecProbe *probe = nullptr) const
  {
    return Serialize(chunkCoord, chunk, probe);
  }
  virtual UChunkBuffer Deserialize(const std::vector<uint8_t> &bytes,
                                   glm::ivec3 chunkCoord,
                                   UBlockRegistry &registry,
                                   const IoCodecProbe *probe = nullptr) const = 0;
};

} // namespace cutum
