#include "World/Lighting/GpuLightTransport.h"
#include "Render/Gl/ComputeBufferBindings.h"
#include "Render/GlIncludes.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <limits>

namespace cutum
{
namespace { std::atomic<uint64_t> DispatchCount{0}; }
uint64_t GpuLightTransportDispatchCount()
{ return DispatchCount.load(std::memory_order_relaxed); }
bool TryGpuTransportLight(const LightTransportInput &input,
                           std::vector<uint8_t> &output,
                           GpuLightTransportWork &work, std::string &reason)
{
  work = {};
  reason.clear();
  const uint64_t count = uint64_t(input.width) * input.height;
  if (!input.width || !input.height || !input.depth || count > (1u << 20) ||
      count * input.depth > (1u << 20) ||
      input.seeds.size() != count * input.depth ||
      input.transmission.size() != input.seeds.size())
  {
    reason = "invalid_or_over_budget_domain";
    return false;
  }
  for (const auto material : input.transmission)
    if (material > 2) { reason = "invalid_transmission"; return false; }
#if defined(__ANDROID__) || defined(CUBATARIUM_GLES)
  reason = "desktop_compute_unavailable";
  return false;
#else
  if (!glGetString(GL_VERSION) ||
      (!GLEW_VERSION_4_3 && !(GLEW_ARB_compute_shader &&
          GLEW_ARB_shader_storage_buffer_object && GLEW_ARB_shading_language_420pack)) ||
      !glDispatchCompute)
  {
    reason = "no_current_compute_context";
    return false;
  }
  const auto cells = static_cast<uint32_t>(input.seeds.size());
  const GLsizeiptr bytes = GLsizeiptr(cells) * sizeof(uint32_t);
  GLint64 max_block = 0;
  glGetInteger64v(GL_MAX_SHADER_STORAGE_BLOCK_SIZE, &max_block);
  if (bytes > max_block) { reason = "ssbo_capacity"; return false; }
  const ComputeBufferBindings<4> restore;
  struct Resources
  {
    std::array<GLuint, 4> buffers{};
    GLuint program{0}, shader{0};
    GLsync fence{nullptr};
    ~Resources()
    {
      if (fence) glDeleteSync(fence);
      glDeleteBuffers(4, buffers.data());
      if (program) glDeleteProgram(program);
      if (shader) glDeleteShader(shader);
    }
  } resources;
  constexpr const char *source = R"(#version 430 core
layout(local_size_x=128) in;
layout(std430,binding=0) readonly buffer Seed { uint seeds[]; };
layout(std430,binding=1) readonly buffer Material { uint material[]; };
layout(std430,binding=2) readonly buffer Previous { uint previous[]; };
layout(std430,binding=3) writeonly buffer Next { uint next_light[]; };
uniform uvec3 shape;
void gather(uint i, inout uvec2 brightest) {
 uint v=previous[i];
 brightest=max(brightest,uvec2(v&15u,v>>4u));
}
void main() {
 uint i=gl_GlobalInvocationID.x;
 uint plane=shape.x*shape.y;
 if(i>=plane*shape.z) return;
 uint seed=seeds[i], cost=material[i];
 if(cost==0u || seed==255u) {
  next_light[i]=seed;
  return;
 }
 // All incoming edges to this cell have the same attenuation.
 // Take the maximum per channel before subtracting the cost.
 uint x=i%shape.x, y=(i/shape.x)%shape.y;
 uvec2 brightest=uvec2(0u);
 if(x>0u) gather(i-1u,brightest);
 if(x+1u<shape.x) gather(i+1u,brightest);
 if(y>0u) gather(i-shape.x,brightest);
 if(y+1u<shape.y) gather(i+shape.x,brightest);
 if(i>=plane) gather(i-plane,brightest);
 if(i+plane<plane*shape.z) gather(i+plane,brightest);
 uint sky=max(seed&15u,brightest.x-min(cost,brightest.x));
 uint block=max(seed>>4u,brightest.y-min(1u,brightest.y));
 next_light[i]=sky|(block<<4u);
}
)";
  resources.shader = glCreateShader(GL_COMPUTE_SHADER);
  if (!resources.shader) { reason = "compute_shader_create"; return false; }
  std::string extension_source;
  const char *shader_source = source;
  if (!GLEW_VERSION_4_3)
  {
    extension_source = "#version 330 core\n"
        "#extension GL_ARB_compute_shader : require\n"
        "#extension GL_ARB_shader_storage_buffer_object : require\n"
        "#extension GL_ARB_shading_language_420pack : require\n";
    extension_source += std::string(source).substr(std::string(source).find('\n') + 1);
    shader_source = extension_source.c_str();
  }
  glShaderSource(resources.shader, 1, &shader_source, nullptr);
  glCompileShader(resources.shader);
  GLint ok = 0;
  glGetShaderiv(resources.shader, GL_COMPILE_STATUS, &ok);
  if (!ok)
  {
    char log[2048]{}; glGetShaderInfoLog(resources.shader, sizeof(log), nullptr, log);
    reason = std::string("compute_compile: ") + log; return false;
  }
  resources.program = glCreateProgram();
  if (!resources.program) { reason = "compute_program_create"; return false; }
  glAttachShader(resources.program, resources.shader);
  glLinkProgram(resources.program);
  glGetProgramiv(resources.program, GL_LINK_STATUS, &ok);
  if (!ok) { reason = "compute_link"; return false; }
  glGenBuffers(4, resources.buffers.data());
  if (std::any_of(resources.buffers.begin(), resources.buffers.end(), [](GLuint name) { return name == 0; }))
  { reason = "compute_buffer_create"; return false; }
  {
    // Pass zero reads immutable seeds directly. Each ping-pong destination
    // is fully overwritten before its first read.
    std::vector<uint32_t> staging(input.seeds.begin(), input.seeds.end());
    for (GLuint i : {0u, 1u, 2u, 3u})
    {
      if (i == 1)
        std::copy(input.transmission.begin(), input.transmission.end(), staging.begin());
      glBindBuffer(GL_SHADER_STORAGE_BUFFER, resources.buffers[i]);
      glBufferData(GL_SHADER_STORAGE_BUFFER, bytes, i < 2 ? staging.data() : nullptr, GL_STREAM_DRAW);
      if (glGetError() != GL_NO_ERROR) { reason = "compute_buffer_upload"; return false; }
    }
  }
  glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, resources.buffers[0]);
  glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 1, resources.buffers[1]);
  glUseProgram(resources.program);
  glUniform3ui(glGetUniformLocation(resources.program, "shape"), input.width, input.height, input.depth);
  if (glGetError() != GL_NO_ERROR) { reason = "compute_bindings"; return false; }
  work.scratch_bytes = uint64_t(bytes) * 4;
  // Max light 15, each edge costs >=1: 14 hops suffice; pass 15 settles all
  // positive paths and starts from immutable seeds on every new calculation.
  for (unsigned pass = 0; pass < 15; ++pass)
  {
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 2, resources.buffers[pass == 0 ? 0 : 2 + (pass & 1)]);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 3, resources.buffers[3 - (pass & 1)]);
    glDispatchCompute((cells + 127) / 128, 1, 1);
    DispatchCount.fetch_add(1, std::memory_order_relaxed);
    ++work.dispatches;
    glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT | GL_BUFFER_UPDATE_BARRIER_BIT);
  }
  resources.fence = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
  if (!resources.fence) { reason = "compute_fence"; return false; }
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
  for (;;)
  {
    const auto wait = glClientWaitSync(resources.fence, GL_SYNC_FLUSH_COMMANDS_BIT, 10000000);
    if (wait == GL_ALREADY_SIGNALED || wait == GL_CONDITION_SATISFIED) break;
    if (wait == GL_WAIT_FAILED || std::chrono::steady_clock::now() >= deadline)
    { reason = "compute_wait_failed_or_timeout"; return false; }
  }
  std::vector<uint32_t> readback(cells);
  glBindBuffer(GL_SHADER_STORAGE_BUFFER, resources.buffers[3]);
  glGetBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, bytes, readback.data());
  ++work.readbacks;
  if (glGetError() != GL_NO_ERROR) { reason = "compute_gl_error"; return false; }
  std::vector<uint8_t> completed; completed.reserve(cells);
  for (const auto packed : readback)
  {
    if (packed > 255) { reason = "compute_invalid_packed_light"; return false; }
    completed.push_back(static_cast<uint8_t>(packed));
  }
  output.swap(completed);
  return true;
#endif
}
}
