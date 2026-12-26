#include <cmath>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <string>

#include "basalt_metrics.h"

namespace {

using winter::BasaltLiveMetrics;
using winter::BasaltMetricsState;
using winter::BasaltRequestMeasurement;
using winter::BasaltSlotsReading;
using winter::BasaltSlotMetric;
using winter::MetricsSample;

void expect(bool condition, const char * message)
{
    if(!condition) throw std::runtime_error(message);
}

void expect_near(float actual, float expected, float tolerance, const char * message)
{
    if(std::fabs(actual - expected) > tolerance) {
        std::cerr << message << ": expected " << expected << ", got " << actual << '\n';
        throw std::runtime_error(message);
    }
}

BasaltRequestMeasurement request(std::uint64_t id, float rate)
{
    BasaltRequestMeasurement result;
    result.has_identity = true;
    result.numeric_identity = true;
    result.numeric_id = id;
    result.has_completion = true;
    result.has_rate = rate > 0.0f;
    result.prefill_tok_s = rate;
    return result;
}

BasaltSlotsReading decoding_slot(float rate)
{
    BasaltSlotsReading result;
    result.count = 1;
    result.decode_tok_s = rate;
    result.slots[0].has_id = true;
    result.slots[0].id = 1;
    result.slots[0].decoding = true;
    result.slots[0].decode_tok_s = rate;
    return result;
}

BasaltLiveMetrics live_prefill(double value)
{
    BasaltLiveMetrics result;
    result.has_prefill_tok_s = true;
    result.prefill_tok_s = value;
    return result;
}

BasaltSlotsReading prefilling_slot()
{
    BasaltSlotsReading result;
    result.count = 1;
    result.slots[0].has_id = true;
    result.slots[0].id = 7;
    result.slots[0].prefilling = true;
    return result;
}

void test_slots_parser()
{
    const char * json = R"json([
      {"id": 0, "state": "idle", "tok_s": 999, "prefill_done": 0, "started": null},
      {"id": 1, "state": "decoding", "tok_s": 123.5, "phase": "thinking",
       "nested": {"array": [true, false, null, "escaped \" text"]}},
      {"id": 2, "state": "decoding", "tok_s": 76.25, "phase": "answering"},
      {"id": 3, "state": "prefill", "tok_s": 0, "prefill_done": 1024,
       "started": 1700000000.125},
      {"id": 4, "state": "prefill", "prefill_done": null},
      {"id": 5, "state": "idle", "tok_s": 500}
    ])json";
    BasaltSlotsReading reading;
    expect(winter::parse_basalt_slots(json, std::strlen(json), reading),
           "valid slots response was rejected");
    expect(reading.count == 6, "slots parser returned the wrong row count");
    expect_near(reading.decode_tok_s, 199.75f, 0.001f,
                "decode rates were not summed only for decoding slots");
    expect(!reading.slots[0].decoding && reading.slots[0].decode_tok_s == 0.0f,
           "idle slot contributed stale throughput");
    expect(reading.slots[1].decoding && reading.slots[2].decoding,
           "thinking and answering decode phases were not both accepted");
    expect(reading.slots[1].thinking && reading.thinking && !reading.slots[2].thinking,
           "per-slot thinking phase was not aggregated");
    expect(reading.slots[3].prefilling && reading.slots[4].prefilling &&
           reading.slots[0].idle && reading.slots[5].idle,
           "slot states were not classified");
    expect(reading.prefilling, "prefilling slot states were not aggregated");

    const char * maximum_id = "[{\"id\":18446744073709551615,\"state\":\"idle\"}]";
    expect(winter::parse_basalt_slots(maximum_id, std::strlen(maximum_id), reading) &&
           reading.slots[0].id == 18446744073709551615ULL,
           "exact 64-bit slot ID was not preserved");

    const char * malformed[] = {
        "{\"state\":\"decoding\"}",
        "[{\"state\":\"decoding\"}]",
        "[{\"state\":\"decoding\",\"tok_s\":-1}]",
        "[{\"state\":\"decoding\",\"tok_s\":1},]",
        "[{\"state\":\"decoding\",\"tok_s\":1} trailing]",
        "[{\"state\":\"decoding\",\"tok_s\":1}\"",
        "[{\"id\":-1,\"state\":\"idle\"}]",
        "[{\"id\":1.5,\"state\":\"idle\"}]",
        "[{\"id\":01,\"state\":\"idle\"}]",
        "[{\"id\":18446744073709551616,\"state\":\"idle\"}]",
        "[{\"id\":1,\"id\":2,\"state\":\"idle\"}]",
        "[{\"state\":\"idle\",\"state\":\"decoding\",\"tok_s\":1}]",
        "[{\"state\":\"decoding\",\"tok_s\":1,\"tok_s\":2}]",
    };
    for(const char * text : malformed) {
        expect(!winter::parse_basalt_slots(text, std::strlen(text), reading),
               "malformed or incomplete slots response was accepted");
    }

    /* Basalt's prefill_done counts the whole prompt position including the
     * cached prefix, so the instrument does not read it: whatever shape it
     * has, an unused field must not change the reading. */
    const char * unused_fields =
        "[{\"id\":1,\"state\":\"prefill\",\"prefill_done\":\"nonsense\","
        "\"started\":{},\"prompt_ms\":-5,\"reused\":[1,2]}]";
    expect(winter::parse_basalt_slots(unused_fields, std::strlen(unused_fields), reading) &&
           reading.count == 1 && reading.slots[0].prefilling,
           "unused slot fields affected the reading");

    const char * phase_variants =
        "[{\"id\":1,\"state\":\"decoding\",\"tok_s\":1,\"phase\":\"Thinking\"},"
        "{\"id\":2,\"state\":\"decoding\",\"tok_s\":1,\"phase\":null},"
        "{\"id\":3,\"state\":\"decoding\",\"tok_s\":1,\"phase\":\"answering\"}]";
    expect(winter::parse_basalt_slots(phase_variants, std::strlen(phase_variants), reading) &&
           reading.slots[0].thinking && !reading.slots[1].thinking &&
           !reading.slots[2].thinking && reading.thinking,
           "phase null, capitalization, or non-thinking labels were mishandled");
    const char * duplicate_phase =
        "[{\"id\":1,\"state\":\"decoding\",\"tok_s\":1,\"phase\":\"thinking\",\"phase\":null}]";
    expect(!winter::parse_basalt_slots(duplicate_phase, std::strlen(duplicate_phase), reading),
           "duplicate phase field was accepted");
    const char * invalid_phase =
        "[{\"id\":1,\"state\":\"decoding\",\"tok_s\":1,\"phase\":{}}]";
    expect(!winter::parse_basalt_slots(invalid_phase, std::strlen(invalid_phase), reading),
           "non-string phase field was accepted");
}

