#ifndef FP_VIEWMODEL_MATERIAL_AUDIT_H
#define FP_VIEWMODEL_MATERIAL_AUDIT_H

#include "Gpu/GlIncludes.h"
#include <cstddef>
#include <string>

namespace cutum
{

class UCreatureTextureStorage;
struct BoneSkeletonCubeMeshCpu;
struct FpArmMaterialAudit;
struct FpArmMaterialIssue;
struct FpHeldBlockAudit;
struct FpToolArmIssue;
struct ResolvedCreatureAppearance;

namespace render_diagnostics
{

void ObserveFpArmSkin(FpArmMaterialAudit &audit,
                      const UCreatureTextureStorage &textures,
                      const std::string &species,
                      const ResolvedCreatureAppearance *appearance);

void ObserveFpMaterialBinder(FpArmMaterialIssue &row, GLuint program,
                             GLuint texture);

void ObserveFpArmMaterialIssue(FpArmMaterialAudit &audit, size_t issueIndex,
                               const BoneSkeletonCubeMeshCpu &cube,
                               const FpToolArmIssue &arm);

void ObserveFpHeldCubeIssue(FpHeldBlockAudit &audit, const float *cubeVertices,
                            size_t vertexFloatCount,
                            const unsigned int *cubeIndices, size_t indexCount);

} // namespace render_diagnostics
} // namespace cutum

#endif
