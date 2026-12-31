#version 300 es
precision mediump float;
precision highp int;
in highp vec3 vWorldPos;
flat in vec3 vInstanceCell;
in vec2 vUV;
flat in int vFaceIndex;
in float vSkyLight;
in float vBlockLight;
in float vWetness;

out vec4 FragColor;

/* CUBATARIUM_SECTION_LIGHT_INTERFACE */
uniform bool uUseSurfaceSectionLight;
uniform bool uUseSurfaceSectionLightDrawTable;
flat in highp uvec4 vSurfaceRenderLightHandle;
uniform highp uvec4 uSurfaceSectionLightHandle;

uniform sampler2D texture0;
uniform int uAnimFrame;
uniform int uAnimFrameCount;
uniform int uAlphaCutout;
// File loading initializes uFluidAlpha to1 before publication on both backends.
uniform float uFluidAlpha;
uniform float uTextureVariation;
uniform int uMaterialSeed;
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

uniform highp sampler2D uOpaqueDepthMap;
uniform float uOpaqueDepthGuard;
uniform vec2 uOpaqueDepthScreenSize;
uniform highp float uOpaqueDepthBias; // blocks along the view axis
uniform highp vec4 uOpaqueDepthProjection;
uniform float uDebugTransparentFragmentMarker;
uniform float uDebugFluidFragmentMarker;

const int kCrossFaceIndex = 127;

#include "common/fluid_surface.glsl"
#include "common/fog_air.glsl"
#include "common/material_var.glsl"

