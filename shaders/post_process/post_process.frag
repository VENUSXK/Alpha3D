#version 460 core

in vec2 screenUV;
out vec4 FragColor;

uniform sampler2D hdrSceneTexture;
uniform sampler2D bloomTexture;
uniform bool enableBloom;
uniform float bloomIntensity;
uniform float exposure;
uniform float gamma;
uniform int toneMappingMode; // 0 = Reinhard, 1 = ACES Filmic

vec3 ACESFilm(vec3 x) {
    const float a = 2.51;
    const float b = 0.03;
    const float c = 2.43;
    const float d = 0.59;
    const float e = 0.14;
    return clamp((x * (a * x + b)) / (x * (c * x + d) + e), 0.0, 1.0);
}

void main() {
    vec3 hdrColor = max(texture(hdrSceneTexture, screenUV).rgb, vec3(0.0));
    if (enableBloom && bloomIntensity > 0.0) {
        vec3 bloomColor = max(texture(bloomTexture, screenUV).rgb, vec3(0.0));
        hdrColor += bloomColor * bloomIntensity;
    }
    vec3 color = hdrColor * exp2(exposure);
    if (toneMappingMode == 1) {
        color = ACESFilm(color * 0.6);
    } else {
        color = color / (color + vec3(1.0));
    }
    color = pow(max(color, vec3(0.0)), vec3(1.0 / max(gamma, 0.0001)));
    FragColor = vec4(color, 1.0);
}
