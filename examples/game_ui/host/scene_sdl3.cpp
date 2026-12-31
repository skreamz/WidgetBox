#include "host/scene_sdl3.hpp"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>

#include <SDL3/SDL_gpu.h>
#include <SDL3/SDL_log.h>

namespace game::host {

namespace {

// The 160-byte std140 block of the scene shaders (scene_common.glsl).
struct SceneUniforms {
    float viewProj[16];
    float model[16];
    float tint[4];
    float lightDir[4];
};
static_assert(sizeof(SceneUniforms) == 160);

// perspectiveVk is Vulkan's clip space (y down). SDL_GPU's normalized device coordinates have y up
// on every backend (SDL flips Vulkan's viewport itself), so this scene flips y back. The image
// is then upright, and the world's counter-clockwise faces are counter-clockwise on screen.
Mat4 sdlClip(const Mat4& vkViewProj) {
    Mat4 flip = Mat4::identity();
    flip.m[5] = -1;
    return flip * vkViewProj;
}

struct ShaderFormat {
    SDL_GPUShaderFormat format;
    const char* ext;
    const char* entry;
};

std::optional<ShaderFormat> pickFormat(SDL_GPUDevice* device) {
    const SDL_GPUShaderFormat have = SDL_GetGPUShaderFormats(device);
    if (have & SDL_GPU_SHADERFORMAT_SPIRV) return ShaderFormat{SDL_GPU_SHADERFORMAT_SPIRV, "spv", "main"};
    if (have & SDL_GPU_SHADERFORMAT_DXIL) return ShaderFormat{SDL_GPU_SHADERFORMAT_DXIL, "dxil", "main"};
    if (have & SDL_GPU_SHADERFORMAT_MSL) return ShaderFormat{SDL_GPU_SHADERFORMAT_MSL, "msl", "main0"};
    return std::nullopt;
}

SDL_GPUShader* loadShader(SDL_GPUDevice* device, const ShaderFormat& f, const char* name, SDL_GPUShaderStage stage,
                          Uint32 samplers, Uint32 uniformBuffers) {
    const std::string path = std::string("shaders/") + name + "." + f.ext;
    const std::optional<std::string> code = wb::sdl3::readFile(path);
    if (!code || code->empty()) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "game-ui: cannot read %s", path.c_str());
        return nullptr;
    }
    SDL_GPUShaderCreateInfo info{};
    info.code_size = code->size();
    info.code = reinterpret_cast<const Uint8*>(code->data());
    info.entrypoint = f.entry;
    info.format = f.format;
    info.stage = stage;
    info.num_samplers = samplers;
    info.num_uniform_buffers = uniformBuffers;
    SDL_GPUShader* s = SDL_CreateGPUShader(device, &info);
    if (!s) SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "game-ui: %s: %s", path.c_str(), SDL_GetError());
    return s;
}

// Uploads `bytes` into a new buffer of `usage` through a transfer buffer, on a command buffer of
// its own (before the first frame only).
SDL_GPUBuffer* upload(SDL_GPUDevice* device, SDL_GPUBufferUsageFlags usage, const void* bytes, Uint32 size) {
    SDL_GPUBufferCreateInfo bi{};
    bi.usage = usage;
    bi.size = size;
    SDL_GPUBuffer* buffer = SDL_CreateGPUBuffer(device, &bi);
    if (!buffer) return nullptr;
    SDL_GPUTransferBufferCreateInfo ti{};
    ti.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
    ti.size = size;
    SDL_GPUTransferBuffer* transfer = SDL_CreateGPUTransferBuffer(device, &ti);
    bool ok = transfer != nullptr;
    if (ok) {
        void* mapped = SDL_MapGPUTransferBuffer(device, transfer, false);
        ok = mapped != nullptr;
        if (ok) {
            std::memcpy(mapped, bytes, size);
            SDL_UnmapGPUTransferBuffer(device, transfer);
        }
    }
    SDL_GPUCommandBuffer* cmd = ok ? SDL_AcquireGPUCommandBuffer(device) : nullptr;
    ok = cmd != nullptr;
    if (ok) {
        SDL_GPUCopyPass* pass = SDL_BeginGPUCopyPass(cmd);
        const SDL_GPUTransferBufferLocation from{transfer, 0};
        const SDL_GPUBufferRegion to{buffer, 0, size};
        SDL_UploadToGPUBuffer(pass, &from, &to, false);
        SDL_EndGPUCopyPass(pass);
        ok = SDL_SubmitGPUCommandBuffer(cmd);
    }
    if (transfer) SDL_ReleaseGPUTransferBuffer(device, transfer);
    if (!ok) {
        SDL_ReleaseGPUBuffer(device, buffer);
        return nullptr;
    }
    return buffer;
}

