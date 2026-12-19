// Exercises the DirectDraw 2 / Direct3D 2 calls a DX5 game makes, against our ddraw.dll,
// then saves the primary surface to test_out.bmp so the result can be checked.
#define DIRECTDRAW_VERSION 0x0500
#define DIRECT3D_VERSION 0x0500
#include <windows.h>
#include <ddraw.h>
#include <d3d.h>
#include <stdio.h>
#include <math.h>

#define CHECK(x) do { HRESULT _hr = (x); if (FAILED(_hr)) { printf("FAIL %s -> 0x%08lx (line %d)\n", #x, _hr, __LINE__); return 1; } else printf("ok   %s\n", #x); } while (0)

static LRESULT CALLBACK WndProc(HWND h, UINT m, WPARAM w, LPARAM l) { return DefWindowProcA(h, m, w, l); }

static HRESULT CALLBACK EnumDev(GUID* g, LPSTR desc, LPSTR name, D3DDEVICEDESC* hal, D3DDEVICEDESC* hel, void* ctx) {
    printf("  device: %s / %s  hal.colormodel=%lu\n", desc, name, hal->dcmColorModel);
    if (hal->dcmColorModel) *(GUID*)ctx = *g;
    return D3DENUMRET_OK;
}
static HRESULT CALLBACK EnumTex(LPDDSURFACEDESC d, void* ctx) {
    printf("  texfmt: %lu bpp r=%04lx g=%04lx b=%04lx a=%04lx\n", d->ddpfPixelFormat.dwRGBBitCount, d->ddpfPixelFormat.dwRBitMask,
           d->ddpfPixelFormat.dwGBitMask, d->ddpfPixelFormat.dwBBitMask, d->ddpfPixelFormat.dwRGBAlphaBitMask);
    if (d->ddpfPixelFormat.dwRBitMask == 0xF800 && !*(bool*)ctx) { *(bool*)ctx = true; }
    return D3DENUMRET_OK;
}

static void SaveBMP(const char* path, LPDDSURFACEDESC d) {
    int w = d->dwWidth, h = d->dwHeight;
    FILE* f = fopen(path, "wb");
    BITMAPFILEHEADER fh = {}; BITMAPINFOHEADER ih = {};
    int rowBytes = w * 3, pad = (4 - rowBytes % 4) % 4;
    fh.bfType = 0x4D42; fh.bfOffBits = sizeof fh + sizeof ih; fh.bfSize = fh.bfOffBits + (rowBytes + pad) * h;
    ih.biSize = sizeof ih; ih.biWidth = w; ih.biHeight = h; ih.biPlanes = 1; ih.biBitCount = 24;
    fwrite(&fh, sizeof fh, 1, f); fwrite(&ih, sizeof ih, 1, f);
    for (int y = h - 1; y >= 0; y--) {
        const WORD* row = (const WORD*)((BYTE*)d->lpSurface + y * d->lPitch);
        for (int x = 0; x < w; x++) {
            WORD c = row[x];
            BYTE b = (c & 31) << 3, g = ((c >> 5) & 63) << 2, r = (c >> 11) << 3;
            fputc(b, f); fputc(g, f); fputc(r, f);
        }
        for (int p = 0; p < pad; p++) fputc(0, f);
    }
    fclose(f);
}

