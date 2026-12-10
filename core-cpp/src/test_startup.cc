#include "state/startup.hpp"

#include <iostream>

int main() {
    try {
        sen322::StartupConfig cfg;
        auto res = sen322::hydrate_redis(cfg);
        std::cout << "Hydration OK\n"
                  << "  lua_sha:              " << res.lua_sha << "\n"
                  << "  courses_hydrated:     " << res.courses_hydrated << "\n"
                  << "  enrollments_hydrated: " << res.enrollments_hydrated << "\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "Hydration failed: " << e.what() << "\n";
        return 1;
    }
}
