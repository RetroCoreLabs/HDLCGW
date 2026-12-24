# HDLCGateway enclosure - files

3D-printed enclosure (base + lid) for the HDLCGateway carrier board
(KiCad project `F:\KiCad\ND\HDLCGateway\HDLCGateway-2026\`, board 61.84 x 61.84 mm,
ordered from JLCPCB 2026-11-25). Built in FreeCAD 1.1.3. Version 1, 2026-11-25; version 2, 2026-12-23:
6 mm under the board instead of 2, so the ESP32 module's header pins fit without trimming (see
[Room under the board](#room-under-the-board)); later the same day a guide rim for the lid, a USB-C
lip on the base and a lid that prints without supports (see [Lid fit and printing without supports](#lid-fit-and-printing-without-supports)).

![Enclosure with the board inside](enclosure-isometric.png)

<!-- contents: written by src/tools/gen_toc.py, do not edit by hand -->
**Contents**

- [Files](#files)
- [Size and coordinates](#size-and-coordinates)
- [Room under the board](#room-under-the-board)
- [DB-25 marking inside the base](#db-25-marking-inside-the-base)
- [Lid fit and printing without supports](#lid-fit-and-printing-without-supports)
- [Screwless variant (pins and snap lid)](#screwless-variant-pins-and-snap-lid)
- [Lid text](#lid-text)
- [Hardware](#hardware)
- [Printing](#printing)
  - [Bambu Studio project HDLCGateway_Print.3mf](#bambu-studio-project-hdlcgateway_print3mf)
- [Assembly](#assembly)
- [Not verified yet - measure the real parts, then edit Params](#not-verified-yet---measure-the-real-parts-then-edit-params)
- [Not in version 1](#not-in-version-1)

<!-- /contents -->

## Files

| File | What it is | Use it for |
|---|---|---|
| `HDLCGateway_Enclosure.FCStd` | The FreeCAD model. Parametric: every dimension is a cell in the `Params` spreadsheet. Contains `Base`, `Lid`, the imported board (`HDLCGateway-board.step`) and `Board_print_dummy` (hidden). | Changing the design: edit a cell in `Params`, press Recompute (Ctrl+R), then export again. |
| `HDLCGateway_Enclosure.FCMacro` | FreeCAD macro that builds the whole model from nothing, with the same parameters and defaults as the FCStd. | Rebuilding from scratch (Macro → Macros… → Execute). Creates a new document and overwrites the FCStd and the STLs in this folder. Builds the screw version only: the screwless `Base_pins`/`Lid_pins` objects exist only in the FCStd so far. |
| `Base.stl` | Bottom part: floor, side walls up to the PCB top, a 1.5 mm guide rim on the left, right and back walls, the USB-C lip, 3 standoffs 6 mm tall with M3 heat-set insert holes, 2 support rings under the DB-25 board-lock holes, a DB-25 marking on the floor inside. Watertight mesh. | Printing. |
| `Lid.stl` | Top part: lid plate, walls down to the PCB top with a rebate for the guide rim, 3 screw bosses (8.6 mm) that clamp the PCB, DB-25 flange window, DIP-switch window, USB-C notch, engraved text. Watertight mesh. | Printing. |
| `Base.step`, `Lid.step` | The same two parts as exact CAD solids. | Importing into other CAD programs or a slicer that reads STEP (Bambu Studio does). |
| `HDLCGateway-board.step` | The real board as KiCad exports it (KiCad stock 3D models), in the enclosure's coordinates. DB-25 pins trimmed to 1 mm under the board. No ESP32 module (it has no 3D model in KiCad). | Checking the fit in CAD. Not for printing. |
| `HDLCGateway-board-dummy.stl` | Printable stand-in for the assembled board: PCB 1.6 mm with the 3 mounting holes, all parts on top, nothing below the underside (flat bottom), plus a block model of the WEMOS S3 mini on its headers with the USB-C receptacle. One solid. | Printing a test board and trying it in the printed enclosure before the real boards arrive. |
| `HDLCGateway-board-dummy.step` | The same dummy as a CAD solid. | Same, or for other CAD. |
| `Base-pins.stl`, `Lid-pins.stl`, `Base-pins.step`, `Lid-pins.step` | Screwless variant: the base has a pin on each standoff through the PCB holes and a snap bead on the left and right guide rim; the lid has sleeves over the pin tips, snap grooves and no screw holes. See [Screwless variant](#screwless-variant-pins-and-snap-lid). | Printing without screws or inserts. |
| `HDLCGateway_Print-pins.3mf` | Bambu Studio project for the screwless variant, set up like `HDLCGateway_Print.3mf` (two colours, plate 2 = base + flipped lid). | Printing the screwless variant. |
| `HDLCGateway_Print.3mf` | Bambu Studio project (P1S, 0.4 mm nozzle, 0.20 mm), ready to slice, two colours (white body, blue lid text and DB-25 floor marking). Plate 1: the board dummy, flat side down, supports on for this object only. Plate 2: `Base` floor down and `Lid` flipped (lid plate on the bed), no supports. | Printing: open in Bambu Studio, pick the process preset, slice each plate. |
| `enclosure-isometric.png`, `enclosure-front.png` | Views from FreeCAD: enclosure (lid transparent) with the board inside; front view on the DB-25. | Looking. |
| `enclosure-pin-clearance.png` | Section through a module header row: header pins against the floor. | Looking. |
| `enclosure-base-marking.png` | The open base with the DB-25 marking on its floor. | Looking. |
| `enclosure-pins-base.png`, `enclosure-pins-lid-underside.png`, `enclosure-pins-section.png` | Screwless variant: base with pins and snap beads, lid from below with sleeves and grooves, section through two pins. | Looking. |
| `enclosure-guide-rim.png`, `enclosure-lid-underside.png` | The base with its guide rim and USB-C lip; the lid from below with the rebate and the USB-C notch. | Looking. |
| `board-dummy-isometric.png` | View of the print dummy. | Looking. |
| `HDLCGateway_Enclosure.*.FCBak` | FreeCAD's automatic backup of the previous save. Not in git. | Can be deleted. |

## Size and coordinates

- Outside: 66.64 x 65.07 x 24.35 mm (W x D x H).
- Frame (all files): X = board X, left edge 0, right edge (USB-C side) 61.84. Y = 0 at the DB-25
  (front) edge of the PCB, +Y toward the back; the DB-25 points to -Y. Z = 0 at the PCB underside,
  PCB top at Z = 1.6. Base from Z -8.0 to 1.6 (floor top at -6.0), Lid from 1.6 to 16.35.
- The DB-25 flange front face is the front face of the box (Y = -0.83), so the plug goes fully
  into the ND socket or a cable.

## Room under the board

The ESP32 module (WEMOS / LOLIN S2 or S3 mini) sits on the 2.54 mm male headers that come with it,
the plastic spacer between the module and the carrier PCB and the long ends of the pins pushed down
through the carrier. Those long ends are 6.0 mm (a standard 11.5 mm header: 6.0 long side, 2.5 spacer,
3.0 short side; confirmed on a photo of a module, 5.8 to 6.0 mm). Through the 1.6 mm PCB that leaves

    6.0 - 1.6 = 4.4 mm below the PCB underside, 4.6 mm with +0.2 mm header tolerance.

![Section through a header row: the pin tips 1.4 mm above the floor](enclosure-pin-clearance.png)

Version 1 had 2.0 mm (`under`), so the pins hit the floor unless trimmed. Version 2 has 6.0 mm:
1.4 mm of air under the tips at the worst tolerance. The DB-25 tails and board-lock pegs are
shorter than the header pins, so they fit too. The box is 4 mm taller (24.35 mm), the lid is
unchanged, and the screws stay M3 x 16: the standoff tops are still at the PCB underside.

## DB-25 marking inside the base

So you see which side the DB-25 goes when the base stands open: on the floor, raised 0.6 mm
(`mark_h`), a bar as wide as the DB-25 flange along the front, an arrow pointing at it and the text
"DB-25". It sits behind the board-lock rings and 2.4 mm clear (in plan) of the module's header pins.
Its size and place are parameters (`mark_*` in `Params`); it follows the flange (`flange_x0`,
`flange_x1`) if the connector moves.

![The open base with the DB-25 marking](enclosure-base-marking.png)

## Lid fit and printing without supports

Changed 2026-12-23 after the first two-colour slice:

- **USB-C notch and lip.** The lid wall had a 1.6 mm strip under the USB-C opening. Printed upside
  down that strip was a 12 mm roof over the opening, hanging in the air. The opening in the lid
  now goes down to the split (a notch), and the base wall comes up into it as a lip
  (`B_usb_lip`, 11.7 mm wide, top at the old opening edge, 0.15 mm side clearance `usb_lip_clr`).
  The USB-C opening is the same size and place as before when the box is closed.
- **Guide rim.** The inner 0.9 mm (`rim_w`) of the base's left, right and back walls stands
  1.5 mm (`rim_h`) above the split. The lid walls have a matching rebate (0.15 mm clearance,
  `rim_clr`; outer skin left 0.95 mm), so the lid drops into place and cannot slide. No rim
  at the front: the DB-25 flange already locates the lid there.
- **Screw bosses 8.6 mm** (`lid_boss_od`, was 7.0 = the base standoff `so_od`). Around the
  6.2 mm counterbore the old boss was only 0.4 mm thick, with a 0.5 mm gap to the back wall.
  The slicer dropped that thin ring, so the material above it started in mid-air: Bambu Studio
  reported "Lid has floating regions" (also on the version 1 lid). The bosses now have a 1.2 mm
  wall and merge into the side and back walls. Checked against the board: no part under the
  larger bosses.
- **45° under the counterbores.** The step from the 6.2 mm counterbore to the 3.4 mm screw hole
  is a 45° cone (`L_cb_cone_H1..3`), not a flat ring, so it prints upside down without support.
  A 5.6 to 6 mm pan head seats on the cone 0.1 to 0.3 mm deeper than on the old flat step;
  M3 x 16 still ends about 3 mm into the insert.

Check (Bambu Studio CLI 02.09.02.62, plate 2): before, "It seems object Lid has floating
regions"; now no warning. Supports stay off.

![The base with the guide rim and the USB-C lip](enclosure-guide-rim.png)

![The lid from below: rebate for the rim, USB-C notch, 8.6 mm bosses](enclosure-lid-underside.png)

## Screwless variant (pins and snap lid)

Like the TDV2USB case: no screws and no heat-set inserts. In the FreeCAD model these are the
objects `Base_pins` and `Lid_pins` (hidden). They are built from the same parts and the same
`Params` as `Base` and `Lid`, so every change to the enclosure carries over.

- **Base:** each standoff gets a pin through the PCB hole: `pin_d` 2.9 mm in the 3.2 mm hole
  (0.15 mm all round), standing `pin_above` 1.4 mm over the board, with a 0.5 mm tapered tip.
  No insert holes.
- **Lid:** the three bosses become sleeves (8.6 mm, bore `sleeve_id` 3.4 mm, 0.25 mm around the
  pin) that slip over the pin tips and end `hold_gap` 0.15 mm above the board, so the board
  cannot lift off the pins. No screw holes in the lid top.
- **Snap:** a round bead (`snap_r` 0.45 mm, `snap_len` 20 mm) on the outside of the guide rim, on
  the left wall (centred) and the right wall (in front of the USB-C lip). It reaches 0.3 mm into
  a groove (`groove_r` 0.5 mm) inside the lid wall. Press the lid down until both sides click.
  The lid wall is 0.6 mm thick at the groove, so it can flex.
- The DB-25 board-lock rings and their optional screw holes under the base are unchanged.

Checks (FreeCAD): Base_pins and Lid_pins are each one valid solid; closed, the pins, beads, rim
and USB-C lip do not overlap the lid walls or sleeves; no board part touches a pin or a sleeve.
Bambu Studio CLI 02.09.02.62, plate 2: no floating regions, no warnings; 74 layers, about
1 h 25 min, 39.3 g (36.6 g white, 2.7 g blue).

Not tested on a print yet: how hard the snap is. Too stiff to close: lower `snap_r` (0.4 gives
0.25 mm of snap). Falls off: raise it (0.5). The lid can be pried off at the DB-25 side.

![Screwless base: a pin on each standoff, snap beads on the rim](enclosure-pins-base.png)

![Screwless lid from below: sleeves, snap grooves, no screw holes](enclosure-pins-lid-underside.png)

![Section through two pins: board (green) held between the base pins and the lid sleeves](enclosure-pins-section.png)

## Lid text

Changed 2026-12-24 after the first two-colour print: only "HDLC Gateway" and part of
"RetroCoreLabs" stayed; the smaller blue letters fell off. Their strokes were 0.2 to 0.35 mm wide
(regular Arial, 1.8 to 3 mm), thinner than one 0.4 mm nozzle line, so the slicer printed slivers
that did not bond. Now:

| Text | Size (Arial Bold) | Stroke, about |
|---|---|---|
| HDLC Gateway | 5.5 mm | 0.93 mm |
| RetroCoreLabs | 4.2 mm | 0.69 mm |
| SW2, SW1 (by the switch window) | 3.5 mm | 0.62 mm |
| HDLC 3015 = SW1, MEGALINK 3023 = SW2 | 3.4 mm | 0.58 mm |

(Stroke = 2 x area / outline length of the letters, an average.) The lid is 66 mm wide, so the
two switch lines cannot be larger. The text is engraved 1.0 mm (`engrave`, was 0.5): the blue
inlay is 5 layers instead of 2-3, so it holds on more white. Both lids (`Lid`, `Lid_pins`) and
both Bambu projects have the new text. Clearances: 1.5 mm or more to the DIP window and the
screw counterbores, 1.9 mm to the lid edge.

Print tips: peel the lid off the plate when it has cooled; the Arachne wall generator (Bambu's
default) prints the thin strokes best.

## Hardware

| Qty | Part | Where |
|---|---|---|
| 3 | M3 x 16 screw, pan or cylinder head (head up to 6 mm, sits in a 6.2 mm counterbore with a 45° bottom) | Through the lid bosses and the PCB holes H1-H3 into the base |
| 3 | M3 heat-set insert, **length up to 5 mm**, for a 4.0 mm hole | In the base standoffs (hole 5 mm deep; 3 mm of standoff left under it) |
| 0 | Screwless variant: no screws, no inserts | Pins and snap lid, see above |
| 0-2 | M3 screw from below | Only if the real XUNPU DB-25 has threaded board-lock brackets: through the floor holes under the two support rings |

## Printing

- Material: PETG or ASA (sits next to a warm machine). No metal- or carbon-filled filament
  (WiFi antenna).
- `Base.stl`: as exported, floor on the bed.
- `Lid.stl`: flip it upside down, lid plate on the bed. The text is engraved 1.0 mm into the top.
  No supports needed (see [Lid fit and printing without supports](#lid-fit-and-printing-without-supports)).
- `HDLCGateway-board-dummy.stl`: flat underside on the bed. The DB-25 shell and the module block
  overhang: use supports for those.
- Walls, floor and lid plate are 2.0 mm.

### Bambu Studio project `HDLCGateway_Print.3mf`

The orientations above are already set in this project:

| Plate | Objects | Supports |
|---|---|---|
| 1 | `HDLCGateway-board-dummy.stl`, flat side down | On (object setting; tree, auto) |
| 2 | `Base` floor down, `Lid` flipped | Off (global setting) |

Two colours by default (filament 1 white Bambu PLA Basic, filament 2 blue Generic PLA):

| Object | Part | Filament |
|---|---|---|
| `Base` | `Base body` (the base without the floor marking) | 1, white |
| `Base` | `DB-25 marking` (the 0.6 mm raised bar, arrow and "DB-25" text on the floor) | 2, blue |
| `Lid` | `Lid.stl` (the lid with its 1.0 mm engraved text) | 1, white |
| `Lid` | `Lid text inlay` (fills the engraved letters, flush with the top) | 2, blue |

The parts do not overlap: `Base body` + `DB-25 marking` has the same volume as `Base.stl`
(13508.2 mm³), and the inlay is the text cut ∩ the lid plate (367.1 mm³), so the lid top prints
flat with blue letters. The colour parts only exist in this project; `Base.stl` and `Lid.stl`
stay single-part for one-colour printing. To print in one colour, set both parts to the same
filament (or delete filament 2) in Bambu Studio.

Why the lid is flipped: top-up the whole roof (about 3500 mm²) would need support. Flipped, the
only downward faces are the bottoms of the engraved letters, 1.0 mm up, and in the two-colour
project the blue inlay fills those. The USB-C roof and the flat counterbore steps of version 1
are gone (see above). The base floor-down has no overhang at all. Supports are off on plate 2.

Settings saved in the project (2026-12-23):

- Process `0.20mm Standard @BBL X1C` (Bambu's 0.20 mm process for the P1S), printer
  `Bambu Lab P1S 0.4 nozzle`. Heights round to 0.2 mm steps. 0.12 or 0.16 mm for a nicer
  final print.
- Plate 2 sliced in Bambu Studio 02.09.02.62: 74 layers, about 1 h 25 min, 38.8 g
  (36.1 g white, 2.7 g blue, including purge and the prime tower), no slicer warnings and no
  floating regions.
- PLA is fine for the test fit; for the real enclosure use PETG or ASA (see Material above)
  and select that filament preset for filament 1.

## Assembly

1. Press the 3 inserts into the base standoffs with a soldering iron.
2. Nothing to trim under the PCB: the module's header pins (4.4 mm) and the DB-25 tails fit as they are.
3. Drop the PCB into the base, DB-25 to the front: the side with the "DB-25" bar and arrow on the floor.
4. Put the lid on: its front edge goes over the top of the DB-25 flange, the rebate in its walls
   drops over the guide rim and the USB-C notch over the lip.
5. 3 x M3 x 16 through the lid into the inserts.

## Not verified yet - measure the real parts, then edit `Params`

| Cell | Value now | Comes from |
|---|---|---|
| `flange_top` | 12.45 mm above the PCB top | KiCad stock DB-25 model, not the XUNPU drawing. Sets the lid height. |
| `usb_zc` | 6.7 mm | Estimate: PCB 1.6 + header spacer 2.5 + module PCB 1.0 + half USB-C 1.6. |
| `usb_w`, `usb_h` | 12 x 7 mm | Typical USB-C cable plug overmould. Check your cable. |
| `under` | 6.0 mm | Module header pins, measured on Ronny's photo of a module (2026-12-23): about 5.8 to 6.0 mm below the plastic spacer, i.e. a standard 6.0 mm header. Raise it for longer headers. |
| Module block (dummy only) | 34.3 x 25.4 x 1.0 mm board, 2.5 mm spacer, USB-C 8.94 x 7.35 x 3.16 mm | WEMOS S3 mini nominal size and a standard USB-C receptacle; not measured. |
| DIP switch height (board STEP and dummy) | 8.6 mm above the PCB | KiCad stock look-alike model, not the YE DSIC switch. The real switch is probably lower; the lid window only needs to give access. |

Checked in FreeCAD (2026-11-25, again 2026-12-23 for version 2 and the lid-fit changes): Base and
Lid each one valid solid; no overlap with the board STEP or the print dummy; rim, lip and lid
walls do not overlap; STLs watertight (no open or non-manifold
edges). Version 2: the header pin tips, modelled 4.6 mm below the PCB, are 1.4 mm above the floor.

## Not in version 1

- No holes for the module's BOOT/RESET buttons or LED (positions not measured).
- The requirements behind this design: `F:\KiCad\ND\HDLCGateway\HDLCGateway-2026\Enclosure-Spec.md`.
