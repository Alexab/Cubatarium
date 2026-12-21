#include "Gui/Preview/PreviewRenderResources.h"
#include "Render/Engine/RenderImageStorageReport.h"
#include "Render/Engine/RenderOverlayQuad.h"
#include "Render/Engine/TerrainGpuBufferReport.h"
#include "Render/Lighting/SectionLightAtlas.h"
#include "Render/Lighting/SectionLightBindingTable.h"
#include <GLFW/glfw3.h>
#include <array>
#include <fstream>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>

namespace
{
using Atlas = cutum::SectionLightAtlas;
using Volume = cutum::SectionLightVolume;
bool GlesContext = false;

void Expect(bool condition, const char *message)
{
  if (!condition)
    throw std::runtime_error(message);
}

template <class Output> void ReadRedWords(int width, int height, Output &out)
{
  Expect(out.size() == size_t(width) * size_t(height),
         "readback extent matches destination");
  const auto before = glGetError();
  if (before != GL_NO_ERROR)
    throw std::runtime_error("GL error before integer readback: " +
                             std::to_string(before));
  // GLES3 guarantees RGBA_INTEGER for integer color readback, not RED_INTEGER.
  // Keep exact32-bit channels; extract red only after the legal RGBA transfer.
  std::vector<uint32_t> rgba(out.size() * 4);
  glReadPixels(0, 0, width, height, GL_RGBA_INTEGER, GL_UNSIGNED_INT,
               rgba.data());
  const auto error = glGetError();
  if (error != GL_NO_ERROR)
    throw std::runtime_error("integer readback GL error: " +
                             std::to_string(error));
  for (size_t n = 0; n < out.size(); ++n)
    out[n] = rgba[n * 4];
}

GLuint Compile(GLenum type, const char *source)
{
  std::string adapted(source);
  if (GlesContext)
  {
    const std::string desktop_version = "#version 330 core\n";
    Expect(adapted.compare(0, desktop_version.size(), desktop_version) == 0,
           "driver shader declares expected source language");
    adapted.replace(0, desktop_version.size(),
                    "#version 300 es\nprecision highp float;\n"
                    "precision highp int;\nprecision highp usampler3D;\n");
    source = adapted.c_str();
  }
  const auto shader = glCreateShader(type);
  glShaderSource(shader, 1, &source, nullptr);
  glCompileShader(shader);
  GLint compiled = 0;
  glGetShaderiv(shader, GL_COMPILE_STATUS, &compiled);
  if (!compiled)
  {
    char log[2048]{};
    glGetShaderInfoLog(shader, sizeof(log), nullptr, log);
    throw std::runtime_error(std::string("atlas shader: ") + log);
  }
  return shader;
}

std::shared_ptr<const Volume> Pattern(unsigned seed)
{
  auto result = std::make_shared<Volume>();
  for (int z = 0; z < Volume::Width; ++z)
    for (int y = 0; y < Volume::Width; ++y)
      for (int x = 0; x < Volume::Width; ++x)
      {
        const auto sky = (x + 3 * y + 5 * z + seed) & 15;
        const auto block = (7 * x + 11 * y + 13 * z + 3 * seed) & 15;
        result->cells[x + Volume::Width * (y + Volume::Width * z)] =
            static_cast<uint8_t>(sky | (block << 4));
      }
  return result;
}

void RunOrderedBindings()
{
  using Table = cutum::SectionLightBindingTable;
  Table table;
  Expect(table.Initialize(2, 8u * Volume::CellCount, 8, true),
         "reserve ordered metadata and page inside bounded storage");
  auto resident_data = Pattern(97);
  const glm::ivec3 resident_origin(-64, -48, 16);
  const auto resident =
      table.Create({7, 41, 0}, resident_data, resident_origin);
  Expect(resident && !table.Create({7, 42, 0}, Pattern(98), {}),
         "resident metadata exhaustion leaves ordered reservation available");
  Expect(table.GetAtlas().GetLayout().bytes == 8u * Volume::CellCount &&
             table.GetAtlas().GetStatistics().ordered_pages == 1,
         "fallback reserves no extra atlas bytes or pages beyond configured "
         "capacity");
  const auto vertex =
      Compile(GL_VERTEX_SHADER,
              "#version 330 core\n"
              "void main(){vec2 p=vec2((gl_VertexID<<1)&2,gl_VertexID&2);"
              "gl_Position=vec4(p*2.0-1.0,0,1);}");
  const std::string source =
      std::string("#version 330 core\n") + Table::ShaderInterface() +
      "uniform uvec4 handle; uniform ivec3 probeOrigin; uniform int column;"
      "layout(location=0) out uint result;"
      "void main(){ivec2 p=ivec2(gl_FragCoord.xy)-ivec2(column*20,0);uint "
      "value;"
      "bool ok=sectionLightFetch(handle,probeOrigin+"
      "ivec3(p.x-2,p.y%20-2,p.y/20-2),value);result=ok?value:256u;}";
  const auto fragment = Compile(GL_FRAGMENT_SHADER, source.c_str());
  const auto program = glCreateProgram();
  glAttachShader(program, vertex);
  glAttachShader(program, fragment);
  glLinkProgram(program);
  GLint linked = 0;
  glGetProgramiv(program, GL_LINK_STATUS, &linked);
  Expect(linked != 0,
         "ordered draw sampler compiles production binding interface");
  GLuint vao = 0, target = 0, framebuffer = 0;
  glGenVertexArrays(1, &vao);
  glBindVertexArray(vao);
  glGenTextures(1, &target);
  glBindTexture(GL_TEXTURE_2D, target);
  constexpr int count = 8, width = count * 20;
  glTexImage2D(GL_TEXTURE_2D, 0, GL_R32UI, width, 400, 0, GL_RED_INTEGER,
               GL_UNSIGNED_INT, nullptr);
  glGenFramebuffers(1, &framebuffer);
  glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D,
                         target, 0);
  Expect(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE,
         "ordered draw integer target complete");
  glDisable(GL_BLEND);
  glDisable(GL_DEPTH_TEST);
  glDisable(GL_SCISSOR_TEST);
  glDisable(GL_CULL_FACE);
  glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
  glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
  glPixelStorei(GL_PACK_ALIGNMENT, 4);
  glUseProgram(program);
  glUniform1i(glGetUniformLocation(program, "uSectionLightAtlas"), 7);
  glUniform1i(glGetUniformLocation(program, "uSectionLightBindings"), 8);
  const auto bind = [&](Table &storage)
  {
    Expect(storage.Bind(7, 8), "ordered draw textures bind");
    const auto incarnation = storage.ShaderIncarnation();
    glUniform2uiv(
        glGetUniformLocation(program, "uSectionLightTableIncarnation"), 1,
        incarnation.data());
  };
  const auto draw = [&](Table::Handle handle, glm::ivec3 origin, int column)
  {
    const auto words = handle.ShaderWords();
    glUniform4uiv(glGetUniformLocation(program, "handle"), 1, words.data());
    glUniform3i(glGetUniformLocation(program, "probeOrigin"), origin.x,
                origin.y, origin.z);
    glUniform1i(glGetUniformLocation(program, "column"), column);
    glViewport(column * 20, 0, 20, 400);
    glDrawArrays(GL_TRIANGLES, 0, 3);
  };
  bind(table);
  std::array<Table::Handle, count> handles;
  std::array<std::shared_ptr<const Volume>, count> volumes;
  std::array<glm::ivec3, count> origins;
  for (int n = 0; n < count; ++n)
  {
    volumes[n] = Pattern(11 + n);
    origins[n] = {-32 * n, -48 + 16 * n, 16 * (n - 2)};
    const auto next = table.StageForOrderedDraw({7, uint64_t(100 + n), 0},
                                                volumes[n], origins[n]);
    Expect(next && table.IsLive(*next),
           "full resident table still stages exact field");
    if (n)
      Expect(!table.IsLive(handles[n - 1]),
             "next ordered stage invalidates old CPU ticket");
    handles[n] = *next;
    draw(*next, origins[n], n);
    // Deliberately no readback, fence wait or glFinish between reuse and draw.
  }
  std::vector<uint32_t> pixels(width * 400);
  ReadRedWords(width, 400, pixels);
  for (int n = 0; n < count; ++n)
    for (int z = 0; z < 20; ++z)
      for (int y = 0; y < 20; ++y)
        for (int x = 0; x < 20; ++x)
          Expect(pixels[(y + 20 * z) * width + n * 20 + x] ==
                     volumes[n]->cells[x + 20 * (y + 20 * z)],
                 "all queued draws retain their own8000field cells across "
                 "ordered reuse");
  const auto check = [&](Table::Handle handle, glm::ivec3 origin,
                         std::shared_ptr<const Volume> expected)
  {
    draw(handle, origin, 0);
    std::vector<uint32_t> result(20 * 400);
    ReadRedWords(20, 400, result);
    for (int z = 0; z < 20; ++z)
      for (int y = 0; y < 20; ++y)
        for (int x = 0; x < 20; ++x)
          Expect(result[(y + 20 * z) * 20 + x] ==
                     (expected ? expected->cells[x + 20 * (y + 20 * z)] : 256u),
                 "ordered/resident/stale shader lookup matches complete "
                 "independent field");
  };
  check(handles[0], origins[0], {});
  check(*resident, resident_origin, resident_data);
  glBindBuffer(GL_TEXTURE_2D, 0); // Caller error must be rejected before reuse.
  Expect(!table.StageForOrderedDraw({7, 1000, 0}, Pattern(99), {}) &&
             table.IsLive(handles.back()),
         "caller GL error leaves previous ordered resource unchanged");
  check(handles.back(), origins.back(), volumes.back());
  Expect(!table.StageForOrderedDraw({7, 107, 0}, Pattern(99), origins.back()),
         "same physical owner cannot silently change immutable field contents");
  Expect(!table.IsLive(handles.back()),
         "failed reuse after invalidation is not shader-ready");
  check(handles.back(), origins.back(), {});
  const auto recovered =
      table.StageForOrderedDraw({7, 1000, 0}, Pattern(99), {});
  Expect(recovered && !table.Release(*recovered) &&
             !table.Replace(*recovered, {}, Pattern(1), {}),
         "normal release/replace cannot steal reserved ordered storage");
  check(*recovered, {}, Pattern(99));
  check(*resident, resident_origin, resident_data);
  Expect(table.GetAtlas().GetStatistics().live == 1 &&
             table.GetAtlas().GetStatistics().ordered_uploads == count + 1,
         "resident ownership and exact bounded fallback uploads are preserved");
  Table tiny;
  Expect(tiny.Initialize(1, Volume::CellCount, 1, true) &&
             !tiny.Create({1, 1, 0}, Pattern(1), {}),
         "one page/one metadata slot supports ordered-only device budget");
  bind(tiny);
  const auto tiny_draw = tiny.StageForOrderedDraw({1, 1, 0}, Pattern(2), {});
  Expect(tiny_draw.has_value(),
         "minimum bounded budget can draw a correct field");
  check(*tiny_draw, {}, Pattern(2));
  tiny.Reset();
  Expect(!tiny.IsLive(*tiny_draw) &&
             !tiny.StageForOrderedDraw({1, 1, 0}, Pattern(2), {}),
         "reset invalidates ordered tickets and storage");
  Expect(glGetError() == GL_NO_ERROR,
         "ordered fallback driver has no GL errors");
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  glBindVertexArray(0);
  glUseProgram(0);
  glDeleteFramebuffers(1, &framebuffer);
  glDeleteTextures(1, &target);
  glDeleteVertexArrays(1, &vao);
  glDeleteProgram(program);
  glDeleteShader(vertex);
  glDeleteShader(fragment);
}

