#include "ui/classic_window.hpp"
#include "ui/classic_toolbar.hpp"
#include "ironsight/hw_lowlevel.h"
#include "platform/win_helpers.hpp"

#include <windows.h>
#include <commctrl.h>
#include <commdlg.h>
#include <shellapi.h>
#include <uxtheme.h>
#include <objidl.h>
#include <gdiplus.h>
#include <wincodec.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <sstream>

namespace ironsight::ui {

namespace {

constexpr UINT kTimerTick = 2001;
constexpr UINT kMsgTray = WM_APP + 201;
constexpr UINT kTrayId = 1;

constexpr int IDC_FILTER_EDIT = 3001;
constexpr int IDC_HW_TREE     = 3002;
constexpr int IDC_PROP_LIST   = 3003;
constexpr int IDC_SENSOR_LIST = 3004;
constexpr int IDC_PROC_LIST   = 3005;
constexpr int IDC_BENCH_LIST  = 3006;
constexpr int IDC_HEALTH_LIST = 3007;

constexpr int IDC_BTN_B_ALL    = 3101;
constexpr int IDC_BTN_B_CPU1   = 3102;
constexpr int IDC_BTN_B_CPUM   = 3103;
constexpr int IDC_BTN_B_MEM    = 3104;
constexpr int IDC_BTN_B_DISK   = 3105;
constexpr int IDC_BTN_B_GPU    = 3106;
constexpr int IDC_BTN_B_CANCEL = 3107;
constexpr int IDC_BTN_B_REC    = 3108;

constexpr int IDM_CTX_COPY_VAL  = 4101;
constexpr int IDM_CTX_COPY_ROW  = 4102;
constexpr int IDM_CTX_COPY_ALL  = 4103;
constexpr int IDM_CTX_END_PROC  = 4104;
constexpr int IDM_CTX_PRIO_HIGH = 4105;
constexpr int IDM_CTX_PRIO_NORM = 4106;
constexpr int IDM_CTX_PRIO_LOW  = 4107;
constexpr int IDM_TRAY_SHOW     = 4201;
constexpr int IDM_TRAY_HUD      = 4202;
constexpr int IDM_TRAY_EXIT     = 4203;

bool icontains(const std::string& hay, const std::string& needle) {
    if (needle.empty()) return true;
    auto it = std::search(hay.begin(), hay.end(), needle.begin(), needle.end(),
        [](char a, char b) { return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b)); });
    return it != hay.end();
}

std::string fmt_bytes(uint64_t b) {
    char buf[32];
    if (b >= (1ULL << 30)) std::snprintf(buf, sizeof(buf), "%.2f GB", static_cast<double>(b) / (1024.0 * 1024.0 * 1024.0));
    else if (b >= (1ULL << 20)) std::snprintf(buf, sizeof(buf), "%.1f MB", static_cast<double>(b) / (1024.0 * 1024.0));
    else std::snprintf(buf, sizeof(buf), "%.0f KB", static_cast<double>(b) / 1024.0);
    return buf;
}

std::string fmt_uptime(uint64_t sec) {
    uint64_t d = sec / 86400, h = (sec % 86400) / 3600, m = (sec % 3600) / 60;
    char b[48];
    if (d > 0) std::snprintf(b, sizeof(b), "%llu days, %llu hrs, %llu min", (unsigned long long)d, (unsigned long long)h, (unsigned long long)m);
    else std::snprintf(b, sizeof(b), "%llu hrs, %llu min, %llu sec", (unsigned long long)h, (unsigned long long)m, (unsigned long long)(sec % 60));
    return b;
}

void add_lv_col(HWND lv, int idx, const wchar_t* title, int width, int fmt = LVCFMT_LEFT) {
    LVCOLUMNW col{};
    col.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_FMT;
    col.fmt = fmt;
    col.cx = width;
    col.pszText = const_cast<wchar_t*>(title);
    ListView_InsertColumn(lv, idx, &col);
}

void set_lv_row(HWND lv, int row, const std::vector<std::string>& cols) {
    if (cols.empty()) return;
    int cur_count = ListView_GetItemCount(lv);
    std::wstring w0 = win::utf8_to_wide(cols[0]);
    if (row >= cur_count) {
        LVITEMW it{};
        it.mask = LVIF_TEXT;
        it.iItem = row;
        it.iSubItem = 0;
        it.pszText = const_cast<wchar_t*>(w0.c_str());
        ListView_InsertItem(lv, &it);
    } else {
        wchar_t existing[256] = {};
        ListView_GetItemText(lv, row, 0, existing, 256);
        if (w0 != existing) ListView_SetItemText(lv, row, 0, const_cast<wchar_t*>(w0.c_str()));
    }
    for (size_t c = 1; c < cols.size(); ++c) {
        std::wstring wc = win::utf8_to_wide(cols[c]);
        wchar_t existing[256] = {};
        ListView_GetItemText(lv, row, static_cast<int>(c), existing, 256);
        if (wc != existing) {
            ListView_SetItemText(lv, row, static_cast<int>(c), const_cast<wchar_t*>(wc.c_str()));
        }
    }
}

void trim_lv_rows(HWND lv, int target_count) {
    int cur = ListView_GetItemCount(lv);
    while (cur > target_count) {
        ListView_DeleteItem(lv, --cur);
    }
}

HWND create_native_listview(HWND parent, HINSTANCE hinst, int id, HFONT font) {
    HWND lv = CreateWindowExW(
        WS_EX_CLIENTEDGE, WC_LISTVIEWW, nullptr,
        WS_CHILD | LVS_REPORT | LVS_SHOWSELALWAYS | LVS_SINGLESEL,
        0, 0, 100, 100, parent, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), hinst, nullptr);
    ListView_SetExtendedListViewStyle(lv, LVS_EX_FULLROWSELECT | LVS_EX_GRIDLINES | LVS_EX_DOUBLEBUFFER | LVS_EX_HEADERDRAGDROP);
    SetWindowTheme(lv, L"Explorer", nullptr);
    SendMessageW(lv, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
    return lv;
}

} // namespace

ClassicWindow::ClassicWindow(MonitorCoordinator& coord) : coord_(coord) {}

ClassicWindow::~ClassicWindow() {
    remove_tray();
    overlay_.destroy();
    if (ui_font_) DeleteObject(ui_font_);
    if (bold_font_) DeleteObject(bold_font_);
    if (gdiplus_token_) Gdiplus::GdiplusShutdown(gdiplus_token_);
}

std::string ClassicWindow::fmt_temp(double c) const {
    double v = coord_.config().fahrenheit ? (c * 9.0 / 5.0 + 32.0) : c;
    char b[32];
    std::snprintf(b, sizeof(b), "%.1f %s", v, coord_.config().fahrenheit ? "\xC2\xB0""F" : "\xC2\xB0""C");
    return b;
}

