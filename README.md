# cxd2841er-fix

This repository builds patched Linux TV-tuner drivers for the Astrometa DVB-T2
stick and the Xbox One Digital TV Tuner. It packages the eleven affected DVB kernel
modules and provides scripts to install or remove them without replacing the
stock module files.

## Version checks

All eleven custom modules expose a version through their module metadata:

| Module | Version |
| --- | --- |
| `cxd2841er` | 1.1.24 |
| `r820t` | 1.0.9 |
| `mn88472` | 1.0.2 |
| `mn88473` | 1.0.6 |
| `rtl2832` | 1.0.0 |
| `tda18250` | 1.0.0 |
| `dvb-core` | 1.0.1 |
| `dvb-usb` | 1.0.5 |
| `dvb_usb_v2` | 2.0.3 |
| `dvb-usb-dib0700` | 1.0.3 |
| `dvb-usb-rtl28xxu` | 1.0.10 |

`CXD2841ER_VERSION` in `cxd2841er_priv.h` is used by both the module metadata and
the attachment log. Bump the affected module's version when releasing later
driver changes.

```sh
for module in $(make -s module-names); do
	printf '%s: ' "$module"
	modinfo -F version "upstream/linux/$module.ko"
done
modinfo -F version cxd2841er       # installed module file
cat /sys/module/cxd2841er/version  # module currently running in the kernel
```

Check the running version as well as the file version: replacing a module on
disk does not replace a copy that is already loaded. A successful attachment
also logs a line like:

```text
cxd2841er v1.1.24: CXD2837ER DVB-C/T/T2 frontend, chip ID 0xb1
```

## Module changes

### `cxd2841er` 1.1.24

- Waits 15–20 ms after the Sony software reset, verifies that TS output was
  enabled, and returns failed bank, reset, TS, tuner, gate and IF operations.
- Checks register access throughout setup, tuning, power changes and
  measurements. A failed tune invalidates cached state so later polling cannot
  report an earlier lock; recovery reinitializes the demodulator when needed.
- Keeps capabilities per frontend, validates chip identification and tuning
  requests, and requires valid acquisition state for lock, carrier, CNR and
  detected-QAM results.
- Corrects DVB-C and satellite carrier calculations, DVB-S/S2 switching,
  24/41 MHz crystal handling, signed/fractional CNR conversion and PRE/POST
  error-counter placement.
- Exposes `stats_mask`: status is always read; strength (`1`) and CNR (`2`) are
  enabled by default, while block errors (`4`), bit errors (`8`) and detected
  DVB-C QAM (`16`) remain optional.

### `r820t` 1.0.9

- On RTL2832U adapters with an R828D and Sony CXD2837ER, frontend 1
  selects the DVB-C Annex A input using the RF frequency before adding the IF.
  Register `0x05` bits 6:5 use `0x60` below 358 MHz and `0x00` at or above
  358 MHz. Panasonic, the primary frontend and terrestrial tuning keep their
  existing input settings. Use `dvb-usb-rtl28xxu` 1.0.10 with this tuner.

- The same Sony DVB-C pairing uses a dedicated filter gain, loop-through,
  pre-detection and AGC configuration. The tuner measures its internal
  calibration signal to choose the filter capacitor and code. Each measurement
  takes six 6-bit ADC samples, drops both extremes and sums the other four.
  The sweep adds time on the first tune, after reinitialization and when
  changing profiles or bandwidth. Retuning the same profile reuses the result.
- If the calibration PLL fails to lock or the sweep finds no usable response,
  the driver restores the normal registers and runs hardware calibration.
  An I²C or restore error stops the tune. Panasonic and terrestrial frontends
  continue to use hardware calibration directly.
- If both R828D hardware calibration attempts return code 0 or 15, warns and uses
  the narrowest filter for that tune. The next tune tries calibration again.
- Invalidates cached filter calibration when initializing the tuner, even
  if standby was skipped or failed before resetting the cached mode.
- Returns I2C, gate, calibration, standby and tuning failures instead of
  continuing with stale state, including `-ETIMEDOUT` when the PLL does not
  lock without an earlier I/O error.
- Clears cached lock and standard state after failures, checks every remaining
  calibration step, and preserves the original failure during gate cleanup.
- Releases shared tuner state when attachment fails and reports AGC as an
  uncalibrated relative strength rather than an invented dBm value.

### `mn88472` 1.0.2

- Uses signed CNR arithmetic and clamps nonpositive results to zero before
  scaling to millidecibels, preserving fractional precision for positive values.

- Writes firmware through the fixed program-data port, validates configuration
  and transfer limits, identifies parity failures, and clears active/statistics
  state before power or tune changes.
- Rejects false DVB-T, DVB-T2 and DVB-C locks using the demodulator error flags,
  QAM validity and VQLOCK, and accepts only DVB-C acquisition stages 8 or 9.
- Programs cable bandwidth and QAM, DVB-T mode and guard interval, and DVB-T2
  PLP selection without leaking settings from a previous tune. Explicit PLP
  IDs use ID lookup; the automatic fallback uses index lookup.
- Waits 10 ms after resetting the demodulator state machine before returning
  from a successful tune.
- Reports detected DVB-T modulation, hierarchy, code rates, FFT and guard;
  DVB-T2 modulation, code rate, FFT and guard; and DVB-C modulation and symbol
  rate only after complete valid reads.
- Keeps its state until the final frontend reference is released during USB
  removal. Its `stats_mask` uses the same bits and strength-plus-CNR default as
  the Sony module.

### `mn88473` 1.0.6