void RunBindings()
{
  using Table = cutum::SectionLightBindingTable;
  Table table;
  Expect(!table.Create({}, Pattern(1), {}) && !table.Bind(7, 8),
         "uninitialized binding table rejects allocation and binding");
  Expect(!table.Initialize(0) &&
             !table.Initialize(std::numeric_limits<uint32_t>::max()),
         "zero/hostile binding limits do not allocate unbounded storage");
  Expect(table.Initialize(3, 8u * Volume::CellCount, 8) &&
             table.Capacity() == 3 && !table.Initialize(),
         "bounded table initialized exactly once");

  const auto vertex =
      Compile(GL_VERTEX_SHADER,
              "#version 330 core\n"
              "void main(){vec2 p=vec2((gl_VertexID<<1)&2,gl_VertexID&2);"
              "gl_Position=vec4(p*2.0-1.0,0,1);}");
  const auto source = std::string("#version 330 core\n") +
                      Table::ShaderInterface() +
                      "\nuniform uvec4 handle; uniform ivec3 probeOrigin;"
                      "layout(location=0) out uint result;"
                      "void main(){ivec2 p=ivec2(gl_FragCoord.xy);uint value;"
                      "bool ok=sectionLightFetch(handle,probeOrigin+"
                      "ivec3(p.x-2,p.y%20-2,p.y/20-2),value);"
                      "result=ok?value:256u;}";
  const auto fragment = Compile(GL_FRAGMENT_SHADER, source.c_str());
  const auto program = glCreateProgram();
  glAttachShader(program, vertex);
  glAttachShader(program, fragment);
  glLinkProgram(program);
  GLint linked = 0;
  glGetProgramiv(program, GL_LINK_STATUS, &linked);
  Expect(linked != 0, "production integer binding interface links on GL3.3");
  GLuint vao = 0, target = 0, framebuffer = 0;
  glGenVertexArrays(1, &vao);
  glBindVertexArray(vao);
  glGenTextures(1, &target);
  glBindTexture(GL_TEXTURE_2D, target);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_R32UI, 20, 400, 0, GL_RED_INTEGER,
               GL_UNSIGNED_INT, nullptr);
  glGenFramebuffers(1, &framebuffer);
  glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D,
                         target, 0);
  Expect(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE,
         "binding probe readback target complete");

  GLuint sentinel = 0, pbo = 0;
  glActiveTexture(GL_TEXTURE3);
  glGenTextures(1, &sentinel);
  glBindTexture(GL_TEXTURE_2D, sentinel);
  glGenBuffers(1, &pbo);
  glBindBuffer(GL_PIXEL_UNPACK_BUFFER, pbo);
  glBufferData(GL_PIXEL_UNPACK_BUFFER, 4096, nullptr, GL_STATIC_DRAW);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 8);
  glPixelStorei(GL_UNPACK_ROW_LENGTH, 43);
  glPixelStorei(GL_UNPACK_IMAGE_HEIGHT, 41);
  glPixelStorei(GL_UNPACK_SKIP_PIXELS, 2);
  glPixelStorei(GL_UNPACK_SKIP_ROWS, 3);
  glPixelStorei(GL_UNPACK_SKIP_IMAGES, 4);
  const auto check_state = [&]()
  {
    const std::array<std::pair<GLenum, GLint>, 9> expected{
        {{GL_ACTIVE_TEXTURE, GL_TEXTURE3},
         {GL_TEXTURE_BINDING_2D, static_cast<GLint>(sentinel)},
         {GL_PIXEL_UNPACK_BUFFER_BINDING, static_cast<GLint>(pbo)},
         {GL_UNPACK_ALIGNMENT, 8},
         {GL_UNPACK_ROW_LENGTH, 43},
         {GL_UNPACK_IMAGE_HEIGHT, 41},
         {GL_UNPACK_SKIP_PIXELS, 2},
         {GL_UNPACK_SKIP_ROWS, 3},
         {GL_UNPACK_SKIP_IMAGES, 4}}};
    for (const auto [name, value] : expected)
    {
      GLint actual = -1;
      glGetIntegerv(name, &actual);
      Expect(actual == value, "binding upload preserves caller GL state");
    }
  };
  const auto probe = [&](Table &source_table, Table::Handle handle,
                         glm::ivec3 origin, const Volume *expected,
                         bool wrong_incarnation = false)
  {
    Expect(source_table.Bind(7, 8), "binding resources bind to distinct units");
    check_state();
    glUseProgram(program);
    glUniform1i(glGetUniformLocation(program, "uSectionLightAtlas"), 7);
    glUniform1i(glGetUniformLocation(program, "uSectionLightBindings"), 8);
    auto incarnation = source_table.ShaderIncarnation();
    if (wrong_incarnation)
      incarnation[1] ^= 1;
    glUniform2uiv(
        glGetUniformLocation(program, "uSectionLightTableIncarnation"), 1,
        incarnation.data());
    const auto words = handle.ShaderWords();
    glUniform4uiv(glGetUniformLocation(program, "handle"), 1, words.data());
    glUniform3i(glGetUniformLocation(program, "probeOrigin"), origin.x,
                origin.y, origin.z);
    glViewport(0, 0, 20, 400);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    std::array<uint32_t, Volume::CellCount> result{};
    ReadRedWords(20, 400, result);
    for (size_t n = 0; n < result.size(); ++n)
      if (result[n] != (expected ? expected->cells[n] : 256u))
        throw std::runtime_error(
            "binding shader mismatch at cell " + std::to_string(n) +
            " origin=" + std::to_string(origin.x) + "," +
            std::to_string(origin.y) + "," + std::to_string(origin.z) +
            " actual=" + std::to_string(result[n]));
    Expect(glGetError() == GL_NO_ERROR, "binding lookup has no GL errors");
  };

  const glm::ivec3 origin(-320, -64, 48);
  const auto initial = Pattern(3);
  const auto first = table.Create({0, 7, 0}, initial, origin);
  const auto second = table.Create({0, 7, 0}, initial, origin);
  const auto third = table.Create({0, 7, 0}, initial, origin);
  Expect(first && second && third && first->index == 0 &&
             first->generation == 0 && first->valid &&
             table.GetAtlas().GetStatistics().uploads == 1,
         "binding zero/revision zero valid, independent readers share page");
  check_state();
  Expect(!table.Create({1, 1, 0}, Pattern(4), origin) && !table.Bind(7, 7) &&
             !table.Bind(7, 999999),
         "binding capacity and texture units are bounded");
  probe(table, *first, origin, initial.get());
  probe(table, *second, origin, initial.get());
  probe(table, *first, origin, nullptr, true);
  probe(table, {}, origin, nullptr);
  auto out_of_bounds = *first;
  out_of_bounds.index = std::numeric_limits<uint32_t>::max();
  probe(table, out_of_bounds, origin, nullptr);
  probe(table, *first, origin + glm::ivec3(40, 0, 0), nullptr);

  const auto successor = Pattern(9);
  Expect(table.Replace(*first, {0, 7, 1}, successor, origin) &&
             table.IsLive(*first),
         "field replacement keeps stable geometry binding handle");
  probe(table, *first, origin, successor.get());
  probe(table, *second, origin, initial.get());
  probe(table, *third, origin, initial.get());
  // Owner1 is already live, so Acquire shares it without a GL upload. An
  // unrelated prior error must not turn a successful table write into a
  // reported failure after it has already changed a published binding.
  glBindBuffer(GL_TEXTURE_2D,
               0); // Deliberate GL_INVALID_ENUM, no state change.
  Expect(!table.Replace(*second, {0, 7, 1}, successor, origin),
         "pending GL error rejects replacement without changing live entry");
  probe(table, *second, origin, initial.get());
  glBindBuffer(GL_TEXTURE_2D, 0);
  Expect(!table.Release(*second) && table.IsLive(*second),
         "failed release keeps a valid retryable binding");
  probe(table, *second, origin, initial.get());
  Expect(table.Replace(*first, {0, 7, 1}, successor, origin) &&
             table.GetAtlas().GetStatistics().uploads == 2,
         "same field does not upload or retire another reader");
  Expect(!table.Replace(*first, {0, 7, 1}, Pattern(2), origin) &&
             !table.Replace(*first, {0, 7, 2}, nullptr, origin),
         "contradictory owner and absent volume retain predecessor");
  probe(table, *first, origin, successor.get());
  Expect(table.Replace(*first, {0, 7, 1}, successor,
                       {std::numeric_limits<int>::max(), 0, 0}),
         "extreme origin can be represented exactly");
  probe(table, *first, {std::numeric_limits<int>::min() + 2, 0, 0}, nullptr);
  Expect(table.Replace(*first, {0, 7, 1}, successor, origin),
         "origin metadata restores without changing the field");
  Expect(table.Release(*second) && !table.Release(*second) &&
             !table.Replace(*second, {0, 7, 2}, successor, origin),
         "released binding rejects duplicate and stale operations");
  probe(table, *second, origin, nullptr);
  const glm::ivec3 extreme(-2147483600, 2147483600, -48);
  const auto reused = table.Create({1, 7, 0}, initial, extreme);
  Expect(reused && reused->index == second->index &&
             reused->generation != second->generation,
         "index reuse increments generation across different world owners");
  probe(table, *second, origin, nullptr);
  probe(table, *reused, extreme, initial.get());

  // One page leaves no room for an immutable successor. Its existing binding
  // must remain readable; this is not permission to overwrite a live page.
  Table tiny;
  Expect(tiny.Initialize(1, Volume::CellCount, 1), "one-page table allocated");
  const auto retained = tiny.Create({0, 0, 0}, initial, origin);
  Expect(retained && !tiny.Replace(*retained, {0, 0, 1}, successor, origin),
         "page pressure retains current binding");
  probe(tiny, *retained, origin, initial.get());
  Expect(tiny.Release(*retained) && !tiny.Create({0, 0, 1}, successor, origin),
         "free binding index cannot bypass atlas retirement fence");
  glFinish();
  tiny.CollectRetired();
  const auto recycled = tiny.Create({0, 0, 1}, successor, origin);
  Expect(recycled && recycled->generation != retained->generation,
         "completed atlas fence permits page and binding reuse");
  probe(tiny, *retained, origin, nullptr);
  probe(tiny, *recycled, origin, successor.get());
  tiny.Reset();

  Table rows;
  Expect(rows.Initialize(129, Volume::CellCount, 1),
         "multi-row table initializes with one shared physical page");
  std::vector<Table::Handle> row_handles;
  for (int n = 0; n < 129; ++n)
  {
    const auto handle = rows.Create({0, 0, 0}, initial, origin);
    Expect(handle.has_value(), "all declared binding rows are usable");
    row_handles.push_back(*handle);
  }
  probe(rows, row_handles[0], origin, initial.get());
  probe(rows, row_handles[127], origin, initial.get());
  probe(rows, row_handles[128], origin, initial.get());
  Expect(rows.GetAtlas().GetStatistics().uploads == 1,
         "binding metadata does not duplicate the shared physical field");
  rows.Reset();

  const auto old = *first;
  table.Reset();
  Expect(!table.IsLive(old) && table.Initialize(1, Volume::CellCount, 1),
         "reset removes all previous bindings");
  const auto reset = table.Create({0, 7, 0}, initial, origin);
  Expect(
      reset && reset->index == old.index &&
          reset->generation == old.generation &&
          reset->table_incarnation != old.table_incarnation,
      "table incarnation protects reset ABA even at identical slot/generation");
  probe(table, old, origin, nullptr);
  probe(table, *reset, origin, initial.get());
  Expect(table.Release(*reset), "last live binding released");
  probe(table, *reset, origin, nullptr);
  glFinish();
  table.CollectRetired();
  table.Reset();

  glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
  glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
  glPixelStorei(GL_UNPACK_IMAGE_HEIGHT, 0);
  glPixelStorei(GL_UNPACK_SKIP_PIXELS, 0);
  glPixelStorei(GL_UNPACK_SKIP_ROWS, 0);
  glPixelStorei(GL_UNPACK_SKIP_IMAGES, 0);
  glDeleteBuffers(1, &pbo);
  glDeleteTextures(1, &sentinel);
  glDeleteFramebuffers(1, &framebuffer);
  glDeleteTextures(1, &target);
  glDeleteVertexArrays(1, &vao);
  glDeleteProgram(program);
  glDeleteShader(vertex);
  glDeleteShader(fragment);
  Expect(glGetError() == GL_NO_ERROR, "binding cleanup has no GL errors");
}

