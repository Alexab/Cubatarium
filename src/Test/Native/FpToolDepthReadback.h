#pragma once

#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)

#include "Render/GlIncludes.h"
#include <array>
#include <cstddef>
#include <cstdio>
#include <filesystem>
#include <utility>
#include <nlohmann/json.hpp>

namespace cutum
{
inline constexpr std::array<GLenum, 5> FpDepthPackFields{
    GL_PACK_ALIGNMENT, GL_PACK_ROW_LENGTH, GL_PACK_SKIP_ROWS,
    GL_PACK_SKIP_PIXELS, GL_PACK_SWAP_BYTES};
inline constexpr std::array<GLint, 5> FpDepthClientPack{1, 0, 0, 0, 0};

struct FpDepthGlErrors
{
  std::array<GLenum, 16> Codes{};
  size_t Count{0};
  bool Truncated{false};

  bool Clear() const noexcept { return Count == 0 && !Truncated; }
};

inline FpDepthGlErrors ReadFpDepthGlErrors() noexcept
{
  FpDepthGlErrors errors;
  for (auto &code : errors.Codes)
  {
    code = glGetError();
    if (code == GL_NO_ERROR)
      return errors;
    ++errors.Count;
  }
  // A full census did not observe GL_NO_ERROR. Do not consume another flag.
  errors.Truncated = true;
  return errors;
}

struct FpDepthGlState
{
  GLint ReadFramebuffer{0}, PixelPackBuffer{0};
  std::array<GLint, FpDepthPackFields.size()> Pack{};

  bool operator==(const FpDepthGlState &other) const noexcept
  {
    return ReadFramebuffer == other.ReadFramebuffer &&
           PixelPackBuffer == other.PixelPackBuffer && Pack == other.Pack;
  }
};

inline FpDepthGlState SnapshotFpDepthGlState() noexcept
{
  FpDepthGlState state;
  glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &state.ReadFramebuffer);
  glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING, &state.PixelPackBuffer);
  for (size_t i = 0; i < FpDepthPackFields.size(); ++i)
    glGetIntegerv(FpDepthPackFields[i], &state.Pack[i]);
  return state;
}

struct FpDepthReadback
{
  FpDepthGlState Before, After;
  FpDepthGlErrors Prior, Snapshot, Setup, Read, Restore, PostSnapshot;
  bool BeforeObserved{false}, SetupAttempted{false}, ReadAttempted{false},
       RestoreAttempted{false}, AfterObserved{false};

  bool StateRestored() const noexcept
  {
    return BeforeObserved && AfterObserved && RestoreAttempted &&
           Snapshot.Clear() && Restore.Clear() && PostSnapshot.Clear() && Before == After;
  }

  bool Accepted() const noexcept
  {
    return !Prior.Truncated && SetupAttempted && ReadAttempted &&
           Setup.Clear() && Read.Clear() && StateRestored();
  }
};

/// Desktop QA-only read into caller-owned float storage. The caller controls
/// its admitted depth target and the destination extent.
inline FpDepthReadback ReadFpToolDepth(GLuint sourceFramebuffer, GLint x, GLint y,
                                     GLsizei width, GLsizei height, float *pixels) noexcept
{
  FpDepthReadback receipt;
  receipt.Prior = ReadFpDepthGlErrors();
  if (receipt.Prior.Truncated)
    return receipt;
  receipt.Before = SnapshotFpDepthGlState();
  receipt.BeforeObserved = true;
  receipt.Snapshot = ReadFpDepthGlErrors();
  if (!receipt.Snapshot.Clear() || !pixels || width <= 0 || height <= 0)
    return receipt;

  {
    struct RestoreScope
    {
      FpDepthReadback &Receipt;
      ~RestoreScope()
      {
        const auto &before = Receipt.Before;
        Receipt.RestoreAttempted = true;
        for (size_t i = 0; i < FpDepthPackFields.size(); ++i)
          glPixelStorei(FpDepthPackFields[i], before.Pack[i]);
        glBindBuffer(GL_PIXEL_PACK_BUFFER, static_cast<GLuint>(before.PixelPackBuffer));
        glBindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<GLuint>(before.ReadFramebuffer));
        Receipt.Restore = ReadFpDepthGlErrors();
      }
    } restore{receipt};

    receipt.SetupAttempted = true;
    glBindFramebuffer(GL_READ_FRAMEBUFFER, sourceFramebuffer);
    glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
    for (size_t i = 0; i < FpDepthPackFields.size(); ++i)
      glPixelStorei(FpDepthPackFields[i], FpDepthClientPack[i]);
    receipt.Setup = ReadFpDepthGlErrors();
    if (receipt.Setup.Clear())
    {
      receipt.ReadAttempted = true;
      glReadPixels(x, y, width, height, GL_DEPTH_COMPONENT, GL_FLOAT, pixels);
      receipt.Read = ReadFpDepthGlErrors();
    }
  }

  receipt.After = SnapshotFpDepthGlState();
  receipt.AfterObserved = true;
  receipt.PostSnapshot = ReadFpDepthGlErrors();
  return receipt;
}

inline nlohmann::json FpDepthErrorsJson(const FpDepthGlErrors &errors)
{
  auto codes = nlohmann::json::array();
  for (size_t i = 0; i < errors.Count; ++i)
    codes.push_back(errors.Codes[i]);
  return {{"codes", std::move(codes)}, {"truncated", errors.Truncated}};
}

inline nlohmann::json FpDepthStateJson(const FpDepthGlState &state)
{
  return {{"read_framebuffer", state.ReadFramebuffer}, {"pixel_pack_buffer", state.PixelPackBuffer},
          {"pack_alignment", state.Pack[0]}, {"pack_row_length", state.Pack[1]},
          {"pack_skip_rows", state.Pack[2]}, {"pack_skip_pixels", state.Pack[3]},
          {"pack_swap_bytes", state.Pack[4]}};
}

inline nlohmann::json FpDepthReadbackJson(const FpDepthReadback &receipt)
{
  return {{"before_observed", receipt.BeforeObserved}, {"after_observed", receipt.AfterObserved},
          {"before", FpDepthStateJson(receipt.Before)}, {"after", FpDepthStateJson(receipt.After)},
          {"setup_attempted", receipt.SetupAttempted}, {"read_attempted", receipt.ReadAttempted},
          {"restore_attempted", receipt.RestoreAttempted}, {"state_restored", receipt.StateRestored()},
          {"accepted", receipt.Accepted()}, {"receipt_inline_bytes", sizeof(receipt)},
          {"errors", {{"prior", FpDepthErrorsJson(receipt.Prior)},
                       {"snapshot", FpDepthErrorsJson(receipt.Snapshot)},
                       {"setup", FpDepthErrorsJson(receipt.Setup)},
                       {"read", FpDepthErrorsJson(receipt.Read)},
                       {"restore", FpDepthErrorsJson(receipt.Restore)},
                       {"post_snapshot", FpDepthErrorsJson(receipt.PostSnapshot)}}}};
}

inline bool WriteExclusiveFpDepthJson(const std::filesystem::path &path,
                                      const nlohmann::json &report)
{
  const auto contents = report.dump(2) + "\n";
#if defined(_WIN32)
  auto *file = _wfopen(path.c_str(), L"wbx");
#else
  auto *file = std::fopen(path.c_str(), "wbx");
#endif
  if (!file)
    return false;
  const auto written = std::fwrite(contents.data(), 1, contents.size(), file);
  const auto closed = std::fclose(file);
  return written == contents.size() && closed == 0;
}

} // namespace cutum

#endif