void main()
{
    ivec2 rawAtlasSize = textureSize(texture0, 0);
    vec2 atlasSize = vec2(max(rawAtlasSize.x, 1), max(rawAtlasSize.y, 1));
    vec2 uv;
    if (vFaceIndex == kCrossFaceIndex) {
        uv = crossAtlasUVWithSize(vUV, atlasSize);
    } else {
        uv = atlasUVFromWorldPosWithSize(vFaceIndex, vWorldPos, atlasSize);
    }
    if (uAnimFrameCount > 1) {
        float frameH = 1.0 / float(uAnimFrameCount);
        uv.y = uv.y * frameH + float(uAnimFrame) * frameH;
    }
    FragColor = texture(texture0, uv);
    if (uDebugFluidFragmentMarker <= 0.5) {
        if (uAlphaCutout != 0 && FragColor.a * uFluidAlpha < 0.1) {
            discard;
        }
        if (uGreedyShaderMode == kGreedyModeShellDepth &&
            FragColor.a * uFluidAlpha < uShellAlphaThreshold) {
            discard;
        }
        if (uOpaqueDepthGuard > 0.5 && uGreedyShaderMode != kGreedyModeShellDepth &&
            uOpaqueDepthScreenSize.x > 0.0) {
            vec2 depthUv = gl_FragCoord.xy / uOpaqueDepthScreenSize;
            highp float opaqueDepth = texture(uOpaqueDepthMap, depthUv).r;
            if (behindOpaqueDepth(gl_FragCoord.z, opaqueDepth)) {
                discard;
            }
        }
    }
    float sky01 = clamp(vSkyLight, 0.0, 1.0);
    float block01 = clamp(vBlockLight, 0.0, 1.0);
    if (uUseSurfaceSectionLight) {
        highp uint physicalLight;
        if (!sectionLightSurfaceFetch(
                uUseSurfaceSectionLightDrawTable ? vSurfaceRenderLightHandle : uSurfaceSectionLightHandle, vWorldPos,
                                      vFaceIndex, physicalLight)) discard;
        sky01 = float(physicalLight & 15u) / 15.0;
        block01 = float((physicalLight >> 4u) & 15u) / 15.0;
    }
    if (uGreedyShaderMode == kGreedyModeShellDepth) {
        return;
    }
    if (vFaceIndex != kCrossFaceIndex && uTextureVariation > 0.001) {
        vec2 materialPlane = materialPlanePosition(vFaceIndex, vWorldPos);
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
            vec3 dCam = vWorldPos - uCameraPos;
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
    float envFogMultiplier = uEnvFogMultiplier;
    float envSkyLightScale = uEnvSkyLightScale;
    float envPrecipIntensity = uEnvPrecipIntensity;
    float envWetness = uEnvWetness;
    if (uUseRegionalWeatherMap != 0) {
        highp vec2 rwUv = (vWorldPos.xz / 16.0 - uRegionalWeatherOriginChunk) *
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
    }
    float wet = clamp(vWetness * envWetness, 0.0, 1.0);
    if (wet > 0.001) {
        vec3 cooler = FragColor.rgb * vec3(0.78, 0.82, 0.9);
        FragColor.rgb = mix(FragColor.rgb, cooler, wet * 0.08);
    }
    // Keep the opt-in desktop/GLES fluid discard probe behavior aligned.
    if (uDebugFluidFragmentMarker > 0.5 &&
        uGreedyShaderMode == kGreedyModeColor) {
        bool alpha_cutout_candidate =
            uAlphaCutout != 0 && FragColor.a < 0.1;
        bool depth_guard_candidate = false;
        if (uOpaqueDepthGuard > 0.5 &&
            uOpaqueDepthScreenSize.x > 0.0) {
            vec2 depthUv = gl_FragCoord.xy / uOpaqueDepthScreenSize;
            highp float opaqueDepth = texture(uOpaqueDepthMap, depthUv).r;
            depth_guard_candidate = behindOpaqueDepth(gl_FragCoord.z, opaqueDepth);
        }
        if (alpha_cutout_candidate && depth_guard_candidate) {
            FragColor = vec4(1.0, 1.0, 0.0, 1.0);
        } else if (alpha_cutout_candidate) {
            FragColor = vec4(1.0, 0.0, 0.0, 1.0);
        } else if (depth_guard_candidate) {
            FragColor = vec4(0.0, 0.0, 1.0, 1.0);
        } else {
            FragColor = vec4(1.0, 0.0, 1.0, 1.0);
        }
        return;
    }
    // Water surfaces render through the transparent pass with a tuned
    // alpha (see desktop fshader_greedy.glsl).
    FragColor.a *= uFluidAlpha;
    if (uAlphaCutout != 0 && FragColor.a < 0.1) {
        discard;
    }
    if (uGreedyShaderMode == kGreedyModeShellDepth && FragColor.a < uShellAlphaThreshold) {
        discard;
    }
    if (uOpaqueDepthGuard > 0.5 && uGreedyShaderMode != kGreedyModeShellDepth &&
        uOpaqueDepthScreenSize.x > 0.0) {
        vec2 depthUv = gl_FragCoord.xy / uOpaqueDepthScreenSize;
        highp float opaqueDepth = texture(uOpaqueDepthMap, depthUv).r;
        if (behindOpaqueDepth(gl_FragCoord.z, opaqueDepth)) {
            discard;
        }
    }
    if (uDebugTransparentFragmentMarker > 0.5) {
        FragColor = vec4(1.0, 0.0, 1.0, 1.0);
        return;
    }
    bool frag_underwater = false;
    float underwater_sky_fog = 0.0;
    vec3 underwater_fog_color = uFogColor;

    if (uUnderwaterFogEnabled > 0.5 && uFluidSurfaceInvSize.x > 0.0 &&
        (vFaceIndex != kCrossFaceIndex || uUnderwaterFogSubmerged > 0.5)) {
        float sy;
        float bottom_block_y;
        uint fi;
        fluidSurfaceContextAt(vWorldPos.xz, sy, fi, bottom_block_y);
        int block_index_y = blockIndexYFromFace(vWorldPos.y, vFaceIndex);
        int surface_block_y = int(round(sy - 0.5));
        int bottom_block_index_y = int(round(bottom_block_y));
        bool in_fluid_span = false;
        if (uUnderwaterFogSubmerged > 0.5) {
            // Camera submerged: the tint still must not reach fragments above
            // their local water surface (the far shore rises out of the water
            // and was fogged like the underwater middle ground).
            in_fluid_span = vWorldPos.y <= sy + 1.01;
        } else if (bottom_block_index_y < 500 &&
                   block_index_y <= surface_block_y) {
            if (block_index_y + 1 >= bottom_block_index_y) {
                in_fluid_span = true;
            } else if (bottom_block_index_y == surface_block_y) {
                in_fluid_span = true;
            }
        }
        // Submerged camera: fluid surface faces sit exactly at sy (BlockTopY)
        // and need the same tolerance, otherwise the water plane itself stays
        // unfogged while the floor below is fogged (desktop parity).
        bool under_local_surface =
            vWorldPos.y < sy ||
            (uUnderwaterFogSubmerged > 0.5 && vWorldPos.y <= sy + 0.01);
        if (in_fluid_span && fi > 0u && sy < 1e8 && under_local_surface) {
            frag_underwater = true;
            underwater_fog_color = uUnderwaterFogColors[int(fi)];
            float dist = length(vWorldPos - uCameraPos);
            float min_blend = uUnderwaterFogMinBlend;
            if (uUnderwaterFogSubmerged < 0.5) {
                // Camera above the surface: the tint comes from the water
                // thickness along the view ray, not from camera distance.
                // (sy - y)/|view_dir.y| is the exact flat-surface water path;
                // the former 0.25 clamp capped it at 4x depth, leaving far
                // underwater fragments under-fogged (fog strengthened with
                // distance, then weakened — non-monotonic). Keep only the
                // divide-by-zero guard: a horizontal underwater ray has a
                // effectively infinite water path and fogs fully.
                vec3 view_dir = (vWorldPos - uCameraPos) / max(dist, 0.001);
                dist = (sy - vWorldPos.y) / max(abs(view_dir.y), 0.001);
                min_blend = 0.0;
            }
            float fog_factor = computeUnderwaterFogFactor(
                dist, uUnderwaterFogStart, uUnderwaterFogEnd, min_blend);
            // Grazing rays inflate the computed thickness (see desktop
            // shader): the tint yields to the sky fog with real distance.
            float real_sky_fog = computeDistanceFogFactorWithMultiplier(
                length(vWorldPos - uCameraPos), uFogStart, uFogEnd,
                uFogMinBlend, uFogDensity, envFogMultiplier);
            fog_factor *= 1.0 - real_sky_fog;
            underwater_sky_fog = real_sky_fog;
            FragColor.rgb = mix(FragColor.rgb, underwater_fog_color, fog_factor);
        }
    }

    if (uFogEnabled > 0.5) {
        float dist = length(vWorldPos - uCameraPos);
        float fog_factor = computeDistanceFogFactorWithMultiplier(
            dist, uFogStart, uFogEnd, uFogMinBlend, uFogDensity,
            envFogMultiplier);
        FragColor.rgb = mix(FragColor.rgb, uFogColor, fog_factor);
    } else if (uAirFogEnabled > 0.5) {
        float dist;
        if (uFogHorizontal > 0.5) {
            vec2 delta_xz = vWorldPos.xz - uCameraPos.xz;
            dist = length(delta_xz);
        } else {
            dist = length(vWorldPos - uCameraPos);
        }
        // Underwater fragments yielded to the air fog by (1 - real_sky_fog)
        // above; the air fog washes them with the SAME factor so fog never
        // falls to zero at distance (desktop parity).
        float fog_factor = frag_underwater
            ? underwater_sky_fog
            : computeDistanceFogFactorWithMultiplier(
                  dist, uFogStart, uFogEnd, uFogMinBlend, uFogDensity,
                  envFogMultiplier);
        FragColor.rgb = mix(FragColor.rgb, uFogColor, fog_factor);
    }
}

