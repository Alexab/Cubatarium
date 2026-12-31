#include "Render/Engine/FluidMedium3DPager.h"

#include "Blocks/BlockRegistry.h"
#include "Core/FrameDeadline.h"
#include "Render/Engine/RenderImageStorage.h"
#include "Render/Engine/ShaderManager.h"
#include "Render/Mesh/ChunkMeshCache.h"
#include "Render/Pipeline/RenderTextureUnits.h"
#include "World/Core/BlockWorld.h"
#include "World/Interfaces/IUWorldRenderReadModel.h"
#include "World/Mesh/WorldMeshService.h"
#include "glog/logging.h"
#include <new>
#include <stdexcept>
#include <vector>

namespace cutum
{
namespace
{

struct FluidMediumUnpack
{
  GLenum Active{};
  GLint Texture{}, Pbo{}, Alignment{}, Row{}, Height{}, Pixels{}, Rows{},
      Images{}, Swap{};

  FluidMediumUnpack()
  {
    GLint active{};
    glGetIntegerv(GL_ACTIVE_TEXTURE, &active);
    Active = static_cast<GLenum>(active);
    glActiveTexture(RenderTextureUnitEnum(RenderTextureUnit::FluidMedium));
    glGetIntegerv(GL_TEXTURE_BINDING_3D, &Texture);
    glGetIntegerv(GL_PIXEL_UNPACK_BUFFER_BINDING, &Pbo);
    glGetIntegerv(GL_UNPACK_ALIGNMENT, &Alignment);
    glGetIntegerv(GL_UNPACK_ROW_LENGTH, &Row);
    glGetIntegerv(GL_UNPACK_IMAGE_HEIGHT, &Height);
    glGetIntegerv(GL_UNPACK_SKIP_PIXELS, &Pixels);
    glGetIntegerv(GL_UNPACK_SKIP_ROWS, &Rows);
    glGetIntegerv(GL_UNPACK_SKIP_IMAGES, &Images);
#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
    glGetIntegerv(GL_UNPACK_SWAP_BYTES, &Swap);
#endif
    glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    glPixelStorei(GL_UNPACK_IMAGE_HEIGHT, 0);
    glPixelStorei(GL_UNPACK_SKIP_PIXELS, 0);
    glPixelStorei(GL_UNPACK_SKIP_ROWS, 0);
    glPixelStorei(GL_UNPACK_SKIP_IMAGES, 0);
#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
    glPixelStorei(GL_UNPACK_SWAP_BYTES, 0);
#endif
  }

  ~FluidMediumUnpack()
  {
    glBindTexture(GL_TEXTURE_3D, static_cast<GLuint>(Texture));
    glBindBuffer(GL_PIXEL_UNPACK_BUFFER, static_cast<GLuint>(Pbo));
    glPixelStorei(GL_UNPACK_ALIGNMENT, Alignment);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, Row);
    glPixelStorei(GL_UNPACK_IMAGE_HEIGHT, Height);
    glPixelStorei(GL_UNPACK_SKIP_PIXELS, Pixels);
    glPixelStorei(GL_UNPACK_SKIP_ROWS, Rows);
    glPixelStorei(GL_UNPACK_SKIP_IMAGES, Images);
#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
    glPixelStorei(GL_UNPACK_SWAP_BYTES, Swap);
#endif
    glActiveTexture(Active);
  }
};

} // namespace

void UFluidMedium3DPager::InspectRenderImages(RenderImageCensus &out) const
{
  for (const auto &names : {MediumHandles, MediumPrior})
  {
    for (const auto name : names)
    {
      out.Add(RenderImageRole::FluidSurfaces, GL_TEXTURE_3D, name);
    }
  }
}

void UFluidMedium3DPager::DestroyGpuResources()
{
  if (MediumRetirementFence)
  {
    glDeleteSync(MediumRetirementFence);
  }
  if (MediumHandles[0])
  {
    glDeleteTextures(2, MediumHandles.data());
  }
  if (MediumPrior[0])
  {
    glDeleteTextures(2, MediumPrior.data());
  }
  MediumRetirementFence = nullptr;
  MediumHandles.fill(0);
  MediumPrior.fill(0);
  MediumExtent = glm::ivec3(0);
  MediumTextureEdge = -1;
  Medium.ResetOrdered();
  MediumMode = false;
  MediumQualified = false;
}

