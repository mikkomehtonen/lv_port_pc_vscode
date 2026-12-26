#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <type_traits>

#include "simulated_metrics.h"

namespace {

using winter::MetricsProvider;
using winter::MetricsSample;
using winter::SimulatedMetricsProvider;

constexpr float kTickSeconds = 1.0f / 30.0f;
constexpr float kMaxElapsedSeconds = 0.25f;

static_assert(std::is_abstract<MetricsProvider>::value,
              "MetricsProvider must be an abstract interface");
static_assert(std::is_base_of<MetricsProvider, SimulatedMetricsProvider>::value,
              "SimulatedMetricsProvider must implement MetricsProvider");

void expect(bool condition, const char * message)
{
    if(!condition) throw std::runtime_error(message);
}

void expect_same(const MetricsSample & actual, const MetricsSample & expected,
                 const char * message)
{
    expect(actual.decode_tok_s == expected.decode_tok_s &&
               actual.prefill_tok_s == expected.prefill_tok_s &&
               actual.thinking == expected.thinking,
           message);
}

void expect_forced(const MetricsSample & actual, float decode, float prefill,
                   const char * message, bool thinking = false)
{
    expect(actual.decode_tok_s == decode && actual.prefill_tok_s == prefill &&
               actual.thinking == thinking,
           message);
}

void expect_natural_range(const MetricsSample & sample)
{
    expect(std::isfinite(sample.decode_tok_s) && std::isfinite(sample.prefill_tok_s),
           "natural sample contains a non-finite rate");
    expect(sample.decode_tok_s >= 0.0f && sample.decode_tok_s <= 500.0f,
           "natural decode rate is outside 0..500");
    expect(sample.prefill_tok_s >= 0.0f &&
           sample.prefill_tok_s <= RADAR360_PREFILL_MAX_TOK_S,
           "natural prefill rate is outside the configured range");
    if(sample.decode_tok_s > 0.0f)
        expect(sample.decode_tok_s >= 100.0f, "active decode rate is too low");
    if(sample.prefill_tok_s > 0.0f)
        expect(sample.prefill_tok_s >= 500.0f, "active prefill rate is too low");
    if(sample.thinking)
        expect(sample.decode_tok_s > 0.0f, "thinking was reported without active decoding");
}

void test_scenario_forcing_and_reset()
{
    struct ScenarioCase {
        SimulatedMetricsProvider::Scenario scenario;
        float decode;
        float prefill;
        bool thinking;
    };
    const ScenarioCase cases[] = {
        {SimulatedMetricsProvider::Scenario::Idle, 0.0f, 0.0f, false},
        {SimulatedMetricsProvider::Scenario::Decode, 250.0f, 0.0f, false},
        {SimulatedMetricsProvider::Scenario::Prefill, 0.0f,
         RADAR360_PREFILL_MAX_TOK_S * 0.60f, false},
        {SimulatedMetricsProvider::Scenario::Both, 250.0f,
         RADAR360_PREFILL_MAX_TOK_S * 0.60f, false},
        {SimulatedMetricsProvider::Scenario::Maximum, 500.0f,
         static_cast<float>(RADAR360_PREFILL_MAX_TOK_S), false},
        {SimulatedMetricsProvider::Scenario::Thinking, 250.0f, 0.0f, true},
    };

    for(const ScenarioCase & test : cases) {
        SimulatedMetricsProvider provider;
        provider.set_scenario(test.scenario);
        expect_forced(provider.sample(), test.decode, test.prefill,
                      "set_scenario did not apply the requested sample", test.thinking);

        /* Reset preserves forcing, and update remains constant even with a
         * mixture of small, large, and invalid elapsed times. */
        provider.reset();
        expect_forced(provider.sample(), test.decode, test.prefill,
                      "reset changed a forced scenario", test.thinking);
        for(int tick = 0; tick < 120; ++tick) {
            const float elapsed = tick % 3 == 0 ? 1000.0f : kTickSeconds;
            expect_forced(provider.update(elapsed), test.decode, test.prefill,
                          "forced scenario changed during update", test.thinking);
            expect_forced(provider.sample(), test.decode, test.prefill,
                          "sample() disagrees with a forced update", test.thinking);
        }
    }

    SimulatedMetricsProvider provider;
    provider.set_scenario(SimulatedMetricsProvider::Scenario::Maximum);
    provider.clear_scenario();
    expect_forced(provider.sample(), 0.0f, 0.0f,
                  "clear_scenario did not restore the initial natural sample");
    bool saw_activity = false;
    for(int tick = 0; tick < 30 * 20; ++tick) {
        const MetricsSample sample = provider.update(kTickSeconds);
        expect_natural_range(sample);
        if(sample.decode_tok_s > 0.0f || sample.prefill_tok_s > 0.0f)
            saw_activity = true;
    }
    expect(saw_activity, "clear_scenario did not resume natural activity");
}

void test_natural_workload_through_interface()
{
    SimulatedMetricsProvider simulated;
    MetricsProvider & provider = simulated;

    bool saw_idle = false;
    bool saw_decode = false;
    bool saw_prefill = false;
    bool saw_overlap = false;
    bool saw_decode_peak = false;
    bool saw_prefill_peak = false;
    bool saw_thinking = false;
    bool saw_answering = false;
    bool decode_varied = false;
    bool prefill_varied = false;
    bool previous_idle = false;
    int idle_runs = 0;
    MetricsSample previous{};

    /* Five simulated minutes makes the occurrence checks deterministic while
     * keeping the test quick. */
    for(int tick = 0; tick < 30 * 60 * 5; ++tick) {
        const MetricsSample sample = provider.update(kTickSeconds);
        expect_natural_range(sample);

        const bool idle = sample.decode_tok_s == 0.0f && sample.prefill_tok_s == 0.0f;
        saw_idle = saw_idle || idle;
        saw_decode = saw_decode || sample.decode_tok_s > 0.0f;
        saw_prefill = saw_prefill || sample.prefill_tok_s > 0.0f;
        saw_overlap = saw_overlap ||
                      (sample.decode_tok_s > 0.0f && sample.prefill_tok_s > 0.0f);
        saw_decode_peak = saw_decode_peak || sample.decode_tok_s > 450.0f;
        saw_prefill_peak = saw_prefill_peak ||
                           sample.prefill_tok_s > RADAR360_PREFILL_MAX_TOK_S * 0.90f;
        saw_thinking = saw_thinking || sample.thinking;
        saw_answering = saw_answering || (sample.decode_tok_s > 0.0f && !sample.thinking);

        if(idle && !previous_idle) ++idle_runs;
        previous_idle = idle;
        if(tick > 0) {
            decode_varied = decode_varied ||
                            std::fabs(sample.decode_tok_s - previous.decode_tok_s) > 0.01f;
            prefill_varied = prefill_varied ||
                             std::fabs(sample.prefill_tok_s - previous.prefill_tok_s) > 0.01f;
        }
        previous = sample;
    }

    expect(saw_idle, "natural workload never became idle");
    expect(saw_decode, "natural workload never decoded");
    expect(saw_prefill, "natural workload never prefilled");
    expect(saw_overlap, "natural workload never overlapped prefill and decode");
    expect(idle_runs >= 3, "natural workload did not produce repeated idle/tool gaps");
    expect(decode_varied && prefill_varied, "natural rates were constant");
    expect(saw_decode_peak && saw_prefill_peak, "natural workload produced no peaks");
    expect(saw_thinking && saw_answering,
           "natural workload did not alternate thinking and answering phases");
}

void test_determinism_and_reset()
{
    SimulatedMetricsProvider first;
    SimulatedMetricsProvider second;
    MetricsProvider & first_interface = first;
    MetricsProvider & second_interface = second;

    for(int tick = 0; tick < 30 * 60; ++tick) {
        expect_same(first_interface.update(kTickSeconds),
                    second_interface.update(kTickSeconds),
                    "same default seed produced different samples");
    }

    first.reset();
    SimulatedMetricsProvider fresh;
    for(int tick = 0; tick < 30 * 60; ++tick) {
        expect_same(first_interface.update(kTickSeconds), fresh.update(kTickSeconds),
                    "reset did not reproduce the deterministic natural run");
    }
}

void test_elapsed_time_handling()
{
    SimulatedMetricsProvider normal;
    SimulatedMetricsProvider large;
    MetricsProvider & normal_interface = normal;
    MetricsProvider & large_interface = large;

    for(int tick = 0; tick < 120; ++tick) {
        expect_same(normal_interface.update(kMaxElapsedSeconds),
                    large_interface.update(1000.0f),
                    "large elapsed time was not clamped like the maximum delta");
    }

    const MetricsSample before = normal.sample();
    expect_same(normal_interface.update(0.0f), before, "zero elapsed time advanced the provider");
    expect_same(normal_interface.update(-1.0f), before, "negative elapsed time advanced the provider");
    expect_same(normal_interface.update(std::numeric_limits<float>::quiet_NaN()), before,
                "NaN elapsed time advanced the provider");
}

} /* namespace */

int main()
{
    try {
        test_scenario_forcing_and_reset();
        test_natural_workload_through_interface();
        test_determinism_and_reset();
        test_elapsed_time_handling();
        std::cout << "simulated metrics tests passed\n";
        return 0;
    }
    catch(const std::exception & error) {
        std::cerr << "simulated metrics test failed: " << error.what() << '\n';
        return 1;
    }
}
