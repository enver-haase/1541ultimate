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
 * The first run on hardware passed 0 to +4 and hung at +5. This version therefore
 * looks at the advanced side first, down to -4, and stops the delayed side at +4.
 * Each step is announced before its test, so a hang shows which step it was.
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
#define MAX_DELAYED    4               // +4 is the proposed calibration point; +5 hung
#define MAX_ADVANCED   4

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
        for (uint32_t i = 0; i < TEST_WORDS; i++) {
            if (buf[i] != ((i * 0x9E3779B1) ^ modifier)) {
                errors++;
            }
        }
    }
    return errors;
}

// Returns true when the step passed
static bool test_step(volatile uint32_t *buf, int offset)
{
    uint8_t measure = LATTICE_PLL_MEASURE2;
    console_print(screen, "%c%d steps (%c%d.%03d ns): meas %02x, ",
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

static void run_test(void)
{
    setup("\033\025** U2+L sys_clock Phase Test **\n\033\037");

    console_print(screen, "Moves sys_clock in 0.208 ns steps\n"
                          "and tests 4 MB of RAM at each step.\n"
                          "Writes nothing to flash.\n"
                          "If it hangs: power-cycle.\n\n");

    if (user_interface->popup("Start phase test?", BUTTON_YES | BUTTON_NO) != BUTTON_YES) {
        return;
    }

    volatile uint32_t *buf = (volatile uint32_t *)malloc(TEST_WORDS * sizeof(uint32_t));
    if (!buf) {
        console_print(screen, "Cannot allocate test buffer.\n");
        return;
    }

    int offset = 0;
    bool ok = test_step(buf, offset);

    // Advanced side first: this makes the sys -> half hold race worse
    while (ok && offset > -MAX_ADVANCED) {
        pll_step(false);
        offset--;
        ok = test_step(buf, offset);
    }
    int last_advanced_ok = ok ? offset : offset + 1;

    while (offset < 0) {
        pll_step(true);
        offset++;
    }
    console_print(screen, "Back at 0: ");
    test_step(buf, offset);

    // Delayed side last, up to the proposed point +4
    ok = true;
    while (ok && offset < MAX_DELAYED) {
        pll_step(true);
        offset++;
        ok = test_step(buf, offset);
    }
    int last_delayed_ok = ok ? offset : offset - 1;

    while (offset > 0) {
        pll_step(false);
        offset--;
    }
    console_print(screen, "Back at 0: ");
    test_step(buf, offset);

    console_print(screen, "\n\033\025Clean from %d to +%d steps.\033\037\n", last_advanced_ok, last_delayed_ok);
    console_print(screen, "Proposed point +4: %s\n", last_delayed_ok >= 4 ? "PASSED" : "FAILED");
    console_print(screen, "\nPlease take a photo, then power-cycle.\n");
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
