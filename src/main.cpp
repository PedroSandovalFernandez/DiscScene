// Standalone host: a plain Win32 window that drives the plugin's JewelVisualization.
#include "Visualization.h"
#include "AudioCapture.h"
#include <dwmapi.h>
#include <windowsx.h>

HINSTANCE g_hInstance = nullptr;

namespace {
miau::JewelVisualization* g_vis = nullptr;
bool g_borderless = false;
bool g_topmost = false;
bool g_trackingMouse = false;
constexpr UINT_PTR kSaveWindowPlacement = 1;
enum { kMenuTopmost = 1, kMenuBorderless, kMenuExit, kMenuLyrics };
std::filesystem::path ConfigPath() {
    const auto folder = miau::ModuleDirectory();
    const auto config = folder / L"DiscScene.ini";
    if (!std::filesystem::exists(config))
        CopyFileW((folder / L"Visualizer.ini").c_str(), config.c_str(), TRUE);
    return config;
}

void SaveWindowPlacement(HWND hwnd) {
    WINDOWPLACEMENT placement{sizeof(placement)};
    if (!GetWindowPlacement(hwnd, &placement)) return;
    const RECT& r = placement.rcNormalPosition;
    if (r.right <= r.left || r.bottom <= r.top) return;
    const bool maximized = placement.showCmd == SW_SHOWMAXIMIZED ||
        (placement.flags & WPF_RESTORETOMAXIMIZED);
    const auto saved = std::to_wstring(r.left) + L" " + std::to_wstring(r.top) + L" " +
        std::to_wstring(r.right) + L" " + std::to_wstring(r.bottom) + L" " + std::to_wstring(maximized);
    WritePrivateProfileStringW(L"StandaloneWindow", L"Placement", saved.c_str(), ConfigPath().c_str());
}

void SetBorderless(HWND hwnd, bool on) {
    g_borderless = on;
    LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
    style = on ? (style & ~WS_OVERLAPPEDWINDOW) | WS_POPUP | WS_THICKFRAME : (style & ~(WS_POPUP | WS_THICKFRAME)) | WS_OVERLAPPEDWINDOW;
    SetWindowLongPtrW(hwnd, GWL_STYLE, style);
    SetWindowPos(hwnd, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED);
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_WINDOWPOSCHANGED: {
        const auto* position = reinterpret_cast<const WINDOWPOS*>(lp);
        constexpr UINT unchanged = SWP_NOMOVE | SWP_NOSIZE;
        if (g_vis && IsWindowVisible(hwnd) && !IsIconic(hwnd) && (position->flags & unchanged) != unchanged)
            SetTimer(hwnd, kSaveWindowPlacement, 250, nullptr);
        break; // Default handling dispatches WM_SIZE and WM_MOVE.
    }
    case WM_EXITSIZEMOVE:
        KillTimer(hwnd, kSaveWindowPlacement);
        SaveWindowPlacement(hwnd);
        return 0;
    case WM_TIMER:
        if (wp == kSaveWindowPlacement) {
            KillTimer(hwnd, kSaveWindowPlacement);
            if (!IsIconic(hwnd)) SaveWindowPlacement(hwnd);
            return 0;
        }
        break;
    case WM_SIZE:
        if (g_vis && LOWORD(lp) && HIWORD(lp)) g_vis->Resize(LOWORD(lp), HIWORD(lp));
        return 0;
    case WM_MOUSEMOVE:
        if (!g_trackingMouse) { // ask for WM_MOUSELEAVE so the toolbar can hide
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
            g_trackingMouse = TrackMouseEvent(&tme) != FALSE;
        }
        // While captured the pointer may leave the client area: clamp so a drag keeps working.
        if (g_vis) g_vis->Pointer(std::max(0, GET_X_LPARAM(lp)), std::max(0, GET_Y_LPARAM(lp)));
        return 0;
    case WM_MOUSELEAVE:
        g_trackingMouse = false;
        if (g_vis && GetCapture() != hwnd) g_vis->Pointer(-1, -1);
        return 0;
    case WM_LBUTTONDOWN:
        SetCapture(hwnd); // keep receiving moves while dragging outside the window
        if (g_vis) g_vis->PointerDown(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
        return 0;
    case WM_LBUTTONUP:
        if (g_vis) g_vis->PointerUp(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
        ReleaseCapture();
        return 0;
    case WM_CAPTURECHANGED:
        if (g_vis) g_vis->CancelPointer();
        return 0;
    case WM_SETCURSOR:
        if (LOWORD(lp) == HTCLIENT && g_vis) {
            POINT pt{};
            GetCursorPos(&pt);
            ScreenToClient(hwnd, &pt);
            const bool interactive = g_vis->HitTest(pt.x, pt.y) != miau::JewelVisualization::Hit::None;
            SetCursor(LoadCursorW(nullptr, interactive ? IDC_HAND : IDC_ARROW));
            return TRUE;
        }
        break;
    case WM_NCHITTEST: {
        // Borderless: Ctrl+drag moves the window; edges still resize via WS_THICKFRAME.
        const LRESULT hit = DefWindowProcW(hwnd, msg, wp, lp);
        if (g_borderless && hit == HTCLIENT && (GetKeyState(VK_CONTROL) & 0x8000)) return HTCAPTION;
        return hit;
    }
    case WM_RBUTTONUP: {
        HMENU menu = CreatePopupMenu();
        AppendMenuW(menu, MF_STRING | (g_topmost ? MF_CHECKED : 0), kMenuTopmost, miau::Tr(L"Siempre encima"));
        AppendMenuW(menu, MF_STRING | (g_borderless ? MF_CHECKED : 0), kMenuBorderless, miau::Tr(L"Sin bordes (Ctrl+arrastrar para mover)"));
        AppendMenuW(menu, MF_STRING | (g_vis && g_vis->LyricsEnabled() ? MF_CHECKED : 0), kMenuLyrics, miau::Tr(L"Mostrar letra"));
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING, kMenuExit, miau::Tr(L"Salir"));
        POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        ClientToScreen(hwnd, &pt);
        const int cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, hwnd, nullptr);
        DestroyMenu(menu);
        if (cmd == kMenuTopmost) {
            g_topmost = !g_topmost;
            SetWindowPos(hwnd, g_topmost ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
        } else if (cmd == kMenuBorderless) SetBorderless(hwnd, !g_borderless);
        else if (cmd == kMenuLyrics && g_vis) {
            g_vis->SetLyricsEnabled(!g_vis->LyricsEnabled());
        }
        else if (cmd == kMenuExit) DestroyWindow(hwnd);
        return 0;
    }
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: ValidateRect(hwnd, nullptr); return 0;
    case WM_DESTROY: {
        KillTimer(hwnd, kSaveWindowPlacement);
        SaveWindowPlacement(hwnd);
        PostQuitMessage(0);
        return 0;
    }
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}
} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int show) {
    g_hInstance = instance;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    Gdiplus::GdiplusStartupInput gdiInput;
    ULONG_PTR gdiToken = 0;
    Gdiplus::GdiplusStartup(&gdiToken, &gdiInput, nullptr);

    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = WndProc;
    wc.hInstance = instance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    wc.lpszClassName = L"DiscScene";
    RegisterClassExW(&wc);
    HWND hwnd = CreateWindowExW(0, wc.lpszClassName, L"DiscScene", WS_OVERLAPPEDWINDOW,
        CW_USEDEFAULT, CW_USEDEFAULT, 960, 720, nullptr, nullptr, instance, nullptr);
    if (!hwnd) return 1;

    auto config = std::make_shared<miau::ConfigStore>(ConfigPath());
    miau::SetLanguage(config->Snapshot().language);
    g_vis = new miau::JewelVisualization(nullptr, config);
    RECT rc{};
    GetClientRect(hwnd, &rc);
    g_vis->Initialize(std::max<LONG>(1, rc.right), std::max<LONG>(1, rc.bottom));
    wchar_t savedPlacement[128]{};
    GetPrivateProfileStringW(L"StandaloneWindow", L"Placement", L"", savedPlacement,
        static_cast<DWORD>(std::size(savedPlacement)), ConfigPath().c_str());
    WINDOWPLACEMENT placement{sizeof(placement)};
    RECT& savedRect = placement.rcNormalPosition;
    int maximized = 0;
    placement.showCmd = SW_SHOWNORMAL;
    if (swscanf_s(savedPlacement, L"%ld %ld %ld %ld %d", &savedRect.left, &savedRect.top,
            &savedRect.right, &savedRect.bottom, &maximized) == 5 &&
        savedRect.right > savedRect.left && savedRect.bottom > savedRect.top &&
        SetWindowPlacement(hwnd, &placement)) {
        if (maximized == 1) ShowWindow(hwnd, SW_SHOWMAXIMIZED);
    } else {
        ShowWindow(hwnd, show);
    }

    TAIMPVisualData silence{}; // while minimized
    TAIMPVisualData sound{};
    miau::AudioCapture audio;
    MSG msg{};
    bool fastMonitor = false;
    for (;;) {
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) goto done;
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (IsIconic(hwnd)) {
            g_vis->Draw(nullptr, &silence);
            MsgWaitForMultipleObjects(0, nullptr, FALSE, 100, QS_ALLINPUT);
            continue;
        }
        if (HDC dc = GetDC(hwnd)) {
            // Draw into a back buffer like AIMP does: the renderer paints the 3D frame
            // and then GDI overlays, which flicker if they hit the window directly.
            RECT client{};
            GetClientRect(hwnd, &client);
            const int w = std::max<LONG>(1, client.right), h = std::max<LONG>(1, client.bottom);
            static HDC memDc = CreateCompatibleDC(dc);
            static HBITMAP bitmap = nullptr;
            static int bw = 0, bh = 0;
            if (w != bw || h != bh) {
                if (bitmap) DeleteObject(bitmap);
                bitmap = CreateCompatibleBitmap(dc, w, h);
                SelectObject(memDc, bitmap);
                bw = w; bh = h;
            }
            const auto started = std::chrono::steady_clock::now();
            audio.Snapshot(sound);
            g_vis->Draw(reinterpret_cast<HCANVAS>(memDc), &sound);
            const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started).count();
            if (ms > 50) { // diagnostics for hitches while artwork downloads/applies
                static miau::Logger slow{miau::ModuleDirectory() / L"slow_frames.log"};
                slow.Line(L"Slow frame: " + std::to_wstring(ms) + L" ms");
            }
            BitBlt(dc, 0, 0, w, h, memDc, 0, 0, SRCCOPY);
            fastMonitor = GetDeviceCaps(dc, VREFRESH) >= 90;
            ReleaseDC(hwnd, dc);
        }
        if (FAILED(DwmFlush())) Sleep(16); // pace to the monitor refresh
        // 90 Hz and up: draw every second refresh (even cadence, half the cost), except mid-drag.
        else if (fastMonitor && GetCapture() != hwnd) DwmFlush();
    }
done:
    g_vis->Finalize();
    g_vis->Release();
    g_vis = nullptr;
    Gdiplus::GdiplusShutdown(gdiToken);
    CoUninitialize();
    return int(msg.wParam);
}
