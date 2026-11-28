#pragma once
// The SDL3 host's 3D scene on SDL_GPU: the SceneMesh in one vertex and one index buffer, two
// pipelines (lit vertex colours; the terminal quad sampling the terminal's texture), and the
// size-dependent images: the offscreen scene colour (sampled by WidgetBox's backdrop blur and
// blitted to the swapchain) and its depth buffer.
#include <cstdint>
#include <memory>

#include <SDL3/SDL_gpu.h>

#include "core/scene.hpp"

namespace game::host {

class SceneRendererSdl3 {
public:
    // Builds everything but the size-dependent images (resize() makes those): the shaders in the
    // format the device takes (SPIR-V, else DXIL, else MSL, read from shaders/<name>.<ext>), both
    // pipelines and the uploaded mesh. `swapFormat` is the swapchain's: the scene colour uses it
    // when it is a plain UNORM format (the blit is then a copy), else R8G8B8A8_UNORM. Null, with
    // the reason logged, on failure.
    static std::unique_ptr<SceneRendererSdl3> create(SDL_GPUDevice* device, SDL_GPUTextureFormat swapFormat,
                                                     const SceneMesh& mesh);
    ~SceneRendererSdl3();
    SceneRendererSdl3(const SceneRendererSdl3&) = delete;
    SceneRendererSdl3& operator=(const SceneRendererSdl3&) = delete;

    // Re-creates the scene colour and the depth buffer only when the size changed (outside any
    // command buffer). False when they could not be created.
    bool resize(std::uint32_t w, std::uint32_t h);
    // The scene pass into sceneColor() (cleared, depth-tested). `terminalTex` is sampled by the
    // terminal quad (it holds last frame's terminal: decisions, "The frame on each host").
    void record(SDL_GPUCommandBuffer* cmd, const SceneFrame& frame, SDL_GPUTexture* terminalTex);

    SDL_GPUTexture* sceneColor() const { return color_; }
    SDL_GPUTextureFormat colorFormat() const { return colorFormat_; }
    std::uint32_t width() const { return w_; }
    std::uint32_t height() const { return h_; }
    // How many times resize() re-created the images (the first creation included).
    std::uint64_t recreations() const { return recreations_; }

private:
    explicit SceneRendererSdl3(SDL_GPUDevice* device) : device_(device) {}
    bool build(SDL_GPUTextureFormat swapFormat, const SceneMesh& mesh);
    void releaseImages();

    SDL_GPUDevice* device_;
    SDL_GPUGraphicsPipeline* lit_ = nullptr;
    SDL_GPUGraphicsPipeline* textured_ = nullptr;
    SDL_GPUBuffer* vertices_ = nullptr;
    SDL_GPUBuffer* indices_ = nullptr;
    SDL_GPUSampler* sampler_ = nullptr;
    SDL_GPUTexture* color_ = nullptr;
    SDL_GPUTexture* depth_ = nullptr;
    SDL_GPUTextureFormat colorFormat_ = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
    SDL_GPUTextureFormat depthFormat_ = SDL_GPU_TEXTUREFORMAT_D16_UNORM;
    std::uint32_t w_ = 0, h_ = 0;
    std::uint64_t recreations_ = 0;
};

}  // namespace game::host
