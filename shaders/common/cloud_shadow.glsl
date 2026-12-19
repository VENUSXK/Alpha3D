uniform bool useCloudShadow;
uniform sampler2DArray cloudShadowMap;
uniform mat4 cloudShadowViewProjections[2];
uniform float cloudShadowDepthRange;
uniform float cloudShadowStrength;

float SampleCloudShadowLayer(int layer, vec3 worldPosition, out vec2 uv) {
    vec4 shadowPos = cloudShadowViewProjections[layer] * vec4(worldPosition, 1.0);
    vec3 shadowCoords = shadowPos.xyz / shadowPos.w * 0.5 + 0.5;
    uv = shadowCoords.xy;
    if (any(lessThan(shadowCoords.xy, vec2(0.0))) || any(greaterThan(shadowCoords.xy, vec2(1.0)))) return 1.0;
    if (shadowCoords.z <= 0.0) return 1.0;

    vec3 beerData = texture(cloudShadowMap, vec3(shadowCoords.xy, float(layer))).rgb;
    float frontDepth = beerData.r;
    float meanExtinction = beerData.g;
    float maxOpticalDepth = beerData.b;

    float depthIntoCloud = max(shadowCoords.z - frontDepth, 0.0) * cloudShadowDepthRange;
    float opticalDepth = min(depthIntoCloud * meanExtinction, maxOpticalDepth);
    return exp(-opticalDepth);
}

float SampleCloudShadow(vec3 worldPosition) {
    if (!useCloudShadow || cloudShadowStrength <= 0.0) return 1.0;

    vec2 uv0, uv1;
    float shadow0 = SampleCloudShadowLayer(0, worldPosition, uv0);
    float shadow1 = SampleCloudShadowLayer(1, worldPosition, uv1);

    vec2 edge0 = min(uv0, 1.0 - uv0);
    float weight0 = smoothstep(0.0, 0.15, min(edge0.x, edge0.y));

    vec2 edge1 = min(uv1, 1.0 - uv1);
    float weight1 = smoothstep(0.0, 0.08, min(edge1.x, edge1.y));

    float farShadow = mix(1.0, shadow1, weight1);
    float transmittance = mix(farShadow, shadow0, weight0);
    return mix(1.0, transmittance, cloudShadowStrength);
}
