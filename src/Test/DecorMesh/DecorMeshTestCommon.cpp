#define CUTUM_ORDINARY_NEW_OBSERVATION_IMPL
#include "Test/DecorMesh/DecorMeshTestCommon.h"

namespace decor_mesh_test
{

// The GPU fixtures take a plain function pointer.
void Expect(bool condition, const char *message)
{
  cutum::test::FatalExpectations{kTestName}(condition, message);
}

#if defined(SECTION_LIGHT_BINDING_DRIVER)
void ProbeWorkingProgram(cutum::UShaderProgram &program,
                                const std::string &uniform,
                                const char *check)
{
  GLuint vao = 0, texture = 0, fbo = 0;
  glGenVertexArrays(1, &vao);
  glBindVertexArray(vao);
  glGenTextures(1, &texture);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, texture);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE,
               nullptr);
  glGenFramebuffers(1, &fbo);
  glBindFramebuffer(GL_FRAMEBUFFER, fbo);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D,
                         texture, 0);
  Expect(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE,
         "shader replacement probe framebuffer is complete");
  glViewport(0, 0, 1, 1);
  glDisable(GL_DEPTH_TEST);
  glDisable(GL_BLEND);
  glDisable(GL_SCISSOR_TEST);
  glDisable(GL_CULL_FACE);
  program.Use();
  program.SetFloat(uniform, .75f);
  glDrawArrays(GL_TRIANGLES, 0, 3);
  std::array<uint8_t, 4> pixel{};
  glReadPixels(0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel.data());
  Expect(pixel[0] >= 190 && pixel[0] <= 193 && pixel[1] == 0 && pixel[2] == 0 &&
             pixel[3] == 255, check);
  program.Unuse();
  glBindVertexArray(0);
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  glDeleteFramebuffers(1, &fbo);
  glDeleteTextures(1, &texture);
  glDeleteVertexArrays(1, &vao);
  Expect(glGetError() == GL_NO_ERROR,
         "shader replacement probe has no GL errors");
}
#endif

#if defined(SECTION_LIGHT_BINDING_DRIVER)
void ProbeCertifiedBinding(
    cutum::SectionRenderLightBindings &store,
    const std::shared_ptr<cutum::SectionRenderLightBinding> &binding)
{
  CertifiedBindingReadback readback;
  const auto words = store.PrepareDraw(binding);
  Expect(words.has_value(), "physical source prepares a resident or ordered draw");
  readback.Submit(store, *words, binding->GeometryInputs().coord * cutum::CHUNK_SIZE);
  const auto pixels = readback.Read();
  const auto &expected = binding->LightSnapshot().Volume()->cells;
  for (size_t n = 0; n < pixels.size(); ++n)
    Expect(
        pixels[n] == expected[n],
        "published GPU binding reads every certified physical sky/block cell");
}
#endif

std::shared_ptr<cutum::UBlockDefinitionStorage> MakeDefinitions()
{
  auto definitions = std::make_shared<cutum::UBlockDefinitionStorage>();

  cutum::BlockDefinition stone;
  stone.Name = "stone";
  stone.Physics = cutum::BlockPhysicsProfile::Solid();

  cutum::BlockDefinition fire;
  fire.Name = "fire";
  fire.Physics = cutum::BlockPhysicsProfile::FromPreset("fire");
  fire.Render.Transparent = true;
  fire.Lighting.Emission = 14;

  cutum::BlockDefinition tall_grass;
  tall_grass.Name = "tall_grass";
  tall_grass.Physics = cutum::BlockPhysicsProfile::Solid();
  tall_grass.Physics.Movement.Occupancy = 0.0f;
  tall_grass.Render.Style = cutum::BlockRenderStyle::Cross;
  tall_grass.Render.Transparent = true;

  cutum::BlockDefinition cutout_leaves;
  cutout_leaves.Name = "cutout_leaves";
  cutout_leaves.Physics = cutum::BlockPhysicsProfile::Solid();
  cutout_leaves.Physics.Movement.Occupancy = 0.0f;
  cutout_leaves.Render.Style = cutum::BlockRenderStyle::Cutout;

  cutum::BlockDefinition solid_glass;
  solid_glass.Name = "solid_glass";
  solid_glass.Physics = cutum::BlockPhysicsProfile::Solid();
  solid_glass.Render.Transparent = true;

  std::unordered_map<cutum::BlockId, cutum::BlockDefinition> by_id;
  by_id[kStone] = stone;
  by_id[kFire] = fire;
  by_id[kTallGrass] = tall_grass;
  by_id[kCutoutLeaves] = cutout_leaves;
  by_id[kSolidGlass] = solid_glass;

  std::unordered_map<std::string, cutum::BlockId> name_to_id;
  name_to_id["stone"] = kStone;
  name_to_id["fire"] = kFire;
  name_to_id["tall_grass"] = kTallGrass;
  name_to_id["cutout_leaves"] = kCutoutLeaves;
  name_to_id["solid_glass"] = kSolidGlass;

  auto solid_cutout = stone;
  solid_cutout.Name = "solid_cutout";
  solid_cutout.Render.Style = cutum::BlockRenderStyle::Cutout;
  by_id[kSolidCutout] = solid_cutout;
  auto transparent_cutout = solid_cutout;
  transparent_cutout.Name = "transparent_cutout";
  transparent_cutout.Render.Transparent = true;
  by_id[kTransparentCutout] = transparent_cutout;
  auto solid_cross = stone;
  solid_cross.Name = "solid_cross";
  solid_cross.Render.Style = cutum::BlockRenderStyle::Cross;
  by_id[kSolidCross] = solid_cross;
  auto water = stone;
  water.Name = "water";
  water.Physics = cutum::BlockPhysicsProfile::FromPreset("water");
  water.Render.Style = cutum::BlockRenderStyle::Fluid;
  water.Render.Transparent = true;
  by_id[kWater] = water;
  auto cube_liquid = water;
  cube_liquid.Name = "cube_liquid";
  cube_liquid.Render.Style = cutum::BlockRenderStyle::UCube;
  cube_liquid.Physics.Movement.Occupancy = 1.0f;
  by_id[kCubeLiquid] = cube_liquid;
  for (auto id :
       {kSolidCutout, kTransparentCutout, kSolidCross, kWater, kCubeLiquid})
    name_to_id[by_id[id].Name] = id;
  definitions->ReplaceAll(std::move(by_id), std::move(name_to_id));
  return definitions;
}

