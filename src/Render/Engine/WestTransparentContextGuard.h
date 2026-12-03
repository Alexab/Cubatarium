#pragma once
#include "Render/GlIncludes.h"
#include <cstdint>
#include <cstdio>
#include <limits>
namespace cutum::west_transparent_guard {
#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
struct ContextKey{uint64_t Generation{},Window{};bool Matches(const ContextKey &x)const noexcept{return Generation==x.Generation&&Window==x.Window;}};
struct ProtocolState{ContextKey Current{},HeldContext{};uint64_t NextGeneration{},Run{},HeldRun{};bool Live{},Blocked{},Lease{};GLuint Buffer{},Program{};};
inline thread_local ProtocolState State;
inline bool KnownContext()noexcept{return State.Live&&State.Current.Generation&&State.Current.Window;}
inline void ContextCreated(uint64_t window)noexcept{
  if(State.NextGeneration==std::numeric_limits<uint64_t>::max()){State.Blocked=true;return;}
  State.Current={++State.NextGeneration,window};State.Live=window!=0;
  // Never recover, rebind or inspect held names in a different context.
}
inline void ContextDestroyed(uint64_t window)noexcept{
  if(!State.Live||State.Current.Window!=window)return;
  if(State.Blocked&&State.HeldContext.Matches(State.Current)){
    std::fprintf(stderr,"[WestTransparentPacket] context_retired gen=%llu window=%llu held_buffer=%u program=%u; driver_completion_unqualified\n",
      static_cast<unsigned long long>(State.Current.Generation),static_cast<unsigned long long>(window),State.Buffer,State.Program);
    State.Buffer=State.Program=0;State.Blocked=false;State.Lease=false;
  }
  State.Live=false;State.Current.Window=0;
}
inline bool AllowProgramUse(GLuint)noexcept{return !State.Blocked;}
inline bool AllowByEvidence(bool blocked,bool own_verified,bool ordinary_verified)noexcept{return !blocked&&(own_verified||ordinary_verified);}
inline bool Acquire()noexcept{if(!KnownContext()||State.Blocked||State.Lease)return false;State.Lease=true;return true;}
inline void Hold(GLuint &name,GLuint program,uint64_t run)noexcept{
  if(!State.Blocked){State.Blocked=true;State.HeldContext=State.Current;State.HeldRun=run;State.Program=program;}
  if(name){if(State.Buffer&&State.Buffer!=name){std::fprintf(stderr,"[WestTransparentPacket] INCOMPLETE forbidden_second_store\n");return;}State.Buffer=name;name=0;}
}
inline bool Retire(GLuint &name,bool &leased,bool safe,GLuint program,uint64_t run)noexcept{
  if(!leased)return name==0;
  if(!safe||State.Blocked){Hold(name,program,run);leased=false;return false;}
  if(name){if(glGetError()!=GL_NO_ERROR){Hold(name,program,run);leased=false;return false;}
    const GLuint retiring=name;glDeleteBuffers(1,&retiring);if(glGetError()!=GL_NO_ERROR){Hold(name,program,run);leased=false;return false;}name=0;}
  State.Lease=false;leased=false;return true;
}
inline void RefuseProgram(GLuint program)noexcept{GLuint noStore=0;Hold(noStore,program,State.Run);}
#else
inline void ContextCreated(uint64_t)noexcept{}
inline void ContextDestroyed(uint64_t)noexcept{}
inline bool AllowProgramUse(GLuint)noexcept{return true;}
#endif
} // namespace cutum::west_transparent_guard
