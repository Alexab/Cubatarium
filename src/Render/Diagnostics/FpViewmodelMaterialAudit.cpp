#include "Render/Diagnostics/FpViewmodelMaterialAudit.h"

#include "Core/Platform/IUPlatformPaths.h"
#include "Creatures/Visual/BoneSkeleton/BoneSkeletonCubeMeshBuilder.h"
#include "Creatures/Visual/CreatureAppearance.h"
#include "Creatures/Visual/CreatureTextureResolver.h"
#include "Creatures/Visual/CreatureTextureStorage.h"
#include "Render/Items/FpViewmodelRenderer.h"
#include <algorithm>
#include <filesystem>

namespace cutum::render_diagnostics
{

void ObserveFpArmSkin(FpArmMaterialAudit &audit,
                      const UCreatureTextureStorage &textures,
                      const std::string &species,
                      const ResolvedCreatureAppearance *appearance)
{
  if (!audit.SkinTexture)
    return;
  if (appearance)
  {
    const auto mapped = appearance->skinTextureOverrides.find("diffuse");
    if (mapped != appearance->skinTextureOverrides.end())
    {
      const GLuint resolved =
          appearance->hasModularHumanAppearance
              ? ResolveCreatureSpeciesTexture(textures, species, "diffuse",
                                              "body", appearance)
              : textures.GetTexture(mapped->second);
      if (resolved == audit.SkinTexture)
        audit.SkinKey = mapped->second;
    }
  }
  if (audit.SkinKey.empty())
  {
    for (const auto &key : {species + "/diffuse", species + "/body"})
    {
      if (textures.GetTexture(key) == audit.SkinTexture)
      {
        audit.SkinKey = key;
        break;
      }
    }
  }
  // Catalog names can be supplied by overlays. This path is the shipped
  // source candidate for the observed key, not a claim about uploaded bytes.
  const auto *paths = IUPlatformPaths::TryGet();
  if (paths && !audit.SkinKey.empty())
  {
    const bool is_skin = audit.SkinKey.compare(0, 5, "skin/") == 0;
    const std::filesystem::path key(is_skin ? audit.SkinKey.substr(5)
                                            : audit.SkinKey);
    audit.SkinSourceCandidatePath =
        (paths->AssetRoot() /
         (is_skin ? "models/skins" : "models/creatures") / key.parent_path() /
         "textures" / (key.filename().string() + ".png"))
            .string();
  }
}

void ObserveFpMaterialBinder(FpArmMaterialIssue &row, GLuint program,
                             GLuint texture)
{
#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
  row.PrimitiveMode = GL_TRIANGLES;
  row.IndexType = GL_UNSIGNED_INT;
  row.Program = program;
  row.Texture = texture;
  const auto getName = [](GLenum parameter)
  {
    GLint value = 0;
    glGetIntegerv(parameter, &value);
    return static_cast<GLuint>(value);
  };
  row.Vao = getName(GL_VERTEX_ARRAY_BINDING);
  row.ElementBuffer = getName(GL_ELEMENT_ARRAY_BUFFER_BINDING);
  const auto getAttribute = [](GLuint attribute, GLuint &buffer, int &type,
                               int &size, int &stride, uintptr_t &offset,
                               bool &enabled, bool &normalized, bool &integer)
  {
    GLint name = 0, flag = 0;
    glGetVertexAttribiv(attribute, GL_VERTEX_ATTRIB_ARRAY_BUFFER_BINDING, &name);
    buffer = static_cast<GLuint>(name);
    glGetVertexAttribiv(attribute, GL_VERTEX_ATTRIB_ARRAY_TYPE, &type);
    glGetVertexAttribiv(attribute, GL_VERTEX_ATTRIB_ARRAY_SIZE, &size);
    glGetVertexAttribiv(attribute, GL_VERTEX_ATTRIB_ARRAY_STRIDE, &stride);
    glGetVertexAttribiv(attribute, GL_VERTEX_ATTRIB_ARRAY_ENABLED, &flag);
    enabled = flag == GL_TRUE;
    glGetVertexAttribiv(attribute, GL_VERTEX_ATTRIB_ARRAY_NORMALIZED, &flag);
    normalized = flag == GL_TRUE;
    glGetVertexAttribiv(attribute, GL_VERTEX_ATTRIB_ARRAY_INTEGER, &flag);
    integer = flag == GL_TRUE;
    void *pointer = nullptr;
    glGetVertexAttribPointerv(attribute, GL_VERTEX_ATTRIB_ARRAY_POINTER,
                              &pointer);
    offset = reinterpret_cast<uintptr_t>(pointer);
  };
  getAttribute(0, row.PositionBuffer, row.PositionType, row.PositionSize,
               row.PositionStride, row.PositionOffset, row.PositionEnabled,
               row.PositionNormalized, row.PositionInteger);
  getAttribute(1, row.UvBuffer, row.UvType, row.UvSize, row.UvStride,
               row.UvOffset, row.UvEnabled, row.UvNormalized, row.UvInteger);

  if (row.Program)
  {
    GLint linked = 0;
    glGetProgramiv(row.Program, GL_LINK_STATUS, &linked);
    row.Linked = linked == GL_TRUE;
    if (row.Linked)
    {
      row.SamplerLocation = glGetUniformLocation(row.Program, "texture0");
      row.LightLocation = glGetUniformLocation(row.Program, "uLightIntensity");
      row.AnimFrameLocation = glGetUniformLocation(row.Program, "uAnimFrame");
      row.AnimFrameCountLocation =
          glGetUniformLocation(row.Program, "uAnimFrameCount");
      if (row.SamplerLocation >= 0)
        glGetUniformiv(row.Program, row.SamplerLocation, &row.SamplerValue);
      if (row.LightLocation >= 0)
        glGetUniformfv(row.Program, row.LightLocation, &row.LightIntensity);
      if (row.AnimFrameLocation >= 0)
        glGetUniformiv(row.Program, row.AnimFrameLocation, &row.AnimFrameValue);
      if (row.AnimFrameCountLocation >= 0)
        glGetUniformiv(row.Program, row.AnimFrameCountLocation,
                       &row.AnimFrameCountValue);
    }
  }
  glGetIntegerv(GL_ACTIVE_TEXTURE, &row.ActiveTexture);
  glGetIntegerv(GL_SAMPLER_BINDING, &row.SamplerBinding);
  if (row.Texture)
  {
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH,
                             &row.TextureWidth);
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT,
                             &row.TextureHeight);
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_INTERNAL_FORMAT,
                             &row.InternalFormat);
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_RED_TYPE,
                             &row.RedType);
    constexpr GLenum sizes[] = {GL_TEXTURE_RED_SIZE, GL_TEXTURE_GREEN_SIZE,
                                GL_TEXTURE_BLUE_SIZE, GL_TEXTURE_ALPHA_SIZE};
    for (size_t i = 0; i < row.ColorBits.size(); ++i)
      glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, sizes[i], &row.ColorBits[i]);
    glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, &row.MinFilter);
    glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, &row.MagFilter);
    glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, &row.WrapS);
    glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, &row.WrapT);
    glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_BASE_LEVEL, &row.BaseLevel);
    glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, &row.MaxLevel);
  }
  row.DepthTest = glIsEnabled(GL_DEPTH_TEST) == GL_TRUE;
  row.Cull = glIsEnabled(GL_CULL_FACE) == GL_TRUE;
  row.Blend = glIsEnabled(GL_BLEND) == GL_TRUE;
  row.FramebufferSrgb = glIsEnabled(GL_FRAMEBUFFER_SRGB) == GL_TRUE;
  GLboolean depthWrite = GL_FALSE, colorWrite[4]{};
  glGetBooleanv(GL_DEPTH_WRITEMASK, &depthWrite);
  glGetBooleanv(GL_COLOR_WRITEMASK, colorWrite);
  row.DepthWrite = depthWrite == GL_TRUE;
  for (size_t i = 0; i < row.ColorWrite.size(); ++i)
    row.ColorWrite[i] = colorWrite[i] == GL_TRUE;
  glGetIntegerv(GL_DEPTH_FUNC, &row.DepthFunc);
  glGetIntegerv(GL_BLEND_SRC_RGB, &row.BlendSrcRgb);
  glGetIntegerv(GL_BLEND_DST_RGB, &row.BlendDstRgb);
  glGetIntegerv(GL_BLEND_SRC_ALPHA, &row.BlendSrcAlpha);
  glGetIntegerv(GL_BLEND_DST_ALPHA, &row.BlendDstAlpha);
  glGetIntegerv(GL_BLEND_EQUATION_RGB, &row.BlendEquationRgb);
  glGetIntegerv(GL_BLEND_EQUATION_ALPHA, &row.BlendEquationAlpha);
