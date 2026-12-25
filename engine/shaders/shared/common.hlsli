// Shared declarations for every Conjure shader (docs/design/02_renderer.md 3.12).
//
// Shaders are written to the HLSL 2018 subset dxc and glslang both accept: no templates, no wave
// intrinsics, no 16-bit types, no enum class. Register space N is descriptor set N on Vulkan
// (registerSpaceIsDescriptorSet = true everywhere), and the SPIR-V binding shifts applied by
// conjure_add_shaders() match NVRHI's default VulkanBindingOffsets (t:0, s:128, b:256, u:384).

#ifndef CONJURE_COMMON_HLSLI
#define CONJURE_COMMON_HLSLI

// Every matrix in a constant or structured buffer is read row by row: HLSL row i is the i-th four floats of
// the memory, so the column-major glm matrices the CPU uploads arrive transposed and transform as
// mul(vector, matrix) (gpu_types.hlsli). The pragma states it in the source because only dxc has a
// command-line switch for it (-Zpr, which the DXIL build also passes); glslang has none and would otherwise
// read every matrix with HLSL's column-major default, the transpose of what D3D12 sees. It must come before
// the first matrix declaration, which is why every shader reaches its matrices through this header. Every shader
// build defines CONJURE_D3D12 or CONJURE_VULKAN (conjure_add_shaders); the native C++ build of the reference tests
// (tests/renderer/hlsl_shim.h, through gtao.hlsli) defines neither, holds no matrix and would warn about an unknown
// pragma.
#if defined(CONJURE_D3D12) || defined(CONJURE_VULKAN)
    #pragma pack_matrix(row_major)
#endif

// Push constants are declared as `CONJURE_PUSH_CONSTANTS(draw_constants, b1) { ... };`: a constant buffer in
// register <slot> of space 0 on D3D12 (root constants through NVRHI), a push-constant block on Vulkan. The
// Vulkan block carries no register: a push-constant block has no descriptor binding, and glslang's
// --hlsl-iomap would decorate it with one (Binding <slot>), which SPIR-V for Vulkan does not allow on a
// push-constant variable (VUID-StandaloneSpirv-DescriptorSet-06491).
#if defined(CONJURE_VULKAN)
    #define CONJURE_PUSH_CONSTANTS(name, slot) [[vk::push_constant]] cbuffer name
#else
    #define CONJURE_PUSH_CONSTANTS(name, slot) cbuffer name : register(slot, space0)
#endif

// The storage image format must match its Vulkan view. glslang and dxc spell the attribute differently.
// Without it, glslang infers R32f or Rgba32f from a float or float4 even for half and UNORM views.
#if defined(CONJURE_GLSLANG)
    #define CONJURE_IMAGE_FORMAT_RGBA16F [[spv::format_rgba16f]]
    #define CONJURE_IMAGE_FORMAT_R16F [[spv::format_r16f]]
    #define CONJURE_IMAGE_FORMAT_R8 [[spv::format_r8]]
#elif defined(CONJURE_VULKAN)
    #define CONJURE_IMAGE_FORMAT_RGBA16F [[vk::image_format("rgba16f")]]
    #define CONJURE_IMAGE_FORMAT_R16F [[vk::image_format("r16f")]]
    #define CONJURE_IMAGE_FORMAT_R8 [[vk::image_format("r8")]]
#else
    #define CONJURE_IMAGE_FORMAT_RGBA16F
    #define CONJURE_IMAGE_FORMAT_R16F
    #define CONJURE_IMAGE_FORMAT_R8
#endif

// NVRHI's Vulkan backend flips Y through a negative viewport height, so clip-space code is shared.
static const float CONJURE_PI = 3.14159265358979323846;

#endif // CONJURE_COMMON_HLSLI
