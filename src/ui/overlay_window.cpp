#include "ui/overlay_window.hpp"
#include "platform/win_helpers.hpp"

#include <cstdio>

namespace ironsight::ui {

OverlayWindow::~OverlayWindow() {
    destroy();
}

bool OverlayWindow::create(HINSTANCE hinst) {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = wnd_proc;
    wc.hInstance = hinst;
    wc.lpszClassName = L"IronSightOverlayWnd";
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    RegisterClassExW(&wc);

    hwnd_ = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_LAYERED,
        L"IronSightOverlayWnd", L"IronSight HUD",
        WS_POPUP,
        24, 24, 240, 152,
        nullptr, nullptr, hinst, this);
    if (!hwnd_) return false;
    SetLayeredWindowAttributes(hwnd_, 0, 224, LWA_ALPHA);
    return true;
}

void OverlayWindow::destroy() {
    if (hwnd_) {
        DestroyWindow(hwnd_);
        hwnd_ = nullptr;
    }
    visible_ = false;
}

void OverlayWindow::set_visible(bool visible) {
    visible_ = visible;
    if (hwnd_) {
        ShowWindow(hwnd_, visible ? SW_SHOWNOACTIVATE : SW_HIDE);
        if (visible) InvalidateRect(hwnd_, nullptr, FALSE);
    }
}

void OverlayWindow::update(const FullSystemState& st, bool fahrenheit) {
    fps_ = st.gaming.current_fps;
    char b[96];
    std::snprintf(b, sizeof(b), "FPS   %5.1f  (1%% %.0f)", st.gaming.current_fps, st.gaming.low_1pct_fps);
    lines_[0] = b;
    std::snprintf(b, sizeof(b), "FT    %5.2f ms  P99 %.1f", st.gaming.current_frametime_ms, st.gaming.p99_frametime_ms);
    lines_[1] = b;
    std::snprintf(b, sizeof(b), "CPU   %5.1f%%  %.0f MHz", st.cpu.package_load_percent, st.cpu.effective_clock_mhz);
    lines_[2] = b;
    if (!st.gpus.empty()) {
        const auto& g = st.gpus[0];
        double gt = fahrenheit ? (g.temp_c * 9.0 / 5.0 + 32.0) : g.temp_c;
        const char* tu = fahrenheit ? "F" : "C";
        if (g.temp_valid && g.power_valid) {
            std::snprintf(b, sizeof(b), "GPU   %5.1f%%  %.0f%s  %.0fW", g.gpu_util_percent, gt, tu, g.power_w);
        } else {
            std::snprintf(b, sizeof(b), "GPU   %5.1f%%  VRAM %lluM", g.gpu_util_percent, static_cast<unsigned long long>(g.dedicated_vram_used_mb));
        }
        lines_[3] = b;
        std::snprintf(b, sizeof(b), "VRAM  %llu / %llu MB", static_cast<unsigned long long>(g.dedicated_vram_used_mb),
                      static_cast<unsigned long long>(g.dedicated_vram_total_mb));
        lines_[4] = b;
    } else {
        lines_[3] = "GPU   N/A";
        lines_[4] = "VRAM  N/A";
    }
    double ram_used = static_cast<double>(st.memory.used_physical_bytes) / (1024.0 * 1024.0 * 1024.0);
    double ram_tot = static_cast<double>(st.memory.total_physical_bytes) / (1024.0 * 1024.0 * 1024.0);
    std::snprintf(b, sizeof(b), "RAM   %.1f / %.0f GB (%.0f%%)", ram_used, ram_tot, st.memory.load_percent);
    lines_[5] = b;

    if (visible_ && hwnd_) InvalidateRect(hwnd_, nullptr, FALSE);
}

LRESULT CALLBACK OverlayWindow::wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    OverlayWindow* self = reinterpret_cast<OverlayWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        self = static_cast<OverlayWindow*>(cs->lpCreateParams);
        self->hwnd_ = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    if (!self) return DefWindowProcW(hwnd, msg, wp, lp);

    switch (msg) {
        case WM_NCHITTEST:
            return HTCAPTION; /* Drag overlay smoothly anywhere */
        case WM_PAINT:
            self->paint();
            return 0;
        case WM_ERASEBKGND:
            return 1;
        default:
            return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

void OverlayWindow::paint() {
    PAINTSTRUCT ps{};
    HDC hdc = BeginPaint(hwnd_, &ps);
    RECT rc{};
    GetClientRect(hwnd_, &rc);

    HBRUSH bg = CreateSolidBrush(RGB(11, 15, 20));
    FillRect(hdc, &rc, bg);
    DeleteObject(bg);

    HPEN pen = CreatePen(PS_SOLID, 1, RGB(59, 130, 246));
    HGDIOBJ old_pen = SelectObject(hdc, pen);
    HGDIOBJ old_br = SelectObject(hdc, GetStockObject(NULL_BRUSH));
    Rectangle(hdc, 0, 0, rc.right, rc.bottom);
    SelectObject(hdc, old_br);
    SelectObject(hdc, old_pen);
    DeleteObject(pen);

    SetBkMode(hdc, TRANSPARENT);
    HFONT hdr_font = CreateFontW(14, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                 0, 0, CLEARTYPE_QUALITY, FIXED_PITCH, L"Consolas");
    HFONT body_font = CreateFontW(14, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                  0, 0, CLEARTYPE_QUALITY, FIXED_PITCH, L"Consolas");

    HGDIOBJ old_f = SelectObject(hdc, hdr_font);
    SetTextColor(hdc, RGB(59, 130, 246));
    TextOutW(hdc, 10, 8, L"IRONSIGHT HUD", 13);

    SelectObject(hdc, body_font);
    COLORREF cols[6] = {
        RGB(16, 185, 129), RGB(148, 163, 184), RGB(96, 165, 250),
        RGB(245, 158, 11), RGB(168, 85, 247), RGB(6, 182, 212)
    };
    for (int i = 0; i < 6; ++i) {
        SetTextColor(hdc, cols[i]);
        std::wstring w = win::utf8_to_wide(lines_[i]);
        TextOutW(hdc, 10, 28 + i * 19, w.c_str(), static_cast<int>(w.size()));
    }

    SelectObject(hdc, old_f);
    DeleteObject(hdr_font);
    DeleteObject(body_font);
    EndPaint(hwnd_, &ps);
}

} // namespace ironsight::ui
