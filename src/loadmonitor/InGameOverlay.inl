// The in-game overlay for exclusive full screen. Included by LoadMonitor.cpp (inside its anonymous namespace)
// when it is built with FO4MX_LOADMON_IN_GAME; used only when the game is set to exclusive full screen, or
// with DrawInGame=1.
//
// Why: in exclusive full screen Windows shows only the game's own picture, so the overlay's window can't
// appear. This puts the same box into the game's picture instead.
//
// How:
//   - The game's Present (IDXGISwapChain v-table entry 8, the call that shows each finished frame) is
//     wrapped. The swap chain is found by wrapping Fallout4.exe's import of D3D11CreateDeviceAndSwapChain
//     (the same import wrapping the monitor uses for file calls); when the game has no such import, by
//     making a small swap chain of our own once the game window exists and reading its v-table, which the
//     game's swap chain shares.
//   - The overlay thread paints the box with GDI into a bitmap, exactly as it paints the window, 4 times a
//     second while the overlay is wanted (loading, or the toggle key).
//   - Before each frame is shown, while the swap chain is in exclusive full screen: the bitmap is copied
//     into a texture in the back buffer's own format (re-made only when the picture changed) and the
//     texture onto the back buffer with CopySubresourceRegion. A copy sets no shader, render target or
//     other pipeline state, so the game's rendering is left as it was; then the game's Present runs with
//     the same arguments and its result is returned.
//   - Outside exclusive full screen nothing is drawn in the game: the window overlay is used as before.
//
// Limit: the picture is only updated when the game shows a frame. When the game hangs, its last frame
// (with the box as it was then) stays on screen; the log keeps being written.

using Present_t = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT);
using CreateDeviceAndSwapChain_t = HRESULT(WINAPI*)(IDXGIAdapter*, D3D_DRIVER_TYPE, HMODULE, UINT,
                                                    const D3D_FEATURE_LEVEL*, UINT, UINT, const DXGI_SWAP_CHAIN_DESC*,
                                                    IDXGISwapChain**, ID3D11Device**, D3D_FEATURE_LEVEL*,
                                                    ID3D11DeviceContext**);

CreateDeviceAndSwapChain_t g_prevCreateDevice = nullptr;
PresentChain g_presents;
std::mutex g_hookLock;
std::atomic<bool> g_presentHooked{false};
std::atomic<bool> g_inGameActive{false}; // the swap chain is in exclusive full screen: drawn in the game

// The box the overlay thread painted (GDI pixels, 0x..RRGGBB), and whether it is wanted now.
std::mutex g_frameLock;
std::vector<std::uint32_t> g_framePixels;
int g_frameW = 0, g_frameH = 0;
std::atomic<unsigned> g_frameVersion{0};
std::atomic<bool> g_frameVisible{false};

// Render thread only (inside Present).
ID3D11Device* g_texDevice = nullptr; // compared only: g_tex keeps that device alive while it exists
ID3D11Texture2D* g_tex = nullptr;
DXGI_FORMAT g_texFormat = DXGI_FORMAT_UNKNOWN;
int g_texW = 0, g_texH = 0;
unsigned g_texVersion = ~0u;
unsigned g_presentCount = 0;
std::vector<std::uint32_t> g_converted;
bool g_loggedDrawn = false, g_loggedFormat = false, g_loggedTexture = false;

template <class T>
void release(T*& p)
{
    if (p) {
        p->Release();
        p = nullptr;
    }
}

