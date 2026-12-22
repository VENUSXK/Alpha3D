module aerial_perspective;

public struct AerialPerspectiveParams {
    public float2 aerialViewportSize;
    public float maxDistance;
    public float distanceScale;
    public int sliceCount;
    public int aerialEnabled;
    public float2 _aerialPad;
};

public float3 ApplyAerialPerspective(
    AerialPerspectiveParams params,
    Sampler3D aerialPerspectiveVolume,
    float2 fragCoordXY,
    float3 surfaceColor,
    float3 worldPos,
    float3 cameraPos
) {
    if (params.aerialEnabled == 0 || params.maxDistance <= 0.0) return surfaceColor;

    float2 screenUV = fragCoordXY / max(params.aerialViewportSize, float2(1.0));
    float effectiveDistance = length(worldPos - cameraPos) * max(params.distanceScale, 0.0);

    float sliceCount = float(max(params.sliceCount, 1));
    float firstSlice = 0.5 / sliceCount;
    float lastSlice = 1.0 - firstSlice;

    float slice = sqrt(clamp(effectiveDistance / params.maxDistance, 0.0, 1.0));
    float4 aerialPerspective = aerialPerspectiveVolume.Sample(float3(screenUV, clamp(slice, firstSlice, lastSlice)));

    float firstSliceDepth = params.maxDistance * firstSlice * firstSlice;
    float nearWeight = clamp(effectiveDistance / max(firstSliceDepth, 1e-6), 0.0, 1.0);
    aerialPerspective *= nearWeight;

    return aerialPerspective.rgb + surfaceColor * (1.0 - aerialPerspective.a);
}
