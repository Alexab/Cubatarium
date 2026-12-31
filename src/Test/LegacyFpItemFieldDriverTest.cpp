#include "Test/WestTransparentStateDriverFixture.h"
#include "App/Platform/DesktopPlatformPaths.h"
#include "Core/Platform/Log.h"
#include "Creatures/Visual/Gltf/CreatureGltfLoader.h"
#include "Creatures/Visual/CreatureDrawQueue.h"
#include "Game/Inventory/InventoryTypes.h"
#include "Items/LegacyLooseItemDrawAudit.h"
#include "Render/Engine/RenderImageStorage.h"
#include "Test/FpDigToolEventLifecycleFixture.h"
#include "Test/FpArmMaterialDriverFixture.h"
#include "Test/FpHeldBlockMaterialDriverFixture.h"
#include "Test/FpProceduralMaterialDriverFixture.h"
#include "Test/SkinnedRatReadbackDriverFixture.h"
#include "Test/CreaturePreviewLightIsolationDriverFixture.h"
#include "Test/RigidWalkerFieldAuditDriverFixture.h"
#include "Test/ModernPendingMaterialReadbackDriverFixture.h"
#include "Test/LightOnlyCatalogCutoverFixture.h"
#include "Test/BlockEmissionWorldRetryFixture.h"
#include "Test/FieldLifecycleRegressionFixture.h"
#include "Test/Native/FpToolDepthReadback.h"
#include "Test/Native/ItemPresentationQa.h"
#include "Test/LegacyLooseQueueFixture.h"
#include "Test/LegacyCargoLightFixture.h"
#include "Test/EffectBillboardFieldFixture.h"
#include "World/Items/WorldItemSystem.h"
#include <GLFW/glfw3.h>
#include <array>
#include <chrono>
#include <cmath>
#include <iostream>
#include <string_view>
#include <system_error>

