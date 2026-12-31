#pragma once

#include "Creatures/Visual/CreatureMeshGpuCache.h"
#include "Creatures/Visual/Gltf/CreatureGltfBonePalette.h"
#include "Creatures/Visual/Gltf/CreatureGltfLoader.h"
#include "Creatures/Visual/SkinnedCreatureFieldAudit.h"
#include "Render/Engine/CreatureDrawPass.h"
#include "Render/Textures/VisualTextureUpload.h"
#include "Test/Native/ItemPresentationQa.h"

#include <algorithm>
#include <array>
#include <filesystem>
#include <stdexcept>

namespace cutum::skinned_rat_readback_fixture
{
using Json = nlohmann::json;
namespace fs = std::filesystem;

inline void Require(bool condition, const char *message)
{
  if (!condition)
    throw std::runtime_error(message);
}

inline void Run(const fs::path &repository, Json &report)
{
  const auto modelPath = repository / "models/creatures/rat/model.gltf";
  const auto texturePath = modelPath.parent_path() / "textures/body.png";
  const auto asset = CreatureGltfLoader::LoadFromFile(modelPath.string());
  Require(asset && asset->loaded && asset->hasSkin && asset->primitives.size() == 1,
          "load the real single-primitive skinned rat");
  const auto &mesh = asset->primitives.front();
  const auto palette = std::make_shared<const std::vector<glm::mat4>>(
      ComputeGltfSkinMatrices(*asset, &asset->animations.at(asset->animationIndexByName.at("idle")),
                              .06f, true));
  Require(mesh.skinned && mesh.mesh.interleavedPosUv.size() == 480 * 5 &&
              mesh.mesh.indices.size() == 720 && palette->size() == 17,
          "direct case uses the pinned 480/720/17 source shape");
  auto texture = DecodeVisualTextureFile(texturePath, VisualTextureSampling::Nearest);
  Require(texture.Image.Name.Get() && !texture.Retry, "upload the real nearest rat atlas");

  UShaderManager shaders;
  UCreatureDrawPass pass;
  struct Retire
  {
    UCreatureDrawPass &Pass;
    ~Retire()
    {
      Pass.DestroyBuffers();
      CreatureMeshGpuCache::Instance().DestroyAll();
    }
  } retire{pass};
  Require(pass.InitBuffers(shaders), "initialize actual production creature draw programs");
  pass.SetActiveLight({0.f, .8f});
  pass.SetActiveFog(0.f);
  UItemQaTarget target(320, 240);
  glDisable(GL_FRAMEBUFFER_SRGB);
  glClearDepth(1.0);
  struct SentinelBuffers
  {
    std::array<GLuint, 2> Names{};
    ~SentinelBuffers() { glDeleteBuffers(static_cast<GLsizei>(Names.size()), Names.data()); }
  } sentinel;
  glGenBuffers(static_cast<GLsizei>(sentinel.Names.size()), sentinel.Names.data());
  constexpr std::array<GLenum, 2> targets{GL_ARRAY_BUFFER, GL_UNIFORM_BUFFER};
  constexpr std::array<uint32_t, 4> values{0x854210f5u, 0xa47958b9u, 0x43ac1d93u, 0x0e583d2au};
  for (size_t i = 0; i < targets.size(); ++i)
  {
    glBindBuffer(targets[i], sentinel.Names[i]);
    glBufferData(targets[i], sizeof(values), values.data(), GL_STATIC_DRAW);
  }
  Require(sentinel.Names[0] && sentinel.Names[1] && sentinel.Names[0] != sentinel.Names[1] &&
              glGetError() == GL_NO_ERROR, "initialize two distinct binding sentinels");

  struct IssueHook
  {
    std::array<GLuint, 2> Bindings;
    bool RefuseWeights{};
    size_t Before{}, After{};
  };
  const glm::mat4 mvp(1.f);
  report["inputs"] = {{"scope", "DIRECT_DRAW_GPU_READBACK_ONLY"}, {"model", modelPath.generic_string()},
                      {"texture", texturePath.generic_string()}, {"clip", "idle"}, {"clip_time", .06f}};
  for (const bool wrongAttribute : {false, true})
  {
    target.Bind();
    auto audit = SkinnedCreatureFieldAudit{};
    // The direct fixture supplies issue keys. Only the native observer proves
    // world ownership, admission and field sampling provenance.
    audit.QueueKeyQualified = true;
    audit.QueuedMatches = 1;
    audit.Primitive = &mesh;
    audit.Palette = palette.get();
    audit.Issue.Mesh = &mesh.mesh;
    audit.Issue.SubmittedTexture = texture.Image.Name.Get();
    audit.Issue.SubmittedMvp = mvp;
    IssueHook hook{sentinel.Names, wrongAttribute};
    audit.RecordOwner = &hook;
    audit.RecordStage = [](void *context, SkinnedCreatureDrawStage stage) {
      auto &selected = *static_cast<IssueHook *>(context);
      if (stage == SkinnedCreatureDrawStage::Before)
      {
        ++selected.Before;
        // These generic names do not change the already-bound VAO or indexed palette.
        glBindBuffer(GL_ARRAY_BUFFER, selected.Bindings[0]);
        glBindBuffer(GL_UNIFORM_BUFFER, selected.Bindings[1]);
        if (selected.RefuseWeights)
          glDisableVertexAttribArray(3);
      }
      else
      {
        ++selected.After;
        if (selected.RefuseWeights)
          glEnableVertexAttribArray(3);
      }
    };
    {
      USkinnedCreatureFieldAuditScope scope(&audit);
      pass.DrawSkinnedMesh(mvp, texture.Image.Name.Get(), mesh, palette);
    }
    const auto &gpu = audit.Gpu;
    const auto &observedPalette = audit.PaletteGpu;
    const std::array<GLint, 2> expectedBindings{static_cast<GLint>(sentinel.Names[0]),
                                               static_cast<GLint>(sentinel.Names[1])};
    std::array<GLint, 2> bindings{};
    glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &bindings[0]);
    glGetIntegerv(GL_UNIFORM_BUFFER_BINDING, &bindings[1]);
    bool sentinelIntact = bindings == expectedBindings;
    for (size_t i = 0; i < targets.size(); ++i)
    {
      std::array<uint32_t, 4> actual{};
      glGetBufferSubData(targets[i], 0, sizeof(actual), actual.data());
      sentinelIntact &= actual == values;
    }
    const bool sameMatrices = std::equal(palette->begin(), palette->end(),
                                         observedPalette.Matrices.begin());
    report["rows"].push_back({{"phase", wrongAttribute ? "disabled_weights" : "actual_readback"},
      {"before_calls", hook.Before}, {"after_calls", hook.After}, {"actual_issues", audit.Issues},
      {"bound_program", audit.Issue.Program}, {"expected_program", gpu.ExpectedProgram},
      {"vao", gpu.VertexArray}, {"weights_enabled", gpu.Attributes[3].Enabled},
      {"vertex_count", gpu.VertexCount}, {"index_count", gpu.IndexCount},
      {"indexed_ubo", observedPalette.Buffer}, {"indexed_start", observedPalette.IndexedStart},
      {"indexed_size", observedPalette.IndexedBytes}, {"buffer_bytes", observedPalette.BufferBytes},
      {"declared_bytes", observedPalette.DeclaredBytes}, {"palette_cpu_count", observedPalette.CpuCount},
      {"palette_read_count", observedPalette.ReadCount}, {"palette_matches", sameMatrices},
      {"cpu_hashes", gpu.CpuHashes}, {"gpu_hashes", gpu.GpuHashes}, {"readback", gpu.Readback},
      {"buffer_state_restored", gpu.BufferStateRestored}, {"before_bindings", gpu.BeforeBindings},
      {"after_bindings", gpu.AfterBindings}, {"actual_post_bindings", bindings},
      {"sentinel_intact", sentinelIntact}});
    Require(hook.Before == 1 && hook.After == 1 && audit.Issues == 1 && gpu.Supported &&
                audit.Issue.Program == gpu.ExpectedProgram && gpu.ExpectedProgram && gpu.VertexArray &&
                gpu.VertexCount == 480 && gpu.IndexCount == 720 && observedPalette.CpuCount == 17 &&
                gpu.PriorErrors.Clear() && gpu.SnapshotErrors.Clear() && sentinelIntact &&
                gpu.BeforeBindings == expectedBindings && observedPalette.Buffer != sentinel.Names[1] &&
                glGetError() == GL_NO_ERROR,
            "both modes issue the real production VAO and preserve distinct generic state");
    if (!wrongAttribute)
    {
      Require(gpu.Attributes[3].Enabled && gpu.Readback && gpu.BufferStateRestored &&
                  gpu.AfterBindings == expectedBindings && gpu.TransferErrors.Clear() && gpu.RestoreErrors.Clear() &&
                  gpu.VertexBufferBytes == 19200 && gpu.IndexBufferBytes == 2880 &&
                  gpu.CpuHashes == gpu.GpuHashes && gpu.GpuHashes[0] != 0 &&
                  observedPalette.BindingPoint == 0 && observedPalette.IndexedStart == 0 &&
                  observedPalette.DeclaredBytes == 6144 && observedPalette.BufferBytes == 6144 &&
                  observedPalette.ReadCount == 17 && sameMatrices,
              "real GPU mesh and palette receipt matches its CPU upload source and restores state");
    }
    else
    {
      GLint restoredWeights = GL_FALSE;
      glBindVertexArray(gpu.VertexArray);
      glGetVertexAttribiv(3, GL_VERTEX_ATTRIB_ARRAY_ENABLED, &restoredWeights);
      glBindVertexArray(0);
      Require(!gpu.Attributes[3].Enabled && !gpu.Readback && !gpu.BufferStateRestored &&
                  observedPalette.ReadCount == 0 && gpu.GpuHashes == std::array<uint64_t, 4>{} &&
                  restoredWeights == GL_TRUE && glGetError() == GL_NO_ERROR,
              "actual unsupported weight attribute refuses transfer and the fixture restores the VAO");
    }
  }
}
} // namespace cutum::skinned_rat_readback_fixture
