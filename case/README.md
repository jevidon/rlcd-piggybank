# Truffle: a pig-shaped case

<p align="center">
  <img src="../docs/images/case-truffle.png" width="560" alt="The Truffle case: a white pig with rounded ears, a grey bitcoin coin on its back and the screen in its side, standing in a grey base">
</p>

A 3D-printable piggy-bank case for the Waveshare ESP32-S3-RLCD-4.2. The screen looks out of the pig's side. The bitcoin coin on its back is the KEY button that changes faces, and the pig stands in a base that leans it back 8° so the screen tilts up toward you.

**Status: designed and checked in CAD, not printed yet.** The fit of the snap joint, the coin button and the eye has not been tried on a real print. The depth of the back half is set from an estimate of where the 18650 battery ends (see [Before you print the back half](#before-you-print-the-back-half)).

It is designed for the V1 board (13.5 mm thick), from Waveshare's V1 STEP model dated 2025-12-08. The V2 board, shipping since October 2026, is 14.1 mm thick and has not been checked.

## Print files

Every STL is in [`build/`](build/), already turned the way it should print, at 100% scale.

| File | Part | Print time | Filament |
|---|---|---|---|
| [`bezel_coupon.stl`](build/bezel_coupon.stl) | Test ring for the screen window: print this first | 16 min | 3.3 g |
| [`truffle_front.stl`](build/truffle_front.stl) | Front half: the face, screen window, near ear, front legs | 2 h 10 min | 27.2 g |
| [`truffle_back.stl`](build/truffle_back.stl) | Back half: carries the board, far ear, back legs | 3 h 12 min | 42.7 g |
| [`truffle_base.stl`](build/truffle_base.stl) | Display base the legs plug into | 1 h 21 min | 17.4 g |
| [`truffle_snout.stl`](build/truffle_snout.stl) | Snout | 34 min | 4.6 g |
| [`truffle_coin.stl`](build/truffle_coin.stl) | Coin button with an engraved ₿ | 8 min | 1.3 g |
| [`truffle_tail.stl`](build/truffle_tail.stl) | Curly tail | 6 min | 0.8 g |
| [`truffle_eye.stl`](build/truffle_eye.stl) | Eye, domed | 4 min | 0.3 g |
| [`truffle_eye_flat.stl`](build/truffle_eye_flat.stl) | Eye, flat: prints on its wide face, so it is easier to print than the domed one (pick one) | 4 min | 0.3 g |

The whole pig is about 94 g of PLA and 7½ hours of printing, and no single part takes more than 3¼ hours.

Times are from PrusaSlicer 2.9.7 on its stock Original Prusa i3 MK3 presets: **0.20mm QUALITY, Prusament PLA, 2 perimeters, 15% infill, no supports, no brim**. The preset is saved in [`slicing/mk3_quality_0.20mm.ini`](slicing/mk3_quality_0.20mm.ini). Use 0.20 mm layers: at 0.15 mm the back half takes 3 h 54 min.

Each part is one colour. The picture uses white for the pig, grey for the coin and base and black for the eye, but any colours work. The ₿ is engraved 0.6 mm deep, so on a one-colour coin it shows by shadow only; a paint pen run into the engraving makes it stand out.

## Print the bezel coupon first

The coupon is a thin ring with exactly the pig's screen window and two lips on its back. Lay it on the screen, push it up and to the left so the lips butt against the top and left edges of the glass, and look: the picture should sit centred in the window with about 1 mm of frame showing on every side. Some builders report that the real picture sits about 1 mm off Waveshare's drawing, and this 16-minute print shows whether yours does before you spend hours on the front half.

## Before you print the back half

The back half's depth comes from an estimate: it assumes the back of the fitted 18650 cell sits about 23 mm behind the front of the glass, and leaves 1.9 mm to spare. Measure that on your board with calipers. If it is different, put the measurement in `cell_back_z` in [`measurements.toml`](measurements.toml) (the file's origin is 0.75 mm behind the front of the glass, so a cell back 23.25 mm behind the glass front is -22.5), set `BODY_DEPTH` in [`system.py`](system.py) to keep about 1.9 mm to spare, and export again: the back half and the base both change.

## What else you need

- Four **M2.5 × 8 mm pan-head screws**. They replace the board's own screws on the back: they pass through the back half, through the board's acrylic back plate and into its brass standoffs.
- A paperclip, for the PWR and BOOT buttons, which are behind two small holes in the top of the pig.
- No glue. The halves snap together.

## Putting it together

1. Take out the four screws on the back of the board.
2. Set the board into the back half, screen facing out, and screw it in from behind with the four M2.5 × 8 screws.
3. Drop the snout and the tail into their notches in the back half.
4. Push the eye into its socket in the front half, and drop the coin into its slot in the front half.
5. Press the two halves together until the ridges on the top and bottom click into place.
6. Plug the four legs into the base.

To open it again, twist a coin in the slot on the underside between the legs. The USB-C port is reached through the recess on the pig's tail end.

## Changing the design

The case is a [nurb](https://pypi.org/project/nurb/) project: each part is a Python function in [`parts/`](parts/) and its keyword arguments are its adjustable dimensions. Next to each part is a card (`parts/<name>.md`) that explains it, and its **Don't** section records what was tried and rejected. Read the card before changing a part. Shared dimensions are in [`system.py`](system.py), and the board's measurements are in [`measurements.toml`](measurements.toml).

```sh
cd case
nurb dev                 # live 3D viewer with a slider for each dimension
nurb check truffle       # print checks, and a clash check of every part against the board
nurb export              # write the STLs into build/
```

To check a print time after a change, slice with PrusaSlicer's command line and the saved preset:

```sh
/Applications/PrusaSlicer.app/Contents/MacOS/PrusaSlicer --export-gcode \
  --load slicing/mk3_quality_0.20mm.ini -o /tmp/back.gcode build/truffle_back.stl
grep 'estimated printing time' /tmp/back.gcode
```

`render/readme_image.sh` redraws the picture at the top of this page and of the main README from the current model.