void UFluidMedium3DPager::CollectMediumRetirement()
{
  if (!MediumRetirementFence)
  {
    return;
  }
  const auto status =
      glClientWaitSync(MediumRetirementFence, GL_SYNC_FLUSH_COMMANDS_BIT, 0);
  if (status != GL_ALREADY_SIGNALED && status != GL_CONDITION_SATISFIED)
  {
    return;
  }
  glDeleteSync(MediumRetirementFence);
  MediumRetirementFence = nullptr;
  glDeleteTextures(2, MediumPrior.data());
  MediumPrior.fill(0);
}

UFluidMedium3DPager::MediumUpload UFluidMedium3DPager::UploadMediumPage()
{
  if (glGetError() != GL_NO_ERROR)
  {
    return MediumUpload::Refused;
  }
  const auto &domain = Medium.GetDomain();
  const bool replacement = !MediumHandles[0] || MediumExtent != domain.Extent;
  if (replacement && MediumRetirementFence)
  {
    return MediumUpload::Refused;
  }
  auto names = MediumHandles;
  if (replacement)
  {
    names.fill(0);
  }
  bool ok = false;
  bool attemptedExistingTag = false;
  {
    FluidMediumUnpack saved;
    if (replacement)
    {
      std::vector<uint32_t> zeros;
      try
      {
        zeros.resize(static_cast<size_t>(domain.Count));
      }
      catch (const std::bad_alloc &)
      {
        return MediumUpload::Refused;
      }
      catch (const std::length_error &)
      {
        return MediumUpload::Refused;
      }
      glGenTextures(2, names.data());
      const auto makeTexture = [&](GLuint name, GLint format, GLenum dataType,
                                   glm::ivec3 shape, const void *initial)
      {
        glBindTexture(GL_TEXTURE_3D, name);
        glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_BASE_LEVEL, 0);
        glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MAX_LEVEL, 0);
        glTexImage3D(GL_TEXTURE_3D, 0, format, shape.x, shape.y, shape.z, 0,
                     GL_RED_INTEGER, dataType, initial);
      };
      if (names[0] && names[1])
      {
        makeTexture(names[0], GL_R16UI, GL_UNSIGNED_SHORT,
                    domain.Extent * CHUNK_SIZE, nullptr);
        makeTexture(names[1], GL_R32UI, GL_UNSIGNED_INT, domain.Extent,
                    zeros.data());
      }
    }
    if (names[0] && names[1] && glGetError() == GL_NO_ERROR)
    {
      const auto page = Medium.UploadPage();
      bool bytesOk = true;
      {
        glBindTexture(GL_TEXTURE_3D, names[0]);
        const auto offset = Medium.PhysicalPage(page) * CHUNK_SIZE;
        glTexSubImage3D(GL_TEXTURE_3D, 0, offset.x, offset.y, offset.z,
                        CHUNK_SIZE, CHUNK_SIZE, CHUNK_SIZE, GL_RED_INTEGER,
                        GL_UNSIGNED_SHORT, Medium.GetCells().data());
        bytesOk = glGetError() == GL_NO_ERROR;
      }
      if (bytesOk)
      {
        const auto tag = Medium.UploadTag();
        attemptedExistingTag = !replacement;
        glBindTexture(GL_TEXTURE_3D, names[1]);
        glTexSubImage3D(GL_TEXTURE_3D, 0, page.x, page.y, page.z, 1, 1, 1,
                        GL_RED_INTEGER, GL_UNSIGNED_INT, &tag);
        ok = glGetError() == GL_NO_ERROR;
      }
    }
  }
  if (!ok || glGetError() != GL_NO_ERROR)
  {
    if (replacement)
    {
      glDeleteTextures(2, names.data());
    }
    return attemptedExistingTag ? MediumUpload::Uncertain
                                : MediumUpload::Refused;
  }
  if (!replacement)
  {
    return MediumUpload::Success;
  }
  if (MediumHandles[0])
  {
    const auto fence = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
    if (!fence)
    {
      glDeleteTextures(2, names.data());
      return MediumUpload::Refused;
    }
    MediumRetirementFence = fence;
    MediumPrior = MediumHandles;
  }
  MediumHandles = names;
  MediumExtent = domain.Extent;
  return MediumUpload::Success;
}

