#pragma once

#include <d2d1.h>
#include <dwrite.h>
#include <wrl/client.h>

namespace browsebai {

struct SharedD2DFactories {
    Microsoft::WRL::ComPtr<ID2D1Factory> d2d;
    Microsoft::WRL::ComPtr<IDWriteFactory> dwrite;
};

inline SharedD2DFactories& SharedD2DStorage() {
    static SharedD2DFactories s_shared;
    return s_shared;
}

inline ID2D1Factory* GetSharedD2DFactory() {
    auto& st = SharedD2DStorage();
    if (!st.d2d) {
        D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, st.d2d.GetAddressOf());
    }
    return st.d2d.Get();
}

inline IDWriteFactory* GetSharedDWriteFactory() {
    auto& st = SharedD2DStorage();
    if (!st.dwrite) {
        DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                            reinterpret_cast<IUnknown**>(st.dwrite.GetAddressOf()));
    }
    return st.dwrite.Get();
}

inline void ReleaseSharedD2DFactories() {
    auto& st = SharedD2DStorage();
    st.dwrite.Reset();
    st.d2d.Reset();
}

} // namespace browsebai