namespace
{
using namespace cutum;
using Json = nlohmann::json;
namespace fs = std::filesystem;
using Triangle = std::array<glm::vec3, 3>;
using Rgb = std::array<int, 3>;
constexpr Rgb Albedo{192, 128, 64};
constexpr int FpWidth = 1280, FpHeight = 720, IconSize = 256;
constexpr const char *Item = "raw_meat";

void Check(bool condition, const char *message)
{
  if (!condition)
    throw std::runtime_error(message);
}

Rgb ReferenceColor(double intensity)
{
  Rgb rgb{};
  for (size_t i = 0; i < rgb.size(); ++i)
  {
    const double channel = Albedo[i] / 255.;
    const double decoded = channel <= .04045 ? channel / 12.92
                                              : std::pow((channel + .055) / 1.055, 2.4);
    const double linear = decoded * intensity;
    const double encoded = linear <= .0031308 ? linear * 12.92
                                              : 1.055 * std::pow(linear, 1. / 2.4) - .055;
    rgb[i] = int(std::lround(encoded * 255.));
  }
  return rgb;
}

glm::mat4 Translate(glm::vec3 value) { return glm::translate(glm::mat4(1), value); }
glm::mat4 Scale(glm::vec3 value) { return glm::scale(glm::mat4(1), value); }
glm::mat4 Rotate(float degrees, glm::vec3 axis)
{
  return glm::rotate(glm::mat4(1), glm::radians(degrees), axis);
}

glm::mat4 IdleRoot(bool left)
{
  return Translate({left ? -.52f : .52f, -.86f, -.30f}) *
      Rotate(88, {1, 0, 0}) * Rotate(left ? -6.f : 6.f, {0, 1, 0}) *
      Scale({left ? -1.f : 1.f, 1, 1});
}

glm::mat4 FpViewProjection()
{
  return glm::perspective(glm::radians(72.f), float(FpWidth) / FpHeight, .05f, 10.f) *
      glm::lookAt(glm::vec3(0), glm::vec3(.05f, -.15f, -1), glm::vec3(0, 1, 0));
}

std::vector<Triangle> MeshTriangles(const CreatureGltfMeshAsset &mesh)
{
  std::vector<Triangle> triangles;
  for (const auto &primitive : mesh.primitives)
  {
    const auto &indices = primitive.mesh.indices;
    const auto &vertices = primitive.mesh.interleavedPosUv;
    Check(indices.size() % 3 == 0, "reference uses indexed triangles");
    for (size_t i = 0; i < indices.size(); i += 3)
    {
      Triangle triangle;
      for (size_t vertex = 0; vertex < 3; ++vertex)
      {
        const size_t offset = indices[i + vertex] * size_t(5);
        Check(offset + 4 < vertices.size(), "reference index selects a position/UV vertex");
        triangle[vertex] = {vertices[offset], vertices[offset + 1], vertices[offset + 2]};
      }
      triangles.push_back(triangle);
    }
  }
  return triangles;
}

void Project(const std::vector<Triangle> &source, const glm::mat4 &mvp, int width, int height,
             std::vector<Triangle> &result)
{
  for (const auto &triangle : source)
  {
    Triangle projected;
    for (size_t i = 0; i < triangle.size(); ++i)
    {
      const auto clip = mvp * glm::vec4(triangle[i], 1);
      Check(clip.w > 0, "fixture triangles remain in front of the camera");
      const auto normalized = glm::vec3(clip) / clip.w * .5f + .5f;
      projected[i] = {normalized.x * width, normalized.y * height, normalized.z};
    }
    result.push_back(projected);
  }
}

std::vector<Triangle> ProjectArms(const glm::mat4 &vp)
{
  std::vector<Triangle> box;
  const std::array<glm::vec3, 8> corners{{
      {-.5f, -.5f, -.5f}, {.5f, -.5f, -.5f}, {.5f, .5f, -.5f}, {-.5f, .5f, -.5f},
      {-.5f, -.5f, .5f}, {.5f, -.5f, .5f}, {.5f, .5f, .5f}, {-.5f, .5f, .5f}}};
  const std::array<std::array<int, 4>, 6> faces{{
      {0, 1, 2, 3}, {4, 5, 6, 7}, {0, 1, 5, 4}, {1, 2, 6, 5}, {2, 3, 7, 6}, {3, 0, 4, 7}}};
  for (const auto &face : faces)
  {
    box.push_back({corners[face[0]], corners[face[1]], corners[face[2]]});
    box.push_back({corners[face[0]], corners[face[2]], corners[face[3]]});
  }
  std::vector<Triangle> arms;
  for (const bool left : {false, true})
  {
    const auto root = vp * IdleRoot(left);
    Project(box, root * Translate({0, -.26f, 0}) * Scale({.18f, .52f, .18f}), FpWidth, FpHeight, arms);
    Project(box, root * Translate({0, -.55f, .02f}) * Scale({.16f, .16f, .16f}), FpWidth, FpHeight, arms);
  }
  return arms;
}

struct Hit { float Depth{1}, Margin{}; };
struct Probe { glm::ivec2 Pixel; float Depth; };

Hit Closest(glm::vec2 p, const std::vector<Triangle> &triangles)
{
  Hit nearest;
  for (const auto &[a, b, c] : triangles)
  {
    const float area = (b.x - a.x) * (c.y - a.y) - (c.x - a.x) * (b.y - a.y);
    if (std::abs(area) <= 1e-6f)
      continue;
    const float v = ((p.x - a.x) * (c.y - a.y) - (c.x - a.x) * (p.y - a.y)) / area;
    const float w = ((b.x - a.x) * (p.y - a.y) - (p.x - a.x) * (b.y - a.y)) / area;
    const float u = 1 - v - w;
    const float margin = std::min({u, v, w});
    if (margin < 0)
      continue;
    const float depth = u * a.z + v * b.z + w * c.z;
    if (depth >= 0 && depth < nearest.Depth)
      nearest = {depth, margin};
  }
  return nearest;
}

std::vector<Probe> SelectProbes(const std::vector<Triangle> &item,
                                const std::vector<Triangle> &arms, int width, int height)
{
  std::vector<Probe> probes;
  for (int y = 8; y < height - 8; y += 8)
    for (int x = 8; x < width - 8; x += 8)
    {
      const glm::vec2 pixel(x + .5f, y + .5f);
      const auto hit = Closest(pixel, item);
      if (hit.Margin < .12f || hit.Depth + .001f >= Closest(pixel, arms).Depth)
        continue;
      const auto separated = [&](const Probe &probe) {
        return glm::length(glm::vec2(probe.Pixel - glm::ivec2(x, y))) >= 24.f;
      };
      if (std::all_of(probes.begin(), probes.end(), separated))
        probes.push_back({{x, y}, hit.Depth});
      if (probes.size() == 3)
        return probes;
    }
  throw std::runtime_error("CPU projection found fewer than three visible interior item probes");
}

bool CapturePixels(const std::vector<Probe> &probes, const Rgb &rgb, const bool depth_available,
                   Json &row)
{
  bool matched = true;
  bool baseline_matched = true;
  row["pixels"] = Json::array();
  for (const auto &probe : probes)
  {
    std::array<unsigned char, 4> rgba{};
    glReadPixels(probe.Pixel.x, probe.Pixel.y, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
    float depth = 1;
    if (depth_available)
    {
      glReadPixels(probe.Pixel.x, probe.Pixel.y, 1, 1, GL_DEPTH_COMPONENT, GL_FLOAT, &depth);
      Check(std::abs(depth - probe.Depth) <= .0003f, "readback depth agrees with isolated item geometry");
    }
    bool pixel_matched = rgba[3] == 255;
    bool baseline_pixel_matched = pixel_matched;
    for (size_t i = 0; i < rgb.size(); ++i)
    {
      pixel_matched &= std::abs(int(rgba[i]) - rgb[i]) <= 2;
      baseline_pixel_matched &= std::abs(int(rgba[i]) - Albedo[i]) <= 2;
    }
    row["pixels"].push_back({{"pixel", {probe.Pixel.x, probe.Pixel.y}}, {"expected_rgb", rgb},
       {"actual_rgba", rgba}, {"depth", depth_available ? Json(depth) : Json(nullptr)},
       {"expected_depth", depth_available ? Json(probe.Depth) : Json(nullptr)}, {"match", pixel_matched}});
    matched &= pixel_matched;
    baseline_matched &= baseline_pixel_matched;
  }
  row["baseline_rgb_match"] = baseline_matched;
  return matched;
}

float MatrixError(const glm::mat4 &left, const glm::mat4 &right)
{
  float error = 0;
  for (int column = 0; column < 4; ++column)
    for (int i = 0; i < 4; ++i)
      error = std::max(error, std::abs(left[column][i] - right[column][i]));
  return error;
}

float UniformMvpError(UShaderProgram &program, const glm::mat4 &expected)
{
  const GLint location = program.GetUniformLocation("mvp_matrix");
  Check(location >= 0, "linked program exposes legacy MVP");
  glm::mat4 actual{};
  glGetUniformfv(program.GetProgramID(), location, &actual[0][0]);
  return MatrixError(actual, expected);
}

void TestCases(const fs::path &repository, const fs::path &report_path, Json &report)
{
  {
    auto &cache = ItemGltfTextureCache::Instance();
    const char *names[] = {"other", "leather_iron", "iron_copper", "copper"};
    using Pixel = std::array<unsigned char, 4>;
    const Pixel expected[] = {{160,160,170,255}, {120,78,42,255}, {170,175,185,255}, {184,115,51,255}};
    GLuint sentinel{}, unpack{};
    glGenTextures(1, &sentinel);
    glBindTexture(GL_TEXTURE_2D, sentinel);
    glGenBuffers(1, &unpack);
    glBindBuffer(GL_PIXEL_UNPACK_BUFFER, unpack);
    glPixelStorei(GL_UNPACK_SKIP_ROWS, 3);
    GLuint ids[4]{};
    for (size_t i = 0; i < 4; ++i)
    {
      ids[i] = cache.EquipmentFallback(names[i]);
      GLint bound{}, buffer{}, rows{};
      glGetIntegerv(GL_TEXTURE_BINDING_2D, &bound);
      glGetIntegerv(GL_PIXEL_UNPACK_BUFFER_BINDING, &buffer);
      glGetIntegerv(GL_UNPACK_SKIP_ROWS, &rows);
      Check(GLuint(bound) == sentinel && GLuint(buffer) == unpack && rows == 3, "fallback upload state");
      glBindTexture(GL_TEXTURE_2D, ids[i]);
      Pixel pixel{};
      glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixel.data());
      Check(pixel == expected[i] && glGetError() == GL_NO_ERROR, "fallback material color");
      glBindTexture(GL_TEXTURE_2D, sentinel);
    }
    glPixelStorei(GL_UNPACK_SKIP_ROWS, 0);
    glDeleteBuffers(1, &unpack);
    glDeleteTextures(1, &sentinel);
    cache.Clear();
    for (int i = 0; i < 1024; ++i)
      Check(cache.EquipmentFallback(names[i%4] + std::to_string(i)) == ids[i%4], "fallback reuse");
    RenderImageCensus census;
    cache.InspectRenderImages(census);
    auto snapshot = census.Read();
    auto storage = cache.InspectCurrentStorage();
    Check(snapshot.images.size() == 4 && snapshot.logicalBytes == 16 &&
          storage.images == 4 && storage.rgbaBytes == 16, "fallback image census");
    cache.ClearForContextShutdown();
    for (GLuint id : ids) Check(!glIsTexture(id), "fallback retirement");
    Check(glIsTexture(cache.EquipmentFallback("iron")), "fallback recreation");
    cache.ClearForContextShutdown();
    report["fallback"] = {{"images", storage.images}, {"bytes", snapshot.logicalBytes},
                          {"aliases", 1024}, {"retired", true}, {"recreated", true}};
  }
  const auto source = repository / "models/items/raw_meat/_itemgen_reference";
  const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
  const auto assets = report_path.parent_path() / (report_path.stem().string() + "-assets-" + std::to_string(stamp));
  const auto model = assets / "model.gltf";
  Check(fs::create_directories(assets / "textures") && fs::create_directory(assets / "definitions"),
        "fixture owns its new asset folders");
  Check(fs::copy_file(source / "model.gltf", model) &&
            fs::copy_file(source / "model.bin", assets / "model.bin"),
        "fixture reuses the previous published glTF geometry");
  const std::array<unsigned char, 16> pixels{192,128,64,255, 192,128,64,255,
                                             192,128,64,255, 192,128,64,255};
  Check(stbi_write_png((assets / "textures/diffuse.png").string().c_str(), 2, 2, 4, pixels.data(), 8) == 1,
        "author independent constant legacy atlas");
  const auto read = [](const fs::path &path) {
    std::ifstream input(path);
    return Json::parse(input);
  };
  auto def = read(repository / "content/items/raw_meat.json");
  def["model"] = model.generic_string();
  {
    std::ofstream output(assets / "definitions/raw_meat.json");
    output << def.dump();
    output.close();
    Check(output.good(), "write isolated raw_meat definition");
  }
  const auto legacy = read(model);
  Check(!legacy.at("extras").contains("design_version"), "fixture glTF enters the ordinary legacy selection");
  IUPlatformPaths::SetGlobal(std::make_shared<UDesktopPlatformPaths>());
  Check(IUPlatformPaths::Current().AssetExists(model.generic_string()), "real asset selection resolves the legacy fixture");
  auto items = std::make_shared<UItemDefinitionStorage>();
  items->Load((assets / "definitions").string());
  const auto *item = items->Get(Item);
  Check(item && item->ModelPath == model.generic_string() &&
            item->Visual.FitAxis == "longest" && std::abs(DefaultWieldScale(*item) - .95f) < 1e-6f &&
            item->Visual.FpScale == 1.f && item->Visual.IconScale == 1.f,
        "ordinary selection retains the raw_meat presentation scalars");
  Check(!FindItemSurfaceAsset(model, UItemDefinitionStorage::ContentRevision()), "no ItemSurface overrides the real legacy asset");
  const auto mesh = CreatureGltfLoader::LoadFromFile(model.string());
  Check(mesh && mesh->primitives.size() == 3, "actual legacy loader resolves all three indexed primitives");
  const auto triangles = MeshTriangles(*mesh);
  Check(!triangles.empty(), "reference contains drawable legacy geometry");
  glm::vec3 low(std::numeric_limits<float>::max()), high(-std::numeric_limits<float>::max());
  for (const auto &triangle : triangles)
    for (const auto &position : triangle)
    {
      low = glm::min(low, position);
      high = glm::max(high, position);
    }
  const auto center = (low + high) * .5f;
  const auto size = high - low;
  const auto extent = std::max({size.x, size.y, size.z});
  Check(extent > 0 && ReferenceColor(1) == Albedo && ReferenceColor(.25) == Rgb{102, 66, 30},
        "independently specified sRGB endpoints");
  report["fixture"] = {{"geometry", source.generic_string()}, {"fixture_assets", assets.generic_string()},
     {"legacy_primitives", mesh->primitives.size()}, {"triangles", triangles.size()}, {"world_provider", "standalone supplied gain 1"},
     {"production_gameplay_entry", "SOURCE_WIRED_NATIVE_UNTESTED"}};
  report["storage_layout"] = {{"renderer_inline", sizeof(UFpViewmodelRenderer)},
      {"params_inline", sizeof(FpViewmodelDrawParams)}, {"audit_inline", sizeof(FpViewmodelDrawAudit)},
      {"legacy_draw_witness_inline", sizeof(FpLegacyItemDrawAudit)}, {"shader_owner_inline", sizeof(UShaderProgram)},
      {"extra_shader_programs_per_manager", 1}, {"shader_lifetime", "lazy in existing manager"}};
  report["legacy_loose_storage_layout"] = {
      {"draw_request_inline", sizeof(CreatureDrawRequest)},
      {"audit_scope_stack", sizeof(UItemSurfaceDrawAuditScope)},
      {"audit_tls_pointer", sizeof(UItemSurfaceDrawAuditScope::Current)},
      {"selected_body_audit_inline", sizeof(LegacyLooseItemDrawAudit)},
      {"selected_primitive_audit_inline", sizeof(LegacyLoosePrimitiveDrawAudit)},
      {"draw_sample_stack", sizeof(WorldItemDrawLight)},
      {"scope", "selected-body observer is opt-in; no new draw-request or renderer member"}};

  auto fp_shaders = std::make_shared<UShaderManager>();
  UFpViewmodelRenderer fp(items, nullptr, nullptr, nullptr, fp_shaders);
  report["legacy_owners"]["cold"] = LegacyOwnerSample();
  Check(fp.Initialize(), "standalone renderer uses a fresh shader manager");
  const auto skin_shader = fp_shaders->GetShader("fp_viewmodel");
  Check(skin_shader && skin_shader->GetUniformLocation("uLightIntensity") < 0 &&
            !fp_shaders->HasShader("fp_legacy_item"), "initial studio shader has no new lighting resources");
  UItemQaTarget target(FpWidth, FpHeight);
  const auto vp = FpViewProjection();
  const auto arms = ProjectArms(vp);
  InventoryEntryRef entry;
  entry.empty = false;
  entry.kind = InventoryEntryKind::Item;
  entry.Id = Item;
  entry.count = 1;
  const std::array<const char *, 4> phases{{"baseline", "wrong_intensity", "restored", "studio"}};
  for (const bool left : {false, true})
  {
    const auto mvp = vp * IdleRoot(left) * Translate({left ? -.04f : .04f, -.62f, -.14f}) *
        Rotate(-87, {1, 0, 0}) * Scale(glm::vec3(.95f * .85f * .95f / extent)) * Translate(-center);
    std::vector<Triangle> screen;
    Project(triangles, mvp, FpWidth, FpHeight, screen);
    const auto probes = SelectProbes(screen, arms, FpWidth, FpHeight);
    for (size_t phase = 0; phase < phases.size(); ++phase)
    {
      const bool studio = phase == 3, wrong = phase == 1;
      const float intensity = (studio || wrong) ? .25f : 1.f;
      FpViewmodelDrawParams params;
      params.FramebufferW = FpWidth;
      params.FramebufferH = FpHeight;
      params.TargetFramebuffer = target.Fbo;
      params.SpeciesId = "human";
      params.Active = left ? nullptr : &entry;
      params.Offhand = left ? &entry : nullptr;
      params.ItemLightIntensity = intensity;
      params.LightLegacyWorldItem = !studio;
      FpViewmodelDrawAudit audit;
      params.Audit = &audit;
      target.Bind();
      skin_shader->Use();
      fp.DrawWorldOverlay(params);
      GLint restored = 0;
      glGetIntegerv(GL_CURRENT_PROGRAM, &restored);
      Check(restored == GLint(skin_shader->GetProgramID()), "draw restores the previously bound FP program");
      const auto world_shader = fp_shaders->GetShader("fp_legacy_item");
      Check(world_shader && world_shader->GetProgramID() != skin_shader->GetProgramID(),
            "legacy world rendering binds a separate linked program");
      const auto shader = studio ? skin_shader : world_shader;
      Check(audit.Items.empty() && audit.LegacyItems.size() == mesh->primitives.size(),
            "normal draw issues all legacy primitives through HeldScratch");
      Json row{{"hand", left ? "left" : "right"}, {"phase", phases[phase]}, {"program", shader->GetProgramID()},
               {"restored_program", restored}, {"draws", Json::array()}};
      for (size_t i = 0; i < audit.LegacyItems.size(); ++i)
      {
        const auto &draw = audit.LegacyItems[i];
        const auto &primitive = mesh->primitives[i];
        const float error = MatrixError(draw.Mvp, mvp);
        const auto texture = ItemGltfTextureCache::Instance().Get(model, primitive.textureStem);
        row["draws"].push_back({{"mesh_hash", draw.MeshHash}, {"indices", draw.IndexCount},
                                 {"program", draw.Program}, {"mvp_error", error}, {"texture", draw.Texture}});
        Check(draw.Id == Item && draw.Left == left && draw.Program == shader->GetProgramID() &&
                  draw.WorldLighting == !studio && draw.MeshHash == primitive.GpuHash &&
                  draw.IndexCount == primitive.mesh.indices.size() && texture && texture == draw.Texture &&
                  error <= 1e-5f,
              "actual legacy program, geometry, texture and MVP match the declared source");
      }
      if (!studio)
      {
        Check(UniformMvpError(*shader, mvp) <= 1e-5f, "the world program retains the expected legacy MVP");
        const auto location = shader->GetUniformLocation("uLightIntensity");
        Check(location >= 0, "legacy field intensity is active in the production program");
        float value{};
        glGetUniformfv(shader->GetProgramID(), location, &value);
        row["actual_uniform"] = value;
        Check(std::abs(value - intensity) <= 1e-6f && (!wrong || std::abs(value - 1) > .5f),
              "legacy world uniform uses the expected gain and rejects the wrong binding as baseline");
      }
      const auto expected_rgb = ReferenceColor(studio ? 1 : intensity);
      const bool endpoint = CapturePixels(probes, expected_rgb, true, row);
      report["rows"].push_back(std::move(row));
      Check(endpoint && report["rows"].back().at("baseline_rgb_match") == !wrong,
            "legacy resolved RGB, wrong intensity and restored output match the independent oracle");
      Check(glGetError() == GL_NO_ERROR, "actual legacy draw/readback has no GL errors");
    }
  }

  auto icon_shaders = std::make_shared<UShaderManager>();
  UItemPreviewRenderer preview(items, icon_shaders);
  Check(preview.Initialize(), "ordinary icon renderer uses isolated programs");
  const auto icon_shader = icon_shaders->GetShader("gui_prefab_icon");
  const auto world_shader = fp_shaders->GetShader("fp_legacy_item");
  Check(world_shader && icon_shader, "both independent legacy programs are present");
  world_shader->Use();
  world_shader->SetFloat("uLightIntensity", .25f);
  const auto image = UGlTextureOwner(preview.RenderToUniqueTexture(Item, IconSize, 0, 0));
  GLint caller_program = 0;
  glGetIntegerv(GL_CURRENT_PROGRAM, &caller_program);
  Check(image.Get() && icon_shader->GetUniformLocation("uLightIntensity") < 0 &&
            caller_program == GLint(world_shader->GetProgramID()) &&
            !icon_shaders->HasShader("fp_legacy_item"), "ordinary legacy icon uses the existing unlit program");
  const auto icon_mvp = glm::perspective(glm::radians(35.f), 1.f, .1f, 50.f) *
      glm::lookAt(glm::vec3(0, 0, 3), glm::vec3(0), glm::vec3(0, 1, 0)) *
      Scale(glm::vec3(1.2f / extent)) * Translate(-center);
  Check(UniformMvpError(*icon_shader, icon_mvp) <= 1e-5f, "ordinary icon selected the actual legacy mesh fit");
  std::vector<Triangle> icon_screen;
  Project(triangles, icon_mvp, IconSize, IconSize, icon_screen);
  const auto icon_probes = SelectProbes(icon_screen, {}, IconSize, IconSize);
  target.Bind();
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, image.Get(), 0);
  glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, 0);
  Check(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE, "legacy icon color inspection framebuffer is complete");
  Json icon{{"phase", "gui_prefab_icon"}, {"program", icon_shader->GetProgramID()},
            {"preceding_world_program", caller_program}, {"preceding_world_intensity", .25f}};
  const bool icon_match = CapturePixels(icon_probes, Albedo, false, icon);
  report["rows"].push_back(std::move(icon));
  Check(icon_match && glGetError() == GL_NO_ERROR, "legacy GUI icon remains unlit after gameplay draws");
  report["legacy_owners"]["first_person"] = LegacyOwnerSample();
  cutum::RunLegacyLooseQueueControls(report, assets);
  report["legacy_owners"]["retired"] = LegacyOwnerSample();
}
} // namespace

