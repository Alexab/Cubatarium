#version 330 core

#ifdef CUBA_WEST_WET_PACKET
layout(std430, binding = 0) buffer WestWetPacketWords { uint westWords[128]; };
uniform int uWestPacketArm;
uniform ivec2 uWestPacketPixel;
uniform int uWestPacketPrimitive;
uniform ivec3 uWestPacketVertices;
void westFloat(uint at, float x) { westWords[at] = floatBitsToUint(x); }
#endif


in highp vec3 vWorldPos;
#ifdef CUBA_WEST_WET_PROJECTION_WITNESS
smooth in highp vec3 vWestRelativePosition;
smooth in highp vec3 vWestSourceWeights;
#endif
flat in vec3 vInstanceCell;
in vec2 vUV;
flat in int vFaceIndex;
in float vSkyLight;
in float vBlockLight;
in float vWetness;
flat in float vLightPreview;

#ifdef CUBA_QHD_OWNER
layout(location=0,index=0) out vec4 FragColor;
layout(location=0,index=1) out vec4 probeSource;
#else
out vec4 FragColor;
#endif

/* CUBATARIUM_SECTION_LIGHT_INTERFACE */
uniform bool uUseSurfaceSectionLight;
uniform bool uUseSurfaceSectionLightDrawTable;
flat in highp uvec4 vSurfaceRenderLightHandle;
uniform highp uvec4 uSurfaceSectionLightHandle;

uniform sampler2D texture0;
uniform int uAnimFrame;
uniform int uAnimFrameCount;
uniform int uAlphaCutout;
uniform float uTextureVariation;
uniform int uMaterialSeed;
uniform int uWaterMaterial;
uniform float uMaterialTimePhase;
// uGreedyShaderMode: 0 = color, 1 = shell depth (discard a < threshold)
uniform int uGreedyShaderMode;
uniform float uShellAlphaThreshold;

const int kGreedyModeColor = 0;
const int kGreedyModeShellDepth = 1;
uniform vec3 uCameraPos;
uniform vec3 uFogColor;
uniform float uFogStart;
uniform float uFogEnd;
uniform float uFogMinBlend;
uniform float uFogEnabled;
uniform float uFogHorizontal;
uniform float uFogDensity;
uniform float uAirFogEnabled;
// 0 under open sky, 1 when no sky light reaches the camera (CaveFog.h).
uniform float uFogEnclosure;
uniform float uUnderwaterFogEnabled;
uniform float uUnderwaterFogStart;
uniform float uUnderwaterFogEnd;
uniform float uUnderwaterFogMinBlend;
uniform float uUnderwaterFogSubmerged;
uniform float uCameraColumnSurfaceY;
uniform float uCameraColumnFluidIndex;
uniform float uCameraColumnBottomBlockY;
uniform float uEnvFogMultiplier;
uniform float uEnvMinAmbient;
uniform float uEnvDayFactor;
uniform float uEnvNightFactor;
uniform float uEnvSkyLightScale;
uniform float uEnvLightDebug;
uniform float uEnvLightDebugMode;
uniform float uLightPreviewOverride;
// Default 1.0: the alpha multiplier is a per-batch fluid tuning knob, but this
// fragment shader is shared by three programs (greedy, packed_greedy,
// cross_instanced) and only the greedy path sets the uniform explicitly.
// A declaration without an initializer leaves the GL default 0.0 on the other
// programs, zeroing every fragment alpha and discarding all cross plants.
uniform float uFluidAlpha = 1.0;
uniform float uLightPreviewFade;
uniform float uEnvPrecipIntensity;
uniform float uEnvWetness;
uniform vec2 uFluidSurfaceOrigin;
uniform vec2 uFluidSurfaceInvSize;
uniform sampler2D uFluidSurfaceYMap;
uniform sampler2D uFluidIndexMap;
uniform sampler2D uFluidBottomBlockMap;
uniform vec3 uUnderwaterFogColors[3];

uniform sampler2D uOpaqueDepthMap;
uniform float uOpaqueDepthGuard;
uniform vec2 uOpaqueDepthScreenSize;
uniform highp float uOpaqueDepthBias; // blocks along the view axis
uniform highp vec4 uOpaqueDepthProjection;
uniform float uDebugTransparentFragmentMarker;
uniform float uDebugFluidFragmentMarker;

const int kCrossFaceIndex = 127;

float surfaceYAt(vec2 worldXZ) {
    vec2 uv = (worldXZ - uFluidSurfaceOrigin) * uFluidSurfaceInvSize;
    if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0)))) {
        if (uUnderwaterFogEnabled > 0.5 && uUnderwaterFogSubmerged > 0.5 &&
            uCameraColumnSurfaceY < 1e8) {
            return uCameraColumnSurfaceY;
        }
        return 1e9;
    }
    float h = texture(uFluidSurfaceYMap, uv).r;
    if (h < -500.0) {
        // Camera-column fallback only while submerged: with the camera above
        // water, sentinel texels (map window edge / not yet filled) must not
        // tint land fragments with the camera's own water column.
        if (uUnderwaterFogEnabled > 0.5 && uUnderwaterFogSubmerged > 0.5 &&
            uCameraColumnSurfaceY < 1e8) {
            return uCameraColumnSurfaceY;
        }
        return 1e9;
    }
    return h;
}

uint fluidIndexAt(vec2 worldXZ) {
    vec2 uv = (worldXZ - uFluidSurfaceOrigin) * uFluidSurfaceInvSize;
    if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0)))) {
        if (uUnderwaterFogEnabled > 0.5 && uCameraColumnFluidIndex > 0.5) {
            return uint(floor(uCameraColumnFluidIndex + 0.5));
        }
        return 0u;
    }
    uint fi = uint(floor(texture(uFluidIndexMap, uv).r * 255.0 + 0.5));
    if (fi == 0u && uUnderwaterFogEnabled > 0.5 && uCameraColumnFluidIndex > 0.5) {
        float sy = texture(uFluidSurfaceYMap, uv).r;
        if (sy < -500.0) {
            return uint(floor(uCameraColumnFluidIndex + 0.5));
        }
    }
    return fi;
}

float fluidBottomBlockYAt(vec2 worldXZ) {
    vec2 uv = (worldXZ - uFluidSurfaceOrigin) * uFluidSurfaceInvSize;
    if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0)))) {
        if (uUnderwaterFogEnabled > 0.5 && uUnderwaterFogSubmerged > 0.5 &&
            uCameraColumnBottomBlockY < 1e8) {
            return uCameraColumnBottomBlockY;
        }
        return 1e9;
    }
    float h = texture(uFluidBottomBlockMap, uv).r;
    if (h < -500.0) {
        // Same submerged-only fallback rule as surfaceYAt.
        if (uUnderwaterFogEnabled > 0.5 && uUnderwaterFogSubmerged > 0.5 &&
            uCameraColumnBottomBlockY < 1e8) {
            return uCameraColumnBottomBlockY;
        }
        return 1e9;
    }
    return h;
}

vec2 fluidColumnSampleXZ(vec2 worldXZ) {
    return vec2(floor(worldXZ.x + 0.5), floor(worldXZ.y + 0.5));
}

void fluidSurfaceContextAt(vec2 worldXZ, out float surface_y, out uint fluid_index,
                         out float bottom_block_y) {
    vec2 center = fluidColumnSampleXZ(worldXZ);
    surface_y = surfaceYAt(center);
    fluid_index = fluidIndexAt(center);
    bottom_block_y = fluidBottomBlockYAt(center);

    const vec2 kNeighborOffsets[4] = vec2[](
        vec2(1.0, 0.0), vec2(-1.0, 0.0), vec2(0.0, 1.0), vec2(0.0, -1.0));
    for (int i = 0; i < 4; ++i) {
        vec2 neighbor = center + kNeighborOffsets[i];
        float sy_nb = surfaceYAt(neighbor);
        uint fi_nb = fluidIndexAt(neighbor);
        if (fi_nb == 0u || sy_nb > 1e8) {
            continue;
        }
        if (fluid_index == 0u) {
            // Own texel missing: fall back to the neighbor so the waterline
            // has no gaps at map seams.
            surface_y = sy_nb;
            fluid_index = fi_nb;
            bottom_block_y = fluidBottomBlockYAt(neighbor);
        }
        // A valid own texel wins even when a neighbor's surface is higher:
        // taking the max classified fragments above their own water as
        // "deep underwater" at every level difference (waterlines covering
        // trunks, water-under-water planes, non-monotonic fog).
    }
}

int blockIndexYFromFace(float worldY, int faceIndex) {
    if (faceIndex == 4) {
        return int(floor(worldY - 0.5));
    }
    if (faceIndex == 5) {
        return int(floor(worldY + 0.5));
    }
    return int(floor(worldY + 0.5 - 1e-4));
}

float computeDistanceFogFactor(float dist, float fogStart, float fogEnd,
                               float minBlend, float density) {
    float fogRange = max(fogEnd - fogStart, 0.001);
    float fogFactor = clamp((dist - fogStart) / fogRange, 0.0, 1.0);
    fogFactor = pow(fogFactor, max(density * max(uEnvFogMultiplier, 0.05), 0.1));
    return max(fogFactor, minBlend);
}

