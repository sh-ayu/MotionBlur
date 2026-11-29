// MotionBlur - D3D12 frame accumulation at Present time.
//
// Each presented frame is blended with the previously presented (already blended) frame:
//     out = mix(current, history, w)        w = strength^(60 * frameSeconds)
// Blending happens in an approximately linear space (squared values) for UNORM swap chains,
// and directly for FP16 (scRGB) swap chains. The result is written back into the back buffer
// and copied into the history texture for the next frame.
//
// Static pixels (the HUD while you look around, a still scene) blend with identical history
// and stay sharp; only moving content leaves a trail.
//
// The blur commands must run on the queue the swap chain presents with; otherwise they would race
// the game's unfinished frame. DXGI keeps that queue inside the swap chain object, so the renderer
// looks for one of the DIRECT queues seen in ExecuteCommandLists among the swap chain's fields.

#include "mod/BlurRenderer.hpp"

#include "core/Config.hpp"
#include "mod/HookBridge.hpp"

#include <windows.h>

#include <d3d12.h>
#include <d3dcompiler.h>
#include <dxgi1_4.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <map>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

namespace mblur::gfx {
namespace {

using Microsoft::WRL::ComPtr;

constexpr char kShader[] = R"(
Texture2D<float4> gCur  : register(t0);
Texture2D<float4> gHist : register(t1);
cbuffer Params : register(b0) { float gWeight; float gLinear; float2 gPad; };

float4 VSMain(uint id : SV_VertexID) : SV_Position {
    float2 uv = float2((id << 1) & 2, id & 2);
    return float4(uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
}

float4 PSMain(float4 pos : SV_Position) : SV_Target {
    int3   p = int3(pos.xy, 0);
    float4 c = gCur.Load(p);
    float3 h = gHist.Load(p).rgb;
    float3 o = gLinear > 0.5 ? lerp(c.rgb, h, gWeight)
                             : sqrt(lerp(c.rgb * c.rgb, h * h, gWeight));
    return float4(o, c.a);
}
)";

using PresentFn  = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT);
using Present1Fn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain1*, UINT, UINT, DXGI_PRESENT_PARAMETERS const*);
using ExecuteFn  = void(STDMETHODCALLTYPE*)(ID3D12CommandQueue*, UINT, ID3D12CommandList* const*);

void*      gPresentTarget  = nullptr;
void*      gPresent1Target = nullptr;
void*      gExecuteTarget  = nullptr;
PresentFn  oPresent        = nullptr;
Present1Fn oPresent1       = nullptr;
ExecuteFn  oExecute        = nullptr;
bool       gPresentHooked  = false;
bool       gPresent1Hooked = false;
bool       gExecuteHooked  = false;

std::atomic<bool> gActive{false};
std::atomic<int>  gStrength{50};
std::atomic<bool> gStopping{false}; // set by uninstall(); detours only forward calls
std::atomic<int>  gInFlight{0};     // threads currently inside a detour

LogFn gLog;

void log(bool error, std::string const& message) {
    if (gLog) gLog(error, message);
}

std::mutex  gStatusMutex;
std::string gUnavailable = "not installed";

void setUnavailable(std::string reason) {
    std::lock_guard lock(gStatusMutex);
    gUnavailable = std::move(reason);
}

// ---- Command queues seen in ExecuteCommandLists ---------------------------------------------
// DIRECT queues are held with a reference so a queue the game releases can never be used after free.
// Other queue types are remembered by address only, to skip GetDesc on every submission.

struct SeenQueue {
    ID3D12CommandQueue*        raw = nullptr;
    ComPtr<ID3D12CommandQueue> direct; // null for COPY/COMPUTE queues
};

constexpr std::size_t kMaxSeenQueues = 16;

std::mutex                       gQueueMutex;
std::vector<SeenQueue>           gSeenQueues;
std::atomic<unsigned>            gQueueGeneration{1};
thread_local unsigned            tQueueGeneration = 0;
thread_local ID3D12CommandQueue* tLastSeen        = nullptr; // compared only, never dereferenced
thread_local ID3D12CommandQueue* tLastDirect      = nullptr; // compared only, never dereferenced