bool ClassicWindow::create(HINSTANCE hinst, int show_cmd) {
    hinst_ = hinst;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_LISTVIEW_CLASSES | ICC_TREEVIEW_CLASSES | ICC_BAR_CLASSES | ICC_PROGRESS_CLASS};
    InitCommonControlsEx(&icc);

    Gdiplus::GdiplusStartupInput gsi;
    Gdiplus::GdiplusStartup(&gdiplus_token_, &gsi, nullptr);

    ui_font_ = CreateFontW(-14, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                           OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    bold_font_ = CreateFontW(-14, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                             OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = wnd_proc;
    wc.hInstance = hinst;
    wc.hIcon = LoadIconW(hinst, MAKEINTRESOURCEW(101));
    if (!wc.hIcon) wc.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    wc.hIconSm = wc.hIcon;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
    wc.lpszClassName = L"IronSightClassicWindow";
    RegisterClassExW(&wc);

    int w = 1040, h = 680;
    int sx = std::max(40, (GetSystemMetrics(SM_CXSCREEN) - w) / 2);
    int sy = std::max(30, (GetSystemMetrics(SM_CYSCREEN) - h) / 2);

    hwnd_ = CreateWindowExW(
        0, L"IronSightClassicWindow", L"IronSight 1.0.0 - Hardware Monitor",
        WS_OVERLAPPEDWINDOW, sx, sy, w, h,
        nullptr, nullptr, hinst, this);
    if (!hwnd_) return false;

    create_menus();
    create_child_controls();
    overlay_.create(hinst);
    setup_tray();

    switch_view(ClassicView::Summary);
    layout_controls();
    sync_menu_checks();
    refresh_active_view(true);

    if (coord_.config().always_on_top) {
        SetWindowPos(hwnd_, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
    }

    ShowWindow(hwnd_, show_cmd);
    UpdateWindow(hwnd_);
    SetTimer(hwnd_, kTimerTick, 1000, nullptr);
    return true;
}

int ClassicWindow::run_message_loop() {
    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return static_cast<int>(msg.wParam);
}

void ClassicWindow::create_menus() {
    hmenu_ = CreateMenu();

    HMENU m_file = CreatePopupMenu();
    AppendMenuW(m_file, MF_STRING, IDM_FILE_SAVE_HTML, L"Save HTML Diagnostic Report...");
    AppendMenuW(m_file, MF_STRING, IDM_FILE_SAVE_JSON, L"Save JSON Snapshot...");
    AppendMenuW(m_file, MF_STRING, IDM_FILE_SAVE_CSV,  L"Save Sensors CSV...");
    AppendMenuW(m_file, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m_file, MF_STRING, IDM_FILE_COPY_SUM,  L"Copy System Summary\tCtrl+Shift+C");
    AppendMenuW(m_file, MF_STRING, IDM_FILE_OPEN_DIR,  L"Open Data Folder");
    AppendMenuW(m_file, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m_file, MF_STRING, IDM_FILE_EXIT,      L"Exit\tAlt+F4");

    HMENU m_view = CreatePopupMenu();
    AppendMenuW(m_view, MF_STRING, IDM_VIEW_SUMMARY,   L"Hardware Summary\tF1");
    AppendMenuW(m_view, MF_STRING, IDM_VIEW_SENSORS,   L"Sensors\tF2");
    AppendMenuW(m_view, MF_STRING, IDM_VIEW_PROCESSES, L"Processes\tF3");
    AppendMenuW(m_view, MF_STRING, IDM_VIEW_BENCH,     L"Benchmarks && Gaming\tF4");
    AppendMenuW(m_view, MF_STRING, IDM_VIEW_HEALTH,    L"Health && Diagnostics\tF5");
    AppendMenuW(m_view, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m_view, MF_STRING, IDM_TOOL_REFRESH,   L"Refresh Now\tF6");

    HMENU m_sens = CreatePopupMenu();
    AppendMenuW(m_sens, MF_STRING, IDM_SENS_RESET,     L"Reset Min / Max / Avg");
    AppendMenuW(m_sens, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m_sens, MF_STRING, IDM_SENS_RATE_500,  L"Polling Rate: 500 ms");
    AppendMenuW(m_sens, MF_STRING, IDM_SENS_RATE_1000, L"Polling Rate: 1000 ms (Default)");
    AppendMenuW(m_sens, MF_STRING, IDM_SENS_RATE_2000, L"Polling Rate: 2000 ms");

    HMENU m_tools = CreatePopupMenu();
    AppendMenuW(m_tools, MF_STRING, IDM_TOOL_BENCH_ALL, L"Run Full Benchmark Suite");
    AppendMenuW(m_tools, MF_STRING, IDM_TOOL_HUD,       L"Show Gaming HUD Overlay");
    AppendMenuW(m_tools, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m_tools, MF_STRING, IDM_TOOL_PING,      L"Run Opt-In Ping && DNS Test");
    AppendMenuW(m_tools, MF_STRING, IDM_TOOL_REMOTE,    L"Localhost Prometheus Server (127.0.0.1:9188)");

    HMENU m_opt = CreatePopupMenu();
    AppendMenuW(m_opt, MF_STRING, IDM_OPT_FAHRENHEIT, L"Temperatures in Fahrenheit (\u00B0F)");
    AppendMenuW(m_opt, MF_STRING, IDM_OPT_TOPMOST,    L"Always on Top");
    AppendMenuW(m_opt, MF_STRING, IDM_OPT_REDACT,     L"Redact Serial Numbers in Reports");
    AppendMenuW(m_opt, MF_STRING, IDM_OPT_TRAY,       L"Minimize to System Tray");

    HMENU m_help = CreatePopupMenu();
    AppendMenuW(m_help, MF_STRING, IDM_HELP_ABOUT, L"About IronSight...");

    AppendMenuW(hmenu_, MF_POPUP, reinterpret_cast<UINT_PTR>(m_file),  L"&File");
    AppendMenuW(hmenu_, MF_POPUP, reinterpret_cast<UINT_PTR>(m_view),  L"&View");
    AppendMenuW(hmenu_, MF_POPUP, reinterpret_cast<UINT_PTR>(m_sens),  L"&Sensors");
    AppendMenuW(hmenu_, MF_POPUP, reinterpret_cast<UINT_PTR>(m_tools), L"&Tools");
    AppendMenuW(hmenu_, MF_POPUP, reinterpret_cast<UINT_PTR>(m_opt),   L"&Options");
    AppendMenuW(hmenu_, MF_POPUP, reinterpret_cast<UINT_PTR>(m_help),  L"&Help");
    SetMenu(hwnd_, hmenu_);
}

void ClassicWindow::create_child_controls() {
    toolbar_ = create_classic_toolbar(hwnd_, hinst_);

    filter_label_ = CreateWindowExW(0, L"STATIC", L"Filter:", WS_CHILD | WS_VISIBLE | SS_CENTERIMAGE,
                                    0, 0, 50, 24, hwnd_, nullptr, hinst_, nullptr);
    SendMessageW(filter_label_, WM_SETFONT, reinterpret_cast<WPARAM>(ui_font_), TRUE);

    filter_edit_ = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
                                   0, 0, 200, 24, hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_FILTER_EDIT)), hinst_, nullptr);
    SendMessageW(filter_edit_, WM_SETFONT, reinterpret_cast<WPARAM>(ui_font_), TRUE);

    /* View 0: Classic HWiNFO Hardware TreeView + Property ListView */
    hw_tree_ = CreateWindowExW(
        WS_EX_CLIENTEDGE, WC_TREEVIEWW, nullptr,
        WS_CHILD | TVS_HASLINES | TVS_LINESATROOT | TVS_HASBUTTONS | TVS_SHOWSELALWAYS,
        0, 0, 260, 400, hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_HW_TREE)), hinst_, nullptr);
    SetWindowTheme(hw_tree_, L"Explorer", nullptr);
    SendMessageW(hw_tree_, WM_SETFONT, reinterpret_cast<WPARAM>(ui_font_), TRUE);

    prop_list_ = create_native_listview(hwnd_, hinst_, IDC_PROP_LIST, ui_font_);
    add_lv_col(prop_list_, 0, L"Property", 205);
    add_lv_col(prop_list_, 1, L"Value", 545);

    /* View 1: Classic HWiNFO Sensor Status Table */
    sensor_list_ = create_native_listview(hwnd_, hinst_, IDC_SENSOR_LIST, ui_font_);
    add_lv_col(sensor_list_, 0, L"Sensor", 300);
    add_lv_col(sensor_list_, 1, L"Current", 90, LVCFMT_RIGHT);
    add_lv_col(sensor_list_, 2, L"Minimum", 90, LVCFMT_RIGHT);
    add_lv_col(sensor_list_, 3, L"Maximum", 90, LVCFMT_RIGHT);
    add_lv_col(sensor_list_, 4, L"Average", 90, LVCFMT_RIGHT);
    add_lv_col(sensor_list_, 5, L"Unit", 56, LVCFMT_CENTER);
    add_lv_col(sensor_list_, 6, L"Type", 96, LVCFMT_CENTER);
    add_lv_col(sensor_list_, 7, L"Source", 180);

    /* View 2: Classic Task Manager Processes */
    proc_list_ = create_native_listview(hwnd_, hinst_, IDC_PROC_LIST, ui_font_);
    add_lv_col(proc_list_, 0, L"Process", 220);
    add_lv_col(proc_list_, 1, L"PID", 65, LVCFMT_RIGHT);
    add_lv_col(proc_list_, 2, L"CPU %", 75, LVCFMT_RIGHT);
    add_lv_col(proc_list_, 3, L"Working Set", 105, LVCFMT_RIGHT);
    add_lv_col(proc_list_, 4, L"Private", 105, LVCFMT_RIGHT);
    add_lv_col(proc_list_, 5, L"Disk KB/s", 95, LVCFMT_RIGHT);
    add_lv_col(proc_list_, 6, L"Threads", 70, LVCFMT_RIGHT);
    add_lv_col(proc_list_, 7, L"Priority", 95);
    add_lv_col(proc_list_, 8, L"Signature", 90);

    /* View 3: Classic Benchmark & Gaming Panel */
    auto mk_btn = [&](const wchar_t* text, int id) {
        HWND b = CreateWindowExW(0, L"BUTTON", text, WS_CHILD | BS_PUSHBUTTON,
                                 0, 0, 100, 28, hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), hinst_, nullptr);
        SendMessageW(b, WM_SETFONT, reinterpret_cast<WPARAM>(ui_font_), TRUE);
        return b;
    };
    btn_b_all_    = mk_btn(L"Run Full Suite", IDC_BTN_B_ALL);
    btn_b_cpu1_   = mk_btn(L"CPU Single",     IDC_BTN_B_CPU1);
    btn_b_cpum_   = mk_btn(L"CPU Multi",      IDC_BTN_B_CPUM);
    btn_b_mem_    = mk_btn(L"Memory",         IDC_BTN_B_MEM);
    btn_b_disk_   = mk_btn(L"Storage",        IDC_BTN_B_DISK);
    btn_b_gpu_    = mk_btn(L"GPU Compute",    IDC_BTN_B_GPU);
    btn_b_cancel_ = mk_btn(L"Cancel",         IDC_BTN_B_CANCEL);
    btn_b_rec_    = mk_btn(L"Record FPS",     IDC_BTN_B_REC);

    bench_progress_ = CreateWindowExW(0, PROGRESS_CLASSW, nullptr, WS_CHILD | PBS_SMOOTH,
                                      0, 0, 300, 20, hwnd_, nullptr, hinst_, nullptr);
    SendMessageW(bench_progress_, PBM_SETRANGE, 0, MAKELPARAM(0, 100));

    bench_status_lbl_ = CreateWindowExW(0, L"STATIC", L"Ready. Click any native benchmark button above to test hardware.",
                                        WS_CHILD | SS_CENTERIMAGE, 0, 0, 600, 22, hwnd_, nullptr, hinst_, nullptr);
    SendMessageW(bench_status_lbl_, WM_SETFONT, reinterpret_cast<WPARAM>(ui_font_), TRUE);

    bench_list_ = create_native_listview(hwnd_, hinst_, IDC_BENCH_LIST, ui_font_);
    add_lv_col(bench_list_, 0, L"Suite / Session", 200);
    add_lv_col(bench_list_, 1, L"Primary Result", 145, LVCFMT_RIGHT);
    add_lv_col(bench_list_, 2, L"Secondary Metric", 155, LVCFMT_RIGHT);
    add_lv_col(bench_list_, 3, L"Duration", 80, LVCFMT_RIGHT);
    add_lv_col(bench_list_, 4, L"Methodology / Notes", 410);

    /* View 4: Classic Health, Diagnostics & Alerts */
    health_list_ = create_native_listview(hwnd_, hinst_, IDC_HEALTH_LIST, ui_font_);
    add_lv_col(health_list_, 0, L"Category", 130);
    add_lv_col(health_list_, 1, L"Status", 95, LVCFMT_CENTER);
    add_lv_col(health_list_, 2, L"Item / Finding", 240);
    add_lv_col(health_list_, 3, L"Measured Evidence & Details", 515);

    /* Classic Bottom Status Bar */
    status_bar_ = CreateWindowExW(0, STATUSCLASSNAMEW, nullptr, WS_CHILD | WS_VISIBLE | SBARS_SIZEGRIP,
                                  0, 0, 0, 0, hwnd_, nullptr, hinst_, nullptr);
    SendMessageW(status_bar_, WM_SETFONT, reinterpret_cast<WPARAM>(ui_font_), TRUE);
}

void ClassicWindow::switch_view(ClassicView view) {
    active_view_ = view;
    int tb_cmd = IDM_VIEW_SUMMARY;
    switch (view) {
        case ClassicView::Summary:   tb_cmd = IDM_VIEW_SUMMARY;   break;
        case ClassicView::Sensors:   tb_cmd = IDM_VIEW_SENSORS;   break;
        case ClassicView::Processes: tb_cmd = IDM_VIEW_PROCESSES; break;
        case ClassicView::Benchmark: tb_cmd = IDM_VIEW_BENCH;     break;
        case ClassicView::Health:    tb_cmd = IDM_VIEW_HEALTH;    break;
    }
    set_classic_toolbar_active(toolbar_, tb_cmd);

    bool v_sum  = (view == ClassicView::Summary);
    bool v_sens = (view == ClassicView::Sensors);
    bool v_proc = (view == ClassicView::Processes);
    bool v_ben  = (view == ClassicView::Benchmark);
    bool v_hlt  = (view == ClassicView::Health);

    ShowWindow(hw_tree_,     v_sum  ? SW_SHOW : SW_HIDE);
    ShowWindow(prop_list_,   v_sum  ? SW_SHOW : SW_HIDE);
    ShowWindow(sensor_list_, v_sens ? SW_SHOW : SW_HIDE);
    ShowWindow(proc_list_,   v_proc ? SW_SHOW : SW_HIDE);

    for (HWND h : {btn_b_all_, btn_b_cpu1_, btn_b_cpum_, btn_b_mem_, btn_b_disk_,
                   btn_b_gpu_, btn_b_cancel_, btn_b_rec_, bench_progress_, bench_status_lbl_, bench_list_}) {
        ShowWindow(h, v_ben ? SW_SHOW : SW_HIDE);
    }
    ShowWindow(health_list_, v_hlt ? SW_SHOW : SW_HIDE);

    bool show_filter = (v_sens || v_proc);
    ShowWindow(filter_label_, SW_SHOW);
    ShowWindow(filter_edit_, SW_SHOW);
    SendMessageW(filter_edit_, EM_SETREADONLY, show_filter ? FALSE : TRUE, 0);
    if (show_filter) {
        SetWindowTextW(filter_label_, L"Filter:");
        SetWindowTextW(filter_edit_, win::utf8_to_wide(filter_text_).c_str());
    } else if (v_sum) {
        SetWindowTextW(filter_label_, L"Node:");
    } else if (v_ben) {
        SetWindowTextW(filter_label_, L"Mode:");
        SetWindowTextW(filter_edit_, L"Native C17/C++23 Benchmarks & Zero-Injection DWM Frame Analytics");
    } else {
        SetWindowTextW(filter_label_, L"Mode:");
        SetWindowTextW(filter_edit_, L"Local Hardware Health Scorecard, Diagnostics, 7-Day Event Log & Alert Rules");
    }

    layout_controls();
    sync_menu_checks();
    refresh_active_view(true);
}

