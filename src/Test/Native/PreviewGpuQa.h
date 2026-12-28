#pragma once
#include "Test/RenderImageRoleCheck.h"
#include "Test/Native/PreviewStorageWindow.h"

#include "App/Application.h"
#include "Diagnostics/MemoryAccounting/VisualAssetCensus.h"
#include "Diagnostics/MemoryAccounting/VisualLoaderSource.h"
#include "Creatures/Visual/WornEquipmentDrawer.h"
#include "Gui/Cache/InventoryIconService.h"
#include "Game/Inventory/InventoryTypes.h"
#include "Gui/Preview/PreviewRenderResources.h"
#include "Gui/Screens/ItemLabScreen.h"
#include "Items/FpViewmodelRenderer.h"
#include "Render/Engine/RenderImageStorage.h"
#include "Render/Engine/TerrainGpuBufferReport.h"
#include <fstream>

namespace cutum
{
inline nlohmann::json ObservePreviewReadback(const RenderImageSnapshot &images, GLuint texture,
                                             const UApplication &app, const UItemLabScreen &lab,
                                             PreviewStorageWindow &window,
                                             const std::filesystem::path &root)
{
  const auto source = std::find_if(images.images.begin(), images.images.end(), [&](const auto &image) {
    return image.target == GL_TEXTURE_2D && image.name == texture && !image.levels.empty();
  });
  if (source == images.images.end())
    return {{"status", "FAIL"}};
  const int size = source->levels.front().width;
  auto service = UInventoryIconService::Create();
  if (!service->Initialize(root) ||
      !service->StoreIconTexture("item", "native-preview-a", "", "preview-gpu", size, texture) ||
      !service->StoreIconTexture("item", "native-preview-b", "", "preview-gpu", size, texture))
    return {{"status", "FAIL"}};
  TerrainGpuBufferCensus live;
  service->InspectReadbackGpuBuffers(live);
  const auto queued = live.Read();
  const auto owner = service->InspectOwnedStorage();
  window.Queued(app, lab, live);
  service->CancelPendingItemReadbacks();
  window.Cancelled();
  const auto retired = live.Read();
  TerrainGpuBufferCensus current;
  service->InspectReadbackGpuBuffers(current);
  const bool pass = owner.jobs == 2 && queued.total.objects == owner.jobs &&
      queued.total.bytes == owner.packBufferBytes && queued.total.bytes == 2 * uint64_t(size) * size * 4 &&
      !queued.failedQueries && retired.namesWithoutObject == owner.jobs && !retired.total.bytes &&
      !current.Read().references && glIsTexture(texture);
  return {{"status", pass ? "PASS" : "FAIL"}, {"source_side", size},
          {"queued", DescribeIconReadbackGpuBuffers(queued)}, {"retired_names", retired.namesWithoutObject},
          {"service_cpu_bytes", owner.cpuBytes}, {"pack_buffer_bytes_upper", owner.packBufferBytesUpper}};
}

inline nlohmann::json ObserveWorldViewmodel(UFpViewmodelRenderer *renderer)
{
  if (!renderer)
    return {{"status", "FAIL"}};
  const auto sample = [&] {
    TerrainGpuBufferCensus out;
    renderer->InspectActorGpuBuffers(out);
    return out.Read();
  };
  const auto before = sample();
  const UGlStateScope state(kGlMaskFpViewmodel3D);
  PreviewRenderTarget target;
  if (!target.Initialize(128))
    return {{"status", "FAIL"}};
  InventoryEntryRef item;
  item.empty = false;
  item.kind = InventoryEntryKind::Item;
  item.Id = "bucket";
  item.count = 1;
  FpViewmodelDrawParams params;
  params.Active = &item;
  params.FramebufferW = params.FramebufferH = 128;
  params.TargetFramebuffer = target.Framebuffer;
  renderer->DrawWorldOverlay(params);
  const auto after = sample();
  const auto &vertex = after.roles[static_cast<std::size_t>(TerrainGpuBufferRole::ViewmodelSurfaceVertices)];
  const auto &index = after.roles[static_cast<std::size_t>(TerrainGpuBufferRole::ViewmodelSurfaceIndices)];
  const bool passed = vertex.objects && index.objects == vertex.objects && vertex.bytes && index.bytes &&
      !before.failedQueries && !after.failedQueries && glGetError() == GL_NO_ERROR;
  return {{"status", passed ? "PASS" : "FAIL"}, {"item", item.Id}, {"before", DescribeActorGpuBuffers(before)},
          {"after", DescribeActorGpuBuffers(after)}};
}

struct LabOutputProbe final : UItemLabScreen::RefreshObserver
{
  explicit LabOutputProbe(UItemLabScreen &screen) : lab(screen) {}
  UItemLabScreen &lab;
  std::array<std::weak_ptr<const ItemRenderAsset>, 2> previous;
  nlohmann::json rows = nlohmann::json::array();
  unsigned invalidations{}, retiredPairs{}, rejections{};
  GLuint refused{};
  bool rejectNext{}, valid{true};

