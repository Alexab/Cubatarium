#pragma once

#include "Test/Native/FpToolDepthReadback.h"

#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
#include <limits>

namespace cutum
{
struct FpArmTransferState
{
  FpDepthGlState Transfer;
  GLint ReadBuffer{}, ActiveTexture{}, Unit0Texture{};

  bool operator==(const FpArmTransferState &other) const noexcept
  {
    return Transfer == other.Transfer && ReadBuffer == other.ReadBuffer &&
           ActiveTexture == other.ActiveTexture && Unit0Texture == other.Unit0Texture;
  }
};

inline FpArmTransferState SnapshotFpArmTransferState() noexcept
{
  FpArmTransferState state;
  state.Transfer = SnapshotFpDepthGlState();
  glGetIntegerv(GL_READ_BUFFER, &state.ReadBuffer);
  glGetIntegerv(GL_ACTIVE_TEXTURE, &state.ActiveTexture);
  glActiveTexture(GL_TEXTURE0);
  glGetIntegerv(GL_TEXTURE_BINDING_2D, &state.Unit0Texture);
  glActiveTexture(static_cast<GLenum>(state.ActiveTexture));
  return state;
}

struct FpArmTransferReceipt
{
  FpArmTransferState Before, After;
  FpDepthGlErrors Prior, Snapshot, Setup, Read, Restore, PostSnapshot;
  bool BeforeObserved{}, AfterObserved{}, SetupAttempted{}, ReadAttempted{},
       RestoreAttempted{}, TargetMatches{}, TextureExtentMatches{true};

  bool StateRestored() const noexcept
  {
    return BeforeObserved && AfterObserved && RestoreAttempted && Snapshot.Clear() &&
           Restore.Clear() && PostSnapshot.Clear() && Before == After;
  }
  bool Accepted() const noexcept
  {
    return Prior.Clear() && SetupAttempted && ReadAttempted && TargetMatches &&
           TextureExtentMatches && Setup.Clear() && Read.Clear() && StateRestored();
  }
};

/// QA transfer into existing caller storage. Color reads deliberately require
/// the admitted framebuffer already bound for reading: no hidden per-FBO read
/// buffer state is changed on a different framebuffer.
inline FpArmTransferReceipt ReadFpArmTransfer(bool atlas, GLuint source,
    GLsizei width, GLsizei height, void *pixels, size_t capacityBytes) noexcept
{
  FpArmTransferReceipt receipt;
  receipt.Prior = ReadFpDepthGlErrors();
  if (!receipt.Prior.Clear())
    return receipt;
  receipt.Before = SnapshotFpArmTransferState();
  receipt.BeforeObserved = true;
  receipt.Snapshot = ReadFpDepthGlErrors();
  if (!receipt.Snapshot.Clear() || !pixels || width <= 0 || height <= 0)
    return receipt;
  const auto w = static_cast<size_t>(width), h = static_cast<size_t>(height);
  if (w > std::numeric_limits<size_t>::max() / 4 ||
      h > std::numeric_limits<size_t>::max() / (w * 4) || capacityBytes < w * h * 4)
    return receipt;
  receipt.TargetMatches = atlas ? source != 0
      : receipt.Before.Transfer.ReadFramebuffer >= 0 &&
        static_cast<GLuint>(receipt.Before.Transfer.ReadFramebuffer) == source;
  if (!receipt.TargetMatches)
    return receipt;

  {
    struct RestoreScope
    {
      FpArmTransferReceipt &Receipt;
      ~RestoreScope()
      {
        const auto &before = Receipt.Before;
        Receipt.RestoreAttempted = true;
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(before.Unit0Texture));
        glActiveTexture(static_cast<GLenum>(before.ActiveTexture));
        for (size_t i = 0; i < FpDepthPackFields.size(); ++i)
          glPixelStorei(FpDepthPackFields[i], before.Transfer.Pack[i]);
        glBindBuffer(GL_PIXEL_PACK_BUFFER, static_cast<GLuint>(before.Transfer.PixelPackBuffer));
        glBindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<GLuint>(before.Transfer.ReadFramebuffer));
        glReadBuffer(static_cast<GLenum>(before.ReadBuffer));
        Receipt.Restore = ReadFpDepthGlErrors();
      }
    } restore{receipt};