void ClassicWindow::layout_controls() {
    if (!hwnd_) return;
    RECT rc{};
    GetClientRect(hwnd_, &rc);
    int w = rc.right - rc.left;
    int h = rc.bottom - rc.top;
    if (w < 200 || h < 150) return;

    int tbh = classic_toolbar_height();
    MoveWindow(toolbar_, 0, 0, w, tbh, TRUE);

    /* Status bar */
    SendMessageW(status_bar_, WM_SIZE, 0, 0);
    RECT sb_rc{};
    GetWindowRect(status_bar_, &sb_rc);
    int sbh = sb_rc.bottom - sb_rc.top;
    int parts[5] = { w * 18 / 100, w * 38 / 100, w * 60 / 100, w * 81 / 100, -1 };
    SendMessageW(status_bar_, SB_SETPARTS, 5, reinterpret_cast<LPARAM>(parts));

    /* Filter / Path bar */
    int bar_y = tbh + 5;
    int bar_h = 24;
    MoveWindow(filter_label_, 8, bar_y, 44, bar_h, TRUE);
    MoveWindow(filter_edit_, 54, bar_y, w - 62, bar_h, TRUE);

    int main_y = bar_y + bar_h + 6;
    int main_h = std::max(80, h - main_y - sbh - 2);

    /* View 0: 2-Pane HWiNFO Tree + Property Sheet */
    int tree_w = std::clamp(w / 4, 210, 290);
    MoveWindow(hw_tree_, 6, main_y, tree_w, main_h, TRUE);
    MoveWindow(prop_list_, 6 + tree_w + 5, main_y, w - tree_w - 17, main_h, TRUE);
    ListView_SetColumnWidth(prop_list_, 1, std::max(300, (w - tree_w - 17) - 225));

    /* View 1, 2, 4: Full-width native ListViews */
    MoveWindow(sensor_list_, 6, main_y, w - 12, main_h, TRUE);
    MoveWindow(proc_list_,   6, main_y, w - 12, main_h, TRUE);
    MoveWindow(health_list_, 6, main_y, w - 12, main_h, TRUE);

    /* View 3: Benchmark buttons + progress + results ListView */
    int bx = 8, by = main_y + 2;
    HWND bbtns[] = {btn_b_all_, btn_b_cpu1_, btn_b_cpum_, btn_b_mem_, btn_b_disk_, btn_b_gpu_, btn_b_cancel_, btn_b_rec_};
    for (HWND b : bbtns) {
        MoveWindow(b, bx, by, 102, 28, TRUE);
        bx += 108;
    }
    MoveWindow(bench_progress_, 8, by + 35, 280, 18, TRUE);
    MoveWindow(bench_status_lbl_, 296, by + 33, std::max(100, w - 304), 22, TRUE);
    MoveWindow(bench_list_, 6, by + 60, w - 12, std::max(60, main_h - 62), TRUE);
}

void ClassicWindow::populate_hardware_tree(const FullSystemState& st) {
    TreeView_DeleteAllItems(hw_tree_);
    tree_keys_.clear();

    auto add_node = [&](HTREEITEM parent, const std::string& label, const std::string& key) -> HTREEITEM {
        std::wstring wl = win::utf8_to_wide(label);
        TVINSERTSTRUCTW tvi{};
        tvi.hParent = parent;
        tvi.hInsertAfter = TVI_LAST;
        tvi.item.mask = TVIF_TEXT;
        tvi.item.pszText = const_cast<wchar_t*>(wl.c_str());
        HTREEITEM h = TreeView_InsertItem(hw_tree_, &tvi);
        tree_keys_[h] = key;
        return h;
    };

    std::string host = st.motherboard.computer_name.empty() ? "Local Computer" : st.motherboard.computer_name;
    HTREEITEM root = add_node(TVI_ROOT, host + " (System Summary)", "root");

    HTREEITEM h_cpu = add_node(root, "Central Processor", "cpu");
    if (st.cpu.identity.brand[0]) add_node(h_cpu, st.cpu.identity.brand, "cpu_cores");

    add_node(root, "Motherboard & BIOS", "motherboard");

    HTREEITEM h_mem = add_node(root, "Memory (" + fmt_bytes(st.memory.total_physical_bytes) + ")", "memory");
    for (size_t i = 0; i < st.memory.dimms.size(); ++i) {
        if (!st.memory.dimms[i].populated) continue;
        std::string lbl = std::string(st.memory.dimms[i].device_locator) + " (" +
                          std::to_string(st.memory.dimms[i].size_mb / 1024) + " GB " + st.memory.dimms[i].ddr_generation + ")";
        add_node(h_mem, lbl, "dimm_" + std::to_string(i));
    }

    HTREEITEM h_gpu = add_node(root, "Graphics Adapters", "gpu_0");
    for (size_t i = 0; i < st.gpus.size(); ++i) {
        add_node(h_gpu, st.gpus[i].name, "gpu_" + std::to_string(i));
    }

    HTREEITEM h_drv = add_node(root, "Storage Drives", "storage_all");
    for (size_t i = 0; i < st.storage.drives.size(); ++i) {
        add_node(h_drv, st.storage.drives[i].model, "disk_" + std::to_string(i));
    }
    add_node(h_drv, "Logical Volumes", "volumes");

    add_node(root, "Network Adapters", "network");
    add_node(root, "Active TCP Connections", "tcp");
    add_node(root, "Monitors (EDID)", "monitors");
    if (st.battery.present) add_node(root, "Battery", "battery");
    add_node(root, "Security (UEFI / TPM)", "security");
    add_node(root, "All Hardware Devices (" + std::to_string(st.inventory.devices.size()) + ")", "devices");

    TreeView_Expand(hw_tree_, root, TVE_EXPAND);
    TreeView_Expand(hw_tree_, h_cpu, TVE_EXPAND);
    TreeView_Expand(hw_tree_, h_gpu, TVE_EXPAND);
    TreeView_Expand(hw_tree_, h_drv, TVE_EXPAND);
    TreeView_SelectItem(hw_tree_, root);
    tree_populated_ = true;
}

