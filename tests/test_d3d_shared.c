/* SPDX-License-Identifier: GPL-3.0-or-later
 * A texture a Direct3D 11 device draws and a Direct3D 12 device reads, as a D3D12 game
 * that decodes its movies on a D3D11 device of their own hands each picture over
 * (Attack on Titan 3, #887): D3D11 clears shared textures to a colour, D3D12 opens them
 * with OpenSharedHandle and copies them back, and the picture must be that colour, not
 * black, whichever of the two devices was made first. And the game's 1 GiB shadow texture
 * (D32, 4096x4096x16, a reserved resource that becomes a committed one where depth can't
 * be sparse), made where no one allocation can hold it, as on the console, must be made
 * and hold what was drawn into it. Windows program, run under Wine with PC5's DXVK and
 * VKD3D-Proton (tests/test.sh, check_d3d_shared).
 *
 *   test_d3d_shared.exe SHOT.ppm      writes what D3D12 read, the KMT-handle texture
 *                                     above the NT-handle one, and fails unless both are
 *                                     the colour D3D11 drew (D3D12 made first, as the
 *                                     game does)
 *   test_d3d_shared.exe SHOT.ppm d3d11-first   the same with the D3D11 (video) device made
 *                                     before the D3D12 device
 *   test_d3d_shared.exe shadow        the 1 GiB shadow texture: made, every layer cleared to
 *                                     0.25, the last layer read back
 */
#define COBJMACROS
#define INITGUID
#define WIDL_C_INLINE_WRAPPERS   /* ID3D12Resource_GetDesc returns a struct */
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <dxgi1_2.h>
#include <d3d11_1.h>
#include <d3d12.h>

#define W 64
#define H 64

static const FLOAT colour[4] = { 0.0f, 1.0f, 0.5f, 1.0f };   /* B8G8R8A8: blue 0x80, green 0xff, red 0 */

static int fail(const char *what, HRESULT hr) {
    printf("test_d3d_shared: %s failed (%#lx)\n", what, (unsigned long)hr);
    return 1;
}

/* D3D11: a shared render target cleared to the colour; its handle. */
static int draw_shared(ID3D11Device *dev, ID3D11DeviceContext *ctx, UINT misc, HANDLE *handle,
                       ID3D11Texture2D **out) {
    D3D11_TEXTURE2D_DESC desc = { 0 };
    ID3D11RenderTargetView *rtv;
    HRESULT hr;

    desc.Width = W;
    desc.Height = H;
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    desc.MiscFlags = misc;
    if (FAILED(hr = ID3D11Device_CreateTexture2D(dev, &desc, NULL, out)))
        return fail("ID3D11Device::CreateTexture2D", hr);
    if (FAILED(hr = ID3D11Device_CreateRenderTargetView(dev, (ID3D11Resource *)*out, NULL, &rtv)))
        return fail("ID3D11Device::CreateRenderTargetView", hr);
    ID3D11DeviceContext_ClearRenderTargetView(ctx, rtv, colour);
    ID3D11RenderTargetView_Release(rtv);
    ID3D11DeviceContext_Flush(ctx);

    if (misc & D3D11_RESOURCE_MISC_SHARED_NTHANDLE) {
        IDXGIResource1 *res;
        if (FAILED(hr = ID3D11Texture2D_QueryInterface(*out, &IID_IDXGIResource1, (void **)&res)))
            return fail("IDXGIResource1", hr);
        hr = IDXGIResource1_CreateSharedHandle(res, NULL, DXGI_SHARED_RESOURCE_READ | DXGI_SHARED_RESOURCE_WRITE, NULL, handle);
        IDXGIResource1_Release(res);
        if (FAILED(hr))
            return fail("IDXGIResource1::CreateSharedHandle", hr);
    } else {
        IDXGIResource *res;
        if (FAILED(hr = ID3D11Texture2D_QueryInterface(*out, &IID_IDXGIResource, (void **)&res)))
            return fail("IDXGIResource", hr);
        hr = IDXGIResource_GetSharedHandle(res, handle);
        IDXGIResource_Release(res);
        if (FAILED(hr))
            return fail("IDXGIResource::GetSharedHandle", hr);
    }
    return 0;
}

