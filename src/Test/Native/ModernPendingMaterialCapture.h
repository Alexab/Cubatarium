#pragma once

#include "Items/ItemRenderAsset.h"
#include "Items/ItemSurfaceFieldObservation.h"
#include "Test/Native/FpArmMaterialReadback.h"
#include "Test/Native/ModernPendingSourceGate.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>
#include <nlohmann/json.hpp>

namespace cutum
{
/// R1 only: one borrowed selected-item observer, three ordinary source issues,
/// and one source-sized scratch reused for GPU bytes, D24, RGBA and all mips.
/// No model, world, provider, worker or result owner is retained here.
class NativeModernPendingMaterialCapture
{
public:
  using Json = nlohmann::json;
  static constexpr size_t SourcePrimitives = 3;
  static constexpr int SourceTextureWidth = 256, SourceTextureHeight = 256;

  static std::unique_ptr<NativeModernPendingMaterialCapture>
  Create(const std::filesystem::path &folder, uint64_t instance,
         glm::ivec3 cell, const Json &request = Json::object())
  {
    if (!instance || !std::filesystem::is_directory(folder))
      throw std::runtime_error("Modern pending capture needs its existing owned folder and item UID");
    auto capture = std::unique_ptr<NativeModernPendingMaterialCapture>(
        new NativeModernPendingMaterialCapture(folder, instance, cell));
    capture->Request = request;
    return capture;
  }

  /// Called after the WindowManager resets Frame and sets its actual sequence.
  /// Context must contain root-owned camera and the original visit identity.
  void PrepareFrame(ItemSurfaceFieldObservation &observation, Json context)
  {
    if (Recording)
      Refuse("Modern item ended a frame without all three ordinary issues", {});
    if (observation.ItemInstance != Instance || observation.Cell != Cell)
      Refuse("Modern optical owner differs from the selected observation identity", {});
    Observation = &observation;
    Context = std::move(context);
    observation.Optical = &Observer;
    observation.Frame.Optical = &Observer;
  }

  bool HasPending() const noexcept { return !Pending.is_null(); }
  bool HasCurrent() const noexcept { return !Current.is_null(); }
  bool Complete() const noexcept { return HasPending() && HasCurrent(); }
  void ReleaseScratch() { std::vector<float>{}.swap(Scratch); }

  Json Serialize(ItemSurfaceFieldPhase phase) const
  {
    return phase == ItemSurfaceFieldPhase::Pending ? Pending : Current;
  }
  Json Serialize() const
  {
    return {{"schema", "modern-pending-material-summary.v1"},
            {"item_instance", Instance}, {"cell", I3(Cell)},
            {"pending_captured", HasPending()}, {"current_captured", HasCurrent()},
            {"pending", Pending}, {"current", Current}, {"failure", Failure},
            {"request", Request}, {"peak_scratch_bytes", PeakScratchBytes},
            {"source_gate", SourceGateSummary()},
            {"scratch_retained_bytes", Scratch.capacity() * sizeof(float)},
            {"owner_inline_bytes", sizeof(*this)},
            {"scope", "controlled R1 ordinary material optical pair; no historical exact-frame reconstruction"}};
  }

private:
  std::filesystem::path Folder;
  uint64_t Instance{};
  glm::ivec3 Cell{};
  ItemSurfaceFieldObservation *Observation{};
  Json Request, Context, Pending, Current, Failure, Frame, Stages, Issues, Geometry, Texture;
  std::vector<float> Scratch;
  size_t PeakScratchBytes{}, BeforeCount{}, AfterCount{};
  int Width{}, Height{};
  unsigned TextureName{};
  bool Recording{};
  ItemSurfaceFieldPhase Phase{ItemSurfaceFieldPhase::Pending};
  ItemSurfaceFieldOpticalObserver Observer;
  std::array<modern_pending_source_gate::Result, 2> SourceDecisions{};
  std::array<uint64_t, 2> SourceDecisionFrames{}, SourceEvaluations{}, SourceRejections{};
  std::array<bool, 2> SourceProfileSupported{};

  NativeModernPendingMaterialCapture(std::filesystem::path folder,
                                     uint64_t instance, glm::ivec3 cell)
      : Folder(std::move(folder)), Instance(instance), Cell(cell)
  {
    Observer.Context = this;
    Observer.Eligible = [](void *owner, ItemSurfaceFieldPhase phase,
                           const SceneLightSample &, glm::ivec3,
                           const ItemSurfaceFieldFrame &frame)
    { return static_cast<NativeModernPendingMaterialCapture *>(owner)->Eligible(phase, frame); };
    Observer.Record = [](void *owner, ItemSurfaceOpticalStage stage,
                         const ItemSurfaceFieldFrame &frame,
                         const ItemSurfaceOpticalIssue &issue)
    { static_cast<NativeModernPendingMaterialCapture *>(owner)->Record(stage, frame, issue); };
  }

  bool Eligible(ItemSurfaceFieldPhase phase, const ItemSurfaceFieldFrame &frame)
  {
    if (!Context.value("eligible_inspection", false) || !Context.contains("visit") ||
        !Context.contains("camera") || !frame.BodyInputsRecorded ||
        !frame.OnSupport || frame.Flying || frame.Carried ||
        !std::isfinite(frame.BodyAge) || !std::isfinite(frame.GroundScale) ||
        frame.GroundScale <= 0.f)
      return false;
    const bool wanted = phase == ItemSurfaceFieldPhase::Pending ? !HasPending() :
        HasPending() && !HasCurrent() && Context.at("camera") == Pending.at("camera");
    if (!wanted || !Request.value("require_source_gate", false)) return wanted;
    return SourceEligible(phase, frame);
  }

