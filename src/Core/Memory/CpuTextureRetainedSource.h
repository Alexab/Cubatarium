#pragma once
#include "Core/Memory/StlSourceStorage.h"
namespace cutum
{
struct CpuTextureInputSourceSnapshot
{
  uint64_t revision{};NameStorageEnvelope payload;
  size_t decoder_request_bytes{}; // Already included in payload.requested.
};
inline void AddCpuTextureSource(NameStorageEnvelope &out,const NameStorageEnvelope &part) noexcept
{out.supported=out.supported&&part.supported;out.overflow=out.overflow||part.overflow;NameStorageAdd(out,part.requested);}
inline void SubtractCpuTextureSource(NameStorageEnvelope &out,const NameStorageEnvelope &part) noexcept
{
  out.supported=out.supported&&part.supported;out.overflow=out.overflow||part.overflow;
  if(part.requested>out.requested){out.requested=0;out.supported=false;}else out.requested-=part.requested;
}
inline void AdvanceCpuTextureRevision(uint64_t &revision,bool &overflow) noexcept
{if(revision==UINT64_MAX)overflow=true;else ++revision;}
} // namespace cutum