- Selects ID lookup for every explicit DVB-T2 PLP ID, including zero, and index
  lookup for automatic selection. Rejects IDs above 255, except the automatic
  sentinel, before tuner or register writes. Mode changes preserve other bits;
  failed mode/ID writes stop before resetting acquisition.
- Configures the DVB-T/C BER monitor before reading its counters. Checked masked
  writes clear BERSET1 bit 5 and select BERRDSET low nibble 5, preserving other
  bits. Disabled or unlocked BER collection performs no monitor operations.
- Scales the BER measurement length by `203 * 8` bits.
- Shares the signed, zero-clamped CNR conversion with MN88472; positive results
  retain millidecibel precision.
- Included in the build, version checks, installation and removal alongside
  MN88472; requires `CONFIG_DVB_MN88473=m` in the target kernel configuration.
- Exposes writable `stats_mask` with the same bit assignments as Sony and
  MN88472. Status is always read. The default `3` enables strength (`1`) and
  C/N (`2`); block counters (`4`) and bit counters (`8`, DVB-T/C only) are
  opt-in. Bit `16` is reserved for detected QAM, which is unsupported here.
  `0` reads status only and `31` enables every implemented statistics group.
  Disabled groups perform no measurement reads and report unavailable values.
- Selects Astrometa's final serial variable-clock TS recipe during init and
  every tune: clears `TSSET2[3]`, writes `TSSET1=0x1d`, `CLKSET1=0x03` and
  `FIFOSET=0x05`. All operations are checked. This overrides the startup
  table's fixed-clock defaults.
- Writes `0xf0 = 0x20` before entering download mode, uses single-byte
  writes through the fixed `0xf6` program-data port, and pauses at least 1 ms every 200 bytes. On upload `-EAGAIN`
  or an image parity failure, re-enters download mode and restarts the entire
  image, with at most five attempts and a 20 ms pause between attempts.
  Permanent transfer errors return immediately.
- Logs the upload attempt, failing byte offset and error; validates firmware size
  and transfer limits, and clears active/statistics state before initialization.
- Applies all 573 startup register writes in their original order on
  first initialization after attachment, even if firmware survived a reboot.
  Firmware is then reloaded, followed by `0x1c:0x36 = 0x99`, a read, and a
  write of `0x00`. Each operation is checked; cleanup attempts the final zero
  even when the preceding write or read fails.
- Checks parity before reusing firmware on a later initialization in the same
  attachment. Valid firmware is reused without replaying defaults or the
  `0x36` sequence. Failed initialization or corrupt firmware forces the full
  startup path on the next attempt.
- Clears old lock and statistics on status-read errors and starts each status
  query unlocked, including inactive and early acquisition states.
- Retains firmware parity checking before enabling output. Cold boot and repeated
  warm reboot with real MN88473 hardware still need verification.

### `rtl2832` 1.0.0

- Stops frontend setup and returns the tuner `set_params` error instead of
  programming the demodulator after a failed tuner operation.

### `tda18250` 1.0.0

- Validates platform data and chip-ID reads, returns the final charge-pump
  write error, and fails probe if initial standby cannot be entered.
- Uses the I2C client directly for power control so teardown does not depend on
  a frontend pointer that may already be detached, and publishes tuner state
  only after setup succeeds.

### `dvb-core` 1.0.1

- Preserves a demodulator resume error when tuner initialization succeeds.
  The USB v2 retry path serializes frontend recovery with tuning and requests
  a fresh tune after successful recovery. Install this core with `dvb_usb_v2`
  2.0.3 on kernels with modular DVB core.

- Wakes blocked demux and DVR readers during device removal and returns
  `-ENODEV` instead of leaving them asleep.
- Marks active mmap queues as failed and lets blocking `DMX_DQBUF` release the
  mutex needed by device removal.

### `dvb-usb` 1.0.5

- Rolls back PID filters, the PID parser, streaming, URBs and feed counts when
  the first legacy feed fails to start. Final-feed cleanup still completes if
  stopping the device reports an error.
- Drops data from failed bulk transfers and queues immediate recovery,
  including overflow and protocol errors. It pauses resubmission, drains URBs and
  checks the parent port: connected/enabled clears the endpoint and restarts
  receives; connected/disabled queues a USB-core device reset; disconnected
  stops recovery. Only failed repairs wait 500 ms before retrying, without
  restarting a stopped feed. A device reset can rebind the tuner and require
  TVHeadend to reopen it.
- Reports completion length, buffer capacity and endpoint in recovery warnings;
  resubmission failures are identified separately.
- Rebuild and deploy together with `dvb-usb-dib0700` 1.0.3; the shared
  stream/device structures changed.
- Exposes early frontend cleanup for bridge drivers, clears detached frontend
  pointers, and preserves the original error while reporting rollback errors.

### `dvb_usb_v2` 2.0.3

- Discards failed bulk transfers. A completion or resubmission error schedules
  one restart for the endpoint after an initial 100 ms. Repeated stalls back
  off until data arrives. The worker drains the queue,
  clears the endpoint halt and resubmits all transfers. Failed restarts back
  off from 500 ms to 8 seconds. Completion and restart logs are rate limited.
  Restart failures identify the failed operation and retry delay. Resume
  errors include the adapter, frontend, failed stage and active feed count.
- Cancellation and device removal do not trigger recovery. Last-feed stop,
  suspend and disconnect drain pending work. Resume restarts active feeds only.
  Isochronous transfers retain their per-request retry path.
- If resume fails with active feeds, the bridge retries after 250 ms and
  doubles the delay up to 8 seconds. Frontend retries reuse the existing
  power reference. USB submission and stream-start retries preserve feed
  counts. A failed stream start stops the bridge and drains submitted
  transfers before retrying. Repeated retry warnings are limited to one
  every 30 seconds. A single message reports successful restart.

