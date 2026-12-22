module fullscreen;

public struct FullscreenVSOutput {
    public float4 svPosition : SV_Position;
    public float2 screenUV   : TEXCOORD0;
};

public FullscreenVSOutput EvalFullscreenTriangle(uint vertexID) {
    FullscreenVSOutput o;
    float2 pos = float2(float((vertexID << 1) & 2u), float(vertexID & 2u));
    o.screenUV = pos;
    o.svPosition = float4(pos * 2.0 - 1.0, 0.0, 1.0);
    return o;
}
