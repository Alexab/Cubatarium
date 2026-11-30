#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>

namespace cutum::modern_pending_source_gate
{
using Vec3 = std::array<double, 3>;
using Mat4 = std::array<double, 16>;

/// R2 source selection only. No program, GPU bytes, observed matrices, light
/// sample, model owner, provider, image/depth payload or world can enter this POD.
struct Input
{
  Vec3 BodyPosition{}, BodyVelocity{}, PhysicalSize{.24, .10, .16};
  double Age{}, GroundScale{1};
  bool OnSupport{true}, Flying{}, Carried{};
  Vec3 CameraPosition{}, CameraFront{}, WorldUp{0, 1, 0};
  double FovDegrees{90}, NearPlane{.1}, FarPlane{512}, AspectRatio{1280. / 720};
  std::array<int, 4> Viewport{0, 0, 1280, 720};
  double DayFactor{}, MoonFactor{}, SkyAttenuation{}, Precipitation{}, MinAmbient{};
};

struct Candidate
{
  std::array<int, 2> Pixel{};
  unsigned Primitive{}, Triangle{};
  double Depth{}, Near{}, Far{}, DepthArithmeticBudget{}, FloorNear{}, FloorFar{};
};

enum class Refusal { None, NonFinite, SourceProfile, CameraBasis, Clipping };
struct Result
{
  bool ValidInputs{}, EligibleGeometry{}, RawColorDomainSupported{};
  size_t PotentialItemPixels{}, UniqueInteriorDepth{}, FloorSeparated{};
  std::optional<Candidate> FirstGeometryCandidate;
  Refusal Reason{Refusal::None};
};

inline constexpr char SourceModelSha256[] = "0a881185ee4ddaf2122f9d4cabb7187e04c9befe91b6cfd44b0e559fd7a26039";
inline constexpr char SourceBinSha256[] = "04bc70eedfc1e026ec716b5e7e82e2afcb3abee0254d3c9ed1c36f0a351afea8";
inline constexpr char SourceTextureSha256[] = "cd36d86be14b61d3f02ad52a617557cf4950b27131d1645c74abe3bc6ae6d7f4";
inline constexpr double Guard = .125, UnitRoundoff = 0x1p-24;
inline constexpr double DotGamma = 7 * UnitRoundoff / (1 - 7 * UnitRoundoff);
inline constexpr double DepthStoreError = 1. / (16777216 - 1) + UnitRoundoff;
inline constexpr double BoundVertexDepthError = 4 * UnitRoundoff;

namespace detail
{
// Exact decoded binary32 POSITION and rebased triangle indices from the
// pinned authored model.bin; no runtime model or observed MVP supplies data.
inline constexpr Vec3 SourceCenter{0.0, 0.019877550378441813, 0.0};
inline constexpr std::array<Vec3, 120> SourcePositions{{
  {-0.005387755110859871, 0.023265305906534195, 0.009306122548878193},
  {-0.016163265332579613, 0.023265305906534195, 0.027969853952527046},
  {-0.03771428391337395, 0.023265305906534195, 0.027969853952527046},
  {-0.04848979413509369, 0.023265305906534195, 0.009306122548878193},
  {-0.03771428391337395, 0.023265305906534195, -0.00935760885477066},
  {-0.016163265332579613, 0.023265305906534195, -0.00935760885477066},
  {-0.017142856493592262, 0.02816326543688774, -0.007660905830562115},
  {-0.0367346927523613, 0.02816326543688774, -0.007660905830562115},
  {-0.04653061181306839, 0.02816326543688774, 0.009306122548878193},
  {-0.0367346927523613, 0.02816326543688774, 0.026273149996995926},
  {-0.017142856493592262, 0.02816326543688774, 0.026273149996995926},
  {-0.007346938829869032, 0.02816326543688774, 0.009306122548878193},
  {-0.005387755110859871, 0.023265305906534195, 0.009306122548878193},
  {-0.007346938829869032, 0.02816326543688774, 0.009306122548878193},
  {-0.017142856493592262, 0.02816326543688774, 0.026273149996995926},
  {-0.016163265332579613, 0.023265305906534195, 0.027969853952527046},
  {-0.016163265332579613, 0.023265305906534195, 0.027969853952527046},
  {-0.017142856493592262, 0.02816326543688774, 0.026273149996995926},
  {-0.0367346927523613, 0.02816326543688774, 0.026273149996995926},
  {-0.03771428391337395, 0.023265305906534195, 0.027969853952527046},
  {-0.03771428391337395, 0.023265305906534195, 0.027969853952527046},
  {-0.0367346927523613, 0.02816326543688774, 0.026273149996995926},
  {-0.04653061181306839, 0.02816326543688774, 0.009306122548878193},
  {-0.04848979413509369, 0.023265305906534195, 0.009306122548878193},
  {-0.04848979413509369, 0.023265305906534195, 0.009306122548878193},
  {-0.04653061181306839, 0.02816326543688774, 0.009306122548878193},
  {-0.0367346927523613, 0.02816326543688774, -0.007660905830562115},
  {-0.03771428391337395, 0.023265305906534195, -0.00935760885477066},
  {-0.03771428391337395, 0.023265305906534195, -0.00935760885477066},
  {-0.0367346927523613, 0.02816326543688774, -0.007660905830562115},
  {-0.017142856493592262, 0.02816326543688774, -0.007660905830562115},
  {-0.016163265332579613, 0.023265305906534195, -0.00935760885477066},
  {-0.016163265332579613, 0.023265305906534195, -0.00935760885477066},
  {-0.017142856493592262, 0.02816326543688774, -0.007660905830562115},
  {-0.007346938829869032, 0.02816326543688774, 0.009306122548878193},
  {-0.005387755110859871, 0.023265305906534195, 0.009306122548878193},
  {-0.019017966464161873, 0.022285714745521545, -0.054042600095272064},
  {0.06276725232601166, 0.022285714745521545, -0.015905529260635376},
  {0.06404569745063782, 0.023696325719356537, -0.015309378504753113},
  {0.06404569745063782, 0.02871183678507805, -0.015309378504753113},
  {0.06276725232601166, 0.03012244962155819, -0.015905529260635376},
  {-0.019017966464161873, 0.03012244962155819, -0.054042600095272064},
  {-0.02029641531407833, 0.02871183678507805, -0.05463875085115433},
  {-0.02029641531407833, 0.023696325719356537, -0.05463875085115433},
  {-0.01408651378005743, 0.023696325719356537, -0.06795592606067657},
  {-0.01408651378005743, 0.02871183678507805, -0.06795592606067657},
  {-0.012808064930140972, 0.03012244962155819, -0.06735977530479431},
  {0.06897714734077454, 0.03012244962155819, -0.029222704470157623},
  {0.07025559991598129, 0.02871183678507805, -0.02862655371427536},
  {0.07025559991598129, 0.023696325719356537, -0.02862655371427536},
  {0.06897714734077454, 0.022285714745521545, -0.029222704470157623},
  {-0.012808064930140972, 0.022285714745521545, -0.06735977530479431},
  {-0.012808064930140972, 0.022285714745521545, -0.06735977530479431},
  {0.06897714734077454, 0.022285714745521545, -0.029222704470157623},
  {0.06276725232601166, 0.022285714745521545, -0.015905529260635376},
  {-0.019017966464161873, 0.022285714745521545, -0.054042600095272064},
  {0.06897714734077454, 0.022285714745521545, -0.029222704470157623},
  {0.07025559991598129, 0.023696325719356537, -0.02862655371427536},
  {0.06404569745063782, 0.023696325719356537, -0.015309378504753113},
  {0.06276725232601166, 0.022285714745521545, -0.015905529260635376},
  {0.07025559991598129, 0.023696325719356537, -0.02862655371427536},
  {0.07025559991598129, 0.02871183678507805, -0.02862655371427536},
  {0.06404569745063782, 0.02871183678507805, -0.015309378504753113},
  {0.06404569745063782, 0.023696325719356537, -0.015309378504753113},
  {0.07025559991598129, 0.02871183678507805, -0.02862655371427536},
  {0.06897714734077454, 0.03012244962155819, -0.029222704470157623},
  {0.06276725232601166, 0.03012244962155819, -0.015905529260635376},
  {0.06404569745063782, 0.02871183678507805, -0.015309378504753113},
  {0.06897714734077454, 0.03012244962155819, -0.029222704470157623},
  {-0.012808064930140972, 0.03012244962155819, -0.06735977530479431},
  {-0.019017966464161873, 0.03012244962155819, -0.054042600095272064},
  {0.06276725232601166, 0.03012244962155819, -0.015905529260635376},
  {-0.012808064930140972, 0.03012244962155819, -0.06735977530479431},
  {-0.01408651378005743, 0.02871183678507805, -0.06795592606067657},
  {-0.02029641531407833, 0.02871183678507805, -0.05463875085115433},
  {-0.019017966464161873, 0.03012244962155819, -0.054042600095272064},
  {-0.01408651378005743, 0.02871183678507805, -0.06795592606067657},
  {-0.01408651378005743, 0.023696325719356537, -0.06795592606067657},
  {-0.02029641531407833, 0.023696325719356537, -0.05463875085115433},
  {-0.02029641531407833, 0.02871183678507805, -0.05463875085115433},
  {-0.01408651378005743, 0.023696325719356537, -0.06795592606067657},
  {-0.012808064930140972, 0.022285714745521545, -0.06735977530479431},
  {-0.019017966464161873, 0.022285714745521545, -0.054042600095272064},
  {-0.02029641531407833, 0.023696325719356537, -0.05463875085115433},
  {-0.11999999731779099, -0.03012244962155819, -0.026938775554299355},
  {-0.07102040946483612, -0.03012244962155819, -0.07591836899518967},
  {0.06122449040412903, -0.03012244962155819, -0.06612244993448257},
  {0.11999999731779099, -0.03012244962155819, 0.01224489789456129},
  {0.04653061181306839, -0.03012244962155819, 0.07591836899518967},
  {-0.08571428805589676, -0.03012244962155819, 0.06122449040412903},
  {-0.08571428805589676, 0.02375510148704052, 0.06122449040412903},
  {0.04653061181306839, 0.02375510148704052, 0.07591836899518967},
  {0.11999999731779099, 0.02375510148704052, 0.01224489789456129},
  {0.06122449040412903, 0.02375510148704052, -0.06612244993448257},
  {-0.07102040946483612, 0.02375510148704052, -0.07591836899518967},
  {-0.11999999731779099, 0.02375510148704052, -0.026938775554299355},
  {-0.11999999731779099, 0.02375510148704052, -0.026938775554299355},
  {-0.07102040946483612, 0.02375510148704052, -0.07591836899518967},
  {-0.07102040946483612, -0.03012244962155819, -0.07591836899518967},
  {-0.11999999731779099, -0.03012244962155819, -0.026938775554299355},
  {-0.07102040946483612, 0.02375510148704052, -0.07591836899518967},
  {0.06122449040412903, 0.02375510148704052, -0.06612244993448257},
  {0.06122449040412903, -0.03012244962155819, -0.06612244993448257},
  {-0.07102040946483612, -0.03012244962155819, -0.07591836899518967},
  {0.06122449040412903, 0.02375510148704052, -0.06612244993448257},
  {0.11999999731779099, 0.02375510148704052, 0.01224489789456129},
  {0.11999999731779099, -0.03012244962155819, 0.01224489789456129},
  {0.06122449040412903, -0.03012244962155819, -0.06612244993448257},
  {0.11999999731779099, 0.02375510148704052, 0.01224489789456129},
  {0.04653061181306839, 0.02375510148704052, 0.07591836899518967},
  {0.04653061181306839, -0.03012244962155819, 0.07591836899518967},
  {0.11999999731779099, -0.03012244962155819, 0.01224489789456129},
  {0.04653061181306839, 0.02375510148704052, 0.07591836899518967},
  {-0.08571428805589676, 0.02375510148704052, 0.06122449040412903},
  {-0.08571428805589676, -0.03012244962155819, 0.06122449040412903},
  {0.04653061181306839, -0.03012244962155819, 0.07591836899518967},
  {-0.08571428805589676, 0.02375510148704052, 0.06122449040412903},
  {-0.11999999731779099, 0.02375510148704052, -0.026938775554299355},
  {-0.11999999731779099, -0.03012244962155819, -0.026938775554299355},
  {-0.08571428805589676, -0.03012244962155819, 0.06122449040412903},
}};
inline constexpr std::array<unsigned, 204> SourceIndices{{
  0, 1, 2, 0, 2, 3, 0, 3, 4, 0, 4, 5,
  6, 7, 8, 6, 8, 9, 6, 9, 10, 6, 10, 11,
  12, 13, 14, 12, 14, 15, 16, 17, 18, 16, 18, 19,
  20, 21, 22, 20, 22, 23, 24, 25, 26, 24, 26, 27,
  28, 29, 30, 28, 30, 31, 32, 33, 34, 32, 34, 35,
  36, 37, 38, 36, 38, 39, 36, 39, 40, 36, 40, 41,
  36, 41, 42, 36, 42, 43, 44, 45, 46, 44, 46, 47,
  44, 47, 48, 44, 48, 49, 44, 49, 50, 44, 50, 51,
  52, 53, 54, 52, 54, 55, 56, 57, 58, 56, 58, 59,
  60, 61, 62, 60, 62, 63, 64, 65, 66, 64, 66, 67,
  68, 69, 70, 68, 70, 71, 72, 73, 74, 72, 74, 75,
  76, 77, 78, 76, 78, 79, 80, 81, 82, 80, 82, 83,
  84, 85, 86, 84, 86, 87, 84, 87, 88, 84, 88, 89,
  90, 91, 92, 90, 92, 93, 90, 93, 94, 90, 94, 95,
  96, 97, 98, 96, 98, 99, 100, 101, 102, 100, 102, 103,
  104, 105, 106, 104, 106, 107, 108, 109, 110, 108, 110, 111,
  112, 113, 114, 112, 114, 115, 116, 117, 118, 116, 118, 119,
}};

inline double F32(double value) noexcept
{
  // Preserve the named binary32 stores and avoid contraction of intermediate
  // products used by the ordinary camera/model input reconstruction.
  volatile float rounded = static_cast<float>(value);
  return rounded;
}
inline bool Finite(const Vec3 &value) noexcept
{
  return std::all_of(value.begin(), value.end(), [](double x) { return std::isfinite(x); });
}
inline double Dot(const Vec3 &a, const Vec3 &b) noexcept
{ return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
inline double DotF32(const Vec3 &a, const Vec3 &b) noexcept
{ return F32(F32(F32(a[0] * b[0]) + F32(a[1] * b[1])) + F32(a[2] * b[2])); }
inline Vec3 CrossF32(const Vec3 &a, const Vec3 &b) noexcept
{
  return {F32(F32(a[1] * b[2]) - F32(a[2] * b[1])),
          F32(F32(a[2] * b[0]) - F32(a[0] * b[2])),
          F32(F32(a[0] * b[1]) - F32(a[1] * b[0]))};
}
inline bool UnitF32(const Vec3 &value, Vec3 &out, bool divide) noexcept
{
  const double length = F32(std::sqrt(DotF32(value, value)));
  if (!std::isfinite(length) || length <= 1e-6) return false;
  const double inverse = F32(1 / length);
  for (size_t i = 0; i < 3; ++i)
    out[i] = divide ? F32(value[i] / length) : F32(value[i] * inverse);
  return Finite(out);
}
inline bool Camera(const Input &in, Mat4 &view, Mat4 &projection) noexcept
{
  Vec3 right{}, cameraUp{}, forward{}, side{}, target{}, delta{};
  if (!UnitF32({-in.CameraFront[2], 0., in.CameraFront[0]}, right, true) ||
      !UnitF32(CrossF32(right, in.CameraFront), cameraUp, true)) return false;
  for (size_t i = 0; i < 3; ++i)
  {
    target[i] = F32(in.CameraPosition[i] + in.CameraFront[i]);
    delta[i] = F32(target[i] - in.CameraPosition[i]);
  }
  if (!UnitF32(delta, forward, false) || !UnitF32(CrossF32(forward, cameraUp), side, false))
    return false;
  const auto up = CrossF32(side, forward);
  for (size_t axis = 0; axis < 3; ++axis)
  {
    view[4 * axis] = side[axis]; view[4 * axis + 1] = up[axis];
    view[4 * axis + 2] = -forward[axis]; view[4 * axis + 3] = 0;
  }
  view[12] = -DotF32(side, in.CameraPosition);
  view[13] = -DotF32(up, in.CameraPosition);
  view[14] = DotF32(forward, in.CameraPosition); view[15] = 1;
  constexpr double pi = 3.141592653589793238462643383279502884;
  const double f = 1 / std::tan(in.FovDegrees * (pi / 180) / 2);
  projection = {f * 720 / 1280, 0, 0, 0, 0, f, 0, 0,
                0, 0, (in.FarPlane + in.NearPlane) / (in.NearPlane - in.FarPlane), -1,
                0, 0, 2 * in.NearPlane * in.FarPlane / (in.NearPlane - in.FarPlane), 0};
  return true;
}
inline Mat4 Multiply(const Mat4 &a, const Mat4 &b) noexcept
{
  Mat4 out{};
  for (size_t col = 0; col < 4; ++col)
    for (size_t row = 0; row < 4; ++row)
      for (size_t k = 0; k < 4; ++k) out[4 * col + row] += a[4 * k + row] * b[4 * col + k];
  return out;
}
inline std::array<double, 4> Transform(const Mat4 &matrix, Vec3 position) noexcept
{
  std::array<double, 4> out{};
  for (size_t row = 0; row < 4; ++row)
  {
    for (size_t k = 0; k < 3; ++k) out[row] += matrix[4 * k + row] * position[k];
    out[row] += matrix[12 + row];
  }
  return out;
}
inline Mat4 Model(const Input &in) noexcept
{
  const double angle = F32(F32(in.Age) * F32(.4));
  const double c = F32(std::cos(angle)), s = F32(std::sin(angle));
  const Mat4 spin{c, 0, -s, 0, 0, 1, 0, 0, s, 0, c, 0, 0, 0, 0, 1};
  const Mat4 translate{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0,
                       in.BodyPosition[0], in.BodyPosition[1], in.BodyPosition[2], 1};
  const Mat4 center{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0,
                    -F32(SourceCenter[0]), -F32(SourceCenter[1]), -F32(SourceCenter[2]), 1};
  auto result = Multiply(Multiply(translate, spin), center);
  for (auto &value : result) value = F32(value);
  return result;
}
struct ScreenVertex
{ double X{}, Y{}, Depth{}, Error{}; };
struct Triangle
{
  std::array<ScreenVertex, 3> V;
  int MinX{}, MaxX{}, MinY{}, MaxY{};
  unsigned Primitive{}, Index{};
};
struct Fragment
{ size_t TriangleIndex{}; double Depth{}, Near{}, Far{}; bool Interior{}; };
inline std::optional<Vec3> Weights(const Triangle &triangle, double x, double y) noexcept
{
  const auto &a = triangle.V[0], &b = triangle.V[1], &c = triangle.V[2];
  const double denominator = (b.Y - c.Y) * (a.X - c.X) + (c.X - b.X) * (a.Y - c.Y);
  if (std::abs(denominator) < 1e-10) return std::nullopt;
  const double u = ((b.Y - c.Y) * (x - c.X) + (c.X - b.X) * (y - c.Y)) / denominator;
  const double v = ((c.Y - a.Y) * (x - c.X) + (a.X - c.X) * (y - c.Y)) / denominator;
  return Vec3{u, v, 1 - u - v};
}
inline double Depth(const Triangle &triangle, const Vec3 &weights) noexcept
{ return triangle.V[0].Depth * weights[0] + triangle.V[1].Depth * weights[1] + triangle.V[2].Depth * weights[2]; }
inline bool FragmentAt(const Triangle &triangle, int x, int y, Fragment &out) noexcept
{
  if (x < triangle.MinX || x >= triangle.MaxX || y < triangle.MinY || y >= triangle.MaxY)
    return false;
  const auto center = Weights(triangle, x + .5, y + .5);
  if (!center) return false;
  std::array<Vec3, 4> corners{};
  size_t n = 0;
  for (double dx : {-Guard, Guard})
    for (double dy : {-Guard, Guard}) corners[n++] = *Weights(triangle, x + .5 + dx, y + .5 + dy);
  for (size_t i = 0; i < 3; ++i)
    if (std::all_of(corners.begin(), corners.end(), [i](const Vec3 &w) { return w[i] < 0; }))
      return false;
  out.Depth = Depth(triangle, *center);
  out.Near = std::numeric_limits<double>::infinity(); out.Far = -out.Near; out.Interior = true;
  for (const auto &w : corners)
  {
    const double z = Depth(triangle, w);
    out.Near = std::min(out.Near, z); out.Far = std::max(out.Far, z);
    out.Interior &= std::all_of(w.begin(), w.end(), [](double a) { return a > 0; });
  }
  return true;
}
inline bool Floor(int x, int y, const Input &in, const Mat4 &view, const Mat4 &projection,
                  double &lowerDepth, double &upperDepth) noexcept
{
  lowerDepth = std::numeric_limits<double>::infinity(); upperDepth = -lowerDepth;
  for (double dx : {-Guard, Guard})
    for (double dy : {-Guard, Guard})
    {
      const double nx = 2 * (x + .5 + dx) / 1280 - 1;
      const double ny = 2 * (y + .5 + dy) / 720 - 1;
      const double rayY = -view[6] + view[4] * nx / projection[0] + view[5] * ny / projection[5];
      const double distance = (-60.5 - in.CameraPosition[1]) / rayY;
      if (!(distance > 0) || !std::isfinite(distance)) return false;
      const double z = .5 * (1 - projection[10] + projection[14] / distance);
      lowerDepth = std::min(lowerDepth, z); upperDepth = std::max(upperDepth, z);
    }
  return true;
}
inline int Lower(double value, int maximum) noexcept
{ return value <= 0 ? 0 : value >= maximum ? maximum : int(std::floor(value)); }
inline int Upper(double value, int maximum) noexcept
{ return value <= 0 ? 0 : value >= maximum ? maximum : int(std::ceil(value)); }
} // namespace detail

/// Pure geometry/floor half of the frozen Python selector. A separate pinned
/// authored-UV/mip/color proof and raw profile guard are still required to turn
/// this selection into full source eligibility. The optional first geometric
/// pixel is diagnostic; offline selection retains its original RGB-width rule.
inline Result EvaluateGeometry(const Input &in) noexcept
{
  static_assert(sizeof(float) == 4 && std::numeric_limits<float>::is_iec559);
  using namespace detail;
  Result result;
  result.RawColorDomainSupported = std::isfinite(in.DayFactor) && std::isfinite(in.MoonFactor) &&
      std::isfinite(in.SkyAttenuation) && std::isfinite(in.Precipitation) &&
      std::isfinite(in.MinAmbient) && in.MinAmbient >= 0;
  if (!Finite(in.BodyPosition) || !Finite(in.BodyVelocity) || !Finite(in.PhysicalSize) ||
      !Finite(in.CameraPosition) || !Finite(in.CameraFront) || !Finite(in.WorldUp) ||
      !std::isfinite(in.Age) || !std::isfinite(in.GroundScale) || !std::isfinite(in.FovDegrees) ||
      !std::isfinite(in.NearPlane) || !std::isfinite(in.FarPlane) || !std::isfinite(in.AspectRatio))
  { result.Reason = Refusal::NonFinite; return result; }
  constexpr Vec3 body{-326, -60.439999999254944, 51}, size{.24, .10, .16}, up{0, 1, 0};
  const auto matches = [](const Vec3 &a, const Vec3 &b, double error) {
    for (size_t i = 0; i < 3; ++i) if (std::abs(a[i] - b[i]) > error) return false;
    return true;
  };
  if (!matches(in.BodyPosition, body, 16 * UnitRoundoff * 64) || !matches(in.PhysicalSize, size, UnitRoundoff) ||
      !matches(in.WorldUp, up, UnitRoundoff) || !in.OnSupport || in.Flying || in.Carried ||
      in.GroundScale != 1 || in.Age < 0 || in.Viewport != std::array<int, 4>{0, 0, 1280, 720} ||
      std::abs(in.FovDegrees - 90) > 2 * UnitRoundoff || std::abs(in.NearPlane - .1) > 2 * UnitRoundoff ||
      std::abs(in.FarPlane - 512) > 2 * UnitRoundoff || std::abs(in.AspectRatio - 1280. / 720) > 2 * UnitRoundoff)
  { result.Reason = Refusal::SourceProfile; return result; }
  if (std::abs(Dot(in.CameraFront, in.CameraFront) - 1) >= 16 * UnitRoundoff || in.CameraFront[1] >= 0)
  { result.Reason = Refusal::CameraBasis; return result; }
  Mat4 view{}, projection{};
  if (!Camera(in, view, projection)) { result.Reason = Refusal::CameraBasis; return result; }
  const auto model = Model(in);
  const auto mvp = Multiply(Multiply(projection, view), model);
  std::array<ScreenVertex, 120> vertices{};
  for (size_t i = 0; i < SourcePositions.size(); ++i)
  {
    const auto p = Transform(mvp, SourcePositions[i]);
    double ez = 0, ew = 0;
    for (size_t k = 0; k < 4; ++k)
    {
      const double value = k == 3 ? 1 : SourcePositions[i][k];
      ez += std::abs(mvp[4 * k + 2] * value); ew += std::abs(mvp[4 * k + 3] * value);
    }
    ez *= DotGamma; ew *= DotGamma;
    const double z = p[2], w = p[3];
    if (!(w > 0 && -w < z && z < w && w > ew && z > ez) ||
        !std::all_of(p.begin(), p.end(), [](double value) { return std::isfinite(value); }))
    { result.Reason = Refusal::Clipping; return result; }
    const double error = .5 * std::max(z / w - (z - ez) / (w + ew), (z + ez) / (w - ew) - z / w);
    vertices[i] = {.5 * (1 + p[0] / w) * 1280, .5 * (1 + p[1] / w) * 720,
                   .5 * (1 + z / w), error + BoundVertexDepthError + DepthStoreError};
  }
  std::array<Triangle, 68> triangles{};
  int minX = 1280, maxX = 0, minY = 720, maxY = 0;
  for (size_t i = 0; i < triangles.size(); ++i)
  {
    auto &triangle = triangles[i];
    for (size_t j = 0; j < 3; ++j) triangle.V[j] = vertices[SourceIndices[3 * i + j]];
    triangle.Primitive = i < 20 ? 0 : i < 48 ? 1 : 2;
    triangle.Index = unsigned(i - (i < 20 ? 0 : i < 48 ? 20 : 48));
    const auto &a = triangle.V[0], &b = triangle.V[1], &c = triangle.V[2];
    triangle.MinX = Lower(std::min({a.X, b.X, c.X}), 1280);
    triangle.MaxX = Upper(std::max({a.X, b.X, c.X}), 1280);
    triangle.MinY = Lower(std::min({a.Y, b.Y, c.Y}), 720);
    triangle.MaxY = Upper(std::max({a.Y, b.Y, c.Y}), 720);
    minX = std::min(minX, triangle.MinX); maxX = std::max(maxX, triangle.MaxX);
    minY = std::min(minY, triangle.MinY); maxY = std::max(maxY, triangle.MaxY);
  }
  result.ValidInputs = true;
  // Python sorts the (x,y) keys. Keep that ordering for the diagnostic first
  // geometric point, without claiming it is the offline material winner.
  for (int x = minX; x < maxX; ++x)
    for (int y = minY; y < maxY; ++y)
    {
      std::array<Fragment, 68> stack{};
      size_t count = 0, nearest = 0;
      for (size_t i = 0; i < triangles.size(); ++i)
      {
        Fragment f; f.TriangleIndex = i;
        if (!FragmentAt(triangles[i], x, y, f)) continue;
        stack[count] = f;
        if (count == 0 || f.Depth < stack[nearest].Depth) nearest = count;
        ++count;
      }
      if (!count) continue;
      ++result.PotentialItemPixels;
      const auto &front = stack[nearest];
      if (!front.Interior) continue;
      bool separated = true;
      for (size_t i = 0; i < count; ++i)
        if (i != nearest && front.Far >= stack[i].Near) { separated = false; break; }
      if (!separated) continue;
      ++result.UniqueInteriorDepth;
      const auto &triangle = triangles[front.TriangleIndex];
      const double budget = std::max({triangle.V[0].Error, triangle.V[1].Error, triangle.V[2].Error});
      double floorNear{}, floorFar{};
      if (!Floor(x, y, in, view, projection, floorNear, floorFar) || floorNear - front.Far <= 2 * budget)
        continue;
      ++result.FloorSeparated;
      if (!result.FirstGeometryCandidate)
        result.FirstGeometryCandidate = Candidate{{x, y}, triangle.Primitive, triangle.Index,
          front.Depth, front.Near, front.Far, budget, floorNear, floorFar};
    }
  result.EligibleGeometry = result.FloorSeparated != 0;
  return result;
}
} // namespace cutum::modern_pending_source_gate