/* D3D12: the shared texture opened and copied into rows (W * H BGRA pixels). */
static int read_shared(ID3D12Device *dev, HANDLE handle, unsigned char *rows) {
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint;
    D3D12_TEXTURE_COPY_LOCATION src = { 0 }, dst = { 0 };
    D3D12_COMMAND_QUEUE_DESC queue_desc = { 0 };
    D3D12_HEAP_PROPERTIES heap = { 0 };
    D3D12_RESOURCE_DESC buffer_desc = { 0 }, desc;
    D3D12_RESOURCE_BARRIER barrier = { 0 };
    ID3D12CommandAllocator *allocator;
    ID3D12GraphicsCommandList *list;
    ID3D12Resource *texture, *buffer;
    ID3D12CommandQueue *queue;
    ID3D12Fence *fence;
    UINT64 total;
    HANDLE event;
    BYTE *mapped;
    HRESULT hr;

    if (FAILED(hr = ID3D12Device_OpenSharedHandle(dev, handle, &IID_ID3D12Resource, (void **)&texture)))
        return fail("ID3D12Device::OpenSharedHandle", hr);
    desc = ID3D12Resource_GetDesc(texture);
    ID3D12Device_GetCopyableFootprints(dev, &desc, 0, 1, 0, &footprint, NULL, NULL, &total);

    heap.Type = D3D12_HEAP_TYPE_READBACK;
    buffer_desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    buffer_desc.Width = total;
    buffer_desc.Height = 1;
    buffer_desc.DepthOrArraySize = 1;
    buffer_desc.MipLevels = 1;
    buffer_desc.SampleDesc.Count = 1;
    buffer_desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    if (FAILED(hr = ID3D12Device_CreateCommittedResource(dev, &heap, D3D12_HEAP_FLAG_NONE, &buffer_desc,
            D3D12_RESOURCE_STATE_COPY_DEST, NULL, &IID_ID3D12Resource, (void **)&buffer)))
        return fail("ID3D12Device::CreateCommittedResource", hr);

    queue_desc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    if (FAILED(hr = ID3D12Device_CreateCommandQueue(dev, &queue_desc, &IID_ID3D12CommandQueue, (void **)&queue)))
        return fail("ID3D12Device::CreateCommandQueue", hr);
    if (FAILED(hr = ID3D12Device_CreateCommandAllocator(dev, D3D12_COMMAND_LIST_TYPE_DIRECT,
            &IID_ID3D12CommandAllocator, (void **)&allocator)))
        return fail("ID3D12Device::CreateCommandAllocator", hr);
    if (FAILED(hr = ID3D12Device_CreateCommandList(dev, 0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator, NULL,
            &IID_ID3D12GraphicsCommandList, (void **)&list)))
        return fail("ID3D12Device::CreateCommandList", hr);

    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition.pResource = texture;
    barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COMMON;
    barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
    ID3D12GraphicsCommandList_ResourceBarrier(list, 1, &barrier);
    src.pResource = texture;
    src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    dst.pResource = buffer;
    dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    dst.PlacedFootprint = footprint;
    ID3D12GraphicsCommandList_CopyTextureRegion(list, &dst, 0, 0, 0, &src, NULL);
    barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_SOURCE;
    barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_COMMON;
    ID3D12GraphicsCommandList_ResourceBarrier(list, 1, &barrier);
    if (FAILED(hr = ID3D12GraphicsCommandList_Close(list)))
        return fail("ID3D12GraphicsCommandList::Close", hr);
    ID3D12CommandQueue_ExecuteCommandLists(queue, 1, (ID3D12CommandList **)&list);

    if (FAILED(hr = ID3D12Device_CreateFence(dev, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, (void **)&fence)))
        return fail("ID3D12Device::CreateFence", hr);
    event = CreateEventW(NULL, FALSE, FALSE, NULL);
    ID3D12CommandQueue_Signal(queue, fence, 1);
    ID3D12Fence_SetEventOnCompletion(fence, 1, event);
    if (WaitForSingleObject(event, 10000) != WAIT_OBJECT_0)
        return fail("waiting for the copy", E_FAIL);

    if (FAILED(hr = ID3D12Resource_Map(buffer, 0, NULL, (void **)&mapped)))
        return fail("ID3D12Resource::Map", hr);
    for (UINT y = 0; y < H; y++)
        memcpy(rows + y * W * 4, mapped + footprint.Offset + y * footprint.Footprint.RowPitch, W * 4);
    ID3D12Resource_Unmap(buffer, 0, NULL);

    CloseHandle(event);
    ID3D12Fence_Release(fence);
    ID3D12GraphicsCommandList_Release(list);
    ID3D12CommandAllocator_Release(allocator);
    ID3D12CommandQueue_Release(queue);
    ID3D12Resource_Release(buffer);
    ID3D12Resource_Release(texture);
    return 0;
}

