#pragma once
#include "Core/Memory/VisualCacheKeys.h"
#include "Test/RenderImageRoleCheck.h"
#include "Render/Items/ItemSurfaceUpload.h"
#include "Core/Memory/StlSourceStorage.h"

#include "App/Platform/DesktopPlatformPaths.h"
#include "Creatures/Definition/CreatureDefinitionStorage.h"
#include "Creatures/Definition/SkinDefinitionStorage.h"
#include "Creatures/Visual/CreatureTextureStorage.h"
#include "Gui/Cache/CreatureItemIconStorage.h"
#include "Gui/Cache/ItemIconFingerprint.h"
#include "Gui/Core/GuiIconSource.h"
#include "Gui/Preview/CreaturePreviewRenderer.h"
#include "Gui/Preview/ItemPreviewRenderer.h"
#include "Gui/Preview/PreviewRenderResources.h"
#include "Test/SharedContentPreviewStorageFixture.h"
#include "ThirdParty/stb_image_write.h"

namespace cutum::creature_item_icon_fixture
{
using gui_context_fixture::Require;
using shared_content_preview_fixture::ReadCallerState;
using shared_content_preview_fixture::RefuseFramebuffer;
using shared_content_preview_fixture::RefuseIndexUpload;
using Json = nlohmann::json;

struct PlatformFixture
{
  const bool Installed = !IUPlatformPaths::TryGet();
  PlatformFixture()
  {
    if (Installed)
      IUPlatformPaths::SetGlobal(std::make_shared<UDesktopPlatformPaths>());
  }
  ~PlatformFixture()
  {
    if (Installed)
      IUPlatformPaths::SetGlobal({});
  }
};

struct RefuseDepthStore
{
  RefuseDepthStore()
  {
    Original = __glewRenderbufferStorage;
    Observed = 0;
    __glewRenderbufferStorage = Allocate;
  }
  ~RefuseDepthStore() { __glewRenderbufferStorage = Original; }
  inline static GLuint Observed{};
private:
  inline static PFNGLRENDERBUFFERSTORAGEPROC Original{};
  static void GLAPIENTRY Allocate(GLenum target, GLenum format, GLsizei, GLsizei height)
  {
    Observed = static_cast<GLuint>(shared_content_preview_fixture::Binding(GL_RENDERBUFFER_BINDING));
    Original(target, format, -1, height);
  }
};

inline void CheckStagedTarget(const PreviewRendererStorage &before, const PreviewRendererStorage &after)
{
  Require(after.supported && before.framebuffer == after.framebuffer && before.colorTexture == after.colorTexture &&
              before.depthBuffer == after.depthBuffer && before.targetTexels == after.targetTexels &&
              glIsFramebuffer(before.framebuffer) && glIsTexture(before.colorTexture) && glIsRenderbuffer(before.depthBuffer),
          "refused preview replacement preserves the original target");
  const auto candidate = RefuseFramebuffer::Observed;
  Require(candidate[0] && candidate[1] && candidate[2] && !glIsFramebuffer(candidate[0]) &&
              !glIsTexture(candidate[1]) && !glIsRenderbuffer(candidate[2]),
          "refused preview candidate retires all three names");
}

inline Json CheckItemStaging(const ItemRenderAsset &asset)
{
  size_t vertexBytes = 0, indexBytes = 0;
  for (const auto &p : asset.Primitives)
  {
    vertexBytes += p.Vertices.size() * sizeof(float);
    indexBytes += p.Indices.size() * sizeof(unsigned);
  }
  StlSourceStorage requests;
  const auto offsetBytes = NameStorageBufferRequest(asset.Primitives.size(), sizeof(size_t), requests.bytes);
  const auto vertexRequest = NameStorageBufferRequest(vertexBytes, 1, requests.bytes);
  const auto indexRequest = NameStorageBufferRequest(indexBytes, 1, requests.bytes);
  requests.Add(offsetBytes);
  requests.Add(std::max(vertexRequest, indexRequest));
  Require(requests.bytes.supported, "supported staging request profile");
  const size_t expected = requests.bytes.requested;
  Require(vertexBytes && indexBytes && offsetBytes, "nonempty item staging");
  const auto vertices = [&](const auto &data, size_t, size_t) {
    size_t i = 0;
    for (const auto &p : asset.Primitives)
      for (float v : p.Vertices)
        if (i >= data.size() || data[i++] != v) return false;
    return i == data.size() && observation::Snapshot().live == offsetBytes + vertexRequest;
  };
  const auto indices = [&](const auto &data, size_t, size_t) {
    size_t base = 0, i = 0;
    for (const auto &p : asset.Primitives)
    {
      for (unsigned v : p.Indices)
        if (i >= data.size() || data[i++] != base + v) return false;
      base += p.Vertices.size()/8;
    }
    return i == data.size() && observation::Snapshot().live == offsetBytes + indexRequest;
  };
  for (size_t cutoff = 0; cutoff <= 3; ++cutoff)
  {
    observation::Scope epoch(cutoff == 3 ? SIZE_MAX : cutoff);
    {
      std::vector<size_t> offsets;
      if (cutoff < 3)
      {
        bool refused = false;
        try { StageItemSurface(asset, SIZE_MAX, offsets, vertices, indices); }
        catch (const std::bad_alloc &) { refused = true; }
        observation::State.fail_after = SIZE_MAX;
        Require(refused && !observation::Snapshot().live && offsets.empty(), "staging refusal retires scratch");
      }
      const bool staged = StageItemSurface(asset, SIZE_MAX, offsets, vertices, indices);
      const auto counted = observation::Snapshot();
      std::fprintf(stderr,"stage %zu ok=%d offsets=%zu/%zu live=%zu expected=%zu peak=%zu expected=%zu attempts=%zu\n",
                   cutoff,int(staged),offsets.size(),asset.Primitives.size(),counted.live,offsetBytes,counted.peak,expected,counted.attempts);
      Require(staged &&
              offsets.size() == asset.Primitives.size() && observation::Snapshot().peak == expected &&
              observation::Snapshot().live == offsetBytes, "staging peak includes exactly one scratch");
      size_t bytes = 0;
      for (size_t i = 0; i < offsets.size(); ++i)
      {
        Require(offsets[i] == bytes, "primitive index byte offset");
        bytes += asset.Primitives[i].Indices.size() * sizeof(unsigned);
      }
    }
    Require(!observation::Snapshot().live && !observation::Snapshot().blocks, "offsets retired");
  }
  ItemSurfaceUploadPlan plan;
  Require(!plan.Add(7, 0, SIZE_MAX) && !plan.Add(8, SIZE_MAX, SIZE_MAX) &&
          plan.Add(8, 1, 32) && !plan.Add(8, 1, 32), "staging bounds");
  ItemRenderAsset invalid;
  auto &p = invalid.Primitives.emplace_back();
  p.Vertices.resize(8);
  p.Indices.push_back(1);
  std::vector<size_t> offsets;
  int submissions = 0;
  const auto reject = [&](const auto &, size_t, size_t) { ++submissions; return true; };
  Require(!StageItemSurface(invalid, SIZE_MAX, offsets, reject, reject) &&
          !submissions && offsets.empty(), "invalid local index rejected before upload");
  return {{"vertices",vertexBytes},{"indices",indexBytes},{"offsets",offsetBytes},
          {"vertex_request",vertexRequest},{"index_request",indexRequest},{"verified_peak",expected},{"refusal_retries",3},{"order_verified",true}};
}

inline Json CheckItemGeneration(UShaderManager &shaders, const std::filesystem::path &path)
{
  ItemSurfaceRenderer first, second;
  Require(first.Initialize(shaders) && second.Initialize(shaders), "two surface owners");
  const auto revision = UItemDefinitionStorage::ContentRevision();
  ClearItemSurfaceAssets();
  auto model = FindItemSurfaceAsset(path, revision);
  Require(bool(model), "cold generation");
  const auto upload = [&](ItemSurfaceRenderer &renderer, bool cached, bool refuse)
  {
    RefuseIndexUpload observe(refuse);
    bool ready = false;
    const auto draws = renderer.Draw(model, path, glm::mat4(1.f), glm::mat4(1.f),
                                     {}, {}, &ready);
    const auto state = renderer.InspectOwnedStorage();
    const auto names = RefuseIndexUpload::Observed;
    Require(state.supported && ready == !refuse && (draws != 0) == ready &&
                state.assets == size_t(ready), "single model per renderer");
    Require(bool(names[0]) == !cached, "only new geometry reaches upload");
    if (!cached)
      Require(bool(glIsVertexArray(names[0])) == ready &&
                  bool(glIsBuffer(names[1])) == ready && bool(glIsBuffer(names[2])) == ready,
              "upload object lifetime");
    return names;
  };
  auto a = upload(first, false, false);
  auto b = upload(second, false, false);
  for (unsigned cycle = 0; cycle < 4; ++cycle)
  {
    auto &early = cycle % 2 ? second : first;
    auto &late = cycle % 2 ? first : second;
    auto &oldEarly = cycle % 2 ? b : a;
    auto &oldLate = cycle % 2 ? a : b;
    const auto before = ItemSurfaceAssetGeneration();
    const auto version = revision + cycle / 2;
    Require(FindItemSurfaceAsset(path, version) == model &&
                ItemSurfaceAssetGeneration() == before, "unchanged lookup keeps generation");
    upload(early, true, false);
    std::weak_ptr<const ItemRenderAsset> previous = model;
    if (cycle % 2 == 0)
      ClearItemSurfaceAssets();
    model = FindItemSurfaceAsset(path, revision + (cycle + 1) / 2);
    Require(model && !previous.expired() && model != previous.lock() &&
                ItemSurfaceAssetGeneration() != before, "detached model still held by both renderers");
    upload(early, false, true);
    Require(!previous.expired() && glIsVertexArray(oldLate[0]) &&
                glIsBuffer(oldLate[1]) && glIsBuffer(oldLate[2]),
            "inactive renderer retains its own prior upload");
    oldEarly = upload(early, false, false);
    Require(!previous.expired(), "one pending renderer after retry");
    oldLate = upload(late, false, false);
    Require(previous.expired(), "old payload retires on last renderer refresh");
    upload(late, true, false);
  }
  std::weak_ptr<const ItemRenderAsset> final = model;
  model.reset();
  ClearItemSurfaceAssets();
  first.Clear();
  Require(!final.expired(), "second renderer owns last instance");
  second.Clear();
  Require(final.expired() && !glIsVertexArray(a[0]) && !glIsVertexArray(b[0]) &&
              !glIsBuffer(a[1]) && !glIsBuffer(b[1]) &&
              !glIsBuffer(a[2]) && !glIsBuffer(b[2]), "both GPU sets released");
  model = FindItemSurfaceAsset(path, revision);
  Require(bool(model), "reload for upload pressure");
  const auto draw = [&](const std::shared_ptr<const ItemRenderAsset> &copy, bool refuse = false)
  {
    RefuseIndexUpload observe(refuse);
    bool ready = false;
    const auto count = first.Draw(copy, path, glm::mat4(1.f), glm::mat4(1.f), {}, {}, &ready);
    Require(ready == !refuse && (count != 0) == ready, "draw during upload pressure");
    return RefuseIndexUpload::Observed;
  };
  {
    auto large = std::make_shared<ItemRenderAsset>(*model);
    large->Primitives.resize(2);
    constexpr size_t n = ItemUploadChunkBytes / sizeof(unsigned);
    static_assert(sizeof(unsigned) == sizeof(float));
    auto &head = large->Primitives[0];
    auto &tail = large->Primitives[1];
    head.Vertices.assign(8, 1.f);
    head.Indices.assign(3, 0);
    tail.Vertices.assign(n + 8, 2.f);
    tail.Indices.assign(n + 2, 1);
    std::vector<size_t> positions{42};
    for (bool refuse : {true, false})
    {
      size_t v = 0, i = 0;
      const auto vertices = [&](const auto &data, size_t offset, size_t total)
      {
        if (offset != v * sizeof(float) || total != (n + 16) * sizeof(float) || data.size() > n)
          return false;
        for (auto value : data)
          if (value != (v++ < 8 ? 1.f : 2.f))
            return false;
        return true;
      };
      const auto indices = [&](const auto &data, size_t offset, size_t total)
      {
        if (offset != i * sizeof(unsigned) || total != (n + 5) * sizeof(unsigned) || data.size() > n)
          return false;
        for (auto value : data)
          if (value != (i++ < 3 ? 0u : 2u))
            return false;
        return !refuse || !offset;
      };
      Require(StageItemSurface(*large, SIZE_MAX, positions, vertices, indices) == !refuse &&
                  v == n + 16 && i == n + 5 &&
                  positions == (refuse ? std::vector<size_t>{42} : std::vector<size_t>{0, 3 * sizeof(unsigned)}),
              "chunk order, rebasing, rollback and retry");
    }
    draw(large, true);
    draw(large);
    first.Clear();
  }
  draw(model);
  auto victim = std::make_shared<ItemRenderAsset>(*model);
  std::weak_ptr<const ItemRenderAsset> old = victim;
  const auto names = draw(victim);
  victim.reset();
  for (size_t i = 2; i < visual_cache::MaxUploads; ++i)
    draw(std::make_shared<ItemRenderAsset>(*model));
  auto extra = std::make_shared<ItemRenderAsset>(*model);
  draw(extra, true);
  Require(!old.expired() && glIsBuffer(names[1]) && !draw(model)[0] &&
              first.InspectOwnedStorage().assets == visual_cache::MaxUploads, "failed upload retains residents");
  draw(extra);
  Require(old.expired() && !glIsVertexArray(names[0]) && !glIsBuffer(names[1]) &&
              !glIsBuffer(names[2]) && !draw(model)[0] && !draw(extra)[0] &&
              first.InspectOwnedStorage().assets == visual_cache::MaxUploads, "least recent upload retires");
  first.Clear();
  model.reset();
  ClearItemSurfaceAssets();
  Require(!first.InspectOwnedStorage().assets, "pressure cache clears");
  return {{"chunk_bytes",ItemUploadChunkBytes},{"upload_limit",visual_cache::MaxUploads},{"lru",true},{"owners",2},{"explicit_clear",2},{"revision_change",2},
          {"retries",4},{"last_holder_retired",true}};
}

inline Json CheckLabTargets()
{
  const auto caller = ReadCallerState();
  GLuint unpack{};
  glGenBuffers(1, &unpack);
  glBindBuffer(GL_PIXEL_UNPACK_BUFFER, unpack);
  glBufferData(GL_PIXEL_UNPACK_BUFFER, 4, nullptr, GL_STATIC_DRAW);
  const auto bound = ReadCallerState();
  Require(unpack && glGetError() == GL_NO_ERROR, "small caller pixel buffer");
  PreviewRenderTarget fp, result;
  Require(fp.Initialize(1280, 720, GL_RGBA8) && ReadCallerState() == bound,
          "rectangular target ignores and restores pixel unpack buffer");
  const std::array<GLuint, 2> retained{fp.Color, fp.Depth};
  const auto scene = fp.Framebuffer;
  for (const auto extent : {std::pair{1281, 720}, std::pair{1280, 721},
                            std::pair{0, 512}, std::pair{512, -1}, std::pair{INT_MAX, INT_MAX}})
    Require(!fp.Initialize(extent.first, extent.second, GL_RGBA8) &&
                fp.Framebuffer == scene && fp.Color == retained[0] && fp.Depth == retained[1] &&
                glIsFramebuffer(scene) && glIsTexture(fp.Color) && glIsRenderbuffer(fp.Depth) &&
                ReadCallerState() == bound && glGetError() == GL_NO_ERROR,
            "preview extent refused before changing attachments or caller state");
  {
    RefuseDepthStore refuse;
    Require(!result.Initialize(512, 512, GL_RGBA8), "reject failed lab depth storage");
  }
  Require(RefuseDepthStore::Observed && !glIsRenderbuffer(RefuseDepthStore::Observed) &&
          !result.Framebuffer && ReadCallerState() == bound, "depth refusal restores bindings");
  constexpr size_t peak = (1280 * 720 + 512 * 512) * 7;
  for (bool reject : {true, false})
  {
    RefuseFramebuffer observe(reject, retained);
    Require(result.Initialize(512, 512, GL_RGBA8) == !reject, "lab publication outcome");
    const auto &snapshot = RefuseFramebuffer::Extents;
    const auto &names = RefuseFramebuffer::Observed;
    Require(snapshot.images.size() == 4 && !snapshot.failedQueries && snapshot.logicalBytes == peak &&
            glIsFramebuffer(scene) && glIsTexture(fp.Color) && glIsRenderbuffer(fp.Depth) &&
            ReadCallerState() == bound, "both lab attachment pairs overlap");
    if (reject)
      Require(!glIsFramebuffer(names[0]) && !glIsTexture(names[1]) && !glIsRenderbuffer(names[2]),
              "failed candidate retired");
  }
  const auto framebuffer = result.Framebuffer, depth = result.Depth;
  const auto output = result.TakeColor();
  result.Reset();
  fp.Reset();
  Require(!glIsFramebuffer(framebuffer) && !glIsRenderbuffer(depth) && glIsTexture(output) &&
          !glIsFramebuffer(scene) && !glIsTexture(retained[0]) && !glIsRenderbuffer(retained[1]),
          "only transferred output remains");
  glDeleteTextures(1, &output);
  glBindBuffer(GL_PIXEL_UNPACK_BUFFER, GLuint(caller.unpack));
  glDeleteBuffers(1, &unpack);
  Require(ReadCallerState() == caller && glGetError() == GL_NO_ERROR, "restore lab caller");
  return {{"extent_refusals", 5}, {"logical_peak", peak}, {"transferred_bytes", 512 * 512 * 4}, {"unpack_bytes", 4}};
}

inline Json Run(const std::filesystem::path &report)
{
  PlatformFixture platform;
  auto root = report;
  root += ".entity-icons";
  Require(std::filesystem::create_directory(root), "create isolated creature and item icon fixture");
  const std::string skinId = "borrowed_skin_diagnostic_long_identity";
  const std::string itemId = "bucket_icon_fixture_long_item_identity";
  constexpr auto model = "models/items/bucket/model.gltf";
  const auto files = root / "items";
  const auto skinsRoot = root / "skins";
  const auto skinFiles = skinsRoot / skinId / "textures";
  std::filesystem::create_directories(files);
  std::filesystem::create_directories(skinFiles);
  {
    std::ofstream file(files / "bucket.json");
    file << Json{{"id", itemId}, {"model", model}};
    Require(bool(file), "write isolated item definition");
  }
  constexpr unsigned char pixels[]{19, 71, 137, 255};
  Require(stbi_write_png((skinFiles / "diffuse.png").string().c_str(), 1, 1, 4, pixels, 4), "write test skin pixel");
  auto items = std::make_shared<UItemDefinitionStorage>();
  auto species = std::make_shared<UCreatureDefinitionStorage>();
  auto skins = std::make_shared<USkinDefinitionStorage>();
  auto textures = std::make_shared<UCreatureTextureStorage>();
  auto shaders = std::make_shared<UShaderManager>();
  items->Load(files.string());
  textures->MergeSkinRoot(skinsRoot.string());
  const auto skin = textures->GetTexture("skin/" + skinId + "/diffuse");
  Require(skin && glIsTexture(skin), "test skin has a real texture at its source");
  const auto assetRoot = IUPlatformPaths::Current().AssetRoot();
  const auto asset = FindItemSurfaceAsset(assetRoot / model, UItemDefinitionStorage::ContentRevision());
  Require(asset && std::any_of(asset->Bindings.begin(), asset->Bindings.end(), [](const auto &binding) {
    return binding.Channel == ItemVisualChannel::FillUnits && binding.Maximum >= 1.f;
  }), "fixture uses the live container surface with a fill channel");
  const auto staging = CheckItemStaging(*asset);
  InventoryEntryRef filled;
  filled.Id = itemId;
  filled.contentsId = "water";
  filled.contentsUnits = 1;

  auto service = UInventoryIconService::Create();
  Require(service->Initialize(root / "disk"), "initialize isolated disk icon service");
  const auto fingerprint = BuildItemIconFingerprint(assetRoot, model, items->Get(itemId)->Visual.IconScale);
  {
    UCreaturePreviewRenderer painter(species, skins, textures, shaders);
    UGlTextureOwner seed(painter.CreateSolidColorTexture(64, .1f, .2f, .5f, 1.f));
    Require(seed.Get() && service->StoreIconTexture("item", itemId, "water:1", fingerprint, 64, seed.Get()),
            "seed the production item state disk path");
    glFinish();
    service->FlushManifest();
    Require(service->InspectOwnedStorage().jobs == 0 && service->InspectOwnedStorage().entries == 1,
            "seed completes before retained allocation observation");
  }

  std::uint64_t itemBytes{}, skinBytes{}, speciesBytes{};
  size_t coldBytes = 0, pendingBytes = 0, publishedBytes = 0, attempts = 0;
  const auto inspect = [&](const UGuiIconSource *source, const UContentPreviewRenderer *content,
                           const std::shared_ptr<UCreaturePreviewRenderer> &creature)
  {
    return UGuiIconSource::InspectCreatureItemIconStorage(source, content, creature,
        species.get(), skins.get(), textures.get(), items.get(), shaders.get());
  };
  {
    observation::Scope epoch;
    {
      auto creature = UCreaturePreviewRenderer::Create(species, skins, textures, shaders);
      auto item = UItemPreviewRenderer::Create(items, shaders);
      UContentPreviewRenderer content({}, {}, {}, shaders, creature, item);
      UGuiIconSource source({}, {}, std::make_unique<UCreatureIconCache>(creature, service),
                           std::make_unique<UItemIconCache>(items, service, item));
      const auto cold = inspect(&source, &content, creature);
      Require(cold.supported && cold.cpuBytes == observation::State.live &&
                  cold.creaturePreviewAliases == 3 && cold.itemPreviewAliases == 2,
              "cold cache and shared renderer requests match independent observation");
      {
        const std::shared_ptr<UCreaturePreviewRenderer> foreign(creature.get(), [](auto *) {});
        Require(!inspect(&source, &content, foreign).bindingsMatch, "equal addresses with distinct control blocks fail the join");
      }
      coldBytes = cold.cpuBytes;
      const auto begin = observation::State.attempts;
      Require(!source.GetItemStateIcon(filled), "first state icon request queues work");
      attempts = observation::State.attempts - begin;
      Require(!source.GetItemStateIcon(filled), "duplicate state joins the queued work");
      const auto pending = inspect(&source, &content, creature);
      Require(pending.supported && pending.cpuBytes == observation::State.live && pending.item.pending == 1 &&
                  pending.item.stateRequests == 1 && pending.item.stateBytes > cold.item.stateBytes,
              "captured fill state and its FIFO name are charged once");
      pendingBytes = pending.cpuBytes;
      Require(source.GetSkinIconTexture(skinId) == skin, "skin cache uses the existing atlas texture");
      source.WarmupItemIcons(1);
      const auto icon = source.GetItemStateIcon(filled);
      const auto published = inspect(&source, &content, creature);
      Require(published.supported && published.cpuBytes == observation::State.live && published.item.icons.owned == 1 &&
                  published.item.fingerprints == 1 && !published.item.pending && !published.item.stateRequests &&
                  published.creature.skins.borrowed == 1 && !published.creature.skins.ownedTexels && icon && glIsTexture(icon),
              "completed disk hit retires state input and counts the fingerprint and owned texture");
      publishedBytes = published.cpuBytes;
      {
        RenderImageCensus census;
        source.InspectRenderImages(census);
        const auto live = census.Read();
        skinBytes = ObservedTextureBytes(live, RenderImageRole::SkinIcon, skin);
        itemBytes = ObservedTextureBytes(live, RenderImageRole::ItemIcon, icon);
        Require(skinBytes && itemBytes && skin != icon, "borrowed skin and owned item have distinct images");
      }
      source.ClearItemIconCache();
      source.ClearCreatureIconCache();
      const auto cleared = inspect(&source, &content, creature);
      Require(cleared.supported && cleared.cpuBytes == observation::State.live && !cleared.item.fingerprints &&
                  !cleared.item.icons.owned && !cleared.creature.skins.borrowed && !glIsTexture(icon) && glIsTexture(skin),
              "invalidation retires owned icons and preserves borrowed skin storage");
    }
    Require(!observation::State.live && !observation::State.blocks, "observed cache and renderer requests all retire");
  }

  for (size_t cutoff = 0; cutoff < attempts; ++cutoff)
  {
    observation::Scope epoch;
    {
      UItemIconCache cache(items);
      observation::State.fail_after = observation::State.attempts + cutoff;
      bool refused = false;
      try { cache.GetIcon(filled); }
      catch (const std::bad_alloc &) { refused = true; }
      observation::State.fail_after = SIZE_MAX;
      const auto after = cache.InspectOwnedStorage();
      Require(refused && after.supported && !after.pending && !after.stateRequests &&
                  after.cpuBytes == sizeof(cache) + observation::State.live,
              "refused state admission retires the candidate without separating state from its queue");
      Require(!cache.GetIcon(filled) && cache.PendingWarmupCount() == 1, "same item state request retries successfully");
    }
    Require(!observation::State.live && !observation::State.blocks, "refused state fixture releases cache backing");
  }

  auto creature = UCreaturePreviewRenderer::Create(species, skins, textures, shaders);
  auto item = UItemPreviewRenderer::Create(items, shaders);
  Require(creature->Initialize() && item->Initialize(), "initialize both real preview renderers");
  {
    UGuiIconSource source({}, {}, std::make_unique<UCreatureIconCache>(creature, service));
    const auto icon = source.GetCreatureIconTexture("fixture_missing_species");
    RenderImageCensus census;
    source.InspectRenderImages(census);
    speciesBytes = ObservedTextureBytes(census.Read(), RenderImageRole::CreatureIcon, icon);
    Require(speciesBytes > 0, "fallback creature icon has measured storage");
    source.ClearCreatureIconCache();
    Require(!glIsTexture(icon) && glIsTexture(skin), "creature cache releases fallback and preserves skin");
  }
  const auto itemStorage = [&] { return item->InspectOwnedStorage(items.get(), shaders.get()); };
  const auto creatureStorage = [&] { return creature->InspectOwnedStorage(species.get(), skins.get(), textures.get(), shaders.get()); };
  const auto itemBefore = itemStorage();
  const auto creatureBefore = creatureStorage();
  const auto caller = ReadCallerState();
  {
    RefuseFramebuffer refuse;
    Require(!item->RenderToUniqueTexture(itemId, 128, 45.f, 20.f), "refuse replacement of the item target");
  }
  CheckStagedTarget(itemBefore, itemStorage());
  Require(ReadCallerState() == caller, "refused item target preserves caller bindings");
  {
    RefuseFramebuffer refuse;
    Require(!creature->Render("fixture_species", "", 128, 45.f, 20.f), "refuse replacement of the creature target");
  }
  CheckStagedTarget(creatureBefore, creatureStorage());
  Require(ReadCallerState() == caller, "refused creature target preserves caller bindings");

  const auto checkPersistentDepth = [&] {
    UGlStateScope scope(static_cast<GlStateMask>(GlStateBit::ViewportFb));
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, creatureBefore.framebuffer);
    Require(shared_content_preview_fixture::Attachment(GL_COLOR_ATTACHMENT0) == creatureBefore.colorTexture &&
            shared_content_preview_fixture::Attachment(GL_DEPTH_ATTACHMENT) == creatureBefore.depthBuffer,
            "temporary output leaves the original preview attachments in place");
    const auto previous = shared_content_preview_fixture::Binding(GL_RENDERBUFFER_BINDING);
    glBindRenderbuffer(GL_RENDERBUFFER, creatureBefore.depthBuffer);
    GLint width{}, height{};
    glGetRenderbufferParameteriv(GL_RENDERBUFFER, GL_RENDERBUFFER_WIDTH, &width);
    glGetRenderbufferParameteriv(GL_RENDERBUFFER, GL_RENDERBUFFER_HEIGHT, &height);
    glBindRenderbuffer(GL_RENDERBUFFER, static_cast<GLuint>(previous));
    Require(width == 256 && height == 256, "the actual original depth store stays at its original extent");
  };
  {
    RefuseDepthStore refuse;
    Require(!creature->CreateSolidColorTexture(128, .1f, .3f, .6f, 1.f), "reject real invalid temporary depth allocation");
  }
  const auto failedDepth = RefuseDepthStore::Observed;
  Require(failedDepth && failedDepth != creatureBefore.depthBuffer && !glIsRenderbuffer(failedDepth) &&
              ReadCallerState() == caller, "failed depth allocation retires its name without touching the original");
  checkPersistentDepth();
  const std::array<GLuint, 2> retained{creatureBefore.colorTexture, creatureBefore.depthBuffer};
  {
    RefuseFramebuffer refuse(true, retained);
    Require(!creature->CreateSolidColorTexture(128, .1f, .3f, .6f, 1.f), "reject complete temporary attachments at publication");
  }
  const auto failedAttachments = RefuseFramebuffer::Observed;
  const auto failedPeak = RefuseFramebuffer::Extents;
  Require(failedPeak.images.size() == 4 && !failedPeak.failedQueries && failedPeak.logicalBytes == 573440 &&
              failedAttachments[0] == creatureBefore.framebuffer && failedAttachments[2] != creatureBefore.depthBuffer &&
              !glIsRenderbuffer(failedAttachments[2]) && !glIsTexture(failedAttachments[1]) && ReadCallerState() == caller,
          "both attachment pairs coexist before rejection and only the candidate pair retires");
  checkPersistentDepth();
  UGlTextureOwner solid;
  {
    RefuseFramebuffer observe(false, retained);
    solid = UGlTextureOwner(creature->CreateSolidColorTexture(128, .1f, .3f, .6f, 1.f));
  }
  const auto successfulPeak = RefuseFramebuffer::Extents;
  Require(solid.Get() && glIsTexture(solid.Get()) && successfulPeak.logicalBytes == failedPeak.logicalBytes &&
              !glIsRenderbuffer(RefuseFramebuffer::Observed[2]) && ReadCallerState() == caller,
          "retry returns the rendered color and retires its temporary depth");
  checkPersistentDepth();

