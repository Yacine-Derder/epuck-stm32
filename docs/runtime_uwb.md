# Universal STM32/DWM3000 configuration

> For the matching **921600 baud / DMA RX** images and current transport fixes, use [the UART upgrade guide](uart_921600.md). Earlier 115200 traffic figures below describe the previous image.

> The opt-in [RobotExperiment configuration](robot_experiment.md) supports simultaneous UWB/motors/steps and supersedes the legacy external ARM/heartbeat restrictions only in that image.

One UWB-only image supports both ADS-TWR roles and any distinct local/peer byte
addresses. Each accepted SET validates the entire configuration, safely restarts
UWB, saves and verifies it, then confirms `CFG SAVED / ACTIVE`. No normal APPLY,
SAVE, radio-off command or maintenance mode is needed. A rejected command leaves
settings unchanged. Wait for the confirmation before sending another change.

Robot identity is metadata, independent of radio role. Motor-enabled normal
operation remains a separate legacy build: the universal image cannot ARM or
move motors, keeps startup STOP/retries/watchdogs/emergency stops and disables
sensor streaming. ESP32 transport is optional (`wifi off` by default); UWB needs
no ESP32, robot controller or host. Multi-peer ADS and experimental beacon/listen
acquisition are described in [the network guide](uwb_network.md). A position
estimator and distributed collision-free multi-initiator scheduler are not implemented.

## Build

From epuck-stm32:

```sh
cmake -S . -B build/Universal -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE=cmake/gcc-arm-none-eabi.cmake \
  -DCMAKE_BUILD_TYPE=Release -DMUL_UNIVERSAL=ON -DMUL_UWB_ONLY=ON \
  -DMUL_TWR_ROLE=0 -DMUL_DIAG_ROLE=0 -DPHY_INTEROP_ROLE=0 \
  -DMUL_TIMING_TRACE=ON -DMUL_ADS_TRACE_TIMES=ON
cmake --build build/Universal
```

STM32CubeProgrammer ELF:
`/home/derder/Documents/epuck-stm32/build/Universal/EPuck_STM32.elf`.
No build command flashes hardware. CMake internally uses MUL_TWR_ROLE=2 only as
the pinned core's inclusion/timing guard; actual initiator/responder selection is
runtime. Leave legacy role selectors zero for this profile.

## Console

USB CDC accepts one newline-terminated command per line, up to 63 printable
characters (CRLF accepted). Command/field names and enum values are case-insensitive.
Startup and USB connection display a short HELP reminder. `HELP` and `CFG HELP`
list all settings, defaults, units, persistence/restart behavior and examples.
HELP and SHOW send bounded incremental output that waits for console capacity;
a new HELP/SHOW replaces an unfinished display. Configuration reserves reply
capacity before changing anything; a busy console returns a retry error.

`CFG SHOW` displays readable current settings, schema version, generation,
SAVED/ACTIVE or error state, and whether a valid saved record was loaded at boot.
`CFG SHOW ACTIVE`, `CFG SHOW SAVED`, `CFG SHOW DEFAULTS` inspect the corresponding
snapshots. Normal commands have no pending-application state. SAVED-but-radio-OFF
is an explicit hardware activation failure, not a successful update confirmation.

| Field | Values / units | Factory default |
|---|---|---|
| address (node alias) | Hex 0x00..0xFF or decimal 0..255 | 0x00 |
| peer | Same range; must differ from local address | 0x01 |
| identity | standalone, alr, rlr | standalone |
| mode | off, twr, beacon, listen, hybrid, hybrid_static | off |
| role | initiator, responder (ADS role) | responder |
| reference / follower | Distinct legacy TDMA IDs0..254; enable both as peers for hybrid | 0x84 / 0x85 |
| interval_ms | 250..60000 ms | 1000 |
| phy | mixed: channel5, 6.8Mbps, code9, preamble128 | mixed |
| tx_ant_dtu / rx_ant_dtu | 0..65535 DW timestamp units | 16380 each |
| calibration | on, off | off |
| correction_mm | Signed -10000..10000 mm | 0 |
| verbosity | quiet, normal, debug (summary/full aliases) | normal |
| telemetry | on, off | off |
| telemetry_ms | 1000..60000 ms | 1000 |
| samples | on, off; optional range/event samples | off |
| wifi | on, off; existing ESP32 UART3 bridge | off |
| telemetry_format | compact (wire v2; reads v1 too) | compact |

Except verbosity (see below), fields persist automatically and restart the radio when changed, using a
fresh hardware-RNG session and reset per-session counters. Identical values do
not write flash or restart a healthy, already saved active radio. Numeric enums
remain compatibility aliases, but SHOW uses words. No byte address is reserved:
0xFF is an ID in `ID:00:00:00:00:00:CF:BC`, not an all-FF broadcast MAC. Provision
unique IDs; local validation cannot discover network duplicates. Legacy diagnostic
address policies are unchanged. The legacy DW1000 ADS adapter still uses its
existing fixed 0x84/0x86 pairing; widening the codec does not change that roster.

Two-board example, one command at a time after the 2 s startup grace and safety
confirmation. On previously configured boards, start with `CFG DEFAULTS` if needed.

Board A:

```text
CFG SET address 0x10
CFG SET peer 0x11
CFG SET identity alr
CFG SET role initiator
CFG SET calibration off
CFG SET mode twr
CFG SHOW
```

Board B:

```text
CFG SET address 0x11
CFG SET peer 0x10
CFG SET identity rlr
CFG SET role responder
CFG SET calibration off
CFG SET mode twr
CFG SHOW
```

Use `CFG SET role responder` / `CFG SET role initiator` to switch roles without
rebuilding; change the other board correspondingly. Full six-timestamp ADS
messages and raw nominal range remain compatible. When provisioning other pairs,
change peer first if the desired local address equals its current peer.

