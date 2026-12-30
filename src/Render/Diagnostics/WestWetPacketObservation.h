#pragma once

// Opt-in, one-packet observation of the existing west_first opaque water path.
// No provider calls, geometry edits, substitute occupancy volume, or acceptance.
#include "Blocks/BlockDefinitionStorage.h"
#include "Render/Engine/FluidSurfaceMap.h"
#include "Render/Diagnostics/WestWetProgress.h"
#include "World/Core/FluidColumnSurfaceQuery.h"
#include "Render/Camera/Camera.h"
#include "Gpu/GlIncludes.h"
#include "Render/Mesh/ChunkMeshCache.h"
#include "Render/Mesh/GreedyMeshVertex.h"
#include "World/Core/BlockWorld.h"
#include "World/Interfaces/IUWorldRenderReadModel.h"
#include "World/Mesh/WorldMeshService.h"
#include <glm/gtc/type_ptr.hpp>
#include <nlohmann/json.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <memory>
#include <string>
#include <utility>
#if defined(_WIN32)
#include <process.h>
#else
#include <unistd.h>
#endif

namespace cutum::west_wet_packet
{
#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
using Json = nlohmann::json;
inline const char *OutputPath() { return std::getenv("CUBA_WEST_WET_PACKET_PATH"); }
inline bool Enabled()
{
  const auto *path = OutputPath();
  const auto *world = std::getenv("CUBA_WEST_WET_PACKET_WORLD");
  return path && *path && world && *world;
}
inline uint64_t ProcessId() noexcept
{
#if defined(_WIN32)
  return static_cast<uint64_t>(_getpid());
#else
  return static_cast<uint64_t>(getpid());
#endif
}
inline uint64_t Id(const void *p) { return static_cast<uint64_t>(reinterpret_cast<uintptr_t>(p)); }
inline Json Vec(glm::ivec3 x) { return {x.x, x.y, x.z}; }
inline Json Vec(glm::vec3 x) { return {x.x, x.y, x.z}; }
inline Json Mat(const glm::mat4 &m)
{
  Json out = Json::array();
  for (int i = 0; i != 16; ++i) out.push_back(glm::value_ptr(m)[i]);
  return out;
}
inline float Float(uint32_t x) { float out; std::memcpy(&out, &x, sizeof(out)); return out; }
inline Json Sections(const IUWorldRenderReadModel &world)
{
  Json out = Json::array();
  for (const auto coord : {glm::ivec3(1,-3,3), glm::ivec3(1,-2,3)})
  {
    const auto *c = world.GetBlockWorld().GetChunkManager().GetChunk(coord);
    if (!c) out.push_back({{"coord",Vec(coord)},{"resident",false}});
    else out.push_back({{"coord",Vec(coord)},{"resident",true},{"incarnation",c->GetIncarnation()},
                       {"content_revision",c->GetContentRevision()},{"block_id_revision",c->GetBlockIdRevision()}});
  }
  return out;
}
inline Json Medium(const IUWorldRenderReadModel &world)
{
  Json out = Json::array();
  // Original authored bounded volume: x18..22, y-48..-17, z51..52.
  for (int z=51; z<=52; ++z) for (int y=-48; y<=-17; ++y) for (int x=18; x<=22; ++x)
  {
    const glm::ivec3 cell(x,y,z), coord = UChunkManager::WorldToChunk(cell);
    const auto *c = world.GetBlockWorld().GetChunkManager().GetChunk(coord);
    if (!c) out.push_back({{"cell",Vec(cell)},{"resident",false}});
    else
    {
      const auto local = cell - coord * CHUNK_SIZE;
      out.push_back({{"cell",Vec(cell)},{"resident",true},{"block_id",c->GetBlockLocal(local)},
                     {"packed_fluid",PackFluidCellState(c->GetFluidLocal(local))}});
    }
  }
  return out;
}

// Restores all touched client pack state and read target, including a caller PBO.
struct ReadState
{
  GLint Fbo{}, Buffer{}, Pbo{};
  static constexpr std::array<GLenum,8> Names{{GL_PACK_ALIGNMENT,GL_PACK_ROW_LENGTH,
      GL_PACK_SKIP_PIXELS,GL_PACK_SKIP_ROWS,GL_PACK_IMAGE_HEIGHT,GL_PACK_SKIP_IMAGES,
      GL_PACK_SWAP_BYTES,GL_PACK_LSB_FIRST}};
  std::array<GLint,8> Values{};
  ReadState()
  {
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING,&Fbo); glGetIntegerv(GL_READ_BUFFER,&Buffer);
    glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING,&Pbo);
    for (size_t i=0;i<Names.size();++i) { glGetIntegerv(Names[i],&Values[i]); glPixelStorei(Names[i],i==0?1:0); }
    glBindBuffer(GL_PIXEL_PACK_BUFFER,0);
  }
  ~ReadState()
  {
    glBindFramebuffer(GL_READ_FRAMEBUFFER,static_cast<GLuint>(Fbo)); glReadBuffer(static_cast<GLenum>(Buffer));
    glBindBuffer(GL_PIXEL_PACK_BUFFER,static_cast<GLuint>(Pbo));
    for (size_t i=0;i<Names.size();++i) glPixelStorei(Names[i],Values[i]);
  }
};
struct ReadFbo
{
  GLuint Name{};
  ReadFbo() { glGenFramebuffers(1,&Name); glBindFramebuffer(GL_READ_FRAMEBUFFER,Name); glReadBuffer(GL_COLOR_ATTACHMENT0); }
  ~ReadFbo() { if (Name) glDeleteFramebuffers(1,&Name); }
};
inline Json Pixel()
{
  ReadState restore;
  glBindFramebuffer(GL_READ_FRAMEBUFFER,0); glReadBuffer(GL_BACK);
  std::array<uint8_t,4> rgba{}; float depth{};
  glReadPixels(640,360,1,1,GL_RGBA,GL_UNSIGNED_BYTE,rgba.data());
  glReadPixels(640,360,1,1,GL_DEPTH_COMPONENT,GL_FLOAT,&depth);
  Json attachment=Json::object();
  for (const auto pair : {std::pair<const char *,GLenum>{"red_bits",GL_FRAMEBUFFER_ATTACHMENT_RED_SIZE},
        {"green_bits",GL_FRAMEBUFFER_ATTACHMENT_GREEN_SIZE},{"blue_bits",GL_FRAMEBUFFER_ATTACHMENT_BLUE_SIZE},
        {"alpha_bits",GL_FRAMEBUFFER_ATTACHMENT_ALPHA_SIZE},{"component_type",GL_FRAMEBUFFER_ATTACHMENT_COMPONENT_TYPE},
        {"color_encoding",GL_FRAMEBUFFER_ATTACHMENT_COLOR_ENCODING}})
  {
    GLint value{}; glGetFramebufferAttachmentParameteriv(GL_READ_FRAMEBUFFER,GL_BACK_LEFT,pair.second,&value);
    attachment[pair.first]=value;
  }
  GLint depthBits{},depthType{};
  glGetFramebufferAttachmentParameteriv(GL_READ_FRAMEBUFFER,GL_DEPTH,GL_FRAMEBUFFER_ATTACHMENT_DEPTH_SIZE,&depthBits);
  glGetFramebufferAttachmentParameteriv(GL_READ_FRAMEBUFFER,GL_DEPTH,GL_FRAMEBUFFER_ATTACHMENT_COMPONENT_TYPE,&depthType);
  return {{"framebuffer",0},{"read_buffer",GL_BACK},{"pixel",{640,360}},{"rgba8",rgba},
          {"depth",depth},{"depth_bits",depthBits},{"depth_component_type",depthType},{"color_attachment",attachment}};
}
// Insert at the desktop-only State() seam in WestWetPacketObservation.h.
// Diagnostic only. Do not include on GLES or on a non-observer draw path.
struct PolygonQueryErrors
{
  std::array<GLenum,8> Codes{};
  size_t Count=0;
  GLenum FirstUnretained=GL_NO_ERROR;