    receipt.SetupAttempted = true;
    glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
    for (size_t i = 0; i < FpDepthPackFields.size(); ++i)
      glPixelStorei(FpDepthPackFields[i], FpDepthClientPack[i]);
    if (atlas)
    {
      glActiveTexture(GL_TEXTURE0);
      glBindTexture(GL_TEXTURE_2D, source);
      GLint actualWidth{}, actualHeight{};
      glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &actualWidth);
      glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT, &actualHeight);
      receipt.TextureExtentMatches = actualWidth == width && actualHeight == height;
    }
    else
      glReadBuffer(source == 0 ? GL_BACK : GL_COLOR_ATTACHMENT0);
    receipt.Setup = ReadFpDepthGlErrors();
    if (receipt.Setup.Clear() && receipt.TextureExtentMatches)
    {
      receipt.ReadAttempted = true;
      if (atlas)
        glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
      else
        glReadPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
      receipt.Read = ReadFpDepthGlErrors();
    }
  }
  receipt.After = SnapshotFpArmTransferState();
  receipt.AfterObserved = true;
  receipt.PostSnapshot = ReadFpDepthGlErrors();
  return receipt;
}

inline FpArmTransferReceipt ReadFpArmRgba(GLuint sourceFramebuffer,
    GLsizei width, GLsizei height, void *pixels, size_t capacityBytes) noexcept
{
  return ReadFpArmTransfer(false, sourceFramebuffer, width, height, pixels, capacityBytes);
}

inline FpArmTransferReceipt ReadFpArmAtlas(GLuint texture,
    GLsizei width, GLsizei height, void *pixels, size_t capacityBytes) noexcept
{
  return ReadFpArmTransfer(true, texture, width, height, pixels, capacityBytes);
}

inline nlohmann::json FpArmTransferStateJson(const FpArmTransferState &state)
{
  auto row = FpDepthStateJson(state.Transfer);
  row.update({{"read_buffer", state.ReadBuffer}, {"active_texture", state.ActiveTexture},
              {"unit0_texture", state.Unit0Texture}});
  return row;
}

inline nlohmann::json FpArmTransferJson(const FpArmTransferReceipt &receipt)
{
  return {{"before_observed", receipt.BeforeObserved}, {"after_observed", receipt.AfterObserved},
          {"before", FpArmTransferStateJson(receipt.Before)}, {"after", FpArmTransferStateJson(receipt.After)},
          {"setup_attempted", receipt.SetupAttempted}, {"read_attempted", receipt.ReadAttempted},
          {"restore_attempted", receipt.RestoreAttempted}, {"state_restored", receipt.StateRestored()},
          {"target_matches", receipt.TargetMatches}, {"texture_extent_matches", receipt.TextureExtentMatches},
          {"accepted", receipt.Accepted()}, {"receipt_inline_bytes", sizeof(receipt)},
          {"errors", {{"prior", FpDepthErrorsJson(receipt.Prior)},
                       {"snapshot", FpDepthErrorsJson(receipt.Snapshot)},
                       {"setup", FpDepthErrorsJson(receipt.Setup)},
                       {"read", FpDepthErrorsJson(receipt.Read)},
                       {"restore", FpDepthErrorsJson(receipt.Restore)},
                       {"post_snapshot", FpDepthErrorsJson(receipt.PostSnapshot)}}}};
}

inline bool WriteExclusiveFpArmBytes(const std::filesystem::path &path,
                                     const void *data, size_t bytes)
{
#if defined(_WIN32)
  auto *file = _wfopen(path.c_str(), L"wbx");
#else
  auto *file = std::fopen(path.c_str(), "wbx");
#endif
  if (!file)
    return false;
  const auto written = std::fwrite(data, 1, bytes, file);
  const auto closed = std::fclose(file);
  return written == bytes && closed == 0;
}
} // namespace cutum
#endif
