#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <d3d11.h>
#include <dxgi.h>
#include <d3dcompiler.h>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

// Deterministic Direct3D 11 Offscreen 2560x1440 Compute/Shader Benchmark + Golden Math Checksum
static const char* kHlslCode = R"(
cbuffer Params : register(b0) {
    uint  g_iters;
    uint  g_frameSeed;
    float g_scale;
    float g_pad;
};

RWStructuredBuffer<float4> g_out : register(u0);

[numthreads(16, 16, 1)]
void CSMain(uint3 dtid : SV_DispatchThreadID) {
    float x = (float(dtid.x) * 0.000390625f + 0.12345f) * g_scale;
    float y = (float(dtid.y) * 0.000694444f + 0.54321f) * g_scale;
    float z = x * 0.7f - y * 0.3f + float(g_frameSeed & 7u) * 0.001f;
    float w = x * 0.3f + y * 0.9f;

    [loop]
    for (uint i = 0; i < g_iters; ++i) {
        float sx = sin(x * 1.73205f + z);
        float cy = cos(y * 1.41421f - w);
        float nx = mad(x, 0.8660254f, -y * 0.5f) + sx * 0.05f;
        float ny = mad(x, 0.5f, y * 0.8660254f) + cy * 0.05f;
        z = mad(nx, ny, z * 0.98f) + rsqrt(abs(w) + 1.25f) * 0.02f;
        w = mad(nx - ny, 0.75f, w * 0.97f) + sqrt(abs(z) + 0.75f) * 0.02f;
        x = clamp(nx, -4.0f, 4.0f);
        y = clamp(ny, -4.0f, 4.0f);
    }

    uint idx = dtid.y * 2560u + dtid.x;
    g_out[idx] = float4(x, y, z, w);
}
)";

struct CbParams {
    unsigned int iters;
    unsigned int frameSeed;
    float        scale;
    float        pad;
};

static void CpuReferencePixel(unsigned int px, unsigned int py, unsigned int iters, unsigned int seed, float scale, float out[4]) {
    float x = (float(px) * 0.000390625f + 0.12345f) * scale;
    float y = (float(py) * 0.000694444f + 0.54321f) * scale;
    float z = x * 0.7f - y * 0.3f + float(seed & 7u) * 0.001f;
    float w = x * 0.3f + y * 0.9f;
    for (unsigned int i = 0; i < iters; ++i) {
        float sx = std::sin(x * 1.73205f + z);
        float cy = std::cos(y * 1.41421f - w);
        float nx = x * 0.8660254f - y * 0.5f + sx * 0.05f;
        float ny = x * 0.5f + y * 0.8660254f + cy * 0.05f;
        z = (nx * ny + z * 0.98f) + (1.0f / std::sqrt(std::fabs(w) + 1.25f)) * 0.02f;
        w = ((nx - ny) * 0.75f + w * 0.97f) + std::sqrt(std::fabs(z) + 0.75f) * 0.02f;
        if (nx < -4.0f) nx = -4.0f; else if (nx > 4.0f) nx = 4.0f;
        if (ny < -4.0f) ny = -4.0f; else if (ny > 4.0f) ny = 4.0f;
        x = nx;
        y = ny;
    }
    out[0] = x; out[1] = y; out[2] = z; out[3] = w;
}

