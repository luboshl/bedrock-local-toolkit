#pragma once

#include <dxgi1_6.h>
#include "ClientMenuDxgi.h"

// A composition swap chain with no window, visual tree, or Present call.
// The production compositor owns the draw between upload and readback.
class WarpSurface
{
    template<class T> using Ptr = Microsoft::WRL::ComPtr<T>;
    Ptr<ID3D12Device> device_;
    Ptr<ID3D12CommandQueue> queue_;
    Ptr<IDXGISwapChain3> chain_;
    Ptr<ID3D12Resource> target_, upload_, readback_;
    Ptr<ID3D12Fence> fence_;
    UINT64 serial_ = 0;
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT layout_{};
    clientmenu::DxgiPainter painter_;

    static void Check(HRESULT result, const char* operation)
    {
        if (FAILED(result))
        {
            char message[192];
            std::snprintf(message, sizeof(message), "%s failed (0x%08lX)", operation, result);
            throw std::runtime_error(message);
        }
    }

    void Copy(bool upload)
    {
        Ptr<ID3D12CommandAllocator> allocator;
        Ptr<ID3D12GraphicsCommandList> list;
        Check(device_->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,
            IID_PPV_ARGS(&allocator)), "CreateCommandAllocator");
        Check(device_->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(), nullptr,
            IID_PPV_ARGS(&list)), "CreateCommandList");
        D3D12_RESOURCE_BARRIER barrier{};
        barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        barrier.Transition.pResource = target_.Get();
        barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_PRESENT;
        barrier.Transition.StateAfter = upload ? D3D12_RESOURCE_STATE_COPY_DEST : D3D12_RESOURCE_STATE_COPY_SOURCE;
        list->ResourceBarrier(1, &barrier);

        D3D12_TEXTURE_COPY_LOCATION buffer{}, texture{};
        buffer.pResource = upload ? upload_.Get() : readback_.Get();
        buffer.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        buffer.PlacedFootprint = layout_;
        texture.pResource = target_.Get();
        texture.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        if (upload) list->CopyTextureRegion(&texture, 0, 0, 0, &buffer, nullptr);
        else list->CopyTextureRegion(&buffer, 0, 0, 0, &texture, nullptr);
        std::swap(barrier.Transition.StateBefore, barrier.Transition.StateAfter);
        list->ResourceBarrier(1, &barrier);
        Check(list->Close(), "Close command list");
        ID3D12CommandList* lists[]{list.Get()};
        queue_->ExecuteCommandLists(1, lists);
        Check(queue_->Signal(fence_.Get(), ++serial_), "Queue signal");
        // A null event makes this a synchronous wait. The allocator and list
        // stay alive until all commands and the preceding D3D11On12 flush finish.
        Check(fence_->SetEventOnCompletion(serial_, nullptr), "Wait for copy");
        Check(device_->GetDeviceRemovedReason(), "WARP device");
    }

public:
    WarpSurface(UINT width, UINT height, const std::vector<BYTE>& background)
    {
        Ptr<IDXGIFactory4> factory;
        Ptr<IDXGIAdapter> adapter;
        Check(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory)), "CreateDXGIFactory2");
        Check(factory->EnumWarpAdapter(IID_PPV_ARGS(&adapter)), "EnumWarpAdapter");
        Check(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device_)), "Create WARP device");
        D3D12_COMMAND_QUEUE_DESC queue{};
        Check(device_->CreateCommandQueue(&queue, IID_PPV_ARGS(&queue_)), "CreateCommandQueue");
        Check(device_->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence_)), "CreateFence");

        DXGI_SWAP_CHAIN_DESC1 desc{};
        desc.Width = width;
        desc.Height = height;
        desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        desc.BufferCount = 2;
        desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
        desc.Scaling = DXGI_SCALING_STRETCH;
        desc.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
        Ptr<IDXGISwapChain1> chain;
        Check(factory->CreateSwapChainForComposition(queue_.Get(), &desc, nullptr, &chain), "Create composition chain");
        Check(chain.As(&chain_), "Query swap chain");
        Check(chain_->GetBuffer(chain_->GetCurrentBackBufferIndex(), IID_PPV_ARGS(&target_)), "Get back buffer");

        const auto texture = target_->GetDesc();
        UINT64 bytes = 0;
        device_->GetCopyableFootprints(&texture, 0, 1, 0, &layout_, nullptr, nullptr, &bytes);
        D3D12_RESOURCE_DESC buffer{};
        buffer.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        buffer.Width = bytes;
        buffer.Height = buffer.DepthOrArraySize = buffer.MipLevels = 1;
        buffer.SampleDesc.Count = 1;
        buffer.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        D3D12_HEAP_PROPERTIES heap{};
        heap.Type = D3D12_HEAP_TYPE_READBACK;
        Check(device_->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &buffer,
            D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&readback_)), "Create readback buffer");
        heap.Type = D3D12_HEAP_TYPE_UPLOAD;
        Check(device_->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &buffer,
            D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&upload_)), "Create upload buffer");

        BYTE* mapped = nullptr;
        const D3D12_RANGE noRead{};
        Check(upload_->Map(0, &noRead, reinterpret_cast<void**>(&mapped)), "Map upload buffer");
        for (size_t y = 0; y < height; ++y)
            std::memcpy(mapped + y * layout_.Footprint.RowPitch, background.data() + y * width * 4, width * 4);
        upload_->Unmap(0, nullptr);
    }

