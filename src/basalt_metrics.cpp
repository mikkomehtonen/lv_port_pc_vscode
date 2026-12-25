#include "basalt_metrics.h"

#include <algorithm>
#include <atomic>
#include <climits>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <new>

#include "basalt_http.h"

#ifndef ESP_PLATFORM
#include <mutex>
#include <system_error>
#include <thread>
#else
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#endif

namespace winter {
namespace {

constexpr std::size_t kJsonStringCapacity = 64;
constexpr std::size_t kJsonNumberCapacity = 64;
constexpr std::size_t kJsonInputBufferSize = 1024;
constexpr std::size_t kMaxJsonDepth = 32;
constexpr std::uint64_t kMaxSlotsResponseBytes = 16384;
constexpr std::uint64_t kMaxMetricsResponseBytes = 262144;
constexpr std::uint32_t kWorkerSleepMs = 50;
constexpr double kMaximumReasonableRate = 1000000.0;

std::uint64_t deadline_after(std::uint64_t start, std::uint64_t duration)
{
    if(start > std::numeric_limits<std::uint64_t>::max() - duration)
        return std::numeric_limits<std::uint64_t>::max();
    return start + duration;
}

std::uint64_t freshness_timeout_ms(const BasaltMetricsConfig & config)
{
    /* A cycle can contain two bounded requests and then wait for the next
     * poll. Keep a snapshot fresh until that worst-case publication window,
     * with one worker sleep quantum for scheduling. */
    const std::uint64_t cycle_ms = static_cast<std::uint64_t>(config.poll_interval_ms) +
                                   2ULL * static_cast<std::uint64_t>(config.timeout_ms);
    return std::max<std::uint64_t>(BasaltMetricsState::kStaleTimeoutMs,
                                   cycle_ms + kWorkerSleepMs);
}

bool finite_nonnegative(double value)
{
    return std::isfinite(value) && value >= 0.0;
}

float finite_rate(double value)
{
    if(!finite_nonnegative(value) || value > kMaximumReasonableRate) return 0.0f;
    return static_cast<float>(value);
}

class StateLock {
public:
#ifdef ESP_PLATFORM
    explicit StateLock(SemaphoreHandle_t mutex) : mutex_(mutex)
    {
        if(mutex_ != nullptr) xSemaphoreTake(mutex_, portMAX_DELAY);
    }
    ~StateLock()
    {
        if(mutex_ != nullptr) xSemaphoreGive(mutex_);
    }
#else
    explicit StateLock(std::mutex & mutex) : lock_(mutex) {}
#endif
    StateLock(const StateLock &) = delete;
    StateLock & operator=(const StateLock &) = delete;

private:
#ifdef ESP_PLATFORM
    SemaphoreHandle_t mutex_;
#else
    std::lock_guard<std::mutex> lock_;
#endif
};

/* Pull-based JSON input keeps the complete metrics response out of RAM. The
 * callback returns positive byte counts, zero at EOF, and negative on error. */
class JsonInput {
public:
    using ReadCallback = int (*)(void *, char *, std::size_t);

    JsonInput(ReadCallback callback, void * context, std::uint64_t maximum_bytes)
        : callback_(callback), context_(context), maximum_bytes_(maximum_bytes) {}

    bool get(char & value)
    {
        if(!fill()) return false;
        value = buffer_[position_++];
        return true;
    }

    bool peek(char & value)
    {
        if(!fill()) return false;
        value = buffer_[position_];
        return true;
    }

    void skip_whitespace()
    {
        char value = 0;
        while(peek(value)) {
            if(value != ' ' && value != '\t' && value != '\r' && value != '\n') break;
            ++position_;
        }
    }

    bool finish()
    {
        char value = 0;
        return !error_ && !peek(value);
    }


private:
    ReadCallback callback_;
    void * context_;
    std::uint64_t maximum_bytes_;
    std::uint64_t total_bytes_ = 0;
    char buffer_[kJsonInputBufferSize]{};
    std::size_t position_ = 0;
    std::size_t size_ = 0;
    bool eof_ = false;
    bool error_ = false;

    bool fill()
    {
        if(position_ < size_) return true;
        if(eof_ || error_) return false;
        if(total_bytes_ >= maximum_bytes_) {
            /* Probe for one byte beyond the document limit. Reaching the
             * limit is not itself EOF: a valid JSON prefix followed by more
             * response data must not be accepted as a complete document. */
            char extra = 0;
            const int result = callback_(context_, &extra, 1);
            if(result > 0) error_ = true;
            else if(result == 0) eof_ = true;
            else error_ = true;
            return false;
        }
        std::size_t requested = kJsonInputBufferSize;
        const std::uint64_t left = maximum_bytes_ - total_bytes_;
        if(left < requested) requested = static_cast<std::size_t>(left);
        const int result = callback_(context_, buffer_, requested);
        if(result > 0) {
            size_ = static_cast<std::size_t>(result);
            position_ = 0;
            total_bytes_ += size_;
            return true;
        }
        if(result == 0) eof_ = true;
        else error_ = true;
        return false;
    }
};

struct JsonString {
    char value[kJsonStringCapacity]{};
    std::size_t length = 0;
    std::uint32_t hash = 2166136261u;
    bool has_escape = false;

