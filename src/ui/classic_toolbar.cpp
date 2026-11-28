#include "ui/classic_toolbar.hpp"

#include <objidl.h>
#include <gdiplus.h>
#include <vector>

namespace ironsight::ui {

namespace {

enum class TbIcon {
    Summary,
    Sensors,
    Processes,
    Bench,
    Health,
    SaveReport,
    Reset,
    Hud,
    Refresh
};

struct TbButton {
    TbIcon icon;
    const wchar_t* label;
    int cmd_id;
    bool sep_before;
    RECT rect;
};

struct TbState {
    HWND parent = nullptr;
    int hover = -1;
    int pressed = -1;
    int active_cmd = IDM_VIEW_SENSORS;
    bool hud_on = false;
    bool tracking = false;
    std::vector<TbButton> buttons;
};

void draw_round_box(Gdiplus::Graphics& g, float x, float y, float w, float h, float r,
                    const Gdiplus::Brush* fill, const Gdiplus::Pen* stroke) {
    Gdiplus::GraphicsPath p;
    float d = r * 2.0f;
    p.AddArc(x, y, d, d, 180.0f, 90.0f);
    p.AddArc(x + w - d, y, d, d, 270.0f, 90.0f);
    p.AddArc(x + w - d, y + h - d, d, d, 0.0f, 90.0f);
    p.AddArc(x, y + h - d, d, d, 90.0f, 90.0f);
    p.CloseFigure();
    if (fill) g.FillPath(fill, &p);
    if (stroke) g.DrawPath(stroke, &p);
}

void draw_tb_icon(Gdiplus::Graphics& g, TbIcon icon, float cx, float cy) {
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    float x = cx - 14.0f;
    float y = cy - 14.0f;

    switch (icon) {
        case TbIcon::Summary: {
            /* Classic blue microchip / motherboard icon */
            Gdiplus::SolidBrush fill(Gdiplus::Color(255, 37, 99, 235));
            Gdiplus::Pen border(Gdiplus::Color(255, 30, 58, 138), 1.6f);
            Gdiplus::Pen pins(Gdiplus::Color(255, 100, 116, 139), 1.8f);
            for (int i = 0; i < 3; ++i) {
                float o = 8.0f + i * 6.0f;
                g.DrawLine(&pins, x + o, y + 1, x + o, y + 5);
                g.DrawLine(&pins, x + o, y + 23, x + o, y + 27);
                g.DrawLine(&pins, x + 1, y + o, x + 5, y + o);
                g.DrawLine(&pins, x + 23, y + o, x + 27, y + o);
            }
            draw_round_box(g, x + 5, y + 5, 18, 18, 3.0f, &fill, &border);
            Gdiplus::SolidBrush inner(Gdiplus::Color(255, 191, 219, 254));
            g.FillRectangle(&inner, x + 10.0f, y + 10.0f, 8.0f, 8.0f);
            break;
        }
        case TbIcon::Sensors: {
            /* Classic thermometer / gauge meter icon */
            Gdiplus::SolidBrush bg(Gdiplus::Color(255, 254, 243, 199));
            Gdiplus::Pen ring(Gdiplus::Color(255, 217, 119, 6), 2.0f);
            g.FillEllipse(&bg, x + 2.0f, y + 2.0f, 24.0f, 24.0f);
            g.DrawEllipse(&ring, x + 2.0f, y + 2.0f, 24.0f, 24.0f);
            Gdiplus::Pen needle(Gdiplus::Color(255, 220, 38, 38), 2.2f);
            g.DrawLine(&needle, cx, cy + 2, cx + 7, cy - 6);
            Gdiplus::SolidBrush hub(Gdiplus::Color(255, 51, 65, 85));
            g.FillEllipse(&hub, cx - 2.5f, cy - 0.5f, 5.0f, 5.0f);
            break;
        }
        case TbIcon::Processes: {
            /* Classic activity waveform / task manager green pulse */
            Gdiplus::SolidBrush bg(Gdiplus::Color(255, 20, 83, 45));
            Gdiplus::Pen bd(Gdiplus::Color(255, 22, 101, 52), 1.5f);
            draw_round_box(g, x + 2, y + 4, 24, 20, 3.0f, &bg, &bd);
            Gdiplus::Pen wave(Gdiplus::Color(255, 74, 222, 128), 2.0f);
            Gdiplus::PointF pts[6] = {
                {x + 4, y + 15}, {x + 9, y + 15}, {x + 12, y + 8},
                {x + 16, y + 20}, {x + 19, y + 13}, {x + 24, y + 13}
            };
            g.DrawLines(&wave, pts, 6);
            break;
        }
        case TbIcon::Bench: {
            /* Classic stopwatch / speed benchmark icon */
            Gdiplus::SolidBrush bg(Gdiplus::Color(255, 237, 233, 254));
            Gdiplus::Pen ring(Gdiplus::Color(255, 124, 58, 237), 2.0f);
            g.DrawLine(&ring, cx - 4, y + 2, cx + 4, y + 2);
            g.DrawLine(&ring, cx, y + 2, cx, y + 5);
            g.FillEllipse(&bg, x + 3.0f, y + 5.0f, 22.0f, 22.0f);
            g.DrawEllipse(&ring, x + 3.0f, y + 5.0f, 22.0f, 22.0f);
            Gdiplus::Pen hand(Gdiplus::Color(255, 109, 40, 217), 2.0f);
            g.DrawLine(&hand, cx, y + 16, cx + 5, y + 11);
            g.DrawLine(&hand, cx, y + 16, cx, y + 10);
            break;
        }
        case TbIcon::Health: {
            /* Classic green shield check icon */
            Gdiplus::PointF shield[5] = {
                {cx, y + 2}, {x + 24, y + 6}, {x + 22, y + 19}, {cx, y + 26}, {x + 6, y + 19}
            };
            Gdiplus::PointF shield6[6] = {
                {cx, y + 2}, {x + 24, y + 6}, {x + 22, y + 19}, {cx, y + 26}, {x + 6, y + 19}, {x + 4, y + 6}
            };
            (void)shield;
            Gdiplus::SolidBrush fill(Gdiplus::Color(255, 22, 163, 74));
            Gdiplus::Pen bd(Gdiplus::Color(255, 21, 128, 61), 1.4f);
            g.FillPolygon(&fill, shield6, 6);
            g.DrawPolygon(&bd, shield6, 6);
            Gdiplus::Pen chk(Gdiplus::Color(255, 255, 255, 255), 2.2f);
            g.DrawLine(&chk, x + 9, y + 14, x + 13, y + 18);
            g.DrawLine(&chk, x + 13, y + 18, x + 19, y + 10);
            break;
        }
        case TbIcon::SaveReport: {
            /* Classic document / report export icon */
            Gdiplus::SolidBrush pg(Gdiplus::Color(255, 248, 250, 252));
            Gdiplus::Pen bd(Gdiplus::Color(255, 71, 85, 105), 1.6f);
            draw_round_box(g, x + 5, y + 2, 18, 24, 2.0f, &pg, &bd);
            Gdiplus::Pen ln(Gdiplus::Color(255, 37, 99, 235), 1.8f);
            g.DrawLine(&ln, x + 9, y + 9, x + 19, y + 9);
            g.DrawLine(&ln, x + 9, y + 14, x + 19, y + 14);
            g.DrawLine(&ln, x + 9, y + 19, x + 15, y + 19);
            break;
        }
        case TbIcon::Reset: {
            /* Classic circular reset arrow */
            Gdiplus::Pen arc(Gdiplus::Color(255, 234, 88, 12), 2.4f);
            g.DrawArc(&arc, x + 4.0f, y + 4.0f, 20.0f, 20.0f, 35.0f, 285.0f);
            Gdiplus::SolidBrush tip(Gdiplus::Color(255, 234, 88, 12));
            Gdiplus::PointF tri[3] = {{x + 21, y + 4}, {x + 24, y + 12}, {x + 15, y + 10}};
            g.FillPolygon(&tip, tri, 3);
            break;
        }
        case TbIcon::Hud: {
            /* Classic overlay monitor screen icon */
            Gdiplus::SolidBrush scr(Gdiplus::Color(255, 15, 23, 42));
            Gdiplus::Pen bd(Gdiplus::Color(255, 2, 132, 199), 1.8f);
            draw_round_box(g, x + 2, y + 4, 24, 17, 2.5f, &scr, &bd);
            Gdiplus::SolidBrush hud(Gdiplus::Color(255, 56, 189, 248));
            g.FillRectangle(&hud, x + 5.0f, y + 7.0f, 8.0f, 6.0f);
            g.DrawLine(&bd, cx - 5, y + 24, cx + 5, y + 24);
            g.DrawLine(&bd, cx, y + 21, cx, y + 24);
            break;
        }
        case TbIcon::Refresh: {
            /* Classic blue refresh arrows */
            Gdiplus::Pen arc(Gdiplus::Color(255, 2, 132, 199), 2.4f);
            g.DrawArc(&arc, x + 4.0f, y + 4.0f, 20.0f, 20.0f, -40.0f, 260.0f);
            Gdiplus::SolidBrush tip(Gdiplus::Color(255, 2, 132, 199));
            Gdiplus::PointF tri[3] = {{x + 24, y + 8}, {x + 17, y + 10}, {x + 22, y + 15}};
            g.FillPolygon(&tip, tri, 3);
            break;
        }
    }
}

LRESULT CALLBACK ClassicToolbarProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* st = reinterpret_cast<TbState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    switch (msg) {
        case WM_CREATE: {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
            st = new TbState();
            st->parent = cs->hwndParent;
            st->buttons = {
                { TbIcon::Summary,    L"Summary",   IDM_VIEW_SUMMARY,   false, {} },
                { TbIcon::Sensors,    L"Sensors",   IDM_VIEW_SENSORS,   false, {} },
                { TbIcon::Processes,  L"Processes", IDM_VIEW_PROCESSES, false, {} },
                { TbIcon::Bench,      L"Benchmark", IDM_VIEW_BENCH,     false, {} },
                { TbIcon::Health,     L"Health",    IDM_VIEW_HEALTH,    false, {} },
                { TbIcon::SaveReport, L"Report",    IDM_FILE_SAVE_HTML, true,  {} },
                { TbIcon::Reset,      L"Reset",     IDM_SENS_RESET,     false, {} },
                { TbIcon::Hud,        L"HUD",       IDM_TOOL_HUD,       false, {} },
                { TbIcon::Refresh,    L"Refresh",   IDM_TOOL_REFRESH,   false, {} }
            };
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(st));
            return 0;
        }
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC hdc = BeginPaint(hwnd, &ps);
            RECT rc{};
            GetClientRect(hwnd, &rc);

