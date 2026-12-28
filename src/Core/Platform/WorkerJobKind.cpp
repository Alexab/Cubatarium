#include "Core/Platform/Log.h"
#include "Core/Jobs/JobThreadPool.h"
#include "Core/Memory/RuntimeInlineSource.h"

namespace cutum
{

namespace
{
thread_local const char *gWorkerJobKind = "Main";

struct WorkerJobKindRegistrarInit
{
  WorkerJobKindRegistrarInit() noexcept
  {
    UJobThreadPool::SetWorkerJobKindRegistrar(&CubatariumSetWorkerJobKind);
  }
};

const WorkerJobKindRegistrarInit gWorkerJobKindRegistrarInit;
} // namespace

void CubatariumSetWorkerJobKind(const char *kind)
{
  gWorkerJobKind = kind ? kind : "Unknown";
}

const char *CubatariumGetWorkerJobKind()
{
  return gWorkerJobKind ? gWorkerJobKind : "Unknown";
}

size_t GetWorkerRoleRuntimeInlineBytes() noexcept {return sizeof(gWorkerJobKind);}

} // namespace cutum
