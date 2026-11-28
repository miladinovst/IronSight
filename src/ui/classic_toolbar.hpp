#pragma once

#include <windows.h>

namespace ironsight::ui {

constexpr int IDM_VIEW_SUMMARY   = 1001;
constexpr int IDM_VIEW_SENSORS   = 1002;
constexpr int IDM_VIEW_PROCESSES = 1003;
constexpr int IDM_VIEW_BENCH     = 1004;
constexpr int IDM_VIEW_HEALTH    = 1005;

constexpr int IDM_FILE_SAVE_HTML = 1101;
constexpr int IDM_FILE_SAVE_JSON = 1102;
constexpr int IDM_FILE_SAVE_CSV  = 1103;
constexpr int IDM_FILE_COPY_SUM  = 1104;
constexpr int IDM_FILE_OPEN_DIR  = 1105;
constexpr int IDM_FILE_EXIT      = 1106;

constexpr int IDM_SENS_RESET     = 1201;
constexpr int IDM_SENS_RATE_500  = 1202;
constexpr int IDM_SENS_RATE_1000 = 1203;
constexpr int IDM_SENS_RATE_2000 = 1204;

constexpr int IDM_OPT_FAHRENHEIT = 1301;
constexpr int IDM_OPT_TOPMOST    = 1302;
constexpr int IDM_OPT_REDACT     = 1303;
constexpr int IDM_OPT_TRAY       = 1304;

constexpr int IDM_TOOL_HUD       = 1401;
constexpr int IDM_TOOL_REFRESH   = 1402;
constexpr int IDM_TOOL_PING      = 1403;
constexpr int IDM_TOOL_REMOTE    = 1404;
constexpr int IDM_TOOL_BENCH_ALL = 1405;

constexpr int IDM_HELP_ABOUT     = 1501;

HWND create_classic_toolbar(HWND parent, HINSTANCE hinst);
void set_classic_toolbar_active(HWND toolbar, int active_cmd_id);
void set_classic_toolbar_hud_checked(HWND toolbar, bool checked);
int  classic_toolbar_height();

} // namespace ironsight::ui
