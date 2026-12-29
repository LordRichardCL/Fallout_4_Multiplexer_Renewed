// The memory readings (Memory=1, the default). Included by LoadMonitor.cpp (inside its anonymous namespace) when
// it is built with FO4MX_LOADMON_MEMORY.
//
// Everything is read from Windows, about once a second, from the watchdog thread; nothing is hooked and
// the game's own memory manager is not touched:
//   - the game process: committed memory (private bytes), working set, both peaks (GetProcessMemoryInfo),
//     handle count (GetProcessHandleCount);
//   - the system: free and total RAM, commit charge and its limit (GlobalMemoryStatusEx);
//   - video memory: the game's use of the graphics card's own memory against the budget Windows gives it
//     (IDXGIAdapter3::QueryVideoMemoryInfo, Windows 10 and later), from game data ready on.
// Each change in committed memory is put against the plugin or archive read in the last 3 s (MemoryTracker),
// so the log can say where memory grew. That is by time, not proof of what used it.

MemoryTracker g_mem;
std::mutex g_memTextLock;
std::string g_memOverlay; // the overlay's memory line
std::atomic<long long> g_commitNow{0};

// Video memory, through DXGI 1.4: the adapter with the most dedicated memory (the game's, on a PC with
// one graphics card; with two, the larger one is usually the one games use).
IDXGIAdapter3* g_adapter = nullptr;
long long g_adapterTriedAt = -100000;
bool g_adapterLogged = false;

void findAdapter(long long t)
{
    // Not while the game is still starting (it may be setting up its own DXGI then); video memory only
    // matters once the game data is loaded anyway.
    if (g_adapter || !g_dataReady.load() || t - g_adapterTriedAt < 10000)
        return;
    g_adapterTriedAt = t;
    const HMODULE dxgi = GetModuleHandleW(L"dxgi.dll"); // only once the game has loaded it
    if (!dxgi)
        return;
    using CreateFactory_t = HRESULT(WINAPI*)(REFIID, void**);
    const auto create = reinterpret_cast<CreateFactory_t>(reinterpret_cast<void*>(GetProcAddress(dxgi, "CreateDXGIFactory1")));
    if (!create)
        return;
    IDXGIFactory1* factory = nullptr;
    if (FAILED(create(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&factory))) || !factory)
        return;
    IDXGIAdapter1* best = nullptr;
    SIZE_T bestMemory = 0;
    std::wstring bestName;
    for (UINT i = 0;; ++i) {
        IDXGIAdapter1* a = nullptr;
        if (factory->EnumAdapters1(i, &a) == DXGI_ERROR_NOT_FOUND || !a)
            break;
        DXGI_ADAPTER_DESC1 d{};
        if (SUCCEEDED(a->GetDesc1(&d)) && !(d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) && d.DedicatedVideoMemory > bestMemory) {
            if (best)
                best->Release();
            best = a;
            bestMemory = d.DedicatedVideoMemory;
            bestName = d.Description;
            continue;
        }
        a->Release();
    }
    factory->Release();
    if (!best)
        return;
    if (FAILED(best->QueryInterface(__uuidof(IDXGIAdapter3), reinterpret_cast<void**>(&g_adapter))))
        g_adapter = nullptr;
    best->Release();
    if (!g_adapterLogged) {
        g_adapterLogged = true;
        log(g_adapter ? "Memory: video memory is read from " + utf8(bestName) + " (" + gigabytes(bestMemory) + " dedicated)"
                      : "Memory: video memory can't be read on this Windows version (DXGI 1.4 is needed)");
    }
}

bool readMemory(MemorySample& m, long long t)
{
    PROCESS_MEMORY_COUNTERS_EX pc{};
    pc.cb = sizeof(pc);
    if (!K32GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pc), sizeof(pc)))
        return false;
    m.commit = pc.PrivateUsage;
    m.peakCommit = pc.PeakPagefileUsage; // the peak of the private commit (the page-file-backed part)
    m.workingSet = pc.WorkingSetSize;
    m.peakWorkingSet = pc.PeakWorkingSetSize;
    DWORD handles = 0;
    if (GetProcessHandleCount(GetCurrentProcess(), &handles))
        m.handles = handles;
    MEMORYSTATUSEX ms{};
    ms.dwLength = sizeof(ms);
    if (GlobalMemoryStatusEx(&ms)) {
        m.ramFree = ms.ullAvailPhys;
        m.ramTotal = ms.ullTotalPhys;
        m.commitLimit = ms.ullTotalPageFile; // the commit limit: RAM plus page files
        m.commitUsed = ms.ullTotalPageFile - std::min(ms.ullAvailPageFile, ms.ullTotalPageFile);
    }
    findAdapter(t);
    if (g_adapter) {
        DXGI_QUERY_VIDEO_MEMORY_INFO v{};
        if (SUCCEEDED(g_adapter->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &v))) {
            m.vramUsed = v.CurrentUsage;
            m.vramBudget = v.Budget;
        }
    }
    return true;
}

// Once a second, from the watchdog thread.
void memoryTick(long long t, const Snapshot& s)
{
    MemorySample m;
    if (!readMemory(m, t))
        return;
    // The plugin or archive read in the last 3 s, if any.
    const TrackedFile* f = g_lastBulk.load(std::memory_order_relaxed);
    const bool recent = f && t - g_lastBulkAt.load(std::memory_order_relaxed) <= 3000;
    for (const auto& w : g_mem.sample(m, t, recent ? f->name : std::string(), s.stage))
        log(w, true);
    g_commitNow.store(static_cast<long long>(m.commit));
    std::lock_guard<std::mutex> lock(g_memTextLock);
    g_memOverlay = memoryOverlayLine(m);
}

std::string memoryOverlayText()
{
    std::lock_guard<std::mutex> lock(g_memTextLock);
    return g_memOverlay;
}

MemorySample g_memLogged; // the last one that stays in the log, and when (the watchdog's and F4SE's threads)
long long g_memLoggedAt = -100000;
std::mutex g_memLoggedLock;

// With each read summary (often), or as a stage begins. In a compact log a reading that says little new takes the
// place of the one before.
void logMemoryNow(bool often = false)
{
    MemorySample m;
    if (!g_mem.last(m))
        return;
    std::lock_guard<std::mutex> lock(g_memLoggedLock);
    const long long t = now();
    if (often && g_cfg.compact && !memoryWorthALine(g_memLogged, m, t - g_memLoggedAt)) {
        write(memoryLine(m), false, LogAs::Status);
        return;
    }
    g_memLogged = m;
    g_memLoggedAt = t;
    log(memoryLine(m));
}

// A stage began (milestone): memory is counted from here for it.
void memoryAtStage(const std::string& stageName)
{
    g_mem.stage(stageName);
    logMemoryNow();
}

// At game data ready, the main menu and a loaded save: where memory grew, and by stage, since the last
// report (the stage's own Memory line is just above).
void memoryReport()
{
    const std::string growth = growthLine(g_mem.top(15, 16ll * 1024 * 1024));
    if (!growth.empty())
        log(growth);
    const std::string st = stagesLine(g_mem.stages());
    if (!st.empty())
        log(st, true);
    g_mem.mark();
}