bool UFluidMedium3DPager::ClearMediumTag(glm::ivec3 page)
{
  if (glGetError() != GL_NO_ERROR)
  {
    return false;
  }
  bool written = false;
  {
    FluidMediumUnpack saved;
    const uint32_t zero = 0;
    glBindTexture(GL_TEXTURE_3D, MediumHandles[1]);
    glTexSubImage3D(GL_TEXTURE_3D, 0, page.x, page.y, page.z, 1, 1, 1,
                    GL_RED_INTEGER, GL_UNSIGNED_INT, &zero);
    written = glGetError() == GL_NO_ERROR;
  }
  const bool restored = glGetError() == GL_NO_ERROR;
  return written && restored;
}

void UFluidMedium3DPager::AdvanceMedium(const UBlockWorld &world,
                                        const UBlockRegistry &registry,
                                        UChunkMeshCache &cache, glm::ivec3 eye,
                                        uint64_t frameEpoch)
{
  if (!MediumMode || MediumTextureEdge <= 0 ||
      !UFrameDeadline::Get().BudgetMs() ||
      UFrameDeadline::Get().RemainingMs() <
          FluidSurfaceCpuBudget::kColumnEstimateMs ||
      !Medium.MatchesDomain(world, registry,
                            cache.GetCaptureStore().WorldEpoch(), eye,
                            cache.GetRenderDistanceChunks(), MediumTextureEdge))
  {
    return;
  }
  Medium.Advance(world, cache.ShareEarlyFluidSurfaceBudget(frameEpoch));
}

void UFluidMedium3DPager::PrepareMedium(const UBlockWorld &world,
                                        const UBlockRegistry &registry,
                                        const UChunkMeshCache &cache,
                                        glm::ivec3 eye, bool wanted)
{
  MediumQualified = false;
  MediumMode = wanted;
  CollectMediumRetirement();
  if (!wanted)
  {
    Medium.Reset();
    return;
  }
  if (MediumTextureEdge < 0)
  {
    GLint edge{};
    GLint fragmentUnits{};
    glGetIntegerv(GL_MAX_3D_TEXTURE_SIZE, &edge);
    glGetIntegerv(GL_MAX_TEXTURE_IMAGE_UNITS, &fragmentUnits);
    MediumTextureEdge =
        fragmentUnits >
                RenderTextureUnitIndex(RenderTextureUnit::FluidMediumTags)
            ? edge
            : 0;
  }
  if (!MediumTextureEdge ||
      !Medium.RefreshDomain(world, registry,
                            cache.GetCaptureStore().WorldEpoch(), eye,
                            cache.GetRenderDistanceChunks(), MediumTextureEdge))
  {
    return;
  }
  if (Medium.NeedsTagRemap())
  {
    const auto &domain = Medium.GetDomain();
    if (!MediumHandles[1] || MediumExtent != domain.Extent ||
        glGetError() != GL_NO_ERROR)
    {
      return;
    }
    std::vector<uint32_t> tags;
    try
    {
      tags.resize(static_cast<size_t>(domain.Count));
    }
    catch (const std::bad_alloc &)
    {
      return;
    }
    catch (const std::length_error &)
    {
      return;
    }
    for (int i = 0; i < domain.Count; ++i)
    {
      tags[i] = Medium.PageTag(i);
    }
    {
      FluidMediumUnpack saved;
      glBindTexture(GL_TEXTURE_3D, MediumHandles[1]);
      glTexSubImage3D(GL_TEXTURE_3D, 0, 0, 0, 0, domain.Extent.x,
                      domain.Extent.y, domain.Extent.z, GL_RED_INTEGER,
                      GL_UNSIGNED_INT, tags.data());
    }
    if (glGetError() != GL_NO_ERROR)
    {
      return;
    }
    Medium.AcceptTagRemap();
  }
  for (int n = 0; n < kMaxTagClearsPerFrame && Medium.HasPendingClears(); ++n)
  {
    if (!MediumHandles[1] || !ClearMediumTag(Medium.FrontClearPage()))
    {
      break;
    }
    Medium.AcceptClear();
  }
  if (Medium.CanUpload(world))
  {
    const auto submitted = UploadMediumPage();
    if (submitted == MediumUpload::Uncertain ||
        (submitted == MediumUpload::Success && !Medium.Publish(world)))
    {
      Medium.RefuseUncertainPublication();
    }
  }
  MediumQualified = MediumHandles[0] &&
                    MediumExtent == Medium.GetDomain().Extent &&
                    !Medium.HasPendingClears();
  MediumMaxWetLocalY = MediumQualified ? Medium.MaxWetLocalY() : 1e9f;
}