  bool SourceEligible(ItemSurfaceFieldPhase phase, const ItemSurfaceFieldFrame &frame)
  {
    namespace gate = modern_pending_source_gate;
    const size_t index = phase == ItemSurfaceFieldPhase::Pending ? 0 : 1;
    if (SourceDecisionFrames[index] == frame.RenderedFrameSequence && frame.RenderedFrameSequence)
      return SourceProfileSupported[index] && SourceDecisions[index].ValidInputs &&
             SourceDecisions[index].RawColorDomainSupported && SourceDecisions[index].EligibleGeometry;
    SourceDecisionFrames[index] = frame.RenderedFrameSequence;
    ++SourceEvaluations[index];
    SourceDecisions[index] = {};
    SourceProfileSupported[index] = false;
    try
    {
      const auto &camera = Context.at("camera");
      gate::Input input;
      const auto raw = [](glm::vec3 value) -> gate::Vec3 { return {value.x, value.y, value.z}; };
      input.BodyPosition = raw(frame.BodyPosition);
      input.BodyVelocity = raw(frame.BodyVelocity);
      input.PhysicalSize = raw(frame.PhysicalSize);
      input.Age = frame.BodyAge; input.GroundScale = frame.GroundScale;
      input.OnSupport = frame.OnSupport; input.Flying = frame.Flying; input.Carried = frame.Carried;
      input.CameraPosition = camera.at("position").get<gate::Vec3>();
      input.CameraFront = camera.at("front").get<gate::Vec3>();
      input.WorldUp = camera.at("world_up").get<gate::Vec3>();
      input.FovDegrees = camera.at("fov_deg").get<double>();
      input.NearPlane = camera.at("near_plane").get<double>();
      input.FarPlane = camera.at("far_plane").get<double>();
      input.AspectRatio = camera.at("aspect_ratio").get<double>();
      input.Viewport = camera.at("viewport").get<std::array<int, 4>>();
      input.DayFactor = frame.DayFactor; input.MoonFactor = frame.MoonFactor;
      input.SkyAttenuation = frame.SkyAttenuation; input.Precipitation = frame.Precipitation;
      input.MinAmbient = frame.MinAmbient;
      const double horizontal = std::hypot(input.CameraPosition[0] - input.BodyPosition[0],
                                           input.CameraPosition[2] - input.BodyPosition[2]);
      // The pinned source UV/mip proof gives red >= .093. At the original
      // ambient and any finite scene inputs with nonnegative MinAmbient,
      // sky15/block0 yields source red >=5 versus zero-gain0 (unchanged +/-2).
      // The original horizontal fog domain must be exactly zero here.
      SourceProfileSupported[index] = frame.FogEnabled && frame.FogHorizontal &&
          std::isfinite(frame.FogStart) && frame.FogStart >= 16 &&
          std::isfinite(frame.FogEnd) && frame.FogEnd > frame.FogStart &&
          std::isfinite(frame.FogDensity) && frame.FogDensity > 0 && horizontal < 16 &&
          std::isfinite(frame.ProfileAmbient) &&
          std::abs(double(frame.ProfileAmbient) - .65) <= 16 * gate::UnitRoundoff;
      SourceDecisions[index] = gate::EvaluateGeometry(input);
    }
    catch (const Json::exception &)
    {
      // An unsupported QA input stays ineligible. Ordinary draws continue.
    }
    const auto &result = SourceDecisions[index];
    const bool eligible = SourceProfileSupported[index] && result.ValidInputs &&
                          result.RawColorDomainSupported && result.EligibleGeometry;
    if (!eligible) ++SourceRejections[index];
    return eligible;
  }

  Json SourceDecision(size_t index) const
  {
    const auto &value = SourceDecisions[index];
    Json candidate;
    if (value.FirstGeometryCandidate)
    {
      const auto &point = *value.FirstGeometryCandidate;
      candidate = {{"pixel", point.Pixel}, {"primitive", point.Primitive}, {"triangle", point.Triangle},
        {"depth_interval", {point.Near, point.Far}}, {"depth_arithmetic_budget", point.DepthArithmeticBudget},
        {"floor_interval", {point.FloorNear, point.FloorFar}}};
    }
    return {{"rendered_frame_sequence", SourceDecisionFrames[index]},
      {"valid_inputs", value.ValidInputs}, {"source_profile_supported", SourceProfileSupported[index]},
      {"color_domain_supported", value.RawColorDomainSupported},
      {"eligible_geometry", value.EligibleGeometry}, {"refusal", int(value.Reason)},
      {"potential_item_pixels", value.PotentialItemPixels}, {"unique_interior_depth", value.UniqueInteriorDepth},
      {"floor_separated", value.FloorSeparated}, {"first_geometry_candidate", candidate},
      {"role", "source-only admission; independent offline RGB-width selector chooses the final material probe"}};
  }

  Json SourceGateSummary() const
  {
    return {{"schema", "modern-pending-source-selection.v1"},
      {"enabled", Request.value("require_source_gate", false)},
      {"phase_evaluations", SourceEvaluations}, {"phase_rejections", SourceRejections},
      {"last_phase_decisions", {SourceDecision(0), SourceDecision(1)}},
      {"input_bytes", sizeof(modern_pending_source_gate::Input)},
      {"result_bytes", sizeof(modern_pending_source_gate::Result)},
      {"retained_results", SourceDecisions.size()}, {"readback_inputs", 0}};
  }