void noteQueue(ID3D12CommandQueue* queue) {
    unsigned const generation = gQueueGeneration.load(std::memory_order_relaxed);
    if (tQueueGeneration != generation) {
        tQueueGeneration = generation;
        tLastSeen        = nullptr;
        tLastDirect      = nullptr;
    }
    if (queue == tLastSeen) return;
    tLastSeen = queue;

    std::lock_guard lock(gQueueMutex);
    for (auto const& seen : gSeenQueues) {
        if (seen.raw == queue) {
            if (seen.direct) tLastDirect = queue;
            return;
        }
    }
    SeenQueue entry{queue, nullptr};
    if (queue->GetDesc().Type == D3D12_COMMAND_LIST_TYPE_DIRECT) {
        entry.direct = queue;
        tLastDirect  = queue;
    }
    if (gSeenQueues.size() >= kMaxSeenQueues) gSeenQueues.erase(gSeenQueues.begin());
    gSeenQueues.push_back(std::move(entry));
}

void forgetQueues() {
    std::lock_guard lock(gQueueMutex);
    gSeenQueues.clear();
    gQueueGeneration.fetch_add(1, std::memory_order_relaxed);
}

// Pointer-sized fields at the start of the swap chain object that are safe to read.
std::vector<std::uintptr_t> readSwapChainFields(IDXGISwapChain* swapChain) {
    constexpr std::size_t kScanBytes = 0x1000;
    std::vector<std::uintptr_t> fields;
    auto const begin = reinterpret_cast<std::uintptr_t>(swapChain);
    auto       end   = begin + kScanBytes;
    for (std::uintptr_t page = begin; page < end;) {
        MEMORY_BASIC_INFORMATION info{};
        if (!VirtualQuery(reinterpret_cast<void const*>(page), &info, sizeof(info)) || info.State != MEM_COMMIT
            || (info.Protect & (PAGE_GUARD | PAGE_NOACCESS))
            || !(info.Protect & (PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READ
                                 | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY))) {
            end = page;
            break;
        }
        page = reinterpret_cast<std::uintptr_t>(info.BaseAddress) + info.RegionSize;
    }
    for (std::uintptr_t p = begin; p + sizeof(std::uintptr_t) <= end; p += sizeof(std::uintptr_t)) {
        fields.push_back(*reinterpret_cast<std::uintptr_t const*>(p));
    }
    return fields;
}

// Returns the swap chain's present queue. `exact` tells whether it was found inside the swap chain
// (true) or guessed from the last DIRECT queue the presenting thread submitted to (false).
ComPtr<ID3D12CommandQueue> findPresentQueue(IDXGISwapChain* swapChain, ID3D12Device* device, bool& exact) {
    std::vector<ComPtr<ID3D12CommandQueue>> candidates;
    {
        std::lock_guard lock(gQueueMutex);
        for (auto const& seen : gSeenQueues) {
            if (seen.direct) candidates.push_back(seen.direct);
        }
    }
    std::erase_if(candidates, [device](ComPtr<ID3D12CommandQueue> const& queue) {
        ComPtr<ID3D12Device> owner;
        return FAILED(queue->GetDevice(IID_PPV_ARGS(&owner))) || owner.Get() != device;
    });
    if (candidates.empty()) return nullptr;

    auto const fields = readSwapChainFields(swapChain);
    for (auto const& candidate : candidates) {
        auto const address = reinterpret_cast<std::uintptr_t>(candidate.Get());
        if (std::find(fields.begin(), fields.end(), address) != fields.end()) {
            exact = true;
            return candidate;
        }
    }
    exact = false;
    for (auto const& candidate : candidates) {
        if (candidate.Get() == tLastDirect) return candidate;
    }
    return candidates.size() == 1 ? candidates.front() : nullptr;
}

// ---- Per swap chain renderer -----------------------------------------------------------------

constexpr UINT          kSlots          = 3;
constexpr DWORD         kFenceTimeoutMs = 2000;
constexpr std::size_t   kMaxRenderers   = 4;
constexpr std::uint64_t kStalePresents  = 600;

struct Renderer {
    ComPtr<ID3D12Device>       device;
    ComPtr<ID3D12CommandQueue> queue;

    ComPtr<ID3D12RootSignature> root;
    ComPtr<ID3D12PipelineState> pso;
    DXGI_FORMAT                 psoFormat = DXGI_FORMAT_UNKNOWN;