- Initializes remote-control delayed work before any early return so cleanup
  can always cancel it safely.
- Rolls back submitted URBs, filters, streaming state and feed counts when any
  stream-start stage fails, and wakes waiters after clearing the streaming bit.

### `dvb-usb-dib0700` 1.0.3

- Rejects short USB control and I2C transfers, guards transfer lengths, returns
  clock/version errors, and cleans up a probe whose version read fails.
- Stops the Xbox power/reset sequence on the first GPIO error and fully unwinds
  partial demodulator or tuner attachment.
- Detaches Xbox frontends before unregistering their tuner and demodulator I2C
  clients, retaining module references until client removal is complete.
- Rounds bulk receive buffers upward to complete 512-byte USB packets. This
  prevents a final packet from overflowing the old 39,480-byte allocation.

### `dvb-usb-rtl28xxu` 1.0.10

- Install with `dvb_usb_v2` 2.0.3. When the R828D and CXD2837ER acquire
  or regain lock, the bridge checks the RTL2832U slave transport route.
  It restores changed register fields and checks the result, preserving PID
  filter controls and tables.
- During normal locked reception with an unfiltered feed, three seconds
  without MPEG-TS sync triggers a warning and another route check. Persistent
  silence repeats the check every three seconds and the warning at most every
  30 seconds. A single message reports when sync returns.
  Silence alone does not reset the tuner, demodulator or USB pipe.
- The optional module parameter `large_bulk=1` selects three 24,064-byte
  buffers for both frontends on high-speed R828D/CXD2837ER devices. Each
  buffer holds 128 TS packets or 47 USB packets. This increases queued
  capacity from 24,576 to 72,192 bytes and can increase delivery latency.
  The default remains six 4,096-byte buffers. Panasonic devices keep the
  default size and skip the Sony route checks.

- Enables tuner recovery only for the CXD2837ER and R828D pairing.
  Load this bridge together with `cxd2841er` 1.1.24 to enable it.

- Treats an incomplete USB control transfer as `-EIO` rather than accepting it
  as a successful register operation.

## RTL28xxU GPIO0 reset and demodulator detection

On RTL2832U adapters with an R828D tuner, the bridge uses the same reset
sequence for the Panasonic MN88472, MN88473 and Sony CXD2837ER. It actively
drives GPIO0 high, low and high for 10 ms each, keeping the output enabled.
If the final high write fails, the bridge tries once more and checks the
output value, direction and enable bits. An earlier pulse error still fails
the reset even if GPIO0 returns high.

The bridge resets the secondary demodulator before probing Panasonic. It
checks both Panasonic IDs on each read and waits 5 ms between attempts.
The third and final read gives slower devices at least 20 ms after the
rising edge. A Panasonic match ends detection after a single reset.

If no Panasonic ID matches, the bridge reads Sony register `0xfd` without
changing banks. Only a response of `0xb1` permits a second reset. The
bridge then selects Sony bank 0 and checks the ID again before attachment.
If a reset fails or the secondary demodulator is unidentified, detection
continues with the primary frontend provided the I²C gate closes successfully.

### CXD2837ER runtime recovery

Only the Sony frontend can request GPIO0 verification or reset after lock
timeouts. Panasonic firmware loading, initialization and tuning are unchanged.
The module option below has no effect on initial detection.

GPIO0 recovery is enabled by default. It applies only to the RTL2832U
bridge with an R828D tuner and a CXD2837ER on frontend 1. The setting
applies to all matching adapters. To disable it, add this line to
`/etc/modprobe.d/rtl28xxu.conf` and reboot with the updated modules installed.

```text
options dvb_usb_rtl28xxu cxd2837er_gpio_reset=0
```

Check the loaded value with
`cat /sys/module/dvb_usb_rtl28xxu/parameters/cxd2837er_gpio_reset`.
It reads `Y` when enabled and `N` when disabled. Remove the option and reboot
to restore the default.

A transient status read error during initial acquisition queues the
same single retry as a lock timeout. A late lock clears the failure count
and cooldown for the tuned channel even when new properties are staged.

The bridge checks GPIO0 after an unsuccessful software recovery, including
a retry that still reports a communication error during setup or the second
late-lock read. The check respects the 30-second cooldown and does not
run during ordinary status polling. It reads output value, direction and
output enable. Bit 0 should be 1, 0 and 1 respectively.
A healthy configuration needs no writes and produces no GPIO0 message.
If an initial read fails, the driver skips restoration. If the bits are
wrong, the bridge drives GPIO0 high, waits 10 ms and verifies all three
registers. This preserves the other GPIO pins. After a verified repair,
the driver checks chip ID `0xb1`, reinitializes the demodulator and tuner
and retries once. It does not repeat the check on that retry. If a repair
write or its readback fails, the driver invalidates the demodulator state
so the next tune must reinitialize it.

After three full software recoveries finish unlocked on a previously locked
channel, the next eligible recovery can drive GPIO0 high, low and high for
10 ms each. The driver checks for Sony chip ID `0xb1` before reinitializing
the demodulator and tuner and retrying the frequency. A GPIO or chip ID
failure stops that attempt. Check `dmesg` for `cxd2841er GPIO0 reset`.

A lock or verified restoration clears the failure count. Changes to frequency,
delivery system, bandwidth, stream ID, symbol rate, modulation, inversion or
inner FEC also clear the count and the previous channel's lock history.
The 30-second software recovery cooldown still applies. Reset pulses are limited
to one per adapter every five minutes, including failed pulses. Active
feeds, power transitions or a busy bridge skip both verification and reset. Software
recovery remains available, so applications that keep feeds open may
never trigger a hardware reset. Runtime GPIO0 behavior is experimental.

