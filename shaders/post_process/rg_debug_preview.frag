#version 460 core

in vec2 screenUV;
out vec4 FragColor;

uniform sampler2D        uTex2D;
uniform sampler2DArray   uTex2DArray;
uniform sampler3D        uTex3D;
uniform samplerCube      uTexCube;
uniform samplerCubeArray uTexCubeArray;

uniform int   uSourceType;     // 0=Tex2D, 1=Tex2DArray, 2=Tex3D, 3=TexCube, 4=TexCubeArray
uniform int   uLayerOrSlice;   // layer index for 2DArray/CubeArray, slice index for 3D
uniform int   uDepthOrLayers;  // total slices/layers
uniform int   uCubeFace;       // 0..5 (+X, -X, +Y, -Y, +Z, -Z)
uniform float uMipLevel;
uniform int   uChannelMode;    // 0=Auto, 1=R, 2=G, 3=B, 4=A
uniform int   uChannelCount;   // 1, 2, 3, or 4
uniform bool  uIsDepth;
uniform bool  uRemapDepth;
uniform float uDepthPower;
uniform bool  uTonemapHDR;
uniform float uExposure;
uniform bool  uDrawBorder;
uniform vec2  uViewportSize;

vec3 CubeFaceDirection(int face, vec2 uv) {
    vec2 p = uv * 2.0 - 1.0;
    if (face == 0) return normalize(vec3( 1.0, -p.y, -p.x));
    if (face == 1) return normalize(vec3(-1.0, -p.y,  p.x));
    if (face == 2) return normalize(vec3( p.x,  1.0,  p.y));
    if (face == 3) return normalize(vec3( p.x, -1.0, -p.y));
    if (face == 4) return normalize(vec3( p.x, -p.y,  1.0));
    return normalize(vec3(-p.x, -p.y, -1.0));
}

void main() {
    if (uDrawBorder && uViewportSize.x > 4.0 && uViewportSize.y > 4.0) {
        vec2 px = screenUV * uViewportSize;
        if (px.x < 2.0 || px.y < 2.0 || px.x > uViewportSize.x - 2.0 || px.y > uViewportSize.y - 2.0) {
            FragColor = vec4(0.95, 0.78, 0.25, 1.0);
            return;
        }
    }

    vec4 s = vec4(0.0, 0.0, 0.0, 1.0);
    if (uSourceType == 0) {
        s = textureLod(uTex2D, screenUV, uMipLevel);
    } else if (uSourceType == 1) {
        s = textureLod(uTex2DArray, vec3(screenUV, float(uLayerOrSlice)), uMipLevel);
    } else if (uSourceType == 2) {
        float w = (float(uLayerOrSlice) + 0.5) / max(float(uDepthOrLayers), 1.0);
        s = textureLod(uTex3D, vec3(screenUV, clamp(w, 0.0, 1.0)), uMipLevel);
    } else if (uSourceType == 3) {
        vec3 dir = CubeFaceDirection(uCubeFace, screenUV);
        s = textureLod(uTexCube, dir, uMipLevel);
    } else if (uSourceType == 4) {
        vec3 dir = CubeFaceDirection(uCubeFace, screenUV);
        s = textureLod(uTexCubeArray, vec4(dir, float(uLayerOrSlice)), uMipLevel);
    }

    vec3 color = s.rgb;
    if (uIsDepth) {
        float d = clamp(s.r, 0.0, 1.0);
        if (uRemapDepth) {
            d = 1.0 - pow(clamp(1.0 - d, 0.0, 1.0), max(uDepthPower, 1.0));
        }
        color = vec3(d);
    } else if (uChannelMode == 1) {
        color = vec3(s.r);
    } else if (uChannelMode == 2) {
        color = vec3(s.g);
    } else if (uChannelMode == 3) {
        color = vec3(s.b);
    } else if (uChannelMode == 4) {
        color = vec3(s.a);
    } else {
        if (uChannelCount == 1) {
            color = vec3(s.r);
        } else if (uChannelCount == 2) {
            color = vec3(s.r, s.g, 0.0);
        }
    }

    if (!uIsDepth) {
        color *= exp2(uExposure);
        if (uTonemapHDR) {
            color = color / (vec3(1.0) + max(color, vec3(0.0)));
            color = pow(max(color, vec3(0.0)), vec3(1.0 / 2.2));
        }
    }

    FragColor = vec4(clamp(color, 0.0, 1.0), 1.0);
}
