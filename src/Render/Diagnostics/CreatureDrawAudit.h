#ifndef CREATURE_DRAW_AUDIT_H
#define CREATURE_DRAW_AUDIT_H

#include "Creatures/Visual/CreatureDrawQueue.h"
#include "Creatures/Visual/RigidCreatureFieldAudit.h"
#include "Creatures/Visual/SkinnedCreatureFieldAudit.h"
#include "Gpu/GlIncludes.h"
#include "Items/LegacyHeldCarrierDrawAudit.h"
#include "Items/LegacyLooseItemDrawAudit.h"
#include "Items/LegacyPhysicalCargoDrawAudit.h"
#include "Items/NaturalWornBodyFieldAudit.h"
#include <glm/glm.hpp>
#include <vector>

namespace cutum
{

struct BoneSkeletonCubeMeshCpu;
struct GltfPrimitiveCpu;

namespace render_diagnostics
{

void CheckCarrierBodyKeys(LegacyHeldCarrierOcclusionAudit &occlusion,
                          const std::vector<CreatureDrawRequest> &requests);

void RecordCarrierBodyIssue(LegacyHeldCarrierOcclusionAudit &occlusion,
                            const glm::mat4 &mvp, GLuint texture,
                            const BoneSkeletonCubeMeshCpu *mesh,
                            CreaturePartMesh part);

void RecordCreatureDrawUniforms(LegacyLoosePrimitiveDrawAudit &draw,
                                int *samplerUnit = nullptr);

void RecordLegacyDrawMaterial(LegacyLoosePrimitiveDrawAudit &draw,
                              const BoneSkeletonCubeMeshCpu &mesh);

template <typename Audit>
void RecordLegacyPrimitive(Audit &audit, const glm::mat4 &mvp, GLuint texture,
                           const BoneSkeletonCubeMeshCpu &mesh)
{
  for (auto &draw : audit.Primitives)
  {
    // The keys identify an admitted request before the queue reorders it.
    if (draw.Mesh != &mesh || draw.SubmittedTexture != texture ||
        draw.SubmittedMvp != mvp)
      continue;
    RecordLegacyDrawMaterial(draw, mesh);
#ifdef GL_FRAMEBUFFER_SRGB
    audit.FramebufferSrgb = glIsEnabled(GL_FRAMEBUFFER_SRGB) == GL_TRUE;
#endif
  }
}

NaturalActorTextureAudit ObserveActorTexture(GLuint expected,
                                             GLuint creatureProgram = 0);

bool MatchesSkinnedRequest(const SkinnedCreatureFieldAudit &audit,
                           const CreatureDrawRequest &request);

bool MatchesRigidPart(const RigidCreatureFieldAudit::PartWitness &part,
                      const glm::mat4 &mvp, GLuint texture,
                      CreaturePartMesh mesh);

void RecordRigidPartIssue(RigidCreatureFieldAudit::PartWitness &part,
                          GLuint expectedProgram, float hitFlash);

void RecordSkinnedIssue(SkinnedCreatureFieldAudit &audit,
                        const GltfPrimitiveCpu &primitive,
                        GLuint expectedProgram, size_t indexCount);

bool MatchesLegacyWornRequest(const LegacyLoosePrimitiveDrawAudit &issue,
                              const CreatureDrawRequest &request);

void CheckLegacyWornQueueKeys(
    NaturalWornBodyFieldAudit::LegacyWornWitness &legacy,
    const std::vector<CreatureDrawRequest> &requests);

void RecordLegacyWornIssue(
    NaturalWornBodyFieldAudit::LegacyWornWitness &legacy, const glm::mat4 &mvp,
    GLuint texture, const BoneSkeletonCubeMeshCpu &mesh);

} // namespace render_diagnostics
} // namespace cutum

#endif