#else
  (void)row;
  (void)program;
  (void)texture;
#endif
}

void ObserveFpArmMaterialIssue(FpArmMaterialAudit &audit, size_t issueIndex,
                               const BoneSkeletonCubeMeshCpu &cube,
                               const FpToolArmIssue &arm)
{
#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
  if (audit.IssueCount == audit.Issues.size())
  {
    audit.Overflow = true;
    return;
  }
  auto &row = audit.Issues[audit.IssueCount++];
  row.ArmIssueIndex = issueIndex;
  if (cube.interleavedPosUv.size() != (row.SourceUv.size() / 2) * 5 ||
      cube.indices.size() != row.SourceIndices.size())
  {
    audit.Unsupported = true;
    return;
  }
  for (size_t vertex = 0; vertex < row.SourceUv.size() / 2; ++vertex)
  {
    row.SourceUv[2 * vertex] = cube.interleavedPosUv[5 * vertex + 3];
    row.SourceUv[2 * vertex + 1] = cube.interleavedPosUv[5 * vertex + 4];
  }
  std::copy(cube.indices.begin(), cube.indices.end(), row.SourceIndices.begin());
  ObserveFpMaterialBinder(row, arm.Program, arm.Texture);
#else
  (void)issueIndex;
  (void)cube;
  (void)arm;
  audit.Unsupported = true;
#endif
}