  static Json V3(glm::vec3 value) { return {value.x, value.y, value.z}; }
  static Json V2(glm::vec2 value) { return {value.x, value.y}; }
  static Json I3(glm::ivec3 value) { return {value.x, value.y, value.z}; }
  static Json V4(glm::vec4 value) { return {value.x, value.y, value.z, value.w}; }
  static Json M(const glm::mat4 &value)
  {
    auto array = Json::array();
    for (int col = 0; col < 4; ++col)
      for (int row = 0; row < 4; ++row) array.push_back(value[col][row]);
    return array;
  }
  std::string Prefix() const
  { return Phase == ItemSurfaceFieldPhase::Pending ? "modern_pending.pending" : "modern_pending.current"; }
  [[noreturn]] void Refuse(const char *reason, const Json &receipt)
  {
    Failure = {{"reason", reason}, {"receipt", receipt}, {"context", Context},
               {"before_count", BeforeCount}, {"after_count", AfterCount}};
#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
    (void)WriteExclusiveFpDepthJson(Folder / "modern_pending.capture-refusal.json", Failure);
#endif
    throw std::runtime_error(reason);
  }

#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
  static uint64_t Hash(const void *data, size_t bytes, uint64_t hash = 14695981039346656037ull)
  {
    const auto *begin = static_cast<const unsigned char *>(data);
    for (size_t i = 0; i < bytes; ++i) { hash ^= begin[i]; hash *= 1099511628211ull; }
    return hash;
  }
  static Json State()
  {
    const auto integer = [](GLenum field) { GLint value{}; glGetIntegerv(field, &value); return value; };
    const auto enabled = [](GLenum field) { return glIsEnabled(field) == GL_TRUE; };
    GLboolean mask[4]{}, write{};
    GLint viewport[4]{}, polygon[2]{}, depthBits{}, depthType{};
    GLint colorBits[4]{}, colorType{}, colorEncoding{};
    GLfloat range[2]{}, clear{};
    glGetIntegerv(GL_VIEWPORT, viewport);
    glGetIntegerv(GL_POLYGON_MODE, polygon);
    glGetBooleanv(GL_COLOR_WRITEMASK, mask);
    glGetBooleanv(GL_DEPTH_WRITEMASK, &write);
    glGetFloatv(GL_DEPTH_RANGE, range);
    glGetFloatv(GL_DEPTH_CLEAR_VALUE, &clear);
    const auto draw = integer(GL_DRAW_FRAMEBUFFER_BINDING);
    const auto attachment = draw == 0 ? GL_DEPTH : GL_DEPTH_ATTACHMENT;
    glGetFramebufferAttachmentParameteriv(GL_DRAW_FRAMEBUFFER, attachment,
        GL_FRAMEBUFFER_ATTACHMENT_DEPTH_SIZE, &depthBits);
    glGetFramebufferAttachmentParameteriv(GL_DRAW_FRAMEBUFFER, attachment,
        GL_FRAMEBUFFER_ATTACHMENT_COMPONENT_TYPE, &depthType);
    const auto colorAttachment = draw == 0 ? GL_BACK_LEFT : GL_COLOR_ATTACHMENT0;
    constexpr std::array<GLenum, 4> colorFields{GL_FRAMEBUFFER_ATTACHMENT_RED_SIZE,
        GL_FRAMEBUFFER_ATTACHMENT_GREEN_SIZE, GL_FRAMEBUFFER_ATTACHMENT_BLUE_SIZE,
        GL_FRAMEBUFFER_ATTACHMENT_ALPHA_SIZE};
    for (size_t i = 0; i < colorFields.size(); ++i)
      glGetFramebufferAttachmentParameteriv(GL_DRAW_FRAMEBUFFER, colorAttachment, colorFields[i], &colorBits[i]);
    glGetFramebufferAttachmentParameteriv(GL_DRAW_FRAMEBUFFER, colorAttachment,
        GL_FRAMEBUFFER_ATTACHMENT_COMPONENT_TYPE, &colorType);
    glGetFramebufferAttachmentParameteriv(GL_DRAW_FRAMEBUFFER, colorAttachment,
        GL_FRAMEBUFFER_ATTACHMENT_COLOR_ENCODING, &colorEncoding);
    return {{"program", integer(GL_CURRENT_PROGRAM)}, {"vertex_array", integer(GL_VERTEX_ARRAY_BINDING)},
      {"draw_framebuffer", draw}, {"read_framebuffer", integer(GL_READ_FRAMEBUFFER_BINDING)},
      {"read_buffer", integer(GL_READ_BUFFER)}, {"draw_buffer0", integer(GL_DRAW_BUFFER0)},
      {"color_bits", {colorBits[0], colorBits[1], colorBits[2], colorBits[3]}},
      {"color_component_type", colorType}, {"color_encoding", colorEncoding},
      {"viewport", {viewport[0], viewport[1], viewport[2], viewport[3]}},
      {"depth_test", enabled(GL_DEPTH_TEST)}, {"depth_write", write == GL_TRUE},
      {"depth_func", integer(GL_DEPTH_FUNC)}, {"depth_bits", depthBits}, {"depth_component_type", depthType},
      {"depth_range", {range[0], range[1]}}, {"clear_depth", clear},
      {"face_cull", enabled(GL_CULL_FACE)}, {"cull_face_mode", integer(GL_CULL_FACE_MODE)},
      {"front_face", integer(GL_FRONT_FACE)}, {"polygon_mode", polygon[0]},
      {"blend", enabled(GL_BLEND)}, {"blend_equation_rgb", integer(GL_BLEND_EQUATION_RGB)},
      {"blend_equation_alpha", integer(GL_BLEND_EQUATION_ALPHA)},
      {"blend_src_rgb", integer(GL_BLEND_SRC_RGB)}, {"blend_dst_rgb", integer(GL_BLEND_DST_RGB)},
      {"blend_src_alpha", integer(GL_BLEND_SRC_ALPHA)}, {"blend_dst_alpha", integer(GL_BLEND_DST_ALPHA)},
      {"stencil", enabled(GL_STENCIL_TEST)}, {"stencil_func", integer(GL_STENCIL_FUNC)},
      {"stencil_ref", integer(GL_STENCIL_REF)}, {"stencil_value_mask", integer(GL_STENCIL_VALUE_MASK)},
      {"stencil_write_mask", integer(GL_STENCIL_WRITEMASK)},
      {"stencil_fail", integer(GL_STENCIL_FAIL)}, {"stencil_depth_fail", integer(GL_STENCIL_PASS_DEPTH_FAIL)},
      {"stencil_depth_pass", integer(GL_STENCIL_PASS_DEPTH_PASS)},
      {"stencil_back_func", integer(GL_STENCIL_BACK_FUNC)}, {"stencil_back_ref", integer(GL_STENCIL_BACK_REF)},
      {"stencil_back_value_mask", integer(GL_STENCIL_BACK_VALUE_MASK)},
      {"stencil_back_write_mask", integer(GL_STENCIL_BACK_WRITEMASK)},
      {"stencil_back_fail", integer(GL_STENCIL_BACK_FAIL)},
      {"stencil_back_depth_fail", integer(GL_STENCIL_BACK_PASS_DEPTH_FAIL)},
      {"stencil_back_depth_pass", integer(GL_STENCIL_BACK_PASS_DEPTH_PASS)},
      {"scissor", enabled(GL_SCISSOR_TEST)}, {"depth_clamp", enabled(GL_DEPTH_CLAMP)},
      {"polygon_offset", enabled(GL_POLYGON_OFFSET_FILL)}, {"rasterizer_discard", enabled(GL_RASTERIZER_DISCARD)},
      {"color_mask", {mask[0] == GL_TRUE, mask[1] == GL_TRUE, mask[2] == GL_TRUE, mask[3] == GL_TRUE}},
      {"framebuffer_srgb", enabled(GL_FRAMEBUFFER_SRGB)}, {"dither", enabled(GL_DITHER)},
      {"gl_subpixel_bits", integer(GL_SUBPIXEL_BITS)}, {"context_profile_mask", integer(GL_CONTEXT_PROFILE_MASK)},
      {"multisample", enabled(GL_MULTISAMPLE)}, {"sample_alpha_to_coverage", enabled(GL_SAMPLE_ALPHA_TO_COVERAGE)},
      {"sample_coverage", enabled(GL_SAMPLE_COVERAGE)}, {"samples", integer(GL_SAMPLES)},
      {"sample_buffers", integer(GL_SAMPLE_BUFFERS)}};
  }

