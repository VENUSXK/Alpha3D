#include "common/pbr_brdf.glsl"

#ifndef FRAME_INDEX_UNIFORM
#define FRAME_INDEX_UNIFORM
uniform int frameIndex;
#endif

const int MAX_POINT_LIGHTS = 3;

uniform int pointLightCount;
uniform vec3 pointLightPositions[MAX_POINT_LIGHTS];
uniform vec3 pointLightRights[MAX_POINT_LIGHTS];
uniform vec3 pointLightUps[MAX_POINT_LIGHTS];
uniform vec3 pointLightDirections[MAX_POINT_LIGHTS];
uniform vec3 pointLightCorners[MAX_POINT_LIGHTS * 4];
uniform vec3 pointLightBarnTan[MAX_POINT_LIGHTS]; // (tan(barnAngleX), tan(barnAngleY), barnSoftness)
uniform vec3 pointLightColors[MAX_POINT_LIGHTS];
uniform float pointLightIntensities[MAX_POINT_LIGHTS];
uniform float pointLightRanges[MAX_POINT_LIGHTS];

uniform bool useSpotShadows;
uniform sampler2DArray spotShadowMap;
uniform mat4 spotShadowViewProjections[MAX_POINT_LIGHTS];
uniform vec4 spotShadowParams[MAX_POINT_LIGHTS]; // (near, far, lightWidth, lightHeight)

uniform sampler2D ltc1;
uniform sampler2D ltc2;

uniform sampler2DArrayShadow spotShadowCompare;
uniform int penumbraLayer;

const int SPOT_SEARCH_SAMPLES = 32;
const int SPOT_FILTER_SAMPLES = 64;

vec3 LTC_IntegrateEdgeVec(vec3 v1, vec3 v2) {
    float x = dot(v1, v2);
    float y = abs(x);
    float a = 0.8543985 + (0.4965155 + 0.0145206 * y) * y;
    float b = 3.4175940 + (4.1616724 + y) * y;
    float v = a / b;
    float thetaSintheta = (x > 0.0) ? v : 0.5 * inversesqrt(max(1.0 - x * x, 1e-7)) - v;
    return cross(v1, v2) * thetaSintheta;
}

void LTC_ClipQuadToHorizon(inout vec3 L[5], out int n) {
    int config = 0;
    if (L[0].z > 0.0) config += 1;
    if (L[1].z > 0.0) config += 2;
    if (L[2].z > 0.0) config += 4;
    if (L[3].z > 0.0) config += 8;

    n = 0;
    if (config == 0) {
        // clip all
    } else if (config == 1) {
        n = 3;
        L[1] = -L[1].z * L[0] + L[0].z * L[1];
        L[2] = -L[3].z * L[0] + L[0].z * L[3];
    } else if (config == 2) {
        n = 3;
        L[0] = -L[0].z * L[1] + L[1].z * L[0];
        L[2] = -L[2].z * L[1] + L[1].z * L[2];
    } else if (config == 3) {
        n = 4;
        L[2] = -L[2].z * L[1] + L[1].z * L[2];
        L[3] = -L[3].z * L[0] + L[0].z * L[3];
    } else if (config == 4) {
        n = 3;
        L[0] = -L[3].z * L[2] + L[2].z * L[3];
        L[1] = -L[1].z * L[2] + L[2].z * L[1];
    } else if (config == 5) {
        n = 0;
    } else if (config == 6) {
        n = 4;
        L[0] = -L[0].z * L[1] + L[1].z * L[0];
        L[3] = -L[3].z * L[2] + L[2].z * L[3];
    } else if (config == 7) {
        n = 5;
        L[4] = -L[3].z * L[0] + L[0].z * L[3];
        L[3] = -L[3].z * L[2] + L[2].z * L[3];
    } else if (config == 8) {
        n = 3;
        L[0] = -L[0].z * L[3] + L[3].z * L[0];
        L[1] = -L[2].z * L[3] + L[3].z * L[2];
        L[2] = L[3];
    } else if (config == 9) {
        n = 4;
        L[1] = -L[1].z * L[0] + L[0].z * L[1];
        L[2] = -L[2].z * L[3] + L[3].z * L[2];
    } else if (config == 10) {
        n = 0;
    } else if (config == 11) {
        n = 5;
        L[4] = L[3];
        L[3] = -L[2].z * L[3] + L[3].z * L[2];
        L[2] = -L[2].z * L[1] + L[1].z * L[2];
    } else if (config == 12) {
        n = 4;
        L[1] = -L[1].z * L[2] + L[2].z * L[1];
        L[0] = -L[0].z * L[3] + L[3].z * L[0];
    } else if (config == 13) {
        n = 5;
        L[4] = L[3];
        L[3] = L[2];
        L[2] = -L[1].z * L[2] + L[2].z * L[1];
        L[1] = -L[1].z * L[0] + L[0].z * L[1];
    } else if (config == 14) {
        n = 5;
        L[4] = -L[0].z * L[3] + L[3].z * L[0];
        L[0] = -L[0].z * L[1] + L[1].z * L[0];
    } else if (config == 15) {
        n = 4;
    }

    if (n == 3) L[3] = L[0];
    if (n == 4) L[4] = L[0];
}