void test_metrics_parser()
{
    const char * json = R"json({
      "hardware": {"gpus": [{"name": "ignored", "value": 1}]},
      "live": {"state": "reading", "phase": "thinking", "prefill_tok_s_mean": 8123.5,
               "queue": [{"api": "x"}], "kv": {"used_tokens": 3}},
      "requests": [
        {"id": "r_1167", "prompt_tokens": 42, "reused": 0,
         "prompt_ms": 103.8, "finish": "stop", "decode_tok_s": 115.8},
        {"id": "r_1166", "prompt_tokens": 3522, "reused": 0,
         "prompt_ms": 4787.8, "finish": "length"},
        {"id": "r_cached", "prompt_tokens": 101773, "reused": 99534,
         "prompt_ms": 3592.6, "finish": "stop"},
        {"id": "r_missing_rate", "prompt_tokens": 10, "reused": null,
         "prompt_ms": 20, "finish": "stop"}
      ],
      "unrelated": [{"deep": {"value": -1.2e+3}}]
    })json";
    BasaltRequestMeasurement requests[winter::kBasaltMaxHistory]{};
    BasaltLiveMetrics live;
    std::size_t count = 0;
    expect(winter::parse_basalt_metrics(json, std::strlen(json), requests,
                                        winter::kBasaltMaxHistory, count, &live),
           "valid metrics history was rejected");
    expect(count == 4, "metrics parser returned the wrong request count");
    expect(live.has_prefill_tok_s && live.prefill_tok_s == 8123.5,
           "the server-reported live prefill mean was not parsed");
    expect(live.thinking, "the live thinking phase was not parsed");
    expect(requests[0].numeric_identity && requests[0].numeric_id == 1167,
           "numeric request ID was not retained");
    expect_near(requests[0].prefill_tok_s, 42.0f * 1000.0f / 103.8f, 0.01f,
                "completed prefill rate was calculated incorrectly");
    expect_near(requests[1].prefill_tok_s, 3522.0f * 1000.0f / 4787.8f, 0.01f,
                "second completed prefill rate was calculated incorrectly");
    expect(requests[2].has_rate && !requests[2].numeric_identity,
           "cached/non-numeric request was not handled");
    expect_near(requests[2].prefill_tok_s,
                (101773.0f - 99534.0f) * 1000.0f / 3592.6f, 0.01f,
                "cached prompt tokens were not subtracted");
    expect(requests[3].has_completion && !requests[3].has_rate,
           "missing rate fields should be remembered without inventing a rate");

    /* The live output is optional and a missing or null mean is simply absent. */
    const char * no_live = "{\"requests\": []}";
    BasaltLiveMetrics absent;
    expect(winter::parse_basalt_metrics(no_live, std::strlen(no_live), requests,
                                        winter::kBasaltMaxHistory, count, &absent) &&
           count == 0 && !absent.has_prefill_tok_s && !absent.thinking,
           "a metrics document without a live section was rejected");
    const char * null_mean =
        "{\"requests\": [], \"live\": {\"state\": \"reading\", \"phase\": null, \"prefill_tok_s_mean\": null}}";
    expect(winter::parse_basalt_metrics(null_mean, std::strlen(null_mean), requests,
                                        winter::kBasaltMaxHistory, count, &absent) &&
           !absent.has_prefill_tok_s && !absent.thinking,
           "a null live mean or phase was not treated as absent");
    const char * mean_key_absent =
        "{\"requests\": [], \"live\": {\"state\": \"reading\"}}";
    expect(winter::parse_basalt_metrics(mean_key_absent, std::strlen(mean_key_absent),
                                        requests, winter::kBasaltMaxHistory, count, &absent) &&
           !absent.has_prefill_tok_s,
           "a live section without the mean key was rejected");
    /* The five-argument form keeps working for callers that ignore live. */
    expect(winter::parse_basalt_metrics(json, std::strlen(json), requests,
                                        winter::kBasaltMaxHistory, count),
           "metrics parsing failed without a live output");

    const char * malformed[] = {
        "{}",
        "{\"requests\": {}}",
        "{\"requests\": [{\"id\": \"r_1\"}]",
        "{\"requests\": [{\"id\": \"r_1\", \"prompt_tokens\": -2}]}",
        "{\"requests\": [],} trailing",
        "{\"requests\": [], \"requests\": []}",
        "{\"requests\": [{\"id\":\"r_1\",\"id\":\"r_2\"}]}",
        "{\"requests\": [{\"id\":\"r_1\",\"prompt_tokens\":1,\"prompt_tokens\":2}]}",
        "{\"requests\": [], \"live\": {}} trailing",
        "{\"requests\": [], \"live\": {\"prefill_tok_s_mean\": -1}}",
        "{\"requests\": [], \"live\": {\"prefill_tok_s_mean\": \"fast\"}}",
        "{\"requests\": [], \"live\": {\"prefill_tok_s_mean\": 1e999}}",
        "{\"requests\": [], \"live\": {\"prefill_tok_s_mean\": 1,"
        " \"prefill_tok_s_mean\": 2}}",
        "{\"requests\": [], \"live\": {}, \"live\": {}}",
        "{\"requests\": [], \"live\": {\"phase\":\"thinking\",\"phase\":null}}",
        "{\"requests\": [], \"live\": {\"phase\":{}}}",
        "{\"requests\": [], \"live\": [1,2]}",
    };
    for(const char * text : malformed) {
        expect(!winter::parse_basalt_metrics(text, std::strlen(text), requests,
                                             winter::kBasaltMaxHistory, count, &absent),
               "malformed or incomplete metrics response was accepted");
    }
}