  static PolygonQueryErrors Collect()
  {
    PolygonQueryErrors group;
    for (auto &code : group.Codes)
    {
      code=glGetError();
      if (code==GL_NO_ERROR) return group;
      ++group.Count;
    }
    group.FirstUnretained=glGetError();
    return group;
  }

  Json ToJson() const
  {
    auto codes=Json::array();
    for (size_t i=0;i<Count;++i) codes.push_back(Codes[i]);
    return {{"codes",std::move(codes)},
            {"drain_truncated",FirstUnretained!=GL_NO_ERROR},
            {"first_unretained",FirstUnretained}};
  }
};

inline Json QueryPolygonModeWitness(std::array<GLint,2> &legacy)
{
  constexpr std::array<GLint,2> firstSeed{-1,-2};
  constexpr std::array<GLint,2> secondSeed{-3,-4};
  auto first=firstSeed;
  auto second=secondSeed;
  const auto priorErrors=PolygonQueryErrors::Collect();
  GLint major=-1,minor=-1,profileMask=-1;
  glGetIntegerv(GL_MAJOR_VERSION,&major);
  glGetIntegerv(GL_MINOR_VERSION,&minor);
  glGetIntegerv(GL_CONTEXT_PROFILE_MASK,&profileMask);
  const auto contextErrors=PolygonQueryErrors::Collect();
  glGetIntegerv(GL_POLYGON_MODE,legacy.data());
  const auto legacyErrors=PolygonQueryErrors::Collect();
  glGetIntegerv(GL_POLYGON_MODE,first.data());
  const auto firstErrors=PolygonQueryErrors::Collect();
  glGetIntegerv(GL_POLYGON_MODE,second.data());
  const auto secondErrors=PolygonQueryErrors::Collect();

  const auto sample=[](const auto &seed,const auto &result)
  {
    const bool slot0=result[0]!=seed[0];
    const bool slot1=result[1]!=seed[1];
    const GLint count=slot0 ? (slot1 ? 2 : 1) : (slot1 ? -1 : 0);
    return Json{{"initial",seed},{"returned",result},{"written_count",count}};
  };
  return {{"schema","west-wet-polygon-mode-query.v1"},
          {"context",{{"major",major},{"minor",minor},{"profile_mask",profileMask}}},
          {"errors",{{"prior",priorErrors.ToJson()},{"context",contextErrors.ToJson()},
                     {"legacy",legacyErrors.ToJson()},{"first",firstErrors.ToJson()},
                     {"second",secondErrors.ToJson()}}},
          {"first",sample(firstSeed,first)},{"second",sample(secondSeed,second)}};
}

