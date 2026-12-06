/*
 * `timing`: the pack's frame clock against a simulated base, on the real chip.
 *
 * The radio task is paused for the test. No radio is needed. The "base" is arithmetic: its frames start every 20000 of its own
 * microseconds, and its crystal runs `ppm` away from ours. The radio task (core 0, top
 * priority, as the real one will be) locks to its beacons with otc_sync and wakes for every
 * event a pack has in a frame: the beacon window, its uplink, its downlink window. A beacon
 * "arrives" at the moment the base would send it; the task timestamps it on waking, as the
 * real task will timestamp the radio's interrupt.
 *
 * Measured: how late the task wakes for each event (it should be on the microsecond), how far
 * its planned uplink is from where the base expects it, and whether the lock ever drops,
 * with optional load: continuous Opus on core 1, and NVS writes (the flash cache goes off
 * while flash is written, which holds up anything not in internal RAM).
 */
#include "frame_test.h"
#include "device.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "bench.h"
#include "radio.h"
#include "esp_console.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nvs.h"
#include "otc/esp_frame_timer.h"
#include "otc/frame.h"
#include "otc/sync.h"

#define RADIO_PRIORITY 23 /* above audio (20) and everything else */
#define RADIO_CORE 0
#define RADIO_STACK_BYTES 4096
#define SLOT 7

static StackType_t radio_stack[RADIO_STACK_BYTES / sizeof(StackType_t)];
static StaticTask_t radio_tcb;
static StackType_t flash_stack[3072 / sizeof(StackType_t)];
static StaticTask_t flash_tcb;
static StaticSemaphore_t done_storage;
static SemaphoreHandle_t done;
static volatile bool flash_on;

/* Lateness buckets, microseconds: 0, 1, 2-4, 5-9, 10-49, 50-999, 1000 and over. */
#define BUCKETS 7
static const int32_t BUCKET_TOP[BUCKETS] = {0, 1, 4, 9, 49, 999, INT32_MAX};

typedef struct {
    uint32_t n, buckets[BUCKETS];
    int32_t max;
    uint64_t sum;
    uint32_t over_guard; /* later than the plan's guard: a real packet could be missed */
} late_t;

static struct {
    uint32_t seconds;
    int32_t ppm;
    uint32_t loss_pct;
    /* results */
    late_t open, up, down;
    int32_t worst_up_error_us;
    uint32_t frames, beacons, lost, locks_lost, flash_writes;
    uint32_t missed_late;   /* beacons missed because the task opened the receiver too late */
    uint32_t missed_window; /* beacons outside the window the plan opened: the lock was off */
    uint32_t up_skipped;    /* uplinks not sent because the task was too late for its slot */
    uint32_t down_missed;   /* downlinks missed because the task was too late */
    int32_t rate_ppb;
    uint32_t stack_free;
} job;

static void count(late_t *l, int32_t late, uint32_t guard)
{
    l->n++;
    l->sum += (uint32_t)late;
    if (late > l->max) {
        l->max = late;
    }
    if ((uint32_t)late > guard) {
        l->over_guard++;
    }
    for (int b = 0; b < BUCKETS; b++) {
        if (late <= BUCKET_TOP[b]) {
            l->buckets[b]++;
            break;
        }
    }
}

static const otc_layout_t LAYOUT = {
    .beacon_us = 700, .join_us = 300, .up_us = 480, .gap_us = 2000, .down_us = 480, .n_slots = 12};

static unsigned rng = 12345;

static unsigned rnd(unsigned n)
{
    rng = rng * 1664525u + 1013904223u;
    return (rng >> 8) % n;
}

