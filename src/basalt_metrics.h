#ifndef WINTER_BASALT_METRICS_H
#define WINTER_BASALT_METRICS_H

#include <cstddef>
#include <cstdint>
#include <memory>

#include "metrics.h"

namespace winter {

constexpr std::size_t kBasaltMaxSlots = 16;
constexpr std::size_t kBasaltMaxHistory = 32;

/* Addressing is kept out of the renderer. The host is a numeric IPv4 address
 * or a hostname accepted by the platform resolver. */
struct BasaltMetricsConfig {
    char host[128] = "127.0.0.1";
    std::uint16_t port = 1234;
    std::uint32_t poll_interval_ms = 500;
    std::uint32_t timeout_ms = 1500;

    bool set_host(const char * value);
};

struct BasaltSlotMetric {
    std::uint64_t id = 0;
    bool has_id = false;
    bool decoding = false;
    bool prefilling = false;
    bool idle = false;
    float decode_tok_s = 0.0f;
    bool has_prefill_done = false;
    double prefill_done = 0.0;
    bool has_started = false;
    double started = 0.0;
};

struct BasaltSlotsReading {
    BasaltSlotMetric slots[kBasaltMaxSlots]{};
    std::size_t count = 0;
    float decode_tok_s = 0.0f;
};

/* One completed request from the metrics history. Rates are calculated from
 * uncached prompt tokens and prompt_ms, not from prefill_tok_s_mean. */
struct BasaltRequestMeasurement {
    bool has_identity = false;
    bool numeric_identity = false;
    std::uint64_t numeric_id = 0;
    std::uint32_t id_hash = 0;
    bool has_completion = false;
    bool has_rate = false;
    float prefill_tok_s = 0.0f;
};

/* Parse only the fields used by the instrument. Unknown JSON values are
 * skipped without allocating a DOM or retaining unrelated metrics. */
bool parse_basalt_slots(const char * json, std::size_t size,
                        BasaltSlotsReading & reading);
bool parse_basalt_metrics(const char * json, std::size_t size,
                          BasaltRequestMeasurement * requests,
                          std::size_t capacity, std::size_t & count);

/* Worker-side state transition logic is separate from sockets so it can be
 * tested deterministically. All timestamps are monotonic milliseconds. */
class BasaltMetricsState {
public:
    static constexpr std::uint64_t kPrefillHoldMs = 1200;
    static constexpr std::uint64_t kPrefillFadeMs = 600;
    static constexpr std::uint64_t kStaleTimeoutMs = 2000;

    void reset();
    /* The provider derives this from its poll interval and request timeouts;
     * the default keeps deterministic state tests bounded at two seconds. */
    void set_stale_timeout(std::uint64_t timeout_ms);
    void publish(const BasaltSlotsReading & slots,
                 const BasaltRequestMeasurement * requests,
                 std::size_t request_count, std::uint64_t now_ms);
    void invalidate();
    MetricsSample sample(std::uint64_t now_ms) const;

private:
    struct SeenRequest {
        bool valid = false;
        bool numeric = false;
        std::uint64_t numeric_id = 0;
        std::uint32_t hash = 0;
    };

    struct PreviousPrefill {
        bool valid = false;
        bool idle = false;
        bool has_prefill_done = false;
        std::uint64_t id = 0;
        double done = 0.0;
        bool has_started = false;
        double started = 0.0;
        std::uint64_t timestamp_ms = 0;
        std::uint64_t started_ms = 0;
        double baseline_done = 0.0;
        bool measuring = false;
    };

    MetricsSample sample_{};
    bool valid_ = false;
    std::uint64_t stale_timeout_ms_ = kStaleTimeoutMs;
    std::uint64_t last_success_ms_ = 0;
    std::uint64_t prefill_until_ms_ = 0;

    SeenRequest seen_[kBasaltMaxHistory]{};
    std::size_t seen_next_ = 0;
    bool history_initialized_ = false;
    PreviousPrefill previous_prefill_[kBasaltMaxSlots]{};

    float current_prefill(std::uint64_t now_ms) const;
    float update_live_prefill(const BasaltSlotsReading & slots,
                              std::uint64_t now_ms);
    float update_completed_prefill(const BasaltRequestMeasurement * requests,
                                   std::size_t request_count);
    bool was_seen(const BasaltRequestMeasurement & request) const;
    void mark_seen(const BasaltRequestMeasurement & request);
};

/* A single detached worker owns all blocking HTTP and JSON work. The LVGL
 * thread only reads a mutex-protected snapshot. Deactivation stops new polls;
 * an already bounded request is allowed to finish without joining the LVGL
 * thread. */
class BasaltMetricsProvider final : public MetricsProvider {
public:
    BasaltMetricsProvider();
    explicit BasaltMetricsProvider(const BasaltMetricsConfig & config);
    ~BasaltMetricsProvider() override;
    BasaltMetricsProvider(const BasaltMetricsProvider &) = delete;
    BasaltMetricsProvider & operator=(const BasaltMetricsProvider &) = delete;

    bool configure(const BasaltMetricsConfig & config);
    bool configure(const char * host, std::uint16_t port,
                   std::uint32_t poll_interval_ms, std::uint32_t timeout_ms);

    MetricsSample update(float elapsed_seconds) override;
    void set_active(bool active) override;

private:
    struct SharedState;
    struct WorkerStart {
        std::shared_ptr<SharedState> state;
    };

    std::shared_ptr<SharedState> state_;
    bool worker_started_ = false;

    bool start_worker();
    static void worker_entry(void * argument);
    static void worker_main(std::shared_ptr<SharedState> state);
};

} /* namespace winter */

#endif /* WINTER_BASALT_METRICS_H */