// The SceneMesh in one vertex and one index buffer, two pipelines (lit vertex colours; the terminal
// quad sampling the terminal's texture) and the depth buffer, made on one device.
class SceneSdl3 {
public:
    // Everything but the depth buffer: the shaders in the format the device takes (SPIR-V, else
    // DXIL, else MSL, read from shaders/<name>.<ext>), both pipelines and the uploaded mesh.
    // Throws std::runtime_error, with the reason logged, when that fails.
    SceneSdl3(SDL_GPUDevice* device, SceneView& view) : device_(device), view_(view) {
        if (build()) return;
        release();
        throw std::runtime_error("the scene could not be created");
    }
    ~SceneSdl3() { release(); }
    SceneSdl3(const SceneSdl3&) = delete;
    SceneSdl3& operator=(const SceneSdl3&) = delete;

    // The depth buffer, made anew when the size changed. Without one (logged) nothing is drawn.
    void resize(std::uint32_t w, std::uint32_t h);
    // Clears `scene.color` and draws the world as it is now.
    void record(const wb::sdl3::SceneFrame& scene);

private:
    bool build();
    void release();

    SDL_GPUDevice* device_;
    SceneView& view_;
    SceneFrame frame_;
    SDL_GPUGraphicsPipeline* lit_ = nullptr;
    SDL_GPUGraphicsPipeline* textured_ = nullptr;
    SDL_GPUBuffer* vertices_ = nullptr;
    SDL_GPUBuffer* indices_ = nullptr;
    SDL_GPUSampler* sampler_ = nullptr;
    SDL_GPUTexture* depth_ = nullptr;
    SDL_GPUTextureFormat depthFormat_ = SDL_GPU_TEXTUREFORMAT_D16_UNORM;
    std::uint32_t w_ = 0, h_ = 0;
};

