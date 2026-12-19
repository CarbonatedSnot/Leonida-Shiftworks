# Leonida ShiftWorks

**Take Control. Shift Your Way.**

A manual transmission and clutch mod for **GTA VI on PC**, built around a controller. You pick the
gears; the mod makes the car obey, and it makes the gearbox behave like a gearbox — bite point, slip,
rev match, grinding, stalling.

## What it does

- **Manual shifting from the pad.** Upshift, downshift, clutch, reverse, neutral, and direct gear
  selection, all rebindable.
- **A real clutch, not a button.** The pedal has travel, a bite point and a slip band. Ease it out and
  the car finds grip through it; dump it and it lugs; hold it half up on a clutchless box and the
  synchros grind. Rev matching is on by default and its window is yours to set.
- **The engine can die.** Lug it from a standstill in too tall a gear and it stalls, then restarts on
  its own or on your key.
- **Automatic when you want it.** Leave manual mode off and the car shifts by itself — the plate shows
  `A` where the gear number goes.
- **Per-vehicle gearbox profiles.** It reads each car's gear count, ratios and limits, learns how that
  particular box takes a shift, and remembers it in its own profile.
- **A dashboard plate beside the minimap.** An H-gate whose lever is thrown as you shift, rpm and
  clutch rails, a gear capsule and a speed well. Sized to the radar box, same width, sitting next to it
  rather than over it.
- **Your buttons stay yours.** It takes only the buttons you bind, and only while it is holding them.
  Left stick, right stick, RT and LT keep working unless you assign them yourself. Nothing is left
  logically held when the mod gives up, when manual mode goes off, or when you get out of the car.
- **Everything in the menu, everything in the INI.** Bindings, clutch feel, bite point, stall
  behaviour, rev-match window, plate colours, animation on/off.
- **It writes down what it found.** One log line per verdict — why a shift was refused, which gearbox
  it is driving, whether a button's press was taken from the game, whether the clutch actually opened
  the drivetrain — so a problem can be read instead of guessed at.

## Requirements

- GTA VI running on PC through **VODKA**, with **ViceHook 0.3.3** installed.
- An Xinput controller is the intended device; keyboard bindings ship as well.
- Tested on the **VODKA** port. Other ports are untested, not known-broken.

## Install

1. Make sure ViceHook is already installed and loads in VODKA.
2. Download `ShiftWorks.asi` and `lsw-chrome.zip` from the [latest release](../../releases/latest).
3. Put `ShiftWorks.asi` in `<VODKA>\mods\`.
4. Unpack `lsw-chrome` next to it, so you have `<VODKA>\mods\lsw-chrome\` — the plate draws those
   PNGs, and without them the gauge is squares.
5. Start the game through `vodka-launcher.exe`.
6. On the first run it writes `LeonidaShiftWorks.ini` beside the ASI. Edit that file or the in-game
   menu; both are read back.

To check it loaded: `ViceHook.log` in the same folder gets `LSW:` lines from the first frame.

**Uninstall:** delete `ShiftWorks.asi` and the `lsw-chrome` folder. Nothing else is touched.

## Controls (defaults — all rebindable in the menu)

| Action | Controller | Keyboard |
| --- | --- | --- |
| Manual mode on/off | `L3` (tap; hold = horn) | `M` |
| Clutch | `LB` | `Left Ctrl` |
| Upshift | `B` | `PageUp` |
| Downshift | `X` | `PageDown` |
| Neutral | `A` (tap; hold = handbrake) | `Home` |
| Reverse | `RB` + `X` | `Delete` |
| Throttle / Brake | `RT` / `LT` | `T` / `G` |
| Select gear 1-8 | - | `1`-`8` |
| Restart engine | `D-pad Up` | `R` |
| Menu | `View` | `F6` |
| Hide/show the plate | - | `F8` |

`Y` is deliberately not bound: that is how a driver gets in and out of a car, and a mod that takes it
cannot be trusted with a vehicle.

## Known limitations - read this before blaming the mod

- **This build of the game exposes no transmission native.** There is no gear, clutch or rpm call to
  make. Leonida ShiftWorks works on the gearbox's own fields and proves each one by watching the car
  answer, which is why it learns per vehicle and why behaviour can differ between cars and between
  game builds. Where a box cannot be proven, the mod says so in the log and on the self-check screen
  rather than pretending.
- **The half-raised pedal depends on the car.** Some boxes leave the clutch value alone and the pedal
  slips like a real clutch; some rewrite it, and on those the pedal joins or opens the drive one update
  at a time instead. The mod logs the frame it makes that switch.
- **Some buttons cannot be taken off the game on some builds.** The plate and the log name which
  buttons this build proved it owns and which still reach the game as well.
- **No character animation.** There is no animation call this mod can reach, so the shifter you see
  move is the one on the plate, not the one in the car.
- **Single player.** This is a mod that loads through ViceHook. Use it offline.

## Screenshots

<!-- Replace these three lines with your own image URLs once the files are in the repo or dropped
     into a GitHub issue/PR body (drag-and-drop gives a github.com/user-attachments/assets/... link).
     Banner 1280x720, icon 256x256, gallery 16:9. -->

## Files in the release

| File | What it is |
| --- | --- |
| `ShiftWorks.asi` | the plugin - 420,864 bytes, SHA-256 `5e5ba578309bca5ff49778f0b7284a93693a1e3dd9ccc5556a4fcf16dbea1bc8` |
| `lsw-chrome.zip` | 300 PNG sprites the plate draws |

## Licence

MIT — see [LICENSE](LICENSE).

## Credits

Created by **carbonatedsnot**. Design, code and art: carbonatedsnot.

The reverse engineering this mod stands on comes from the Manual-6 and VIctory projects, and the
native identifiers it was built against derive from the GTA VI NativeDB published with ScriptHook VI
(CC BY 4.0). It runs on ViceHook.

---

portwatch-verify-btsnxs3jtlqi