void test_history_transitions_and_hold()
{
    BasaltMetricsState state;
    BasaltSlotsReading idle;
    BasaltRequestMeasurement first = request(10, 100.0f);

    /* The first valid history is a baseline, not a burst of old activity. */
    state.publish(idle, &first, 1, BasaltLiveMetrics{}, 0);
    expect(state.sample(0).prefill_tok_s == 0.0f,
           "historical prefill triggered on the first snapshot");
    state.publish(idle, &first, 1, BasaltLiveMetrics{}, 1000);
    expect(state.sample(1000).prefill_tok_s == 0.0f,
           "unchanged historical prefill retriggered");

    BasaltRequestMeasurement second = request(11, 250.0f);
    state.publish(idle, &second, 1, BasaltLiveMetrics{}, 2000);
    expect_near(state.sample(2000).prefill_tok_s, 250.0f, 0.001f,
                "new completed prefill did not trigger");
    expect_near(state.sample(3199).prefill_tok_s, 250.0f, 0.001f,
                "prefill peak was not retained during its hold");
    expect_near(state.sample(3200).prefill_tok_s, 250.0f, 0.001f,
                "prefill hold ended before the fade");
    expect_near(state.sample(3500).prefill_tok_s, 125.0f, 0.001f,
                "prefill peak did not fade smoothly");
    expect(state.sample(3800).prefill_tok_s == 0.0f,
           "prefill peak did not expire after its fade");

    /* A lower but previously unseen ID can complete out of order. */
    BasaltRequestMeasurement out_of_order = request(9, 175.0f);
    state.publish(idle, &out_of_order, 1, BasaltLiveMetrics{}, 4000);
    expect_near(state.sample(4000).prefill_tok_s, 175.0f, 0.001f,
                "out-of-order completed request was lost");
}