static void radio_task(void *arg)
{
    (void)arg;
    otc_sync_config_t cfg = otc_sync_default_config();
    otc_sync_t sync;
    otc_sync_init(&sync, &cfg);
    /* The base: frame k starts at t0 + k x base_period (local microseconds, 16 fractional bits). */
    const int64_t base_period_q16 = ((int64_t)OTC_FRAME_US << 16) * (1000000 + job.ppm) / 1000000;
    const uint32_t t0 = otc_esp_ftimer_now() + 5000;
#define BASE_AT(frame, offset_us) \
    (t0 + (uint32_t)(((int64_t)(frame) * base_period_q16) >> 16) + (uint32_t)(offset_us))

    const uint32_t frames = job.seconds * 50;
    for (uint32_t f = 0; f < frames; f++) {
        job.frames++;
        uint32_t beacon_sync = BASE_AT(f, cfg.sync_offset_us) + rnd(5) - 2; /* +-2 us of jitter */
        bool heard = rnd(100) >= job.loss_pct;
        otc_frame_plan_t plan;
        if (!otc_sync_plan(&sync, f, SLOT, &plan)) {
            /* Searching: listen until a beacon arrives. The radio's interrupt is timestamped in
             * an interrupt handler in internal RAM, so the stamp is the true arrival time. */
            if (heard) {
                otc_esp_ftimer_wait_until(beacon_sync);
                otc_sync_beacon(&sync, beacon_sync, f, &LAYOUT);
                job.beacons++;
            }
            continue;
        }
        int32_t late = otc_esp_ftimer_wait_until(plan.beacon_open_us);
        count(&job.open, late, plan.guard_us);
        /* Heard only if the receiver was opened before the sync word, inside the window. */
        bool opened_in_time = (int32_t)(beacon_sync - (plan.beacon_open_us + (uint32_t)late)) > 0;
        bool in_window = (int32_t)(beacon_sync - plan.beacon_open_us) >= 0 &&
                         (int32_t)(plan.beacon_close_us - beacon_sync) >= 0;
        if (heard && !opened_in_time) {
            job.missed_late++;
        }
        if (heard && !in_window) {
            job.missed_window++;
        }
        if (heard && opened_in_time && in_window) {
            otc_esp_ftimer_wait_until(beacon_sync);
            otc_sync_beacon(&sync, beacon_sync, f, &LAYOUT);
            job.beacons++;
            otc_sync_plan(&sync, f, SLOT, &plan); /* re-plan from the fresh beacon */
        } else {
            if (!heard) {
                job.lost++;
            }
            otc_esp_ftimer_wait_until(plan.beacon_close_us);
            if (!otc_sync_missed(&sync)) {
                job.locks_lost++;
                continue;
            }
        }
        /* An uplink later than the guard would run into the next pack's slot: skip it. */
        late = otc_esp_ftimer_wait_until(plan.up_us);
        count(&job.up, late, plan.guard_us);
        if ((uint32_t)late > plan.guard_us) {
            job.up_skipped++;
        }
        if (f > 100) {
            int32_t err = (int32_t)(plan.up_us - BASE_AT(f, otc_layout_up_start_us(&LAYOUT, SLOT)));
            err = err < 0 ? -err : err;
            if (err > job.worst_up_error_us) {
                job.worst_up_error_us = err;
            }
        }
        late = otc_esp_ftimer_wait_until(plan.down_open_us);
        count(&job.down, late, plan.guard_us);
        if ((uint32_t)late > plan.guard_us + cfg.sync_offset_us) {
            job.down_missed++; /* opened after the downlink's sync word: that frame's audio is lost */
        }
    }
    job.rate_ppb = otc_sync_rate_ppb(&sync);
    job.stack_free = (uint32_t)uxTaskGetStackHighWaterMark(NULL) * sizeof(StackType_t);
    xSemaphoreGive(done);
    vTaskSuspend(NULL);
}

/* A setting written every 100 ms: far more often than anyone changes settings, so the NVS
 * pages fill and get erased during the test too. */
