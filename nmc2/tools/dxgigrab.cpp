/*
 * dxgigrab - 用 DXGI Desktop Duplication 抓一帧，打印指定坐标的像素
 * 极域 V6 的屏幕捕获正是走 Desktop Duplication（DispFilter.dll 里的
 * InitDuplication / CreateDuplicateOutput / AcquireNextFrame）。
 *
 * 用法: dxgigrab.exe <x> <y>       抓指定像素
 *       dxgigrab.exe --scan        遍历所有显卡/输出，看哪一路能拿到桌面
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int try_capture(IDXGIAdapter1 *adapter, IDXGIOutput *output, int px, int py, int verbose)
{
    ID3D11Device *dev = nullptr;
    ID3D11DeviceContext *ctx = nullptr;
    IDXGIOutput1 *output1 = nullptr;
    IDXGIOutputDuplication *dupl = nullptr;
    DXGI_OUTDUPL_FRAME_INFO info;
    IDXGIResource *res = nullptr;
    ID3D11Texture2D *tex = nullptr;
    D3D11_TEXTURE2D_DESC desc, sdesc;
    ID3D11Texture2D *staging = nullptr;
    D3D11_MAPPED_SUBRESOURCE map;
    int rc = -1;

    if (FAILED(D3D11CreateDevice((IDXGIAdapter *)adapter, D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0,
                                 nullptr, 0, D3D11_SDK_VERSION, &dev, nullptr, &ctx))) {
        if (verbose) printf("  device create failed\n");
        goto done;
    }
    if (FAILED(output->QueryInterface(__uuidof(IDXGIOutput1), (void **)&output1))) goto done;
    if (FAILED(output1->DuplicateOutput(dev, &dupl))) {
        if (verbose) printf("  DuplicateOutput failed\n");
        goto done;
    }
    for (int i = 0; i < 20; i++) {
        HRESULT hr = dupl->AcquireNextFrame(300, &info, &res);
        if (hr == DXGI_ERROR_WAIT_TIMEOUT) continue;
        if (FAILED(hr)) { if (verbose) printf("  AcquireNextFrame %08lx\n", hr); goto done; }
        break;
    }
    if (!res) goto done;
    if (FAILED(res->QueryInterface(__uuidof(ID3D11Texture2D), (void **)&tex))) goto done;
    tex->GetDesc(&desc);
    sdesc = desc;
    sdesc.Usage = D3D11_USAGE_STAGING;
    sdesc.BindFlags = 0;
    sdesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    sdesc.MiscFlags = 0;
    if (FAILED(dev->CreateTexture2D(&sdesc, nullptr, &staging))) goto done;
    ctx->CopyResource(staging, tex);
    if (FAILED(ctx->Map(staging, 0, D3D11_MAP_READ, 0, &map))) goto done;
    {
        BYTE *p = (BYTE *)map.pData + (size_t)py * map.RowPitch + (size_t)px * 4;
        printf("desktop %ux%u  pixel(%d,%d) = R%u G%u B%u\n",
               desc.Width, desc.Height, px, py, p[2], p[1], p[0]);
    }
    ctx->Unmap(staging, 0);
    dupl->ReleaseFrame();
    rc = 0;
done:
    if (staging) staging->Release();
    if (tex) tex->Release();
    if (res) res->Release();
    if (dupl) dupl->Release();
    if (output1) output1->Release();
    if (ctx) ctx->Release();
    if (dev) dev->Release();
    return rc;
}

int main(int argc, char **argv)
{
    int px = 100, py = 100, scan = 0;
    IDXGIFactory1 *factory = nullptr;
    IDXGIAdapter1 *adapter = nullptr;
    int found = 0;

    if (argc > 1 && strcmp(argv[1], "--scan") == 0) scan = 1;
    else { if (argc > 1) px = atoi(argv[1]); if (argc > 2) py = atoi(argv[2]); }

    if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), (void **)&factory))) {
        printf("CreateDXGIFactory1 failed\n");
        return 1;
    }
    for (UINT a = 0; ; a++) {
        DXGI_ADAPTER_DESC1 ad;
        if (factory->EnumAdapters1(a, &adapter) == DXGI_ERROR_NOT_FOUND) break;
        adapter->GetDesc1(&ad);
        printf("[adapter %u] %ls\n", a, ad.Description);
        for (UINT o = 0; ; o++) {
            IDXGIOutput *output = nullptr;
            DXGI_OUTPUT_DESC od;
            if (adapter->EnumOutputs(o, &output) == DXGI_ERROR_NOT_FOUND) break;
            output->GetDesc(&od);
            printf("  [output %u] %ls %ldx%ld attached=%d\n", o, od.DeviceName,
                   od.DesktopCoordinates.right - od.DesktopCoordinates.left,
                   od.DesktopCoordinates.bottom - od.DesktopCoordinates.top,
                   od.AttachedToDesktop);
            if (try_capture(adapter, output, px, py, 1) == 0) found++;
            output->Release();
        }
        adapter->Release();
        if (!scan) break;
    }
    factory->Release();
    return found ? 0 : 1;
}