void test_decode_prefill_concurrency_and_live_rate()
{
    BasaltMetricsState state;
    BasaltSlotsReading slots = decoding_slot(125.0f);
    BasaltRequestMeasurement prefill = request(20, 800.0f);
    state.publish(slots, &prefill, 1, BasaltLiveMetrics{}, 0);
    MetricsSample sample = state.sample(0);
    expect_near(sample.decode_tok_s, 125.0f, 0.001f, "decode was not published");
    /* The first history is baseline, so add a second operation for overlap. */
    BasaltRequestMeasurement overlap = request(21, 900.0f);
    state.publish(slots, &overlap, 1, BasaltLiveMetrics{}, 100);
    sample = state.sample(100);
    expect(sample.decode_tok_s > 0.0f && sample.prefill_tok_s > 0.0f,
           "simultaneous decode and prefill were not represented");

    slots.decode_tok_s = 0.0f;
    slots.slots[0].decoding = false;
    state.publish(slots, &overlap, 1, BasaltLiveMetrics{}, 200);
    expect(state.sample(200).decode_tok_s == 0.0f,
           "decode remained active after generation stopped");

    /* The live prefill rate is the server-reported figure: it appears at once,
     * the hold follows the newest candidate, and it fades like any peak. */
    BasaltMetricsState live_state;
    BasaltSlotsReading idle;
    BasaltLiveMetrics reading;
    reading.has_prefill_tok_s = true;
    reading.prefill_tok_s = 1000.0;
    live_state.publish(idle, nullptr, 0, reading, 0);
    expect_near(live_state.sample(0).prefill_tok_s, 1000.0f, 0.001f,
                "the server-reported live prefill was not published");
    reading.prefill_tok_s = 900.0;
    live_state.publish(idle, nullptr, 0, reading, 500);
    expect_near(live_state.sample(500).prefill_tok_s, 1000.0f, 0.001f,
                "a lower live figure replaced the held peak");
    expect_near(live_state.sample(1700).prefill_tok_s, 1000.0f, 0.001f,
                "the hold did not follow the newest candidate");
    expect_near(live_state.sample(2000).prefill_tok_s, 500.0f, 0.001f,
                "live prefill did not fade smoothly");
    expect(live_state.sample(2300).prefill_tok_s == 0.0f,
           "live prefill fade did not expire");

    /* While the read is in progress the figure refreshes the display. */
    BasaltMetricsState refresh_state;
    reading.prefill_tok_s = 4000.0;
    refresh_state.publish(idle, nullptr, 0, reading, 0);
    refresh_state.publish(idle, nullptr, 0, reading, 500);
    expect_near(refresh_state.sample(500).prefill_tok_s, 4000.0f, 0.001f,
                "a rising live figure did not refresh the display");

    /* The larger of the live and completed measurements wins. */
    BasaltMetricsState mixed_state;
    BasaltLiveMetrics mixed_live;
    mixed_live.has_prefill_tok_s = true;
    mixed_live.prefill_tok_s = 800.0;
    BasaltRequestMeasurement completed_request = request(30, 100.0f);
    mixed_state.publish(idle, &completed_request, 1, mixed_live, 0);
    expect_near(mixed_state.sample(0).prefill_tok_s, 800.0f, 0.001f,
                "the live figure was lost behind the history baseline");
    BasaltRequestMeasurement second_request = request(31, 900.0f);
    mixed_state.publish(idle, &second_request, 1, mixed_live, 100);
    expect_near(mixed_state.sample(100).prefill_tok_s, 900.0f, 0.001f,
                "the larger of live and completed prefill was not published");

    /* An absurd server figure is a sanity failure, not a reading. */
    BasaltMetricsState absurd_state;
    BasaltLiveMetrics absurd;
    absurd.has_prefill_tok_s = true;
    absurd.prefill_tok_s = 2000000.0;
    absurd_state.publish(idle, nullptr, 0, absurd, 0);
    expect(absurd_state.sample(0).prefill_tok_s == 0.0f,
           "an absurd server prefill figure was published");

    /* Regression: Basalt's /slots prefill_done counter includes the cached
     * prefix, so observing a prefilling slot alone must never invent a rate. */
    BasaltMetricsState regression_state;
    BasaltSlotsReading prefill_slots;
    prefill_slots.count = 1;
    prefill_slots.slots[0].has_id = true;
    prefill_slots.slots[0].id = 4;
    prefill_slots.slots[0].prefilling = true;
    regression_state.publish(prefill_slots, nullptr, 0, BasaltLiveMetrics{}, 0);
    regression_state.publish(prefill_slots, nullptr, 0, BasaltLiveMetrics{}, 500);
    expect(regression_state.sample(500).prefill_tok_s == 0.0f,
           "a slot prefill observation fabricated a prefill rate");
}

