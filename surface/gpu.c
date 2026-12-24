#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d9.h>
#include <stdlib.h>
#include <string.h>
#include "gpu.h"
#include "view.h"

#define VERTEX_FORMAT (D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1)
#define TEXTURE_LIMIT 64

typedef struct {
    float x;
    float y;
    float z;
    float rhw;
    DWORD color;
    float u;
    float v;
} Vertex;

typedef struct {
    uint32_t layer;
    IDirect3DTexture9 *texture;
    int width;
    int height;
    int format;
} Texture;

static IDirect3D9 *direct3d;
static IDirect3DDevice9 *device;
static D3DPRESENT_PARAMETERS parameters;
static Texture textures[TEXTURE_LIMIT];
static HWND target_window;
static View view;
static int lost;
static int swap_channels;

static void fill_parameters(int width, int height)
{
    memset(&parameters, 0, sizeof(parameters));
    parameters.Windowed = TRUE;
    parameters.SwapEffect = D3DSWAPEFFECT_DISCARD;
    parameters.BackBufferFormat = D3DFMT_X8R8G8B8;
    parameters.BackBufferWidth = width;
    parameters.BackBufferHeight = height;
    parameters.hDeviceWindow = target_window;
    parameters.PresentationInterval = D3DPRESENT_INTERVAL_IMMEDIATE;
}

int gpu_start(HWND window)
{
    target_window = window;
    direct3d = Direct3DCreate9(D3D_SDK_VERSION);
    if (!direct3d)
        return 0;
    fill_parameters(64, 64);
    if (FAILED(IDirect3D9_CreateDevice(direct3d, D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, window,
                                       D3DCREATE_SOFTWARE_VERTEXPROCESSING | D3DCREATE_MULTITHREADED | D3DCREATE_FPU_PRESERVE,
                                       &parameters, &device))) {
        IDirect3D9_Release(direct3d);
        direct3d = NULL;
        return 0;
    }
    swap_channels = FAILED(IDirect3D9_CheckDeviceFormat(direct3d, D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, D3DFMT_X8R8G8B8, 0,
                                                        D3DRTYPE_TEXTURE, D3DFMT_A8B8G8R8));
    return 1;
}

static int ensure_device(int width, int height)
{
    HRESULT state = IDirect3DDevice9_TestCooperativeLevel(device);
    if (state == D3DERR_DEVICELOST)
        return 0;
    if (state == D3DERR_DEVICENOTRESET || lost || (int) parameters.BackBufferWidth != width || (int) parameters.BackBufferHeight != height) {
        fill_parameters(width, height);
        if (FAILED(IDirect3DDevice9_Reset(device, &parameters))) {
            lost = 1;
            return 0;
        }
        lost = 0;
    }
    return 1;
}

