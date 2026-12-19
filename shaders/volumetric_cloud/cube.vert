#version 330 core

layout (location = 0) in vec3 aPos;
layout (location = 1) in vec3 aNormal;

uniform mat4 model;
uniform mat4 view;
uniform mat4 projection;

out vec3 worldNormal;
out vec3 localPosition;
out vec3 worldPosition;

void main()
{
    localPosition = aPos;
    worldPosition = vec3(model * vec4(aPos, 1.0));
    worldNormal = normalize(
        mat3(transpose(inverse(model))) * aNormal
    );

    gl_Position = projection * view * vec4(worldPosition, 1.0);
}