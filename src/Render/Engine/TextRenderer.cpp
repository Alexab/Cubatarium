#include "Render/Engine/TextRenderer.h"

#include "Core/Platform/GameAssets.h"
#include "Core/Platform/IUPlatformPaths.h"
#include "Core/Platform/Log.h"
#include "Core/Utf8Util.h"
#include "Render/Engine/RenderImageStorage.h"
#include "Render/Engine/TerrainGpuBuffers.h"
#include "Render/Textures/GlTextureOwner.h"

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <iostream>
#include <utility>

namespace cutum
{

namespace
{

#if defined(__ANDROID__) || defined(CUBATARIUM_GLES)
constexpr GLint kGlyphInternalFormat = GL_R8;
constexpr GLenum kGlyphUploadFormat = GL_RED;
bool GlyphTexturesUseAlphaChannel = false;
#else
constexpr GLint kGlyphInternalFormat = GL_RED;
constexpr GLenum kGlyphUploadFormat = GL_RED;
bool GlyphTexturesUseAlphaChannel = false;
#endif

} // namespace

bool UTextRenderer::UploadGlyphBitmap(int bitmapWidth, int bitmapRows, unsigned char *buffer)
{
  glTexImage2D(GL_TEXTURE_2D, 0, kGlyphInternalFormat, bitmapWidth, bitmapRows, 0,
               kGlyphUploadFormat, GL_UNSIGNED_BYTE, buffer);
  if (glGetError() == GL_NO_ERROR)
  {
    GlyphTexturesUseAlphaChannel = false;
    return true;
  }

#if defined(__ANDROID__) || defined(CUBATARIUM_GLES)
  glTexImage2D(GL_TEXTURE_2D, 0, GL_ALPHA, bitmapWidth, bitmapRows, 0, GL_ALPHA,
               GL_UNSIGNED_BYTE, buffer);
  if (glGetError() == GL_NO_ERROR)
  {
    GlyphTexturesUseAlphaChannel = true;
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_R, GL_ALPHA);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_A, GL_ONE);
    return true;
  }
#endif
  return false;
}

namespace
{
void ConfigureGlyphTextureParameters()
{
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
#if defined(__ANDROID__) || defined(CUBATARIUM_GLES)
  if (!GlyphTexturesUseAlphaChannel)
  {
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_R, GL_RED);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_A, GL_ONE);
  }
#endif
}

} // namespace

UTextRenderer::UTextRenderer()
    : TextShader(0), VAO(0), VBO(0), WindowWidth(1280), WindowHeight(720),
      ft(nullptr), face(nullptr), ftInitialized(false), textColorLocation(-1),
      projectionLocation(-1), textSamplerLocation(-1)
{
}

UTextRenderer::~UTextRenderer() { Shutdown(); }

bool UTextRenderer::Initialize(int fontSize)
{
  std::string fontPath = FindAvailableFont();
  if (fontPath.empty())
  {
    if (TextShader)
      CubatariumLogInfo("Text", "No replacement font found");
    else
      CubatariumLogError("Text", "No available fonts found");
    return false;
  }

  CubatariumLogInfo("Text", "Using font: " + fontPath);
  return Initialize(fontPath, fontSize);
}

bool UTextRenderer::Initialize(const std::string &fontPath, int fontSize)
{
  return InitializeWithUpload(fontPath, fontSize, UploadGlyphBitmap);
}

bool UTextRenderer::InitializeWithUpload(const std::string &fontPath, int fontSize, GlyphUpload upload)
{
  UTextRenderer pending;
  if (!pending.InitializeResources(fontPath, fontSize, upload))
  {
    if (!TextShader)
      CubatariumLogError("Text", "Failed to initialize font: " + fontPath);
    return false;
  }

  std::swap(TextShader, pending.TextShader);
  std::swap(VAO, pending.VAO);
  std::swap(VBO, pending.VBO);
  characters.swap(pending.characters);
  missingGlyphs.clear();
  CleanupFreeType();
  LoadedFontPath = fontPath;
  FontSize = fontSize;
  FontAscentPx = pending.FontAscentPx;
  std::swap(textColorLocation, pending.textColorLocation);
  std::swap(projectionLocation, pending.projectionLocation);
  std::swap(textSamplerLocation, pending.textSamplerLocation);

  glEnable(GL_BLEND);
  glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
  return true;
}

