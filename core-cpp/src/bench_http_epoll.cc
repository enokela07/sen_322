#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/epoll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace {

struct Config {
    std::string host = "127.0.0.1";
    int port = 8080;
    int threads = 2;
    int conns = 200;
    std::size_t iters = 50000;
    bool hot = false;
    std::string label = "HTTP Epoll Benchmark";
    std::string tokens_path = "/home/isaac/sen_322_project/k6/data/tokens.txt";
    std::string courses_path = "/home/isaac/sen_322_project/k6/data/courses.json";
};

std::vector<std::string> load_tokens(const std::string& path) {
    std::ifstream in(path);
    if (!in) throw std::runtime_error("Cannot open tokens file: " + path);
    std::vector<std::string> out;
    out.reserve(50000);
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (!line.empty()) out.push_back(std::move(line));
    }
    return out;
}

std::vector<std::string> load_courses(const std::string& path) {
    std::ifstream in(path);
    if (!in) throw std::runtime_error("Cannot open courses file: " + path);
    std::ostringstream ss;
    ss << in.rdbuf();
    std::string s = ss.str();
    std::vector<std::string> out;
    std::size_t pos = 0;
    while ((pos = s.find('"', pos)) != std::string::npos) {
        std::size_t end = s.find('"', pos + 1);
        if (end == std::string::npos) break;
        std::string item = s.substr(pos + 1, end - pos - 1);
        if (item.size() >= 32) out.push_back(std::move(item));
        pos = end + 1;
    }
    return out;
}

int connect_nonblocking(const std::string& host, int port) {
    int fd = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK, 0);
    if (fd < 0) return -1;
    int one = 1;
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(static_cast<uint16_t>(port));
    inet_pton(AF_INET, host.c_str(), &addr.sin_addr);

    int rc = connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr));
    if (rc < 0 && errno != EINPROGRESS) {
        close(fd);
        return -1;
    }
    return fd;
}

bool ci_starts_with(std::string_view s, std::string_view prefix) {
    if (s.size() < prefix.size()) return false;
    for (std::size_t i = 0; i < prefix.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(s[i])) !=
            std::tolower(static_cast<unsigned char>(prefix[i]))) {
            return false;
        }
    }
    return true;
}

struct Conn {
    int fd = -1;
    int epfd = -1;
    bool in_flight = false;
    std::size_t cur_idx = 0;
    std::chrono::steady_clock::time_point t0{};

    std::string out_buf;
    std::size_t out_off = 0;
    std::string in_buf;

    void reset_socket() {
        if (fd >= 0) {
            epoll_ctl(epfd, EPOLL_CTL_DEL, fd, nullptr);
            close(fd);
            fd = -1;
        }
    }
};

void update_epoll(Conn* c, uint32_t events) {
    if (c->fd < 0) return;
    epoll_event ev{};
    ev.events = events;
    ev.data.ptr = c;
    epoll_ctl(c->epfd, EPOLL_CTL_MOD, c->fd, &ev);
}

bool attach_new_socket(Conn* c, const std::string& host, int port, uint32_t events) {
    c->reset_socket();
    c->fd = connect_nonblocking(host, port);
    if (c->fd < 0) return false;
    epoll_event ev{};
    ev.events = events;
    ev.data.ptr = c;
    if (epoll_ctl(c->epfd, EPOLL_CTL_ADD, c->fd, &ev) < 0) {
        close(c->fd);
        c->fd = -1;
        return false;
    }
    return true;
}