#ifdef VISUAL_NOTICE_SAMPLE
    // Exercise the real retained artwork on a transparent D2D target, then
    // apply the same premultiplied source-over operation as desktop composition.
    static void Composite(std::vector<BYTE>& scene, const std::shared_ptr<const clientmenu::MenuPixels>& menu,
        const clientmenu::NoticeSample& sample, D2D1_SIZE_U size = {})
    {
        Ptr<ID3D11Device> graphics;
        Check(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
            nullptr, 0, D3D11_SDK_VERSION, &graphics, nullptr, nullptr), "Overlay WARP");
        Ptr<IDXGIDevice> dxgi;
        Ptr<ID2D1DeviceContext> canvas;
        Check(graphics.As(&dxgi), "Overlay device");
        Ptr<ID2D1Device> drawing;
        Check(D2D1CreateDevice(dxgi.Get(), nullptr, &drawing), "Overlay drawing");
        Check(drawing->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &canvas), "Overlay context");
        if (!size.width) size = menu ? D2D1::SizeU(menu->width, menu->height) : sample.size;
        if (scene.size() != size_t(size.width) * size.height * 4)
            throw std::runtime_error("Overlay and scene dimensions differ");
        const auto format = D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED);
        Ptr<ID2D1Bitmap1> target, cpu;
        Check(canvas->CreateBitmap(size, nullptr, 0, D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET,
            format), &target), "Overlay target");
        Check(canvas->CreateBitmap(size, nullptr, 0, D2D1::BitmapProperties1(
            D2D1_BITMAP_OPTIONS_CPU_READ | D2D1_BITMAP_OPTIONS_CANNOT_DRAW, format), &cpu), "Overlay readback");
        clientmenu::MenuArtwork art;
        Check(art.Prepare(canvas.Get(), menu, sample), "Prepare retained overlay");
        canvas->SetTarget(target.Get());
        canvas->BeginDraw();
        canvas->Clear(D2D1::ColorF(0, 0.f));
        art.Draw(canvas.Get(), size, menu.get(), clientmenu::menuOpacity.load(), 0);
        Check(canvas->EndDraw(), "Draw retained overlay");
        canvas->SetTarget(nullptr);
        Check(cpu->CopyFromBitmap(nullptr, target.Get(), nullptr), "Copy retained overlay");
        D2D1_MAPPED_RECT map{};
        Check(cpu->Map(D2D1_MAP_OPTIONS_READ, &map), "Map retained overlay");
        for (UINT y = 0; y < size.height; ++y)
            for (UINT x = 0; x < size.width; ++x)
            {
                const auto* src = map.bits + y * map.pitch + x * 4;
                auto* dst = scene.data() + (y * size.width + x) * 4;
                for (int c = 0; c < 3; ++c)
                    dst[c] = BYTE((std::min)(255, src[c] + ((255 - src[3]) * dst[c] + 127) / 255));
            }
        Check(cpu->Unmap(), "Unmap retained overlay");
    }
#endif

    std::vector<BYTE> Render(const std::shared_ptr<const clientmenu::MenuPixels>& menu
#ifdef VISUAL_NOTICES
        , const std::shared_ptr<const clientmenu::NoticePixels>& notice = {}
#ifdef VISUAL_PAGE_LAYERS
        , float offset = 0
#ifdef VISUAL_RETAINED_MENU
        , bool includeArtwork = true
#ifdef VISUAL_NOTICE_SAMPLE
        , clientmenu::NoticeSample* sample = nullptr, double now = double(GetTickCount64()), bool retainNotice = false
#ifdef VISUAL_TAB_LIST
        , const std::shared_ptr<const tablist::Frame>& tab = {}
#ifdef VISUAL_HUD_BLUR
        , fpscounter::Background fps = {}
#endif
#endif
#endif
#endif
#endif
#endif
    )
    {
        Copy(true);
#ifdef VISUAL_NOTICES
#ifdef VISUAL_PAGE_LAYERS
        Check(painter_.Draw(chain_.Get(), queue_.Get(), menu, notice, nullptr, clientmenu::menuOpacity.load(), offset
#ifdef VISUAL_RETAINED_MENU
            , includeArtwork
#ifdef VISUAL_NOTICE_SAMPLE
            , sample, retainNotice, now
#ifdef VISUAL_TAB_LIST
            , tab
#ifdef VISUAL_HUD_BLUR
            , fps
#endif
#endif
#endif
#endif
            ),
            "Draw menu layers and notice");
#else
        Check(painter_.Draw(chain_.Get(), queue_.Get(), menu, notice), "Draw menu and notice");
#endif
#else
        Check(painter_.Draw(chain_.Get(), queue_.Get(), menu), "Draw menu");
#endif
        Copy(false);
        const auto& footprint = layout_.Footprint;
        const size_t stride = footprint.Width * 4;
        std::vector<BYTE> result(stride * footprint.Height);
        BYTE* mapped = nullptr;
        Check(readback_->Map(0, nullptr, reinterpret_cast<void**>(&mapped)), "Map readback buffer");
        for (size_t y = 0; y < footprint.Height; ++y)
            std::memcpy(result.data() + y * stride, mapped + y * footprint.RowPitch, stride);
        const D3D12_RANGE noWrite{};
        readback_->Unmap(0, &noWrite);
        return result;
    }
};
