#pragma once
#include "World/Chunks/ChunkManager.h"
#include <chrono>
#include <cstdlib>
#include <fstream>
namespace cutum
{
inline void TraceFlightColumnEdit(const char *event, glm::ivec3 cell, const UChunkManager &chunks)
{
  static const char *path = std::getenv("CUBA_FLIGHT_QA_MENU_CYCLES");
  if (!path || !*path) return;
  static std::ofstream out(std::string(path) + ".edits");
  const auto *c = chunks.GetChunk(cell);
  out << std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::steady_clock::now().time_since_epoch()).count()
      << ' ' << event << ' ' << cell.x << ' ' << cell.y << ' ' << cell.z << ' '
      << (c ? c->GetIncarnation() : 0) << ' ' << chunks.HasLoadedTerrainSlice(cell)
      << ' ' << chunks.HasDecodedTerrainSlice(cell) << ' ' << chunks.HasResidentGeometryColumn(cell)
      << '\n';
  if (*event == 's') out.flush();
}
}
