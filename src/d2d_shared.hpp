#pragma once

#include <windows.h>
#include <d2d1_1.h>
#include <d3d11.h>
#include <dcomp.h>
#include <dwrite.h>
#include <dxgi1_3.h>
#include <wincodec.h>
#include <wrl/client.h>

namespace browsebai {

struct SharedD2DFactories {
    Microsoft::WRL::ComPtr<ID2D1Factory1> d2d1;
    Microsoft::WRL::ComPtr<IDWriteFactory> dwrite;
    Microsoft::WRL::ComPtr<ID3D11Device> d3dDevice;
    Microsoft::WRL::ComPtr<IDXGIDevice> dxgiDevice;
    Microsoft::WRL::ComPtr<ID2D1Device> d2dDevice;
    Microsoft::WRL::ComPtr<IDCompositionDevice> dcompDevice;
    Microsoft::WRL::ComPtr<IWICImagingFactory> wicFactory;
    bool gpu_failed = false;
};

inline SharedD2DFactories& SharedD2DStorage() {
    static SharedD2DFactories s_shared;
    return s_shared;
}

inline ID2D1Factory1* GetSharedD2DFactory1() {
    auto& st = SharedD2DStorage();
    if (!st.d2d1) {
        D2D1_FACTORY_OPTIONS opts{};
        D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1),
                          &opts, reinterpret_cast<void**>(st.d2d1.GetAddressOf()));
    }
    return st.d2d1.Get();
}

inline ID2D1Factory* GetSharedD2DFactory() {
    return GetSharedD2DFactory1();
}

inline IDWriteFactory* GetSharedDWriteFactory() {
    auto& st = SharedD2DStorage();
    if (!st.dwrite) {
        DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                            reinterpret_cast<IUnknown**>(st.dwrite.GetAddressOf()));
    }
    return st.dwrite.Get();
}

inline IWICImagingFactory* GetSharedUiWicFactory() {
    auto& st = SharedD2DStorage();
    if (!st.wicFactory) {
        CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                         IID_PPV_ARGS(st.wicFactory.GetAddressOf()));
    }
    return st.wicFactory.Get();
}

inline bool EnsureSharedGpuDevices() {
    auto& st = SharedD2DStorage();
    if (st.d2dDevice && st.dxgiDevice && st.dcompDevice) return true;
    if (st.gpu_failed) return false;

    ID2D1Factory1* f1 = GetSharedD2DFactory1();
    if (!f1) { st.gpu_failed = true; return false; }

    static constexpr D3D_FEATURE_LEVEL kLevels[] = {
        D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0,
        D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0,
        D3D_FEATURE_LEVEL_9_3,  D3D_FEATURE_LEVEL_9_1
    };
    const UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT | D3D11_CREATE_DEVICE_SINGLETHREADED;
    Microsoft::WRL::ComPtr<ID3D11Device> dev;
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags,
                                   kLevels, ARRAYSIZE(kLevels), D3D11_SDK_VERSION,
                                   dev.GetAddressOf(), nullptr, nullptr);
    if (FAILED(hr) || !dev) {
        st.gpu_failed = true;
        return false;
    }

    Microsoft::WRL::ComPtr<IDXGIDevice> dxgi;
    if (FAILED(dev.As(&dxgi)) || !dxgi) { st.gpu_failed = true; return false; }
    Microsoft::WRL::ComPtr<IDXGIDevice1> dxgi1;
    if (SUCCEEDED(dxgi.As(&dxgi1)) && dxgi1) {
        dxgi1->SetMaximumFrameLatency(1);
    }

    Microsoft::WRL::ComPtr<ID2D1Device> d2d_dev;
    if (FAILED(f1->CreateDevice(dxgi.Get(), d2d_dev.GetAddressOf())) || !d2d_dev) {
        st.gpu_failed = true;
        return false;
    }

    Microsoft::WRL::ComPtr<IDCompositionDevice> dcomp;
    if (FAILED(DCompositionCreateDevice(dxgi.Get(), __uuidof(IDCompositionDevice),
                                        reinterpret_cast<void**>(dcomp.GetAddressOf()))) || !dcomp) {
        st.gpu_failed = true;
        return false;
    }

    st.d3dDevice = std::move(dev);
    st.dxgiDevice = std::move(dxgi);
    st.d2dDevice = std::move(d2d_dev);
    st.dcompDevice = std::move(dcomp);
    return true;
}

inline IDXGIDevice* GetSharedDxgiDevice() {
    return EnsureSharedGpuDevices() ? SharedD2DStorage().dxgiDevice.Get() : nullptr;
}

inline ID2D1Device* GetSharedD2DDevice() {
    return EnsureSharedGpuDevices() ? SharedD2DStorage().d2dDevice.Get() : nullptr;
}

inline IDCompositionDevice* GetSharedDCompDevice() {
    return EnsureSharedGpuDevices() ? SharedD2DStorage().dcompDevice.Get() : nullptr;
}

inline void TrimSharedGpuMemory() {
    auto& st = SharedD2DStorage();
    if (!st.dxgiDevice) return;
    Microsoft::WRL::ComPtr<IDXGIDevice3> dxgi3;
    if (SUCCEEDED(st.dxgiDevice.As(&dxgi3)) && dxgi3) {
        dxgi3->Trim();
    }
}

inline void ResetSharedGpuDevices() {
    auto& st = SharedD2DStorage();
    st.dcompDevice.Reset();
    st.d2dDevice.Reset();
    st.dxgiDevice.Reset();
    st.d3dDevice.Reset();
    st.gpu_failed = false;
}

inline void ReleaseSharedD2DFactories() {
    ResetSharedGpuDevices();
    auto& st = SharedD2DStorage();
    st.wicFactory.Reset();
    st.dwrite.Reset();
    st.d2d1.Reset();
}

} // namespace browsebai
