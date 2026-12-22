#include "platform.slang"

struct DepthPrepassViewUBO {
    float4x4 view;
    float4x4 projection;
};

struct DepthPrepassObjectPush {
    float4x4 model;
};

A3_UBO(1) ConstantBuffer<DepthPrepassViewUBO> g_view;
A3_PUSH_CONSTANT ConstantBuffer<DepthPrepassObjectPush> g_push;

struct VSInput {
    [[vk::location(0)]] float3 aPos;
};

[shader("vertex")]
float4 vertexMain(VSInput input) : SV_Position {
    float4 worldPosition = mul(g_push.model, float4(input.aPos, 1.0));
    return mul(mul(g_view.projection, g_view.view), worldPosition);
}

[shader("fragment")]
void fragmentMain() {
}