void test_stale_live_prefill_expires_and_fades()
{
    /* Basalt keeps reporting the last live mean while the request decodes.
     * Polling that unchanged figure every 500 ms must not re-arm the hold,
     * or the indicator would stay at the peak for the whole decode. */
    BasaltMetricsState state;
    BasaltSlotsReading idle;
    state.publish(idle, nullptr, 0, live_prefill(1000.0), 0);
    expect_near(state.sample(0).prefill_tok_s, 1000.0f, 0.001f,
                "the initial live prefill was not published");
    for(std::uint64_t now = 500; now <= 1500; now += 500)
        state.publish(idle, nullptr, 0, live_prefill(1000.0), now);
    expect_near(state.sample(1199).prefill_tok_s, 1000.0f, 0.001f,
                "stale live repeats cut the peak hold short");
    expect_near(state.sample(1200).prefill_tok_s, 1000.0f, 0.001f,
                "stale live repeats ended the peak hold early");
    expect_near(state.sample(1500).prefill_tok_s, 500.0f, 0.001f,
                "stale live repeats prevented the fade-out");
    expect(state.sample(1799).prefill_tok_s > 0.0f,
           "stale live repeats faded to zero before the fade ended");
    expect(state.sample(1800).prefill_tok_s == 0.0f,
           "repeated stale live prefill did not expire after hold plus fade");
    state.publish(idle, nullptr, 0, live_prefill(1000.0), 5000);
    expect(state.sample(5000).prefill_tok_s == 0.0f,
           "a stale live repeat resurrected an expired prefill peak");

    /* A single fresh figure follows the same hold-then-fade schedule. */
    BasaltMetricsState single;
    single.publish(idle, nullptr, 0, live_prefill(250.0), 1000);
    expect_near(single.sample(2199).prefill_tok_s, 250.0f, 0.001f,
                "a single live peak was not retained through its hold");
    expect_near(single.sample(2200).prefill_tok_s, 250.0f, 0.001f,
                "a single live peak faded before its hold ended");
    expect_near(single.sample(2500).prefill_tok_s, 125.0f, 0.001f,
                "a single live peak did not fade smoothly");
    expect(single.sample(2799).prefill_tok_s > 0.0f,
           "a single live peak faded to zero before the fade ended");
    expect(single.sample(2800).prefill_tok_s == 0.0f,
           "a single live peak did not expire after hold plus fade");
}

void test_continuous_prefill_tracks_rate_decreases()
{
    BasaltMetricsState state;
    const BasaltSlotsReading prefilling = prefilling_slot();
    constexpr float rates[] = {5000.0f, 8000.0f, 12000.0f, 9000.0f, 6000.0f, 10000.0f};

    /* Every poll belongs to the same active prefill. In particular, the
     * decreases must replace the previous target without a state transition. */
    for(std::size_t i = 0; i < sizeof(rates) / sizeof(rates[0]); ++i) {
        const std::uint64_t now = static_cast<std::uint64_t>(i) * 500;
        state.publish(prefilling, nullptr, 0, live_prefill(rates[i]), now);
        expect_near(state.sample(now).prefill_tok_s, rates[i], 0.001f,
                    "active prefill target did not follow the latest throughput");
    }
}

void test_active_prefill_preserves_completed_peak_aggregation()
{
    BasaltMetricsState state;
    const BasaltSlotsReading prefilling = prefilling_slot();
    BasaltRequestMeasurement baseline = request(40, 100.0f);
    state.publish(prefilling, &baseline, 1, live_prefill(1000.0), 0);
    expect_near(state.sample(0).prefill_tok_s, 1000.0f, 0.001f,
                "the active live baseline was not published");

    BasaltRequestMeasurement completed = request(41, 2000.0f);
    state.publish(prefilling, &completed, 1, live_prefill(900.0), 500);
    expect_near(state.sample(500).prefill_tok_s, 2000.0f, 0.001f,
                "a completed prefill measurement was lost during active prefill");

    /* A new completed measurement below the retained peak must retain the
     * existing completed-measurement aggregation rather than taking the new
     * live-only replacement path. */
    BasaltRequestMeasurement lower_completed = request(42, 1500.0f);
    state.publish(prefilling, &lower_completed, 1, live_prefill(800.0), 1000);
    expect_near(state.sample(1000).prefill_tok_s, 2000.0f, 0.001f,
                "mixed active polling changed completed peak aggregation");
}

