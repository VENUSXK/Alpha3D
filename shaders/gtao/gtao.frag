#version 460 core

in vec2 screenUV;
out vec2 FragAO;

uniform sampler2D sceneDepthTex;
uniform mat4 invProjection;
uniform mat4 projection;
uniform vec2 fullResolution;
uniform bool enableGTAO;
uniform float aoRadius;
uniform float aoStrength;
uniform bool enableContactShadows;
uniform vec3 viewSunDir;
uniform float contactShadowLength;
uniform float contactShadowThickness;
uniform int frameIndex;

const float PI = 3.14159265359;
const float HALF_PI = 1.57079632679;
const int GTAO_SLICES = 2;
const int GTAO_STEPS = 4;
const int CONTACT_SHADOW_STEPS = 12;

vec2 SnapToDepthTexelCenter(vec2 uv, vec2 invFullRes) {
    vec2 texel = floor(clamp(uv, vec2(0.0), vec2(1.0 - 1e-6)) * fullResolution);
    return (texel + 0.5) * invFullRes;
}

vec3 ReconstructViewPos(vec2 snappedUV, out float depthOut) {
    depthOut = textureLod(sceneDepthTex, snappedUV, 0.0).r;
    vec4 ndc = vec4(snappedUV * 2.0 - 1.0, depthOut * 2.0 - 1.0, 1.0);
    vec4 viewH = invProjection * ndc;
    return viewH.xyz / max(viewH.w, 1e-6);
}

// 4-neighbor min-diff normal reconstruction using exact texel centers avoids silhouette halos
vec3 ReconstructViewNormal(vec2 centerUV, vec3 centerPos, vec2 invFullRes) {
    float dDummy;
    vec3 leftPos  = ReconstructViewPos(SnapToDepthTexelCenter(centerUV - vec2(invFullRes.x, 0.0), invFullRes), dDummy);
    vec3 rightPos = ReconstructViewPos(SnapToDepthTexelCenter(centerUV + vec2(invFullRes.x, 0.0), invFullRes), dDummy);
    vec3 downPos  = ReconstructViewPos(SnapToDepthTexelCenter(centerUV - vec2(0.0, invFullRes.y), invFullRes), dDummy);
    vec3 upPos    = ReconstructViewPos(SnapToDepthTexelCenter(centerUV + vec2(0.0, invFullRes.y), invFullRes), dDummy);

    vec3 dLeft  = centerPos - leftPos;
    vec3 dRight = rightPos - centerPos;
    vec3 dx = (dot(dLeft, dLeft) < dot(dRight, dRight)) ? dLeft : dRight;

    vec3 dDown = centerPos - downPos;
    vec3 dUp   = upPos - centerPos;
    vec3 dy = (dot(dDown, dDown) < dot(dUp, dUp)) ? dDown : dUp;

    vec3 n = cross(dx, dy);
    float len2 = dot(n, n);
    if (len2 < 1e-12) return vec3(0.0, 0.0, 1.0);
    n *= inversesqrt(len2);
    // Ensure normal faces the camera in view space (+Z is toward camera)
    if (dot(n, -centerPos) < 0.0) n = -n;
    return n;
}

// Jimenez 2016 GTAO closed-form inner horizon integral
float IntegrateArc(float h1, float h2, float n) {
    float cosN = cos(n);
    float sinN = sin(n);
    float a = -cos(2.0 * h1 - n) + cosN + 2.0 * h1 * sinN;
    float b = -cos(2.0 * h2 - n) + cosN + 2.0 * h2 * sinN;
    return 0.25 * (a + b);
}