## R828D GPIO4 diagnostics and power control

Use the matching bridge, tuner and Sony modules from this release. Both
options default to on and apply to all matching adapters. The initial
tuner probe is unchanged. GPIO4 wiring varies by board. Register readback
cannot confirm that the tuner supply actually switched.

To see the GPIO4 state at the next frontend power-up and after failed
Sony software recovery, enable dynamic debug before reproducing the issue.

```sh
printf '%s\n' 'module dvb_usb_rtl28xxu format "R828D GPIO4" +p' \
  'module r820t format "R828D GPIO4" +p' | sudo tee /proc/dynamic_debug/control >/dev/null
sudo dmesg -w
```

For an actively driven, enabled tuner expect `val=0 dir=0 en=1`. The
values are the individual bit 4 fields. Replace `+p` with `-p` to stop
tracing. Cycle results and failures are rate-limited and visible without
dynamic debug.

To disable both options, add this line to `/etc/modprobe.d/rtl28xxu.conf`
and reboot. Remove it and reboot to restore the defaults.

```text
options dvb_usb_rtl28xxu r828d_gpio4_cycle=0 r828d_gpio4_power=0
```

**Sony timeout recovery** requires both `r828d_gpio4_cycle=1` and
`cxd2837er_gpio_reset=1`. The first eligible GPIO0 reset
runs normally. If it completes without error but fails to lock, the next
eligible reset on the same channel also cycles GPIO4. This requires three
more failed software recoveries and the five-minute reset cooldown. A
lock or channel change cancels escalation. Active feeds block the cycle.

The bridge puts the tuner in standby, drives GPIO4 high for 100 ms and
low for 50 ms, then resets GPIO0. These timings are experimental. It
checks output, direction and enable after each change and retries a failed
wake once. After a cycle, that adapter keeps driving GPIO4 across normal
power transitions. Panasonic never uses this timeout path.

**Normal power transitions** use `r828d_gpio4_power=1` on R828D adapters
with Sony CXD2837ER or Panasonic MN88472/MN88473. The bridge explicitly
drives and verifies GPIO4 low at activation and high at
shutdown. Panasonic firmware loading and demodulator recovery are unchanged.
After either option switches the tuner off, the next initialization checks
the raw R828D ID `0x69`, repeats crystal calibration and repeats image
rejection calibration unless `no_imr_cal=1`. The next tune recalibrates the
filter. Both frontends share this state. A failed wake or ID check leaves
recalibration pending.

## Sony acquisition and Tvheadend

The Sony terrestrial and cable frontend schedules lock checks through
the DVB frontend thread at approximately 20 ms intervals. Initial tuning,
carrier correction and full recovery each have a 2.5-second acquisition
window. The DVB-C demodulator-only restart has a one-second window.
The deadlines use elapsed time, including I²C traffic between polls.

The frontend releases its semaphore between polls so status requests and
new tunes can proceed while the signal settles. Individual I²C transfers,
reset pulses and tuner calibration still run synchronously. A new tune,
changed tuning properties, shutdown or reinitialization cancels pending
acquisition. Carrier correction runs once per acquisition. The driver
waits for the corrected signal before publishing lock and keeps the
original RF frequency available for recovery. If early tuner programming
fails, the retry records the normalized DVB-C bandwidth so the next poll
does not mistake it for a channel change.

On the CXD2837ER + R828D pairing, an unlocked automatic retry reports
`FE_TIMEDOUT` through frontend events and `FE_READ_STATUS`. This includes
a retry that checks for late lock during the reset cooldown. A late lock,
new tune, shutdown or initialization clears the flag. Transient status read
errors during acquisition or carrier correction leave the deadline unchanged.
If the final poll still fails with a retryable bus error, the driver returns
the error and retains the timeout for subsequent successful unlocked reads.
A GPIO0 diagnostic read error also preserves the timeout. A failed reset or
partial GPIO restore still requires hardware reinitialization.

One-shot tunes allow time for initial lock and carrier correction without
automatic recovery or timeout reporting. `NO_WAIT_LOCK` skips scheduled
acquisition and timeout reporting.

Use stock Tvheadend. Its service grace period and data timeout govern
when a subscription can move to another eligible tuner. The frontend
timeout flag alone does not force a switch. Check the subscription log
for the failed service instance and replacement input. A locked frontend
with no transport packets still depends on the stream timeout.

## Sony and R820T debug logs

Failures are reported in `dmesg` without debug flags. Warnings cover I2C
transfers, Sony tuner programming and checked gate callbacks, IF reads, reset/TS enable
and readback, frontend setup, snapshot release, and R820T initialization,
standby and tuning (including calibration and PLL failures). Tune warnings
identify the I2C device, stage, frequency, delivery system and error code;
TS warnings also include the readback value. A failed gate close or snapshot
release is reported even when an earlier operation has already failed.

Demodulator lock-wait expiry is reported too, without changing the existing
frontend return value. If a terrestrial or cable tune finishes unlocked,
the next poll checks for late lock. A transient status read error gets one
more read after 20 ms. If both reads fail, the driver returns the error
unless a verified GPIO0 repair allows another tuning attempt.
If the CXD2837ER and R828D are still unlocked on DVB-C Annex A at the
requested frequency, the driver first restarts acquisition on the active
demodulator. It disables TS output, reapplies bandwidth and IF settings,
issues a software reset and verifies TS output is enabled. A lock during
the next second preserves the tuner PLL and filter calibration
and cancels further recovery, including any pending GPIO0 escalation.