  /// Same typed PACK/PBO/framebuffer/texture restoration as the existing arm
  /// helper, extended only with the actual finite source mip level.
  static FpArmTransferReceipt ReadMip(GLuint texture, int level, int width,
                                     int height, void *pixels, size_t capacity, GLint &format)
  {
    FpArmTransferReceipt receipt;
    receipt.Prior = ReadFpDepthGlErrors();
    if (!receipt.Prior.Clear()) return receipt;
    receipt.Before = SnapshotFpArmTransferState(); receipt.BeforeObserved = true;
    receipt.Snapshot = ReadFpDepthGlErrors();
    if (!receipt.Snapshot.Clear() || !pixels || width <= 0 || height <= 0 ||
        size_t(width) > std::numeric_limits<size_t>::max() / 4 ||
        size_t(height) > std::numeric_limits<size_t>::max() / (size_t(width) * 4) ||
        capacity < size_t(width) * size_t(height) * 4) return receipt;
    receipt.TargetMatches = texture != 0;
    if (!receipt.TargetMatches) return receipt;
    {
      struct Restore
      {
        FpArmTransferReceipt &Receipt;
        ~Restore()
        {
          Receipt.RestoreAttempted = true;
          glActiveTexture(GL_TEXTURE0);
          glBindTexture(GL_TEXTURE_2D, GLuint(Receipt.Before.Unit0Texture));
          glActiveTexture(GLenum(Receipt.Before.ActiveTexture));
          for (size_t i = 0; i < FpDepthPackFields.size(); ++i)
            glPixelStorei(FpDepthPackFields[i], Receipt.Before.Transfer.Pack[i]);
          glBindBuffer(GL_PIXEL_PACK_BUFFER, GLuint(Receipt.Before.Transfer.PixelPackBuffer));
          glBindFramebuffer(GL_READ_FRAMEBUFFER, GLuint(Receipt.Before.Transfer.ReadFramebuffer));
          glReadBuffer(GLenum(Receipt.Before.ReadBuffer));
          Receipt.Restore = ReadFpDepthGlErrors();
        }
      } restore{receipt};
      receipt.SetupAttempted = true;
      glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
      for (size_t i = 0; i < FpDepthPackFields.size(); ++i) glPixelStorei(FpDepthPackFields[i], FpDepthClientPack[i]);
      glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D, texture);
      GLint actualWidth{}, actualHeight{};
      glGetTexLevelParameteriv(GL_TEXTURE_2D, level, GL_TEXTURE_WIDTH, &actualWidth);
      glGetTexLevelParameteriv(GL_TEXTURE_2D, level, GL_TEXTURE_HEIGHT, &actualHeight);
      glGetTexLevelParameteriv(GL_TEXTURE_2D, level, GL_TEXTURE_INTERNAL_FORMAT, &format);
      receipt.TextureExtentMatches = actualWidth == width && actualHeight == height;
      receipt.Setup = ReadFpDepthGlErrors();
      if (receipt.Setup.Clear() && receipt.TextureExtentMatches)
      {
        receipt.ReadAttempted = true;
        glGetTexImage(GL_TEXTURE_2D, level, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
        receipt.Read = ReadFpDepthGlErrors();
      }
    }
    receipt.After = SnapshotFpArmTransferState(); receipt.AfterObserved = true;
    receipt.PostSnapshot = ReadFpDepthGlErrors();
    return receipt;
  }
#endif

