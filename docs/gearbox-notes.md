# Gearbox notes

What LSW believes about the gearbox struct, where each belief came from, and how it is checked.
The values live in one file - [src/lsw_game.h](../src/lsw_game.h) - and nothing else in the project
is allowed to contain a magic offset.

## Provenance

Two sources, and they are not the same kind of thing:

- **Manual-6's reverse engineering** (`SPEC.md` in that project), cross-checked against ViceHook's
  `natives.h`. This is where the RVA, the field offsets and the drive-state enum come from. It is a
  claim about a specific binary.
- **What the mod observes at run time.** Whether the bytes at that RVA are the function, whether a
  candidate object behaves like a gearbox, whether the game honours a field it was written, who
  drives a car. These are answered by the code, on the machine, and the answers are counted.

Anything in the first category can be wrong on another build. Anything in the second is only claimed
after it has been seen, which is why several features have a "proven" flag instead of being on by
default.

## The function

```
UPDATE_RVA   0x5199c60          (preferred base 0x140000000)
prologue     41 57 41 56 41 55 41 54      push r15; r14; r13; r12
signature    (rcx = gearbox, xmm1 = throttle 0..1, xmm2 = idle rad/s,
              xmm3 = top rad/s, stack = engine speed rad/s)
```

Runs once per physics step, for every simulated vehicle that has gears. The floats start at `xmm1`
because each of the four argument slots owns one integer register *and* one SSE register: the
gearbox pointer takes slot one, so the throttle lands in `xmm1` and the fourth float falls off the
register file onto the stack.

That calling convention is not taken on faith. `tests\test_bridge.cpp` assembles a function of that
exact shape, with that exact prologue, in executable memory, hooks it, and reads back what the
detour saw - `hook::savedXmm(r, 1..3)` and `hook::stackArgF32(r, 0)`. If the offsets in `lsw_hook`
were wrong, that test fails, and it fails the same way whether or not a game is installed.

`install()` refuses, changing nothing, unless `EXPECTED_PE_TIMESTAMP` (1794606036) matches the image
*and* the eight prologue bytes match. A newer build gets a message, not a crash.

## The fields

All offsets are from the start of the gearbox object; `kObjectBytes = 0x100` is how far LSW reaches.

| Offset | Name | Type | Used for |
| --- | --- | --- | --- |
| `0x08` | `F_HANDLING` | ptr | which handling profile this box belongs to |
| `0x28` | `F_RATIOS` | ptr -> f32[] | the gear ratios, read guarded, never from the detour |
| `0x50` | `F_DRIVE_STATE` | i32 | how engine torque reaches the wheels, see below |
| `0x58` | `F_CLUTCH_NOW` | f32 | the clutch the game itself reads - and the analog slip path |
| `0x60` | `F_CLUTCH_TARGET` | f32 | where that value is heading - pressed as one of the unblock questions, pressed by the driver's own pedal during a change, and put back afterwards |
| `0x6c` | `F_NO_TORQUE` | u8 | honoured by drive states 1 and 2: all or nothing |
| `0x70` | `F_SHIFT_TIMER` | f32 | the countdown a change runs on: started, or ended, as the first two unblock questions |
| `0xc4` | `F_ENGAGED` | i32 | the gear the car is in |
| `0xcc` | `F_WANTED` | i32 | the gear the game is shifting to |
| `0xd4` | `F_GEAR_COUNT` | i32 | reverse and forward indices together |
| `0xd8` | `F_HIGHEST` | i32 | the highest gear the update will allow |
| `0xdc` | `F_LOWEST` | i32 | the lowest |
| `0xe0` | `F_LIMIT_GEAR` | i32 | the game's own speed limiter - opened to the top of the pin when it sits under it, and never closed below the number the box came in with, since a limiter under the range is a gear that can be ordered and never taken |
| `0xe4` | `F_REVERSE` | i32 | -1 when the car has none |
| `0xe8` | `F_FIRST` | i32 | the first forward index |

Handling data, reached only through the guarded deep read: `H_RATIO_TABLE 0xb8` (ptr),
`H_RATIO_COUNT 0xc0` (u16), `H_FLAGS 0xf0`, and `E_GEARLESS_FLAG 0xf5`, which marks a drivetrain that
is routed away from `UPDATE` altogether - an EV. Note the honesty: that last one is recorded because
it is known, and **no code path reads it**. A gearless car needs no special case. It never passes
through the hook, so the finder never gets a sighting, nothing is aimed at, and no order is issued -
and because `driving` requires a gearbox that was actually read that frame, the gauge says it is not
driving rather than showing the fallback profile's gears as if they belonged to something.