    void reset()
    {
        value[0] = '\0';
        length = 0;
        hash = 2166136261u;
        has_escape = false;
    }

    void append(unsigned char byte)
    {
        if(length + 1 < kJsonStringCapacity) {
            value[length] = static_cast<char>(byte);
            value[length + 1] = '\0';
        }
        ++length;
        hash ^= byte;
        hash *= 16777619u;
    }

    void escaped()
    {
        /* Escaped digits are not treated as a numeric request identifier. */
        has_escape = true;
    }

    bool numeric_identifier(std::uint64_t & result) const
    {
        if(length == 0 || has_escape || length >= kJsonStringCapacity) return false;
        std::size_t start = 0;
        if(length >= 2 && value[0] == 'r' && value[1] == '_') start = 2;
        if(start >= length) return false;
        std::uint64_t parsed = 0;
        for(std::size_t i = start; i < length; ++i) {
            if(value[i] < '0' || value[i] > '9') return false;
            const std::uint64_t digit = static_cast<std::uint64_t>(value[i] - '0');
            if(parsed > (std::numeric_limits<std::uint64_t>::max() - digit) / 10)
                return false;
            parsed = parsed * 10 + digit;
        }
        result = parsed;
        return true;
    }

    bool equals(const char * expected) const
    {
        const std::size_t expected_length = std::strlen(expected);
        return length == expected_length && length < kJsonStringCapacity &&
               std::memcmp(value, expected, expected_length) == 0;
    }
};

bool skip_value(JsonInput & input, std::size_t depth);

bool consume(JsonInput & input, char expected)
{
    input.skip_whitespace();
    char value = 0;
    return input.get(value) && value == expected;
}

bool consume_if(JsonInput & input, char expected)
{
    input.skip_whitespace();
    char value = 0;
    if(!input.peek(value) || value != expected) return false;
    return input.get(value) && value == expected;
}

bool parse_literal(JsonInput & input, const char * literal)
{
    input.skip_whitespace();
    for(const char * p = literal; *p != '\0'; ++p) {
        char value = 0;
        if(!input.get(value) || value != *p) return false;
    }
    return true;
}

int hex_value(char value)
{
    if(value >= '0' && value <= '9') return value - '0';
    if(value >= 'a' && value <= 'f') return value - 'a' + 10;
    if(value >= 'A' && value <= 'F') return value - 'A' + 10;
    return -1;
}

bool parse_string(JsonInput & input, JsonString & output)
{
    input.skip_whitespace();
    char value = 0;
    if(!input.get(value) || value != '"') return false;
    output.reset();
    for(;;) {
        if(!input.get(value)) return false;
        const unsigned char byte = static_cast<unsigned char>(value);
        if(value == '"') return true;
        if(byte < 0x20) return false;
        if(value != '\\') {
            output.append(byte);
            continue;
        }

        output.escaped();
        if(!input.get(value)) return false;
        switch(value) {
        case '"': output.append(static_cast<unsigned char>('"')); break;
        case '\\': output.append(static_cast<unsigned char>('\\')); break;
        case '/': output.append(static_cast<unsigned char>('/')); break;
        case 'b': output.append(static_cast<unsigned char>('\b')); break;
        case 'f': output.append(static_cast<unsigned char>('\f')); break;
        case 'n': output.append(static_cast<unsigned char>('\n')); break;
        case 'r': output.append(static_cast<unsigned char>('\r')); break;
        case 't': output.append(static_cast<unsigned char>('\t')); break;
        case 'u': {
            unsigned int code = 0;
            for(int i = 0; i < 4; ++i) {
                if(!input.get(value)) return false;
                const int digit = hex_value(value);
                if(digit < 0) return false;
                code = code * 16 + static_cast<unsigned int>(digit);
            }
            (void)code;
            /* Request IDs and field names are ASCII. A non-ASCII escape can
             * never match one, so a placeholder is sufficient for skipping. */
            output.append(static_cast<unsigned char>('?'));
            break;
        }
        default:
            return false;
        }
    }
}

bool append_number_character(char * buffer, std::size_t & length, char value)
{
    if(length + 1 >= kJsonNumberCapacity) return false;
    buffer[length++] = value;
    buffer[length] = '\0';
    return true;
}

bool parse_number(JsonInput & input, double & output)
{
    input.skip_whitespace();
    char number[kJsonNumberCapacity]{};
    std::size_t length = 0;
    char value = 0;
    if(!input.peek(value)) return false;
    if(value == '-') {
        if(!input.get(value) || !append_number_character(number, length, value)) return false;
    }
    if(!input.peek(value)) return false;
    if(value == '0') {
        if(!input.get(value) || !append_number_character(number, length, value)) return false;
    }
    else if(value >= '1' && value <= '9') {
        do {
            if(!input.get(value) || !append_number_character(number, length, value)) return false;
        } while(input.peek(value) && value >= '0' && value <= '9');
    }
    else {
        return false;
    }

    if(input.peek(value) && value == '.') {
        if(!input.get(value) || !append_number_character(number, length, value)) return false;
        if(!input.peek(value) || value < '0' || value > '9') return false;
        do {
            if(!input.get(value) || !append_number_character(number, length, value)) return false;
        } while(input.peek(value) && value >= '0' && value <= '9');
    }
    if(input.peek(value) && (value == 'e' || value == 'E')) {
        if(!input.get(value) || !append_number_character(number, length, value)) return false;
        if(!input.peek(value)) return false;
        if(value == '+' || value == '-') {
            if(!input.get(value) || !append_number_character(number, length, value)) return false;
        }
        if(!input.peek(value) || value < '0' || value > '9') return false;
        do {
            if(!input.get(value) || !append_number_character(number, length, value)) return false;
        } while(input.peek(value) && value >= '0' && value <= '9');
    }

    number[length] = '\0';
    char * end = nullptr;
    output = std::strtod(number, &end);
    return end == number + length && std::isfinite(output);
}

bool parse_nullable_number(JsonInput & input, double & output, bool & is_null)
{
    input.skip_whitespace();
    char value = 0;
    if(!input.peek(value)) return false;
    if(value == 'n') {
        is_null = true;
        return parse_literal(input, "null");
    }
    is_null = false;
    return parse_number(input, output);
}

/* Slot IDs are integers, so parse them directly rather than round-tripping
 * through double (which cannot represent every uint64_t exactly). */
bool parse_unsigned_integer(JsonInput & input, std::uint64_t & output)
{
    input.skip_whitespace();
    char value = 0;
    if(!input.peek(value) || value < '0' || value > '9') return false;

    std::uint64_t parsed = 0;
    if(value == '0') {
        if(!input.get(value)) return false;
        char next = 0;
        if(input.peek(next) && next >= '0' && next <= '9') return false;
    }
    else {
        do {
            const std::uint64_t digit = static_cast<std::uint64_t>(value - '0');
            if(parsed > (std::numeric_limits<std::uint64_t>::max() - digit) / 10)
                return false;
            parsed = parsed * 10 + digit;
            if(!input.get(value)) return false;
        } while(input.peek(value) && value >= '0' && value <= '9');
    }
    output = parsed;
    return true;
}

bool skip_object(JsonInput & input, std::size_t depth)
{
    if(depth > kMaxJsonDepth || !consume(input, '{')) return false;
    if(consume_if(input, '}')) return true;
    for(;;) {
        JsonString key;
        if(!parse_string(input, key) || !consume(input, ':') ||
           !skip_value(input, depth + 1)) return false;
        if(consume_if(input, '}')) return true;
        if(!consume(input, ',')) return false;
    }
}

bool skip_array(JsonInput & input, std::size_t depth)
{
    if(depth > kMaxJsonDepth || !consume(input, '[')) return false;
    if(consume_if(input, ']')) return true;
    for(;;) {
        if(!skip_value(input, depth + 1)) return false;
        if(consume_if(input, ']')) return true;
        if(!consume(input, ',')) return false;
    }
}

bool skip_value(JsonInput & input, std::size_t depth)
{
    if(depth > kMaxJsonDepth) return false;
    input.skip_whitespace();
    char value = 0;
    if(!input.peek(value)) return false;
    if(value == '{') return skip_object(input, depth);
    if(value == '[') return skip_array(input, depth);
    if(value == '"') {
        JsonString string;
        return parse_string(input, string);
    }
    if(value == 't') return parse_literal(input, "true");
    if(value == 'f') return parse_literal(input, "false");
    if(value == 'n') return parse_literal(input, "null");
    double number = 0.0;
    return parse_number(input, number);
}

bool parse_slot_object(JsonInput & input, BasaltSlotMetric & metric)
{
    metric = BasaltSlotMetric{};
    bool seen_id = false;
    bool seen_state = false;
    bool has_token_rate = false;
    bool seen_prefill_done = false;
    bool seen_started = false;
    double token_rate = 0.0;
    if(!consume(input, '{')) return false;
    if(!consume_if(input, '}')) {
        for(;;) {
            JsonString key;
            if(!parse_string(input, key) || !consume(input, ':')) return false;
            if(key.equals("id")) {
                if(seen_id) return false;
                seen_id = true;
                if(!parse_unsigned_integer(input, metric.id)) return false;
                metric.has_id = true;
            }
            else if(key.equals("state")) {
                if(seen_state) return false;
                seen_state = true;
                input.skip_whitespace();
                char next = 0;
                if(!input.peek(next)) return false;
                if(next == 'n') {
                    if(!parse_literal(input, "null")) return false;
                    metric.decoding = false;
                    metric.prefilling = false;
                    metric.idle = false;
                }
                else {
                    JsonString state;
                    if(!parse_string(input, state)) return false;
                    metric.decoding = state.equals("decoding");
                    metric.prefilling = state.equals("prefill");
                    metric.idle = state.equals("idle");
                }
            }
            else if(key.equals("tok_s")) {
                if(has_token_rate) return false;
                has_token_rate = true;
                if(!parse_number(input, token_rate) || !finite_nonnegative(token_rate))
                    return false;
            }
            else if(key.equals("prefill_done")) {
                if(seen_prefill_done) return false;
                seen_prefill_done = true;
                double done = 0.0;
                bool is_null = false;
                if(!parse_nullable_number(input, done, is_null)) return false;
                if(!is_null) {
                    if(!finite_nonnegative(done)) return false;
                    metric.prefill_done = done;
                    metric.has_prefill_done = true;
                }
                else {
                    metric.prefill_done = 0.0;
                    metric.has_prefill_done = false;
                }
            }
            else if(key.equals("started")) {
                if(seen_started) return false;
                seen_started = true;
                double started = 0.0;
                bool is_null = false;
                if(!parse_nullable_number(input, started, is_null)) return false;
                if(!is_null) {
                    if(!finite_nonnegative(started)) return false;
                    metric.started = started;
                    metric.has_started = true;
                }
                else {
                    metric.started = 0.0;
                    metric.has_started = false;
                }
            }
            else if(!skip_value(input, 1)) {
                return false;
            }

            if(consume_if(input, '}')) break;
            if(!consume(input, ',')) return false;
        }
    }
    if(metric.decoding && !has_token_rate) return false;
    if(has_token_rate && metric.decoding) metric.decode_tok_s = finite_rate(token_rate);
    return true;
}

bool parse_slots_stream(JsonInput & input, BasaltSlotsReading & reading)
{
    reading = BasaltSlotsReading{};
    double decode_total = 0.0;
    if(!consume(input, '[')) return false;
    if(!consume_if(input, ']')) {
        for(;;) {
            BasaltSlotMetric metric;
            if(!parse_slot_object(input, metric)) return false;
            if(metric.decoding) decode_total += metric.decode_tok_s;
            /* Keep a bounded set of rows for prefill tracking, but still
             * validate and account for every decoding row in the response. */
            if(reading.count < kBasaltMaxSlots)
                reading.slots[reading.count++] = metric;
            if(consume_if(input, ']')) break;
            if(!consume(input, ',')) return false;
        }
    }
    reading.decode_tok_s = static_cast<float>(decode_total);
    if(!std::isfinite(reading.decode_tok_s)) return false;
    return input.finish();
}

bool parse_request_object(JsonInput & input, BasaltRequestMeasurement & measurement)
{
    measurement = BasaltRequestMeasurement{};
    bool seen_id = false;
    bool has_id = false;
    JsonString id;
    bool seen_prompt_tokens = false;
    bool has_prompt_tokens = false;
    bool seen_reused = false;
    bool has_reused = false;
    bool seen_prompt_ms = false;
    bool has_prompt_ms = false;
    double prompt_tokens = 0.0;
    double reused = 0.0;
    double prompt_ms = 0.0;

    if(!consume(input, '{')) return false;
    if(!consume_if(input, '}')) {
        for(;;) {
            JsonString key;
            if(!parse_string(input, key) || !consume(input, ':')) return false;
            if(key.equals("id")) {
                if(seen_id) return false;
                seen_id = true;
                input.skip_whitespace();
                char next = 0;
                if(!input.peek(next)) return false;
                if(next == 'n') {
                    if(!parse_literal(input, "null")) return false;
                    has_id = false;
                    id.reset();
                }
                else {
                    if(!parse_string(input, id)) return false;
                    has_id = id.length != 0;
                }
            }
            else if(key.equals("prompt_tokens")) {
                if(seen_prompt_tokens) return false;
                seen_prompt_tokens = true;
                bool is_null = false;
                if(!parse_nullable_number(input, prompt_tokens, is_null)) return false;
                if(!is_null) {
                    if(!finite_nonnegative(prompt_tokens)) return false;
                    has_prompt_tokens = true;
                }
                else {
                    has_prompt_tokens = false;
                }
            }
            else if(key.equals("reused")) {
                if(seen_reused) return false;
                seen_reused = true;
                bool is_null = false;
                if(!parse_nullable_number(input, reused, is_null)) return false;
                if(!is_null) {
                    if(!finite_nonnegative(reused)) return false;
                    has_reused = true;
                }
                else {
                    has_reused = false;
                }
            }
            else if(key.equals("prompt_ms")) {
                if(seen_prompt_ms) return false;
                seen_prompt_ms = true;
                bool is_null = false;
                if(!parse_nullable_number(input, prompt_ms, is_null)) return false;
                if(!is_null) {
                    if(!finite_nonnegative(prompt_ms)) return false;
                    has_prompt_ms = true;
                }
                else {
                    has_prompt_ms = false;
                }
            }
            else if(!skip_value(input, 1)) {
                return false;
            }

            if(consume_if(input, '}')) break;
            if(!consume(input, ',')) return false;
        }
    }

    measurement.has_identity = has_id;
    measurement.numeric_identity = has_id && id.numeric_identifier(measurement.numeric_id);
    if(!measurement.numeric_identity) measurement.numeric_id = 0;
    measurement.id_hash = id.hash;
    measurement.has_completion = has_id && has_prompt_tokens && has_prompt_ms;
    if(measurement.has_completion && has_reused) {
        const double uncached = prompt_tokens - reused;
        if(uncached > 0.0 && prompt_ms > 0.0) {
            const double rate = uncached * 1000.0 / prompt_ms;
            if(std::isfinite(rate) && rate > 0.0 && rate <= kMaximumReasonableRate) {
                measurement.has_rate = true;
                measurement.prefill_tok_s = static_cast<float>(rate);
            }
        }
    }
    return true;
}

bool parse_history_array(JsonInput & input, BasaltRequestMeasurement * requests,
                         std::size_t capacity, std::size_t & count)
{
    count = 0;
    if(!consume(input, '[')) return false;
    if(!consume_if(input, ']')) {
        for(;;) {
            BasaltRequestMeasurement extra;
            BasaltRequestMeasurement * destination =
                count < capacity ? &requests[count] : &extra;
            if(!parse_request_object(input, *destination)) return false;
            if(count < capacity) ++count;
            if(consume_if(input, ']')) break;
            if(!consume(input, ',')) return false;
        }
    }
    return true;
}

bool parse_metrics_stream(JsonInput & input, BasaltRequestMeasurement * requests,
                          std::size_t capacity, std::size_t & count)
{
    count = 0;
    bool found_requests = false;
    if(!consume(input, '{')) return false;
    if(consume_if(input, '}')) return false;
    for(;;) {
        JsonString key;
        if(!parse_string(input, key) || !consume(input, ':')) return false;
        if(key.equals("requests")) {
            if(found_requests || !parse_history_array(input, requests, capacity, count))
                return false;
            found_requests = true;
        }
        else if(!skip_value(input, 1)) {
            return false;
        }
        if(consume_if(input, '}')) break;
        if(!consume(input, ',')) return false;
    }
    return found_requests && input.finish();
}

struct MemoryReader {
    const char * data;
    std::size_t size;
    std::size_t offset;
};

int memory_read(void * context, char * buffer, std::size_t size)
{
    auto * reader = static_cast<MemoryReader *>(context);
    if(reader->offset >= reader->size) return 0;
    const std::size_t remaining = reader->size - reader->offset;
    const std::size_t amount = std::min(size, remaining);
    if(amount > static_cast<std::size_t>(INT_MAX)) return -1;
    std::memcpy(buffer, reader->data + reader->offset, amount);
    reader->offset += amount;
    return static_cast<int>(amount);
}

int http_read_callback(void * context, char * buffer, std::size_t size)
{
    return http_read(*static_cast<HttpClient *>(context), buffer, size);
}

} /* namespace */

bool BasaltMetricsConfig::set_host(const char * value)
{
    if(value == nullptr) return false;
    std::size_t length = 0;
    while(length < sizeof(host) && value[length] != '\0') ++length;
    if(length == 0 || length >= sizeof(host)) return false;
    for(std::size_t i = 0; i < length; ++i) {
        const unsigned char c = static_cast<unsigned char>(value[i]);
        if(c <= 0x20 || c == 0x7f || value[i] == '/' || value[i] == '\\') return false;
    }
    std::memcpy(host, value, length);
    host[length] = '\0';
    return true;
}

bool parse_basalt_slots(const char * json, std::size_t size,
                        BasaltSlotsReading & reading)
{
    if(json == nullptr && size != 0) return false;
    MemoryReader reader{json, size, 0};
    JsonInput input(&memory_read, &reader, static_cast<std::uint64_t>(size));
    return parse_slots_stream(input, reading);
}

bool parse_basalt_metrics(const char * json, std::size_t size,
                          BasaltRequestMeasurement * requests,
                          std::size_t capacity, std::size_t & count)
{
    if((json == nullptr && size != 0) || (requests == nullptr && capacity != 0))
        return false;
    MemoryReader reader{json, size, 0};
    JsonInput input(&memory_read, &reader, static_cast<std::uint64_t>(size));
    return parse_metrics_stream(input, requests, capacity, count);
}

void BasaltMetricsState::set_stale_timeout(std::uint64_t timeout_ms)
{
    stale_timeout_ms_ = timeout_ms == 0 ? 1 : timeout_ms;
}

void BasaltMetricsState::reset()
{
    sample_ = MetricsSample{};
    valid_ = false;
    last_success_ms_ = 0;
    prefill_until_ms_ = 0;
    seen_next_ = 0;
    history_initialized_ = false;
    for(std::size_t i = 0; i < kBasaltMaxHistory; ++i) seen_[i] = SeenRequest{};
    for(std::size_t i = 0; i < kBasaltMaxSlots; ++i)
        previous_prefill_[i] = PreviousPrefill{};
}

bool BasaltMetricsState::was_seen(const BasaltRequestMeasurement & request) const
{
    for(std::size_t i = 0; i < kBasaltMaxHistory; ++i) {
        const SeenRequest & seen = seen_[i];
        if(!seen.valid) continue;
        if(request.numeric_identity && seen.numeric &&
           request.numeric_id == seen.numeric_id) return true;
        if(!request.numeric_identity && !seen.numeric && request.id_hash == seen.hash)
            return true;
    }
    return false;
}

void BasaltMetricsState::mark_seen(const BasaltRequestMeasurement & request)
{
    SeenRequest & seen = seen_[seen_next_];
    seen.valid = true;
    seen.numeric = request.numeric_identity;
    seen.numeric_id = request.numeric_id;
    seen.hash = request.id_hash;
    ++seen_next_;
    if(seen_next_ >= kBasaltMaxHistory) seen_next_ = 0;
}

float BasaltMetricsState::update_completed_prefill(
    const BasaltRequestMeasurement * requests, std::size_t request_count)
{
    float peak = 0.0f;
    for(std::size_t i = 0; i < request_count; ++i) {
        const BasaltRequestMeasurement & request = requests[i];
        if(!request.has_identity || !request.has_completion) continue;
        if(!history_initialized_) {
            mark_seen(request);
            continue;
        }
        if(was_seen(request)) continue;
        mark_seen(request);
        if(request.has_rate && request.prefill_tok_s > peak)
            peak = request.prefill_tok_s;
    }
    history_initialized_ = true;
    return peak;
}

float BasaltMetricsState::update_live_prefill(const BasaltSlotsReading & slots,
                                               std::uint64_t now_ms)
{
    PreviousPrefill next[kBasaltMaxSlots]{};
    std::size_t next_count = 0;
    float peak = 0.0f;

    auto store = [&](const BasaltSlotMetric & metric, std::uint64_t started_ms,
                     double baseline_done, bool measuring,
                     const PreviousPrefill * done_source) {
        if(next_count >= kBasaltMaxSlots) return;
        PreviousPrefill & previous = next[next_count++];
        previous.valid = true;
        previous.idle = metric.idle;
        previous.id = metric.id;
        if(done_source != nullptr) {
            previous.has_prefill_done = done_source->has_prefill_done;
            previous.done = done_source->done;
            previous.has_started = done_source->has_started;
            previous.started = done_source->started;
        }
        else {
            previous.has_prefill_done = metric.has_prefill_done;
            previous.done = metric.prefill_done;
            previous.has_started = metric.has_started;
            previous.started = metric.started;
        }
        previous.timestamp_ms = now_ms;
        previous.started_ms = started_ms;
        previous.baseline_done = baseline_done;
        previous.measuring = measuring;
    };

    auto measure = [&](double done, std::uint64_t started_ms, double baseline_done) {
        if(now_ms <= started_ms || done < baseline_done) return;
        const double elapsed_s = static_cast<double>(now_ms - started_ms) / 1000.0;
        const float candidate = finite_rate((done - baseline_done) / elapsed_s);
        if(candidate > peak) peak = candidate;
    };

    for(std::size_t i = 0; i < slots.count; ++i) {
        const BasaltSlotMetric & metric = slots.slots[i];
        if(!metric.has_id) continue;
        const PreviousPrefill * old = nullptr;
        for(std::size_t j = 0; j < kBasaltMaxSlots; ++j) {
            if(previous_prefill_[j].valid && previous_prefill_[j].id == metric.id) {
                old = &previous_prefill_[j];
                break;
            }
        }

        /* Basalt's started value is an epoch timestamp, not a slot ID. It
         * distinguishes consecutive requests which reuse a slot and whose
         * token counter happens to increase rather than reset. */
        const bool same_request = old != nullptr && old->has_started &&
                                  metric.has_started && old->started == metric.started;
        const bool counter_reset = old != nullptr && old->has_prefill_done &&
                                   metric.has_prefill_done &&
                                   metric.prefill_done < old->done;
        const bool active = metric.prefilling || metric.decoding;
        const bool continues = old != nullptr && old->measuring && same_request &&
                               !counter_reset;

        if(active && !continues) {
            /* Start a cumulative window only for an observed prefill with a
             * known request identity. An idle zero counter gives a useful
             * nearby baseline; otherwise the first numeric counter becomes
             * the baseline and no rate is invented for that sample. */
            std::uint64_t started_ms = now_ms;
            double baseline_done = metric.has_prefill_done ? metric.prefill_done : 0.0;
            if(old != nullptr && old->idle && old->has_prefill_done &&
               old->done == 0.0 && metric.has_started) {
                started_ms = old->timestamp_ms;
                baseline_done = 0.0;
            }
            const bool measuring = metric.prefilling && metric.has_started;
            if(measuring && metric.has_prefill_done)
                measure(metric.prefill_done, started_ms, baseline_done);
            /* If the first observation is already decoding, or its request
             * identity is unavailable, retain only a baseline. Continuing a
             * later counter would invent prefill from another request. */
            store(metric, started_ms, baseline_done, measuring, nullptr);
            continue;
        }

        if(continues) {
            if(metric.has_prefill_done) {
                if(!old->has_prefill_done || metric.prefill_done > old->done)
                    measure(metric.prefill_done, old->started_ms, old->baseline_done);
                /* A numeric decoding counter is the final prefill update for
                 * this request. Keep measuring only while prefill continues. */
                store(metric, old->started_ms, old->baseline_done,
                      metric.prefilling, nullptr);
            }
            else if(active) {
                /* Null is Basalt's not-yet-available counter value. Preserve
                 * the original window and numeric baseline across it, but only
                 * while the request identity remains available and unchanged. */
                store(metric, old->started_ms, old->baseline_done, true, old);
            }
            else {
                store(metric, now_ms, 0.0, false, nullptr);
            }
            continue;
        }

        /* No active measurement window: retain an idle/numeric baseline for
         * a possible near-term prefill, but do not manufacture a rate. */
        store(metric, now_ms, metric.has_prefill_done ? metric.prefill_done : 0.0,
              false, nullptr);
    }

    for(std::size_t i = 0; i < kBasaltMaxSlots; ++i) {
        previous_prefill_[i] = i < next_count ? next[i] : PreviousPrefill{};
    }
    return peak;
}

float BasaltMetricsState::current_prefill(std::uint64_t now_ms) const
{
    if(!valid_ || !std::isfinite(sample_.prefill_tok_s) ||
       sample_.prefill_tok_s <= 0.0f) return 0.0f;
    if(now_ms < prefill_until_ms_) return sample_.prefill_tok_s;
    if(now_ms - prefill_until_ms_ >= kPrefillFadeMs) return 0.0f;
    const float remaining = 1.0f - static_cast<float>(now_ms - prefill_until_ms_) /
                                      static_cast<float>(kPrefillFadeMs);
    return sample_.prefill_tok_s * remaining;
}

void BasaltMetricsState::publish(const BasaltSlotsReading & slots,
                                 const BasaltRequestMeasurement * requests,
                                 std::size_t request_count, std::uint64_t now_ms)
{
    if(request_count != 0 && requests == nullptr) {
        invalidate();
        return;
    }
    sample_.decode_tok_s = std::isfinite(slots.decode_tok_s) && slots.decode_tok_s > 0.0f
                               ? slots.decode_tok_s
                               : 0.0f;
    const float live_prefill = update_live_prefill(slots, now_ms);
    const float completed_prefill = update_completed_prefill(requests, request_count);
    const float candidate = std::max(live_prefill, completed_prefill);
    if(candidate > 0.0f) {
        const float retained = valid_ ? current_prefill(now_ms) : 0.0f;
        sample_.prefill_tok_s = std::max(retained, candidate);
        prefill_until_ms_ = now_ms + kPrefillHoldMs;
    }
    else if(!valid_) {
        sample_.prefill_tok_s = 0.0f;
    }
    valid_ = true;
    last_success_ms_ = now_ms;
}

void BasaltMetricsState::invalidate()
{
    reset();
}

MetricsSample BasaltMetricsState::sample(std::uint64_t now_ms) const
{
    if(!valid_ || (now_ms >= last_success_ms_ &&
                   now_ms - last_success_ms_ >= stale_timeout_ms_)) return MetricsSample{};
    MetricsSample result = sample_;
    result.prefill_tok_s = current_prefill(now_ms);
    if(!std::isfinite(result.decode_tok_s) || result.decode_tok_s < 0.0f)
        result.decode_tok_s = 0.0f;
    if(!std::isfinite(result.prefill_tok_s) || result.prefill_tok_s < 0.0f)
        result.prefill_tok_s = 0.0f;
    return result;
}

struct BasaltMetricsProvider::SharedState {
    explicit SharedState(const BasaltMetricsConfig & initial_config) : config(initial_config)
    {
        logic.set_stale_timeout(freshness_timeout_ms(initial_config));
#ifdef ESP_PLATFORM
        mutex = xSemaphoreCreateMutex();
#endif
    }
#ifdef ESP_PLATFORM
    ~SharedState()
    {
        if(mutex != nullptr) vSemaphoreDelete(mutex);
    }
#endif