/* D3D12: a command list run on a new direct queue, waited for. */
static int run_list(ID3D12Device *dev, ID3D12GraphicsCommandList *list) {
    D3D12_COMMAND_QUEUE_DESC queue_desc = { 0 };
    ID3D12CommandQueue *queue;
    ID3D12Fence *fence;
    HANDLE event;
    HRESULT hr;

    if (FAILED(hr = ID3D12GraphicsCommandList_Close(list)))
        return fail("ID3D12GraphicsCommandList::Close", hr);
    queue_desc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    if (FAILED(hr = ID3D12Device_CreateCommandQueue(dev, &queue_desc, &IID_ID3D12CommandQueue, (void **)&queue)))
        return fail("ID3D12Device::CreateCommandQueue", hr);
    ID3D12CommandQueue_ExecuteCommandLists(queue, 1, (ID3D12CommandList **)&list);
    if (FAILED(hr = ID3D12Device_CreateFence(dev, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, (void **)&fence)))
        return fail("ID3D12Device::CreateFence", hr);
    event = CreateEventW(NULL, FALSE, FALSE, NULL);
    ID3D12CommandQueue_Signal(queue, fence, 1);
    ID3D12Fence_SetEventOnCompletion(fence, 1, event);
    if (WaitForSingleObject(event, 120000) != WAIT_OBJECT_0)
        return fail("waiting for the GPU", E_FAIL);
    CloseHandle(event);
    ID3D12Fence_Release(fence);
    ID3D12CommandQueue_Release(queue);
    return 0;
}

/* Attack on Titan 3's shadow texture in its story scenes (#887): a reserved D32 texture of
 * 4096x4096x16. The console's RADV can't make depth textures sparse, so VKD3D-Proton commits
 * it, 1 GiB in one allocation, which the console refused every time: tests/test.sh runs this
 * with a Vulkan layer that does the same (no sparse depth, no allocation over 256 MiB). Every
 * layer is cleared to 0.25 and the last layer read back. */