## The mechanism

The update clamps `F_WANTED` into `[F_LOWEST, F_HIGHEST]` before it shifts. So:

- **holding both limits on one gear** makes the car drive only when told, and is the whole of gear
  selection. Neutral is both limits on the reverse-or-first index; reverse is the reverse index.
- **`F_DRIVE_STATE`** decides what the engine is allowed to do for this update:

  | value | meaning |
  | --- | --- |
  | 0 | all of the torque reaches the wheels |
  | 1, 2 | all of it unless `F_NO_TORQUE` is set - the binary clutch, and the tier LSW can hold |
  | 3 | none - the game's own in-shift state, so the revs come up freely |
  | 4 | torque multiplied by `F_CLUTCH_NOW` - the real slip path |

- The order does **not** live only as long as the update. The gears go in on entry; the torque gate is
  written again on the diverted return and *left there*, because the code that carries engine torque to
  the wheels runs after the update, on whatever the box holds at that point. A gate that lasted one call
  was a pedal that did nothing on any build that works its own clutch out inside the update. So each
  update begins by handing the game its own gate back - its shift logic gets to run on what it believes -
  and ends with LSW's. Whether the game leaves it or overwrites it mid-call is counted both ways
  (`gate kept / fought`) rather than assumed. All of it goes back to the game when LSW lets go: manual
  mode off, another car aimed at, or the plugin unloaded.

## Countdown ownership

A held pin must preserve `F_SHIFT_TIMER` between physics updates. Batch 23 restored the first-pin timer
through `gbx::putClutch` at every entry, erasing a started countdown or repeatedly restarting an original
nonzero one. The live log showed `engaged 0 / wanted 1`, four failed questions and a later stalled mid-shift.
Batch 24 restores only clutch/gate fields during ordinary held updates; the original timer is restored only
when the hold ends. No production path writes `F_ENGAGED` directly.

A timer question is applied once per timer/target phase, even if several physics updates read the same order
or another script frame republishes it. A negative timer, another timer value or another wanted gear rearms
that phase. An unconsumed injected timer remains identifiable after its pulse ends, so it cannot masquerade
as game-owned progress and impose another busy wait. A queued gear tap does not expire while waiting for the
game's existing countdown. Stall decisions require the requested gear to be physically engaged; a failed
request can therefore finish the bounded handshake instead of resetting it through an artificial stall.

`makeCountdownFn` supplies the measured prologue and calling convention, then tail-calls a host gearbox
which takes multiple updates to consume 0.12 seconds. Its 1/120-second tick is a test model, not a claim of
exact GTA VI countdown code. Tests reproduce six pre-fix bridge failures and two pre-fix pending-stall
failures. Integration covers every motorcycle gear upward and downward, with and without a commanded
clutch press, at one and four physics updates per script poll. Manual off, interrupted countdowns, re-aim,
original nonzero timers and unconsumed kicks have restoration checks. These host results do not prove that
the installed build shifts correctly in live GTA VI; successful live shifts are still a release requirement.

## What one update is allowed to say

An update is the only thing the bridge knows about a box, and batch 14 had to make its three claims narrower,
because in their earlier form all three were being read as facts about the car when they were facts about LSW's
own writes.

**A box pointed at is not a box read.** `latest()` withholds the snapshot until an update of *this* aim has gone
through (`hits` advanced since `aimHits`), so the fields a box was left holding - LSW's own pin from before the
gap - cannot answer for it. Aiming is not reading. Without the gate, the frame a lapse's car is pointed at again is
a frame LSW orders the gear the car was in when watching stopped, which on a box that shifted meanwhile is a gear
that no longer exists.

**The silence clock belongs to the aim.** `aim()` sets `lastHit = poll` as it points, so `sinceSeen()` counts this
box's own unanswered polls instead of inheriting the previous one's. Inherited, a box taken up again after a long
gap and then missing one poll is declared gone on the frame it came back, and the plate flaps between aims on a car
that was only slow.

