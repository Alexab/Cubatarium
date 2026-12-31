#pragma once

#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)

#include "Test/Native/FpToolDepthReadback.h"
#include <vector>

namespace cutum
{
inline nlohmann::json ReadNaturalWornAtlas(GLuint texture, const std::filesystem::path &folder)
{
  constexpr std::array<GLenum, 8> packNames{GL_PACK_ALIGNMENT, GL_PACK_ROW_LENGTH, GL_PACK_SKIP_ROWS,
      GL_PACK_SKIP_PIXELS, GL_PACK_SWAP_BYTES, GL_PACK_IMAGE_HEIGHT, GL_PACK_SKIP_IMAGES, GL_PACK_LSB_FIRST};
  constexpr std::array<const char *, 8> packKeys{"pack_alignment", "pack_row_length", "pack_skip_rows",
      "pack_skip_pixels", "pack_swap_bytes", "pack_image_height", "pack_skip_images", "pack_lsb_first"};
  struct State
  {
    GLint ActiveTexture{}, Texture{}, Buffer{};
    std::array<GLint, 8> Pack{};
  };
  struct Level
  {
    GLint Width{}, Height{}, Format{};
    size_t Offset{}, Bytes{};
  };
  const auto snapshot = [&]
  {
    State state;
    glGetIntegerv(GL_ACTIVE_TEXTURE, &state.ActiveTexture);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &state.Texture);
    glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING, &state.Buffer);
    for (size_t i = 0; i < packNames.size(); ++i)
      glGetIntegerv(packNames[i], &state.Pack[i]);
    return state;
  };
  const auto describe = [&](const State &state)
  {
    nlohmann::json result{{"active_texture", state.ActiveTexture}, {"texture_2d", state.Texture},
                          {"pixel_pack_buffer", state.Buffer}};
    for (size_t i = 0; i < packKeys.size(); ++i)
      result[packKeys[i]] = state.Pack[i];
    return result;
  };

  constexpr size_t byteCount = 1'398'100;
  constexpr const char *name = "natural-worn-atlas-mips.rgba8";
  std::vector<unsigned char> pixels(byteCount);
  std::array<Level, 10> levels{};
  std::array<FpDepthGlErrors, 10> levelErrors{};
  GLfloat minLod = 0.f, maxLod = 0.f, bias = 0.f, anisotropy = 1.f;
  GLint baseLevel = -1, maxLevel = -1;
  GLint srgbDecode = GL_DECODE_EXT;
  const auto prior = ReadFpDepthGlErrors();
  const auto before = snapshot();
  const auto snapshotErrors = ReadFpDepthGlErrors();
  FpDepthGlErrors setup, profile, restore;
  bool attempted = false;
  size_t levelsRead = 0, readBytes = 0;
  if (prior.Clear() && snapshotErrors.Clear() && texture != 0 && glIsTexture(texture) == GL_TRUE)
  {
    attempted = true;
    struct Restore
    {
      const State &Before;
      const std::array<GLenum, 8> &PackNames;
      FpDepthGlErrors &Errors;
      ~Restore()
      {
        glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(Before.Texture));
        glBindBuffer(GL_PIXEL_PACK_BUFFER, static_cast<GLuint>(Before.Buffer));
        for (size_t i = 0; i < PackNames.size(); ++i)
          glPixelStorei(PackNames[i], Before.Pack[i]);
        Errors = ReadFpDepthGlErrors();
      }
    } rollback{before, packNames, restore};
    glBindTexture(GL_TEXTURE_2D, texture);
    glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
    for (size_t i = 0; i < packNames.size(); ++i)
      glPixelStorei(packNames[i], i == 0 ? 1 : 0);
    setup = ReadFpDepthGlErrors();
    if (setup.Clear())
    {
      glGetTexParameterfv(GL_TEXTURE_2D, GL_TEXTURE_MIN_LOD, &minLod);
      glGetTexParameterfv(GL_TEXTURE_2D, GL_TEXTURE_MAX_LOD, &maxLod);
      glGetTexParameterfv(GL_TEXTURE_2D, GL_TEXTURE_LOD_BIAS, &bias);
      glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_BASE_LEVEL, &baseLevel);
      glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, &maxLevel);
      if (GLEW_VERSION_4_6 || GLEW_ARB_texture_filter_anisotropic || GLEW_EXT_texture_filter_anisotropic)
        glGetTexParameterfv(GL_TEXTURE_2D, GL_TEXTURE_MAX_ANISOTROPY_EXT, &anisotropy);
      if (GLEW_EXT_texture_sRGB_decode)
        glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_SRGB_DECODE_EXT, &srgbDecode);
      profile = ReadFpDepthGlErrors();
      for (size_t i = 0; profile.Clear() && i < levels.size(); ++i)
      {
        auto &level = levels[i];
        const auto lod = static_cast<GLint>(i);
        glGetTexLevelParameteriv(GL_TEXTURE_2D, lod, GL_TEXTURE_WIDTH, &level.Width);
        glGetTexLevelParameteriv(GL_TEXTURE_2D, lod, GL_TEXTURE_HEIGHT, &level.Height);
        glGetTexLevelParameteriv(GL_TEXTURE_2D, lod, GL_TEXTURE_INTERNAL_FORMAT, &level.Format);
        levelErrors[i] = ReadFpDepthGlErrors();
        const GLint expected = 512 >> i;
        if (!levelErrors[i].Clear() || level.Width != expected || level.Height != expected ||
            level.Format != GL_SRGB8_ALPHA8)
          break;
        level.Offset = readBytes;
        level.Bytes = static_cast<size_t>(expected) * expected * 4;
        glGetTexImage(GL_TEXTURE_2D, lod, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data() + readBytes);
        levelErrors[i] = ReadFpDepthGlErrors();
        if (!levelErrors[i].Clear())
          break;
        readBytes += level.Bytes;
        ++levelsRead;
      }
    }
  }
  const auto after = snapshot();
  const auto afterErrors = ReadFpDepthGlErrors();
  const bool restored = attempted && restore.Clear() && afterErrors.Clear() && before.Pack == after.Pack &&
      before.ActiveTexture == after.ActiveTexture && before.Texture == after.Texture && before.Buffer == after.Buffer;
  bool stored = false;
  if (restored && levelsRead == levels.size() && readBytes == byteCount)
  {
    const auto path = folder / name;
#if defined(_WIN32)
    auto *file = _wfopen(path.c_str(), L"wbx");
#else
    auto *file = std::fopen(path.c_str(), "wbx");
#endif
    if (file)
    {
      const auto written = std::fwrite(pixels.data(), 1, pixels.size(), file);
      const auto closed = std::fclose(file);
      stored = written == pixels.size() && closed == 0;
    }
  }
  auto records = nlohmann::json::array();
  for (size_t i = 0; i < levels.size(); ++i)
  {
    const auto &level = levels[i];
    records.push_back({{"level", i}, {"width", level.Width}, {"height", level.Height},
                       {"internal_format", level.Format}, {"offset", level.Offset}, {"bytes", level.Bytes},
                       {"errors", FpDepthErrorsJson(levelErrors[i])}});
  }
  return {{"schema", "natural-worn-atlas-readback.v1"}, {"file", name},
          {"format", "concatenated-rgba8-texrow-zero-first"}, {"texture", texture},
          {"bytes", readBytes}, {"levels_read", levelsRead}, {"levels", std::move(records)},
          {"lod", {{"min", minLod}, {"max", maxLod}, {"bias", bias},
                   {"base_level", baseLevel}, {"max_level", maxLevel},
                   {"anisotropy", anisotropy}, {"srgb_decode", srgbDecode}}},
          {"accepted", stored}, {"state_restored", restored},
          {"before", describe(before)}, {"after", describe(after)},
          {"errors", {{"prior", FpDepthErrorsJson(prior)}, {"snapshot", FpDepthErrorsJson(snapshotErrors)},
                      {"setup", FpDepthErrorsJson(setup)}, {"profile", FpDepthErrorsJson(profile)},
                      {"restore", FpDepthErrorsJson(restore)}, {"post_snapshot", FpDepthErrorsJson(afterErrors)}}}};
}
} // namespace cutum

#endif
