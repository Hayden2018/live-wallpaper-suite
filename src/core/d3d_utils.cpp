// core/d3d_utils.cpp
// Shared Direct3D 11, DXBC/HLSL resource loading, WIC texture/PNG,
// and column-major 4x4 matrix math utilities for LiveWallpaperSuite.

#include "core/d3d_utils.h"
#include "core/desktop_host.h"

#include <d3dcompiler.h>
#include <wincodec.h>

#include <algorithm>
#include <cstdio>
#include <cstring>

using Microsoft::WRL::ComPtr;

namespace suite {

namespace {

class EmbeddedCommonInclude final : public ID3DInclude {
public:
    explicit EmbeddedCommonInclude(int commonResId) : m_commonResId(commonResId) {}

    HRESULT __stdcall Open(D3D_INCLUDE_TYPE, LPCSTR pFileName, LPCVOID, LPCVOID* ppData, UINT* pBytes) override {
        if (m_commonResId > 0 && pFileName && (_stricmp(pFileName, "common.hlsli") == 0)) {
            const void* ptr = nullptr;
            DWORD sz = 0;
            if (LoadEmbeddedResource(m_commonResId, ptr, sz)) {
                *ppData = ptr;
                *pBytes = sz;
                return S_OK;
            }
        }
        return E_FAIL;
    }
    HRESULT __stdcall Close(LPCVOID) override { return S_OK; }

private:
    int m_commonResId = 0;
};

bool DecodeWicDecoderToRgba8(IWICImagingFactory* factory, IWICBitmapDecoder* decoder,
                             uint32_t& outW, uint32_t& outH, std::vector<uint8_t>& outRgba) {
    ComPtr<IWICBitmapFrameDecode> frame;
    HRESULT hr = decoder->GetFrame(0, &frame);
    UINT w = 0, h = 0;
    if (SUCCEEDED(hr)) hr = frame->GetSize(&w, &h);
    ComPtr<IWICFormatConverter> conv;
    if (SUCCEEDED(hr)) hr = factory->CreateFormatConverter(&conv);
    if (SUCCEEDED(hr)) {
        hr = conv->Initialize(frame.Get(), GUID_WICPixelFormat32bppRGBA,
                              WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom);
    }
    if (FAILED(hr) || w == 0 || h == 0) return false;
    outRgba.resize(static_cast<size_t>(w) * h * 4);
    hr = conv->CopyPixels(nullptr, w * 4, static_cast<UINT>(outRgba.size()), outRgba.data());
    if (FAILED(hr)) return false;
    outW = w;
    outH = h;
    return true;
}

} // namespace

std::array<float, 16> MatIdentity() {
    return {
        1, 0, 0, 0,
        0, 1, 0, 0,
        0, 0, 1, 0,
        0, 0, 0, 1
    };
}

std::array<float, 16> MatMul(const std::array<float, 16>& a, const std::array<float, 16>& b) {
    std::array<float, 16> out{};
    for (int col = 0; col < 4; ++col) {
        float b0 = b[col * 4 + 0], b1 = b[col * 4 + 1], b2 = b[col * 4 + 2], b3 = b[col * 4 + 3];
        out[col * 4 + 0] = a[0] * b0 + a[4] * b1 + a[8]  * b2 + a[12] * b3;
        out[col * 4 + 1] = a[1] * b0 + a[5] * b1 + a[9]  * b2 + a[13] * b3;
        out[col * 4 + 2] = a[2] * b0 + a[6] * b1 + a[10] * b2 + a[14] * b3;
        out[col * 4 + 3] = a[3] * b0 + a[7] * b1 + a[11] * b2 + a[15] * b3;
    }
    return out;
}

std::array<float, 16> MatPerspectiveRH_ZO(float fovyRad, float aspect, float nearZ, float farZ) {
    std::array<float, 16> m{};
    float f = 1.0f / std::tan(fovyRad * 0.5f);
    m[0]  = f / std::max(0.01f, aspect);
    m[5]  = f;
    m[10] = farZ / (nearZ - farZ);
    m[11] = -1.0f;
    m[14] = (farZ * nearZ) / (nearZ - farZ);
    return m;
}

std::array<float, 16> MatLookAtRH(const float eye[3], const float center[3], const float up[3],
                                  float outRight[3], float outUp[3], float outFwd[3]) {
    float zx = eye[0] - center[0], zy = eye[1] - center[1], zz = eye[2] - center[2];
    Norm3(zx, zy, zz);
    float xx = up[1] * zz - up[2] * zy;
    float xy = up[2] * zx - up[0] * zz;
    float xz = up[0] * zy - up[1] * zx;
    Norm3(xx, xy, xz);
    float yx = zy * xz - zz * xy;
    float yy = zz * xx - zx * xz;
    float yz = zx * xy - zy * xx;

    outRight[0] = xx; outRight[1] = xy; outRight[2] = xz;
    outUp[0]    = yx; outUp[1]    = yy; outUp[2]    = yz;
    outFwd[0]   = -zx; outFwd[1]  = -zy; outFwd[2]  = -zz;

    std::array<float, 16> m{};
    m[0] = xx; m[1] = yx; m[2]  = zx; m[3]  = 0.0f;
    m[4] = xy; m[5] = yy; m[6]  = zy; m[7]  = 0.0f;
    m[8] = xz; m[9] = yz; m[10] = zz; m[11] = 0.0f;
    m[12] = -(xx * eye[0] + xy * eye[1] + xz * eye[2]);
    m[13] = -(yx * eye[0] + yy * eye[1] + yz * eye[2]);
    m[14] = -(zx * eye[0] + zy * eye[1] + zz * eye[2]);
    m[15] = 1.0f;
    return m;
}

std::array<float, 16> MatInvert(const std::array<float, 16>& m) {
    std::array<float, 16> inv{};
    inv[0]  =  m[5]*m[10]*m[15] - m[5]*m[11]*m[14] - m[9]*m[6]*m[15] + m[9]*m[7]*m[14] + m[13]*m[6]*m[11] - m[13]*m[7]*m[10];
    inv[4]  = -m[4]*m[10]*m[15] + m[4]*m[11]*m[14] + m[8]*m[6]*m[15] - m[8]*m[7]*m[14] - m[12]*m[6]*m[11] + m[12]*m[7]*m[10];
    inv[8]  =  m[4]*m[9]*m[15]  - m[4]*m[11]*m[13] - m[8]*m[5]*m[15] + m[8]*m[7]*m[13] + m[12]*m[5]*m[11] - m[12]*m[7]*m[9];
    inv[12] = -m[4]*m[9]*m[14]  + m[4]*m[10]*m[13] + m[8]*m[5]*m[14] - m[8]*m[6]*m[13] - m[12]*m[5]*m[10] + m[12]*m[6]*m[9];
    inv[1]  = -m[1]*m[10]*m[15] + m[1]*m[11]*m[14] + m[9]*m[2]*m[15] - m[9]*m[3]*m[14] - m[13]*m[2]*m[11] + m[13]*m[3]*m[10];
    inv[5]  =  m[0]*m[10]*m[15] - m[0]*m[11]*m[14] - m[8]*m[2]*m[15] + m[8]*m[3]*m[14] + m[12]*m[2]*m[11] - m[12]*m[3]*m[10];
    inv[9]  = -m[0]*m[9]*m[15]  + m[0]*m[11]*m[13] + m[8]*m[1]*m[15] - m[8]*m[3]*m[13] - m[12]*m[1]*m[11] + m[12]*m[3]*m[9];
    inv[13] =  m[0]*m[9]*m[14]  - m[0]*m[10]*m[13] - m[8]*m[1]*m[14] + m[8]*m[2]*m[13] + m[12]*m[1]*m[10] - m[12]*m[2]*m[9];
    inv[2]  =  m[1]*m[6]*m[15]  - m[1]*m[7]*m[14]  - m[5]*m[2]*m[15] + m[5]*m[3]*m[14] + m[13]*m[2]*m[7]  - m[13]*m[3]*m[6];
    inv[6]  = -m[0]*m[6]*m[15]  + m[0]*m[7]*m[14]  + m[4]*m[2]*m[15] - m[4]*m[3]*m[14] - m[12]*m[2]*m[7]  + m[12]*m[3]*m[6];
    inv[10] =  m[0]*m[5]*m[15]  - m[0]*m[7]*m[13]  - m[4]*m[1]*m[15] + m[4]*m[3]*m[13] + m[12]*m[1]*m[7]  - m[12]*m[3]*m[5];
    inv[14] = -m[0]*m[5]*m[14]  + m[0]*m[6]*m[13]  + m[4]*m[1]*m[14] - m[4]*m[2]*m[13] - m[12]*m[1]*m[6]  + m[12]*m[2]*m[5];
    inv[3]  = -m[1]*m[6]*m[11]  + m[1]*m[7]*m[10]  + m[5]*m[2]*m[11] - m[5]*m[3]*m[10] - m[9]*m[2]*m[7]   + m[9]*m[3]*m[6];
    inv[7]  =  m[0]*m[6]*m[11]  - m[0]*m[7]*m[10]  - m[4]*m[2]*m[11] + m[4]*m[3]*m[10] + m[8]*m[2]*m[7]   - m[8]*m[3]*m[6];
    inv[11] = -m[0]*m[5]*m[11]  + m[0]*m[7]*m[9]   + m[4]*m[1]*m[11] - m[4]*m[3]*m[9]  - m[8]*m[1]*m[7]   + m[8]*m[3]*m[5];
    inv[15] =  m[0]*m[5]*m[10]  - m[0]*m[6]*m[9]   - m[4]*m[1]*m[10] + m[4]*m[2]*m[9]  + m[8]*m[1]*m[6]   - m[8]*m[2]*m[5];
    float det = m[0]*inv[0] + m[1]*inv[4] + m[2]*inv[8] + m[3]*inv[12];
    if (std::fabs(det) < 1e-8f) return MatIdentity();
    det = 1.0f / det;
    for (float& v : inv) v *= det;
    return inv;
}

bool ProjectPoint(const std::array<float, 16>& vp, float x, float y, float z, float& outU, float& outV) {
    float cx = vp[0]*x + vp[4]*y + vp[8]*z  + vp[12];
    float cy = vp[1]*x + vp[5]*y + vp[9]*z  + vp[13];
    float cw = vp[3]*x + vp[7]*y + vp[11]*z + vp[15];
    if (cw <= 1e-4f) return false;
    outU = (cx / cw) * 0.5f + 0.5f;
    outV = 0.5f - (cy / cw) * 0.5f;
    return true;
}

std::wstring HrHex(HRESULT hr) {
    wchar_t buf[32]{};
    swprintf_s(buf, L"0x%08X", static_cast<unsigned int>(hr));
    return buf;
}

std::wstring Utf8ToWide(const char* s, size_t len) {
    if (!s || len == 0) return L"";
    int needed = MultiByteToWideChar(CP_UTF8, 0, s, static_cast<int>(len), nullptr, 0);
    if (needed <= 0) return L"";
    std::wstring out(needed, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s, static_cast<int>(len), out.data(), needed);
    return out;
}

std::wstring Utf8ToWide(const std::string& s) {
    return Utf8ToWide(s.c_str(), s.size());
}

std::string WideToUtf8(const std::wstring& w) {
    if (w.empty()) return "";
    int needed = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (needed <= 0) return "";
    std::string out(needed, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), out.data(), needed, nullptr, nullptr);
    return out;
}

