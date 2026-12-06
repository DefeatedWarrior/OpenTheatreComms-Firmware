/*
 * `bench`: how long Opus takes on this chip, and how much stack it needs.
 *
 * Each 20 ms frame the audio task must encode the microphone and decode what came back
 * (sometimes also rebuild a lost frame), with time left for the rest of the loop. This runs
 * the same calls on the same core, at a higher priority than the audio task (so live audio
 * stalls while it runs), on two signals:
 *   speech  a synthetic voice: a gliding harmonic series with syllable-rate gaps
 *   noise   full-band noise, the hardest thing to encode
 * and prints the average and worst time of each call for each complexity. `bench modes`
 * also compares constant with variable bit rate, audio bandwidths, bit rates, and loss
 * recovery (FEC) on with off.
 *
 * The task's stack is filled with a known pattern when it is created, so the figure printed
 * at the end is the deepest Opus went during the run.
 *
 * A development tool: its stack and codec states (83 kB of internal RAM) come from the heap
 * for the run only, so the pack does not carry them for good (setup mode's Wi-Fi needs them).
 */
#include "bench.h"
#include "device.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "otc/codec.h"

#define N OTC_CODEC_FRAME_SAMPLES
#define BENCH_STACK_BYTES (48 * 1024) /* same as the audio task */
#define BENCH_PRIORITY 21             /* above the audio task */
#define BENCH_CORE 1                  /* the audio core */

static StackType_t *stack;
static StaticTask_t tcb;
static StaticSemaphore_t done_storage;
static SemaphoreHandle_t done;
/* Its own codec states, in internal RAM like the audio task's. */
static uint8_t *enc_mem, *dec_mem;

