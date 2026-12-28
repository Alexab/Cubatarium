#pragma once
// One opt-in West pixel. Raw diagnostics only; never infers accepted fragments.
#include "Render/Diagnostics/WestWetPacketObservation.h"
#include "Render/Lighting/SectionRenderLightBinding.h"
#include "Render/Pipeline/GreedyShaderMode.h"
#include <limits>
#include "Diagnostics/MemoryAccounting/CatalogJsonSource.h"
#include "Render/Diagnostics/WestTransparentContextGuard.h"
namespace cutum::west_transparent_packet {
#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
using namespace west_wet_packet;
constexpr size_t MaxIssues=32, MaxIndices=6144, MaxVertices=4096;
constexpr size_t MaxTextures=4, MaxTexels=65536, MaxLevels=16, MaxFragments=64;
constexpr size_t WordCount=4+MaxFragments*32;
inline const char *Path(){return std::getenv("CUBA_WEST_TRANSPARENT_PACKET_PATH");}
inline bool Enabled(){const auto *p=Path();return p&&*p&&west_wet_packet::Enabled();}
inline thread_local bool QueryFailed{};
inline bool NoError()noexcept{const bool okay=glGetError()==GL_NO_ERROR;if(!okay)QueryFailed=true;return okay;}
inline bool NestedOkay(const Json &j){
  if(j.is_object()){for(auto it=j.begin();it!=j.end();++it){const auto &k=it.key();const auto &v=it.value();
    if((k=="error"||k=="prior_error"||k=="query_restore_error"||k=="first_unretained")&&(!v.is_number_integer()||v.get<int64_t>()!=0))return false;
    if(k=="codes"&&(!v.is_array()||!v.empty()))return false;
    if(k=="drain_truncated"&&v!=false)return false;
    if(!NestedOkay(v))return false;}}
  else if(j.is_array())for(const auto &v:j)if(!NestedOkay(v))return false;
  return true;
}
struct ReadContract {
  GLint Read{-1},Draw{-1},Selector{-1},ActiveTexture{-1},Pbo{-1};std::array<GLint,8> Pack{};bool Valid{};
  static constexpr std::array<GLenum,8> Names{{GL_PACK_ALIGNMENT,GL_PACK_ROW_LENGTH,GL_PACK_SKIP_PIXELS,GL_PACK_SKIP_ROWS,
    GL_PACK_IMAGE_HEIGHT,GL_PACK_SKIP_IMAGES,GL_PACK_SWAP_BYTES,GL_PACK_LSB_FIRST}};
  static ReadContract Get()noexcept{ReadContract x;const bool entry=NoError();
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING,&x.Read);glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING,&x.Draw);
    glGetIntegerv(GL_READ_BUFFER,&x.Selector);glGetIntegerv(GL_ACTIVE_TEXTURE,&x.ActiveTexture);glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING,&x.Pbo);
    for(size_t n=0;n<Names.size();++n)glGetIntegerv(Names[n],&x.Pack[n]);
    const bool queries=NoError();x.Valid=entry&&queries&&x.Read==0&&x.Draw==0&&x.Selector==GL_BACK&&x.ActiveTexture>=GL_TEXTURE0&&x.Pbo>=0;
    if(!x.Valid)QueryFailed=true;return x;
  }
  bool Same(const ReadContract &b)const noexcept{return Valid&&b.Valid&&Read==b.Read&&Draw==b.Draw&&Selector==b.Selector&&ActiveTexture==b.ActiveTexture&&Pbo==b.Pbo&&Pack==b.Pack;}
  Json Row()const{return {{"read_fbo",Read},{"draw_fbo",Draw},{"read_buffer",Selector},{"active_texture",ActiveTexture},{"pack_pbo",Pbo},{"pack",Pack},{"qualified_default_profile",Valid}};}
};
struct PackHostRead {
  GLint Pbo{-1};std::array<GLint,8> Values{};bool Saved{},Prepared{},Restored{};
  static constexpr std::array<GLenum,8> Names=ReadContract::Names;
  static constexpr std::array<GLint,8> Expected{{1,0,0,0,0,0,0,0}};
  PackHostRead()noexcept{const bool entry=NoError();glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING,&Pbo);
    for(size_t n=0;n<Names.size();++n)glGetIntegerv(Names[n],&Values[n]);
    if(!entry||!NoError()||Pbo<0||(Pbo&&glIsBuffer(GLuint(Pbo))!=GL_TRUE)||!NoError())return;
    Saved=true;glBindBuffer(GL_PIXEL_PACK_BUFFER,0);for(size_t n=0;n<Names.size();++n)glPixelStorei(Names[n],Expected[n]);Prepared=CheckHostReady();
  }
  bool CheckHostReady()noexcept{GLint pbo=-1;std::array<GLint,8> actual{};const bool entry=NoError();glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING,&pbo);
    for(size_t n=0;n<Names.size();++n)glGetIntegerv(Names[n],&actual[n]);
    const bool ready=entry&&NoError()&&pbo==0&&actual==Expected;if(!ready)QueryFailed=true;return Saved&&ready;
  }
  void Restore()noexcept{if(Restored)return;Restored=true;if(!Saved)return;
    for(size_t n=0;n<Names.size();++n)glPixelStorei(Names[n],Values[n]);glBindBuffer(GL_PIXEL_PACK_BUFFER,GLuint(Pbo));
    GLint pbo=-1;std::array<GLint,8> actual{};glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING,&pbo);for(size_t n=0;n<Names.size();++n)glGetIntegerv(Names[n],&actual[n]);
    if(!NoError()||pbo!=Pbo||actual!=Values)QueryFailed=true;
  }
  ~PackHostRead(){Restore();}
};
template<class Transfer> inline bool HostTransfer(PackHostRead &pack,Transfer transfer){
  if(!pack.CheckHostReady())return false;
  transfer();return NoError();
}
inline Json PixelState(){
  const auto before=ReadContract::Get();Json p={{"status","INCOMPLETE"},{"read_contract_before",before.Row()}};
  if(!before.Valid)return p;
  bool captured=false;
  {PackHostRead pack;do{if(!pack.Prepared)break;
    std::array<uint8_t,4> rgba{};float depth=0;
    if(!HostTransfer(pack,[&]{glReadPixels(640,360,1,1,GL_RGBA,GL_UNSIGNED_BYTE,rgba.data());}))break;
    if(!HostTransfer(pack,[&]{glReadPixels(640,360,1,1,GL_DEPTH_COMPONENT,GL_FLOAT,&depth);}))break;
    Json attachment=Json::object();for(const auto item:{std::pair<const char*,GLenum>{"red_bits",GL_FRAMEBUFFER_ATTACHMENT_RED_SIZE},
      {"green_bits",GL_FRAMEBUFFER_ATTACHMENT_GREEN_SIZE},{"blue_bits",GL_FRAMEBUFFER_ATTACHMENT_BLUE_SIZE},{"alpha_bits",GL_FRAMEBUFFER_ATTACHMENT_ALPHA_SIZE},
      {"component_type",GL_FRAMEBUFFER_ATTACHMENT_COMPONENT_TYPE},{"color_encoding",GL_FRAMEBUFFER_ATTACHMENT_COLOR_ENCODING}}){GLint v=0;glGetFramebufferAttachmentParameteriv(GL_READ_FRAMEBUFFER,GL_BACK_LEFT,item.second,&v);attachment[item.first]=v;}
    GLint depthBits=0,depthType=0,bits=0,type=GL_NONE;glGetFramebufferAttachmentParameteriv(GL_READ_FRAMEBUFFER,GL_DEPTH,GL_FRAMEBUFFER_ATTACHMENT_DEPTH_SIZE,&depthBits);
    glGetFramebufferAttachmentParameteriv(GL_READ_FRAMEBUFFER,GL_DEPTH,GL_FRAMEBUFFER_ATTACHMENT_COMPONENT_TYPE,&depthType);
    glGetFramebufferAttachmentParameteriv(GL_READ_FRAMEBUFFER,GL_STENCIL,GL_FRAMEBUFFER_ATTACHMENT_OBJECT_TYPE,&type);
    if(type!=GL_NONE)glGetFramebufferAttachmentParameteriv(GL_READ_FRAMEBUFFER,GL_STENCIL,GL_FRAMEBUFFER_ATTACHMENT_STENCIL_SIZE,&bits);
    if(!NoError()||bits<0||bits>8)break;Json stencil=nullptr;
    if(bits>0){uint8_t v=0;if(!HostTransfer(pack,[&]{glReadPixels(640,360,1,1,GL_STENCIL_INDEX,GL_UNSIGNED_BYTE,&v);}))break;stencil=v;}
    p={{"framebuffer",0},{"read_buffer",GL_BACK},{"pixel",{640,360}},{"rgba8",rgba},{"depth",depth},{"depth_bits",depthBits},
      {"depth_component_type",depthType},{"color_attachment",std::move(attachment)},{"stencil_bits",bits},{"stencil",std::move(stencil)},
      {"all_host_transfers_prechecked_PBO0_and_PACK8",true}};captured=true;
  }while(false);}
  const auto after=ReadContract::Get();const bool good=captured&&before.Same(after)&&!QueryFailed;
  if(!good)QueryFailed=true;p["read_contract_before"]=before.Row();p["read_contract_after"]=after.Row();p["status"]=good?"CAPTURED":"INCOMPLETE";return p;
}
inline bool PixelOkay(const Json &p){return p.contains("status")&&p["status"]=="CAPTURED";}
inline Json SafeTexture(GLuint program,const char *name){
  GLint active=0,unit=-1,limit=0;const bool entry=NoError();glGetIntegerv(GL_ACTIVE_TEXTURE,&active);
  const GLint loc=glGetUniformLocation(program,name);if(loc<0){QueryFailed=true;return nullptr;}
  glGetUniformiv(program,loc,&unit);glGetIntegerv(GL_MAX_COMBINED_TEXTURE_IMAGE_UNITS,&limit);
  if(!NoError()||!entry||unit<0||unit>=limit){QueryFailed=true;return nullptr;}
  auto value=BoundTexture(program,name);GLint restored=-1;glGetIntegerv(GL_ACTIVE_TEXTURE,&restored);
  if(!NoError()||restored!=active){QueryFailed=true;return nullptr;}return value;
}
inline Json PipelineState(){auto state=State();if(!NestedOkay(state))QueryFailed=true;
  for(const auto item:{std::pair<const char*,GLenum>{"stencil_back_func",GL_STENCIL_BACK_FUNC},{"stencil_back_ref",GL_STENCIL_BACK_REF},
      {"stencil_back_mask",GL_STENCIL_BACK_VALUE_MASK},{"stencil_back_write_mask",GL_STENCIL_BACK_WRITEMASK},
      {"stencil_back_fail",GL_STENCIL_BACK_FAIL},{"stencil_back_depth_fail",GL_STENCIL_BACK_PASS_DEPTH_FAIL},{"stencil_back_depth_pass",GL_STENCIL_BACK_PASS_DEPTH_PASS}}){GLint v=0;glGetIntegerv(item.second,&v);state[item.first]=v;}
  if(!NoError())QueryFailed=true;return state;
}
struct ReadFramebufferOwner{GLuint Name{};~ReadFramebufferOwner(){if(Name){glDeleteFramebuffers(1,&Name);NoError();}}};
inline Json OpaqueGuard(GLuint program){
  const auto before=ReadContract::Get();Json result={{"enabled",Uniform(program,"uOpaqueDepthGuard",1)},
    {"screen",Uniform(program,"uOpaqueDepthScreenSize",2)},{"bias",Uniform(program,"uOpaqueDepthBias",1)},
    {"binding",SafeTexture(program,"uOpaqueDepthMap")},{"status","INCOMPLETE"},{"read_contract_before",before.Row()}};
  if(!before.Valid||!NoError()||result["enabled"].is_null())return result;
  if(result["enabled"][0].get<float>()<=.5f){result["status"]="INACTIVE";return result;}
  const auto &binding=result["binding"];
  if(result["screen"]!=Json::array({1280.0f,720.0f})||binding.is_null()||binding["sampler_object"]!=0||binding["width"]!=1280||binding["height"]!=720||
     binding["min_filter"]!=GL_NEAREST||binding["mag_filter"]!=GL_NEAREST||binding["wrap_s"]!=GL_CLAMP_TO_EDGE||binding["wrap_t"]!=GL_CLAMP_TO_EDGE||binding["base_level"]!=0||
     (binding["internal_format"]!=GL_DEPTH_COMPONENT32F&&binding["internal_format"]!=GL_DEPTH_COMPONENT24))return result;
  GLint compareMode=-1;glActiveTexture(GL_TEXTURE0+binding["unit"].get<int>());glGetTexParameteriv(GL_TEXTURE_2D,GL_TEXTURE_COMPARE_MODE,&compareMode);glActiveTexture(GLenum(before.ActiveTexture));
  result["compare_mode"]=compareMode;if(!NoError()||compareMode!=GL_NONE)return result;
  bool captured=false;
  {PackHostRead pack;ReadFramebufferOwner owned;
    do{if(!pack.Prepared)break;glGenFramebuffers(1,&owned.Name);if(!NoError()||!owned.Name)break;
      glBindFramebuffer(GL_READ_FRAMEBUFFER,owned.Name);GLint bound=-1;glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING,&bound);
      if(!NoError()||GLuint(bound)!=owned.Name||glIsFramebuffer(owned.Name)!=GL_TRUE||!NoError())break;
      // Set object-local selector only after proving this is our nonzero FBO.
      glReadBuffer(GL_NONE);if(!NoError())break;
      glFramebufferTexture2D(GL_READ_FRAMEBUFFER,GL_DEPTH_ATTACHMENT,GL_TEXTURE_2D,binding["texture"].get<GLuint>(),0);
      const GLenum status=glCheckFramebufferStatus(GL_READ_FRAMEBUFFER);if(!NoError()||status!=GL_FRAMEBUFFER_COMPLETE)break;
      std::array<float,9> depths{};if(!HostTransfer(pack,[&]{glReadPixels(639,359,3,3,GL_DEPTH_COMPONENT,GL_FLOAT,depths.data());}))break;
      result["sample_origin"]={639,359};result["sample_extent"]={3,3};result["nearest_operand_offset"]=4;result["nearest_operand_pixel"]={640,360};result["depths"]=depths;captured=true;
    }while(false);
  } // Owned FBO destruction, then read/pack restore, precede error/poststate validation.
  const auto after=ReadContract::Get();result["read_contract_after"]=after.Row();
  if(captured&&before.Same(after)&&!QueryFailed)result["status"]="CAPTURED_SOURCE_OPERAND_REPLAY_REQUIRED";
  else QueryFailed=true;return result;
}
inline Json Attributes(GLuint vbo,GLuint ebo,size_t base){
  Json out=Json::array();GLint boundEbo=0,vao=0;glGetIntegerv(GL_ELEMENT_ARRAY_BUFFER_BINDING,&boundEbo);glGetIntegerv(GL_VERTEX_ARRAY_BINDING,&vao);
  if(GLuint(boundEbo)!=ebo||!vao)QueryFailed=true;
  const GLint widths[7]={3,1,2,1,1,1,1};const size_t offsets[7]={0,12,16,24,28,32,36};
  for(GLuint n=0;n<7;++n){GLint enabled=0,size=0,type=0,normalized=0,stride=0,buffer=0,integer=0,divisor=0;void *pointer=nullptr;
    glGetVertexAttribiv(n,GL_VERTEX_ATTRIB_ARRAY_ENABLED,&enabled);glGetVertexAttribiv(n,GL_VERTEX_ATTRIB_ARRAY_SIZE,&size);glGetVertexAttribiv(n,GL_VERTEX_ATTRIB_ARRAY_TYPE,&type);
    glGetVertexAttribiv(n,GL_VERTEX_ATTRIB_ARRAY_NORMALIZED,&normalized);glGetVertexAttribiv(n,GL_VERTEX_ATTRIB_ARRAY_STRIDE,&stride);glGetVertexAttribiv(n,GL_VERTEX_ATTRIB_ARRAY_BUFFER_BINDING,&buffer);
    glGetVertexAttribiv(n,GL_VERTEX_ATTRIB_ARRAY_INTEGER,&integer);glGetVertexAttribiv(n,GL_VERTEX_ATTRIB_ARRAY_DIVISOR,&divisor);glGetVertexAttribPointerv(n,GL_VERTEX_ATTRIB_ARRAY_POINTER,&pointer);
    const size_t offset=reinterpret_cast<uintptr_t>(pointer);if(!enabled||size!=widths[n]||type!=GL_FLOAT||normalized||stride!=sizeof(GreedyMeshVertex)||GLuint(buffer)!=vbo||integer||divisor||offset!=base+offsets[n])QueryFailed=true;
    out.push_back({{"attribute",n},{"vao",vao},{"enabled",enabled},{"size",size},{"type",type},{"normalized",normalized},{"stride",stride},{"buffer",buffer},{"integer",integer},{"divisor",divisor},{"offset",offset}});
  }NoError();return out;
}
inline Json Identity(const IUWorldRenderReadModel &w,glm::ivec3 c,const SectionRenderLightBinding *binding){
  const auto *chunk=w.GetBlockWorld().GetChunkManager().GetChunk(c);
  Json j={{"coord",Vec(c)},{"chunk",Id(chunk)},{"incarnation",chunk?chunk->GetIncarnation():0},
    {"content",chunk?chunk->GetContentRevision():0},{"block_id_revision",chunk?chunk->GetBlockIdRevision():0},
    {"binding",Id(binding)}};
  if(binding){const auto &s=binding->LightSnapshot();const auto &g=binding->GeometryInputs();
    j["light"]={{"live",binding->IsLive()},{"world_epoch",binding->WorldEpoch()},
      {"catalog",Id(s.LightCatalog().get())},{"incarnation",s.FieldIncarnation()},{"revision",s.FieldRevision()},
      {"geometry_world",Id(g.world_geometry_identity.get())},{"geometry_catalog",Id(g.catalog.get())},
      {"geometry_valid",g.valid},{"words",binding->ShaderWords()}};
  }return j;
}
inline Json Inputs(GLuint p){auto j=Uniforms(p);
  for(const char *n:{"uMaterialTimePhase","uShellAlphaThreshold","uLightPreviewOverride","uLightPreviewFade",
      "uEnvLightDebug","uEnvLightDebugMode","uOpaqueDepthGuard","uOpaqueDepthBias","uDebugFluidFragmentMarker","uDebugTransparentFragmentMarker"})j[n]=Uniform(p,n,1);
  for(const char *n:{"uMaterialSeed","uUseSurfaceSectionLightDrawTable","uOpaqueDepthMap","uSurfacePointMode"})j[n]=Uniform(p,n,1,true);
  j["uOpaqueDepthScreenSize"]=Uniform(p,"uOpaqueDepthScreenSize",2);
  j["uOpaqueDepthProjection"]=Uniform(p,"uOpaqueDepthProjection",4);
  j["uSurfaceViewport"]=Uniform(p,"uSurfaceViewport",4);j["uSurfaceDepthRange"]=Uniform(p,"uSurfaceDepthRange",2);
  j["uSurfaceInverseMvp"]=Uniform(p,"uSurfaceInverseMvp",16);return j;
}
struct BufferOwner {
  GLuint Name{},Program{};uint64_t Run{};bool Leased{},SafeToDelete{true};
  BufferOwner()=default;
  bool Retire()noexcept{return west_transparent_guard::Retire(Name,Leased,SafeToDelete,Program,Run);}
  void Hold()noexcept{west_transparent_guard::Hold(Name,Program,Run);Leased=false;}
  ~BufferOwner(){Retire();}
  BufferOwner(const BufferOwner&)=delete;BufferOwner&operator=(const BufferOwner&)=delete;
};
struct Capture {
  west_wet_packet::Frame &Floor;Json Data;const char *Refusal{};BufferOwner Storage;GLuint &Buffer{Storage.Name};size_t PassCount{},IssueCount{};uint64_t AttemptedIssues{};bool Finished{},BufferReady{};
  std::array<GreedyMeshVertex,MaxVertices> Vertices{};std::array<uint32_t,MaxIndices> Indices{};
  std::array<uint8_t,MaxTexels*4> Pixels{};std::array<uint8_t,4096> Compare{};
  std::array<uint32_t,WordCount> Words{};std::array<GLuint,MaxTextures> TextureNames{};size_t TextureCount{};
  void Fault(const char *why)noexcept{if(!Refusal)Refusal=why;}
  explicit Capture(west_wet_packet::Frame &f):Floor(f),Data{{"schema","west-ordered-transparent-packet.v1"},
    {"status","INCOMPLETE"},{"acceptance","UNTESTED_RAW_ONLY"},{"pid",ProcessId()},
    {"world",f.Data["world"]},{"world_epoch",f.Data["world_epoch"]},{"frame_epoch",f.Data["frame_epoch"]},
    {"probe_id",f.Data["probe_id"]},{"pixel",{640,360}},{"camera_source_inputs",f.Data["camera_source_inputs"]},
    {"cpu_view",f.Data["cpu_view"]},{"cpu_projection",f.Data["cpu_projection"]},
    {"before",PixelState()},{"passes",Json::array()},{"issues",Json::array()},{"textures",Json::array()}} {
    if(!PixelOkay(Data["before"]))Fault("unsupported_pixel_stencil_or_GL_error");
    GLint viewport[4]{},samples=0;glGetIntegerv(GL_VIEWPORT,viewport);glGetIntegerv(GL_SAMPLES,&samples);
    if(viewport[0]||viewport[1]||viewport[2]!=1280||viewport[3]!=720||samples)Fault("unsupported_viewport_or_MSAA_profile");
    GLint major=0,minor=0;glGetIntegerv(GL_MAJOR_VERSION,&major);glGetIntegerv(GL_MINOR_VERSION,&minor);
    if(major<4||(major==4&&minor<3)){Fault("requires_existing_opt_in_GLSL430_profile");return;}
    if(Refusal||QueryFailed||!NoError())return;
    GLint old=0;glGetIntegerv(GL_SHADER_STORAGE_BUFFER_BINDING,&old);if(!NoError()||old<0||(old&&glIsBuffer(GLuint(old))!=GL_TRUE)||!NoError()){Fault("invalid_constructor_generic_binding");return;}
    Storage.Run=west_transparent_guard::State.Run;Storage.Leased=west_transparent_guard::Acquire();if(!Storage.Leased){Fault("context_buffer_lease_not_available");return;}
    glGenBuffers(1,&Buffer);bool valid=NoError()&&Buffer!=0;
    if(valid){glBindBuffer(GL_SHADER_STORAGE_BUFFER,Buffer);GLint actual=-1;glGetIntegerv(GL_SHADER_STORAGE_BUFFER_BINDING,&actual);valid=NoError()&&GLuint(actual)==Buffer;}
    GLint64 bytes=0;if(valid){glBufferData(GL_SHADER_STORAGE_BUFFER,sizeof(Words),nullptr,GL_STREAM_READ);valid=NoError();}
    if(valid){glGetBufferParameteri64v(GL_SHADER_STORAGE_BUFFER,GL_BUFFER_SIZE,&bytes);valid=NoError()&&bytes==sizeof(Words);}
    glBindBuffer(GL_SHADER_STORAGE_BUFFER,GLuint(old));GLint restored=-1;glGetIntegerv(GL_SHADER_STORAGE_BUFFER_BINDING,&restored);
    valid=NoError()&&restored==old&&valid;BufferReady=valid;
    if(!valid){Fault("bounded_observer_storage_or_restore_refused");if(restored!=old){Storage.SafeToDelete=false;Storage.Hold();}return;}
    Data["medium_cells"]=Medium(f.World);Data["medium_source_coverage"]={{"origin",{18,-48,51}},{"extent",{5,32,2}}};
  }
  ~Capture()=default; // Storage also retires if this constructor throws after glGenBuffers.
  bool Match(GLuint buffer,size_t offset,const void *expected,size_t bytes){
    glBindBuffer(GL_COPY_READ_BUFFER,buffer);for(size_t n=0;n<bytes;n+=Compare.size()){
      const size_t count=std::min(Compare.size(),bytes-n);glGetBufferSubData(GL_COPY_READ_BUFFER,GLintptr(offset+n),GLsizeiptr(count),Compare.data());
      if(std::memcmp(Compare.data(),static_cast<const uint8_t*>(expected)+n,count))return false;
    }return true;
  }
  size_t Texture(GLuint program,bool verify=false){
    auto state=SafeTexture(program,"texture0");if(state.is_null()){Fault("missing_material_texture");return MaxTextures;}
    if(state["sampler_object"]!=0)Fault("unsupported_material_sampler_object");
    const GLuint texture=state["texture"].get<GLuint>();if(!texture||glIsTexture(texture)!=GL_TRUE||!NoError()||state["width"].get<int>()<=0||state["height"].get<int>()<=0||state["base_level"]!=0){Fault("required_material_level0_unavailable");return MaxTextures;}
    const int unit=state["unit"].get<int>();size_t slot=0;
    while(slot<TextureCount&&TextureNames[slot]!=texture)++slot;
    if(slot==TextureCount){if(verify||slot==MaxTextures){Fault("material_texture_set_changed_or_full");return MaxTextures;}TextureNames[TextureCount++]=texture;
      Data["textures"].push_back({{"binding",state},{"levels",Json::array()}});
    }
    GLint old=0;glGetIntegerv(GL_ACTIVE_TEXTURE,&old);struct Restore{GLint x;~Restore(){glActiveTexture(GLenum(x));}} restore{old};
    glActiveTexture(GL_TEXTURE0+unit);PackHostRead pack;if(!pack.Prepared){Fault("material_pack_setup_unverified");return MaxTextures;}auto &levels=Data["textures"][slot]["levels"];
    GLint previousWidth=0,previousHeight=0;
    for(size_t level=0;level<MaxLevels;++level){GLint w=0,h=0,format=0;glGetTexLevelParameteriv(GL_TEXTURE_2D,GLint(level),GL_TEXTURE_WIDTH,&w);glGetTexLevelParameteriv(GL_TEXTURE_2D,GLint(level),GL_TEXTURE_HEIGHT,&h);
      if(!w&&!h){if(level==0)Fault("required_material_first_level_empty");if(verify&&levels.size()!=level)Fault("texture_level_set_changed");break;}
      glGetTexLevelParameteriv(GL_TEXTURE_2D,GLint(level),GL_TEXTURE_INTERNAL_FORMAT,&format);
      if(w<=0||h<=0||uint64_t(w)*uint64_t(h)>MaxTexels||(format!=GL_RGBA&&format!=GL_RGBA8&&format!=GL_SRGB8_ALPHA8)){Fault("unsupported_bounded_material_texture_profile");return slot;}
      if(level&&(w!=std::max(1,previousWidth/2)||h!=std::max(1,previousHeight/2))){Fault("unsupported_mip_dimension_sequence");return slot;}
      previousWidth=w;previousHeight=h;
      const size_t count=size_t(w)*size_t(h)*4;if(!HostTransfer(pack,[&]{glGetTexImage(GL_TEXTURE_2D,GLint(level),GL_RGBA,GL_UNSIGNED_BYTE,Pixels.data());})){Fault("material_host_transfer_refused");return MaxTextures;}
      if(verify){if(level>=levels.size()||levels[level]["width"]!=w||levels[level]["height"]!=h||levels[level]["format"]!=format){Fault("texture_storage_changed");return slot;}
        const auto &prior=levels[level]["rgba8"];if(prior.size()!=count){Fault("texture_bytes_changed");return slot;}for(size_t k=0;k<count;++k)if(prior[k].get<uint8_t>()!=Pixels[k]){Fault("texture_bytes_changed");break;}
      }else if(level>=levels.size()){Json pixels=Json::array();for(size_t k=0;k<count;++k)pixels.push_back(Pixels[k]);levels.push_back({{"level",level},{"width",w},{"height",h},{"format",format},{"rgba8",std::move(pixels)}});}
      if(level+1==MaxLevels)Fault("material_mip_bound_exceeded");
    }if(levels.empty()){Fault("required_material_levels_empty");return MaxTextures;}return slot;
  }
  void Finish()noexcept{if(Finished)return;Finished=true;try{
    Data["after"]=PixelState();if(!PixelOkay(Data["after"]))Fault("final_pixel_query_error");Data["attempted_issue_count"]=AttemptedIssues;Data["pass_count"]=PassCount;Data["issue_count"]=IssueCount;
    Data["medium_cells_unchanged"]=Data["medium_cells"]==Medium(Floor.World);
    if(!Data["medium_cells_unchanged"].get<bool>())Fault("medium_source_changed");
    if(!IssueCount&&Data["before"]!=Data["after"])Fault("unobserved_framebuffer_write");
    if(QueryFailed)Fault("nested_query_or_restore_error");
    // All draw transactions have restored ordinary state before this final API retirement.
    if(Buffer||Storage.Leased){const GLuint retired=Buffer;const bool okay=Storage.Retire();BufferReady=false;
      Data["SSBO_api_retirement"]={{"name",retired},{"delete_call_error_free",okay},{"physical_driver_retirement_qualified",false}};
      if(!okay)Fault("SSBO_retained_by_context_protocol");}
    const auto &protocol=west_transparent_guard::State;
    Data["context_protocol"]={{"generation",protocol.Current.Generation},{"window_token",protocol.Current.Window},{"run",protocol.Run},
      {"blocked",protocol.Blocked},{"held_context_generation",protocol.HeldContext.Generation},{"held_window_token",protocol.HeldContext.Window},
      {"held_run",protocol.HeldRun},{"quarantined_SSBO",protocol.Buffer},{"program",protocol.Program},{"scalar_TLS_bytes",sizeof(protocol)}};
    if(protocol.Blocked)Fault("context_sticky_diagnostic_refusal");
    Data["transport_status"]=Refusal?"INCOMPLETE":"RAW_CAPTURE_COMPLETE_REPLAY_REQUIRED";
    Data["source_completeness"]={{"material_block_stem_authored_file_join","MISSING_SOURCE_FEED"},{"per_page_source_stamp_and_ray_coverage_join","MISSING_QUALIFIED_JOIN"},{"independent_ordered_RGBA","UNTESTED_REPLAY_REQUIRED"}};
    Data["status"]="INCOMPLETE"; // Transport observations do not fill missing source inputs.
    if(Refusal)Data["refusal"]=Refusal;
    Data["limits"]={{"issues",MaxIssues},{"indices_per_issue",MaxIndices},{"vertices_per_issue",MaxVertices},{"textures",MaxTextures},{"texels_per_level",MaxTexels},{"levels",MaxLevels},{"fragment_candidates_per_issue",MaxFragments},{"ssbo_bytes",sizeof(Words)},{"fixed_cpp_owner_bytes",sizeof(Capture)}};
    Data["fragment_semantics"]="shader_invocation_and_shader_discard_only; never proof of passed depth/stencil. Replay source coverage, pipeline state and ordered primitive IDs; SSBO reservation order is not blend order.";
    std::ofstream out(Path(),std::ios::binary|std::ios::trunc);out<<Data.dump(2)<<'\n';if(!out)std::fprintf(stderr,"[WestTransparentPacket] INCOMPLETE write\n");
  }catch(...){std::fprintf(stderr,"[WestTransparentPacket] INCOMPLETE serialization\n");}}
};
// Predeclared typed construction/serialization charge, not observed peak or
// a process/driver cap. Current accepted MSVC JSON source model only. The
// separately listed native file/provider and GL-driver allocations remain
// unqualified and cannot be promoted by this declaration.
inline Json SourceDeclaration(){
  constexpr size_t Values=MaxIssues*(MaxVertices*11+MaxIndices+MaxFragments*33+SectionLightVolume::CellCount+8192)
      +MaxTextures*(8*MaxTexels+MaxLevels*64)+65536;
  constexpr size_t Meta=MaxIssues*8192+65536;
  const size_t pathBytes=Path()?std::strlen(Path()):0;
  CatalogJsonSourceShape shape;shape.success=true;shape.values=Values;shape.objects=Meta;shape.arrays=Values;
  shape.keys=Meta;shape.strings=Meta;shape.string_bytes=Meta*256+pathBytes;shape.bytes=Values*256+Meta*256+pathBytes;shape.max_depth=64;
  const auto bound=BoundCatalogJsonSource(shape);
  return {{"method","predeclared_caps_current_MSVC_JSON_DOM_plus_serialization_source"},
    {"supported",bound.model_supported&&!bound.overflow},{"overflow",bound.overflow},{"values_upper",Values},{"metadata_nodes_upper",Meta},
    {"source_text_bytes_upper",shape.bytes},{"typed_json_construction_upper",bound.requested_heap_upper},
    {"fixed_Cpp_owner_bytes",sizeof(Capture)},{"observer_new_root_count",1},{"observer_SSBO_count",1},{"observer_SSBO_bytes",sizeof(std::array<uint32_t,WordCount>)},
    {"temporary_read_FBO_count_at_once",1},{"new_texture_or_full_framebuffer_storage",0},{"output_path_bytes",pathBytes},
    {"native_file_owners",1},{"native_file_provider_bytes_qualified",false},{"GL_driver_allocation_or_retirement_qualified",false},
    {"context_protocol_TLS_bytes",sizeof(west_transparent_guard::ProtocolState)},{"context_quarantine_store_limit",1},{"quarantine_moved_not_duplicated",true},{"whole_process_or_C05_C06_E12_bound",false}};
}
inline thread_local Capture *Active{};
struct Scope{Capture *Previous{Active};std::unique_ptr<Capture> Owned;
  Scope()noexcept{if(!Enabled())return;if(!west_transparent_guard::KnownContext()||!west_transparent_guard::AllowProgramUse(0)){std::fprintf(stderr,"[WestTransparentPacket] INCOMPLETE context_protocol_refused\n");return;}if(west_transparent_guard::State.Run==std::numeric_limits<uint64_t>::max())return;++west_transparent_guard::State.Run;QueryFailed=false;if(Active){Active->Fault("nested_capture_scope");return;}if(std::strcmp(Path(),west_wet_packet::OutputPath())==0){std::fprintf(stderr,"[WestTransparentPacket] INCOMPLETE output_aliases_floor_packet\n");return;}try{auto *f=west_wet_packet::Active;if(f&&f->Attempted&&!west_wet_packet::Done()){if(f->Refusal||f->Data.contains("refusal")||!f->Data.contains("raw_words")||f->Data["raw_words"][0]!=1){std::fprintf(stderr,"[WestTransparentPacket] INCOMPLETE original_floor_packet_not_qualified\n");return;}auto declaration=SourceDeclaration();if(!declaration["supported"].get<bool>()){std::fprintf(stderr,"[WestTransparentPacket] INCOMPLETE unsupported_source_allocation_profile\n");return;}Owned=std::make_unique<Capture>(*f);Owned->Data["diagnostic_source_declaration"]=std::move(declaration);if(Owned->BufferReady&&!Owned->Refusal&&!QueryFailed)Active=Owned.get();else Owned->Fault("invalid_capture_owner_not_activated");}}catch(...){if(Owned)Owned->Fault("capture_owner_setup_exception");std::fprintf(stderr,"[WestTransparentPacket] INCOMPLETE allocation\n");}}
  void Finish()noexcept{if(Owned)Owned->Finish();if(Owned&&Active==Owned.get())Active=Previous;}
  ~Scope(){Finish();Active=Previous;}
};
inline void Pass(GreedyShaderMode mode,float alpha)noexcept{if(!Active)return;try{if(Active->PassCount>=8){Active->Fault("pass_bound_exceeded");return;}
  auto state=PipelineState();auto pixel=PixelState();if(!NestedOkay(state)||!PixelOkay(pixel)||QueryFailed||!NoError())Active->Fault("pass_query_or_restore_error");
  Active->Data["passes"].push_back({{"ordinal",Active->PassCount++},{"mode",int(mode)},{"shell_alpha",alpha},{"state",std::move(state)},{"before",std::move(pixel)}});
}catch(...){Active->Fault("pass_metadata_refused");}}
inline void Backend(bool transparent,const char *store,bool mdi)noexcept{if(Active&&transparent&&(mdi||std::strcmp(store,"cpu_staging")))Active->Fault("unsupported_MDI_or_store_scope");}
inline void Unsupported(bool transparent,const char *why)noexcept{if(Active&&transparent)Active->Fault(why);}
struct Draw{
  Capture *C{};Json Row;GLuint Program{},Vbo{},Ebo{};size_t VBase{},EBase{},VBytes{},EBytes{};glm::ivec3 Coord{};const SectionRenderLightBinding *Binding{};
  ReadContract EntryRead;
  GLint Arm{-1},PixelLoc{-1},OldArm{},OldPixel[2]{},OldGeneric{},OldIndexed{};GLint64 OldStart{},OldSize{};bool Saved{},UniformsTouched{},Armed{},Finished{},RestoreConfirmed{true};
  Draw(BlockId block,glm::ivec3 coord,uint16_t batch,bool transparent,GLuint program,GLuint vbo,GLuint ebo,size_t vb,size_t eb,GLsizei count,const char *store,const SectionRenderLightBinding *binding)noexcept{
    Program=program;if(!Active||!transparent)return;C=Active;Vbo=vbo;Ebo=ebo;VBase=vb;EBase=eb;Coord=coord;Binding=binding;
    try{if(!C->BufferReady||C->Refusal||QueryFailed||!NoError()){C=nullptr;return;}
      EntryRead=ReadContract::Get();
      GLint entryProgram=-1,linked=0;glGetIntegerv(GL_CURRENT_PROGRAM,&entryProgram);if(program)glGetProgramiv(program,GL_LINK_STATUS,&linked);
      if(!NoError()||!program||GLuint(entryProgram)!=program||glIsProgram(program)!=GL_TRUE||!linked||!NoError()||!EntryRead.Valid){C->Fault("invalid_draw_entry_program_or_read_profile");C=nullptr;return;}
      if(C->AttemptedIssues==std::numeric_limits<uint64_t>::max())C->Fault("issue_counter_overflow");else ++C->AttemptedIssues;
      if(C->IssueCount>=MaxIssues){C->Fault("issue_bound_exceeded");C=nullptr;return;}
      Row={{"issue_ordinal",C->IssueCount++},{"pass_ordinal",C->PassCount?C->PassCount-1:0},{"block",block},{"chunk",Vec(coord)},{"batch_index",batch},
       {"submit","indexed_cpu_staging_direct"},{"program",program},{"vbo",vbo},{"ebo",ebo},{"vertex_base",vb},{"element_base",eb},{"index_count",count},
       {"before",PixelState()},{"state",PipelineState()},{"uniforms",Inputs(program)},{"attributes",Attributes(vbo,ebo,vb)},{"identity_before",Identity(C->Floor.World,coord,binding)},
       {"surface_point_bindings",{{"mode",Uniform(program,"uSurfacePointMode",1,true)},{"inverse",Uniform(program,"uSurfaceInverseMvp",16)}}}};
      if(!PixelOkay(Row["before"])||!NestedOkay(Row["state"])||QueryFailed||!NoError()){C->Fault("before_issue_query_or_restore_error");return;}
      Row["opaque_guard_before"]=OpaqueGuard(program);if(Row["opaque_guard_before"]["status"]=="INCOMPLETE")C->Fault("opaque_guard_operand_missing");
      GLint sourceProgram=0;glGetIntegerv(GL_CURRENT_PROGRAM,&sourceProgram);if(GLuint(sourceProgram)!=program||std::strcmp(store,"cpu_staging")||count<=0||count%3||size_t(count)>MaxIndices){C->Fault("unsupported_direct_draw_shape");return;}
      const auto *mesh=C->Floor.World.TryGetMeshService();
      const auto *cpu=mesh?mesh->GetCache().TryGetGreedyBatch({coord,batch,block}):nullptr;
      if(!cpu||cpu->indices.size()!=size_t(count)||cpu->vertices.empty()||cpu->vertices.size()>MaxVertices||cpu->renderLightBinding.get()!=binding){C->Fault("source_batch_owner_or_bound_mismatch");return;}
      const auto physical=Uniform(program,"uUseSurfaceSectionLight",1,true);if(physical.is_null()||physical[0].get<int>()!=0)C->Fault("INCOMPLETE_physical_atlas_membership_not_supported_by_this_Flat_slice");
      if(binding&&binding->LightSnapshot().Volume())Row["bound_field_cells"]=binding->LightSnapshot().Volume()->cells;
      VBytes=cpu->vertices.size()*sizeof(GreedyMeshVertex);EBytes=size_t(count)*sizeof(uint32_t);
      GLint oldCopy=0;glGetIntegerv(GL_COPY_READ_BUFFER_BINDING,&oldCopy);if(!NoError()||oldCopy<0){C->Fault("copy_binding_query_failed");return;}
      struct CopyRestore{Capture *owner;GLint x;bool done{};void Restore()noexcept{if(done)return;done=true;glBindBuffer(GL_COPY_READ_BUFFER,GLuint(x));GLint actual=-1;glGetIntegerv(GL_COPY_READ_BUFFER_BINDING,&actual);if(!NoError()||actual!=x)owner->Fault("copy_binding_restore_failed");}~CopyRestore(){Restore();}} copy{C,oldCopy};
      const auto readBuffer=[&](GLuint id,size_t offset,size_t bytes,void *out){if(!id||glIsBuffer(id)!=GL_TRUE||!NoError())return false;glBindBuffer(GL_COPY_READ_BUFFER,id);GLint actual=-1;glGetIntegerv(GL_COPY_READ_BUFFER_BINDING,&actual);if(!NoError()||GLuint(actual)!=id)return false;GLint64 n=0;glGetBufferParameteri64v(GL_COPY_READ_BUFFER,GL_BUFFER_SIZE,&n);if(!NoError()||n<0||offset>size_t(n)||bytes>size_t(n)-offset)return false;glGetBufferSubData(GL_COPY_READ_BUFFER,GLintptr(offset),GLsizeiptr(bytes),out);return NoError();};
      if(!readBuffer(vbo,vb,VBytes,C->Vertices.data())||!readBuffer(ebo,eb,EBytes,C->Indices.data())||std::memcmp(C->Vertices.data(),cpu->vertices.data(),VBytes)||std::memcmp(C->Indices.data(),cpu->indices.data(),EBytes)){C->Fault("actual_GPU_source_bytes_mismatch");return;}
      for(size_t n=0;n<size_t(count);++n)if(C->Indices[n]>=cpu->vertices.size()){C->Fault("actual_source_index_invalid");return;}
      Row["indices"]=Json::array();for(size_t n=0;n<size_t(count);++n)Row["indices"].push_back(C->Indices[n]);
      Row["vertices"]=Json::array();for(size_t n=0;n<cpu->vertices.size();++n){const auto &v=C->Vertices[n];Row["vertices"].push_back({v.px,v.py,v.pz,v.faceIndex,v.u,v.v,v.skyLight,v.blockLight,v.wetness,v.lightPreview});}
      Row["material_texture_slot"]=C->Texture(program);Row["material_texture_binding"]=SafeTexture(program,"texture0");Row["medium_consumer"]=MediumConsumer(program,C->Floor.Map);
      if(!NestedOkay(Row["medium_consumer"]))QueryFailed=true;
      Row["material_source_join"]="MISSING_BLOCK_FACE_STEM_AUTHORED_FILE_FEED";Row["medium_page_stamp_join"]="MISSING_QUALIFIED_SOURCE_STAMPS_AND_RAY_COVERAGE";
      if(C->Floor.Data.contains("medium_sources_before"))Row["floor_page_stamps_diagnostic_only"]=C->Floor.Data["medium_sources_before"];
      copy.Restore();
      const auto postSourceRead=ReadContract::Get();Row["source_read_restore"]=EntryRead.Same(postSourceRead);
      if(C->Refusal||QueryFailed||!NoError()||!EntryRead.Same(postSourceRead)){C->Fault("source_setup_query_or_restore_failed_before_arm");return;}
      for(const char *required:{"uDebugFluidFragmentMarker","uDebugTransparentFragmentMarker","uFluidAlpha","uGreedyShaderMode","uAlphaCutout"})if(Row["uniforms"][required].is_null()){C->Fault("required_shader_control_missing");return;}
      Arm=glGetUniformLocation(program,"uWestTransparentArm");PixelLoc=glGetUniformLocation(program,"uWestTransparentPixel");if(Arm<0||PixelLoc<0||!C->Buffer){C->Fault("opt_in_GLSL430_interface_missing");return;}
      // Save and validate all rollback state before the first write.
      glGetUniformiv(program,Arm,&OldArm);glGetUniformiv(program,PixelLoc,OldPixel);glGetIntegerv(GL_SHADER_STORAGE_BUFFER_BINDING,&OldGeneric);
      glGetIntegeri_v(GL_SHADER_STORAGE_BUFFER_BINDING,1,&OldIndexed);glGetInteger64i_v(GL_SHADER_STORAGE_BUFFER_START,1,&OldStart);glGetInteger64i_v(GL_SHADER_STORAGE_BUFFER_SIZE,1,&OldSize);
      if(!NoError()||OldArm!=0||OldGeneric<0||OldIndexed<0||OldStart<0||OldSize<0||
         (OldGeneric&&glIsBuffer(GLuint(OldGeneric))!=GL_TRUE)||(OldIndexed&&glIsBuffer(GLuint(OldIndexed))!=GL_TRUE)||
         (!OldIndexed&&(OldStart||OldSize))||GLuint(OldIndexed)==C->Buffer||!NoError()){C->Fault("rollback_state_not_qualified_before_arm");return;}
      if(OldIndexed){
        GLint copyBefore=-1,copyActual=-1,alignment=0;GLint64 backing=-1;glGetIntegerv(GL_COPY_READ_BUFFER_BINDING,&copyBefore);glGetIntegerv(GL_SHADER_STORAGE_BUFFER_OFFSET_ALIGNMENT,&alignment);
        if(!NoError()||copyBefore<0||alignment<=0){C->Fault("old_indexed_backing_query_not_qualified");return;}
        glBindBuffer(GL_COPY_READ_BUFFER,GLuint(OldIndexed));glGetIntegerv(GL_COPY_READ_BUFFER_BINDING,&copyActual);
        bool inspected=NoError()&&copyActual==OldIndexed;if(inspected){glGetBufferParameteri64v(GL_COPY_READ_BUFFER,GL_BUFFER_SIZE,&backing);inspected=NoError()&&backing>=0;}
        glBindBuffer(GL_COPY_READ_BUFFER,GLuint(copyBefore));glGetIntegerv(GL_COPY_READ_BUFFER_BINDING,&copyActual);
        const bool restored=NoError()&&copyActual==copyBefore;
        if(!inspected||!restored||OldStart>backing||(OldSize==0?OldStart!=0:(OldSize>backing-OldStart||OldStart%alignment!=0))){C->Fault("old_indexed_range_not_restorable_before_arm");return;}
      }
      Saved=true;RestoreConfirmed=false;C->Storage.Program=Program;Row["setup"]={{"rollback_saved",true},{"old_generic",OldGeneric},{"old_indexed",OldIndexed},{"old_start",OldStart},{"old_size",OldSize},{"armed",false}};
      glBindBuffer(GL_SHADER_STORAGE_BUFFER,C->Buffer);GLint generic=-1;GLint64 bytes=-1;
      glGetIntegerv(GL_SHADER_STORAGE_BUFFER_BINDING,&generic);glGetBufferParameteri64v(GL_SHADER_STORAGE_BUFFER,GL_BUFFER_SIZE,&bytes);
      if(!NoError()||GLuint(generic)!=C->Buffer||bytes!=sizeof(C->Words)){C->Fault("owned_SSBO_not_valid_before_upload");Restore();return;}
      C->Words.fill(0);C->Words[2]=0x57545031u;C->Words[3]=uint32_t(C->IssueCount-1);glBufferSubData(GL_SHADER_STORAGE_BUFFER,0,sizeof(C->Words),C->Words.data());
      if(!NoError()){C->Fault("owned_SSBO_upload_failed_before_arm");Restore();return;}
      glBindBufferBase(GL_SHADER_STORAGE_BUFFER,1,C->Buffer);GLint indexed=-1;GLint64 start=-1,size=-1;
      glGetIntegeri_v(GL_SHADER_STORAGE_BUFFER_BINDING,1,&indexed);glGetInteger64i_v(GL_SHADER_STORAGE_BUFFER_START,1,&start);glGetInteger64i_v(GL_SHADER_STORAGE_BUFFER_SIZE,1,&size);
      Row["setup"]["own_indexed"]=indexed;Row["setup"]["own_start"]=start;Row["setup"]["own_size"]=size;
      if(!NoError()||GLuint(indexed)!=C->Buffer||start!=0||size!=0){C->Fault("own_indexed_base_not_verified_before_arm");Restore();return;}
      // Whole-store Base sentinel is START=SIZE=0; generic store bytes were checked above.
      UniformsTouched=true;glUniform2i(PixelLoc,640,360);GLint pixel[2]{},arm=-1,current=-1;
      glGetUniformiv(program,PixelLoc,pixel);glGetUniformiv(program,Arm,&arm);glGetIntegerv(GL_CURRENT_PROGRAM,&current);
      if(!NoError()||pixel[0]!=640||pixel[1]!=360||arm!=OldArm||GLuint(current)!=Program){C->Fault("pixel_uniform_setup_failed_before_arm");Restore();return;}
      C->Storage.SafeToDelete=false;Armed=true; // ownership survives until proven disarm and rollback.
      glUniform1i(Arm,1);glGetUniformiv(program,Arm,&arm);glGetIntegeri_v(GL_SHADER_STORAGE_BUFFER_BINDING,1,&indexed);glGetIntegerv(GL_SHADER_STORAGE_BUFFER_BINDING,&generic);
      glGetInteger64i_v(GL_SHADER_STORAGE_BUFFER_START,1,&start);glGetInteger64i_v(GL_SHADER_STORAGE_BUFFER_SIZE,1,&size);
      if(!NoError()||arm!=1||GLuint(indexed)!=C->Buffer||GLuint(generic)!=C->Buffer||start!=0||size!=0){C->Fault("arm_transaction_failed_rolled_back_before_draw");Restore();return;}
      Row["setup"]["armed"]=true;
    }catch(...){if(C)C->Fault("issue_setup_exception");Restore();}
  }
  bool Disarm()noexcept{GLint current=-1;glGetIntegerv(GL_CURRENT_PROGRAM,&current);if(!NoError()||current<0||!Program||glIsProgram(Program)!=GL_TRUE||!NoError())return false;
    const GLint loc=glGetUniformLocation(Program,"uWestTransparentArm");if(loc<0)return NoError();
    glUseProgram(Program);glUniform1i(loc,0);GLint arm=-1;glGetUniformiv(Program,loc,&arm);const bool off=NoError()&&arm==0;
    glUseProgram(GLuint(current));return NoError()&&off;
  }
  void Quarantine(const char *why)noexcept{if(C){C->Fault(why);C->Storage.Program=Program;C->Storage.SafeToDelete=false;C->Storage.Hold();}
    else west_transparent_guard::RefuseProgram(Program);
    Armed=false;Saved=false;UniformsTouched=false;RestoreConfirmed=false;
  }
  void Restore()noexcept{if(!Saved)return;
    // Never release index1, generic binding or storage before proving arm0.
    if(!Disarm()){Quarantine("disarm_unconfirmed_store_retained_to_context_end");return;}
    bool okay=NoError();GLint current=-1;glGetIntegerv(GL_CURRENT_PROGRAM,&current);okay=NoError()&&current>=0&&okay;
    if(UniformsTouched){glUseProgram(Program);glUniform2iv(PixelLoc,1,OldPixel);GLint pixel[2]{},arm=-1;glGetUniformiv(Program,PixelLoc,pixel);glGetUniformiv(Program,Arm,&arm);
      okay=NoError()&&arm==0&&pixel[0]==OldPixel[0]&&pixel[1]==OldPixel[1]&&okay;if(current>=0)glUseProgram(GLuint(current));UniformsTouched=false;}
    if(OldIndexed&&OldSize>0)glBindBufferRange(GL_SHADER_STORAGE_BUFFER,1,GLuint(OldIndexed),OldStart,OldSize);else glBindBufferBase(GL_SHADER_STORAGE_BUFFER,1,GLuint(OldIndexed));
    glBindBuffer(GL_SHADER_STORAGE_BUFFER,GLuint(OldGeneric));GLint generic=-1,indexed=-1,program=-1;GLint64 start=-1,size=-1;
    glGetIntegerv(GL_SHADER_STORAGE_BUFFER_BINDING,&generic);glGetIntegeri_v(GL_SHADER_STORAGE_BUFFER_BINDING,1,&indexed);glGetInteger64i_v(GL_SHADER_STORAGE_BUFFER_START,1,&start);glGetInteger64i_v(GL_SHADER_STORAGE_BUFFER_SIZE,1,&size);glGetIntegerv(GL_CURRENT_PROGRAM,&program);
    okay=NoError()&&generic==OldGeneric&&indexed==OldIndexed&&start==OldStart&&size==OldSize&&program==current&&okay;
    if(!okay){Quarantine("ordinary_binding_restore_unconfirmed_store_retained");return;}
    Armed=false;Saved=false;RestoreConfirmed=true;if(C)C->Storage.SafeToDelete=true;
  }
  bool SafeForDraw()noexcept{
    if(!Enabled()&&!west_transparent_guard::State.Blocked)return true;
    if(!west_transparent_guard::AllowProgramUse(Program))return false;
    bool own=false;GLint current=-1,arm=-1;glGetIntegerv(GL_CURRENT_PROGRAM,&current);
    const GLint loc=Program?glGetUniformLocation(Program,"uWestTransparentArm"):-1;
    if(!NoError()||GLuint(current)!=Program){Quarantine("actual_issue_program_unverified");return false;}
    if(loc<0)return west_transparent_guard::AllowByEvidence(west_transparent_guard::State.Blocked,false,RestoreConfirmed&&!Saved);
    glGetUniformiv(Program,loc,&arm);if(!NoError()){Quarantine("actual_issue_arm_unverified");return false;}
    if(Armed&&C){GLint indexed=-1,generic=-1;GLint64 start=-1,size=-1,bytes=-1;glGetIntegeri_v(GL_SHADER_STORAGE_BUFFER_BINDING,1,&indexed);glGetIntegerv(GL_SHADER_STORAGE_BUFFER_BINDING,&generic);
      glGetInteger64i_v(GL_SHADER_STORAGE_BUFFER_START,1,&start);glGetInteger64i_v(GL_SHADER_STORAGE_BUFFER_SIZE,1,&size);glGetBufferParameteri64v(GL_SHADER_STORAGE_BUFFER,GL_BUFFER_SIZE,&bytes);
      own=NoError()&&arm==1&&GLuint(indexed)==C->Buffer&&GLuint(generic)==C->Buffer&&start==0&&size==0&&bytes==sizeof(C->Words);
      if(own)return west_transparent_guard::AllowByEvidence(false,true,false);
      if(C)C->Fault("issue_boundary_own_binding_changed");Restore();if(!RestoreConfirmed)return false;
    }else if(arm!=0){if(!Disarm()){Quarantine("nonzero_entry_arm_cannot_be_disabled");return false;}arm=0;}
    glGetIntegerv(GL_CURRENT_PROGRAM,&current);glGetUniformiv(Program,loc,&arm);const bool normal=NoError()&&GLuint(current)==Program&&arm==0&&RestoreConfirmed&&!Saved;
    if(!normal){Quarantine("ordinary_actual_issue_not_proven");return false;}
    return west_transparent_guard::AllowByEvidence(west_transparent_guard::State.Blocked,false,true);
  }
  void Refuse()noexcept{if(C)C->Fault("diagnostic_command_refused_no_GPU_issue");}
  void Finish()noexcept{if(!C||Finished)return;Finished=true;try{
    if(Armed){GLint indexed=-1,generic=-1;GLint64 size=-1;glGetIntegeri_v(GL_SHADER_STORAGE_BUFFER_BINDING,1,&indexed);glGetIntegerv(GL_SHADER_STORAGE_BUFFER_BINDING,&generic);
      if(!NoError()||GLuint(indexed)!=C->Buffer||GLuint(generic)!=C->Buffer){C->Fault("SSBO_owner_changed_during_draw");Restore();return;}
      glGetBufferParameteri64v(GL_SHADER_STORAGE_BUFFER,GL_BUFFER_SIZE,&size);if(!NoError()||size!=sizeof(C->Words)){C->Fault("SSBO_store_changed_during_draw");Restore();return;}
      glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT|GL_BUFFER_UPDATE_BARRIER_BIT);glGetBufferSubData(GL_SHADER_STORAGE_BUFFER,0,sizeof(C->Words),C->Words.data());if(!NoError()){C->Fault("SSBO_readback_failed");Restore();return;}
      if(C->Words[2]!=0x57545031u||C->Words[3]!=Row["issue_ordinal"].get<uint32_t>())C->Fault("observer_storage_identity_changed");
      Row["shader_invocations"]=C->Words[0];Row["fragment_overflow"]=C->Words[1];if(C->Words[0]>MaxFragments||C->Words[1])C->Fault("fragment_candidate_overflow");Row["fragment_words"]=Json::array();
      for(size_t n=0;n<std::min(size_t(C->Words[0]),MaxFragments);++n){if(C->Words[4+n*32]>=uint32_t(Row["index_count"].get<GLsizei>()/3)||C->Words[5+n*32]==0||C->Words[5+n*32]>8)C->Fault("unclassified_shader_invocation");Json words=Json::array();for(size_t k=0;k<32;++k)words.push_back(C->Words[4+n*32+k]);Row["fragment_words"].push_back(std::move(words));}}
    Restore();Row["after"]=PixelState();if(!PixelOkay(Row["after"]))C->Fault("after_issue_pixel_error");Row["identity_after"]=Identity(C->Floor.World,Coord,Binding);
    if(Row.contains("opaque_guard_before")){Row["opaque_guard_after"]=OpaqueGuard(Program);if(Row["opaque_guard_before"]!=Row["opaque_guard_after"])C->Fault("opaque_guard_source_changed");}
    Row["source_identity_unchanged"]=Row["identity_before"]==Row["identity_after"];
    Row["uniforms_unchanged"]=Row["uniforms"]==Inputs(Program);
    Row["attributes_unchanged"]=Row["attributes"]==Attributes(Vbo,Ebo,VBase);
    if(QueryFailed||!NestedOkay(Row["state"])||!Row["attributes_unchanged"].get<bool>()||!Row["source_identity_unchanged"].get<bool>()||!Row["uniforms_unchanged"].get<bool>())C->Fault("same_draw_source_or_uniform_changed");
    if(VBytes&&EBytes){GLint old=0;glGetIntegerv(GL_COPY_READ_BUFFER_BINDING,&old);const bool same=C->Match(Vbo,VBase,C->Vertices.data(),VBytes)&&C->Match(Ebo,EBase,C->Indices.data(),EBytes);glBindBuffer(GL_COPY_READ_BUFFER,GLuint(old));Row["GPU_source_bytes_unchanged"]=same;if(!same)C->Fault("same_draw_GPU_source_changed");C->Texture(Program,true);if(Row["material_texture_binding"]!=SafeTexture(Program,"texture0"))C->Fault("same_draw_material_binding_changed");}
    Row["observer_GL_error_after"]=glGetError();if(QueryFailed||Row["observer_GL_error_after"]!=GL_NO_ERROR)C->Fault("observer_GL_error");
    C->Data["issues"].push_back(std::move(Row));
  }catch(...){C->Fault("issue_finish_exception");Restore();}}
  ~Draw(){Finish();Restore();}Draw(const Draw&)=delete;Draw&operator=(const Draw&)=delete;
};
#else
struct Scope{void Finish()noexcept{}};
inline void Pass(GreedyShaderMode,float)noexcept{}
inline void Backend(bool,const char*,bool)noexcept{}
inline void Unsupported(bool,const char*)noexcept{}
struct Draw{template<class...Args>explicit Draw(Args&&...)noexcept{}bool SafeForDraw()noexcept{return true;}void Refuse()noexcept{}void Finish()noexcept{}};
#endif
} // namespace cutum::west_transparent_packet
