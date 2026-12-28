#pragma once
// Test-only GL instantiation of the exact production R8 headers. No fake query results.
#include "Render/Diagnostics/WestWetPacketObservation.h"
#include "World/Adapters/WorldRenderReadAdapter.h"
#include "World/Core/World.h"
#include "Core/Platform/Log.h"
#include <GLFW/glfw3.h>
#include <filesystem>
#include <stdexcept>
namespace cutum::west_transparent_test_calls {
inline PFNGLBINDBUFFERPROC RealBind{};
inline PFNGLUNIFORM1IPROC RealUniform{};
inline bool DropPboZero{},DropArmZero{};
inline GLint ArmLocation{-1};
inline size_t DroppedPbo{},DroppedArm{},TextureTransfers{},ForwardedWrites{};
inline void APIENTRY Bind(GLenum target,GLuint name){
  ++ForwardedWrites;if(DropPboZero&&target==GL_PIXEL_PACK_BUFFER&&name==0){DropPboZero=false;++DroppedPbo;return;}RealBind(target,name);
}
inline void APIENTRY Uniform(GLint location,GLint value){
  ++ForwardedWrites;if(DropArmZero&&location==ArmLocation&&value==0){DropArmZero=false;++DroppedArm;return;}RealUniform(location,value);
}
inline void APIENTRY Texture(GLenum target,GLint level,GLenum format,GLenum type,void *output){
  ++TextureTransfers;::glGetTexImage(target,level,format,type,output);
}
}
// Unique namespaces prevent ODR collisions with unmodified engine object TUs.
#pragma push_macro("glBindBuffer")
#pragma push_macro("glUniform1i")
#pragma push_macro("glGetTexImage")
#undef glBindBuffer
#undef glUniform1i
#undef glGetTexImage
#define glBindBuffer cutum::west_transparent_test_calls::Bind
#define glUniform1i cutum::west_transparent_test_calls::Uniform
#define glGetTexImage cutum::west_transparent_test_calls::Texture
#define west_transparent_guard west_transparent_gl_test_guard
#define west_transparent_packet west_transparent_gl_test_packet
#include "Render/Diagnostics/WestTransparentPacketObservation.h"
#undef west_transparent_packet
#undef west_transparent_guard
#pragma pop_macro("glGetTexImage")
#pragma pop_macro("glUniform1i")
#pragma pop_macro("glBindBuffer")
namespace cutum::west_transparent_state_fixture {
namespace packet=west_transparent_gl_test_packet;
namespace guard=west_transparent_gl_test_guard;
namespace calls=west_transparent_test_calls;
using Json=nlohmann::json;
namespace fs=std::filesystem;
inline void Need(bool value,const char *why){if(!value)throw std::runtime_error(why);}
struct Env {
 std::array<std::string,3> Old;std::array<bool,3> Had{};
 static constexpr const char *Names[3]={"CUBA_WEST_TRANSPARENT_PACKET_PATH","CUBA_WEST_WET_PACKET_PATH","CUBA_WEST_WET_PACKET_WORLD"};
 Env(){for(size_t i=0;i<3;++i)if(const auto *v=std::getenv(Names[i])){Old[i]=v;Had[i]=true;}}
 void Set(const fs::path &path,bool on=true){_putenv_s(Names[0],on?path.string().c_str():"");_putenv_s(Names[1],on?"state-floor-not-native.json":"");_putenv_s(Names[2],on?"state-fixture":"");}
 ~Env(){for(size_t i=0;i<3;++i)_putenv_s(Names[i],Had[i]?Old[i].c_str():"");}
};
struct Context {
 GLFWwindow *Window{};
 explicit Context(int major,int minor){
  Need(glfwInit()==GLFW_TRUE,"actual GLFW init");glfwDefaultWindowHints();
  glfwWindowHint(GLFW_VISIBLE,GLFW_FALSE);glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR,major);glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR,minor);
  glfwWindowHint(GLFW_OPENGL_PROFILE,GLFW_OPENGL_CORE_PROFILE);glfwWindowHint(GLFW_DEPTH_BITS,24);glfwWindowHint(GLFW_STENCIL_BITS,8);glfwWindowHint(GLFW_SAMPLES,0);
  Window=glfwCreateWindow(1280,720,"West transparent actual GL state fixture",nullptr,nullptr);
  if(!Window){glfwTerminate();throw std::runtime_error("required actual GL context unavailable");}
  glfwMakeContextCurrent(Window);glewExperimental=GL_TRUE;Need(glewInit()==GLEW_OK,"actual GLEW init");
  for(int n=0;n<16&&glGetError()!=GL_NO_ERROR;++n){}Need(glGetError()==GL_NO_ERROR,"bounded GLEW error drain");
  calls::RealBind=glBindBuffer;calls::RealUniform=glUniform1i;glViewport(0,0,1280,720);
  guard::ContextCreated(reinterpret_cast<uintptr_t>(Window));
 }
 Json Profile()const{GLint a=-1,b=-1;glGetIntegerv(GL_MAJOR_VERSION,&a);glGetIntegerv(GL_MINOR_VERSION,&b);return {{"major",a},{"minor",b},{"version",reinterpret_cast<const char*>(glGetString(GL_VERSION))},{"GLSL",reinterpret_cast<const char*>(glGetString(GL_SHADING_LANGUAGE_VERSION))},{"renderer",reinterpret_cast<const char*>(glGetString(GL_RENDERER))}};}
 void Destroy(){if(Window){const auto token=reinterpret_cast<uintptr_t>(Window);glfwDestroyWindow(Window);Window=nullptr;guard::ContextDestroyed(token);}glfwTerminate();}
 ~Context(){Destroy();}
};
inline GLuint Shader(GLenum kind,const char *text){GLuint s=glCreateShader(kind);glShaderSource(s,1,&text,nullptr);glCompileShader(s);GLint good=0;glGetShaderiv(s,GL_COMPILE_STATUS,&good);Need(good==GL_TRUE,"actual state shader compiles");return s;}
inline GLuint Program(){
 const char *v="#version 430 core\nvoid main(){vec2 p[3]=vec2[](vec2(-1,-1),vec2(3,-1),vec2(-1,3));gl_Position=vec4(p[gl_VertexID],0,1);}";
 const char *f="#version 430 core\nlayout(std430,binding=1) buffer B{uint words[];};uniform int uWestTransparentArm;uniform ivec2 uWestTransparentPixel;uniform sampler2D texture0;uniform sampler2D uOpaqueDepthMap;uniform float uOpaqueDepthGuard;uniform vec2 uOpaqueDepthScreenSize;uniform float uOpaqueDepthBias;out vec4 color;void main(){vec4 c=texelFetch(texture0,ivec2(0),0);if(uOpaqueDepthGuard>0.)c.r+=texture(uOpaqueDepthMap,gl_FragCoord.xy/uOpaqueDepthScreenSize).r*uOpaqueDepthBias;if(uWestTransparentArm!=0&&ivec2(gl_FragCoord.xy)==uWestTransparentPixel)atomicAdd(words[0],1u);color=c;}";
 GLuint p=glCreateProgram(),vs=Shader(GL_VERTEX_SHADER,v),fs=Shader(GL_FRAGMENT_SHADER,f);glAttachShader(p,vs);glAttachShader(p,fs);glLinkProgram(p);GLint okay=0;glGetProgramiv(p,GL_LINK_STATUS,&okay);glDeleteShader(vs);glDeleteShader(fs);Need(okay==GL_TRUE,"actual state program links");glUseProgram(p);return p;
}
inline GLuint Buffer(size_t bytes){GLuint id=0;glGenBuffers(1,&id);glBindBuffer(GL_SHADER_STORAGE_BUFFER,id);glBufferData(GL_SHADER_STORAGE_BUFFER,GLsizeiptr(bytes),nullptr,GL_DYNAMIC_COPY);Need(id&&glGetError()==GL_NO_ERROR,"actual bounded GL buffer");return id;}
inline GLuint Texture(bool storage){GLuint id=0;glGenTextures(1,&id);glActiveTexture(GL_TEXTURE0);glBindTexture(GL_TEXTURE_2D,id);glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_NEAREST);glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_NEAREST);glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_BASE_LEVEL,0);glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAX_LEVEL,0);if(storage){std::array<uint8_t,32> data{};data.fill(127);glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA8,4,2,0,GL_RGBA,GL_UNSIGNED_BYTE,data.data());}return id;}
inline Json State(GLuint program){auto s=packet::ReadContract::Get().Row();GLint arm=-1,pixel[2]{},generic=-1,indexed=-1,current=-1;GLint64 start=-1,size=-1;glGetUniformiv(program,glGetUniformLocation(program,"uWestTransparentArm"),&arm);glGetUniformiv(program,glGetUniformLocation(program,"uWestTransparentPixel"),pixel);glGetIntegerv(GL_CURRENT_PROGRAM,&current);glGetIntegerv(GL_SHADER_STORAGE_BUFFER_BINDING,&generic);glGetIntegeri_v(GL_SHADER_STORAGE_BUFFER_BINDING,1,&indexed);glGetInteger64i_v(GL_SHADER_STORAGE_BUFFER_START,1,&start);glGetInteger64i_v(GL_SHADER_STORAGE_BUFFER_SIZE,1,&size);s["transaction"]={arm,pixel[0],pixel[1],generic,indexed,start,size,current};return s;}
inline void ManualRollback(packet::Draw &d,packet::Capture &c,GLuint program){
 // Authored entry conditions for the actual production Restore/Disarm/SafeForDraw methods.
 // This does not claim that the full production source-capture Draw constructor ran.
 d.C=&c;d.Program=program;d.Arm=glGetUniformLocation(program,"uWestTransparentArm");d.PixelLoc=glGetUniformLocation(program,"uWestTransparentPixel");
 glGetUniformiv(program,d.Arm,&d.OldArm);glGetUniformiv(program,d.PixelLoc,d.OldPixel);glGetIntegerv(GL_SHADER_STORAGE_BUFFER_BINDING,&d.OldGeneric);glGetIntegeri_v(GL_SHADER_STORAGE_BUFFER_BINDING,1,&d.OldIndexed);glGetInteger64i_v(GL_SHADER_STORAGE_BUFFER_START,1,&d.OldStart);glGetInteger64i_v(GL_SHADER_STORAGE_BUFFER_SIZE,1,&d.OldSize);
 d.Saved=true;d.RestoreConfirmed=false;d.UniformsTouched=true;d.Armed=true;d.Finished=true;c.Storage.SafeToDelete=false;c.Storage.Program=program;
 glBindBuffer(GL_SHADER_STORAGE_BUFFER,c.Buffer);std::array<uint32_t,packet::WordCount> zero{};glBufferSubData(GL_SHADER_STORAGE_BUFFER,0,sizeof(zero),zero.data());glBindBufferBase(GL_SHADER_STORAGE_BUFFER,1,c.Buffer);glUniform2i(d.PixelLoc,640,360);glUniform1i(d.Arm,1);
}
inline int Run(const char *argv0,const char *repository,const char *output){
 const fs::path path=fs::absolute(output);if(fs::exists(path))return 1;fs::create_directories(path.parent_path());
 Json report={{"schema","s6.02.r8-actual-GL-state.v1"},{"status","FAIL"},{"rows",Json::array()},{"ordinary_native_source_capture","SEPARATE_REQUIRED_NATIVE_CASE"},{"header_instantiation","Exact production headers in test-only namespaces, with call-forwarding failures; actual GL queries/results, no CPU GL substitute."}};
 const std::array<const char*,9> ids={"env_off_no_state_change","pack_positive_actual_transfer","pack_PBO_drop_refuses_transfer","pack_drift_refuses_transfer","opaque_guard_bounded_transfer_restore","required_texture_level0","actual_arm_GPU_write_and_restore","unsupported_viewport_INCOMPLETE","sticky_quarantine_scope_frame_context"};report["expected_cases"]=ids;
 auto pass=[&](size_t n,Json raw){report["rows"].push_back({{"id",ids[n]},{"status","PASS"},{"actual",std::move(raw)}});};
 CubatariumSetSuppressErrorDialogs(true);CubatariumInitLogging(argv0,false);int rc=1;Env env;
 try{
  {Context probe(3,3);report["requested3_3_actual_capability"]=probe.Profile();}
  Context context(4,3);report["safety_context"]=context.Profile();Need(report["safety_context"]["major"].get<int>()>4||(report["safety_context"]["major"]==4&&report["safety_context"]["minor"].get<int>()>=3),"actual GL4.3 safety context, no CPU fallback");
  GLuint program=Program(),vao=0;glGenVertexArrays(1,&vao);glBindVertexArray(vao);Texture(true);glUniform1i(glGetUniformLocation(program,"texture0"),0);glUniform2i(glGetUniformLocation(program,"uWestTransparentPixel"),7,9);glUniform1i(glGetUniformLocation(program,"uWestTransparentArm"),0);
  UWorld world(nullptr,nullptr);UWorldRenderReadAdapter worldView(world);UFluidSurfaceMap map;UCamera camera(glm::vec3(18,-41.88f,51));camera.SetViewportSize(1280,720);west_wet_packet::Frame floor(worldView,map,"actual_GL_state_fixture",camera,1);floor.Attempted=true;floor.Data["raw_words"]={1};west_wet_packet::Active=&floor;west_wet_packet::Done()=false;
  packet::QueryFailed=false;env.Set(path.parent_path()/"env-off-absent.json",false);const auto before=State(program);const auto writes=calls::ForwardedWrites;{packet::Scope scope;packet::Draw draw(0,{},0,false,program,0,0,0,0,0,"cpu_staging",nullptr);Need(!scope.Owned&&draw.SafeForDraw(),"env OFF is ordinary");}Need(State(program)==before&&calls::ForwardedWrites==writes,"env OFF has no GL writes or state side effects");pass(0,{{"state_unchanged",true},{"forwarded_writes_delta",calls::ForwardedWrites-writes}});
  GLuint pbo=0;glGenBuffers(1,&pbo);glBindBuffer(GL_PIXEL_PACK_BUFFER,pbo);glBufferData(GL_PIXEL_PACK_BUFFER,1024,nullptr,GL_STATIC_READ);std::array<GLint,8> original{{8,7,1,1,11,2,1,1}};for(size_t i=0;i<8;++i)glPixelStorei(packet::ReadContract::Names[i],original[i]);
  packet::QueryFailed=false;const auto packBefore=packet::ReadContract::Get();size_t transfers=0;std::array<uint8_t,4> sample{};{packet::PackHostRead pack;Need(pack.Prepared&&packet::HostTransfer(pack,[&]{++transfers;glReadPixels(640,360,1,1,GL_RGBA,GL_UNSIGNED_BYTE,sample.data());}),"actual pack transfer");}Need(transfers==1&&packBefore.Same(packet::ReadContract::Get())&&!packet::QueryFailed,"actual transfer and exact PACK8/PBO restore");pass(1,{{"transfers",transfers},{"rgba",sample},{"exact_restore",true}});
  packet::QueryFailed=false;calls::DropPboZero=true;transfers=0;{packet::PackHostRead pack;Need(!pack.Prepared&&!packet::HostTransfer(pack,[&]{++transfers;glReadPixels(640,360,1,1,GL_RGBA,GL_UNSIGNED_BYTE,sample.data());}),"unverified PBO forbids transfer");}Need(transfers==0&&calls::DroppedPbo==1&&packBefore.Same(packet::ReadContract::Get()),"actual PBO remains bound and transfer is refused");pass(2,{{"dropped_PBO_bind0",calls::DroppedPbo},{"transfer_callbacks",transfers}});
  packet::QueryFailed=false;transfers=0;{packet::PackHostRead pack;Need(pack.Prepared,"pack initially prepared");glPixelStorei(GL_PACK_ROW_LENGTH,17);Need(!packet::HostTransfer(pack,[&]{++transfers;glReadPixels(640,360,1,1,GL_RGBA,GL_UNSIGNED_BYTE,sample.data());}),"per-transfer effective pack recheck");}Need(!transfers&&packBefore.Same(packet::ReadContract::Get()),"pack drift callback refused and original restored");pass(3,{{"transfer_callbacks",transfers},{"exact_restore",true}});
  glBindBuffer(GL_PIXEL_PACK_BUFFER,0);for(size_t i=0;i<8;++i)glPixelStorei(packet::ReadContract::Names[i],packet::PackHostRead::Expected[i]);
  packet::QueryFailed=false;
  GLuint depthTex=0,depthFbo=0;glGenTextures(1,&depthTex);glActiveTexture(GL_TEXTURE1);glBindTexture(GL_TEXTURE_2D,depthTex);
  glTexImage2D(GL_TEXTURE_2D,0,GL_DEPTH_COMPONENT24,1280,720,0,GL_DEPTH_COMPONENT,GL_UNSIGNED_INT,nullptr);
  glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_NEAREST);glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE);glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_COMPARE_MODE,GL_NONE);glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_BASE_LEVEL,0);glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAX_LEVEL,0);
  glGenFramebuffers(1,&depthFbo);glBindFramebuffer(GL_FRAMEBUFFER,depthFbo);glFramebufferTexture2D(GL_FRAMEBUFFER,GL_DEPTH_ATTACHMENT,GL_TEXTURE_2D,depthTex,0);glDrawBuffer(GL_NONE);glReadBuffer(GL_NONE);
  Need(glCheckFramebufferStatus(GL_FRAMEBUFFER)==GL_FRAMEBUFFER_COMPLETE,"actual opaque guard depth source");glClearDepth(.5);glClear(GL_DEPTH_BUFFER_BIT);glDeleteFramebuffers(1,&depthFbo);
  glUniform1i(glGetUniformLocation(program,"uOpaqueDepthMap"),1);glUniform1f(glGetUniformLocation(program,"uOpaqueDepthGuard"),1);glUniform2f(glGetUniformLocation(program,"uOpaqueDepthScreenSize"),1280,720);glUniform1f(glGetUniformLocation(program,"uOpaqueDepthBias"),0);glActiveTexture(GL_TEXTURE0);
  const auto guardBefore=packet::ReadContract::Get();const auto guardPixels=packet::OpaqueGuard(program);
  Need(guardPixels["status"]=="CAPTURED_SOURCE_OPERAND_REPLAY_REQUIRED"&&guardBefore.Same(packet::ReadContract::Get())&&!packet::QueryFailed,"actual bounded opaque-depth source read and exact read/pack restore");
  for(const auto &v:guardPixels["depths"])Need(std::abs(v.get<float>()-.5f)<=1e-6f,"D24 source clear matches original depth gate");pass(4,{{"depth_source",guardPixels},{"restore",true}});
  packet::QueryFailed=false;env.Set(path.parent_path()/"level0-positive.json");Texture(true);{packet::Scope scope;Need(scope.Owned&&packet::Active,"real positive Capture");const auto start=calls::TextureTransfers;const auto slot=scope.Owned->Texture(program);Need(slot==0&&!scope.Owned->Refusal&&calls::TextureTransfers>start&&!scope.Owned->Data["textures"][0]["levels"].empty(),"positive actual texture level0 transferred");}
  packet::QueryFailed=false;env.Set(path.parent_path()/"level0-refusal.json");Texture(false);{packet::Scope scope;Need(bool(scope.Owned),"real zero-level Capture");const auto start=calls::TextureTransfers;Need(scope.Owned->Texture(program)==packet::MaxTextures&&scope.Owned->Refusal&&calls::TextureTransfers==start,"empty actual level0 refused before texture host transfer");}pass(5,{{"positive_real_texture_transfer",true},{"zero_level_real_query_refused_before_transfer",true}});Texture(true);
  packet::QueryFailed=false;env.Set(path.parent_path()/"rollback.json");GLint alignment=0;glGetIntegerv(GL_SHADER_STORAGE_BUFFER_OFFSET_ALIGNMENT,&alignment);Need(alignment>0&&alignment<1048576,"bounded actual indexed alignment");GLuint oldIndexed=Buffer(size_t(alignment)+64),oldGeneric=Buffer(64);glBindBufferRange(GL_SHADER_STORAGE_BUFFER,1,oldIndexed,alignment,64);glBindBuffer(GL_SHADER_STORAGE_BUFFER,oldGeneric);
  {packet::Scope scope;Need(scope.Owned&&packet::Active,"real rollback Capture");const auto state=State(program);packet::Draw draw(0,{},0,false,program,0,0,0,0,0,"cpu_staging",nullptr);ManualRollback(draw,*scope.Owned,program);Need(draw.SafeForDraw(),"actual own armed binding is verified at issue boundary");glDrawArrays(GL_TRIANGLES,0,3);glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT|GL_BUFFER_UPDATE_BARRIER_BIT);uint32_t count=0;glGetBufferSubData(GL_SHADER_STORAGE_BUFFER,0,sizeof(count),&count);Need(count==1&&glGetError()==GL_NO_ERROR,"actual fragment wrote one SSBO counter");draw.Restore();Need(draw.RestoreConfirmed&&State(program)==state&&draw.SafeForDraw(),"actual arm0 and full exact uniform/indexed-range/generic/current-program restore");pass(6,{{"actual_GPU_fragment_counter",count},{"full_state_restored",true},{"setup_scope","authored rollback preconditions, actual production Restore/Disarm/SafeForDraw; full Draw constructor is native-only"}});}
  packet::QueryFailed=false;env.Set(path.parent_path()/"unsupported-viewport.json");glViewport(1,0,1279,720);{packet::Scope scope;Need(scope.Owned&&!packet::Active&&scope.Owned->Refusal&&!scope.Owned->BufferReady,"unsupported viewport owner is not activated");scope.Finish();Need(scope.Owned->Data["status"]=="INCOMPLETE","unsupported scope remains INCOMPLETE");}glViewport(0,0,1280,720);pass(7,{{"unsupported_profile","INCOMPLETE"},{"not_activated",true}});
  packet::QueryFailed=false;env.Set(path.parent_path()/"quarantine.json");GLuint held=0;const uint64_t generation=guard::State.Current.Generation;{packet::Scope scope;Need(scope.Owned&&packet::Active,"real quarantine Capture");held=scope.Owned->Buffer;packet::Draw draw(0,{},0,false,program,0,0,0,0,0,"cpu_staging",nullptr);ManualRollback(draw,*scope.Owned,program);calls::ArmLocation=draw.Arm;calls::DropArmZero=true;draw.Restore();Need(!draw.RestoreConfirmed&&calls::DroppedArm==1&&guard::State.Blocked&&guard::State.Buffer==held&&!scope.Owned->Buffer&&glIsBuffer(held)==GL_TRUE&&!draw.SafeForDraw(),"unconfirmed real arm0 keeps actual store and forbids issue");scope.Finish();Need(!packet::Active&&!guard::AllowProgramUse(program)&&!guard::Acquire(),"sticky refusal survives Active clearing and next frame admission");}
  {packet::Scope next;Need(!next.Owned&&!guard::AllowProgramUse(program),"no second capture or later batch/program use in blocked context");}
  Need(glIsBuffer(held)==GL_TRUE,"held actual buffer was not deleted before context destruction");west_wet_packet::Active=nullptr;context.Destroy();Need(!guard::State.Live&&!guard::State.Blocked&&guard::State.Buffer==0,"only actual destroyed-context hook retires held ownership");{Context fresh(4,3);Need(guard::State.Current.Generation>generation&&guard::Acquire(),"fresh generation reacquires after actual context destruction");GLuint none=0;bool lease=true;Need(guard::Retire(none,lease,true,0,0),"empty fresh lease retires");}pass(8,{{"actual_uniform_zero_drop",calls::DroppedArm},{"held_until_actual_context_destroy",true},{"fresh_generation_acquires",true},{"old_GL_names_queried_after_destroy",false},{"physical_driver_completion_qualified",false}});
  Need(report["rows"].size()==ids.size(),"all finite GL state cases executed");report["status"]="PASS_SCOPED_ACTUAL_GL_STATE";report["native_capture_or_RGBA_acceptance"]=false;rc=0;
 }catch(const std::exception &error){report["error"]=error.what();west_wet_packet::Active=nullptr;rc=1;}
 CubatariumShutdownLogging();std::ofstream out(path);out<<report.dump(2)<<'\n';out.close();return out?rc:1;
}
}
