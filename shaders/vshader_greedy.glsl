#version 330 core

#ifdef CUBA_WEST_WET_PACKET
layout(std430, binding = 0) buffer WestWetPacketWords { uint westWords[128]; };
uniform int uWestPacketArm;
uniform ivec2 uWestPacketPixel;
uniform int uWestPacketPrimitive;
uniform ivec3 uWestPacketVertices;
void westFloat(uint at, float x) { westWords[at] = floatBitsToUint(x); }
#endif


layout (location = 0) in vec3 aPos;
layout (location = 1) in float aFaceIndex;
layout (location = 2) in vec2 aUV;
layout (location = 3) in float aSkyLight;
layout (location = 4) in float aBlockLight;
layout (location = 5) in float aWetness;
layout (location = 6) in float aLightPreview;

layout (location = 7) in highp uvec4 aSurfaceRenderLightHandle;
flat out highp uvec4 vSurfaceRenderLightHandle;

out highp vec3 vWorldPos;
#ifdef CUBA_GREEDY_SURFACE_POINT
flat out highp vec2 vGreedySourcePlane;
#endif
#ifdef CUBA_WEST_WET_PROJECTION_WITNESS
uniform vec3 uCameraPos;
smooth out highp vec3 vWestRelativePosition;
smooth out highp vec3 vWestSourceWeights;
#endif
flat out vec3 vInstanceCell;
out vec2 vUV;
flat out int vFaceIndex;
out float vSkyLight;
out float vBlockLight;
out float vWetness;
flat out float vLightPreview;

uniform mat4 mvp_matrix;

#ifdef CUBA_QHD_FRAGMENT
flat out uint vProbeVertex;
#endif
void main()
{
#ifdef CUBA_QHD_FRAGMENT
    vProbeVertex = uint(gl_VertexID);
#endif
    gl_Position = mvp_matrix * vec4(aPos, 1.0);
    vWorldPos = aPos;
#ifdef CUBA_WEST_WET_PROJECTION_WITNESS
    vWestRelativePosition = aPos - uCameraPos;
    vWestSourceWeights = vec3(0.0);
#endif
    vSurfaceRenderLightHandle = aSurfaceRenderLightHandle;
    vInstanceCell = floor(aPos + vec3(0.50001));
    vUV = aUV;
    vFaceIndex = int(aFaceIndex + 0.5);
#ifdef CUBA_GREEDY_SURFACE_POINT
    // Stock GreedyMeshEmitter has a constant source-axis coordinate for
    // each indexed face, including lowered fluid tops. Crosses are generic.
    int axis = (vFaceIndex == 1 || vFaceIndex == 3) ? 0
             : ((vFaceIndex == 4 || vFaceIndex == 5) ? 1
             : ((vFaceIndex == 0 || vFaceIndex == 2) ? 2 : -1));
    vGreedySourcePlane = vec2(float(axis), axis < 0 ? 0.0 : aPos[axis]);
#endif
    vSkyLight = aSkyLight;
    vBlockLight = aBlockLight;
    vWetness = aWetness;
    vLightPreview = aLightPreview;
#ifdef CUBA_WEST_WET_PACKET
    if (uWestPacketArm != 0) {
        for (int slot = 0; slot < 3; ++slot) {
            if (gl_VertexID == uWestPacketVertices[slot]) {
#ifdef CUBA_WEST_WET_PROJECTION_WITNESS
                vWestSourceWeights[slot] = 1.0;
#endif
                uint at = uint(40 + slot * 8);
                if (atomicCompSwap(westWords[at], 0u, 1u) == 0u) {
                    westFloat(at+1u, gl_Position.x); westFloat(at+2u, gl_Position.y);
                    westFloat(at+3u, gl_Position.z); westFloat(at+4u, gl_Position.w);
                    westFloat(at+5u, aPos.x); westFloat(at+6u, aPos.y); westFloat(at+7u, aPos.z);
                }
            }
        }
    }
#endif
}
