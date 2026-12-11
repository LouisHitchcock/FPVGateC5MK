# Browser screenshots

These are screenshots and recordings of the actual browser UI.

`dashboard-live.png` is the receiver screenshot supplied by Louis on
19 October 2026, showing firmware `1.2.3-dev+xiaoc5` with a VTX on R2. It is
the only capture from real hardware. Keep it unchanged; the capture script
does not replace it.

All other images use **simulated receiver readings** from
[`multipilot/tools/sim_rssi.mjs`](../../multipilot/tools/sim_rssi.mjs). They
do not demonstrate RF performance or physical USB compatibility. The model is
deterministic and tuned by eye against real captures:

- each quad flies laps of varying length at its own pace, with the odd slow
  lap;
- received power follows distance from the gate, banking and antenna
  orientation, a corner out of sight, and fast multipath (Rician) fading;
- every channel has its own noise floor (about -2 dB, as on a real C5) with
  measurement noise, slow drift and occasional single-sample spikes;
- strong signals leak into adjacent Raceband channels;
- `filt` is processed as on the C5: median of 3, then EMA alpha 0.3;
- the dashboard is fed at the C5's 1.02 ms scan cycle, the lap timer at 1 kHz.

Before capturing, the script runs the browser timer's own detector
(`multipilot/web/laps.js`) over the simulated lap-timer data at Medium
sensitivity and fails unless it finds every simulated pass with no extras.

| File | Shows |
|---|---|
| `dashboard-signals.gif` | 10 s of the live dashboard: eight channels, six quads, spectrum with peak hold, scrolling waterfall |
| `timer-practice.gif` | 12 s of a four-pilot practice session, with laps coming in |
| `connect.png` | Dashboard connection and setup information |
| `dashboard.png` | Desktop dashboard, R2 at the gate and R4 just through |
| `dashboard-mobile.png` | The same dashboard at a 390 px phone viewport |
| `timer-mobile.png` | Lap timer setup with its RSSI graph closed by default |
| `timer-rssi-mobile.png` | The expanded RSSI graph, custom entry/exit fields and draggable touch handles |
| `timer-desktop.png` | Desktop setup, with four pilots beside session settings |
| `timer-rssi-desktop.png` | Full-page desktop tuning with graphs in two columns |
| `timer-race-desktop.png` | Four live pilot clocks in a two-column desktop layout |
| `timer-results-desktop.png` | Desktop lap results with restart and CSV controls |

To regenerate from the repository root, with Node.js 24, Chrome and (for the
GIFs) ffmpeg installed:

```text
node multipilot/tools/capture_web.mjs
```

On Linux, or for another Chrome/Chromium installation, supply its executable:

```text
node multipilot/tools/capture_web.mjs /usr/bin/chromium
```

Without ffmpeg the PNGs are still produced and the GIFs are skipped.

The script starts a temporary localhost server and a separate headless browser
profile. It serves the real web files, supplies simulated receiver data only
to that local session, and captures images here. Nothing is published and no
real receiver is connected. The GIFs are recorded in real time while readings
keep arriving. Phone captures use device emulation and verify a 390 px layout
without horizontal overflow. The timer captures also check that the graph
starts closed, help opens independently, and tuning controls appear when the
graph is expanded. Extra layout checks cover 320 px phones, 768 px tablets,
1024 px laptops and 1920 px displays without generating additional images.