void drawInGame(IDXGISwapChain* sc)
{
    // Whether the game is in exclusive full screen, checked every 30 frames (about twice a second).
    if (g_presentCount++ % 30 == 0) {
        BOOL full = FALSE;
        if (SUCCEEDED(sc->GetFullscreenState(&full, nullptr))) {
            const bool exclusive = full != FALSE;
            if (g_inGameActive.exchange(exclusive) != exclusive)
                log(exclusive ? "In-game overlay: the game is in exclusive full screen: the overlay is drawn in the game's "
                          "picture"
                        : "In-game overlay: the game is not in exclusive full screen: the overlay is its own window",
                    true);
        }
    }
    if (!g_inGameActive.load() || !g_frameVisible.load())
        return;

    ID3D11Device* dev = nullptr;
    if (FAILED(sc->GetDevice(__uuidof(ID3D11Device), reinterpret_cast<void**>(&dev))) || !dev)
        return;
    ID3D11Texture2D* back = nullptr;
    if (FAILED(sc->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&back))) || !back) {
        dev->Release();
        return;
    }
    ID3D11DeviceContext* ctx = nullptr;
    dev->GetImmediateContext(&ctx);
    D3D11_TEXTURE2D_DESC bd{};
    back->GetDesc(&bd);
    const PixelLayout layout = pixelLayoutFor(static_cast<std::uint32_t>(bd.Format));
    if (layout == PixelLayout::Unsupported || bd.SampleDesc.Count != 1 || !ctx) {
        if (!g_loggedFormat) {
            g_loggedFormat = true;
            log("In-game overlay: not drawn: the game's back buffer is format " + std::to_string(static_cast<int>(bd.Format)) +
                    " with " + std::to_string(bd.SampleDesc.Count) +
                    " samples (8-bit or 10-bit colour, 1 sample, is needed). The log has everything",
                true);
        }
        release(ctx);
        back->Release();
        dev->Release();
        return;
    }

    // A new device (the game made one again) or format: the texture is made again.
    if (dev != g_texDevice || bd.Format != g_texFormat) {
        release(g_tex);
        g_texDevice = dev;
        g_texFormat = bd.Format;
        g_texVersion = ~0u;
    }
    const unsigned version = g_frameVersion.load();
    if (version != g_texVersion) {
        std::unique_lock<std::mutex> lock(g_frameLock, std::try_to_lock); // never wait in the game's frame
        if (lock.owns_lock() && g_frameW > 0 && g_frameH > 0) {
            if (!g_tex || g_texW != g_frameW || g_texH != g_frameH) {
                release(g_tex);
                D3D11_TEXTURE2D_DESC td{};
                td.Width = static_cast<UINT>(g_frameW);
                td.Height = static_cast<UINT>(g_frameH);
                td.MipLevels = 1;
                td.ArraySize = 1;
                td.Format = bd.Format;
                td.SampleDesc.Count = 1;
                td.Usage = D3D11_USAGE_DEFAULT;
                if (FAILED(dev->CreateTexture2D(&td, nullptr, &g_tex)) && !g_loggedTexture) {
                    g_loggedTexture = true;
                    log("In-game overlay: not drawn: its texture could not be made", true);
                }
                g_texW = g_frameW;
                g_texH = g_frameH;
            }
            if (g_tex) {
                g_converted.resize(g_framePixels.size());
                for (size_t i = 0; i < g_framePixels.size(); ++i)
                    g_converted[i] = convertPixel(g_framePixels[i], layout);
                ctx->UpdateSubresource(g_tex, 0, nullptr, g_converted.data(), static_cast<UINT>(g_texW) * 4, 0);
                g_texVersion = version;
            }
        }
    }

    if (g_tex && g_texVersion != ~0u) {
        const auto [x, y] = placeBox(g_cfg.position, static_cast<int>(bd.Width), static_cast<int>(bd.Height), g_texW,
                                     g_texH, g_cfg.margin);
        const int w = std::min(g_texW, static_cast<int>(bd.Width) - x);
        const int h = std::min(g_texH, static_cast<int>(bd.Height) - y);
        if (w > 0 && h > 0) {
            const D3D11_BOX box{0, 0, 0, static_cast<UINT>(w), static_cast<UINT>(h), 1};
            ctx->CopySubresourceRegion(back, 0, static_cast<UINT>(x), static_cast<UINT>(y), 0, g_tex, 0, &box);
            if (!g_loggedDrawn) {
                g_loggedDrawn = true;
                log("In-game overlay: drawn in the game's picture (" + std::to_string(bd.Width) + "x" +
                        std::to_string(bd.Height) + ", back buffer format " + std::to_string(static_cast<int>(bd.Format)) + ")",
                    true);
            }
        }
    }
    ctx->Release();
    back->Release();
    dev->Release();
}

HRESULT STDMETHODCALLTYPE onPresent(IDXGISwapChain* sc, UINT sync, UINT flags)
{
    void* previous = sc ? g_presents.find(*reinterpret_cast<void**>(sc)) : nullptr;
    if (!previous) // a swap chain whose v-table was copied from a wrapped one: the first wrapped Present
        previous = g_presents.entries[0].previous;
    if (sc && !(flags & DXGI_PRESENT_TEST) && !g_stop.load(std::memory_order_relaxed)) {
        try {
            drawInGame(sc);
        } catch (...) {
        }
    }
    return reinterpret_cast<Present_t>(previous)(sc, sync, flags);
}

