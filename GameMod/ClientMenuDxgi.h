#pragma once

#include <d2d1_1.h>
#include <d2d1effects.h>
#include <d3d11on12.h>
#include <d3d12.h>
#include <dxgi1_4.h>
#include <wrl/client.h>
#include <atomic>
#include <memory>
#include <vector>

#pragma comment(lib, "d2d1.lib")
#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "d3d12.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "dxguid.lib")

namespace clientmenu
{
    struct MenuPixels
    {
        UINT width;
        UINT height;
        std::vector<BYTE> bgra;
    };

    class DxgiPainter
    {
        using Device = Microsoft::WRL::ComPtr<ID3D11Device>;
        template<typename T> using Ptr = Microsoft::WRL::ComPtr<T>;

    public:
        HRESULT Draw(IDXGISwapChain3* chain, ID3D12CommandQueue* queue,
            const std::shared_ptr<const MenuPixels>& menu, D2D1_POINT_2F cursor)
        {
            if (queue_.Get() != queue && !Initialize(queue)) return E_NOINTERFACE;
            Ptr<ID3D12Resource> buffer;
            HRESULT result = chain->GetBuffer(chain->GetCurrentBackBufferIndex(), IID_PPV_ARGS(&buffer));
            if (FAILED(result)) return result;
            const auto desc = buffer->GetDesc();
            if (desc.SampleDesc.Count != 1 || desc.Width > 16384 || desc.Height > 16384 ||
                !canvas_->IsDxgiFormatSupported(desc.Format)) return D2DERR_UNSUPPORTED_PIXEL_FORMAT;

            Ptr<ID3D11Resource> wrapped;
            D3D11_RESOURCE_FLAGS flags{D3D11_BIND_RENDER_TARGET, 0, 0, 0};
            result = interop_->CreateWrappedResource(buffer.Get(), &flags, D3D12_RESOURCE_STATE_PRESENT,
                D3D12_RESOURCE_STATE_PRESENT, IID_PPV_ARGS(&wrapped));
            if (FAILED(result)) return result;
            Ptr<IDXGISurface> surface;
            result = wrapped.As(&surface);
            if (FAILED(result)) return result;
            Ptr<ID2D1Bitmap1> target;
            const auto size = D2D1::SizeU(static_cast<UINT>(desc.Width), desc.Height);
            const auto pixelFormat = D2D1::PixelFormat(desc.Format, D2D1_ALPHA_MODE_IGNORE);
            const auto targetProperties = D2D1::BitmapProperties1(
                D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW, pixelFormat);
            result = canvas_->CreateBitmapFromDxgiSurface(surface.Get(), &targetProperties, &target);
            if (FAILED(result)) return result;
            result = PrepareBitmaps(size, pixelFormat, menu);
            if (FAILED(result)) return result;

            ID3D11Resource* resources[]{wrapped.Get()};
            interop_->AcquireWrappedResources(resources, 1);
            result = scene_->CopyFromBitmap(nullptr, target.Get(), nullptr);
            if (SUCCEEDED(result))
            {
                const auto destination = D2D1::RectF(0, 0, static_cast<float>(size.width), static_cast<float>(size.height));
                canvas_->SetTarget(target.Get());
                canvas_->BeginDraw();
                canvas_->SetPrimitiveBlend(D2D1_PRIMITIVE_BLEND_COPY);
                canvas_->DrawImage(blur_.Get());
                canvas_->SetPrimitiveBlend(D2D1_PRIMITIVE_BLEND_SOURCE_OVER);
                canvas_->DrawBitmap(interface_.Get(), &destination, 1.0f, D2D1_INTERPOLATION_MODE_LINEAR);
                DrawCursor(cursor.x * destination.right, cursor.y * destination.bottom);
                result = canvas_->EndDraw();
                canvas_->SetTarget(nullptr);
            }
            interop_->ReleaseWrappedResources(resources, 1);
            // Release every backbuffer reference before Present or a resize.
            target.Reset();
            surface.Reset();
            wrapped.Reset();
            context_->Flush();
            if (FAILED(result)) Reset();
            return result;
        }

        void Reset()
        {
            uploaded_.reset();
            interface_.Reset();
            scene_.Reset();
            blur_.Reset();
            cursorWhite_.Reset();
            cursorBlack_.Reset();
            canvas_.Reset();
            interop_.Reset();
            context_.Reset();
            queue_.Reset();
        }