bool UTextRenderer::InitializeResources(const std::string &fontPath, int fontSize, GlyphUpload upload)
{
  if (!InitializeFreeType())
  {
    CubatariumLogInfo("Text", "Failed to initialize FreeType");
    return false;
  }

  if (!CreateShader())
  {
    CubatariumLogInfo("Text", "Failed to create text shader");
    return false;
  }

  // Create VAO and VBO for character rendering
  GLint priorVao{}, priorBuffer{};
  glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &priorVao);
  glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &priorBuffer);
  glGenVertexArrays(1, &VAO);
  glGenBuffers(1, &VBO);
  if (!VAO || !VBO)
    return false;
  glBindVertexArray(VAO);
  glBindBuffer(GL_ARRAY_BUFFER, VBO);
  constexpr GLint vertexBytes = sizeof(float) * 6 * 4;
  glBufferData(GL_ARRAY_BUFFER, vertexBytes, nullptr, GL_DYNAMIC_DRAW);
  glEnableVertexAttribArray(0);
  glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, 4 * sizeof(float), 0);
  GLint allocated{};
  glGetBufferParameteriv(GL_ARRAY_BUFFER, GL_BUFFER_SIZE, &allocated);
  glBindBuffer(GL_ARRAY_BUFFER, static_cast<GLuint>(priorBuffer));
  glBindVertexArray(static_cast<GLuint>(priorVao));
  if (allocated != vertexBytes)
    return false;

  // Load characters using FreeType
  if (!LoadCharacters(fontPath, fontSize, upload))
  {
    CubatariumLogInfo("Text", "Failed to load characters from: " + fontPath);
    return false;
  }
  CleanupFreeType();

  std::cout << "TextRenderer initialized successfully with font: " << fontPath
            << std::endl;
  return true;
}

bool UTextRenderer::InitializeFreeType() const
{
  if (ftInitialized)
  {
    return true;
  }

  // FreeType initialization
  if (FT_Init_FreeType(&ft))
  {
    std::cerr << "ERROR::FREETYPE: Could not init FreeType Library"
              << std::endl;
    return false;
  }

  ftInitialized = true;
  return true;
}

void UTextRenderer::CleanupFreeType() const
{
  if (face)
  {
    FT_Done_Face(face);
    face = nullptr;
  }
  if (ftInitialized && ft)
  {
    FT_Done_FreeType(ft);
    ft = nullptr;
    ftInitialized = false;
  }
}

void UTextRenderer::Shutdown()
{
  if (VAO)
  {
    glDeleteVertexArrays(1, &VAO);
    VAO = 0;
  }
  if (VBO)
  {
    glDeleteBuffers(1, &VBO);
    VBO = 0;
  }
  if (TextShader)
  {
    GLint current{};
    glGetIntegerv(GL_CURRENT_PROGRAM, &current);
    if (static_cast<GLuint>(current) == TextShader)
      glUseProgram(0);
    glDeleteProgram(TextShader);
    TextShader = 0;
  }

  // Delete character textures
  for (auto &[c, ch] : characters)
  {
    if (ch.textureID != 0)
    {
      glDeleteTextures(1, &ch.textureID);
    }
  }
  characters.clear();
  missingGlyphs.clear();
  LoadedFontPath.clear();
  FontSize = 0;
  FontAscentPx = 0.0f;

  // Cleanup FreeType
  CleanupFreeType();
}

void UTextRenderer::InspectGpuBuffers(TerrainGpuBufferCensus &out) const
{
  out.Add(TerrainGpuBufferRole::TextVertices, VBO);
}

void UTextRenderer::InspectRenderImages(RenderImageCensus &out) const
{
  for (const auto &[code, character] : characters)
    out.Add(RenderImageRole::TextGlyph, GL_TEXTURE_2D, character.textureID);
}

bool UTextRenderer::CreateShader()
{
#if defined(__ANDROID__) || defined(CUBATARIUM_GLES)
  const char *vertexShaderSource = R"(#version 300 es
layout(location = 0) in vec4 vertex;
out vec2 TexCoords;
uniform mat4 projection;
void main()
{
    gl_Position = projection * vec4(vertex.xy, 0.0, 1.0);
    TexCoords = vertex.zw;
}
)";

  const char *fragmentShaderSource = R"(#version 300 es