`CFG DEFAULTS` activates and saves factory settings, including radio OFF and
calibration OFF. `CFG LOAD` activates the last valid saved record; `REVERT` is an
alias. A failed LOAD never erases records or changes live settings. `CFG SAVE` and
`CFG APPLY` remain compatibility aliases for the same automatic transaction;
they are unnecessary in normal use. Power-cycle and request SHOW: the settings
must match and `saved settings loaded at boot: YES` should appear.

## Why the old SAVE sequence failed

Bitcraze `src/main.c` writes settings immediately through cfgWriteU8 (EEPROM),
reads them back for status, and prints **restart for it to take effect**. It does
not immediately reinitialize the radio. Its `i` menu accepts decimal 0..255;
`m`, `r`, `d`, `h` control mode/radio/defaults/help. STM32 keeps its existing
line-based console, but follows the immediate-persistence convention and adds
immediate radio activation as requested.

Previously SET/DEFAULTS changed only RAM; APPLY activated it; SAVE alone persisted.
After the reported successful mode-off APPLY, started was false. The subsequent
mode-on SET changed desired mode only, so it did not restart the radio. Thus the
remaining SAVE blocker was the independent epuck_link_flash_safe predicate:
startup tick >=2000, then either no UART1 bytes at all, or confirmed disarmed STOP,
no motor command waiting, and confirmed STREAM 0. The supplied output does not
identify which of those safety conditions failed; no flash write was attempted.
The old instructions made an awkward RAM/active workaround look sufficient without
explaining how an unconfirmed robot state could still block it.

Tests reproduce the complete supplied command sequence, plus the stopped-radio /
received-byte / missing-STOP-ACK failure and the missing-STREAM0-ACK condition.
Errors now distinguish grace, armed/pending movement, STOP unconfirmed and STREAM0
unconfirmed, and name the commands/wiring checks needed. The predicate remains
mandatory. An armed/pending-movement state is rejected even on a silent UART.
Normal SET handles the radio stop itself; it never treats desired mode as proof
that hardware is quiescent.

USART1 RX PA10 was also configured with GPIO_NOPULL, so an absent controller left
an unbiased input. A weak idle-high pull-up is now applied only in UWB-only builds.
This hardens standalone operation; it is not proof that floating-pin noise caused
the observed failure. Any actual received bytes still require acknowledged STOP
and STREAM0. Check MOTOR_STATUS, STREAM_STATUS and LINK_STATUS on rejection;
connect/power the robot controller and wait for acknowledgments before retrying.
The original silent-peer grace policy is preserved; software cannot establish
physical motor status on disconnected hardware. Isolate wheels for provisioning.

## Transaction, flash recovery and endurance

