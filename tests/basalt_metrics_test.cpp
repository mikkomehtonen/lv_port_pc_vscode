#include <cmath>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <string>

#include "basalt_metrics.h"

namespace {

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
    result.slots[0].has_started = true;
    result.slots[0].started = 1000.0;
    result.slots[0].decoding = true;
    result.slots[0].decode_tok_s = rate;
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
    expect(reading.slots[3].prefilling && reading.slots[3].has_prefill_done &&
           reading.slots[3].prefill_done == 1024.0,
           "prefill counter was not parsed");
    expect(!reading.slots[4].has_prefill_done, "null prefill counter was not handled");
    expect(!reading.slots[0].has_started && reading.slots[3].has_started &&
           reading.slots[3].started == 1700000000.125,
           "nullable request start identity was not parsed");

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
        "[{\"id\":1,\"state\":\"prefill\",\"started\":-1}]",
        "[{\"id\":1,\"state\":\"prefill\",\"started\":1,\"started\":2}]",
    };
    for(const char * text : malformed) {
        expect(!winter::parse_basalt_slots(text, std::strlen(text), reading),
               "malformed or incomplete slots response was accepted");
    }
}

void test_metrics_parser()
{
    const char * json = R"json({
      "hardware": {"gpus": [{"name": "ignored", "value": 1}]},
      "live": {"state": "idle", "prefill_tok_s_mean": 999999},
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
    std::size_t count = 0;
    expect(winter::parse_basalt_metrics(json, std::strlen(json), requests,
                                        winter::kBasaltMaxHistory, count),
           "valid metrics history was rejected");
    expect(count == 4, "metrics parser returned the wrong request count");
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

    const char * malformed[] = {
        "{}",
        "{\"requests\": {}}",
        "{\"requests\": [{\"id\": \"r_1\"}]",
        "{\"requests\": [{\"id\": \"r_1\", \"prompt_tokens\": -2}]}",
        "{\"requests\": [],} trailing",
        "{\"requests\": [], \"requests\": []}",
        "{\"requests\": [{\"id\":\"r_1\",\"id\":\"r_2\"}]}",
        "{\"requests\": [{\"id\":\"r_1\",\"prompt_tokens\":1,\"prompt_tokens\":2}]}",
    };
    for(const char * text : malformed) {
        expect(!winter::parse_basalt_metrics(text, std::strlen(text), requests,
                                             winter::kBasaltMaxHistory, count),
               "malformed or incomplete metrics response was accepted");
    }
}

void test_history_transitions_and_hold()
{
    BasaltMetricsState state;
    BasaltSlotsReading idle;
    BasaltRequestMeasurement first = request(10, 100.0f);

    /* The first valid history is a baseline, not a burst of old activity. */
    state.publish(idle, &first, 1, 0);
    expect(state.sample(0).prefill_tok_s == 0.0f,
           "historical prefill triggered on the first snapshot");
    state.publish(idle, &first, 1, 1000);
    expect(state.sample(1000).prefill_tok_s == 0.0f,
           "unchanged historical prefill retriggered");

    BasaltRequestMeasurement second = request(11, 250.0f);
    state.publish(idle, &second, 1, 2000);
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
    state.publish(idle, &out_of_order, 1, 4000);
    expect_near(state.sample(4000).prefill_tok_s, 175.0f, 0.001f,
                "out-of-order completed request was lost");
}