precision mediump float;
in vec2 TexCoords;
out vec4 color;
uniform sampler2D text;
uniform vec4 textColor;
void main()
{
    float alpha = texture(text, TexCoords).r;
    color = vec4(textColor.rgb, textColor.a * alpha);
}
)";
#else
  const char *vertexShaderSource = R"(#version 330 core
layout (location = 0) in vec4 vertex;
out vec2 TexCoords;

uniform mat4 projection;

void main()
{
    gl_Position = projection * vec4(vertex.xy, 0.0, 1.0);
    TexCoords = vertex.zw;
}
)";

  const char *fragmentShaderSource = R"(#version 330 core
out vec4 color;

in vec2 TexCoords;

uniform sampler2D text;
uniform vec4 textColor;

void main()
{    
    float alpha = texture(text, TexCoords).r;
    color = vec4(textColor.rgb, textColor.a * alpha);
}
)";
#endif

  struct PendingShader
  {
    GLuint name;
    ~PendingShader() { if (name) glDeleteShader(name); }
  };
  const PendingShader vertex{glCreateShader(GL_VERTEX_SHADER)};
  const GLuint vertexShader = vertex.name;
  if (!vertexShader)
    return false;
  glShaderSource(vertexShader, 1, &vertexShaderSource, NULL);
  glCompileShader(vertexShader);

  // Vertex shader compilation check
  GLint success{};
  GLchar infoLog[512]{};
  glGetShaderiv(vertexShader, GL_COMPILE_STATUS, &success);
  if (!success)
  {
    glGetShaderInfoLog(vertexShader, 512, NULL, infoLog);
    CubatariumLogInfo("Text", std::string("Vertex shader: ") + infoLog);
    return false;
  }

  const PendingShader fragment{glCreateShader(GL_FRAGMENT_SHADER)};
  const GLuint fragmentShader = fragment.name;
  if (!fragmentShader)
    return false;
  glShaderSource(fragmentShader, 1, &fragmentShaderSource, NULL);
  glCompileShader(fragmentShader);

  // Fragment shader compilation check
  glGetShaderiv(fragmentShader, GL_COMPILE_STATUS, &success);
  if (!success)
  {
    glGetShaderInfoLog(fragmentShader, 512, NULL, infoLog);
    CubatariumLogInfo("Text", std::string("Fragment shader: ") + infoLog);
    return false;
  }

  TextShader = glCreateProgram();
  if (!TextShader)
    return false;
  glAttachShader(TextShader, vertexShader);
  glAttachShader(TextShader, fragmentShader);
  glLinkProgram(TextShader);

  // Program linking check
  glGetProgramiv(TextShader, GL_LINK_STATUS, &success);
  if (!success)
  {
    glGetProgramInfoLog(TextShader, 512, NULL, infoLog);
    CubatariumLogInfo("Text", std::string("Program link: ") + infoLog);
    return false;
  }

  glDetachShader(TextShader, vertexShader);
  glDetachShader(TextShader, fragmentShader);

  // Cache uniform locations
  textColorLocation = glGetUniformLocation(TextShader, "textColor");
  projectionLocation = glGetUniformLocation(TextShader, "projection");
  textSamplerLocation = glGetUniformLocation(TextShader, "text");

  return textColorLocation >= 0 && projectionLocation >= 0 && textSamplerLocation >= 0;
}

