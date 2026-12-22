#include "platform.slang"

struct ConvolutionUBO {
    float4x4 projection;
};

struct IrradiancePushData {
    float4x4 view;
};

A3_UBO(1) ConstantBuffer<ConvolutionUBO> g_conv;
A3_PUSH_CONSTANT ConstantBuffer<IrradiancePushData> g_push;
A3_TEX(0) SamplerCube environmentMap;

static const float PI = 3.14159265359;

struct VSInput {
    [[vk::location(0)]] float3 aPos;
};

struct VSOutput {
    float4 svPosition : SV_Position;
    float3 localPos   : TEXCOORD0;
};

[shader("vertex")]
VSOutput vertexMain(VSInput input) {
    VSOutput o;
    o.localPos = input.aPos;
    o.svPosition = mul(mul(g_conv.projection, g_push.view), float4(input.aPos, 1.0));
    return o;
}

[shader("fragment")]
float4 fragmentMain(VSOutput input) : SV_Target0 {
    float3 normal = normalize(input.localPos);
    float3 up = normalize(float3(0.0, 1.0, 0.0));
    float3 right = normalize(cross(up, normal));
    up = normalize(cross(normal, right));
    float3 irradiance = float3(0.0);

    float n_total = 0.0;
    float sampleDelta = 0.025;
    for (float phi = 0.0; phi < PI * 2.0; phi += sampleDelta) {
        for (float theta = 0.0; theta < PI * 0.5; theta += sampleDelta) {
            float3 tangent = float3(sin(theta) * cos(phi), sin(theta) * sin(phi), cos(theta));
            float3 direction = tangent.x * right + tangent.y * up + tangent.z * normal;
            irradiance += environmentMap.Sample(direction).rgb * cos(theta) * sin(theta);
            n_total += 1.0;
        }
    }

    irradiance = irradiance * PI / n_total;
    return float4(irradiance, 1.0);
}
