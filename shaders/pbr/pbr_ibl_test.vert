#version 330 core
layout (location = 0) in vec3 aPos;
layout (location = 1) in vec3 aNormal;
layout (location = 2) in vec2 aTexCoords;
layout (location = 3) in vec3 aTangent;
layout (location = 4) in float aTangentSign;

uniform mat4 model;
uniform mat4 view;
uniform mat4 projection;
uniform mat3 normalMatrix;

out vec3 FragPos;  
out vec3 Normal;
out vec2 TexCoords;
out mat3 TBN;

invariant gl_Position;

void main()
{
    vec3 N = normalize(normalMatrix * aNormal);
    vec3 T = mat3(model) * aTangent;
    T -= dot(T, N) * N;
    if (dot(T, T) < 1e-8) {
        vec3 reference = abs(N.y) < 0.999 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0);
        T = cross(reference, N);
    }
    T = normalize(T);
    float handedness = aTangentSign * (determinant(mat3(model)) < 0.0 ? -1.0 : 1.0);
    TBN = mat3(T, cross(N, T) * handedness, N);
    vec4 worldPosition = model * vec4(aPos, 1.0);
    gl_Position = projection * view * worldPosition;
    
    FragPos = worldPosition.xyz;
    
    Normal = normalMatrix * aNormal;
    
    TexCoords = aTexCoords;
}