    ComPtr<ID3D12DescriptorHeap> rtvHeap;
    ComPtr<ID3D12DescriptorHeap> srvHeap;
    UINT                         srvStride = 0;

    std::array<ComPtr<ID3D12CommandAllocator>, kSlots> allocators;
    std::array<UINT64, kSlots>                         slotFence{};
    ComPtr<ID3D12GraphicsCommandList>                  list;
    ComPtr<ID3D12Fence>                                fence;
    UINT64                                             fenceValue = 0;
    HANDLE                                             event      = nullptr;

    ComPtr<ID3D12Resource> cur;
    ComPtr<ID3D12Resource> hist;
    D3D12_RESOURCE_STATES  curState  = D3D12_RESOURCE_STATE_COPY_DEST;
    D3D12_RESOURCE_STATES  histState = D3D12_RESOURCE_STATE_COPY_DEST;
    UINT                   width     = 0;
    UINT                   height    = 0;
    DXGI_FORMAT            format    = DXGI_FORMAT_UNKNOWN;

    bool          histValid = false;
    UINT64        frame     = 0;
    LARGE_INTEGER lastTime{};
    std::uint64_t lastUsed = 0;
    bool          failed   = false; // give up on this swap chain
    int           queueSearches = 0;

    ~Renderer() {
        if (event) CloseHandle(event);
    }
};

std::mutex                                             gMutex; // guards everything below
std::map<IDXGISwapChain*, std::unique_ptr<Renderer>>   gRenderers;
std::uint64_t                                          gPresentCount = 0;
ComPtr<ID3DBlob>                                       gVS;
ComPtr<ID3DBlob>                                       gPS;

// Returns false when the GPU did not reach `value` in time (hung GPU, TDR, device removed).
bool waitFence(Renderer& r, UINT64 value) {
    if (!r.fence || value == 0 || r.fence->GetCompletedValue() >= value) return true;
    if (FAILED(r.fence->SetEventOnCompletion(value, r.event))) return false;
    return WaitForSingleObject(r.event, kFenceTimeoutMs) == WAIT_OBJECT_0 && r.fence->GetCompletedValue() >= value;
}

bool waitIdle(Renderer& r) {
    if (!r.queue || !r.fence) return true;
    if (FAILED(r.queue->Signal(r.fence.Get(), ++r.fenceValue))) return false;
    return waitFence(r, r.fenceValue);
}

// Destroys a renderer once the GPU is done with it. If the GPU never finishes, the objects are
// leaked on purpose: releasing resources the GPU may still use is undefined behavior.
void retire(std::unique_ptr<Renderer> r) {
    if (!r) return;
    if (!waitIdle(*r)) {
        log(true, "GPU did not finish the blur work in time; keeping its resources alive");
        (void)r.release(); // intentional leak
    }
}

bool compileShaders() {
    if (gVS && gPS) return true;
    auto compile = [](char const* entry, char const* target, ComPtr<ID3DBlob>& out) {
        ComPtr<ID3DBlob> errors;
        HRESULT const    hr = D3DCompile(kShader, sizeof(kShader) - 1, "MotionBlur", nullptr, nullptr, entry, target,
                                         D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &out, &errors);
        if (FAILED(hr)) {
            std::string why = errors ? std::string(static_cast<char const*>(errors->GetBufferPointer()),
                                                   errors->GetBufferSize())
                                     : "unknown error";
            log(true, "Shader compilation failed (" + std::string(entry) + "): " + why);
            return false;
        }
        return true;
    };
    return compile("VSMain", "vs_5_0", gVS) && compile("PSMain", "ps_5_0", gPS);
}

