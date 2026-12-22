module point_light;

import pbr_brdf;

public static const int MAX_POINT_LIGHTS = 3;
static const int SPOT_SEARCH_SAMPLES = 16;
static const int SPOT_FILTER_SAMPLES = 24;

public struct SpotLightGPU {
    public float4x4 shadowViewProjection;
    public float4 positionAndRange;   // xyz = position, w = range
    public float4 rightAndIntensity;  // xyz = right,    w = intensity
    public float4 upAndPad;           // xyz = up
    public float4 directionAndPad;    // xyz = direction
    public float4 barnTanAndPad;      // xyz = (tanX, tanY, barnSoftness)
    public float4 colorAndPad;        // xyz = color
    public float4 shadowParams;       // (near, far, lightWidth, lightHeight)
    public float4 corners[4];         // xyz = world corner
};

public struct PointLightsParams {
    public SpotLightGPU lights[MAX_POINT_LIGHTS];
    public int pointLightCount;
    public int useSpotShadows;
    public int penumbraLayer;
    public int pointFrameIndex;
};

float3 LTC_IntegrateEdgeVec(float3 v1, float3 v2) {
    float x = dot(v1, v2);
    float y = abs(x);
    float a = 0.8543985 + (0.4965155 + 0.0145206 * y) * y;
    float b = 3.4175940 + (4.1616724 + y) * y;
    float v = a / b;
    float thetaSintheta = (x > 0.0) ? v : 0.5 * rsqrt(max(1.0 - x * x, 1e-7)) - v;
    return cross(v1, v2) * thetaSintheta;
}