void ObserveFpHeldCubeIssue(FpHeldBlockAudit &audit, const float *cubeVertices,
                            size_t vertexFloatCount,
                            const unsigned int *cubeIndices, size_t indexCount)
{
  audit.Issued = true;
#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
  static_assert(sizeof(float) == 4 && sizeof(unsigned int) == 4);
  if (!cubeVertices || !cubeIndices || vertexFloatCount != 24 * 5 ||
      indexCount != 36)
  {
    audit.Unsupported = true;
    return;
  }
  for (size_t vertex = 0; vertex < 24; ++vertex)
  {
    std::copy_n(cubeVertices + vertex * 5, 3,
                audit.SourcePositions.begin() + vertex * 3);
    std::copy_n(cubeVertices + vertex * 5 + 3, 2,
                audit.Binder.SourceUv.begin() + vertex * 2);
  }
  std::copy_n(cubeIndices, audit.Binder.SourceIndices.size(),
              audit.Binder.SourceIndices.begin());
  audit.SourceMeshHash = 14695981039346656037ull;
  const auto hashBytes = [&audit](const void *source, size_t bytes)
  {
    const auto *data = static_cast<const unsigned char *>(source);
    for (size_t i = 0; i < bytes; ++i)
    {
      audit.SourceMeshHash ^= data[i];
      audit.SourceMeshHash *= 1099511628211ull;
    }
  };
  hashBytes(cubeVertices, vertexFloatCount * sizeof(float));
  hashBytes(cubeIndices, indexCount * sizeof(unsigned int));
  GLint program = 0, texture = 0;
  glGetIntegerv(GL_CURRENT_PROGRAM, &program);
  glGetIntegerv(GL_TEXTURE_BINDING_2D, &texture);
  ObserveFpMaterialBinder(audit.Binder, static_cast<GLuint>(program),
                          static_cast<GLuint>(texture));
  if (audit.Binder.Linked)
    audit.MvpLocation = glGetUniformLocation(audit.Binder.Program, "mvp_matrix");
  if (audit.MvpLocation >= 0)
    glGetUniformfv(audit.Binder.Program, audit.MvpLocation, &audit.BoundMvp[0][0]);
#else
  (void)cubeVertices;
  (void)vertexFloatCount;
  (void)cubeIndices;
  (void)indexCount;
  audit.Unsupported = true;
#endif
}

} // namespace cutum::render_diagnostics