void ClassicWindow::populate_summary_props(const FullSystemState& st) {
    std::vector<std::pair<std::string, std::string>> rows;
    auto add = [&](const std::string& k, const std::string& v) {
        if (k.empty() && v.empty()) rows.emplace_back("", "");
        else rows.emplace_back(k, v.empty() ? "N/A" : v);
    };

    const std::string& key = selected_tree_key_;
    std::string path_label = st.motherboard.computer_name + " \\ ";

    if (key == "root") {
        path_label += "System Summary";
        add("Computer Name", st.motherboard.computer_name);
        add("Operating System", st.motherboard.os_name + " (Build " + st.motherboard.os_build + ", " + st.motherboard.os_arch + ")");
        add("System Uptime", fmt_uptime(st.cpu.uptime_seconds));
        add("Active Power Plan", st.motherboard.active_power_scheme);
        add("", "");
        add("Processor", std::string(st.cpu.identity.brand) + " (" + st.cpu.identity.codename + ", " + st.cpu.identity.process_node + ")");
        char cstat[128];
        std::snprintf(cstat, sizeof(cstat), "%u Cores / %u Threads  |  Load: %.1f%%  |  Effective Boost: %.0f MHz",
                      st.cpu.identity.physical_cores, st.cpu.identity.logical_processors,
                      st.cpu.package_load_percent, st.cpu.effective_clock_mhz);
        add("Processor Status", cstat);
        add("Motherboard", std::string(st.motherboard.smbios.board_manufacturer) + " " + st.motherboard.smbios.board_product);
        add("BIOS / Firmware", std::string(st.motherboard.smbios.bios_vendor) + " " + st.motherboard.smbios.bios_version +
                               " (" + st.motherboard.smbios.bios_release_date + ")");
        add("Firmware Security", std::string(st.motherboard.security.uefi_boot ? "UEFI" : "Legacy BIOS") +
                                 "  |  Secure Boot: " + (st.motherboard.security.secure_boot_enabled ? "Enabled" : "Disabled") +
                                 "  |  " + st.motherboard.security.tpm_version);
        add("", "");
        char mstat[128];
        std::snprintf(mstat, sizeof(mstat), "%s used of %s (%.1f%%)  |  %u DIMMs  |  Commit: %.1f%%",
                      fmt_bytes(st.memory.used_physical_bytes).c_str(), fmt_bytes(st.memory.total_physical_bytes).c_str(),
                      st.memory.load_percent, st.motherboard.smbios.dimm_populated_count, st.memory.commit_percent);
        add("System Memory", mstat);
        for (size_t i = 0; i < st.gpus.size(); ++i) {
            const auto& g = st.gpus[i];
            char gstat[160];
            std::snprintf(gstat, sizeof(gstat), "%s (%llu MB VRAM)  |  Load %.0f%%  |  %s  |  %.1f W  |  Core %.0f MHz",
                          g.name.c_str(), (unsigned long long)g.dedicated_vram_total_mb, g.gpu_util_percent,
                          g.temp_valid ? fmt_temp(g.temp_c).c_str() : "Temp N/A",
                          g.power_valid ? g.power_w : 0.0, g.core_clock_mhz);
            add("Graphics [" + std::to_string(i) + "]", gstat);
        }
        for (size_t i = 0; i < st.storage.drives.size(); ++i) {
            const auto& d = st.storage.drives[i];
            char dstat[160];
            std::snprintf(dstat, sizeof(dstat), "%s (%s, %s)  |  %s  |  %s  |  Wear %u%% (%.1f TBW)",
                          d.model.c_str(), d.media_type.c_str(), fmt_bytes(d.capacity_bytes).c_str(),
                          d.health_status.c_str(), d.temp_valid ? fmt_temp(d.temp_c).c_str() : "Temp N/A",
                          d.percentage_used, d.total_host_writes_gb / 1024.0);
            add("Storage [" + std::to_string(i) + "]", dstat);
        }
        for (size_t i = 0; i < st.inventory.monitors.size(); ++i) {
            const auto& m = st.inventory.monitors[i];
            char ms[128];
            if (m.physical_diag_inches > 1.0) {
                std::snprintf(ms, sizeof(ms), "%s  |  %ux%u @ %u Hz  |  %.1f\"",
                              m.friendly_name.c_str(), m.width_px, m.height_px, m.refresh_hz, m.physical_diag_inches);
            } else {
                std::snprintf(ms, sizeof(ms), "%s  |  %ux%u @ %u Hz",
                              m.friendly_name.c_str(), m.width_px, m.height_px, m.refresh_hz);
            }
            add("Display [" + std::to_string(i) + "]", ms);
        }
        add("Processes / Threads / Handles", std::to_string(st.cpu.process_count) + " / " +
                                             std::to_string(st.cpu.thread_count) + " / " + std::to_string(st.cpu.handle_count));
    } else if (key == "cpu" || key == "cpu_cores") {
        path_label += "Processor \\ " + std::string(st.cpu.identity.brand);
        const auto& id = st.cpu.identity;
        add("Processor Name", id.brand);
        add("Vendor / Architecture", std::string(id.vendor) + " (" + id.architecture + ")");
        add("Codename / Process Node", std::string(id.codename) + "  |  " + id.process_node);
        char sig[64]; std::snprintf(sig, sizeof(sig), "Family 0x%X, Model 0x%X, Stepping %u", id.family, id.model, id.stepping);
        add("CPUID Signature", sig);
        add("Socket", id.socket_name[0] ? id.socket_name : "Platform Socket");
        add("Physical Cores / Logical Threads", std::to_string(id.physical_cores) + " / " + std::to_string(id.logical_processors));
        add("L3 / CCD Groups & NUMA Nodes", std::to_string(id.ccd_or_l3_groups) + " L3 groups, " + std::to_string(id.numa_nodes) + " NUMA node(s)");
        char clk[96]; std::snprintf(clk, sizeof(clk), "Base %u MHz  |  Average %.0f MHz  |  Effective Boost %.0f MHz",
                                    id.base_mhz, st.cpu.avg_clock_mhz, st.cpu.effective_clock_mhz);
        add("Clock Speeds", clk);
        char ld[96]; std::snprintf(ld, sizeof(ld), "Total %.1f%%  (User %.1f%%, Kernel %.1f%%)",
                                   st.cpu.package_load_percent, st.cpu.package_user_percent, st.cpu.package_kernel_percent);
        add("CPU Utilization", ld);
        std::string isa;
        auto flag = [&](bool on, const char* n) { if (on) { if (!isa.empty()) isa += ", "; isa += n; } };
        flag(id.features.sse42, "SSE4.2"); flag(id.features.avx, "AVX"); flag(id.features.avx2, "AVX2");
        flag(id.features.avx512f, "AVX-512"); flag(id.features.fma3, "FMA3"); flag(id.features.aes_ni, "AES-NI");
        flag(id.features.sha, "SHA"); flag(id.features.bmi2, "BMI2"); flag(id.features.vmx, "Intel VT-x"); flag(id.features.svm, "AMD-V");
        add("Instruction Sets", isa);
        for (uint32_t i = 0; i < id.cache_count; ++i) {
            const auto& c = id.caches[i];
            const char* t = (c.type == 1) ? "Data" : ((c.type == 2) ? "Instruction" : "Unified");
            char cb[80];
            if (c.size_kb >= 1024) std::snprintf(cb, sizeof(cb), "%u x %.0f MB (%u-way, %uB line)", c.instance_count, c.size_kb / 1024.0, c.ways, c.line_size);
            else std::snprintf(cb, sizeof(cb), "%u x %u KB (%u-way, %uB line)", c.instance_count, c.size_kb, c.ways, c.line_size);
            add("L" + std::to_string(c.level) + " " + t + " Cache", cb);
        }
        add("", "");
        for (const auto& core : st.cpu.cores) {
            char tb[64];
            std::snprintf(tb, sizeof(tb), "Load: %5.1f%%   |   Clock: %.0f MHz   |   Core #%u",
                          core.load_percent, core.current_mhz, core.core_index);
            add("Thread #" + std::to_string(core.logical_index), tb);
        }
    } else if (key == "motherboard") {
        path_label += "Motherboard & BIOS";
        const auto& sb = st.motherboard.smbios;
        add("Baseboard Manufacturer", sb.board_manufacturer);
        add("Baseboard Product", sb.board_product);
        add("Baseboard Version", sb.board_version);
        add("Baseboard Serial", sb.board_serial);
        add("System Manufacturer / Model", std::string(sb.sys_manufacturer) + " " + sb.sys_product);
        add("Chassis Type", sb.chassis_type);
        add("BIOS Vendor", sb.bios_vendor);
        add("BIOS Version", sb.bios_version);
        add("BIOS Release Date", sb.bios_release_date);
        add("SMBIOS Version", std::to_string(sb.major_version) + "." + std::to_string(sb.minor_version));
        add("ACPI Thermal Zones", std::to_string(st.motherboard.thermal_zones.size()));
    } else if (key == "memory" || key.rfind("dimm_", 0) == 0) {
        path_label += "Memory";
        add("Total Physical RAM", fmt_bytes(st.memory.total_physical_bytes));
        add("Used / Available RAM", fmt_bytes(st.memory.used_physical_bytes) + " / " + fmt_bytes(st.memory.available_physical_bytes) +
                                    " (" + std::to_string(static_cast<int>(st.memory.load_percent)) + "%)");
        add("Committed Charge", fmt_bytes(st.memory.commit_total_bytes) + " / " + fmt_bytes(st.memory.commit_limit_bytes));
        add("Standby Cache", fmt_bytes(st.memory.standby_bytes));
        add("Kernel Paged / Non-Paged", fmt_bytes(st.memory.kernel_paged_bytes) + " / " + fmt_bytes(st.memory.kernel_nonpaged_bytes));
        add("Memory Pressure Index", std::to_string(static_cast<int>(st.memory.memory_pressure_score)) + "%");
        add("ECC Support", st.memory.ecc_enabled ? "Enabled" : "Non-ECC");
        add("", "");
        for (const auto& d : st.memory.dimms) {
            std::string slot = std::string(d.device_locator) + (d.bank_locator[0] ? (" [" + std::string(d.bank_locator) + "]") : "");
            if (d.populated) {
                char ds[160];
                std::snprintf(ds, sizeof(ds), "%llu GB %s %s  |  %u MT/s  |  %s  |  PN: %s  |  %u mV",
                              (unsigned long long)(d.size_mb / 1024), d.ddr_generation, d.form_factor,
                              d.configured_speed_mts, d.manufacturer, d.part_number, d.configured_voltage_mv);
                add(slot, ds);
            } else {
                add(slot, "Empty Slot");
            }
        }
    } else if (key.rfind("gpu_", 0) == 0) {
        size_t idx = static_cast<size_t>(std::atoi(key.c_str() + 4));
        if (idx < st.gpus.size()) {
            const auto& g = st.gpus[idx];
            path_label += "Graphics \\ " + g.name;
            add("Adapter Name", g.name);
            add("Vendor / Architecture", g.vendor + " (" + g.architecture + ")");
            char ids[64]; std::snprintf(ids, sizeof(ids), "VEN_%04X  DEV_%04X  REV_%02X", g.vendor_id, g.device_id, g.revision);
            add("PCI Device ID", ids);
            add("Driver / VBIOS", (g.driver_version.empty() ? "OS Driver" : g.driver_version) + (g.vbios_version.empty() ? "" : (" / " + g.vbios_version)));
            add("Telemetry Source", g.api_source);
            add("GPU Core Utilization", std::to_string(static_cast<int>(g.gpu_util_percent)) + "%");
            add("GPU Temperature", g.temp_valid ? (fmt_temp(g.temp_c) + " (Slowdown " + fmt_temp(g.slowdown_temp_c) + ")") : "N/A");
            char pwr[64]; std::snprintf(pwr, sizeof(pwr), "%.1f W / %.0f W Limit", g.power_w, g.power_limit_w);
            add("GPU Board Power", g.power_valid ? pwr : "N/A");
            add("GPU Fan Speed", g.fan_valid ? (std::to_string(static_cast<int>(g.fan_percent)) + "%") : "N/A");
            char clks[80]; std::snprintf(clks, sizeof(clks), "Core %.0f MHz (Max %.0f)  |  Memory %.0f MHz", g.core_clock_mhz, g.max_core_clock_mhz, g.mem_clock_mhz);
            add("Clock Frequencies", g.clocks_valid ? clks : "N/A");
            add("Dedicated VRAM", std::to_string(g.dedicated_vram_used_mb) + " MB / " + std::to_string(g.dedicated_vram_total_mb) + " MB");
            add("Shared System Memory", std::to_string(g.shared_mem_used_mb) + " MB / " + std::to_string(g.shared_mem_total_mb) + " MB");
            char pcie[96]; std::snprintf(pcie, sizeof(pcie), "Gen%u x%u (Max Gen%u x%u)  |  TX %.1f / RX %.1f MB/s",
                                         g.pcie_gen, g.pcie_width, g.pcie_max_gen, g.pcie_max_width, g.pcie_tx_mb_s, g.pcie_rx_mb_s);
            add("PCIe Link", g.pcie_valid ? pcie : "N/A");
            add("Throttle Status", g.throttle_reasons.empty() ? "None" : g.throttle_reasons);
            char eng[96]; std::snprintf(eng, sizeof(eng), "3D %.0f%%  |  MemCtrl %.0f%%  |  Encode %.0f%%  |  Decode %.0f%%",
                                        g.gpu_util_percent, g.mem_ctrl_util_percent, g.enc_util_percent, g.dec_util_percent);
            add("GPU Engines", eng);
        }
    } else if (key == "storage_all" || key.rfind("disk_", 0) == 0) {
        size_t idx = (key.rfind("disk_", 0) == 0) ? static_cast<size_t>(std::atoi(key.c_str() + 5)) : 0;
        if (idx < st.storage.drives.size()) {
            const auto& d = st.storage.drives[idx];
            path_label += "Storage \\ " + d.model;
            add("Drive Model", d.model);
            add("Media Type / Bus", d.media_type + " (" + d.bus_type + ")");
            add("Capacity", fmt_bytes(d.capacity_bytes));
            add("Firmware Revision", d.firmware);
            add("Serial Number", d.serial);
            add("Health Status", d.health_status);
            add("Drive Temperature", d.temp_valid ? fmt_temp(d.temp_c) : "N/A");
            if (d.smart_valid) {
                add("Endurance Used (NVMe)", std::to_string(d.percentage_used) + "%");
                add("Available Spare", std::to_string(d.available_spare_pct) + "% (Threshold " + std::to_string(d.available_spare_threshold_pct) + "%)");
                char io[80]; std::snprintf(io, sizeof(io), "Read %.2f TB  |  Written %.2f TB", d.total_host_reads_gb / 1024.0, d.total_host_writes_gb / 1024.0);
                add("Cumulative Host I/O", io);
                add("Power-On Hours", std::to_string(d.power_on_hours) + " hours");
                add("Power Cycles / Unsafe Shutdowns", std::to_string(d.power_cycles) + " / " + std::to_string(d.unsafe_shutdowns));
                add("Media & Integrity Errors", std::to_string(d.media_errors));
            }
            char live[96]; std::snprintf(live, sizeof(live), "Read %.1f MB/s  |  Write %.1f MB/s  |  Active %.0f%%  |  Queue %.0f",
                                         d.read_mb_s, d.write_mb_s, d.active_percent, d.queue_depth);
            add("Live Performance", live);
        }
    } else if (key == "volumes") {
        path_label += "Storage \\ Logical Volumes";
        for (const auto& v : st.storage.volumes) {
            char vs[128];
            std::snprintf(vs, sizeof(vs), "%s (%s)  |  %s free of %s (%.1f%% used)",
                          v.label.empty() ? "Local Disk" : v.label.c_str(), v.file_system.c_str(),
                          fmt_bytes(v.free_bytes).c_str(), fmt_bytes(v.total_bytes).c_str(), v.used_percent);
            add(v.root_path, vs);
        }
    } else if (key == "network") {
        path_label += "Network Adapters";
        for (const auto& a : st.network.adapters) {
            char ns[180];
            std::snprintf(ns, sizeof(ns), "%s  |  IP: %s  |  Link: %llu Mbps  |  \u2193%.2f / \u2191%.2f Mbps  |  MAC: %s",
                          a.up ? "UP" : "DOWN", a.ipv4_address.empty() ? "-" : a.ipv4_address.c_str(),
                          (unsigned long long)a.link_speed_mbps, a.download_mbps, a.upload_mbps, a.mac_address.c_str());
            add(a.name + " (" + a.type + ")", ns);
        }
        if (st.network.last_ping_ms >= 0.0) {
            char ps[128];
            std::snprintf(ps, sizeof(ps), "Target %s  |  Ping %.1f ms  |  Jitter %.1f ms  |  DNS %.1f ms",
                          st.network.last_ping_target.c_str(), st.network.last_ping_ms, st.network.last_jitter_ms, st.network.last_dns_ms);
            add("Last Ping / DNS Test", ps);
        }
    } else if (key == "tcp") {
        path_label += "Active TCP Connections";
        for (size_t i = 0; i < std::min<size_t>(st.network.connections.size(), 80); ++i) {
            const auto& c = st.network.connections[i];
            add(c.process_name + " (PID " + std::to_string(c.pid) + ")",
                c.local_addr + ":" + std::to_string(c.local_port) + " -> " +
                c.remote_addr + ":" + std::to_string(c.remote_port) + "  [" + c.state + "]");
        }
    } else if (key == "monitors") {
        path_label += "Monitors (EDID)";
        for (const auto& m : st.inventory.monitors) {
            char ms[128];
            std::snprintf(ms, sizeof(ms), "%ux%u @ %u Hz  |  %u-bit  |  %.1f\" diagonal  |  %s",
                          m.width_px, m.height_px, m.refresh_hz, m.bits_per_pixel,
                          m.physical_diag_inches, m.primary ? "Primary" : "Secondary");
            add(m.friendly_name + " [" + m.manufacturer_id + "]", ms);
        }
    } else if (key == "battery") {
        path_label += "Battery";
        const auto& b = st.battery;
        add("Device / Manufacturer", b.device_name + " (" + b.manufacturer + ")");
        add("Charge", std::to_string(static_cast<int>(b.charge_percent)) + "% (" + (b.charging ? "Charging" : (b.ac_online ? "AC" : "Discharging")) + ")");
        add("Design / Full Charge", std::to_string(b.design_capacity_mwh) + " mWh / " + std::to_string(b.full_charge_capacity_mwh) + " mWh");
        add("Health / Wear", std::to_string(static_cast<int>(b.health_percent)) + "% Health (" + std::to_string(static_cast<int>(b.wear_percent)) + "% Wear)");
        add("Cycles / Voltage", std::to_string(b.cycle_count) + " cycles  |  " + std::to_string(static_cast<int>(b.voltage_mv)) + " mV");
    } else if (key == "security") {
        path_label += "Firmware & Security";
        const auto& sec = st.motherboard.security;
        add("Boot Mode", sec.uefi_boot ? "UEFI" : "Legacy BIOS");
        add("Secure Boot", sec.secure_boot_enabled ? "Enabled" : "Disabled");
        add("TPM Device", sec.tpm_version);
        add("Virtualization-Based Security (VBS)", sec.vbs_enabled ? "Enabled" : "Disabled");
        add("Memory Integrity (HVCI)", sec.hvci_enabled ? "Enabled" : "Disabled");
        add("Current Privilege Level", sec.is_elevated ? "Administrator" : "Standard User (Least Privilege)");
        add("Optional Signed Kernel Driver", sec.kernel_driver_loaded ? "Loaded" : "Not Installed (Safe User Mode)");
    } else if (key == "devices") {
        path_label += "All Hardware Devices (SetupAPI)";
        for (const auto& d : st.inventory.devices) {
            add("[" + d.category + "] " + d.name, d.manufacturer + "  |  " + d.hardware_id + "  [" + d.status + "]");
        }
    }

    SetWindowTextW(filter_edit_, win::utf8_to_wide(path_label).c_str());

    SendMessageW(prop_list_, WM_SETREDRAW, FALSE, 0);
    for (size_t i = 0; i < rows.size(); ++i) {
        set_lv_row(prop_list_, static_cast<int>(i), {rows[i].first, rows[i].second});
    }
    trim_lv_rows(prop_list_, static_cast<int>(rows.size()));
    SendMessageW(prop_list_, WM_SETREDRAW, TRUE, 0);
}

