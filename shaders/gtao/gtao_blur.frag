#version 460 core

in vec2 screenUV;
out vec2 FragAO;

uniform sampler2D aoInputTex;
uniform sampler2D sceneDepthTex;
uniform mat4 invProjection;
uniform vec2 blurDirection; // (1/w, 0) for horizontal, (0, 1/h) for vertical

float LinearViewDepth(vec2 uv) {
    float d = textureLod(sceneDepthTex, uv, 0.0).r;
    if (d >= 0.99999) return 1e6;
    vec4 ndc = vec4(uv * 2.0 - 1.0, d * 2.0 - 1.0, 1.0);
    vec4 viewH = invProjection * ndc;
    return -viewH.z / max(viewH.w, 1e-6);
}

void main() {
    vec2 centerSample = textureLod(aoInputTex, screenUV, 0.0).rg;
    float centerDepth = LinearViewDepth(screenUV);
    if (centerDepth >= 5e5) {
        FragAO = vec2(1.0);
        return;
    }

    const float spatialWeights[3] = float[3](0.40, 0.24, 0.06);
    float depthThreshold = max(centerDepth * 0.04, 0.08);
    float invDepthThreshold = 1.0 / depthThreshold;

    float aoSum = centerSample.r * spatialWeights[0];
    float weightSum = spatialWeights[0];

    for (int i = 1; i <= 2; ++i) {
        vec2 offset = blurDirection * float(i);

        vec2 uvPos = clamp(screenUV + offset, vec2(0.0), vec2(1.0));
        float dPos = LinearViewDepth(uvPos);
        float wPos = spatialWeights[i] * exp(-abs(dPos - centerDepth) * invDepthThreshold);
        aoSum += textureLod(aoInputTex, uvPos, 0.0).r * wPos;
        weightSum += wPos;

        vec2 uvNeg = clamp(screenUV - offset, vec2(0.0), vec2(1.0));
        float dNeg = LinearViewDepth(uvNeg);
        float wNeg = spatialWeights[i] * exp(-abs(dNeg - centerDepth) * invDepthThreshold);
        aoSum += textureLod(aoInputTex, uvNeg, 0.0).r * wNeg;
        weightSum += wNeg;
    }

    // Keep contact shadow (G) sharp (TAA smooths its per-frame jitter); bilateral-blur GTAO (R)
    FragAO = vec2(clamp(aoSum / max(weightSum, 1e-5), 0.0, 1.0), centerSample.g);
}
