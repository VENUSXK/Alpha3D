uniform bool useGTAO;
uniform bool useContactShadows;
uniform bool gtaoMultiBounce;
uniform bool gtaoDebugView;
uniform vec2 gtaoViewportSize;
uniform sampler2D gtaoTexture;

float SampleScreenGTAO() {
    if (!useGTAO) return 1.0;
    vec2 uv = clamp(gl_FragCoord.xy / max(gtaoViewportSize, vec2(1.0)), vec2(0.0), vec2(1.0));
    return texture(gtaoTexture, uv).r;
}

float SampleContactShadow() {
    if (!useContactShadows) return 1.0;
    vec2 uv = clamp(gl_FragCoord.xy / max(gtaoViewportSize, vec2(1.0)), vec2(0.0), vec2(1.0));
    return texture(gtaoTexture, uv).g;
}

// Jimenez 2016 Multi-Bounce AO colored approximation
vec3 MultiBounceGTAO(float ao, vec3 albedo) {
    if (!gtaoMultiBounce) return vec3(ao);
    vec3 a =  2.0404 * albedo - 0.3324;
    vec3 b = -4.7951 * albedo + 0.6417;
    vec3 c =  2.7552 * albedo + 0.6903;
    return max(vec3(ao), ((ao * a + b) * ao + c) * ao);
}