// Underwater absorption must not depend on weather: the air fog multiplier
// thins rain fog on purpose, but water depth physics does not change with
// weather. Raw linear factor with the same min-blend floor.
// Production near-medium pages are indexed in the order used by
// FluidMediumDomain. A zero page entry or cell code is unavailable, not dry.
uniform int uFluidMediumPathMode;
uniform highp usampler3D uFluidMediumPages;
uniform highp ivec3 uFluidMediumOrigin;
uniform highp ivec3 uFluidMediumSections;
uniform highp ivec3 uFluidMediumCellOffset;
uniform highp usampler3D uFluidMediumPageTags;
uniform highp uint uFluidMediumTag;

// The low bits of a page tag name its generation. The high bits hold one plus
// the number of cell layers up to the highest fluid in the page; zero there
// means that the contents are not described.
const highp uint kFluidPageTagMask = 0x03ffffffu;
const int kFluidPageTopShift = 26;

// Tags use logical pages. Cells stay in a ring when the camera changes
// chunks. Both terms are in [0, extent), so a single wrap is sufficient.
highp uint fluidMediumCell(highp ivec3 cell)
{
    highp ivec3 extent = 16 * uFluidMediumSections;
    highp ivec3 slot = cell + uFluidMediumCellOffset;
    slot -= ivec3(greaterThanEqual(slot, extent)) * extent;
    return texelFetch(uFluidMediumPages, slot, 0).r;
}

bool traceFluidMedium(highp vec3 startWorld, highp vec3 endWorld,
                      out highp float wet, out highp float dry, out highp float full,
                      out highp uint kind, out bool startsWet,
                      out highp uint visits, out highp uint signature, out bool pagePending,
                      out bool blocked, out highp ivec3 blocker)
{
    blocked = false;
    blocker = ivec3(-1);
    wet = 0.0; dry = 0.0; full = 0.0; kind = 0u; startsWet = false;
    visits = 0u; signature = 0u;
    pagePending = uFluidMediumTag == 0u || any(lessThanEqual(uFluidMediumSections, ivec3(0)));
    if (pagePending)
        return false;
    highp ivec3 extent = 16 * uFluidMediumSections;
    highp vec3 start = startWorld - vec3(uFluidMediumOrigin);
    highp vec3 end = endWorld - vec3(uFluidMediumOrigin);
    highp vec3 lo = vec3(-0.5);
    highp vec3 hi = vec3(extent) - vec3(0.5);
    if (any(lessThan(start, lo)) || any(greaterThan(start, hi)) ||
        any(lessThan(end, lo)) || any(greaterThan(end, hi)) ||
        any(isnan(start)) || any(isnan(end)))
        return false;
    highp vec3 delta = end - start;
    highp float len = length(delta);
    if (len == 0.0)
        return true;
    highp ivec3 cell = ivec3(floor(start + vec3(0.5)));
    highp ivec3 stepAxis = ivec3(sign(delta));
    // A ray ending exactly on a face never enters the cell behind it.
    // Reciprocal multiplication can round an equal numerator and denominator
    // below one, inventing a short interval in the solid floor.
    highp vec3 next = vec3(2.0);
    for (int axis = 0; axis < 3; ++axis) {
        if (stepAxis[axis] == 0)
            continue;
        if (stepAxis[axis] < 0 && start[axis] + 0.5 == float(cell[axis]))
            --cell[axis];
        highp float face = float(cell[axis]) + (stepAxis[axis] > 0 ? 0.5 : -0.5);
        next[axis] = face == end[axis] ? 1.0 : (face - start[axis]) / delta[axis];
    }
    // Keep ties simultaneous. Only crossed axes are updated, and a
    // step of zero cannot cross a face.
    highp vec3 faceOffset = mix(vec3(-0.5), vec3(0.5), greaterThan(stepAxis, ivec3(0)));
    highp vec3 safeDelta = mix(delta, vec3(1.0), equal(stepAxis, ivec3(0)));
    highp ivec3 checkedPage = ivec3(-1);
    highp float t = 0.0;
    highp float wetPath = 0.0, dryPath = 0.0;
    highp uint mediumKind = 0u;
    bool firstWet = false;
    highp uint count = 0u, pathHash = 2166136261u;
    // Number of positive cell intervals in a finite axis-aligned domain.
    int bound = extent.x + extent.y + extent.z - 2;
    for (int n = 0; n < bound; ++n) {
        if (any(lessThan(cell, ivec3(0))) || any(greaterThanEqual(cell, extent)))
            return false;
        highp float finish = min(1.0, min(next.x, min(next.y, next.z)));
        if (finish > t) {
            highp ivec3 page = cell >> 4;
            if (page != checkedPage &&
                (texelFetch(uFluidMediumPageTags, page, 0).r & kFluidPageTagMask) != uFluidMediumTag) {
                // A ray may have left water just before crossing into a
                // pending roof page. Keep only the measured wet prefix.
                // A dry interval still forbids a column approximation.
                pagePending = dryPath == 0.0;
                if (!pagePending && firstWet && wetPath > 0.0) {
                    wet = wetPath; dry = dryPath; full = len;
                    kind = mediumKind; startsWet = true;
                }
                return false;
            }
            checkedPage = page;
            highp uint code = fluidMediumCell(cell);
            if (code == 0u || code == 2u) {
                blocked = code == 2u;
                blocker = cell;
                return false;
            }
            uint linear = uint(cell.x) + uint(extent.x) *
                          (uint(cell.y) + uint(extent.y) * uint(cell.z));
            pathHash = (pathHash ^ linear) * 16777619u;
            pathHash = (pathHash ^ code) * 16777619u;
            ++count;
            highp float wetFraction = 0.0;
            if (code != 1u) {
                highp uint cellKind = code >> 8u;
                highp uint height = code & 255u;
                if ((cellKind != 1u && cellKind != 2u) || height == 0u || height > 128u)
                    return false;
                highp float ceiling = float(cell.y) - 0.5 + float(height) / 128.0;
                if (t == 0.0)
                    firstWet = start.y < ceiling;
                if (delta.y == 0.0)
                    wetFraction = start.y < ceiling ? finish - t : 0.0;
                else {
                    highp float cut = clamp((ceiling - start.y) / delta.y, t, finish);
                    wetFraction = delta.y > 0.0 ? cut - t : finish - cut;
                }
                if (wetFraction > 0.0) {
                    if (mediumKind != 0u && mediumKind != cellKind)
                        return false;
                    mediumKind = cellKind;
                }
            }
            wetPath += wetFraction * len;
            dryPath += (finish - t - wetFraction) * len;
        }
        if (finish == 1.0) {
            wet = wetPath; dry = dryPath; full = wetPath + dryPath; kind = mediumKind;
            startsWet = firstWet;
            visits = count; signature = pathHash;
            return true;
        }
        bvec3 crossed = equal(next, vec3(finish));
        cell += stepAxis * ivec3(crossed);
        highp vec3 face = vec3(cell) + faceOffset;
        highp vec3 nextFace = mix((face - start) / safeDelta, vec3(1.0), equal(face, end));
        next = mix(next, nextFace, crossed);
        t = finish;
    }
    return false;
}

// False only when the ray stays above the fluid of every page on its way, so
// that the cell walk could not find a wet part. This is a cheap test with a
// one-sided error: a page touched at a corner counts as visited, and anything
// unknown, missing or outside the volume asks for the walk.
bool rayMayMeetFluid(highp vec3 startWorld, highp vec3 endWorld)
{
    if (uFluidMediumTag == 0u || any(lessThanEqual(uFluidMediumSections, ivec3(0))))
        return true;
    highp vec3 start = (startWorld - vec3(uFluidMediumOrigin) + vec3(0.5)) / 16.0;
    highp vec3 delta = (endWorld - startWorld) / 16.0;
    highp float low = min(start.y, start.y + delta.y) * 16.0;
    highp ivec3 page = ivec3(floor(start));
    highp ivec3 stepAxis = ivec3(sign(delta));
    highp vec3 perPage = 1.0 / max(abs(delta), vec3(1e-9));
    highp vec3 inside = start - vec3(page);
    highp vec3 leave = mix(inside, vec3(1.0) - inside, greaterThan(stepAxis, ivec3(0))) * perPage;
    int bound = uFluidMediumSections.x + uFluidMediumSections.y + uFluidMediumSections.z;
    for (int n = 0; n < bound; ++n) {
        if (any(lessThan(page, ivec3(0))) || any(greaterThanEqual(page, uFluidMediumSections)))
            return true;
        highp uint pageTag = texelFetch(uFluidMediumPageTags, page, 0).r;
        int layers = int(pageTag >> uint(kFluidPageTopShift)) - 1;
        if ((pageTag & kFluidPageTagMask) != uFluidMediumTag || layers < 0 ||
            (layers > 0 && low < float(page.y * 16 + layers) + 0.001))
            return true;
        if (min(leave.x, min(leave.y, leave.z)) > 1.0)
            return false;
        if (leave.x <= leave.y && leave.x <= leave.z) {
            page.x += stepAxis.x;
            leave.x += perPage.x;
        } else if (leave.y <= leave.z) {
            page.y += stepAxis.y;
            leave.y += perPage.y;
        } else {
            page.z += stepAxis.z;
            leave.z += perPage.z;
        }
    }
    return true;
}

