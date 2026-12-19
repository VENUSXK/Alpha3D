#version 330 core
layout(location = 0) in vec3 vertexPosition;
uniform mat4 model;
uniform mat4 shadowViewProjection;
struct Material {
    bool isFloodGlass;
};
uniform Material material;
uniform vec4 spotEmitter; // World center and cover radius. Zero radius for sunlight.

void main() {
    vec4 worldPos = model * vec4(vertexPosition, 1.0);
    // Each glass panel is a separate connected piece of the shared glass mesh.
    if (material.isFloodGlass && distance(worldPos.xyz, spotEmitter.xyz) < spotEmitter.w) {
        gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
        return;
    }
    gl_Position = shadowViewProjection * worldPos;
}