/* Stack and codec states for a run, from internal RAM. False if there is not enough. */
static bool take_memory(void)
{
    const uint32_t caps = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
    stack = stack ? stack : heap_caps_malloc(BENCH_STACK_BYTES, caps);
    enc_mem = enc_mem ? enc_mem : heap_caps_aligned_alloc(8, OTC_ENCODER_BYTES, caps);
    dec_mem = dec_mem ? dec_mem : heap_caps_aligned_alloc(8, OTC_DECODER_BYTES, caps);
    if (stack && enc_mem && dec_mem) {
        return true;
    }
    printf("not enough internal RAM for the Opus test (%u bytes free)\n",
           (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
    return false;
}

static void give_memory(void)
{
    heap_caps_free(stack);
    heap_caps_free(enc_mem);
    heap_caps_free(dec_mem);
    stack = NULL;
    enc_mem = dec_mem = NULL;
}

static struct {
    int complexity; /* -1: a set of them */
    int frames;
    bool modes; /* compare constant and variable rate, with and without loss recovery */
    uint32_t stack_used;
} job;

typedef struct {
    uint64_t sum;
    uint32_t max;
    uint32_t n;
} timing_t;

static void add(timing_t *t, uint32_t us)
{
    t->sum += us;
    t->n++;
    if (us > t->max) {
        t->max = us;
    }
}

static uint32_t avg(const timing_t *t)
{
    return t->n ? (uint32_t)(t->sum / t->n) : 0;
}

static uint32_t rng = 1;

static int16_t noise_sample(void)
{
    rng = rng * 1664525u + 1013904223u;
    return (int16_t)(rng >> 16);
}

/* A rough voice: harmonics of a pitch that glides between 110 and 220 Hz, falling off at
 * 1/k, under a 4 Hz syllable envelope that drops to silence a fifth of the time. */
static void speech_frame(int16_t *pcm, int frame)
{
    static float phase;
    for (int i = 0; i < N; i++) {
        float t = (float)(frame * N + i) / OTC_CODEC_SAMPLE_RATE;
        float pitch = 165.0f + 55.0f * sinf(2.0f * (float)M_PI * 0.7f * t);
        phase += 2.0f * (float)M_PI * pitch / OTC_CODEC_SAMPLE_RATE;
        if (phase > 2.0f * (float)M_PI) {
            phase -= 2.0f * (float)M_PI;
        }
        float env = sinf(2.0f * (float)M_PI * 4.0f * t);
        env = env > -0.6f ? (env + 0.6f) / 1.6f : 0.0f;
        float v = 0.0f;
        for (int k = 1; k <= 24 && k * pitch < 7600.0f; k++) {
            v += sinf(phase * (float)k) / (float)k;
        }
        v = v * 6000.0f * env + (float)noise_sample() * 0.01f;
        pcm[i] = (int16_t)(v > 32767.0f ? 32767 : v < -32768.0f ? -32768 : v);
    }
}

static void noise_frame(int16_t *pcm)
{
    for (int i = 0; i < N; i++) {
        pcm[i] = (int16_t)(noise_sample() / 3);
    }
}

static uint32_t now_us(void)
{
    return (uint32_t)esp_timer_get_time();
}

typedef struct {
    const char *name;
    int bitrate;
    bool vbr, fec;
    int audio_hz;
} bench_mode_t;

/* What `bench modes` compares, all in the 64-byte radio slot. "wb" carries audio to 8 kHz,
 * "mb" to 6 kHz. Opus 1.6 only adds the recovery copy at complexity 1 and up, and in
 * wideband only at complexity 2 and up (docs/ARCHITECTURE.md, "Codec settings"). */
static const bench_mode_t MODES[] = {
    {"cbr wb24 fec", 24000, false, true, 8000},
    {"vbr wb24 fec", 24000, true, true, 8000},
    {"vbr wb24    ", 24000, true, false, 8000},
    {"vbr mb24 fec", 24000, true, true, 6000},
    {"vbr mb20 fec", 20000, true, true, 6000},
};

static void run(int complexity, bool noise, int frames, const bench_mode_t *mode)
{
    otc_codec_config_t cfg = OTC_CODEC_CONFIG_DEFAULT;
    cfg.complexity = complexity;
    if (mode != NULL) {
        cfg.bitrate = mode->bitrate;
        cfg.vbr = mode->vbr;
        cfg.fec = mode->fec;
        cfg.audio_hz = mode->audio_hz;
        cfg.max_bytes = OTC_CODEC_MAX_BYTES;
    }
    if (otc_encoder_init(enc_mem, OTC_ENCODER_BYTES, &cfg) != 0 || otc_decoder_init(dec_mem, OTC_DECODER_BYTES) != 0) {
        printf("  codec set-up failed\n");
        return;
    }
    static int16_t pcm[N], out[N];
    static uint8_t pkt[OTC_CODEC_MAX_BYTES], prev[OTC_CODEC_MAX_BYTES];
    int prev_len = 0;
    timing_t enc = {0}, dec = {0}, lost = {0}, rec = {0};
    uint32_t bytes = 0;
    for (int f = 0; f < frames; f++) {
        if (noise) {
            noise_frame(pcm);
        } else {
            speech_frame(pcm, f);
        }
        uint32_t t0 = now_us();
        int len = otc_encode(enc_mem, pcm, pkt);
        uint32_t t1 = now_us();
        if (len <= 0) {
            printf("  encode failed (%d)\n", len);
            return;
        }
        bytes += (uint32_t)len;
        /* Every eighth frame is "lost": conceal it, then rebuild it from the next packet, as
         * the playout buffer does. Otherwise decode as normal. */
        if (f % 8 == 7) {
            uint32_t t2 = now_us();
            otc_decode_lost(dec_mem, out);
            uint32_t t3 = now_us();
            add(&lost, t3 - t2);
        } else if (f % 8 == 0 && f > 0) {
            uint32_t t2 = now_us();
            otc_decode_recover(dec_mem, pkt, len, out);
            uint32_t t3 = now_us();
            add(&rec, t3 - t2);
        }
        uint32_t t4 = now_us();
        otc_decode(dec_mem, pkt, len, out);
        uint32_t t5 = now_us();
        add(&enc, t1 - t0);
        add(&dec, t5 - t4);
        memcpy(prev, pkt, (size_t)len);
        prev_len = len;
        /* Let the idle task and anything else on this core breathe between frames. */
        if (f % 10 == 9) {
            vTaskDelay(1);
        }
    }
    (void)prev_len;
    /* The worst frame the audio task can meet: encode, rebuild a lost frame, then decode. */
    uint32_t worst = enc.max + rec.max + dec.max;
    printf("  %2d %s %-6s %4lu  %5lu %5lu   %5lu %5lu   %5lu %5lu   %5lu %5lu   %5lu  %3lu%%\n", complexity,
           mode ? mode->name : "default     ", noise ? "noise" : "speech",
           (unsigned long)(bytes / (uint32_t)frames), (unsigned long)avg(&enc), (unsigned long)enc.max,
           (unsigned long)avg(&dec), (unsigned long)dec.max, (unsigned long)avg(&lost),
           (unsigned long)lost.max, (unsigned long)avg(&rec), (unsigned long)rec.max, (unsigned long)worst,
           (unsigned long)(worst * 100 / 20000));
}

static void bench_task(void *arg)
{
    (void)arg;
    static const int all[] = {0, 1, 2, 3, 4, 5, 6, 8, 10};
    printf("Opus, %d Hz, %d-sample frames, %d b/s. Times in microseconds; one frame is 20000.\n",
           OTC_CODEC_SAMPLE_RATE, N, 24000);
    printf("  cx mode         signal bytes  encode avg/max  decode avg/max  lost avg/max   rebuild avg/max  worst  of frame\n");
    for (size_t i = 0; i < sizeof all / sizeof all[0]; i++) {
        if (job.complexity >= 0 && all[i] != job.complexity) {
            continue;
        }
        int n = job.modes ? (int)(sizeof MODES / sizeof MODES[0]) : 1;
        for (int m = 0; m < n; m++) {
            const bench_mode_t *mode = job.modes ? &MODES[m] : NULL;
            rng = 1;
            run(all[i], false, job.frames, mode);
            rng = 1;
            run(all[i], true, job.frames, mode);
        }
    }
    job.stack_used = BENCH_STACK_BYTES - (uint32_t)uxTaskGetStackHighWaterMark(NULL) * sizeof(StackType_t);
    xSemaphoreGive(done);
    vTaskSuspend(NULL);
}

/* Load for other tests: encode and decode without pause (a pause of one tick every ten
 * frames) at the audio task's priority, so core 1 and the shared cache are as busy as Opus
 * can make them. */
static volatile bool load_on;
static TaskHandle_t load_task;

static void bench_load_task(void *arg)
{
    (void)arg;
    otc_codec_config_t cfg = OTC_CODEC_CONFIG_DEFAULT;
    otc_encoder_init(enc_mem, OTC_ENCODER_BYTES, &cfg);
    otc_decoder_init(dec_mem, OTC_DECODER_BYTES);
    static int16_t pcm[N], out[N];
    static uint8_t pkt[OTC_CODEC_MAX_BYTES];
    for (int f = 0; load_on; f++) {
        speech_frame(pcm, f);
        int len = otc_encode(enc_mem, pcm, pkt);
        if (len > 0) {
            otc_decode(dec_mem, pkt, len, out);
        }
        if (f % 10 == 9) {
            vTaskDelay(1);
        }
    }
    xSemaphoreGive(done);
    vTaskSuspend(NULL);
}

bool bench_load(bool on)
{
    if (done == NULL) {
        done = xSemaphoreCreateBinaryStatic(&done_storage);
    }
    if (on && load_task == NULL) {
        if (!take_memory()) {
            return false;
        }
        load_on = true;
        load_task = xTaskCreateStaticPinnedToCore(bench_load_task, "opusload", BENCH_STACK_BYTES / sizeof(StackType_t),
                                                  NULL, BENCH_PRIORITY - 1, stack, &tcb, BENCH_CORE);
        if (load_task == NULL) {
            give_memory();
        }
        return load_task != NULL;
    }
    if (!on && load_task != NULL) {
        load_on = false;
        xSemaphoreTake(done, portMAX_DELAY);
        vTaskDelete(load_task);
        load_task = NULL;
        give_memory();
    }
    return true;
}

static int cmd_bench(int argc, char **argv)
{
    if (load_task != NULL) {
        printf("the Opus load of another test is running\n");
        return 1;
    }
    job.modes = argc > 1 && strcmp(argv[1], "modes") == 0;
    if (job.modes) {
        argc--;
        argv++;
    }
    job.complexity = argc > 1 && strcmp(argv[1], "all") != 0 ? atoi(argv[1]) : -1;
    job.frames = argc > 2 ? atoi(argv[2]) : 250;
    if (job.complexity > 10 || job.frames < 16 || job.frames > 100000) {
        printf("usage: bench [modes] [complexity|all] [frames >= 16]\n");
        return 1;
    }
    if (done == NULL) {
        done = xSemaphoreCreateBinaryStatic(&done_storage);
    }
    if (!take_memory()) {
        return 1;
    }
    /* A fresh task every run, so its stack starts out filled with the known pattern again. */
    TaskHandle_t t = xTaskCreateStaticPinnedToCore(bench_task, "bench", BENCH_STACK_BYTES / sizeof(StackType_t),
                                                   NULL, BENCH_PRIORITY, stack, &tcb, BENCH_CORE);
    device_watch_hold(true); /* live audio stops while this runs */
    xSemaphoreTake(done, portMAX_DELAY);
    device_watch_hold(false);
    vTaskDelete(t);
    give_memory();
    printf("Deepest stack: %lu of %d bytes. Live audio was paused during the run.\n",
           (unsigned long)job.stack_used, BENCH_STACK_BYTES);
    return 0;
}

void bench_register(void)
{
    const esp_console_cmd_t cmd = {
        .command = "bench",
        .help = "Opus timing and stack on this chip: bench [modes] [complexity|all] [frames]",
        .func = cmd_bench,
    };
    ESP_ERROR_CHECK(esp_console_cmd_register(&cmd));
}