void ClassicWindow::update_sensors_list(const SensorSnapshot& snap, bool force_rebuild) {
    bool fahr = coord_.config().fahrenheit;
    bool rebuild = force_rebuild || (last_sensor_filter_ != filter_text_) || (ListView_GetItemCount(sensor_list_) == 0);
    last_sensor_filter_ = filter_text_;

    /* Build ordered grouped list (group by hardware group_name, skip noisy individual cores unless filtered) */
    struct RowData {
        bool is_header;
        std::string id;
        std::vector<std::string> cols;
    };
    std::vector<RowData> rows;
    std::string last_group;

    for (const auto& s : snap.sensors) {
        if (s.hidden) continue;
        if (filter_text_.empty() && s.id.rfind("cpu.core.", 0) == 0) continue;
        if (!filter_text_.empty() && !icontains(s.name, filter_text_) &&
            !icontains(s.group_name, filter_text_) && !icontains(s.source, filter_text_)) continue;

        if (s.group_name != last_group) {
            last_group = s.group_name;
            rows.push_back(RowData{true, "", {last_group, "", "", "", "", "", "", ""}});
        }

        if (s.has_value) {
            rows.push_back(RowData{false, s.id, {
                "  " + (s.custom_name.empty() ? s.name : s.custom_name),
                SensorEngine::format_value(s.current, s.unit, fahr),
                SensorEngine::format_value(s.min_val, s.unit, fahr),
                SensorEngine::format_value(s.max_val, s.unit, fahr),
                SensorEngine::format_value(s.avg_val, s.unit, fahr),
                SensorEngine::unit_to_string(s.unit, fahr),
                SensorEngine::measurement_type_to_string(s.measurement_type),
                s.source
            }});
        } else {
            rows.push_back(RowData{false, s.id, {
                "  " + s.name, "N/A", "-", "-", "-",
                SensorEngine::unit_to_string(s.unit, fahr),
                SensorEngine::measurement_type_to_string(s.measurement_type),
                s.error_state
            }});
        }
    }

    SendMessageW(sensor_list_, WM_SETREDRAW, FALSE, 0);
    if (rebuild || rows.size() != sensor_row_is_header_.size()) {
        sensor_row_is_header_.resize(rows.size());
        sensor_row_ids_.resize(rows.size());
    }
    for (size_t i = 0; i < rows.size(); ++i) {
        sensor_row_is_header_[i] = rows[i].is_header;
        sensor_row_ids_[i] = rows[i].id;
        set_lv_row(sensor_list_, static_cast<int>(i), rows[i].cols);
    }
    trim_lv_rows(sensor_list_, static_cast<int>(rows.size()));
    SendMessageW(sensor_list_, WM_SETREDRAW, TRUE, 0);
}

void ClassicWindow::update_processes_list(const FullSystemState& st) {
    std::vector<const ProcessInfo*> list;
    for (const auto& p : st.processes) {
        if (!icontains(p.name, filter_text_)) continue;
        list.push_back(&p);
    }
    std::sort(list.begin(), list.end(), [&](const ProcessInfo* a, const ProcessInfo* b) {
        bool lt = false;
        switch (proc_sort_col_) {
            case 0: lt = a->name < b->name; break;
            case 1: lt = a->pid < b->pid; break;
            case 2: lt = a->cpu_percent < b->cpu_percent; break;
            case 3: lt = a->working_set_bytes < b->working_set_bytes; break;
            case 4: lt = a->private_bytes < b->private_bytes; break;
            case 5: lt = (a->disk_read_kb_s + a->disk_write_kb_s) < (b->disk_read_kb_s + b->disk_write_kb_s); break;
            case 6: lt = a->thread_count < b->thread_count; break;
            case 7: lt = a->priority_name < b->priority_name; break;
            case 8: lt = a->signature_status < b->signature_status; break;
        }
        return proc_sort_desc_ ? !lt : lt;
    });

    size_t n = std::min<size_t>(list.size(), 150);
    proc_row_pids_.resize(n);
    SendMessageW(proc_list_, WM_SETREDRAW, FALSE, 0);
    for (size_t i = 0; i < n; ++i) {
        const auto* p = list[i];
        proc_row_pids_[i] = p->pid;
        char c_s[24], d_s[24];
        std::snprintf(c_s, sizeof(c_s), "%.1f%%", p->cpu_percent);
        std::snprintf(d_s, sizeof(d_s), "%.0f", p->disk_read_kb_s + p->disk_write_kb_s);
        set_lv_row(proc_list_, static_cast<int>(i), {
            p->name, std::to_string(p->pid), c_s,
            fmt_bytes(p->working_set_bytes), fmt_bytes(p->private_bytes),
            d_s, std::to_string(p->thread_count), p->priority_name, p->signature_status
        });
    }
    trim_lv_rows(proc_list_, static_cast<int>(n));
    SendMessageW(proc_list_, WM_SETREDRAW, TRUE, 0);
}

void ClassicWindow::update_bench_view(const FullSystemState& st) {
    auto prog = coord_.benchmarks().progress();
    SendMessageW(bench_progress_, PBM_SETPOS, static_cast<WPARAM>(prog.running ? prog.percent : 0), 0);

    char st_txt[200];
    if (prog.running) {
        std::snprintf(st_txt, sizeof(st_txt), "%s (%.0f%%)", prog.current_stage.c_str(), prog.percent);
    } else {
        std::snprintf(st_txt, sizeof(st_txt), "Gaming Present: %.1f FPS (1%% Low: %.1f | FT: %.2f ms | Stutters: %u)  |  %s",
                      st.gaming.current_fps, st.gaming.low_1pct_fps, st.gaming.current_frametime_ms,
                      st.gaming.stutter_spikes, st.gaming.recording ? "RECORDING..." : "Ready");
    }
    SetWindowTextW(bench_status_lbl_, win::utf8_to_wide(st_txt).c_str());
    SetWindowTextW(btn_b_rec_, st.gaming.recording ? L"Stop Rec" : L"Record FPS");

    auto hist = coord_.benchmarks().history();
    SendMessageW(bench_list_, WM_SETREDRAW, FALSE, 0);
    int row = 0;
    for (const auto& r : hist) {
        char p1[64], p2[64], d[32];
        std::snprintf(p1, sizeof(p1), "%.1f %s", r.primary_score, r.primary_unit.c_str());
        std::snprintf(p2, sizeof(p2), "%.1f %s", r.secondary_score, r.secondary_unit.c_str());
        std::snprintf(d, sizeof(d), "%.2f s", r.duration_sec);
        set_lv_row(bench_list_, row++, {r.suite_name, p1, p2, d, r.methodology});
    }
    for (const auto& gs : st.gaming.past_sessions) {
        char p1[64], p2[64], d[32];
        std::snprintf(p1, sizeof(p1), "%.1f Avg FPS", gs.avg_fps);
        std::snprintf(p2, sizeof(p2), "1%% %.1f / 0.1%% %.1f", gs.low_1pct_fps, gs.low_01pct_fps);
        std::snprintf(d, sizeof(d), "%llu s", (unsigned long long)gs.duration_sec);
        set_lv_row(bench_list_, row++, {"Session: " + gs.title, p1, p2, d, gs.bottleneck_note});
    }
    if (row == 0) {
        set_lv_row(bench_list_, row++, {"(No benchmark runs yet)", "-", "-", "-", "Click 'Run Full Suite' or any individual test above to benchmark your hardware."});
    }
    trim_lv_rows(bench_list_, row);
    SendMessageW(bench_list_, WM_SETREDRAW, TRUE, 0);
}

