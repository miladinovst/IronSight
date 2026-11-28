#pragma once

#include "ironsight/hardware_state.hpp"
#include <windows.h>
#include <string>

namespace ironsight::ui {

class OverlayWindow {
public:
    OverlayWindow() = default;
    ~OverlayWindow();

    bool create(HINSTANCE hinst);
    void destroy();
    void set_visible(bool visible);
    bool is_visible() const { return visible_; }
    void update(const FullSystemState& state, bool fahrenheit);

private:
    static LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    void paint();

    HWND hwnd_ = nullptr;
    bool visible_ = false;
    std::string lines_[6];
    double fps_ = 0.0;
};

} // namespace ironsight::ui