void test_active_prefill_refresh_and_completion_expiry()
{
    /* While a slot is prefilling, the same mean between chunk updates is
     * still a live read, so the hold follows the activity. Once the slot
     * leaves prefill, repeats of the same figure are historical. */
    BasaltMetricsState state;
    BasaltSlotsReading prefilling = prefilling_slot();
    BasaltSlotsReading idle;
    state.publish(prefilling, nullptr, 0, live_prefill(4000.0), 0);
    state.publish(prefilling, nullptr, 0, live_prefill(3000.0), 500);
    expect_near(state.sample(500).prefill_tok_s, 3000.0f, 0.001f,
                "a lower live figure did not replace the active prefill target");
    for(std::uint64_t now = 1000; now <= 2000; now += 500)
        state.publish(prefilling, nullptr, 0, live_prefill(3000.0), now);
    expect_near(state.sample(2000).prefill_tok_s, 3000.0f, 0.001f,
                "unchanged live figure during prefill changed the current target");
    expect_near(state.sample(3199).prefill_tok_s, 3000.0f, 0.001f,
                "active prefill did not extend the hold to its last update");
    for(std::uint64_t now = 2500; now <= 4000; now += 500)
        state.publish(idle, nullptr, 0, live_prefill(3000.0), now);
    expect_near(state.sample(3200).prefill_tok_s, 3000.0f, 0.001f,
                "the hold ended before the fade after prefill completed");
    expect_near(state.sample(3500).prefill_tok_s, 1500.0f, 0.001f,
                "the current prefill target did not fade after completion");
    expect(state.sample(3800).prefill_tok_s == 0.0f,
           "stale live repeats kept the peak after prefill completed");
    expect(state.sample(5000).prefill_tok_s == 0.0f,
           "stale live repeats resurrected the peak after prefill completed");

    /* A second operation reporting the identical figure is fresh because
     * a slot is prefilling again, not because the value changed. */
    BasaltMetricsState second;
    second.publish(prefilling, nullptr, 0, live_prefill(1000.0), 0);
    second.publish(idle, nullptr, 0, live_prefill(1000.0), 500);
    expect(second.sample(1800).prefill_tok_s == 0.0f,
           "the first identical live figure did not expire");
    second.publish(prefilling, nullptr, 0, live_prefill(1000.0), 2000);
    expect_near(second.sample(2000).prefill_tok_s, 1000.0f, 0.001f,
                "a second prefill with an identical figure was not recognized");
    expect_near(second.sample(3200).prefill_tok_s, 1000.0f, 0.001f,
                "the second identical prefill did not get its own hold");
    expect_near(second.sample(3500).prefill_tok_s, 500.0f, 0.001f,
                "the second identical prefill did not fade");
    expect(second.sample(3800).prefill_tok_s == 0.0f,
           "the second identical prefill did not expire");
}

void test_consecutive_prefill_operations()
{
    BasaltMetricsState state;
    BasaltSlotsReading idle;
    BasaltRequestMeasurement baseline = request(10, 250.0f);
    BasaltRequestMeasurement first = request(11, 250.0f);
    BasaltRequestMeasurement second = request(12, 250.0f);
    BasaltRequestMeasurement higher = request(13, 300.0f);
    BasaltRequestMeasurement lower = request(14, 150.0f);
    BasaltRequestMeasurement completed = request(20, 200.0f);
    /* First history is a baseline; re-polling the same ID is not new. */
    state.publish(idle, &baseline, 1, BasaltLiveMetrics{}, 0);
    state.publish(idle, &first, 1, BasaltLiveMetrics{}, 1000);
    expect_near(state.sample(1000).prefill_tok_s, 250.0f, 0.001f,
                "the first completed prefill did not trigger");
    state.publish(idle, &first, 1, BasaltLiveMetrics{}, 1500);
    expect(state.sample(2800).prefill_tok_s == 0.0f,
           "re-polling a completed request refreshed its hold");

    /* Identical rate, new request ID: a separate operation with its own
     * hold, even though the value is unchanged. */
    state.publish(idle, &second, 1, BasaltLiveMetrics{}, 3000);
    expect_near(state.sample(3000).prefill_tok_s, 250.0f, 0.001f,
                "a second completed prefill with an identical rate was missed");
    expect_near(state.sample(4200).prefill_tok_s, 250.0f, 0.001f,
                "the second identical prefill did not get its own hold");
    expect_near(state.sample(4500).prefill_tok_s, 125.0f, 0.001f,
                "the second identical prefill did not fade");
    expect(state.sample(4800).prefill_tok_s == 0.0f,
           "the second identical prefill did not expire");

    /* A lower rate from a new request is shown once the peak has expired. */
    state.publish(idle, &higher, 1, BasaltLiveMetrics{}, 5000);
    expect_near(state.sample(5000).prefill_tok_s, 300.0f, 0.001f,
                "a decreasing completed prefill did not trigger");
    state.publish(idle, &lower, 1, BasaltLiveMetrics{}, 7000);
    expect_near(state.sample(7000).prefill_tok_s, 150.0f, 0.001f,
                "a decreasing completed prefill was masked by the old peak");
    expect_near(state.sample(8200).prefill_tok_s, 150.0f, 0.001f,
                "the decreasing prefill did not get its own hold");
    expect_near(state.sample(8500).prefill_tok_s, 75.0f, 0.001f,
                "the decreasing prefill did not fade");
    expect(state.sample(8800).prefill_tok_s == 0.0f,
           "the decreasing prefill did not expire");

    /* A new completed request must not let a stale live figure ride along
     * and resurrect the larger expired peak. */
    BasaltMetricsState mixed;
    mixed.publish(idle, nullptr, 0, live_prefill(1000.0), 0);
    mixed.publish(idle, nullptr, 0, live_prefill(1000.0), 500);
    expect(mixed.sample(1800).prefill_tok_s == 0.0f,
           "stale live repeats kept the mixed peak alive");
    mixed.publish(idle, &completed, 1, live_prefill(1000.0), 2000);
    expect_near(mixed.sample(2000).prefill_tok_s, 200.0f, 0.001f,
                "a stale live figure masked a new completed prefill");
    expect_near(mixed.sample(3200).prefill_tok_s, 200.0f, 0.001f,
                "the completed prefill did not get its own hold");
    expect(mixed.sample(3800).prefill_tok_s == 0.0f,
           "the completed prefill did not expire");
}