void ClassicWindow::update_health_list(const FullSystemState& st) {
    SendMessageW(health_list_, WM_SETREDRAW, FALSE, 0);
    int row = 0;

    for (const auto& d : st.diagnostics) {
        const char* sev = d.severity == IS_SEV_CRITICAL ? "CRITICAL" : (d.severity == IS_SEV_WARNING ? "WARNING" : "OK");
        set_lv_row(health_list_, row++, {"Diagnostics", sev, d.title, d.supporting_measurements + " — " + d.recommended_actions});
    }
    for (const auto& ins : st.insights) {
        set_lv_row(health_list_, row++, {"Intelligence", "LOCAL", ins.headline, ins.metric_evidence});
    }
    if (st.event_log_entries.empty()) {
        set_lv_row(health_list_, row++, {"Event Log (7d)", "CLEAN", "WHEA / GPU TDR / Kernel-Power", "Zero hardware error events logged in the past 7 days."});
    } else {
        for (const auto& ev : st.event_log_entries) {
            set_lv_row(health_list_, row++, {"Event Log (7d)", "EVENT", ev.source + " (ID " + std::to_string(ev.event_id) + ")", ev.summary});
        }
    }
    for (const auto& rl : coord_.alerts().rules()) {
        char cond[96];
        std::snprintf(cond, sizeof(cond), "%s %s %.0f (hold %us) | %s",
                      rl.sensor_id.c_str(), rl.greater_than ? ">=" : "<=", rl.threshold, rl.duration_sec,
                      rl.enabled ? "Enabled" : "Disabled");
        set_lv_row(health_list_, row++, {"Alert Rule", rl.active ? "ACTIVE" : "ARMED", rl.name, cond});
    }
    auto em = coord_.sensors().metrics();
    char perf_buf[160];
    std::snprintf(perf_buf, sizeof(perf_buf), "Polls: %llu | Last: %.2f ms | Avg: %.2f ms | Max: %.2f ms | Provider Faults: %llu",
                  (unsigned long long)em.total_polls,
                  em.last_poll_duration_us / 1000.0,
                  em.avg_poll_duration_us / 1000.0,
                  em.max_poll_duration_us / 1000.0,
                  (unsigned long long)em.provider_fault_count);
    set_lv_row(health_list_, row++, {"Engine Metrics", em.provider_fault_count == 0 ? "NOMINAL" : "ISOLATED",
                                     "Real-Time Sensor Polling Telemetry", perf_buf});
    set_lv_row(health_list_, row++, {"Time-Series DB", "ACTIVE", coord_.tsdb().file_path(),
                                     std::to_string(coord_.tsdb().record_count()) + " CRC32-verified records (" + fmt_bytes(coord_.tsdb().file_size_bytes()) + ")"});
    set_lv_row(health_list_, row++, {"Remote Metrics", coord_.remote().is_running() ? "RUNNING" : "OFF",
                                     coord_.remote().endpoint_url(),
                                     coord_.remote().is_running() ? (std::to_string(coord_.remote().request_count()) + " requests served") : "Disabled by default (enable via Tools menu)"});
    trim_lv_rows(health_list_, row);
    SendMessageW(health_list_, WM_SETREDRAW, TRUE, 0);
}

void ClassicWindow::update_status_bar(const FullSystemState& st, const SensorSnapshot& snap) {
    char p0[64], p1[64], p2[64], p3[64], p4[64];
    std::snprintf(p0, sizeof(p0), " CPU: %.1f%% (%.0f MHz)", st.cpu.package_load_percent, st.cpu.effective_clock_mhz);
    if (!st.gpus.empty()) {
        const auto& g = st.gpus[0];
        if (g.temp_valid && g.power_valid) {
            std::snprintf(p1, sizeof(p1), " GPU: %s | %.0fW | %.0f%%", fmt_temp(g.temp_c).c_str(), g.power_w, g.gpu_util_percent);
        } else {
            std::snprintf(p1, sizeof(p1), " GPU: %.0f%% | %llu MB", g.gpu_util_percent, (unsigned long long)g.dedicated_vram_used_mb);
        }
    } else {
        std::snprintf(p1, sizeof(p1), " GPU: N/A");
    }
    double used_gb = static_cast<double>(st.memory.used_physical_bytes) / (1024.0 * 1024.0 * 1024.0);
    double tot_gb = static_cast<double>(st.memory.total_physical_bytes) / (1024.0 * 1024.0 * 1024.0);
    std::snprintf(p2, sizeof(p2), " RAM: %.1f / %.1f GB (%.0f%%)", used_gb, tot_gb, st.memory.load_percent);
    if (!st.storage.drives.empty() && st.storage.drives[0].temp_valid) {
        std::snprintf(p3, sizeof(p3), " Disk: %s | R/W %.1f MB/s", fmt_temp(st.storage.drives[0].temp_c).c_str(),
                      st.storage.total_read_mb_s + st.storage.total_write_mb_s);
    } else {
        std::snprintf(p3, sizeof(p3), " Disk I/O: %.1f MB/s", st.storage.total_read_mb_s + st.storage.total_write_mb_s);
    }
    std::snprintf(p4, sizeof(p4), " %zu Sensors | %s", snap.sensors.size(),
                  st.motherboard.security.is_elevated ? "Admin" : "User Mode");

    SendMessageW(status_bar_, SB_SETTEXTW, 0, reinterpret_cast<LPARAM>(win::utf8_to_wide(p0).c_str()));
    SendMessageW(status_bar_, SB_SETTEXTW, 1, reinterpret_cast<LPARAM>(win::utf8_to_wide(p1).c_str()));
    SendMessageW(status_bar_, SB_SETTEXTW, 2, reinterpret_cast<LPARAM>(win::utf8_to_wide(p2).c_str()));
    SendMessageW(status_bar_, SB_SETTEXTW, 3, reinterpret_cast<LPARAM>(win::utf8_to_wide(p3).c_str()));
    SendMessageW(status_bar_, SB_SETTEXTW, 4, reinterpret_cast<LPARAM>(win::utf8_to_wide(p4).c_str()));
}

void ClassicWindow::refresh_active_view(bool force_rebuild) {
    auto st = coord_.state_copy();
    auto snap_ptr = coord_.sensors().latest_snapshot();
    SensorSnapshot empty;
    const SensorSnapshot& snap = snap_ptr ? *snap_ptr : empty;

    if (!tree_populated_ && st.cpu.identity.logical_processors > 0) {
        populate_hardware_tree(st);
    }

    switch (active_view_) {
        case ClassicView::Summary:   populate_summary_props(st); break;
        case ClassicView::Sensors:   update_sensors_list(snap, force_rebuild); break;
        case ClassicView::Processes: update_processes_list(st); break;
        case ClassicView::Benchmark: update_bench_view(st); break;
        case ClassicView::Health:    update_health_list(st); break;
    }

    update_status_bar(st, snap);
    update_tray_tip(st);
    if (overlay_.is_visible()) overlay_.update(st, coord_.config().fahrenheit);
}

void ClassicWindow::sync_menu_checks() {
    if (!hmenu_) return;
    CheckMenuItem(hmenu_, IDM_OPT_FAHRENHEIT, coord_.config().fahrenheit ? MF_CHECKED : MF_UNCHECKED);
    CheckMenuItem(hmenu_, IDM_OPT_TOPMOST,    coord_.config().always_on_top ? MF_CHECKED : MF_UNCHECKED);
    CheckMenuItem(hmenu_, IDM_OPT_REDACT,     coord_.config().redact_serials_on_export ? MF_CHECKED : MF_UNCHECKED);
    CheckMenuItem(hmenu_, IDM_OPT_TRAY,       coord_.config().minimize_to_tray ? MF_CHECKED : MF_UNCHECKED);
    CheckMenuItem(hmenu_, IDM_TOOL_HUD,       overlay_.is_visible() ? MF_CHECKED : MF_UNCHECKED);
    CheckMenuItem(hmenu_, IDM_TOOL_REMOTE,    coord_.remote().is_running() ? MF_CHECKED : MF_UNCHECKED);

    uint32_t rate = coord_.sensors().polling_interval_ms();
    CheckMenuItem(hmenu_, IDM_SENS_RATE_500,  rate == 500  ? MF_CHECKED : MF_UNCHECKED);
    CheckMenuItem(hmenu_, IDM_SENS_RATE_1000, rate == 1000 ? MF_CHECKED : MF_UNCHECKED);
    CheckMenuItem(hmenu_, IDM_SENS_RATE_2000, rate == 2000 ? MF_CHECKED : MF_UNCHECKED);
}

void ClassicWindow::save_report_dialog(int format) {
    wchar_t file[MAX_PATH] = {};
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = hwnd_;
    ofn.lpstrFile = file;
    ofn.nMaxFile = MAX_PATH;
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST;

    if (format == 0) {
        wcscpy_s(file, L"IronSight_Report.html");
        ofn.lpstrFilter = L"HTML Diagnostic Report (*.html)\0*.html\0All Files (*.*)\0*.*\0";
        ofn.lpstrDefExt = L"html";
    } else if (format == 1) {
        wcscpy_s(file, L"IronSight_Snapshot.json");
        ofn.lpstrFilter = L"JSON Snapshot (*.json)\0*.json\0All Files (*.*)\0*.*\0";
        ofn.lpstrDefExt = L"json";
    } else {
        wcscpy_s(file, L"IronSight_Sensors.csv");
        ofn.lpstrFilter = L"CSV Sensor Log (*.csv)\0*.csv\0All Files (*.*)\0*.*\0";
        ofn.lpstrDefExt = L"csv";
    }

    if (!GetSaveFileNameW(&ofn)) return;
    std::string out = win::wide_to_utf8(file);
    auto st = coord_.state_copy();
    auto sp = coord_.sensors().latest_snapshot();
    if (!sp) return;

    bool ok = false;
    if (format == 0) ok = TimeSeriesStore::export_html_report(st, *sp, out, coord_.config().redact_serials_on_export);
    else if (format == 1) ok = TimeSeriesStore::export_json(st, *sp, out, coord_.config().redact_serials_on_export);
    else ok = TimeSeriesStore::export_csv(*sp, out);

    if (ok) {
        MessageBoxW(hwnd_, (L"Saved report successfully:\n" + std::wstring(file)).c_str(), L"IronSight", MB_ICONINFORMATION);
    } else {
        MessageBoxW(hwnd_, L"Failed to write report file.", L"IronSight Error", MB_ICONERROR);
    }
}