bool UTextRenderer::LoadCharacters(const std::string &fontPath, int fontSize,
                                   GlyphUpload upload, bool russianOnly)
{
  if (!ftInitialized)
  {
    std::cerr << "FreeType not initialized" << std::endl;
    return false;
  }

  // Load font
  if (FT_New_Face(ft, fontPath.c_str(), 0, &face))
  {
    std::cerr << "ERROR::FREETYPE: Failed to load font: " << fontPath
              << std::endl;
    return false;
  }

  if (fontSize <= 0 || FT_Set_Pixel_Sizes(face, 0, fontSize))
    return false;

  if (!russianOnly && face->size)
  {
    const float ascender = static_cast<float>(face->size->metrics.ascender >> 6);
    FontAscentPx = ascender > 0.0f ? ascender : static_cast<float>(fontSize);
  }

  const UGlPixelUnpackScope unpack;
  struct TextureBinding
  {
    GLint previous{};
    TextureBinding() { glGetIntegerv(GL_TEXTURE_BINDING_2D, &previous); }
    ~TextureBinding() { glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(previous)); }
  } binding;

  int texturedGlyphs = 0;
  GLint maxSide{};
  glGetIntegerv(GL_MAX_TEXTURE_SIZE, &maxSide);
  if (maxSide <= 0)
    return false;

  const char32_t first = russianOnly ? 0x0401 : 0;
  const char32_t last = russianOnly ? 0x0451 : 127;
  for (char32_t c = first; c <= last; ++c)
  {
    // Russian uses U+0410..U+044F and the two letters with diaeresis.
    if (russianOnly && c != 0x0401 && c != 0x0451 && (c < 0x0410 || c > 0x044f))
      continue;
    if (russianOnly && FT_Get_Char_Index(face, c) == 0)
      return false;
    if (FT_Load_Char(face, c, FT_LOAD_RENDER))
    {
      CubatariumLogInfo("Text", std::string("Failed to load glyph: ") +
                                   std::to_string(static_cast<unsigned int>(c)));
      if (russianOnly)
        return false;
      continue;
    }

    if (face->glyph->bitmap.width > static_cast<unsigned>(maxSide) ||
        face->glyph->bitmap.rows > static_cast<unsigned>(maxSide))
      return false;
    const auto bitmapWidth = static_cast<int>(face->glyph->bitmap.width);
    const auto bitmapRows = static_cast<int>(face->glyph->bitmap.rows);

    auto &character = characters.try_emplace(c).first->second;
    character = {0, glm::ivec2(bitmapWidth, bitmapRows),
                 glm::ivec2(face->glyph->bitmap_left, face->glyph->bitmap_top),
                 static_cast<GLuint>(face->glyph->advance.x)};
    if (russianOnly && (!bitmapWidth || !bitmapRows))
      return false;
    if (bitmapWidth > 0 && bitmapRows > 0)
    {
      glGenTextures(1, &character.textureID);
      if (!character.textureID)
        return false;
      glBindTexture(GL_TEXTURE_2D, character.textureID);

      // The pending renderer owns every generated texture until publication.
      if (!upload(bitmapWidth, bitmapRows, face->glyph->bitmap.buffer))
        return false;
      ConfigureGlyphTextureParameters();
      ++texturedGlyphs;
    }
  }

  CubatariumLogInfo("Text",
                    "Loaded " + std::to_string(characters.size()) +
                        " glyphs (" + std::to_string(texturedGlyphs) +
                        " textured) from font: " + fontPath);

  if (texturedGlyphs == 0)
  {
    CubatariumLogInfo("Text", "No textured glyphs loaded from font");
    return false;
  }

  return true;
}

bool UTextRenderer::EnsureRussianGlyphs()
{
  bool allLoaded = true;
  for (char32_t c = 0x0401; c <= 0x0451; ++c)
  {
    if (c != 0x0401 && c != 0x0451 && (c < 0x0410 || c > 0x044f))
      continue;
    if (characters.find(c) == characters.end())
    {
      allLoaded = false;
      break;
    }
  }
  if (allLoaded)
    return true;
  if (!TextShader || FontSize <= 0)
    return false;

  // Keep the active ASCII textures alive until every Russian glyph has
  // uploaded. A failed candidate owns and retires its partial texture set.
  const std::string fontPath =
      !LoadedFontPath.empty() ? LoadedFontPath : FindAvailableFont();
  UTextRenderer pending;
  if (!pending.InitializeFreeType() ||
      !pending.LoadCharacters(fontPath, FontSize, UploadGlyphBitmap, true))
    return false;
  characters.merge(pending.characters);
  return true;
}

