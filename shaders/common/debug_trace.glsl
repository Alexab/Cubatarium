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

