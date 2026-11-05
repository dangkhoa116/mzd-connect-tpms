# BR / service 27A5: estimated gauge pressure

BR is a decoded advertising sensor, not a verified Mazda receiver. Conversion
follows public examples: https://github.com/andi38/TPMS and
https://github.com/upiir/arduino_tpms_tire_pressure . No new BR capture was
collected for this review. Trailing check bytes remain unvalidated; they are
not claimed to establish frame integrity. Status semantics still need a
hardware check.

Displayed gauge pressure is **estimated**:
`(absolute_psi - offset_psi) * 0.0689476` bar. Default offset14.5psi approximates
atmospheric pressure near sea level. Altitude/weather affect the result;
compare against a real gauge. BR JSON readings carry `estimated:true` and HMI
prefixes pressure with `~` on the main screen, Home and CarPlay. Negative
corrected pressure is null with `invalid:true`, never silently clamped to0.

## Advanced display correction

File `/data_persist/tpms/br-offset-psi` may contain one number between8 and17,
such as13.5, plus newline. Missing/invalid config uses14.5. The daemon reloads
it with settings (about3seconds), applying it to subsequent advertisements.
Delete the file to undo. This is an advanced file setting, not a new HMI
control or sensor calibration/pairing/firmware command. It is never sourced.
Tests override its path with `--brpsi FILE`.

## Freshness and saved values

Each learned sensor has `age` and `stale`. After600seconds old values remain
with stale=true; a different fresh wheel cannot make them live. HMI dims that
wheel, labels it old and suppresses current alarms from stale/invalid data.
The source-level30second daemon-liveness check remains unchanged.

Legacy persisted last-value files cannot carry quality metadata. New HMI
saves leave estimates, stale and invalid wheels empty in that file; in-session
snapshots retain their flags. Estimates cannot reappear after restart as
unlabelled exact pressures through a new save.

TP630 slot0x80–0x83 is only a diagnostic hint; the owner's manual wheel
assignment stays authoritative. BR may need active scanning if its name/data
only occurs in a scan response. Individual sensors now explains this; passive
scan absence does not prove unsupported hardware.

## Battery voltage

The sensor's battery voltage (byte 1, 0.1 V) is decoded as `volt`. Since
1.0.9 it also reaches the chosen wheel in `data.json` (`tyres.<wheel>.volt`),
not only the Individual sensors list (`near`). The HMI does not show it yet,
and no low-battery threshold is set from it: none is known for this sensor.
