#ifndef ITEM_SURFACE_RENDERER_H
#define ITEM_SURFACE_RENDERER_H

#include "Items/ItemRenderAsset.h"
#include <optional>
#include <unordered_map>
#include <vector>

namespace cutum
{
class UShaderManager;
enum class VisualAssetOwner;
enum class TerrainGpuBufferRole;
class UShaderProgram;
struct LegacyLooseItemDrawAudit;
struct ItemSurfaceFieldFrame;
struct ItemSurfaceFieldObservation;

struct ItemSurfaceDrawAudit
{
  std::filesystem::path Path;
  std::shared_ptr<const ItemRenderAsset> Asset;
  size_t VisiblePrimitives{0};
  glm::mat4 Model{1.f};
};
/// Opt-in diagnostics scoped to a render pass; nested previews restore the
/// caller's collector. Geometry ownership remains with the renderer.
class UItemSurfaceDrawAuditScope
{
public:
  explicit UItemSurfaceDrawAuditScope(std::vector<ItemSurfaceDrawAudit> *output,
                                      LegacyLooseItemDrawAudit *legacy = nullptr,
                                      ItemSurfaceFieldObservation *field = nullptr)
      : ItemSurfaces(output), LegacyLoose(legacy), Field(field), Previous(Current)
  {
    Current = output || legacy || field ? this : nullptr;
  }
  ~UItemSurfaceDrawAuditScope() { Current = Previous; }
  UItemSurfaceDrawAuditScope(const UItemSurfaceDrawAuditScope &) = delete;
  UItemSurfaceDrawAuditScope &
  operator=(const UItemSurfaceDrawAuditScope &) = delete;
  static inline thread_local const UItemSurfaceDrawAuditScope *Current{nullptr};
  std::vector<ItemSurfaceDrawAudit> *const ItemSurfaces;
  LegacyLooseItemDrawAudit *const LegacyLoose;
  ItemSurfaceFieldObservation *const Field;

private:
  const UItemSurfaceDrawAuditScope *Previous;
};

struct ItemPresentationProfile
{
  glm::vec3 CameraPosition{0.f, 0.f, 3.f};
  glm::vec3 LightDirection{-.4f, .8f, .6f};
  glm::vec3 FogColor{.5f};
  float Ambient{.65f}, Fog{0.f}, LightIntensity{1.f};
  int InspectionMode{0};
};

struct ItemSurfaceRendererStorage
{
  size_t cpuBytes{}, tableBytes{}, offsetBytes{}, assets{}, vertexBytes{}, indexBytes{};
  bool present{}, shaderPresent{}, supported{};
};

/// A shared rendering implementation for item presentations; no creature VAOs
/// or shaders participate. Owned GL objects are released before context
/// teardown.
class ItemSurfaceRenderer
{
public:
  ~ItemSurfaceRenderer();
  bool Initialize(UShaderManager &manager);
  void Clear();
  ItemSurfaceRendererStorage InspectOwnedStorage() const noexcept;
  void InspectGpuBuffers(class TerrainGpuBufferCensus &out) const;
  void InspectGpuBuffers(class TerrainGpuBufferCensus &out, TerrainGpuBufferRole vertices,
                         TerrainGpuBufferRole indices) const;
  void InspectVisualAssets(VisualAssetCensus &census, VisualAssetOwner owner) const;
  /// Number of nonempty primitive draw calls actually issued.
  size_t Draw(const std::shared_ptr<const ItemRenderAsset> &asset,
              const std::filesystem::path &path,
              const glm::mat4 &viewProjection, const glm::mat4 &model,
              const ItemVisualState &state = {},
              const ItemPresentationProfile &profile = {}, bool *geometryReady = nullptr,
              ItemSurfaceFieldFrame *fieldFrame = nullptr);

private:
  friend class UItemSurfaceBatchScope;
  bool BatchActive{false};
  std::optional<ItemPresentationProfile> BatchProfile;
  struct MaterialUniforms
  {
    glm::vec4 Color{1.f};
    glm::vec3 Emissive{0.f};
    float Metallic{0.f}, Roughness{1.f};
  };
  std::optional<MaterialUniforms> BatchMaterial;
  struct Buffer
  {
    Buffer() = default;
    Buffer(const Buffer &) = delete;
    Buffer &operator=(const Buffer &) = delete;
    Buffer(Buffer &&other) noexcept;
    ~Buffer();
    unsigned Vao{0}, Vbo{0}, Ebo{0};
  };
  uint64_t GeometryGeneration{}, DrawSerial{};
  struct Uploaded
  {
    std::shared_ptr<const ItemRenderAsset> Asset;
    Buffer GeometryBuffer;
    std::vector<size_t> IndexByteOffsets;
    size_t VertexBytes{}, IndexBytes{};
    uint64_t LastUse{};
  };
  std::unordered_map<const ItemRenderAsset *, Uploaded> Geometry;
  std::shared_ptr<UShaderProgram> Shader;
};
/// Only scopes a contiguous queue owned by this renderer. Other renderers may
/// share the shader, so parameter caches never survive this scope.
class UItemSurfaceBatchScope
{
public:
  explicit UItemSurfaceBatchScope(ItemSurfaceRenderer &renderer);
  ~UItemSurfaceBatchScope();
  UItemSurfaceBatchScope(const UItemSurfaceBatchScope &) = delete;
  UItemSurfaceBatchScope &operator=(const UItemSurfaceBatchScope &) = delete;

private:
  ItemSurfaceRenderer &Renderer;
};
} // namespace cutum

#endif
