#pragma once

#include <cstdlib>
#include <string>

namespace sen322 {

struct RuntimeState {
    std::string reg_mode = "write-behind"; // "write-behind" | "direct"
    std::string jwt_secret = "sen322-dev-secret-change-me";
    std::string lua_sha;
    std::string stream_key = "reg:stream";
    std::string group_name = "reg_workers";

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
        if (const char* s = std::getenv("JWT_SECRET"); s && *s) {
            jwt_secret = s;
        }
    }
};

} // namespace sen322
