// Capture a single HWND rather than cropping any overlapping windows from the
// monitor. This worker owns the entire free-threaded capture session.
#include "win_shot.h"
#include "../shot.h"
#include <roapi.h>
#include <d3d11.h>
#include <windows.graphics.capture.h>
#include <windows.graphics.directx.direct3d11.interop.h>

typedef __x_ABI_CWindows_CGraphics_CCapture_CIDirect3D11CaptureFramePoolStatics2 PoolFactory;
typedef __x_ABI_CWindows_CGraphics_CCapture_CIDirect3D11CaptureFramePool FramePool;
typedef __x_ABI_CWindows_CGraphics_CCapture_CIDirect3D11CaptureFrame CaptureFrame;
typedef __x_ABI_CWindows_CGraphics_CCapture_CIGraphicsCaptureItem CaptureItem;
typedef __x_ABI_CWindows_CGraphics_CCapture_CIGraphicsCaptureSession CaptureSession;
typedef __x_ABI_CWindows_CGraphics_CCapture_CIGraphicsCaptureSession2 CaptureCursor;
typedef __x_ABI_CWindows_CGraphics_CDirectX_CDirect3D11_CIDirect3DDevice GraphicsDevice;
typedef __x_ABI_CWindows_CGraphics_CDirectX_CDirect3D11_CIDirect3DSurface GraphicsSurface;
typedef __x_ABI_CWindows_CGraphics_CSizeInt32 FrameSize;
typedef __x_ABI_CWindows_CFoundation_CIClosable Closable;

// The SDK declares the two interop interfaces using C++ inheritance. In C the
// first three slots are IUnknown, followed by CreateForWindow / GetInterface.
typedef struct ItemInterop ItemInterop;
typedef struct SurfaceAccess SurfaceAccess;
struct ItemInterop {
    const struct {
        IUnknownVtbl base;
        HRESULT (STDMETHODCALLTYPE *CreateForWindow)(ItemInterop *, HWND, REFIID, void **);
    } *lpVtbl;
};
struct SurfaceAccess {
    const struct {
        IUnknownVtbl base;
        HRESULT (STDMETHODCALLTYPE *GetInterface)(SurfaceAccess *, REFIID, void **);
    } *lpVtbl;
};

static const GUID item_interop={0x3628e81b,0x3cac,0x4c60,{0xb7,0xf4,0x23,0xce,0x0e,0x0c,0x33,0x56}};
static const GUID item_iid={0x79c3f95b,0x31f7,0x4ec2,{0xa4,0x64,0x63,0x2e,0xf5,0xd3,0x07,0x60}};
static const GUID pool_iid={0x589b103f,0x6bbc,0x5df5,{0xa9,0x91,0x02,0xe2,0x8b,0x3b,0x66,0xd5}};
static const GUID device_iid={0xa37624ab,0x8d5f,0x4650,{0x9d,0x3e,0x9e,0xae,0x3d,0x9b,0xc6,0x70}};
static const GUID cursor_iid={0x2c39ae40,0x7d2e,0x5044,{0x80,0x4e,0x8b,0x67,0x99,0xd4,0xcf,0x9e}};
static const GUID access_iid={0xa9b3d012,0x3df2,0x4ee3,{0xb8,0xd1,0x86,0x95,0xf4,0x57,0xd3,0xc1}};
static const GUID close_iid={0x30d5a829,0x7fa4,0x4026,{0x83,0xbb,0xd7,0x5b,0xae,0x4e,0xa9,0x9e}};

static HRESULT factory(const wchar_t *name, const GUID *iid, void **out) {
    HSTRING str=NULL;
    HRESULT hr=WindowsCreateString(name,(UINT32)wcslen(name),&str);
    if (SUCCEEDED(hr)) {
        hr=RoGetActivationFactory(str,iid,out);
        WindowsDeleteString(str);
    }
    return hr;
}
static void drop(void *object) {
    if (object) IUnknown_Release((IUnknown *)object);
}
static void close_capture(void *object) {
    Closable *closable=NULL;
    if (object && SUCCEEDED(IUnknown_QueryInterface((IUnknown *)object,&close_iid,(void **)&closable))) {
        closable->lpVtbl->Close(closable);
        drop(closable);
    }
    drop(object);
}

