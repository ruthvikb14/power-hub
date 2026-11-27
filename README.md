# power-hub-firmware

Portable C99 firmware core for a **battery power hub with two charging inputs**: a regulated wired supply (USB-C PD) and an unregulated, motion-driven generator. It covers power-state management, charge-source arbitration, brown-out protection, fault reporting, power-fail-safe settings, and register-level driver patterns. Every module is unit-tested on a PC and runs unchanged on a Zephyr RTOS target.

```
make          # build + run 230+ unit checks (gcc/clang, -Wall -Wextra -Wpedantic -Wconversion -Werror)
make sim      # run a scripted day: idle, charge, motion, drain to brown-out, recover
```

> **About this repository.** This is an independent implementation written from scratch to show embedded design techniques I use. It contains no code, configuration, calibration data, protocols, or hardware details from any employer or commercial product. All thresholds and constants are illustrative.

---

## Highlights

| Technique | Where | Why it matters |
|---|---|---|
| **Table-driven state machine**: `{from, guard, action, to}` rows, first match wins, one transition per tick | [`fsm.c`](src/fsm.c), [`power_policy.c`](src/power_policy.c) | The whole power policy and its priorities fit on one screen and can be reviewed and tested row by row |
| **Pure logic, effects injected**: modules read an input snapshot and act only through callback structs | all of `src/` | 100 % host-testable; the same object code links into the RTOS image |
| **Charge-source arbitration** with priority, fallback, stall detection, timed back-off cleared on unplug, and a CV-phase lock-out with a two-condition restart rule | [`charge_arbiter.c`](src/charge_arbiter.c) | Prevents stop/start cycling and never treats a failed bus read as a lost source |
| **Brown-out detection from estimated OCV**: IR-drop compensation with temperature-dependent resistance, two independent witnesses, debounce, unload-and-reconfirm, enter/exit hysteresis | [`brownout.c`](src/brownout.c) | Cold-weather load sag does not shut the device down; a really empty cell does |
| **Edge-triggered fault reporting**: one message per change, `code \| 0x80` on clear, drop-oldest queue | [`fault_reporter.c`](src/fault_reporter.c) | Callers poll freely; the radio link only carries changes |
| **Latched threshold alerts** with skip-to-deepest and hysteresis re-arm | [`level_alerts.c`](src/level_alerts.c) | No alert bursts on fast drops and no spam around a threshold |
| **Power-fail-safe settings**: per-field records, CRC-32 framing, two copies per write, history fallback, schema migration hook, validators that self-heal | [`settings_store.c`](src/settings_store.c) | A brown-out during a flash write never bricks the configuration |
| **Command-mailbox transport and I2C tunnelling** to a device that sits behind a PD controller | [`mailbox.c`](src/mailbox.c) | A common USB-PD controller pattern, with timeouts and reject detection |
| **Write-and-verify** for registers that may silently ignore writes | [`reg_verify.c`](src/reg_verify.c) | Configuration that matters is proven to stick |
| **Asymmetric spike filter** for pulse-derived speed | [`rate_estimator.c`](src/rate_estimator.c) | EMI can only *add* pulses, so drops pass through at once and jumps must repeat |
| **Zero-CPU pulse counting**: GPIOTE → (D)PPI → TIMER, switched to GPIO SENSE in sleep | [`port/zephyr/pulse_counter_nrfx.c`](port/zephyr/pulse_counter_nrfx.c) | Counting runs in hardware and the CPU sleeps through it |
| **Watchdog supervisor** that feeds only after every worker thread has checked in | [`port/zephyr/app_main.c`](port/zephyr/app_main.c) | A thread deadlocked on a stuck bus still resets the system |

## Architecture

```mermaid
flowchart LR
    subgraph HW["Hardware / RTOS (port/zephyr)"]
        I2C["bus_i2c.c<br/>mutex-serialised I2C"]
        NVS["kv_nvs.c<br/>flash KV with history"]
        PC["pulse_counter_nrfx.c<br/>GPIOTE→PPI→TIMER"]
        WDT["supervisor thread<br/>watchdog"]
    end

    subgraph CORE["Portable core (src/, host-tested)"]
        MB["mailbox / tunnel"]
        RV["reg_verify"]
        RATE["rate_estimator"]
        ARB["charge_arbiter"]
        BO["brownout"]
        POL["power_policy (FSM)"]
        LA["level_alerts"]
        FR["fault_reporter"]
        SET["settings_store"]
    end

    I2C --> MB & RV
    PC --> RATE
    NVS --> SET
    RATE --> ARB & POL
    MB --> ARB
    ARB -- events --> FR
    BO -- shutdown / recover --> POL
    POL -- effects --> HW
    FR -- edge messages --> COMMS["comms thread<br/>(BLE / UART)"]
```

