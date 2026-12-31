#include "Gpu/GlHandle.h"

#include "Gpu/GlIncludes.h"

namespace cutum
{

unsigned int UGlBuffer::Create() noexcept
{
  if (Handle_ != 0)
  {
    Reset();
  }
  GLuint id = 0;
  glGenBuffers(1, &id);
  Handle_ = static_cast<unsigned int>(id);
  return Handle_;
}

void UGlBuffer::Reset() noexcept
{
  if (Handle_ == 0)
  {
    return;
  }
  GLuint id = static_cast<GLuint>(Handle_);
  glDeleteBuffers(1, &id);
  Handle_ = 0;
}

unsigned int UGlVao::Create() noexcept
{
  if (Handle_ != 0)
  {
    Reset();
  }
  GLuint id = 0;
  glGenVertexArrays(1, &id);
  Handle_ = static_cast<unsigned int>(id);
  return Handle_;
}

void UGlVao::Reset() noexcept
{
  if (Handle_ == 0)
  {
    return;
  }
  GLuint id = static_cast<GLuint>(Handle_);
  glDeleteVertexArrays(1, &id);
  Handle_ = 0;
}

} // namespace cutum