bool SceneSdl3::build() {
    const std::optional<ShaderFormat> fmt = pickFormat(device_);
    if (!fmt) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "game-ui: the device takes no SPIR-V, DXIL or MSL");
        return false;
    }
    const SDL_GPUTextureUsageFlags depthUsage = SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET;
    if (SDL_GPUTextureSupportsFormat(device_, SDL_GPU_TEXTUREFORMAT_D32_FLOAT, SDL_GPU_TEXTURETYPE_2D, depthUsage))
        depthFormat_ = SDL_GPU_TEXTUREFORMAT_D32_FLOAT;
    else if (SDL_GPUTextureSupportsFormat(device_, SDL_GPU_TEXTUREFORMAT_D24_UNORM, SDL_GPU_TEXTURETYPE_2D, depthUsage))
        depthFormat_ = SDL_GPU_TEXTUREFORMAT_D24_UNORM;

    SDL_GPUShader* vert = loadShader(device_, *fmt, "scene_sdl.vert", SDL_GPU_SHADERSTAGE_VERTEX, 0, 1);
    SDL_GPUShader* frag = loadShader(device_, *fmt, "scene.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 0, 0);
    SDL_GPUShader* fragTex = loadShader(device_, *fmt, "scene_tex_sdl.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 1, 0);
    bool ok = vert && frag && fragTex;
    if (ok) {
        SDL_GPUVertexBufferDescription vb{};
        vb.slot = 0;
        vb.pitch = sizeof(SceneVertex);
        vb.input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX;
        SDL_GPUVertexAttribute attrs[4]{};
        attrs[0] = {0, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, static_cast<Uint32>(offsetof(SceneVertex, pos))};
        attrs[1] = {1, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, static_cast<Uint32>(offsetof(SceneVertex, normal))};
        attrs[2] = {2, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, static_cast<Uint32>(offsetof(SceneVertex, color))};
        attrs[3] = {3, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2, static_cast<Uint32>(offsetof(SceneVertex, uv))};
        SDL_GPUColorTargetDescription target{};
        target.format = wb::sdl3::Renderer::kSceneFormat;

        SDL_GPUGraphicsPipelineCreateInfo pi{};
        pi.vertex_shader = vert;
        pi.fragment_shader = frag;
        pi.vertex_input_state.vertex_buffer_descriptions = &vb;
        pi.vertex_input_state.num_vertex_buffers = 1;
        pi.vertex_input_state.vertex_attributes = attrs;
        pi.vertex_input_state.num_vertex_attributes = 4;
        pi.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
        pi.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
        pi.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_BACK;
        // Upright through sdlClip: the world's counter-clockwise faces stay counter-clockwise.
        pi.rasterizer_state.front_face = SDL_GPU_FRONTFACE_COUNTER_CLOCKWISE;
        // The renderer's device has no depth clamping (Mali GPUs lack features SDL asks for by
        // default, so WidgetBox turns the optional ones off): clip instead.
        pi.rasterizer_state.enable_depth_clip = true;
        pi.depth_stencil_state.compare_op = SDL_GPU_COMPAREOP_LESS;
        pi.depth_stencil_state.enable_depth_test = true;
        pi.depth_stencil_state.enable_depth_write = true;
        pi.target_info.color_target_descriptions = &target;
        pi.target_info.num_color_targets = 1;
        pi.target_info.depth_stencil_format = depthFormat_;
        pi.target_info.has_depth_stencil_target = true;
        lit_ = SDL_CreateGPUGraphicsPipeline(device_, &pi);
        pi.fragment_shader = fragTex;
        textured_ = SDL_CreateGPUGraphicsPipeline(device_, &pi);
        ok = lit_ && textured_;
        if (!ok) SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "game-ui: scene pipeline: %s", SDL_GetError());
    }
    // A pipeline keeps what it needs of its shaders.
    if (vert) SDL_ReleaseGPUShader(device_, vert);
    if (frag) SDL_ReleaseGPUShader(device_, frag);
    if (fragTex) SDL_ReleaseGPUShader(device_, fragTex);
    if (!ok) return false;

    SDL_GPUSamplerCreateInfo si{};
    si.min_filter = SDL_GPU_FILTER_LINEAR;
    si.mag_filter = SDL_GPU_FILTER_LINEAR;
    si.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_NEAREST;
    si.address_mode_u = si.address_mode_v = si.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    sampler_ = SDL_CreateGPUSampler(device_, &si);
    vertices_ = upload(device_, SDL_GPU_BUFFERUSAGE_VERTEX, view_.mesh.vertices.data(),
                       static_cast<Uint32>(view_.mesh.vertices.size() * sizeof(SceneVertex)));
    indices_ = upload(device_, SDL_GPU_BUFFERUSAGE_INDEX, view_.mesh.indices.data(),
                      static_cast<Uint32>(view_.mesh.indices.size() * sizeof(std::uint32_t)));
    if (!sampler_ || !vertices_ || !indices_) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "game-ui: scene buffers: %s", SDL_GetError());
        return false;
    }
    return true;
}

void SceneSdl3::release() {
    if (lit_) SDL_ReleaseGPUGraphicsPipeline(device_, lit_);
    if (textured_) SDL_ReleaseGPUGraphicsPipeline(device_, textured_);
    if (vertices_) SDL_ReleaseGPUBuffer(device_, vertices_);
    if (indices_) SDL_ReleaseGPUBuffer(device_, indices_);
    if (sampler_) SDL_ReleaseGPUSampler(device_, sampler_);
    if (depth_) SDL_ReleaseGPUTexture(device_, depth_);
}

void SceneSdl3::resize(std::uint32_t w, std::uint32_t h) {
    if (w == w_ && h == h_ && depth_) return;
    if (depth_) SDL_ReleaseGPUTexture(device_, depth_);
    SDL_GPUTextureCreateInfo ci{};
    ci.type = SDL_GPU_TEXTURETYPE_2D;
    ci.format = depthFormat_;
    ci.usage = SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET;
    ci.width = w;
    ci.height = h;
    ci.layer_count_or_depth = 1;
    ci.num_levels = 1;
    depth_ = SDL_CreateGPUTexture(device_, &ci);
    if (!depth_) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "game-ui: scene depth %ux%u: %s", w, h, SDL_GetError());
        return;
    }
    w_ = w;
    h_ = h;
    ++view_.resizes;
}

