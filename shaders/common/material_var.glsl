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

uvec4 hashMix32x4(uvec4 value)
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

vec2 atlasUVFromWorldPosWithSize(int faceIndex, vec3 worldPos, vec2 atlasSize)
{
    const float kCubeShift = 1.0 / 6.0;
    float u0 = float(faceIndex) * kCubeShift;
    float u1 = float(faceIndex + 1) * kCubeShift;
    vec2 inset = 0.5 / atlasSize;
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
    bool canTransformTile = uTextureVariation >= 0.75 ||
                            (uTextureVariation >= 0.45 && faceIndex >= 4);
    bool directionalPhaseOnly = uTextureVariation >= 0.45 &&
                                 uTextureVariation < 0.75 && faceIndex < 4;
    if (canTransformTile || directionalPhaseOnly) {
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
        vec2 tileResolution = atlasSize;
        tileResolution.x /= 6.0;
        tileResolution.y /= max(1.0, float(uAnimFrameCount));
        vec2 offsetRandom = vec2(
            hashUnit(hashMix32(seed ^ 0x63d83595u)),
            hashUnit(hashMix32(seed ^ 0xb5297a4du))
        );
        if (directionalPhaseOnly && uTextureVariation < 0.52) {
            offsetRandom.y = 0.0;
        }
        vec2 offset = floor(offsetRandom * tileResolution * clamp(uTextureVariation, 0.0, 1.0)) / tileResolution;
        randomizedTile = fract(randomizedTile + offset);
        vec2 edgeTexels = min(localTile, vec2(1.0) - localTile) * tileResolution;
        float edgeDistanceTexels = min(edgeTexels.x, edgeTexels.y);
        float transformWeight = step(1.0, edgeDistanceTexels);
        tile = mix(seamlessTile, randomizedTile, transformWeight);
    }
    float v0 = faceIndex < 4 ? 1.0 : 0.0;
    float v1 = faceIndex < 4 ? 0.0 : 1.0;
    return vec2(insetMix(u0, u1, tile.x, inset.x),
                insetMix(v0, v1, tile.y, inset.y));
}

vec2 atlasUVFromWorldPos(int faceIndex, vec3 worldPos)
{
    ivec2 rawSize = textureSize(texture0, 0);
    return atlasUVFromWorldPosWithSize(faceIndex, worldPos,
                                       vec2(max(rawSize.x, 1), max(rawSize.y, 1)));
}