The control loop runs at 1 Hz in a single power thread: read battery and charger, run the arbiter, run the brown-out guard, then run the policy. The modules share no hidden global state, so their order in the loop is the whole integration contract. More detail is in [docs/design-notes.md](docs/design-notes.md).

### Power policy

```mermaid
stateDiagram-v2
    [*] --> ACTIVE
    ACTIVE --> CRITICAL: soc ≤ enter
    ACTIVE --> KEEP_AWAKE: user request & soc > min
    ACTIVE --> CHARGING: wired charging
    ACTIVE --> SLEEP: idle timeout & no cable
    SLEEP --> CHARGING: wired charging
    SLEEP --> CRITICAL: soc ≤ enter
    SLEEP --> KEEP_AWAKE: user request
    SLEEP --> ACTIVE: motion
    CHARGING --> ACTIVE: charging ended
    KEEP_AWAKE --> ACTIVE: released or soc ≤ min
    CRITICAL --> CHARGING: wired charging
    CRITICAL --> ACTIVE: soc ≥ exit (hysteresis)
```

## Simulator output (excerpt)

`make sim` drives every module against a simple battery model, with time compressed:

```
[t=  19s soc= 23%] policy ACTIVE -> SLEEP
[t=  40s soc= 23%] >> cable plugged in
[t=  41s soc= 23%]   charger input -> WIRED
[t=  42s soc= 23%] policy SLEEP -> CHARGING
[t=  85s soc= 80%]   generator locked out (battery in CV phase)
[t= 106s soc= 92%] policy CHARGING -> ACTIVE
[t= 121s soc= 80%] rpm filter: raw 5000 rejected, holding 180
[t= 129s soc= 74%]   generator allowed again
[t= 129s soc= 74%]   charger input -> GENERATOR
[t= 136s soc= 73%] fault 1 RAISED
[t= 137s soc= 73%] fault 1 cleared
[t= 278s soc= 20%] battery alert: <= 20% (blink x1)
[t= 297s soc=  5%] policy ACTIVE -> CRITICAL
[t= 307s soc=  2%] brown-out suspected (OCV 3024 mV): loads off, re-measuring
[t= 307s soc=  2%] brown-out CONFIRMED -> software shutdown
[t= 335s soc= 20%] battery recovered -> leaving shutdown
[t= 335s soc= 20%] policy CRITICAL -> CHARGING
```

## Repository layout

```
include/        public headers (one per module, documented)
src/            portable core, C99, no OS calls, no heap
tests/          unit tests + dependency-free test harness + I2C device fakes
sim/            scenario simulator
port/zephyr/    reference RTOS integration (threads, I2C, NVS, nrfx pulse counter, watchdog)
docs/           design notes
```

## Building

| | |
|---|---|
| Make (Linux/macOS, MinGW on Windows) | `make` · `make sim` · `make clean` |
| CMake + CTest | `cmake -S . -B build && cmake --build build && ctest --test-dir build --output-on-failure` |
| With sanitizers | `cmake -S . -B build -DPH_SANITIZE=ON` |
| Zephyr target | `west build -b <board> port/zephyr` (you supply `board.c`, see [port/zephyr/README.md](port/zephyr/README.md)) |

The host build is warning-clean on gcc and clang, and the CMake build can enable ASan/UBSan with `-DPH_SANITIZE=ON`.

## Testing approach

- **Hardware is faked at the register level.** [`tests/test_drivers.c`](tests/test_drivers.c) has a PD-controller fake that runs mailbox commands with a configurable busy time, rejects unknown commands, and exposes a tunnelled device behind it. It also has a fuel-gauge fake that can silently drop writes.
- **Flash faults are injected.** [`kv_mem.c`](src/kv_mem.c) can flip bits in any stored version, store foreign-length blobs, and fail writes. The settings tests check recovery from each of these.
- **Time is injected.** Every timeout and back-off uses a `now_ms` input or a `ph_clock_t`, so tests run instantly and cover the exact boundaries.
- **Scenario test.** The simulator runs as a CTest case and exits non-zero if the scripted day does not complete. It caught a real issue: a symmetric spike filter held a stale rpm after a stop, which made the stall detector raise a false generator fault.

## License

MIT, see [LICENSE](LICENSE).
