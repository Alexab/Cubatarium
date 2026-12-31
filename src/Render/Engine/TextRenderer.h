#ifndef TEXTRENDERER_H
#define TEXTRENDERER_H

#include "Gpu/GlIncludes.h"
#include <filesystem>
#include <ft2build.h>
#include <glm/glm.hpp>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>
#include FT_FREETYPE_H

namespace cutum
{

struct Character
{
  GLuint textureID;   // Symbol texture ID
  glm::ivec2 size;    // Symbol size (width, height)
  glm::ivec2 bearing; // Offset from baseline (left, top)
  GLuint advance;     // Distance to next symbol (in 1/64 pixels)
};

class UTextRenderer
{
public:
  UTextRenderer();
  ~UTextRenderer();
  UTextRenderer(const UTextRenderer &) = delete;
  UTextRenderer &operator=(const UTextRenderer &) = delete;

  // Initialize text rendering system
  bool Initialize(int fontSize = 16);
  bool Initialize(const std::string &fontPath, int fontSize);
  bool EnsureRussianGlyphs();
  void Shutdown();
  void InspectGpuBuffers(class TerrainGpuBufferCensus &out) const;
  void InspectRenderImages(class RenderImageCensus &out) const;

  // Render text
  void RenderText(const std::string &text, float x, float y, float scale,
                  const glm::vec3 &color = glm::vec3(1.0f));
  void RenderText(const std::string &text, float x, float y, float scale,
                  const glm::vec4 &color);

  // Render centered text
  void RenderTextCentered(const std::string &text, float y, float scale,
                          const glm::vec3 &color = glm::vec3(1.0f));
  void RenderTextCentered(const std::string &text, float y, float scale,
                          const glm::vec4 &color);

  // Get text size
  glm::vec2 GetTextSize(const std::string &text, float scale);

  // Font-wide ascent in pixels at given scale (for stable vertical alignment).
  float GetFontAscent(float scale) const;

  // Set window size
  void SetWindowSize(int width, int height);

private:
  GLuint TextShader;
  GLuint VAO, VBO;
  mutable std::map<char32_t, Character> characters;
  mutable std::unordered_set<char32_t> missingGlyphs;
  std::string LoadedFontPath;
  int FontSize{0};
  float FontAscentPx{0.0f};
  const Character *NextGlyph(std::string_view &text) const;
  bool EnsureGlyphLoaded(char32_t code) const;
  int WindowWidth, WindowHeight;

  // FreeType (lazily reopened on-demand when a non-ASCII glyph is needed)
  mutable FT_Library ft;
  mutable FT_Face face;
  mutable bool ftInitialized;

  // Cached uniform locations for performance
  GLint textColorLocation;
  GLint projectionLocation;
  GLint textSamplerLocation;

  bool CreateShader();
  friend struct GlyphUploadProbe;
  using GlyphUpload = bool (*)(int, int, unsigned char *);
  static bool UploadGlyphBitmap(int width, int rows, unsigned char *buffer);
  bool InitializeWithUpload(const std::string &fontPath, int fontSize, GlyphUpload upload);
  bool InitializeResources(const std::string &fontPath, int fontSize, GlyphUpload upload);
  bool LoadCharacters(const std::string &fontPath, int fontSize,
                      GlyphUpload upload, bool russianOnly = false);
  bool InitializeFreeType() const;
  void CleanupFreeType() const;

  // Font management methods
  std::string FindAvailableFont();
  std::vector<std::string> ScanFontsDirectory();
  std::string GetSystemFontPath();
};

} // namespace cutum

#endif // TEXTRENDERER_H
