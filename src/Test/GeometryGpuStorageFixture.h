#pragma once

#include "Render/Engine/GeometryEngine.h"
#include "Render/Engine/DynamicMeshStorage.h"
#include "Render/Engine/TerrainGpuBufferReport.h"
#include "Render/Engine/ViewEngine.h"
#include "Test/CreatureItemIconStorageFixture.h"
#include "World/Core/World.h"
#include "Render/Camera/Camera.h"
#include <cstring>

namespace cutum
{
struct GeometryGpuStorageProbe
{
  static const auto &Batches(const UGeometryEngine &engine) { return engine.renderBatches; }
  static bool Prepare(UGeometryEngine &engine, const std::vector<const BlockInstance *> &ready,
                      const std::map<size_t, UTextureCube> &textures)
  {
    return engine.PrepareRenderBatchesFromBlocks(ready, textures, 7, true);
  }
  static GLuint InstanceStore(UGeometryEngine &engine, bool face)
  {
    return face ? engine.instanceBlockVBO.Id() : engine.instanceVBO.Id();
  }
  static constexpr std::array Initializers{
      &UGeometryEngine::InitCubeBuffers, &UGeometryEngine::InitFaceQuadBuffers,
      &UGeometryEngine::InitPreviewBuffers, &UGeometryEngine::InitOutlineBuffers};

  static void DrawBatch(UGeometryEngine &engine, const RenderBatch &batch, bool faceQuads)
  {
    engine.Render.GreedyMeshing = engine.Render.FaceQuads = faceQuads;
    engine.DrawBatch(batch, glm::mat4(1.f));
  }

  static void DrawCrosshair(UGeometryEngine &engine, int width, int height)
  {
    engine.RenderCrosshair(width, height);
  }

  static bool InitHalo(UGeometryEngine &engine)
  {
    return engine.InitOutlineHaloBuffers();
  }
};
} // namespace cutum

namespace cutum::geometry_gpu_storage_fixture
{
using Role = TerrainGpuBufferRole;
using gui_context_fixture::Require;
using shared_content_preview_fixture::Binding;

struct RejectInstanceMap
{
  PFNGLMAPBUFFERRANGEPROC original = __glewMapBufferRange;
  static inline GLsizeiptr rejected{};
  RejectInstanceMap() { rejected = 0; __glewMapBufferRange = Refuse; }
  ~RejectInstanceMap() { __glewMapBufferRange = original; }
  static void *GLAPIENTRY Refuse(GLenum target, GLintptr, GLsizeiptr bytes, GLbitfield)
  {
    if (target == GL_ARRAY_BUFFER)
      rejected = bytes;
    return nullptr;
  }
};

struct RejectUpload
{
  RejectUpload(GLenum target, GLenum usage) : Original(__glewBufferData), Target(target), Usage(usage)
  {
    Active = this;
    __glewBufferData = Upload;
  }
  ~RejectUpload() { __glewBufferData = Original; Active = nullptr; }
  std::array<GLuint, 3> observed{};
  GLuint packBuffer{};

private:
  PFNGLBUFFERDATAPROC Original;
  GLenum Target, Usage;
  static inline RejectUpload *Active{};

  static void GLAPIENTRY Upload(GLenum target, GLsizeiptr bytes, const void *source, GLenum usage)
  {
    auto &test = *Active;
    if (!test.observed[0] && bytes > 0 && target == test.Target && usage == test.Usage)
    {
      test.observed = {GLuint(Binding(GL_VERTEX_ARRAY_BINDING)), GLuint(Binding(GL_ARRAY_BUFFER_BINDING)),
                       GLuint(Binding(GL_ELEMENT_ARRAY_BUFFER_BINDING))};
      test.packBuffer = GLuint(Binding(GL_PIXEL_PACK_BUFFER_BINDING));
      bytes = -1;
    }
    test.Original(target, bytes, source, usage);
  }
};

inline nlohmann::json Run()
{
  creature_item_icon_fixture::PlatformFixture platform;
  const UGlStateScope state(kGlMaskFpViewmodel3D);
  auto world = std::make_shared<UWorld>(nullptr, std::make_shared<UViewEngine>());
  Require(world->AddUser("geometry_fixture") && world->GetCurrentUserCamera(), "bind the geometry draw camera");
  auto engine = std::make_unique<UGeometryEngine>(world, nullptr, nullptr);
  const auto collect = [&] {
    TerrainGpuBufferCensus census;
    engine->InspectGeometryGpuBuffers(census);
    return census;
  };
  const auto bytes = [](const TerrainGpuBufferSnapshot &s, Role role) { return s.roles[size_t(role)].bytes; };
  Require(!collect().Read().references, "no persistent geometry buffers before initialization");

  const GLint previousVao = Binding(GL_VERTEX_ARRAY_BINDING);
  const GLint previousArray = Binding(GL_ARRAY_BUFFER_BINDING);
  const GLint previousCopy = Binding(GL_COPY_READ_BUFFER_BINDING);
  GLuint sentinelVao{}, sentinelBuffer{}, query{};
  glGenVertexArrays(1, &sentinelVao);
  glGenBuffers(1, &sentinelBuffer);
  glGenQueries(1, &query);
  glBindVertexArray(sentinelVao);
  glBindBuffer(GL_ARRAY_BUFFER, sentinelBuffer);
  glBindBuffer(GL_COPY_READ_BUFFER, sentinelBuffer);
  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, sentinelBuffer);
  glBufferData(GL_ARRAY_BUFFER, 32, nullptr, GL_STATIC_DRAW);