            HDC mem = CreateCompatibleDC(hdc);
            HBITMAP bmp = CreateCompatibleBitmap(hdc, rc.right, rc.bottom);
            HGDIOBJ old = SelectObject(mem, bmp);

            {
                Gdiplus::Graphics g(mem);
                g.Clear(Gdiplus::Color(255, 255, 255, 255));
                Gdiplus::Pen bottom_ln(Gdiplus::Color(255, 217, 217, 217), 1.0f);
                g.DrawLine(&bottom_ln, 0.0f, static_cast<float>(rc.bottom - 1),
                           static_cast<float>(rc.right), static_cast<float>(rc.bottom - 1));

                Gdiplus::FontFamily ff(L"Segoe UI");
                Gdiplus::Font lbl_font(&ff, 8.75f, Gdiplus::FontStyleRegular, Gdiplus::UnitPoint);
                Gdiplus::SolidBrush txt_br(Gdiplus::Color(255, 24, 24, 24));
                Gdiplus::StringFormat sf;
                sf.SetAlignment(Gdiplus::StringAlignmentCenter);

                int x = 8;
                for (size_t i = 0; st && i < st->buttons.size(); ++i) {
                    auto& b = st->buttons[i];
                    if (b.sep_before) {
                        Gdiplus::Pen sep(Gdiplus::Color(255, 210, 210, 210), 1.0f);
                        g.DrawLine(&sep, static_cast<float>(x + 4), 8.0f,
                                   static_cast<float>(x + 4), static_cast<float>(rc.bottom - 10));
                        x += 12;
                    }
                    int bw = (wcslen(b.label) > 7) ? 74 : 64;
                    b.rect = {x, 4, x + bw, rc.bottom - 5};

                    bool is_selected = (b.cmd_id == st->active_cmd) || (b.cmd_id == IDM_TOOL_HUD && st->hud_on);
                    bool is_pressed = (static_cast<int>(i) == st->pressed);
                    bool is_hover = (static_cast<int>(i) == st->hover);

                    if (is_pressed || is_selected) {
                        Gdiplus::SolidBrush fill(Gdiplus::Color(255, 204, 228, 247));
                        Gdiplus::Pen pen(Gdiplus::Color(255, 0, 120, 215), 1.0f);
                        draw_round_box(g, static_cast<float>(b.rect.left), static_cast<float>(b.rect.top),
                                       static_cast<float>(bw), static_cast<float>(b.rect.bottom - b.rect.top),
                                       2.5f, &fill, &pen);
                    } else if (is_hover) {
                        Gdiplus::SolidBrush fill(Gdiplus::Color(255, 229, 243, 255));
                        Gdiplus::Pen pen(Gdiplus::Color(255, 153, 209, 255), 1.0f);
                        draw_round_box(g, static_cast<float>(b.rect.left), static_cast<float>(b.rect.top),
                                       static_cast<float>(bw), static_cast<float>(b.rect.bottom - b.rect.top),
                                       2.5f, &fill, &pen);
                    }

                    float cx = static_cast<float>(b.rect.left + bw / 2);
                    draw_tb_icon(g, b.icon, cx, 23.0f);
                    Gdiplus::RectF tr(static_cast<float>(b.rect.left), 40.0f, static_cast<float>(bw), 18.0f);
                    g.DrawString(b.label, -1, &lbl_font, tr, &sf, &txt_br);
                    x += bw + 3;
                }
            }

