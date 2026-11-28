// Runs the real blur pass on a private D3D12 swap chain (no game, no LeviLamina).
// The fake hook bridge records detours; the test calls them the way the hooked game would,
// and reads the back buffer back right before the real Present.
#include "mod/BlurRenderer.hpp"
#include "mod/HookBridge.hpp"

#include <windows.h>

#include <d3d12.h>
#include <d3d12sdklayers.h>
#include <dxgi1_4.h>
#include <wrl/client.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <string>
#include <thread>
#include <utility>

using Microsoft::WRL::ComPtr;

namespace {
std::map<void*, void*> gDetours; // target -> detour
std::map<void*, void*> gReal;    // target -> what the trampoline should call

using PresentFn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT);
using ExecuteFn = void(STDMETHODCALLTYPE*)(ID3D12CommandQueue*, UINT, ID3D12CommandList* const*);

ComPtr<ID3D12Device>       gDevice;
ComPtr<ID3D12CommandQueue> gQueue;
ComPtr<ID3D12Fence>        gFence;
UINT64                     gFenceValue = 0;
float                      gCaptured[4]{};
PresentFn                  gRealPresent = nullptr;
ExecuteFn                  gRealExecute = nullptr;

void check(bool ok, char const* what) {
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", what);
        std::exit(1);
    }
}

void waitIdle() {
    gQueue->Signal(gFence.Get(), ++gFenceValue);
    HANDLE e = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    gFence->SetEventOnCompletion(gFenceValue, e);
    WaitForSingleObject(e, 5000);
    CloseHandle(e);
}

D3D12_RESOURCE_BARRIER transition(ID3D12Resource* r, D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after) {
    D3D12_RESOURCE_BARRIER b{};
    b.Type                   = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.pResource   = r;
    b.Transition.StateBefore = before;
    b.Transition.StateAfter  = after;
    b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    return b;
}

// Stands in for the original Present: read pixel (8,8) of the back buffer, then present.
HRESULT STDMETHODCALLTYPE capturePresent(IDXGISwapChain* sc, UINT sync, UINT flags) {
    ComPtr<IDXGISwapChain3> sc3;
    sc->QueryInterface(IID_PPV_ARGS(&sc3));
    ComPtr<ID3D12Resource> bb;
    sc->GetBuffer(sc3->GetCurrentBackBufferIndex(), IID_PPV_ARGS(&bb));

    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_READBACK;
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension        = D3D12_RESOURCE_DIMENSION_BUFFER;
    desc.Width            = 256 * 4 * 16;
    desc.Height           = 1;
    desc.DepthOrArraySize = 1;
    desc.MipLevels        = 1;
    desc.SampleDesc.Count = 1;
    desc.Layout           = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    ComPtr<ID3D12Resource> readback;
    check(SUCCEEDED(gDevice->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
                                                     D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                                                     IID_PPV_ARGS(&readback))),
          "readback buffer");
    ComPtr<ID3D12CommandAllocator>    alloc;
    ComPtr<ID3D12GraphicsCommandList> list;
    gDevice->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&alloc));
    gDevice->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, alloc.Get(), nullptr, IID_PPV_ARGS(&list));
    auto b = transition(bb.Get(), D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_COPY_SOURCE);
    list->ResourceBarrier(1, &b);
    D3D12_TEXTURE_COPY_LOCATION dst{};
    dst.pResource                 = readback.Get();
    dst.Type                      = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    dst.PlacedFootprint.Footprint = {DXGI_FORMAT_R8G8B8A8_UNORM, 256, 16, 1, 256 * 4};
    D3D12_TEXTURE_COPY_LOCATION src{};
    src.pResource = bb.Get();
    src.Type      = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    D3D12_BOX box{0, 0, 0, 256, 16, 1};
    list->CopyTextureRegion(&dst, 0, 0, 0, &src, &box);
    b = transition(bb.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_PRESENT);
    list->ResourceBarrier(1, &b);
    list->Close();
    ID3D12CommandList* lists[] = {list.Get()};
    gRealExecute(gQueue.Get(), 1, lists);
    waitIdle();
    unsigned char* data = nullptr;
    readback->Map(0, nullptr, reinterpret_cast<void**>(&data));
    unsigned char const* px = data + 8 * 256 * 4 + 8 * 4;
    for (int i = 0; i < 4; ++i) gCaptured[i] = px[i] / 255.0f;
    readback->Unmap(0, nullptr);
    return gRealPresent(sc, sync, flags);
}
} // namespace