bool LoadEmbeddedResource(int resId, const void*& outPtr, DWORD& outSize) {
    if (resId <= 0) return false;
    HMODULE mod = GetModuleHandleW(nullptr);
    HRSRC hRes = FindResourceW(mod, MAKEINTRESOURCEW(resId), RT_RCDATA);
    if (!hRes) return false;
    DWORD sz = SizeofResource(mod, hRes);
    HGLOBAL hMem = LoadResource(mod, hRes);
    if (!hMem || sz == 0) return false;
    const void* ptr = LockResource(hMem);
    if (!ptr) return false;
    outPtr = ptr;
    outSize = sz;
    return true;
}

bool LoadShaderCsoOrHlsl(bool forceRecompileFromSource,
                         int csoResId,
                         const std::wstring& hlslDiskPath,
                         int hlslFallbackResId,
                         int commonFallbackResId,
                         const char* debugName,
                         const char* entry,
                         const char* target,
                         ShaderBytes& outBytes) {
    outBytes = {};
    if (!forceRecompileFromSource && csoResId > 0) {
        const void* csoPtr = nullptr;
        DWORD csoSize = 0;
        if (LoadEmbeddedResource(csoResId, csoPtr, csoSize) && csoPtr && csoSize > 0) {
            outBytes.ptr = csoPtr;
            outBytes.size = static_cast<size_t>(csoSize);
            return true;
        }
    }

    UINT compileFlags = D3DCOMPILE_ENABLE_STRICTNESS | D3DCOMPILE_OPTIMIZATION_LEVEL1;
    ComPtr<ID3DBlob> errBlob;
    HRESULT hr = E_FAIL;

    if (!hlslDiskPath.empty() && GetFileAttributesW(hlslDiskPath.c_str()) != INVALID_FILE_ATTRIBUTES) {
        hr = D3DCompileFromFile(hlslDiskPath.c_str(), nullptr, D3D_COMPILE_STANDARD_FILE_INCLUDE,
                                entry, target, compileFlags, 0, &outBytes.ownedBlob, &errBlob);
    } else if (hlslFallbackResId > 0) {
        const void* srcPtr = nullptr;
        DWORD srcSize = 0;
        if (LoadEmbeddedResource(hlslFallbackResId, srcPtr, srcSize)) {
            EmbeddedCommonInclude inc(commonFallbackResId);
            hr = D3DCompile(srcPtr, srcSize, debugName, nullptr, &inc,
                            entry, target, compileFlags, 0, &outBytes.ownedBlob, &errBlob);
        }
    }

    if (FAILED(hr) || !outBytes.ownedBlob) {
        std::wstring err = errBlob
            ? Utf8ToWide(static_cast<const char*>(errBlob->GetBufferPointer()), errBlob->GetBufferSize())
            : L"<no compiler message>";
        Logger::Info(L"ERROR: Shader compile failed (" + hlslDiskPath + L" :: " +
                     Utf8ToWide(entry, std::strlen(entry)) + L", " + HrHex(hr) + L"): " + err);
        return false;
    }

    outBytes.ptr = outBytes.ownedBlob->GetBufferPointer();
    outBytes.size = outBytes.ownedBlob->GetBufferSize();
    return true;
}

