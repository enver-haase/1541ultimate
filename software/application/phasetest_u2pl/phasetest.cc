/*
 * phasetest.cc (for Ultimate-II+L)
 *
 * Runs from RAM like an updater, but writes nothing to flash.
 * Moves the phase of sys_clock (PLL output CLKOS2) one step at a time away from
 * the point the boot loader calibrated, runs a memory test at every step, and
 * moves it back at the end. One step is 45 degrees of the 600 MHz VCO, 0.208 ns.
 *
 * The boot loader's move_sys_clock() ends two steps advanced from the point where
 * the sampled sys_clock edge meets the half_clock edge. The proposed change ends two
 * steps delayed instead, which is +4 steps from where this program starts.
 *
 * It asks which way to go. Alternating (+1, -1, +2, -2, ...) stops at the first
 * step that fails on either side, so one run gives the margin to the nearer limit.
 * Earlier only and later only find the limit on one side. A hang ends a run, so the
 * other side needs a run of its own. Each step is announced before its test, so a
 * hang shows which step it was.
 */

#include <stdio.h>
#include <stdlib.h>
#include "FreeRTOS.h"
#include "task.h"
#include "itu.h"
#include "host.h"
#include "c64.h"
#include "screen.h"
#include "stream.h"
#include "stream_uart.h"
#include "host_stream.h"
#include "u2p.h"
#include "userinterface.h"
#include "init_function.h"

#define TEST_WORDS     (1024 * 1024)   // 4 MB, far larger than any cache
#define TEST_PASSES    4
#define MAX_ALTERNATE  6               // alternating: two lines per distance
#define MAX_STEPS      12              // one side

static Screen *screen;
static UserInterface *user_interface;

static void settle(void)
{
    for (int j = 0; j < 1000; j++) {
        __asm__("nop");
    }
}

// Same register sequence as move_sys_clock() in ddr2_calibrator_lattice.c
static void pll_step(bool delay)
{
    LATTICE_PLL_SELECT = delay ? 1 : 5; // CLKOS2; bit 2 = PHASEDIR (0 delayed, 1 advanced)
    LATTICE_PLL_PULSE = 1;
    settle();
}

static uint32_t ram_test(volatile uint32_t *buf)
{
    uint32_t errors = 0;
    for (int pass = 0; pass < TEST_PASSES; pass++) {
        uint32_t modifier = (pass & 1) ? 0xFFFFFFFF : 0x55AA33CC;
        modifier ^= (uint32_t)pass << 24;
        for (uint32_t i = 0; i < TEST_WORDS; i++) {
            buf[i] = (i * 0x9E3779B1) ^ modifier;
        }
        console_print(screen, ".");  // progress: frozen dots mean a hang
        for (uint32_t i = 0; i < TEST_WORDS; i++) {
            if (buf[i] != ((i * 0x9E3779B1) ^ modifier)) {
                errors++;
            }
        }
        console_print(screen, ".");
    }
    return errors;
}

// Returns true when the step passed
static bool test_step(volatile uint32_t *buf, int offset)
{
    uint8_t measure = LATTICE_PLL_MEASURE2;
    console_print(screen, "%c%d (%c%d.%03d ns): %02x ",
            offset < 0 ? '-' : '+', abs(offset), offset < 0 ? '-' : '+',
            (abs(offset) * 208) / 1000, (abs(offset) * 208) % 1000, measure);
    uint32_t errors = ram_test(buf);
    if (!errors) {
        console_print(screen, "OK\n");
    }
    if (errors) {
        console_print(screen, "\033\022%u ERRORS\033\037\n", errors);
    }
    return errors == 0;
}

static void setup(const char *title)
{
    printf(title);
    InitFunction::executeAll();

    GenericHost *host = 0;
    Stream *stream = new Stream_UART;
    C64 *c64 = C64 :: getMachine();
    if (c64->exists()) {
        host = c64;
    } else {
        host = new HostStream(stream);
    }
    screen = host->getScreen();

    user_interface = new UserInterface(title, false);
    user_interface->init(host);
    host->take_ownership(user_interface);
    user_interface->appear();
    screen->move_cursor(0, 2);
}

static int current;    // steps from the calibrated point; delayed is positive

static void move_to(int target)
{
    while (current < target) {
        pll_step(true);
        current++;
    }
    while (current > target) {
        pll_step(false);
        current--;
    }
}

static void run_test(void)
{
    setup("\033\025** U2+L sys_clock Phase Test **\n\033\037");

    console_print(screen, "Steps of 0.208 ns, 4 MB RAM test each.\n"
                          "Dots stop = hung there. Power-cycle.\n");

    static const char *modes[] = { "Alternating: nearer limit", "Earlier only (-1, -2, ...)",
                                   "Later only (+1, +2, ...)", "Earlier from -5 (-5, -6, ...)" };
    int mode = user_interface->choice("Which way?", modes, 4);
    if ((mode < 0) || (mode > 3)) {
        return;
    }
    // The choice box leaves its frame behind; clear the rows it used.
    for (int y = 4; y < screen->get_size_y() - 3; y++) {
        screen->move_cursor(0, y);
        screen->repeat(' ', screen->get_size_x());
    }
    screen->move_cursor(0, 4);
    console_print(screen, "%s\n", modes[mode]);

    volatile uint32_t *buf = (volatile uint32_t *)malloc(TEST_WORDS * sizeof(uint32_t));
    if (!buf) {
        console_print(screen, "Cannot allocate test buffer.\n");
        return;
    }

    current = 0;
    bool ok = test_step(buf, 0);
    int failed = 0;     // 0: no step failed within MAX_STEPS
    int margin = 0;     // largest distance that passed on every side tried
    int first = 1;
    int last = (mode == 0) ? MAX_ALTERNATE : MAX_STEPS;
    if (mode == 3) {
        // For a build whose near steps are already known: -1 to -4 are passed over, not tested
        first = 5;
        margin = 4;
        console_print(screen, "-1 to -4 not tested.\n");
    }
    for (int distance = first; ok && (distance <= last); distance++) {
        for (int side = 0; ok && (side < 2); side++) {
            int target;
            if (mode == 0) {
                target = side ? -distance : distance;
            } else if (side == 1) {
                continue;
            } else {
                target = (mode == 2) ? distance : -distance;
            }
            move_to(target);
            ok = test_step(buf, target);
            if (!ok) {
                failed = target;
            }
        }
        if (ok) {
            margin = distance;
        }
    }

    move_to(0);
    console_print(screen, "Back: ");
    test_step(buf, 0);

    if (failed) {
        console_print(screen, "\033\025Failed at %c%d. ", failed < 0 ? '-' : '+', abs(failed));
    } else {
        console_print(screen, "\033\025None failed to %d. ", last);
    }
    console_print(screen, "Margin %d (%d.%03d ns)\033\037\n", margin, (margin * 208) / 1000, (margin * 208) % 1000);
    console_print(screen, "Please take a photo, then power-cycle.\n");
    free((void *)buf);
}

extern "C" int ultimate_main(int argc, char *argv[])
{
    run_test();
    while (1) {
        vTaskDelay(1000);
    }
    return 0;
}
