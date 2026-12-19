#version 460 core

in vec2 screenUV;
out vec4 FragColor;

uniform sampler2D currentColorTex;
uniform sampler2D historyColorTex;
uniform sampler2D sceneDepthTex;

uniform mat4 invCurrViewProj;
uniform mat4 prevViewProj;
uniform mat4 invCurrProjection;
uniform mat4 invCurrView;
uniform vec3 prevCameraPos;

uniform float blendFactor;
uniform float varianceGamma;
uniform bool historyValid;

vec3 RGBToYCoCg(vec3 c) {
    return vec3(
         0.25 * c.r + 0.5 * c.g + 0.25 * c.b,
         0.5  * c.r             - 0.5  * c.b,
        -0.25 * c.r + 0.5 * c.g - 0.25 * c.b
    );
}

vec3 YCoCgToRGB(vec3 c) {
    return vec3(
        c.x + c.y - c.z,
        c.x + c.z,
        c.x - c.y - c.z
    );
}

// Karis tone-weight to prevent bright HDR highlights from flickering during temporal accumulation
vec3 ToneCompress(vec3 c) {
    float luma = dot(max(c, vec3(0.0)), vec3(0.2126, 0.7152, 0.0722));
    return max(c, vec3(0.0)) / (1.0 + luma);
}

vec3 ToneExpand(vec3 c) {
    float luma = dot(max(c, vec3(0.0)), vec3(0.2126, 0.7152, 0.0722));
    return max(c, vec3(0.0)) / max(1.0 - luma, 1e-4);
}

// 5-tap Catmull-Rom filter for sharp history sampling without TAA blur
vec3 SampleTextureCatmullRom(sampler2D tex, vec2 uv, vec2 texSize) {
    vec2 samplePos = uv * texSize;
    vec2 texPos1 = floor(samplePos - 0.5) + 0.5;
    vec2 f = samplePos - texPos1;

    vec2 w0 = f * (-0.5 + f * (1.0 - 0.5 * f));
    vec2 w1 = 1.0 + f * f * (-2.5 + 1.5 * f);
    vec2 w2 = f * (0.5 + f * (2.0 - 1.5 * f));
    vec2 w3 = f * f * (-0.5 + 0.5 * f);

    vec2 w12 = w1 + w2;
    vec2 offset12 = w2 / max(w12, vec2(1e-5));

    vec2 texPos0 = (texPos1 - 1.0) / texSize;
    vec2 texPos3 = (texPos1 + 2.0) / texSize;
    vec2 texPos12 = (texPos1 + offset12) / texSize;

    vec3 result = vec3(0.0);
    result += texture(tex, vec2(texPos12.x, texPos0.y)).rgb * (w12.x * w0.y);
    result += texture(tex, vec2(texPos0.x, texPos12.y)).rgb * (w0.x * w12.y);
    result += texture(tex, vec2(texPos12.x, texPos12.y)).rgb * (w12.x * w12.y);
    result += texture(tex, vec2(texPos3.x, texPos12.y)).rgb * (w3.x * w12.y);
    result += texture(tex, vec2(texPos12.x, texPos3.y)).rgb * (w12.x * w3.y);

    float totalWeight = w12.x * w0.y + w0.x * w12.y + w12.x * w12.y + w3.x * w12.y + w12.x * w3.y;
    return max(result / max(totalWeight, 1e-5), vec3(0.0));
}

void main() {
    vec3 currentColor = max(texture(currentColorTex, screenUV).rgb, vec3(0.0));
    if (!historyValid) {
        FragColor = vec4(currentColor, 1.0);
        return;
    }

    vec2 texSize = vec2(textureSize(currentColorTex, 0));
    vec2 invTexSize = 1.0 / texSize;

    // 3x3 closest depth dilation to prevent silhouette ghosting
    float closestDepth = 1.0;
    vec2 bestUV = screenUV;
    for (int y = -1; y <= 1; ++y) {
        for (int x = -1; x <= 1; ++x) {
            vec2 sampleUV = clamp(screenUV + vec2(float(x), float(y)) * invTexSize, vec2(0.0), vec2(1.0));
            float d = texture(sceneDepthTex, sampleUV).r;
            if (d < closestDepth) {
                closestDepth = d;
                bestUV = sampleUV;
            }
        }
    }

    // Reconstruct previous-frame UV
    vec2 prevUV;
    if (closestDepth < 0.99999) {
        vec4 clipPos = vec4(bestUV * 2.0 - 1.0, closestDepth * 2.0 - 1.0, 1.0);
        vec4 worldH = invCurrViewProj * clipPos;
        vec3 worldPos = worldH.xyz / worldH.w;
        vec4 prevClip = prevViewProj * vec4(worldPos, 1.0);
        if (prevClip.w <= 0.0) {
            FragColor = vec4(currentColor, 1.0);
            return;
        }
        vec2 prevBestUV = (prevClip.xy / prevClip.w) * 0.5 + 0.5;
        vec2 velocity = bestUV - prevBestUV;
        prevUV = screenUV - velocity;
    } else {
        vec4 viewH = invCurrProjection * vec4(screenUV * 2.0 - 1.0, 0.0, 1.0);
        vec3 viewDir = normalize(viewH.xyz / viewH.w);
        vec3 worldDir = normalize((invCurrView * vec4(viewDir, 0.0)).xyz);
        vec4 prevClip = prevViewProj * vec4(prevCameraPos + worldDir * 10000.0, 1.0);
        if (prevClip.w <= 0.0) {
            FragColor = vec4(currentColor, 1.0);
            return;
        }
        prevUV = (prevClip.xy / prevClip.w) * 0.5 + 0.5;
    }

    if (any(lessThan(prevUV, vec2(0.0))) || any(greaterThan(prevUV, vec2(1.0)))) {
        FragColor = vec4(currentColor, 1.0);
        return;
    }

    // 3x3 neighborhood variance clipping in Karis-compressed YCoCg space
    vec3 m1 = vec3(0.0);
    vec3 m2 = vec3(0.0);
    for (int y = -1; y <= 1; ++y) {
        for (int x = -1; x <= 1; ++x) {
            vec2 sampleUV = clamp(screenUV + vec2(float(x), float(y)) * invTexSize, vec2(0.0), vec2(1.0));
            vec3 c = RGBToYCoCg(ToneCompress(texture(currentColorTex, sampleUV).rgb));
            m1 += c;
            m2 += c * c;
        }
    }
    m1 /= 9.0;
    vec3 sigma = sqrt(max(m2 / 9.0 - m1 * m1, vec3(0.0)));
    vec3 boxMin = m1 - varianceGamma * sigma;
    vec3 boxMax = m1 + varianceGamma * sigma;

    vec3 historyRGB = SampleTextureCatmullRom(historyColorTex, prevUV, texSize);
    vec3 historyYCoCg = clamp(RGBToYCoCg(ToneCompress(historyRGB)), boxMin, boxMax);
    vec3 currentYCoCg = RGBToYCoCg(ToneCompress(currentColor));

    vec3 resolvedYCoCg = mix(historyYCoCg, currentYCoCg, clamp(blendFactor, 0.005, 1.0));
    vec3 resolvedRGB = ToneExpand(max(YCoCgToRGB(resolvedYCoCg), vec3(0.0)));

    FragColor = vec4(resolvedRGB, 1.0);
}
