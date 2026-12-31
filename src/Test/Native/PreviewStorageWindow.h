#pragma once

#include "App/Application.h"
#include "Creatures/Visual/CreatureBonePaletteGpu.h"
#include "Creatures/Visual/CreatureMeshGpuCache.h"
#include "Gui/Screens/ItemLabScreen.h"
#include "Render/Engine/GeometryEngine.h"
#include "Render/Engine/RenderImageStorage.h"
#include "Render/Engine/TerrainGpuBuffers.h"
#ifndef __ANDROID__
#include <GLFW/glfw3.h>
#endif
#include <map>
#include <nlohmann/json.hpp>

namespace cutum
{
// Frozen GL names only. Re-query the same names at successive lifetime boundaries
// without keeping the screen, application resources or readback jobs alive.
struct PreviewStorageWindow
{
  using Json = nlohmann::json;
  using Key = std::pair<unsigned, GLuint>; // 0 buffer, 1 texture, 2 renderbuffer
  using Stores = std::map<Key, std::uint64_t>;

  TerrainGpuBufferCensus buffers;
  RenderImageCensus images;
  Stores expected, lab;
  Json report = Json::object();
  bool valid{true};
#ifndef __ANDROID__
  GLFWwindow *const context = glfwGetCurrentContext();
  bool sameContext{true};
#endif

  Stores Sample(const char *phase, const TerrainGpuBufferCensus &b,
                const RenderImageCensus &im, size_t retired = 0)
  {
#ifndef __ANDROID__
    // GL object names in different contexts cannot be joined by number.
    if (!context || glfwGetCurrentContext() != context)
    {
      sameContext = false;
      valid = false;
      return {};
    }
#endif
    std::vector<TerrainGpuBufferIdentity> names;
    const auto bs = b.Read(&names);
    const auto is = im.Read();
    valid &= bs.contextAvailable && is.contextAvailable && !bs.failedQueries && !is.failedQueries &&
             !bs.overflow && !is.overflow && !is.imagesWithoutStorage &&
             bs.namesWithoutObject + is.namesWithoutObject == retired;
    Stores stores;
    for (const auto &entry : names)
      valid &= stores.emplace(Key{0, entry.name}, entry.bytes).second;
    for (const auto &entry : is.images)
      valid &= stores.emplace(Key{entry.target == GL_RENDERBUFFER ? 2u : 1u, entry.name},
                              entry.logicalBytes).second;
    report[phase] = {{"buffers", bs.total.objects}, {"buffer_bytes", bs.total.bytes},
                     {"images", is.images.size()}, {"image_bytes", is.logicalBytes},
                     {"references", bs.references + is.references},
                     {"retired", bs.namesWithoutObject + is.namesWithoutObject}};
    return stores;
  }

  void Queued(const UApplication &app, const UItemLabScreen &screen, const TerrainGpuBufferCensus &jobs)
  {
    TerrainGpuBufferCensus gui, actors;
    app.InspectGuiGpuBuffers(gui);
    app.InspectPreviewGpuBuffers(buffers);
    app.InspectIconReadbackGpuBuffers(buffers);
    app.InspectActorGpuBuffers(actors);
    if (const auto &geometry = app.GetGeometryRootForStorage())
      geometry->InspectActorGpuBuffers(actors);
    CreatureMeshGpuCache::Instance().InspectGpuBuffers(actors);
    InspectCreatureBonePaletteGpu(actors);
    valid &= !Sample("gui", gui, {}).empty();
    valid &= !Sample("actors", actors, {}).empty();
    buffers.Include(gui);
    buffers.Include(actors);
    app.InspectRenderImages(images);

    TerrainGpuBufferCensus local;
    RenderImageCensus targets;
    screen.InspectGpuBuffers(local);
    screen.InspectRenderImages(targets);
    lab = Sample("lab", local, targets);
    expected = Sample("application", buffers, images);
    Stores queued = expected;
    for (const auto &entry : Sample("pack", jobs, {}))
      valid &= queued.insert(entry).second;
    buffers.Include(jobs);
    valid &= Sample("queued", buffers, images) == queued;
    // The application already traversed the screen. Add both branches again.
    buffers.Include(local);
    buffers.Include(jobs);
    screen.InspectRenderImages(images);
    valid &= Sample("aliases", buffers, images) == queued && !lab.empty() &&
             report["aliases"]["references"] > report["queued"]["references"];
  }

  void Cancelled()
  {
    valid &= Sample("cancelled", buffers, images, 2) == expected;
  }

  Json Closed()
  {
    for (const auto &[key, bytes] : lab)
    {
      const auto it = expected.find(key);
      if (it == expected.end() || it->second != bytes)
        valid = false;
      else
        expected.erase(it);
    }
    valid &= Sample("closed", buffers, images, 2 + lab.size()) == expected;
#ifndef __ANDROID__
    report["single_context"] = sameContext;
#endif
    report["passed"] = valid;
    return report;
  }
};
} // namespace cutum
