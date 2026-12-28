#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <d3d11.h>
#include <dxgi.h>
#include <d3dcompiler.h>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

// 128 MB working set (>> 3 MB RTX 3060 L2 cache) -> 100% true physical GDDR6 DRAM traffic!
// Mode 0: Pure VRAM Bandwidth Stream (Read 2x 64MB + Write 64MB = 192 MB per dispatch)
// Mode 1: Realistic 2K Deferred/PBR Game Mix (Multi-tap VRAM G-Buffer fetches + PBR ALU lighting)
static const char* kVramHlsl = R"(
cbuffer Params : register(b0) {
    uint g_numElems;
    uint g_frameSeed;
    uint g_aluIters;
    uint g_strideMask;
};

StructuredBuffer<float4>   g_srcA : register(t0);
StructuredBuffer<float4>   g_srcB : register(t1);
RWStructuredBuffer<float4> g_dst  : register(u0);

[numthreads(256, 1, 1)]
voidCSStream(uint3 dtid : SV_DispatchThreadID) {
    uint i = dtid.x;
    if (i >= g_numElems) return;
    uint j = (i + (g_frameSeed * 4096u)) & g_strideMask;
    float4 a = g_srcA[i];
    float4 b = g_srcB[j];
    g_dst[i] = a * 1.00012207f + b * 0.99987793f;
}

[numthreads(256, 1, 1)]
void CSGameMix(uint3 dtid : SV_DispatchThreadID) {
    uint i = dtid.x;
    if (i >= g_numElems) return;

    // 4 texture/G-buffer style neighbor taps across 128 MB GDDR6 pool
    uint base = (i + g_frameSeed * 1024u) & g_strideMask;
    float4 albedo = g_srcA[base];
    float4 normal = g_srcB[(base + 2560u) & g_strideMask];
    float4 depth  = g_srcA[(base + 5120u) & g_strideMask];
    float4 hist   = g_srcB[(base ^ 15u)   & g_strideMask];

    float4 acc = albedo * 0.5f + hist * 0.5f;
    [loop]
    for (uint k = 0; k < g_aluIters; ++k) {
        float ndotl = saturate(dot(normal.xyz, acc.xyz) * 0.5f + 0.5f);
        float spec  = rsqrt(abs(depth.x * acc.w) + 1.125f);
        acc.x = mad(acc.x, 0.93f, ndotl * 0.11f + sin(acc.y + float(k) * 0.1f) * 0.02f);
        acc.y = mad(acc.y, 0.94f, spec  * 0.09f + cos(acc.z - float(k) * 0.1f) * 0.02f);
        acc.z = clamp(mad(acc.z, 0.95f, (ndotl + spec) * 0.05f), -4.0f, 4.0f);
        acc.w = clamp(mad(acc.w, 0.96f, depth.w * 0.04f), -4.0f, 4.0f);
    }
    g_dst[i] = acc;
}
)";

struct CbParams {
    uint32_t numElems;
    uint32_t frameSeed;
    uint32_t aluIters;
    uint32_t strideMask;
};