// Returns >0 total message bytes consumed if complete HTTP response parsed, 0 if need more data, -1 on parse error.
long parse_http_response(std::string_view buf, int& status_code, bool& conn_close) {
    auto hdr_end = buf.find("\r\n\r\n");
    if (hdr_end == std::string_view::npos) return 0;

    std::string_view hdrs = buf.substr(0, hdr_end);
    auto sp1 = hdrs.find(' ');
    if (sp1 == std::string_view::npos || sp1 + 4 > hdrs.size()) return -1;
    status_code = std::atoi(std::string(hdrs.substr(sp1 + 1, 3)).c_str());

    long content_len = 0;
    conn_close = false;

    std::size_t pos = hdrs.find("\r\n");
    while (pos != std::string_view::npos) {
        pos += 2;
        auto next = hdrs.find("\r\n", pos);
        std::string_view line = (next == std::string_view::npos)
            ? hdrs.substr(pos)
            : hdrs.substr(pos, next - pos);
        if (ci_starts_with(line, "content-length:")) {
            auto val = line.substr(15);
            while (!val.empty() && val.front() == ' ') val.remove_prefix(1);
            content_len = std::strtol(std::string(val).c_str(), nullptr, 10);
        } else if (ci_starts_with(line, "connection:")) {
            auto val = line.substr(11);
            while (!val.empty() && val.front() == ' ') val.remove_prefix(1);
            if (ci_starts_with(val, "close")) conn_close = true;
        }
        pos = next;
    }

    std::size_t total_needed = hdr_end + 4 + static_cast<std::size_t>(std::max(0L, content_len));
    if (buf.size() < total_needed) return 0;
    return static_cast<long>(total_needed);
}

} // namespace