**A change in progress is what the box's countdown says, not what its gears say.** `snap.shifting` is derived from
`F_SHIFT_TIMER` read at the end of an update, excluding a still-unconsumed injected value. `s.wroteTimer`
remembers that injected value across held updates until the game changes it; ending the pulse does not prove
that the game has taken it. The pair `F_ENGAGED != F_WANTED` was the old
derivation, and it is not a claim about the transmission: LSW's order goes in on the way and is restored on the way
out, so between updates that pair disagrees for exactly as long as a box ignores an order. Believing it was
believing a countdown that had never begun, and the cost was one patience per change - the wait the driver reported
as `it just sits there until i drive for like 30 secs`. In the rig the first change of a ride went from **182 frames
to 106** against a `shift_patience` of 89, and a change after a lapse from 179 to **13**.

The same rule has a second half, and it is the reason the field is compared rather than merely read: a countdown LSW
started that the box has not consumed is not a change the box is running. `(..., needsKick)` boxes bail while the
timer holds nought and leave LSW's number standing, and a mod that believes its own leftover waits a patience on
nothing. Both halves are held by `test_bridge` on a build that never writes the field at all, which is the only way
to show the difference between the two numbers that can be in it.

## `plausible()`

The finder cannot ask the game which object is a gearbox, so the shape of the numbers decides, and
the bar is deliberately high ([src/lsw_gbx.cpp](../src/lsw_gbx.cpp), `plausible`): gear count in
`1..8`, `first` inside it, reverse below it, engaged and wanted inside it, `lowest <= highest`, drive
state in `0..4`, a shift timer that is a plausible duration, a clutch in `0..1`, and a handling
pointer that is not zero. One failed check and the object is not written to, however much the pedal
evidence agrees.

This is also the safety net for a mod that has rewritten the struct under LSW: the day the numbers
stop making sense, the orders stop and the gauge goes quiet.

## What has been *seen* rather than read

| Claim | How it is checked | Counter |
| --- | --- | --- |
| the hook is on the right function | PE stamp + prologue bytes, before installing | `bridge::info().installed` |
| this gearbox is the player's | throttle argument tracks the driver's own pedal, revs agree on one `finalDrive/tyreRadius` constant | `find::Evidence::score` |
| the update actually ran for our box | a sighting arrived since the last poll | `updates`, `sinceSeen()` |
| the pin took | the car slows when a gear above its speed is held | the verification screen's proof |
| `F_CLUTCH_NOW` is ours to use | it survives two updates unmolested | `clutchKept` / `clutchOverruled` |
| the game's fields came back | the bytes at the entry are the ones saved | `restores` vs `applied` |
| the engine really stalled | the crankshaft fell through the revs and stayed down for 1.2 s | `killsHeld`, `cranksHeld` |
| who drives a car | `GET_DRIVER_OF_VEHICLE` names the player's ped, twice, for the same pair of cells | `Scene::tried()` |
| a box is being driven on an answer it gave | the rung that unblocked the first change goes out with the next order and the gear lands inside one patience, with no stuck note anywhere | `Live::standing` |
| a box that stopped answering is still the player's car | the seat is answered for by `GET_DRIVER_OF_VEHICLE` and survives `kGoneSeconds` of silence, so the aim is dropped and nothing else is | the `the box went quiet` line, and `lapses_` in it |
| a change is running | the countdown field read after the update holds a number this frame's order did not write | the snapshot's `shifting`, from `midShift` |
| a press did not outlive the asking | the target read back at the end of the frame the order stopped pressing is the box's own number | `presses` / `lifts` |
| a change was driven by the order, not by a question a patience later | the frame `presses` rises is at or before the frame the box reports the gear meshed | `test_loop` rigK, `pressAt <= landedAt` |
| a box that has gone quiet is not still the car's for ever | the finder is pruned on frames with no sightings too, so its clock is wall time and a silent candidate turns stale | the `2 lapses` in the waiting line, against a ride that never re-aims |

Two of these deserve emphasis. `clutchKept` and `clutchOverruled` are the only reason LSW is allowed
to say it has an analog clutch, and they are counted **per gearbox**: aim at a different car and the
baseline moves with it, because the bridge's counters belong to the process and one car's evidence is
not another car's.

The third is `F_LIMIT_GEAR` (`0xe0`), and it deserves emphasis for being the least certain of the four. LSW opens it
to the top of its own pin on the way into the gearbox update, on the reading that a box pinned to `0..1` whose
limiter still says 0 can be told second gear and never be allowed into it. **Opening is all it does**: if the number
the box came in with is higher than the pin's top, that number is written instead, which is the same as leaving it
alone. A session where the range and the gate were both being honoured, and where cars stopped shifting after one
change while a motorcycle kept managing them, is what removed the other direction - a pin writing its top over a
speed-derived ceiling once per update is a ceiling that follows the pin, and nothing in this repository has ever
shown the clamp being needed.