int main(int argc, char** argv) {
    unsigned int iters    = (argc > 1) ? static_cast<unsigned int>( std::atoi(argv[1]) ) : 96u;
    double       duration = (argc > 2) ? std::atof(argv[2]) : 5.0;
    int          sleepUs  = (argc > 3) ? std::atoi(argv[3]) : 0; // Pacing for realistic game boost regime

    IDXGIFactory1* pFactory = nullptr;
    if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&pFactory)))) {
        std::fprintf(stderr, "ERR_DXGI_FACTORY\n");
        return 2;
    }

    IDXGIAdapter1* pNvidia = nullptr;
    for (UINT i = 0; ; ++i) {
        IDXGIAdapter1* pAdp = nullptr;
        if (pFactory->EnumAdapters1(i, &pAdp) == DXGI_ERROR_NOT_FOUND) break;
        DXGI_ADAPTER_DESC1 desc = {};
        pAdp->GetDesc1(&desc);
        if (desc.VendorId == 0x10DE) { // Explicitly select NVIDIA RTX 3060
            pNvidia = pAdp;
            break;
        }
        pAdp->Release();
    }
    pFactory->Release();
    if (!pNvidia) {
        std::fprintf(stderr, "ERR_NO_NVIDIA_ADAPTER\n");
        return 3;
    }

    ID3D11Device*        pDev = nullptr;
    ID3D11DeviceContext* pCtx = nullptr;
    D3D_FEATURE_LEVEL    fl   = D3D_FEATURE_LEVEL_11_0;
    HRESULT hr = D3D11CreateDevice(pNvidia, D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0,
                                   &fl, 1, D3D11_SDK_VERSION, &pDev, nullptr, &pCtx);
    pNvidia->Release();
    if (FAILED(hr)) {
        std::fprintf(stderr, "ERR_D3D11_DEVICE 0x%08lX\n", static_cast<unsigned long>(hr));
        return 4;
    }

    ID3DBlob* pCsBlob = nullptr;
    ID3DBlob* pErrBlob = nullptr;
    hr = D3DCompile(kHlslCode, std::strlen(kHlslCode), "bench.hlsl", nullptr, nullptr,
                    "CSMain", "cs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &pCsBlob, &pErrBlob);
    if (FAILED(hr)) {
        if (pErrBlob) std::fprintf(stderr, "HLSL_ERR: %s\n", static_cast<const char*>(pErrBlob->GetBufferPointer()));
        return 5;
    }

    ID3D11ComputeShader* pCs = nullptr;
    pDev->CreateComputeShader(pCsBlob->GetBufferPointer(), pCsBlob->GetBufferSize(), nullptr, &pCs);
    pCsBlob->Release();

    constexpr UINT kWidth = 2560, kHeight = 1440, kTotalElems = kWidth * kHeight;
    D3D11_BUFFER_DESC bd = {};
    bd.ByteWidth           = kTotalElems * 16;
    bd.Usage               = D3D11_USAGE_DEFAULT;
    bd.BindFlags           = D3D11_BIND_UNORDERED_ACCESS;
    bd.MiscFlags           = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
    bd.StructureByteStride = 16;
    ID3D11Buffer* pUavBuf = nullptr;
    pDev->CreateBuffer(&bd, nullptr, &pUavBuf);

    D3D11_UNORDERED_ACCESS_VIEW_DESC uavd = {};
    uavd.Format              = DXGI_FORMAT_UNKNOWN;
    uavd.ViewDimension       = D3D11_UAV_DIMENSION_BUFFER;
    uavd.Buffer.FirstElement = 0;
    uavd.Buffer.NumElements  = kTotalElems;
    ID3D11UnorderedAccessView* pUav = nullptr;
    pDev->CreateUnorderedAccessView(pUavBuf, &uavd, &pUav);

    // Small staging buffer to read back 16 sample pixels for math error verification
    D3D11_BUFFER_DESC sbd = {};
    sbd.ByteWidth = 64 * 16;
    sbd.Usage     = D3D11_USAGE_STAGING;
    sbd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ID3D11Buffer* pStage = nullptr;
    pDev->CreateBuffer(&sbd, nullptr, &pStage);

    D3D11_BUFFER_DESC cbd = {};
    cbd.ByteWidth = sizeof(CbParams);
    cbd.Usage     = D3D11_USAGE_DEFAULT;
    cbd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    ID3D11Buffer* pCb = nullptr;
    pDev->CreateBuffer(&cbd, nullptr, &pCb);

    D3D11_QUERY_DESC qd = { D3D11_QUERY_EVENT, 0 };
    ID3D11Query* pQuery = nullptr;
    pDev->CreateQuery(&qd, &pQuery);

    pCtx->CSSetShader(pCs, nullptr, 0);
    pCtx->CSSetUnorderedAccessViews(0, 1, &pUav, nullptr);
    pCtx->CSSetConstantBuffers(0, 1, &pCb);

    LARGE_INTEGER freq, t0, tNow;
    QueryPerformanceFrequency(&freq);

    // 2 Warmup dispatches
    for (unsigned int w = 0; w < 2; ++w) {
        CbParams cp = { iters, w, 1.0f, 0.0f };
        pCtx->UpdateSubresource(pCb, 0, nullptr, &cp, 0, 0);
        pCtx->Dispatch(kWidth / 16, kHeight / 16, 1);
    }
    pCtx->End(pQuery);
    while (pCtx->GetData(pQuery, nullptr, 0, 0) == S_FALSE) {}

    QueryPerformanceCounter(&t0);
    unsigned int frames = 0;
    int mathErrors = 0;
    bool deviceRemoved = false;

    while (true) {
        CbParams cp = { iters, frames, 1.0f, 0.0f };
        pCtx->UpdateSubresource(pCb, 0, nullptr, &cp, 0, 0);
        pCtx->Dispatch(kWidth / 16, kHeight / 16, 1);
        pCtx->End(pQuery);
        while (pCtx->GetData(pQuery, nullptr, 0, 0) == S_FALSE) {
            if (FAILED(pDev->GetDeviceRemovedReason())) {
                deviceRemoved = true;
                break;
            }
        }
        if (deviceRemoved) break;

        // Every 32 frames, verify GPU shader math accuracy against CPU golden reference
        if ((frames & 31u) == 0u) {
            D3D11_BOX box = { 1280 * 16, 0, 0, (1280 + 64) * 16, 1, 1 };
            pCtx->CopySubresourceRegion(pStage, 0, 0, 0, 0, pUavBuf, 0, &box);
            D3D11_MAPPED_SUBRESOURCE ms = {};
            if (SUCCEEDED(pCtx->Map(pStage, 0, D3D11_MAP_READ, 0, &ms))) {
                const float* gpuOut = static_cast<const float*>(ms.pData);
                for (unsigned int k = 0; k < 8; ++k) {
                    float ref[4];
                    CpuReferencePixel(1280 + k, 0, iters, frames, 1.0f, ref);
                    for (int c = 0; c < 4; ++c) {
                        float diff = std::fabs(gpuOut[k * 4 + c] - ref[c]);
                        if (!(diff < 0.02f)) ++mathErrors;
                    }
                }
                pCtx->Unmap(pStage, 0);
            }
            if (mathErrors > 0) break;
        }

        if (sleepUs > 0) {
            LARGE_INTEGER s0, s1;
            QueryPerformanceCounter(&s0);
            double waitSec = sleepUs * 1e-6;
            do { QueryPerformanceCounter(&s1); } while (double(s1.QuadPart - s0.QuadPart) / freq.QuadPart < waitSec);
        }

        ++frames;
        QueryPerformanceCounter(&tNow);
        double elapsed = double(tNow.QuadPart - t0.QuadPart) / double(freq.QuadPart);
        if (elapsed >= duration) {
            double fps = double(frames) / elapsed;
            std::printf("OK frames=%u elapsed=%.4f fps=%.2f errors=%d\n", frames, elapsed, fps, mathErrors);
            break;
        }
    }

    if (deviceRemoved || mathErrors > 0) {
        HRESULT remHr = pDev->GetDeviceRemovedReason();
        std::printf("UNSTABLE deviceRemoved=%d remHr=0x%08lX mathErrors=%d frames=%u\n",
                    deviceRemoved ? 1 : 0, static_cast<unsigned long>(remHr), mathErrors, frames);
    }

    pQuery->Release();
    pCb->Release();
    pStage->Release();
    pUav->Release();
    pUavBuf->Release();
    pCs->Release();
    pCtx->Release();
    pDev->Release();
    return (deviceRemoved || mathErrors > 0) ? 10 : 0;
}
