#include "Test/TestSupport.h"
#include "World/Chunks/ChunkLoadPriority.h"

#include <glm/glm.hpp>
#include <cassert>
#include <cstdlib>
#include <iostream>

static constexpr cutum::test::FatalExpectations Expect{"chunk_load_priority_test"};

int main()
{
  const cutum::ChunkLoadPriorityParams params;
  const glm::ivec3 feet(0, 0, 0);
  const glm::vec3 forward(0.0f, 0.0f, 1.0f);

  const int ahead = cutum::ComputeChunkLoadPriority(glm::ivec3(0, 0, 2), feet,
                                                    forward, params);
  const int side = cutum::ComputeChunkLoadPriority(glm::ivec3(2, 0, 0), feet,
                                                   forward, params);
  Expect(ahead < side, "forward chunk should outrank side chunk at same ring");

  const int feet_chunk = cutum::ComputeChunkLoadPriority(glm::ivec3(0, 0, 0),
                                                         feet, forward, params);
  Expect(feet_chunk < ahead, "feet neighborhood should outrank distant chunks");

  const int keep_shell =
      cutum::ComputeChunkLoadPriority(glm::ivec3(4, 0, 0), feet, forward, params);
  const int feet_urgent = cutum::ApplyCollisionUrgentBias(feet_chunk, true);
  const int keep_plain = cutum::ApplyCollisionUrgentBias(keep_shell, false);
  Expect(feet_urgent < keep_plain,
         "CollisionUrgent feet must outrank keep-shell (bias subtracts)");

  std::cout << "chunk_load_priority_test: OK" << std::endl;
  return 0;
}
