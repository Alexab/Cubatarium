#pragma once

#include "Creatures/Visual/SkinnedCreatureFieldAudit.h"
#include "Test/Native/FpArmMaterialReadback.h"
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <limits>
#include <nlohmann/json.hpp>
#include <stdexcept>
#include <utility>
#include <vector>

namespace cutum
{
struct NativeSkinnedRatCapture
{
  using Json = nlohmann::json;
  SkinnedCreatureFieldAudit Audit;
  std::filesystem::path Folder;
  Json Context, Stages = Json::array(), Rgba, Texture;
  std::vector<float> Pixels;
  bool Started{};

  static Json M(const glm::mat4 &m)
  {
    auto out = Json::array();
    for (int c = 0; c < 4; ++c)
      for (int r = 0; r < 4; ++r) out.push_back(m[c][r]);
    return out;
  }
  static Json V2(const glm::vec2 &v) { return {v.x, v.y}; }
  static Json V3(const glm::vec3 &v) { return {v.x, v.y, v.z}; }
  static Json I3(const glm::ivec3 &v) { return {v.x, v.y, v.z}; }
  static Json V4(const glm::vec4 &v) { return {v.x, v.y, v.z, v.w}; }

  Json Identity() const
  {
    return {{"actor_id", Audit.Actor}, {"world_epoch", Audit.WorldEpoch},
            {"streaming_frame_epoch", Audit.FrameEpoch}, {"capture_sequence", Audit.CaptureSequence},
            {"creature_generation", Audit.CreatureGeneration}};
  }

  [[noreturn]] void Refuse(const char *reason, const Json &receipt)
  {
#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
    auto row = Identity();
    row.update({{"schema", "skinned-rat-capture-refusal.v1"}, {"reason", reason}, {"receipt", receipt}});
    (void)WriteExclusiveFpDepthJson(Folder / "skinned-rat.capture-refusal.json", row);
#else
    (void)receipt;
#endif
    throw std::runtime_error(reason);
  }

