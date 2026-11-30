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
flat out vec3 vInstanceCell;
out vec2 vUV;
flat out int vFaceIndex;
out float vSkyLight;
out float vBlockLight;
out float vWetness;
flat out float vLightPreview;

uniform mat4 mvp_matrix;

void main()
{
    gl_Position = mvp_matrix * vec4(aPos, 1.0);
    vWorldPos = aPos;
    vSurfaceRenderLightHandle = aSurfaceRenderLightHandle;
    vInstanceCell = floor(aPos + vec3(0.50001));
    vUV = aUV;
    vFaceIndex = int(aFaceIndex + 0.5);
    vSkyLight = aSkyLight;
    vBlockLight = aBlockLight;
    vWetness = aWetness;
    vLightPreview = aLightPreview;
#ifdef CUBA_WEST_WET_PACKET
    if (uWestPacketArm != 0) {
        for (int slot = 0; slot < 3; ++slot) {
            if (gl_VertexID == uWestPacketVertices[slot]) {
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