bool UTextRenderer::EnsureGlyphLoaded(char32_t code) const
{
  if (code < 0x80u || !TextShader || FontSize <= 0)
    return false;
  if (characters.find(code) != characters.end())
    return true;
  if (missingGlyphs.find(code) != missingGlyphs.end())
    return false;
  if (LoadedFontPath.empty())
    return false;

  if (!ftInitialized && !InitializeFreeType())
    return false;
  if (!face)
  {
    if (FT_New_Face(ft, LoadedFontPath.c_str(), 0, &face))
    {
      face = nullptr;
      return false;
    }
    if (FT_Set_Pixel_Sizes(face, 0, FontSize))
    {
      FT_Done_Face(face);
      face = nullptr;
      return false;
    }
  }

  if (FT_Get_Char_Index(face, code) == 0)
  {
    missingGlyphs.insert(code);
    return false;
  }
  if (FT_Load_Char(face, code, FT_LOAD_RENDER))
  {
    missingGlyphs.insert(code);
    return false;
  }

  GLint maxSide{};
  glGetIntegerv(GL_MAX_TEXTURE_SIZE, &maxSide);
  const auto bitmapWidth = static_cast<int>(face->glyph->bitmap.width);
  const auto bitmapRows = static_cast<int>(face->glyph->bitmap.rows);
  if (maxSide <= 0 || bitmapWidth > maxSide || bitmapRows > maxSide)
  {
    missingGlyphs.insert(code);
    return false;
  }

  Character ch{0, glm::ivec2(bitmapWidth, bitmapRows),
               glm::ivec2(face->glyph->bitmap_left, face->glyph->bitmap_top),
               static_cast<GLuint>(face->glyph->advance.x)};

  if (bitmapWidth > 0 && bitmapRows > 0)
  {
    const UGlPixelUnpackScope unpack;
    GLint previous{};
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &previous);

    glGenTextures(1, &ch.textureID);
    if (!ch.textureID)
    {
      glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(previous));
      return false;
    }
    glBindTexture(GL_TEXTURE_2D, ch.textureID);
    if (!UploadGlyphBitmap(bitmapWidth, bitmapRows, face->glyph->bitmap.buffer))
    {
      glDeleteTextures(1, &ch.textureID);
      glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(previous));
      return false;
    }
    ConfigureGlyphTextureParameters();
    glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(previous));
  }

  characters.emplace(code, ch);
  return true;
}

const Character *UTextRenderer::NextGlyph(std::string_view &text) const
{
  char32_t code = U'?';
  Utf8::DecodeNext(text, code);
  auto it = characters.find(code);
  if (it == characters.end() && code >= 0x80u)
  {
    if (EnsureGlyphLoaded(code))
    {
      it = characters.find(code);
    }
  }
  if (it == characters.end())
    it = characters.find('?');
  return it == characters.end() ? nullptr : &it->second;
}

void UTextRenderer::RenderText(const std::string &text, float x, float y,
                               float scale, const glm::vec3 &color)
{
  RenderText(text, x, y, scale, glm::vec4(color, 1.0f));
}

void UTextRenderer::RenderText(const std::string &text, float x, float y,
                               float scale, const glm::vec4 &color)
{
  if (!TextShader)
  {
    std::cerr << "TextRenderer: TextShader is null!" << std::endl;
    return;
  }

  // Ensure blending is enabled for text
  glEnable(GL_BLEND);
  glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

  glUseProgram(TextShader);

  // Check uniform locations
  if (textColorLocation == -1)
  {
    std::cerr << "TextRenderer: textColorLocation is invalid!" << std::endl;
    return;
  }
  if (projectionLocation == -1)
  {
    std::cerr << "TextRenderer: projectionLocation is invalid!" << std::endl;
    return;
  }
  if (textSamplerLocation == -1)
  {
    CubatariumLogError("Text", "text sampler uniform location is invalid");
    return;
  }

  glUniform1i(textSamplerLocation, 0);
  glUniform4f(textColorLocation, color.x, color.y, color.z, color.w);
  glBindVertexArray(VAO);

  // Orthographic projection for 2D text
  glm::mat4 projection = glm::ortho(0.0f, static_cast<float>(WindowWidth), 0.0f,
                                    static_cast<float>(WindowHeight));
  glUniformMatrix4fv(projectionLocation, 1, GL_FALSE,
                     glm::value_ptr(projection));

  std::string_view remaining(text);
  while (!remaining.empty())
  {
    const auto *glyph = NextGlyph(remaining);
    if (!glyph)
      continue;
    const auto &ch = *glyph;

    if (ch.textureID == 0)
    {
      x += (ch.advance >> 6) * scale;
      continue;
    }

    float xpos = x + ch.bearing.x * scale;
    float ypos = y - (ch.size.y - ch.bearing.y) * scale;

    float w = ch.size.x * scale;
    float h = ch.size.y * scale;

    // Update VBO for each character
    float vertices[6][4] = {
        {xpos, ypos + h, 0.0f, 0.0f},    {xpos, ypos, 0.0f, 1.0f},
        {xpos + w, ypos, 1.0f, 1.0f},

        {xpos, ypos + h, 0.0f, 0.0f},    {xpos + w, ypos, 1.0f, 1.0f},
        {xpos + w, ypos + h, 1.0f, 0.0f}};

    // Bind character texture
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, ch.textureID);

    glBindBuffer(GL_ARRAY_BUFFER, VBO);
    glBufferSubData(GL_ARRAY_BUFFER, 0, sizeof(vertices), vertices);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glDrawArrays(GL_TRIANGLES, 0, 6);

    // Move cursor for next character (advance in 1/64 pixels)
    x += (ch.advance >> 6) * scale;
  }
  glBindVertexArray(0);
}

