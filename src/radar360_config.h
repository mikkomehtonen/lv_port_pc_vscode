#ifndef WINTER_RADAR360_CONFIG_H
#define WINTER_RADAR360_CONFIG_H

/* Token-rate ranges are shared by the artwork, renderer and workload simulator.
 * Override these integer macros at build time and regenerate the instrument
 * artwork so its scale labels match the runtime. */
#ifndef RADAR360_DECODE_MAX_TOK_S
#define RADAR360_DECODE_MAX_TOK_S 500
#endif

#ifndef RADAR360_PREFILL_MAX_TOK_S
#define RADAR360_PREFILL_MAX_TOK_S 20000
#endif

#endif /* WINTER_RADAR360_CONFIG_H */
