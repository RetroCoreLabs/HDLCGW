# KiCad board: what is still open

**Next:** pick the DB-25 plug footprint. Hold the real connector against
`HDLC-ESP32-S2/db25-footprint-check.pdf` (8 stock variants, printed 1:1) and say which page fits, or
say none fits. Then the plug (J1) gets its footprint and 3D model.

Everything we know so far is in [README.md](README.md) in this folder. Only open work is listed here.

## Must be decided or checked before a PCB is laid out

1. **DB-25 plug footprint (J1).** Empty on purpose. Two ways:
   - match the real connector to one of the 8 stock KiCad variants (`DSUB-25_Pins_*`), including the
     side screw holes and the distance from the board edge to the pins; or
   - pick a part number with a public maker drawing, and compare that drawing with the footprint
     hole by hole.
   After the choice: set the footprint, set the 3D model, delete the `FootprintCheck` field on J1.
2. **WEMOS S2 mini footprint.** Hold the real board on `HDLC-ESP32-S2/wemos-s2-mini-footprint-check.pdf`.
   The outline, the notch and the two 3 mm holes near one end are copied from the KiCad C3 mini
   footprint and are NOT confirmed for the S2 mini. Which end the USB connector is at is not recorded.
3. **Power for the two MAX3490E chips.** Not checked: how much current the S2 mini 3V3 pin can give.
   Read the S2 mini regulator data and the MAX3490E supply current, then compare.
4. **Clock receive pins (assumption A4).** U2 gets the ND clock on pins 15 (A) and 3 (B). This was
   copied from the old wiring, not measured. Check with a scope or with the real ND.
5. **Do the ND card straps (jumpers) matter?** The 3015 plug has 3-5, 15-17, 11-24-23, 22-10. What
   they do is not documented in the pages read. The board has solder jumpers for them. Test with and
   without.

## PCB layout (not started)

6. Create `HDLC-ESP32-S2.kicad_pcb`: board outline, DB-25 plug at the board edge so it plugs
   straight into the ND socket, S2 mini placement with the USB port reachable, MAX3490E close to the
   plug, test points reachable with a scope hook, ground return.
7. Termination and surge protection on the RS-422 pairs: not designed. Needs a decision.

## Documents to bring in line

8. `docs/HDLC-PCB-ESP32-Wiring.svg`: add test points TP1 to TP7, and use the name WEMOS S2 mini
   (it still says LOLIN S2 Mini).
9. `docs/HDLC-Cable-Measurements.md` and `docs/HDLC-3015-vs-MEGALINK-3023.md`: add that the
   male-to-male cable is flipped at one end, and that the board plugs straight into the ND (no cable).
10. Two `lib_symbol_mismatch` warnings in ERC (flattened MAX3490 symbol). Harmless, tidy later.

## Next revision: status LEDs (asked by Ronny 2026-12-20)

12. Wanted on the next board: LEDs for data and clock, for TX, RX and busy; and two LEDs in another
    colour that the chip lights when it has detected TX and RX. Not designed yet. Reading of the
    request (GUESS, NOT VALIDATED, to confirm with Ronny before any schematic change):
    - Line LEDs, colour A: data TX, data RX, clock TX, clock RX, busy TX, busy RX = six LEDs, each
      following its signal on the 3.3 V logic side of the MAX3490E (TP1 to TP4 nets, and the busy
      chip's). They show the wire itself, with no firmware needed.
    - Detect LEDs, colour B: two LEDs driven by two free GPIOs, lit by the firmware when it has
      seen a live TX and a live RX (what "detected" means is open: clock present, or good frames).
    - Busy needs its own MAX3490E (RBY 5/17 in, TBY 19/7 out, MEGALINK cards only); the board has
      none today.
    - Open: the six line LEDs need a driver (a fast signal cannot light an LED by itself at the
      right brightness; a pulse stretcher so short bursts stay visible); two more GPIOs; LED colours;
      which ones fit the S3 Mini's free pins.

## Next revision: self test (asked by Ronny 2026-12-20, notes only, decide when rev 2 is made)

13. Wanted: a way for the board to test itself. Options Ronny named, to be discussed and decided
    when rev 2 is made, nothing chosen:
    - chips on the board, controlled by the ESP32, that connect the lines together for a loopback
      (for example analog switches between the transmit and receive sides);
    - a mechanical switch or jumper for loopback;
    - a separate loopback PCB with a female DB-25 that the plug goes into.
    Points to weigh then (from the 2026-12-20 bench): a loopback plug today means a bench test needs
    the right wiring on hand, and a failed test cannot say whether the board or the plug is at fault.
    Where the loop closes matters: before the MAX3490E chips (tests only the ESP32) or after them
    (tests the chips and the RS-422 pairs too).

## Not KiCad, but this board depends on it

11. ESP32 firmware at 307.2 kbps or less is untested on this board (firmware lives in `src/`).