float LTC_EvaluateQuad(vec3 N, vec3 V, vec3 P, mat3 Minv, vec3 points[4]) {
    vec3 lightNormal = cross(points[1] - points[0], points[3] - points[0]);
    if (dot(P - points[0], lightNormal) < 0.0) return 0.0;

    vec3 T1 = V - N * dot(V, N);
    float lenT1 = length(T1);
    if (lenT1 > 1e-5) {
        T1 /= lenT1;
    } else {
        vec3 upVec = abs(N.y) < 0.99 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0);
        T1 = normalize(cross(upVec, N));
    }
    vec3 T2 = cross(N, T1);

    mat3 basisMinv = Minv * transpose(mat3(T1, T2, N));

    vec3 L[5];
    L[0] = basisMinv * (points[0] - P);
    L[1] = basisMinv * (points[1] - P);
    L[2] = basisMinv * (points[2] - P);
    L[3] = basisMinv * (points[3] - P);

    int n;
    LTC_ClipQuadToHorizon(L, n);
    if (n == 0) return 0.0;

    L[0] = normalize(L[0]);
    L[1] = normalize(L[1]);
    L[2] = normalize(L[2]);
    if (n >= 4) L[3] = normalize(L[3]);
    if (n >= 5) L[4] = normalize(L[4]);

    vec3 vsum = vec3(0.0);
    vsum += LTC_IntegrateEdgeVec(L[0], L[1]);
    vsum += LTC_IntegrateEdgeVec(L[1], L[2]);
    vsum += LTC_IntegrateEdgeVec(L[2], L[3]);
    if (n >= 4) vsum += LTC_IntegrateEdgeVec(L[3], L[4]);
    if (n == 5) vsum += LTC_IntegrateEdgeVec(L[4], L[0]);

    return abs(vsum.z);
}

// Rectangular Barn Doors directional clipping in the light's local (right, up, direction) frame
float EvaluateBarnDoors(int index, vec3 worldPos) {
    vec3 localOffset = worldPos - pointLightPositions[index];
    float z = dot(localOffset, pointLightDirections[index]);
    if (z <= 0.01) return 0.0;

    float tanX = abs(dot(localOffset, pointLightRights[index])) / z;
    float tanY = abs(dot(localOffset, pointLightUps[index])) / z;

    vec3 barn = pointLightBarnTan[index]; // (tan(barnAngleX), tan(barnAngleY), barnSoftness)
    float softX = max(barn.x * barn.z, 0.001);
    float softY = max(barn.y * barn.z, 0.001);

    float fx = 1.0 - smoothstep(barn.x - softX, barn.x, tanX);
    float fy = 1.0 - smoothstep(barn.y - softY, barn.y, tanY);
    return fx * fy;
}

