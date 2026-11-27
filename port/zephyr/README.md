# Zephyr port (reference)

This folder shows how the portable core in `src/` is integrated on a Nordic nRF52/nRF53 target running Zephyr (nRF Connect SDK).

| File | Purpose |
|---|---|
| `app_main.c` | Threads, event flags, watchdog supervisor, and the 1 Hz control loop |
| `bus_i2c.c` | `bus_t` and `ph_clock_t` adapters, with I2C serialised by a recursive mutex |
| `kv_nvs.c` | `kv_backend_t` on Zephyr NVS (`nvs_read_hist` gives the history the settings store needs) |
| `pulse_counter_nrfx.c` | GPIOTE → (D)PPI → TIMER counter that needs no CPU, with a SENSE-mode wake-up for sleep |
| `board.h` | Hardware hooks you implement for your own board |

> **Status:** this layer is a reference. It was written against the nrfx 3.x instance-based GPIOTE API (NCS 2.6+). It is **not** built by the host `make`/CMake build, because that needs the vendor SDK and a `board.c`. The portable core it calls is built and unit-tested on the host.
