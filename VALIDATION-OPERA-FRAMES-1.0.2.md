# TPMS 1.0.2: what changes all drive long, out of the HMI's page — 1 Nov 2026

Branch multi-brand. From HANDOFF-opera-memory.md: Opera 12 keeps a little
memory at every change to a page, the more the more fonts and sizes the page
holds, and the HMI's page holds many. 1.0.2 moves out of it:

- the home widget and the box over CarPlay, each into an iframe of its own,
  just its size (the CarPlay one 10 px wider all round for the shadow); the
  Move layer stays in the HMI's page, a press in the frame is placed by the
  frame's position and the drag is heard in both pages;
- the fallback polls' `<script>`s, into a hidden third frame (the WebSocket
  feed creates no nodes and is unchanged).

No frame to be had: everything in the page as before (`hmi.log`:
`frame home|cp|feed on|off`). The frames carry `__vmhud.loaded`, so the
overlay HUD before 1.3.12, which runs as User JS in every frame and does not
look whether it is in one, does not build a second HUD inside them.

**Not run on a car.** Memory figures are the car's Opera 12.10 under
qemu-arm (`/home/linux/ohud-leak`, leak_run.py); the touch checks are the HMI
simulator in Chromium.

## Memory (Opera VmRSS, MB a minute)

The page: Home screenshot, a stub framework on system/HomeScreen, 40 hidden
font sizes (`fsz40`, standing in for the HMI's many). Data moves every second
unless `frozen`. 0.9.16 = WebSocket, widgets in the page; 1.0.2 = this.
Slope from minute 10 of 15–25 (minute 5 in brackets where it differs).

**The leak harness's cfg is the owner's car: home widget off, CarPlay box
off.** The handoff's figures (2.36 for "TPMS 0.9.15 + 40 sizes") were taken
with both widgets off, so that growth came from the feed's `<script>`s, not
the widgets. `homeon` turns the home widget on.

| case (+40 sizes) | 0.9.15 | 0.9.16 | 1.0.2 frames, polls in page | 1.0.2 |
|---|---|---|---|---|
| widgets off (the car's cfg), WebSocket | 2.16 / 2.19 (polls) | 0.14 / 0.14 | 0.14 / 0.01 | 0.20 (0.15) |
| home on, WebSocket | — | 0.38 / 0.32 | 0.004 / 0.005 | 0.005 (0.14) |
| home on, data standing still | — | 0.003 / 0.003 | 0.003 / 0.003 | 0.002 |
| home on, polls by `<script>` (`nows`) | — | 6.42 | 6.40 / 6.51 / 6.77 (6.47 with frames off) | 0.049 / 0.041 / 0.025 |
| widgets off, polls by `<script>` | 2.16 / 2.19 | — | 2.07 | 0.011 / 0.011 |
| TPMS alone, no extra sizes | — | — | — | 0.000 |
| overlay 1.3.12 + TPMS, home on | — | 0.27 / 0.32 | 0.30 / 0.29 | 0.37 (0.32) |

Read:
- On the WebSocket, the widgets in the page were what still grew (0.3–0.4
  with the home widget on); in frames ~0.
- The `<script>` polls in the HMI's page are the big one: 6.4–6.8 MB a minute
  at the 2 s cadence of a visible widget, 2.1 at the 6 s idle one, frames or
  not. In their own frame, 0.01–0.05. This is the path the car falls back
  to if its Opera cannot hold the WebSocket (not yet seen on the car).
- Overlay 1.3.12 + TPMS stays ~0.3 with either TPMS: what is left there is
  not TPMS's (overlay 1.3.12 alone was not measured in this run).

Harness changes (leak_run.py, backup leak_run.py.bak-before-tpms-frames):
web fonts into every frame, not only the overlay's; `/ws` for every TPMS but
tpms15; parts `homeon`, `nows`, `noframe`, `ovl12` (vmhud12.js = overlay
1.3.12; vmhud.js stays 1.3.11), `tprobe` (the widgets' state every 30 s:
in the page or a frame, shown, text). `tprobe` confirmed the widget shown in
its frame with live values in the car's Opera.

## HMI simulator (Chromium), tpms/hmi/sim_check_frames.py

35 checks: two frames, nothing of the widgets in the page; the home frame at
16,66, 220 wide, as tall as the widget; tpms.css reaches the frame; a touch
just right of / under the widget reaches the HMI, one on it is the frame's;
a new reading and a low tyre drawn in the frame; its button opens the tyre
screen; the CarPlay frame = box + 10 px, on top, a touch 12 px left of it
reaches the HMI, red frame on an alarm, hidden off CarPlay; Move: a drag
started in the frame carries box and frame, Done saves, a tap on the layer
places it, let go outside the frame stops following, Cancel keeps the spot;
the home switch hides/shows the frame; hmi.log names the frames; no data
`<script>` in the HMI page; no page errors. "page": the simulator's own
check_tpms_home and check_tpms_carplay with `TPMS_FRAME = false` (the in-page
fallback) pass too. test_feed_ws.js: the `<script>` polls go into the frame,
by the page's full address, the sample copied out.

## Still to see on the car

- Opera RSS over a drive with the home widget or the CarPlay box on.
- The home widget, the CarPlay box over the phone's picture, Move by touch,
  the button to the tyre screen.
- `hmi.log`: `frame home on`, `frame cp on`, and `feed ws ok` (or
  `frame feed on` if it falls back to polls).
- The overlay HUD 1.3.10/1.3.11 alongside: no second HUD in TPMS's frames.

## 1.0.3: no `<script>` polls at all

The owner: the overlay HUD's WebSocket from this same HMI page works on the
car, so the WebSocket is what the screen relies on. The `<script>` feeds
(script-http, script-file) and their hidden frame are gone; behind the
socket the polls are XHR only (xhr-http, then xhr-file). An XHR creates no
node in any page. tpms-cmd.lua still answers /data.js for a screen not yet
updated.

Same harness, 15 min, slope from minute 10:

| 1.0.3, +40 sizes | MB a minute | poll requests |
|---|---|---|
| widgets off (the car's cfg), WebSocket | 0.005 | 18 |
| home on, WebSocket | 0.005 | 18 |
| home on, polls only (`nows`, XHR every 2 s) | 0.005 | 454 |
| widgets off, polls only (XHR every 6 s) | 0.004 | 162 |

`tprobe`: the home widget shown in its frame with live values on XHR polls.
xhr-http itself is not yet confirmed on the car (xhr-file never worked
there, 12 Oct 2026); it only runs while the WebSocket is closed or quiet.
test_feed_ws.js: no `<script>` with no WebSocket, nor through 20 drops of
the socket. sim_check_frames.py: polled by XHR, no data `<script>`, two
frames only; the page-path checks pass.

## 1.0.4: the commander knob after a press in a frame

From HANDOFF-knob-focus.md. In the car's Opera a press in an iframe gives
the frame the focus; the knob's keys then go to the frame's page, and the
HMI hears keys on its own page only (Multicontroller.js), so the knob did
nothing until the screen was touched elsewhere (seen on the car with the
overlay HUD 1.3.13, whose frame is built as ours). `keysHome()`, as the
overlay's 1.3.14: the focus taken back by focusing a span of the HMI's
page and letting it go (window.focus() and the frame's blur() do not, in
the car's Opera), and a key that lands in the frame all the same handed on
to the HMI's document once, with `simulation` and `which` as
Multicontroller.js reads a faked key.

Car's Opera 12.10 under qemu (leak_run.py part `tkeyprobe`: the home
frame given the focus, then key 40 dispatched in the frame's document):

| | 1.0.3 | 1.0.4 |
|---|---|---|
| before | BODY | BODY |
| frame.contentWindow.focus() | IFRAME | IFRAME |
| 0.5 s later | IFRAME | BODY |
| key 40 in the frame, at the HMI | nothing | keydown:40, keyup:40, once |

HMI simulator (Chromium), sim_check_frames.py `keys`, 13 checks: after the
home widget's button opens the tyre screen the focus is the HMI's body and
the knob reaches the HMI once; after a drag of the CarPlay box in its frame
the same, and Back on the knob still leaves Move; focus given to the frame
comes back; with focus() made a no-op (the focus stuck in the frame) each
key is handed on once, and the next one brings the focus home. On 1.0.3, 7
of them fail (the drag case passes in Chromium). Not run on a car.