bool CreateVSFromCsoOrHlsl(ID3D11Device* dev,
                           bool forceRecompileFromSource,
                           int csoResId,
                           const std::wstring& hlslDiskPath,
                           int hlslFallbackResId,
                           int commonFallbackResId,
                           const char* debugName,
                           const char* entry,
                           ComPtr<ID3D11VertexShader>& outVs,
                           ShaderBytes* outBytes) {
    ShaderBytes bytes;
    if (!LoadShaderCsoOrHlsl(forceRecompileFromSource, csoResId, hlslDiskPath, hlslFallbackResId,
                             commonFallbackResId, debugName, entry, "vs_5_0", bytes)) {
        return false;
    }
    if (FAILED(dev->CreateVertexShader(bytes.ptr, bytes.size, nullptr, &outVs))) return false;
    if (outBytes) *outBytes = std::move(bytes);
    return true;
}

bool CreatePSFromCsoOrHlsl(ID3D11Device* dev,
                           bool forceRecompileFromSource,
                           int csoResId,
                           const std::wstring& hlslDiskPath,
                           int hlslFallbackResId,
                           int commonFallbackResId,
                           const char* debugName,
                           const char* entry,
                           ComPtr<ID3D11PixelShader>& outPs) {
    ShaderBytes bytes;
    if (!LoadShaderCsoOrHlsl(forceRecompileFromSource, csoResId, hlslDiskPath, hlslFallbackResId,
                             commonFallbackResId, debugName, entry, "ps_5_0", bytes)) {
        return false;
    }
    return SUCCEEDED(dev->CreatePixelShader(bytes.ptr, bytes.size, nullptr, &outPs));
}