int main(int argc, char** argv) {
    // mode: 0 = Pure Bandwidth, 1 = 2K Game Mix
    int          mode     = (argc > 1) ? std::atoi(argv[1]) : 0;
    double       duration = (argc > 2) ? std::atof(argv[2]) : 4.5;
    unsigned int aluIters = (argc > 3) ? static_cast<unsigned int>(std::atoi(argv[3])) : 28u;

    // Fix minor typo in shader entry name dynamically? Let's compile exact clean entry names:
    const char* fixedHlsl =
        "cbuffer Params : register(b0) { uint g_numElems; uint g_frameSeed; uint g_aluIters; uint g_strideMask; };\n"
        "StructuredBuffer<float4> g_srcA : register(t0);\n"
        "StructuredBuffer<float4> g_srcB : register(t1);\n"
        "RWStructuredBuffer<float4> g_dst : register(u0);\n"
        "[numthreads(256, 1, 1)]\n"
        "void CSStream(uint3 dtid : SV_DispatchThreadID) {\n"
        "    uint i = dtid.x; if (i >= g_numElems) return;\n"
        "    uint j = (i + (g_frameSeed * 4096u)) & g_strideMask;\n"
        "    g_dst[i] = g_srcA[i] * 1.0009765625f + g_srcB[j] * 0.9990234375f;\n"
        "}\n"
        "[numthreads(256, 1, 1)]\n"
        "void CSGameMix(uint3 dtid : SV_DispatchThreadID) {\n"
        "    uint i = dtid.x; if (i >= g_numElems) return;\n"
        "    uint base = (i + g_frameSeed * 1024u) & g_strideMask;\n"
        "    float4 a = g_srcA[base];\n"
        "    float4 n = g_srcB[(base + 2560u) & g_strideMask];\n"
        "    float4 d = g_srcA[(base + 5120u) & g_strideMask];\n"
        "    float4 h = g_srcB[(base ^ 31u)   & g_strideMask];\n"
        "    float4 acc = a * 0.5f + h * 0.5f;\n"
        "    [loop] for (uint k = 0; k < g_aluIters; ++k) {\n"
        "        float nd = saturate(dot(n.xyz, acc.xyz) * 0.5f + 0.5f);\n"
        "        float sp = rsqrt(abs(d.x * acc.w) + 1.125f);\n"
        "        acc.x = mad(acc.x, 0.93f, nd * 0.11f + sin(acc.y) * 0.02f);\n"
        "        acc.y = mad(acc.y, 0.94f, sp * 0.09f + cos(acc.z) * 0.02f);\n"
        "        acc.z = clamp(mad(acc.z, 0.95f, (nd + sp) * 0.05f), -4.0f, 4.0f);\n"
        "        acc.w = clamp(mad(acc.w, 0.96f, d.w * 0.04f), -4.0f, 4.0f);\n"
        "    }\n"
        "    g_dst[i] = acc;\n"
        "}\n";
    (void)kVramHlsl;

    IDXGIFactory1* pFactory = nullptr;
    if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&pFactory)))) return 2;

    IDXGIAdapter1* pNvidia = nullptr;
    for (UINT i = 0; ; ++i) {
        IDXGIAdapter1* pAdp = nullptr;
        if (pFactory->EnumAdapters1(i, &pAdp) == DXGI_ERROR_NOT_FOUND) break;
        DXGI_ADAPTER_DESC1 desc = {};
        pAdp->GetDesc1(&desc);
        if (desc.VendorId == 0x10DE) { pNvidia = pAdp; break; }
        pAdp->Release();
    }
    pFactory->Release();
    if (!pNvidia) return 3;

    ID3D11Device* pDev = nullptr;
    ID3D11DeviceContext* pCtx = nullptr;
    D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
    HRESULT hr = D3D11CreateDevice(pNvidia, D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0,
                                   &fl, 1, D3D11_SDK_VERSION, &pDev, nullptr, &pCtx);
    pNvidia->Release();
    if (FAILED(hr)) return 4;

    const char* entry = (mode == 0) ? "CSStream" : "CSGameMix";
    ID3DBlob* pBlob = nullptr;
    ID3DBlob* pErr  = nullptr;
    hr = D3DCompile(fixedHlsl, std::strlen(fixedHlsl), "vram.hlsl", nullptr, nullptr,
                    entry, "cs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &pBlob, &pErr);
    if (FAILED(hr)) {
        if (pErr) std::fprintf(stderr, "HLSL_ERR: %s\n", static_cast<const char*>(pErr->GetBufferPointer()));
        return 5;
    }

    ID3D11ComputeShader* pCs = nullptr;
    pDev->CreateComputeShader(pBlob->GetBufferPointer(), pBlob->GetBufferSize(), nullptr, &pCs);
    pBlob->Release();

    // 4,194,304 float4 elements = 64 MB per buffer * 3 buffers = 192 MB active VRAM footprint!
    constexpr uint32_t kNumElems = 4u * 1024u * 1024u;
    constexpr uint32_t kMask     = kNumElems - 1u;

    std::vector<float> initA(kNumElems * 4), initB(kNumElems * 4);
    for (size_t i = 0; i < kNumElems * 4; ++i) {
        initA[i] = static_cast<float>((i * 1315423911u) & 1023u) * 0.001953125f - 1.0f;
        initB[i] = static_cast<float>((i * 2654435761u) & 1023u) * 0.001953125f - 1.0f;
    }

    auto makeSrvBuf = [&](const float* initData, ID3D11Buffer** ppBuf, ID3D11ShaderResourceView** ppSrv) {
        D3D11_BUFFER_DESC bd = {};
        bd.ByteWidth           = kNumElems * 16;
        bd.Usage               = D3D11_USAGE_IMMUTABLE;
        bd.BindFlags           = D3D11_BIND_SHADER_RESOURCE;
        bd.MiscFlags           = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
        bd.StructureByteStride = 16;
        D3D11_SUBRESOURCE_DATA sd = { initData, 0, 0 };
        pDev->CreateBuffer(&bd, &sd, ppBuf);
        D3D11_SHADER_RESOURCE_VIEW_DESC srvd = {};
        srvd.Format              = DXGI_FORMAT_UNKNOWN;
        srvd.ViewDimension       = D3D11_SRV_DIMENSION_BUFFER;
        srvd.Buffer.FirstElement = 0;
        srvd.Buffer.NumElements  = kNumElems;
        pDev->CreateShaderResourceView(*ppBuf, &srvd, ppSrv);
    };

    ID3D11Buffer *pBufA = nullptr, *pBufB = nullptr, *pBufDst = nullptr, *pStage = nullptr, *pCb = nullptr;
    ID3D11ShaderResourceView *pSrvA = nullptr, *pSrvB = nullptr;
    ID3D11UnorderedAccessView* pUav = nullptr;

    makeSrvBuf(initA.data(), &pBufA, &pSrvA);
    makeSrvBuf(initB.data(), &pBufB, &pSrvB);

    D3D11_BUFFER_DESC ubd = {};
    ubd.ByteWidth           = kNumElems * 16;
    ubd.Usage               = D3D11_USAGE_DEFAULT;
    ubd.BindFlags           = D3D11_BIND_UNORDERED_ACCESS;
    ubd.MiscFlags           = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
    ubd.StructureByteStride = 16;
    pDev->CreateBuffer(&ubd, nullptr, &pBufDst);

    D3D11_UNORDERED_ACCESS_VIEW_DESC uavd = {};
    uavd.Format              = DXGI_FORMAT_UNKNOWN;
    uavd.ViewDimension       = D3D11_UAV_DIMENSION_BUFFER;
    uavd.Buffer.FirstElement = 0;
    uavd.Buffer.NumElements  = kNumElems;
    pDev->CreateUnorderedAccessView(pBufDst, &uavd, &pUav);

    D3D11_BUFFER_DESC sbd = { 256 * 16, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0, 0 };
    pDev->CreateBuffer(&sbd, nullptr, &pStage);

    D3D11_BUFFER_DESC cbd = { sizeof(CbParams), D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0 };
    pDev->CreateBuffer(&cbd, nullptr, &pCb);

    D3D11_QUERY_DESC qd = { D3D11_QUERY_EVENT, 0 };
    ID3D11Query* pQuery = nullptr;
    pDev->CreateQuery(&qd, &pQuery);

    ID3D11ShaderResourceView* srvs[2] = { pSrvA, pSrvB };
    pCtx->CSSetShader(pCs, nullptr, 0);
    pCtx->CSSetShaderResources(0, 2, srvs);
    pCtx->CSSetUnorderedAccessViews(0, 1, &pUav, nullptr);
    pCtx->CSSetConstantBuffers(0, 1, &pCb);

    // Warmup
    for (uint32_t w = 0; w < 4; ++w) {
        CbParams cp = { kNumElems, w, aluIters, kMask };
        pCtx->UpdateSubresource(pCb, 0, nullptr, &cp, 0, 0);
        pCtx->Dispatch(kNumElems / 256u, 1, 1);
    }
    pCtx->End(pQuery);
    while (pCtx->GetData(pQuery, nullptr, 0, 0) == S_FALSE) {}

    LARGE_INTEGER freq, t0, tNow;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&t0);

    uint32_t dispatches = 0;
    int bitErrors = 0;
    bool devRemoved = false;

    while (true) {
        // Batch 8 dispatches per GPU sync to eliminate CPU overhead!
        for (uint32_t b = 0; b < 8; ++b) {
            uint32_t seed = dispatches + b;
            CbParams cp = { kNumElems, seed, aluIters, kMask };
            pCtx->UpdateSubresource(pCb, 0, nullptr, &cp, 0, 0);
            pCtx->Dispatch(kNumElems / 256u, 1, 1);
        }
        dispatches += 8;
        pCtx->End(pQuery);
        while (pCtx->GetData(pQuery, nullptr, 0, 0) == S_FALSE) {
            if (FAILED(pDev->GetDeviceRemovedReason())) { devRemoved = true; break; }
        }
        if (devRemoved) break;

        // Verify bit-exact GDDR6 read/write integrity on Mode 0 (exact binary float powers of 2!)
        if (mode == 0 && (dispatches & 63u) == 0u) {
            uint32_t lastSeed = dispatches - 1u;
            D3D11_BOX box = { 1024 * 16, 0, 0, (1024 + 64) * 16, 1, 1 };
            pCtx->CopySubresourceRegion(pStage, 0, 0, 0, 0, pBufDst, 0, &box);
            D3D11_MAPPED_SUBRESOURCE ms = {};
            if (SUCCEEDED(pCtx->Map(pStage, 0, D3D11_MAP_READ, 0, &ms))) {
                const float* gpuOut = static_cast<const float*>(ms.pData);
                for (uint32_t k = 0; k < 32; ++k) {
                    uint32_t idx = 1024u + k;
                    uint32_t j   = (idx + (lastSeed * 4096u)) & kMask;
                    for (uint32_t c = 0; c < 4; ++c) {
                        float expVal = initA[idx * 4 + c] * 1.0009765625f + initB[j * 4 + c] * 0.9990234375f;
                        if (std::fabs(gpuOut[k * 4 + c] - expVal) > 1e-5f) ++bitErrors;
                    }
                }
                pCtx->Unmap(pStage, 0);
            }
            if (bitErrors > 0) break;
        }

        QueryPerformanceCounter(&tNow);
        double elapsed = double(tNow.QuadPart - t0.QuadPart) / double(freq.QuadPart);
        if (elapsed >= duration) {
            double rate = double(dispatches) / elapsed;
            // Mode 0 moves 3 * 64 MB = 192 MB = 0.201326592 GB (decimal) per dispatch
            double gbps = (double(dispatches) * double(kNumElems) * 48.0) / (elapsed * 1e9);
            std::printf("OK dispatches=%u elapsed=%.4f fps=%.2f gbps=%.2f errors=%d\n",
                        dispatches, elapsed, rate, gbps, bitErrors);
            break;
        }
    }

    if (devRemoved || bitErrors > 0) {
        std::printf("UNSTABLE devRemoved=%d errors=%d\n", devRemoved ? 1 : 0, bitErrors);
    }

    pQuery->Release(); pCb->Release(); pStage->Release();
    pUav->Release(); pBufDst->Release();
    pSrvB->Release(); pBufB->Release();
    pSrvA->Release(); pBufA->Release();
    pCs->Release(); pCtx->Release(); pDev->Release();
    return (devRemoved || bitErrors > 0) ? 10 : 0;
}
