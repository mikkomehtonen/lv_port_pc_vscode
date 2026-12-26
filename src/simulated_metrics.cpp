#include "simulated_metrics.h"

namespace winter {
namespace {

float clamp_value(float value, float minimum, float maximum)
{
    if(value < minimum) return minimum;
    if(value > maximum) return maximum;
    return value;
}

} /* namespace */

void SimulatedMetricsProvider::reset()
{
    /* Xorshift needs a non-zero state. The fixed seed makes every default
     * provider and every reset reproducible without dynamic allocation. */
    random_state_ = kDefaultSeed;
    tick_remainder_ = 0.0f;

    state_ = WorkState::Idle;
    idle_remaining_ = 1.0f;
    decode_remaining_ = 0.0f;
    prefill_remaining_ = 0.0f;
    pending_prefill_delay_ = -1.0f;
    decode_after_prefill_ = false;
    thinking_ = false;
    thinking_remaining_ = 0.0f;

    decode_level_ = 0.0f;
    prefill_level_ = 0.0f;
    decode_noise_ = 0.0f;
    prefill_noise_ = 0.0f;
    decode_peak_remaining_ = 0.0f;
    prefill_peak_remaining_ = 0.0f;
    decode_peak_level_ = 0.0f;
    prefill_peak_level_ = 0.0f;

    apply_scenario_sample();
}

MetricsSample SimulatedMetricsProvider::update(float elapsed_seconds)
{
    if(scenario_ != Scenario::Natural) return sample_;
    if(!(elapsed_seconds > 0.0f)) return sample_; /* Also rejects NaN. */

    const float elapsed = elapsed_seconds > kMaxElapsedSeconds
                              ? kMaxElapsedSeconds
                              : elapsed_seconds;
    tick_remainder_ += elapsed;
    while(tick_remainder_ >= kTickSeconds) {
        tick_remainder_ -= kTickSeconds;
        simulate_tick();
    }
    return sample_;
}

void SimulatedMetricsProvider::set_scenario(Scenario scenario)
{
    scenario_ = scenario;
    reset();
}

void SimulatedMetricsProvider::clear_scenario()
{
    set_scenario(Scenario::Natural);
}

void SimulatedMetricsProvider::apply_scenario_sample()
{
    switch(scenario_) {
    case Scenario::Natural:
    case Scenario::Idle:
        sample_ = MetricsSample{0.0f, 0.0f, false};
        break;
    case Scenario::Decode:
        sample_ = MetricsSample{250.0f, 0.0f, false};
        break;
    case Scenario::Prefill:
        sample_ = MetricsSample{0.0f, kMaxPrefillTokS * 0.60f, false};
        break;
    case Scenario::Both:
        sample_ = MetricsSample{250.0f, kMaxPrefillTokS * 0.60f, false};
        break;
    case Scenario::Maximum:
        sample_ = MetricsSample{kMaxDecodeTokS, kMaxPrefillTokS, false};
        break;
    case Scenario::Thinking:
        sample_ = MetricsSample{250.0f, 0.0f, true};
        break;
    default:
        sample_ = MetricsSample{};
        break;
    }
}

std::uint32_t SimulatedMetricsProvider::next_random()
{
    std::uint32_t value = random_state_;
    value ^= value << 13;
    value ^= value >> 17;
    value ^= value << 5;
    random_state_ = value;
    return value;
}

float SimulatedMetricsProvider::random_unit()
{
    /* Use the high 24 bits for a simple, allocation-free [0, 1) value. */
    return static_cast<float>(next_random() >> 8) * (1.0f / 16777216.0f);
}

float SimulatedMetricsProvider::random_range(float minimum, float maximum)
{
    return minimum + (maximum - minimum) * random_unit();
}

void SimulatedMetricsProvider::simulate_tick()
{
    if(state_ == WorkState::Idle) {
        idle_remaining_ -= kTickSeconds;
        if(idle_remaining_ > 0.0f) {
            sample_ = MetricsSample{};
            return;
        }
        start_next_workload();
    }
    else {
        /* A decode can start a short prefill while it is still running. */
        if(pending_prefill_delay_ >= 0.0f && decode_remaining_ > 0.0f &&
           prefill_remaining_ <= 0.0f) {
            pending_prefill_delay_ -= kTickSeconds;
            if(pending_prefill_delay_ <= 0.0f) begin_prefill();
        }

        if(decode_remaining_ > 0.0f) {
            decode_remaining_ -= kTickSeconds;
            if(decode_remaining_ < 0.0f) decode_remaining_ = 0.0f;
        }
        if(thinking_remaining_ > 0.0f) {
            thinking_remaining_ -= kTickSeconds;
            if(thinking_remaining_ <= 0.0f) {
                thinking_remaining_ = 0.0f;
                thinking_ = false;
            }
        }
        if(prefill_remaining_ > 0.0f) {
            prefill_remaining_ -= kTickSeconds;
            if(prefill_remaining_ < 0.0f) prefill_remaining_ = 0.0f;
        }

        if(decode_remaining_ <= 0.0f && prefill_remaining_ <= 0.0f) {
            if(decode_after_prefill_) {
                /* A prefill-only request commonly continues into decode. */
                decode_after_prefill_ = false;
                start_decode(false);
            }
            else {
                enter_idle();
                return;
            }
        }
    }

    update_rates();
}

void SimulatedMetricsProvider::start_next_workload()
{
    const float choice = random_unit();
    if(choice < 0.10f) {
        start_both();
    }
    else if(choice < 0.78f) {
        start_decode(true);
    }
    else {
        /* Most prefill-only requests have a following decode period. */
        start_prefill(random_unit() < 0.70f);
    }
}

void SimulatedMetricsProvider::start_decode(bool allow_overlap)
{
    state_ = WorkState::Active;
    decode_remaining_ = random_range(2.5f, 7.0f);
    prefill_remaining_ = 0.0f;
    pending_prefill_delay_ = -1.0f;
    decode_after_prefill_ = false;

    decode_level_ = random_range(140.0f, 385.0f);
    thinking_remaining_ = random_unit() < 0.78f ? random_range(0.65f, 2.20f) : 0.0f;
    thinking_ = thinking_remaining_ > 0.0f;
    decode_noise_ = 0.0f;
    decode_peak_remaining_ = 0.0f;
    decode_peak_level_ = 0.0f;
    if(random_unit() < 0.14f) {
        decode_peak_remaining_ = random_range(0.35f, 0.85f);
        decode_peak_level_ = random_range(450.0f, kMaxDecodeTokS);
    }

    if(allow_overlap && random_unit() < 0.28f) {
        const float latest_delay = decode_remaining_ * 0.45f;
        pending_prefill_delay_ = random_range(0.20f, latest_delay < 1.2f ? latest_delay : 1.2f);
    }
}

void SimulatedMetricsProvider::start_prefill(bool decode_after)
{
    state_ = WorkState::Active;
    decode_remaining_ = 0.0f;
    pending_prefill_delay_ = -1.0f;
    decode_after_prefill_ = decode_after;
    begin_prefill();
}

void SimulatedMetricsProvider::start_both()
{
    start_decode(false);
    begin_prefill();
}

void SimulatedMetricsProvider::begin_prefill()
{
    prefill_remaining_ = random_range(0.25f, 0.85f);
    /* Preserve the original workload proportions while keeping natural
     * prefill readings within the configured gauge range. */
    prefill_level_ = random_range(700.0f, kMaxPrefillTokS * 0.675f);
    prefill_noise_ = 0.0f;
    prefill_peak_remaining_ = 0.0f;
    prefill_peak_level_ = 0.0f;
    if(random_unit() < 0.12f) {
        prefill_peak_remaining_ = random_range(0.20f, 0.65f);
        prefill_peak_level_ = random_range(kMaxPrefillTokS * 0.875f, kMaxPrefillTokS);
    }
}

void SimulatedMetricsProvider::enter_idle()
{
    state_ = WorkState::Idle;
    decode_remaining_ = 0.0f;
    prefill_remaining_ = 0.0f;
    pending_prefill_delay_ = -1.0f;
    decode_after_prefill_ = false;
    thinking_ = false;
    thinking_remaining_ = 0.0f;
    sample_ = MetricsSample{};

    /* Short tool gaps and longer idle periods alternate naturally. */
    idle_remaining_ = random_unit() < 0.55f ? random_range(0.20f, 0.90f)
                                            : random_range(1.40f, 4.00f);
}

void SimulatedMetricsProvider::update_rates()
{
    sample_.decode_tok_s = 0.0f;
    sample_.prefill_tok_s = 0.0f;
    sample_.thinking = thinking_ && decode_remaining_ > 0.0f;

    if(decode_remaining_ > 0.0f) {
        decode_noise_ = clamp_value(decode_noise_ * 0.90f +
                                        (random_unit() - 0.5f) * 0.10f,
                                    -0.14f, 0.14f);
        float rate = decode_level_ * (1.0f + decode_noise_);
        if(decode_peak_remaining_ > 0.0f) {
            rate = decode_peak_level_;
            decode_peak_remaining_ -= kTickSeconds;
        }
        sample_.decode_tok_s = clamp_value(rate, 100.0f, kMaxDecodeTokS);
    }

    if(prefill_remaining_ > 0.0f) {
        prefill_noise_ = clamp_value(prefill_noise_ * 0.92f +
                                         (random_unit() - 0.5f) * 0.16f,
                                     -0.20f, 0.20f);
        float rate = prefill_level_ * (1.0f + prefill_noise_);
        if(prefill_peak_remaining_ > 0.0f) {
            rate = prefill_peak_level_;
            prefill_peak_remaining_ -= kTickSeconds;
        }
        sample_.prefill_tok_s = clamp_value(rate, 500.0f, kMaxPrefillTokS);
    }
}

} /* namespace winter */
