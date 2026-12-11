#include "solver/scheduler.hpp"

#include <chrono>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <string>
#include <unordered_map>

namespace {

std::string json_escape(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 4);
    for (char c : s) {
        if (c == '"') out += "\\\"";
        else if (c == '\\') out += "\\\\";
        else out += c;
    }
    return out;
}

std::unordered_map<std::string, int> parse_assignments(const std::string& raw) {
    std::unordered_map<std::string, int> out;
    std::istringstream ss(raw);
    std::string pair;
    while (std::getline(ss, pair, ',')) {
        auto eq = pair.find('=');
        if (eq == std::string::npos) continue;
        std::string code = pair.substr(0, eq);
        int lec = std::stoi(pair.substr(eq + 1));
        if (!code.empty() && lec >= 1) out[code] = lec;
    }
    return out;
}

} // namespace

int main(int argc, char** argv) {
    int semester = 1;
    int num_rooms = 11;
    bool print_defaults = false;
    std::string assign_str;
    std::uint64_t seed = static_cast<std::uint64_t>(
        std::chrono::high_resolution_clock::now().time_since_epoch().count()
    );

    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--semester" && i + 1 < argc) semester = std::stoi(argv[++i]);
        else if (a == "--seed" && i + 1 < argc) seed = std::stoull(argv[++i]);
        else if (a == "--rooms" && i + 1 < argc) num_rooms = std::stoi(argv[++i]);
        else if (a == "--assign" && i + 1 < argc) assign_str = argv[++i];
        else if (a == "--defaults") print_defaults = true;
    }
    if (semester != 1 && semester != 2) semester = 1;

    if (print_defaults) {
        auto courses = sen322::timetable::se_curriculum(semester);
        auto rooms = sen322::timetable::default_rooms();
        std::cout << "{\"semester\":" << semester
                  << ",\"max_rooms\":" << rooms.size()
                  << ",\"default_lecturers\":14,\"courses\":[";
        for (std::size_t i = 0; i < courses.size(); ++i) {
            const auto& c = courses[i];
            if (i > 0) std::cout << ",";
            std::cout << "{"
                      << "\"code\":\"" << json_escape(c.code) << "\","
                      << "\"title\":\"" << json_escape(c.title) << "\","
                      << "\"level\":" << c.level << ","
                      << "\"units\":" << c.units << ","
                      << "\"lecturer_id\":" << c.lecturer_id << ","
                      << "\"needs_lab\":" << (c.needs_lab ? "true" : "false")
                      << "}";
        }
        std::cout << "]}\n";
        return 0;
    }

    auto overrides = parse_assignments(assign_str);
    auto res = sen322::timetable::solve_timetable(semester, seed, num_rooms, overrides);

    std::cout << std::fixed << std::setprecision(2)
              << "{"
              << "\"ok\":" << (res.ok ? "true" : "false") << ","
              << "\"semester\":" << res.semester << ","
              << "\"num_rooms\":" << num_rooms << ","
              << "\"seed\":" << res.seed << ","
              << "\"elapsed_us\":" << res.elapsed_us << ","
              << "\"elapsed_ms\":" << (res.elapsed_us / 1000.0) << ","
              << "\"backtracks\":" << res.backtracks << ","
              << "\"course_count\":" << res.slots.size() << ","
              << "\"verify\":{"
              << "\"room_clashes\":" << res.verify.room_clashes << ","
              << "\"lecturer_clashes\":" << res.verify.lecturer_clashes << ","
              << "\"level_clashes\":" << res.verify.level_clashes << ","
              << "\"capacity_violations\":" << res.verify.capacity_violations << ","
              << "\"lab_violations\":" << res.verify.lab_violations
              << "},\"slots\":[";

    for (std::size_t i = 0; i < res.slots.size(); ++i) {
        const auto& s = res.slots[i];
        if (i > 0) std::cout << ",";
        std::cout << "{"
                  << "\"code\":\"" << json_escape(s.course.code) << "\","
                  << "\"title\":\"" << json_escape(s.course.title) << "\","
                  << "\"level\":" << s.course.level << ","
                  << "\"units\":" << s.course.units << ","
                  << "\"lecturer\":\"Lecturer " << s.course.lecturer_id << "\","
                  << "\"lecturer_id\":" << s.course.lecturer_id << ","
                  << "\"room\":\"" << json_escape(s.room) << "\","
                  << "\"day\":" << s.day << ","
                  << "\"start_hour\":" << s.start_hour << ","
                  << "\"end_hour\":" << s.end_hour << ","
                  << "\"is_elective\":" << (s.course.is_elective ? "true" : "false")
                  << "}";
    }
    std::cout << "]}\n";
    return 0;
}
