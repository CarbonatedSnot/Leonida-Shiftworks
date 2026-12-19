# Handoff — a control that answered in both input groups is one control (batch 19)

Written 2026-12-17, straight after batch 18. Code-complete, test-green, **deployed** to
`F:\VODKA\mods\ShiftWorks.asi` (17:04, md5 `45db3222898f46e85eced3cd99a1c3ca`, 381,440 bytes, byte-identical to
`build\ShiftWorks.asi` by `cmp`). Nine host suites, **1,355 assertions**, all passing (`build\_all19.out`), plus a
four-mutant pass (`build\_mut19.py`, record in `build\_mut19.out`: V1-V4 - **all caught**). No binary of batch 18
was kept aside; it was superseded two hours later in the same session.

## 1. The field run answered batch 17's question, and the answer was good

`ViceHook.log`, 16:42-16:47, on the batch-18 build:

```
[16:45:20.114] LSW: brake: 2 controls moved together, so LSW will not pick one
[16:45:25.490] LSW: brake: 2 controls moved together, so LSW will not pick one
[16:45:31.473] LSW: accelerator: 2 controls moved together, so LSW will not pick one
[16:45:36.851] LSW: accelerator: 2 controls moved together, so LSW will not pick one
[16:45:41.376] LSW: brake: 2 controls moved together, so LSW will not pick one
```

Those lines are the decisive result task #62 was waiting for. `PAD::IS_CONTROL_PRESSED` **does** answer on this
build: the game reported candidate controls moving when the driver got at the throttle and the brake. So of the two
causes batch 17 left open, **(b) "the read is dead" is dead** - and the blocker is LSW's own rule.

## 2. The defect: winners were counted by candidate, not by control

`Controls::begin` (`src/lsw_nat.cpp`) puts every candidate name into **both** input groups, because which group an
action lives in is not documented. So one correct name is two candidates with the same id, and a game that answers a
control without regard to the group it was asked in answers to both. `decide` counted candidate *slots*:

```cpp
} else if (h == best && h > 0) {
    ++winners;
}
```

Two slots, one control - and `winners > 1` refused it. That is why the count was **always exactly 2**, for the
accelerator three times over and the brake, never 1 and never 3. The same counting lives in `PadActions::decide`,
where a tie was indistinguishable from nothing answering: `win` stayed at its default and the button was given up
on with `no game control answers for lb`, which is the line batch 17's field run produced.

## 3. What changed

- **`src/lsw_nat.cpp`, the tally** (new, in the file's anonymous namespace): `Tally` reports the best hit count,
  how many **different control ids** reached it, and the first candidate carrying one. `tallyOf` is used by both
  `Controls::decide` and `PadActions::decide`. A name answered in both groups is now one control proved, taken in
  the lower group where it was first answered. A tie between two **different ids** is still refused - that rule is
  batch 17's P2 and is not touched.
- **A dispute is named** (`Controls::decide`): `LSW: accelerator: 2 controls moved together, so LSW will not pick
  one - NAME in group N, NAME in group N`. Before this the line said only that something was ambiguous, which is
  why the field run could not be read any further.
- **A probe that answered nothing is written to the log** (`Controls::decide`): `LSW: brake: released - none of the
  names LSW tried answered`. It was kept for the screen alone, which is why the driver's shift-up probe left no
  trace at all and could not be told apart from one that never ran.
- **`PadActions::decide`** keeps the slot cleared on a dispute but says what happened: two different controls
  answering for one button is not "none of the names LSW tried answered", and writing the second over the first
  would be a sentence LSW cannot stand behind.
- **`src/lsw_ui.cpp`, `Menu::step`**: closing the self-check panel while a question is open says so, because
  **B** is the pad's shift-up button *and* the menu's back - one press answers the question and closes the panel,
  and the driver otherwise has no way to know the answer is still coming.

## 4. Tests

Fourteen assertions added (1,341 → **1,355**), all passing:

- `tests/test_nat.cpp` - a name answering in both input groups is found, with the lower group, and no dispute is
  reported about it; a round nothing answered for is written to the log; a genuine dispute names both controls; a
  pad button whose control answered in both groups is proved by two presses and is **not** given up on.
- `tests/test_ui.cpp` - closing the panel while a question is open says the question is still open. The rig hands
  in a stand-in read that answers nothing, because a question can only be open where the game can be asked.

Four mutants, each killed: **V1** winners counted by candidate again (5 failing), **V2** the dispute unnamed
(1), **V3** the timeout verdict unwritten (1), **V4** the panel closes silently (1).

## 5. What the driver does next, and one limit worth knowing

The pedals need nothing but driving: with the menu closed and the car moving, the automatic pass arms the
accelerator and then the brake (`Controls::nextAuto`, two rounds each), and the log should now carry
`LSW: accelerator = "..." (0x........, group N)` instead of *moved together*. The self-check panel's **find it**
rows do the same thing on demand.

**Shift up, shift down and the handbrake are different**, and this batch did not change that. `Loop::probeActive`
(`src/lsw_loop.cpp:873-885`) counts the action only when *LSW's own binding* for it is what the driver presses, and
with manual mode on the layer keeps A, B and the d-pad away from the game - so the game never sees the press and no
candidate can answer. To name those three: turn manual mode **off** (L3), open the panel, press **find it** under
the control, and hold the button - and it will only be named if the game's own binding for that action is on the
same button. If it is not, the log now says so in as many words rather than leaving the row stuck on
*not asked yet*.

Still open from before: task #62's remaining half (whether a bound pad button's own game action can be learned at
all - the fourteen-name pool is the thing to widen if the pedals name and **lb** does not), the gearbox finder
stuck at score 25 with `revs spread 0.00 over 0 samples`, and #34, #39, #41, #46, #47, #54.