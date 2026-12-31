// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <unistd.h>   // mkdtemp on macOS

#include <catch2/interfaces/catch_interfaces_capture.hpp>

#include <cstdlib>
#include <filesystem>
#include <map>
#include <stdexcept>
#include <string>

/// @p name in a directory of the running test case's own: ctest runs the cases
/// side by side, each in a process of its own, and two of them may use one name.
/// The directories go when the process ends.
inline std::string tmpPath(const char* name) {
    struct Dirs {
        std::map<std::string, std::string> of;
        ~Dirs() {
            std::error_code ec;
            for (const auto& d : of) std::filesystem::remove_all(d.second, ec);
        }
    };
    static Dirs dirs;
    std::string& dir = dirs.of[Catch::getResultCapture().getCurrentTestName()];
    if (dir.empty()) {
        std::string made = (std::filesystem::temp_directory_path() / "beatflow_XXXXXX").string();
        if (!mkdtemp(made.data())) throw std::runtime_error("no temporary directory");
        dir = made;
    }
    return dir + "/" + name;
}