  static Json Uniforms(const ItemSurfaceFieldPrimitive &draw)
  {
    return {{"primitive", draw.Primitive}, {"node", draw.Node}, {"material", draw.Material},
      {"index_count", draw.Indices}, {"program", draw.Program}, {"texture", draw.Texture},
      {"uniforms_present", draw.UniformsPresent}, {"uModel", M(draw.Model)}, {"uMvp", M(draw.Mvp)},
      {"uCamera", V3(draw.Camera)}, {"uLightDirection", V3(draw.LightDirection)},
      {"uFogColor", V3(draw.FogColor)}, {"uEmissive", V3(draw.Emissive)}, {"uColor", V4(draw.Color)},
      {"uLightIntensity", draw.UniformGain}, {"uAmbient", draw.Ambient}, {"uFog", draw.Fog},
      {"uMetallic", draw.Metallic}, {"uRoughness", draw.Roughness},
      {"uInspectionMode", draw.InspectionMode}, {"uAlbedo", draw.AlbedoUnit},
      {"active_texture_unit", draw.ActiveTextureUnit}};
  }

#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
  void Start(const ItemSurfaceFieldFrame &frame, const ItemSurfaceOpticalIssue &issue,
             const Json &state)
  {
    const unsigned endian = 1;
    if (*reinterpret_cast<const unsigned char *>(&endian) != 1 || sizeof(float) != 4 ||
        !std::numeric_limits<float>::is_iec559 || sizeof(unsigned) != 4 || !issue.Asset ||
        issue.Asset->Primitives.size() != SourcePrimitives || issue.PrimitiveCount != SourcePrimitives ||
        issue.Ordinal != 0 || !frame.RenderedFrameSequence || !frame.BodyInputsRecorded ||
        frame.Admissions != 1 || frame.MatchingRequests != 1 || frame.SampleCell != Cell)
      Refuse("Unsupported modern selected source issue shape", state);
    Phase = frame.OwnSample.IsReady() ? ItemSurfaceFieldPhase::Current : ItemSurfaceFieldPhase::Pending;
    if (!Observation || Observation->Phase(frame.OwnSample, frame.SampleCell) != Phase)
      Refuse("Modern optical issue has no ordinary selected field phase", state);
    if (!Eligible(Phase, frame)) Refuse("Modern optical issue is outside its original inspection gate", state);
    if (Phase == ItemSurfaceFieldPhase::Current &&
        (frame.WorldEpoch != Pending.at("world_epoch").get<uint64_t>() ||
         frame.BodyId != Pending.at("body_id").get<int>() ||
         frame.OwnSample.field_incarnation != Pending.at("own_sample").at("field_incarnation").get<uint64_t>() ||
         frame.RenderedFrameSequence <= Pending.at("rendered_frame_sequence").get<uint64_t>()))
      Refuse("Modern current optical issue does not follow the same pending body/field", state);
    const auto viewport = state.at("viewport").get<std::array<int, 4>>();
    Width = viewport[2]; Height = viewport[3];
    if (viewport[0] || viewport[1] || Width <= 0 || Height <= 0 ||
        Context.at("camera").at("viewport") != state.at("viewport"))
      Refuse("Modern optical viewport differs from its raw camera", state);
    const size_t width = size_t(Width), height = size_t(Height);
    if (width > std::numeric_limits<size_t>::max() / 4 ||
        height > std::numeric_limits<size_t>::max() / (width * 4))
      Refuse("Modern optical framebuffer extent overflows", state);
    const auto bytes = std::max({width * height * 4, issue.VertexBytes, issue.IndexBytes,
                                 size_t(SourceTextureWidth) * SourceTextureHeight * 4});
    if (bytes > std::numeric_limits<size_t>::max() - 3)
      Refuse("Modern optical scratch extent overflows", state);
    Scratch.resize((bytes + 3) / 4);
    PeakScratchBytes = std::max(PeakScratchBytes, Scratch.capacity() * sizeof(float));
    Frame = {{"schema", "modern-pending-material-frame.v1"},
      {"phase", Phase == ItemSurfaceFieldPhase::Pending ? "pending" : "current"},
      {"item_instance", Instance}, {"body_id", frame.BodyId}, {"world_epoch", frame.WorldEpoch},
      {"streaming_frame_epoch", frame.StreamingFrameEpoch}, {"rendered_frame_sequence", frame.RenderedFrameSequence},
      {"asset_path", frame.ModelPath.generic_string()}, {"camera", Context.at("camera")}, {"visit", Context.at("visit")},
      {"body", {{"position", V3(frame.BodyPosition)}, {"age", frame.BodyAge}, {"velocity", V3(frame.BodyVelocity)},
                 {"on_support", frame.OnSupport}, {"flying", frame.Flying}, {"carried", frame.Carried},
                 {"ground_scale", frame.GroundScale}, {"physical_size", V3(frame.PhysicalSize)}}},
      {"own_sample", {{"cell", I3(frame.SampleCell)}, {"sample_position", V3(frame.SamplePosition)},
        {"physical", frame.Physical}, {"rounded_cell_solid", frame.RoundedCellSolid},
        {"state", int(frame.OwnSample.state)}, {"ready", frame.OwnSample.IsReady()},
        {"packed", frame.OwnSample.packed ? Json(int(*frame.OwnSample.packed)) : Json{}},
        {"field_incarnation", frame.OwnSample.field_incarnation}, {"field_revision", frame.OwnSample.field_revision}}},
      {"presentation", {{"source", frame.OwnSampleUsed ? "current_own_sample" : "provisional_queue_light"},
        {"sky_block", V2(frame.PresentationPair)}, {"cpu_gain", frame.CpuGain}}},
      {"environment", {{"day_night_factor", frame.DayFactor}, {"moon_night_factor", frame.MoonFactor},
        {"weather_sky_attenuation", frame.SkyAttenuation}, {"precipitation_intensity", frame.Precipitation}, {"min_ambient", frame.MinAmbient}}},
      {"render_inputs", {{"camera", V3(frame.ProfileCamera)}, {"light_direction", V3(frame.ProfileLightDirection)},
        {"fog_color", V3(frame.ProfileFogColor)}, {"ambient", frame.ProfileAmbient}, {"fog_enabled", frame.FogEnabled},
        {"fog_horizontal", frame.FogHorizontal}, {"fog_start", frame.FogStart}, {"fog_end", frame.FogEnd}, {"fog_density", frame.FogDensity}}},
      {"admissions", frame.Admissions}, {"matching_requests", frame.MatchingRequests}};
    if (Request.value("require_source_gate", false))
      Frame["source_selection"] = SourceDecision(Phase == ItemSurfaceFieldPhase::Pending ? 0 : 1);
    Stages = Json::array(); Issues = Json::array(); Geometry = Json{}; Texture = Json{};
    BeforeCount = AfterCount = 0; TextureName = 0; Recording = true;
  }

