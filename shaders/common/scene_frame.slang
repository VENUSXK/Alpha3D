module scene_frame;

import sky_ibl;
import surface_shadow;
import point_light;
import gtao_sampling;
import aerial_perspective;

public struct SceneFrameUBO {
    public float4x4 view;
    public float4x4 projection;
    public float4x4 environmentRotation;
    public float3 viewPos;
    public float groundIntersectionAngle;
    public float3 sunDirection;
    public int outputLinear;
    public float3 lightIntensity;
    public int useDirectionalLight;
    public float3 lightPos;
    public float _framePad0;
    public SkyIBLParams skyIBL;
    public SurfaceShadowParams surfaceShadow;
    public AnalyticCloudShadowParams analyticCloud;
    public PointLightsParams pointLights;
    public GTAOSamplingParams gtao;
    public AerialPerspectiveParams aerial;
};

public struct ObjectPushData {
    public float4x4 model;
    public float4x4 normalMatrix;
};

public struct MeshMaterialUBO {
    public float3 baseColorFactor;
    public float roughnessFactor;
    public float3 emissiveFactor;
    public float metallicFactor;
    public float emissiveStrength;
    public float normalScale;
    public float occlusionStrength;
    public int isFloodLight;
    public int isFloodGlass;
    public int hasNormalMap;
    public int useCustomMaterial;
    public int _matPad0;
};