// A subpixel sample is usable only on a known opaque surface, in the
// tagged volume that supplied its optical path.
bool fluidSolidFace(highp vec3 eye, highp vec3 point, int axis)
{
    highp vec3 local = point - vec3(uFluidMediumOrigin) + vec3(0.5);
    if (local[axis] != floor(local[axis]) || point[axis] == eye[axis])
        return false;
    highp ivec3 cell = ivec3(floor(local));
    if (point[axis] < eye[axis])
        --cell[axis];
    if (any(lessThan(cell, ivec3(0))) || any(greaterThanEqual(cell, 16 * uFluidMediumSections)))
        return false;
    return (texelFetch(uFluidMediumPageTags, cell / 16, 0).r & kFluidPageTagMask) == uFluidMediumTag &&
           fluidMediumCell(cell) == 2u;
}

// True when the ray to the point runs through the cell for a measurable part
// of its length. The margin leaves grazing rays to the exact walk.
bool crossesFluidCell(highp vec3 eye, highp vec3 point, highp ivec3 cell)
{
    highp vec3 delta = point - eye;
    highp vec3 centre = vec3(cell + uFluidMediumOrigin) - eye;
    highp vec3 safe = mix(delta, vec3(1e-9), lessThan(abs(delta), vec3(1e-9)));
    highp vec3 a = (centre - vec3(0.5)) / safe;
    highp vec3 b = (centre + vec3(0.5)) / safe;
    highp vec3 low = min(a, b), high = max(a, b);
    return max(max(low.x, max(low.y, low.z)), 0.0) + 1e-4 <
           min(min(high.x, min(high.y, high.z)), 1.0);
}

// Raster coverage can select a face just beyond a voxel silhouette, where
// the exact centre ray intersects a solid. Only in that case, sample the
// footprint of the same plane within this pixel. Each ray has to pass the
// entire volume walk independently, including the first and last interval.
bool traceFluidPixel(highp vec3 eye, highp vec3 point, highp vec3 dx, highp vec3 dy,
                     int faceAxis, out highp float wet, out highp float dry,
                     out highp float full, out highp uint kind, out bool startsWet,
                     out highp uint visits, out highp uint signature, out bool pagePending)
{
    pagePending = false;
    highp ivec3 centreBlocker = ivec3(-1);
    for (int i = 0; i < 5; ++i) {
        highp vec3 target = point;
        if (i != 0)
            target += (i <= 2 ? dy : dx) * ((i & 1) == 1 ? 0.25 : -0.25);
        // A retry can only contribute on a known opaque face. In
        // particular a water surface never needs four further walks.
        // One that runs through the block in the way of the centre ray ends
        // there as well.
        if (i != 0 && (crossesFluidCell(eye, target, centreBlocker) ||
                       !fluidSolidFace(eye, target, faceAxis)))
            continue;
        bool pending, blocked;
        highp ivec3 blocker;
        bool complete = traceFluidMedium(eye, target, wet, dry, full, kind,
                                         startsWet, visits, signature, pending, blocked,
                                         blocker);
        if (i == 0) {
            pagePending = pending;
            centreBlocker = blocker;
            if (complete || !blocked || faceAxis < 0)
                return complete;
        } else if (complete && startsWet && wet > 0.0) {
            return true;
        }
    }
    wet = 0.0; dry = 0.0; full = 0.0; kind = 0u; startsWet = false;
    visits = 0u; signature = 0u;
    return false;
}

float computeUnderwaterFogFactor(float dist, float fogStart, float fogEnd,
                                 float minBlend) {
    float fogRange = max(fogEnd - fogStart, 0.001);
    float fogFactor = clamp((dist - fogStart) / fogRange, 0.0, 1.0);
    return max(fogFactor, minBlend);
}

float blockTileCoord(float axis)
{
    return fract(axis + 0.5);
}

float materialNoise(vec2 p);

vec2 atlasHalfTexelInset()
{
    ivec2 atlasSize = textureSize(texture0, 0);
    vec2 safeSize = vec2(max(atlasSize.x, 1), max(atlasSize.y, 1));
    return 0.5 / safeSize;
}

float insetMix(float a, float b, float t, float inset)
{
    float span = b - a;
    float dir = sign(span);
    float safeInset = min(inset, abs(span) * 0.25);
    return mix(a + dir * safeInset, b - dir * safeInset, t);
}

vec2 materialPlanePosition(int faceIndex, vec3 worldPos)
{
    if (faceIndex < 4) {
        return (faceIndex == 0 || faceIndex == 2)
            ? worldPos.xy
            : worldPos.zy;
    }
    return worldPos.xz;
}

uint hashMix32(uint value)
{
    value = value ^ (value >> 16u);
    value *= 0x7feb352du;
    value = value ^ (value >> 15u);
    value *= 0x846ca68bu;
    return value ^ (value >> 16u);
}

uint hashVoxelCell(ivec3 cell, uint salt)
{
    uint value = uint(cell.x) * 0x8da6b343u;
    value ^= uint(cell.y) * 0xd8163841u;
    value ^= uint(cell.z) * 0xcb1ab31fu;
    return hashMix32(value ^ salt);
}

float hashUnit(uint value)
{
    return float(value >> 8u) * (1.0 / 16777216.0);
}

float materialHash(vec2 p)
{
    ivec2 cell = ivec2(floor(p));
    return hashUnit(hashVoxelCell(ivec3(cell, 0), 0x68bc21ebu));
}

vec2 atlasUVFromWorldPos(int faceIndex, vec3 worldPos)
{
    const float kCubeShift = 1.0 / 6.0;
    float u0 = float(faceIndex) * kCubeShift;
    float u1 = float(faceIndex + 1) * kCubeShift;
    vec2 inset = atlasHalfTexelInset();
    vec2 tile;
    if (faceIndex == 0) {
        tile = vec2(blockTileCoord(worldPos.x), blockTileCoord(worldPos.y));
    } else if (faceIndex == 1) {
        tile = vec2(1.0 - blockTileCoord(worldPos.z), blockTileCoord(worldPos.y));
    } else if (faceIndex == 2) {
        tile = vec2(1.0 - blockTileCoord(worldPos.x), blockTileCoord(worldPos.y));
    } else if (faceIndex == 3) {
        tile = vec2(blockTileCoord(worldPos.z), blockTileCoord(worldPos.y));
    } else if (faceIndex == 4) {
        tile = vec2(blockTileCoord(worldPos.x), 1.0 - blockTileCoord(worldPos.z));
    } else {
        tile = vec2(blockTileCoord(worldPos.x), blockTileCoord(worldPos.z));
    }
    vec2 localTile = tile;
    // Water's small source tile repeats too clearly across broad surfaces.
    // Slowly warp its phase with a continuous world-space field so neighboring
    // blocks meet without seams while the texture pattern drifts naturally.
    if (uTextureVariation >= 0.34 && uTextureVariation <= 0.40 && faceIndex >= 4) {
        vec2 waterPlane = worldPos.xz;
        vec2 phaseWarp = vec2(
            materialNoise(waterPlane * 0.27 + vec2(17.8, 9.3)),
            materialNoise(waterPlane * 0.27 + vec2(3.2, 29.6))
        ) - 0.5;
        tile = fract(tile + phaseWarp * 1.08);
    }
    // Keep one continuous, unmodified tile as the seam-safe fallback for the
    // randomized interior region below.
    vec2 seamlessTile = tile;
    // Per-block discrete tile transforms break large repeated ground and rock
    // patterns. Blend them back to the continuous tile at face boundaries so
    // randomized rotations and phase shifts cannot create a block-sized seam.
    // Structured blocks may still use safe rotations on their isotropic top
    // and bottom tiles. On directional side faces, vary only the horizontal
    // phase so bark, grass layers, and masonry keep their intended orientation.
    // Water already receives continuous world-space UV warping and lighting
    // below. Independent per-voxel transforms leave square brightness seams
    // on lakes, so keep its atlas coordinates continuous across block edges.
    bool canTransformTile = uTextureVariation >= 0.75 ||
                            (uTextureVariation >= 0.45 && faceIndex >= 4);
    // Bark uses the 0.52-0.74 range: keep its vertical grain unrotated, while
    // allowing both-axis texel phase changes so stacked logs do not form the
    // same horizontal bands at every block boundary. Grass-side layers stay
    // below 0.52 and only shift horizontally, preserving their top edge.
    bool directionalPhaseOnly = uTextureVariation >= 0.45 &&
                                 uTextureVariation < 0.75 && faceIndex < 4;
    if (canTransformTile || directionalPhaseOnly) {
        // A face lies exactly between two cells, where interpolation error
        // used to pick either of them, a different one after each remesh. The
        // offset along the normal keeps the cell that exact arithmetic gives.
        vec3 cellPos = worldPos + vec3(0.5);
        cellPos[faceIndex >= 4 ? 1 : (faceIndex & 1) == 1 ? 0 : 2] += 0.05;
        ivec3 cell = ivec3(floor(cellPos));
        uint faceSalt = uint(faceIndex + 1) * 0x9e3779b9u;
        uint seed = hashVoxelCell(cell, faceSalt);
        vec2 randomizedTile = tile;
        if (canTransformTile) {
            float transform = floor(hashUnit(hashMix32(seed ^ 0xa511e9b3u)) * 8.0);
            float rotation = mod(transform, 4.0);
            if (rotation < 0.5) {
                randomizedTile = vec2(randomizedTile.y, 1.0 - randomizedTile.x);
            } else if (rotation < 1.5) {
                randomizedTile = vec2(1.0 - randomizedTile.x, 1.0 - randomizedTile.y);
            } else if (rotation < 2.5) {
                randomizedTile = vec2(1.0 - randomizedTile.y, randomizedTile.x);
            }
            if (transform >= 4.0) {
                randomizedTile.x = 1.0 - randomizedTile.x;
            }
        }
        vec2 tileResolution = vec2(textureSize(texture0, 0));
        tileResolution.x /= 6.0;
        tileResolution.y /= max(1.0, float(uAnimFrameCount));
        vec2 offsetRandom = vec2(
            hashUnit(hashMix32(seed ^ 0x63d83595u)),
            hashUnit(hashMix32(seed ^ 0xb5297a4du))
        );
        if (directionalPhaseOnly && uTextureVariation < 0.52) {
            offsetRandom.y = 0.0;
        }
        // Keep randomized offsets on texel boundaries so nearest-filtered
        // 16px materials do not become subpixel-blurred or unevenly tiled.
        vec2 offset = floor(offsetRandom * tileResolution * clamp(uTextureVariation, 0.0, 1.0)) / tileResolution;
        randomizedTile = fract(randomizedTile + offset);
        vec2 edgeTexels = min(localTile, vec2(1.0) - localTile) * tileResolution;
        float edgeDistanceTexels = min(edgeTexels.x, edgeTexels.y);
        // Preserve crisp pixel art: reserve the outer texel for the shared
        // tile, then switch to the deterministic transform without blending.
        float transformWeight = step(1.0, edgeDistanceTexels);
        tile = mix(seamlessTile, randomizedTile, transformWeight);
    }
    float v0 = faceIndex < 4 ? 1.0 : 0.0;
    float v1 = faceIndex < 4 ? 0.0 : 1.0;
    return vec2(insetMix(u0, u1, tile.x, inset.x),
                insetMix(v0, v1, tile.y, inset.y));
}

