#include "rendering/gpu_device.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cstring>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3dcompiler.h>
#endif

namespace personarm::gpu_device {

SDL_GPUShaderFormat ShaderFormat() {
#ifdef _WIN32
    return SDL_GPU_SHADERFORMAT_DXBC;
#else
    return SDL_GPU_SHADERFORMAT_SPIRV;
#endif
}

SDL_GPUDevice* Open(SDL_GPUDevice* shared, bool* own, std::string* err) {
    *own = !(shared && (SDL_GetGPUShaderFormats(shared) & ShaderFormat()));
    SDL_GPUDevice* dev = *own ? SDL_CreateGPUDevice(ShaderFormat(), false, nullptr) : shared;
    if (!dev) *err = std::string("SDL_CreateGPUDevice: ") + SDL_GetError();
    return dev;
}

SDL_GPUShader* Compile(SDL_GPUDevice* dev, const char* hlsl, const void* code, size_t code_bytes, bool vertex,
                       uint32_t samplers, uint32_t uniforms, std::string* err) {
    SDL_GPUShaderCreateInfo info{};
    info.entrypoint = "main";
    info.format = ShaderFormat();
    info.stage = vertex ? SDL_GPU_SHADERSTAGE_VERTEX : SDL_GPU_SHADERSTAGE_FRAGMENT;
    info.num_samplers = samplers;
    info.num_uniform_buffers = uniforms;
    if (code && code_bytes) {
        info.code_size = code_bytes;
        info.code = static_cast<const Uint8*>(code);
        SDL_GPUShader* sh = SDL_CreateGPUShader(dev, &info);
        if (!sh) *err = SDL_GetError();
        return sh;
    }
#ifdef _WIN32
    static pD3DCompile compile = [] {
        HMODULE m = LoadLibraryA("d3dcompiler_47.dll");
        return m ? reinterpret_cast<pD3DCompile>(reinterpret_cast<void*>(GetProcAddress(m, "D3DCompile"))) : nullptr;
    }();
    if (!compile) { *err = "d3dcompiler_47.dll not found"; return nullptr; }
    ID3DBlob *blob = nullptr, *log = nullptr;
    if (FAILED(compile(hlsl, std::strlen(hlsl), nullptr, nullptr, nullptr, "main", vertex ? "vs_5_1" : "ps_5_1",
                       D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &blob, &log))) {
        *err = log ? std::string(static_cast<const char*>(log->GetBufferPointer()), log->GetBufferSize()) : "D3DCompile failed";
        if (log) log->Release();
        return nullptr;
    }
    if (log) log->Release();
    info.code_size = blob->GetBufferSize();
    info.code = static_cast<const Uint8*>(blob->GetBufferPointer());
    SDL_GPUShader* sh = SDL_CreateGPUShader(dev, &info);
    blob->Release();
    if (!sh) *err = SDL_GetError();
    return sh;
#else
    (void)hlsl;
    // shortcut: no glslangValidator at build time = no SPIR-V; Metal needs MSL (docs/GPU_RENDERER.md)
    *err = "no shader compiler on this platform";
    return nullptr;
#endif
}

SDL_GPUTexture* MakeTexture(SDL_GPUDevice* dev, SDL_GPUTextureFormat f, uint32_t usage, uint32_t w, uint32_t h) {
    SDL_GPUTextureCreateInfo ti{};
    ti.type = SDL_GPU_TEXTURETYPE_2D;
    ti.format = f;
    ti.usage = usage;
    ti.width = w, ti.height = h, ti.layer_count_or_depth = 1, ti.num_levels = 1;
    return SDL_CreateGPUTexture(dev, &ti);
}

bool GrowTransfer(SDL_GPUDevice* dev, SDL_GPUTransferBuffer*& b, uint32_t& size, uint32_t need, SDL_GPUTransferBufferUsage usage) {
    if (b && size >= need) return true;
    if (b) SDL_ReleaseGPUTransferBuffer(dev, b);
    size = std::max(need, size * 2);
    const SDL_GPUTransferBufferCreateInfo ci{usage, size, 0};
    b = SDL_CreateGPUTransferBuffer(dev, &ci);
    if (!b) size = 0;
    return b != nullptr;
}

bool GrowBuffer(SDL_GPUDevice* dev, SDL_GPUBuffer*& b, uint32_t& size, uint32_t need, SDL_GPUBufferUsageFlags usage) {
    if (b && size >= need) return true;
    if (b) SDL_ReleaseGPUBuffer(dev, b);
    size = std::max(need, size * 2);
    const SDL_GPUBufferCreateInfo ci{usage, size, 0};
    b = SDL_CreateGPUBuffer(dev, &ci);
    if (!b) size = 0;
    return b != nullptr;
}

} // namespace personarm::gpu_device
