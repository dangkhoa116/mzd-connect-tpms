# v3: the whole software-only chain, inside bds

v1 listened to the Bluetooth HCI UART. v2 spoke on it (LE queries, then a
passive scan). v3 finishes the job: it connects to the THACO TPMS box over
Bluetooth LE, switches on its notifications, asks it to start streaming, and
turns the frames into **the same lines the ESP32 bridge would have sent** — so
`../daemon/tpmsd.lua`, `../decoder.py` and the whole tyre-pressure screen work
unchanged.

```
bds  <--(everything of bds's, byte for byte)-->  our hooks  <-->  UART
                                                    |
     our commands, our replies, our advertising reports, our connection's
     ACL traffic, and our share of the shared credit events
                                                    |
                F/H/A lines --> /tmp/tpms/tpms.fifo --> tpmsd.lua
                            --> /tmp/tpms/data.json --> tpms.js
```

The property everything rests on is unchanged: **bds receives the controller's
byte stream exactly as it would without us, minus only what is ours.**

## Seven stages, each gated on the one before

| Stage | What it does |
| --- | --- |
| **A shadow** | Parse the stream, pass everything through unchanged. No behaviour change at all. |
| **A2 LE host** | Read extended features page 1 and the supported-command list, switch LE Host Support on if it is off, read page 1 back to prove it moved. Radio unused. Why: [trip 6](#what-trip-6-taught-us-the-chip-keeps-le-shut-until-it-is-asked). |
| **B zero-RF** | Ask the chip the LE questions (buffer size, features, states). Radio unused. |
| **C scan** | Passive scan, 15 ms every 320 ms, bounded rounds, matching the box by name (`CX5-`/`TTC`) or service `FFE0`, or a VIETMAP TW50 by its name `Vietmap TPMS` (1.0.9). Remembers the first **connectable** match. In connect/all mode it then disables scanning immediately, waits for the acknowledgement and only then connects; scan-only mode keeps the full census window. |
| **D connect** | `LE_Create_Connection` at a 100–120 ms connection interval, chosen to be gentle on the phone's classic link. |
| **E att** | Discover the `FFE1` characteristic (it must have the notify property, 1.0.9) and its CCCD, write `0100` to switch notifications on, wait 500 ms, then write `BLE` to start the stream (`../PROTOCOL.md`). A TW50: the `FFE2` characteristic that notifies, its CCCD only, nothing else written (`../VIETMAP.md`). |
| **F run** | Notifications → `F <hex>` lines (`V <hex>` from a TW50) plus `H up` heartbeats, for `TPMS_V3_RUNMS`, then a clean disconnect. |

**Sensors with no box** (16 Oct 2026). While stage C scans, an advertiser that
looks like a TPMS sensor broadcasting its own readings goes to the daemon as
`A <addr> <rssi> <hex ad>`, the advertising data unchanged. A sensor looks
like that when its name has `TPMS` in it or is exactly `BR`, it lists service
`0x27A5`, its manufacturer data is `00 01` plus 16 bytes (ZEEPIN / TP630), or it
is an iBeacon with the VIETMAP BT10 / Malide UUID `858c8986-…-81bf7734b6eb`
(1.0.8, see `../VIETMAP.md`).
Nothing else reaches the FIFO, and a box (`CX5-`/`TTC`/`FFE0`, or
`Vietmap TPMS`) is never an A line. The library decodes nothing and connects to nothing for this; brands
are `tpmsd.lua`'s job, outside bds. In stay mode the gap between scan windows
also sends `H scan` once a second, because the daemon only writes `data.json`
when a line comes. A sensor's address goes to the FIFO (RAM) and never to the
log; its log line only gains a ` tpms` mark. `test_v3.c` `chain_sensors`
covers it, with a TP630, a BR sensor and a phone: A lines for exactly the two
sensors, no connection attempt, the heartbeats in a long gap, bds's stream
unchanged, and no address in the log. Both halves were mutation-checked.
The scan duty is unchanged (15 ms every 320 ms, duplicates filtered), so a
sensor is heard about once a window at best. **Unverified on the car.**

`TPMS_V3_STOP` picks how far to go — `query`, `scan`, `connect` or `all` —
which is what `tpms-v3.sh on-norf` / `on-scan` / `on-connect` / `on` set.
`TPMS_V3_LEHOST=0` additionally forbids stage A2 from writing anything, which
is `on-lecheck`: it reads the chip's answer and stops, changing nothing.

**Abort:** any surprise — an unparseable byte, a missing or failed reply, an
ATT error, a short write, a full buffer — permanently stops us for that boot,
flushes every held byte to bds and reverts to pure pass-through. On the way out
it still disables any scan and drops any connection of ours, because leaving
those live would keep feeding bds events it never asked for.

## What trip 5 taught us: never lengthen a wait

The first v3 trip hung bds and left the car with no Bluetooth and no CarPlay
for about five minutes (`SM ... Service bds was not started during timeout
(45000 ms)`, five times). The read hook had called `poll()` with **our**
state machine's deadline — up to 60 s — before `real_read`, on an fd that bds
drives **non-blocking** from an event loop. A read bds expected to return at
once took a minute.

So the hook now obeys one rule: **a read must never take longer than it would
have without us.**

| Where | What it may do |
| --- | --- |
| `read()` on a **non-blocking** fd | never wait, not for a moment |
| `read()` on a **blocking** fd | wait at most `POLL_CAP` = 250 ms, and only because bds's own read would have waited too |
| `poll()` / `select()` | **shorten** the caller's timeout to our deadline — never lengthen it, and never turn an infinite wait into a zero-timeout spin (`clamp_wait`, pinned down by unit checks in both directions) |

Shortening is always safe — every event loop copes with waking early — and it
is where our timer belongs, because that is where bds waits for the radio
anyway. The runaway-read guard counts **data**, not loop turns, so a silent
radio cannot trip it however long the drive lasts.

`test_v3.c` keeps this honest with two checks. One drives 20 reads on a
non-blocking fd: worst case must be under 300 ms, and the library from git that
actually ran in the car fails it at **60106 ms**. The other is where `POLL_CAP`
earns its keep: the fake chip answers the boot, lets us arm and send our first
command, then goes completely silent on a **blocking** fd. Our own 3 s command
timeout must still fire, which it can only do if the hook keeps being ticked.

## What trip 6 taught us: the chip keeps LE shut until it is asked

Trip 6 (4 Oct) was a good trip with a hard answer. bds ran with us inside it
for seven minutes, the phone connected and disconnected normally, the byte
invariant held, nothing aborted bds and none of the three safety nets had to
act — so the trip-5 fix is now proved on the car as well as on the PC. Then:

```
87.903 Q 01 01 20 08 1f 00 00 00 00 00 00 00     LE Set Event Mask
87.904 A 04 0e 04 01 01 20 0c                    Command Complete, status 0x0C
87.904 # ABORT the chip refused our command
```

`0x0C` is Command Disallowed. A census of every opcode bds sent in that log —
272 commands, 53 distinct — says why: **bds never sends `0x0C6D` Write LE Host
Support, and never sends a single `0x20xx` LE opcode.** The controller's LE
Supported (Host) bit is therefore clear, and refusing LE commands in that state
is correct behaviour on its part. It fits what the leproof trip found: the
controller is dual-mode, BlueGo's LE API is stubbed out, so nothing ever
switches LE on.

So stage A2 does it: one `Write LE Host Support`, then page 1 is read back to
prove the bit moved. Three things make that safe to do from inside someone
else's process:

- **It cannot outlive this bds.** `HCI_Reset` clears the bit, and bds sends
  Reset on every start (three times in that log). Nothing is persisted.
- **bds never looks again.** It reads the extended-features pages once at
  start-up, long before we are armed.
- **The bit changes nothing that is on the air.** It gates whether the
  controller accepts LE commands and emits LE events. It does not advertise,
  scan or connect by itself.

We do *not* put the bit back on the way out. The abort path's whole job is to
stop touching the chip, and sending one more command while standing down would
contradict that; the next bds start clears it anyway. `on-lecheck` exists for a
trip that must change nothing at all.

One consequence needed hardening. With LE on, the controller may send LE meta
events (`0x3E`) of subtypes we never asked for, and bds aborts on an event it
does not recognise. Every `0x3E` is now ours once we have spoken LE at all —
not just the four subtypes we parse — and an unrecognised subtype is logged and
dropped rather than handed to the reply parser, which would have read a status
byte out of it. That also fixes a latent bug: a Connection Update Complete
arriving while we waited for a command reply used to be misread as that reply.

## What trip 7 taught us: a short write is not a reason to stop

Trip 7 proved trip 6's diagnosis outright — the chip answered with its feature
page and the LE Supported (Host) bit was clear:

```
87.821 Q 01 04 10 01 01                                     Read Local Extended Features, page 1
87.822 A 04 0e 0e 01 04 10 00 01 01 01 00 00 00 00 00 00 00
87.822 # page 1 of the chip's features: 01 01 01 00 00 00 00 00 00 00
87.822 # LE host support bit: 0
```

`0x01` is Secure Simple Pairing host support and nothing else. Then the log
stopped dead on the next command, with no reply, no abort and no further
proof-of-life line, and the watchdog pulled the preload — correctly, because
from outside a log that stops growing cannot be told from a wedged bds. bds was
replaced by a stock one and Bluetooth came back without help, which is what the
net is for; it just took ~2.5 minutes.

Two faults of our own came out of it, both now fixed and both tested.

**A short log write used to switch the library off, silently.** `emit` compared
one `write()` against the full length and set `active = 0` on anything less — and
a signal arriving mid-write is enough to shorten a write. Everything then went
quiet: no log, no arming, no evidence, and a watchdog kill of a bds that may
have been perfectly healthy. `emit` now finishes the line, and if the log really
will not take writes it moves to `/tmp/tpms/v3.log` once, says so in the new
file, and only then stops acting. The old descriptor is **abandoned, not
closed**: it stopped working for a reason we cannot see from in here, and if the
reason is that it is no longer ours, closing it would take something of bds's
with it.

**A write to the UART had no bound.** The trip-5 rule — never make a call take
longer than it would have without us — was applied to reads and missed on
writes. On a blocking fd a `write()` waits as long as the controller's flow
control says, with bds stopped inside our hook the whole time. `uart_send` now
polls for `POLLOUT` first, spends at most `TXPOLL_MS` = 100 ms on a whole
command, and gives up rather than hold bds; giving up aborts us, which is the
safe outcome. Without `poll` resolved it does not write at all.

Three smaller changes came with them:

- **One command per pass through bds's loop.** Trip 7 was the first trip that
  ever sent a second command, and it went out in the same millisecond as the
  first one's reply was parsed. `OWN_GAP_MS` = 200 ms now separates two
  commands of ours, which is how trips 4–6 behaved by accident.
- **The decisive command goes first.** A run allowed to write LE Host Support
  starts with it (`first_step`), so the one unknown is answered by the first
  command of the trip. `on-lecheck` still starts with the read-only questions.
- **The log says which kind of fd this is** — `# bds reads this fd blocking` or
  `non-blocking`, once per run — because that decides what a wait inside
  `read()` can cost, and we had been reasoning about it without ever measuring
  it on the car. Each command also logs `# command written` once the write has
  returned, so a log that ends on a `Q` line says plainly where it stopped.

## What trip 8 says: the chip will not be talked into LE

Trip 8 was a clean run in every respect except its answer. One preloaded start,
bds alive and healthy at the end, nothing in the car's error log for the trip,
no watchdog, a clean abort, bds restored byte for byte — the trip-7 fixes hold.
It also measured, for the first time, the thing the read hook has been guarding
blindly since trip 5: **`# bds reads this fd non-blocking`**, so on the car the
hook never waits inside `read()` at all and `POLL_CAP` is dead code there.

The answer:

```
88.261 # switching the chip's LE host support on
88.262 Q 01 6d 0c 02 01 00       Write LE Host Support, LE=1, Simultaneous=0
88.262 # command written
88.262 A 04 0e 04 01 6d 0c 11    Command Complete, status 0x11
88.262 # ABORT the chip refused our command
```

`0x11` is Unsupported Feature or Parameter Value. With trip 6 (`0x0C` on every
LE command while the host bit is clear) and trip 7 (the bit *is* clear), that
closes the loop: LE is gated behind a bit this controller refuses to set.

Two things are worth one more trip before calling the route dead, and the
sequence was rearranged so a single trip gets both:

- **The chip's own command list.** `first_step()` is now always `ST_CMDS_READ`,
  so every run begins by reading Supported Commands and logging octets 24–31,
  where the LE commands and Read/Write LE Host Support live. All zeroes means
  the firmware has no host-side LE and no amount of asking will help; anything
  else means the `0x11` was about the parameter. Trip 7 wedged on exactly this
  read and trip 8 had moved it to the back of the queue, so we still do not
  have it — and the fault behind that wedge is fixed.
- **The other value of the second parameter.** `TPMS_V3_LESIMUL=1`, which is
  `on-simul`. One byte.

The log now also says what a status code means in words (`0x01` unknown
command, `0x0C` disallowed in this state, `0x11` unsupported command or
parameter), because those three codes are the whole story of trips 6–8.

## Closed: the chip refuses that command whatever the parameter says

`Write LE Host Support` was sent with **both** legal values of its second
parameter, one per trip, and refused identically both times:

```
trip 8   Q 01 6d 0c 02 01 00   ->  A 04 0e 04 01 6d 0c 11
trip 11  Q 01 6d 0c 02 01 01   ->  A 04 0e 04 01 6d 0c 11
```

So the parameter was never the problem, and the loop closes: LE commands are
refused `0x0C` while LE Supported (Host) is clear, that bit reads `0`, and the
only command that can set it is refused `0x11` either way — while the chip's own
command list claims to support it. That is what a ROM advertising LE on silicon
whose loaded firmware has none looks like, and the service-pack evidence below
says why. **The software-only route is closed.** v3 is kept because it works and
because everything it proved about living inside bds is reusable; it is not
waiting on another trip.

## What the command list said, and why it was not enough

**Correction.** I wrote earlier in this file that the route was closed because
the chip had no LE. The reading that produced that was wrong, and trip 9 - which
I had said was unnecessary - is what showed it. The service-pack evidence below
still stands; the conclusion drawn from it was too strong.

Trip 9 finally read the chip's own command list, the one thing we had never
obtained:

```
88.044 Q 01 02 10 00                            Read Local Supported Commands
88.045 A 04 0e 44 01 02 10 00 ff ff ff 03 ce ff ff ff cf ff ff 1f f2 0f e8 fe 3f
            f7 8f ff 1c 00 00 00 61 f7 ff ff 7f 00 00 ...
88.045 # chip LE command bits 24-31: 61 f7 ff ff 7f 00 00 00
```

`Supported_Commands` is indexed by command number - octet = n / 8, bit = n % 8 -
and in Bluetooth 4.0 Read LE Host Support is command 197, Write LE Host Support
198, LE Set Event Mask 200, with 203 reserved. So:

| Command | Position | This chip |
| --- | --- | --- |
| Read LE Host Support (197) | octet 24 bit 5 | **claimed** |
| Write LE Host Support (198) | octet 24 bit 6 | **claimed** |
| LE Set Event Mask (200) | octet 25 bit 0 | **claimed** |
| (reserved, 203) | octet 25 bit 3 | clear |

Octet 24 is `0x61` = `01100001` and octet 25 is `0xf7` = `11110111`: every LE
command claimed, and the one clear bit in octet 25 is exactly the reserved slot,
which is a free check that the mapping is right. Octets 26-28 are `ff ff 7f`.

So the chip says it supports `Write LE Host Support` and then answers `0x11` to
it. `0x11` is "Unsupported Feature **or Parameter Value**", and we have only
ever sent it one way: `LE_Supported_Host = 1, Simultaneous_LE_Host = 0`. The
chip's LMP features claim *both* LE Supported (Controller) **and** simultaneous
LE + BR/EDR (controller), so a firmware that wants the host to declare the same
would reject that parameter pair - and `on-simul`, which sends
`Simultaneous_LE_Host = 1`, has never actually run: trip 9's library went quiet
after its first command, before reaching the write.

**Where that leaves it: undecided, with one cheap test outstanding.** Against the
route: the service pack contains no LE setup and TI ships LE for this family as
a separate add-on script that this car does not have. For the route: the chip's
own command table claims the whole LE set including the command we need, and the
one parameter value that might matter has never been tried.

## Why every trip's log died at about 16 kB

Trips 6, 7, 8 and 9 all stopped logging between 15.7 and 16.6 kB. Trips 6 and 8
only looked clean because they aborted on a non-zero status at that point and
had nothing more to say; trips 7 and 9 needed to carry on and went silent
instead. The bulk of the log is one line per packet of **bds's own** traffic,
which is the part we need least, so that is now capped: `BDS_LOG_MAX` = 150
lines (`TPMS_V3_BDSLOG`), after which those packets are counted but not written
and the log says so once. Our own traffic, the arming, every status and the
summary are never capped.

The cap touches nothing but the writing. bds's credit accounting - decrementing
`bds_outstanding` on each `0x0E`/`0x0F` - happens whether or not the line is
written, which is exactly what the first version of the cap broke and what
`test_bds_log_cap` now pins.

Two gaps in the tooling made it worse, and both are fixed: `off` now collects
**both** halves of the log (the library moves to `/tmp/tpms/v3.log` when the
persistent one stops taking writes, and trip 9's second half was never
collected, so its evidence went with the power cycle), and the watchdog now
watches both - watching only the dead half is how trip 9 got a bds killed that
was very likely still working. The report also prints the free space where the
log goes, which should settle whether `/data_persist` filling up is the cause.

## What trip 13 taught us: select() makes bds a promise

Trip 13 (10 Oct 2026, `on-btsone`) got the yes - `Write LE Host Support`
accepted with the BLE pack - and five minutes later bds aborted on "HCI Failure
Event" when the phone tried to connect. The cause was read off
`libjcibaseband.so`, and it is also what stopped trips 7, 9, 10 and 12 after one
exchange:

```
bds_hcidriver_Transport_DataReadyNotify_Thread
    loop: pending ? usleep(2 ms)
                  : select(uart, 500 ms) -> readable: pending = 1, call BlueGo
bds_hcidriver_Transport_Read      n = read(); n < 0 -> 0; n > 0 -> pending = 0
```

Only a read that returns bytes clears `pending`. Our replies arrive alone, the
read hook swallowed them and said EAGAIN, and the notify thread never selected
again: bds stopped reading the radio for good. Trips 8 and 11 surely did the
same; with the phone off, an idle bds never noticed.

**Rule 4: `select`/`poll` report the uart readable only when a read will return
bytes.** `uart_prefill` reads ahead inside the hook (a zero-timeout `poll` before
each read, so it never blocks); our packets stay with us, bds's wait in the out
buffer. All-ours means "not ready" and the hook waits out the rest of the
caller's own timeout - never an early timeout, since the pack download waits
100 ms per reply. Held bytes are reported at once, because bds's other read path
asks `select(0)` before every read. A GCC `__sync` try-lock guards the receive
side across bds's two threads; a non-blocking read that loses it says EAGAIN,
which is harmless exactly when it can happen (`pending` is 0 then).

`test_v3.c` has a bds stand-in that reads exactly like libjcibaseband (both
modes) and a pack download that reads like `readwaithcievent`/`read_hci_event`.
The old library fails 19 checks there - one exchange, then a dead reader - and
the new one passes all 78, the whole chain included. Mutations: reporting
all-ours readiness (19 failures) and not reporting held bytes (3) are caught;
hiding EOF and timing out early survive and are equivalent here (a raw tty gives
EIO, not EOF; the notify thread treats an early timeout as a 2 ms nap).

After a RESULT or ABORT the library keeps its alive lines and pulse going -
only while bds calls in - and the wrapper watchdog's phase 2 takes the preload
away if the pulse stands still for 40 s.

## What trip 14 taught us: "off" is refused when it is off already

Trip 14 (10 Oct 2026, `on-bts`) proved the rule-4 fix on the car - bds read the
radio the whole time after the run - and got further than any trip: LE host
bit 1, and LE Set Event Mask, Read Buffer Size, Read Local Features and Read
Supported States all accepted. Then the safety `LE Set Scan Enable` off that
precedes the first scan came back `0x0C`. This controller says Command
Disallowed to switching off a scan that is not running (older core specs left
that case open). It is now read as "already off" at both scan-off steps; a
`0x0C` to scan **on** still aborts, and once page 1 shows the host bit set the
log no longer blames the host bit for a `0x0C`. The fake chips in both test
programs refuse an idle scan-off the same way.

## What trip 14b taught us: nothing slow inside bds, and no lost lock races

Trip 14b (10 Oct 2026, `on-bts`) ran the whole chain on the car - 1001 and
1643 frames from the box - and its second boot held bds for 86 s at the end
of radio init. No hook was entered in that time, though bds's init reader
selects every 500 ms while it waits, so one of bds's threads was blocked; the
only unbounded thing our hooks did was a log or pulse write to flash. Since
then the library writes only to `/tmp/tpms` (RAM), and the trial wrapper's
keeper - a process of its own - copies the files to `/data_persist/tpms`
every 30 s, so a trip survives the power cycle it ends with, minus 30 s.

The same trip led to a second fix. `rx_busy` was only ever tried: a `read()`
or a `select(0)` that met another of bds's threads in the hook said "nothing"
with bytes for bds in the out buffer, which is precisely what leaves bds's
`pending` flag set for good. Now it is waited for, at most `LOCK_WAIT_MS`
(200 ms); every holder is non-blocking or bounded by `TXPOLL_MS`. `test_v3.c`
runs the libjcibaseband stand-in with a rival thread asking the uart: the old
library failed 7 of 14 runs, the new one none.

## What the mutation round says

10 of 11 single-point mutations of the trip-5 fix are caught, **7 of 7** of the
trip-7 one (a fatal short log write, a failed log that gives up instead of
moving, closing the descriptor we should abandon, an unasked-for UART write, two
commands back to back, a send that is never timed, and a read-only run that
writes the bit anyway) — one of those seven was first credited to a compiler
warning and was re-run in warning-free form, where a test catches it — and
**7 of 7** of the trip-6 one: never switching LE on, LE events no longer counted as ours,
an unasked LE event fed to the reply parser, the read-back of the bit skipped,
the write step skipped, the bit read from the wrong octet, and the refusal left
unexplained in the log. The last of those did not start out caught: the first
round credited it to an unrelated flaky failure in the Lua step, and on a clean
re-run it survived, because the read-only mode names the knob in a different
line anyway. It took a new test — a chip that accepts the bit and refuses LE
regardless, where the refusal line is the only evidence there is. Of the
trip-5 round: Three of the tests
above exist only because the first round survived them: `clamp_wait` lengthening
a wait, `clamp_wait` turning an infinite wait into a zero-timeout spin, and the
runaway-read guard being taken out. Two more had been caught only by a compiler
warning; re-run so they compile cleanly, both now fail a test instead.

The single survivor is raising `POLL_CAP` back to 60 s, which is an equivalent
mutant: the timeout handed to `poll()` is `inj_deadline()` — already the time
until our own next deadline — so a bigger cap cannot make us late, and on a
blocking fd waiting longer is indistinguishable from bds's own blocking read.
The thing that actually protects bds is the `O_NONBLOCK` guard, and removing
that is caught by the suite never finishing. The cap stays anyway, as a second
line of defence should a deadline ever be wrong.

## Two safety nets for a bds that hangs

The wrapper's start counter catches a bds that **crashes** — it is restarted,
so the count moves. A bds that **hangs** never exits, so nothing moves at all.
Both are now covered (`../tools/tpms-v3.sh`):

* **Fast-restart rule.** A third start less than 90 s after the one before it
  stops preloading at once rather than burning all five tries. One quick
  restart is ignored: a stack reset is normal and must not cost a trip.
* **Watchdog.** The library writes a `# alive` line every 10 s for as long as
  it has work left, and that line can only be written from inside a hook — so
  if our code wedges bds, the log stops growing. A log that is static while
  there is no `RESULT` means wedged: the watchdog parks the counter and lets
  the service manager bring up a stock bds. It is started **before**
  `LD_PRELOAD` is exported (so a broken library cannot wedge the watchdog too),
  acts at most once, and only while the counter still says that start is its
  own. Worst case is now ~90 s without Bluetooth instead of five minutes.

While there is work left, `clamp_wait` holds every wait bds makes to 60 s or
less, so the gap between two `# alive` lines is bounded even on a silent
radio — that is what makes the watchdog's threshold safe rather than a guess.

## Both read entry points are hooked

`_FORTIFY_SOURCE` rewrites `read()` calls whose destination bound the compiler
can prove into **`__read_chk`**, a different symbol. Hooking only `read()`
would let those calls past the filter, and a stream filtered in some places
but not others desyncs. We cannot know how bds was built, so both are
interposed and the integration test's child alternates between them, which
puts both under the golden-stream check. (Found by reviewing a parallel v2
implementation the owner shared — it had this and v3 did not.)

## No fortified macros in the hot path

The `select` hook first used `FD_ISSET`. Its fortified expansion calls
`__fdelt_chk`, which is **GLIBC_2.15** — above the car's glibc 2.11 loader, so
the library would have failed to load and bds would never have started. The
`--arm` gate in `run_tests.sh` caught it. `fdset_has` does the bit arithmetic
by hand instead, and a unit test checks it against `FD_ISSET` for every fd in
the set, including the word boundaries.

## The two new danger spots over v2

**1. ACL traffic.** Our LE link puts ACL packets in bds's stream. They are
claimed by connection handle, and only ours — matched on the low 12 bits, since
the top bits are packet-boundary flags.

**2. Shared credit events.** `Number_Of_Completed_Packets` lists several
connections at once, so our link can appear beside bds's. Swallowing the whole
event would rob bds of credits for its own links (its audio would stall);
passing ours through would tell it about a connection it does not know. So the
event is **rewritten** with our entry removed and its count and length fixed.
This is the only place v3 modifies bds's data, and it is **inert while we hold
no connection** — which is what makes `on-scan` behave exactly as v2 did.

## Privacy

bds's payload bytes are **never** logged — only packet type, opcode/event code
and length; the raw stream carries pairing link keys and phonebook data. Our
own packets are logged in full. Other people's advertisers are reduced to a
16-bit hash and a signal level. The box's full address is used in memory to
connect but **never written down**; only the vendor part (OUI) reaches the log.

## Reading the log (`/data_persist/tpms/v3.log`)

It lives on `/data_persist` so that a trip's evidence survives the power cycle
that ends it — trip 5's log was in `/tmp` and was wiped before it could be
read. `/tmp/tpms/v3.log` is still the fallback if `/data_persist` is not
writable, and `tpms-v3.sh` reads whichever is there, copies it to the stick and
then clears the car's copy.

| Line | Meaning |
| --- | --- |
| `# ...` | a note: banner, stage change, abort reason |
| `H cmd 0c1a 5` | bds sent a command, opcode and total length |
| `C evt 0e 7 cc=0c1a` | an event for bds, passed through |
| `Q ...` / `A ...` | a command **we** sent / the chip's reply, in full |
| `Q att ...` / `A att ...` | an ATT request of ours / the box's answer |
| `D h=3817 e=0 t=0 rssi=-58` | an advertising report, redacted. `e=0` means connectable |
| `D MATCH ... name=CX5-1234 ad=...` | **the TPMS box**, with its whole broadcast |
| `N 55 aa 00 11 17 17 16 17` | **a tyre-data frame** (`17` = 2.3 bar) |
| `# credit event rewritten` | a shared credit event had our link taken out of it |
| `# alive, state 3` | proof of life for the watchdog, every 10 s |
| `# wrapper: ...` / `# watchdog: ...` | a safety net acted, and why |
| `# TPMS V3 RESULT: ...` | the verdict |

`tpms-v3.sh off` extracts all of this into `report.txt` with a plain-English
verdict; `tpms-v3.sh live` shows the frames during the drive.

## Build and test (PC only, nothing needs the car)

```
sh run_tests.sh           x64 build, unit tests, end-to-end, the real daemon
sh run_tests.sh --arm     also the car build, qemu-arm, and the loader check
ASH="busybox sh" sh dry_run.sh    ../tools/tpms-v3.sh against a fake CMU
                                  (95 checks; run it as root)
```

- **`test_v3_unit.c`** includes `v3.c` and drives its internals: 4000
  randomised streams must come back byte-identical, 4000 more with our packets
  (including our ACL) mixed in must come back with exactly those removed, plus
  the credit rewrite in all six of its cases, ACL and disconnect ownership, the
  narrowness of the shared `HCI_Disconnect` claim, the full ATT chain against a
  fake box, every stop mode, fragmented notifications, all three timeouts, the
  ARM syscall clock, `fdset_has` against `FD_ISSET` across the whole set, and
  the four ways stage A2 can go (bit already on, switched on, forbidden by
  `TPMS_V3_LEHOST=0`, and a chip that says yes and changes nothing).
  **174 checks.**
- **`test_v3.c`** is the end-to-end version: a real `LD_PRELOAD`, a real tty, a
  fake chip *and box* in another process, and a bds stand-in whose received
  bytes are compared with what the chip meant for it. It also checks the shared
  credit event arrives at bds with only bds's entry in it, and reproduces trip
  6 through a real preload: a chip that refuses LE with `0x0C`, a run told not
  to touch the bit, and a log that has to name both the bit and the knob that
  would change it. **23 checks.**
- **`run_tests.sh`** then feeds the lines the library actually wrote to the
  **real `tpmsd.lua`** and checks `data.json` comes out with 2.3 bar and 30 °C
  — the whole path, end to end, with no car and no ESP32.
- **Car build: GNU `arm-linux-gnueabi-gcc` only.** A zig/lld-linked v1 crashed
  bds (`unexpected reloc type 0xe4` from an era loader). `--arm` checks the car
  library against `../v1/libtpms-v1.so`, which ran on the car for a whole
  drive: v3 must need no relocation type, libc symbol or ELF flag that v1 did
  not.

The suite is mutation-tested. Fifteen deliberate breakages are all caught,
including every way of getting the credit rewrite wrong (running it with no
link, keeping ours instead of bds's, leaving the count or length stale,
comparing the handle unmasked, swallowing an event that was not ours), claiming
every ACL, stealing bds's disconnect reply, taking a notification from the
wrong handle, never enabling notifications, never restarting L2CAP reassembly,
not disconnecting on abort, ignoring the stop mode, and removing the connection
timeout. Two further mutants turned out to be **equivalent** — dropping the
"have we a link at all" guard changes nothing, because a masked 12-bit handle
can never equal an unset `-1`. Removing *both* that guard and the unmasked
comparison is caught, so the code is protected twice over and the tests pin it.

## On the car

`../tools/tpms-v3.sh` (`on`, `on-scan`, `on-connect`, `on-norf`,
`on-lecheck`, `on-simul`, `off`, `live`) and `../tools/V3-STEPS.txt`. Same shape as v1 and v2: the only rootfs
changes are a wrapper over `/jci/bds/bds` (original kept byte-exact as
`bds.real`) and this `.so` beside it; the wrapper self-disables after 5 starts,
so a crashing preload can never bootloop the car; `off` restores bds byte for
byte and verifies it.

The report that `off` writes only shows the car's error-log lines that appeared
**after the trip was armed**. Trip 6's report printed 25 lines of trip 5's
crashes and they read exactly like fresh ones, because the car's clock restarts
at 1970 on every boot; arming now records how long each error log is, and `off`
reads from there.

**Close the THACO phone app first.** The box accepts one connection at a time,
so while the phone has it the car cannot — and the other way round. That is a
property of the box, not a bug here.

## Making it permanent, after a good trip

Two things change, and nothing else:

1. `TPMS_V3_RUNMS=0` means "stay connected for good" instead of the trip's
   three minutes. This is **stay mode** (12 Oct 2026; `on-bts` runs it
   too, since trip 15's 3-minute run ended before the car rolled):
   - a dropped link, a refused connect, or `TPMS_V3_STALLMS` (30 s) with no
     frame (we drop that link ourselves) all lead to the same thing: forget
     the box and scan again after `TPMS_V3_RELINKMS` (5 s), at most 200
     times per bds start;
   - a device that connects but has no stream of ours (no FFE1 that
     notifies, no FFE4, for a TW50 no FFE2) is dropped the same way, and
     its address is passed over until bds restarts (at most 8 kept, in RAM,
     never logged). 1.0.9 aborted there for the whole bds start
     (REVIEW-1.0.9). Nothing is written to such a device. A one-off run
     (`TPMS_V3_RUNMS` not 0) still aborts;
   - the stall timer counts any notification on the box's handle, not only
     a frame the daemon can decode: a link that sends only junk is not
     dropped by it. The daemon shows such data as old all the same
     (`valid_at`). Left as it is until a car trial can check a change in
     bds;
   - `TPMS_V3_ROUNDS=0` lifts the scan-round limit;
   - the log stays small for hours: a frame line only when its value changes,
     no raw copy of each notification, and at most 300 sightings that are
     not the box.

   `test_v3.c`'s `chain_stay` runs a box that does all four things to one run.
2. `tpms-boot.sh` starts `tpmsd.lua` with `--dev /tmp/tpms/tpms.fifo` instead
   of insmod-ing `cdc-acm` for the ESP32's serial port. The daemon already
   accepts a FIFO (it tests for `-c` or `-p` and only runs `stty` on a real
   serial port).

The HMI needs no change at all: it polls `data.json`, which is the same file
either way.