void Run()
{
  const auto portable = Atlas::Layout::Choose(256, 32u * 1024u * 1024u, 4096);
  Expect(portable.texture_width == 240 && portable.capacity == 1728 &&
             portable.bytes == 1728u * Volume::CellCount,
         "device capability bounds padded3D page capacity");
  Expect(!Atlas::Layout::Choose(19, 100000, 8).capacity &&
             !Atlas::Layout::Choose(1024, Volume::CellCount - 1, 8).capacity &&
             !Atlas::Layout::Choose(1024, 100000, 0).capacity,
         "no page is promised below device, memory or page limits");
  const auto hostile = Atlas::Layout::Choose(
      std::numeric_limits<int>::max(), std::numeric_limits<size_t>::max(),
      std::numeric_limits<uint32_t>::max());
  Expect(hostile.capacity &&
             hostile.bytes / Volume::CellCount == hostile.capacity,
         "large capability inputs do not overflow page accounting");

  const auto vertex =
      Compile(GL_VERTEX_SHADER,
              "#version 330 core\n"
              "void main(){vec2 p=vec2((gl_VertexID<<1)&2,gl_VertexID&2);"
              "gl_Position=vec4(p*2.0-1.0,0,1);}");
  const auto fragment =
      Compile(GL_FRAGMENT_SHADER,
              "#version 330 core\n"
              "uniform usampler3D field; uniform ivec3 origin;"
              "layout(location=0) out uint packedLight;"
              "void main(){ivec2 p=ivec2(gl_FragCoord.xy);"
              "packedLight=texelFetch(field,origin+ivec3(p.x,p.y%20,p.y/20),0).r;}");
  const auto program = glCreateProgram();
  glAttachShader(program, vertex);
  glAttachShader(program, fragment);
  glLinkProgram(program);
  GLint linked = 0;
  glGetProgramiv(program, GL_LINK_STATUS, &linked);
  Expect(linked != 0, "GL3.3 integer field sampler links");
  GLuint vao = 0, target = 0, framebuffer = 0;
  glGenVertexArrays(1, &vao);
  glBindVertexArray(vao);
  glGenTextures(1, &target);
  glBindTexture(GL_TEXTURE_2D, target);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_R32UI, 20, 400, 0, GL_RED_INTEGER,
               GL_UNSIGNED_INT, nullptr);
  glGenFramebuffers(1, &framebuffer);
  glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D,
                         target, 0);
  Expect(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE,
         "independent integer readback target complete");

  GLuint sentinel = 0, pbo = 0;
  glActiveTexture(GL_TEXTURE3);
  glGenTextures(1, &sentinel);
  glBindTexture(GL_TEXTURE_3D, sentinel);
  glGenBuffers(1, &pbo);
  glBindBuffer(GL_PIXEL_UNPACK_BUFFER, pbo);
  glBufferData(GL_PIXEL_UNPACK_BUFFER, 4096, nullptr, GL_STATIC_DRAW);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 8);
  glPixelStorei(GL_UNPACK_ROW_LENGTH, 43);
  glPixelStorei(GL_UNPACK_IMAGE_HEIGHT, 41);
  glPixelStorei(GL_UNPACK_SKIP_PIXELS, 2);
  glPixelStorei(GL_UNPACK_SKIP_ROWS, 3);
  glPixelStorei(GL_UNPACK_SKIP_IMAGES, 4);
  const auto check_state = [&]()
  {
    const std::array<std::pair<GLenum, GLint>, 9> state{
        {{GL_ACTIVE_TEXTURE, GL_TEXTURE3},
         {GL_TEXTURE_BINDING_3D, static_cast<GLint>(sentinel)},
         {GL_PIXEL_UNPACK_BUFFER_BINDING, static_cast<GLint>(pbo)},
         {GL_UNPACK_ALIGNMENT, 8},
         {GL_UNPACK_ROW_LENGTH, 43},
         {GL_UNPACK_IMAGE_HEIGHT, 41},
         {GL_UNPACK_SKIP_PIXELS, 2},
         {GL_UNPACK_SKIP_ROWS, 3},
         {GL_UNPACK_SKIP_IMAGES, 4}}};
    for (const auto [name, expected] : state)
    {
      GLint actual = -1;
      glGetIntegerv(name, &actual);
      Expect(actual == expected, "atlas preserves caller upload/binding state");
    }
  };

  Atlas atlas;
  Expect(!atlas.Acquire({}, Pattern(0)) && !atlas.Bind(7),
         "uninitialized atlas cannot supply pages or bindings");
  Expect(atlas.Initialize(8u * Volume::CellCount, 8),
         "bounded atlas allocated");
  Expect(atlas.GetLayout().capacity == 8, "eight-page memory ceiling honored");
  check_state();
  const auto probe = [&](Atlas::Page page, const Volume &expected)
  {
    const auto origin = atlas.Origin(page);
    Expect(origin.has_value() && atlas.Bind(7), "live page can be sampled");
    check_state();
    glUseProgram(program);
    glUniform1i(glGetUniformLocation(program, "field"), 7);
    glUniform3i(glGetUniformLocation(program, "origin"), origin->x, origin->y,
                origin->z);
    glViewport(0, 0, 20, 400);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    std::array<uint32_t, Volume::CellCount> result{};
    ReadRedWords(20, 400, result);
    for (size_t n = 0; n < result.size(); ++n)
      if (result[n] != expected.cells[n])
      {
        const auto error = glGetError();
        GLint format = 0, type = 0;
        glGetIntegerv(GL_IMPLEMENTATION_COLOR_READ_FORMAT, &format);
        glGetIntegerv(GL_IMPLEMENTATION_COLOR_READ_TYPE, &type);
        throw std::runtime_error(
            "shader atlas sample mismatch at cell " + std::to_string(n) +
            " actual=" + std::to_string(result[n]) +
            " expected=" + std::to_string(expected.cells[n]) +
            " gl_error=" + std::to_string(error) +
            " implementation_read_format=" + std::to_string(format) +
            " type=" + std::to_string(type));
      }
    Expect(glGetError() == GL_NO_ERROR, "field sampling has no GL errors");
  };
  std::array<Atlas::Page, 8> pages;
  std::array<std::shared_ptr<const Volume>, 8> volumes;
  for (unsigned n = 0; n < pages.size(); ++n)
  {
    volumes[n] = Pattern(n);
    // Equal field IDs/revisions in different worlds are distinct owners.
    const Atlas::Owner owner{n == 0 ? 0u : 1u, 7, n < 2 ? 0u : n};
    const auto page = atlas.Acquire(owner, volumes[n]);
    Expect(page.has_value(), "free page acquired");
    pages[n] = *page;
    probe(*page, *volumes[n]);
  }
  Expect(
      pages[0].valid && pages[0].slot == 0 && pages[0].generation == 0,
      "page zero, generation zero and revision zero are valid explicit values");
  const auto shared = atlas.Acquire({0, 7, 0}, volumes[0]);
  Expect(shared == pages[0] && atlas.GetStatistics().uploads == 8,
         "same immutable owner shares page without another upload");
  auto contradictory = std::make_shared<Volume>(*volumes[0]);
  contradictory->cells[0] ^= 1;
  Expect(!atlas.Acquire({0, 7, 0}, contradictory),
         "same owner cannot overwrite its immutable GPU bytes");
  Expect(atlas.Release(*shared) && atlas.IsLive(pages[0]),
         "one consumer cannot retire another consumer's shared page");
  Expect(!atlas.Acquire({2, 7, 0}, Pattern(9)),
         "capacity pressure cannot evict live readers implicitly");
  Expect(atlas.Release(pages[0]) && !atlas.IsLive(pages[0]) &&
             !atlas.Origin(pages[0]) && !atlas.Release(pages[0]),
         "last release retires page and rejects duplicate/stale handles");
  Expect(!atlas.Acquire({2, 7, 0}, Pattern(9)),
         "retired page cannot be reused before explicit fence collection");
  glFinish();
  atlas.CollectRetired();
  const auto successor_volume = Pattern(9);
  const auto successor = atlas.Acquire({2, 7, 0}, successor_volume);
  Expect(successor && successor->slot == pages[0].slot &&
             successor->generation != pages[0].generation &&
             !atlas.IsLive(pages[0]),
         "fence completion permits generation-safe reuse");
  probe(*successor, *successor_volume);
  for (unsigned n = 1; n < pages.size(); ++n)
    probe(pages[n], *volumes[n]);
  Expect(atlas.GetStatistics().uploaded_bytes == 9u * Volume::CellCount,
         "only immutable new pages upload bytes");
  atlas.Reset();
  Expect(!atlas.IsLive(*successor) && atlas.Initialize(Volume::CellCount, 1),
         "reset invalidates previous atlas handles");
  const auto zero = std::make_shared<const Volume>();
  const auto reset_page = atlas.Acquire({2, 7, 0}, zero);
  Expect(reset_page &&
             reset_page->atlas_incarnation != successor->atlas_incarnation &&
             !atlas.IsLive(*successor),
         "atlas recreation cannot produce ABA handles");
  probe(*reset_page, *zero);
  atlas.Reset();
  glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
  glDeleteBuffers(1, &pbo);
  glDeleteTextures(1, &sentinel);
  glDeleteFramebuffers(1, &framebuffer);
  glDeleteTextures(1, &target);
  glDeleteVertexArrays(1, &vao);
  glDeleteProgram(program);
  glDeleteShader(vertex);
  glDeleteShader(fragment);
  Expect(glGetError() == GL_NO_ERROR, "atlas cleanup has no GL errors");
}
void RunImageStorage(const char *path)
{
  using namespace cutum;
  using Role = RenderImageRole;
  SectionLightBindingTable lights;
  Expect(lights.Initialize(129, 8 * Volume::CellCount, 8, true),
         "initialize the production light atlas and binding metadata textures");
  const auto original = Pattern(3);
  const auto first = lights.Create({1, 1, 1}, original, {});
  const auto alias = lights.Create({1, 1, 1}, original, {16, 0, 0});
  Expect(first && alias && lights.GetAtlas().GetStatistics().live == 1,
         "two bindings share one light page");
  PreviewRenderTarget preview;
  Expect(preview.Initialize(21), "initialize the production preview color and depth target");

  const auto imageSample = [&] {
    RenderImageCensus census;
    lights.InspectRenderImages(census);
    census.Add(Role::ContentColor, GL_TEXTURE_2D, preview.Color);
    census.Add(Role::ItemPreviewColor, GL_TEXTURE_2D, preview.Color);
    census.Add(Role::ContentDepth, GL_RENDERBUFFER, preview.Depth);
    return census.Read();
  };
  const auto expectExtents = [&](const RenderImageSnapshot &sample, int side) {
    Expect(sample.contextAvailable && !sample.failedQueries && !sample.overflow &&
               sample.images.size() == 4 && sample.references == 5 &&
               sample.logicalBytes == 64000u + 8192u + std::uint64_t(side) * side * 7,
           "measure the distinct light textures, preview color and depth image");
    const auto find = [&](Role role) -> const RenderImageLevel & {
      const auto row = std::find_if(sample.images.begin(), sample.images.end(), [&](const auto &image) {
        return (image.roles & (std::uint32_t{1} << static_cast<std::size_t>(role))) != 0;
      });
      Expect(row != sample.images.end(), "observe the expected image role");
      Expect(row->levels.size() == 1, "the selected target owns one defined image level");
      return row->levels.front();
    };
    Expect(find(Role::LightAtlas).format == GL_R8UI && find(Role::LightAtlas).depth == 40 &&
               find(Role::LightAtlas).bitsPerSample == 8 &&
               find(Role::LightMetadata).width == 256 && find(Role::LightMetadata).height == 2 &&
               find(Role::LightMetadata).format == GL_RGBA32UI && find(Role::LightMetadata).bitsPerSample == 128 &&
               &find(Role::ContentColor) == &find(Role::ItemPreviewColor) &&
               find(Role::ContentColor).width == side && find(Role::ContentColor).bitsPerSample == 32 &&
               find(Role::ContentDepth).height == side && find(Role::ContentDepth).bitsPerSample == 24,
           "verify actual atlas, metadata and framebuffer formats and count a shared texture once");
  };

  RenderOverlayQuad overlay;
  glBindBuffer(GL_TEXTURE_2D, 0);
  Expect(!overlay.Initialize() && !overlay.VertexArray() && !overlay.VertexBuffer() && !overlay.IndexBuffer(),
         "a controlled GL error cannot publish an incomplete overlay");
  Expect(overlay.Initialize(), "initialize the overlay with its owned index buffer");
  const auto vao = overlay.VertexArray(), vbo = overlay.VertexBuffer(), ebo = overlay.IndexBuffer();
  Expect(overlay.Initialize() && overlay.IndexBuffer() == ebo, "reuse the live overlay allocation");
  TerrainGpuBufferCensus overlayBuffers;
  overlayBuffers.Add(TerrainGpuBufferRole::OverlayQuad, vbo);
  overlayBuffers.Add(TerrainGpuBufferRole::OverlayQuad, ebo);
  const auto overlayLive = overlayBuffers.Read();
  Expect(overlayLive.total.objects == 2 && overlayLive.total.bytes == 88 &&
             !overlayLive.failedQueries, "measure one overlay vertex store and one element store");

  const auto vs = Compile(GL_VERTEX_SHADER, "#version 330 core\nlayout(location=0) in vec2 p;"
                                           "void main(){gl_Position=vec4(p,0,1);}");
  const auto fs = Compile(GL_FRAGMENT_SHADER, "#version 330 core\nout vec4 c;"
                                             "void main(){c=vec4(1,0,0,1);}");
  const auto program = glCreateProgram();
  glAttachShader(program, vs);
  glAttachShader(program, fs);
  glLinkProgram(program);
  GLint linked{};
  glGetProgramiv(program, GL_LINK_STATUS, &linked);
  Expect(linked != 0, "compile the controlled overlay output for real index drawing");
  glBindFramebuffer(GL_FRAMEBUFFER, preview.Framebuffer);
  glViewport(0, 0, 21, 21);
  glDisable(GL_DEPTH_TEST);
  glClearColor(0, 0, 0, 1);
  glClear(GL_COLOR_BUFFER_BIT);
  glUseProgram(program);
  glBindVertexArray(vao);
  GLint attached{};
  glGetIntegerv(GL_ELEMENT_ARRAY_BUFFER_BINDING, &attached);
  Expect(static_cast<GLuint>(attached) == ebo, "the live overlay VAO consumes the owned indices");
  glDrawElements(GL_TRIANGLES, 6, GL_UNSIGNED_INT, nullptr);
  GLuint readback{};
  glGenBuffers(1, &readback);
  glBindBuffer(GL_PIXEL_PACK_BUFFER, readback);
  glBufferData(GL_PIXEL_PACK_BUFFER, 4, nullptr, GL_STREAM_READ);
  glReadPixels(10, 10, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
  glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
  glBindVertexArray(0);
  glUseProgram(0);
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  glDeleteProgram(program);
  glDeleteShader(vs);
  glDeleteShader(fs);

  lights.Bind(3, 4);
  glActiveTexture(GL_TEXTURE4);
  GLint old2d{}, old3d{}, oldDepth{};
  glGetIntegerv(GL_TEXTURE_BINDING_2D, &old2d);
  glGetIntegerv(GL_TEXTURE_BINDING_3D, &old3d);
  glGetIntegerv(GL_RENDERBUFFER_BINDING, &oldDepth);
  const auto initial = imageSample();
  expectExtents(initial, 21);
  GLint unit{}, after2d{}, after3d{}, afterDepth{};
  glGetIntegerv(GL_ACTIVE_TEXTURE, &unit);
  glGetIntegerv(GL_TEXTURE_BINDING_2D, &after2d);
  glGetIntegerv(GL_TEXTURE_BINDING_3D, &after3d);
  glGetIntegerv(GL_RENDERBUFFER_BINDING, &afterDepth);
  Expect(unit == GL_TEXTURE4 && old2d == after2d && old3d == after3d && oldDepth == afterDepth,
         "sampling never changes the current texture unit or texture and renderbuffer bindings");

  Expect(lights.Replace(*first, {1, 1, 2}, Pattern(11), {}) &&
             lights.GetAtlas().GetStatistics().live == 2 && lights.Release(*alias),
         "publish a new light page and retire the last reference to the predecessor");
  const auto heldPages = lights.GetAtlas().GetStatistics();
  Expect(heldPages.live == 1 && heldPages.retired == 1,
         "the atlas holds its retired page behind the existing fence");
  const auto oldColor = preview.Color, oldRenderbuffer = preview.Depth, oldFbo = preview.Framebuffer;
  Expect(!preview.Initialize(0) && preview.Color == oldColor && preview.Depth == oldRenderbuffer &&
             preview.Framebuffer == oldFbo, "a zero-sized candidate leaves the previous framebuffer published");
  Expect(preview.Initialize(33) && !glIsTexture(oldColor) && !glIsRenderbuffer(oldRenderbuffer) &&
             !glIsFramebuffer(oldFbo), "a successful resize retires the three predecessor names");
  const auto resized = imageSample();
  expectExtents(resized, 33);
  overlay.Reset();
  const auto overlayRetired = overlayBuffers.Read();
  Expect(!glIsVertexArray(vao) && !glIsBuffer(vbo) && !glIsBuffer(ebo) &&
             overlayRetired.namesWithoutObject == 2 && !overlayRetired.total.objects,
         "overlay reset retires the VAO and both buffers while the predecessor commands remain valid");
  std::array<unsigned char, 4> pixel{};
  glBindBuffer(GL_PIXEL_PACK_BUFFER, readback);
  glGetBufferSubData(GL_PIXEL_PACK_BUFFER, 0, 4, pixel.data());
  glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
  glDeleteBuffers(1, &readback);
  Expect(pixel == std::array<unsigned char, 4>{255, 0, 0, 255},
         "the queued read keeps the actual overlay output from the retired framebuffer");
  glFinish();
  lights.CollectRetired();
  Expect(lights.GetAtlas().GetStatistics().retired == 0, "collect the fenced predecessor page after GPU completion");

  const auto lightNames = [&] {
    RenderImageCensus census;
    lights.InspectRenderImages(census);
    return census;
  }();
  lights.Reset();
  preview.Reset();
  const auto retired = imageSample();
  const auto stale = lightNames.Read();
  Expect(retired.images.empty() && !retired.references && !retired.logicalBytes &&
             stale.namesWithoutObject == 2 && stale.images.empty() && glGetError() == GL_NO_ERROR,
         "retire all selected images without recreating old texture names");

  const nlohmann::json report{{"schema", "render-image-lifecycle.v1"}, {"status", "PASS"},
      {"initial", DescribeRenderImages(initial)}, {"resized", DescribeRenderImages(resized)},
      {"retired", DescribeRenderImages(retired)}, {"stale", DescribeRenderImages(stale)},
      {"overlay_live", DescribeTerrainGpuBuffers(overlayLive)}, {"overlay_retired", DescribeTerrainGpuBuffers(overlayRetired)},
      {"light_page_held_after_release", heldPages.retired}, {"light_page_collected", true},
      {"bindings_preserved", true}, {"failed_resize_retained_target", true},
      {"queued_overlay_pixel", pixel}};
  std::ofstream out(path);
  out << report.dump(2) << '\n';
  Expect(static_cast<bool>(out), "write the render image and overlay lifecycle result");
}

void RunAssetMipStorage(const char *path)
{
  using namespace cutum;
  using Role = RenderImageRole;
  std::array<GLuint, 3> names{};
  glGenTextures(static_cast<GLsizei>(names.size()), names.data());
  const auto makeRgba = [](GLuint texture) {
    std::array<unsigned char, 3 * 5 * 4> pixels{};
    pixels.fill(255);
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_SRGB8_ALPHA8, 3, 5, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
  };
  makeRgba(names[0]);
  glGenerateMipmap(GL_TEXTURE_2D);
  makeRgba(names[1]);
  glTexImage2D(GL_TEXTURE_2D, 3, GL_RGBA8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
  glBindTexture(GL_TEXTURE_2D, names[2]);
  const std::array<unsigned char, 8> compressed{};
  glCompressedTexImage2D(GL_TEXTURE_2D, 0, GL_COMPRESSED_RED_RGTC1, 4, 4, 0,
                         static_cast<GLsizei>(compressed.size()), compressed.data());
  Expect(glGetError() == GL_NO_ERROR, "create real complete, sparse and compressed GL image storage");
  RenderImageCensus census;
  census.Add(Role::ItemAlbedo, GL_TEXTURE_2D, names[0], RenderTextureLevels::Allocated);
  census.Add(Role::ModelTexture, GL_TEXTURE_2D, names[0]);
  census.Add(Role::ItemAlbedo, GL_TEXTURE_2D, names[1], RenderTextureLevels::Allocated);
  census.Add(Role::ModelTexture, GL_TEXTURE_2D, names[2], RenderTextureLevels::Allocated);
  const auto resident = census.Read();
  const auto levels = [&](GLuint name) -> const std::vector<RenderImageLevel> & {
    const auto image = std::find_if(resident.images.begin(), resident.images.end(), [name](const auto &entry) {
      return entry.name == name;
    });
    Expect(image != resident.images.end(), "find a successful driver image observation");
    return image->levels;
  };
  const auto &npot = levels(names[0]);
  const auto &sparse = levels(names[1]);
  const auto &blocks = levels(names[2]);
  GLint binding{};
  glGetIntegerv(GL_TEXTURE_BINDING_2D, &binding);
  Expect(resident.contextAvailable && !resident.failedQueries && resident.images.size() == 3 &&
             resident.references == 4 && resident.logicalBytes == 144 &&
             static_cast<GLuint>(binding) == names[2],
         "sum distinct driver level bytes and preserve the previous texture binding");
  Expect(npot.size() == 3 && npot[0].logicalBytes == 60 && npot[1].width == 1 &&
             npot[1].height == 2 && npot[1].logicalBytes == 8 && npot[2].logicalBytes == 4 &&
             npot[2].format == GL_SRGB8_ALPHA8 &&
             sparse.size() == 2 && sparse[0].level == 0 && sparse[1].level == 3 &&
             sparse[1].logicalBytes == 4 && blocks.size() == 1 && blocks[0].compressed &&
             blocks[0].logicalBytes == compressed.size() && glGetError() == GL_NO_ERROR,
         "read real NPOT mip dimensions, a stored level outside the sampler range and compressed bytes");
  glDeleteTextures(static_cast<GLsizei>(names.size()), names.data());
  const auto retired = census.Read();
  Expect(retired.namesWithoutObject == 3 && retired.images.empty() && !retired.logicalBytes,
         "allocated mip observations do not keep retired textures alive or recreate them");
  const nlohmann::json report{{"schema", "asset-mip-lifecycle.v1"}, {"status", "PASS"},
      {"resident", DescribeRenderImages(resident)}, {"retired", DescribeRenderImages(retired)}};
  std::ofstream out(path);
  out << report.dump(2) << '\n';
  Expect(static_cast<bool>(out), "write the allocated mip lifecycle result");
}
} // namespace

int main(int argc, char **argv)
{
  GlesContext = argc == 2 && std::string(argv[1]) == "--gles";
  if (!glfwInit())
    return 77;
  glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
  glfwWindowHint(GLFW_CLIENT_API,
                 GlesContext ? GLFW_OPENGL_ES_API : GLFW_OPENGL_API);
  glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
  glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, GlesContext ? 0 : 3);
  glfwWindowHint(GLFW_OPENGL_PROFILE, GlesContext ? GLFW_OPENGL_ANY_PROFILE
                                                  : GLFW_OPENGL_CORE_PROFILE);
  auto *window =
      glfwCreateWindow(32, 32, "Section light atlas test", nullptr, nullptr);
  if (!window)
  {
    glfwTerminate();
    return 77;
  }
  glfwMakeContextCurrent(window);
  glewExperimental = GL_TRUE;
  if (glewInit() != GLEW_OK)
  {
    glfwDestroyWindow(window);
    glfwTerminate();
    return 77;
  }
  while (glGetError() != GL_NO_ERROR)
  {
  }
  std::cout << "GPU: " << glGetString(GL_RENDERER)
            << " GL: " << glGetString(GL_VERSION) << '\n';
  int exit_code = 0;
  try
  {
    if (argc == 3 && std::string(argv[1]) == "--render-image-storage")
      RunImageStorage(argv[2]);
    else if (argc == 3 && std::string(argv[1]) == "--asset-mip-storage")
      RunAssetMipStorage(argv[2]);
    else
    {
      Run();
      RunBindings();
      RunOrderedBindings();
    }
  }
  catch (const std::exception &error)
  {
    std::cerr << "section_light_atlas_driver_test: " << error.what() << '\n';
    exit_code = 1;
  }
  glfwDestroyWindow(window);
  glfwTerminate();
  if (!exit_code)
    std::cout << "section_light_atlas_driver_test: PASS (8000 cells per page; "
                 "storage/sampler/lifetime only)\n";
  return exit_code;
}
