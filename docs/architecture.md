# Architecture

Every layer here is built so it can be asked a question without the game running. That constraint -
not elegance - is what produced the shape below, because the alternative is a mod whose transmission
logic can only be tested by driving.

## The problem in one paragraph

GTA 6 has no transmission API. The gearbox is a struct the physics step drives, and the only place
its state can be influenced is the update function itself, which runs on the physics thread for
*every simulated vehicle in the world*. So three questions have to be answered before anything can
shift: which of these gearboxes is the player's, what may be written to it and when, and how to put
it back afterwards. Each one gets its own module, because each one fails differently.

## The stack

```
                    the game's physics thread
                            |
                            v
   gearbox update  ---->  lsw_hook (detour)  ---->  original code
        |                        |
        |                        +-- on entry: the game's own values back in, then
        |                        |   F_HIGHEST / F_LOWEST / F_WANTED
        |                        +-- on the diverted return: F_DRIVE_STATE / F_CLUTCH_NOW /
        |                            F_NO_TORQUE left in place, because the wheels are driven
        |                            from the box after the update, not inside it
        v
   lsw_bridge  -------- the only writer, and the only witness
        |  snapshots, counters, the sighting ring
        v
   lsw_gbx     -------- the same bytes read from the script thread
        |
        +-------------- lsw_find   which box is the player's car
        |
   lsw_sim     -------- clutch, engine, shift rules: pure numbers
        ^
        |
   lsw_input   -------- bindings, chords, latches, device switching
        |
   lsw_nat     -------- the natives that do exist (controls, entities, engine on/off)
        |
   lsw_loop    -------- one frame: the order, and the decisions nobody else owns
        |
   lsw_ui      -------- eight screens and a gauge, drawn through an injected painter
        |
   lsw_plugin  -------- DllMain, the script fiber, the SDK adapters
```

`lsw_cfg` sits underneath `lsw_input`, `lsw_sim` and `lsw_ui`: settings in, settings out, plus the
per-vehicle gearbox memory and the binding slots.

## Rules the layers keep

**One writer.** Only `lsw_bridge` touches the gearbox, and only from inside the detour. The script
thread asks for an order (`issue`) and the next update applies it. This is what makes the whole
thing reversible: an order is a value that lapses, so a plugin that stops issuing stops affecting the
car, and `uninstall()` has a single place to restore the game's bytes.

**Nothing is assumed, only checked.** The hook refuses to install unless the PE timestamp matches
*and* the eight prologue bytes at `UPDATE_RVA` are what `lsw_game.h` says they are. Control ids are
hashed from names and kept only when the game answers for them under pressure. The analog clutch
field is used only after the game is caught leaving it alone. Entity handles are accepted only after
`GET_DRIVER_OF_VEHICLE` names the player, twice. A gearbox whose numbers stop making sense is not
driven.

**The physics thread does no work but the writes.** No allocation, no locking, no pointer chasing, no
logging in the detour. Following the ratio-table pointer from inside the update is exactly how a mod
faults a game, so `lsw_bridge` records the values it saw and the deep read happens later, on the
script thread, through a guarded read that can fail harmlessly.

**The model is arithmetic.** `lsw_sim` takes numbers and returns a `Command`. It has no idea a game
exists. Everything that could be wrong about a clutch - bite point, rates, assist, stall thresholds,
rev matching - is a number in `sim::Config`, and every decision it makes is asserted in
`build\test_sim.exe`.

**`orderFor` is the whole policy.** `loop::orderFor(cmd, analogLive)` turns a `Command` into one of
five orders: nothing, a gear pin, an analog slip, a binary all-or-nothing, or a full cut. It is
exposed as a free function precisely so a test can ask "what would you have written" without a car,
a pad or a hook. Note what it does *not* do: clamp. Gear legality comes from `sim::clampGear` and the
box's own `F_HIGHEST`, so a request for a gear that does not exist never reaches an order.

## One frame

`Loop::frame` is the order things happen in, and the comments on it are the specification for the
sequencing:

1. **Poll the driver.** `input::Map::poll` answers for whichever device moved, pad or keyboard.
2. **The overlay goes first**, so a press on a screen is never also a shift. Manual mode toggles on
   the *latch* changing, not the button, which is what lets the dashboard and the driver's switch do
   same thing without counting twice.
3. **Which gearbox, and what the last update read.** `bridge::tick()`, then `watchBox()` feeds
   sightings to the finder; then `bridge::latest()` for the frame's snapshot, with the ratio table
   merged in from the once-per-gearbox deep read.
   Scene changes are handled here, and `ch.left` is the one branch that must not miss anything:
   manual off, controls released, probe cancelled, bindings reset, order silenced, model and engine
   reset. That is §2's promise kept in one place.
4. **The transmission this car has** (`chooseGears`: live read, remembered profile, or fallback
   shape), and the handle offers for the verification screen.
5. **The model.** Pedals keep working with a screen open - the game is still being handed the trigger -
   but an action does not: `si.action = menuOpen ? kNone : io.action`.
6. **The order** for the next update, or silence.
7. **The engine.** `engineOn` is inferred from the crankshaft the update was handed; the kill and the
   crank go through `lsw_nat::Engine`, which only reports a stall the game has actually honoured.
8. **What manual mode may hold back** - and the hold is re-issued every frame, because the game lets a
   disable lapse.
9. **The control-id probes**, one round at a time, and only while no screen is open.
10. **What the game must not see** (`Blocked`), then the gauge's data, then the deferred autosave.

`Loop::draw` runs separately, once per frame, against a `ui::Painter` of four function pointers. The
screens never call the overlay directly; `test_ui.cpp` hands them a recorder and reads back what was
drawn.

## Threading

| Thread | Runs | Touches |
| --- | --- | --- |
| physics | the detour | one gearbox's fields, nothing else |
| script fiber | `Loop::frame`, natives, overlay | the bridge's published snapshot, read-only |
| boot thread | waits 1.5 s, then registers the fiber | nothing |
| unload handler | `stop()` on the script thread | everything, in the order that gives the car back |

The order crosses into the detour as one packed `int64` (`packOrder` / `unpackOrder`: low, high,
wanted, mode, a quantised torque, two flags), and the snapshot crosses back out under a seqlock -
`s.seq` odd while it is being written, even when a reader may take the whole thing. Two threads, one
writer, no lock on the path the game cares about.

## Why `lsw_plugin.cpp` is the only file that knows ViceHook exists

`build-tests.cmd` compiles the same sources without `-DLSW_WITH_VH` and without the SDK, so the
mod's logic never depends on the layer that carries it. The plugin file does four things and nothing
else: it starts a fiber and keeps it waiting, converts `VhPad` and the keyboard handler into
`loop::In`, translate `loop::Blocked` into `blockGameInput`/`blockGameKey`, and swaps the overlay's
`0xRRGGBBAA` for the `0xAARRGGBB` the settings store. If ViceHook changes, only that file changes.
