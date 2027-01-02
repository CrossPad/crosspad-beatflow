# Beat Flow

A beat in a few minutes on one loop, on the CrossPad. Four tracks play at once
-- DRUMS, SLICER, 808 and PITCH -- on CrossPad Studio's engines, from the kits,
takes and instruments already on the card. The one app of the `beatflow`
firmware kit.

![SLICER](docs/slicer.png) ![FX on sequence C](docs/fx.png)

- **DRUMS:** a kit, or your own sounds on the pads: any WAV off the card, or a
  take recorded onto a pad while it is held. EDIT trims, filters, reverses and
  tunes each pad.
- **SLICER:** a sample cut into up to 16 slices: even, AUTO, or by hand on the
  pads while it plays. PITCH moves the whole sample, live. FX (drive, crush, lo-fi, a real reverb, chorus,
  flanger, phaser, tremolo, pitch) on all of it or on single slices.
- **808 and PITCH:** Pitch Play's instruments, any WAV, or a sound recorded on
  the spot, in one key and scale.
- **SEQ:** eight sequences of 1 to 8 bars and a song of them, laid out in blocks. Overdub, undo,
  quantize, swing, steps on the pads or with the encoder, note repeat, a count-in. Each
  sequence has its own FX, EDIT, pad mix and EQ.
- **MIX:** faders, a 3-band EQ a track, a pad mixer, a MASTER and sixteen
  effects held on the pads, which REC puts into the sequence.
- **REC:** line, mics or USB; takes from the mics are cleaned.

A beat saves itself to `/sdcard/BEATS` once the transport stops, and exports to
WAV; NAME in the list of beats renames it. The power button goes back to the main firmware.

How it works inside:
[docs/subsystems/beatflow.md](https://github.com/CrossPad/platform-idf/blob/main/docs/subsystems/beatflow.md)
in platform-idf.

```
idf.py -B build_v2_beatflow -DSDKCONFIG=sdkconfig.v2 -DCROSSPAD_FW_KIT=beatflow build
```

Host tests, from `components/crosspad-beatflow` of a platform-idf checkout that
has been configured once (they read crosspad-core and ArduinoJson beside it):

```
cmake -S tests -B tests/build && cmake --build tests/build && ctest --test-dir tests/build
cmake -S tests/ui -B tests/ui/build && cmake --build tests/ui/build && tests/ui/build/beatflow_ui <folder for PNGs>
```