inline Json State()
{
  Json out=Json::object();
  for (const auto pair : {std::pair<const char *,GLenum>{"depth_func",GL_DEPTH_FUNC},{"cull_face",GL_CULL_FACE_MODE},
      {"front_face",GL_FRONT_FACE},{"blend_src_rgb",GL_BLEND_SRC_RGB},{"blend_dst_rgb",GL_BLEND_DST_RGB},
      {"blend_src_alpha",GL_BLEND_SRC_ALPHA},{"blend_dst_alpha",GL_BLEND_DST_ALPHA},
      {"blend_equation_rgb",GL_BLEND_EQUATION_RGB},{"blend_equation_alpha",GL_BLEND_EQUATION_ALPHA},
      {"stencil_func",GL_STENCIL_FUNC},{"stencil_ref",GL_STENCIL_REF},{"stencil_value_mask",GL_STENCIL_VALUE_MASK},
      {"stencil_write_mask",GL_STENCIL_WRITEMASK},{"stencil_fail",GL_STENCIL_FAIL},
      {"stencil_zfail",GL_STENCIL_PASS_DEPTH_FAIL},{"stencil_zpass",GL_STENCIL_PASS_DEPTH_PASS},
      {"draw_framebuffer",GL_DRAW_FRAMEBUFFER_BINDING},{"read_framebuffer",GL_READ_FRAMEBUFFER_BINDING},
      {"read_buffer",GL_READ_BUFFER},{"samples",GL_SAMPLES},{"sample_buffers",GL_SAMPLE_BUFFERS},
      {"subpixel_bits",GL_SUBPIXEL_BITS},{"program",GL_CURRENT_PROGRAM}})
  { GLint value{}; glGetIntegerv(pair.second,&value); out[pair.first]=value; }
  for (const auto pair : {std::pair<const char *,GLenum>{"depth_test",GL_DEPTH_TEST},{"cull",GL_CULL_FACE},
      {"blend",GL_BLEND},{"stencil",GL_STENCIL_TEST},{"scissor",GL_SCISSOR_TEST},
      {"dither",GL_DITHER},{"framebuffer_srgb",GL_FRAMEBUFFER_SRGB},{"multisample",GL_MULTISAMPLE},
      {"sample_alpha_to_coverage",GL_SAMPLE_ALPHA_TO_COVERAGE},{"sample_coverage",GL_SAMPLE_COVERAGE},
      {"rasterizer_discard",GL_RASTERIZER_DISCARD},{"depth_clamp",GL_DEPTH_CLAMP},{"polygon_offset_fill",GL_POLYGON_OFFSET_FILL}})
    out[pair.first]=glIsEnabled(pair.second)==GL_TRUE;
  GLboolean mask{}; std::array<GLboolean,4> colors{}; std::array<GLfloat,2> depthRange{};
  std::array<GLint,2> fill{}; std::array<GLint,4> viewport{},scissor{};
  glGetBooleanv(GL_DEPTH_WRITEMASK,&mask); glGetBooleanv(GL_COLOR_WRITEMASK,colors.data());
  glGetFloatv(GL_DEPTH_RANGE,depthRange.data());
  const char *observePolygon=std::getenv("CUBA_WEST_WET_POLYGON_MODE_WITNESS");
  if (observePolygon && observePolygon[0]=='1' && observePolygon[1]=='\0')
    out["polygon_mode_witness"]=QueryPolygonModeWitness(fill);
  else
    glGetIntegerv(GL_POLYGON_MODE,fill.data());
  glGetIntegerv(GL_VIEWPORT,viewport.data()); glGetIntegerv(GL_SCISSOR_BOX,scissor.data());
  out["depth_write"]=mask==GL_TRUE; out["color_mask"]=colors; out["depth_range"]=depthRange;
  out["polygon_mode"]=fill; out["viewport"]=viewport; out["scissor_box"]=scissor;
  return out;
}
inline Json Uniform(GLuint program,const char *name,int count,bool integer=false)
{
  const GLint loc=glGetUniformLocation(program,name);
  if (loc<0) return nullptr;
  Json out=Json::array();
  if (integer) { GLint values[16]{}; glGetUniformiv(program,loc,values); for (int i=0;i<count;++i) out.push_back(values[i]); }
  else { GLfloat values[16]{}; glGetUniformfv(program,loc,values); for (int i=0;i<count;++i) out.push_back(values[i]); }
  return out;
}
inline Json Uniforms(GLuint program)
{
  Json out=Json::object();
  out["mvp_matrix"]=Uniform(program,"mvp_matrix",16);
  for (const auto *name : {"uCameraPos","uFogColor","uUnderwaterFogColors[0]","uUnderwaterFogColors[1]","uUnderwaterFogColors[2]"})
    out[name]=Uniform(program,name,3);
  for (const auto *name : {"uFluidSurfaceOrigin","uFluidSurfaceInvSize"}) out[name]=Uniform(program,name,2);
  for (const auto *name : {"uFogStart","uFogEnd","uFogMinBlend","uFogEnabled","uFogHorizontal","uFogDensity",
      "uAirFogEnabled","uUnderwaterFogEnabled","uUnderwaterFogStart","uUnderwaterFogEnd","uUnderwaterFogMinBlend",
      "uUnderwaterFogSubmerged","uCameraColumnSurfaceY","uCameraColumnFluidIndex","uCameraColumnBottomBlockY",
      "uEnvFogMultiplier","uEnvMinAmbient","uEnvDayFactor","uEnvNightFactor","uEnvSkyLightScale","uFluidAlpha",
      "uEnvPrecipIntensity","uEnvWetness","uTextureVariation"}) out[name]=Uniform(program,name,1);
  for (const auto *name : {"texture0","uFluidSurfaceYMap","uFluidIndexMap","uFluidBottomBlockMap",
      "uUseSurfaceSectionLight","uAlphaCutout","uGreedyShaderMode","uAnimFrame","uAnimFrameCount"}) out[name]=Uniform(program,name,1,true);
  return out;
}
inline Json BoundTexture(GLuint program,const char *sampler)
{
  GLint unit{},active{},texture{},samplerObject{};
  const auto loc=glGetUniformLocation(program,sampler); if (loc<0) return nullptr;
  glGetUniformiv(program,loc,&unit); glGetIntegerv(GL_ACTIVE_TEXTURE,&active);
  struct ActiveTextureRestore {
    GLint Value;
    ~ActiveTextureRestore() noexcept { glActiveTexture(static_cast<GLenum>(Value)); }
  } restore{active};
  glActiveTexture(GL_TEXTURE0+unit); glGetIntegerv(GL_TEXTURE_BINDING_2D,&texture);
  glGetIntegeri_v(GL_SAMPLER_BINDING,unit,&samplerObject);
  Json out={{"sampler_uniform",sampler},{"unit",unit},{"texture",texture},{"sampler_object",samplerObject}};
  for (const auto pair : {std::pair<const char *,GLenum>{"width",GL_TEXTURE_WIDTH},{"height",GL_TEXTURE_HEIGHT},
      {"internal_format",GL_TEXTURE_INTERNAL_FORMAT}})
  { GLint value{}; glGetTexLevelParameteriv(GL_TEXTURE_2D,0,pair.second,&value); out[pair.first]=value; }
  for (const auto pair : {std::pair<const char *,GLenum>{"min_filter",GL_TEXTURE_MIN_FILTER},{"mag_filter",GL_TEXTURE_MAG_FILTER},
      {"wrap_s",GL_TEXTURE_WRAP_S},{"wrap_t",GL_TEXTURE_WRAP_T},{"base_level",GL_TEXTURE_BASE_LEVEL},{"max_level",GL_TEXTURE_MAX_LEVEL}})
  { GLint value{}; glGetTexParameteriv(GL_TEXTURE_2D,pair.second,&value); out[pair.first]=value; }
  for (const auto pair : {std::pair<const char *,GLenum>{"min_lod",GL_TEXTURE_MIN_LOD},
      {"max_lod",GL_TEXTURE_MAX_LOD},{"lod_bias",GL_TEXTURE_LOD_BIAS}})
  { GLfloat value{}; glGetTexParameterfv(GL_TEXTURE_2D,pair.second,&value); out[pair.first]=value; }
  std::array<GLint,4> swizzle{}; glGetTexParameteriv(GL_TEXTURE_2D,GL_TEXTURE_SWIZZLE_RGBA,swizzle.data()); out["swizzle"]=swizzle;
  if (samplerObject)
  {
    out["sampler_parameters"]=Json::object();
    for (const auto pair : {std::pair<const char *,GLenum>{"min_filter",GL_TEXTURE_MIN_FILTER},{"mag_filter",GL_TEXTURE_MAG_FILTER},
        {"wrap_s",GL_TEXTURE_WRAP_S},{"wrap_t",GL_TEXTURE_WRAP_T}})
    { GLint value{}; glGetSamplerParameteriv(static_cast<GLuint>(samplerObject),pair.second,&value); out["sampler_parameters"][pair.first]=value; }
    for (const auto pair : {std::pair<const char *,GLenum>{"min_lod",GL_TEXTURE_MIN_LOD},{"max_lod",GL_TEXTURE_MAX_LOD},{"lod_bias",GL_TEXTURE_LOD_BIAS}})
    { GLfloat value{}; glGetSamplerParameterfv(static_cast<GLuint>(samplerObject),pair.second,&value); out["sampler_parameters"][pair.first]=value; }
  }
  return out;
}

// These are existing typed producer owners; friend access adds no ABI fields.
struct Probe
{
  static glm::ivec3 Ground() { return {1,0,3}; }

  struct GroundReadiness
  {
    bool Window{}, Unseeded{}, Rebuild{}, Cpu{}, Dirty{}, Gpu{}, Cached{};
    // Near-dirty service may publish this tile before the row-major cold seed.
    // The local operand receipt separately tests that publication against live source.
    bool PendingColdSeed() const { return Unseeded && !Cached; }
    bool Ready() const
    {
      return Window && !Rebuild && !Cpu && !Dirty && !Gpu && Cached;
    }
  };

  static GroundReadiness Readiness(const UFluidSurfaceMap &m,const UChunkMeshCache &c)
  {
    const auto ground=Ground();
    const int dx=ground.x*CHUNK_SIZE-m.WindowOriginBlock.x;
    const int dz=ground.z*CHUNK_SIZE-m.WindowOriginBlock.y;
    const bool window=m.Valid && !m.NeedFullGpuUpload && m.SizeBlocks==m.GpuSizeBlocks &&
        m.SurfaceYTex && m.FluidIndexTex && m.FluidBottomTex &&
        dx>=0 && dz>=0 && dx+CHUNK_SIZE<=m.SizeBlocks && dz+CHUNK_SIZE<=m.SizeBlocks;
    const bool inSeedWindow=m.ColdSeedGz_!=INT32_MAX &&
        ground.x>=m.ColdSeedCx_-m.ColdSeedRenderDist_ &&
        ground.x<=m.ColdSeedCx_+m.ColdSeedRenderDist_ &&
        ground.z>=m.ColdSeedCz_-m.ColdSeedRenderDist_ &&
        ground.z<=m.ColdSeedCz_+m.ColdSeedRenderDist_;
    const bool unseeded=inSeedWindow &&
        (ground.z>m.ColdSeedGz_ || (ground.z==m.ColdSeedGz_ && ground.x>=m.ColdSeedGx_));
    const bool rebuild=std::find(m.PendingRebuildGroundChunks.begin(),
        m.PendingRebuildGroundChunks.end(),ground)!=m.PendingRebuildGroundChunks.end();
    return {window,unseeded,rebuild,c.PendingCpuFluidSurfaceGround()==ground,
        c.FluidSurfaceDirty.count(ground)!=0,m.PendingGpuGroundChunks.count(ground)!=0,
        c.FluidSurfaceCache.count(ground)!=0};
  }