  void Invalidated() override
  {
    ++invalidations;
    valid &= previous[0].expired() && previous[1].expired();
    VisualAssetCensus models;
    lab.InspectVisualAssets(models);
    const auto snapshot = models.Result();
    const auto &item = snapshot.rows[static_cast<size_t>(VisualAssetKind::Item)];
    valid &= snapshot.supported && !item.cached && !item.detached;
    if (rows.size())
      ++retiredPairs;
  }

  void Candidate(int panel, unsigned texture, const std::shared_ptr<const ItemRenderAsset> &asset) override
  {
    previous[panel] = asset;
    RenderImageCensus outputs;
    const auto left = lab.GetPreviewTexture(0), right = lab.GetPreviewTexture(1);
    for (auto name : {left,right,texture})
      outputs.Add(RenderImageRole::ItemLabColor, GL_TEXTURE_2D, name);
    const auto images = outputs.Read();
    VisualAssetCensus models;
    lab.InspectVisualAssets(models);
    const auto snapshot = models.Result();
    const auto &item = snapshot.rows[static_cast<size_t>(VisualAssetKind::Item)];
    TerrainGpuBufferCensus buffers;
    lab.InspectGpuBuffers(buffers);
    const auto stores = buffers.Read();
    const size_t count = 1u + bool(left) + bool(right);
    const auto modelsLive = item.detached + item.cached;
    valid &= images.images.size() == count && !images.failedQueries && !images.overflow &&
             ObservedTextureBytes(images, RenderImageRole::ItemLabColor, texture) == 512*512*4 &&
             images.logicalBytes == count*512*512*4 && snapshot.supported &&
             modelsLive > 0 && modelsLive <= 2 && stores.contextAvailable &&
             !stores.failedQueries && !stores.overflow && stores.total.bytes > 0;
    rows.push_back({{"id",lab.GetSelectedId()},{"panel",panel},{"outputs",count},
                    {"output_bytes",images.logicalBytes},{"models",modelsLive},
                    {"detached_payload",item.detachedPayloadBytes},{"buffer_bytes",stores.total.bytes}});
    if (rejectNext)
    {
      rejectNext = false;
      refused = texture;
      throw std::runtime_error("Item Lab QA rejected pending panel output");
    }
  }