If acquisition still fails, the existing full recovery retries the original
frequency once. On RTL28xxU with an R828D and CXD2837ER this includes tuner
standby, reinitialization and fresh calibration. A failed carrier correction
that moved the tuner off frequency goes directly to full recovery.
One-shot and `NO_WAIT_LOCK` tunes skip automatic lock recovery.

After an unsuccessful reset, the frontend skips automatic resets for the
last failed frequency and delivery system for 30 seconds. Explicit tuning
requests still run. If R828D initialization failed, the next digital tune
must successfully reinitialize the tuner before programming the frequency,
even during cooldown. Changing the cached tuning parameters before the
next poll cancels the queued retry. A lock on that channel clears the cooldown.
If the carrier-offset adjustment loses lock, recovery uses the original frequency.

No lock-wait warning is emitted when `NO_WAIT_LOCK`
skips terrestrial/cable polling. Repeated warnings are rate-limited using the
kernel's standard mechanism, so a persistent fault can suppress later messages.
Successful tuning remains quiet unless debug tracing is enabled. These
messages describe driver-detected failures; they cannot detect every missing
transport packet or an application-side timeout.

```sh
sudo dmesg -w | grep --line-buffered -E 'cxd2841er|r820t'
```

Cable timeouts report whether the last poll lacked acquisition or had
acquisition without transport-stream lock. `reg88` is the raw acquisition
byte from bank `0x40`. Only bit 0 determines acquisition. TS lock still
requires bit 5 of register `0x10`. The acquisition restart trace includes
`reg88_before` and `reg88_last` from the last successful reads.
To capture only rate-limited
recovery summaries and tuner results, run the following commands. The
Sony trace shows the stage, requested frequency, lock status and error.
`cable_acquired` is -1 when unavailable. The tuner trace reports PLL lock
and the applied filter code after successful programming. `r05_input` shows
the programmed input bits from the register cache, without an extra I²C read.
On Sony DVB-C, a `measured` line reports gain, capacitor, filter code and
ADC sums. A `hardware fallback` line identifies the inconclusive stage.
The bridge trace shows the original GPIO registers when restoration is needed.
Read and restore failures and the result of a retune after restoration
are rate-limited and visible without enabling debug tracing.

```sh
printf '%s\n' 'module cxd2841er format "cxd2841er recovery" +p' \
  'module dvb_usb_rtl28xxu format "cxd2841er GPIO0" +p' \
  'module r820t format "r820t tune" +p' | sudo tee /proc/dynamic_debug/control >/dev/null
```

The extra traces use the kernel's [dynamic debug](https://docs.kernel.org/admin-guide/dynamic-debug-howto.html)
facility. On kernels with `/proc/dynamic_debug/control`, enable the useful
tuning traces with:

```sh
printf '%s\n' \
  'module cxd2841er func cxd2841er_attach +p' \
  'module cxd2841er func cxd2841er_tune_done +p' \
  'module cxd2841er func cxd2841er_set_frontend_* +p' \
  | sudo tee /proc/dynamic_debug/control >/dev/null
sudo dmesg -w
```

Reproduce a tune or retune while capturing the log. For attachment details,
enable tracing before reconnecting the tuner. The messages show:

- The failed tune-completion stage: bank selection, software reset, or TS enable.
- TS-enable readback (`stage=TS verify`, `ts_enable=0x00` on success). An
  acknowledged write that leaves output disabled returns `-EIO`. The driver
  retries setup once unless the tune is one-shot.
- Requested delivery system, frequency, symbol rate or bandwidth and setup
  return code. A successful setup can still be waiting for lock. In recovery
  summaries, status bit `0x10` indicates lock and `0x20` indicates timeout.
- Snapshot-release errors alongside the original read error, even if both fail.
- I2C addresses, crystal selection, and frontend flags at attachment.

These filters leave the existing per-register debug dump disabled unless it
was enabled separately. Turn off this module's debug messages afterward:

```sh
printf '%s\n' 'module cxd2841er -p' \
  'module dvb_usb_rtl28xxu format "cxd2841er GPIO0" -p' \
  'module r820t format "r820t tune" -p' | sudo tee /proc/dynamic_debug/control >/dev/null
```

## The bug

`cxd2841er_tune_done()` writes `0xfe = 0x01` (SW reset) then `0xc3 = 0x00`
(enable TS output) back-to-back:

```c
/* SW Reset */
cxd2841er_write_reg(priv, I2C_SLVT, 0xfe, 0x01);
/* Enable TS output */
cxd2841er_write_reg(priv, I2C_SLVT, 0xc3, 0x00);
```

