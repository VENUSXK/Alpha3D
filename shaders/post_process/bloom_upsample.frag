#version 460 core

in vec2 screenUV;
out vec4 FragColor;

uniform sampler2D srcTexture;
uniform float filterRadius;
uniform float aspectRatio;

void main() {
    float x = filterRadius / max(aspectRatio, 1e-4);
    float y = filterRadius;

    // 3x3 tent filter for smooth, artifact-free upsampling
    vec3 a = texture(srcTexture, vec2(screenUV.x - x, screenUV.y + y)).rgb;
    vec3 b = texture(srcTexture, vec2(screenUV.x,     screenUV.y + y)).rgb;
    vec3 c = texture(srcTexture, vec2(screenUV.x + x, screenUV.y + y)).rgb;

    vec3 d = texture(srcTexture, vec2(screenUV.x - x, screenUV.y)).rgb;
    vec3 e = texture(srcTexture, vec2(screenUV.x,     screenUV.y)).rgb;
    vec3 f = texture(srcTexture, vec2(screenUV.x + x, screenUV.y)).rgb;

    vec3 g = texture(srcTexture, vec2(screenUV.x - x, screenUV.y - y)).rgb;
    vec3 h = texture(srcTexture, vec2(screenUV.x,     screenUV.y - y)).rgb;
    vec3 i = texture(srcTexture, vec2(screenUV.x + x, screenUV.y - y)).rgb;

    vec3 upsample = e * 4.0;
    upsample += (b + d + f + h) * 2.0;
    upsample += (a + c + g + i);
    upsample *= (1.0 / 16.0);

    FragColor = vec4(max(upsample, vec3(0.0)), 1.0);
}