  static bool UsesMedium(const UFluidSurfaceMap &m) { return m.MediumPager_.MediumMode; }

  static std::pair<glm::ivec3, glm::ivec3> MediumBounds(glm::vec3 eye)
  {
    const auto first = UChunkManager::WorldToChunk(WorldPosToBlock(eye));
    const auto last = UChunkManager::WorldToChunk({18,-43,52});
    return {glm::min(first,last), glm::max(first,last)};
  }

  static bool MediumReady(const UFluidSurfaceMap &m,
                          const IUWorldRenderReadModel &w, glm::vec3 eye)
  {
    const auto bounds = MediumBounds(eye);
    auto *mesh = w.TryGetMeshService();
    const auto &pager = m.MediumPager_;
    return pager.MediumQualified && !pager.Medium.HasPendingClears() && mesh &&
      pager.Medium.QualificationStillCurrent(w.GetBlockWorld(),w.GetBlockRegistry(),
          mesh->GetCache().GetCaptureStore().WorldEpoch()) &&
      pager.Medium.ReadySectionBox(bounds.first,bounds.second);
  }

  static Json MediumOwner(const UFluidSurfaceMap &m)
  {
    const auto &pager = m.MediumPager_;
    return {{"tag",pager.Medium.CurrentTag()},{"origin",Vec(pager.Medium.GetDomain().Origin*CHUNK_SIZE)},
            {"sections",Vec(pager.Medium.GetDomain().Extent)},{"textures",pager.MediumHandles},
            {"pending_tag_clear",pager.Medium.HasPendingClears()}};
  }

  static Json MediumSources(const UFluidSurfaceMap &m, glm::vec3 eye)
  {
    const auto [low,high] = MediumBounds(eye);
    const auto &pager = m.MediumPager_;
    const auto stamp = [](const FluidMediumSectionStamp &value)
    {
      return Json{{"kind",static_cast<int>(value.Kind)},{"incarnation",value.Incarnation},
                  {"content",value.Content}};
    };
    Json result = Json::array();
    if (glm::any(glm::greaterThan(high-low,glm::ivec3(1))))
      return result;
    for (int z=low.z;z<=high.z;++z)
      for (int y=low.y;y<=high.y;++y)
        for (int x=low.x;x<=high.x;++x)
          if (const auto *source=pager.Medium.SourceOf({x,y,z}))
            result.push_back({{"coord",Vec(source->Page)},{"here",stamp(source->Here)},
                              {"above",stamp(source->Above)}});
    return result;
  }

  static Json Producer(const UFluidSurfaceMap &m,const UChunkMeshCache &c,
                       const IUWorldRenderReadModel &world,int hintY)
  {
    const auto ready=Readiness(m,c);
    const auto ground=Ground();
    const auto &blocks=world.GetBlockWorld();
    const auto &registry=world.GetBlockRegistry();
    const int firstY=hintY-FluidSurfaceScanTuning::ScanDown;
    const int lastY=hintY+FluidSurfaceScanTuning::ScanUp;
    Json stamps=Json::array();
    const int lastCy=FloorDiv(lastY,CHUNK_SIZE);
    for (int cy=FloorDiv(firstY,CHUNK_SIZE);cy<=lastCy;++cy)
    {
      const auto *chunk=blocks.GetChunkManager().GetChunk({ground.x,cy,ground.z});
      stamps.push_back({{"coord",{ground.x,cy,ground.z}},{"resident",chunk!=nullptr},
          {"incarnation",chunk?chunk->GetIncarnation():0},
          {"block_id_revision",chunk?chunk->GetBlockIdRevision():0}});
    }
    Json out={{"map_owner",Id(&m)},{"cache_owner",Id(&c)},
        {"identity_kind","actual_map_owner_window_mesh_revision_plus_current_section_stamps_not_a_new_generation"},
        {"window_origin",{m.WindowOriginBlock.x,m.WindowOriginBlock.y}},{"size_blocks",m.SizeBlocks},
        {"last_mesh_revision",m.LastMeshRevision},{"valid",m.Valid},{"need_full_upload",m.NeedFullGpuUpload},
        {"pending_rebuild_count",m.PendingRebuildGroundChunks.size()},{"pending_gpu_count",m.PendingGpuGroundChunks.size()},
        {"selected_ground_pending_gpu",ready.Gpu},{"selected_ground_dirty",ready.Dirty},
        {"local_readiness",{{"ground",Vec(ground)},{"window_current",ready.Window},
            {"unseeded_by_cold_cursor",ready.Unseeded},{"pending_cold_seed",ready.PendingColdSeed()},
            {"pending_rebuild",ready.Rebuild},
            {"pending_cpu_scan",ready.Cpu},{"dirty",ready.Dirty},{"pending_gpu",ready.Gpu},
            {"cache_present",ready.Cached},{"selected_ground_ready",ready.Ready()}}},
        {"source_scan",{{"world_epoch",c.GetCaptureStore().WorldEpoch()},
            {"catalog_geometry_revision",GeometryCatalogRevision(registry.GetDefinitionsCatalogSnapshot())},
            {"hint_y",hintY},{"first_y",firstY},{"last_y",lastY},{"sections",std::move(stamps)}}}};
    out["columns"]=Json::array();
    ReadState restore; ReadFbo fbo;
    const auto found=c.FluidSurfaceCache.find(ground);
    // Six source traversal columns plus all three additional target-context
    // neighbor reads used by the unchanged fluidSurfaceContextAt() function.
    for (const auto cell : {glm::ivec2(22,51),glm::ivec2(21,51),glm::ivec2(20,51),glm::ivec2(20,52),glm::ivec2(19,52),glm::ivec2(18,52),glm::ivec2(17,52),glm::ivec2(18,53),glm::ivec2(18,51)})
    {
      const int x=cell.x-m.WindowOriginBlock.x,z=cell.y-m.WindowOriginBlock.y;
      const auto source=FindFluidColumnSurfaceAt(blocks,registry,cell.x,cell.y,hintY);
      const int sentinel=FluidSurfaceColumnSlice::kNoSurface;
      const uint8_t index=source.valid?FluidSurfaceIndexForBlock(source.fluidId,registry):0;
      Json col={{"xz",{cell.x,cell.y}},{"texel",{x,z}},
          {"cpu_source",{{"has_surface",source.valid},{"index",index},
              {"surface_block_y",source.valid?source.surfaceBlockY:sentinel},
              {"bottom_block_y",source.valid?source.bottomBlockY:sentinel},
              {"fluid_block_id",source.valid?source.fluidId:BLOCK_AIR}}}};
      if (x<0||z<0||x>=m.SizeBlocks||z>=m.SizeBlocks) { col["inside"]=false; out["columns"].push_back(col); continue; }
      const auto offset=static_cast<size_t>(z)*static_cast<size_t>(m.SizeBlocks)+static_cast<size_t>(x);
      if (offset>=m.SurfaceStaging.size()||offset>=m.FluidIndexStaging.size()||offset>=m.FluidBottomStaging.size())
      { col["staging_present"]=false; out["columns"].push_back(col); continue; }
      col["inside"]=true; col["staging_present"]=true;
      col["staging"]={{"surface_y",m.SurfaceStaging[offset]},{"index",m.FluidIndexStaging[offset]},{"bottom_y",m.FluidBottomStaging[offset]}};
      if (found!=c.FluidSurfaceCache.end())
      {
        const int lx=cell.x-16,lz=cell.y-48;
        col["cache_slice"]={{"surface_block_y",found->second.SurfaceBlockY[lz][lx]},
            {"bottom_block_y",found->second.BottomBlockY[lz][lx]},{"fluid_block_id",found->second.FluidId[lz][lx]}};
      }
      col["gpu"]=Json::object();
      for (const auto pair : {std::pair<const char *,GLuint>{"surface_y",m.SurfaceYTex},{"index",m.FluidIndexTex},{"bottom_y",m.FluidBottomTex}})
      {
        glFramebufferTexture2D(GL_READ_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,pair.second,0);
        const auto status=glCheckFramebufferStatus(GL_READ_FRAMEBUFFER);
        Json value={{"texture",pair.second},{"framebuffer_status",status}};
        if (status==GL_FRAMEBUFFER_COMPLETE)
        {
          if (pair.second==m.FluidIndexTex) { uint8_t v{}; glReadPixels(x,z,1,1,GL_RED,GL_UNSIGNED_BYTE,&v); value["value"]=v; }
          else { float v{}; glReadPixels(x,z,1,1,GL_RED,GL_FLOAT,&v); value["value"]=v; }
        }
        col["gpu"][pair.first]=value;
      }
      out["columns"].push_back(col);
    }
    return out;
  }
};