void test_decode_prefill_concurrency_and_live_delta()
{
    BasaltMetricsState state;
    BasaltSlotsReading slots = decoding_slot(125.0f);
    BasaltRequestMeasurement prefill = request(20, 800.0f);
    state.publish(slots, &prefill, 1, 0);
    MetricsSample sample = state.sample(0);
    expect_near(sample.decode_tok_s, 125.0f, 0.001f, "decode was not published");
    /* The first history is baseline, so add a second operation for overlap. */
    BasaltRequestMeasurement overlap = request(21, 900.0f);
    state.publish(slots, &overlap, 1, 100);
    sample = state.sample(100);
    expect(sample.decode_tok_s > 0.0f && sample.prefill_tok_s > 0.0f,
           "simultaneous decode and prefill were not represented");

    slots.decode_tok_s = 0.0f;
    slots.slots[0].decoding = false;
    state.publish(slots, &overlap, 1, 200);
    expect(state.sample(200).decode_tok_s == 0.0f,
           "decode remained active after generation stopped");

    BasaltMetricsState live_state;
    BasaltSlotsReading prefill_slots;
    prefill_slots.count = 1;
    prefill_slots.slots[0].has_id = true;
    prefill_slots.slots[0].id = 4;
    prefill_slots.slots[0].has_started = true;
    prefill_slots.slots[0].started = 2000.0;
    prefill_slots.slots[0].prefilling = true;
    prefill_slots.slots[0].has_prefill_done = true;
    prefill_slots.slots[0].prefill_done = 100.0;
    live_state.publish(prefill_slots, nullptr, 0, 0);
    expect(live_state.sample(0).prefill_tok_s == 0.0f,
           "first prefill counter sample invented a rate");
    prefill_slots.slots[0].prefill_done = 1100.0;
    live_state.publish(prefill_slots, nullptr, 0, 1000);
    expect_near(live_state.sample(1000).prefill_tok_s, 1000.0f, 0.001f,
                "live prefill delta was not calculated");
    prefill_slots.slots[0].prefill_done = 1100.0;
    live_state.publish(prefill_slots, nullptr, 0, 1100);
    expect_near(live_state.sample(1100).prefill_tok_s, 1000.0f, 0.001f,
                "unchanged live counter retriggered or cleared the hold");
    expect_near(live_state.sample(2200).prefill_tok_s, 1000.0f, 0.001f,
                "live prefill hold ended before its fade");
    expect(live_state.sample(2800).prefill_tok_s == 0.0f,
           "live prefill fade did not expire");

    BasaltMetricsState transition_state;
    BasaltSlotsReading transition;
    transition.count = 1;
    transition.slots[0].has_id = true;
    transition.slots[0].id = 8;
    transition.slots[0].has_started = true;
    transition.slots[0].started = 3000.0;
    transition.slots[0].prefilling = true;
    transition.slots[0].has_prefill_done = true;
    transition.slots[0].prefill_done = 100.0;
    transition_state.publish(transition, nullptr, 0, 0);
    transition.slots[0].prefilling = false;
    transition.slots[0].decoding = true;
    transition.slots[0].prefill_done = 1100.0;
    transition.decode_tok_s = 50.0f;
    transition_state.publish(transition, nullptr, 0, 1000);
    expect_near(transition_state.sample(1000).prefill_tok_s, 1000.0f, 0.001f,
                "final prefill delta was lost at the decode transition");
    expect_near(transition_state.sample(1000).decode_tok_s, 50.0f, 0.001f,
                "concurrent decode was lost at the prefill transition");

    BasaltMetricsState chunked_state;
    BasaltSlotsReading chunked;
    chunked.count = 1;
    chunked.slots[0].has_id = true;
    chunked.slots[0].id = 12;
    chunked.slots[0].has_started = true;
    chunked.slots[0].started = 4000.0;
    chunked.slots[0].prefilling = true;
    chunked_state.publish(chunked, nullptr, 0, 0);
    chunked.slots[0].has_prefill_done = true;
    chunked.slots[0].prefill_done = 1024.0;
    chunked_state.publish(chunked, nullptr, 0, 1000);
    expect_near(chunked_state.sample(1000).prefill_tok_s, 1024.0f, 0.001f,
                "first numeric counter did not establish a cumulative rate");
    chunked.slots[0].prefill_done = 2048.0;
    chunked_state.publish(chunked, nullptr, 0, 2000);
    expect_near(chunked_state.sample(2000).prefill_tok_s, 1024.0f, 0.001f,
                "chunk-sized counter update produced a throughput spike");
    chunked_state.publish(chunked, nullptr, 0, 2500);
    expect_near(chunked_state.sample(3500).prefill_tok_s, 512.0f, 0.001f,
                "unchanged counter retriggered the prefill hold");

    BasaltMetricsState startup_state;
    BasaltSlotsReading already_decoding = decoding_slot(50.0f);
    startup_state.publish(already_decoding, nullptr, 0, 0);
    already_decoding.slots[0].has_prefill_done = true;
    already_decoding.slots[0].prefill_done = 1024.0;
    startup_state.publish(already_decoding, nullptr, 0, 1000);
    expect(startup_state.sample(1000).prefill_tok_s == 0.0f,
           "a counter first seen during decode invented historical prefill");

    /* A slot can be reused without its counter resetting. The started
     * identity must start a new baseline instead of continuing request A. */
    BasaltMetricsState consecutive_state;
    BasaltSlotsReading consecutive;
    consecutive.count = 1;
    consecutive.slots[0].has_id = true;
    consecutive.slots[0].id = 15;
    consecutive.slots[0].has_started = true;
    consecutive.slots[0].started = 5000.0;
    consecutive.slots[0].prefilling = true;
    consecutive.slots[0].has_prefill_done = true;
    consecutive.slots[0].prefill_done = 100.0;
    consecutive_state.publish(consecutive, nullptr, 0, 0);
    consecutive.slots[0].started = 5001.0;
    consecutive.slots[0].prefill_done = 5000.0;
    consecutive_state.publish(consecutive, nullptr, 0, 100);
    expect(consecutive_state.sample(100).prefill_tok_s == 0.0f,
           "a reused slot continued the previous request's prefill window");
    consecutive.slots[0].prefill_done = 6000.0;
    consecutive_state.publish(consecutive, nullptr, 0, 1100);
    expect_near(consecutive_state.sample(1100).prefill_tok_s, 1000.0f, 0.001f,
                "the new request did not establish its own prefill baseline");

    BasaltMetricsState unidentified_state;
    BasaltSlotsReading unidentified = consecutive;
    unidentified.slots[0].started = 6000.0;
    unidentified.slots[0].prefill_done = 100.0;
    unidentified_state.publish(unidentified, nullptr, 0, 0);
    unidentified.slots[0].has_started = false;
    unidentified.slots[0].prefill_done = 5000.0;
    unidentified_state.publish(unidentified, nullptr, 0, 100);
    expect(unidentified_state.sample(100).prefill_tok_s == 0.0f,
           "an unavailable request identity continued a prefill window");
    unidentified.slots[0].has_started = true;
    unidentified.slots[0].started = 6001.0;
    unidentified.slots[0].prefill_done = 6000.0;
    unidentified_state.publish(unidentified, nullptr, 0, 200);
    expect(unidentified_state.sample(200).prefill_tok_s == 0.0f,
           "a request with unavailable identity invented a later rate");
}

