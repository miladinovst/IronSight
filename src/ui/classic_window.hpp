#pragma once

#include "ironsight/engine.hpp"
#include "ui/overlay_window.hpp"

#include <windows.h>
#include <commctrl.h>
#include <string>
#include <unordered_map>
#include <vector>

namespace ironsight::ui {

enum class ClassicView {
    Summary = 0,
    Sensors,
    Processes,
    Benchmark,
    Health
};

class ClassicWindow {
public:
    explicit ClassicWindow(MonitorCoordinator& coord);
    ~ClassicWindow();

    bool create(HINSTANCE hinst, int show_cmd);
    int run_message_loop();
    void switch_view(ClassicView view);
    bool capture_screenshot_png(const std::string& path);

private:
    static LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    LRESULT handle_message(UINT msg, WPARAM wp, LPARAM lp);

    void create_menus();
    void create_child_controls();
    void layout_controls();
    void refresh_active_view(bool force_rebuild = false);

    /* View builders / updaters */
    void populate_hardware_tree(const FullSystemState& st);
    void populate_summary_props(const FullSystemState& st);
    void update_sensors_list(const SensorSnapshot& snap, bool force_rebuild);
    void update_processes_list(const FullSystemState& st);
    void update_bench_view(const FullSystemState& st);
    void update_health_list(const FullSystemState& st);
    void update_status_bar(const FullSystemState& st, const SensorSnapshot& snap);

    /* Commands & helpers */
    void handle_command(int cmd_id);
    void handle_listview_context_menu(HWND lv, POINT screen_pt);
    LRESULT handle_custom_draw(LPNMLVCUSTOMDRAW cd);
    void save_report_dialog(int format); /* 0=HTML, 1=JSON, 2=CSV */
    void copy_text(const std::string& text);
    void copy_selected_listview_rows(HWND lv, bool all_rows);
    void setup_tray();
    void remove_tray();
    void update_tray_tip(const FullSystemState& st);
    void sync_menu_checks();
    std::string fmt_temp(double c) const;

    MonitorCoordinator& coord_;
    OverlayWindow overlay_;
    HINSTANCE hinst_ = nullptr;
    HWND hwnd_ = nullptr;
    HMENU hmenu_ = nullptr;
    HFONT ui_font_ = nullptr;
    HFONT bold_font_ = nullptr;
    ULONG_PTR gdiplus_token_ = 0;
    bool tray_added_ = false;

    /* Child controls */
    HWND toolbar_ = nullptr;
    HWND filter_label_ = nullptr;
    HWND filter_edit_ = nullptr;
    HWND status_bar_ = nullptr;

    /* View 0: Classic HWiNFO Summary (TreeView + Property ListView) */
    HWND hw_tree_ = nullptr;
    HWND prop_list_ = nullptr;
    bool tree_populated_ = false;
    std::string selected_tree_key_ = "root";
    std::unordered_map<HTREEITEM, std::string> tree_keys_;

    /* View 1: Classic HWiNFO Sensors Spreadsheet */
    HWND sensor_list_ = nullptr;
    std::vector<bool> sensor_row_is_header_;
    std::vector<std::string> sensor_row_ids_;
    std::string last_sensor_filter_;

    /* View 2: Classic Task Manager Processes */
    HWND proc_list_ = nullptr;
    int proc_sort_col_ = 2; /* CPU % */
    bool proc_sort_desc_ = true;
    std::vector<uint32_t> proc_row_pids_;

    /* View 3: Classic Benchmark & Gaming Panel */
    HWND bench_panel_ = nullptr;
    HWND btn_b_all_ = nullptr, btn_b_cpu1_ = nullptr, btn_b_cpum_ = nullptr;
    HWND btn_b_mem_ = nullptr, btn_b_disk_ = nullptr, btn_b_gpu_ = nullptr;
    HWND btn_b_cancel_ = nullptr, btn_b_rec_ = nullptr;
    HWND bench_progress_ = nullptr;
    HWND bench_status_lbl_ = nullptr;
    HWND bench_list_ = nullptr;

    /* View 4: Classic Health, Diagnostics & Alerts */
    HWND health_list_ = nullptr;

    ClassicView active_view_ = ClassicView::Summary;
    std::string filter_text_;
};

} // namespace ironsight::ui