Neither the field nor the game's use of it is proven. It is now printed on the heartbeat, on the `this gearbox takes
the gear it is sent once` line and on the give-up line, always as a pair (`limiter 4, the game's own 1`) so a session
can tell LSW's write apart from the game's. A real car has since produced three unblock lines with `limiter 1` while
pinned to `0..1`, which shows the field following the pin but not that the game read it. It is not re-asserted from
the return either way: writing over a game-side safety once per update is a change no surviving evidence has asked
for, and a held box no longer has its pin-start number handed back each frame for the same reason - see
`releaseHold`, which is where the box's own ceiling comes back when the pin ends.

`F_CLUTCH_TARGET` (`0x60`) earned its release rule from the shape of that field rather than from a session: the
mod now presses it as a *standing* arrangement on every change once a box has answered the rung that carries one,
and a held pin never hands the box its numbers back - that is what the pin is for. So the only thing that ends a
press is the mod noticing it stopped asking and writing that single field back by hand. `gbx::putTarget` exists and
nothing else on the return path does, so the limits stay pinned while the clutch is let out. Which real box needs the
press at all is still unobserved; the two rigs that prove the rule are host rigs, and `clutch pressed N / lifted M`
on the heartbeat line is what a session can check it against.

The press stopped belonging to the questions alone. A driver holding the pedal down was, in the game's terms, saying
nothing at all: the field stayed where the game left it, and a box asked to change while it believes its own clutch
is engaged does not change - which is what the bogging rides looked like, `clutch pressed 0 / lifted 0` over
thousands of updates while the gauge showed a pedal on the floor. So a pedal past `bite_point` (sensitivity shaped,
the same number the torque model reads) sets `cmd.pressClutch` on its own right, and `orderFor` writes `0.0f` into
this field for that frame. What makes that a foot rather than a stuck control is that it is a frame's worth of a
decision: lift the pedal and the box's own number goes back, LSW gives up on a box (`unconfirmed_`) and the writes
stop, getting out stops them, and `gbx::putClutch` still restores the target after an update that overwrote it. §2.

## What meshes a box (batch 25)

The live log of a full ride settled the oldest open question in this file: an order that fits inside the window the
box already allows is *recorded and nothing more*. `wanted` took the number, `engaged` never moved, and every shift
the gauge cheered through that window was the game's own controller arriving at its own choice - which is exactly
why working rides turned to permanent "asking the gearbox" the moment the game stopped wanting the gear the driver
wanted. The gearbox that answers takes a different question: both limits closed on the gear, for the length of one
update, handed back its own range at that update's return. The end-of-update clamp is the whole mechanism - the box
shifts because the window it just lost said so, and the countdown the ask starts belongs to the game from there.

Three disciplines follow from it, and the tests guard all three. The return of an ask restores the two limits and
nothing else: `F_WANTED` is the point of the ask and the countdown is the game's answer to it, so taking either
back mid-flight is how a shift under way gets told to go the other way. The ask stays marked on the order, and the
pin-keeping statistics are silent through it - judging the game for not holding a number it was handed back would
call every ask a fight. And the end of a hold hands back the gear the box is *standing in* (`F_ENGAGED`, the one
field LSW never writes) rather than a remembered `F_WANTED`: a rig caught the old rule resurrecting an order the
game had moved past, and an ask's leftover in that field is not the game's intention.

The host rigs now model both personalities: the plain stub that meshes anything it is told (all the older doctrine
was written against it), and `onlyClosed`, the box from this log - records through an open window, meshes only under
a closed one. Rig T drives the second one end to end; deleting the ask fails its checks, which is the point.

## What a box needs after it is asked (batch 26)