    BasaltMetricsConfig config;
    std::atomic<bool> active{false};
    std::atomic<bool> stop{false};
    std::atomic<bool> cancel{false};
    std::atomic<std::uint64_t> generation{0};
#ifdef ESP_PLATFORM
    SemaphoreHandle_t mutex = nullptr;
#else
    std::mutex mutex;
#endif
    BasaltMetricsState logic;
    BasaltSlotsReading slots{};
    BasaltRequestMeasurement requests[kBasaltMaxHistory]{};
};

BasaltMetricsProvider::BasaltMetricsProvider()
    : BasaltMetricsProvider(BasaltMetricsConfig{}) {}

BasaltMetricsProvider::BasaltMetricsProvider(const BasaltMetricsConfig & config)
    : state_(new (std::nothrow) SharedState(config))
{
#ifdef ESP_PLATFORM
    if(state_ != nullptr && state_->mutex == nullptr) state_.reset();
#endif
}

BasaltMetricsProvider::~BasaltMetricsProvider()
{
    if(state_ != nullptr) {
        state_->stop.store(true);
        state_->active.store(false);
        state_->cancel.store(true);
        StateLock lock(state_->mutex);
        state_->logic.invalidate();
    }
    state_.reset();
}

bool BasaltMetricsProvider::configure(const BasaltMetricsConfig & config)
{
    if(state_ == nullptr || config.port == 0 || config.poll_interval_ms == 0 ||
       config.timeout_ms == 0) return false;
    BasaltMetricsConfig validated;
    if(!validated.set_host(config.host)) return false;
    validated.port = config.port;
    validated.poll_interval_ms = config.poll_interval_ms;
    validated.timeout_ms = config.timeout_ms;
    StateLock lock(state_->mutex);
    if(worker_started_) return false;
    state_->config = validated;
    state_->logic.set_stale_timeout(freshness_timeout_ms(validated));
    return true;
}

bool BasaltMetricsProvider::configure(const char * host, std::uint16_t port,
                                      std::uint32_t poll_interval_ms,
                                      std::uint32_t timeout_ms)
{
    BasaltMetricsConfig config;
    if(!config.set_host(host)) return false;
    config.port = port;
    config.poll_interval_ms = poll_interval_ms;
    config.timeout_ms = timeout_ms;
    return configure(config);
}

MetricsSample BasaltMetricsProvider::update(float elapsed_seconds)
{
    (void)elapsed_seconds;
    if(state_ == nullptr || !state_->active.load()) return MetricsSample{};
    StateLock lock(state_->mutex);
    if(!state_->active.load()) return MetricsSample{};
    return state_->logic.sample(radar_monotonic_ms());
}

void BasaltMetricsProvider::set_active(bool active)
{
    if(state_ == nullptr) return;
    /* Invalidate responses belonging to the previous visible session. This
     * matters when a view is hidden and shown again during a bounded request. */
    state_->generation.fetch_add(1);
    if(!active) {
        state_->active.store(false);
        state_->cancel.store(true);
        StateLock lock(state_->mutex);
        state_->logic.invalidate();
        return;
    }

    StateLock lock(state_->mutex);
    if(state_->stop.load()) return;
    state_->active.store(true);
    if(!worker_started_) {
        if(start_worker()) worker_started_ = true;
        else state_->active.store(false);
    }
}

bool BasaltMetricsProvider::start_worker()
{
    WorkerStart * start = new (std::nothrow) WorkerStart{state_};
    if(start == nullptr) return false;
#ifdef ESP_PLATFORM
    /* A dedicated stack keeps HTTP/TLS and JSON parser recursion away from
     * the LVGL task. The task is low priority and self-terminating. */
    if(xTaskCreate(worker_entry, "radar_basalt", 12288, start, 1, nullptr) != pdPASS) {
        delete start;
        return false;
    }
#else
    std::thread thread;
    try {
        thread = std::thread(worker_entry, start);
    }
    catch(const std::system_error &) {
        delete start;
        return false;
    }
    /* Once the thread exists it owns start. Detaching a valid joinable thread
     * does not normally fail; do not delete start in that exceptional path. */
    thread.detach();
#endif
    return true;
}

void BasaltMetricsProvider::worker_entry(void * argument)
{
    WorkerStart * start = static_cast<WorkerStart *>(argument);
    if(start == nullptr) return;
    std::shared_ptr<SharedState> state = start->state;
    delete start;
    worker_main(state);
#ifdef ESP_PLATFORM
    state.reset();
    vTaskDelete(nullptr);
#endif
}

void BasaltMetricsProvider::worker_main(std::shared_ptr<SharedState> state)
{
    while(!state->stop.load()) {
        if(!state->active.load()) {
            radar_sleep_ms(kWorkerSleepMs);
            continue;
        }

        /* The worker is the only thread that clears cancellation, and only
         * between requests. A hide/show during an older request therefore
         * cannot accidentally re-enable that request. */
        state->cancel.store(false);
        const std::uint64_t generation = state->generation.load();
        if(!state->active.load() || generation != state->generation.load()) continue;

        const std::uint64_t started_ms = radar_monotonic_ms();
        const std::uint64_t cycle_deadline_ms = deadline_after(
            started_ms, 2ULL * static_cast<std::uint64_t>(state->config.timeout_ms));
        bool valid = false;
        HttpClient client;
        client.cancel = &state->cancel;
        const HttpConfig http_config{state->config.host, state->config.port,
                                     state->config.timeout_ms};
        if(http_open(client, http_config, "/slots", "application/json",
                     cycle_deadline_ms)) {
            JsonInput input(&http_read_callback, &client, kMaxSlotsResponseBytes);
            valid = parse_slots_stream(input, state->slots);
            http_close(client);
        }
        if(valid && generation == state->generation.load() && state->active.load()) {
            /* A failed second request invalidates the pair; never publish a
             * slots snapshot with an unparsed or stale history response. */
            valid = false;
            if(http_open(client, http_config, "/metrics", "application/json",
                         cycle_deadline_ms)) {
                JsonInput input(&http_read_callback, &client, kMaxMetricsResponseBytes);
                std::size_t count = 0;
                valid = parse_metrics_stream(input, state->requests,
                                             kBasaltMaxHistory, count);
                if(valid) {
                    StateLock lock(state->mutex);
                    if(generation == state->generation.load() && state->active.load())
                        state->logic.publish(state->slots, state->requests, count,
                                             radar_monotonic_ms());
                }
                http_close(client);
            }
        }
        if(!valid) {
            StateLock lock(state->mutex);
            if(generation == state->generation.load() && state->active.load())
                state->logic.invalidate();
        }

        const std::uint64_t elapsed_ms = radar_monotonic_ms() - started_ms;
        std::uint32_t remaining = elapsed_ms < state->config.poll_interval_ms
                                      ? state->config.poll_interval_ms -
                                            static_cast<std::uint32_t>(elapsed_ms)
                                      : 0;
        while(remaining != 0 && !state->stop.load() && state->active.load()) {
            const std::uint32_t slice = std::min(remaining, kWorkerSleepMs);
            radar_sleep_ms(slice);
            remaining -= slice;
        }
    }
}

} /* namespace winter */