static void flash_task(void *arg)
{
    (void)arg;
    nvs_handle_t h;
    if (nvs_open("test", NVS_READWRITE, &h) != ESP_OK) {
        printf("NVS not available: no flash load\n");
        flash_on = false;
    }
    for (int32_t i = 0; flash_on; i++) {
        if (nvs_set_i32(h, "n", i) == ESP_OK && nvs_commit(h) == ESP_OK) {
            job.flash_writes++;
        }
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    if (h) {
        nvs_close(h);
    }
    xSemaphoreGive(done);
    vTaskSuspend(NULL);
}

static void print_late(const char *name, const late_t *l)
{
    printf("  %-14s %6lu  %4lu %4lu %4lu %4lu %4lu %4lu %4lu   %6.1f %6ld  %lu\n", name, (unsigned long)l->n,
           (unsigned long)l->buckets[0], (unsigned long)l->buckets[1], (unsigned long)l->buckets[2],
           (unsigned long)l->buckets[3], (unsigned long)l->buckets[4], (unsigned long)l->buckets[5],
           (unsigned long)l->buckets[6], l->n ? (double)l->sum / l->n : 0.0, (long)l->max,
           (unsigned long)l->over_guard);
}

static int cmd_timing(int argc, char **argv)
{
    const char *load = argc > 2 ? argv[2] : "all";
    memset(&job, 0, sizeof job);
    job.seconds = argc > 1 ? (uint32_t)atoi(argv[1]) : 10;
    job.ppm = argc > 3 ? atoi(argv[3]) : 25;
    job.loss_pct = argc > 4 ? (uint32_t)atoi(argv[4]) : 5;
    bool opus = strcmp(load, "opus") == 0 || strcmp(load, "all") == 0;
    bool flash = strcmp(load, "flash") == 0 || strcmp(load, "all") == 0;
    if (job.seconds < 1 || job.seconds > 3600 || job.ppm < -100 || job.ppm > 100 || job.loss_pct > 90 ||
        (!opus && !flash && strcmp(load, "none") != 0)) {
        printf("usage: timing [seconds] [none|opus|flash|all] [ppm -100..100] [loss %% 0..90]\n");
        return 1;
    }
    static bool started;
    if (!started) {
        esp_err_t e = otc_esp_ftimer_start();
        if (e != ESP_OK && e != ESP_ERR_INVALID_STATE) { /* INVALID_STATE: the radio task started it */
            printf("frame timer would not start (%s)\n", esp_err_to_name(e));
            return 1;
        }
        done = xSemaphoreCreateCountingStatic(2, 0, &done_storage);
        started = true;
    }
    device_watch_hold(true); /* the Opus load holds up live audio */
    if (!radio_pause(true)) {
        device_watch_hold(false);
        printf("the radio task did not pause\n");
        return 1;
    }
    printf("%lu s, base crystal %+ld ppm from ours, %lu %% of beacons lost, load: %s%s%s\n",
           (unsigned long)job.seconds, (long)job.ppm, (unsigned long)job.loss_pct, opus ? "Opus on core 1 " : "",
           flash ? "NVS writes every 100 ms" : "", !opus && !flash ? "none" : "");
    if (opus && !bench_load(true)) {
        printf("could not start the Opus load\n");
        radio_pause(false);
        device_watch_hold(false);
        return 1;
    }
    TaskHandle_t ft = NULL;
    if (flash) {
        flash_on = true;
        ft = xTaskCreateStaticPinnedToCore(flash_task, "flashload", sizeof flash_stack / sizeof(StackType_t), NULL,
                                           21, flash_stack, &flash_tcb, 1);
    }
    TaskHandle_t rt = xTaskCreateStaticPinnedToCore(radio_task, "radio", RADIO_STACK_BYTES / sizeof(StackType_t),
                                                    NULL, RADIO_PRIORITY, radio_stack, &radio_tcb, RADIO_CORE);
    xSemaphoreTake(done, portMAX_DELAY);
    vTaskDelete(rt);
    if (ft != NULL) {
        flash_on = false;
        xSemaphoreTake(done, portMAX_DELAY);
        vTaskDelete(ft);
    }
    if (opus) {
        bench_load(false);
    }
    radio_pause(false);
    device_watch_hold(false);
    printf("How late the radio task woke, microseconds (0 = on time):\n");
    printf("  event          count     0    1  2-4  5-9 10-49 50-999 1000+  avg    max  over guard\n");
    print_late("beacon window", &job.open);
    print_late("uplink", &job.up);
    print_late("downlink", &job.down);
    printf("frames %lu, beacons %lu, lost on purpose %lu, lock lost %lu times | uplink vs base: worst %ld us | "
           "base rate measured %+.1f ppm (set %+ld) | flash writes %lu | radio stack free %lu bytes\n",
           (unsigned long)job.frames, (unsigned long)job.beacons, (unsigned long)job.lost,
           (unsigned long)job.locks_lost, (long)job.worst_up_error_us, job.rate_ppb / 1000.0, (long)job.ppm,
           (unsigned long)job.flash_writes, (unsigned long)job.stack_free);
    printf("held up: beacons missed %lu, uplinks skipped %lu, downlinks missed %lu | beacons outside the window %lu\n",
           (unsigned long)job.missed_late, (unsigned long)job.up_skipped, (unsigned long)job.down_missed,
           (unsigned long)job.missed_window);
    return 0;
}

void frame_test_register(void)
{
    const esp_console_cmd_t cmd = {
        .command = "timing",
        .help = "Frame clock against a simulated base: timing [seconds] [none|opus|flash|all] [ppm] [loss %]",
        .func = cmd_timing,
    };
    ESP_ERROR_CHECK(esp_console_cmd_register(&cmd));
}
