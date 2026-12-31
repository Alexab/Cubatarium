#ifndef GEOMETRY_FORENSIC_PROBES_H
#define GEOMETRY_FORENSIC_PROBES_H

#include "Gpu/GlIncludes.h"
#include "Render/Engine/FullTransparentFieldAudit.h"
#include "Render/Engine/GreedyGpuBackend.h"
#include "Render/Engine/PixelProbeSection.h"
#include "Render/Engine/RenderThreadState.h"
#include "Render/Mesh/GreedyMeshBatch.h"
#include "Render/Pipeline/GreedyShaderMode.h"
#include "World/Math/BlockTypes.h"
#include "World/View/ViewRayMath.h"
#include <array>
#include <cstddef>
#include <cstdint>
#include <glm/glm.hpp>
#include <map>
#include <memory>
#include <nlohmann/json.hpp>
#include <vector>

namespace cutum
{

class BoundSectionLightProbe;
class UBlockWorld;
class UCamera;
class UChunkMeshCache;
class UFluidSurfaceMap;
class UMdiVertexPoolStore;
class UShaderProgram;
class UTextureCube;
class UUnderwaterFogPass;
class UWorld;
struct BoundSectionLightCapture;
struct Frustum;
struct PackedOpaqueDrawTrace;
struct VisualBlackTraceRecord;

namespace render_diagnostics
{

constexpr int kPixelProbeGridColumns = 20;
constexpr int kPixelProbeDefaultRows = 4;
constexpr int kPixelProbeDenseRows = 8;
constexpr int kScreenRayAlignedPixelRows = 5;
constexpr size_t kPixelProbeSampleCount =
    static_cast<size_t>(kPixelProbeGridColumns * kPixelProbeDenseRows);
constexpr float kOpaqueVertexLightMatchDistance = 0.25f;

void SetProbeFluidMap(const UFluidSurfaceMap *map) noexcept;
const UFluidSurfaceMap *GetProbeFluidMap() noexcept;

bool FluidRenderDiagnosticWindowContains(const glm::vec3 &camera_position);
bool DebugTransparentFragmentMarkerEnabled(const glm::vec3 &camera_position);
bool DebugDisableOpaqueDepthGuard();
bool FluidRenderTraceEnabled(const glm::vec3 &camera_position);
bool DebugFluidFragmentMarkerEnabled(const glm::vec3 &camera_position);

bool PixelProbeCenterEveryFrameEnabled();
bool PixelProbeCenterSampleEnabled();
int PixelProbeColumns();
int PixelProbeSampleX(int column, int width);
float ReadPixelProbeEnvFloat(const char *name, float fallback);
int PixelProbeRows();
bool PixelProbeOnFocusChangeEnabled();
bool PixelProbeOnStalledCensusEnabled();
bool PixelProbeOnScreenRayEnabled();
uint32_t PixelProbePeriodicStride(float camera_x);
int PixelProbeSampleY(int row, int height, int rows,
                      bool screen_ray_aligned_rows = false);

#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
struct QhdFragments
{
  std::array<GLuint, 168 + 160 * 64 * 18> words{};
  GLint ownerLocation{-1}, alphaBits{};
  bool tagEnabled{}, dual{};
  std::array<GLint, 4> factors{};
  nlohmann::json eligibility;
  std::array<GLubyte, 160> tags{};
  std::array<float, 160> depths{};
  GLint batchLocation{-1}, winding{}, cullMode{}, provoking{}, depthFunc{};
  bool culling{};
  GLint versionMajor{}, versionMinor{}, slots{}, depthBits{}, depthType{};
  GLuint program{};
};
#endif

struct OpaquePixelProbeCapture
{
#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
  std::unique_ptr<QhdFragments> fragments;
#endif
  bool light_cap_reached{false};
  bool active{false};
  uint64_t probe_id{0};
  uint64_t visual_hole_event_frame_epoch{0};
  int rows{0};
  bool screen_ray_aligned_rows{false};
  uint8_t trigger_flags{0};
  std::array<uint32_t, kPixelProbeSampleCount> rgba{};
  std::array<float, kPixelProbeSampleCount> depth{};
};

struct ProbeSectionGrid
{
  OpaquePixelProbeCapture *probe{};
  std::array<CameraSpaceRay, kPixelProbeSampleCount> rays;
  size_t count{0};
  bool Includes(glm::vec3 origin) const
  {
    for (size_t i = 0; i < count; ++i)
    {
      const auto &r = rays[i];
      if (PixelRayIntersectsSection(r.origin, r.direction,
                                    r.near_distance + r.segment_distance,
                                    origin))
        return true;
    }
    return false;
  }
};

inline thread_local const ProbeSectionGrid *activeProbeGrid = nullptr;

struct ProbeGridScope
{
  const ProbeSectionGrid *previous{activeProbeGrid};
  std::unique_ptr<ProbeSectionGrid> grid;
  ProbeGridScope(bool capture, const UCamera &camera,
                 OpaquePixelProbeCapture &probe);
  ~ProbeGridScope();
};

void PrepareFramePixelProbe(OpaquePixelProbeCapture &pixel_probe_capture,
                            const UCamera &camera,
                            uint64_t pixel_probe_frame_epoch);

std::unique_ptr<full_transparent_field::Paint> BeginFullTransparentField(
    UWorld &world, const glm::mat4 &view, const glm::mat4 &projection,
    glm::vec3 camera, const OpaquePixelProbeCapture &opaque);

void FinishFullTransparentField(UWorld &world,
                                full_transparent_field::Paint &paint,
                                const OpaquePixelProbeCapture &opaque,
                                const GLubyte *final_rgba = nullptr,
                                int final_stencil = -1);

#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
struct FragmentScope
{
  OpaquePixelProbeCapture &probe;
  GLuint buffer{};
  GLint generic{}, indexed{}, location{-1};
  GLint64 start{}, size{};
  FragmentScope(OpaquePixelProbeCapture &p, GLuint program);
  ~FragmentScope();
};

void WriteFragments(const OpaquePixelProbeCapture &p, uint64_t epoch,
                    const GreedyGpuPassCache &cache, const glm::mat4 &vp);
#endif

void CaptureOpaquePixelProbe(OpaquePixelProbeCapture &capture);

struct GreedyVertexLightMatch
{
  int64_t primitive{-1};
  std::array<uint32_t, 3> indices{};
  std::array<std::array<float, 3>, 3> points{};
  bool valid{false};
  float distance{std::numeric_limits<float>::infinity()};
  glm::vec3 surface{0.0f};
  float sky{0.0f};
  float block{0.0f};
  float preview{0.0f};
  float wetness{0.0f};
  int face_index{-1};
  BlockId block_id{BLOCK_AIR};
  std::shared_ptr<const BoundSectionLightCapture> bound_light;
};

struct ClosestTrianglePoint
{
  glm::vec3 point{0.0f};
  glm::vec3 barycentric{0.0f};
};

struct RayTriangleHit
{
  float distance{std::numeric_limits<float>::infinity()};
  glm::vec3 barycentric{0.0f};
};

bool IntersectRayTriangle(const glm::vec3 &origin, const glm::vec3 &direction,
                          const glm::vec3 &v0, const glm::vec3 &v1,
                          const glm::vec3 &v2, RayTriangleHit &out_hit);

ClosestTrianglePoint ClosestPointOnTriangle(const glm::vec3 &p,
                                            const glm::vec3 &a,
                                            const glm::vec3 &b,
                                            const glm::vec3 &c);

void ConsiderGreedyVertexLightTriangle(const glm::vec3 &surface,
                                       const GreedyMeshBatch &batch,
                                       const GreedyMeshVertex &a,
                                       const GreedyMeshVertex &b,
                                       const GreedyMeshVertex &c,
                                       GreedyVertexLightMatch &best,
                                       int required_face_index = -1);

struct CurrentFaceLightSample
{
  bool valid{false};
  uint8_t packed{0};
  /// 0=face air, 1=horizontal fallback, 2=solid fallback.
  uint8_t source{2};
};

glm::ivec3 GreedyFaceNormal(int face_index);
CurrentFaceLightSample SampleCurrentFaceLight(const UBlockWorld &world,
                                              const glm::ivec3 &solid,
                                              int face_index);

using GpuOpaqueDrawStateWitness = detail::GpuOpaqueDrawStateWitness;

void ResetOpaqueDrawWitness();
bool PixelProbeGpuRangeWitnessEnabled();
bool PixelProbeGpuDrawStateWindowContains(const glm::vec3 &camera_position);
bool IsM483DrawStateTarget(const GreedyGpuBatch &batch, size_t command_slot,
                           const glm::vec3 &camera_position);
void CaptureGpuOpaqueDrawState(const GreedyGpuPassCache &pass,
                               size_t batch_index, uint8_t path,
                               const glm::mat4 &expected_mvp);
void AppendGpuOpaqueDrawStateRangeWitness(
    const GpuOpaqueDrawStateWitness &state, const GreedyGpuPassCache &pass,
    size_t begin, size_t end, uint64_t frame_epoch, uint8_t path,
    bool submitted);
void CopyMatchingGpuOpaqueDrawStateWitness(uint64_t frame_epoch,
                                           const glm::ivec3 &chunk_coord,
                                           BlockId block_id,
                                           uint16_t batch_index,
                                           VisualBlackTraceRecord &record);
void CopyGpuOpaqueDrawStateWitness(const GpuOpaqueDrawStateWitness &witness,
                                   VisualBlackTraceRecord &record);
void CaptureGpuRangeWitness(const GreedyGpuPassCache &pass,
                            const glm::ivec3 &chunk_coord, BlockId block_id,
                            uint16_t batch_index, const GreedyMeshBatch &source,
                            size_t triangle_index_offset,
                            const std::array<uint32_t, 3> &source_indices,
                            VisualBlackTraceRecord &record);

void NoteFluidGpuDrawWitness(const GreedyGpuPassCache &cache,
                             const GreedyGpuBatch &batch,
                             const glm::vec3 &camera_position,
                             uint64_t frame_epoch, GreedyShaderMode mode,
                             uint8_t pass_ordinal, uint8_t submit_path,
                             bool mdi_eligible);

void TraceSurfaceDrawState(const std::shared_ptr<UShaderProgram> &shader,
                           const GreedyGpuPassCache &cache, size_t row,
                           uint64_t frame, unsigned path,
                           const UChunkMeshCache *source);

void RecordFullTransparentDraw(UWorld &world, const GreedyGpuBatch &gpu,
                               size_t batch_order, bool transparent,
                               GreedyShaderMode mode,
                               const std::array<uint32_t, 4> &issued_words,
                               GLuint program_id, GLuint expected_vbo,
                               GLuint expected_ebo, const char *store_backend,
                               const glm::mat4 &vp,
                               std::unique_ptr<BoundSectionLightProbe> &probe);

void NoteRendererGateCandidate(UWorld &world, const UChunkMeshCache &cache,
                               glm::ivec3 coord,
                               const glm::vec3 &camera_position,
                               uint8_t renderer_path, uint32_t cpu_index_count,
                               uint32_t gpu_quad_count, bool draw_gate_ready);

void CaptureTransparentPixelProbe(
    UWorld &world, const UUnderwaterFogPass &fog_pass,
    const UFluidSurfaceMap &fluid_map, const UChunkMeshCache &cache,
    const std::vector<GreedyBatchRef> &opaque_refs,
    const std::vector<GreedyBatchRef> &transparent_refs,
    const std::vector<GreedyBatchRef> &ready_transparent_refs,
    const GreedyGpuPassCache &mdi_opaque_pass,
    const GreedyGpuPassCache &mdi_cutout_pass,
    const GreedyGpuPassCache &mdi_transparent_pass,
    const std::map<size_t, UTextureCube> &textures,
    const glm::mat4 &view_projection, const glm::mat4 &view,
    const glm::mat4 &projection, const glm::vec3 &camera_position,
    uint64_t frame_epoch, const OpaquePixelProbeCapture &opaque_capture,
    const std::vector<PackedOpaqueDrawTrace> &packed_draw_trace);

void NoteFrustumCoverageGaps(
    UWorld &world, const UUnderwaterFogPass &fog_pass,
    const UChunkMeshCache &cache, const Frustum &frustum,
    const glm::vec3 &camera_position,
    const std::vector<GreedyBatchRef> &opaque_refs,
    const std::vector<GreedyBatchRef> &transparent_refs,
    const std::vector<GreedyBatchRef> &ready_opaque_refs,
    const std::vector<GreedyBatchRef> &ready_transparent_refs,
    GreedyGpuPassCache &mdi_opaque_pass, GreedyGpuPassCache &mdi_cutout_pass,
    GreedyGpuPassCache &mdi_transparent_pass, UMdiVertexPoolStore *mdi_store,
    const std::map<size_t, UTextureCube> &textures,
    const glm::mat4 &view_projection, const glm::mat4 &view,
    const glm::mat4 &projection, const OpaquePixelProbeCapture &opaque_capture,
    const std::vector<PackedOpaqueDrawTrace> &packed_draw_trace);

} // namespace render_diagnostics
} // namespace cutum

#endif
