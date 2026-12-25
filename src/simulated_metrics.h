#ifndef WINTER_SIMULATED_METRICS_H
#define WINTER_SIMULATED_METRICS_H

#include <cstdint>

#include "radar360_config.h"

namespace winter {

/* Token rates are expressed in tokens per second. The two rates are
 * independent so a prefill can overlap with an ongoing decode. */
struct MetricsSample {
    float decode_tok_s = 0;
    float prefill_tok_s = 0;
};

/* Renderer-independent interface for real and simulated metrics sources. */
class MetricsProvider {
public:
    virtual ~MetricsProvider() = default;
    virtual MetricsSample update(float elapsed_seconds) = 0;
};

/* A small, allocation-free workload generator for simulator and tests.
 * update() advances a fixed 30 Hz simulation. Positive elapsed times larger
 * than the per-call clamp are clamped; non-positive and NaN times do not
 * advance the simulation. */
class SimulatedMetricsProvider final : public MetricsProvider {
public:
    enum class Scenario {
        Natural,
        Idle,
        Decode,
        Prefill,
        Both,
        Maximum
    };

    SimulatedMetricsProvider() = default;

    /* Reset the deterministic natural workload while preserving the selected
     * scenario. A forced scenario therefore remains constant across reset. */
    void reset();

    MetricsSample update(float elapsed_seconds) override;

    /* Select Natural for the realistic workload, or force a constant sample
     * for screenshots and other deterministic UI checks. */
    void set_scenario(Scenario scenario);
    void clear_scenario();

    const MetricsSample & sample() const { return sample_; }

private:
    static constexpr std::uint32_t kDefaultSeed = 0x6d2b79f5u;
    static constexpr float kTickSeconds = 1.0f / 30.0f;
    static constexpr float kMaxElapsedSeconds = 0.25f;
    static constexpr float kMaxDecodeTokS = RADAR360_DECODE_MAX_TOK_S;
    static constexpr float kMaxPrefillTokS = RADAR360_PREFILL_MAX_TOK_S;

    enum class WorkState {
        Idle,
        Active
    };

    Scenario scenario_ = Scenario::Natural;
    std::uint32_t random_state_ = kDefaultSeed;
    float tick_remainder_ = 0.0f;
    MetricsSample sample_{};

    WorkState state_ = WorkState::Idle;
    float idle_remaining_ = 1.0f;
    float decode_remaining_ = 0.0f;
    float prefill_remaining_ = 0.0f;
    float pending_prefill_delay_ = -1.0f;
    bool decode_after_prefill_ = false;

    float decode_level_ = 0.0f;
    float prefill_level_ = 0.0f;
    float decode_noise_ = 0.0f;
    float prefill_noise_ = 0.0f;
    float decode_peak_remaining_ = 0.0f;
    float prefill_peak_remaining_ = 0.0f;
    float decode_peak_level_ = 0.0f;
    float prefill_peak_level_ = 0.0f;

    std::uint32_t next_random();
    float random_unit();
    float random_range(float minimum, float maximum);

    void simulate_tick();
    void start_next_workload();
    void start_decode(bool allow_overlap);
    void start_prefill(bool decode_after);
    void start_both();
    void begin_prefill();
    void enter_idle();
    void update_rates();
    void apply_scenario_sample();
};

} /* namespace winter */

#endif /* WINTER_SIMULATED_METRICS_H */