static int shadow(ID3D12Device *dev) {
    enum { SIDE = 4096, LAYERS = 16 };
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint;
    D3D12_TEXTURE_COPY_LOCATION src = { 0 }, dst = { 0 };
    D3D12_DEPTH_STENCIL_VIEW_DESC dsv_desc = { 0 };
    D3D12_DESCRIPTOR_HEAP_DESC heap_desc = { 0 };
    D3D12_FEATURE_DATA_D3D12_OPTIONS options = { 0 };
    D3D12_HEAP_PROPERTIES heap = { 0 };
    D3D12_RESOURCE_DESC desc = { 0 }, buffer_desc = { 0 };
    D3D12_RESOURCE_BARRIER barrier = { 0 };
    D3D12_CPU_DESCRIPTOR_HANDLE dsv;
    ID3D12CommandAllocator *allocator;
    ID3D12GraphicsCommandList *list;
    ID3D12DescriptorHeap *dsv_heap;
    ID3D12Resource *texture, *buffer;
    UINT64 total, right = 0;
    const float *depth;
    BYTE *mapped;
    HRESULT hr;

    ID3D12Device_CheckFeatureSupport(dev, D3D12_FEATURE_D3D12_OPTIONS, &options, sizeof(options));
    desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Width = SIDE;
    desc.Height = SIDE;
    desc.DepthOrArraySize = LAYERS;
    desc.MipLevels = 1;
    desc.Format = DXGI_FORMAT_D32_FLOAT;
    desc.SampleDesc.Count = 1;
    desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
    if (options.TiledResourcesTier != D3D12_TILED_RESOURCES_TIER_NOT_SUPPORTED) {
        desc.Layout = D3D12_TEXTURE_LAYOUT_64KB_UNDEFINED_SWIZZLE;
        hr = ID3D12Device_CreateReservedResource(dev, &desc, D3D12_RESOURCE_STATE_DEPTH_WRITE, NULL,
                &IID_ID3D12Resource, (void **)&texture);
    } else {
        /* no tiled resources at all: the committed resource VKD3D-Proton makes in its place */
        heap.Type = D3D12_HEAP_TYPE_DEFAULT;
        /* D3D12_HEAP_FLAG_CREATE_NOT_ZEROED (0x1000): older MinGW headers don't name it */
        hr = ID3D12Device_CreateCommittedResource(dev, &heap, (D3D12_HEAP_FLAGS)0x1000, &desc,
                D3D12_RESOURCE_STATE_DEPTH_WRITE, NULL, &IID_ID3D12Resource, (void **)&texture);
    }
    printf("test_d3d_shared: shadow texture (D32 %dx%dx%d, tiled resources tier %d): %s (%#lx)\n", SIDE, SIDE, LAYERS,
           options.TiledResourcesTier, SUCCEEDED(hr) ? "made" : "NOT made", (unsigned long)hr);
    if (FAILED(hr))
        return 1;

    heap_desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV;
    heap_desc.NumDescriptors = 1;
    if (FAILED(hr = ID3D12Device_CreateDescriptorHeap(dev, &heap_desc, &IID_ID3D12DescriptorHeap, (void **)&dsv_heap)))
        return fail("ID3D12Device::CreateDescriptorHeap", hr);
    dsv = ID3D12DescriptorHeap_GetCPUDescriptorHandleForHeapStart(dsv_heap);
    dsv_desc.Format = DXGI_FORMAT_D32_FLOAT;
    dsv_desc.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2DARRAY;
    dsv_desc.Texture2DArray.ArraySize = LAYERS;
    ID3D12Device_CreateDepthStencilView(dev, texture, &dsv_desc, dsv);

    /* the last layer read back: 64 MiB */
    desc = ID3D12Resource_GetDesc(texture);
    ID3D12Device_GetCopyableFootprints(dev, &desc, LAYERS - 1, 1, 0, &footprint, NULL, NULL, &total);
    memset(&heap, 0, sizeof(heap));
    heap.Type = D3D12_HEAP_TYPE_READBACK;
    buffer_desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    buffer_desc.Width = total;
    buffer_desc.Height = 1;
    buffer_desc.DepthOrArraySize = 1;
    buffer_desc.MipLevels = 1;
    buffer_desc.SampleDesc.Count = 1;
    buffer_desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    if (FAILED(hr = ID3D12Device_CreateCommittedResource(dev, &heap, D3D12_HEAP_FLAG_NONE, &buffer_desc,
            D3D12_RESOURCE_STATE_COPY_DEST, NULL, &IID_ID3D12Resource, (void **)&buffer)))
        return fail("ID3D12Device::CreateCommittedResource (readback)", hr);

    if (FAILED(hr = ID3D12Device_CreateCommandAllocator(dev, D3D12_COMMAND_LIST_TYPE_DIRECT,
            &IID_ID3D12CommandAllocator, (void **)&allocator)))
        return fail("ID3D12Device::CreateCommandAllocator", hr);
    if (FAILED(hr = ID3D12Device_CreateCommandList(dev, 0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator, NULL,
            &IID_ID3D12GraphicsCommandList, (void **)&list)))
        return fail("ID3D12Device::CreateCommandList", hr);
    ID3D12GraphicsCommandList_ClearDepthStencilView(list, dsv, D3D12_CLEAR_FLAG_DEPTH, 0.25f, 0, 0, NULL);
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition.pResource = texture;
    barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_DEPTH_WRITE;
    barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
    ID3D12GraphicsCommandList_ResourceBarrier(list, 1, &barrier);
    src.pResource = texture;
    src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    src.SubresourceIndex = LAYERS - 1;
    dst.pResource = buffer;
    dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    dst.PlacedFootprint = footprint;
    ID3D12GraphicsCommandList_CopyTextureRegion(list, &dst, 0, 0, 0, &src, NULL);
    if (run_list(dev, list))
        return 1;

    if (FAILED(hr = ID3D12Resource_Map(buffer, 0, NULL, (void **)&mapped)))
        return fail("ID3D12Resource::Map", hr);
    for (UINT y = 0; y < SIDE; y++) {
        depth = (const float *)(mapped + footprint.Offset + y * footprint.Footprint.RowPitch);
        for (UINT x = 0; x < SIDE; x++)
            right += depth[x] == 0.25f;
    }
    ID3D12Resource_Unmap(buffer, 0, NULL);
    printf("test_d3d_shared: shadow texture: %llu of %d depths in its last layer as cleared (0.25)\n",
           (unsigned long long)right, SIDE * SIDE);

    ID3D12GraphicsCommandList_Release(list);
    ID3D12CommandAllocator_Release(allocator);
    ID3D12Resource_Release(buffer);
    ID3D12DescriptorHeap_Release(dsv_heap);
    ID3D12Resource_Release(texture);
    return right != (UINT64)SIDE * SIDE;
}

/* How many of the picture's pixels are the colour D3D11 drew (BGRA 0x80, 0xff, 0x00, 0xff). */
static int coloured(const unsigned char *rows) {
    int n = 0;
    for (int i = 0; i < W * H; i++) {
        const unsigned char *p = rows + i * 4;
        n += p[0] >= 0x7c && p[0] <= 0x84 && p[1] == 0xff && p[2] == 0x00;
    }
    return n;
}