int gpu_begin(int logical_width, int logical_height, int client_width, int client_height)
{
    if (!device || client_width <= 0 || client_height <= 0 || !ensure_device(client_width, client_height))
        return 0;
    view = view_fit(client_width, client_height, logical_width, logical_height);
    IDirect3DDevice9_Clear(device, 0, NULL, D3DCLEAR_TARGET, 0xff000000u, 1.0f, 0);
    if (FAILED(IDirect3DDevice9_BeginScene(device)))
        return 0;
    IDirect3DDevice9_SetFVF(device, VERTEX_FORMAT);
    IDirect3DDevice9_SetRenderState(device, D3DRS_LIGHTING, FALSE);
    IDirect3DDevice9_SetRenderState(device, D3DRS_CULLMODE, D3DCULL_NONE);
    IDirect3DDevice9_SetRenderState(device, D3DRS_ZENABLE, FALSE);
    IDirect3DDevice9_SetRenderState(device, D3DRS_ALPHABLENDENABLE, TRUE);
    IDirect3DDevice9_SetRenderState(device, D3DRS_SRCBLEND, D3DBLEND_ONE);
    IDirect3DDevice9_SetRenderState(device, D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
    IDirect3DDevice9_SetSamplerState(device, 0, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
    IDirect3DDevice9_SetSamplerState(device, 0, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
    IDirect3DDevice9_SetSamplerState(device, 0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
    IDirect3DDevice9_SetSamplerState(device, 0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
    {
        RECT area = { (LONG) view.left, (LONG) view.top, (LONG) (view.left + logical_width * view.scale),
                      (LONG) (view.top + logical_height * view.scale) };
        IDirect3DDevice9_SetScissorRect(device, &area);
        IDirect3DDevice9_SetRenderState(device, D3DRS_SCISSORTESTENABLE, TRUE);
    }
    return 1;
}

static D3DFORMAT texture_format(int format)
{
    switch (format) {
    case GPU_FORMAT_RGBA: return swap_channels ? D3DFMT_A8R8G8B8 : D3DFMT_A8B8G8R8;
    case GPU_FORMAT_BGRA: return D3DFMT_A8R8G8B8;
    case GPU_FORMAT_RGB565: return D3DFMT_R5G6B5;
    default: return swap_channels ? D3DFMT_X8R8G8B8 : D3DFMT_X8B8G8R8;
    }
}

static void upload(IDirect3DTexture9 *texture, const GpuLayer *layer)
{
    D3DLOCKED_RECT locked;
    int bytes = layer->format == GPU_FORMAT_RGB565 ? 2 : layer->format == GPU_FORMAT_RGB888 ? 3 : 4;
    int x, y;
    if (FAILED(IDirect3DTexture9_LockRect(texture, 0, &locked, NULL, 0)))
        return;
    for (y = 0; y < layer->height; y++) {
        const uint8_t *source = (const uint8_t *) layer->pixels + (size_t) y * layer->stride * bytes;
        uint8_t *destination = (uint8_t *) locked.pBits + (size_t) y * locked.Pitch;
        if (layer->format == GPU_FORMAT_RGB888) {
            int red = swap_channels ? 16 : 0;
            for (x = 0; x < layer->width; x++)
                ((uint32_t *) destination)[x] = 0xff000000u | (source[x * 3 + 2] << (16 - red)) | (source[x * 3 + 1] << 8) | (source[x * 3] << red);
        } else if (swap_channels && (layer->format == GPU_FORMAT_RGBA || layer->format == GPU_FORMAT_RGBX)) {
            for (x = 0; x < layer->width; x++) {
                uint32_t pixel = ((const uint32_t *) source)[x];
                ((uint32_t *) destination)[x] = (pixel & 0xff00ff00u) | ((pixel & 0xff) << 16) | ((pixel >> 16) & 0xff);
            }
        } else {
            memcpy(destination, source, (size_t) layer->width * bytes);
        }
    }
    IDirect3DTexture9_UnlockRect(texture, 0);
}

static Texture *find_texture(const GpuLayer *layer)
{
    Texture *slot = NULL;
    int i;
    for (i = 0; i < TEXTURE_LIMIT; i++) {
        if (textures[i].texture && textures[i].layer == layer->layer) {
            slot = &textures[i];
            break;
        }
        if (!textures[i].texture && !slot)
            slot = &textures[i];
    }
    if (!slot)
        return NULL;
    if (slot->texture && slot->width == layer->width && slot->height == layer->height && slot->format == layer->format) {
        if (layer->changed)
            upload(slot->texture, layer);
        return slot;
    }
    if (slot->texture)
        IDirect3DTexture9_Release(slot->texture);
    slot->texture = NULL;
    if (FAILED(IDirect3DDevice9_CreateTexture(device, layer->width, layer->height, 1, 0, texture_format(layer->format),
                                              D3DPOOL_MANAGED, &slot->texture, NULL)))
        return NULL;
    slot->layer = layer->layer;
    slot->width = layer->width;
    slot->height = layer->height;
    slot->format = layer->format;
    upload(slot->texture, layer);
    return slot;
}

static void quad(float left, float top, float right, float bottom, float u0, float v0, float u1, float v1, DWORD color)
{
    float x0 = view.left + left * view.scale - 0.5f;
    float y0 = view.top + top * view.scale - 0.5f;
    float x1 = view.left + right * view.scale - 0.5f;
    float y1 = view.top + bottom * view.scale - 0.5f;
    Vertex corners[4] = {
        { x0, y0, 0, 1, color, u0, v0 },
        { x1, y0, 0, 1, color, u1, v0 },
        { x0, y1, 0, 1, color, u0, v1 },
        { x1, y1, 0, 1, color, u1, v1 }
    };
    IDirect3DDevice9_DrawPrimitiveUP(device, D3DPT_TRIANGLESTRIP, 2, corners, sizeof(Vertex));
}

void gpu_draw(const GpuLayer *layer)
{
    Texture *texture = find_texture(layer);
    DWORD level = (DWORD) (layer->alpha * 255.0f + 0.5f);
    DWORD color = (level << 24) | (level << 16) | (level << 8) | level;
    if (!texture)
        return;
    IDirect3DDevice9_SetTexture(device, 0, (IDirect3DBaseTexture9 *) texture->texture);
    IDirect3DDevice9_SetTextureStageState(device, 0, D3DTSS_COLOROP, D3DTOP_MODULATE);
    IDirect3DDevice9_SetTextureStageState(device, 0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
    IDirect3DDevice9_SetTextureStageState(device, 0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
    IDirect3DDevice9_SetTextureStageState(device, 0, D3DTSS_ALPHAOP, layer->opaque ? D3DTOP_SELECTARG2 : D3DTOP_MODULATE);
    IDirect3DDevice9_SetTextureStageState(device, 0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
    IDirect3DDevice9_SetTextureStageState(device, 0, D3DTSS_ALPHAARG2, D3DTA_DIFFUSE);
    quad(layer->left, layer->top, layer->right, layer->bottom, layer->u0, layer->v0, layer->u1, layer->v1, color);
}

void gpu_dim(float alpha)
{
    DWORD level = (DWORD) (alpha * 255.0f + 0.5f);
    IDirect3DDevice9_SetTexture(device, 0, NULL);
    IDirect3DDevice9_SetTextureStageState(device, 0, D3DTSS_COLOROP, D3DTOP_SELECTARG2);
    IDirect3DDevice9_SetTextureStageState(device, 0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG2);
    quad(-view.left / view.scale, -view.top / view.scale, (parameters.BackBufferWidth - view.left) / view.scale,
         (parameters.BackBufferHeight - view.top) / view.scale, 0, 0, 0, 0, level << 24);
}

static void save_snapshot(const char *path)
{
    IDirect3DSurface9 *back = NULL;
    IDirect3DSurface9 *copy = NULL;
    D3DLOCKED_RECT locked;
    BITMAPFILEHEADER file_header;
    BITMAPINFOHEADER info;
    HANDLE file;
    DWORD written;
    int width = parameters.BackBufferWidth;
    int height = parameters.BackBufferHeight;
    int y;
    if (FAILED(IDirect3DDevice9_GetBackBuffer(device, 0, 0, D3DBACKBUFFER_TYPE_MONO, &back)))
        return;
    if (SUCCEEDED(IDirect3DDevice9_CreateOffscreenPlainSurface(device, width, height, D3DFMT_X8R8G8B8, D3DPOOL_SYSTEMMEM, &copy, NULL))
        && SUCCEEDED(IDirect3DDevice9_GetRenderTargetData(device, back, copy))
        && SUCCEEDED(IDirect3DSurface9_LockRect(copy, &locked, NULL, D3DLOCK_READONLY))) {
        file = CreateFileA(path, GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        if (file != INVALID_HANDLE_VALUE) {
            memset(&file_header, 0, sizeof(file_header));
            memset(&info, 0, sizeof(info));
            file_header.bfType = 0x4D42;
            file_header.bfOffBits = sizeof(file_header) + sizeof(info);
            file_header.bfSize = file_header.bfOffBits + (DWORD) width * height * 4;
            info.biSize = sizeof(info);
            info.biWidth = width;
            info.biHeight = -height;
            info.biPlanes = 1;
            info.biBitCount = 32;
            WriteFile(file, &file_header, sizeof(file_header), &written, NULL);
            WriteFile(file, &info, sizeof(info), &written, NULL);
            for (y = 0; y < height; y++)
                WriteFile(file, (const uint8_t *) locked.pBits + (size_t) y * locked.Pitch, (DWORD) width * 4, &written, NULL);
            CloseHandle(file);
        }
        IDirect3DSurface9_UnlockRect(copy);
    }
    if (copy)
        IDirect3DSurface9_Release(copy);
    IDirect3DSurface9_Release(back);
}

void gpu_end(const char *snapshot_path)
{
    IDirect3DDevice9_EndScene(device);
    if (snapshot_path)
        save_snapshot(snapshot_path);
    if (IDirect3DDevice9_Present(device, NULL, NULL, NULL, NULL) == D3DERR_DEVICELOST)
        lost = 1;
}

void gpu_forget(uint32_t layer)
{
    int i;
    for (i = 0; i < TEXTURE_LIMIT; i++) {
        if (textures[i].texture && textures[i].layer == layer) {
            IDirect3DTexture9_Release(textures[i].texture);
            textures[i].texture = NULL;
        }
    }
}
