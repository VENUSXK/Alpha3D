#version 460 core

in vec2 screenUV;
out vec4 FragColor;

uniform sampler2D srcTexture;
uniform vec2 srcTexelSize;
uniform int mipLevel;
uniform float bloomThreshold;
uniform float bloomSoftKnee;

vec3 SoftThreshold(vec3 color) {
    float brightness = max(max(color.r, color.g), color.b);
    float knee = max(bloomThreshold * bloomSoftKnee, 1e-4);
    float soft = clamp(brightness - bloomThreshold + knee, 0.0, 2.0 * knee);
    soft = (soft * soft) / (4.0 * knee + 1e-5);
    float contribution = max(soft, brightness - bloomThreshold) / max(brightness, 1e-5);
    return max(color, vec3(0.0)) * max(contribution, 0.0);
}

float KarisWeight(vec3 c) {
    float luma = dot(max(c, vec3(0.0)), vec3(0.2126, 0.7152, 0.0722));
    return 1.0 / (1.0 + luma);
}

void main() {
    float x = srcTexelSize.x;
    float y = srcTexelSize.y;

    // 13-tap COD: Advanced Warfare downsample pattern
    vec3 a = texture(srcTexture, vec2(screenUV.x - 2.0 * x, screenUV.y + 2.0 * y)).rgb;
    vec3 b = texture(srcTexture, vec2(screenUV.x,           screenUV.y + 2.0 * y)).rgb;
    vec3 c = texture(srcTexture, vec2(screenUV.x + 2.0 * x, screenUV.y + 2.0 * y)).rgb;

    vec3 d = texture(srcTexture, vec2(screenUV.x - 2.0 * x, screenUV.y)).rgb;
    vec3 e = texture(srcTexture, vec2(screenUV.x,           screenUV.y)).rgb;
    vec3 f = texture(srcTexture, vec2(screenUV.x + 2.0 * x, screenUV.y)).rgb;

    vec3 g = texture(srcTexture, vec2(screenUV.x - 2.0 * x, screenUV.y - 2.0 * y)).rgb;
    vec3 h = texture(srcTexture, vec2(screenUV.x,           screenUV.y - 2.0 * y)).rgb;
    vec3 i = texture(srcTexture, vec2(screenUV.x + 2.0 * x, screenUV.y - 2.0 * y)).rgb;

    vec3 j = texture(srcTexture, vec2(screenUV.x - x, screenUV.y + y)).rgb;
    vec3 k = texture(srcTexture, vec2(screenUV.x + x, screenUV.y + y)).rgb;
    vec3 l = texture(srcTexture, vec2(screenUV.x - x, screenUV.y - y)).rgb;
    vec3 m = texture(srcTexture, vec2(screenUV.x + x, screenUV.y - y)).rgb;

    vec3 result;
    if (mipLevel == 0) {
        // Apply soft threshold + Karis average on first mip to suppress HDR fireflies
        a = SoftThreshold(a); b = SoftThreshold(b); c = SoftThreshold(c);
        d = SoftThreshold(d); e = SoftThreshold(e); f = SoftThreshold(f);
        g = SoftThreshold(g); h = SoftThreshold(h); i = SoftThreshold(i);
        j = SoftThreshold(j); k = SoftThreshold(k); l = SoftThreshold(l); m = SoftThreshold(m);

        vec3 g0 = (a + b + d + e) * 0.25;
        vec3 g1 = (b + c + e + f) * 0.25;
        vec3 g2 = (d + e + g + h) * 0.25;
        vec3 g3 = (e + f + h + i) * 0.25;
        vec3 g4 = (j + k + l + m) * 0.25;

        float w0 = KarisWeight(g0) * 0.125;
        float w1 = KarisWeight(g1) * 0.125;
        float w2 = KarisWeight(g2) * 0.125;
        float w3 = KarisWeight(g3) * 0.125;
        float w4 = KarisWeight(g4) * 0.500;

        result = (g0 * w0 + g1 * w1 + g2 * w2 + g3 * w3 + g4 * w4) / max(w0 + w1 + w2 + w3 + w4, 1e-5);
    } else {
        result  = e * 0.125;
        result += (a + c + g + i) * 0.03125;
        result += (b + d + f + h) * 0.0625;
        result += (j + k + l + m) * 0.125;
    }

    FragColor = vec4(max(result, vec3(0.0)), 1.0);
}