namespace mblur::hooks {
bool hook(void* target, void* detour, void** original) {
    gDetours[target] = detour;
    *original        = gReal.count(target) ? gReal[target] : target;
    return true;
}
bool unhook(void* target, void*) { return gDetours.erase(target) == 1; }
} // namespace mblur::hooks

int main() {
    if (ComPtr<ID3D12Debug> debug; SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug)))) {
        debug->EnableDebugLayer();
        std::puts("D3D12 debug layer enabled");
    }

    HINSTANCE   inst = GetModuleHandleW(nullptr);
    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc   = DefWindowProcW;
    wc.hInstance     = inst;
    wc.lpszClassName = L"MotionBlurSmoke";
    RegisterClassExW(&wc);
    HWND window = CreateWindowExW(0, wc.lpszClassName, L"MotionBlur smoke test", WS_OVERLAPPEDWINDOW, 0, 0, 256, 256,
                                  nullptr, nullptr, inst, nullptr);
    check(window != nullptr, "window");

    ComPtr<IDXGIFactory4> factory;
    check(SUCCEEDED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))), "factory");
    check(SUCCEEDED(D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&gDevice))), "device");
    D3D12_COMMAND_QUEUE_DESC qd{};
    gDevice->CreateCommandQueue(&qd, IID_PPV_ARGS(&gQueue));
    gDevice->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&gFence));
    DXGI_SWAP_CHAIN_DESC1 sd{};
    sd.Width            = 256;
    sd.Height           = 256;
    sd.Format           = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.SampleDesc.Count = 1;
    sd.BufferUsage      = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.BufferCount      = 2;
    sd.SwapEffect       = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    ComPtr<IDXGISwapChain1> sc1;
    check(SUCCEEDED(factory->CreateSwapChainForHwnd(gQueue.Get(), window, &sd, nullptr, nullptr, &sc1)), "swap chain");
    ComPtr<IDXGISwapChain3> sc;
    sc1.As(&sc);

    void** scVt    = *reinterpret_cast<void***>(sc.Get());
    void** qVt     = *reinterpret_cast<void***>(gQueue.Get());
    gRealPresent   = reinterpret_cast<PresentFn>(scVt[8]);
    gRealExecute   = reinterpret_cast<ExecuteFn>(qVt[10]);
    gReal[scVt[8]] = reinterpret_cast<void*>(&capturePresent);

    static std::string logText;
    auto               logger = [](bool error, std::string const& m) {
        std::printf("%s %s\n", error ? "[warn]" : "[info]", m.c_str());
        logText += m + "\n";
    };
    check(mblur::gfx::install(logger), "install");
    check(mblur::gfx::unavailableReason().empty(), "blur is available after install");
    auto present = reinterpret_cast<PresentFn>(gDetours.at(scVt[8]));
    auto execute = reinterpret_cast<ExecuteFn>(gDetours.at(qVt[10]));
    mblur::gfx::setState(true, 50);

    ComPtr<ID3D12DescriptorHeap> rtvHeap;
    D3D12_DESCRIPTOR_HEAP_DESC   hd{};
    hd.Type           = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    hd.NumDescriptors = 1;
    gDevice->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&rtvHeap));
    ComPtr<ID3D12CommandAllocator>    alloc;
    ComPtr<ID3D12GraphicsCommandList> list;
    gDevice->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&alloc));
    gDevice->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, alloc.Get(), nullptr, IID_PPV_ARGS(&list));
    list->Close();

    // A second DIRECT queue that submits after the game's queue on the presenting thread.
    // The renderer must still pick the swap chain's own queue.
    ComPtr<ID3D12CommandQueue>        decoy;
    ComPtr<ID3D12CommandAllocator>    decoyAlloc;
    ComPtr<ID3D12GraphicsCommandList> decoyList;
    gDevice->CreateCommandQueue(&qd, IID_PPV_ARGS(&decoy));
    gDevice->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&decoyAlloc));
    gDevice->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, decoyAlloc.Get(), nullptr, IID_PPV_ARGS(&decoyList));
    decoyList->Close();

    // Simulates one game frame: clear to a color, submit through the hooked queue, present.
    auto frame = [&](float r, float g, float b) {
        ComPtr<ID3D12Resource> bb;
        sc->GetBuffer(sc->GetCurrentBackBufferIndex(), IID_PPV_ARGS(&bb));
        auto rtv = rtvHeap->GetCPUDescriptorHandleForHeapStart();
        gDevice->CreateRenderTargetView(bb.Get(), nullptr, rtv);
        alloc->Reset();
        list->Reset(alloc.Get(), nullptr);
        auto br = transition(bb.Get(), D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_RENDER_TARGET);
        list->ResourceBarrier(1, &br);
        float color[4]{r, g, b, 1.0f};
        list->ClearRenderTargetView(rtv, color, 0, nullptr);
        br = transition(bb.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PRESENT);
        list->ResourceBarrier(1, &br);
        list->Close();
        ID3D12CommandList* lists[] = {list.Get()};
        execute(gQueue.Get(), 1, lists);
        ID3D12CommandList* decoyLists[] = {decoyList.Get()};
        execute(decoy.Get(), 1, decoyLists);
        waitIdle();
        check(SUCCEEDED(present(sc.Get(), 0, 0)), "present");
        waitIdle();
        std::this_thread::sleep_for(std::chrono::milliseconds(16));
    };

    frame(1, 0, 0); // queue discovery
    check(logText.find("Using the swap chain's present queue") != std::string::npos,
          "present queue found inside the swap chain despite a later decoy queue");
    frame(1, 0, 0);
    std::printf("frame 1 (red, no history): %.3f %.3f %.3f\n", gCaptured[0], gCaptured[1], gCaptured[2]);
    check(gCaptured[0] > 0.99f && gCaptured[2] < 0.01f, "first frame passes through unchanged");

    frame(0, 0, 1);
    std::printf("frame 2 (blue over red):   %.3f %.3f %.3f\n", gCaptured[0], gCaptured[1], gCaptured[2]);
    check(gCaptured[0] > 0.35f && gCaptured[0] < 0.9f && gCaptured[2] > 0.35f && gCaptured[2] < 0.95f,
          "second frame blends with history");

    for (int i = 0; i < 20; ++i) frame(0, 0, 1);
    std::printf("after 20 blue frames:      %.3f %.3f %.3f\n", gCaptured[0], gCaptured[1], gCaptured[2]);
    check(gCaptured[0] < 0.05f && gCaptured[2] > 0.95f, "history decays to the current image");

    mblur::gfx::setState(false, 50);
    frame(0, 1, 0);
    check(gCaptured[1] > 0.99f && gCaptured[2] < 0.01f, "disabled blur leaves frames untouched");
    mblur::gfx::setState(true, 50);
    frame(1, 0, 0);
    check(gCaptured[0] > 0.99f && gCaptured[1] < 0.01f, "re-enabling starts without stale history");

    if (ComPtr<ID3D12InfoQueue> info; SUCCEEDED(gDevice.As(&info))) {
        UINT64 const n      = info->GetNumStoredMessages();
        int          errors = 0;
        for (UINT64 i = 0; i < n; ++i) {
            SIZE_T size = 0;
            info->GetMessage(i, nullptr, &size);
            auto* msg = static_cast<D3D12_MESSAGE*>(std::malloc(size));
            info->GetMessage(i, msg, &size);
            if (msg->Severity <= D3D12_MESSAGE_SEVERITY_ERROR) {
                std::printf("D3D12: %s\n", msg->pDescription);
                ++errors;
            }
            std::free(msg);
        }
        std::printf("debug layer messages checked: %llu\n", static_cast<unsigned long long>(n));
        check(errors == 0, "no D3D12 debug-layer errors");
    }
    mblur::gfx::uninstall();
    check(!mblur::gfx::unavailableReason().empty(), "status reports unavailable after uninstall");

    // Reinstall: queues seen before uninstall must be rediscovered, not reused from thread caches.
    check(mblur::gfx::install(logger), "reinstall");
    present = reinterpret_cast<PresentFn>(gDetours.at(scVt[8]));
    execute = reinterpret_cast<ExecuteFn>(gDetours.at(qVt[10]));
    mblur::gfx::setState(true, 50);
    logText.clear();
    frame(0, 0, 1);
    frame(0, 0, 1);
    frame(1, 0, 0);
    check(logText.find("Using the swap chain's present queue") != std::string::npos,
          "queue rediscovered after reinstall");
    check(gCaptured[0] > 0.35f && gCaptured[2] > 0.35f, "blur works after reinstall");
    mblur::gfx::uninstall();
    std::puts("D3D12 smoke test passed");
}