inline Json MediumConsumer(GLuint program, const UFluidSurfaceMap &map)
{
  const auto before = glGetError();
  const auto read_uint = [&](const char *name)
  {
    GLuint value{};
    const GLint location = glGetUniformLocation(program, name);
    if (location >= 0)
      glGetUniformuiv(program, location, &value);
    return value;
  };
  const auto texture = [&](const char *name) -> Json
  {
    const GLint location = glGetUniformLocation(program, name);
    if (location < 0)
      return nullptr;
    GLint unit{}, active{}, limit{};
    glGetUniformiv(program, location, &unit);
    glGetIntegerv(GL_ACTIVE_TEXTURE, &active);
    glGetIntegerv(GL_MAX_COMBINED_TEXTURE_IMAGE_UNITS, &limit);
    if (unit < 0 || unit >= limit)
      return nullptr;
    struct RestoreActive
    {
      GLint Value;
      ~RestoreActive() { glActiveTexture(static_cast<GLenum>(Value)); }
    } restore{active};
    glActiveTexture(GL_TEXTURE0 + unit);
    GLint name3d{}, sampler{}, width{}, height{}, depth{}, format{}, base{}, max{};
    glGetIntegerv(GL_TEXTURE_BINDING_3D, &name3d);
    glGetIntegeri_v(GL_SAMPLER_BINDING, unit, &sampler);
    if (name3d != 0)
    {
      glGetTexLevelParameteriv(GL_TEXTURE_3D, 0, GL_TEXTURE_WIDTH, &width);
      glGetTexLevelParameteriv(GL_TEXTURE_3D, 0, GL_TEXTURE_HEIGHT, &height);
      glGetTexLevelParameteriv(GL_TEXTURE_3D, 0, GL_TEXTURE_DEPTH, &depth);
      glGetTexLevelParameteriv(GL_TEXTURE_3D, 0, GL_TEXTURE_INTERNAL_FORMAT, &format);
      glGetTexParameteriv(GL_TEXTURE_3D, GL_TEXTURE_BASE_LEVEL, &base);
      glGetTexParameteriv(GL_TEXTURE_3D, GL_TEXTURE_MAX_LEVEL, &max);
    }
    return {{"uniform",name},{"target",GL_TEXTURE_3D},{"unit",unit},{"texture",name3d},
            {"sampler_object",sampler},{"extent",{width,height,depth}},{"format",format},
            {"base_level",base},{"max_level",max}};
  };
  Json result={
      {"schema","ordinary-fluid-medium-binding.v1"},
      {"mode",Uniform(program,"uFluidMediumPathMode",1,true)},
      {"origin",Uniform(program,"uFluidMediumOrigin",3,true)},
      {"sections",Uniform(program,"uFluidMediumSections",3,true)},
      {"tag",read_uint("uFluidMediumTag")},
      {"textures",{texture("uFluidMediumPages"),texture("uFluidMediumPageTags")}},
      {"owner",Probe::MediumOwner(map)},
      {"prior_error",before}
  };
  result["query_restore_error"]=glGetError();
  return result;
}