  UGlTextureOwner modelIcon(item->RenderToUniqueTexture(itemId, 128, 45.f, 20.f, MakeItemVisualInputs(&filled)));
  const auto uploaded = itemStorage();
  Require(modelIcon.Get() && uploaded.targetTexels == 128 * 128 && uploaded.colorTexture != itemBefore.colorTexture &&
              !glIsFramebuffer(itemBefore.framebuffer) && !glIsRenderbuffer(itemBefore.depthBuffer) &&
              (!glIsTexture(itemBefore.colorTexture) || modelIcon.Get() == itemBefore.colorTexture),
          "successful item resize retires the old target and transfers the separate output");
  size_t vertexBytes = 0, indexBytes = 0;
  for (const auto &primitive : asset->Primitives)
  {
    vertexBytes += primitive.Vertices.size() * sizeof(float);
    indexBytes += primitive.Indices.size() * sizeof(unsigned);
  }
  Require(uploaded.surface.assets == 1 && vertexBytes && indexBytes &&
              uploaded.surface.vertexBytes == vertexBytes && uploaded.surface.indexBytes == indexBytes,
          "item preview accounts the actual model upload against the independent asset layout");

  for (const std::string &name : {"wood_one", "wood_two", "leather_fixture", "iron_fixture", "stone_fixture", "gold_fixture", "diamond_fixture"})
  {
    UGlTextureOwner icon(item->RenderToUniqueTexture(name, 64, 45.f, 20.f));
    Require(icon.Get() != 0, "render each existing color through the item icon path");
  }
  Require(itemStorage().fallbackColorTexels == 6 && itemStorage().resolveFramebuffer,
          "different item identities reuse the six fallback colors");
  const auto lastItem = itemStorage();
  item->Invalidate();
  creature->Invalidate();
  const auto itemAfter = itemStorage();
  const auto creatureAfter = creatureStorage();
  Require(itemAfter.supported && creatureAfter.supported && !itemAfter.surface.assets && !itemAfter.targetTexels &&
              !itemAfter.resolveFramebuffer && !itemAfter.fallbackColorTexels && !creatureAfter.targetTexels &&
              !glIsFramebuffer(lastItem.framebuffer) && !glIsFramebuffer(lastItem.resolveFramebuffer) &&
              !glIsTexture(creatureBefore.colorTexture) && glIsTexture(modelIcon.Get()) && glIsTexture(skin),
          "preview invalidation frees retained attachments while transferred and borrowed outputs remain live");