void SceneSdl3::record(const wb::sdl3::SceneFrame& scene) {
    if (!depth_) return;
    SDL_GPUTexture* terminal = view_.terminal ? scene.renderer.worldTexture(*view_.terminal) : nullptr;
    frame_.build(view_.world, view_.mesh, {static_cast<float>(scene.width), static_cast<float>(scene.height)});
    SDL_GPUColorTargetInfo color{};
    color.texture = scene.color;
    color.clear_color = {0.42f, 0.55f, 0.68f, 1};  // the sky
    color.load_op = SDL_GPU_LOADOP_CLEAR;
    color.store_op = SDL_GPU_STOREOP_STORE;
    SDL_GPUDepthStencilTargetInfo depth{};
    depth.texture = depth_;
    depth.clear_depth = 1;
    depth.load_op = SDL_GPU_LOADOP_CLEAR;
    depth.store_op = SDL_GPU_STOREOP_DONT_CARE;
    depth.stencil_load_op = SDL_GPU_LOADOP_DONT_CARE;
    depth.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;
    SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(scene.cmd, &color, 1, &depth);
    if (!pass) return;
    ++view_.drawn;
    view_.width = scene.width;
    view_.height = scene.height;
    view_.terminalSampled = terminal != nullptr;
    const SDL_GPUBufferBinding vb{vertices_, 0};
    SDL_BindGPUVertexBuffers(pass, 0, &vb, 1);
    const SDL_GPUBufferBinding ib{indices_, 0};
    SDL_BindGPUIndexBuffer(pass, &ib, SDL_GPU_INDEXELEMENTSIZE_32BIT);

    SceneUniforms u{};
    const Mat4 vp = sdlClip(frame_.viewProj);
    std::memcpy(u.viewProj, vp.m, sizeof u.viewProj);
    u.lightDir[0] = frame_.lightDir.x;
    u.lightDir[1] = frame_.lightDir.y;
    u.lightDir[2] = frame_.lightDir.z;
    SDL_GPUGraphicsPipeline* bound = nullptr;
    for (const SceneDraw& d : frame_.draws()) {
        if (d.range.indexCount == 0) continue;
        if (d.textured && !terminal) continue;
        SDL_GPUGraphicsPipeline* want = d.textured ? textured_ : lit_;
        if (want != bound) {
            SDL_BindGPUGraphicsPipeline(pass, want);
            bound = want;
        }
        if (d.textured) {
            const SDL_GPUTextureSamplerBinding tb{terminal, sampler_};
            SDL_BindGPUFragmentSamplers(pass, 0, &tb, 1);
        }
        std::memcpy(u.model, d.model.m, sizeof u.model);
        std::memcpy(u.tint, d.tint, sizeof u.tint);
        SDL_PushGPUVertexUniformData(scene.cmd, 0, &u, sizeof u);
        SDL_DrawGPUIndexedPrimitives(pass, d.range.indexCount, 1, d.range.firstIndex, 0, 0);
    }
    SDL_EndGPURenderPass(pass);
}

}  // namespace

void setSceneSdl3(wb::sdl3::Renderer& renderer, wb::WindowId window, SceneView& view) {
    // Made in the first `prepare`, and again in the first one after a lost device.
    const auto scene = std::make_shared<std::unique_ptr<SceneSdl3>>();
    renderer.setScene(window, {
        .prepare = [scene, &renderer, &view](std::uint32_t w, std::uint32_t h) {
            if (!*scene) *scene = std::make_unique<SceneSdl3>(renderer.device(), view);
            view.prepared(w, h);
            (*scene)->resize(w, h);
        },
        .record = [scene](const wb::sdl3::SceneFrame& frame) { (*scene)->record(frame); },
        .deviceLost = [scene] { scene->reset(); },
    });
}

}  // namespace game::host