void test_concurrent_prefill_decode_and_thinking()
{
    BasaltMetricsState state;
    BasaltSlotsReading slots;
    slots.count = 2;
    slots.decode_tok_s = 120.0f;
    slots.slots[0].has_id = true;
    slots.slots[0].id = 1;
    slots.slots[0].decoding = true;
    slots.slots[0].decode_tok_s = 120.0f;
    slots.slots[0].thinking = true;
    slots.slots[1].has_id = true;
    slots.slots[1].id = 2;
    slots.slots[1].prefilling = true;
    for(std::uint64_t now = 0; now <= 1500; now += 500)
        state.publish(slots, nullptr, 0, live_prefill(2000.0), now);
    MetricsSample sample = state.sample(1500);
    expect_near(sample.decode_tok_s, 120.0f, 0.001f,
                "decode was lost while a prefill was active");
    expect(sample.thinking, "THINK was lost while a prefill was active");
    expect_near(sample.prefill_tok_s, 2000.0f, 0.001f,
                "prefill was lost while a decode was active");

    /* The prefill slot finishes; decode (and thinking) continue, but the
     * repeated live figure is historical and the peak must fade. */
    slots.slots[1].prefilling = false;
    for(std::uint64_t now = 2000; now <= 3000; now += 500)
        state.publish(slots, nullptr, 0, live_prefill(2000.0), now);
    expect_near(state.sample(2700).prefill_tok_s, 2000.0f, 0.001f,
                "the prefill peak ended before its hold after completion");
    expect_near(state.sample(3000).prefill_tok_s, 1000.0f, 0.001f,
                "the prefill peak did not fade while decode continued");
    sample = state.sample(3300);
    expect(sample.prefill_tok_s == 0.0f,
           "stale live repeats kept the prefill peak during decode");
    expect_near(sample.decode_tok_s, 120.0f, 0.001f,
                "decode stopped when the stale prefill peak faded");
    expect(sample.thinking, "THINK stopped when the stale prefill peak faded");
}

void test_thinking_aggregation_and_invalidation()
{
    BasaltMetricsState state;
    BasaltSlotsReading slots;
    slots.count = 2;
    slots.slots[0].thinking = false;
    slots.slots[1].thinking = true;
    state.publish(slots, nullptr, 0, BasaltLiveMetrics{}, 0);
    expect(state.sample(0).thinking, "a thinking slot did not light the generic sample");

    slots = BasaltSlotsReading{};
    BasaltLiveMetrics live;
    live.thinking = true;
    state.publish(slots, nullptr, 0, live, 100);
    expect(state.sample(100).thinking, "the live-phase fallback did not light the sample");

    live.thinking = false;
    state.publish(slots, nullptr, 0, live, 200);
    expect(!state.sample(200).thinking, "answering or idle metrics left THINK illuminated");

    slots.thinking = true;
    state.publish(slots, nullptr, 0, live, 300);
    expect(state.sample(300).thinking, "thinking slot aggregate was not published");
    state.invalidate();
    expect(!state.sample(300).thinking, "connection invalidation did not clear THINK");

    state.publish(slots, nullptr, 0, live, 400);
    const MetricsSample stale = state.sample(2400);
    expect(!stale.thinking && stale.decode_tok_s == 0.0f && stale.prefill_tok_s == 0.0f,
           "stale metrics did not clear the complete sample");
}