int main() {
    WNDCLASSA wc = {}; wc.lpfnWndProc = WndProc; wc.lpszClassName = "R6Test"; wc.hInstance = GetModuleHandleA(nullptr);
    RegisterClassA(&wc);
    HWND hwnd = CreateWindowExA(0, "R6Test", "R6Fix test", WS_POPUP | WS_VISIBLE, 0, 0, 640, 480, 0, 0, wc.hInstance, 0);

    HMODULE dd = LoadLibraryA("ddraw.dll");
    auto create = (HRESULT(WINAPI*)(GUID*, LPDIRECTDRAW*, IUnknown*))GetProcAddress(dd, "DirectDrawCreate");
    LPDIRECTDRAW dd1; LPDIRECTDRAW2 dd2;
    CHECK(create(nullptr, &dd1, nullptr));
    CHECK(dd1->QueryInterface(IID_IDirectDraw2, (void**)&dd2));
    CHECK(dd2->SetCooperativeLevel(hwnd, DDSCL_EXCLUSIVE | DDSCL_FULLSCREEN | DDSCL_ALLOWMODEX));
    CHECK(dd2->SetDisplayMode(640, 480, 16, 0, 0));

    DDSURFACEDESC sd = {}; sd.dwSize = sizeof sd;
    sd.dwFlags = DDSD_CAPS | DDSD_BACKBUFFERCOUNT; sd.dwBackBufferCount = 1;
    sd.ddsCaps.dwCaps = DDSCAPS_PRIMARYSURFACE | DDSCAPS_FLIP | DDSCAPS_COMPLEX | DDSCAPS_3DDEVICE;
    LPDIRECTDRAWSURFACE prim1, back1; LPDIRECTDRAWSURFACE3 prim, back;
    CHECK(dd2->CreateSurface(&sd, &prim1, nullptr));
    CHECK(prim1->QueryInterface(IID_IDirectDrawSurface3, (void**)&prim));
    DDSCAPS bc = { DDSCAPS_BACKBUFFER };
    CHECK(prim1->GetAttachedSurface(&bc, &back1));
    CHECK(back1->QueryInterface(IID_IDirectDrawSurface3, (void**)&back));

    DDSURFACEDESC zd = {}; zd.dwSize = sizeof zd;
    zd.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_ZBUFFERBITDEPTH;
    zd.dwWidth = 640; zd.dwHeight = 480; zd.dwZBufferBitDepth = 16; zd.ddsCaps.dwCaps = DDSCAPS_ZBUFFER | DDSCAPS_VIDEOMEMORY;
    LPDIRECTDRAWSURFACE z;
    CHECK(dd2->CreateSurface(&zd, &z, nullptr));
    CHECK(back1->AddAttachedSurface(z));

    LPDIRECT3D2 d3d;
    CHECK(dd2->QueryInterface(IID_IDirect3D2, (void**)&d3d));
    GUID devGuid = {};
    CHECK(d3d->EnumDevices(EnumDev, &devGuid));
    LPDIRECT3DDEVICE2 dev;
    CHECK(d3d->CreateDevice(devGuid, back1, &dev));
    bool has565 = false;
    CHECK(dev->EnumTextureFormats(EnumTex, &has565));

    LPDIRECT3DVIEWPORT2 vp;
    CHECK(d3d->CreateViewport(&vp, nullptr));
    CHECK(dev->AddViewport(vp));
    D3DVIEWPORT2 v = {}; v.dwSize = sizeof v; v.dwX = 0; v.dwY = 0; v.dwWidth = 640; v.dwHeight = 480;
    v.dvClipX = -1; v.dvClipY = 1; v.dvClipWidth = 2; v.dvClipHeight = 2; v.dvMinZ = 0; v.dvMaxZ = 1;
    CHECK(vp->SetViewport2(&v));
    CHECK(dev->SetCurrentViewport(vp));

    LPDIRECT3DMATERIAL2 mat; D3DMATERIALHANDLE hmat;
    CHECK(d3d->CreateMaterial(&mat, nullptr));
    D3DMATERIAL md = {}; md.dwSize = sizeof md; md.diffuse.r = 0.1f; md.diffuse.g = 0.2f; md.diffuse.b = 0.5f; md.diffuse.a = 1;
    CHECK(mat->SetMaterial(&md));
    CHECK(mat->GetHandle(dev, &hmat));
    CHECK(vp->SetBackground(hmat));

    // 64x64 565 texture: red/white checkerboard with a magenta (colour key) border
    DDSURFACEDESC td = {}; td.dwSize = sizeof td;
    td.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
    td.dwWidth = 64; td.dwHeight = 64; td.ddsCaps.dwCaps = DDSCAPS_TEXTURE | DDSCAPS_SYSTEMMEMORY;
    td.ddpfPixelFormat.dwSize = sizeof(DDPIXELFORMAT); td.ddpfPixelFormat.dwFlags = DDPF_RGB; td.ddpfPixelFormat.dwRGBBitCount = 16;
    td.ddpfPixelFormat.dwRBitMask = 0xF800; td.ddpfPixelFormat.dwGBitMask = 0x07E0; td.ddpfPixelFormat.dwBBitMask = 0x001F;
    LPDIRECTDRAWSURFACE tex;
    CHECK(dd2->CreateSurface(&td, &tex, nullptr));
    DDSURFACEDESC ld = {}; ld.dwSize = sizeof ld;
    CHECK(tex->Lock(nullptr, &ld, DDLOCK_WAIT, nullptr));
    for (int y = 0; y < 64; y++) for (int x = 0; x < 64; x++) {
        WORD c = ((x / 8 + y / 8) & 1) ? 0xFFFF : 0xF800;
        if (x < 4 || y < 4 || x >= 60 || y >= 60) c = 0xF81F;
        ((WORD*)((BYTE*)ld.lpSurface + y * ld.lPitch))[x] = c;
    }
    CHECK(tex->Unlock(nullptr));
    DDCOLORKEY ck = { 0xF81F, 0xF81F };
    CHECK(tex->SetColorKey(DDCKEY_SRCBLT, &ck));
    LPDIRECT3DTEXTURE2 t2; D3DTEXTUREHANDLE htex;
    CHECK(tex->QueryInterface(IID_IDirect3DTexture2, (void**)&t2));
    CHECK(t2->GetHandle(dev, &htex));

    // ---- frame
    CHECK(vp->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER));
    CHECK(dev->BeginScene());
    // textured, colour-keyed TL quad (fan)
    D3DTLVERTEX q[4];
    float qx[4] = { 40, 280, 280, 40 }, qy[4] = { 40, 40, 280, 280 }, qu[4] = { 0, 1, 1, 0 }, qv[4] = { 0, 0, 1, 1 };
    for (int i = 0; i < 4; i++) { q[i].sx = qx[i]; q[i].sy = qy[i]; q[i].sz = 0.5f; q[i].rhw = 1; q[i].color = 0xFFFFFFFF; q[i].specular = 0; q[i].tu = qu[i]; q[i].tv = qv[i]; }
    CHECK(dev->SetRenderState(D3DRENDERSTATE_TEXTUREHANDLE, htex));
    CHECK(dev->SetRenderState(D3DRENDERSTATE_COLORKEYENABLE, TRUE));
    CHECK(dev->SetRenderState(D3DRENDERSTATE_CULLMODE, D3DCULL_NONE));
    CHECK(dev->DrawPrimitive(D3DPT_TRIANGLEFAN, D3DVT_TLVERTEX, q, 4, D3DDP_WAIT));
    // untextured gouraud TL triangle, partly behind the quad in depth
    CHECK(dev->SetRenderState(D3DRENDERSTATE_TEXTUREHANDLE, 0));
    D3DTLVERTEX t[3] = {};
    t[0].sx = 200; t[0].sy = 150; t[0].sz = 0.7f; t[0].rhw = 1; t[0].color = 0xFF00FF00;
    t[1].sx = 400; t[1].sy = 400; t[1].sz = 0.7f; t[1].rhw = 1; t[1].color = 0xFF0000FF;
    t[2].sx = 150; t[2].sy = 400; t[2].sz = 0.3f; t[2].rhw = 1; t[2].color = 0xFFFFFF00;
    CHECK(dev->DrawPrimitive(D3DPT_TRIANGLELIST, D3DVT_TLVERTEX, t, 3, D3DDP_WAIT));
    // L-vertex cube face through world/view/projection, alpha blended
    D3DMATRIX I = {}; I._11 = I._22 = I._33 = I._44 = 1;
    D3DMATRIX P = {}; float zn = 1, zf = 100, fov = 1.0f; float s = 1 / tanf(fov / 2);
    P._11 = s; P._22 = s; P._33 = zf / (zf - zn); P._34 = 1; P._43 = -zn * zf / (zf - zn);
    D3DMATRIX W = I; W._41 = 1.5f; W._42 = 0.5f; W._43 = 5;
    CHECK(dev->SetTransform(D3DTRANSFORMSTATE_WORLD, &W));
    CHECK(dev->SetTransform(D3DTRANSFORMSTATE_VIEW, &I));
    CHECK(dev->SetTransform(D3DTRANSFORMSTATE_PROJECTION, &P));
    CHECK(dev->SetRenderState(D3DRENDERSTATE_ALPHABLENDENABLE, TRUE));
    CHECK(dev->SetRenderState(D3DRENDERSTATE_SRCBLEND, D3DBLEND_SRCALPHA));
    CHECK(dev->SetRenderState(D3DRENDERSTATE_DESTBLEND, D3DBLEND_INVSRCALPHA));
    D3DLVERTEX l[4] = {};
    float lx[4] = { -1, 1, 1, -1 }, ly[4] = { 1, 1, -1, -1 };
    for (int i = 0; i < 4; i++) { l[i].x = lx[i]; l[i].y = ly[i]; l[i].z = 0; l[i].color = 0x80FF8000; }
    WORD idx[6] = { 0, 1, 2, 0, 2, 3 };
    CHECK(dev->DrawIndexedPrimitive(D3DPT_TRIANGLELIST, D3DVT_LVERTEX, l, 4, idx, 6, D3DDP_WAIT));
    CHECK(dev->SetRenderState(D3DRENDERSTATE_ALPHABLENDENABLE, FALSE));
    CHECK(dev->EndScene());

    // 2D: GDI text on an offscreen surface, blitted with a colour key
    DDSURFACEDESC od = {}; od.dwSize = sizeof od; od.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT;
    od.dwWidth = 200; od.dwHeight = 40; od.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN;
    LPDIRECTDRAWSURFACE off;
    CHECK(dd2->CreateSurface(&od, &off, nullptr));
    DDBLTFX fx = {}; fx.dwSize = sizeof fx; fx.dwFillColor = 0;
    CHECK(off->Blt(nullptr, nullptr, nullptr, DDBLT_COLORFILL | DDBLT_WAIT, &fx));
    HDC dc;
    CHECK(off->GetDC(&dc));
    SetBkMode(dc, TRANSPARENT); SetTextColor(dc, RGB(255, 255, 255));
    TextOutA(dc, 5, 5, "R6Fix GDI text", 14);
    CHECK(off->ReleaseDC(dc));
    DDCOLORKEY black = { 0, 0 };
    CHECK(off->SetColorKey(DDCKEY_SRCBLT, &black));
    CHECK(back1->BltFast(420, 20, off, nullptr, DDBLTFAST_SRCCOLORKEY | DDBLTFAST_WAIT));
    // colour fill rectangle on the back buffer
    fx.dwFillColor = 0x07E0;
    RECT fr = { 500, 400, 620, 460 };
    CHECK(back1->Blt(&fr, nullptr, nullptr, DDBLT_COLORFILL | DDBLT_WAIT, &fx));
    // direct CPU write into the back buffer
    DDSURFACEDESC bd = {}; bd.dwSize = sizeof bd;
    CHECK(back1->Lock(nullptr, &bd, DDLOCK_WAIT, nullptr));
    for (int x = 0; x < 640; x++) ((WORD*)((BYTE*)bd.lpSurface + 470 * bd.lPitch))[x] = 0xFFE0;
    CHECK(back1->Unlock(nullptr));
    CHECK(prim1->Flip(nullptr, DDFLIP_WAIT));

    // read the visible image back
    DDSURFACEDESC pd = {}; pd.dwSize = sizeof pd;
    CHECK(prim1->Lock(nullptr, &pd, DDLOCK_WAIT | DDLOCK_READONLY, nullptr));
    SaveBMP("test_out.bmp", &pd);
    CHECK(prim1->Unlock(nullptr));
    printf("saved test_out.bmp\n");
    Sleep(500);

    dev->Release(); vp->Release(); mat->Release(); t2->Release(); tex->Release(); off->Release();
    back->Release(); back1->Release(); z->Release(); prim->Release(); prim1->Release(); d3d->Release(); dd2->Release(); dd1->Release();
    printf("released all\n");
    return 0;
}