void ClassicWindow::copy_text(const std::string& text) {
    if (!OpenClipboard(hwnd_)) return;
    EmptyClipboard();
    std::wstring w = win::utf8_to_wide(text);
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, (w.size() + 1) * sizeof(wchar_t));
    if (mem) {
        if (void* p = GlobalLock(mem)) {
            std::memcpy(p, w.c_str(), (w.size() + 1) * sizeof(wchar_t));
            GlobalUnlock(mem);
            SetClipboardData(CF_UNICODETEXT, mem);
        } else {
            GlobalFree(mem);
        }
    }
    CloseClipboard();
}

void ClassicWindow::copy_selected_listview_rows(HWND lv, bool all_rows) {
    HWND hdr = ListView_GetHeader(lv);
    int ncols = hdr ? Header_GetItemCount(hdr) : 2;
    int nrows = ListView_GetItemCount(lv);
    std::ostringstream os;

    for (int r = 0; r < nrows; ++r) {
        if (!all_rows && !(ListView_GetItemState(lv, r, LVIS_SELECTED) & LVIS_SELECTED)) continue;
        for (int c = 0; c < ncols; ++c) {
            wchar_t buf[256] = {};
            ListView_GetItemText(lv, r, c, buf, 256);
            if (c > 0) os << "\t";
            os << win::wide_to_utf8(buf);
        }
        os << "\r\n";
    }
    if (!os.str().empty()) copy_text(os.str());
}

void ClassicWindow::handle_command(int cmd_id) {
    switch (cmd_id) {
        case IDM_VIEW_SUMMARY:   switch_view(ClassicView::Summary);   break;
        case IDM_VIEW_SENSORS:   switch_view(ClassicView::Sensors);   break;
        case IDM_VIEW_PROCESSES: switch_view(ClassicView::Processes); break;
        case IDM_VIEW_BENCH:     switch_view(ClassicView::Benchmark); break;
        case IDM_VIEW_HEALTH:    switch_view(ClassicView::Health);    break;

        case IDM_FILE_SAVE_HTML: save_report_dialog(0); break;
        case IDM_FILE_SAVE_JSON: save_report_dialog(1); break;
        case IDM_FILE_SAVE_CSV:  save_report_dialog(2); break;
        case IDM_FILE_COPY_SUM:  copy_selected_listview_rows(prop_list_, true); break;
        case IDM_FILE_OPEN_DIR:
            ShellExecuteW(nullptr, L"explore", win::utf8_to_wide(AppConfig::default_data_dir()).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            break;
        case IDM_FILE_EXIT:
        case IDM_TRAY_EXIT:
            DestroyWindow(hwnd_);
            break;

        case IDM_SENS_RESET:
            coord_.sensors().reset_all_stats();
            refresh_active_view(true);
            break;
        case IDM_SENS_RATE_500:
            coord_.config().polling_interval_ms = 500;
            coord_.sensors().set_polling_interval_ms(500);
            SetTimer(hwnd_, kTimerTick, 500, nullptr);
            sync_menu_checks();
            break;
        case IDM_SENS_RATE_1000:
            coord_.config().polling_interval_ms = 1000;
            coord_.sensors().set_polling_interval_ms(1000);
            SetTimer(hwnd_, kTimerTick, 1000, nullptr);
            sync_menu_checks();
            break;
        case IDM_SENS_RATE_2000:
            coord_.config().polling_interval_ms = 2000;
            coord_.sensors().set_polling_interval_ms(2000);
            SetTimer(hwnd_, kTimerTick, 2000, nullptr);
            sync_menu_checks();
            break;

        case IDM_OPT_FAHRENHEIT:
            coord_.config().fahrenheit = !coord_.config().fahrenheit;
            sync_menu_checks();
            refresh_active_view(true);
            break;
        case IDM_OPT_TOPMOST:
            coord_.config().always_on_top = !coord_.config().always_on_top;
            SetWindowPos(hwnd_, coord_.config().always_on_top ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
            sync_menu_checks();
            break;
        case IDM_OPT_REDACT:
            coord_.config().redact_serials_on_export = !coord_.config().redact_serials_on_export;
            sync_menu_checks();
            break;
        case IDM_OPT_TRAY:
            coord_.config().minimize_to_tray = !coord_.config().minimize_to_tray;
            sync_menu_checks();
            break;

        case IDM_TOOL_HUD:
        case IDM_TRAY_HUD: {
            bool nv = !overlay_.is_visible();
            overlay_.set_visible(nv);
            coord_.set_overlay_visible(nv);
            set_classic_toolbar_hud_checked(toolbar_, nv);
            sync_menu_checks();
            break;
        }
        case IDM_TOOL_REFRESH:
            coord_.refresh_once();
            tree_populated_ = false;
            refresh_active_view(true);
            break;
        case IDM_TOOL_PING: {
            coord_.run_connectivity_probe(coord_.config().ping_target);
            auto st = coord_.state_copy();
            wchar_t msg[256];
            swprintf_s(msg, L"Target: %S\nICMP Latency: %.1f ms\nJitter: %.1f ms\nDNS Resolution: %.1f ms",
                       st.network.last_ping_target.c_str(), st.network.last_ping_ms,
                       st.network.last_jitter_ms, st.network.last_dns_ms);
            MessageBoxW(hwnd_, msg, L"Connectivity Diagnostics", MB_ICONINFORMATION);
            break;
        }
        case IDM_TOOL_REMOTE: {
            if (coord_.remote().is_running()) {
                coord_.remote().stop();
                coord_.config().remote_enabled = false;
                MessageBoxW(hwnd_, L"Localhost Prometheus / JSON server stopped.", L"IronSight", MB_ICONINFORMATION);
            } else {
                bool ok = coord_.remote().start(coord_.config().remote_bind, coord_.config().remote_port, coord_.config().remote_token,
                    [this]() { return coord_.build_prometheus_metrics(); },
                    [this]() { return coord_.build_json_snapshot(coord_.config().redact_serials_on_export); });
                coord_.config().remote_enabled = ok;
                std::wstring msg = ok ? (L"Read-only Prometheus server listening on:\n" + win::utf8_to_wide(coord_.remote().endpoint_url()))
                                      : (L"Failed to start server:\n" + win::utf8_to_wide(coord_.remote().last_error()));
                MessageBoxW(hwnd_, msg.c_str(), L"IronSight Remote Metrics", ok ? MB_ICONINFORMATION : MB_ICONERROR);
            }
            sync_menu_checks();
            refresh_active_view();
            break;
        }
        case IDM_TOOL_BENCH_ALL:
            switch_view(ClassicView::Benchmark);
            coord_.benchmarks().start(BenchmarkType::AllSuites);
            break;

        case IDC_BTN_B_ALL:    coord_.benchmarks().start(BenchmarkType::AllSuites); break;
        case IDC_BTN_B_CPU1:   coord_.benchmarks().start(BenchmarkType::CpuSingleCore); break;
        case IDC_BTN_B_CPUM:   coord_.benchmarks().start(BenchmarkType::CpuMultiCore); break;
        case IDC_BTN_B_MEM:    coord_.benchmarks().start(BenchmarkType::MemoryBandwidthLatency); break;
        case IDC_BTN_B_DISK:   coord_.benchmarks().start(BenchmarkType::StorageSequentialRandom); break;
        case IDC_BTN_B_GPU:    coord_.benchmarks().start(BenchmarkType::GpuCompute); break;
        case IDC_BTN_B_CANCEL: coord_.benchmarks().cancel(); break;
        case IDC_BTN_B_REC:    coord_.toggle_gaming_recording(); refresh_active_view(); break;

        case IDM_TRAY_SHOW:
            ShowWindow(hwnd_, SW_RESTORE);
            SetForegroundWindow(hwnd_);
            coord_.sensors().set_low_power_mode(false);
            break;

        case IDM_HELP_ABOUT:
            MessageBoxW(hwnd_,
                L"IronSight v1.0.0\n"
                L"Native C17 / C++23 Hardware Monitor, Diagnostics & Benchmark Suite\n\n"
                L"Zero third-party runtime dependencies. Zero telemetry. Offline by default.\n"
                L"Licensed under the MIT License.",
                L"About IronSight", MB_ICONINFORMATION);
            break;
    }
}

void ClassicWindow::handle_listview_context_menu(HWND lv, POINT screen_pt) {
    int sel = ListView_GetNextItem(lv, -1, LVNI_SELECTED);
    HMENU m = CreatePopupMenu();
    if (sel >= 0) {
        AppendMenuW(m, MF_STRING, IDM_CTX_COPY_VAL, L"Copy Value");
        AppendMenuW(m, MF_STRING, IDM_CTX_COPY_ROW, L"Copy Row");
    }
    AppendMenuW(m, MF_STRING, IDM_CTX_COPY_ALL, L"Copy Entire Table");

    if (lv == sensor_list_) {
        AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(m, MF_STRING, IDM_SENS_RESET, L"Reset Min / Max / Avg");
        AppendMenuW(m, MF_STRING, IDM_FILE_SAVE_CSV, L"Export CSV...");
    } else if (lv == proc_list_ && sel >= 0 && static_cast<size_t>(sel) < proc_row_pids_.size()) {
        AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(m, MF_STRING, IDM_CTX_PRIO_HIGH, L"Priority: High");
        AppendMenuW(m, MF_STRING, IDM_CTX_PRIO_NORM, L"Priority: Normal");
        AppendMenuW(m, MF_STRING, IDM_CTX_PRIO_LOW,  L"Priority: Below Normal");
        AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(m, MF_STRING, IDM_CTX_END_PROC,  L"End Process...");
    }

    int cmd = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON, screen_pt.x, screen_pt.y, 0, hwnd_, nullptr);
    DestroyMenu(m);

    if (cmd == IDM_CTX_COPY_VAL && sel >= 0) {
        wchar_t buf[256] = {};
        ListView_GetItemText(lv, sel, 1, buf, 256);
        copy_text(win::wide_to_utf8(buf));
    } else if (cmd == IDM_CTX_COPY_ROW) {
        copy_selected_listview_rows(lv, false);
    } else if (cmd == IDM_CTX_COPY_ALL) {
        copy_selected_listview_rows(lv, true);
    } else if (cmd == IDM_SENS_RESET || cmd == IDM_FILE_SAVE_CSV) {
        handle_command(cmd);
    } else if (lv == proc_list_ && sel >= 0 && static_cast<size_t>(sel) < proc_row_pids_.size()) {
        uint32_t pid = proc_row_pids_[static_cast<size_t>(sel)];
        std::string err;
        if (cmd == IDM_CTX_END_PROC) {
            std::wstring q = L"Terminate process PID " + std::to_wstring(pid) + L"?\nCritical Windows system processes are protected.";
            if (MessageBoxW(hwnd_, q.c_str(), L"End Process", MB_YESNO | MB_ICONWARNING) == IDYES) {
                if (!coord_.terminate_process(pid, err)) {
                    MessageBoxW(hwnd_, win::utf8_to_wide(err).c_str(), L"IronSight", MB_ICONERROR);
                }
            }
        } else if (cmd == IDM_CTX_PRIO_HIGH) {
            coord_.set_process_priority(pid, HIGH_PRIORITY_CLASS, err);
        } else if (cmd == IDM_CTX_PRIO_NORM) {
            coord_.set_process_priority(pid, NORMAL_PRIORITY_CLASS, err);
        } else if (cmd == IDM_CTX_PRIO_LOW) {
            coord_.set_process_priority(pid, BELOW_NORMAL_PRIORITY_CLASS, err);
        }
    }
}

LRESULT ClassicWindow::handle_custom_draw(LPNMLVCUSTOMDRAW cd) {
    if (cd->nmcd.dwDrawStage == CDDS_PREPAINT) return CDRF_NOTIFYITEMDRAW;
    if (cd->nmcd.dwDrawStage == CDDS_ITEMPREPAINT) {
        size_t row = static_cast<size_t>(cd->nmcd.dwItemSpec);
        if (cd->nmcd.hdr.hwndFrom == sensor_list_ && row < sensor_row_is_header_.size()) {
            if (sensor_row_is_header_[row]) {
                cd->clrTextBk = RGB(236, 242, 249);
                cd->clrText = RGB(15, 58, 122);
                SelectObject(cd->nmcd.hdc, bold_font_);
                return CDRF_NEWFONT;
            }
        }
        if ((row % 2) == 1) {
            cd->clrTextBk = RGB(248, 250, 252);
        } else {
            cd->clrTextBk = RGB(255, 255, 255);
        }
        return CDRF_NEWFONT;
    }
    return CDRF_DODEFAULT;
}

void ClassicWindow::setup_tray() {
    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = hwnd_;
    nid.uID = kTrayId;
    nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    nid.uCallbackMessage = kMsgTray;
    nid.hIcon = LoadIconW(hinst_, MAKEINTRESOURCEW(101));
    if (!nid.hIcon) nid.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    wcscpy_s(nid.szTip, L"IronSight Hardware Monitor");
    if (Shell_NotifyIconW(NIM_ADD, &nid)) tray_added_ = true;
}

void ClassicWindow::remove_tray() {
    if (!tray_added_) return;
    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = hwnd_;
    nid.uID = kTrayId;
    Shell_NotifyIconW(NIM_DELETE, &nid);
    tray_added_ = false;
}

void ClassicWindow::update_tray_tip(const FullSystemState& st) {
    if (!tray_added_) return;
    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = hwnd_;
    nid.uID = kTrayId;
    nid.uFlags = NIF_TIP;
    if (!st.gpus.empty() && st.gpus[0].temp_valid) {
        swprintf_s(nid.szTip, L"IronSight | CPU %.0f%% | GPU %.0f\u00B0C | RAM %.0f%%",
                   st.cpu.package_load_percent, st.gpus[0].temp_c, st.memory.load_percent);
    } else {
        swprintf_s(nid.szTip, L"IronSight | CPU %.0f%% | RAM %.0f%%",
                   st.cpu.package_load_percent, st.memory.load_percent);
    }
    Shell_NotifyIconW(NIM_MODIFY, &nid);
}

bool ClassicWindow::capture_screenshot_png(const std::string& path) {
    if (!hwnd_) return false;
    RECT rc{};
    GetWindowRect(hwnd_, &rc);
    int w = rc.right - rc.left;
    int h = rc.bottom - rc.top;
    if (w <= 0 || h <= 0) return false;

    HDC scr_dc = GetDC(nullptr);
    HDC mem_dc = CreateCompatibleDC(scr_dc);
    HBITMAP hbmp = CreateCompatibleBitmap(scr_dc, w, h);
    HGDIOBJ old = SelectObject(mem_dc, hbmp);

    /* PrintWindow with PW_RENDERFULLCONTENT (2) captures classic Win32 frame + menus + GDI+ toolbar + ComCtl32 controls */
    PrintWindow(hwnd_, mem_dc, 2);

    bool ok = false;
    IWICImagingFactory* wic = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))) && wic) {
        IWICBitmap* wbmp = nullptr;
        if (SUCCEEDED(wic->CreateBitmapFromHBITMAP(hbmp, nullptr, WICBitmapIgnoreAlpha, &wbmp)) && wbmp) {
            IWICStream* stream = nullptr;
            if (SUCCEEDED(wic->CreateStream(&stream)) && stream) {
                std::wstring wp = win::utf8_to_wide(path);
                if (SUCCEEDED(stream->InitializeFromFilename(wp.c_str(), GENERIC_WRITE))) {
                    IWICBitmapEncoder* enc = nullptr;
                    if (SUCCEEDED(wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &enc)) && enc) {
                        if (SUCCEEDED(enc->Initialize(stream, WICBitmapEncoderNoCache))) {
                            IWICBitmapFrameEncode* frame = nullptr;
                            if (SUCCEEDED(enc->CreateNewFrame(&frame, nullptr)) && frame) {
                                if (SUCCEEDED(frame->Initialize(nullptr))) {
                                    frame->SetSize(static_cast<UINT>(w), static_cast<UINT>(h));
                                    WICPixelFormatGUID pf = GUID_WICPixelFormat32bppBGRA;
                                    frame->SetPixelFormat(&pf);
                                    if (SUCCEEDED(frame->WriteSource(wbmp, nullptr)) && SUCCEEDED(frame->Commit()) && SUCCEEDED(enc->Commit())) {
                                        ok = true;
                                    }
                                }
                                frame->Release();
                            }
                        }
                        enc->Release();
                    }
                }
                stream->Release();
            }
            wbmp->Release();
        }
        wic->Release();
    }

    SelectObject(mem_dc, old);
    DeleteObject(hbmp);
    DeleteDC(mem_dc);
    ReleaseDC(nullptr, scr_dc);
    return ok;
}

