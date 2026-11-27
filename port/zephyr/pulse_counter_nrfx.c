/*
 * SPDX-License-Identifier: MIT
 *
 * Zero-CPU pulse counter for nRF52/nRF53 using nrfx.
 *
 *     GPIO edge --(GPIOTE IN event)--> (D)PPI --> TIMERn COUNT task
 *
 * The CPU never wakes per pulse; the application samples the counter once
 * per period (CAPTURE + CLEAR). For deep sleep the pin is switched from a
 * GPIOTE IN channel (accurate, but keeps the high-frequency clock request
 * active) to the GPIO SENSE / PORT event (~0 uA), which only needs the first
 * edge to wake the system. On wake-up the IN channel is restored.
 *
 * Written against the nrfx 3.x instance-based GPIOTE API.
 */
#include <helpers/nrfx_gppi.h>
#include <nrfx_gpiote.h>
#include <nrfx_timer.h>
#include <zephyr/kernel.h>

#include "pulse_counter.h"

static const nrfx_gpiote_t g_gpiote = NRFX_GPIOTE_INSTANCE(0);
static nrfx_timer_t g_timer = NRFX_TIMER_INSTANCE(PULSE_COUNTER_TIMER_IDX);

static uint32_t g_pin;
static uint32_t g_last_capture; /* counter value at the previous take() */
static uint8_t g_in_channel;
static bool g_sense_mode;
static pulse_wake_cb_t g_wake_cb;

static void edge_handler(nrfx_gpiote_pin_t pin, nrfx_gpiote_trigger_t trigger, void *ctx)
{
    ARG_UNUSED(pin);
    ARG_UNUSED(trigger);
    ARG_UNUSED(ctx);
    /* only reached in SENSE mode: the IN channel has its interrupt disabled */
    if (g_sense_mode && g_wake_cb) {
        g_wake_cb();
    }
}

static int configure_trigger(bool sense)
{
    nrfx_gpiote_trigger_config_t trig = {
        .trigger = NRFX_GPIOTE_TRIGGER_LOTOHI,
        .p_in_channel = sense ? NULL : &g_in_channel, /* NULL => PORT event + SENSE */
    };
    const nrfx_gpiote_input_pin_config_t cfg = { .p_trigger_config = &trig };

    nrfx_gpiote_trigger_disable(&g_gpiote, g_pin);
    if (nrfx_gpiote_input_configure(&g_gpiote, g_pin, &cfg) != NRFX_SUCCESS) {
        return -EIO;
    }
    /* SENSE needs the interrupt to wake us; the IN channel feeds (D)PPI only */
    nrfx_gpiote_trigger_enable(&g_gpiote, g_pin, sense);
    g_sense_mode = sense;
    return 0;
}

int pulse_counter_init(uint32_t pin, pulse_wake_cb_t wake_cb)
{
    uint8_t ppi_ch;

    g_pin = pin;
    g_wake_cb = wake_cb;

    if (!nrfx_gpiote_init_check(&g_gpiote) &&
        nrfx_gpiote_init(&g_gpiote, NRFX_GPIOTE_DEFAULT_CONFIG_IRQ_PRIORITY) != NRFX_SUCCESS) {
        return -EIO;
    }
    if (nrfx_gpiote_channel_alloc(&g_gpiote, &g_in_channel) != NRFX_SUCCESS) {
        return -ENOMEM;
    }

    static const nrf_gpio_pin_pull_t pull = NRF_GPIO_PIN_PULLUP;
    nrfx_gpiote_trigger_config_t trig = {
        .trigger = NRFX_GPIOTE_TRIGGER_LOTOHI,
        .p_in_channel = &g_in_channel,
    };
    static const nrfx_gpiote_handler_config_t handler = { .handler = edge_handler };
    const nrfx_gpiote_input_pin_config_t cfg = {
        .p_pull_config = &pull,
        .p_trigger_config = &trig,
        .p_handler_config = &handler,
    };
    if (nrfx_gpiote_input_configure(&g_gpiote, pin, &cfg) != NRFX_SUCCESS) {
        return -EIO;
    }
    nrfx_gpiote_trigger_enable(&g_gpiote, pin, false);

    nrfx_timer_config_t tcfg = NRFX_TIMER_DEFAULT_CONFIG(NRFX_MHZ_TO_HZ(1));
    tcfg.mode = NRF_TIMER_MODE_COUNTER;
    tcfg.bit_width = NRF_TIMER_BIT_WIDTH_32;
    if (nrfx_timer_init(&g_timer, &tcfg, NULL) != NRFX_SUCCESS) {
        return -EIO;
    }

    if (nrfx_gppi_channel_alloc(&ppi_ch) != NRFX_SUCCESS) {
        return -ENOMEM;
    }
    nrfx_gppi_channel_endpoints_setup(ppi_ch, nrfx_gpiote_in_event_address_get(&g_gpiote, pin),
                                      nrfx_timer_task_address_get(&g_timer, NRF_TIMER_TASK_COUNT));
    nrfx_gppi_channels_enable(BIT(ppi_ch));

    g_last_capture = 0;
    nrfx_timer_enable(&g_timer);
    return 0;
}

uint32_t pulse_counter_take(void)
{
    /*
     * Never clear the running counter here: an edge between CAPTURE and CLEAR
     * would be lost. Take the difference from the previous capture instead;
     * unsigned subtraction also handles the 32-bit wrap.
     */
    const uint32_t now = nrfx_timer_capture(&g_timer, NRF_TIMER_CC_CHANNEL0);
    const uint32_t n = now - g_last_capture;
    g_last_capture = now;
    return n;
}

int pulse_counter_suspend(void)
{
    nrfx_timer_disable(&g_timer);
    return configure_trigger(true);
}

int pulse_counter_resume(void)
{
    int rc = configure_trigger(false);
    nrfx_timer_clear(&g_timer); /* timer is stopped here, so nothing can be lost */
    g_last_capture = 0;
    nrfx_timer_enable(&g_timer);
    return rc;
}