  const auto preserved = [&] {
    return Binding(GL_VERTEX_ARRAY_BINDING) == GLint(sentinelVao) &&
           Binding(GL_ARRAY_BUFFER_BINDING) == GLint(sentinelBuffer) &&
           Binding(GL_ELEMENT_ARRAY_BUFFER_BINDING) == GLint(sentinelBuffer) &&
           Binding(GL_COPY_READ_BUFFER_BINDING) == GLint(sentinelBuffer);
  };
  for (const auto init : GeometryGpuStorageProbe::Initializers)
  {
    RejectUpload reject(GL_ELEMENT_ARRAY_BUFFER, GL_STATIC_DRAW);
    Require(!(engine.get()->*init)(), "geometry initializer rejects an incomplete indexed upload");
    const auto &names = reject.observed;
    Require(names[0] && names[1] && names[2] && !glIsVertexArray(names[0]) && !glIsBuffer(names[1]) &&
                !glIsBuffer(names[2]) && !collect().Read().references && preserved(),
            "rejected geometry names retire and the caller keeps all bindings");
  }

  for (const auto index : {0, 2, 3})
    Require((engine.get()->*GeometryGpuStorageProbe::Initializers[index])() && preserved(),
            "retry the static geometry initializer and preserve the caller bindings");
  const auto base = collect().Read();
  Require(base.total.objects == 7 && base.total.bytes == 1440, "measure static cube, preview and outline");
  Require(bytes(base, Role::GeometryCubeVertices) == 480 && bytes(base, Role::GeometryCubeIndices) == 144 &&
              bytes(base, Role::GeometryPreviewVertices) == 480 && bytes(base, Role::GeometryPreviewIndices) == 144 &&
              bytes(base, Role::GeometryOutlineVertices) == 96 && bytes(base, Role::GeometryOutlineIndices) == 96,
          "each static geometry store matches its independently expected layout");
  Require(engine->InitEngine() && collect().Read().total.objects == base.total.objects,
          "initialize the real geometry engine and retain the successfully retried buffers");
  glBindVertexArray(sentinelVao);
  glBindBuffer(GL_ARRAY_BUFFER, sentinelBuffer);
  glBindBuffer(GL_COPY_READ_BUFFER, sentinelBuffer);