bool LoadImageRgba8FromResourceOrFile(const std::wstring& diskPath, int resId,
                                      uint32_t& outW, uint32_t& outH, std::vector<uint8_t>& outRgba) {
    HRESULT coHr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    bool didInit = SUCCEEDED(coHr);
    bool ok = false;
    {
        ComPtr<IWICImagingFactory> factory;
        if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory)))) {
            ComPtr<IWICBitmapDecoder> decoder;
            if (!diskPath.empty() && GetFileAttributesW(diskPath.c_str()) != INVALID_FILE_ATTRIBUTES) {
                if (SUCCEEDED(factory->CreateDecoderFromFilename(
                        diskPath.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnLoad, &decoder))) {
                    ok = DecodeWicDecoderToRgba8(factory.Get(), decoder.Get(), outW, outH, outRgba);
                }
            }
            if (!ok && resId > 0) {
                const void* ptr = nullptr;
                DWORD sz = 0;
                if (LoadEmbeddedResource(resId, ptr, sz)) {
                    ComPtr<IWICStream> stream;
                    if (SUCCEEDED(factory->CreateStream(&stream)) &&
                        SUCCEEDED(stream->InitializeFromMemory(
                            reinterpret_cast<WICInProcPointer>(const_cast<void*>(ptr)), sz)) &&
                        SUCCEEDED(factory->CreateDecoderFromStream(
                            stream.Get(), nullptr, WICDecodeMetadataCacheOnLoad, &decoder))) {
                        ok = DecodeWicDecoderToRgba8(factory.Get(), decoder.Get(), outW, outH, outRgba);
                    }
                }
            }
        }
    }
    if (didInit) CoUninitialize();
    return ok;
}