static uint8_t *copy_frame(ID3D11Device *device, ID3D11DeviceContext *ctx, CaptureFrame *frame, FrameSize size) {
    FrameSize content={0};
    GraphicsSurface *surface=NULL;
    SurfaceAccess *access=NULL;
    ID3D11Texture2D *texture=NULL,*readback=NULL;
    D3D11_TEXTURE2D_DESC desc={0};
    D3D11_MAPPED_SUBRESOURCE map={0};
    uint8_t *pixels=NULL;
    if (FAILED(frame->lpVtbl->get_ContentSize(frame,&content)) ||
        size.Width!=content.Width || size.Height!=content.Height ||
        FAILED(frame->lpVtbl->get_Surface(frame,&surface)) ||
        FAILED(surface->lpVtbl->QueryInterface(surface,&access_iid,(void **)&access)) ||
        FAILED(access->lpVtbl->GetInterface(access,&IID_ID3D11Texture2D,(void **)&texture))) goto done;
    ID3D11Texture2D_GetDesc(texture,&desc);
    if (desc.Width!=(UINT)size.Width || desc.Height!=(UINT)size.Height ||
        desc.Format!=DXGI_FORMAT_B8G8R8A8_UNORM) goto done;
    desc.Usage=D3D11_USAGE_STAGING;
    desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    desc.BindFlags=0;
    desc.MiscFlags=0;
    if (FAILED(ID3D11Device_CreateTexture2D(device,&desc,NULL,&readback))) goto done;
    ID3D11DeviceContext_CopyResource(ctx,(ID3D11Resource *)readback,(ID3D11Resource *)texture);
    if (FAILED(ID3D11DeviceContext_Map(ctx,(ID3D11Resource *)readback,0,D3D11_MAP_READ,0,&map))) goto done;
    size_t stride=desc.Width*4;
    pixels=malloc(stride*desc.Height);
    if (pixels) for (unsigned y=0;y<desc.Height;++y) {
        uint8_t *row=pixels+y*stride;
        memcpy(row,(uint8_t *)map.pData+y*(size_t)map.RowPitch,stride);
        for (size_t x=0;x<stride;x+=4) {
            unsigned a=row[x+3];
            if (a && a<255) for (int k=0;k<3;++k)
                row[x+k]=(uint8_t)fminf(255,(row[x+k]*255+a/2)/a);
        }
    }
    ID3D11DeviceContext_Unmap(ctx,(ID3D11Resource *)readback,0);
done:
    drop(readback); drop(texture); drop(access); drop(surface);
    return pixels;
}

uint8_t *win_shot_window(HWND target, DWORD pid, int *w, int *h) {
    DWORD current=0;
    if (!pid || !IsWindowVisible(target) || IsIconic(target) ||
        !GetWindowThreadProcessId(target,&current) || current!=pid) return NULL;
    DWORD affinity=0;
    if (GetWindowDisplayAffinity(target,&affinity) && affinity!=WDA_NONE) return NULL;
    if (FAILED(RoInitialize(RO_INIT_MULTITHREADED))) return NULL;
    uint8_t *pixels=NULL;
    ItemInterop *interop=NULL;
    PoolFactory *creator=NULL;
    FramePool *pool=NULL;
    CaptureItem *item=NULL;
    CaptureSession *session=NULL;
    CaptureCursor *cursor=NULL;
    CaptureFrame *frame=NULL;
    ID3D11Device *device=NULL;
    ID3D11DeviceContext *ctx=NULL;
    IDXGIDevice *dxgi=NULL;
    IInspectable *inspectable=NULL;
    GraphicsDevice *graphics=NULL;
    FrameSize size={0};
    if (FAILED(factory(L"Windows.Graphics.Capture.GraphicsCaptureItem",&item_interop,(void **)&interop)) ||
        FAILED(interop->lpVtbl->CreateForWindow(interop,target,&item_iid,(void **)&item)) ||
        FAILED(item->lpVtbl->get_Size(item,&size)) || !shot_valid(size.Width,size.Height) ||
        FAILED(factory(L"Windows.Graphics.Capture.Direct3D11CaptureFramePool",&pool_iid,(void **)&creator)) ||
        FAILED(D3D11CreateDevice(NULL,D3D_DRIVER_TYPE_HARDWARE,NULL,D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                                 NULL,0,D3D11_SDK_VERSION,&device,NULL,&ctx)) ||
        FAILED(ID3D11Device_QueryInterface(device,&IID_IDXGIDevice,(void **)&dxgi)) ||
        FAILED(CreateDirect3D11DeviceFromDXGIDevice(dxgi,&inspectable)) ||
        FAILED(inspectable->lpVtbl->QueryInterface(inspectable,&device_iid,(void **)&graphics)) ||
        FAILED(creator->lpVtbl->CreateFreeThreaded(creator,graphics,
            (enum __x_ABI_CWindows_CGraphics_CDirectX_CDirectXPixelFormat)DXGI_FORMAT_B8G8R8A8_UNORM,1,size,&pool)) ||
        FAILED(pool->lpVtbl->CreateCaptureSession(pool,item,&session))) goto done;
    if (SUCCEEDED(session->lpVtbl->QueryInterface(session,&cursor_iid,(void **)&cursor)))
        cursor->lpVtbl->put_IsCursorCaptureEnabled(cursor,0);
    if (FAILED(session->lpVtbl->StartCapture(session))) goto done;
    ULONGLONG deadline=GetTickCount64()+1400;
    do {
        if (FAILED(pool->lpVtbl->TryGetNextFrame(pool,&frame))) break;
        if (frame) {
            pixels=copy_frame(device,ctx,frame,size);
            *w=size.Width; *h=size.Height;
            break;
        }
        Sleep(8);
    } while (GetTickCount64()<deadline && IsWindow(target));
done:
    close_capture(frame); drop(cursor); close_capture(session); close_capture(pool);
    drop(graphics); drop(inspectable); drop(dxgi); drop(ctx); drop(device);
    drop(creator); drop(item); drop(interop);
    RoUninitialize();
    return pixels;
}
