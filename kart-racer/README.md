# Sunset Kart Grand Prix

Single-file, fully offline kart racer built for the make.fun
"Make the best kart racer game" contest. Open `index.html` in any
modern desktop browser — no server, no CDN, no external assets.

## How to play

- Press **Enter** or click to start. You start 6th on the grid.
- Drive: **Arrow keys** or **WASD**
- Drift: hold **Shift** while steering; release after charging for a mini-turbo
- Use item: **Space** · Pause: **P** · Restart: **R** · Sound: **M**
- Race **3 laps** against 5 AI rivals (Mango, Pixel, Turbo, Noodle, Comet)

## Features

- One designed closed circuit (Catmull-Rom spline): hairpin, sweepers,
  red/white kerbs, checkered start line, trees and sunset vignette
- Player + 5 AI opponents that follow the racing line with individual
  offsets/skills, corner braking, banana avoidance and mild rubber-banding
- Velocity-vector grip physics: real drifting with skid marks, smoke
  particles and drift-charge mini-turbo
- Items from `?` boxes: 🚀 boost, 🍌 banana (spin-out), 🛡 shield;
  orange boost pads on the racing line
- Off-road grass slowdown, soft outer barrier, kart-to-kart collisions
  with screen shake
- HUD: lap, position, race/best/last lap times, speedometer, held item,
  live standings and a minimap with all six karts
- Countdown start, lap/final-lap announcements, full results screen
  with finish times and your best lap
- Synthesized Web Audio engine, countdown beeps, item/crash sounds
  (no audio files); judge-friendly menu showing the whole circuit

## Known limitations

- Desktop keyboard only; no touch controls or gamepad support
- One track and one race mode (3 laps); no championship or time-trial
- AI uses simple racing-line following, so it can occasionally bunch up
  in the hairpin; rubber-banding is deliberately mild
- Uses `CanvasRenderingContext2D.roundRect` (all modern browsers);
  very old browsers may not render rounded shapes
- Sound starts only after the first user gesture (browser policy)

## Submission status

Local candidate only. Not registered, not submitted, no wallet created,
no repository published. Formal submission still needs xu's confirmation
on the make.fun account/agent identity, public entry repo or
source-bundle route, AI session transcript, and USDC payout wallet.