bool CreateMipmappedTextureRGBA8(ID3D11Device* dev, ID3D11DeviceContext* ctx,
                                 uint32_t w, uint32_t h, const uint8_t* rgba,
                                 ComPtr<ID3D11Texture2D>& outTex,
                                 ComPtr<ID3D11ShaderResourceView>& outSrv) {
    D3D11_TEXTURE2D_DESC td{};
    td.Width = w;
    td.Height = h;
    td.MipLevels = 0;
    td.ArraySize = 1;
    td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
    td.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;
    if (FAILED(dev->CreateTexture2D(&td, nullptr, &outTex))) return false;

    ctx->UpdateSubresource(outTex.Get(), 0, nullptr, rgba, w * 4, 0);

    D3D11_SHADER_RESOURCE_VIEW_DESC sd{};
    sd.Format = td.Format;
    sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    sd.Texture2D.MipLevels = static_cast<UINT>(-1);
    sd.Texture2D.MostDetailedMip = 0;
    if (FAILED(dev->CreateShaderResourceView(outTex.Get(), &sd, &outSrv))) return false;

    ctx->GenerateMips(outSrv.Get());
    return true;
}

bool SaveRgba8ToPngWIC(const std::wstring& path, uint32_t width, uint32_t height,
                       const uint8_t* data, uint32_t rowPitch, bool isBgra) {
    HRESULT coHr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    bool didInit = SUCCEEDED(coHr);
    bool ok = false;
    {
        ComPtr<IWICImagingFactory> factory;
        HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory));
        ComPtr<IWICStream> stream;
        if (SUCCEEDED(hr)) hr = factory->CreateStream(&stream);
        if (SUCCEEDED(hr)) hr = stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE);
        ComPtr<IWICBitmapEncoder> encoder;
        if (SUCCEEDED(hr)) hr = factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder);
        if (SUCCEEDED(hr)) hr = encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache);
        ComPtr<IWICBitmapFrameEncode> frame;
        if (SUCCEEDED(hr)) hr = encoder->CreateNewFrame(&frame, nullptr);
        if (SUCCEEDED(hr)) hr = frame->Initialize(nullptr);
        if (SUCCEEDED(hr)) hr = frame->SetSize(width, height);
        WICPixelFormatGUID fmt = GUID_WICPixelFormat32bppBGRA;
        if (SUCCEEDED(hr)) hr = frame->SetPixelFormat(&fmt);
        if (SUCCEEDED(hr)) {
            std::vector<uint8_t> buf(static_cast<size_t>(width) * height * 4);
            const bool wantBgra = IsEqualGUID(fmt, GUID_WICPixelFormat32bppBGRA);
            const bool swapRB = (wantBgra != isBgra);
            for (uint32_t y = 0; y < height; ++y) {
                const uint8_t* src = data + static_cast<size_t>(y) * rowPitch;
                uint8_t* dst = buf.data() + static_cast<size_t>(y) * width * 4;
                for (uint32_t x = 0; x < width; ++x) {
                    dst[x * 4 + 0] = swapRB ? src[x * 4 + 2] : src[x * 4 + 0];
                    dst[x * 4 + 1] = src[x * 4 + 1];
                    dst[x * 4 + 2] = swapRB ? src[x * 4 + 0] : src[x * 4 + 2];
                    dst[x * 4 + 3] = 255;
                }
            }
            hr = frame->WritePixels(height, width * 4, static_cast<UINT>(buf.size()), buf.data());
        }
        if (SUCCEEDED(hr)) hr = frame->Commit();
        if (SUCCEEDED(hr)) hr = encoder->Commit();
        ok = SUCCEEDED(hr);
    }
    if (didInit) CoUninitialize();
    return ok;
}