    private:
        bool Initialize(ID3D12CommandQueue* queue)
        {
            Reset();
            Ptr<ID3D12Device> device12;
            if (FAILED(queue->GetDevice(IID_PPV_ARGS(&device12)))) return false;
            IUnknown* queues[]{queue};
            Device device;
            if (FAILED(D3D11On12CreateDevice(device12.Get(), D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                nullptr, 0, queues, 1, 0, &device, &context_, nullptr))) return false;
            Ptr<IDXGIDevice> dxgi;
            Ptr<ID2D1Factory1> factory;
            Ptr<ID2D1Device> device2d;
            if (FAILED(device.As(&dxgi)) || FAILED(device.As(&interop_)) ||
                FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, factory.GetAddressOf())) ||
                FAILED(factory->CreateDevice(dxgi.Get(), &device2d)) ||
                FAILED(device2d->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &canvas_)) ||
                FAILED(canvas_->CreateEffect(CLSID_D2D1GaussianBlur, &blur_)) ||
                FAILED(blur_->SetValue(D2D1_GAUSSIANBLUR_PROP_STANDARD_DEVIATION, 7.0f)) ||
                FAILED(blur_->SetValue(D2D1_GAUSSIANBLUR_PROP_OPTIMIZATION, D2D1_GAUSSIANBLUR_OPTIMIZATION_SPEED)) ||
                FAILED(blur_->SetValue(D2D1_GAUSSIANBLUR_PROP_BORDER_MODE, D2D1_BORDER_MODE_HARD)) ||
                FAILED(canvas_->CreateSolidColorBrush(D2D1::ColorF(D2D1::ColorF::White), &cursorWhite_)) ||
                FAILED(canvas_->CreateSolidColorBrush(D2D1::ColorF(D2D1::ColorF::Black), &cursorBlack_)))
            {
                Reset();
                return false;
            }
            queue_ = queue;
            return true;
        }

        HRESULT PrepareBitmaps(D2D1_SIZE_U size, D2D1_PIXEL_FORMAT format,
            const std::shared_ptr<const MenuPixels>& menu)
        {
            if (!scene_ || scene_->GetPixelSize().width != size.width ||
                scene_->GetPixelSize().height != size.height || scene_->GetPixelFormat().format != format.format)
            {
                const auto properties = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE, format);
                const HRESULT result = canvas_->CreateBitmap(size, nullptr, 0, &properties,
                    scene_.ReleaseAndGetAddressOf());
                if (FAILED(result)) return result;
                blur_->SetInput(0, scene_.Get());
            }
            if (menu != uploaded_)
            {
                const auto properties = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE,
                    D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
                uploaded_.reset();
                const HRESULT result = canvas_->CreateBitmap(D2D1::SizeU(menu->width, menu->height),
                    menu->bgra.data(), menu->width * 4, &properties, interface_.ReleaseAndGetAddressOf());
                if (FAILED(result)) return result;
                uploaded_ = menu;
            }
            return S_OK;
        }

        void DrawCursor(float x, float y)
        {
            const float length = 7.0f;
            for (auto brush : {cursorBlack_.Get(), cursorWhite_.Get()})
            {
                const float width = brush == cursorBlack_.Get() ? 4.0f : 2.0f;
                canvas_->DrawLine(D2D1::Point2F(x - length, y), D2D1::Point2F(x + length, y), brush, width);
                canvas_->DrawLine(D2D1::Point2F(x, y - length), D2D1::Point2F(x, y + length), brush, width);
            }
        }

        Ptr<ID3D12CommandQueue> queue_;
        Ptr<ID3D11DeviceContext> context_;
        Ptr<ID3D11On12Device> interop_;
        Ptr<ID2D1DeviceContext> canvas_;
        Ptr<ID2D1Effect> blur_;
        Ptr<ID2D1Bitmap1> scene_;
        Ptr<ID2D1Bitmap1> interface_;
        Ptr<ID2D1SolidColorBrush> cursorWhite_;
        Ptr<ID2D1SolidColorBrush> cursorBlack_;
        std::shared_ptr<const MenuPixels> uploaded_;
    };
}
