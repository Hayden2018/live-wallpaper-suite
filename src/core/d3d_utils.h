#pragma once

// core/d3d_utils.h
// Shared Direct3D 11, DXBC/HLSL resource loading, WIC texture/PNG,
// and column-major 4x4 matrix math utilities for all scenes in LiveWallpaperSuite.

#include <windows.h>
#include <d3d11.h>
#include <wrl/client.h>

#include <array>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

namespace suite {

constexpr float kPi      = 3.14159265358979323846f;
constexpr float kTwoPi   = 6.28318530717958647692f;
constexpr float kDeg2Rad = kPi / 180.0f;

inline float Clamp01(float x) { return x < 0.0f ? 0.0f : (x > 1.0f ? 1.0f : x); }

inline float Smoothstep(float e0, float e1, float x) {
    float t = Clamp01((x - e0) / (e1 - e0));
    return t * t * (3.0f - 2.0f * t);
}

inline void Norm3(float& x, float& y, float& z) {
    float l = std::sqrt(x * x + y * y + z * z);
    if (l > 1e-6f) { x /= l; y /= l; z /= l; }
}

// Column-major 4x4 matrix helpers (matching HLSL default column-major cbuffer layout)
std::array<float, 16> MatIdentity();
std::array<float, 16> MatMul(const std::array<float, 16>& a, const std::array<float, 16>& b);
std::array<float, 16> MatPerspectiveRH_ZO(float fovyRad, float aspect, float nearZ, float farZ);
std::array<float, 16> MatLookAtRH(const float eye[3], const float center[3], const float up[3],
                                  float outRight[3], float outUp[3], float outFwd[3]);
std::array<float, 16> MatInvert(const std::array<float, 16>& m);
bool ProjectPoint(const std::array<float, 16>& vp, float x, float y, float z, float& outU, float& outV);

// String & HRESULT helpers
std::wstring HrHex(HRESULT hr);
std::wstring Utf8ToWide(const char* s, size_t len);
std::wstring Utf8ToWide(const std::string& s);
std::string  WideToUtf8(const std::wstring& w);

// Embedded RT_RCDATA resource loader
bool LoadEmbeddedResource(int resId, const void*& outPtr, DWORD& outSize);

// Precompiled DXBC (.cso) / live HLSL shader loader
struct ShaderBytes {
    const void* ptr = nullptr;
    size_t size = 0;
    Microsoft::WRL::ComPtr<ID3DBlob> ownedBlob;
};

// Loads precompiled DXBC from RCDATA (csoResId) when forceRecompileFromSource == false.
// Falls back to compiling hlslDiskPath (or embedded hlslFallbackResId + commonFallbackResId)
// with D3DCOMPILE_OPTIMIZATION_LEVEL1 on Reload Shaders or missing CSO.
bool LoadShaderCsoOrHlsl(bool forceRecompileFromSource,
                         int csoResId,
                         const std::wstring& hlslDiskPath,
                         int hlslFallbackResId,
                         int commonFallbackResId,
                         const char* debugName,
                         const char* entry,
                         const char* target,
                         ShaderBytes& outBytes);

bool CreateVSFromCsoOrHlsl(ID3D11Device* dev,
                           bool forceRecompileFromSource,
                           int csoResId,
                           const std::wstring& hlslDiskPath,
                           int hlslFallbackResId,
                           int commonFallbackResId,
                           const char* debugName,
                           const char* entry,
                           Microsoft::WRL::ComPtr<ID3D11VertexShader>& outVs,
                           ShaderBytes* outBytes = nullptr);

bool CreatePSFromCsoOrHlsl(ID3D11Device* dev,
                           bool forceRecompileFromSource,
                           int csoResId,
                           const std::wstring& hlslDiskPath,
                           int hlslFallbackResId,
                           int commonFallbackResId,
                           const char* debugName,
                           const char* entry,
                           Microsoft::WRL::ComPtr<ID3D11PixelShader>& outPs);

// WIC image decoding & PNG saving
bool LoadImageRgba8FromResourceOrFile(const std::wstring& diskPath, int resId,
                                      uint32_t& outW, uint32_t& outH, std::vector<uint8_t>& outRgba);
bool CreateMipmappedTextureRGBA8(ID3D11Device* dev, ID3D11DeviceContext* ctx,
                                 uint32_t w, uint32_t h, const uint8_t* rgba,
                                 Microsoft::WRL::ComPtr<ID3D11Texture2D>& outTex,
                                 Microsoft::WRL::ComPtr<ID3D11ShaderResourceView>& outSrv);
bool SaveRgba8ToPngWIC(const std::wstring& path, uint32_t width, uint32_t height,
                       const uint8_t* data, uint32_t rowPitch, bool isBgra = false);

// Offscreen HDR & Depth render targets
bool CreateHdrTarget(ID3D11Device* dev, uint32_t w, uint32_t h,
                     Microsoft::WRL::ComPtr<ID3D11Texture2D>& outTex,
                     Microsoft::WRL::ComPtr<ID3D11RenderTargetView>& outRtv,
                     Microsoft::WRL::ComPtr<ID3D11ShaderResourceView>& outSrv,
                     DXGI_FORMAT fmt = DXGI_FORMAT_R16G16B16A16_FLOAT);

bool CreateDepthTarget(ID3D11Device* dev, uint32_t w, uint32_t h,
                       Microsoft::WRL::ComPtr<ID3D11Texture2D>& outTex,
                       Microsoft::WRL::ComPtr<ID3D11DepthStencilView>& outDsv,
                       Microsoft::WRL::ComPtr<ID3D11ShaderResourceView>& outSrv);

// Immutable GPU mesh upload helper
struct GpuMesh {
    Microsoft::WRL::ComPtr<ID3D11Buffer> vb;
    Microsoft::WRL::ComPtr<ID3D11Buffer> ib;
    uint32_t stride = 0;
    uint32_t indexCount = 0;
    void Reset() { vb.Reset(); ib.Reset(); stride = 0; indexCount = 0; }
};

template <typename VertexT>
bool UploadGpuMesh(ID3D11Device* dev, const std::vector<VertexT>& verts,
                   const std::vector<uint32_t>& indices, GpuMesh& outMesh) {
    outMesh.Reset();
    if (!dev || verts.empty() || indices.empty()) return false;

    D3D11_BUFFER_DESC vbd{};
    vbd.ByteWidth = static_cast<UINT>(verts.size() * sizeof(VertexT));
    vbd.Usage = D3D11_USAGE_IMMUTABLE;
    vbd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
    D3D11_SUBRESOURCE_DATA vsd{verts.data(), 0, 0};
    if (FAILED(dev->CreateBuffer(&vbd, &vsd, &outMesh.vb))) return false;

    D3D11_BUFFER_DESC ibd{};
    ibd.ByteWidth = static_cast<UINT>(indices.size() * sizeof(uint32_t));
    ibd.Usage = D3D11_USAGE_IMMUTABLE;
    ibd.BindFlags = D3D11_BIND_INDEX_BUFFER;
    D3D11_SUBRESOURCE_DATA isd{indices.data(), 0, 0};
    if (FAILED(dev->CreateBuffer(&ibd, &isd, &outMesh.ib))) {
        outMesh.Reset();
        return false;
    }

    outMesh.stride = static_cast<uint32_t>(sizeof(VertexT));
    outMesh.indexCount = static_cast<uint32_t>(indices.size());
    return true;
}

} // namespace suite