struct Frame;
inline thread_local Frame *Active{};
inline bool &Done() { static thread_local bool done=false; return done; }
struct Frame
{
  const IUWorldRenderReadModel &World; const UFluidSurfaceMap &Map; Json Data; bool Attempted{}; const char *Refusal{};
  int ScanHintY;
  Frame(const IUWorldRenderReadModel &w,const UFluidSurfaceMap &m,const char *backend,const UCamera &camera,uint64_t probe)
      :World(w),Map(m),Data{{"schema","west-wet-production-packet.v1"},{"status","OBSERVATION_ONLY_NOT_ACCEPTANCE"},
       {"pid",ProcessId()},{"world",w.GetWorldName()},{"world_epoch",w.TryGetMeshService()?w.TryGetMeshService()->GetCache().GetCaptureStore().WorldEpoch():0},
       {"frame_epoch",w.GetStreamingFrameEpoch()},{"probe_id",probe},{"fluid_provider",backend},
       {"raw_camera",Vec(camera.GetRenderPosition())},{"cpu_view",Mat(camera.GetViewMatrix())},{"cpu_projection",Mat(camera.GetProjection())},{"pixel",{640,360}},
       {"fixed_target_cell",{18,-44,52}},{"dry_overlap_consumer_available",false},
       {"limitation","current shader has no dry-overlap consumer variable; old4.429 is historical, not a current expected result"}},
       ScanHintY(WorldCoordToBlockIndex(camera.GetRenderPosition().y))
  {
    if (Probe::UsesMedium(m))
    {
      Data["schema"]="west-wet-production-packet.v4";
      Data["limitation"]="legacy interpolation and the consumed point are distinct raw observations";
    }
    const auto lens=camera.GetPerspectiveLens();
    Data["camera_source_inputs"]={{"eye",Vec(camera.GetPosition())},{"render_position",Vec(camera.GetRenderPosition())},
        {"yaw",camera.GetYaw()},{"pitch",camera.GetPitch()},{"front",Vec(camera.GetFront())},{"world_up",Vec(camera.GetWorldUp())},
        {"up",Vec(camera.GetUp())},{"right",Vec(camera.GetRight())},{"fov_degrees",lens.VerticalFovDegrees},
        {"aspect_ratio",lens.AspectRatio},{"near_plane",lens.NearPlane},{"far_plane",lens.FarPlane},
        {"first_person",camera.GetPerspective()==CameraPerspective::FirstPerson},{"isometric",camera.IsIsometricProjection()}};
    const auto string=[](GLenum name)
    { const auto *p=glGetString(name); return p?reinterpret_cast<const char *>(p):""; };
    Data["gl_profile"]={{"version",string(GL_VERSION)},{"vendor",string(GL_VENDOR)},
        {"renderer",string(GL_RENDERER)},{"glsl",string(GL_SHADING_LANGUAGE_VERSION)},
        {"diagnostic_compilation","unchanged_greedy_expressions_plus_macro_only_SSBO_GLSL430"}};
  }
};
inline std::unique_ptr<Frame> Begin(const IUWorldRenderReadModel &w,const UFluidSurfaceMap *m,const char *backend,
                                  const UCamera &camera,uint64_t probe,bool flat) noexcept
{
  auto *progress=west_wet_progress::Active;
  if (progress)
  {
    ++progress->BeginCalls;
    progress->Probe=probe;
  }
  const auto reject=[&](const char *why)
  {
    if (progress) progress->Begin=why;
    return std::unique_ptr<Frame>{};
  };
  if (!Enabled()) return reject("disabled");
  if (Done()) return reject("already_done");
  if (!m) return reject("map_missing");
  if (!flat) return reject("lighting_not_flat");
  if (!probe) return reject("probe_missing");
  try
  {
    if (w.GetWorldName()!=std::getenv("CUBA_WEST_WET_PACKET_WORLD")) return reject("other_world");
    if (std::strcmp(backend,"cpu_fluid_surface")!=0) return reject("other_fluid_backend");
    // The launcher must supply a fresh output name; never replace old evidence.
    if (std::ifstream(OutputPath(),std::ios::binary).good()) return reject("packet_exists");
    const auto eye=camera.GetRenderPosition();
    GLint vp[4]{}; glGetIntegerv(GL_VIEWPORT,vp);
    if (progress)
    {
      progress->Eye=eye;
      std::copy_n(vp,4,progress->Viewport);
      progress->ViewObserved=true;
    }
    if (vp[0]||vp[1]||vp[2]!=1280||vp[3]!=720||glm::length(eye-glm::vec3(22.f,-41.88f,51.f))>.025f)
      return reject("viewport_or_eye");
    auto *mesh = w.TryGetMeshService();
    if (!mesh) return reject("mesh_service_missing");
    const auto ready=Probe::Readiness(*m,mesh->GetCache());
    if (progress)
    {
      progress->LocalStateObserved=true;
      progress->LocalFlags=(ready.Window?1u:0u)|(ready.Unseeded?2u:0u)|
          (ready.Rebuild?4u:0u)|(ready.Cpu?8u:0u)|(ready.Dirty?16u:0u)|
          (ready.Gpu?32u:0u)|(ready.Cached?64u:0u);
    }
    if (Probe::UsesMedium(*m))
    {
      if (!Probe::MediumReady(*m,w,eye))
        return reject("selected_medium_generation_not_ready");
    }
    else if (!ready.Ready())
      return reject("selected_ground_not_ready");
    const auto &chunks=w.GetBlockWorld().GetChunkManager();
    if (!chunks.GetChunk({1,-3,3})||!chunks.GetChunk({1,-2,3})) return reject("source_section_missing");
    auto frame=std::make_unique<Frame>(w,*m,backend,camera,probe);
    if (progress) progress->Begin="admitted";
    return frame;
  }
  catch (...)
  {
    std::fprintf(stderr,"[WestWetPacket] frame allocation/refusal\n");
    return reject("exception");
  }
}
struct Scope
{
  Frame *Previous{}; Frame *Current{};
  explicit Scope(Frame *f):Previous(Active),Current(f) { Active=f; }
  ~Scope() { Active=Previous; }
  void AfterOpaque() noexcept { try { if (Current&&Current->Attempted) Current->Data["after_all_opaque"]=Pixel(); } catch (...) {} }
  void Finish() noexcept
  {
    if (!Current||!Current->Attempted||Done()) return;
    Done()=true;
    auto *progress=west_wet_progress::Active;
    if (progress) progress->Write="building_packet";
    try
    {
      auto &d=Current->Data;
      d["after_transparency"]=Pixel(); d["sections_after"]=Sections(Current->World);
      if (auto *mesh = Current->World.TryGetMeshService())
        d["producer_after"]=Probe::Producer(Current->Map,mesh->GetCache(),
            Current->World,Current->ScanHintY);
      d["section_stamps_unchanged"]=d["sections_before"]==d["sections_after"];
      d["producer_unchanged"]=d["producer_before"]==d["producer_after"];
      if (d.contains("medium_sources_before"))
      {
        const auto eye=d["raw_camera"].get<std::array<float,3>>();
        d["medium_sources_after"]=Probe::MediumSources(Current->Map,{eye[0],eye[1],eye[2]});
      }
      d["strict_world_projection_gate_pixels"]=.01; d["strict_depth_gate"]=1e-6; d["strict_rgb_gate"]=2;
      d["acceptance"]= "UNTESTED_RAW_PACKET_ONLY";
      if (Current->Refusal) d["refusal"]=Current->Refusal;
      if (progress)
      {
        if (const auto it=d.find("refusal"); it!=d.end()&&it->is_string())
        {
          std::snprintf(progress->DrawRefusal,sizeof(progress->DrawRefusal),"%s",
              it->get_ref<const std::string &>().c_str());
        }
        progress->Write="writing_packet";
      }
      std::ofstream out(OutputPath(),std::ios::binary|std::ios::trunc); out<<d.dump(2)<<'\n';
      if (progress)
      {
        out.close();
        progress->Write=out?"closed_ok":"write_or_close_failed";
      }
      if (!out) std::fprintf(stderr,"[WestWetPacket] output write failed\n");
    }
    catch (...)
    {
      if (progress) progress->Write="exception";
      std::fprintf(stderr,"[WestWetPacket] serialization/refusal\n");
    }
  }
};

