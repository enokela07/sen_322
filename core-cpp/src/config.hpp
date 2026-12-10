#pragma once

#include <atomic>
#include <cstddef>
#include <cstdlib>
#include <stdexcept>
#include <string>

namespace sen322 {

struct RuntimeState {
    std::string reg_mode = "write-behind"; // "write-behind" | "direct"
    std::string jwt_secret;
    std::string lua_sha;
    std::string stream_key = "reg:stream";
    std::string group_name = "reg_workers";
    std::atomic<std::size_t> reg_requests{0};

    static RuntimeState& instance() {
        static RuntimeState s;
        return s;
    }

    void load_from_env() {
        if (const char* m = std::getenv("REG_MODE")) {
            std::string val(m);
            if (val == "direct" || val == "write-behind") {
                reg_mode = val;
            }
        }
        const char* secret = std::getenv("JWT_SECRET");
        if (!secret || std::string(secret).size() < 32) {
            throw std::runtime_error(
                "JWT_SECRET must be set to a secret containing at least 32 characters"
            );
        }
        jwt_secret = secret;
    }
};

} // namespace sen322