int main(int argc, char** argv) {
    Config cfg;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        auto next = [&]() -> std::string {
            if (i + 1 >= argc) throw std::runtime_error("Missing value for " + a);
            return argv[++i];
        };
        if (a == "--host") cfg.host = next();
        else if (a == "--port") cfg.port = std::stoi(next());
        else if (a == "--threads") cfg.threads = std::stoi(next());
        else if (a == "--conns") cfg.conns = std::stoi(next());
        else if (a == "--iters") cfg.iters = static_cast<std::size_t>(std::stoull(next()));
        else if (a == "--scenario") cfg.hot = (next() == "hot");
        else if (a == "--label") cfg.label = next();
    }

    auto tokens = load_tokens(cfg.tokens_path);
    auto courses = load_courses(cfg.courses_path);
    if (tokens.empty() || courses.empty()) {
        std::cerr << "Tokens or courses empty; run scripts/gen_k6_data.py first.\n";
        return 1;
    }

    std::vector<double> latencies_us(cfg.iters, 0.0);
    std::atomic<std::size_t> next_iter{0};
    std::atomic<std::size_t> done_iters{0};
    std::atomic<std::size_t> c_201{0}, c_202{0}, c_409{0}, c_err{0};

    std::cout << "\n┌──────────────────────────────────────────────────────────────┐\n"
              << "│ " << std::left << std::setw(60) << cfg.label << " │\n"
              << "└──────────────────────────────────────────────────────────────┘\n"
              << "  Target: http://" << cfg.host << ":" << cfg.port
              << "  |  Conns: " << cfg.conns
              << "  |  Threads: " << cfg.threads
              << "  |  Requests: " << cfg.iters
              << " (" << (cfg.hot ? "hot 1-course" : "spread 50-courses") << ")\n";

    auto t_start = std::chrono::steady_clock::now();

    // Live progress reporter thread (updates every 250ms for demo visuals)
    std::atomic<bool> stop_reporter{false};
    std::thread reporter([&]() {
        std::size_t prev = 0;
        auto prev_t = t_start;
        while (!stop_reporter.load(std::memory_order_relaxed)) {
            std::this_thread::sleep_for(std::chrono::milliseconds(250));
            auto now = std::chrono::steady_clock::now();
            std::size_t cur = done_iters.load(std::memory_order_relaxed);
            double dt = std::chrono::duration<double>(now - prev_t).count();
            double inst_rps = dt > 0 ? static_cast<double>(cur - prev) / dt : 0.0;
            double pct = (100.0 * static_cast<double>(cur)) / static_cast<double>(cfg.iters);
            int bars = static_cast<int>(pct / 4.0);
            std::string bar(bars, '#');
            bar.resize(25, '.');
            std::fprintf(stderr, "\r  [%s] %5.1f%%  %6zu/%zu  |  %8.0f req/s  |  err=%zu   ",
                         bar.c_str(), pct, cur, cfg.iters, inst_rps,
                         c_err.load(std::memory_order_relaxed));
            std::fflush(stderr);
            prev = cur;
            prev_t = now;
            if (cur >= cfg.iters) break;
        }
    });

    std::vector<std::thread> workers;
    workers.reserve(cfg.threads);

    for (int t = 0; t < cfg.threads; ++t) {
        workers.emplace_back([&, t]() {
            const int conns_here = (cfg.conns / cfg.threads) + (t < (cfg.conns % cfg.threads) ? 1 : 0);
            int epfd = epoll_create1(0);

            std::vector<std::unique_ptr<Conn>> pool;
            pool.reserve(conns_here);

            auto start_next_request = [&](Conn* c) {
                std::size_t idx = next_iter.fetch_add(1, std::memory_order_relaxed);
                if (idx >= cfg.iters) {
                    c->in_flight = false;
                    c->reset_socket();
                    return;
                }
                c->cur_idx = idx;
                c->in_flight = true;
                c->in_buf.clear();
                c->out_off = 0;

                const std::string& tok = tokens[idx % tokens.size()];
                const std::string& cid = cfg.hot ? courses[0] : courses[idx % courses.size()];

                c->out_buf.clear();
                c->out_buf.reserve(320);
                c->out_buf.append("POST /api/v1/courses/");
                c->out_buf.append(cid);
                c->out_buf.append("/register HTTP/1.1\r\nHost: ");
                c->out_buf.append(cfg.host);
                c->out_buf.append("\r\nAuthorization: Bearer ");
                c->out_buf.append(tok);
                c->out_buf.append("\r\nContent-Type: application/json\r\nContent-Length: 2\r\nConnection: keep-alive\r\n\r\n{}");

                c->t0 = std::chrono::steady_clock::now();

                if (c->fd < 0) {
                    if (!attach_new_socket(c, cfg.host, cfg.port, EPOLLIN | EPOLLOUT)) {
                        c_err.fetch_add(1, std::memory_order_relaxed);
                        done_iters.fetch_add(1, std::memory_order_relaxed);
                        c->in_flight = false;
                        return;
                    }
                } else {
                    update_epoll(c, EPOLLIN | EPOLLOUT);
                }
            };

            for (int i = 0; i < conns_here; ++i) {
                auto c = std::make_unique<Conn>();
                c->epfd = epfd;
                c->in_buf.reserve(1024);
                start_next_request(c.get());
                pool.push_back(std::move(c));
            }

            epoll_event events[128];
            char rbuf[4096];

            while (done_iters.load(std::memory_order_relaxed) < cfg.iters) {
                bool any_active = false;
                for (auto& c : pool) {
                    if (c->in_flight) { any_active = true; break; }
                }
                if (!any_active) break;

                int n = epoll_wait(epfd, events, 128, 50);
                for (int i = 0; i < n; ++i) {
                    auto* c = static_cast<Conn*>(events[i].data.ptr);
                    if (!c->in_flight) continue;

                    uint32_t ev = events[i].events;
                    if (ev & (EPOLLERR | EPOLLHUP)) {
                        c_err.fetch_add(1, std::memory_order_relaxed);
                        auto t1 = std::chrono::steady_clock::now();
                        latencies_us[c->cur_idx] = std::chrono::duration<double, std::micro>(t1 - c->t0).count();
                        done_iters.fetch_add(1, std::memory_order_relaxed);
                        c->reset_socket();
                        start_next_request(c);
                        continue;
                    }

                    if ((ev & EPOLLOUT) && c->out_off < c->out_buf.size()) {
                        ssize_t w = send(c->fd, c->out_buf.data() + c->out_off,
                                         c->out_buf.size() - c->out_off, MSG_NOSIGNAL);
                        if (w > 0) {
                            c->out_off += static_cast<std::size_t>(w);
                            if (c->out_off == c->out_buf.size()) {
                                update_epoll(c, EPOLLIN);
                            }
                        } else if (w < 0 && errno != EAGAIN && errno != EWOULDBLOCK) {
                            c_err.fetch_add(1, std::memory_order_relaxed);
                            done_iters.fetch_add(1, std::memory_order_relaxed);
                            c->reset_socket();
                            start_next_request(c);
                            continue;
                        }
                    }

                    if (ev & EPOLLIN) {
                        bool failed = false;
                        while (true) {
                            ssize_t r = recv(c->fd, rbuf, sizeof(rbuf), 0);
                            if (r > 0) {
                                c->in_buf.append(rbuf, static_cast<std::size_t>(r));
                            } else if (r == 0) {
                                // Peer closed keep-alive socket; if nothing sent/received yet, reconnect seamlessly
                                if (c->in_buf.empty()) {
                                    c->out_off = 0;
                                    if (!attach_new_socket(c, cfg.host, cfg.port, EPOLLIN | EPOLLOUT)) {
                                        failed = true;
                                    }
                                } else {
                                    failed = true;
                                }
                                break;
                            } else {
                                if (errno != EAGAIN && errno != EWOULDBLOCK) failed = true;
                                break;
                            }
                        }

                        if (failed) {
                            c_err.fetch_add(1, std::memory_order_relaxed);
                            auto t1 = std::chrono::steady_clock::now();
                            latencies_us[c->cur_idx] = std::chrono::duration<double, std::micro>(t1 - c->t0).count();
                            done_iters.fetch_add(1, std::memory_order_relaxed);
                            c->reset_socket();
                            start_next_request(c);
                            continue;
                        }

                        int status = 0;
                        bool conn_close = false;
                        long consumed = parse_http_response(c->in_buf, status, conn_close);
                        if (consumed < 0) {
                            c_err.fetch_add(1, std::memory_order_relaxed);
                            done_iters.fetch_add(1, std::memory_order_relaxed);
                            c->reset_socket();
                            start_next_request(c);
                        } else if (consumed > 0) {
                            auto t1 = std::chrono::steady_clock::now();
                            latencies_us[c->cur_idx] = std::chrono::duration<double, std::micro>(t1 - c->t0).count();
                            if (status == 201) c_201.fetch_add(1, std::memory_order_relaxed);
                            else if (status == 202) c_202.fetch_add(1, std::memory_order_relaxed);
                            else if (status == 409) c_409.fetch_add(1, std::memory_order_relaxed);
                            else c_err.fetch_add(1, std::memory_order_relaxed);

                            done_iters.fetch_add(1, std::memory_order_relaxed);
                            if (conn_close) c->reset_socket();
                            start_next_request(c);
                        }
                    }
                }
            }

            for (auto& c : pool) c->reset_socket();
            close(epfd);
        });
    }

    for (auto& w : workers) w.join();
    auto t_end = std::chrono::steady_clock::now();
    stop_reporter.store(true, std::memory_order_relaxed);
    if (reporter.joinable()) reporter.join();
    std::fprintf(stderr, "\r%*s\r", 78, "");

    std::sort(latencies_us.begin(), latencies_us.end());
    auto pct = [&](double p) {
        return latencies_us[static_cast<std::size_t>(p * static_cast<double>(latencies_us.size() - 1))] / 1000.0;
    };

    double elapsed = std::chrono::duration<double>(t_end - t_start).count();
    double rps = static_cast<double>(cfg.iters) / elapsed;
    double err_pct = (100.0 * static_cast<double>(c_err.load())) / static_cast<double>(cfg.iters);

    std::cout << std::fixed << std::setprecision(2)
              << "  Completed: " << cfg.iters << " requests in " << elapsed << "s  ->  " << rps << " req/s\n"
              << "  Latency:   p50=" << pct(0.50) << "ms  p95=" << pct(0.95)
              << "ms  p99=" << pct(0.99) << "ms  max=" << pct(1.0) << "ms\n"
              << "  Statuses:  202(pending)=" << c_202.load()
              << "  201(enrolled)=" << c_201.load()
              << "  409(full/dup)=" << c_409.load()
              << "  errors=" << c_err.load() << " (" << err_pct << "%)\n";
    return 0;
}