bool createDeviceObjects(Renderer& r) {
    if (!compileShaders()) return false;

    D3D12_DESCRIPTOR_RANGE range{};
    range.RangeType                         = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
    range.NumDescriptors                    = 2;
    range.OffsetInDescriptorsFromTableStart = D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND;

    D3D12_ROOT_PARAMETER params[2]{};
    params[0].ParameterType                       = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    params[0].DescriptorTable.NumDescriptorRanges = 1;
    params[0].DescriptorTable.pDescriptorRanges   = &range;
    params[0].ShaderVisibility                    = D3D12_SHADER_VISIBILITY_PIXEL;
    params[1].ParameterType                       = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    params[1].Constants.Num32BitValues            = 4;
    params[1].ShaderVisibility                    = D3D12_SHADER_VISIBILITY_PIXEL;

    D3D12_ROOT_SIGNATURE_DESC desc{};
    desc.NumParameters = 2;
    desc.pParameters   = params;

    ComPtr<ID3DBlob> blob, errors;
    if (FAILED(D3D12SerializeRootSignature(&desc, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &errors))
        || FAILED(r.device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(),
                                                IID_PPV_ARGS(&r.root)))) {
        log(true, "Could not create the root signature");
        return false;
    }

    D3D12_DESCRIPTOR_HEAP_DESC rtv{};
    rtv.Type           = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    rtv.NumDescriptors = 1;
    D3D12_DESCRIPTOR_HEAP_DESC srv{};
    srv.Type           = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
    srv.NumDescriptors = 2;
    srv.Flags          = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    if (FAILED(r.device->CreateDescriptorHeap(&rtv, IID_PPV_ARGS(&r.rtvHeap)))
        || FAILED(r.device->CreateDescriptorHeap(&srv, IID_PPV_ARGS(&r.srvHeap)))) {
        log(true, "Could not create descriptor heaps");
        return false;
    }
    r.srvStride = r.device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);

    for (auto& allocator : r.allocators) {
        if (FAILED(r.device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator)))) {
            log(true, "Could not create command allocators");
            return false;
        }
    }
    if (FAILED(r.device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, r.allocators[0].Get(), nullptr,
                                           IID_PPV_ARGS(&r.list)))
        || FAILED(r.list->Close())
        || FAILED(r.device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&r.fence)))) {
        log(true, "Could not create the command list or fence");
        return false;
    }
    r.event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    return r.event != nullptr;
}

bool createPipeline(Renderer& r, DXGI_FORMAT format) {
    D3D12_GRAPHICS_PIPELINE_STATE_DESC d{};
    d.pRootSignature = r.root.Get();
    d.VS             = {gVS->GetBufferPointer(), gVS->GetBufferSize()};
    d.PS             = {gPS->GetBufferPointer(), gPS->GetBufferSize()};

    auto& blend                 = d.BlendState.RenderTarget[0];
    blend.SrcBlend              = D3D12_BLEND_ONE;
    blend.DestBlend             = D3D12_BLEND_ZERO;
    blend.BlendOp               = D3D12_BLEND_OP_ADD;
    blend.SrcBlendAlpha         = D3D12_BLEND_ONE;
    blend.DestBlendAlpha        = D3D12_BLEND_ZERO;
    blend.BlendOpAlpha          = D3D12_BLEND_OP_ADD;
    blend.LogicOp               = D3D12_LOGIC_OP_NOOP;
    blend.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;

    d.SampleMask                      = UINT_MAX;
    d.RasterizerState.FillMode        = D3D12_FILL_MODE_SOLID;
    d.RasterizerState.CullMode        = D3D12_CULL_MODE_NONE;
    d.RasterizerState.DepthClipEnable = TRUE;
    d.PrimitiveTopologyType           = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    d.NumRenderTargets                = 1;
    d.RTVFormats[0]                   = format;
    d.SampleDesc.Count                = 1;

    r.pso.Reset();
    if (FAILED(r.device->CreateGraphicsPipelineState(&d, IID_PPV_ARGS(&r.pso)))) {
        log(true, "Could not create the pipeline for swap chain format " + std::to_string(format));
        return false;
    }
    r.psoFormat = format;
    return true;
}

