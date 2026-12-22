module gtao_sampling;

public struct GTAOSamplingParams {
    public float2 gtaoViewportSize;
    public int useGTAO;
    public int useContactShadows;
    public int multiBounce;
    public int debugView;
    public float2 _gtaoPad;
};

public float SampleScreenGTAO(GTAOSamplingParams params, Sampler2D gtaoTexture, float2 fragCoordXY) {
    if (params.useGTAO == 0) return 1.0;
    float2 uv = clamp(fragCoordXY / max(params.gtaoViewportSize, float2(1.0)), float2(0.0), float2(1.0));
    return gtaoTexture.Sample(uv).r;
}

public float SampleContactShadow(GTAOSamplingParams params, Sampler2D gtaoTexture, float2 fragCoordXY) {
    if (params.useContactShadows == 0) return 1.0;
    float2 uv = clamp(fragCoordXY / max(params.gtaoViewportSize, float2(1.0)), float2(0.0), float2(1.0));
    return gtaoTexture.Sample(uv).g;
}

public float3 MultiBounceGTAO(GTAOSamplingParams params, float ao, float3 albedo) {
    if (params.multiBounce == 0) return float3(ao);
    float3 a =  2.0404 * albedo - 0.3324;
    float3 b = -4.7951 * albedo + 0.6417;
    float3 c =  2.7552 * albedo + 0.6903;
    return max(float3(ao), ((ao * a + b) * ao + c) * ao);
}