  {
    ItemSurfaceRenderer surface;
    Require(surface.Initialize(*shaders), "initialize reusable surface shader");
    const auto before = ReadCallerState();
    {
      RefuseIndexUpload refuse;
      Require(!surface.Draw(asset, assetRoot / model, glm::mat4(1.f), glm::mat4(1.f)), "refuse GL index upload");
    }
    const auto rejected = RefuseIndexUpload::Observed;
    Require(!surface.InspectOwnedStorage().assets && rejected[0] && rejected[1] && rejected[2] &&
                !glIsVertexArray(rejected[0]) && !glIsBuffer(rejected[1]) && !glIsBuffer(rejected[2]) &&
                ReadCallerState() == before, "refused upload retires provisional names and preserves caller state");
  }
  textures->LoadFromCreatureAndSkinRoots((root / "absent").string(), {});
  const auto generations = CheckItemGeneration(*shaders, assetRoot / model);
  return {{"status", "PASS"}, {"lab_targets", CheckLabTargets()}, {"item_icon", itemBytes}, {"skin_icon", skinBytes},
          {"creature_icon", speciesBytes}, {"generations", generations}, {"staging", staging}, {"cold_cpu_bytes", coldBytes}, {"pending_cpu_bytes", pendingBytes},
          {"published_cpu_bytes", publishedBytes}, {"state_refusals", attempts},
          {"fallback_colors", lastItem.fallbackColorTexels}, {"item_surface_vertex_bytes", uploaded.surface.vertexBytes},
          {"item_surface_index_bytes", uploaded.surface.indexBytes}, {"staged_targets", true},
          {"retired_failed_upload", true}, {"borrowed_skin_preserved", true},
          {"temporary_depth", {{"rejected", DescribeRenderImages(failedPeak)},
                               {"retry", DescribeRenderImages(successfulPeak)}, {"original_preserved", true}}}};
}

} // namespace cutum::creature_item_icon_fixture