int main(int argc, char **argv) {
    static unsigned char shot[2][W * H * 4];
    static const UINT misc[2] = { D3D11_RESOURCE_MISC_SHARED,
                                  D3D11_RESOURCE_MISC_SHARED | D3D11_RESOURCE_MISC_SHARED_NTHANDLE };
    static const char *kind[2] = { "KMT handle (GetSharedHandle)", "NT handle (CreateSharedHandle)" };
    D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_0;
    ID3D11DeviceContext *ctx;
    ID3D11Texture2D *texture[2];
    IDXGIFactory1 *factory;
    IDXGIAdapter *adapter;
    ID3D12Device *dev12;
    ID3D11Device *dev11;
    HANDLE handle[2];
    int failed = 0, d3d11_first;
    HRESULT hr;
    FILE *file;

    setvbuf(stdout, NULL, _IONBF, 0);   /* the lines so far, should it crash */
    if (argc < 2 || argc > 3 || (argc == 3 && strcmp(argv[2], "d3d11-first"))) {
        printf("usage: test_d3d_shared.exe SHOT.ppm [d3d11-first] | shadow\n");
        return 2;
    }
    d3d11_first = argc == 3;
    if (FAILED(hr = CreateDXGIFactory1(&IID_IDXGIFactory1, (void **)&factory)))
        return fail("CreateDXGIFactory1", hr);
    if (FAILED(hr = IDXGIFactory1_EnumAdapters(factory, 0, &adapter)))
        return fail("IDXGIFactory1::EnumAdapters", hr);

    if (!strcmp(argv[1], "shadow")) {
        if (FAILED(hr = D3D12CreateDevice((IUnknown *)adapter, D3D_FEATURE_LEVEL_11_0, &IID_ID3D12Device, (void **)&dev12)))
            return fail("D3D12CreateDevice", hr);
        failed = shadow(dev12);
        ID3D12Device_Release(dev12);
        IDXGIAdapter_Release(adapter);
        IDXGIFactory1_Release(factory);
        printf("test_d3d_shared: shadow texture: %s\n", failed ? "FAILED" : "passed");
        return failed;
    }

    /* The game's order: its D3D12 renderer first, then the movie player's D3D11 device; or
     * the other way round. */
    if (!d3d11_first && FAILED(hr = D3D12CreateDevice((IUnknown *)adapter, D3D_FEATURE_LEVEL_11_0,
            &IID_ID3D12Device, (void **)&dev12)))
        return fail("D3D12CreateDevice", hr);
    if (FAILED(hr = D3D11CreateDevice(adapter, D3D_DRIVER_TYPE_UNKNOWN, NULL,
            D3D11_CREATE_DEVICE_VIDEO_SUPPORT | D3D11_CREATE_DEVICE_BGRA_SUPPORT, &level, 1,
            D3D11_SDK_VERSION, &dev11, NULL, &ctx)))
        return fail("D3D11CreateDevice", hr);
    if (d3d11_first && FAILED(hr = D3D12CreateDevice((IUnknown *)adapter, D3D_FEATURE_LEVEL_11_0,
            &IID_ID3D12Device, (void **)&dev12)))
        return fail("D3D12CreateDevice", hr);
    printf("test_d3d_shared: %s device made first\n", d3d11_first ? "the D3D11" : "the D3D12");

    for (int i = 0; i < 2; i++) {
        if (draw_shared(dev11, ctx, misc[i], &handle[i], &texture[i]) || read_shared(dev12, handle[i], shot[i]))
            return 1;
        int n = coloured(shot[i]);
        const unsigned char *p = shot[i] + (H / 2 * W + W / 2) * 4;
        printf("test_d3d_shared: %s: %d of %d pixels as D3D11 drew them (middle: B %u G %u R %u)\n",
               kind[i], n, W * H, p[0], p[1], p[2]);
        failed |= n != W * H;
    }

    if (!(file = fopen(argv[1], "wb")))
        return fail("writing the shot", E_FAIL);
    fprintf(file, "P6\n%d %d\n255\n", W, H * 2);
    for (int i = 0; i < 2; i++)
        for (int j = 0; j < W * H; j++)
            fputc(shot[i][j * 4 + 2], file), fputc(shot[i][j * 4 + 1], file), fputc(shot[i][j * 4], file);
    fclose(file);

    for (int i = 0; i < 2; i++)
        ID3D11Texture2D_Release(texture[i]);
    ID3D11DeviceContext_Release(ctx);
    ID3D11Device_Release(dev11);
    ID3D12Device_Release(dev12);
    IDXGIAdapter_Release(adapter);
    IDXGIFactory1_Release(factory);
    printf("test_d3d_shared: %s\n", failed ? "FAILED: Direct3D 12 did not see what Direct3D 11 drew" : "passed");
    return failed;
}