float LinearizeSpotDepth(float d, float nearZ, float farZ) {
    float zNdc = d * 2.0 - 1.0;
    return (2.0 * nearZ * farZ) / max(farZ + nearZ - zNdc * (farZ - nearZ), 1e-5);
}

// One jittered sample per cell. Keep the rectangle aligned with the emitter.
vec2 SpotRectSample(int i, int rows, vec2 jitter) {
    vec2 cell = vec2(i % 8, i / 8);
    vec2 subCell = fract(jitter + float(i) * vec2(0.75487767, 0.56984029));
    return 2.0 * (cell + subCell) / vec2(8, rows) - 1.0;
}

float SampleSpotShadowPCSS(int index, vec3 worldPos, vec3 geomNormal, vec3 lightDir,
                           vec3 planeNormal, out vec2 penumbraWorld) {
    penumbraWorld = vec2(0.0);
    if (!useSpotShadows) return 1.0;

    float rawGeomNdotL = dot(geomNormal, lightDir);
    // Use smooth interpolated vertex normal (not flat dFdx/dFdy) for terminator fade
    // so curved surfaces transition smoothly without faceted edges or back-face light leaks.
    float terminatorFade = smoothstep(0.0, 0.22, rawGeomNdotL);
    if (terminatorFade <= 0.001) return 0.0;

    float geomNdotL = clamp(rawGeomNdotL, 0.0, 1.0);
    float planeNdotL = clamp(dot(planeNormal, lightDir), 0.0, 1.0);
    float slopeFactor = clamp(sqrt(max(1.0 - geomNdotL * geomNdotL, 0.0)) / max(geomNdotL, 0.15), 0.0, 4.0);

    vec4 params = spotShadowParams[index]; // (near, far, width, height)
    float nearZ = params.x;
    float farZ = params.y;
    vec2 lightSize = max(params.zw, vec2(0.1));
    vec2 tanHalf = pointLightBarnTan[index].xy;
    tanHalf.x = tanHalf.y * clamp(tanHalf.x / tanHalf.y, 0.25, 4.0);
    vec2 texelSize = 1.0 / vec2(textureSize(spotShadowMap, 0).xy);

    float axialDepth = max(dot(worldPos - pointLightPositions[index], pointLightDirections[index]), nearZ);
    float texelWorld = 2.0 * axialDepth * max(tanHalf.x * texelSize.x, tanHalf.y * texelSize.y);
    // Tight smooth normal offset along interpolated vertex normal to avoid silhouette light leaking.
    vec3 biasedPos = worldPos + geomNormal * (texelWorld * mix(0.75, 0.25, geomNdotL));

    vec4 shadowPos = spotShadowViewProjections[index] * vec4(biasedPos, 1.0);
    if (shadowPos.w <= 0.0) return terminatorFade;
    vec3 shadowCoords = shadowPos.xyz / shadowPos.w * 0.5 + 0.5;
    if (any(lessThan(shadowCoords.xy, vec2(0.0))) || any(greaterThan(shadowCoords.xy, vec2(1.0)))) return terminatorFade;
    if (shadowCoords.z <= 0.0 || shadowCoords.z >= 1.0) return terminatorFade;

    float zReceiver = max(shadowPos.w, nearZ);
    texelWorld = 2.0 * zReceiver * max(tanHalf.x * texelSize.x, tanHalf.y * texelSize.y);
    float depthPerMeter = nearZ * farZ / max((farZ - nearZ) * zReceiver * zReceiver, 1e-5);

    float depthBias = (0.30 + 0.40 * slopeFactor) * texelWorld * depthPerMeter;
    float receiverDepth = clamp(shadowCoords.z - depthBias, 0.0, 1.0);
    zReceiver = LinearizeSpotDepth(receiverDepth, nearZ, farZ);

    float grazingFade = smoothstep(0.02, 0.20, min(geomNdotL, planeNdotL));
    vec2 frustumSizeAtReceiver = max(2.0 * zReceiver * tanHalf, vec2(0.1));

    // Perspective depth is affine in shadow UV on a plane. GLM lookAt uses -right, +up.
    // Use un-biased worldPos so normal offset cannot flip planeDistance across 0 at grazing angles.
    vec2 depthGradient = vec2(0.0);
    float rawPlaneDistance = dot(planeNormal, worldPos - pointLightPositions[index]);
    if (rawPlaneDistance < 0.0) {
        float safePlaneDistance = min(rawPlaneDistance, -max(0.05 * zReceiver, texelWorld * 2.0));
        vec2 slope = vec2(-dot(planeNormal, pointLightRights[index]), dot(planeNormal, pointLightUps[index]));
        depthGradient = -2.0 * nearZ * farZ * tanHalf * slope / ((farZ - nearZ) * safePlaneDistance);
    }

    float phase = float(frameIndex % 64) * 0.61803399;
    vec2 jitter = fract(vec2(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715)),
                             dot(gl_FragCoord.yx, vec2(0.06711056, 0.00583715))) + phase);
    jitter = fract(52.9829189 * jitter);
    vec2 searchRadiusUV = clamp(0.5 * lightSize / frustumSizeAtReceiver, 2.0 * texelSize, 64.0 * texelSize) * grazingFade;
    float blockerLinearSum = 0.0;
    int blockerCount = 0;
    for (int i = 0; i < SPOT_SEARCH_SAMPLES; ++i) {
        // Include the center to avoid losing small contact shadows.
        vec2 offset = i == 2 * 8 + 4 ? vec2(0.0) : SpotRectSample(i, 4, jitter) * searchRadiusUV;
        vec2 uv = clamp(shadowCoords.xy + offset, 0.5 * texelSize, 1.0 - 0.5 * texelSize);
        vec2 sampleUV = (floor(uv / texelSize) + 0.5) * texelSize;
        float sampleDepth = textureLod(spotShadowMap, vec3(uv, float(index)), 0.0).r;
        float reference = receiverDepth + dot(sampleUV - shadowCoords.xy, depthGradient);
        if (sampleDepth < min(reference, 1.0)) {
            blockerLinearSum += LinearizeSpotDepth(sampleDepth, nearZ, farZ);
            ++blockerCount;
        }
    }
    if (blockerCount == 0) return terminatorFade;

    float zBlocker = max(blockerLinearSum / float(blockerCount), nearZ);
    penumbraWorld = max(zReceiver - zBlocker, 0.0) / zBlocker * lightSize;
    if (penumbraLayer >= 0) return 1.0;

    vec2 filterRadiusUV = clamp(0.5 * penumbraWorld / frustumSizeAtReceiver, 0.75 * texelSize, 128.0 * texelSize) * grazingFade;
    float sum = 0.0;
    for (int i = 0; i < SPOT_FILTER_SAMPLES; ++i) {
        vec2 offset = SpotRectSample(i, 8, jitter.yx) * filterRadiusUV;
        vec2 uv = clamp(shadowCoords.xy + offset, 0.5 * texelSize, 1.0 - 0.5 * texelSize);
        float reference = clamp(receiverDepth + dot(uv - shadowCoords.xy, depthGradient), 0.0, 1.0);
        sum += texture(spotShadowCompare, vec4(uv, float(index), reference));
    }
    return (sum / float(SPOT_FILTER_SAMPLES)) * terminatorFade;
}