// Wraps Present in this swap chain's v-table (once per v-table).
void wrapPresent(IDXGISwapChain* sc, const char* how)
{
    if (!sc)
        return;
    std::lock_guard<std::mutex> lock(g_hookLock);
    void** vtable = *reinterpret_cast<void***>(sc);
    void** slot = &vtable[8]; // IUnknown (3), IDXGIObject (4), IDXGIDeviceSubObject (1), then Present
    if (*slot == reinterpret_cast<void*>(&onPresent) || g_presents.find(vtable))
        return;
    DWORD old = 0;
    if (!VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &old)) {
        log(std::string("In-game overlay: Present could not be wrapped (") + how + ")", true);
        return;
    }
    void* previous = *slot;
    if (g_presents.add(vtable, previous)) {
        *slot = reinterpret_cast<void*>(&onPresent);
        g_wrapped.push_back({slot, reinterpret_cast<void*>(&onPresent), previous});
        g_presentHooked.store(true);
        log(std::string("In-game overlay: ready, the swap chain's Present is wrapped (") + how + ")", true);
    }
    VirtualProtect(slot, sizeof(void*), old, &old);
}

HRESULT WINAPI onCreateDevice(IDXGIAdapter* adapter, D3D_DRIVER_TYPE type, HMODULE software, UINT flags,
                              const D3D_FEATURE_LEVEL* levels, UINT levelCount, UINT sdk,
                              const DXGI_SWAP_CHAIN_DESC* desc, IDXGISwapChain** swapChain, ID3D11Device** device,
                              D3D_FEATURE_LEVEL* level, ID3D11DeviceContext** context)
{
    const HRESULT hr = g_prevCreateDevice(adapter, type, software, flags, levels, levelCount, sdk, desc, swapChain,
                                          device, level, context);
    const DWORD err = GetLastError();
    try {
        if (SUCCEEDED(hr) && swapChain && *swapChain)
            wrapPresent(*swapChain, "the game's swap chain, as it was made");
    } catch (...) {
    }
    SetLastError(err);
    return hr;
}

// When the game has no D3D11CreateDeviceAndSwapChain import to wrap: a small swap chain of our own, on a
// hidden window, made with the d3d11.dll the game already loaded (so a d3d11.dll from ENB or ReShade is
// the one used); its v-table is the one the game's swap chain uses.
void wrapPresentFromOwnSwapChain()
{
    const HMODULE d3d = GetModuleHandleW(L"d3d11.dll");
    if (!d3d) {
        log("In-game overlay: d3d11.dll is not loaded: nothing to draw with", true);
        return;
    }
    const auto create =
        reinterpret_cast<CreateDeviceAndSwapChain_t>(reinterpret_cast<void*>(GetProcAddress(d3d, "D3D11CreateDeviceAndSwapChain")));
    if (!create)
        return;
    const HWND w = CreateWindowExW(0, L"STATIC", L"", WS_POPUP, 0, 0, 8, 8, nullptr, nullptr, g_module, nullptr);
    if (!w)
        return;
    DXGI_SWAP_CHAIN_DESC d{};
    d.BufferCount = 1;
    d.BufferDesc.Width = 8;
    d.BufferDesc.Height = 8;
    d.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    d.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    d.OutputWindow = w;
    d.SampleDesc.Count = 1;
    d.Windowed = TRUE;
    d.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
    IDXGISwapChain* sc = nullptr;
    ID3D11Device* dev = nullptr;
    ID3D11DeviceContext* ctx = nullptr;
    if (SUCCEEDED(create(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &d, &sc, &dev,
                         nullptr, &ctx)) &&
        sc)
        wrapPresent(sc, "found with a swap chain of its own");
    else
        log("In-game overlay: no swap chain could be made to find Present", true);
    release(ctx);
    release(sc);
    release(dev);
    DestroyWindow(w);
}

// The overlay thread's box, painted into a bitmap for the render thread.
void publishFrame(int width, int height)
{
    if (width <= 0 || height <= 0)
        return;
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = width;
    bi.bmiHeader.biHeight = -height; // top-down
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HDC screen = GetDC(nullptr);
    HDC mem = CreateCompatibleDC(screen);
    HBITMAP bmp = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    ReleaseDC(nullptr, screen);
    if (!mem || !bmp || !bits) {
        if (bmp)
            DeleteObject(bmp);
        if (mem)
            DeleteDC(mem);
        return;
    }
    HGDIOBJ old = SelectObject(mem, bmp);
    const RECT r{0, 0, width, height};
    paintOverlay(mem, r);
    GdiFlush();
    {
        std::lock_guard<std::mutex> lock(g_frameLock);
        const auto* px = static_cast<const std::uint32_t*>(bits);
        g_framePixels.assign(px, px + static_cast<size_t>(width) * static_cast<size_t>(height));
        g_frameW = width;
        g_frameH = height;
    }
    g_frameVersion.fetch_add(1);
    SelectObject(mem, old);
    DeleteObject(bmp);
    DeleteDC(mem);
}