  PreviewRenderTarget target;
  Require(target.Initialize(96), "create real geometry draw target");
  glBindFramebuffer(GL_FRAMEBUFFER, target.Framebuffer);
  glViewport(0, 0, 96, 96);
  const auto primitives = [&](const auto &draw) {
    glBeginQuery(GL_PRIMITIVES_GENERATED, query);
    draw();
    glEndQuery(GL_PRIMITIVES_GENERATED);
    GLuint result{};
    glGetQueryObjectuiv(query, GL_QUERY_RESULT, &result);
    return result;
  };
  RenderBatch batch{};
  batch.ModelMatrices = {glm::mat4(1.f), glm::mat4(1.f)};
  batch.ModelMatrices[1][3][0] = 2.f;
  batch.faceIndices = {0, 1};
  const auto draw = [&](bool face) { return primitives([&] { GeometryGpuStorageProbe::DrawBatch(*engine, batch, face); }); };
  Require(draw(false) == 24 && preserved(), "draw two cube instances while preserving bindings");
  const auto cube = collect().Read();
  Require(bytes(cube, Role::GeometryCubeInstances) == 128, "cube instance store holds exactly two matrices");
  Require(draw(true) == 4 && preserved(), "draw two face instances through the lazy face owner");
  const auto face = collect().Read();
  Require(bytes(face, Role::GeometryFaceVertices) == 80 && bytes(face, Role::GeometryFaceIndices) == 24 &&
              bytes(face, Role::GeometryFaceInstances) == 160, "measure the face layout and its current instance store");
  {
    RejectUpload reject(GL_ARRAY_BUFFER, GL_DYNAMIC_DRAW);
    Require(draw(true) == 0 && reject.observed[1] && preserved() &&
                bytes(collect().Read(), Role::GeometryFaceInstances) == 160,
            "rejected same-size upload preserves the old store and issues zero draws");
  }
  Require(draw(true) == 4 && preserved(), "retry the same face batch after refusal");
  nlohmann::json retainedBatch, emptyBatch;
  const auto camera = world->GetCurrentUserCamera();
  const auto vp = camera->GetProjection() * camera->GetViewMatrix();
  for (bool quads : {false, true})
  {
    const size_t stride = quads ? 80 : 64;
    {
      RejectInstanceMap refusal;
      Require(draw(quads) == 0 && refusal.rejected == GLsizeiptr(2 * stride) && preserved(),
              "mapping refusal issues no draw and restores caller bindings");
    }
    Require(draw(quads) == (quads ? 4u : 24u) && preserved(), "retry both instance layouts");
    std::array<unsigned char, 160> actual{};
    glBindBuffer(GL_COPY_READ_BUFFER, GeometryGpuStorageProbe::InstanceStore(*engine, quads));
    glGetBufferSubData(GL_COPY_READ_BUFFER, 0, GLsizeiptr(2 * stride), actual.data());
    glBindBuffer(GL_COPY_READ_BUFFER, sentinelBuffer);
    for (size_t i = 0; i < 2; ++i)
    {
      const auto matrix = quads ? batch.ModelMatrices[i] : vp * batch.ModelMatrices[i];
      const float tail[4]{batch.faceIndices[i], 0, 0, 0};
      const auto *record = actual.data() + i * stride;
      Require(!std::memcmp(record, &matrix, sizeof(matrix)) &&
                  (!quads || !std::memcmp(record + sizeof(matrix), tail, sizeof(tail))),
              "exact instance matrix, face index and padding after retry");
    }
  }
  {
    using Probe = GeometryGpuStorageProbe;
    BlockInstance left{}, right{};
    left.Id = right.Id = static_cast<BlockId>(1);
    right.model[3][0] = float(CHUNK_SIZE);
    std::map<size_t, UTextureCube> textures;
    textures[1].SetTexture(0);
    textures[2].SetTexture(0);
    const auto &cached = Probe::Batches(*engine);
    const auto prepare = [&](std::vector<const BlockInstance *> ready) {
      return Probe::Prepare(*engine, ready, textures);
    };
    Require(prepare({&left}) && !prepare({&left}) && prepare({&right}) &&
                cached.size() == 1 && cached.front().ModelMatrices.size() == 1 &&
                cached.front().ModelMatrices.front() == right.model,
            "equal visible counts and revision cannot reuse a different column");
    Require(primitives([&] { Probe::DrawBatch(*engine, cached.front(), false); }) == 12,
            "draw only the newly ready cube");
    glm::mat4 uploaded{};
    glBindBuffer(GL_COPY_READ_BUFFER, Probe::InstanceStore(*engine, false));
    glGetBufferSubData(GL_COPY_READ_BUFFER, 0, sizeof(uploaded), &uploaded);
    glBindBuffer(GL_COPY_READ_BUFFER, sentinelBuffer);
    Require(uploaded == vp * right.model && preserved(), "replacement matrix reaches the GPU");
    retainedBatch = DynamicMeshStorage::Geometry(*engine);
    right.faceIndex = 3;
    Require(prepare({&right}), "face change invalidates reuse");
    right.quadSize.x = 2.f;
    Require(prepare({&right}), "quad size change invalidates reuse");
    textures[1].SetTexture(target.Color);
    Require(prepare({&right}) && cached.front().textureID == target.Color, "texture rebinding");
    right.Id = static_cast<BlockId>(2);
    Require(prepare({&left, &right}) && !prepare({&right, &left}) &&
                prepare({&right, &right}) && cached.size() == 1 && cached[0].blockTypeId == 2,
            "compare ordered payloads per material and detect changed multiplicity");
    textures.erase(2);
    Require(prepare({&right, &right}) && cached.empty(), "missing material drops stale geometry");
    textures[2].SetTexture(0);
    Require(prepare({&right}) && prepare({}) && cached.empty(), "retry then empty visibility");
    emptyBatch = DynamicMeshStorage::Geometry(*engine);
    Require(draw(false) == 24 && preserved(), "restore original cube layout");
  }
  batch.ModelMatrices.pop_back();
  batch.faceIndices.pop_back();
  Require(draw(true) == 2 && bytes(collect().Read(), Role::GeometryFaceInstances) == 80, "shrink the same face instance store");

