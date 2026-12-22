#include "platform.slang"

struct ShadowPassUBO {
    float4x4 shadowViewProjection;
    float4 spotEmitter; // World center (xyz) and cover radius (w). Zero radius for sunlight.
};

struct ShadowPushData {
    float4x4 model;
    int isFloodGlass;
    int _pad0;
    int _pad1;
    int _pad2;
};

A3_UBO(1) ConstantBuffer<ShadowPassUBO> g_shadow;
A3_PUSH_CONSTANT ConstantBuffer<ShadowPushData> g_push;

struct VSInput {
    [[vk::location(0)]] float3 vertexPosition;
};

[shader("vertex")]
float4 vertexMain(VSInput input) : SV_Position {
    float4 worldPos = mul(g_push.model, float4(input.vertexPosition, 1.0));
    if (g_push.isFloodGlass != 0 && distance(worldPos.xyz, g_shadow.spotEmitter.xyz) < g_shadow.spotEmitter.w) {
        return float4(2.0, 2.0, 2.0, 1.0);
    }
    return mul(g_shadow.shadowViewProjection, worldPos);
}

[shader("fragment")]
void fragmentMain() {
}