// The caller must have waited for the GPU to finish the blur work (waitIdle) first.
bool createTargets(Renderer& r, UINT width, UINT height, DXGI_FORMAT format) {
    r.cur.Reset();
    r.hist.Reset();
    r.histValid = false;

    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension        = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Width            = width;
    desc.Height           = height;
    desc.DepthOrArraySize = 1;
    desc.MipLevels        = 1;
    desc.Format           = format;
    desc.SampleDesc.Count = 1;
    for (ComPtr<ID3D12Resource>* texture : {std::addressof(r.cur), std::addressof(r.hist)}) {
        if (FAILED(r.device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
                                                     D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                                                     IID_PPV_ARGS(texture->ReleaseAndGetAddressOf())))) {
            log(true, "Could not create " + std::to_string(width) + "x" + std::to_string(height) + " blur textures");
            return false;
        }
    }
    r.curState  = D3D12_RESOURCE_STATE_COPY_DEST;
    r.histState = D3D12_RESOURCE_STATE_COPY_DEST;

    D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
    srv.Format                  = format;
    srv.ViewDimension           = D3D12_SRV_DIMENSION_TEXTURE2D;
    srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    srv.Texture2D.MipLevels     = 1;
    auto handle                 = r.srvHeap->GetCPUDescriptorHandleForHeapStart();
    r.device->CreateShaderResourceView(r.cur.Get(), &srv, handle);
    handle.ptr += r.srvStride;
    r.device->CreateShaderResourceView(r.hist.Get(), &srv, handle);

    r.width  = width;
    r.height = height;
    r.format = format;
    if (r.psoFormat != format && !createPipeline(r, format)) return false;
    log(false, "Blur targets ready: " + std::to_string(width) + "x" + std::to_string(height) + ", format "
                   + std::to_string(format));
    return true;
}

// Creates the device objects for a new swap chain. Returns false to retry on a later frame
// (`r.failed` stays false) or to give up (`r.failed` is set).
bool initRenderer(Renderer& r, IDXGISwapChain* swapChain) {
    ComPtr<ID3D12Device> device;
    if (FAILED(swapChain->GetDevice(IID_PPV_ARGS(&device)))) {
        log(true, "The game is not rendering with Direct3D 12; motion blur is unavailable");
        setUnavailable("the game is not using Direct3D 12");
        r.failed = true;
        return false;
    }
    bool exact = false;
    auto queue = findPresentQueue(swapChain, device.Get(), exact);
    if (!queue || (!exact && ++r.queueSearches < 120)) {
        // No queue yet, or only a guess: wait up to ~2 s for the swap chain's own queue to show up.
        return false;
    }
    log(!exact, exact ? "Using the swap chain's present queue"
                      : "Could not identify the swap chain's present queue; using the last DIRECT queue");
    r.device = device;
    r.queue  = queue;
    if (!createDeviceObjects(r)) {
        r.failed = true;
        setUnavailable("could not create GPU objects (see the log)");
        return false;
    }
    return true;
}

Renderer& rendererFor(IDXGISwapChain* swapChain) {
    for (auto it = gRenderers.begin(); it != gRenderers.end();) {
        if (it->first != swapChain && gPresentCount - it->second->lastUsed > kStalePresents) {
            retire(std::move(it->second));
            it = gRenderers.erase(it);
        } else {
            ++it;
        }
    }
    auto& slot = gRenderers[swapChain];
    if (!slot) {
        if (gRenderers.size() > kMaxRenderers) {
            auto oldest = gRenderers.end();
            for (auto it = gRenderers.begin(); it != gRenderers.end(); ++it) {
                if (it->first != swapChain && (oldest == gRenderers.end()
                                               || it->second->lastUsed < oldest->second->lastUsed)) {
                    oldest = it;
                }
            }
            if (oldest != gRenderers.end()) {
                retire(std::move(oldest->second));
                gRenderers.erase(oldest);
            }
        }
        slot = std::make_unique<Renderer>();
    }
    return *gRenderers[swapChain];
}

using Transition = std::pair<ID3D12Resource*, std::pair<D3D12_RESOURCE_STATES, D3D12_RESOURCE_STATES>>;

void barrier(ID3D12GraphicsCommandList* list, std::initializer_list<Transition> items) {
    D3D12_RESOURCE_BARRIER barriers[4]{};
    UINT                   count = 0;
    for (auto const& [resource, states] : items) {
        if (states.first == states.second) continue;
        auto& b                  = barriers[count++];
        b.Type                   = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        b.Transition.pResource   = resource;
        b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        b.Transition.StateBefore = states.first;
        b.Transition.StateAfter  = states.second;
    }
    if (count) list->ResourceBarrier(count, barriers);
}