  void Rejected(int panel) override
  {
    ++rejections;
    valid &= panel == 0 && refused && !glIsTexture(refused);
    refused = 0;
  }
};

// Isolated submissions on the game thread. Never append to the world's draw queue.
inline nlohmann::json ObserveLooseItemQueue(const UItemDefinitionStorage *definitions)
{
  struct Restore
  {
    const UItemDefinitionStorage *previous;
    ~Restore() { WornEquipmentDrawer::SetItemDefinitions(previous); }
  } restore{WornEquipmentDrawer::ItemDefinitions()};
  WornEquipmentDrawer::SetItemDefinitions(definitions);
  CreatureDrawQueue queue;
  for (int i = 0; i < 2; ++i)
    WornEquipmentDrawer::SubmitLoose(queue, "bucket", glm::mat4(1.f), glm::mat4(1.f), glm::vec3(1.f));
  const auto &v = queue.InspectRequests();
  if (v.size() != 2 || !v[0].ItemSurface || !v[1].ItemSurface ||
      v[0].ItemSurface == v[1].ItemSurface || !v[0].ItemSurface->Asset ||
      v[0].ItemSurface->Asset != v[1].ItemSurface->Asset)
    return {{"passed", false}, {"requests", v.size()}};
  nlohmann::json rows = nlohmann::json::array();
  bool passed = true;
  for (size_t count : {2u, 1u, 0u})
  {
    if (count == 1) queue.DiscardSince(1);
    if (!count) queue.Clear();
    VisualAssetCensus census;
    const auto cache = InspectItemSurfaceAssetStorage(&census);
    census.AddQueue(queue);
    const auto result = census.Result();
    const auto &item = result.rows[static_cast<size_t>(VisualAssetKind::Item)];
    const auto &draw = result.rows[static_cast<size_t>(VisualAssetKind::ItemDraw)];
    constexpr auto role = static_cast<size_t>(VisualAssetOwner::Queue);
    passed &= result.supported && cache.supported && item.cached == cache.live &&
              item.shared == (count ? 1u : 0u) && item.references[role] == count &&
              !item.detached && !item.detachedPayloadBytes && !item.detachedControlBytes &&
              draw.detached == count && draw.references[role] == count &&
              cache.cpuBytes == cache.tableBytes + cache.controlBytes + cache.payloadBytes;
    rows.push_back({{"requests", queue.Size()}, {"queue_bytes", result.queueBytes},
                    {"cache_bytes", cache.cpuBytes}, {"cached", item.cached}, {"shared", item.shared},
                    {"controls", draw.detachedControlBytes}, {"payload", draw.detachedPayloadBytes},
                    {"observer", result.observerBytes}});
  }
  return {{"passed", passed}, {"rows", rows}};
}

inline void RunItemLabPreviewGpuQa(UApplication &app, const char *path, UFpViewmodelRenderer *viewmodel,
                                   const UItemDefinitionStorage *definitions)
{
  const auto census = [&] {
    TerrainGpuBufferCensus out;
    app.InspectPreviewGpuBuffers(out);
    return out;
  };
  const auto baseline = census().Read();
  auto report = nlohmann::json{{"schema", "item-lab-preview-gpu.v1"}, {"passed", false},
                               {"baseline", DescribePreviewGpuBuffers(baseline)}};
  app.ToggleItemLab();
  auto *lab = dynamic_cast<UItemLabScreen *>(app.GetGui().GetScreen());
  if (lab)
  {
    const auto opened = census().Read();
    lab->OnViewportChanged(1280, 720);
    const auto itemLoads = [] {
      return GetVisualLoaderSources()[static_cast<size_t>(VisualLoaderKind::Item)].completed;
    };
    bool pairsPassed = true;
    LabOutputProbe probe(*lab);
    lab->SetScene(0);
    for (const auto *id : {"bucket", "iron_pickaxe", "waterskin", "bucket"})
    {
      const auto before = itemLoads();
      lab->SelectItem(id);
      lab->UpdateObserved(0, &probe);
      const auto loaded = itemLoads() - before;
      VisualAssetCensus models;
      lab->InspectVisualAssets(models);
      const auto snapshot = models.Result();
      const auto &row = snapshot.rows[static_cast<size_t>(VisualAssetKind::Item)];
      const auto count = row.detached + row.cached;
      const bool rendered = lab->GetPreviewTexture(0) || lab->GetPreviewTexture(1);
      const auto repeat = itemLoads();
      lab->SelectItem(id);
      lab->UpdateObserved(0, &probe);
      const auto extra = itemLoads() - repeat;
      report["pairs"].push_back({{"id", lab->GetSelectedId()}, {"models", count},
          {"loads", loaded}, {"repeat_loads", extra}, {"supported", snapshot.supported},
          {"rendered", rendered}, {"payload_bytes", row.detachedPayloadBytes}});
      pairsPassed &= lab->GetSelectedId() == id && rendered && snapshot.supported &&
                     count >= 1 && count <= 2 && loaded > 0 && !extra;
    }
    report["pairs_passed"] = pairsPassed;
    probe.rejectNext = true;
    lab->SetMode(lab->GetMode());
    lab->UpdateObserved(0, &probe);
    const bool refused = !lab->GetPreviewTexture(0) && lab->GetPreviewTexture(1);
    lab->SetMode(lab->GetMode());
    lab->UpdateObserved(0, &probe);
    const bool outputsPassed = probe.valid && probe.retiredPairs == 3 && probe.rejections == 1 &&
        refused && lab->GetPreviewTexture(0) && lab->GetPreviewTexture(1) && probe.rows.size() == 20;
    report["panel_outputs"] = {{"passed",outputsPassed},{"rows",probe.rows},
        {"invalidations",probe.invalidations},{"retired_pairs",probe.retiredPairs},
        {"rejections",probe.rejections},{"refused_panel_empty",refused}};
    const auto orbit = census().Read();
    bool studioPassed = true;
    for (const int scene : {1, 5})
    {
      lab->SetScene(scene);
      lab->Update(0);
      UGlStateScope state(static_cast<GlStateMask>(GlStateBit::ViewportFb));
      for (int panel = 0; panel < 2; ++panel)
      {
        const auto texture = lab->GetPreviewTexture(panel);
        GLint width{}, height{};
        if (texture && glIsTexture(texture))
        {
          glBindTexture(GL_TEXTURE_2D, texture);
          glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &width);
          glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT, &height);
        }
        const auto draws = lab->GetSceneDrawCount(panel);
        const bool ok = lab->GetScene() == scene && lab->GetSelectedId() == "bucket" &&
            lab->SceneSourceMatches(panel) && draws == (scene == 1 ? 1u : 3u) &&
            width == 512 && height == 512;
        report["studio"].push_back({{"scene",scene},{"panel",panel},{"draws",draws},
                                    {"width",width},{"height",height},{"passed",ok}});
        studioPassed &= ok;
      }
    }
    report["studio_passed"] = studioPassed;
    lab->SetScene(6);
    lab->Update(0);
    const auto contactCensus = census();
    const auto contacts = contactCensus.Read();
    const auto vertices = lab->DiagnosticVertices(0) + lab->DiagnosticVertices(1);
    RenderImageCensus labImages;
    lab->InspectRenderImages(labImages);
    const auto images = labImages.Read();
    const GLuint preview = lab->GetPreviewTexture(0) ? lab->GetPreviewTexture(0) : lab->GetPreviewTexture(1);
    const auto labColor = ObservedTextureBytes(images, RenderImageRole::ItemLabColor, preview);
    report["item_lab_color"] = labColor;
    PreviewStorageWindow window;
    report["icon_readback"] = ObservePreviewReadback(images, preview, app, *lab, window,
        std::filesystem::path(path).parent_path() / "preview-readback-cache");
    app.ToggleItemLab();
    report["storage_window"] = window.Closed();
    const auto closed = census().Read();
    const auto oldBuffers = contactCensus.Read();
    const auto oldImages = labImages.Read();
    const auto bytes = [](const TerrainGpuBufferSnapshot &s, TerrainGpuBufferRole role) {
      return s.roles[static_cast<size_t>(role)].bytes;
    };
    report["opened"] = DescribePreviewGpuBuffers(opened);
    report["orbit"] = DescribePreviewGpuBuffers(orbit);
    report["contacts"] = DescribePreviewGpuBuffers(contacts);
    report["closed"] = DescribePreviewGpuBuffers(closed);
    report["contact_vertices"] = vertices;
    report["lab_images"] = images.images.size();
    report["lab_image_bytes"] = images.logicalBytes;
    report["retired_buffers"] = oldBuffers.namesWithoutObject;
    report["retired_images"] = oldImages.namesWithoutObject;
    report["passed"] = labColor && pairsPassed && outputsPassed && studioPassed && opened.total.objects > baseline.total.objects &&
        bytes(orbit, TerrainGpuBufferRole::PreviewSurfaceVertices) >
            bytes(opened, TerrainGpuBufferRole::PreviewSurfaceVertices) &&
        vertices && bytes(contacts, TerrainGpuBufferRole::PreviewOverlay) > 0 &&
        report["baseline"] == report["closed"] && images.logicalBytes &&
        oldImages.namesWithoutObject == images.images.size() &&
        oldBuffers.namesWithoutObject == contacts.total.objects - baseline.total.objects &&
        report["icon_readback"]["status"] == "PASS" && report["storage_window"]["passed"] == true &&
        !contacts.failedQueries && !images.failedQueries && !oldBuffers.failedQueries &&
        !oldImages.failedQueries && glGetError() == GL_NO_ERROR;
  }
  report["actual_viewmodel"] = ObserveWorldViewmodel(viewmodel);
  report["loose_queue"] = ObserveLooseItemQueue(definitions);
  report["passed"] = report.value("passed", false) && report["loose_queue"].value("passed", false);
  std::ofstream out(path);
  out << report.dump(2) << '\n';
}
} // namespace cutum