The STM32F405RGT6 application remains at 0x08000000 with a 768 KiB linker limit.
Sectors 10/11 (128 KiB each, 0x080C0000..0x080FFFFF) are exclusively reserved;
the backend checks the actual 1 MiB device geometry and linker symbols. See ST
[RM0090](https://www.st.com/resource/en/reference_manual/dm00031020-stm32f405-and-stm32f407-advanced-armbased-32bit-microcontrollers-stmicroelectronics.pdf)
and [DS8626 flash characteristics](https://www.st.com/resource/en/datasheet/stm32f405rg.pdf).
Single-bank program/erase stalls instruction fetch; this is a deliberate bounded
configuration interruption, never a continuous-ranging operation.

1. Validate the complete proposal, console capacity and robot safety, before any change.
2. Cancel an active ADS exchange and force TX/RX off (polling owns the radio; no ISR worker).
3. Preflight the candidate radio settings, including entropy and antenna readback,
   then stop RX again. This catches initialization failures before a durable change.
4. Append and verify the CRC-protected record with radio stopped; commit word last.
5. Resume the prepared radio and confirm SAVED / ACTIVE only after both succeed.

Flash/preflight failure restores the old configuration/radio where hardware allows.
A complete committed record is resolved by CRC readback even if the backend reported
an error after writing it. Unreadable storage is reported as durability UNCONFIRMED;
no false durability acknowledgment is sent. A post-commit hardware failure reports
SAVED but radio OFF; repair hardware and retry LOAD, without a redundant save.
Radio recovery itself can fail; such errors explicitly leave service stopped.

The 128-byte little-endian journal retains CRC32/IEEE, modular generation and
commit-last semantics. Schema v2 introduced Wi-Fi and eight peers. Schema v3
packs reference/follower ID bytes into the previously-zero upper bytes of the
node word (offset16); its top byte must remain zero. Peer fields/offsets, CRC and
commit position are unchanged. Existing v1/v2 records load without a migration
write, with calibration/antenna/peer settings preserved and roster84/85. V1 retains
its single enabled primary peer and Wi-Fi off. New edits use v3. Factory defaults
apply only to blank/corrupt storage or explicit DEFAULTS. Old firmware cannot read
newer records: a downgrade may load older settings. Inspect configuration before
enabling RF after any downgrade; do not mix old/custom-roster firmware blindly.
Skip incomplete/invalid/incompatible records, use an older valid record when present,
and otherwise boot radio-OFF defaults without erasing or writing recovery data.

Each sector holds 1024 records. Normal changes append, **not erase per command**;
only a full-sector rotation erases the other sector, retaining the latest committed
sector. Equal settings write nothing. Power loss recovers old/new complete records.
The specified erase endurance is 10 kcycles, not infinite; configuration is for
operator settings, not high-rate parameter streaming. No auto-save loop runs at boot.
Mass erase or old unrestricted images can destroy settings: back up SHOW and use
programmer sector erase settings that preserve sectors 10/11. Use stable supply
within the specified programming voltage range.

## Calibration and telemetry

`calibrated_m = raw_m + correction_mm/1000` only when calibration is ON. Positive
correction increases range. Hardware TX/RX antenna delays enter timestamps once;
software offset operates only on derived range. Changing an antenna delay disables
software calibration; refit before explicitly enabling it. Raw negative/nonfinite
or otherwise invalid results stay invalid even if an offset makes them positive;
negative corrected ranges are also invalid. Neither value is clamped. Raw RESULT
and six TIMES remain; CAL exposes raw/calibrated values and validity.

```text
CFG SET correction_mm -100
CFG SET calibration on
CFG SET calibration off
CFG SET telemetry on
CFG SET telemetry_ms 1000
TLM STATUS
TLM NEXT
CFG SET telemetry off
```

The example correction is syntax, not a recommendation. No -469 mm value is built
into firmware. Existing offline calibration proposals are pair-specific; no scale
fit is supported. The bounded four-record queue retains raw/calibrated samples
and low-rate counters, IDs and sessions. STATUS exposes occupancy/high-water/drops;
NEXT respects USB backpressure. Optional UART3/Wi-Fi forwarding uses separate
bounded queues, described below and in the network guide. Compare
MULH TIME maxima and UART errors with telemetry OFF/ON and a stalled reader;
low rate is not evidence of safe timing. Flash/configuration pauses are maintenance
interruptions and must be marked in captures.

## Verification and first hardware test

Run `sh tests/runtime_config/run.sh` for ASan/UBSan configuration, real runtime /
radio-adapter same-binary role tests, flash mocks and USB parser/backpressure tests.
It covers all 65536 address combinations, strict decimal/hex/enum parsing, old v1
records, automatic activation/save, identical no-write updates, exact old SAVE
sequence, per-word failed-write rollback, post-commit failure reporting, reboot,
HELP coverage, corrupted records and factory restoration. Journal tests cover
power-cut/rollover recovery, generation wrap, CRC corruption, and 1024th append /
1025th rotation erase counts. Safety tests check real STOP/STREAM0 predicates.

Regression commands:

```sh
sh ThirdParty/mul_core/tests/run.sh
for suite in runtime_config ads_radio mul_diag phy_interop epuck_console esp_link uwb_policy; do
  sh tests/$suite/run.sh || exit 1
done
python3 tests/mul_diag/run_coexist.py
python3 tests/runtime_config/check_elf.py build/Universal/EPuck_STM32.elf
```

Before claiming hardware validation, the user should:

1. Back up settings/ELFs; program the same Universal ELF on both nonmoving boards,
   preserving sectors10/11. No assistant flashing or motion is authorized.
2. Verify startup STOP/safety and configure A/B above; each accepted command must
   say SAVED / ACTIVE. Record SHOW on both and check reciprocal IDs/opposite roles.
3. Power-cycle each board without a host/ESP, reconnect and compare SHOW; boot-loaded
   must be YES. Do not infer durability merely from an unchanged RAM display.
4. Capture both serial streams from startup. Run stationary, uncalibrated channel5
   ADS-TWR for >=10 minutes / >=600 attempts, retain all six stamps and failures.
   Check counters, session IDs, raw validity, UART faults and safety endpoints.
5. Swap roles using SET only, repeat with the same ELFs, and compare telemetry OFF/ON
   plus a genuine UWB-OFF baseline. Do not treat counter snapshots as matched PDR.
6. On an isolated backed-up test unit, interrupt configuration saves and verify
   old/new complete settings; test corruption and actual sector rotation separately.

All host persistence/power-cut tests are simulations, not physical flash validation.
Absolute ranging accuracy, UART fault attribution, radio timing and Stage3G hardware
acceptance remain open. Downgrades need explicit settings review because older
images cannot read schema v2. Current operating instructions, feature tests and
the ordered hardware campaign are in [uwb_network.md](uwb_network.md).

## Untethered telemetry extension (software-tested)

Universal UWB-only now includes optional UART3 Wi-Fi transport. Factory `wifi off`
retains the quiet radio baseline. `CFG SET wifi on` enables the existing ESP32
bridge; `CFG SET telemetry on` produces bounded summaries, and `CFG SET samples on`
adds range records. `telemetry_ms` is 1000..60000. `telemetry_format compact` is
currently the only encoding. `TLM NEXT` also retrieves the same records over USB.
`DIAG RESET` resets diagnostics only while an ADS transaction is idle.

The line format is UWB2 plus 304 hexadecimal characters: 152 binary bytes with
CRC16-CCITT, full 40-bit timestamps, integer millimetres and explicit radio epochs.
Receivers accept UWB1 too. STM32 has separate four-record USB and Wi-Fi queues;
ESP32 has eight optional records. Old Wi-Fi records expire after one second.
Safety/control queues have priority. An already started 310-byte UART record
cannot be preempted (about 27ms at 115200 baud); physical coexistence needs testing.
Telemetry and identity never authorize ARM or movement in this image.

With the existing ESP32 provisioned on Wi-Fi, run from epuck-esp32:

```sh
python3 tools/uwb_collect.py --robot 192.168.1.21:3333 --robot 192.168.1.22:3333 --raw
```

The read-only collector sends session heartbeats and saves per-robot JSONL files,
including separate host UTC/monotonic reception times, sequence gaps and reconnects.
It never sends motor commands. Only one client can own each existing bridge port.
Host reception times are not radio timestamps. Queue loss and UART/PHY errors are
explicit measurements, not evidence of their causes. Compare Wi-Fi disabled,
connected/telemetry off and connected/telemetry on before claiming coexistence.
Schema-v1 persistent records migrate in RAM, preserving calibration and antenna
delays; Wi-Fi defaults off. No automatic boot write or configuration reset occurs.

Experimental custom-network modes `hybrid` and `hybrid_static` are documented in
[hybrid_uwb.md](hybrid_uwb.md). They reuse the existing DW1000 TDMA protocol as a
passive DWM3000 RLR and preserve the normal configuration journal and safety policy.

## USB help topics

The Universal image now emits a26-line ASCII overview for `help`, grouped into
General, UWB configuration, UWB diagnostics, Peers, Telemetry and Robot safety.
No system-wide `status` command or new robot alias is invented. Details are paged:

|Command|Contents|
|---|---|
|help config / cfg help|Actual fields/values, persistence, calibration, examples|
|help hybrid|Passive modes, status/diag/frames/frequency, age/rate/rejection interpretation|
|help peers / peer help|List/stats/add/remove/enable/disable/interval, ID constraints|
|help telemetry|Enablement, queues, retrieval, output options and counter limits|
|help safety|Existing stop/status commands and UWB-only restrictions|
|help all|Overview followed by every topic in the same grouped order|

Topic aliases `help cfg`, `help peer`, `help tlm` are accepted. UWB commands and
help topics remain case-insensitive. Unknown topics list the valid topic names.
Legacy robot commands remain case-sensitive: send `STOP`, `MOTOR_STATUS`,
`STREAM_STATUS`, `LINK_STATUS` in uppercase. The safety topic says this explicitly
before showing their lowercase reference names. No new lowercase motor/control
aliases are introduced; arming/movement/stream changes stay prohibited.

Help is a fixed flash table plus bounded pager state. At most one line is queued
per main-loop service call; failed enqueue retries without advancing. Four of the
existing16 USB message slots are reserved for other replies. Optional UWB summaries,
raw-time traces and observation text pause while help is being paged; radio service,
telemetry production/forwarding and critical errors/safety handling continue. No
CDC wait, heap allocation, buffer-size increase, persisted verbosity change or RF
reconfiguration occurs. Safety/errors may interleave deliberately. Issue commands
one at a time and let a help page finish; another paged response replaces it.

Routing investigation: usb_console.c accumulates fragmented bytes until newline,
then calls uwb_runtime_command before epuck_link_console_command. A complete
case-insensitive cfg show is always consumed by the runtime, including read-only
commands under the UWB-only mutation gate. Tests exercise that path and USB CRLF/
fragmentation separately. A real newline between CFG and SHOW makes two commands;
SHOW alone falls through to the safety dispatcher and reproduces its generic
prohibition error. This is a demonstrated framing example, not evidence explaining
the earlier sporadic valid-command report. No valid cfg show misroute was reproduced.
Unknown help topics previously fell through; they now return a topic error within
the runtime. No safety checks are weakened or unknown command fragments joined.
If the sporadic symptom recurs, the indispensable evidence is the exact bytes and
line endings sent for that one command plus its immediate response, not more RF logs.


`hybrid frequency` is a bounded read-only snapshot command. Raw diagnostic capture
requires Universal built with `MUL_HYBRID_FREQ_DIAG=ON` (default OFF). It does not
set receiver rate or enable metric TDoA. See docs/hybrid_uwb.md for exact optional
build/ELF, pre-rearm semantics, sign uncertainty and physical validation limits.


Checkpoint C uses `cfg set reference 0x42` and `cfg set follower 0x23` independently
of the RLR address and legacy ADS initiator/responder role. Both configured ALRs
must be distinct, enabled peers before activating hybrid; the RLR ID must differ.
Change the roster while mode is off when replacing participants. `cfg show` now
includes the saved/active snapshot's explicit roster. It does not infer roles from
84/85 when a custom roster is configured. Calibration and peer lists are retained.

## Persistent runtime hybrid slot

`cfg set slot_ms 10` selects the reference-to-follower transmission delay;
50 and500ms are also supported by the same firmware. `cfg show` displays
`slot_ms`, and `hybrid status` reports the active value and `slot_mismatch` count.
The overall ALR cadence stays1000ms; `interval_ms` remains the separate ADS-TWR
setting and does not control hybrid cadence. Every accepted change uses the
existing stop/prepare/save/resume transaction and discards old association, clock
rate and propagation state. Antenna calibration, peer tables, RF/mode and
telemetry policies are retained. A fresh stationary acquisition is required.

Schema5 uses bits27..28 of the packed node word (1=10,2=50,3=500ms), keeping the
128-byte record, peer offsets, CRC and commit-last journal unchanged. Versions1..4
load read-only with500ms, preserving the previous deployment; fresh factory
settings use10ms. Old hand-built50/10ms images had no persistent slot field and
must be explicitly set after upgrade. Unsupported slot codes/reserved bits fail
validation. Existing append/rotation power-cut recovery still applies.

Reference and follower broadcasts now advertise the delay in packet-type high
bits, without changing34/74/84-byte radio frames or fixed-length UWB3 telemetry.
The receiver requires a matching advertisement; mismatches/old unadvertised ALRs
increment `slot_mismatch`, invalidate association/rate acquisition, and cannot
produce valid TDoA. Update both ALRs before using this runtime profile. Set all
three nodes explicitly to10ms; packets never silently rewrite persistent settings.
See the LPS `docs/mul_commands.md` deployment procedure for the coordinated test.

STM32 operator commands after flashing (keep the receiver stationary):

```text
off
cfg set slot_ms 10
show
hybrid status
on
```

Use the existing address0x8d, role RLR, enabled peers0x84/0x85 and
`mode hybrid_static`; do not reset peers or calibration. Wi-Fi/TLM settings remain
unchanged. All three slot values are tested with actual receiver association,
NO_RATE/AVAILABLE telemetry, mismatch rejection, flash reboot and preserved
rosters/calibration in one executable. Hardware accuracy is not established by
these tests. `MUL_HYBRID_SLOT_MS` remains only a legacy API fallback; changing
normal operational timing requires no rebuild.

## Multi-ALR configuration checkpoint

`cfg roster show` displays the ordered schedule and its fingerprint.
With RF OFF, `cfg roster set 0x84 0x85 0x86` stores a profile2 roster;2..8 IDs
are accepted, with duplicates/impossible timing rejected before flash writes.
A two-ID roster restores the existing implicit legacy profile. The ALR roster
is independent of the ADS peer table, so eight ALRs do not overwrite calibrated
primary peers. `cfg set profile multi` also permits explicit profile2 with N=2.
The supported cycle period is currently1000ms (`cfg set cycle_ms 1000`);
`cfg set schedule_revision <nonzero uint32>` is available for profile2.

Legacy settings remain128-byte schema1..5 records. Profile2 settings use an
aligned256-byte schema6 record containing the same settings prefix, canonical
32-byte schedule, outer CRC and final commit word. Scanning recognizes both
sizes at128-byte boundaries and reserves both halves before a256-byte write.
Interrupted appends/sector rotations retain the previous committed record;
legacy migrations remain read-only. RF OFF is required for roster, profile and
slot changes. The unfinished multi receiver profile cannot yet enable RF at this
checkpoint; configuring it does not silently activate the legacy two-node path.
See the LPS `docs/mul_multi_alr.md` architecture and forthcoming handoff for
integration status. No hardware operation was performed.

## Multi-ALR profile2

`off`, then `cfg roster set 0x84 0x85 0x86 [..0x8b]`,
`cfg set slot_ms 10`, `cfg roster show`, `on` selects passive multi reception.
Two-ID roster selects the unchanged legacy path; `cfg set profile multi` explicitly
selects the new protocol for two IDs. `cfg set profile legacy` requires two IDs.
`cfg set schedule_revision 1` and `cfg set cycle_ms 1000` require RF OFF; only1Hz
is currently supported. Roster is independent of the ADS peer/calibration table.
Every ALR must use the same ordered IDs, spacing, period and revision.

The radio owner captures full40/80-byte broadcasts and native RX/SYS_TIME,
re-arms before math/telemetry, and closes a partial vector20ms after the last
configured slot. TWR is performed by ALRs; this receiver never transmits in either
hybrid mode. Type8 coherent vectors have essential queue priority; type9 traces
are optional. Existing type6/type7 legacy records retain their format. `hybrid
status` reports multi count, fingerprint, received/rejected/duplicate/late counts.
`hybrid frames` retains the last reference/follower evidence, not all eight slots.

Software validation: `MUL_MULTI_TRACE=/tmp/multi.uart sh tests/runtime_config/run.sh`
exercises actual radio code, EEPROM-like journal, UART queues and production math
for N2/3/4/8, independent skews, exact signed geometry, missing/invalid siblings,
no-rate policy and40/32-bit wrap. From epuck-esp32 run
`python3 tools/verify_multi_replay.py /tmp/multi.uart` to replay those bytes through
the real ESP owner, loopback TCP reconnect and compact JSONL. No hardware is used.

## Selectable Median-5 / three-state Kalman

The shared portable core provides Median-5 (selector0, default) and Kalman
(selector2). Selector1 is retired. With RF OFF, configure through the existing
console; successful commands save through the existing persistent workflow:

```text
off
cfg set clock_estimator MEDIAN_5
clock show
```

Use `cfg set clock_estimator KALMAN` for the other method. Resume with `on` only
when the operator is ready. No separate save or firmware rebuild is required.
Old version1 clock settings, including regression, and unknown selectors migrate
to Median-5; new clock codec2 fixes history to5. `clock_window` is retired and
rejects writes. Other persistent configuration and flash-bank safety are unchanged.

Median-5 independently validates five interval rates. Kalman uses integer-relative
phase and double state/covariance with variable elapsed time, fixed R=1024/q=1,
4-sigma Huber weighting and Joseph updates. It requires five intervals, consistent
nonzero epoch, finite/PSD covariance, rate within±200000ppb, conditional rate
sigma<=1000ppb and mapping age<=2000ms. The sigma ceiling reuses the existing
median one-ppm stability scale; it is not a physical accuracy bound. Invalid KF
falls back only to a valid independent median; otherwise mapping is unavailable.
Long gaps reset; prediction does not refresh observation age. See the pinned
[shared contract](../ThirdParty/mul_core/CLOCK.md) for exact resets and spike gates.
No regression estimator remains in production. Reference ALRs do not run updates.

Clock diagnostic version3 distinguishes selected and applied method, fallback,
innovation, conditional uncertainty, validity/age and epoch/resets. Historical
versions1/2 remain decodable. Conditional model uncertainty excludes geometry and
calibration; it is not a measured accuracy bound.

`cfg set samples on` opts into additive UWB3 type10 raw clock diagnostics at each
reference reception, in both legacy and multi receiver paths. Diagnostics are
optional queue traffic; associated TDoA vectors keep essential priority. Raw
reference TX/RX domains, sequence, applied/fitted frequency, fit readiness/application/
fallback and uncertainty scope are preserved for offline replay. Default queue load
is unchanged while samples is off. `clock show` remains available without streaming.

Schema7 stores clock settings in a256-byte commit-last record, using the same
reserved flash banks. Old schemas1..6 migrate read-only to implicit median defaults.
The old128-byte and schema6 encodings remain used when no clock settings are
explicitly configured. All64-word append/rotation cuts and CRC-valid malformed
clock versions are tested. A downgrade to old firmware cannot read schema7; retain
settings backups and a compatible revision set. No persistent flash erase is needed.

Propagation compensation is optional in the shared estimator API. The LPS follower
can supply its current epoch/age-bound inter-ALR TWR delay; STM32 currently has no
external reference-to-RLR range provider and reports uncompensated observations.
An enabled request is not evidence of an available range. External geometry is a
later campaign stage. Current firmware scheduling remains1000ms/10,50,500ms spacing;
the core clock's explicit100..2000ms test cases are not a claim of generalized RF
schedule support yet.

### Experimental numerical broadcast timing

Opt-in `cfg set profile experimental` selects schedule profile3 with independently
validated lead, processing, airtime and guard budgets. With RF OFF, set
`tx_lead_us`, `rx_budget_us`, `airtime_us`, `guard_us` (100us steps), `slot_ms`
(numerical, feasibility checked), `cycle_ms` (100..2000 step10) and
`alr_alr_twr on/off`. Compatibility profiles retain10/50/500ms and1000ms cycles.
Changing cycle updates an explicit estimator period; implicit median settings derive
the schedule period. Roster edits retain profile3; restoring compatibility requires
compatible timing first. `cfg roster show` prints timing budgets and fingerprint.
These budgets are hardware-unverified. No TX is introduced in the passive RLR path.

Schema8 retains the256-byte journal geometry: verified schedule32 at128,
clock-config12 at160, explicit-clock flag at172, zero173..247, CRC248 and commit252
last. Full numerical spacing is restored from the verified extension before alias
validation; the old prefix slot tag has no full numerical representation. Public
128-byte decoding rejects extended records. Schemas1..7 keep their original layout
and policy. Interrupted append/rotation tests cover all word boundaries.

Clock type10 v2 publishes actual period and capture age; optional diagnostics still
require samples/telemetry enabled. Type8/vector and9/raw quality marker3 identifies
experimental numeric timing, with version3 RF envelopes and schedule fingerprint
checks. Older unmarked records retain compatibility timing restrictions. Update
ALRs, STM32 and ESP32 together before a later authorized experimental activation.

Experimental AA reply timing is part of the same schedule fingerprint.
`cfg set twr_reply_ms 20|10|5` is RF-OFF-only, defaults20, validates the configured
lead/processing/airtime/guard budget when AA is enabled and persists in schema8
without changing record size. AA toggles preserve the reply selector. Roster
preview reports the interval. It configures the matching passive RLR schedule;
it does not enable active RLR ranging. ALR firmware uses these candidates in its
actual five-message state machine; fixed AA windows remain until planner integration.
Older shared decoders reject newly assigned reply bits; update all participants.


### Generated-plan dependency preparation

The shared core now pins published LPSf5bbbec. It includes the64-byte full-plan
codec2, two-slot LPS EEPROM backend, RF envelope4 and optional passive
`mulMultiReceiverInitPlan`. Completed planned cycles carry the full-plan hash,
including RLR roster and rates. CMake and host tests link the new protocol/planner
dependencies. Legacy initialization and profile3 RF3 behavior remain unchanged.

Schema9 plan persistence, RF-OFF commands and radio initialization now connect
this API to passive RF4 reception. UWB3 types11/12 carry planned vector/raw data
with quality4 and full-plan fingerprint. Matching ESP/collector support is required;
older decoders reject these new types. No RLR TX is introduced by this API.
Active ALR–RLR participation remains later work. No hardware was flashed or operated for this dependency update.


### Independent generated-plan persistence (schema9)

`plan init`, `plan show`, `plan use on|off`, `plan alrs ID ID ...`, `plan rlrs
[ID ...]` and `plan set FIELD VALUE` now validate and persist generated plans with
RF OFF. Fields match LPS: `aa|ar on|off`, `aa_millihz|ar_millihz`, `slot_ms`,
`cycle_ms`, `lead_us`, `process_us`, `air_us`, `guard_us`, `reply_ms`,
`util_percent`, and `revision`. Roster IDs accept decimal/hex; the preview pages
show timing, per-pair targets, hash and cycle1 operation ownership. Invalid
candidates and oversized values do not write flash. Existing flash safety gates
and transactional rollback remain in force.

The generated plan is independent of the retained schedule and estimator settings.
Selection does not overwrite legacy aliases/timing. Deselecting restores that
profile; retained schedule/roster edits require deselection. Estimator parameters
remain editable and the effective estimator period derives from the selected plan.

Schema9 remains256 bytes: retained schedule32 at128, retained estimator12 at160,
explicit-estimator flag172, selected flag173, zero174..175, full plan64 at176,
zero240..247, CRC248, commit252. Schema9 implies plan presence, including when
unselected. Schemas1..8 retain prior decoding; public128-byte decode rejects9.
Nested plan CRC/version validation supplements the outer record CRC. Journal
append/rotation cuts preserve the previous committed record.

**Selected AA-only plans now enable passive RF4 reception** in hybrid/hybrid_static
modes. An enabled AR class still refuses RF activation until the active adapter
is implemented. Selection preserves retained configuration and the estimator uses
the effective plan period. New vectors keep cycle observation uptime and priority
over raw traces in both USB/Wi-Fi queues. The retained unselected path continues
to use its original wire formats.
No hardware was flashed, reset or operated.


Software-only generated-plan replay:

```sh
# STM32 host fixture with simulated DW3000, no devices:
MUL_PLAN_TRACE=/tmp/plan.uart sh tests/runtime_config/run.sh
# Sibling ESP checkout; only loopback sockets:
python3 tools/verify_multi_replay.py --planned /tmp/plan.uart
```

The adapter scenarios coverN2/4/8,100/200/1000ms, signed geometry/clock skews,
missing and wrong-plan frames, capture age, native40/cycle32/uptime32 rollover,
selection reboot and zero transmissions. Replay checks full-plan identities,
native raw bytes and compact profile4 labels through the ESP owner/parser/queues,
TCP reconnect and collector. This does not establish physical interoperability or
short-slot reliability. Complete plan fingerprints must match on all participants.


Schema9 boot validation binds the verified full plan/selection before checking
RF-enabled roster eligibility. A selected plan can intentionally use different
ALRs from the retained legacy profile; unrelated retained peers must not make a
valid selected RF-ON record fall back to an older record at reboot. Schema1..8
and the public128-byte rejection rule remain unchanged. The reboot regression
uses full-plan ALRs32..35 and retained132/133 without adding legacy peers.


### Scheduled AR responder implementation (activation still gated)

The DW3000 plan responder now implements RF4 POLL/RESPONSE/FINAL/REPORT/RESULT for
its assigned RLR/cycle/operation. It requires a matching valid reference-clock
mapping before responding, binds the full-plan fingerprint and pair, retires each
attempt once per cycle, and gives frozen broadcasts priority over range deadlines.
Delayed responses/reports use raw512-DTU alignment, live antenna readback, DX_TIME
readback, before/after-SPI lead checks and exact TX-marker verification. Concurrent
TX/RX status is handled in TX-first order; unarmed TX status, lost events, invalid
frames and failed starts return to bounded receive recovery.

Completed results retain six mixed-domain native timestamps, power metadata,
initiator-unit raw ToF, pair/operation/hash and backdated receiver acquisition
uptime in a committed record. DW3000 power correction is explicitly unsupported;
no DW1000 bias table is transplanted. A new reference cannot relabel a pending
result. This record API is not yet connected to versioned range telemetry, so AR
RF activation remains refused. Existing selected AA-only plans remain passive.

Host tests exercise full5/10/20ms exchanges with independent reference, ALR
initiator and RLR clocks, signed skews, separate/coalesced TX/RX, another RLR's
assignment, late SPI, incorrect marker/hash, missing IRQ/deadline, stale TX status,
broadcast priority after expiry and failed-RX recovery. Tests drive simulated
registers; no hardware was programmed or operated.

## Absolute hardware antenna offset in millimetres

The immutable DWM3000 configuration defaults are TX16380/RX16380 DTU (the
`UWB_ANTENNA_BASE_*_DTU` constants), independent of saved values. With RF OFF:

```text
off
cfg set antenna_offset_mm -50
cfg show saved
```

Positive offsets increase programmed delay, reducing measured range. Requests are
absolute relative to those defaults, never added to the saved calibration.
Repeating the same effective pair does not write flash. `+50` and `0` are accepted;
malformed/noninteger input or a derived register outside0..65535 is rejected
without changing either value. `on` resumes only when the operator is ready.

The same shared integer helper as LPS computes
`aggregate=round(mm*127795200/299792458)`,
`txDelta=round(44*aggregate/100)`, `rxDelta=aggregate-txDelta`.
Rounding is nearest with exact ties away from zero, including negative values.
The44/56 split is an engineering assumption, not independently identified TX/RX
calibration. No TWR/TDoA, clock, scheduling, power or packet mathematics changed.

| Requested mm | Saved TX | Saved RX | Calculated equivalent mm |
|---:|---:|---:|---:|
| -50 |16371|16368|-49.264|
| 0 |16380|16380|0.000|
| +50 |16389|16392|49.264|

Only existing TX/RX fields are persisted, together in the existing atomic
configuration record. No field, schema version, migration write or reset was
added. Existing manual `cfg set tx_ant_dtu N` / `cfg set rx_ant_dtu N` remain
available. Upgrading firmware preserves any old manual pair.

`cfg show saved` displays the original baseline alongside the existing saved
register lines, `offset_mm=MANUAL/CUSTOM (not stored)` and a calculated
`equivalent_mm` when the pair matches the44/56 model. A nonmatching manual pair
shows `equivalent_mm=MANUAL/CUSTOM`. Integer DTU quantization maps multiple input
millimetre values to the same pair (49 and50mm, for example). Therefore the
requested offset cannot be reconstructed unambiguously after reboot. The signed
0.001mm-resolution equivalent is derived from aggregate DTU, not a fabricated
saved scalar and not a physical accuracy bound.

ADS-only `correction_mm` and `cal show` are separate. Setting the hardware offset
does not apply or enable ADS correction or alter its amount. As with existing
manual antenna changes, an actual register change invalidates the ADS calibration
enable flag; unchanged registers preserve it. This retains the existing safety
policy rather than treating a new hardware delay as compatible with an old fit.

Build/verify without devices:

```sh
cd ~/Documents/epuck-stm32
cmake --preset Universal
cmake --build --preset Universal
python3 tests/runtime_config/check_elf.py build/Universal/EPuck_STM32.elf
bash tests/runtime_config/run.sh
```

The Universal image uses FLASH167768/786432 B (618664 B free), reserved/static
RAM44168/131072 B (86904 B free), CCM0. Before this interface: FLASH166832 B and
the same RAM. Persistent configuration sectors remain excluded from load segments.
No task/interrupt-stack reservation changed.

Operator-only programming using the established ST-Link setup, **not run by the
assistant**:

```sh
cd ~/Documents/epuck-stm32
source ~/.espressif/tools/activate_idf_v6.1.sh
openocd -s "$OPENOCD_SCRIPTS" -f interface/stlink.cfg -f target/stm32f4x.cfg \
  -c 'program build/Universal/EPuck_STM32.elf verify reset exit'
```

Record `cfg show saved` and `cal show` before programming. Follow the existing
[hardware setup procedure](../../epuck-esp32/docs/disconnect_diagnostics.md),
preserve configuration sectors and avoid mass erase. After programming, issue
`off`, confirm RF stopped, and inspect both displays: prior saved registers and
ADS amount must remain. If deliberately testing an offset, repeat it and reboot
with RF OFF to check idempotence/persistence. Restore the previously recorded
manual TX/RX pair and ADS settings if this was only an interface check. No physical
calibration experiment was performed or is needed to verify the software interface.


## Opt-in codec5 TDMA plan

The shared planner is exported from canonical LPS revision `6dc04c7`. Firmware
accepts existing codec2/3/4 plans unchanged and explicit codec5/policy2 TDMA. Boot
never migrates a saved plan. RF remains RF5; the full fingerprint, cycle, source,
pair and operation-index checks remain mandatory. The existing schema9 atomic
configuration journal embeds the same64-byte plan. No new calibration parameter
or configuration-sector address is introduced.

With RF OFF, use `plan mode tdma` (or `plan init tdma` only when absent), then
`plan set slot_ms 5`, `plan set kalman_budget_ms 10`, `plan set twr_window_ms 90`,
`plan set cycle_ms 200`. Set ALR roster `132 134 133` and RLR roster `141` before
conversion (or enable `plan set ar on` after adding RLRs). Preserve node/role/PHY
and calibration. `plan show` exposes both budgets, remaining guard and the first
five cycle-indexed pairs. Each successful command persists; malformed or RF-ON
edits perform no writes. New firmware is required on all ALRs and the RLR; there
is no safe mixed-plan fallback. ESP32 firmware needs no change.

The complete low-level timing, exact command order, example hash **55ADA235**,
old-plan rollback, build/flash instructions and physical acceptance procedure are
in the [canonical TDMA guide](https://github.com/Yacine-Derder/lps-node-firmware/blob/master/docs/mul_tdma.md).
The STM32 build remains `cmake --preset Universal` and
`cmake --build --preset Universal`; run
`python3 tests/runtime_config/check_elf.py build/Universal/EPuck_STM32.elf`
before an operator programs load segments without mass-erasing configuration.
No hardware validation or activation was performed by this campaign.

Offline tests cover codec5 atomic EEPROM/flash persistence and interrupted writes,
shared LPS golden identity and canonical pairs, actual DW3000 passive reception
across counter wrap/loss,200ms variable-time-step clock acquisition, full AR
responder exchange at20ms replies, duplicate/late/deadline rejection and unchanged
range/calibration metadata. `MUL_REPLAY_TDMA=1 MUL_REPLAY_KALMAN=1` selects the
three-ALR200ms replay fixture, including partial vectors, clock resets and wrap;
this is a host-only fixture switch, not a firmware or live configuration option.

While RF is OFF, `plan use off` followed by `plan set policy fair` explicitly
returns a TDMA plan to codec2 with zero AA/AR target rates and utilization70.
It retains roster/timing and unrelated settings; restore desired legacy rates
from the saved configuration before selecting it. This provides a safe reverse
transition without treating budget10/window90 as target rates. Deselecting codec5
alone does not make its stored bytes compatible with an older decoder.


## Runtime verbosity (November3)

`cfg set verbosity quiet|normal|debug` changes optional human output immediately.
It reuses the existing0/1/2 persisted field: summary=normal, full=debug and numeric
aliases remain accepted. New factory defaults are normal; existing saved2 is
still debug. All existing schema versions preserve the stored value.

While RF is running, a level-only change reports `CFG ACTIVE verbosity; OFF to
persist`: no radio restart, new session, clock reset, flash write or machine queue
clear occurs. To persist, request `off`, confirm saved OFF and inspect
`cfg show saved`. Resetting before OFF restores the old saved level. Returning to
the saved level cancels the pending change without writing. While already OFF,
level-only changes commit through the existing journal/readback transaction,
without radio preflight or telemetry queue clearing. Flash safety gates remain
in force; the live RAM-only path performs no flash operation.

Quiet disables optional human packet/summarized text; errors and control/safety
replies remain. Normal retains concise standalone TWR results and a reception
summary every5seconds when scheduling and console capacity permit. Debug also
retains legacy detailed OBS lines. The latter are copied into one bounded pending
record; formatting/output runs from main after receive/AR dispatch, not in the
radio receive path. Overflow and level-change discards have separate boot counters
in `hybrid diag` (`LOG dropped/filtered/pending`). No pending overwrite occurs.
Normal/debug multi summaries wait until after every planned TWR reservation,
with no active AR exchange and at least20ms before the next reference. A finalized
vector does not prevent this idle-phase reporting. No busy-wait or SPI is added.
Quiet retains `hybrid status`, `hybrid diag`, `hybrid ar`, `clock show`, and
`tlm status` for reception, estimator, AR, queue and transport counts. No output
under pressure is evidence of no errors; inspect counters and saved recordings.

**All structured UWB measurements, raw packets, clock snapshots, replay, quality,
health/drop reports and transport sequence accounting remain independent of
verbosity.** Samples/telemetry/Wi-Fi controls are unchanged. Quiet does not cure a
UART stream already saturated by those records. No ESP32 update is required.

The sanitizer suite changes levels in flight in codec2/3/4/5, N2/4/8,
100/200/1000ms real-adapter tests and checks receiver/clock, immutable config,
radio ownership, session and complete machine queues are unchanged. Three45-cycle
TDMA Kalman replay runs produce byte-identical complete structured UART files at
quiet/normal/debug. Migration, reboot, interrupted storage, aliases and
RF-live no-flash behavior are tested. `bash tests/runtime_config/run.sh` includes
these checks and existing sustained UART-pressure/boundary/drop accounting.

Build with `cmake --preset Universal` and `cmake --build --preset Universal`, then
`python3 tests/runtime_config/check_elf.py build/Universal/EPuck_STM32.elf`.
The linked image is171000Flash/44272RAM bytes; load segments stay below the
configuration sectors. No stack reservation is reduced. See the LPS repository's
`docs/mul_logging.md` for the common operator-only deployment and30-second
four-robot55ADA235 validation procedure. No hardware was accessed for these checks.

RF5 activation binds the validated plan identity while RX is stopped. The
DW3000 receiver, responder, and telemetry reuse that identity through the run.
OFF suspends packet processing, and the next ON or reboot rebuilds the binding
from the selected plan. Replay restores the same identity from the original
embedded plan bytes. Existing journal entries and RF5/telemetry frames remain
compatible.