vec2 crossAtlasUVWithSize(vec2 meshUV, vec2 atlasSize)
{
    const float kCubeShift = 1.0 / 6.0;
    float u0 = 0.0;
    float u1 = kCubeShift;
    vec2 inset = 0.5 / atlasSize;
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

vec2 crossAtlasUV(vec2 meshUV)
{
    ivec2 rawSize = textureSize(texture0, 0);
    return crossAtlasUVWithSize(meshUV, vec2(max(rawSize.x, 1), max(rawSize.y, 1)));
}

float materialNoise(vec2 p)
{
    vec2 cell = floor(p);
    vec2 f = p - cell;
    f = f * f * (3.0 - 2.0 * f);
    ivec2 c = ivec2(cell);
    uint hx0 = uint(c.x) * 0x8da6b343u;
    uint hx1 = hx0 + 0x8da6b343u;
    uint hy0 = (uint(c.y) * 0xd8163841u) ^ 0x68bc21ebu;
    uint hy1 = (uint(c.y) * 0xd8163841u + 0xd8163841u) ^ 0x68bc21ebu;
    uvec4 mixed = hashMix32x4(uvec4(hx0 ^ hy0, hx1 ^ hy0, hx0 ^ hy1, hx1 ^ hy1));
    vec4 n = vec4(mixed >> 8u) * (1.0 / 16777216.0);
    return mix(mix(n.x, n.y, f.x), mix(n.z, n.w, f.x), f.y);
}

vec3 materialVariationLand(vec2 planePosition)
{
    return vec3(
        materialNoise(planePosition * 0.16 + vec2(13.7, 3.1)),
        materialNoise(planePosition * 0.43 + vec2(4.9, 23.1)),
        materialNoise(planePosition * 0.43 + vec2(18.4, 7.7))
    );
}

vec2 materialVariationWater(vec2 planePosition)
{
    return vec2(
        materialNoise(planePosition * 0.43 + vec2(4.9, 23.1)),
        materialNoise(planePosition * 0.43 + vec2(18.4, 7.7))
    );
}

vec4 materialVariation(vec2 planePosition)
{
    vec3 land = materialVariationLand(planePosition);
    return vec4(
        land.x,
        materialNoise(planePosition * 0.16 + vec2(27.2, 11.3)),
        land.y,
        land.z
    );
}

float worldGrainNoiseWithSize(vec2 planePosition, vec2 atlasSize)
{
    vec2 texelResolution = atlasSize;
    texelResolution.x /= 6.0;
    texelResolution.y /= max(1.0, float(uAnimFrameCount));
    // A two-texel lattice makes small coherent grain patches instead of
    // independent salt-and-pepper pixels. The lattice is world-aligned and
    // matches across neighboring block faces.
    vec2 latticePosition = (planePosition + vec2(0.5)) * texelResolution * 0.5;
    vec2 cell = floor(latticePosition);
    vec2 f = latticePosition - cell;
    f = f * f * (3.0 - 2.0 * f);
    uint materialSalt = uint(uMaterialSeed) * 0x9e3779b9u;
    materialSalt ^= uint(vFaceIndex + 1) * 0x85ebca6bu;
    uint hz = (uint(vFaceIndex) * 0xcb1ab31fu) ^ materialSalt ^ 0x68bc21ebu;
    ivec2 cellCoord = ivec2(cell);
    uint hx0 = uint(cellCoord.x) * 0x8da6b343u;
    uint hx1 = hx0 + 0x8da6b343u;
    uint hy0 = (uint(cellCoord.y) * 0xd8163841u) ^ hz;
    uint hy1 = (uint(cellCoord.y) * 0xd8163841u + 0xd8163841u) ^ hz;
    uvec4 mixed = hashMix32x4(uvec4(hx0 ^ hy0, hx1 ^ hy0, hx0 ^ hy1, hx1 ^ hy1));
    vec4 n = vec4(mixed >> 8u) * (1.0 / 16777216.0);
    return mix(mix(n.x, n.y, f.x), mix(n.z, n.w, f.x), f.y);
}

float worldGrainNoise(vec2 planePosition)
{
    ivec2 rawSize = textureSize(texture0, 0);
    return worldGrainNoiseWithSize(planePosition,
                                   vec2(max(rawSize.x, 1), max(rawSize.y, 1)));
}

float waterSurfaceLightWithSize(vec2 planePosition, vec2 atlasSize)
{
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
    float grain = worldGrainNoiseWithSize(planePosition * 0.45 + slowFlow * 0.22, atlasSize);
    float crest = smoothstep(0.74, 0.96, ripple)
                  * smoothstep(0.22, 0.82, current);
    float grainCrest = smoothstep(0.79, 0.98, mix(microRipple, grain, 0.34))
                       * smoothstep(0.18, 0.84, ripple);
    return clamp(0.96 + (swell - 0.5) * 0.20
                 + (current - 0.5) * 0.28 + (ripple - 0.5) * 0.20
                 + (microRipple - 0.5) * 0.12 + (grain - 0.5) * 0.12
                 + crest * 0.12 + grainCrest * 0.06, 0.68, 1.32);
}

float waterSurfaceLight(vec2 planePosition)
{
    ivec2 rawSize = textureSize(texture0, 0);
    return waterSurfaceLightWithSize(planePosition,
                                     vec2(max(rawSize.x, 1), max(rawSize.y, 1)));
}