// One fixed 512-byte SSBO, no retained GPU owner or additional draw.
struct Draw
{
  Frame *F{}; GLuint Program{},Buffer{}; GLint PreviousGeneric{},PreviousIndexed{};
  GLint64 PreviousStart{},PreviousSize{};
  GLint Arm{-1},PixelLoc{-1},PrimitiveLoc{-1},VerticesLoc{-1};
  GLint OldArm{},OldPixel[2]{},OldPrimitive{},OldVertices[3]{};
  bool Armed{},Finished{};
  Draw(uint32_t block,glm::ivec3 coord,bool transparent,GLuint program,GLuint vbo,GLuint ebo,
       size_t vertexBase,size_t elementBase,GLsizei count,const char *store) noexcept
  {
    auto *progress=west_wet_progress::Active;
    if (!Active&&!progress) return;
    if (transparent||block!=560||coord!=glm::ivec3(1,-3,3)) return;
    if (progress) ++progress->DirectTargetCalls;
    if (!Active||Active->Attempted) return;
    F=Active; F->Attempted=true; Program=program;
    if (progress)
    {
      ++progress->TargetAttempts;
      progress->DrawResult="attempted";
    }
    try
    {
      auto &d=F->Data;
      d["sections_before"]=Sections(F->World);
      if (auto *mesh = F->World.TryGetMeshService())
        d["producer_before"]=Probe::Producer(F->Map,mesh->GetCache(),
            F->World,F->ScanHintY);
      d["medium"]={{"origin",{18,-48,51}},{"extent",{5,32,2}},{"cells",Medium(F->World)},
          {"revision_kind","section_content_revision_includes_fluid_mutation"},{"gpu_volume_created",false}};
      d["draw"]={{"block",block},{"chunk",Vec(coord)},{"program",program},{"vbo",vbo},{"ebo",ebo},
          {"vertex_base",vertexBase},{"element_base",elementBase},{"actual_index_count",count},{"store",store},
          {"vertex_stride",sizeof(GreedyMeshVertex)},{"gl_state",State()},{"uniforms",Uniforms(program)}};
      d["before_draw"]=Pixel();
      if (Probe::UsesMedium(F->Map))
      {
        d["medium_consumer"]=MediumConsumer(program,F->Map);
        d["surface_point_bindings"]={
            {"mode",Uniform(program,"uSurfacePointMode",1,true)},
            {"viewport",Uniform(program,"uSurfaceViewport",4)},
            {"depth_range",Uniform(program,"uSurfaceDepthRange",2)},
            {"inverse_mvp",Uniform(program,"uSurfaceInverseMvp",16)}};
        const auto eye=F->Data["raw_camera"].get<std::array<float,3>>();
        d["medium_sources_before"]=Probe::MediumSources(F->Map,{eye[0],eye[1],eye[2]});
      }
      d["bound_textures"]=Json::array();
      for (const auto *sampler : {"texture0","uFluidSurfaceYMap","uFluidIndexMap","uFluidBottomBlockMap"})
        d["bound_textures"].push_back(BoundTexture(program,sampler));
      GLint current{}; glGetIntegerv(GL_CURRENT_PROGRAM,&current);
      if (static_cast<GLuint>(current)!=program||std::strcmp(store,"cpu_staging")!=0||count<3)
      { d["refusal"]="not_actual_current_cpu_staging_direct_program"; return; }
      Arm=glGetUniformLocation(program,"uWestPacketArm"); PixelLoc=glGetUniformLocation(program,"uWestPacketPixel");
      PrimitiveLoc=glGetUniformLocation(program,"uWestPacketPrimitive"); VerticesLoc=glGetUniformLocation(program,"uWestPacketVertices");
      if (Arm<0||PixelLoc<0||PrimitiveLoc<0||VerticesLoc<0) { d["refusal"]="opt_in_shader_interface_missing"; return; }
      // Read only the preregistered <=96-index prefix, then only its <=96 actual vertices.
      // It is a diagnostic source-family bound, never a production mesh capacity.
      std::array<uint32_t,96> indices{}; std::array<GreedyMeshVertex,96> vertices{};
      const auto readCount=static_cast<size_t>(std::min<GLsizei>(count,96));
      GLint priorCopy{}; glGetIntegerv(GL_COPY_READ_BUFFER_BINDING,&priorCopy);
      struct CopyRestore { GLint Id; ~CopyRestore(){glBindBuffer(GL_COPY_READ_BUFFER,static_cast<GLuint>(Id));} } copy{priorCopy};
      glBindBuffer(GL_COPY_READ_BUFFER,ebo); GLint64 eboBytes{}; glGetBufferParameteri64v(GL_COPY_READ_BUFFER,GL_BUFFER_SIZE,&eboBytes);
      if (elementBase>static_cast<size_t>(eboBytes)||readCount*sizeof(uint32_t)>static_cast<size_t>(eboBytes)-elementBase)
      { d["refusal"]="actual_element_backing_short"; return; }
      glGetBufferSubData(GL_COPY_READ_BUFFER,static_cast<GLintptr>(elementBase),static_cast<GLsizeiptr>(readCount*sizeof(uint32_t)),indices.data());
      const auto maxIndex=*std::max_element(indices.begin(),indices.begin()+readCount);
      if (maxIndex>=vertices.size()) { d["refusal"]="source_prefix_vertex_bound_exceeded"; return; }
      glBindBuffer(GL_COPY_READ_BUFFER,vbo); GLint64 vboBytes{}; glGetBufferParameteri64v(GL_COPY_READ_BUFFER,GL_BUFFER_SIZE,&vboBytes);
      const size_t bytes=(static_cast<size_t>(maxIndex)+1)*sizeof(GreedyMeshVertex);
      if (vertexBase>static_cast<size_t>(vboBytes)||bytes>static_cast<size_t>(vboBytes)-vertexBase)
      { d["refusal"]="actual_vertex_backing_short"; return; }
      glGetBufferSubData(GL_COPY_READ_BUFFER,static_cast<GLintptr>(vertexBase),static_cast<GLsizeiptr>(bytes),vertices.data());
      const glm::vec3 target[3]={{15.5f,-43.5f,47.5f},{15.5f,-43.5f,57.5f},{31.5f,-43.5f,57.5f}};
      int primitive=-1; GLint selected[3]{};
      for (size_t i=0;i+2<readCount;i+=3)
      {
        bool match=true;
        for (int j=0;j<3;++j)
        { const auto &v=vertices[indices[i+j]]; match=match&&glm::vec3(v.px,v.py,v.pz)==target[j]; }
        if (match) { primitive=static_cast<int>(i/3); for (int j=0;j<3;++j) selected[j]=static_cast<GLint>(indices[i+j]); break; }
      }
      d["draw"]["read_index_prefix_count"]=readCount; d["draw"]["element_buffer_bytes"]=eboBytes; d["draw"]["vertex_buffer_bytes"]=vboBytes;
      if (primitive<0) { d["refusal"]="pinned_source_triangle_not_in_actual_prefix_no_retune"; return; }
      d["draw"]["primitive"]=primitive; d["draw"]["selected_indices"]={selected[0],selected[1],selected[2]};
      d["draw"]["actual_vertices"]=Json::array();
      for (int j=0;j<3;++j)
      {
        const auto &v=vertices[static_cast<size_t>(selected[j])];
        d["draw"]["actual_vertices"].push_back({{"position",{v.px,v.py,v.pz}},{"face",v.faceIndex},
            {"uv",{v.u,v.v}},{"sky",v.skyLight},{"block",v.blockLight},{"wetness",v.wetness},{"preview",v.lightPreview}});
      }
      glGetUniformiv(program,Arm,&OldArm); glGetUniformiv(program,PixelLoc,OldPixel);
      glGetUniformiv(program,PrimitiveLoc,&OldPrimitive); glGetUniformiv(program,VerticesLoc,OldVertices);
      glGetIntegerv(GL_SHADER_STORAGE_BUFFER_BINDING,&PreviousGeneric);
      glGetIntegeri_v(GL_SHADER_STORAGE_BUFFER_BINDING,0,&PreviousIndexed);
      glGetInteger64i_v(GL_SHADER_STORAGE_BUFFER_START,0,&PreviousStart); glGetInteger64i_v(GL_SHADER_STORAGE_BUFFER_SIZE,0,&PreviousSize);
      std::array<uint32_t,128> zero{};
      glGenBuffers(1,&Buffer); if (!Buffer) { d["refusal"]="observer_buffer_allocation_refused"; return; }
      glBindBuffer(GL_SHADER_STORAGE_BUFFER,Buffer); glBufferData(GL_SHADER_STORAGE_BUFFER,sizeof(zero),zero.data(),GL_STREAM_READ);
      GLint64 bufferBytes{}; glGetBufferParameteri64v(GL_SHADER_STORAGE_BUFFER,GL_BUFFER_SIZE,&bufferBytes);
      if (bufferBytes!=sizeof(zero)) { d["refusal"]="observer_buffer_storage_refused"; Restore(); return; }
      glBindBufferBase(GL_SHADER_STORAGE_BUFFER,0,Buffer);
      glUniform2i(PixelLoc,640,360); glUniform1i(PrimitiveLoc,primitive); glUniform3iv(VerticesLoc,1,selected); glUniform1i(Arm,1);
      Armed=true;
      if (progress) progress->Armed=true;
    }
    catch (...) { if (F) F->Refusal="observer_setup_exception"; Restore(); }
  }
  void Restore() noexcept
  {
    if (!Buffer) return;
    if (Armed)
    {
      GLint current{}; glGetIntegerv(GL_CURRENT_PROGRAM,&current); glUseProgram(Program);
      glUniform1i(Arm,OldArm); glUniform2iv(PixelLoc,1,OldPixel); glUniform1i(PrimitiveLoc,OldPrimitive); glUniform3iv(VerticesLoc,1,OldVertices);
      glUseProgram(static_cast<GLuint>(current)); Armed=false;
    }
    if (PreviousIndexed&&PreviousSize>0) glBindBufferRange(GL_SHADER_STORAGE_BUFFER,0,static_cast<GLuint>(PreviousIndexed),PreviousStart,PreviousSize);
    else glBindBufferBase(GL_SHADER_STORAGE_BUFFER,0,static_cast<GLuint>(PreviousIndexed));
    glBindBuffer(GL_SHADER_STORAGE_BUFFER,static_cast<GLuint>(PreviousGeneric)); glDeleteBuffers(1,&Buffer); Buffer=0;
  }
  void Finish() noexcept
  {
    if (!F||Finished) return; Finished=true;
    auto *progress=west_wet_progress::Active;
    try
    {
      if (Armed)
      {
        std::array<uint32_t,128> words{};
        glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT|GL_BUFFER_UPDATE_BARRIER_BIT);
        glBindBuffer(GL_SHADER_STORAGE_BUFFER,Buffer); glGetBufferSubData(GL_SHADER_STORAGE_BUFFER,0,sizeof(words),words.data());
        if (progress)
        {
          progress->WordsRead=true;
          progress->FragmentInvocations=words[0];
        }
        F->Data["raw_words"]=words;
        Json payload={{"fragment_invocations",words[0]},{"tag",words[1]},{"primitive",words[2]},
          {"frag_coord",{Float(words[3]),Float(words[4]),Float(words[5]),Float(words[6])}},
          {"world_varying",{Float(words[7]),Float(words[8]),Float(words[9])}},
          {"full_length",Float(words[10])},{"pre_ramp_distance",Float(words[11])},
          {"min_blend",Float(words[12])},{"raw_water_ramp",Float(words[13])},
          {"effective_water_factor",Float(words[14])},{"real_sky_fog",Float(words[15])},
          {"fluid_index",words[16]},{"surface_y",Float(words[17])},{"bottom_y",Float(words[18])},
          {"camera_submerged",Float(words[19])},{"entered_water_branch",words[20]!=0},
          {"dry_overlap_consumer_available",false},{"dry_overlap",nullptr},
          {"water_tint",{Float(words[36]),Float(words[37]),Float(words[38])}},{"frag_underwater",words[39]!=0},
          {"block_index_y",static_cast<int32_t>(words[64])},{"surface_block_y",static_cast<int32_t>(words[65])},
          {"bottom_block_y",static_cast<int32_t>(words[66])},{"in_fluid_span",words[67]!=0},
          {"under_local_surface",words[68]!=0},{"interpolated_uv",{Float(words[69]),Float(words[70])}},{"face_index",words[71]}};
        for (const auto pair : {std::pair<const char *,int>{"pre_water_rgba",24},{"post_water_rgba",28},{"final_fragment_rgba",32}})
          payload[pair.first]={Float(words[pair.second]),Float(words[pair.second+1]),Float(words[pair.second+2]),Float(words[pair.second+3])};
        payload["vertex_shader"]=Json::array();
        for (int i=0;i<3;++i)
        {
          const int b=40+8*i;
          payload["vertex_shader"].push_back({{"written",words[b]!=0},{"clip",{Float(words[b+1]),Float(words[b+2]),Float(words[b+3]),Float(words[b+4])}},
              {"position",{Float(words[b+5]),Float(words[b+6]),Float(words[b+7])}}});
        }
        F->Data["fragment"]=payload;
        const auto *witness=std::getenv("CUBA_WEST_WET_PROJECTION_WITNESS");
        const bool projectionWitness=witness && witness[0]=='1' && witness[1]=='\0';
        if (F->Data["schema"]=="west-wet-production-packet.v4")
        {
          F->Data["medium_segment"]={
              {"availability",words[72]},{"wet",Float(words[73])},
              {"dry",Float(words[74])},{"full",Float(words[75])},
              {"kind",words[76]},{"starts_wet",words[77]!=0},
              {"visits",words[78]},{"cell_code_fnv32",words[79]},{"tag",words[80]}};
          F->Data["dry_overlap_consumer_available"]=words[72]==2u;
          if (words[91]!=0x53504631u)
            F->Data["refusal"]="surface_point_missing_shader_marker";
          else
            F->Data["surface_point"]={
                {"schema","greedy-consumed-surface-point.v1"},{"marker",words[91]},
                {"path",words[92]},
                {"consumed_world",{Float(words[93]),Float(words[94]),Float(words[95])}},
                {"source_plane_axis",static_cast<int32_t>(words[96])},
                {"source_plane_value",Float(words[97])}};
        }
        if (projectionWitness)
        {
          if (words[81]!=0x50524A31u)
            F->Data["refusal"]="projection_witness_missing_shader_marker";
          else
            F->Data["projection_witness"]={
                {"schema","west-wet-perspective-carriers.v1"},{"marker",words[81]},
                {"eye_relative",{Float(words[82]),Float(words[83]),Float(words[84])}},
                {"source_weights",{Float(words[85]),Float(words[86]),Float(words[87])}},
                {"eye_relative_plus_camera",{Float(words[88]),Float(words[89]),Float(words[90])}}};
        }
      }
      Restore();
      F->Data["after_draw"]=Pixel();
      if (progress)
      {
        progress->DrawFinished=true;
        progress->DrawResult=progress->WordsRead?"readback_completed":"finished_without_ssbo_words";
      }
    }
    catch (...)
    {
      if (progress) progress->DrawResult="readback_exception";
      Restore();
      std::fprintf(stderr,"[WestWetPacket] readback/refusal\n");
    }
  }
  ~Draw() { Finish(); Restore(); }
  Draw(const Draw&)=delete;
  Draw& operator=(const Draw&)=delete;
};
#else
// This bounded packet is a desktop-only opt-in. Other backends keep their
// ordinary shader/runtime path and compile only these no-op borrow scopes.
struct Frame {};
inline constexpr bool Enabled() noexcept { return false; }
inline std::unique_ptr<Frame> Begin(UWorld &,const UFluidSurfaceMap *,const char *,
    const UCamera &,uint64_t,bool) noexcept { return {}; }
struct Scope
{
  explicit Scope(Frame *) noexcept {}
  void AfterOpaque() noexcept {}
  void Finish() noexcept {}
};
struct Draw
{
  template<class... Args> explicit Draw(Args&&...) noexcept {}
  void Finish() noexcept {}
};
#endif
} // namespace cutum::west_wet_packet