float ComputeContactShadow(vec3 viewPos, vec3 viewNormal, float viewDist, vec2 invFullRes, float stepJitter) {
    if (!enableContactShadows || contactShadowLength <= 0.001 || viewDist > 60.0) return 1.0;
    if (dot(viewNormal, viewSunDir) <= 0.02) return 1.0;

    float distFade = 1.0 - smoothstep(45.0, 60.0, viewDist);
    float rayLen = contactShadowLength * mix(1.0, 2.5, clamp(viewDist / 40.0, 0.0, 1.0));
    float stepLen = rayLen / float(CONTACT_SHADOW_STEPS);
    float depthBias = max(viewDist * 0.0018, 0.005);
    float thickness = max(contactShadowThickness * mix(1.0, 2.0, clamp(viewDist / 40.0, 0.0, 1.0)), depthBias * 3.0);

    vec3 rayStart = viewPos + viewNormal * (depthBias * 0.6);
    float occlusion = 0.0;

    for (int i = 0; i < CONTACT_SHADOW_STEPS; ++i) {
        float t = (float(i) + 0.25 + 0.75 * stepJitter) * stepLen;
        vec3 sampleViewPos = rayStart + viewSunDir * t;
        vec4 clip = projection * vec4(sampleViewPos, 1.0);
        if (clip.w <= 0.0) break;
        vec2 uv = (clip.xy / clip.w) * 0.5 + 0.5;
        if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0)))) break;

        vec2 snappedUV = SnapToDepthTexelCenter(uv, invFullRes);
        float sampleDepth = 1.0;
        vec3 surfViewPos = ReconstructViewPos(snappedUV, sampleDepth);
        if (sampleDepth >= 0.99999) continue;

        float rayDepth = -sampleViewPos.z;
        float surfDepth = -surfViewPos.z;
        float delta = rayDepth - surfDepth;

        if (delta > depthBias && delta < thickness) {
            float endFade = 1.0 - smoothstep(rayLen * 0.7, rayLen, t);
            float thickFade = 1.0 - smoothstep(thickness * 0.6, thickness, delta);
            occlusion = max(occlusion, endFade * thickFade);
            if (occlusion >= 0.99) break;
        }
    }

    return 1.0 - occlusion * distFade;
}

