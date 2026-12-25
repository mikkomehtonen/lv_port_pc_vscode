#ifndef WINTER_METRICS_H
#define WINTER_METRICS_H

namespace winter {

/* Token rates are expressed in tokens per second. The two rates are
 * independent so a prefill can overlap with an ongoing decode. */
struct MetricsSample {
    float decode_tok_s = 0;
    float prefill_tok_s = 0;
    /* True while at least one observed active request is thinking. Providers
     * clear this with the rest of a stale or invalidated sample. */
    bool thinking = false;
};

/* Renderer-independent interface for real and simulated metrics sources.
 * set_active() lets a view enable polling only while it is visible. The
 * default is deliberately a no-op for the allocation-free simulator. */
class MetricsProvider {
public:
    virtual ~MetricsProvider() = default;
    virtual MetricsSample update(float elapsed_seconds) = 0;
    virtual void set_active(bool active) { (void)active; }
};

} /* namespace winter */

#endif /* WINTER_METRICS_H */