static fs::path CreateDigEventRun(const fs::path &directory)
{
  fs::create_directories(directory);
  const auto tick = std::chrono::system_clock::now().time_since_epoch().count();
  for (unsigned attempt = 0; attempt < 16; ++attempt)
  {
    const auto run = directory / ("run-" + std::to_string(tick) + "-" + std::to_string(attempt));
    std::error_code error;
    if (fs::create_directory(run, error))
      return run / "driver.json";
    if (error && error != std::errc::file_exists)
      throw fs::filesystem_error("cannot create dig event run directory", run, error);
  }
  throw std::runtime_error("cannot reserve a unique dig event run directory");
}

int main(int argc, char **argv)
{
  if(argc==4&&std::string_view(argv[1])=="--west-transparent-state")
    return cutum::west_transparent_state_fixture::Run(argv[0],argv[2],argv[3]);
  const std::string_view option = argc >= 4 ? argv[1] : "";
  const bool autoDig = option == "--fp-dig-tool-event-lifecycle-auto";
  const bool autoCargo = option == "--legacy-cargo-light-auto";
  const bool autoEffect = option == "--effect-billboard-field-auto";
  const bool dig = argc == 5 && (option == "--fp-dig-tool-event-lifecycle" || autoDig);
  const bool cargo = argc == 4 && (option == "--legacy-cargo-light" || autoCargo);
  const bool effect = argc == 4 && (option == "--effect-billboard-field" || autoEffect);
  const bool arm = argc == 4 && option == "--fp-arm-material";
  const bool block = argc == 4 && option == "--fp-held-block-material";
  const bool procedural = argc == 4 && option == "--fp-procedural-material";
  const bool skinned = argc == 4 && option == "--skinned-rat-readback";
  const bool creaturePreview = argc == 4 && option == "--creature-preview-light-isolation";
  const bool rigidWalker = argc == 4 && option == "--rigid-walker-field-audit";
  const bool modernPendingMaterial = argc == 4 && option == "--modern-pending-material-readback";
  const bool lightOnlyCutover = argc == 4 && option == "--light-only-catalog-cutover";
  const bool blockEmissionRetry = argc == 4 && option == "--block-emission-world-retry";
  const bool fieldLifecycle = argc == 4 && option == "--field-lifecycle-regression";
  const bool custom = fieldLifecycle || dig || cargo || effect || arm || block || procedural || skinned || creaturePreview || rigidWalker || modernPendingMaterial || lightOnlyCutover || blockEmissionRetry;
  if (argc != 3 && !custom)
  {
    std::cerr << "usage: legacy_fp_item_field_driver_test <repository-root> <report.json>\n"
                 "       legacy_fp_item_field_driver_test --fp-dig-tool-event-lifecycle <repository-root> <fixture.json> <new report.json>\n"
                 "       legacy_fp_item_field_driver_test --fp-dig-tool-event-lifecycle-auto <repository-root> <fixture.json> <run-directory>\n"
                 "       legacy_fp_item_field_driver_test --legacy-cargo-light <repository-root> <new report.json>\n"
                 "       legacy_fp_item_field_driver_test --legacy-cargo-light-auto <repository-root> <run-directory>\n"
                 "       legacy_fp_item_field_driver_test --effect-billboard-field <repository-root> <new report.json>\n"
                 "       legacy_fp_item_field_driver_test --effect-billboard-field-auto <repository-root> <run-directory>\n"
                 "       legacy_fp_item_field_driver_test --fp-arm-material <repository-root> <new report.json>\n"
                 "       legacy_fp_item_field_driver_test --fp-held-block-material <repository-root> <new report.json>\n"
                 "       legacy_fp_item_field_driver_test --fp-procedural-material <repository-root> <new report.json>\n"
                 "       legacy_fp_item_field_driver_test --skinned-rat-readback <repository-root> <new report.json>\n"
                 "       legacy_fp_item_field_driver_test --creature-preview-light-isolation <repository-root> <new report.json>\n"
                 "       legacy_fp_item_field_driver_test --rigid-walker-field-audit <repository-root> <new report.json>\n"
                 "       legacy_fp_item_field_driver_test --modern-pending-material-readback <repository-root> <new report.json>\n"
                 "       legacy_fp_item_field_driver_test --light-only-catalog-cutover <repository-root> <new report.json>\n"
                 "       legacy_fp_item_field_driver_test --field-lifecycle-regression <repository-root> <new report.json>\n"
                 "       legacy_fp_item_field_driver_test --block-emission-world-retry <repository-root> <new report.json>\n";
    return 2;
  }
  fs::path report_path;
  try
  {
    const auto output = fs::absolute(argv[dig ? 4 : custom ? 3 : 2]);
    report_path = autoDig || autoCargo || autoEffect ? CreateDigEventRun(output) : output;
    fs::create_directories(report_path.parent_path());
    Check(!custom || !fs::exists(report_path), "event output already exists");
    if (dig)
      std::cout << "FP dig tool event receipt " << report_path << '\n';
  }
  catch (const std::exception &error)
  {
    std::cerr << error.what() << '\n';
    return 1;
  }
  CubatariumSetSuppressErrorDialogs(true);
  CubatariumInitLogging(argv[0], false);
  Json report{{"schema", fieldLifecycle ? "s5.07.field-lifecycle-regression-driver.v1" : blockEmissionRetry ? "s5.06.block-emission-world-retry-driver.v1" : lightOnlyCutover ? "s5.06.light-only-catalog-cutover-driver.v1" : dig ? "fp-dig-tool-event-lifecycle-driver.v1" : cargo ? "s5.04.legacy-physical-cargo-light-driver.v1" : effect ? "s5.04.effect-billboard-field-driver.v1" : arm ? "s5.04.fp-arm-material-driver.v1" : block ? "s5.04.fp-held-block-material-driver.v1" : procedural ? "s5.04.fp-procedural-material-driver.v1" : skinned ? "s5.04.skinned-rat-gpu-readback-driver.v1" : creaturePreview ? "s5.04.creature-preview-light-isolation-driver.v1" : rigidWalker ? "s5.04.rigid-walker-field-audit-driver.v1" : modernPendingMaterial ? "s5.04.modern-pending-material-readback-driver.v1" : "s5.04.legacy-fp-item-field.v1"}, {"status", "FAIL"},
              {"rows", Json::array()}};
  GLFWwindow *window = nullptr;
  try
  {
    Check(glfwInit() == GLFW_TRUE, "real GL fixture initializes GLFW");
    glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 3);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    if (modernPendingMaterial)
    {
      glfwWindowHint(GLFW_DEPTH_BITS, 24);
      glfwWindowHint(GLFW_STENCIL_BITS, 8);
      glfwWindowHint(GLFW_SAMPLES, 0);
    }
    window = glfwCreateWindow(320, 240, "legacy FP field test", nullptr, nullptr);
    Check(window != nullptr, "real GL core context");
    glfwMakeContextCurrent(window);
    glewExperimental = GL_TRUE;
    Check(glewInit() == GLEW_OK, "real GL function loading");
    (void)glGetError(); // GLEW may probe extension compatibility in a core context.
    report["driver"] = reinterpret_cast<const char *>(glGetString(GL_RENDERER));
    report["version"] = reinterpret_cast<const char *>(glGetString(GL_VERSION));
    if (dig)
      cutum::fp_dig_tool_fixture::Run(fs::absolute(argv[2]), fs::absolute(argv[3]), report_path, report);
    else if (cargo)
      cutum::legacy_cargo_light_fixture::Run(fs::absolute(argv[2]), report_path, report);
    else if (effect)
      cutum::effect_billboard_field_fixture::Run(fs::absolute(argv[2]), report_path, report);
    else if (arm)
      cutum::fp_arm_material_fixture::Run(fs::absolute(argv[2]), report_path, report);
    else if (block)
      cutum::fp_held_block_fixture::Run(fs::absolute(argv[2]), report_path, report);
    else if (procedural)
      cutum::fp_procedural_material_fixture::Run(fs::absolute(argv[2]), report_path, report);
    else if (skinned)
      cutum::skinned_rat_readback_fixture::Run(fs::absolute(argv[2]), report);
    else if (creaturePreview)
      cutum::creature_preview_isolation_fixture::Run(fs::absolute(argv[2]), report_path, report);
    else if (rigidWalker)
      cutum::rigid_walker_field_audit_fixture::Run(fs::absolute(argv[2]), report_path, report);
    else if (fieldLifecycle)
      cutum::field_lifecycle_regression_fixture::Run(fs::absolute(argv[2]), report_path, report);
    else if (blockEmissionRetry)
      cutum::block_emission_world_retry_fixture::Run(fs::absolute(argv[2]), report_path, report);
    else if (lightOnlyCutover)
      cutum::light_only_catalog_cutover_fixture::Run(fs::absolute(argv[2]), report_path, report);
    else if (modernPendingMaterial)
      cutum::modern_pending_material_readback_fixture::Run(fs::absolute(argv[2]), report_path, report);
    else
      TestCases(fs::absolute(argv[1]), report_path, report);
    report["status"] = "PASS";
  }
  catch (const std::exception &error)
  {
    report["failure"] = error.what();
  }
  if (window)
  {
    ItemGltfTextureCache::ClearForContextShutdown();
    glfwDestroyWindow(window);
  }
  glfwTerminate();
  CubatariumShutdownLogging();
  bool written;
  if (custom)
    written = cutum::WriteExclusiveFpDepthJson(report_path, report);
  else
  {
    std::ofstream output(report_path);
    output << report.dump(2) << '\n';
    output.close();
    written = output.good();
  }
  std::cout << report.at("status").get<std::string>() << " " << report_path << '\n';
  return report.at("status") == "PASS" && written ? 0 : 1;
}
