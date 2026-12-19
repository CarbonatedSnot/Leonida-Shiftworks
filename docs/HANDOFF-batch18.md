# Handoff — the self-check screen is a screen of its own (batch 18)

Written 2026-12-17, straight after batch 17. Code-complete, test-green, **deployed** to
`F:\VODKA\mods\ShiftWorks.asi` (16:18, md5 `8a9b810633c1f355baaf068452dbf6bc`, 379,904 bytes, byte-identical to
`build\ShiftWorks.asi` by `cmp`; the batch-17 build it replaced is kept at
`build\ShiftWorks-batch17-3506bce0e09c.asi`). Nine host suites, **1,341 assertions**, all passing, plus a
three-mutant pass over the one rule this batch moved (`build\_mut18.py`: U1-U3 - **all caught**).

## 1. The report

Batch 17 shipped and was driven. The control-id hold did not engage - `ViceHook.log` at 15:54:30.853 says
`LSW: no game control answers for lb - the window ended, so the button keeps reaching the game by a path LSW has
no lever on` - which is recorded in §7 of `docs/HANDOFF-batch17.md` and is still open as task #62.

The driver then tried to read the evidence on the self-check screen and could not:

> i clicked what this build can prove and i didnt see anything pop up

then, with a screenshot of the dashboard showing the row highlighted and the teal title *What this build can prove*
above it but the dashboard's own rows unchanged below:

> ive clicked it now what

The screenshot is the proof that the row worked. `checks_` was set, the title changed, the `say()` line came up at
the bottom - and not one evidence row was on screen.

## 2. What changed

**One defect, in `src/lsw_ui.cpp`.** `Menu::rebuild` built the section's rows and then *appended*
`addChecks(live)` under them. `Menu::layout` windows the list at `kVisibleRows = 12` (`src/lsw_ui.h:254`) and boxes
everything past the window at `y = -1`, where `Menu::draw` skips it. The dashboard is eleven rows plus the panel's
twenty, so every evidence row began at index 11 or later - and the selection was restored to the row it was opened
from, so `top_` never moved. The panel was not broken; it was below the fold with no way to see that it existed.

- `Menu::rebuild` (`src/lsw_ui.cpp:597-616`): while `checks_` is open the panel **is** the list -
  `if (checks_) addChecks(live); else switch (section_) { ... }` - rather than a tail on the section's rows. The
  section is untouched behind it, so **B** still returns to the screen the driver came from.
- `Menu::activate`, case `F::kActSelfCheck` (`src/lsw_ui.cpp:1123-1130`): `selField_ = -1; sel_ = 0;`. The row the
  panel was opened from is not in the panel's list, so keeping the cursor on it by field would have dropped the
  driver at whatever sat at the old index - here, twelve rows down, still off screen. Opening at the top puts
  *the gearbox update* and *the game's control calls* on the first screen with no scrolling.

Nothing else moved: no native, no setting, no binding, no log line. `structKey` already counted `checks_`, so the
rebuild fires on the flip as before.

## 3. Tests

Four assertions in the self-check block of `tests/test_ui.cpp` (1,337 → **1,341**):

- the panel opens at the top of itself - `menu.scroll() == 0 && menu.selected() == 0`;
- the screen it was opened from is not mixed in with it - no *switch manual mode*, *what this build can prove* or
  *hide the gauge* row remains while it is open;
- the first row is *the gearbox update*;
- *the game's control calls* and *accelerator* are both inside the first `kVisibleRows` and both have a box with
  `y >= 0` - the two rows the field question in task #62 needs, reachable without scrolling.

Three mutants in `build\_mut18.py`, each killed:

| id | puts back | failing |
|----|-----------|---------|
| U1 | the panel appended under the section's rows, so nothing of it is drawn | 15 |
| U2 | the cursor left on the row that is no longer in the list | 1 |
| U3 | twelve blank rows ahead of the evidence, pushing the two decisive ones past the first screen | 2 |

## 4. What the driver will see

Open the menu with **View** (pad) or **F7** (keyboard) - there is no mouse anywhere in it. On the dashboard, move to
*what this build can prove* and press **A**. The screen is now the evidence, top to bottom:

1. *the gearbox update* - `being held, and read`;
2. *the game's control calls* - **`answering`** or `not available in this build`;
3. the five controls - *accelerator*, *brake*, *handbrake*, *shift up*, *shift down* - each `not asked yet`, with a
   **find it** row under every one nobody has named;
4. *which car you are in*, then the four button routes (*kept from the game*, *kept as their key*, *kept by their own
   game action*, *still the game's*), then *the clutch*, *the pedal reaching the wheels*, *cutting the engine*.

**B** closes the panel and returns to the dashboard.

## 5. What is still open

- **Task #62**, unchanged and now reachable: read row 2, then run the accelerator probe. `answering` plus a named
  control means `PAD::IS_CONTROL_PRESSED` is alive and the fourteen RAGE-prefixed pad names are the thing to widen;
  `not available in this build`, or a probe that ends `not answered for`, closes the control-id route on this build
  and no amount of widening the pool will help.
- The gearbox finder stuck at score 25 on the driver's car, `revs spread 0.00 over 0 samples` - *the revs have not
  been measured* - for about a hundred seconds. Not started; the self-check screen's *which car you are in* row and
  *find my car* are where that will be read next.
- The older pending items (#34, #39, #41, #46, #47, #54) are untouched by this batch.