            BitBlt(hdc, 0, 0, rc.right, rc.bottom, mem, 0, 0, SRCCOPY);
            SelectObject(mem, old);
            DeleteObject(bmp);
            DeleteDC(mem);
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_ERASEBKGND:
            return 1;
        case WM_MOUSEMOVE: {
            if (!st) return 0;
            if (!st->tracking) {
                TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
                TrackMouseEvent(&tme);
                st->tracking = true;
            }
            POINT pt{static_cast<short>(LOWORD(lp)), static_cast<short>(HIWORD(lp))};
            int nh = -1;
            for (size_t i = 0; i < st->buttons.size(); ++i) {
                if (PtInRect(&st->buttons[i].rect, pt)) { nh = static_cast<int>(i); break; }
            }
            if (nh != st->hover) {
                st->hover = nh;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        }
        case WM_MOUSELEAVE: {
            if (st) {
                st->tracking = false;
                st->hover = -1;
                st->pressed = -1;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        }
        case WM_LBUTTONDOWN: {
            if (!st) return 0;
            POINT pt{static_cast<short>(LOWORD(lp)), static_cast<short>(HIWORD(lp))};
            st->pressed = -1;
            for (size_t i = 0; i < st->buttons.size(); ++i) {
                if (PtInRect(&st->buttons[i].rect, pt)) { st->pressed = static_cast<int>(i); break; }
            }
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        case WM_LBUTTONUP: {
            if (!st) return 0;
            POINT pt{static_cast<short>(LOWORD(lp)), static_cast<short>(HIWORD(lp))};
            int idx = st->pressed;
            st->pressed = -1;
            if (idx >= 0 && idx < static_cast<int>(st->buttons.size()) && PtInRect(&st->buttons[static_cast<size_t>(idx)].rect, pt)) {
                SendMessageW(st->parent, WM_COMMAND, MAKEWPARAM(st->buttons[static_cast<size_t>(idx)].cmd_id, 0), 0);
            }
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        case WM_DESTROY:
            delete st;
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
            return 0;
        default:
            return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

} // namespace

int classic_toolbar_height() { return 64; }

HWND create_classic_toolbar(HWND parent, HINSTANCE hinst) {
    static bool registered = false;
    if (!registered) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = ClassicToolbarProc;
        wc.hInstance = hinst;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = L"IronSightClassicToolbar";
        RegisterClassExW(&wc);
        registered = true;
    }
    return CreateWindowExW(0, L"IronSightClassicToolbar", nullptr,
                           WS_CHILD | WS_VISIBLE, 0, 0, 100, classic_toolbar_height(),
                           parent, nullptr, hinst, nullptr);
}

void set_classic_toolbar_active(HWND toolbar, int active_cmd_id) {
    auto* st = reinterpret_cast<TbState*>(GetWindowLongPtrW(toolbar, GWLP_USERDATA));
    if (st) {
        st->active_cmd = active_cmd_id;
        InvalidateRect(toolbar, nullptr, FALSE);
    }
}

void set_classic_toolbar_hud_checked(HWND toolbar, bool checked) {
    auto* st = reinterpret_cast<TbState*>(GetWindowLongPtrW(toolbar, GWLP_USERDATA));
    if (st) {
        st->hud_on = checked;
        InvalidateRect(toolbar, nullptr, FALSE);
    }
}

} // namespace ironsight::ui