void UFluidMedium3DPager::BindMedium(
    const std::shared_ptr<UShaderProgram> &shader, bool allowed,
    const IUWorldRenderReadModel *world) const
{
  if (!shader)
  {
    return;
  }
  using Unit = RenderTextureUnit;
  shader->SetInt("uFluidMediumPathMode", MediumMode && allowed ? 1 : 0);
  shader->SetInt("uFluidMediumPages",
                 RenderTextureUnitIndex(Unit::FluidMedium));
  shader->SetInt("uFluidMediumPageTags",
                 RenderTextureUnitIndex(Unit::FluidMediumTags));
  if (!MediumMode || !allowed)
  {
    return;
  }
  auto *meshService = world ? world->TryGetMeshService() : nullptr;
  const bool qualified =
      MediumQualified && !Medium.HasPendingClears() && world && meshService &&
      world->IsBlockWorldReady() &&
      Medium.QualificationStillCurrent(
          world->GetBlockWorld(), world->GetBlockRegistry(),
          meshService->GetCache().GetCaptureStore().WorldEpoch());
  const auto &domain = Medium.GetDomain();
  shader->SetIVec3("uFluidMediumOrigin", domain.Origin * CHUNK_SIZE);
  shader->SetIVec3("uFluidMediumCellOffset",
                   qualified ? Medium.PhysicalPage(glm::ivec3(0)) * CHUNK_SIZE
                             : glm::ivec3(0));
  shader->SetIVec3("uFluidMediumSections",
                   qualified ? domain.Extent : glm::ivec3(0));
  const GLint tag = shader->GetUniformLocation("uFluidMediumTag");
  if (tag >= 0)
  {
    glUniform1ui(tag, qualified ? Medium.CurrentTag() : 0);
  }
  shader->SetInt("uFluidMediumHasDryCeiling", qualified ? 1 : 0);
  shader->SetFloat("uFluidMediumDryAboveLocalY",
                   qualified ? MediumMaxWetLocalY : 1e9f);
  glActiveTexture(RenderTextureUnitEnum(Unit::FluidMedium));
  glBindSampler(RenderTextureUnitIndex(Unit::FluidMedium), 0);
  glBindTexture(GL_TEXTURE_3D, qualified ? MediumHandles[0] : 0);
  glActiveTexture(RenderTextureUnitEnum(Unit::FluidMediumTags));
  glBindSampler(RenderTextureUnitIndex(Unit::FluidMediumTags), 0);
  glBindTexture(GL_TEXTURE_3D, qualified ? MediumHandles[1] : 0);
  glActiveTexture(GL_TEXTURE0);
  if (qualified && tag >= 0)
  {
    LOG_FIRST_N(INFO, 1) << "[FluidMedium] Bound 3D pages, tag="
                         << Medium.CurrentTag() << " sections="
                         << domain.Extent.x << 'x' << domain.Extent.y << 'x'
                         << domain.Extent.z;
  }
}

} // namespace cutum