vec2 crossAtlasUV(vec2 meshUV)
{
    const float kCubeShift = 1.0 / 6.0;
    float u0 = 0.0;
    float u1 = kCubeShift;
    vec2 inset = atlasHalfTexelInset();
    vec2 tile = meshUV;
    if (uTextureVariation >= 0.75) {
        ivec3 cell = ivec3(floor(vInstanceCell + vec3(0.5)));
        uint seed = hashVoxelCell(cell, 0x4f1bbcdcu);
        float transform = floor(hashUnit(hashMix32(seed ^ 0xa511e9b3u)) * 8.0);
        float rotation = mod(transform, 4.0);
        if (rotation < 0.5) {
            tile = vec2(tile.y, 1.0 - tile.x);
        } else if (rotation < 1.5) {
            tile = vec2(1.0 - tile.x, 1.0 - tile.y);
        } else if (rotation < 2.5) {
            tile = vec2(1.0 - tile.y, tile.x);
        }
        if (transform >= 4.0) {
            tile.x = 1.0 - tile.x;
        }
    }
    return vec2(insetMix(u0, u1, tile.x, inset.x), insetMix(1.0, 0.0, tile.y, inset.y));
}

float materialNoise(vec2 p)
{
    vec2 cell = floor(p);
    vec2 f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    float n00 = materialHash(cell);
    float n10 = materialHash(cell + vec2(1.0, 0.0));
    float n01 = materialHash(cell + vec2(0.0, 1.0));
    float n11 = materialHash(cell + vec2(1.0, 1.0));
    return mix(mix(n00, n10, f.x), mix(n01, n11, f.x), f.y);
}

vec4 materialVariation(vec2 planePosition)
{
    return vec4(
        materialNoise(planePosition * 0.16 + vec2(13.7, 3.1)),
        materialNoise(planePosition * 0.16 + vec2(27.2, 11.3)),
        materialNoise(planePosition * 0.43 + vec2(4.9, 23.1)),
        materialNoise(planePosition * 0.43 + vec2(18.4, 7.7))
    );
}

float worldGrainNoise(vec2 planePosition)
{
    vec2 texelResolution = vec2(textureSize(texture0, 0));
    texelResolution.x /= 6.0;
    texelResolution.y /= max(1.0, float(uAnimFrameCount));
    // A two-texel lattice makes small coherent grain patches instead of
    // independent salt-and-pepper pixels. The lattice is world-aligned and
    // matches across neighboring block faces.
    vec2 latticePosition = (planePosition + vec2(0.5)) * texelResolution * 0.5;
    vec2 cell = floor(latticePosition);
    vec2 f = fract(latticePosition);
    f = f * f * (3.0 - 2.0 * f);
    uint materialSalt = uint(uMaterialSeed) * 0x9e3779b9u;
    materialSalt ^= uint(vFaceIndex + 1) * 0x85ebca6bu;
    ivec2 cellCoord = ivec2(cell);
    float n00 = hashUnit(hashVoxelCell(
        ivec3(cellCoord, vFaceIndex), materialSalt ^ 0x68bc21ebu
    ));
    float n10 = hashUnit(hashVoxelCell(
        ivec3(cellCoord + ivec2(1, 0), vFaceIndex), materialSalt ^ 0x68bc21ebu
    ));
    float n01 = hashUnit(hashVoxelCell(
        ivec3(cellCoord + ivec2(0, 1), vFaceIndex), materialSalt ^ 0x68bc21ebu
    ));
    float n11 = hashUnit(hashVoxelCell(
        ivec3(cellCoord + ivec2(1, 1), vFaceIndex), materialSalt ^ 0x68bc21ebu
    ));
    return mix(mix(n00, n10, f.x), mix(n01, n11, f.x), f.y);
}

float waterSurfaceLight(vec2 planePosition)
{
    // Use a warped, multi-scale world-space field. Independent smooth fields
    // at rotated scales break the large patches into irregular ripples while
    // keeping the result continuous across neighboring fluid blocks.
    float phase = uMaterialTimePhase * 6.28318530718;
    vec2 slowFlow = vec2(cos(phase * 0.31), sin(phase * 0.23)) * 0.38;
    vec2 fastFlow = vec2(sin(phase * 0.73), cos(phase * 0.59)) * 0.19;
    vec2 coarseWarp = vec2(
        materialNoise(planePosition * 0.105 + vec2(11.6, 24.2) + slowFlow),
        materialNoise(planePosition * 0.105 + vec2(26.4, 6.8) - slowFlow)
    ) - 0.5;
    vec2 fineWarp = vec2(
        materialNoise(planePosition * 0.29 + vec2(16.2, 12.7) + fastFlow),
        materialNoise(planePosition * 0.29 + vec2(7.9, 22.5) - fastFlow)
    ) - 0.5;
    vec2 warped = planePosition + coarseWarp * 4.4 + fineWarp * 1.15;
    vec2 rotatedA = vec2(warped.x * 0.83 - warped.y * 0.56,
                         warped.x * 0.56 + warped.y * 0.83);
    vec2 rotatedB = vec2(warped.x * 0.39 + warped.y * 0.92,
                         -warped.x * 0.92 + warped.y * 0.39);
    float swell = materialNoise(rotatedA * 0.092 + vec2(8.7, 16.1) + slowFlow * 0.58);
    float current = materialNoise(rotatedB * 0.245 + vec2(21.4, 4.8) + slowFlow + fastFlow);
    float ripple = materialNoise(rotatedA * 0.61 + vec2(3.2, 29.6) + fastFlow * 2.1);
    float microRipple = materialNoise(rotatedB * 1.34 + vec2(19.3, 2.1) + fastFlow * 2.8);
    float grain = worldGrainNoise(planePosition * 0.45 + slowFlow * 0.22);
    // Thresholded highlights are broken up by both the fine animated field
    // and a small world-aligned grain layer; this avoids parallel wave bands
    // and a visible one-tile motif over broad water surfaces.
    float crest = smoothstep(0.74, 0.96, ripple)
                  * smoothstep(0.22, 0.82, current);
    float grainCrest = smoothstep(0.79, 0.98, mix(microRipple, grain, 0.34))
                       * smoothstep(0.18, 0.84, ripple);
    return clamp(0.96 + (swell - 0.5) * 0.20
                 + (current - 0.5) * 0.28 + (ripple - 0.5) * 0.20
                 + (microRipple - 0.5) * 0.12 + (grain - 0.5) * 0.12
                 + crest * 0.12 + grainCrest * 0.06, 0.68, 1.32);
}

#ifdef CUBA_GREEDY_SURFACE_POINT
flat in highp vec2 vGreedySourcePlane;
uniform int uSurfacePointMode;
uniform highp mat4 mvp_matrix;
uniform highp mat4 uSurfaceInverseMvp;
uniform highp vec4 uSurfaceViewport;
uniform highp vec2 uSurfaceDepthRange;