void test_invalidation_and_staleness()
{
    BasaltMetricsState state;
    BasaltSlotsReading slots = decoding_slot(300.0f);
    state.publish(slots, nullptr, 0, 100);
    expect(state.sample(2099).decode_tok_s == 300.0f,
           "fresh decode snapshot became stale too early");
    expect(state.sample(2100).decode_tok_s == 0.0f,
           "stale decode snapshot remained active");

    state.publish(slots, nullptr, 0, 3000);
    state.invalidate();
    expect(state.sample(3000).decode_tok_s == 0.0f &&
           state.sample(3000).prefill_tok_s == 0.0f,
           "invalid data did not clear the instrument target");

    BasaltMetricsState slow_poll_state;
    slow_poll_state.set_stale_timeout(5000);
    slow_poll_state.publish(slots, nullptr, 0, 100);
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
                 ",\"state\":\"decoding\",\"tok_s\":1}";
    }
    slots += ']';
    BasaltSlotsReading reading;
    expect(winter::parse_basalt_slots(slots.data(), slots.size(), reading),
           "valid response with more rows than the retention buffer was rejected");
    expect(reading.count == winter::kBasaltMaxSlots,
           "slot retention exceeded its fixed bound");
    expect_near(reading.decode_tok_s, 20.0f, 0.001f,
                "decoding rows beyond the retention buffer were not summed");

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
}

} /* namespace */

int main()
{
    try {
        test_slots_parser();
        test_metrics_parser();
        test_history_transitions_and_hold();
        test_decode_prefill_concurrency_and_live_delta();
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
