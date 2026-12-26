#pragma once
// What both host GPU renderers share (Persona 2's GpuRenderer, the 3DS PicaGpu): the SDL_gpu device, shaders
// from HLSL (compiled at run time to DXBC for D3D12 on Windows, SPIR-V compiled at build time elsewhere,
// cmake/gpu_spirv.cmake), textures and transfer buffers. Needs SDL3.

#include <cstddef>
#include <cstdint>
#include <string>

#include <SDL3/SDL_gpu.h>

namespace personarm::gpu_device {

/// The shader format this platform's renderers are built for (DXBC on Windows, SPIR-V elsewhere).
SDL_GPUShaderFormat ShaderFormat();

/// `shared` when it takes this platform's shaders (a window's SDL GPU renderer), else a device of its own
/// (*own = true: the caller destroys it). Null + err when there is none.
SDL_GPUDevice* Open(SDL_GPUDevice* shared, bool* own, std::string* err);

/// One shader: `hlsl` compiled on Windows, `spirv` (spirv_bytes long, from gpu_spirv.cmake) elsewhere.
/// `samplers` and `uniforms` are the counts of texture-sampler pairs and uniform buffers it declares.
SDL_GPUShader* Compile(SDL_GPUDevice* dev, const char* hlsl, const uint32_t* spirv, size_t spirv_bytes, bool vertex,
                       uint32_t samplers, uint32_t uniforms, std::string* err);

/// A 2D texture of one level.
SDL_GPUTexture* MakeTexture(SDL_GPUDevice* dev, SDL_GPUTextureFormat f, uint32_t usage, uint32_t w, uint32_t h);

/// Makes `b` at least `need` bytes (doubling), keeping it when it already is. False when it cannot.
bool GrowTransfer(SDL_GPUDevice* dev, SDL_GPUTransferBuffer*& b, uint32_t& size, uint32_t need, SDL_GPUTransferBufferUsage usage);
bool GrowBuffer(SDL_GPUDevice* dev, SDL_GPUBuffer*& b, uint32_t& size, uint32_t need, SDL_GPUBufferUsageFlags usage);

} // namespace personarm::gpu_device
