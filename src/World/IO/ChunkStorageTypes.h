#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace cutum
{

enum class ChunkDiskFormat
{
  Absent,
  Binary,
  Json,
};

enum class ChunkWriteFormat
{
  Binary,
  Json,
};

enum class TerrainColumnRead
{
  Absent,
  Loaded,
  Pending,
  Deferred,
};

struct BlockIdRemap;

struct ChunkStorageSettings
{
  ChunkWriteFormat writeFormat{ChunkWriteFormat::Binary};
  bool deleteLegacyJsonOnBinarySave{true};
  // Set only when the world's block_ids.json differs from the runtime
  // catalog. Immutable once published; workers keep their own reference.
  std::shared_ptr<const BlockIdRemap> blockIdRemap;
};

struct SerializedChunk
{
  std::vector<uint8_t> bytes;
  ChunkDiskFormat format{ChunkDiskFormat::Binary};
};

ChunkWriteFormat ChunkWriteFormatFromString(const std::string &value);
std::string ChunkWriteFormatToString(ChunkWriteFormat format);

} // namespace cutum