void LTC_ClipQuadToHorizon(inout float3 L[5], out int n) {
    int config = 0;
    if (L[0].z > 0.0) config += 1;
    if (L[1].z > 0.0) config += 2;
    if (L[2].z > 0.0) config += 4;
    if (L[3].z > 0.0) config += 8;

    n = 0;
    if (config == 0) {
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

float LTC_EvaluateQuad(float3 N, float3 V, float3 P, float3x3 Minv, float3 points[4]) {
    float3 lightNormal = cross(points[1] - points[0], points[3] - points[0]);
    if (dot(P - points[0], lightNormal) < 0.0) return 0.0;

    float3 T1 = V - N * dot(V, N);
    float lenT1 = length(T1);
    if (lenT1 > 1e-5) {
        T1 /= lenT1;
    } else {
        float3 upVec = abs(N.y) < 0.99 ? float3(0.0, 1.0, 0.0) : float3(1.0, 0.0, 0.0);
        T1 = normalize(cross(upVec, N));
    }
    float3 T2 = cross(N, T1);

    // Slang float3x3 constructor takes ROWS: float3x3(T1, T2, N) equals GLSL transpose(mat3(T1, T2, N))
    float3x3 basisRows = float3x3(T1, T2, N);
    float3x3 basisMinv = mul(Minv, basisRows);

    float3 L[5];
    L[0] = mul(basisMinv, points[0] - P);
    L[1] = mul(basisMinv, points[1] - P);
    L[2] = mul(basisMinv, points[2] - P);
    L[3] = mul(basisMinv, points[3] - P);
    L[4] = float3(0.0);

    int n;
    LTC_ClipQuadToHorizon(L, n);
    if (n == 0) return 0.0;

    L[0] = normalize(L[0]);
    L[1] = normalize(L[1]);
    L[2] = normalize(L[2]);
    if (n >= 4) L[3] = normalize(L[3]);
    if (n >= 5) L[4] = normalize(L[4]);

    float3 vsum = float3(0.0);
    vsum += LTC_IntegrateEdgeVec(L[0], L[1]);
    vsum += LTC_IntegrateEdgeVec(L[1], L[2]);
    vsum += LTC_IntegrateEdgeVec(L[2], L[3]);
    if (n >= 4) vsum += LTC_IntegrateEdgeVec(L[3], L[4]);
    if (n == 5) vsum += LTC_IntegrateEdgeVec(L[4], L[0]);

    return abs(vsum.z);
}

float EvaluateBarnDoors(SpotLightGPU light, float3 worldPos) {
    float3 localOffset = worldPos - light.positionAndRange.xyz;
    float z = dot(localOffset, light.directionAndPad.xyz);
    if (z <= 0.01) return 0.0;

    float tanX = abs(dot(localOffset, light.rightAndIntensity.xyz)) / z;
    float tanY = abs(dot(localOffset, light.upAndPad.xyz)) / z;

    float3 barn = light.barnTanAndPad.xyz;
    float softX = max(barn.x * barn.z, 0.001);
    float softY = max(barn.y * barn.z, 0.001);

    float fx = 1.0 - smoothstep(barn.x - softX, barn.x, tanX);
    float fy = 1.0 - smoothstep(barn.y - softY, barn.y, tanY);
    return fx * fy;
}

float LinearizeSpotDepth(float d, float nearZ, float farZ) {
    return (nearZ * farZ) / max(farZ - d * (farZ - nearZ), 1e-5);
}

float2 SpotRectSample(int i, int rows, float2 jitter) {
    float2 cell = float2(float(i % 8), float(i / 8));
    float2 subCell = frac(jitter + float(i) * float2(0.75487767, 0.56984029));
    return 2.0 * (cell + subCell) / float2(8.0, float(rows)) - 1.0;
}

float SampleSpotShadowPCSS(
    PointLightsParams pp,
    Sampler2DArray spotShadowMap,
    Sampler2DArrayShadow spotShadowCompare,
    float2 fragCoordXY,
    int index,
    float3 worldPos,
    float3 geomNormal,
    float3 lightDir,
    float3 planeNormal,
    out float2 penumbraWorld
) {
    penumbraWorld = float2(0.0);
    if (pp.useSpotShadows == 0) return 1.0;

    SpotLightGPU light = pp.lights[index];
    float rawGeomNdotL = dot(geomNormal, lightDir);
    float terminatorFade = smoothstep(0.0, 0.22, rawGeomNdotL);
    if (terminatorFade <= 0.001) return 0.0;

    float geomNdotL = clamp(rawGeomNdotL, 0.0, 1.0);
    float planeNdotL = clamp(dot(planeNormal, lightDir), 0.0, 1.0);
    float slopeFactor = clamp(sqrt(max(1.0 - geomNdotL * geomNdotL, 0.0)) / max(geomNdotL, 0.15), 0.0, 4.0);

    float4 params = light.shadowParams;
    float nearZ = params.x;
    float farZ = params.y;
    float2 lightSize = max(params.zw, float2(0.1));
    float2 tanHalf = light.barnTanAndPad.xy;
    tanHalf.x = tanHalf.y * clamp(tanHalf.x / tanHalf.y, 0.25, 4.0);

    uint sw = 1, sh = 1, sl = 1;
    spotShadowMap.GetDimensions(sw, sh, sl);
    float2 texelSize = 1.0 / float2(float(sw), float(sh));

    float3 lightPos = light.positionAndRange.xyz;
    float3 lightAxis = light.directionAndPad.xyz;
    float axialDepth = max(dot(worldPos - lightPos, lightAxis), nearZ);
    float texelWorld = 2.0 * axialDepth * max(tanHalf.x * texelSize.x, tanHalf.y * texelSize.y);
    float3 biasedPos = worldPos + geomNormal * (texelWorld * lerp(0.75, 0.25, geomNdotL));

    float4 shadowPos = mul(light.shadowViewProjection, float4(biasedPos, 1.0));
    if (shadowPos.w <= 0.0) return terminatorFade;
    float3 shadowNdc = shadowPos.xyz / shadowPos.w;
    float3 shadowCoords = float3(shadowNdc.xy * 0.5 + 0.5, shadowNdc.z);
    if (any(shadowCoords.xy < float2(0.0)) || any(shadowCoords.xy > float2(1.0))) return terminatorFade;
    if (shadowCoords.z <= 0.0 || shadowCoords.z >= 1.0) return terminatorFade;

    float zReceiver = max(shadowPos.w, nearZ);
    texelWorld = 2.0 * zReceiver * max(tanHalf.x * texelSize.x, tanHalf.y * texelSize.y);
    float depthPerMeter = nearZ * farZ / max((farZ - nearZ) * zReceiver * zReceiver, 1e-5);

    float depthBias = (0.30 + 0.40 * slopeFactor) * texelWorld * depthPerMeter;
    float receiverDepth = clamp(shadowCoords.z - depthBias, 0.0, 1.0);
    zReceiver = LinearizeSpotDepth(receiverDepth, nearZ, farZ);

    float grazingFade = smoothstep(0.02, 0.20, min(geomNdotL, planeNdotL));
    float2 frustumSizeAtReceiver = max(2.0 * zReceiver * tanHalf, float2(0.1));

    float2 depthGradient = float2(0.0);
    float rawPlaneDistance = dot(planeNormal, worldPos - lightPos);
    if (rawPlaneDistance < 0.0) {
        float safePlaneDistance = min(rawPlaneDistance, -max(0.05 * zReceiver, texelWorld * 2.0));
        float2 slope = float2(-dot(planeNormal, light.rightAndIntensity.xyz), dot(planeNormal, light.upAndPad.xyz));
        depthGradient = -2.0 * nearZ * farZ * tanHalf * slope / ((farZ - nearZ) * safePlaneDistance);
    }

    float phase = float(pp.pointFrameIndex % 64) * 0.61803399;
    float2 jitter = frac(float2(dot(fragCoordXY.xy, float2(0.06711056, 0.00583715)),
                                dot(fragCoordXY.yx, float2(0.06711056, 0.00583715))) + phase);
    jitter = frac(52.9829189 * jitter);
    float2 searchRadiusUV = clamp(0.5 * lightSize / frustumSizeAtReceiver, 2.0 * texelSize, 64.0 * texelSize) * grazingFade;
    float blockerLinearSum = 0.0;
    int blockerCount = 0;

    // 5-tap early-out probe (center + 4 outer corners) when not inspecting debug penumbra widths
    if (pp.penumbraLayer < 0) {
        const float2 kProbes[9] = {
            float2( 0.00,  0.00),
            float2(-0.88, -0.88), float2( 0.88, -0.88),
            float2(-0.88,  0.88), float2( 0.88,  0.88),
            float2(-0.40, -0.40), float2( 0.40, -0.40),
            float2(-0.40,  0.40), float2( 0.40,  0.40)
        };
        int probeHits = 0;
        float probeLinearSum = 0.0;
        float2 probeJitter = (jitter - 0.5) * 0.22;
        for (int p = 0; p < 5; ++p) {
            float2 offset = (p == 0 ? float2(0.0) : (kProbes[p] + probeJitter)) * searchRadiusUV;
            float2 uv = clamp(shadowCoords.xy + offset, 0.5 * texelSize, 1.0 - 0.5 * texelSize);
            float2 sampleUV = (floor(uv / texelSize) + 0.5) * texelSize;
            float sampleDepth = spotShadowMap.SampleLevel(float3(uv, float(index)), 0.0).r;
            float reference = receiverDepth + dot(sampleUV - shadowCoords.xy, depthGradient);
            if (sampleDepth < min(reference, 1.0)) {
                probeLinearSum += LinearizeSpotDepth(sampleDepth, nearZ, farZ);
                ++probeHits;
            }
        }
        if (probeHits == 0) return terminatorFade;
        if (probeHits == 5) {
            for (int p = 5; p < 9; ++p) {
                float2 offset = (kProbes[p] + probeJitter) * searchRadiusUV;
                float2 uv = clamp(shadowCoords.xy + offset, 0.5 * texelSize, 1.0 - 0.5 * texelSize);
                float2 sampleUV = (floor(uv / texelSize) + 0.5) * texelSize;
                float sampleDepth = spotShadowMap.SampleLevel(float3(uv, float(index)), 0.0).r;
                float reference = receiverDepth + dot(sampleUV - shadowCoords.xy, depthGradient);
                if (sampleDepth < min(reference, 1.0)) {
                    probeLinearSum += LinearizeSpotDepth(sampleDepth, nearZ, farZ);
                    ++probeHits;
                }
            }
            if (probeHits == 9) {
                float zBlockerProbe = max(probeLinearSum / 9.0, nearZ);
                if (zReceiver <= 2.0 * zBlockerProbe) return 0.0;
            }
        }
    }

    for (int i = 0; i < SPOT_SEARCH_SAMPLES; ++i) {
        float2 offset = (i == 0) ? float2(0.0) : SpotRectSample(i, 2, jitter) * searchRadiusUV;
        float2 uv = clamp(shadowCoords.xy + offset, 0.5 * texelSize, 1.0 - 0.5 * texelSize);
        float2 sampleUV = (floor(uv / texelSize) + 0.5) * texelSize;
        float sampleDepth = spotShadowMap.SampleLevel(float3(uv, float(index)), 0.0).r;
        float reference = receiverDepth + dot(sampleUV - shadowCoords.xy, depthGradient);
        if (sampleDepth < min(reference, 1.0)) {
            blockerLinearSum += LinearizeSpotDepth(sampleDepth, nearZ, farZ);
            ++blockerCount;
        }
    }
    if (blockerCount == 0) return terminatorFade;

    float zBlocker = max(blockerLinearSum / float(blockerCount), nearZ);
    penumbraWorld = max(zReceiver - zBlocker, 0.0) / zBlocker * lightSize;
    if (pp.penumbraLayer >= 0) return 1.0;

    float2 filterRadiusUV = clamp(0.5 * penumbraWorld / frustumSizeAtReceiver, 0.75 * texelSize, 128.0 * texelSize) * grazingFade;
    float sum = 0.0;
    for (int i = 0; i < SPOT_FILTER_SAMPLES; ++i) {
        float2 offset = SpotRectSample(i, 3, jitter.yx) * filterRadiusUV;
        float2 uv = clamp(shadowCoords.xy + offset, 0.5 * texelSize, 1.0 - 0.5 * texelSize);
        float reference = clamp(receiverDepth + dot(uv - shadowCoords.xy, depthGradient), 0.0, 1.0);
        sum += spotShadowCompare.SampleCmp(float3(uv, float(index)), reference);
    }
    return (sum / float(SPOT_FILTER_SAMPLES)) * terminatorFade;
}

public float3 EvaluatePointLights(
    PointLightsParams pp,
    Sampler2DArray spotShadowMap,
    Sampler2DArrayShadow spotShadowCompare,
    Sampler2D ltc1,
    Sampler2D ltc2,
    float2 fragCoordXY,
    float3 normal,
    float3 geomNormal,
    float3 viewDir,
    float3 fragPos,
    float3 albedo,
    float roughness,
    float metallic
) {
    if (pp.pointLightCount <= 0) return float3(0.0);

    float3 planeNormal = cross(ddx(fragPos), ddy(fragPos));
    planeNormal /= max(length(planeNormal), 1e-12);
    if (dot(planeNormal, geomNormal) < 0.0) planeNormal = -planeNormal;
    float2 penumbraWorld;
    if (pp.penumbraLayer >= 0) {
        int i = pp.penumbraLayer;
        SpotLightGPU pl = pp.lights[i];
        float3 toLight = pl.positionAndRange.xyz - fragPos;
        if (length(toLight) >= pl.positionAndRange.w || EvaluateBarnDoors(pl, fragPos) <= 0.0) return float3(0.0);
        SampleSpotShadowPCSS(pp, spotShadowMap, spotShadowCompare, fragCoordXY, i, fragPos, geomNormal, normalize(toLight), planeNormal, penumbraWorld);
        return float3(penumbraWorld / 5.0, 0.0);
    }

    float rawNdotV = dot(normal, viewDir);
    if (rawNdotV <= 0.0) return float3(0.0);
    float NdotV = clamp(rawNdotV, 0.0, 1.0);

    const float LUT_SIZE  = 64.0;
    const float LUT_SCALE = (LUT_SIZE - 1.0) / LUT_SIZE;
    const float LUT_BIAS  = 0.5 / LUT_SIZE;

    float2 ltcUV = float2(clamp(roughness, 0.04, 1.0), sqrt(max(1.0 - NdotV, 0.0)));
    ltcUV = ltcUV * LUT_SCALE + LUT_BIAS;

    float4 t1 = ltc1.Sample(ltcUV);
    float4 t2 = ltc2.Sample(ltcUV);

    // Slang float3x3 takes ROWS; matches GLSL column-constructor mat3(vec3(t1.x,0,t1.y), vec3(0,1,0), vec3(t1.z,0,t1.w))
    float3x3 specMinv = float3x3(
        float3(t1.x, 0.0, t1.z),
        float3( 0.0, 1.0,  0.0),
        float3(t1.y, 0.0, t1.w)
    );
    float3x3 identity3 = float3x3(
        float3(1.0, 0.0, 0.0),
        float3(0.0, 1.0, 0.0),
        float3(0.0, 0.0, 1.0)
    );

    float3 F0 = lerp(float3(0.04), albedo, metallic);
    float3 specScale = F0 * t2.x + (1.0 - F0) * t2.y;
    float3 kD = (1.0 - specScale) * (1.0 - metallic);

    float3 total = float3(0.0);
    int count = min(pp.pointLightCount, MAX_POINT_LIGHTS);
    for (int i = 0; i < MAX_POINT_LIGHTS; ++i) {
        if (i >= count) break;
        SpotLightGPU pl = pp.lights[i];
        float intensity = pl.rightAndIntensity.w;
        if (intensity <= 0.0) continue;

        float3 toLight = pl.positionAndRange.xyz - fragPos;
        float dist = length(toLight);
        float range = max(pl.positionAndRange.w, 1.0);
        if (dist >= range) continue;

        float barnFactor = EvaluateBarnDoors(pl, fragPos);
        if (barnFactor <= 0.0) continue;

        float ratio = dist / range;
        float ratio2 = ratio * ratio;
        float window = clamp(1.0 - ratio2 * ratio2, 0.0, 1.0);
        window *= window;

        float3 corners[4];
        corners[0] = pl.corners[0].xyz;
        corners[1] = pl.corners[1].xyz;
        corners[2] = pl.corners[2].xyz;
        corners[3] = pl.corners[3].xyz;

        float diff = LTC_EvaluateQuad(normal, viewDir, fragPos, identity3, corners);
        float spec = LTC_EvaluateQuad(normal, viewDir, fragPos, specMinv, corners);
        if (diff == 0.0 && spec == 0.0) continue;

        float3 lightDir = toLight / max(dist, 1e-5);
        float shadow = SampleSpotShadowPCSS(pp, spotShadowMap, spotShadowCompare, fragCoordXY, i, fragPos, geomNormal, lightDir, planeNormal, penumbraWorld);
        float3 lightRadiance = pl.colorAndPad.xyz * (intensity * barnFactor * window * shadow);
        total += (kD * albedo * diff + specScale * spec) * lightRadiance;
    }
    return total;
}