bool finiteSurfacePoint(highp vec3 p) {
    return !any(isnan(p)) && !any(isinf(p));
}

bool resolveSourcePlane(highp vec2 xy, int axis, highp float plane,
                        out highp vec3 point) {
    // At the actual pixel x/y, each required clip coordinate is ndc * W.
    // Substitute the exact world-space face coordinate into those two planes.
    highp vec4 rowW = vec4(mvp_matrix[0].w, mvp_matrix[1].w,
                          mvp_matrix[2].w, mvp_matrix[3].w);
    highp vec4 eqX = vec4(mvp_matrix[0].x, mvp_matrix[1].x,
                         mvp_matrix[2].x, mvp_matrix[3].x) - xy.x * rowW;
    highp vec4 eqY = vec4(mvp_matrix[0].y, mvp_matrix[1].y,
                         mvp_matrix[2].y, mvp_matrix[3].y) - xy.y * rowW;
    int a = (axis + 1) % 3, b = (axis + 2) % 3;
    highp float det = eqX[a] * eqY[b] - eqX[b] * eqY[a];
    if (det == 0.0 || isnan(det) || isinf(det))
        return false;
    highp float rX = -(eqX.w + eqX[axis] * plane);
    highp float rY = -(eqY.w + eqY[axis] * plane);
    point[axis] = plane;
    point[a] = (rX * eqY[b] - eqX[b] * rY) / det;
    point[b] = (eqX[a] * rY - rX * eqY[a]) / det;
    if (!finiteSurfacePoint(point))
        return false;
    highp vec4 clip = mvp_matrix * vec4(point, 1.0);
    return clip.w > 0.0 && !isinf(clip.w) && abs(clip.z) <= clip.w;
}

highp vec3 resolveGreedySurfacePoint(out uint path) {
    path = 0u; // Disabled or unenrolled.
    if (uSurfacePointMode == 0)
        return vWorldPos;
    path = 3u; // An unsupported or non-projective sample uses the prior point.
    if (uSurfacePointMode != 1)
        return vWorldPos;
    highp vec2 xy = ((gl_FragCoord.xy - uSurfaceViewport.xy) /
                    uSurfaceViewport.zw) * 2.0 - 1.0;
    int axis = int(vGreedySourcePlane.x);
    highp vec3 point;
    if (axis >= 0 && axis < 3 &&
        resolveSourcePlane(xy, axis, vGreedySourcePlane.y, point)) {
        path = 1u;
        return point;
    }
    // A non-cardinal surface or a ray parallel to its source plane has no
    // usable axis-plane solve. Unproject this fragment's own depth.
    highp float z = 2.0 * (gl_FragCoord.z - uSurfaceDepthRange.x) /
                    (uSurfaceDepthRange.y - uSurfaceDepthRange.x) - 1.0;
    highp vec4 homogeneous = uSurfaceInverseMvp * vec4(xy, z, 1.0);
    if (!(homogeneous.w > 0.0) || isinf(homogeneous.w))
        return vWorldPos;
    point = homogeneous.xyz / homogeneous.w;
    if (!finiteSurfacePoint(point))
        return vWorldPos;
    path = 2u;
    return point;
}
#endif


#ifdef CUBA_WEST_TRANSPARENT_PACKET
layout(std430,binding=1) buffer WestTransparentWords { uint wtWords[2052]; };
uniform int uWestTransparentArm;
uniform ivec2 uWestTransparentPixel;
const uint wtInvalid=0xffffffffu;
uint wtBegin(vec3 consumed,vec2 uv,vec4 unlit) {
  if(uWestTransparentArm==0||ivec2(gl_FragCoord.xy)!=uWestTransparentPixel)return wtInvalid;
  uint slot=atomicAdd(wtWords[0],1u);if(slot>=64u){atomicOr(wtWords[1],1u);return wtInvalid;}
  uint b=4u+32u*slot;wtWords[b]=uint(gl_PrimitiveID);wtWords[b+1u]=0u;wtWords[b+2u]=uint(vFaceIndex);wtWords[b+3u]=uint(gl_FrontFacing);
  wtWords[b+4u]=floatBitsToUint(gl_FragCoord.x);wtWords[b+5u]=floatBitsToUint(gl_FragCoord.y);wtWords[b+6u]=floatBitsToUint(gl_FragCoord.z);wtWords[b+7u]=floatBitsToUint(gl_FragCoord.w);
  for(uint i=0u;i<3u;++i){wtWords[b+8u+i]=floatBitsToUint(consumed[i]);wtWords[b+11u+i]=floatBitsToUint(vWorldPos[i]);}
  wtWords[b+14u]=floatBitsToUint(uv.x);wtWords[b+15u]=floatBitsToUint(uv.y);
  wtWords[b+16u]=floatBitsToUint(vSkyLight);wtWords[b+17u]=floatBitsToUint(vBlockLight);wtWords[b+18u]=floatBitsToUint(vWetness);wtWords[b+19u]=floatBitsToUint(vLightPreview);
  for(uint i=0u;i<4u;++i)wtWords[b+20u+i]=floatBitsToUint(unlit[i]);return slot;
}
void wtEnd(uint slot,uint stage,vec4 color){if(slot==wtInvalid)return;uint b=4u+32u*slot;wtWords[b+1u]=stage;for(uint i=0u;i<4u;++i)wtWords[b+24u+i]=floatBitsToUint(color[i]);}
#endif

#ifdef CUBA_QHD_FRAGMENT
flat in uint vProbeVertex;
uniform int uProbeRows;
uniform uint uProbeBatch;
uniform int uProbeOwner;
layout(std430, binding=7) buffer ProbeFragments { uint pf[184488]; };
void recordProbeFragment(vec3 surface, uint lightCode) {
    ivec2 pixel = ivec2(gl_FragCoord.xy);
    bool center = uProbeRows == 1;
    if (center ? pixel.x != 1280 : ((pixel.x & 127) != 64 || pixel.x >= 2560)) return;
    for (int row = 0; row < uProbeRows; ++row) {
        if (uint(pixel.y) != pf[row]) continue;
        uint sampleIndex = center ? 0u : uint(row*20 + pixel.x/128);
        uint slot = atomicAdd(pf[8u+sampleIndex], 1u);
        if (slot >= 64u) return;
        uint b = 168u + (sampleIndex*64u+slot)*18u;
        pf[b] = floatBitsToUint(gl_FragCoord.z);
        pf[b+1u] = uint(gl_PrimitiveID);
        pf[b+2u] = vProbeVertex;
        pf[b+3u] = uint(vFaceIndex);
        uvec4 h = uUseSurfaceSectionLightDrawTable ? vSurfaceRenderLightHandle : uSurfaceSectionLightHandle;
        for (uint i=0u;i<4u;++i) pf[b+4u+i] = h[i];
        for (uint i=0u;i<3u;++i) pf[b+8u+i] = floatBitsToUint(surface[i]);
        pf[b+11u] = floatBitsToUint(vGreedySourcePlane.y);
        pf[b+12u] = uint(uUseSurfaceSectionLight) | (lightCode << 1u);
        pf[b+13u] = uint(uUseSurfaceSectionLightDrawTable);
        pf[b+14u] = uint(pixel.x);
        pf[b+15u] = uint(pixel.y);
        pf[b+16u] = uint(gl_FrontFacing);
        pf[b+17u] = uProbeBatch;
        if (uProbeOwner != 0) FragColor.a = float(64u + slot) / 255.0;
        return;
    }
}
#endif

// A smooth coordinate can land a few ULPs inside the solid behind the
// visible face. End the volume walk on the actual plane without shortening
// the ray or relaxing the rejection of a real blocked cell.
highp vec3 fluidRayEndpoint(highp vec3 point)
{
#ifdef CUBA_GREEDY_SURFACE_POINT
    // Indexed faces may include a lowered fluid top.
    int axis = int(vGreedySourcePlane.x);
    if (axis >= 0 && axis < 3)
        point[axis] = vGreedySourcePlane.y;
#else
    // Packed quads are half-centred. Their normal coordinate is identical
    // at all vertices, so the flat cell reconstructs it exactly.
    if (vFaceIndex >= 0 && vFaceIndex < 6) {
        int axis = (vFaceIndex == 1 || vFaceIndex == 3) ? 0
                 : (vFaceIndex >= 4 ? 1 : 2);
        point[axis] = vInstanceCell[axis] - 0.5;
    }
#endif
    return point;
}

// For P's depth rows (a,b), (c,d), eye distance is (b - ndc*d) /
// (a - ndc*c). Compare the difference in blocks without subtracting two
// large distances. Both denominators have the same sign for our lenses.
bool behindOpaqueDepth(highp float fragment, highp float opaque)
{
    if (fragment <= opaque || opaque >= 1.0)
        return false;
    highp vec4 p = uOpaqueDepthProjection;
    highp float det = p.y * p.z - p.x * p.w;
    highp float f = p.x - (2.0 * fragment - 1.0) * p.z;
    highp float o = p.x - (2.0 * opaque - 1.0) * p.z;
    return 2.0 * (fragment - opaque) * det > uOpaqueDepthBias * f * o;
}