void test_invalidation_and_staleness()
{
    BasaltMetricsState state;
    BasaltSlotsReading slots = decoding_slot(300.0f);
    state.publish(slots, nullptr, 0, BasaltLiveMetrics{}, 100);
    expect(state.sample(2099).decode_tok_s == 300.0f,
           "fresh decode snapshot became stale too early");
    expect(state.sample(2100).decode_tok_s == 0.0f,
           "stale decode snapshot remained active");

    state.publish(slots, nullptr, 0, BasaltLiveMetrics{}, 3000);
    state.invalidate();
    expect(state.sample(3000).decode_tok_s == 0.0f &&
           state.sample(3000).prefill_tok_s == 0.0f,
           "invalid data did not clear the instrument target");

    BasaltMetricsState slow_poll_state;
    slow_poll_state.set_stale_timeout(5000);
    slow_poll_state.publish(slots, nullptr, 0, BasaltLiveMetrics{}, 100);
    expect(slow_poll_state.sample(5099).decode_tok_s == 300.0f,
           "configured polling freshness window expired too early");
    expect(slow_poll_state.sample(5100).decode_tok_s == 0.0f,
           "configured polling freshness window did not expire");
}

void test_configuration_validation()
{
    winter::BasaltMetricsConfig config;
    expect(config.set_host("192.168.10.37"), "IPv4 configuration was rejected");
    expect(config.set_host("basalt.example.com"), "hostname configuration was rejected");
    expect(!config.set_host("") && !config.set_host("bad/host") &&
           !config.set_host("bad host"), "invalid host was accepted");
}

void test_bounded_response_rows()
{
    std::string slots = "[";
    for(int i = 0; i < 20; ++i) {
        if(i != 0) slots += ',';
        slots += "{\"id\":" + std::to_string(i) +
                 ",\"state\":\"decoding\",\"tok_s\":1" +
                 (i == 19 ? ",\"phase\":\"thinking\"" : "") + "}";
    }
    slots += ']';
    BasaltSlotsReading reading;
    expect(winter::parse_basalt_slots(slots.data(), slots.size(), reading),
           "valid response with more rows than the retention buffer was rejected");
    expect(reading.count == winter::kBasaltMaxSlots,
           "slot retention exceeded its fixed bound");
    expect_near(reading.decode_tok_s, 20.0f, 0.001f,
                "decoding rows beyond the retention buffer were not summed");
    expect(reading.thinking,
           "a thinking row beyond the retention buffer was not aggregated");

    std::string metrics = "{\"requests\":[";
    for(int i = 0; i < 40; ++i) {
        if(i != 0) metrics += ',';
        metrics += "{\"id\":\"r_" + std::to_string(i) +
                   "\",\"prompt_tokens\":10,\"reused\":0,\"prompt_ms\":100}";
    }
    metrics += "]}";
    BasaltRequestMeasurement requests[winter::kBasaltMaxHistory]{};
    std::size_t count = 0;
    expect(winter::parse_basalt_metrics(metrics.data(), metrics.size(), requests,
                                        winter::kBasaltMaxHistory, count),
           "valid history with more rows than the retention buffer was rejected");
    expect(count == winter::kBasaltMaxHistory,
           "history retention exceeded its fixed bound");

    /* Prefill activity beyond the retained rows still counts as active. */
    std::string prefill_slots = "[";
    for(int i = 0; i < 20; ++i) {
        if(i != 0) prefill_slots += ',';
        prefill_slots += "{\"id\":" + std::to_string(i) +
                         (i == 19 ? ",\"state\":\"prefill\"" : ",\"state\":\"idle\"") + "}";
    }
    prefill_slots += ']';
    expect(winter::parse_basalt_slots(prefill_slots.data(), prefill_slots.size(), reading) &&
           reading.count == winter::kBasaltMaxSlots && reading.prefilling,
           "a prefilling row beyond the retention buffer was not aggregated");
}

} /* namespace */

int main()
{
    try {
        test_slots_parser();
        test_metrics_parser();
        test_history_transitions_and_hold();
        test_decode_prefill_concurrency_and_live_rate();
        test_stale_live_prefill_expires_and_fades();
        test_continuous_prefill_tracks_rate_decreases();
        test_active_prefill_preserves_completed_peak_aggregation();
        test_active_prefill_refresh_and_completion_expiry();
        test_consecutive_prefill_operations();
        test_concurrent_prefill_decode_and_thinking();
        test_thinking_aggregation_and_invalidation();
        test_invalidation_and_staleness();
        test_configuration_validation();
        test_bounded_response_rows();
        std::cout << "Basalt metrics tests passed\n";
        return 0;
    }
    catch(const std::exception & error) {
        std::cerr << "Basalt metrics test failed: " << error.what() << '\n';
        return 1;
    }
}