The CXD2837ER NAKs every I2C transaction for ~10 ms while the SW reset is in
progress (measured: NAK'd at 0–4 ms, ACKed at 9.9 ms). The RTL2832 I2C-master
silently swallows the NAK'd write — the USB control transfer "succeeds", so the
driver never sees an error — and `0xc3` stays `0x01` (TS output disabled).

Symptoms: demod locks fine (TSLOCK=1, C/N ~26 dB, UCB=0) but the USB bulk pipe
carries only 0xFF idle filler; no TS packets ever reach the demux. Every other
register (TS pin config, clock mode, PIP settings) is correct.

## The fix

Wait for the SW reset to finish before re-enabling TS output:

```c
/* SW Reset */
cxd2841er_write_reg(priv, I2C_SLVT, 0xfe, 0x01);
/*
 * CXD2837ER NAKs all I2C transactions for ~10ms while the SW reset
 * is in progress. A write issued during that window is silently
 * dropped (the RTL2832 I2C master swallows the NAK), leaving the
 * TS output disabled even though the enable write below "succeeded".
 * Wait for the reset to complete before re-enabling TS output.
 */
usleep_range(15000, 20000);
/* Enable TS output */
cxd2841er_write_reg(priv, I2C_SLVT, 0xc3, 0x00);
```

## Driver error handling

- Failed bank-selection, reset and TS-enable writes are returned through both
  tuning paths. The existing 15–20 ms reset delay is preserved.
- Status, carrier-offset, signal-strength, SNR, BER and packet-error readers
  check I2C results before using register data. Failed measurements are marked
  unavailable rather than reported as valid readings.
- Frozen register snapshots are released after a read failure. If releasing
  the snapshot also fails, the original error is retained.
- Each frontend customizes its own capability table, so mixed chip variants
  cannot change the defaults used by subsequently attached tuners.
- Tuner programming and I2C-gate failures reach both tuning paths. Gate closure
  is attempted after tuner failure, preserving the original error if both fail.
- Failed tuner IF-frequency reads stop IF programming and propagate through all
  bandwidth paths, including cold starts. Valid zero IF and fixed-IF defaults
  remain supported.
- R820T calibration and normal tuning return `-ETIMEDOUT` when the PLL reports
  no lock, preserving an actual I2C error when one is present.

## Signal measurements

Terrestrial, cable and ISDB-T signal strength is now the demodulator's raw
16-bit relative AGC reading, rather than an absolute dBm estimate. The old
empirical formulas were not calibrated for the attached R828D tuner and could
produce implausible positive dBm values. Treat the relative value as an AGC
indicator, not a calibrated input level or a cross-device sensitivity comparison.
Satellite strength reporting, C/N, BER, UCB and hardware calibration settings
are unchanged. These correctness changes do not establish an RF sensitivity gain.

## Build

Requires only the standard kernel build tree (headers + .config), no full kernel
source:

```sh
make                  # builds all eleven modified modules
make clean            # removes module build outputs and dvb-check; no headers needed
make install          # same as ./build.sh install
make firmware-install # install only bundled firmware; no headers needed
make uninstall        # same as ./build.sh uninstall
make dkms             # register, build, and install through DKMS (uses sudo)
./build.sh install    # builds locally, then installs the modified modules (also the default)
./build.sh uninstall  # removes the modified modules from updates/, then runs depmod
```

`all`, `modules`, and `default` select the same module build. To target a
different kernel, use `make KERNELRELEASE=<release>`; `KDIR=/path/to/headers`
overrides the build-tree location. These settings also apply to `make install`
and `make uninstall`.

`make` detects `CONFIG_CC_IS_CLANG=y` in the kernel build tree and enables
`LLVM=1` automatically; an explicit `LLVM` setting takes precedence.
It requires every overridden driver to be configured as a module. When
`CONFIG_DVB_CORE=m`, all eleven modules are built. When `CONFIG_DVB_CORE=y`, the
built-in core cannot be replaced, so the build warns, skips `dvb-core`, and
builds the other ten modules. The core removal fixes are then absent.
USB v2 uses the built-in frontend thread for reinitialization in that case.
The stock interface cannot confirm tuner initialization or force a fresh
retune after that asynchronous retry.

`build.sh` builds in parallel, gets the install/remove set from `module-names`,
and validates every output file and its kernel release before copying anything.
It supports `INSTALL_MOD_PATH` for staged roots and otherwise uses `sudo` to
install under `/lib/modules/$(uname -r)/updates/`, then runs `depmod`. Build
against that exact kernel and architecture. Stop tuner users before manually
reloading the drivers, or reboot after installation or removal. Uninstall
removes only these overrides, preserving stock kernel modules and local build
outputs.

The [bundled firmware](firmware/README.md) includes the verified MN88472,
MN88473 and DiB0700 images for the Astrometa and Xbox tuners. Manual installation
and the DKMS post-install hook check their SHA-256 hashes and replace firmware
overrides under `/lib/firmware/updates/<kernel-release>/`. Linux searches that
directory before distribution firmware copies. Installation works offline;
`INSTALL_MOD_PATH` also stages the firmware under the selected root. Firmware
is retained on module uninstall for use by the stock drivers. Reconnect the
tuner or reboot to load the installed image.

### DKMS

Install DKMS, a kernel-compatible compiler/toolchain, and the matching kernel
headers first, then run:

```sh
make dkms
```

This copies the module sources into `/usr/src/linux-dvb-drivers-fixes-1.2.14`, registers
the package if needed, and asks DKMS to build and install it. It uses `sudo`
for system changes. Run the same command after editing the drivers to refresh
the sources and rebuild the selected kernel's modules. Use
`make dkms KERNELRELEASE=<release>` to select another installed kernel;
`KDIR=/path/to/headers` also works.

After DKMS reports the selected kernel's new version as installed, the
installer removes older `linux-dvb-drivers-fixes` registrations that are
only added or built. It keeps any version still installed on another kernel
or architecture, along with its sources. To upgrade a second kernel, run
`make dkms KERNELRELEASE=<release>` for that kernel too. The next successful
install cleans up versions that no kernel uses anymore.

Cleanup also checks for leftover source copies under `/usr/src` (or
`DKMS_SOURCE_TREE`). It only deletes older, unregistered directories with
matching package metadata and the expected installer layout. Symlinks,
directories with extra top-level files, and versions with unrecognized
DKMS status are left alone. A failed build or unconfirmed install skips
cleanup. If removal fails, resolve the DKMS error and rerun `make dkms`.

DKMS handles automatic rebuilds for later kernel updates. The same driver
configuration requirements, built-in DVB-core exception, and automatic LLVM
detection apply. Reload the drivers or reboot to use the installed modules.

Use either manual installation or DKMS for a kernel. If switching an existing
manual installation to DKMS, first run `make uninstall` for that kernel to
remove the manual copies from `updates/`. The DKMS package version in
`dkms.conf` is separate from the individual driver versions; the target forces
rebuild and installation of the complete module set. To remove this DKMS
package from all kernels:

```sh
sudo dkms remove -m linux-dvb-drivers-fixes -v 1.2.14 --all
```

## Verify

For verification with a real tuner:

```sh
dvbv5-scan -a 0 -f 1 -o ~/tvbox/dvb/channels.conf ~/tvbox/dvb/muxes
dvbv5-zap  -a 0 -f 1 -r -o /tmp/stream.ts -c ~/tvbox/dvb/channels.conf 'RTSH Kukesi'
mpv /tmp/stream.ts
```

## DVB diagnostic binary

`tools/dvb-check.c` builds a standalone Linux diagnostic command, independently
of the kernel modules or kernel build tree (Linux DVB userspace headers are
required for compilation):

```sh
make diagnostic
sudo ./dvb-check --kernel-log
sudo ./dvb-check --watch 1 --count 60 --kernel-log | tee dvb-report.txt
sudo ./dvb-check --table --watch 1
# Monitor only the frontend Tvheadend is currently using:
sudo ./dvb-check -a 0 -f 1 --table --watch 1
# Allow more time for a slow USB tuner:
sudo ./dvb-check --read-timeout 1 --table --watch 1
# Show chip-specific statistics and diagnostics:
sudo ./dvb-check --specialized --table --watch 1
sudo ./dvb-check -a 0 -f 1 --specialized --kernel-log
```

`--table` displays every discovered frontend together, one status row per
refresh. Columns show adapter/frontend, lock/reinitialization/timeout/read-error
state, frequency in MHz, signal with its reported units, C/N, interval post-BER,
reported uncorrected/error blocks (UCB), and the first read error for that row.
An error on one frontend does not stop the others. Each frontend has its own
BER baseline; retunes, resets, unlock and reinitialization invalidate it.

In a terminal with `TERM` set to something other than `dumb`, the table refreshes
in place. The previous table stays visible while tuners are read; each completed
table is drawn together without clearing the screen first. Shorter rows and
frames erase leftover text. File/pipe output and basic terminals retain plain
timestamped frames:

```sh
sudo ./dvb-check --table --watch 1 --count 60 --kernel-log | tee dvb-status.txt
```

Normal rows fit 80 columns for usual adapter numbering; long errors or large
counters may need more space. The table shows global layer 0; use the default
detailed mode for all layers, chip information and all read-error explanations.
`n/a` means no usable value, `baseline` needs another sample, `retune`/`reset`
invalidate an interval, and `no-bits` means its counter did not advance.
`raw:N` is a legacy driver BER value with an unspecified scale, not an interval
BER ratio. Detailed mode labels it `legacy_BER_raw`. Legacy signal/SNR and
uncorrected-block queries supplement missing or unsupported DVBv5 statistics;
explicitly unavailable DVBv5 values (including disabled statistics groups) stay
unavailable, and real I/O failures remain visible. Legacy signal/SNR are shown
as relative values, never converted into dBm/dB.
Relative AGC stays relative. A `!` after positive dBm flags suspicious driver
calibration/units. Sampling still queries frontends sequentially and does not
claim an atomic hardware snapshot or tune multiple devices.

`--specialized` adds profiles selected from the frontend's own kernel-reported
name: Sony CXD2837ER/2838ER/2841ER/2843ER/2854ER, Panasonic MN88472/MN88473
and Realtek RTL2832. These explanations describe this repository's drivers;
compare the loaded module versions printed in the report before applying them
to another driver build. Unknown names retain generic diagnostics. A module
loaded for another USB device never selects a frontend's profile.

The specialized report reads each matching module's current `stats_mask`,
decodes its bit assignments, and explains disabled strength/CNR/block/bit
statistics. Missing, invalid or unreadable masks remain unknown; it never assumes
the default or enables extra measurement traffic. MN88472 bit counters are
unimplemented regardless of bit 8; MN88473 only implements BER for DVB-T/C,
leaving DVB-T2 BER unavailable. Both Panasonic drivers accumulate counters,
but hardware sample lifetime/read-clear behavior is still unverified; these
diagnostics do not validate reception BER against an external reference.

For DVB-T2, PLP selection is labeled as a **request**, including explicit ID
zero and automatic selection. It is not a list of broadcast PLPs or proof of
the selected received PLP. The MN88473 profile explains that decoded
modulation/FEC/guard readback is unimplemented and those tune properties can be
cached requests. Sony's profile explains the one-second statistics cache and
the separate detected-QAM mask bit. Panasonic negative C/N and relative AGC
outside its 16-bit range are flagged for review without inventing RF
quality thresholds.
Sony can expose pre-FEC bit counters while `postBER` remains unavailable
(notably DVB-T/T2 and satellite); the specialized note identifies that case.
Detailed output already lists both sets of counters separately.

In specialized table mode, `NOTE (errors first)` replaces `ERROR`: actual read
errors take priority over explanatory notes. Long notes need a wide terminal;
the default detailed mode includes the full profile and diagnosis. The
existing completed-frame refresh also applies to specialized tables.

Global module diagnostics additionally report R820T IMR calibration selection,
TDA18250 power/PLL visibility limits, exposed debug settings, DVB-core shared
frontend/shutdown timing, and DiB0700 packet-buffer configuration. These global
settings do not establish which RF tuner is paired with a frontend. The mode
only reads existing DVB/sysfs information; it does not access raw I2C, switch
register banks, change monitor windows, tune, or modify module parameters.

Firmware running/parity, MN88473 startup-table/register-`0x36` state and TS-clock
configuration are not exposed by the frontend API. The profiles point to
`--kernel-log` and the driver's stage/offset/parity/TS error messages instead
of claiming these checks passed. Compare cold-boot and failed warm-boot reports;
an upload transfer error does not by itself establish a demodulator power fault,
and demodulator lock does not prove that the USB bridge delivers TS packets.

Prepared static binaries are in `dist/dvb-check-linux-aarch64` (OrangePi ARM64)
and `dist/dvb-check-linux-x86_64`. Copy the matching binary onto the Linux host,
make it executable, and run it there. They do not require libdvbv5 or Python.
Use `dist/SHA256SUMS` to verify the binary files. To build a static binary
locally, run `make -B diagnostic LDFLAGS=-static` with static libc development
files installed.

The report includes all discovered adapters/frontends, kernel-reported names,
named capability flags, delivery systems and ranges, current tune parameters,
lock/status bits, signal/C/N (with their actual units/scales), every exposed
statistics layer, bit/block counters, and interval post-BER when comparable
counters are available. It adds the device's USB IDs/topology/speed/power state,
bound bridge driver, exposed I2C devices on the same USB device, and global
loaded DVB module metadata including versions and R820T `no_imr_cal`.

Frontend names are not TVHeadend labels. Multiple frontends may share a physical
tuner. Physical tuner model/chip IDs are sometimes not exposed by legacy attach
drivers; the tool marks missing information rather than inferring it from a
loaded module. `--kernel-log` includes the full current kernel ring at exit,
including attachment/chip messages and USB errors. It does not clear the ring;
root permissions are usually needed, and older messages may already have
been overwritten. Ctrl+C ends monitoring and still collects the requested log.

The tool opens frontends with `O_RDONLY | O_NONBLOCK` and only queries
information/properties and status. It closes each frontend after inventory and
after each sample so the monitor does not hold a shared frontend across samples.
The kernel's shared-frontend open wait and frontend semaphore can still sleep
despite `O_NONBLOCK`. A signal timer interrupts those waits after a default
250 ms budget per frontend inventory/sample, then the next frontend is read.
Use `--read-timeout SECONDS` (0.01..60) to adjust that budget for slow hardware.
Uninterruptible driver I/O and device release cannot be bounded by this timer;
sampling remains sequential and the watch interval is a pause after each sweep.
Busy or temporarily unavailable frontends are reported as `BUSY`, `RETRY` or
`TIMEOUT` and retried on the next sample without failing the run. A successful
exit means collection finished, not that every frontend was readable.

Another application's use of a shared frontend can still prevent access to its
inactive sibling. Use `-a N`/`--adapter N` and `-f N`/`--frontend N` to select
Tvheadend's active frontend and avoid sibling waits altogether; without filters
all discovered frontends are checked. The
[Linux DVB API](https://docs.kernel.org/userspace-api/media/dvb/frontend_f_open.html)
allows read-only monitors alongside an existing tuning application. Like
[`dvb-fe-tool`'s monitor mode](https://github.com/gjasny/v4l-utils/blob/master/utils/dvb/dvb-fe-tool.c),
this uses a separate read-only descriptor, never Tvheadend's frontend event
queue or writable descriptor. It does not retune, scan I2C, reset devices, reload
tuner drivers, change power settings, enable debug flags, or read the transport stream.
One second is the recommended monitoring pause to limit extra polling.
Lock alone does not establish transport delivery or reception health.

BER intervals are rejected across observed tune changes, counter resets,
unlock, timeout and frontend reinitialization. Samples are not atomic: a retune
or reset completely between observations can escape detection. Missing statistics
are reported explicitly; a relative AGC value is not converted to invented dBm.
Devices are inventoried at startup, so restart the tool after hotplug.

For [usbmon](https://docs.kernel.org/usb/usbmon.html), the report checks each tuner's USB bus, its text interface under
`/sys/kernel/debug/usb/usbmon/`, and any `/dev/usbmonN` binary interface. It prints
an optional 20-second text-capture command for readable interfaces. If preparation
is needed, it prompts once before loading `usbmon` and/or mounting `debugfs`.
Only missing components are prepared, using `sudo` when not running as root.
Answering no, EOF, noninteractive input or setup failure disables USB tracing setup
for that run; tuner checks continue. Run with `sudo` for restricted interfaces.
The program undoes its own successful module load and mount on exit, including
Ctrl+C, SIGTERM, terminal hangup and a closed output pipe. Existing modules and
mounts are preserved; partial setup is rolled back. Cleanup uses noninteractive
`sudo` when needed and reports failures without forcing a busy unmount or module
removal. SIGKILL, crashes and power loss cannot guarantee cleanup. Capture still
starts manually.
The text trace includes all devices
on that bus and may grow quickly. Binary usbmon interfaces require an additional
capture tool such as tcpdump. Keep USB traces with the diagnostic report and
TVHeadend logs from the same period.

Exit status is 0 for completed collection, 1 for collection errors, and 2 for no
frontends or invalid arguments. Unsupported optional properties are marked
unavailable without failing collection. An unlocked idle frontend is not an
error. Physical tuner behavior requires a hardware check.

## Notes

- The source set was imported from Linux
  `58161ead29e50d70a317ea26b472e0c7508e69da` (7.3-rc7). Local changes are
  applied directly under `upstream/linux/`; Git retains the clean baseline.
- Headers and unchanged companion objects needed to link the eleven modules are
  vendored with the modified sources. The target kernel build tree and its
  build tools are still required.
- BTF metadata is generated by kbuild when the matching `vmlinux` and
  `pahole` are available; otherwise it may be skipped.
- The drivers remain under their upstream Linux GPL licenses.
