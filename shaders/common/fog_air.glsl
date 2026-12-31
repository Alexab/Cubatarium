float computeUnderwaterFogFactor(float dist, float fogStart, float fogEnd,
                                 float minBlend) {
    float fogRange = max(fogEnd - fogStart, 0.001);
    float fogFactor = clamp((dist - fogStart) / fogRange, 0.0, 1.0);
    return max(fogFactor, minBlend);
}

float computeDistanceFogFactorWithMultiplier(float dist, float fogStart,
                                             float fogEnd, float minBlend,
                                             float density,
                                             float envFogMultiplier) {
    float fogRange = max(fogEnd - fogStart, 0.001);
    float fogFactor = clamp((dist - fogStart) / fogRange, 0.0, 1.0);
    fogFactor = pow(fogFactor, max(density * max(envFogMultiplier, 0.05), 0.1));
    return max(fogFactor, minBlend);
}

float computeDistanceFogFactor(float dist, float fogStart, float fogEnd,
                               float minBlend, float density) {
    return computeDistanceFogFactorWithMultiplier(
        dist, fogStart, fogEnd, minBlend, density, uEnvFogMultiplier);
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