  void ValidateDepthState(const Json &state)
  {
    if (!(state.at("context_profile_mask").get<int>() & GL_CONTEXT_CORE_PROFILE_BIT) ||
        state.at("gl_subpixel_bits").get<int>() < 4 ||
        state.at("depth_bits") != 24 || state.at("depth_component_type") != GL_UNSIGNED_NORMALIZED ||
        state.at("samples") != 0 || state.at("sample_buffers") != 0 ||
        state.at("depth_range") != Json::array({0.f, 1.f}) || state.at("clear_depth") != 1.f ||
        state.at("depth_func") != GL_LESS || !state.at("depth_test").get<bool>() ||
        !state.at("depth_write").get<bool>() || state.at("polygon_mode") != GL_FILL ||
        state.at("scissor").get<bool>() || state.at("stencil").get<bool>() ||
        state.at("depth_clamp").get<bool>() || state.at("polygon_offset").get<bool>() ||
        state.at("rasterizer_discard").get<bool>() ||
        state.at("draw_framebuffer") != state.at("read_framebuffer"))
      Refuse("Unsupported modern selected single-sample D24 profile", state);
  }

  void ReadGeometry(const ItemSurfaceOpticalIssue &issue)
  {
    GLint vao{}, vbo{}, ebo{}, copy{};
    glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &vao);
    glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &vbo);
    glGetIntegerv(GL_ELEMENT_ARRAY_BUFFER_BINDING, &ebo);
    glGetIntegerv(GL_COPY_READ_BUFFER_BINDING, &copy);
    auto attributes = Json::array();
    for (GLuint a = 0; a < 3; ++a)
    {
      GLint enabled{}, width{}, type{}, stride{}, normalized{}, integer{}, buffer{}, divisor{};
      void *offset{};
      glGetVertexAttribiv(a, GL_VERTEX_ATTRIB_ARRAY_ENABLED, &enabled);
      glGetVertexAttribiv(a, GL_VERTEX_ATTRIB_ARRAY_SIZE, &width);
      glGetVertexAttribiv(a, GL_VERTEX_ATTRIB_ARRAY_TYPE, &type);
      glGetVertexAttribiv(a, GL_VERTEX_ATTRIB_ARRAY_STRIDE, &stride);
      glGetVertexAttribiv(a, GL_VERTEX_ATTRIB_ARRAY_NORMALIZED, &normalized);
      glGetVertexAttribiv(a, GL_VERTEX_ATTRIB_ARRAY_INTEGER, &integer);
      glGetVertexAttribiv(a, GL_VERTEX_ATTRIB_ARRAY_BUFFER_BINDING, &buffer);
      glGetVertexAttribiv(a, GL_VERTEX_ATTRIB_ARRAY_DIVISOR, &divisor);
      glGetVertexAttribPointerv(a, GL_VERTEX_ATTRIB_ARRAY_POINTER, &offset);
      attributes.push_back({{"index", a}, {"enabled", enabled != 0}, {"width", width}, {"type", type},
        {"stride", stride}, {"normalized", normalized != 0}, {"integer", integer != 0},
        {"buffer", buffer}, {"offset", reinterpret_cast<uintptr_t>(offset)}, {"divisor", divisor}});
    }
    uint64_t sourceVertices = 14695981039346656037ull, sourceIndices = sourceVertices;
    size_t vertices = 0, indices = 0;
    for (const auto &primitive : issue.Asset->Primitives)
    {
      sourceVertices = Hash(primitive.Vertices.data(), primitive.Vertices.size() * sizeof(float), sourceVertices);
      const size_t base = vertices / (8 * sizeof(float));
      for (unsigned index : primitive.Indices)
      {
        if (base > std::numeric_limits<unsigned>::max() - index)
          Refuse("Modern source index rebase overflows", {});
        const unsigned actual = unsigned(base) + index;
        sourceIndices = Hash(&actual, sizeof(actual), sourceIndices);
      }
      vertices += primitive.Vertices.size() * sizeof(float);
      indices += primitive.Indices.size() * sizeof(unsigned);
    }
    if (vertices != issue.VertexBytes || indices != issue.IndexBytes ||
        std::max(vertices, indices) > Scratch.size() * sizeof(float) ||
        std::max(vertices, indices) > size_t(std::numeric_limits<GLsizeiptr>::max()))
      Refuse("Modern GPU source extent differs from the uploaded source", {});
    GLint64 actualVertexBytes{}, actualIndexBytes{};
    uint64_t gpuVertices{}, gpuIndices{};
    {
      struct Restore { GLint Buffer; ~Restore() { glBindBuffer(GL_COPY_READ_BUFFER, GLuint(Buffer)); } } restore{copy};
      glBindBuffer(GL_COPY_READ_BUFFER, issue.Vbo);
      glGetBufferParameteri64v(GL_COPY_READ_BUFFER, GL_BUFFER_SIZE, &actualVertexBytes);
      if (actualVertexBytes != GLint64(vertices)) Refuse("Modern actual VBO extent mismatch", {});
      glGetBufferSubData(GL_COPY_READ_BUFFER, 0, GLsizeiptr(vertices), Scratch.data());
      gpuVertices = Hash(Scratch.data(), vertices);
      glBindBuffer(GL_COPY_READ_BUFFER, issue.Ebo);
      glGetBufferParameteri64v(GL_COPY_READ_BUFFER, GL_BUFFER_SIZE, &actualIndexBytes);
      if (actualIndexBytes != GLint64(indices)) Refuse("Modern actual EBO extent mismatch", {});
      glGetBufferSubData(GL_COPY_READ_BUFFER, 0, GLsizeiptr(indices), Scratch.data());
      gpuIndices = Hash(Scratch.data(), indices);
    }
    GLint afterCopy{}, afterArray{}, afterVao{};
    glGetIntegerv(GL_COPY_READ_BUFFER_BINDING, &afterCopy);
    glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &afterArray);
    glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &afterVao);
    Geometry = {{"vao", vao}, {"vbo", issue.Vbo}, {"ebo", ebo}, {"vertex_bytes", actualVertexBytes},
      {"index_bytes", actualIndexBytes}, {"attributes", attributes}, {"source_vertex_fnv1a64", sourceVertices},
      {"source_index_fnv1a64", sourceIndices}, {"gpu_vertex_fnv1a64", gpuVertices}, {"gpu_index_fnv1a64", gpuIndices},
      {"copy_read_binding_before", copy}, {"copy_read_binding_after", afterCopy},
      {"array_binding_before", vbo}, {"array_binding_after", afterArray},
      {"vao_before", vao}, {"vao_after", afterVao},
      {"membership", sourceVertices == gpuVertices && sourceIndices == gpuIndices}};
    if (GLuint(vao) != issue.Vao || GLuint(ebo) != issue.Ebo || copy != afterCopy ||
        vbo != afterArray || vao != afterVao || sourceVertices != gpuVertices || sourceIndices != gpuIndices)
      Refuse("Modern actual GPU source membership or buffer restoration differs", Geometry);
  }

  void ReadDepth(bool before, const Json &state)
  {
    const auto prior = ReadFpDepthGlErrors();
    if (!prior.Clear()) Refuse("Modern capture has preceding GL errors", FpDepthErrorsJson(prior));
    const auto receipt = ReadFpToolDepth(state.at("draw_framebuffer").get<GLuint>(), 0, 0, Width, Height, Scratch.data());
    const auto count = size_t(Width) * size_t(Height);
    if (!receipt.Accepted() || !std::all_of(Scratch.begin(), Scratch.begin() + count,
          [](float v) { return std::isfinite(v) && v >= 0.f && v <= 1.f; }))
      Refuse("Modern selected item D24 transfer refused", FpDepthReadbackJson(receipt));
    const auto filename = Prefix() + (before ? ".before.depth-f32" : ".after.depth-f32");
    if (!WriteExclusiveFpArmBytes(Folder / filename, Scratch.data(), count * sizeof(float)))
      Refuse("Cannot write fresh modern selected D24", {});
    Stages.push_back({{"stage", before ? "before" : "after"}, {"file", filename},
      {"format", "f32-le-bottom-up"}, {"bytes", count * sizeof(float)},
      {"width", Width}, {"height", Height}, {"state", state},
      {"readback", FpDepthReadbackJson(receipt)}});
  }

  void ReadColorAndTexture(const ItemSurfaceFieldFrame &frame, const Json &state)
  {
    const auto capacity = Scratch.size() * sizeof(float), bytes = size_t(Width) * size_t(Height) * 4;
    const auto color = ReadFpArmRgba(state.at("draw_framebuffer").get<GLuint>(), Width, Height, Scratch.data(), capacity);
    const auto file = Prefix() + ".after.rgba8";
    Frame["rgba"] = {{"file", file}, {"format", "rgba8-bottom-up"}, {"width", Width}, {"height", Height},
                     {"bytes", bytes}, {"readback", FpArmTransferJson(color)}};
    if (!color.Accepted() || !WriteExclusiveFpArmBytes(Folder / file, Scratch.data(), bytes))
      Refuse("Modern selected item RGBA transfer refused", Frame["rgba"]);
    Texture["levels"] = Json::array();
    size_t total = 0;
    for (int level = 0, width = SourceTextureWidth, height = SourceTextureHeight;; ++level)
    {
      GLint format{};
      const auto transfer = ReadMip(TextureName, level, width, height, Scratch.data(), capacity, format);
      const auto count = size_t(width) * size_t(height) * 4;
      const auto name = Prefix() + ".texture.level" + std::to_string(level) + ".rgba8";
      auto row = Json{{"level", level}, {"file", name}, {"format", "rgba8"}, {"width", width}, {"height", height},
                      {"internal_format", format},
                      {"bytes", count}, {"readback", FpArmTransferJson(transfer)}};
      if (!transfer.Accepted() || format != GL_SRGB8_ALPHA8 ||
          !WriteExclusiveFpArmBytes(Folder / name, Scratch.data(), count))
        Refuse("Modern actual source mip transfer refused", row);
      Texture["levels"].push_back(std::move(row)); total += count;
      if (width == 1 && height == 1) break;
      width = std::max(1, width / 2); height = std::max(1, height / 2);
    }
    Texture["total_bytes"] = total;
    if (Texture["levels"].size() != 9 || total != 349524)
      Refuse("Modern source mip chain differs from its declared 256-square bounds", Texture);
    Frame["actual_draws"] = Issues;
    Frame["gpu_geometry"] = Geometry;
    Frame["texture"] = Texture;
    Frame["depth_stages"] = Stages;
    Frame["scratch"] = {{"payload_bytes", capacity}, {"peak_bytes", PeakScratchBytes},
      {"source_bound", "max(actual framebuffer RGBA/D24 bytes, authored GPU vertices/indices, 256x256RGBA source level0)"}};
    Frame["framebuffer_srgb"] = frame.FramebufferSrgb;
    Frame["passed_capture_contract"] = true;
    if (Phase == ItemSurfaceFieldPhase::Pending) Pending = Frame;
    else Current = Frame;
    Recording = false;
    ReleaseScratch();
  }

  Json ObserveTexture(unsigned texture)
  {
    GLint active{}, unit0{}, sampler{};
    glGetIntegerv(GL_ACTIVE_TEXTURE, &active);
    glActiveTexture(GL_TEXTURE0);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &unit0);
    glGetIntegeri_v(GL_SAMPLER_BINDING, 0, &sampler);
    const auto parameter = [](GLenum name) { GLint value{}; glGetTexParameteriv(GL_TEXTURE_2D, name, &value); return value; };
    const auto floatParameter = [](GLenum name) { GLfloat value{}; glGetTexParameterfv(GL_TEXTURE_2D, name, &value); return value; };
    GLint width{}, height{}, format{};
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &width);
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT, &height);
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_INTERNAL_FORMAT, &format);
    auto result = Json{{"texture", unit0}, {"submitted_texture", texture}, {"sampler", sampler},
      {"active_texture_unit", active - GL_TEXTURE0}, {"width", width}, {"height", height},
      {"internal_format", format}, {"min_filter", parameter(GL_TEXTURE_MIN_FILTER)},
      {"mag_filter", parameter(GL_TEXTURE_MAG_FILTER)}, {"wrap_s", parameter(GL_TEXTURE_WRAP_S)},
      {"wrap_t", parameter(GL_TEXTURE_WRAP_T)}, {"base_level", parameter(GL_TEXTURE_BASE_LEVEL)},
      {"max_level", parameter(GL_TEXTURE_MAX_LEVEL)}, {"min_lod", floatParameter(GL_TEXTURE_MIN_LOD)},
      {"max_lod", floatParameter(GL_TEXTURE_MAX_LOD)}, {"lod_bias", floatParameter(GL_TEXTURE_LOD_BIAS)},
      {"profile", "source sRGB8Alpha8 mipmapped linear/clamp"}};
    glActiveTexture(GLenum(active));
    if (GLuint(unit0) != texture || active != GL_TEXTURE0 || sampler ||
        width != SourceTextureWidth || height != SourceTextureHeight || format != GL_SRGB8_ALPHA8)
      Refuse("Modern selected source texture/sampler/storage profile differs", result);
    return result;
  }