void process(IDXGISwapChain* swapChain) {
    std::lock_guard lock(gMutex);
    ++gPresentCount;
    if (!gActive.load(std::memory_order_relaxed)) {
        for (auto& [_, renderer] : gRenderers) { // start fresh when re-enabled
            renderer->histValid = false;
            renderer->lastTime  = {};
        }
        return;
    }

    auto* r = &rendererFor(swapChain);
    if (r->device) {
        // A new swap chain can reuse a destroyed one's address; start over if it belongs elsewhere.
        ComPtr<ID3D12Device> device;
        if (FAILED(swapChain->GetDevice(IID_PPV_ARGS(&device))) || device.Get() != r->device.Get()) {
            retire(std::move(gRenderers[swapChain]));
            gRenderers[swapChain] = std::make_unique<Renderer>();
            r = gRenderers[swapChain].get();
        }
    }
    r->lastUsed = gPresentCount;
    auto& rr    = *r;
    if (rr.failed) return;
    if (!rr.device && !initRenderer(rr, swapChain)) return;
    if (rr.device->GetDeviceRemovedReason() != S_OK) {
        log(true, "The Direct3D 12 device was removed; motion blur stops");
        setUnavailable("the graphics device was lost");
        rr.failed = true;
        return;
    }

    ComPtr<IDXGISwapChain3> swapChain3;
    DXGI_SWAP_CHAIN_DESC    desc{};
    if (FAILED(swapChain->QueryInterface(IID_PPV_ARGS(&swapChain3))) || FAILED(swapChain->GetDesc(&desc))) return;
    UINT const        width  = desc.BufferDesc.Width;
    UINT const        height = desc.BufferDesc.Height;
    DXGI_FORMAT const format = desc.BufferDesc.Format;
    if (width == 0 || height == 0) return;
    if (width != rr.width || height != rr.height || format != rr.format || !rr.cur) {
        // A GPU that is only busy for now must not stop the blur for the session: retry next frame.
        if (!waitIdle(rr)) {
            log(true, "GPU did not finish the blur work in time; not resizing yet");
            return;
        }
        if (!createTargets(rr, width, height, format)) {
            rr.failed = true;
            return;
        }
    }

    UINT const slot = static_cast<UINT>(rr.frame % kSlots);
    if (!waitFence(rr, rr.slotFence[slot])) return; // GPU still busy with this slot; skip the frame

    ComPtr<ID3D12Resource> backBuffer;
    if (FAILED(swapChain->GetBuffer(swapChain3->GetCurrentBackBufferIndex(), IID_PPV_ARGS(&backBuffer)))) return;

    LARGE_INTEGER now{}, freq{};
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&freq);
    double const dt = rr.lastTime.QuadPart ? double(now.QuadPart - rr.lastTime.QuadPart) / double(freq.QuadPart)
                                          : 1.0 / 60.0;
    rr.lastTime = now;

    if (FAILED(rr.allocators[slot]->Reset()) || FAILED(rr.list->Reset(rr.allocators[slot].Get(), nullptr))) return;

    auto*      list = rr.list.Get();
    auto*      bb   = backBuffer.Get();
    auto const P    = D3D12_RESOURCE_STATE_PRESENT;
    auto const CS   = D3D12_RESOURCE_STATE_COPY_SOURCE;
    auto const CD   = D3D12_RESOURCE_STATE_COPY_DEST;
    auto const RT   = D3D12_RESOURCE_STATE_RENDER_TARGET;
    auto const SR   = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;

    if (rr.histValid) {
        barrier(list, {{bb, {P, CS}}, {rr.cur.Get(), {rr.curState, CD}}});
        list->CopyResource(rr.cur.Get(), bb);
        barrier(list, {{bb, {CS, RT}}, {rr.cur.Get(), {CD, SR}}, {rr.hist.Get(), {rr.histState, SR}}});
        rr.curState = SR;

        auto rtv = rr.rtvHeap->GetCPUDescriptorHandleForHeapStart();
        D3D12_RENDER_TARGET_VIEW_DESC rtvDesc{};
        rtvDesc.Format        = format;
        rtvDesc.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
        rr.device->CreateRenderTargetView(bb, &rtvDesc, rtv);

        float const weight = historyWeight(gStrength.load(std::memory_order_relaxed), dt);
        float const params[4]{weight, format == DXGI_FORMAT_R16G16B16A16_FLOAT ? 1.0f : 0.0f, 0.0f, 0.0f};
        ID3D12DescriptorHeap* heaps[] = {rr.srvHeap.Get()};
        D3D12_VIEWPORT const  viewport{0.0f, 0.0f, float(width), float(height), 0.0f, 1.0f};
        D3D12_RECT const      scissor{0, 0, LONG(width), LONG(height)};

        list->SetGraphicsRootSignature(rr.root.Get());
        list->SetPipelineState(rr.pso.Get());
        list->SetDescriptorHeaps(1, heaps);
        list->SetGraphicsRootDescriptorTable(0, rr.srvHeap->GetGPUDescriptorHandleForHeapStart());
        list->SetGraphicsRoot32BitConstants(1, 4, params, 0);
        list->RSSetViewports(1, &viewport);
        list->RSSetScissorRects(1, &scissor);
        list->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
        list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        list->DrawInstanced(3, 1, 0, 0);

        barrier(list, {{bb, {RT, CS}}, {rr.hist.Get(), {SR, CD}}});
    } else {
        barrier(list, {{bb, {P, CS}}, {rr.hist.Get(), {rr.histState, CD}}});
    }
    list->CopyResource(rr.hist.Get(), bb);
    barrier(list, {{bb, {CS, P}}, {rr.hist.Get(), {CD, SR}}});
    rr.histState = SR;

    if (FAILED(list->Close())) {
        rr.failed = true;
        log(true, "Could not record the blur pass");
        return;
    }
    ID3D12CommandList* lists[] = {list};
    oExecute(rr.queue.Get(), 1, lists);
    if (SUCCEEDED(rr.queue->Signal(rr.fence.Get(), ++rr.fenceValue))) rr.slotFence[slot] = rr.fenceValue;
    ++rr.frame;
    rr.histValid = true;
}

