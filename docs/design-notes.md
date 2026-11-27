# Design notes

These notes explain the main decisions and the trade-offs behind them. Constants named here are the illustrative values used in tests and the simulator.

## 1. Logic and effects are separated

Each control module has the same shape:

```
inputs snapshot ──► pure decision logic ──► effects/ops callbacks
```

- Reading hardware is done once per tick by the caller. Modules never block on I/O, so their worst-case execution time is bounded and easy to reason about.
- Effects such as switching loads, selecting a charger input, or changing the radio mode are function pointers. Tests record them; the target calls board hooks.
- Modules keep no globals. Several instances can exist side by side, which the tests rely on.

## 2. Table-driven FSM

`fsm.c` is about 30 lines. The policy in `power_policy.c` is a const table:

```c
{ PWR_ACTIVE, g_critical,     a_active_to_critical, PWR_CRITICAL },
{ PWR_ACTIVE, g_keep_awake,   a_to_keep_awake,      PWR_KEEP_AWAKE },
{ PWR_ACTIVE, g_wired_charging, a_active_to_charging, PWR_CHARGING },
{ PWR_ACTIVE, g_idle_timeout, a_active_to_sleep,    PWR_SLEEP },
```

- **Row order is priority.** Safety (critical battery) comes before user intent (keep awake), then charging, then the idle timeout. Changing a priority means moving one line.
- **At most one transition per tick.** There are no cascades in a single step, so every intermediate state's entry action runs. A test checks this: critical and charging happening together while asleep take the charging row.
- **Guards are side-effect free; actions do the work.** Entry work that depends on the source state lives in the action. For example, `peripherals_asleep` tracks whether waking is needed, so leaving CRITICAL behaves correctly whether it was entered from SLEEP or from ACTIVE.

## 3. Charge arbiter

Two inputs share one charger. Wired is preferred. The generator cannot hold the constant voltage of the CV/taper phase.

| Rule | Reason |
|---|---|
| A bus error on any input returns `-EIO` and changes nothing | A failed read is not a lost source. Switching on it would cause relay or FET chatter |
| Stall = "source ready, charger idle, for `stall_detect_s` seconds, and no input limiting" | Catches a charger that never starts. The `weak_source` exception stops slow motion (input-current limiting) from counting as a fault |
| A faulty source is backed off for `backoff_ms` | Prevents retrying every second |
| The back-off is cleared as soon as the source disappears | A re-plug or new motion retries at once, which is what a user expects |
| Generator lock-out once the battery reaches taper, from **any** source | Without it, unplugging a nearly full battery while moving would hand it to a source that cannot finish the charge |
| Unlock needs `soc < ceiling` **and** `soc ≤ peak − drop` | The absolute ceiling alone cycles if taper starts below it. The relative drop alone could restart close to full |

Time comparisons use `ph_time_reached()`, which is wrap-safe, so a 32-bit millisecond uptime can wrap without breaking back-offs.

## 4. Brown-out protection

```
OCV ≈ VBAT − IBAT · R(T)        IBAT > 0 when charging
```

- Internal resistance comes from a small piecewise table indexed by temperature. In the cold it can be three or four times higher, which is when false shutdowns happen.
- **Two witnesses:** low OCV *and* low fuel-gauge SoC *and* no charger. A single bad ADC reading or a mis-learned gauge cannot shut the device down on its own.
- **Debounce:** `confirm_samples` consecutive samples are needed. Any good sample resets the count.
- **Unload and reconfirm:** before committing, loads are removed and the cell is re-measured after it relaxes. A rebound above `rebound_ocv_mv` aborts the shutdown. The API makes this a separate step (`BO_ACT_UNLOAD_AND_CONFIRM` → `brownout_confirm()`) because only the caller can switch loads and wait.
- **Hysteresis:** recovery needs a higher OCV and a charger present, so the device does not oscillate at the edge.

## 5. Settings store

The failure model is a power loss at any instant, flash bit errors, and firmware that changes the layout over time.

- **One record per field.** A torn write damages one field, not the whole configuration.
- **Frame = magic, seq, CRC-32 (over seq and payload), payload.** Serialisation is explicit little-endian, with no packed structs, so the format does not depend on the compiler or the alignment.
- **Two copies per write, each with its own sequence number.** Log-structured stores such as Zephyr NVS skip a write identical to the latest version. Different sequence numbers make sure both copies are really stored. If power fails during the second write, the first copy is intact.
- **Reads walk the history, newest first,** and take the first version with the correct length, magic, and CRC. A record of another length is treated as foreign (an older layout) and never misread.
- **Migration:** a reserved version record triggers the application's `migrate()` hook. The hook can read old records (for example a timeout stored in minutes under another id) before everything is rewritten in the current layout.
- **Self-healing:** fields that fail validation or cannot be read are reset to defaults and persisted. The next boot then reports `SETTINGS_LOADED`.

## 6. Mailbox and tunnelling

Many USB-PD controllers expose a four-character command register plus a data register. The application can also only reach a battery charger *through* the PD controller's own I2C master. `mailbox.c` implements:

1. write the input payload, then the command;
2. poll the command register until it is cleared (done), reads as the reject code, or the timeout runs out;
3. read the output payload.

`tunnel_read()` and `tunnel_write()` build on this and check the status nibble that reports a NAK from the downstream device. Command codes and register addresses are configuration, not constants, so the transport works with any device using this pattern.

## 7. Low-power details (target)

- The pulse counter uses a GPIOTE IN channel routed by (D)PPI to a TIMER in counter mode, so the CPU never wakes per pulse. In sleep the pin is switched to GPIO SENSE, which uses almost no current, and the first edge wakes the power thread. Counting resumes so the next tick can tell real motion from a single stray edge.
- Threads block on `k_event_wait` with bounded timeouts. A thread with no work still checks in with the supervisor, and the CPU sleeps between events.
- The watchdog is fed only when **all** workers have checked in since the last feed. Feeding it from a timer would only prove that the timer runs.
