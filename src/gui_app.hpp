#pragma once
#include <string>

namespace openpc6 {

struct GuiLaunchOptions {
    bool auto_sim = false;
    std::string initial_map_path;
    int initial_tab = 0; // 0=Map, 1=Telemetry, 2=Device, 3=Debug, 4=Firmware
    int width = 1280;
    int height = 780;
};

int run_fltk_studio(const GuiLaunchOptions& opts);

} // namespace openpc6