void processSafely(IDXGISwapChain* swapChain) {
    try {
        process(swapChain);
    } catch (std::exception const& error) {
        log(true, std::string("Blur pass failed: ") + error.what());
    } catch (...) {
        log(true, "Blur pass failed");
    }
}

// Counts threads inside a detour so uninstall() can wait for them before tearing down.
struct InFlight {
    InFlight() { gInFlight.fetch_add(1, std::memory_order_acq_rel); }
    ~InFlight() { gInFlight.fetch_sub(1, std::memory_order_acq_rel); }
};

thread_local bool tInPresent = false;

HRESULT STDMETHODCALLTYPE hkPresent(IDXGISwapChain* swapChain, UINT sync, UINT flags) {
    InFlight   guard;
    bool const outer = !tInPresent;
    if (outer) {
        tInPresent = true;
        if (!(flags & DXGI_PRESENT_TEST) && !gStopping.load(std::memory_order_acquire)) processSafely(swapChain);
    }
    HRESULT const hr = oPresent(swapChain, sync, flags);
    if (outer) tInPresent = false;
    return hr;
}

HRESULT STDMETHODCALLTYPE hkPresent1(IDXGISwapChain1* swapChain, UINT sync, UINT flags,
                                     DXGI_PRESENT_PARAMETERS const* params) {
    InFlight   guard;
    bool const outer = !tInPresent;
    if (outer) {
        tInPresent = true;
        if (!(flags & DXGI_PRESENT_TEST) && !gStopping.load(std::memory_order_acquire)) processSafely(swapChain);
    }
    HRESULT const hr = oPresent1(swapChain, sync, flags, params);
    if (outer) tInPresent = false;
    return hr;
}

void STDMETHODCALLTYPE hkExecute(ID3D12CommandQueue* queue, UINT count, ID3D12CommandList* const* lists) {
    InFlight guard;
    if (!gStopping.load(std::memory_order_acquire)) noteQueue(queue);
    oExecute(queue, count, lists);
}

