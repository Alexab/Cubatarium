#ifndef WORLD_PERSISTENCE_TERRAIN_RELIGHT_QUEUE_SIZES_H
#define WORLD_PERSISTENCE_TERRAIN_RELIGHT_QUEUE_SIZES_H

#include <cstddef>

namespace cutum
{

struct TerrainRelightQueueSizes
{
  size_t fifo_entries{0};
  size_t fifo_keys{0};
  size_t deferred_columns{0};
  size_t visible_reservations{0};
  size_t marker_entries{0};
  size_t marker_columns{0};
  size_t marker_requested_bytes{0};
};

} // namespace cutum

#endif
