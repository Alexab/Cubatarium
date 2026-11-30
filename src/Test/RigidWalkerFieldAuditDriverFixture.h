#pragma once

#include "App/Platform/DesktopPlatformPaths.h"
#include "Creatures/Core/Creature.h"
#include "Creatures/Definition/CreatureDefinitionStorage.h"
#include "Creatures/Definition/SkinDefinitionStorage.h"
#include "Creatures/Visual/CreatureAppearance.h"
#include "Creatures/Visual/CreatureTextureStorage.h"
#include "Creatures/Visual/CreatureVisual.h"
#include "Creatures/Visual/CreatureVisualFactory.h"
#include "Creatures/Visual/RigidCreatureFieldAudit.h"
#include "Pose/TerrestrialQuadrupedPosePresenter.h"
#include "Render/Engine/CreatureDrawPass.h"
#include "Test/Native/ItemPresentationQa.h"
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>

namespace cutum::rigid_walker_field_audit_fixture
{
using Json = nlohmann::json;
namespace fs = std::filesystem;

inline void Require(bool ok, const char *message)
{
  if (!ok)
    throw std::runtime_error(message);
}

inline Json Matrix(const glm::mat4 &mvp)
{
  std::array<float, 16> values{};
  std::copy_n(glm::value_ptr(mvp), values.size(), values.begin());
  return values;
}

class RigidPartDrawSink final : public ICreatureDrawSink
{
public:
  explicit RigidPartDrawSink(UCreatureDrawPass &pass) : Pass(pass) {}
  void SetCreatureLight(const glm::vec2 &pair) override { Pass.SetActiveLight(pair); }
  void SetCreatureFog(float fog) override { Pass.SetActiveFog(fog); }
  void DrawTexturedPart(const glm::mat4 &mvp, GLuint texture, CreaturePartMesh mesh) override
  {
    Pass.DrawTexturedPart(mvp, texture, mesh);
  }
  void DrawBoneSkeletonMesh(const glm::mat4 &, GLuint, const BoneSkeletonCubeMeshCpu &) override {}
  void DrawSkinnedMesh(const glm::mat4 &, GLuint, const GltfPrimitiveCpu &,
                       const std::shared_ptr<const std::vector<glm::mat4>> &) override {}
  void DrawBoxWireframe(const glm::mat4 &, const glm::vec4 &) override {}
  void DrawBillboard(const glm::mat4 &, GLuint, const glm::vec4 &) override {}

private:
  UCreatureDrawPass &Pass;
};

inline void Run(const fs::path &repository, const fs::path &reportPath, Json &report)
{
  constexpr char species[] = "rigid_demo_walker";
  constexpr std::array<const char *, 6> stems{{"body", "ear", "face", "leg", "muzzle", "tail"}};
  const auto source = repository / "models/creatures" / species;
  const auto owned = reportPath.parent_path() / (reportPath.stem().string() + "-fixture");
  const auto creatureRoot = owned / "creatures";
  const auto staged = creatureRoot / species;
  Require(fs::create_directory(owned), "rigid driver owns a fresh fixture directory");
  fs::create_directories(staged / "textures");
  for (const char *asset : {"creature.json", "rigid_model.json"})
    Require(fs::copy_file(source / asset, staged / asset), "stage shipped rigid definition and mesh unchanged");
  for (const auto *stem : stems)
  {
    const auto relative = fs::path("textures") / (std::string(stem) + ".png");
    Require(fs::copy_file(source / relative, staged / relative), "stage a shipped rigid part texture unchanged");
  }
  IUPlatformPaths::SetGlobal(std::make_shared<UDesktopPlatformPaths>());
  UCreatureDefinitionStorage definitions;
  Require(definitions.LoadFile((staged / "creature.json").string()), "load shipped rigid creature definition");
  const auto *definition = definitions.Get(species);
  Require(definition && definition->visual.backend == "rigid_voxels", "use ordinary rigid backend from shipped definition");
  const auto poseArchetype = ResolveCreaturePoseArchetype(definition->visual.rig.templateId,
                                                         definition->locomotionArchetype);
  Require(poseArchetype == LocomotionArchetype::TerrestrialQuadruped, "use ordinary quadruped presenter");
  USkinDefinitionStorage skins;
  const auto appearance = ResolveCreatureAppearance(definitions, skins, species, "");
  Require(appearance.Parts.size() == 10 && appearance.textureLayout == "rigid_crop", "resolve all ten real rigid_crop parts");
  UCreatureTextureStorage textures;
  Require(textures.LoadFromCreatureAndSkinRoots(creatureRoot.string(), ""), "load six actual part textures through catalog");
  std::array<GLuint, stems.size()> names{};
  for (size_t i = 0; i < stems.size(); ++i)
    names[i] = textures.GetTexture(std::string(species) + "/" + stems[i]);
  const auto sortedNames = [&] { auto sorted = names; std::sort(sorted.begin(), sorted.end()); return sorted; }();
  Require(sortedNames.front() && std::adjacent_find(sortedNames.begin(), sortedNames.end()) == sortedNames.end(),
          "all six authored materials have distinct actual texture IDs");

  UCreature actor(2, species, glm::vec3(0.f), glm::vec3(0.f, definition->eyeHeight, 0.f));
  actor.GetBoundsMutable().profile = definition->bounds;
  actor.GetBoundsMutable().currentSizeBlocks = definition->bounds.restSizeBlocks;
  auto visual = CreateCreatureVisual(*definition);
  Require(visual != nullptr, "create the ordinary shipped creature visual");
  visual->SetAppearance(appearance);
  CreatureLocomotionFacts facts;
  facts.archetype = definition->locomotionArchetype;
  facts.state = LocomotionState::Walk;
  facts.animPhase = .37f;
  facts.horizontalSpeed = definition->locomotion.walkSpeed;
  constexpr float dt = .016f;
  const auto pose = UTerrestrialQuadrupedPosePresenter{}.Compute(facts, *definition, dt);
  const auto pv = glm::perspective(glm::radians(40.f), 4.f / 3.f, .1f, 20.f) *
                  glm::lookAt(glm::vec3(1.75f, 1.31f, 2.75f), glm::vec3(0.f, .48f, 0.f), glm::vec3(0.f, 1.f, 0.f));

  UShaderManager shaders;
  UCreatureDrawPass pass;
  struct Retire
  {
    UCreatureDrawPass &Pass;
    GLuint Buffer{}, Query{};
    ~Retire()
    {
      glDeleteQueries(1, &Query);
      glDeleteBuffers(1, &Buffer);
      Pass.DestroyBuffers();
    }
  } retire{pass};
  Require(pass.InitBuffers(shaders), "initialize the real world textured part draw path");
  const auto program = shaders.GetShader("creature");
  Require(program && program->IsValid(), "use actual world creature material program");
  program->Use();
  program->SetFloat("uCreatureLitEnabled", 1.f);
  program->SetFloat("uFogEnabled", 0.f);
  program->Unuse();
  UItemQaTarget target(320, 240);
  glDisable(GL_FRAMEBUFFER_SRGB);
  glClearDepth(1.0);
  glFrontFace(GL_CCW);
  glCullFace(GL_BACK);
  glActiveTexture(GL_TEXTURE0);
  // Finish the ordinary lazy rigid-head VAO creation before measuring the
  // observer's own buffer binding restore across the selected draw range.
  target.Bind();
  pass.DrawTexturedPart(glm::mat4(1.f), names[2], CreaturePartMesh::RigidHead);
  glGenBuffers(1, &retire.Buffer);
  glGenQueries(1, &retire.Query);
  constexpr std::array<uint32_t, 4> sentinel{{0x854210f5u, 0xa47958b9u, 0x43ac1d93u, 0x0e583d2au}};
  glBindBuffer(GL_ARRAY_BUFFER, retire.Buffer);
  glBufferData(GL_ARRAY_BUFFER, sizeof(sentinel), sentinel.data(), GL_STATIC_DRAW);
  Require(retire.Buffer && retire.Query && glGetError() == GL_NO_ERROR, "prepare framebuffer and binding sentinel");
  RigidPartDrawSink sink(pass);
  RenderSettings render;
  render.CreatureTexturedParts = true;
  render.CreatureWireframeOverlay = false;
  const glm::vec2 controlledLight(0.f, .8f);
  report["inputs"] = {{"scope", "DIRECT_REAL_RIGID_VISUAL_QUEUE_AND_GL_CONTROLLED_LIGHT_STAMP"},
                      {"definition", (source / "creature.json").generic_string()},
                      {"model", (source / "rigid_model.json").generic_string()},
                      {"texture_names", names},
                      {"state", ToString(facts.state)}, {"phase", facts.animPhase}, {"delta", dt}};

  for (const std::string_view phase : {"qualified", "ambiguous_key", "interleaved_draw"})
  {
    CreatureDrawQueue queue;
    CreatureDrawContext ctx{&queue, &textures, &render};
    RigidCreatureFieldAudit audit;
    audit.Actor = actor.GetId();
    audit.Pose.PoseArchetype = poseArchetype;
    audit.Pose.PresenterRan = true;
    struct Stages
    {
      RigidCreatureFieldAudit &Audit;
      size_t Before{}, After{}, IssuesAtBefore{}, IssuesAtAfter{};
    } stages{audit};
    audit.RecordOwner = &stages;
    audit.RecordStage = [](void *owner, RigidCreatureDrawStage stage) {
      auto &observed = *static_cast<Stages *>(owner);
      if (stage == RigidCreatureDrawStage::Before)
      {
        ++observed.Before;
        observed.IssuesAtBefore = observed.Audit.Issues;
      }
      else
      {
        ++observed.After;
        observed.IssuesAtAfter = observed.Audit.Issues;
      }
    };
    URigidCreatureFieldAuditScope scope(&audit);
    visual->UpdatePose(actor, facts, pose, *definition, dt);
    visual->SubmitDraw(ctx, pv);
    audit.ActorRangeEnd = queue.Size();
    Require(audit.ActorRangeEnd == 10, "ordinary rigid visual admits all ten textured parts");
    queue.StampLight(0, controlledLight);
    if (phase == "ambiguous_key")
      queue.Push(queue.InspectRequests().front());
    if (phase == "interleaved_draw")
    {
      const auto &requests = queue.InspectRequests();
      const auto selected = std::find_if(requests.begin(), requests.end(), [&](const auto &request) {
        return request.Texture == sortedNames[2];
      });
      Require(selected != requests.end(), "an actual in-range texture supplies the interleaving control");
      auto unrelated = *selected;
      unrelated.Mvp *= glm::translate(glm::mat4(1.f), glm::vec3(1.f, 0.f, 0.f));
      queue.Push(std::move(unrelated));
    }
    VerifyRigidCreatureQueue(audit, queue);
    target.Bind();
    glBindBuffer(GL_ARRAY_BUFFER, retire.Buffer);
    const auto drawsBefore = pass.GetStats().CreatureDrawCalls;
    glBeginQuery(GL_SAMPLES_PASSED, retire.Query);
    queue.Flush(sink);
    glEndQuery(GL_SAMPLES_PASSED);
    GLuint samples = 0;
    glGetQueryObjectuiv(retire.Query, GL_QUERY_RESULT, &samples);
    const auto draws = pass.GetStats().CreatureDrawCalls - drawsBefore;
    GLint binding = 0;
    glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &binding);
    std::array<uint32_t, sentinel.size()> actual{};
    if (static_cast<GLuint>(binding) == retire.Buffer)
      glGetBufferSubData(GL_ARRAY_BUFFER, 0, sizeof(actual), actual.data());
    const bool sentinelIntact = static_cast<GLuint>(binding) == retire.Buffer && actual == sentinel;
    Json row{{"phase", std::string(phase)}, {"pose_updates", audit.PoseUpdates}, {"admissions", audit.Admissions},
             {"qualified", audit.QueueKeysQualified}, {"stamps", audit.Stamps}, {"issues", audit.Issues},
             {"provider_requests", audit.Light.Requests},
             {"refusal", audit.Refusal ? Json(audit.Refusal) : Json(nullptr)}, {"actual_draws", draws},
             {"samples_passed", samples}, {"sentinel", retire.Buffer}, {"sentinel_intact", sentinelIntact},
             {"before_calls", stages.Before}, {"after_calls", stages.After},
             {"issues_at_before", stages.IssuesAtBefore}, {"issues_at_after", stages.IssuesAtAfter},
             {"parts", Json::array()}};
    bool partsQualified = true;
    size_t headParts = 0;
    if (phase == "qualified")
    {
      for (const auto &part : audit.Parts)
      {
        const auto &gpu = part.Gpu;
        const auto &issue = part.Issue;
        const auto &material = part.Texture;
        headParts += part.MeshKind == CreaturePartMesh::RigidHead;
        partsQualified &= gpu.Supported && gpu.Readback && gpu.BufferStateRestored && gpu.CpuHashes == gpu.GpuHashes &&
            gpu.CpuHashes[0] && gpu.CpuHashes[1] && gpu.VertexBufferBytes == 480 && gpu.IndexBufferBytes == 144 &&
            gpu.BeforeArrayBuffer == binding && gpu.AfterArrayBuffer == binding &&
            gpu.DrawFramebuffer == static_cast<int>(target.Fbo) && gpu.Viewport == std::array<int, 4>{0, 0, 320, 240} &&
            gpu.Mode == GL_TRIANGLES && gpu.IndexType == GL_UNSIGNED_INT && gpu.Cull && gpu.CullFaceMode == GL_BACK &&
            gpu.FrontFace == GL_CCW && gpu.DepthTest && gpu.DepthWrite && gpu.DepthFunc == GL_LESS && !gpu.Blend &&
            std::all_of(gpu.ColorWrite.begin(), gpu.ColorWrite.end(), [](bool enabled) { return enabled; }) &&
            issue.Issues == 1 && issue.IndexCount == 36 && issue.Program == program->GetProgramID() &&
            issue.UniformsPresent && issue.Texture == issue.SubmittedTexture && issue.Mvp == issue.SubmittedMvp &&
            issue.Light == controlledLight && part.StampedLight == controlledLight && issue.LitEnabled == 1.f &&
            issue.FogEnabled == 0.f && issue.FogFactor == 0.f && material.Observed &&
            material.Width == 32 && material.Height == 32 && material.ActiveUnit == 0 && gpu.SamplerUnit == 0 &&
            material.MinFilter == GL_NEAREST && material.MagFilter == GL_NEAREST;
        row["parts"].push_back({{"id", part.Id}, {"texture_key", part.TextureKey}, {"texture", issue.Texture},
            {"source_index", part.SourceIndex}, {"queue_index", part.QueueIndex}, {"flush_index", part.FlushIndex},
            {"issue_order", part.IssueOrder}, {"index_count", issue.IndexCount}, {"index_type", gpu.IndexType},
            {"mesh_kind", static_cast<int>(part.MeshKind)}, {"vao", gpu.VertexArray}, {"ebo", gpu.ElementBuffer},
            {"cpu_hashes", gpu.CpuHashes}, {"gpu_hashes", gpu.GpuHashes}, {"bytes", {gpu.VertexBufferBytes, gpu.IndexBufferBytes}},
            {"readback", gpu.Readback}, {"buffer_state_restored", gpu.BufferStateRestored},
            {"before_array_buffer", gpu.BeforeArrayBuffer}, {"after_array_buffer", gpu.AfterArrayBuffer},
            {"submitted_mvp", Matrix(issue.SubmittedMvp)}, {"bound_mvp", Matrix(issue.Mvp)},
            {"program", issue.Program}, {"light", {issue.Light.x, issue.Light.y}}, {"lit_enabled", issue.LitEnabled},
            {"texture_extent", {material.Width, material.Height}}, {"texture_filters", {material.MinFilter, material.MagFilter}}});
      }
    }
    report["rows"].push_back(std::move(row));
    Require(samples > 0 && sentinelIntact && audit.Light.Requests == 0 && glGetError() == GL_NO_ERROR,
            "real draw submits fragments and preserves the buffer sentinel under the controlled stamp");
    if (phase == "qualified")
      Require(audit.QueueKeysQualified && !audit.Refusal && audit.PoseUpdates == 1 && audit.Stamps == 10 && audit.Issues == 10 &&
                  draws == 10 && headParts == 2 && partsQualified && stages.Before == 1 && stages.After == 1 &&
                  stages.IssuesAtBefore == 0 && stages.IssuesAtAfter == 10,
              "real rigid visual, queue qualification, packed source geometry and GPU issues agree across all ten parts");
    else
      Require(!audit.QueueKeysQualified && audit.Refusal && audit.Issues == 0 && stages.Before == 0 && stages.After == 0 && draws == 11 &&
                  std::string_view(audit.Refusal).find(phase == "ambiguous_key" ? "ambiguous" : "interleaves") != std::string_view::npos,
              "ambiguous or interleaved queue refuses the audit while all ordinary draws still issue");
  }
}
} // namespace cutum::rigid_walker_field_audit_fixture