void main() {
    vec2 invFullRes = 1.0 / max(fullResolution, vec2(1.0));
    vec2 centerUV = SnapToDepthTexelCenter(screenUV, invFullRes);
    float centerDepth = 1.0;
    vec3 viewPos = ReconstructViewPos(centerUV, centerDepth);
    if (centerDepth >= 0.99999) {
        FragAO = vec2(1.0);
        return;
    }

    float viewDist = max(-viewPos.z, 0.05);
    vec3 viewDir = normalize(-viewPos);
    vec3 viewNormal = ReconstructViewNormal(centerUV, viewPos, invFullRes);

    // Spatiotemporal IGN + Golden Ratio rotation for TAA accumulation
    float ign = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))));
    float temporalOffset = float(frameIndex % 64) * 0.61803399;
    float angleNoise = fract(ign + temporalOffset);
    float stepNoise = fract(52.9829189 * fract(dot(gl_FragCoord.yx, vec2(0.06711056, 0.00583715))) + temporalOffset);

    float contactShadow = ComputeContactShadow(viewPos, viewNormal, viewDist, invFullRes, stepNoise);

    // Project world-space aoRadius into screen pixels; early-out BEFORE clamping
    float projScale = 0.5 * projection[1][1] * fullResolution.y;
    float rawRadiusPixels = (aoRadius * projScale) / viewDist;
    if (!enableGTAO || rawRadiusPixels < 1.5) {
        FragAO = vec2(1.0, contactShadow);
        return;
    }
    float radiusPixels = clamp(rawRadiusPixels, 2.0, 96.0);

    float falloffStart = aoRadius * 0.65;
    float falloffRange = max(aoRadius - falloffStart, 1e-4);
    float invFalloffRange = 1.0 / falloffRange;
    float invRadius = 1.0 / max(aoRadius, 1e-4);

    float visibility = 0.0;
    float weightSum = 0.0;
    for (int slice = 0; slice < GTAO_SLICES; ++slice) {
        float phi = (float(slice) + angleNoise) * (PI / float(GTAO_SLICES));
        vec2 omega = vec2(cos(phi), sin(phi));
        vec3 directionVec = vec3(omega.x, omega.y, 0.0);

        // Project viewNormal onto the slice plane spanned by (directionVec, viewDir)
        vec3 orthoDir = directionVec - dot(directionVec, viewDir) * viewDir;
        vec3 axisVec = normalize(cross(orthoDir, viewDir));
        vec3 projectedNormal = viewNormal - axisVec * dot(viewNormal, axisVec);
        float projectedNormalLen = length(projectedNormal);
        if (projectedNormalLen < 1e-5) {
            continue;
        }

        float signNorm = sign(dot(orthoDir, projectedNormal));
        float cosNorm = clamp(dot(projectedNormal, viewDir) / projectedNormalLen, -1.0, 1.0);
        float n = signNorm * acos(cosNorm);

        float lowHorizonCos0 = cos(n + HALF_PI);
        float lowHorizonCos1 = cos(n - HALF_PI);
        float maxCos0 = lowHorizonCos0;
        float maxCos1 = lowHorizonCos1;

        for (int stepIdx = 0; stepIdx < GTAO_STEPS; ++stepIdx) {
            float s = (float(stepIdx) + stepNoise) / float(GTAO_STEPS);
            s = s * s; // Concentrate samples near the pixel for crisp contact occlusion
            vec2 sampleOffsetUV = omega * max(s * radiusPixels, 1.0) * invFullRes;

            // Positive side (snap to depth texel center + exclude coplanar samples)
            vec2 rawUV0 = centerUV + sampleOffsetUV;
            if (!any(lessThan(rawUV0, vec2(0.0))) && !any(greaterThan(rawUV0, vec2(1.0)))) {
                vec2 uv0 = SnapToDepthTexelCenter(rawUV0, invFullRes);
                float d0 = 1.0;
                vec3 samplePos0 = ReconstructViewPos(uv0, d0);
                if (d0 < 0.99999) {
                    vec3 diff0 = samplePos0 - viewPos;
                    float dist0 = length(diff0);
                    if (dist0 > 1e-4 && dot(viewNormal, diff0) > 0.015 * dist0) {
                        float horizonCos = dot(diff0, viewDir) / dist0;
                        float falloff = clamp((aoRadius - dist0) * invFalloffRange, 0.0, 1.0);
                        float thickness = clamp(1.0 - max(dist0 * invRadius - 1.0, 0.0), 0.0, 1.0);
                        maxCos0 = max(maxCos0, mix(lowHorizonCos0, horizonCos, falloff * thickness));
                    }
                }
            }

            // Negative side (snap to depth texel center + exclude coplanar samples)
            vec2 rawUV1 = centerUV - sampleOffsetUV;
            if (!any(lessThan(rawUV1, vec2(0.0))) && !any(greaterThan(rawUV1, vec2(1.0)))) {
                vec2 uv1 = SnapToDepthTexelCenter(rawUV1, invFullRes);
                float d1 = 1.0;
                vec3 samplePos1 = ReconstructViewPos(uv1, d1);
                if (d1 < 0.99999) {
                    vec3 diff1 = samplePos1 - viewPos;
                    float dist1 = length(diff1);
                    if (dist1 > 1e-4 && dot(viewNormal, diff1) > 0.015 * dist1) {
                        float horizonCos = dot(diff1, viewDir) / dist1;
                        float falloff = clamp((aoRadius - dist1) * invFalloffRange, 0.0, 1.0);
                        float thickness = clamp(1.0 - max(dist1 * invRadius - 1.0, 0.0), 0.0, 1.0);
                        maxCos1 = max(maxCos1, mix(lowHorizonCos1, horizonCos, falloff * thickness));
                    }
                }
            }
        }

        float h1 = -acos(clamp(maxCos1, -1.0, 1.0));
        float h2 =  acos(clamp(maxCos0, -1.0, 1.0));
        h1 = n + max(h1 - n, -HALF_PI);
        h2 = n + min(h2 - n,  HALF_PI);

        float unoccludedArc = max(IntegrateArc(n - HALF_PI, n + HALF_PI, n), 1e-4);
        visibility += projectedNormalLen * clamp(IntegrateArc(h1, h2, n) / unoccludedArc, 0.0, 1.0);
        weightSum += projectedNormalLen;
    }

    visibility = (weightSum > 1e-5) ? clamp(visibility / weightSum, 0.0, 1.0) : 1.0;
    FragAO = vec2(pow(visibility, max(aoStrength, 0.0)), contactShadow);
}
