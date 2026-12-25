#pragma once
#include <cstdint>
#include <string>

namespace openpc6 {

struct ServerOptions {
    std::string bind_host = "127.0.0.1";
    uint16_t port = 8765;
    bool open_browser = true;
    bool auto_sim = false;
    std::string initial_map_file;
};

int run_studio_server(const ServerOptions& opts);

} // namespace openpc6
