#pragma once

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <random>
#include <string>
#include <unordered_map>
#include <vector>

namespace sen322::timetable {

struct Room {
    int id;
    std::string code;
    int capacity;
    bool is_lab;
};

struct Course {
    std::string code;
    std::string title;
    int level;       // 100, 200, 300, 400
    int semester;    // 1 or 2
    int units;       // 1..3 hours
    int expected;    // expected students
    int lecturer_id; // 1..14 ("Lecturer N")
    bool needs_lab;
    bool is_elective;
};

struct ScheduledSlot {
    Course course;
    std::string room;
    int day;        // 1=Mon .. 5=Fri
    int start_hour; // 9..16
    int end_hour;   // 10..17
};

struct VerifyReport {
    int room_clashes = 0;
    int lecturer_clashes = 0;
    int level_clashes = 0;
    int capacity_violations = 0;
    int lab_violations = 0;
};

struct SolveResult {
    bool ok = false;
    int semester = 1;
    std::uint64_t seed = 0;
    double elapsed_us = 0.0;
    int backtracks = 0;
    std::vector<ScheduledSlot> slots;
    VerifyReport verify;
};

inline std::vector<Room> default_rooms() {
    return {
        {0, "Hall A",      260, false},
        {1, "Hall B",      220, false},
        {2, "Room 101",    180, false},
        {3, "Room 102",    160, false},
        {4, "Room 201",    140, false},
        {5, "Room 202",    120, false},
        {6, "Room 301",    100, false},
        {7, "Room 302",     80, false},
        {8, "SE Lab 1",    150, true},
        {9, "SE Lab 2",    120, true},
        {10, "Physics Lab",180, true},
    };
}

inline std::vector<Course> se_curriculum(int semester) {
    if (semester == 1) {
        return {
            // 100L First Semester (7 courses)
            {"COS 101", "Introduction to Computing Sciences",                   100, 1, 3, 210,  1, false, false},
            {"GET 101", "Engineer in Society",                                  100, 1, 2, 210,  2, false, false},
            {"GST 111", "Communication in English",                             100, 1, 2, 210,  3, false, false},
            {"MTH 101", "Elementary Mathematics I - Algebra & Trigonometry",    100, 1, 2, 210,  4, false, false},
            {"PHY 101", "General Physics I - Mechanics",                        100, 1, 2, 210,  5, false, false},
            {"PHY 107", "General Practical Physics I",                          100, 1, 1, 160,  5, true,  false},
            {"STA 111", "Descriptive Statistics",                               100, 1, 3, 210,  6, false, false},

            // 200L First Semester (7 courses)
            {"CSC 203", "Discrete Structures",                                  200, 1, 2, 150,  7, false, false},
            {"IFT 203", "Introduction to Web Technology",                       200, 1, 2, 150,  8, false, false},
            {"IFT 211", "Digital Logic Design",                                 200, 1, 2, 150,  9, false, false},
            {"SEN 203", "Software Engineering Process",                         200, 1, 2, 150, 10, false, false},
            {"SEN 207", "Software Requirements and Design",                     200, 1, 3, 150, 11, false, false},
            {"COS 201", "Computer Programming I",                               200, 1, 3, 140,  1, true,  false},
            {"MTH 201", "Mathematical Methods I",                               200, 1, 2, 150,  4, false, false},

            // 300L First Semester (6 courses)
            {"CSC 301", "Data Structures",                                      300, 1, 3, 120,  7, false, false},
            {"SEN 301", "Object-Oriented Analysis and Design",                  300, 1, 2, 120, 10, false, false},
            {"SEN 305", "Engineering Mobile Application",                       300, 1, 3, 110,  8, true,  false},
            {"SEN 322", "Software Engineering Innovation and New Technology",   300, 1, 3, 120, 11, false, false},
            {"DTS 304", "Data Management I",                                    300, 1, 3, 120, 12, false, false},
            {"ICT 305", "Data Communications System and Networking",            300, 1, 3, 120,  9, false, false},

            // 400L First Semester (5 classroom core + 3 technical electives; SEN 497 Project I excluded)
            {"SEN 401", "Software Configuration Management and Maintenance",    400, 1, 2,  95, 10, false, false},
            {"SEN 403", "Design and Analysis of Algorithms",                    400, 1, 2,  95,  7, false, false},
            {"SEN 410", "Software Architecture and Design",                     400, 1, 2,  95, 11, false, false},
            {"COS 409", "Research Methodology & Technical Report Writing",      400, 1, 2,  95, 13, false, false},
            {"INS 401", "Project Management",                                   400, 1, 2,  95, 14, false, false},
            {"SEN 405", "Cloud-Based Applications (Elective)",                  400, 1, 2,  65, 12, false, true},
            {"SEN 407", "Compiler Construction (Elective)",                     400, 1, 2,  65,  1, false, true},
            {"SEN 409", "Embedded Systems (Elective)",                          400, 1, 2,  65,  9, true,  true},
        };
    }

    // Semester 2 (skips non-classroom SIWES I SEN 299, SIWES II SEN 399, Project II SEN 498)
    return {
        // 100L Second Semester (9 courses)
        {"SEN 201", "Introduction to Software Engineering",                     100, 2, 2, 210, 10, false, false},
        {"COS 102", "Problem Solving",                                          100, 2, 3, 210,  1, false, false},
        {"GST 102", "Use of English II",                                        100, 2, 2, 210,  3, false, false},
        {"GST 110", "Library Skills",                                           100, 2, 1, 210,  3, false, false},
        {"GST 112", "People and Cultures of Nigeria",                           100, 2, 2, 210,  2, false, false},
        {"MTH 102", "Elementary Mathematics II - Calculus",                     100, 2, 2, 210,  4, false, false},
        {"PHY 102", "General Physics II - Electricity & Magnetism",             100, 2, 2, 210,  5, false, false},
        {"PHY 108", "General Practical Physics II",                             100, 2, 1, 160,  5, true,  false},
        {"SEN 112", "Green Technology",                                         100, 2, 2, 210, 14, false, false},

        // 200L Second Semester (6 classroom courses)
        {"IFT 212", "Computer Architecture and Organisation",                   200, 2, 2, 150,  9, false, false},
        {"COS 202", "Computer Programming II",                                  200, 2, 3, 140,  1, true,  false},
        {"ENT 212", "Entrepreneurship and Innovation",                          200, 2, 2, 150, 14, false, false},
        {"GST 212", "Philosophy, Logic and Human Existence",                    200, 2, 2, 150,  2, false, false},
        {"INS 204", "Systems Analysis and Design",                              200, 2, 3, 150, 11, false, false},
        {"MTH 202", "Mathematical Methods II",                                  200, 2, 2, 150,  4, false, false},

        // 300L Second Semester (6 classroom courses)
        {"CSC 308", "Operating Systems",                                        300, 2, 3, 120,  7, false, false},
        {"SEN 302", "Web Application Development",                              300, 2, 2, 110,  8, true,  false},
        {"SEN 304", "Software Testing and Quality Assurance",                   300, 2, 2, 120, 10, false, false},
        {"SEN 306", "Software Construction",                                    300, 2, 2, 120, 11, false, false},
        {"ENT 312", "Venture Creation",                                         300, 2, 2, 120, 14, false, false},
        {"GST 312", "Peace and Conflict Resolution",                            300, 2, 2, 120,  3, false, false},

        // 400L Second Semester (5 classroom courses)
        {"CSC 309", "Artificial Intelligence",                                  400, 2, 2,  95,  7, false, false},
        {"SEN 402", "Software Reverse Engineering",                             400, 2, 3,  95, 12, false, false},
        {"SEN 404", "Human Computer Interaction",                               400, 2, 2,  95,  8, false, false},
        {"SEN 406", "Software Engineering Professional Practice",               400, 2, 2,  95, 13, false, false},
        {"SEN 408", "Secure Code Development",                                  400, 2, 2,  95,  9, false, false},
    };
}

inline VerifyReport verify_schedule(const std::vector<ScheduledSlot>& slots,
                                    const std::vector<Room>& rooms) {
    VerifyReport rep;
    auto find_room = [&](const std::string& code) -> const Room* {
        for (const auto& r : rooms) if (r.code == code) return &r;
        return nullptr;
    };

    for (std::size_t i = 0; i < slots.size(); ++i) {
        const auto& a = slots[i];
        if (const Room* r = find_room(a.room)) {
            if (r->capacity < a.course.expected) rep.capacity_violations++;
            if (a.course.needs_lab && !r->is_lab) rep.lab_violations++;
        }
        for (std::size_t j = i + 1; j < slots.size(); ++j) {
            const auto& b = slots[j];
            if (a.day != b.day) continue;
            bool overlaps = (a.start_hour < b.end_hour) && (b.start_hour < a.end_hour);
            if (!overlaps) continue;
            if (a.room == b.room) rep.room_clashes++;
            if (a.course.lecturer_id == b.course.lecturer_id) rep.lecturer_clashes++;
            if (a.course.level == b.course.level) rep.level_clashes++;
        }
    }
    return rep;
}

inline SolveResult solve_timetable(
    int semester,
    std::uint64_t seed,
    int num_rooms = 11,
    const std::unordered_map<std::string, int>& lecturer_overrides = {}
) {
    auto t0 = std::chrono::steady_clock::now();

    const auto all_rooms = default_rooms();
    // Always keep the 3 labs when num_rooms >= 4 so lab courses remain placeable,
    // and fill the rest with largest lecture halls first.
    std::vector<Room> rooms;
    int clamped_rooms = std::clamp(num_rooms, 1, static_cast<int>(all_rooms.size()));
    std::vector<Room> lecture_rooms, lab_rooms;
    for (const auto& r : all_rooms) {
        if (r.is_lab) lab_rooms.push_back(r);
        else lecture_rooms.push_back(r);
    }
    auto by_cap_desc = [](const Room& a, const Room& b) { return a.capacity > b.capacity; };
    std::sort(lecture_rooms.begin(), lecture_rooms.end(), by_cap_desc);
    std::sort(lab_rooms.begin(), lab_rooms.end(), by_cap_desc);
    int labs_to_take = std::min(static_cast<int>(lab_rooms.size()), std::max(1, clamped_rooms / 3));
    int lect_to_take = std::min(static_cast<int>(lecture_rooms.size()), clamped_rooms - labs_to_take);
    for (int i = 0; i < lect_to_take; ++i) rooms.push_back(lecture_rooms[i]);
    for (int i = 0; i < labs_to_take; ++i) rooms.push_back(lab_rooms[i]);

    auto courses = se_curriculum(semester);
    int max_lec = 16;
    for (auto& c : courses) {
        if (auto it = lecturer_overrides.find(c.code); it != lecturer_overrides.end() && it->second >= 1) {
            c.lecturer_id = it->second;
        }
        if (c.lecturer_id > max_lec) max_lec = c.lecturer_id;
    }

    std::mt19937_64 rng(seed);

    // Count how many courses each lecturer teaches (busiest lecturers go first)
    std::vector<int> lec_load(static_cast<std::size_t>(max_lec + 1), 0);
    for (const auto& c : courses) lec_load[static_cast<std::size_t>(c.lecturer_id)]++;

    // Most-Constrained-First ordering: lab -> largest capacity -> longest block -> busiest lecturer
    std::sort(courses.begin(), courses.end(), [&](const Course& a, const Course& b) {
        if (a.needs_lab != b.needs_lab) return a.needs_lab > b.needs_lab;
        if (a.expected != b.expected) return a.expected > b.expected;
        if (a.units != b.units) return a.units > b.units;
        if (lec_load[a.lecturer_id] != lec_load[b.lecturer_id]) {
            return lec_load[a.lecturer_id] > lec_load[b.lecturer_id];
        }
        return a.code < b.code;
    });

    // 5 days (0..4 => Mon..Fri), 8 hours/day (0..7 => 09:00..17:00)
    constexpr int kDays = 5;
    constexpr int kHours = 8;
    constexpr int kStartBase = 9;

    std::vector<std::uint8_t> room_busy(rooms.size() * kDays * kHours, 0);
    std::vector<std::uint8_t> lec_busy(static_cast<std::size_t>(max_lec + 1) * kDays * kHours, 0);
    std::uint8_t lvl_busy[5][kDays][kHours] = {};
    int lvl_day_hours[5][kDays] = {}; // softly spread each level across Mon-Fri

    auto rb = [&](std::size_t r, int d, int h) -> std::uint8_t& {
        return room_busy[(r * kDays + d) * kHours + h];
    };
    auto lb = [&](int l, int d, int h) -> std::uint8_t& {
        return lec_busy[(static_cast<std::size_t>(l) * kDays + d) * kHours + h];
    };

    std::vector<ScheduledSlot> chosen(courses.size());
    int backtracks = 0;

    // Precompute randomized day order so each seed produces a fresh balanced layout
    std::vector<int> days = {0, 1, 2, 3, 4};

    auto dfs = [&](auto&& self, std::size_t idx) -> bool {
        if (backtracks > 50000) return false;
        if (idx == courses.size()) return true;
        const Course& c = courses[idx];
        const int lvl = c.level / 100; // 1..4
        const int dur = c.units;

        // Sort days for this level by fewest scheduled hours so far (with random tie-break)
        std::vector<int> day_order = days;
        std::shuffle(day_order.begin(), day_order.end(), rng);
        std::stable_sort(day_order.begin(), day_order.end(), [&](int d1, int d2) {
            return lvl_day_hours[lvl][d1] < lvl_day_hours[lvl][d2];
        });

        // Pick smallest fitting room first (best-fit) to save big halls for large 100L classes
        std::vector<std::size_t> room_order;
        for (std::size_t r = 0; r < rooms.size(); ++r) {
            if (rooms[r].capacity < c.expected) continue;
            if (c.needs_lab && !rooms[r].is_lab) continue;
            if (!c.needs_lab && rooms[r].is_lab) continue;
            room_order.push_back(r);
        }
        std::sort(room_order.begin(), room_order.end(), [&](std::size_t a, std::size_t b) {
            return rooms[a].capacity < rooms[b].capacity;
        });

        std::vector<int> hour_order;
        for (int h = 0; h + dur <= kHours; ++h) hour_order.push_back(h);
        std::shuffle(hour_order.begin(), hour_order.end(), rng);

        for (int d : day_order) {
            for (int h : hour_order) {
                bool ok = true;
                for (int k = 0; k < dur; ++k) {
                    if (lb(c.lecturer_id, d, h + k) || lvl_busy[lvl][d][h + k]) {
                        ok = false;
                        break;
                    }
                }
                if (!ok) continue;

                for (std::size_t r : room_order) {
                    bool room_free = true;
                    for (int k = 0; k < dur; ++k) {
                        if (rb(r, d, h + k)) { room_free = false; break; }
                    }
                    if (!room_free) continue;

                    // Place
                    for (int k = 0; k < dur; ++k) {
                        rb(r, d, h + k) = 1;
                        lb(c.lecturer_id, d, h + k) = 1;
                        lvl_busy[lvl][d][h + k] = 1;
                    }
                    lvl_day_hours[lvl][d] += dur;
                    chosen[idx] = ScheduledSlot{c, rooms[r].code, d + 1, kStartBase + h, kStartBase + h + dur};

                    if (self(self, idx + 1)) return true;

                    // Backtrack
                    backtracks++;
                    lvl_day_hours[lvl][d] -= dur;
                    for (int k = 0; k < dur; ++k) {
                        rb(r, d, h + k) = 0;
                        lb(c.lecturer_id, d, h + k) = 0;
                        lvl_busy[lvl][d][h + k] = 0;
                    }
                    if (backtracks > 50000) return false;
                }
            }
        }
        return false;
    };

    SolveResult res;
    res.semester = semester;
    res.seed = seed;
    res.ok = dfs(dfs, 0);
    auto t1 = std::chrono::steady_clock::now();
    res.elapsed_us = std::chrono::duration<double, std::micro>(t1 - t0).count();
    res.backtracks = backtracks;

    if (res.ok) {
        std::sort(chosen.begin(), chosen.end(), [](const ScheduledSlot& a, const ScheduledSlot& b) {
            if (a.day != b.day) return a.day < b.day;
            if (a.start_hour != b.start_hour) return a.start_hour < b.start_hour;
            return a.course.level < b.course.level;
        });
        res.slots = std::move(chosen);
        res.verify = verify_schedule(res.slots, rooms);
    }
    return res;
}

} // namespace sen322::timetable