bool CreateHdrTarget(ID3D11Device* dev, uint32_t w, uint32_t h,
                     ComPtr<ID3D11Texture2D>& outTex,
                     ComPtr<ID3D11RenderTargetView>& outRtv,
                     ComPtr<ID3D11ShaderResourceView>& outSrv,
                     DXGI_FORMAT fmt) {
    D3D11_TEXTURE2D_DESC td{};
    td.Width = std::max<uint32_t>(1, w);
    td.Height = std::max<uint32_t>(1, h);
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = fmt;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    if (FAILED(dev->CreateTexture2D(&td, nullptr, &outTex))) return false;
    if (FAILED(dev->CreateRenderTargetView(outTex.Get(), nullptr, &outRtv))) return false;
    if (FAILED(dev->CreateShaderResourceView(outTex.Get(), nullptr, &outSrv))) return false;
    return true;
}

bool CreateDepthTarget(ID3D11Device* dev, uint32_t w, uint32_t h,
                       ComPtr<ID3D11Texture2D>& outTex,
                       ComPtr<ID3D11DepthStencilView>& outDsv,
                       ComPtr<ID3D11ShaderResourceView>& outSrv) {
    D3D11_TEXTURE2D_DESC dtd{};
    dtd.Width = std::max<uint32_t>(1, w);
    dtd.Height = std::max<uint32_t>(1, h);
    dtd.MipLevels = 1;
    dtd.ArraySize = 1;
    dtd.Format = DXGI_FORMAT_R32_TYPELESS;
    dtd.SampleDesc.Count = 1;
    dtd.Usage = D3D11_USAGE_DEFAULT;
    dtd.BindFlags = D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE;
    if (FAILED(dev->CreateTexture2D(&dtd, nullptr, &outTex))) return false;

    D3D11_DEPTH_STENCIL_VIEW_DESC dsvd{};
    dsvd.Format = DXGI_FORMAT_D32_FLOAT;
    dsvd.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
    if (FAILED(dev->CreateDepthStencilView(outTex.Get(), &dsvd, &outDsv))) return false;

    D3D11_SHADER_RESOURCE_VIEW_DESC srvd{};
    srvd.Format = DXGI_FORMAT_R32_FLOAT;
    srvd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    srvd.Texture2D.MipLevels = 1;
    if (FAILED(dev->CreateShaderResourceView(outTex.Get(), &srvd, &outSrv))) return false;
    return true;
}

} // namespace suite