void UTextRenderer::RenderTextCentered(const std::string &text, float y,
                                       float scale, const glm::vec3 &color)
{
  RenderTextCentered(text, y, scale, glm::vec4(color, 1.0f));
}

void UTextRenderer::RenderTextCentered(const std::string &text, float y,
                                       float scale, const glm::vec4 &color)
{
  glm::vec2 textSize = GetTextSize(text, scale);
  float x = (WindowWidth - textSize.x) / 2.0f;
  RenderText(text, x, y, scale, color);
}

float UTextRenderer::GetFontAscent(float scale) const
{
  return (FontAscentPx > 0.0f ? FontAscentPx : static_cast<float>(FontSize)) *
         scale;
}

glm::vec2 UTextRenderer::GetTextSize(const std::string &text, float scale)
{
  float width = 0.0f;
  float height = 0.0f;

  std::string_view remaining(text);
  while (!remaining.empty())
  {
    const auto *glyph = NextGlyph(remaining);
    if (!glyph)
      continue;
    const auto &ch = *glyph;
    width += (ch.advance >> 6) * scale;
    height = std::max(height, static_cast<float>(ch.size.y) * scale);
  }

  return glm::vec2(width, height);
}

void UTextRenderer::SetWindowSize(int width, int height)
{
  WindowWidth = width;
  WindowHeight = height;
}

std::string UTextRenderer::FindAvailableFont()
{
  if (auto *paths = IUPlatformPaths::TryGet())
  {
    const auto preferred =
        paths->AssetRoot() / "fonts" / kBundledUiFontFileName;
    if (std::filesystem::exists(preferred))
    {
      return preferred.string();
    }

    const auto fontsDir = paths->AssetRoot() / "fonts";
    if (std::filesystem::exists(fontsDir))
    {
      try
      {
        for (const auto &entry : std::filesystem::directory_iterator(fontsDir))
        {
          if (!entry.is_regular_file())
          {
            continue;
          }
          const auto ext = entry.path().extension().string();
          if (ext == ".ttf" || ext == ".TTF" || ext == ".otf" || ext == ".OTF")
          {
            return entry.path().string();
          }
        }
      }
      catch (const std::exception &e)
      {
        CubatariumLogError("Text",
                           std::string("Font scan failed: ") + e.what());
      }
    }
  }

  std::vector<std::string> localFonts = ScanFontsDirectory();
  for (const auto &font : localFonts)
  {
    if (std::filesystem::exists(font))
    {
      return font;
    }
  }

  return GetSystemFontPath();
}

std::vector<std::string> UTextRenderer::ScanFontsDirectory()
{
  std::vector<std::string> fonts;
  std::string fontsDir = "fonts";

  if (!std::filesystem::exists(fontsDir))
  {
    return fonts;
  }

  try
  {
    for (const auto &entry : std::filesystem::directory_iterator(fontsDir))
    {
      if (entry.is_regular_file())
      {
        std::string extension = entry.path().extension().string();
        // Check for common font extensions
        if (extension == ".ttf" || extension == ".TTF" || extension == ".otf" ||
            extension == ".OTF")
        {
          fonts.push_back(entry.path().string());
        }
      }
    }
  }
  catch (const std::exception &e)
  {
    std::cerr << "Error scanning fonts directory: " << e.what() << std::endl;
  }

  return fonts;
}

std::string UTextRenderer::GetSystemFontPath()
{
#if defined(__linux__) && !defined(__ANDROID__)
  const char *linuxOpen = "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf";
  if (std::filesystem::exists(linuxOpen))
  {
    return linuxOpen;
  }
#endif
  return kBundledUiFontRelPath;
}

} // namespace cutum