// Reads the swap chain and command queue vtables from throwaway objects on a hidden window.
bool findTargets() {
    HINSTANCE const instance = GetModuleHandleW(nullptr);
    WNDCLASSEXW     wc{sizeof(wc)};
    wc.lpfnWndProc   = DefWindowProcW;
    wc.hInstance     = instance;
    wc.lpszClassName = L"MotionBlurProbe";
    RegisterClassExW(&wc);
    HWND const window = CreateWindowExW(0, wc.lpszClassName, L"", WS_OVERLAPPED, 0, 0, 64, 64, nullptr, nullptr,
                                        instance, nullptr);
    bool ok = false;
    {
        ComPtr<IDXGIFactory4>      factory;
        ComPtr<ID3D12Device>       device;
        ComPtr<ID3D12CommandQueue> queue;
        ComPtr<IDXGISwapChain1>    swapChain;
        D3D12_COMMAND_QUEUE_DESC   queueDesc{};
        queueDesc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
        DXGI_SWAP_CHAIN_DESC1 desc{};
        desc.Width            = 64;
        desc.Height           = 64;
        desc.Format           = DXGI_FORMAT_R8G8B8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.BufferUsage      = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        desc.BufferCount      = 2;
        desc.SwapEffect       = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        if (!window) {
            log(true, "Could not create the probe window");
        } else if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))
                   || FAILED(D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device)))
                   || FAILED(device->CreateCommandQueue(&queueDesc, IID_PPV_ARGS(&queue)))
                   || FAILED(factory->CreateSwapChainForHwnd(queue.Get(), window, &desc, nullptr, nullptr,
                                                             &swapChain))) {
            log(true, "Direct3D 12 is not available on this system");
        } else {
            void** const swapChainVtable = *reinterpret_cast<void***>(swapChain.Get());
            void** const queueVtable     = *reinterpret_cast<void***>(queue.Get());
            gPresentTarget  = swapChainVtable[8];  // IDXGISwapChain::Present
            gPresent1Target = swapChainVtable[22]; // IDXGISwapChain1::Present1
            gExecuteTarget  = queueVtable[10];     // ID3D12CommandQueue::ExecuteCommandLists
            ok              = true;
        }
    }
    if (window) DestroyWindow(window);
    UnregisterClassW(wc.lpszClassName, instance);
    return ok;
}

template <class Fn>
bool hookOne(void* target, Fn detour, Fn& original, bool& hooked, char const* name) {
    hooked = hooks::hook(target, reinterpret_cast<void*>(detour), reinterpret_cast<void**>(&original));
    if (!hooked) log(true, std::string("Could not hook ") + name);
    return hooked;
}

} // namespace

bool install(LogFn logFn) {
    gLog = std::move(logFn);
    gStopping.store(false, std::memory_order_release);
    if (!findTargets()) {
        setUnavailable("Direct3D 12 is not available");
        return false;
    }
    if (!hookOne(gExecuteTarget, &hkExecute, oExecute, gExecuteHooked, "ID3D12CommandQueue::ExecuteCommandLists")
        || !hookOne(gPresentTarget, &hkPresent, oPresent, gPresentHooked, "IDXGISwapChain::Present")
        || !hookOne(gPresent1Target, &hkPresent1, oPresent1, gPresent1Hooked, "IDXGISwapChain1::Present1")) {
        uninstall();
        setUnavailable("could not hook the swap chain");
        return false;
    }
    setUnavailable("");
    return true;
}

void uninstall() {
    gStopping.store(true, std::memory_order_release);
    if (gPresent1Hooked) hooks::unhook(gPresent1Target, reinterpret_cast<void*>(&hkPresent1));
    if (gPresentHooked) hooks::unhook(gPresentTarget, reinterpret_cast<void*>(&hkPresent));
    if (gExecuteHooked) hooks::unhook(gExecuteTarget, reinterpret_cast<void*>(&hkExecute));
    gPresent1Hooked = gPresentHooked = gExecuteHooked = false;

    // Threads that entered a detour before unhook still call the originals through the trampolines.
    auto const deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (gInFlight.load(std::memory_order_acquire) != 0 && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    if (gInFlight.load(std::memory_order_acquire) != 0) log(true, "A render thread is still inside the blur hook");

    {
        std::lock_guard lock(gMutex);
        for (auto& [_, renderer] : gRenderers) retire(std::move(renderer));
        gRenderers.clear();
    }
    forgetQueues();
    setUnavailable("not installed");
}

void setState(bool active, int strength) {
    gStrength.store(strength, std::memory_order_relaxed);
    gActive.store(active && strength > 0, std::memory_order_relaxed);
}

std::string unavailableReason() {
    std::lock_guard lock(gStatusMutex);
    return gUnavailable;
}

} // namespace mblur::gfx
