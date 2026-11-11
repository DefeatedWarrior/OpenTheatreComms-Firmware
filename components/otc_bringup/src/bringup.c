#include "otc/bringup.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_console.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sdkconfig.h"

typedef enum { VERDICT_PASS, VERDICT_FAIL, VERDICT_SKIP } verdict_t;

static struct {
    const char *banner;
    const bu_test_t *tests;
    size_t count;
    /* the test in progress */
    int checks;
    int failures;
    bool skipped;
    /* the words typed after the test's name, if any */
    int argc;
    char **argv;
} s;

uint32_t bu_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

void bu_delay_ms(uint32_t ms)
{
    vTaskDelay(pdMS_TO_TICKS(ms));
}

static void line(const char *tag, const char *what, const char *fmt, va_list ap)
{
    printf("[%7lu]    %-5s ", (unsigned long)bu_ms(), tag);
    if (what != NULL) {
        printf("%s: ", what);
    }
    vprintf(fmt, ap);
    printf("\n");
}

bool bu_check(bool ok, const char *what, const char *fmt, ...)
{
    s.checks++;
    if (!ok) {
        s.failures++;
    }
    va_list ap;
    va_start(ap, fmt);
    line(ok ? "ok" : "FAIL", what, fmt, ap);
    va_end(ap);
    return ok;
}

void bu_info(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    line("", NULL, fmt, ap);
    va_end(ap);
}

int bu_arg(int n, int fallback)
{
    if (n < 1 || n >= s.argc) {
        return fallback;
    }
    char *end;
    long v = strtol(s.argv[n], &end, 10);
    return *end == '\0' && end != s.argv[n] ? (int)v : fallback;
}

void bu_skip(const char *fmt, ...)
{
    s.skipped = true;
    va_list ap;
    va_start(ap, fmt);
    line("SKIP", NULL, fmt, ap);
    va_end(ap);
}

static verdict_t run_one(size_t index)
{
    const bu_test_t *t = &s.tests[index];
    s.checks = 0;
    s.failures = 0;
    s.skipped = false;
    printf("[%7lu] == %u %s: %s\n", (unsigned long)bu_ms(), (unsigned)(index + 1), t->name, t->title);
    t->run();
    verdict_t v = s.failures > 0 ? VERDICT_FAIL : s.skipped ? VERDICT_SKIP : VERDICT_PASS;
    if (v == VERDICT_FAIL) {
        printf("[%7lu] RESULT %s: FAIL (%d of %d checks failed)\n", (unsigned long)bu_ms(), t->name,
               s.failures, s.checks);
    } else {
        printf("[%7lu] RESULT %s: %s (%d checks)\n", (unsigned long)bu_ms(), t->name,
               v == VERDICT_SKIP ? "SKIPPED" : "PASS", s.checks);
    }
    return v;
}

static void print_menu(void)
{
    printf("\n%s\n", s.banner);
    for (size_t i = 0; i < s.count; i++) {
        const bu_test_t *t = &s.tests[i];
        printf("  %2u  %-10s %s%s\n", (unsigned)(i + 1), t->name, t->title,
               t->manual_only ? "  [run by name only]" : t->hands_on ? "  [hands-on]" : "");
    }
    printf("Type a test's name or number to run it.\n"
           "  all   every test in order (hands-on ones wait for you)\n"
           "  auto  only the tests that need nobody\n"
           "  menu  this list\n\n");
}

static int run_many(bool include_hands_on)
{
    int pass = 0, fail = 0, skip = 0;
    static char summary[64][48];
    size_t rows = 0;
    for (size_t i = 0; i < s.count; i++) {
        const bu_test_t *t = &s.tests[i];
        if (t->manual_only || (t->hands_on && !include_hands_on)) {
            continue;
        }
        verdict_t v = run_one(i);
        pass += v == VERDICT_PASS;
        fail += v == VERDICT_FAIL;
        skip += v == VERDICT_SKIP;
        if (rows < 64) {
            snprintf(summary[rows++], sizeof summary[0], "  %-7s %s",
                     v == VERDICT_PASS ? "PASS" : v == VERDICT_FAIL ? "FAIL" : "SKIPPED", t->name);
        }
    }
    printf("\n[%7lu] SUMMARY: %d passed, %d failed, %d skipped\n", (unsigned long)bu_ms(), pass, fail,
           skip);
    for (size_t i = 0; i < rows; i++) {
        printf("%s\n", summary[i]);
    }
    printf("\n");
    return fail;
}

/* One handler serves every test command: look the command word up by name or number. */
static int cmd_test(int argc, char **argv)
{
    const char *word = argv[0];
    char *end;
    long n = strtol(word, &end, 10);
    for (size_t i = 0; i < s.count; i++) {
        if (strcmp(word, s.tests[i].name) == 0 || (*end == '\0' && n == (long)(i + 1))) {
            s.argc = argc;
            s.argv = argv;
            verdict_t v = run_one(i);
            s.argc = 0;
            return v == VERDICT_FAIL ? 1 : 0;
        }
    }
    printf("No test called '%s'. Type 'menu' for the list.\n", word);
    return 1;
}

static int cmd_all(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    return run_many(true);
}

static int cmd_auto(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    return run_many(false);
}

static int cmd_menu(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    print_menu();
    return 0;
}

static void add_command(const char *name, const char *help, esp_console_cmd_func_t func)
{
    const esp_console_cmd_t cmd = {.command = name, .help = help, .func = func};
    ESP_ERROR_CHECK(esp_console_cmd_register(&cmd));
}

void bu_run_console(const char *banner, const bu_test_t *tests, size_t count)
{
    s.banner = banner;
    s.tests = tests;
    s.count = count;

    esp_console_repl_t *repl = NULL;
    esp_console_repl_config_t repl_config = ESP_CONSOLE_REPL_CONFIG_DEFAULT();
    repl_config.prompt = "test>";
    repl_config.task_stack_size = 8192;
#if CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG
    esp_console_dev_usb_serial_jtag_config_t dev = ESP_CONSOLE_DEV_USB_SERIAL_JTAG_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_console_new_repl_usb_serial_jtag(&dev, &repl_config, &repl));
#else
    esp_console_dev_uart_config_t dev = ESP_CONSOLE_DEV_UART_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_console_new_repl_uart(&dev, &repl_config, &repl));
#endif

    add_command("menu", "List the tests", cmd_menu);
    add_command("all", "Run every test in order", cmd_all);
    add_command("auto", "Run the tests that need nobody", cmd_auto);
    /* Each test answers to its name and to its number. */
    static char numbers[64][4];
    for (size_t i = 0; i < count && i < 64; i++) {
        add_command(tests[i].name, tests[i].title, cmd_test);
        snprintf(numbers[i], sizeof numbers[i], "%u", (unsigned)(i + 1));
        add_command(numbers[i], tests[i].title, cmd_test);
    }

    print_menu();
    ESP_ERROR_CHECK(esp_console_start_repl(repl));
    vTaskDelete(NULL);
}