size_t
CountCrossInstances(const std::vector<cutum::CrossInstanceBatch> &batches)
{
  size_t count = 0;
  for (const cutum::CrossInstanceBatch &batch : batches)
  {
    count += batch.instances.size();
  }
  return count;
}

size_t
CountGreedyVerticesForBlock(const cutum::UChunkMeshCache &cache,
                            const std::vector<cutum::GreedyBatchRef> &refs,
                            cutum::BlockId block_id)
{
  size_t count = 0;
  for (const cutum::GreedyBatchRef &ref : refs)
  {
    const cutum::GreedyMeshBatch *batch = cache.TryGetGreedyBatch(ref);
    if (!batch)
    {
      continue;
    }
    if (batch->blockId == block_id)
    {
      count += batch->vertices.size();
    }
  }
  return count;
}

const cutum::GreedyMeshBatch *
FindGreedyBatchForBlock(const cutum::UChunkMeshCache &cache,
                        const std::vector<cutum::GreedyBatchRef> &refs,
                        cutum::BlockId block_id)
{
  for (const cutum::GreedyBatchRef &ref : refs)
  {
    const cutum::GreedyMeshBatch *batch = cache.TryGetGreedyBatch(ref);
    if (batch && batch->blockId == block_id)
    {
      return batch;
    }
  }
  return nullptr;
}

void RebuildAndCull(cutum::UChunkMeshCache &cache,
                           cutum::UBlockWorld &world,
                           cutum::UBlockRegistry &registry,
                           const glm::vec3 &camera_pos)
{
  cache.MarkAllDirtyFromWorld(world, true);
  const auto resident_count = cache.GetDirtyCount();
  Expect(resident_count > 0, "fixture must enqueue resident chunks");
  const glm::ivec3 absent_chunk(100, 100, 100);
  Expect(!world.GetChunkManager().HasChunk(absent_chunk),
         "ghost fixture must be absent");
  cache.MarkDirty(absent_chunk);
  const auto stats =
      cache.RebuildDirtyChunksWithStats(world, registry, 10000, 10000);
  Expect(cache.GetLastMeshDirtyPruneN() == 1, "prune only the absent chunk");
  Expect(static_cast<size_t>(stats.SyncRebuilt) == resident_count,
         "resident dirty chunks must survive pruning and rebuild");
  Expect(cache.GetGreedyCacheSize() > 0,
         "sync rebuild must publish resident chunks");
  cache.RebuildAll(world, registry);
  const glm::mat4 view =
      glm::lookAt(camera_pos, camera_pos + glm::vec3(0.0f, 0.0f, -1.0f),
                  glm::vec3(0.0f, 1.0f, 0.0f));
  const glm::mat4 proj =
      glm::perspective(glm::radians(70.0f), 16.0f / 9.0f, 0.1f, 512.0f);
  const glm::mat4 vp = proj * view;
  cache.UpdateVisibleInstances(cutum::Frustum::FromViewProjection(vp), vp,
                               camera_pos);
}

cutum::RenderSettings MakeFrustumMeshSettings()
{
  cutum::RenderSettings settings;
  settings.GreedyMeshing = true;
  settings.FaceQuads = true;
  settings.AsyncMeshing = false;
  settings.FrustumCulling = true;
  return settings;
}

void RefuseMeshNoticeAllocation(size_t &refusals)
{
  const observation::Scope scope(0);
  try
  {
    ::operator delete(::operator new(67));
  }
  catch (const std::bad_alloc &)
  {
    refusals += observation::Snapshot().refusals;
    throw;
  }
}

} // namespace decor_mesh_test
