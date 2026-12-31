#include "World/Streaming/MeshLightStalePolicy.h"

#include <cstdlib>
#include <iostream>

static int failures = 0;

static void Expect(bool cond, const char *msg)
{
  if (!cond)
  {
    std::cerr << "FAIL: " << msg << std::endl;
    ++failures;
  }
}

int main()
{
  using cutum::IsMeshLightStale;
  using cutum::IsMeshLightStaleGpu;

  for (unsigned flags = 0; flags < 512; ++flags)
  {
    const bool stale = flags & 1, dark = flags & 2, match = flags & 4;
    const bool settled = flags & 8, column = flags & 16, demand = flags & 32;
    const bool relight = flags & 64, remesh = flags & 128, legacy = flags & 256;
    const bool pending = column || demand || (!settled && (relight || remesh));
    bool expected = false;
    if (settled && stale) expected = true;
    else if (dark && !(legacy && !pending) && !(settled && match))
      expected = !pending || relight || remesh || demand;
    int proofs = 0, owners = 0;
    const bool result = cutum::NeedsDynamicLightPreview(stale, dark, match,
        [&] { ++proofs; return settled; },
        [&](bool current) {
          ++owners;
          return cutum::DarkFaceNeedsPreview(current, column, demand, relight, remesh, legacy);
        });
    Expect(result == expected, "dynamic preview changed the original decision");
    Expect(proofs == int(stale || dark), "unexpected settlement query");
    Expect(owners == int(dark && !(settled && (stale || match))), "unexpected repair query");
  }

  Expect(!IsMeshLightStale(2, 2), "equal revision not stale");
  Expect(IsMeshLightStale(1, 3), "meshed behind light");
  Expect(!IsMeshLightStale(0, 0), "zero revisions");

  Expect(!IsMeshLightStaleGpu(true, true, 2, 2),
         "A21-07: equal-rev dark face is not stale");
  Expect(IsMeshLightStaleGpu(true, true, 2, 2, true),
         "A21-07: explicit invalid forces stale");
  Expect(!IsMeshLightStaleGpu(false, true, 1, 2), "not gpu resident");
  Expect(IsMeshLightStaleGpu(true, false, 1, 2), "GPU revision stale");
  Expect(!IsMeshLightStaleGpu(true, false, 2, 2), "GPU equal rev no dark face");

  if (failures != 0)
  {
    return EXIT_FAILURE;
  }
  return EXIT_SUCCESS;
}
