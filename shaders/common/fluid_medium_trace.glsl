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
uniform int uFluidMediumHasDryCeiling;
uniform highp float uFluidMediumDryAboveLocalY;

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
#ifdef CUBA_WEST_WET_PACKET
    highp uint count = 0u, pathHash = 2166136261u;
#endif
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
#ifdef CUBA_WEST_WET_PACKET
            uint linear = uint(cell.x) + uint(extent.x) *
                          (uint(cell.y) + uint(extent.y) * uint(cell.z));
            pathHash = (pathHash ^ linear) * 16777619u;
            pathHash = (pathHash ^ code) * 16777619u;
            ++count;
#endif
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
#ifdef CUBA_WEST_WET_PACKET
            visits = count; signature = pathHash;
#endif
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

// True when the segment lies inside the active 3D fluid medium volume and
// drops below the highest tagged fluid layer (if a dry ceiling was supplied).
bool fluidMediumSegmentCanBeWet(highp vec3 startWorld, highp vec3 endWorld)
{
    if (uFluidMediumTag == 0u || any(lessThanEqual(uFluidMediumSections, ivec3(0))))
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
    highp ivec3 camPage = ivec3(floor(start + vec3(0.5))) >> 4;
    if ((texelFetch(uFluidMediumPageTags, camPage, 0).r & kFluidPageTagMask) != uFluidMediumTag)
        return false;
    if (uFluidMediumHasDryCeiling != 0) {
        highp float low = min(start.y, end.y) + 0.5;
        if (low >= uFluidMediumDryAboveLocalY + 0.001)
            return false;
    }
    return true;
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

