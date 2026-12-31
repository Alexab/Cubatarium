#pragma once

namespace cutum
{

/// RAII owner for an OpenGL buffer object name.
/// Safe to default-construct and destroy without an active GL context.
class UGlBuffer
{
public:
  UGlBuffer() noexcept = default;
  ~UGlBuffer() noexcept
  {
    if (Handle_ != 0)
    {
      Reset();
    }
  }

  UGlBuffer(const UGlBuffer &) = delete;
  UGlBuffer &operator=(const UGlBuffer &) = delete;

  UGlBuffer(UGlBuffer &&other) noexcept : Handle_(other.Handle_)
  {
    other.Handle_ = 0;
  }

  UGlBuffer &operator=(UGlBuffer &&other) noexcept
  {
    if (this != &other)
    {
      if (Handle_ != 0)
      {
        Reset();
      }
      Handle_ = other.Handle_;
      other.Handle_ = 0;
    }
    return *this;
  }

  unsigned int Create() noexcept;
  void Reset() noexcept;

  unsigned int Id() const noexcept { return Handle_; }
  explicit operator bool() const noexcept { return Handle_ != 0; }

private:
  unsigned int Handle_{0};
};

/// RAII owner for an OpenGL vertex array object name.
/// Safe to default-construct and destroy without an active GL context.
class UGlVao
{
public:
  UGlVao() noexcept = default;
  ~UGlVao() noexcept
  {
    if (Handle_ != 0)
    {
      Reset();
    }
  }

  UGlVao(const UGlVao &) = delete;
  UGlVao &operator=(const UGlVao &) = delete;

  UGlVao(UGlVao &&other) noexcept : Handle_(other.Handle_)
  {
    other.Handle_ = 0;
  }

  UGlVao &operator=(UGlVao &&other) noexcept
  {
    if (this != &other)
    {
      if (Handle_ != 0)
      {
        Reset();
      }
      Handle_ = other.Handle_;
      other.Handle_ = 0;
    }
    return *this;
  }

  unsigned int Create() noexcept;
  void Reset() noexcept;

  unsigned int Id() const noexcept { return Handle_; }
  explicit operator bool() const noexcept { return Handle_ != 0; }

private:
  unsigned int Handle_{0};
};

} // namespace cutum
