uniform bool useAerialPerspective;
uniform sampler3D aerialPerspectiveVolume;
uniform vec3 aerialPerspectiveViewportSize;
uniform float aerialPerspectiveMaxDistance;
uniform float aerialPerspectiveDistanceScale;
uniform int aerialPerspectiveSliceCount;

vec3 ApplyAerialPerspective(vec3 surfaceColor, vec3 worldPos, vec3 cameraPos) {
    if (!useAerialPerspective || aerialPerspectiveMaxDistance <= 0.0) return surfaceColor;

    vec2 screenUV = gl_FragCoord.xy / aerialPerspectiveViewportSize.xy;
    float effectiveDistance = length(worldPos - cameraPos) * max(aerialPerspectiveDistanceScale, 0.0);

    float sliceCount = float(max(aerialPerspectiveSliceCount, 1));
    float firstSlice = 0.5 / sliceCount;
    float lastSlice = 1.0 - firstSlice;

    float slice = sqrt(clamp(effectiveDistance / aerialPerspectiveMaxDistance, 0.0, 1.0));
    vec4 aerialPerspective = texture(aerialPerspectiveVolume, vec3(screenUV, clamp(slice, firstSlice, lastSlice)));

    float firstSliceDepth = aerialPerspectiveMaxDistance * firstSlice * firstSlice;
    float nearWeight = clamp(effectiveDistance / max(firstSliceDepth, 1e-6), 0.0, 1.0);
    aerialPerspective *= nearWeight;

    return aerialPerspective.rgb + surfaceColor * (1.0 - aerialPerspective.a);
}
