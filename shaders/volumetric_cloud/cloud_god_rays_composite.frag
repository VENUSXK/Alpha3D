#version 460 core

in vec2 screenUV;
out vec4 FragColor;

uniform sampler2D godRayTexture;

void main() {
    FragColor = texture(godRayTexture, screenUV);
}
