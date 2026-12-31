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
uniform int uUseRegionalWeatherMap;
uniform sampler2D uRegionalWeatherMap;
uniform highp vec2 uRegionalWeatherOriginChunk;
uniform highp vec2 uRegionalWeatherInvSize;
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

#include "common/fluid_surface.glsl"
#include "common/fluid_medium_trace.glsl"
#include "common/fog_air.glsl"
#include "common/material_var.glsl"
#include "common/debug_trace.glsl"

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

void main()
{
#ifdef CUBA_GREEDY_SURFACE_POINT
    uint surfacePointPath;
    highp vec3 fragmentWorldPos = resolveGreedySurfacePoint(surfacePointPath);
#else
    highp vec3 fragmentWorldPos = vWorldPos;
#endif
    // Derivatives must be taken in uniform control flow before any discard.
    highp vec3 mediumPoint = fluidRayEndpoint(fragmentWorldPos);
    highp vec3 mediumDx = vec3(0.0);
    highp vec3 mediumDy = vec3(0.0);
    if (uFluidMediumPathMode != 0 && uUnderwaterFogSubmerged > 0.5) {
        mediumDx = dFdx(mediumPoint);
        mediumDy = dFdy(mediumPoint);
    }
    ivec2 rawAtlasSize = textureSize(texture0, 0);
    vec2 atlasSize = vec2(max(rawAtlasSize.x, 1), max(rawAtlasSize.y, 1));
    vec2 uv;
    if (vFaceIndex == kCrossFaceIndex) {
        uv = crossAtlasUVWithSize(vUV, atlasSize);
    } else {
        uv = atlasUVFromWorldPosWithSize(vFaceIndex, fragmentWorldPos, atlasSize);
    }
    if (uAnimFrameCount > 1) {
        float frameH = 1.0 / float(uAnimFrameCount);
        uv.y = uv.y * frameH + float(uAnimFrame) * frameH;
    }
    FragColor = texture(texture0, uv);
#if !defined(CUBA_WEST_TRANSPARENT_PACKET) && !defined(CUBA_WEST_WET_PACKET) && !defined(CUBA_QHD_FRAGMENT) && !defined(CUBA_QHD_OWNER)
    // Early coverage/discard fast-path: skip RGB-only procedural noise and
    // lighting on discarded cutout/depth-guarded fragments and shell-depth.
    if (uDebugFluidFragmentMarker <= 0.5) {
        if (uAlphaCutout != 0 && FragColor.a * uFluidAlpha < 0.1) {
            discard;
        }
        if (uGreedyShaderMode == kGreedyModeShellDepth &&
            FragColor.a * uFluidAlpha < uShellAlphaThreshold) {
            discard;
        }
#ifdef CUBA_GREEDY_SURFACE_POINT
        if (uWaterMaterial != 0 && vUV != vec2(0.0)) {
            highp vec3 roof = mediumPoint + vec3(0.0, 0.5, 0.0);
            highp vec3 from = roof - vec3(vUV.x, 0.0, vUV.y);
            if (uFluidMediumPathMode == 0 || uFluidMediumTag == 0u ||
                !fluidSolidFace(from, roof, vUV.x != 0.0 ? 0 : 2))
                discard;
        }
#endif
        if (uWaterMaterial != 0 && uUnderwaterFogSubmerged > 0.5 &&
            uCameraColumnFluidIndex == 1.0 && uCameraColumnSurfaceY < 1e8 &&
            vFaceIndex >= 0 && vFaceIndex < 6 && vFaceIndex != 4 &&
            fragmentWorldPos.y < uCameraColumnSurfaceY - 0.125) {
            discard;
        }
        if (uOpaqueDepthGuard > 0.5 && uGreedyShaderMode != kGreedyModeShellDepth &&
            uOpaqueDepthScreenSize.x > 0.0) {
            vec2 depthUv = gl_FragCoord.xy / uOpaqueDepthScreenSize;
            float opaqueDepth = texture(uOpaqueDepthMap, depthUv).r;
            if (behindOpaqueDepth(gl_FragCoord.z, opaqueDepth)) {
                discard;
            }
        }
    }
#endif
    float sky01 = clamp(vSkyLight, 0.0, 1.0);
    float block01 = clamp(vBlockLight, 0.0, 1.0);
#ifdef CUBA_QHD_FRAGMENT
    uint probeLightCode = 0u;
#endif
#ifdef CUBA_WEST_TRANSPARENT_PACKET
    if (vFaceIndex != kCrossFaceIndex && uTextureVariation > 0.001) {
        vec2 materialPlane = materialPlanePosition(vFaceIndex, fragmentWorldPos);
        float variation = clamp(uTextureVariation, 0.0, 1.0);
        bool waterSurface = variation >= 0.34 && variation <= 0.40;
        if (waterSurface) {
            vec2 waterZW = materialVariationWater(materialPlane);
            float waterLight = waterSurfaceLightWithSize(materialPlane, atlasSize);
            FragColor.rgb *= waterLight;
            vec2 glintPlane = vec2(
                materialPlane.x * 0.86 - materialPlane.y * 0.51,
                materialPlane.x * 0.51 + materialPlane.y * 0.86
            );
            float glintField = materialNoise(
                glintPlane * 2.65 + vec2(17.8, 9.3)
                + (waterZW - 0.5) * 0.44
                + vec2(sin(uMaterialTimePhase * 18.8495559),
                       cos(uMaterialTimePhase * 12.5663706)) * 0.8
            );
            float glint = smoothstep(0.80, 0.97, glintField);
            FragColor.rgb = mix(FragColor.rgb, vec3(0.30, 0.66, 0.91), glint * 0.26);
        } else {
            vec3 landXZW = materialVariationLand(materialPlane);
            float spatialTone = mix(landXZW.x, landXZW.z, 0.26);
            float fineTone = materialNoise(
                materialPlane * 7.5 + vec2(13.1, 5.7)
                + (landXZW.yz - 0.5) * 0.68
            );
            bool naturalSurface = variation >= 0.75;
            spatialTone = mix(spatialTone, fineTone, naturalSurface ? 0.36 : 0.72);
            float fineGrain = naturalSurface
                ? worldGrainNoiseWithSize(materialPlane, atlasSize)
                : materialNoise(materialPlane * 15.0 + vec2(7.3, 29.1));
            float broadAmplitude = (naturalSurface ? 0.20 : 0.30) * variation;
            float grainAmplitude = (naturalSurface ? 0.22 : 0.18) * variation;
            FragColor.rgb *= 1.0 + (spatialTone - 0.5) * broadAmplitude
                             + (fineGrain - 0.5) * grainAmplitude;
        }
    }
    uint wtSlot=wtBegin(fragmentWorldPos,uv,FragColor);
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
#if !defined(CUBA_WEST_TRANSPARENT_PACKET) && !defined(CUBA_WEST_WET_PACKET) && !defined(CUBA_QHD_FRAGMENT) && !defined(CUBA_QHD_OWNER)
    if (uGreedyShaderMode == kGreedyModeShellDepth) {
        return;
    }
#endif
#ifndef CUBA_WEST_TRANSPARENT_PACKET
    if (vFaceIndex != kCrossFaceIndex && uTextureVariation > 0.001) {
        vec2 materialPlane = materialPlanePosition(vFaceIndex, fragmentWorldPos);
        float variation = clamp(uTextureVariation, 0.0, 1.0);
        bool waterSurface = variation >= 0.34 && variation <= 0.40;
        if (waterSurface) {
            vec2 waterZW = materialVariationWater(materialPlane);
            float waterLight = waterSurfaceLightWithSize(materialPlane, atlasSize);
            FragColor.rgb *= waterLight;
            vec2 glintPlane = vec2(
                materialPlane.x * 0.86 - materialPlane.y * 0.51,
                materialPlane.x * 0.51 + materialPlane.y * 0.86
            );
            float glintField = materialNoise(
                glintPlane * 2.65 + vec2(17.8, 9.3)
                + (waterZW - 0.5) * 0.44
                + vec2(sin(uMaterialTimePhase * 18.8495559),
                       cos(uMaterialTimePhase * 12.5663706)) * 0.8
            );
            float glint = smoothstep(0.80, 0.97, glintField);
            FragColor.rgb = mix(FragColor.rgb, vec3(0.30, 0.66, 0.91), glint * 0.26);
        } else {
            vec3 dCam = fragmentWorldPos - uCameraPos;
            float distSq = dot(dCam, dCam);
            bool naturalSurface = variation >= 0.75;
            float fineWeight = 1.0 - smoothstep(1600.0, 3600.0, distSq);
            float grainWeight = 1.0 - smoothstep(1024.0, 2500.0, distSq);
            float spatialTone;
            if (fineWeight > 0.001) {
                vec3 landXZW = materialVariationLand(materialPlane);
                spatialTone = mix(landXZW.x, landXZW.z, 0.26);
                float fineTone = materialNoise(
                    materialPlane * 7.5 + vec2(13.1, 5.7)
                    + (landXZW.yz - 0.5) * 0.68
                );
                spatialTone = mix(spatialTone, mix(0.5, fineTone, fineWeight),
                                  naturalSurface ? 0.36 : 0.72);
            } else {
                float coarseA = materialNoise(materialPlane * 0.16 + vec2(13.7, 3.1));
                float coarseB = materialNoise(materialPlane * 0.43 + vec2(18.4, 7.7));
                spatialTone = mix(mix(coarseA, coarseB, 0.26), 0.5,
                                  naturalSurface ? 0.36 : 0.72);
            }
            float fineGrain = 0.5;
            if (grainWeight > 0.001) {
                float rawGrain = naturalSurface
                    ? worldGrainNoiseWithSize(materialPlane, atlasSize)
                    : materialNoise(materialPlane * 15.0 + vec2(7.3, 29.1));
                fineGrain = mix(0.5, rawGrain, grainWeight);
            }
            float broadAmplitude = (naturalSurface ? 0.20 : 0.30) * variation;
            float grainAmplitude = (naturalSurface ? 0.22 : 0.18) * variation;
            FragColor.rgb *= 1.0 + (spatialTone - 0.5) * broadAmplitude
                             + (fineGrain - 0.5) * grainAmplitude;
        }
    }
#endif
    float envFogMultiplier = uEnvFogMultiplier;
    float envSkyLightScale = uEnvSkyLightScale;
    float envPrecipIntensity = uEnvPrecipIntensity;
    float envWetness = uEnvWetness;
    if (uUseRegionalWeatherMap != 0) {
        highp vec2 rwUv = (fragmentWorldPos.xz / 16.0 - uRegionalWeatherOriginChunk) *
                          uRegionalWeatherInvSize;
        vec4 rw = texture(uRegionalWeatherMap, rwUv);
        envFogMultiplier = rw.r * 3.0;
        envSkyLightScale = rw.g;
        envPrecipIntensity = rw.b;
        envWetness = rw.a;
    }
    float daySky = clamp(uEnvDayFactor * envSkyLightScale, 0.0, 1.0);
    float nightSky = clamp(uEnvNightFactor * (1.0 - daySky), 0.0, 1.0);
    float dayAmbient = uEnvMinAmbient * (0.42 + 0.38 * daySky);
    float nightAmbient = uEnvMinAmbient * (0.18 + 0.32 * nightSky);
    float skyAmbient = mix(nightAmbient, dayAmbient, daySky);
    float skyMix = clamp(sky01 * daySky + sky01 * 0.18 * (1.0 - daySky), 0.0, 1.0);
    float skyLit = mix(skyAmbient, 1.0, skyMix);
    float blockAmbientFloor = clamp(uEnvMinAmbient * 0.04, 0.005, 0.1);
    float blockStrength = mix(0.9, 0.35, daySky * sky01);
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
    float precip = clamp(envPrecipIntensity, 0.0, 1.0);
    if (precip > 0.001) {
        float gray = dot(FragColor.rgb, vec3(0.299, 0.587, 0.114));
        FragColor.rgb = mix(FragColor.rgb, vec3(gray, gray, gray * 1.05), precip * 0.12);
        FragColor.rgb = mix(FragColor.rgb, vec3(0.72, 0.78, 0.88), precip * 0.04);
    }
    float wet = clamp(vWetness * envWetness, 0.0, 1.0);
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
        fluidCanMatter = fluidMediumSegmentCanBeWet(uCameraPos, mediumPoint) &&
                         rayMayMeetFluid(uCameraPos, mediumPoint);
#endif
    if (uFluidMediumPathMode != 0 && fluidCanMatter) {
        bool submergedFace = uUnderwaterFogSubmerged > 0.5 && vFaceIndex >= 0 && vFaceIndex < 6;
        int faceAxis = !submergedFace ? -1 : (vFaceIndex == 1 || vFaceIndex == 3) ? 0
                     : (vFaceIndex >= 4 ? 1 : 2);
        if (submergedFace) {
            mediumComplete = traceFluidPixel(uCameraPos, mediumPoint, mediumDx, mediumDy,
                                             faceAxis, mediumWet, mediumDry, mediumFull,
                                             mediumKind, mediumStartsWet, mediumVisits,
                                             mediumSignature, mediumPagePending);
        } else {
            bool mediumBlocked;
            highp ivec3 mediumBlocker;
            mediumComplete = traceFluidMedium(uCameraPos, mediumPoint,
                                              mediumWet, mediumDry, mediumFull,
                                              mediumKind, mediumStartsWet, mediumVisits,
                                              mediumSignature, mediumPagePending,
                                              mediumBlocked, mediumBlocker);
        }
        bool emergedBeforeMissingPage = !mediumComplete && submergedFace &&
            mediumStartsWet && mediumDry > 0.0;
        if ((mediumComplete || emergedBeforeMissingPage) && mediumWet > 0.0 &&
            (vFaceIndex != kCrossFaceIndex || mediumStartsWet)) {
            frag_underwater = true;
            underwater_fog_color = uUnderwaterFogColors[int(mediumKind)] * cave_fog_scale;
            float min_blend = mediumStartsWet ? uUnderwaterFogMinBlend : 0.0;
            float fog_factor = computeUnderwaterFogFactor(
                mediumWet, uUnderwaterFogStart, uUnderwaterFogEnd, min_blend);
            float real_sky_fog = computeDistanceFogFactorWithMultiplier(
                mediumFull, uFogStart, uFogEnd, uFogMinBlend, uFogDensity,
                envFogMultiplier);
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
            float real_sky_fog = computeDistanceFogFactorWithMultiplier(
                length(fragmentWorldPos - uCameraPos), uFogStart, uFogEnd,
                uFogMinBlend, uFogDensity, envFogMultiplier);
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
        float fog_factor = computeDistanceFogFactorWithMultiplier(
            dist, uFogStart, uFogEnd, uFogMinBlend, uFogDensity,
            envFogMultiplier);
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
            : computeDistanceFogFactorWithMultiplier(
                  dist, uFogStart, uFogEnd, uFogMinBlend, uFogDensity,
                  envFogMultiplier);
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
