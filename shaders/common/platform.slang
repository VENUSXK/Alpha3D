#pragma once

// Unified cross-API binding macros for OpenGL 4.6 & Vulkan 1.4 (VK_EXT_descriptor_heap + PushData)
// - Descriptor Set 0: ConstantBuffers (UBOs, bindings 1..15; binding 0 reserved for OpenGL PushConstant UBO)
// - Descriptor Set 1: Sampled / Combined Textures (bindings 0..31)
// In OpenGL 4.6 output, `compile_shaders.ps1` strips `, set = 1` so UBOs map to GL UBO bindings 0..15
// and Textures map to GL texture units 0..31 with zero compiler warnings.
#ifdef TARGET_OPENGL
#define A3_PUSH_CONSTANT [[vk::binding(0, 0)]]
#else
#define A3_PUSH_CONSTANT [[vk::push_constant]]
#endif

#define A3_UBO(slot)     [[vk::binding(slot, 0)]]
#define A3_TEX(slot)     [[vk::binding(slot, 1)]]
