#pragma once

#include <vector>

#include "wallflow/monitors.hpp"

namespace wallflow::win {

// The monitors Windows shows the desktop on right now (EnumDisplayMonitors), with their
// stable ids and scaling. A mirrored ("Duplicate") pair counts as one monitor.
std::vector<MonitorInfo> list_monitors();

}  // namespace wallflow::win