LRESULT CALLBACK ClassicWindow::wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    ClassicWindow* self = reinterpret_cast<ClassicWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        self = static_cast<ClassicWindow*>(cs->lpCreateParams);
        self->hwnd_ = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    if (!self) return DefWindowProcW(hwnd, msg, wp, lp);
    return self->handle_message(msg, wp, lp);
}

LRESULT ClassicWindow::handle_message(UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_SIZE:
            if (wp == SIZE_MINIMIZED) {
                coord_.sensors().set_low_power_mode(true);
                if (coord_.config().minimize_to_tray && !overlay_.is_visible()) ShowWindow(hwnd_, SW_HIDE);
            } else {
                coord_.sensors().set_low_power_mode(false);
                layout_controls();
            }
            return 0;

        case WM_TIMER:
            if (wp == kTimerTick) {
                if (IsWindowVisible(hwnd_) && !IsIconic(hwnd_)) {
                    refresh_active_view(false);
                } else if (overlay_.is_visible()) {
                    overlay_.update(coord_.state_copy(), coord_.config().fahrenheit);
                }
            }
            return 0;

        case WM_COMMAND: {
            int id = LOWORD(wp);
            int code = HIWORD(wp);
            if (id == IDC_FILTER_EDIT && code == EN_CHANGE && (active_view_ == ClassicView::Sensors || active_view_ == ClassicView::Processes)) {
                wchar_t buf[128] = {};
                GetWindowTextW(filter_edit_, buf, 128);
                filter_text_ = win::wide_to_utf8(buf);
                refresh_active_view(true);
                return 0;
            }
            handle_command(id);
            return 0;
        }

        case WM_NOTIFY: {
            auto* hdr = reinterpret_cast<LPNMHDR>(lp);
            if (hdr->hwndFrom == hw_tree_ && hdr->code == TVN_SELCHANGEDW) {
                auto* tv = reinterpret_cast<LPNMTREEVIEWW>(lp);
                auto it = tree_keys_.find(tv->itemNew.hItem);
                if (it != tree_keys_.end()) {
                    selected_tree_key_ = it->second;
                    populate_summary_props(coord_.state_copy());
                }
                return 0;
            }
            if (hdr->hwndFrom == proc_list_ && hdr->code == LVN_COLUMNCLICK) {
                auto* lv = reinterpret_cast<LPNMLISTVIEW>(lp);
                if (proc_sort_col_ == lv->iSubItem) proc_sort_desc_ = !proc_sort_desc_;
                else { proc_sort_col_ = lv->iSubItem; proc_sort_desc_ = (lv->iSubItem != 0); }
                update_processes_list(coord_.state_copy());
                return 0;
            }
            if (hdr->code == NM_CUSTOMDRAW &&
                (hdr->hwndFrom == sensor_list_ || hdr->hwndFrom == prop_list_ ||
                 hdr->hwndFrom == proc_list_ || hdr->hwndFrom == bench_list_ || hdr->hwndFrom == health_list_)) {
                return handle_custom_draw(reinterpret_cast<LPNMLVCUSTOMDRAW>(lp));
            }
            if (hdr->code == NM_RCLICK &&
                (hdr->hwndFrom == sensor_list_ || hdr->hwndFrom == prop_list_ ||
                 hdr->hwndFrom == proc_list_ || hdr->hwndFrom == bench_list_ || hdr->hwndFrom == health_list_)) {
                POINT pt{};
                GetCursorPos(&pt);
                handle_listview_context_menu(hdr->hwndFrom, pt);
                return 0;
            }
            return 0;
        }

        case WM_KEYDOWN:
            if (wp == VK_F1) switch_view(ClassicView::Summary);
            else if (wp == VK_F2) switch_view(ClassicView::Sensors);
            else if (wp == VK_F3) switch_view(ClassicView::Processes);
            else if (wp == VK_F4) switch_view(ClassicView::Benchmark);
            else if (wp == VK_F5) switch_view(ClassicView::Health);
            else if (wp == VK_F6) handle_command(IDM_TOOL_REFRESH);
            return 0;

        case WM_DEVICECHANGE:
        case WM_POWERBROADCAST:
            coord_.notify_hardware_change();
            tree_populated_ = false;
            return TRUE;

        case kMsgTray:
            if (lp == WM_LBUTTONUP || lp == WM_LBUTTONDBLCLK) {
                handle_command(IDM_TRAY_SHOW);
            } else if (lp == WM_RBUTTONUP) {
                HMENU m = CreatePopupMenu();
                AppendMenuW(m, MF_STRING, IDM_TRAY_SHOW, L"Open IronSight");
                AppendMenuW(m, MF_STRING, IDM_TRAY_HUD, overlay_.is_visible() ? L"Hide HUD Overlay" : L"Show HUD Overlay");
                AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
                AppendMenuW(m, MF_STRING, IDM_TRAY_EXIT, L"Exit");
                POINT pt{}; GetCursorPos(&pt);
                SetForegroundWindow(hwnd_);
                TrackPopupMenu(m, TPM_RIGHTBUTTON, pt.x, pt.y, 0, hwnd_, nullptr);
                DestroyMenu(m);
            }
            return 0;

        case WM_DESTROY:
            KillTimer(hwnd_, kTimerTick);
            remove_tray();
            overlay_.destroy();
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd_, msg, wp, lp);
}

} // namespace ironsight::ui
