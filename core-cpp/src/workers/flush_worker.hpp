#pragma once

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdlib>
#include <string>
#include <thread>
#include <vector>

namespace sen322 {

struct FlushWorkerConfig {
    FlushWorkerConfig() {
        if (const char* value = std::getenv("REG_PG_CONNINFO")) pg_conninfo = value;
        if (const char* value = std::getenv("REG_REDIS_URI")) redis_uri = value;
    }

    std::string pg_conninfo = "host=127.0.0.1 port=5432 dbname=sen322 user=sen322 password=sen322pass";
    std::string redis_uri = "tcp://127.0.0.1:6379";
    std::string stream_key = "reg:stream";
    std::string group_name = "reg_workers";
    std::string consumer_name = "worker-1";
    std::size_t batch_size = 200;
    std::chrono::milliseconds block_ms{100};
};

struct FlushEvent {
    std::string entry_id;
    std::string course_id;
    std::string student_id;
    std::string request_id;
};

struct FlushStats {
    std::size_t batches_flushed = 0;
    std::size_t events_acked = 0;
    std::size_t errors = 0;
};

class FlushWorker {
public:
    explicit FlushWorker(FlushWorkerConfig cfg);
    ~FlushWorker();

    FlushWorker(const FlushWorker&) = delete;
    FlushWorker& operator=(const FlushWorker&) = delete;

    void start();
    void stop();

    FlushStats stats() const noexcept;

private:
    void run(std::stop_token st);

    // Flushes one batch of stream events to Postgres in a single CTE statement.
    // Returns true on PGRES_COMMAND_OK, false on failure.
    bool flush_batch(void* pg_conn, const std::vector<FlushEvent>& batch);

    FlushWorkerConfig cfg_;
    std::jthread thread_;
    std::atomic<std::size_t> batches_flushed_{0};
    std::atomic<std::size_t> events_acked_{0};
    std::atomic<std::size_t> errors_{0};
};

} // namespace sen322