Batch 25's ask reached the live box - and then had to watch it stall. The log reads `asking the gearbox - asked 1,
in 0 wanting 1, allowed 1..1` followed by heartbeats that stay `in 0 wanting 1, mid-shift` for seconds: the game's
own clamp took the number and its own update began its own countdown, which is more than any order ever got, and
the countdown never ran out. The reason is in the reference's own account of how a shift finishes: the game drives
it through drive states 3 and 4 - its cut, its clutch fields - and the reference touches none of them, saving and
restoring two limit integers for the length of one update and leaving the torque path entirely the game's.

LSW did not leave it alone. A hold restores the box's gate numbers (`F_DRIVE_STATE`, `F_NO_TORQUE`,
`F_CLUTCH_NOW`, `F_CLUTCH_TARGET` from `holdOrig`) at every held entry and re-asserts the order's gate at every
return - true for standing pins, where the point of the mod is to hold the drivetrain, and fatal across an
outstanding ask, where every one of those writes is the game's shift sequence seen as never having started. The
box obliges: it restarts its countdown every update, forever mid-shift, never meshed.

So the ask became quiet. An ask frame carries limits, the limiter's widening, a ladder kick and the pedal's press -
those two because boxes that need them never start a countdown to overwrite - and no `wanted`, no drive state, no
clutch float. The bridge skips the entry restore while the ask sequence runs, hands back the window and nothing
else at the return, and defers a press-lift's write (still counting it) past an ask frame. The first ask frame
still hands the box its own numbers: its sequence has not started yet. The heartbeat now prints what the game left
at the end of its own update - `the game left drive state N cut N clutch X.XX` - because this is a mechanism that
must be seen surviving on a real box, not only on the rig that models it, and the seventh fake personality does
model it exactly: a countdown that advances only while the box finds its own torque-path numbers where it left
them, and counts every overwrite as a restart that must never accumulate. Rig U passes on the quiet ask and fails
ten checks the moment the stomping is restored.

## What is kept about a box

`cfg::saveBox` writes one section per vehicle - `[vehicle_<n>]`, where `n` is the game's model hash once it has been
proven and LSW's own gearbox signature until then - holding `gears`, `first`, `reverse`, `top`, `ratio_0...` and,
from batch 13 on, `ask`.

`ask` is the rung of the four-question ladder this transmission took its gear on: `0` a shift countdown started,
`1` a stalled one ended, `2` and `3` both again with `F_CLUTCH_TARGET` pressed. It is written the frame the box
answers, not whenever the profile is otherwise saved, and `cfg::readBox` hands it back as `SavedBox::ask`, `-1`
when the file has none. `Loop::seedFromProfile` puts it into the sim once per vehicle before the first order of the
ride goes out, and `Sim::seedAnswer` is the only place it is applied.

Four things bound it, because a file is a weaker claim than a ride:

- the lookup happens once per car and only while somebody is sitting in it - an answer seeded into an empty car is
  dropped the frame the driver is back, and while the model hash has not arrived yet the lookup is retried;
- a ride that measures its own answer keeps it - `seedAnswer` refuses to cover a `standing_` sim, so a file can
  never outrank what this car just did;
- only a rung in `0..3` seeds anything, since the ini is free-form text and a stray number is not evidence about a
  transmission;
- an answer is written, never *un*-written: a box remembered on a ride that had nothing to ask keeps the answer an
  earlier ride found.

*Forget a car* removes the section, `ask` with it, which is the documented way for a driver to say the file is
wrong. Throwing the manual-mode switch does something narrower and different: it clears this ride's answer and the
lookup stays closed for the car, so the box is asked from its first question - and the next time it is sat in, the
profile is read again. One exception, from batch 14: the switch does not spend the answer while the box is the thing
that is missing. Toggling manual mode off and on during a lapse keeps the rung this car answered, because the ride
that measured it has not ended; wiping it there is a second reset stacked on the first, and the driver sees it as a
car that took longer to come back.

**Nothing on disk is written by a lapse.** What batch 14 keeps is in memory: a box that stops answering while the
seat is still answered for has its *aim* dropped and its car kept - the gear the plate is showing, the rung this box
answered, the verdict, the state of the pedal - and the game drives its transmission in the meantime, so no field is
left held by a plugin that cannot see it (§2). Coming back onto that pointer goes straight to it, without the finder
being consulted, and lasts `kLapseWait` (3 s) of silence before the car is treated as gone and the search restarts.

## What a frame, rather than an update, is allowed to say

Batch 14 narrowed what *one gearbox update* may be read as. Batch 15 narrowed what one frame of the loop may, because
three of the facts the ride is built on are not answers from the box at all - they are inferences from how long it has
been since anything answered, and all three of those were measured in the wrong unit.

**Silence is in seconds, and only the bridge counts polls.** `kGoneSeconds` (0.6) is when the aim is let go,
`kWreckSeconds` (0.4) is when a quiet box may count as an unloaded car, `kLapseWait` (3.0) is when the car is. A poll
is the script fiber's beat - 28 to 31 a second as this build measures it - so the old four-poll limit was ~0.13 s,
which is shorter than the drift between the fiber and the physics step: a box that missed a frame or two was dead, and
the field log has a motorcycle's gearbox chosen **161.7 s** after the driver got in and given up on **1.3 s** later.
`silentSec_` grows on a frame in which `bridge::sinceSeen()` grew and resets on one in which it did not, so the loop
never has to know how often the game runs. It also no longer keeps its own copy of "this is a new aim": `aim()` owns
that reset, and a second copy of a rule someone else enforces is a rule that gets tested without being load-bearing.

**The finder's clock is wall time or it is nothing.** `Evidence::stale` is `clock_ - lastSeen > 1.0f`, and `clock_` is
whatever the loop hands `prune()`. When `prune()` was called only on frames that had sightings, a quiet road froze that
clock: the dead box stayed fresh, `decide()` returned it, the loop aimed at it, dropped it 0.13 s later and aimed at it
again - forever, with the plate holding the last reading and the log counting `5 lapses` in ten seconds. Pruning every
frame is the whole fix, and it is why the rig now mutes the street as well as the player's box: with any box still
answering, the cycle is not obvious.

**A lapse does not spend the proof.** The box this ride has been driving is exempt from the prune while the driver is
in the car (`finder_.keep(rideBox_)`, cleared on getting out, changing cars, or losing the car), because choosing a
gearbox took 161.7 s in the field and the pedal evidence behind it is not re-derivable in a second. Exemption is from
*forgetting*, never from *being stale*: while nobody answers it the box cannot be decided on, so this is what makes
coming back cheap, not what makes an aim safe.

**The plate prints what it is standing on.** `reading = drivingNow_ || dropped_ != 0` gates the gear, revs, clutch,
grip, slip and the stall/dump/stand marks. Through a lapse they stay - that was batch 14's fix, and a dash there read
to the driver as manual mode switching itself off. Past it, `finding the gearbox`. What made this necessary is that
`2125 rpm` held for three minutes and `the game has stopped telling me anything` look identical, and only one of them
is a bug the driver can do anything about.

**A verdict is about one order, and one frame may not stretch it.** Batch 16 narrowed the same thing from the other
side: `unconfirmed_` is written when four questions on one gear go unanswered, and the build was reading it as a claim
about the *gearbox* that outlived the order. A live ride gave one up at 13:20:46 (`asked 2, it is in 5 wanting 2`) and
the same box took the same gear 58 s later, the moment the switch was thrown - `in 2 wanting 2` - which is the report
`it says gearbox not answering then goes gearbox unlocked and works great after that`. So the press path in
`src/lsw_sim.cpp` clears `unconfirmed_` and nothing else: the driver's next gear press is the same question asked a
second time and gets the ladder back, from rung 0.

What a frame may *not* say about a handed-back box follows from that. It may not say the box is broken - it says one
order went unanswered. It may not clear `standing_` or `prefer_`, because those are the rung this box answered with and
they are the fast route back; the switch-off path clears six fields and the press path clears one, and the difference is
that the switch is a driver asking for a fresh experiment while a gear press is a driver asking the same question again.
And it may not repeat the verdict every frame: `unconfLogged_` in the loop resets on `!cmd.unconfirmed`, so a retry that
fails again writes the line a second time rather than going quiet, which is the only way a driver can tell a second
failure from the first one still being true.

**The waiting line names the measurement that is short.** `find::slowGate(best, second, out, cap)` is pure so the
claim can be unit tested, and its order is the order the evidence is earned in: anything to measure, the best candidate
still being seen, the pedal sampled at all, the pedal lifted off wide enough to prove it, the pedal agreeing with the
driver, the score short with the revs unmeasured or too spread, and only the margin left. `kDemandMove` (0.4) and
`kMinSamples` (6) live in `src/lsw_find.h` rather than in the .cpp's anonymous namespace because the gate and `scoreOf`
have to quote the same numbers - a gate that says "6 more samples" while the score tests `>= 7` is a lie in two places.
The gate takes the runner-up's score because the margin is the one rule that needs a second car to fail, and the
stale branch exists because a box the game has stopped simulating scores 70 with a proved pedal and still gets decided
against: reporting `the 25 lead over the runner-up` for it is naming the wrong gate.

## If a future build moves something

Only `lsw_game.h` needs editing, plus re-verifying the prologue. The rest of the project reads the
names. That separation is the reason a leaked console build and a hypothetical PC build can share
every line of simulation, input, interface and configuration.