  void Record(SkinnedCreatureDrawStage stage)
  {
#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
    constexpr int width = 1600, height = 900;
    static_assert(sizeof(float) == 4 && std::numeric_limits<float>::is_iec559);
    const unsigned endian = 1;
    if (*reinterpret_cast<const unsigned char *>(&endian) != 1)
      Refuse("Skinned depth requires little-endian float storage", {});
    const bool before = stage == SkinnedCreatureDrawStage::Before;
    if (Stages.size() != (before ? 0u : 1u))
      Refuse("Skinned issue callbacks arrived out of order", Stages);
    const auto prior = ReadFpDepthGlErrors();
    GLint viewport[4]{}, draw = -1, read = -1, mask{}, bits{}, type{}, samples{}, buffers{}, func{}, polygon[2]{};
    GLfloat range[2]{}, clear{};
    GLboolean write{};
    glGetIntegerv(GL_VIEWPORT, viewport);
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &draw);
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &read);
    glGetIntegerv(GL_CONTEXT_PROFILE_MASK, &mask);
    const auto attachment = draw == 0 ? GL_DEPTH : GL_DEPTH_ATTACHMENT;
    glGetFramebufferAttachmentParameteriv(GL_DRAW_FRAMEBUFFER, attachment, GL_FRAMEBUFFER_ATTACHMENT_DEPTH_SIZE, &bits);
    glGetFramebufferAttachmentParameteriv(GL_DRAW_FRAMEBUFFER, attachment, GL_FRAMEBUFFER_ATTACHMENT_COMPONENT_TYPE, &type);
    glGetIntegerv(GL_SAMPLES, &samples);
    glGetIntegerv(GL_SAMPLE_BUFFERS, &buffers);
    glGetIntegerv(GL_DEPTH_FUNC, &func);
    glGetFloatv(GL_DEPTH_RANGE, range);
    glGetFloatv(GL_DEPTH_CLEAR_VALUE, &clear);
    glGetBooleanv(GL_DEPTH_WRITEMASK, &write);
    glGetIntegerv(GL_POLYGON_MODE, polygon);
    const bool test = glIsEnabled(GL_DEPTH_TEST), cull = glIsEnabled(GL_CULL_FACE),
               scissor = glIsEnabled(GL_SCISSOR_TEST), stencil = glIsEnabled(GL_STENCIL_TEST),
               clamp = glIsEnabled(GL_DEPTH_CLAMP), offset = glIsEnabled(GL_POLYGON_OFFSET_FILL);
    const auto queried = ReadFpDepthGlErrors();
    auto row = Identity();
    row.update({{"stage", before ? "before" : "after"}, {"framebuffer", draw}, {"read_framebuffer", read},
                {"viewport", {viewport[0],viewport[1],viewport[2],viewport[3]}},
                {"context_core", (mask & GL_CONTEXT_CORE_PROFILE_BIT) != 0}, {"context_profile_mask", mask},
                {"depth_bits", bits}, {"component_type", type}, {"samples", samples}, {"sample_buffers", buffers},
                {"depth_range", {range[0],range[1]}}, {"clear_depth", clear}, {"depth_func", func},
                {"depth_write", write == GL_TRUE}, {"depth_test", test}, {"face_cull", cull},
                {"scissor", scissor}, {"stencil", stencil}, {"depth_clamp", clamp}, {"polygon_offset", offset},
                {"polygon_mode", polygon[0]}, {"prior_errors", FpDepthErrorsJson(prior)},
                {"query_errors", FpDepthErrorsJson(queried)}, {"body_issues", Audit.Issues}});
    if (!prior.Clear() || !queried.Clear() || !(mask & GL_CONTEXT_CORE_PROFILE_BIT) || draw != 0 || read != 0 ||
        viewport[0] != 0 || viewport[1] != 0 || viewport[2] != width || viewport[3] != height ||
        bits != 24 || type != GL_UNSIGNED_NORMALIZED || samples || buffers || range[0] != 0.f || range[1] != 1.f ||
        clear != 1.f || func != GL_LESS || !test || write != GL_TRUE || cull || scissor || stencil || clamp || offset ||
        polygon[0] != GL_FILL)
      Refuse("Unsupported skinned world depth profile", row);
    Pixels.resize(size_t(width) * height);
    std::fill(Pixels.begin(), Pixels.end(), std::numeric_limits<float>::quiet_NaN());
    const auto transfer = ReadFpToolDepth(0, 0, 0, width, height, Pixels.data());
    row["readback_state"] = FpDepthReadbackJson(transfer);
    if (!transfer.Accepted() || !std::all_of(Pixels.begin(), Pixels.end(), [](float v) { return std::isfinite(v) && v >= 0.f && v <= 1.f; }))
      Refuse("Skinned world depth transfer refused", row);
    const auto bytes = Pixels.size() * sizeof(float);
    const char *filename = before ? "skinned-rat.before.depth-f32" : "skinned-rat.after.depth-f32";
    if (!WriteExclusiveFpArmBytes(Folder / filename, Pixels.data(), bytes))
      Refuse("Cannot write fresh skinned world depth", row);
    row.update({{"file", filename}, {"format", "f32-le-bottom-up"}, {"bytes", bytes},
                {"payload_capacity", Pixels.capacity()}, {"float_bytes", sizeof(float)}});
    Stages.push_back(std::move(row));
    if (before) return;
    const auto rgba = ReadFpArmRgba(0, width, height, Pixels.data(), bytes);
    Rgba = Identity();
    Rgba.update({{"file", "skinned-rat.after.rgba8"}, {"format", "rgba8-bottom-up"},
                 {"width", width}, {"height", height}, {"bytes", bytes},
                 {"viewport", {0,0,width,height}}, {"framebuffer", draw}, {"read_framebuffer", read},
                 {"readback", FpArmTransferJson(rgba)}});
    if (!rgba.Accepted() || !WriteExclusiveFpArmBytes(Folder / "skinned-rat.after.rgba8", Pixels.data(), bytes))
      Refuse("Skinned issue RGBA transfer refused", Rgba);
    if (Audit.Texture.Width != 64 || Audit.Texture.Height != 64 || !Audit.Issue.Texture)
      Refuse("Skinned issue texture differs from the source rat extent", {});
    const auto tex = ReadFpArmAtlas(Audit.Issue.Texture, 64, 64, Pixels.data(), bytes);
    Texture = Identity();
    Texture.update({{"file", "skinned-rat.texture-level0.rgba8"}, {"format", "rgba8"},
                    {"width", 64}, {"height", 64}, {"bytes", 64 * 64 * 4}, {"level", 0},
                    {"texture", Audit.Issue.Texture}, {"readback", FpArmTransferJson(tex)}});
    if (!tex.Accepted() || !WriteExclusiveFpArmBytes(Folder / "skinned-rat.texture-level0.rgba8", Pixels.data(), 64 * 64 * 4))
      Refuse("Skinned issue texture transfer refused", Texture);
    std::vector<float>{}.swap(Pixels);
#else
    (void)stage;
    Refuse("Skinned material capture requires desktop OpenGL", {});
#endif
  }

  Json Serialize() const
  {
    auto row = Identity();
    row.update(Context);
    const auto &p = Audit.Pose;
    row["pose"] = {{"species", p.Species}, {"model_directory", p.ModelDirectory}, {"model_file", p.ModelFile},
      {"texture_stem", p.TextureStem}, {"texture_key", p.TextureKey}, {"locomotion_state", p.LocomotionState},
      {"movement_mode", p.MovementMode}, {"on_ground", p.OnGround}, {"in_fluid", p.InFluid},
      {"horizontal_speed", p.HorizontalSpeed}, {"delta", p.Delta}, {"clip", p.Clip}, {"clip_time", p.ClipTime},
      {"fade_clip", p.FadeClip}, {"fade_time", p.FadeTime}, {"fade_weight", p.FadeWeight},
      {"playback", p.Playback}, {"loop", p.Loop}, {"has_skin", p.HasSkin}, {"feet_position", V3(p.FeetPosition)},
      {"actor_yaw", p.ActorYaw}, {"def_yaw_offset", p.DefYawOffset}, {"body_yaw", p.BodyYaw},
      {"model_scale", p.ModelScale}, {"def_offset_y", p.DefOffsetY}, {"bind_min_y", p.BindMinY},
      {"previous_transition_lift", p.PreviousTransitionLift}, {"transition_lift", p.TransitionLift},
      {"effective_feet_offset_y", p.EffectiveFeetOffsetY}, {"root_anim", M(p.RootAnim)},
      {"body_world", M(p.BodyWorld)}, {"view_projection", M(p.ViewProjection)}};
    const auto &l = Audit.Light;
    const auto &s = l.Sample;
    row["light"] = {{"sample_requests", l.Requests}, {"body_origin", V3(l.BodyOrigin)}, {"body_size", V3(l.BodySize)},
      {"body_center", V3(l.BodyCenter)}, {"cell", I3(l.Cell)}, {"rounded_cell_solid", l.RoundedCellSolid},
      {"physical", l.Physical}, {"ready", s.IsReady()}, {"state", static_cast<int>(s.state)},
      {"packed", s.packed ? Json(int(*s.packed)) : Json{}}, {"field_incarnation", s.field_incarnation}, {"field_revision", s.field_revision},
      {"before", V2(l.Before)}, {"target", V2(l.Target)}, {"eased", V2(l.Eased)}, {"dt", l.Dt}, {"seeded_before", l.SeededBefore},
      {"environment", {{"day_night_factor", l.DayNightFactor}, {"moon_night_factor", l.MoonNightFactor},
                       {"weather_sky_attenuation", l.WeatherSkyAttenuation}, {"precipitation_intensity", l.PrecipitationIntensity},
                       {"min_ambient", l.MinAmbient}, {"distance_fog", l.DistanceFog}, {"fog_color", V3(l.FogColor)}}}};
    const auto &i = Audit.Issue;
    row["issue"] = {{"submitted_mvp", M(i.SubmittedMvp)}, {"bound_mvp", M(i.Mvp)},
      {"submitted_texture", i.SubmittedTexture}, {"program", i.Program}, {"texture", i.Texture},
      {"index_count", i.IndexCount}, {"issues", i.Issues}, {"uniforms_present", i.UniformsPresent},
      {"light", V2(i.Light)}, {"tint", V4(i.Tint)}, {"lit_enabled", i.LitEnabled},
      {"fog_factor", i.FogFactor}, {"fog_enabled", i.FogEnabled}, {"fog_color", V3(i.FogColor)},
      {"env_min_ambient", i.EnvMinAmbient}, {"env_day_factor", i.EnvDayFactor},
      {"env_night_factor", i.EnvNightFactor}, {"env_sky_light_scale", i.EnvSkyLightScale}};
    const auto &t = Audit.Texture;
    row["texture_profile"] = {{"width", t.Width}, {"height", t.Height}, {"internal_format", t.InternalFormat},
      {"red_type", t.RedType}, {"color_bits", {t.RedBits,t.GreenBits,t.BlueBits,t.AlphaBits}},
      {"min_filter", t.MinFilter}, {"mag_filter", t.MagFilter}, {"wrap_s", t.WrapS}, {"wrap_t", t.WrapT},
      {"base_level", t.BaseLevel}, {"max_level", t.MaxLevel}, {"sampler_binding", t.SamplerBinding},
      {"active_unit", t.ActiveUnit}, {"framebuffer_srgb", t.FramebufferSrgb}, {"observed", t.Observed}};
    const auto &g = Audit.Gpu;
    auto attrs = Json::array();
    for (const auto &a : g.Attributes) attrs.push_back({{"buffer", a.Buffer}, {"size", a.Size}, {"type", a.Type},
      {"stride", a.Stride}, {"offset", a.Offset}, {"enabled", a.Enabled}, {"normalized", a.Normalized}, {"integer", a.Integer}});
    const auto errors = [](const SkinnedCreatureFieldAudit::GlErrors &e) {
      auto codes = Json::array();
      for (size_t k = 0; k < std::min(e.Count, e.Codes.size()); ++k) codes.push_back(e.Codes[k]);
      return Json{{"codes", std::move(codes)}, {"truncated", e.Truncated}};
    };
    row["gpu"] = {{"supported", g.Supported}, {"readback", g.Readback}, {"buffer_state_restored", g.BufferStateRestored},
      {"vertex_count", g.VertexCount}, {"index_count", g.IndexCount}, {"vao", g.VertexArray}, {"ebo", g.ElementBuffer},
      {"mode", g.Mode}, {"index_type", g.IndexType}, {"expected_program", g.ExpectedProgram},
      {"sampler_unit", g.SamplerUnit}, {"attributes", std::move(attrs)},
      {"vertex_buffer_bytes", g.VertexBufferBytes}, {"index_buffer_bytes", g.IndexBufferBytes},
      {"cpu_hashes", g.CpuHashes}, {"gpu_hashes", g.GpuHashes}, {"before_bindings", g.BeforeBindings}, {"after_bindings", g.AfterBindings},
      {"depth_func", g.DepthFunc}, {"depth_test", g.DepthTest}, {"depth_write", g.DepthWrite}, {"cull", g.Cull},
      {"blend", g.Blend}, {"blend_src_rgb", g.BlendSrcRgb}, {"blend_dst_rgb", g.BlendDstRgb},
      {"blend_src_alpha", g.BlendSrcAlpha}, {"blend_dst_alpha", g.BlendDstAlpha},
      {"blend_equation_rgb", g.BlendEquationRgb}, {"blend_equation_alpha", g.BlendEquationAlpha}, {"color_write", g.ColorWrite},
      {"errors", {{"prior", errors(g.PriorErrors)}, {"snapshot", errors(g.SnapshotErrors)},
                  {"transfer", errors(g.TransferErrors)}, {"restore", errors(g.RestoreErrors)}}}};
    const auto &palette = Audit.PaletteGpu;
    auto matrices = Json::array();
    for (const auto &matrix : palette.Matrices) matrices.push_back(M(matrix));
    row["palette_gpu"] = {{"block_index", palette.BlockIndex}, {"buffer", palette.Buffer}, {"binding_point", palette.BindingPoint},
      {"declared_bytes", palette.DeclaredBytes}, {"indexed_start", palette.IndexedStart}, {"indexed_bytes", palette.IndexedBytes},
      {"buffer_bytes", palette.BufferBytes}, {"cpu_count", palette.CpuCount}, {"read_count", palette.ReadCount}, {"matrices", std::move(matrices)}};
    row.update({{"pose_updates", Audit.PoseUpdates}, {"admissions", Audit.Admissions},
      {"actor_range", {Audit.ActorRangeFirst,Audit.ActorRangeEnd}}, {"queue_index", Audit.QueueIndex},
      {"queued_matches", Audit.QueuedMatches}, {"stamps", Audit.Stamps}, {"issues", Audit.Issues},
      {"queue_key_qualified", Audit.QueueKeyQualified}, {"local_light", Audit.LocalLight}, {"hit_flash", Audit.HitFlash},
      {"stamped_light", V2(Audit.StampedLight)}, {"stamped_fog", Audit.StampedFog},
      {"observer_inline_bytes", sizeof(Audit)}, {"capture_owner_inline_bytes", sizeof(*this)},
      {"stages", Stages}, {"rgba", Rgba}, {"texture_readback", Texture}});
    return row;
  }
};
} // namespace cutum