vec3 EvaluatePointLights(
    vec3 normal,
    vec3 geomNormal,
    vec3 viewDir,
    vec3 fragPos,
    vec3 albedo,
    float roughness,
    float metallic
) {
    if (pointLightCount <= 0) return vec3(0.0);

    vec3 planeNormal = cross(dFdx(fragPos), dFdy(fragPos));
    planeNormal /= max(length(planeNormal), 1e-12);
    if (dot(planeNormal, geomNormal) < 0.0) planeNormal = -planeNormal;
    vec2 penumbraWorld;
    if (penumbraLayer >= 0) {
        int i = penumbraLayer;
        vec3 toLight = pointLightPositions[i] - fragPos;
        if (length(toLight) >= pointLightRanges[i] || EvaluateBarnDoors(i, fragPos) <= 0.0) return vec3(0.0);
        SampleSpotShadowPCSS(i, fragPos, geomNormal, normalize(toLight), planeNormal, penumbraWorld);
        return vec3(penumbraWorld / 5.0, 0.0);
    }

    float rawNdotV = dot(normal, viewDir);
    if (rawNdotV <= 0.0) return vec3(0.0);
    float NdotV = clamp(rawNdotV, 0.0, 1.0);

    // Official Heitz 64x64 LTC1 (Minv) and LTC2 (GGX norm + Fresnel) lookup
    const float LUT_SIZE  = 64.0;
    const float LUT_SCALE = (LUT_SIZE - 1.0) / LUT_SIZE;
    const float LUT_BIAS  = 0.5 / LUT_SIZE;

    vec2 ltcUV = vec2(clamp(roughness, 0.04, 1.0), sqrt(max(1.0 - NdotV, 0.0)));
    ltcUV = ltcUV * LUT_SCALE + LUT_BIAS;

    vec4 t1 = texture(ltc1, ltcUV);
    vec4 t2 = texture(ltc2, ltcUV);

    mat3 specMinv = mat3(
        vec3(t1.x, 0.0, t1.y),
        vec3( 0.0, 1.0,  0.0),
        vec3(t1.z, 0.0, t1.w)
    );

    vec3 F0 = mix(vec3(0.04), albedo, metallic);
    vec3 specScale = F0 * t2.x + (1.0 - F0) * t2.y;
    vec3 kD = (1.0 - specScale) * (1.0 - metallic);

    vec3 total = vec3(0.0);
    int count = min(pointLightCount, MAX_POINT_LIGHTS);
    for (int i = 0; i < MAX_POINT_LIGHTS; ++i) {
        if (i >= count) break;
        if (pointLightIntensities[i] <= 0.0) continue;

        vec3 toLight = pointLightPositions[i] - fragPos;
        float dist = length(toLight);
        float range = max(pointLightRanges[i], 1.0);
        if (dist >= range) continue;

        float barnFactor = EvaluateBarnDoors(i, fragPos);
        if (barnFactor <= 0.0) continue;

        float ratio = dist / range;
        float ratio2 = ratio * ratio;
        float window = clamp(1.0 - ratio2 * ratio2, 0.0, 1.0);
        window *= window;

        vec3 corners[4];
        corners[0] = pointLightCorners[i * 4 + 0];
        corners[1] = pointLightCorners[i * 4 + 1];
        corners[2] = pointLightCorners[i * 4 + 2];
        corners[3] = pointLightCorners[i * 4 + 3];

        float diff = LTC_EvaluateQuad(normal, viewDir, fragPos, mat3(1.0), corners);
        float spec = LTC_EvaluateQuad(normal, viewDir, fragPos, specMinv, corners);
        if (diff == 0.0 && spec == 0.0) continue;

        vec3 lightDir = toLight / max(dist, 1e-5);
        float shadow = SampleSpotShadowPCSS(i, fragPos, geomNormal, lightDir, planeNormal, penumbraWorld);
        vec3 lightRadiance = pointLightColors[i] * (pointLightIntensities[i] * barnFactor * window * shadow);
        total += (kD * albedo * diff + specScale * spec) * lightRadiance;
    }
    return total;
}