void main()
{
#ifdef CUBA_GREEDY_SURFACE_POINT
    uint surfacePointPath;
    highp vec3 fragmentWorldPos = resolveGreedySurfacePoint(surfacePointPath);
#else
    highp vec3 fragmentWorldPos = vWorldPos;
#endif
    // Derivatives must be taken before any non-uniform discard.
    highp vec3 mediumPoint = fluidRayEndpoint(fragmentWorldPos);
    highp vec3 mediumDx = dFdx(mediumPoint);
    highp vec3 mediumDy = dFdy(mediumPoint);
    vec2 uv;
    vec2 materialPlane = vec2(0.0);
    vec4 materialFields = vec4(0.5);
    if (vFaceIndex != kCrossFaceIndex && uTextureVariation > 0.001) {
        materialPlane = materialPlanePosition(vFaceIndex, fragmentWorldPos);
        materialFields = materialVariation(materialPlane);
    }
    if (vFaceIndex == kCrossFaceIndex) {
        uv = crossAtlasUV(vUV);
    } else {
        uv = atlasUVFromWorldPos(vFaceIndex, fragmentWorldPos);
    }
    if (uAnimFrameCount > 1) {
        float frameH = 1.0 / float(uAnimFrameCount);
        uv.y = uv.y * frameH + float(uAnimFrame) * frameH;
    }
    FragColor = texture(texture0, uv);
    if (vFaceIndex != kCrossFaceIndex && uTextureVariation > 0.001) {
        float variation = clamp(uTextureVariation, 0.0, 1.0);
        bool waterSurface = variation >= 0.34 && variation <= 0.40;
        if (waterSurface) {
            float waterLight = waterSurfaceLight(materialPlane);
            FragColor.rgb *= waterLight;
            vec2 glintPlane = vec2(
                materialPlane.x * 0.86 - materialPlane.y * 0.51,
                materialPlane.x * 0.51 + materialPlane.y * 0.86
            );
            float glintField = materialNoise(
                glintPlane * 2.65 + vec2(17.8, 9.3)
                + (materialFields.zw - 0.5) * 0.44
                + vec2(sin(uMaterialTimePhase * 18.8495559),
                       cos(uMaterialTimePhase * 12.5663706)) * 0.8
            );
            float glint = smoothstep(0.80, 0.97, glintField);
            FragColor.rgb = mix(FragColor.rgb, vec3(0.30, 0.66, 0.91), glint * 0.26);
        } else {
            float spatialTone = mix(materialFields.x, materialFields.w, 0.26);
            float fineTone = materialNoise(
                materialPlane * 7.5 + vec2(13.1, 5.7)
                + (materialFields.zw - 0.5) * 0.68
            );
            bool naturalSurface = variation >= 0.75;
            spatialTone = mix(spatialTone, fineTone, naturalSurface ? 0.36 : 0.72);
            float fineGrain = naturalSurface
                ? worldGrainNoise(materialPlane)
                : materialNoise(materialPlane * 15.0 + vec2(7.3, 29.1));
            float broadAmplitude = (naturalSurface ? 0.20 : 0.30) * variation;
            float grainAmplitude = (naturalSurface ? 0.22 : 0.18) * variation;
            FragColor.rgb *= 1.0 + (spatialTone - 0.5) * broadAmplitude
                             + (fineGrain - 0.5) * grainAmplitude;
        }
    }
#ifdef CUBA_WEST_TRANSPARENT_PACKET
    uint wtSlot=wtBegin(fragmentWorldPos,uv,FragColor);
#endif
    float sky01 = clamp(vSkyLight, 0.0, 1.0);
    float block01 = clamp(vBlockLight, 0.0, 1.0);
#ifdef CUBA_QHD_FRAGMENT
    uint probeLightCode = 0u;
#endif
    if (uUseSurfaceSectionLight) {
        highp uint physicalLight;
        if (!sectionLightSurfaceFetch(
                uUseSurfaceSectionLightDrawTable ? vSurfaceRenderLightHandle : uSurfaceSectionLightHandle, fragmentWorldPos,
                                      vFaceIndex, physicalLight)) {
#ifdef CUBA_WEST_TRANSPARENT_PACKET
            wtEnd(wtSlot,1u,FragColor);
#endif
            discard;
        }
#ifdef CUBA_QHD_FRAGMENT
        probeLightCode = physicalLight + 1u;
#endif
        sky01 = float(physicalLight & 15u) / 15.0;
        block01 = float((physicalLight >> 4u) & 15u) / 15.0;
    }
    float daySky = clamp(uEnvDayFactor * uEnvSkyLightScale, 0.0, 1.0);
    float nightSky = clamp(uEnvNightFactor * (1.0 - daySky), 0.0, 1.0);
    float dayAmbient = uEnvMinAmbient * (0.42 + 0.38 * daySky);
    float nightAmbient = uEnvMinAmbient * (0.18 + 0.32 * nightSky);
    float skyAmbient = mix(nightAmbient, dayAmbient, daySky);
    float skyMix = clamp(sky01 * daySky + sky01 * 0.18 * (1.0 - daySky), 0.0, 1.0);
    float skyLit = mix(skyAmbient, 1.0, skyMix);
    float blockAmbientFloor = clamp(uEnvMinAmbient * 0.04, 0.005, 0.1);
    float blockStrength = mix(0.9, 0.35, daySky);
    float blockLit = mix(blockAmbientFloor, blockStrength, block01);
    float lit = clamp(max(skyLit, blockLit), 0.0, 1.0);
    // Unsettled first meshes use an explicitly marked ambient presentation
    // until the light solver publishes a replacement. Light debug remains raw.
    // Upward faces (grass tops, water surfaces) are almost always open to the
    // sky, so their provisional level follows the daylight instead of the
    // generic 0.42 floor: an unlit ocean tile used to read as a dark navy
    // rectangle next to lit water, then jump when its light published.
    float previewFloor = (vFaceIndex == 4)
        ? mix(0.42, 0.80, daySky)
        : 0.42;
    if (!uUseSurfaceSectionLight && (vLightPreview > 0.5 || uLightPreviewOverride > 0.5) &&
        uEnvLightDebugMode <= 0.5) {
        lit = max(lit, previewFloor);
    } else if (!uUseSurfaceSectionLight && uLightPreviewFade > 0.001 && uEnvLightDebugMode <= 0.5) {
        // The chunk just left the ambient preview: ease from the preview level
        // to the real light instead of snapping (visible light blink).
        // Ease only the dark-floor part: bright meshes were never raised by the
        // preview, so they must not be pulled down to the floor here.
        lit = mix(lit, max(lit, previewFloor), clamp(uLightPreviewFade, 0.0, 1.0));
    }
    FragColor.rgb *= lit;
    if (uEnvLightDebugMode > 0.5) {
        if (uEnvLightDebugMode < 1.5) {
            FragColor.rgb = vec3(sky01, block01, 0.0);
        } else if (uEnvLightDebugMode < 2.5) {
            FragColor.rgb = vec3(sky01);
        } else {
            FragColor.rgb = vec3(block01);
        }
    }
    float precip = clamp(uEnvPrecipIntensity, 0.0, 1.0);
    if (precip > 0.001) {
        float gray = dot(FragColor.rgb, vec3(0.299, 0.587, 0.114));
        FragColor.rgb = mix(FragColor.rgb, vec3(gray, gray, gray * 1.05), precip * 0.12);
        FragColor.rgb = mix(FragColor.rgb, vec3(0.72, 0.78, 0.88), precip * 0.04);
    }
    float wet = clamp(vWetness * uEnvWetness, 0.0, 1.0);
    if (wet > 0.001) {
        vec3 cooler = FragColor.rgb * vec3(0.78, 0.82, 0.9);
        FragColor.rgb = mix(FragColor.rgb, cooler, wet * 0.08);
    }
    // Opt-in fluid forensic marker. Unlike the regular transparent marker,
    // this runs before alpha and opaque-depth discards so a missing surface
    // can be classified without changing the normal render path. M578 uses a
    // single-pass override to remove stencil-shell state from this probe.
    if (uDebugFluidFragmentMarker > 0.5 &&
        uGreedyShaderMode == kGreedyModeColor) {
        bool alpha_cutout_candidate =
            uAlphaCutout != 0 && FragColor.a < 0.1;
        bool depth_guard_candidate = false;
        if (uOpaqueDepthGuard > 0.5 &&
            uOpaqueDepthScreenSize.x > 0.0) {
            vec2 depthUv = gl_FragCoord.xy / uOpaqueDepthScreenSize;
            float opaqueDepth = texture(uOpaqueDepthMap, depthUv).r;
            depth_guard_candidate = behindOpaqueDepth(gl_FragCoord.z, opaqueDepth);
        }
        if (alpha_cutout_candidate && depth_guard_candidate) {
            FragColor = vec4(1.0, 1.0, 0.0, 1.0); // yellow: both guards
        } else if (alpha_cutout_candidate) {
            FragColor = vec4(1.0, 0.0, 0.0, 1.0); // red: alpha cutout
        } else if (depth_guard_candidate) {
            FragColor = vec4(0.0, 0.0, 1.0, 1.0); // blue: opaque depth guard
        } else {
            FragColor = vec4(1.0, 0.0, 1.0, 1.0); // magenta: reaches color pass
        }
#ifdef CUBA_WEST_TRANSPARENT_PACKET
        wtEnd(wtSlot,6u,FragColor);
#endif
#ifdef CUBA_QHD_OWNER
        probeSource = FragColor;
#endif
        return;
    }
    // Water surfaces render through the transparent pass with a tuned
    // alpha: an opaque fluid texture turns the surface (seen from below)
    // and level-step planes into solid navy walls.
#ifdef CUBA_GREEDY_SURFACE_POINT
    // Indexed water has zero UV except for section-corner contact edges.
    // Sample the far side of the edge one cell higher, regardless of which
    // side the camera is on. A missing page cannot prove a roof.
    if (uWaterMaterial != 0 && vUV != vec2(0.0)) {
        highp vec3 roof = mediumPoint + vec3(0.0, 0.5, 0.0);
        highp vec3 from = roof - vec3(vUV.x, 0.0, vUV.y);
        if (uFluidMediumPathMode == 0 || uFluidMediumTag == 0u ||
            !fluidSolidFace(from, roof, vUV.x != 0.0 ? 0 : 2))
            discard;
    }
#endif
    // An air pocket below the lake exposes vertical and downward water
    // faces. From inside the lake, keep the optical path to the rock behind
    // them without painting another sheet of water across the view. Keep the
    // free surface and the narrow contact edge under an overhang. Apply the
    // same test to shell depth and colour so hidden faces own no stencil.
    if (uWaterMaterial != 0 && uUnderwaterFogSubmerged > 0.5 &&
        uCameraColumnFluidIndex == 1.0 && uCameraColumnSurfaceY < 1e8 &&
        vFaceIndex >= 0 && vFaceIndex < 6 && vFaceIndex != 4 &&
        fragmentWorldPos.y < uCameraColumnSurfaceY - 0.125)
        discard;
    FragColor.a *= uFluidAlpha;
    if (uAlphaCutout != 0 && FragColor.a < 0.1) {
#ifdef CUBA_WEST_TRANSPARENT_PACKET
            wtEnd(wtSlot,2u,FragColor);
#endif
        discard;
    }
    if (uGreedyShaderMode == kGreedyModeShellDepth && FragColor.a < uShellAlphaThreshold) {
#ifdef CUBA_WEST_TRANSPARENT_PACKET
            wtEnd(wtSlot,3u,FragColor);
#endif
        discard;
    }
    if (uOpaqueDepthGuard > 0.5 && uGreedyShaderMode != kGreedyModeShellDepth &&
        uOpaqueDepthScreenSize.x > 0.0) {
        vec2 depthUv = gl_FragCoord.xy / uOpaqueDepthScreenSize;
        float opaqueDepth = texture(uOpaqueDepthMap, depthUv).r;
        if (behindOpaqueDepth(gl_FragCoord.z, opaqueDepth)) {
#ifdef CUBA_WEST_TRANSPARENT_PACKET
            wtEnd(wtSlot,5u,FragColor);
#endif
            discard;
        }
    }
    if (uDebugTransparentFragmentMarker > 0.5) {
        FragColor = vec4(1.0, 0.0, 1.0, 1.0);
#ifdef CUBA_WEST_TRANSPARENT_PACKET
        wtEnd(wtSlot,7u,FragColor);
#endif
#ifdef CUBA_QHD_OWNER
        probeSource = FragColor;
#endif
        return;
    }
#ifdef CUBA_WEST_WET_PACKET
    vec4 westBeforeWater = FragColor;
    float westDist=0.0, westMin=0.0, westRamp=0.0, westEffective=0.0, westSky=0.0;
    float westSurface=0.0, westBottom=0.0; uint westIndex=0u;
    bool westEntered=false, westInSpan=false, westUnderSurface=false;
    int westBlock=0, westSurfaceBlock=0, westBottomBlock=0;
#endif
#if !defined(CUBA_WEST_TRANSPARENT_PACKET) && !defined(CUBA_WEST_WET_PACKET) && !defined(CUBA_QHD_FRAGMENT) && !defined(CUBA_QHD_OWNER)
    // The depth/stencil pass has no colour writes. All coverage tests,
    // including the physical light fetch and alpha guards, have run.
    if (uGreedyShaderMode == kGreedyModeShellDepth)
        return;
#endif
    bool frag_underwater = false;
    float underwater_sky_fog = 0.0;
    vec3 underwater_fog_color = uFogColor;
    // Fog takes the colour of the daylit sky or water. Seen from inside a
    // cave, rock that the sky does not reach must fade into the dark instead;
    // terrain beyond the cave mouth keeps the colour.
    float cave_fog_scale =
        mix(1.0, max(smoothstep(0.0, 0.35, sky01), 0.02), uFogEnclosure);

    highp float mediumWet = 0.0, mediumDry = 0.0, mediumFull = 0.0;
    highp uint mediumKind = 0u, mediumVisits = 0u, mediumSignature = 0u;
    bool mediumStartsWet = false;
    bool mediumComplete = false;
    bool mediumPagePending = false;
    bool fluidCanMatter = true;
#if !defined(CUBA_WEST_TRANSPARENT_PACKET) && !defined(CUBA_WEST_WET_PACKET)
    // Above the water a walk without a wet part leaves the colour alone. The
    // packets record the walk itself and need it for every fragment.
    if (uFluidMediumPathMode != 0 && uUnderwaterFogSubmerged <= 0.5)
        fluidCanMatter = rayMayMeetFluid(uCameraPos, mediumPoint);
#endif
    if (uFluidMediumPathMode != 0 && fluidCanMatter) {
        bool submergedFace = uUnderwaterFogSubmerged > 0.5 && vFaceIndex >= 0 && vFaceIndex < 6;
        int faceAxis = !submergedFace ? -1 : (vFaceIndex == 1 || vFaceIndex == 3) ? 0
                     : (vFaceIndex >= 4 ? 1 : 2);
        mediumComplete = traceFluidPixel(uCameraPos, mediumPoint, mediumDx, mediumDy,
                                         faceAxis, mediumWet, mediumDry, mediumFull,
                                         mediumKind, mediumStartsWet, mediumVisits,
                                         mediumSignature, mediumPagePending);
        bool emergedBeforeMissingPage = !mediumComplete && submergedFace &&
            mediumStartsWet && mediumDry > 0.0;
        if ((mediumComplete || emergedBeforeMissingPage) && mediumWet > 0.0 &&
            (vFaceIndex != kCrossFaceIndex || mediumStartsWet)) {
            frag_underwater = true;
            underwater_fog_color = uUnderwaterFogColors[int(mediumKind)] * cave_fog_scale;
            float min_blend = mediumStartsWet ? uUnderwaterFogMinBlend : 0.0;
            float fog_factor = computeUnderwaterFogFactor(
                mediumWet, uUnderwaterFogStart, uUnderwaterFogEnd, min_blend);
            float real_sky_fog = computeDistanceFogFactor(
                mediumFull, uFogStart, uFogEnd, uFogMinBlend, uFogDensity);
#ifdef CUBA_WEST_WET_PACKET
            westEntered = true; westDist = mediumWet; westMin = min_blend;
            westIndex = mediumKind; westRamp = fog_factor; westSky = real_sky_fog;
#endif
            fog_factor *= 1.0 - real_sky_fog;
#ifdef CUBA_WEST_WET_PACKET
            westEffective = fog_factor;
#endif
            underwater_sky_fog = real_sky_fog;
            FragColor.rgb = mix(FragColor.rgb, underwater_fog_color, fog_factor);
        }
    }
    // During page replacement a submerged camera can still use the same
    // validated per-column water surface as the packed rendering path.
    // A finished volume trace (even a dry path) always wins.
    if ((uFluidMediumPathMode == 0 || (mediumPagePending && uUnderwaterFogSubmerged > 0.5)) &&
        uUnderwaterFogEnabled > 0.5 && uFluidSurfaceInvSize.x > 0.0 &&
        (vFaceIndex != kCrossFaceIndex || uUnderwaterFogSubmerged > 0.5)) {
        float sy;
        float bottom_block_y;
        uint fi;
        fluidSurfaceContextAt(fragmentWorldPos.xz, sy, fi, bottom_block_y);
        int block_index_y = blockIndexYFromFace(fragmentWorldPos.y, vFaceIndex);
        int surface_block_y = int(round(sy - 0.5));
        int bottom_block_index_y = int(round(bottom_block_y));
#ifdef CUBA_WEST_WET_PACKET
        westSurface=sy; westBottom=bottom_block_y; westIndex=fi;
        westBlock=block_index_y; westSurfaceBlock=surface_block_y; westBottomBlock=bottom_block_index_y;
#endif
        bool in_fluid_span = false;
        if (uUnderwaterFogSubmerged > 0.5) {
            // Camera submerged: the tint still must not reach fragments above
            // their local water surface (the far shore rises out of the water
            // and was fogged like the underwater middle ground).
            in_fluid_span = fragmentWorldPos.y <= sy + 1.01;
        } else if (bottom_block_index_y < 500 &&
                   block_index_y <= surface_block_y) {
            if (block_index_y + 1 >= bottom_block_index_y) {
                in_fluid_span = true;
            } else if (bottom_block_index_y == surface_block_y) {
                in_fluid_span = true;
            }
        }
        // Submerged camera: fluid surface faces sit exactly at sy (BlockTopY)
        // and need the same tolerance as the in-span check, otherwise the
        // water plane itself stays unfogged while the floor below is fogged.
        bool under_local_surface =
            fragmentWorldPos.y < sy ||
            (uUnderwaterFogSubmerged > 0.5 && fragmentWorldPos.y <= sy + 0.01);
#ifdef CUBA_WEST_WET_PACKET
        westInSpan=in_fluid_span; westUnderSurface=under_local_surface;
#endif
        // A cave roof can be separated from the water by an air gap.
        // While the 3D page is pending, a hard cutoff at the column top
        // leaves the upper part of the same wall abruptly black. Use the
        // wet segment up to the shared surface for the adjoining air cell.
        // A traced dry gap, solid or unknown cell never enters this path.
        bool pendingRoof = mediumPagePending && uUnderwaterFogSubmerged > 0.5 &&
            !under_local_surface && vFaceIndex >= 0 && vFaceIndex < 6 &&
            vFaceIndex != 4 && fi == uint(round(uCameraColumnFluidIndex)) &&
            abs(sy - uCameraColumnSurfaceY) < 0.01 && sy > uCameraPos.y;
        if (in_fluid_span && fi > 0u && sy < 1e8 && (under_local_surface || pendingRoof)) {
            frag_underwater = true;
            underwater_fog_color = uUnderwaterFogColors[int(fi)] * cave_fog_scale;
            float dist = length(fragmentWorldPos - uCameraPos);
            float min_blend = uUnderwaterFogMinBlend;
            if (pendingRoof) {
                dist *= (sy - uCameraPos.y) / (fragmentWorldPos.y - uCameraPos.y);
            }
            if (uUnderwaterFogSubmerged < 0.5) {
                // Camera above the surface: the tint comes from the water
                // thickness along the view ray, not from camera distance.
                // (sy - y)/|view_dir.y| is the exact flat-surface water path;
                // the former 0.25 clamp capped it at 4x depth, leaving far
                // underwater fragments under-fogged (fog strengthened with
                // distance, then weakened — non-monotonic). Keep only the
                // divide-by-zero guard: a horizontal underwater ray has a
                // effectively infinite water path and fogs fully.
                vec3 view_dir = (fragmentWorldPos - uCameraPos) / max(dist, 0.001);
                dist = (sy - fragmentWorldPos.y) / max(abs(view_dir.y), 0.001);
                min_blend = 0.0;
            }
#ifdef CUBA_WEST_WET_PACKET
            westEntered=true; westDist=dist; westMin=min_blend;
#endif
            float fog_factor = computeUnderwaterFogFactor(
                dist, uUnderwaterFogStart, uUnderwaterFogEnd, min_blend);
            // Grazing view rays (distant water) inflate the computed
            // thickness and pinned whole horizon water bodies to the full
            // dark tint. The tint yields to the sky fog with real camera
            // distance: near water keeps its depth color, distant water is
            // washed by the normal distance fog like every other surface.
            float real_sky_fog = computeDistanceFogFactor(
                length(fragmentWorldPos - uCameraPos), uFogStart, uFogEnd,
                uFogMinBlend, uFogDensity);
#ifdef CUBA_WEST_WET_PACKET
            westRamp=fog_factor; westSky=real_sky_fog;
#endif
            fog_factor *= 1.0 - real_sky_fog;
#ifdef CUBA_WEST_WET_PACKET
            westEffective=fog_factor;
#endif
            underwater_sky_fog = real_sky_fog;
            FragColor.rgb = mix(FragColor.rgb, underwater_fog_color, fog_factor);
        }
    }

#ifdef CUBA_WEST_WET_PACKET
    vec4 westAfterWater=FragColor;
#endif
    if (uFogEnabled > 0.5) {
        float dist = length(fragmentWorldPos - uCameraPos);
        float fog_factor = computeDistanceFogFactor(
            dist, uFogStart, uFogEnd, uFogMinBlend, uFogDensity);
        FragColor.rgb = mix(FragColor.rgb, uFogColor, fog_factor);
    } else if (uAirFogEnabled > 0.5) {
        float dist;
        if (uFogHorizontal > 0.5) {
            vec2 delta_xz = fragmentWorldPos.xz - uCameraPos.xz;
            dist = length(delta_xz);
        } else {
            dist = length(fragmentWorldPos - uCameraPos);
        }
        // Underwater fragments already yielded to the air fog by the
        // (1 - real_sky_fog) multiplier above; the air fog then washes them
        // with the SAME factor so fog never falls to zero at distance. The
        // old `!frag_underwater` skip double-zeroed fog: tint*(1-sky) -> 0
        // AND no air fog -> raw seafloor colors far away (non-monotonic).
        float fog_factor = frag_underwater
            ? underwater_sky_fog
            : computeDistanceFogFactor(
                  dist, uFogStart, uFogEnd, uFogMinBlend, uFogDensity);
        FragColor.rgb = mix(FragColor.rgb, uFogColor * cave_fog_scale, fog_factor);
    }
#ifdef CUBA_WEST_WET_PACKET
    if (uWestPacketArm != 0 && ivec2(gl_FragCoord.xy) == uWestPacketPixel &&
        gl_PrimitiveID == uWestPacketPrimitive) {
        uint invocation=atomicAdd(westWords[0],1u);
        if (invocation==0u) {
            westWords[1]=0x57535431u; westWords[2]=uint(gl_PrimitiveID);
            westFloat(3u,gl_FragCoord.x); westFloat(4u,gl_FragCoord.y);
            westFloat(5u,gl_FragCoord.z); westFloat(6u,gl_FragCoord.w);
            westFloat(7u,vWorldPos.x); westFloat(8u,vWorldPos.y); westFloat(9u,vWorldPos.z);
            westFloat(10u,length(vWorldPos-uCameraPos)); westFloat(11u,westDist);
            westFloat(12u,westMin); westFloat(13u,westRamp); westFloat(14u,westEffective); westFloat(15u,westSky);
            westWords[16]=westIndex; westFloat(17u,westSurface); westFloat(18u,westBottom);
            westFloat(19u,uUnderwaterFogSubmerged); westWords[20]=uint(westEntered);
            for (uint i=0u;i<4u;++i) {
                westFloat(24u+i,westBeforeWater[i]); westFloat(28u+i,westAfterWater[i]); westFloat(32u+i,FragColor[i]);
            }
            westFloat(36u,underwater_fog_color.r); westFloat(37u,underwater_fog_color.g); westFloat(38u,underwater_fog_color.b);
            westWords[39]=uint(frag_underwater);
            westWords[64]=uint(westBlock); westWords[65]=uint(westSurfaceBlock); westWords[66]=uint(westBottomBlock);
            westWords[67]=uint(westInSpan); westWords[68]=uint(westUnderSurface);
            westFloat(69u,vUV.x); westFloat(70u,vUV.y); westWords[71]=uint(vFaceIndex);
            westWords[72] = uFluidMediumPathMode == 0 ? 0u : (mediumComplete ? 2u : 1u);
            westFloat(73u,mediumWet); westFloat(74u,mediumDry); westFloat(75u,mediumFull);
            westWords[76] = mediumKind; westWords[77] = mediumStartsWet ? 1u : 0u;
            westWords[78] = mediumVisits; westWords[79] = mediumSignature;
            westWords[80] = mediumComplete ? uFluidMediumTag : 0u;
#ifdef CUBA_GREEDY_SURFACE_POINT
            westWords[91] = 0x53504631u;
            westWords[92] = surfacePointPath;
            westFloat(93u, fragmentWorldPos.x);
            westFloat(94u, fragmentWorldPos.y);
            westFloat(95u, fragmentWorldPos.z);
            westWords[96] = uint(int(vGreedySourcePlane.x));
            westFloat(97u, vGreedySourcePlane.y);
#endif
#ifdef CUBA_WEST_WET_PROJECTION_WITNESS
            westWords[81] = 0x50524A31u;
            highp vec3 relativeWorld = uCameraPos + vWestRelativePosition;
            for (int axis = 0; axis < 3; ++axis) {
                westFloat(uint(82 + axis), vWestRelativePosition[axis]);
                westFloat(uint(85 + axis), vWestSourceWeights[axis]);
                westFloat(uint(88 + axis), relativeWorld[axis]);
            }
#endif
        }
    }
#endif
#ifdef CUBA_WEST_TRANSPARENT_PACKET
    wtEnd(wtSlot,8u,FragColor);
#endif
#ifdef CUBA_QHD_FRAGMENT
#ifdef CUBA_QHD_OWNER
    probeSource = FragColor;
#endif
    if (uProbeRows > 0) recordProbeFragment(fragmentWorldPos, probeLightCode);
#endif
}