  const auto crosshair = [&](int width, int height) {
    return primitives([&] { GeometryGpuStorageProbe::DrawCrosshair(*engine, width, height); });
  };
  {
    RejectUpload reject(GL_ARRAY_BUFFER, GL_DYNAMIC_DRAW);
    Require(crosshair(96, 96) == 0 && reject.observed[1] && !glIsBuffer(reject.observed[1]) && preserved(),
            "rejected first crosshair upload retires its candidate and keeps bindings");
  }
  Require(crosshair(96, 96) == 6 && preserved(), "draw three non-overlapping crosshair strips");
  Require(GeometryGpuStorageProbe::InitHalo(*engine) && preserved(),
          "selection halo allocation restores bindings");
  const auto liveNames = collect();
  const auto live = liveNames.Read();
  Require(bytes(live, Role::GeometryOutlineVertices) == 96 + 12 * 8 * 3 * sizeof(float) &&
              bytes(live, Role::GeometryOutlineIndices) == 96 + 12 * 36 * sizeof(unsigned),
          "selection census includes twelve edge prisms");
  engine->SetOverlayUiScale(1.5f);
  Require(bytes(live, Role::GeometryCrosshairVertices) == 96 && crosshair(84, 84) == 6 &&
              liveNames.Read().total.bytes == live.total.bytes && collect().Read().total.objects == live.total.objects && preserved(),
          "crosshair resize and UI scaling reuse the same 96-byte store");

  TerrainGpuBufferCensus aliasPreview, aliasGeometry;
  aliasPreview.Add(Role::PreviewCubeVertices, sentinelBuffer);
  aliasGeometry.Add(Role::GeometryCubeVertices, sentinelBuffer);
  const auto joined = DescribeSelectedGpuBuffers({&aliasPreview, &aliasGeometry});
  Require(joined.at("unique_objects") == 1 && joined.at("logical_bytes") == 32 &&
              joined.at("references") == 2 && joined.at("shared_across_roles") == 1 && preserved(),
          "joined census measures the same GL name once across separate owners");

  engine->SetRenderSettings(RenderSettings{});
  Require(liveNames.Read().namesWithoutObject == 3 && !bytes(collect().Read(), Role::GeometryFaceVertices),
          "changing render settings retires exactly the three face buffers");
  engine.reset();
  const auto retired = liveNames.Read();
  Require(retired.namesWithoutObject == live.total.objects && preserved() && glGetError() == GL_NO_ERROR,
          "geometry shutdown retires all its measured stores and leaves caller bindings intact");
  glBindVertexArray(GLuint(previousVao));
  glBindBuffer(GL_ARRAY_BUFFER, GLuint(previousArray));
  glBindBuffer(GL_COPY_READ_BUFFER, GLuint(previousCopy));
  glDeleteQueries(1, &query);
  glDeleteVertexArrays(1, &sentinelVao);
  glDeleteBuffers(1, &sentinelBuffer);
  return {{"status", "PASS"}, {"base", DescribeGeometryGpuBuffers(base)}, {"cube", DescribeGeometryGpuBuffers(cube)},
          {"face", DescribeGeometryGpuBuffers(face)}, {"live", DescribeGeometryGpuBuffers(live)},
          {"retired_names", retired.namesWithoutObject}, {"refused_initializers", GeometryGpuStorageProbe::Initializers.size()},
          {"retained_batch", retainedBatch}, {"empty_batch", emptyBatch},
          {"mapped_layouts_verified", 2}, {"ready_column_replacement_verified", true},
          {"same_size_refusal_retried", true}, {"alias", joined}};
}
} // namespace cutum::geometry_gpu_storage_fixture
