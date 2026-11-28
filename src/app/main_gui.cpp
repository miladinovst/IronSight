#include <windows.h>
#include <shellapi.h>
#include <chrono>
#include <string>
#include <thread>

#include "ironsight/engine.hpp"
#include "platform/win_helpers.hpp"
#include "ui/classic_window.hpp"

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE /*hPrevInstance*/, PWSTR pCmdLine, int nCmdShow) {
    HRESULT com_hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    std::string screenshot_path;
    std::string view_arg = "summary";
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(pCmdLine ? pCmdLine : L"", &argc);
    if (argv) {
        for (int i = 0; i + 1 < argc; ++i) {
            if (wcscmp(argv[i], L"--screenshot") == 0) {
                screenshot_path = ironsight::win::wide_to_utf8(argv[i + 1]);
            } else if (wcscmp(argv[i], L"--view") == 0) {
                view_arg = ironsight::win::wide_to_utf8(argv[i + 1]);
            }
        }
        LocalFree(argv);
    }

    ironsight::MonitorCoordinator coordinator;
    coordinator.initialize();
    coordinator.refresh_once();
    coordinator.start();

    int exit_code = 0;
    {
        ironsight::ui::ClassicWindow window(coordinator);
        if (window.create(hInstance, screenshot_path.empty() ? nCmdShow : SW_SHOWNORMAL)) {
            if (view_arg == "sensors") window.switch_view(ironsight::ui::ClassicView::Sensors);
            else if (view_arg == "processes") window.switch_view(ironsight::ui::ClassicView::Processes);
            else if (view_arg == "bench") window.switch_view(ironsight::ui::ClassicView::Benchmark);
            else if (view_arg == "health") window.switch_view(ironsight::ui::ClassicView::Health);

            if (!screenshot_path.empty()) {
                for (int k = 0; k < 4; ++k) {
                    coordinator.refresh_once();
                    MSG msg{};
                    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
                        TranslateMessage(&msg);
                        DispatchMessageW(&msg);
                    }
                    std::this_thread::sleep_for(std::chrono::milliseconds(250));
                }
                exit_code = window.capture_screenshot_png(screenshot_path) ? 0 : 1;
            } else {
                exit_code = window.run_message_loop();
            }
        } else {
            MessageBoxW(nullptr, L"Failed to create IronSight window.", L"IronSight Error", MB_ICONERROR);
            exit_code = 1;
        }
    }

    coordinator.shutdown();
    if (SUCCEEDED(com_hr)) CoUninitialize();
    return exit_code;
}