#endif

public:
  void Record(ItemSurfaceOpticalStage stage, const ItemSurfaceFieldFrame &frame,
              const ItemSurfaceOpticalIssue &issue)
  {
#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
    const auto prior = ReadFpDepthGlErrors();
    const auto state = State();
    const auto queried = ReadFpDepthGlErrors();
    if (!prior.Clear() || !queried.Clear())
      Refuse("Modern selected issue GL state query failed", {{"state", state},
        {"prior_errors", FpDepthErrorsJson(prior)}, {"query_errors", FpDepthErrorsJson(queried)}});
    ValidateDepthState(state);
    const bool before = stage == ItemSurfaceOpticalStage::Before;
    if (before && !Recording) Start(frame, issue, state);
    if (!Recording || issue.Ordinal >= SourcePrimitives || issue.PrimitiveIndex != issue.Ordinal ||
        issue.PrimitiveCount != SourcePrimitives || !issue.Primitive || !issue.Asset ||
        issue.ExpectedProgram != state.at("program").get<unsigned>())
      Refuse("Modern ordinary selected issue identity/order differs", state);
    if (before)
    {
      if (BeforeCount != issue.Ordinal || AfterCount != issue.Ordinal)
        Refuse("Modern selected Before callback order differs", state);
      if (issue.Ordinal == 0)
      {
        ReadGeometry(issue);
        ReadDepth(true, state);
      }
      GLint boundTexture{};
      glGetIntegerv(GL_TEXTURE_BINDING_2D, &boundTexture);
      if (!TextureName) { TextureName = GLuint(boundTexture); Texture = ObserveTexture(TextureName); }
      if (TextureName != GLuint(boundTexture)) Refuse("Modern source primitives no longer share their pinned source atlas", state);
      Issues.push_back({{"primitive", issue.PrimitiveIndex}, {"ordinal", issue.Ordinal},
        {"source_node", issue.Primitive->Node}, {"source_material", issue.Primitive->Material},
        {"index_count", issue.Primitive->Indices.size()}, {"index_offset_bytes", issue.IndexByteOffset},
        {"before_state", state}});
      ++BeforeCount;
    }
    else
    {
      if (BeforeCount != issue.Ordinal + 1 || AfterCount != issue.Ordinal || frame.Draws.size() != issue.Ordinal + 1)
        Refuse("Modern selected After callback/normal witness order differs", state);
      Issues.back()["after_state"] = state;
      Issues.back()["uniforms"] = Uniforms(frame.Draws.back());
      ++AfterCount;
      if (AfterCount == SourcePrimitives)
      {
        ReadDepth(false, state);
        ReadColorAndTexture(frame, state);
      }
    }
#else
    (void)stage; (void)frame; (void)issue;
    Refuse("Modern pending material capture requires desktop OpenGL", {});
#endif
  }
};
} // namespace cutum
