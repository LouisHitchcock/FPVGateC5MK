// Simulated C5MK receiver readings for documentation screenshots.
//
// Not RF measurements: a deterministic model, tuned by eye against real
// dashboard captures, so the pages show what a session actually looks like
// rather than clean synthetic peaks:
//   - each quad flies laps of varying length, with its own pace;
//   - received power follows the quad's distance from the gate, banking and
//     antenna orientation, a corner where the quad goes out of sight, and fast
//     multipath (Rician) fading;
//   - every channel has its own noise floor with measurement noise, slow
//     drift and occasional single-sample spikes after a hop;
//   - strong neighbours leak into adjacent channels;
//   - "filt" is processed like the C5 does: median of 3, then EMA alpha 0.3.
//
// Used two ways: imported by capture_web.mjs (to check the browser timer's
// detector against the simulated passes), and injected into the pages as a
// plain script (the "export" keywords are stripped).

export function mulberry32(seed) {
  let a = seed >>> 0;
  return () => {
    a = (a + 0x6D2B79F5) >>> 0;
    let t = a;
    t = Math.imul(t ^ (t >>> 15), t | 1);
    t ^= t + Math.imul(t ^ (t >>> 7), t | 61);
    return ((t ^ (t >>> 14)) >>> 0) / 4294967296;
  };
}

function gauss(rand) {
  let u = 0;
  while (u === 0) u = rand();
  return Math.sqrt(-2 * Math.log(u)) * Math.cos(2 * Math.PI * rand());
}

// Isolation (dB) from a quad on one channel into a receiver tuned to another.
function isolationDb(df) {
  df = Math.abs(df);
  if (df < 1) return 0;
  if (df < 45) return 42;
  if (df < 80) return 55;
  return Infinity;
}

// Pass times for one pilot: laps around a base time, with small variation,
// the odd slower lap, and the first pass `offsetS` into the session.
export function passTimes(pilot, endS, seed) {
  const rand = mulberry32(seed);
  const times = [];
  let t = pilot.offsetS;
  while (t < endS + 60) {
    times.push(t);
    let lap = pilot.lapS * (1 + 0.025 * gauss(rand));
    if (rand() < 0.12) lap += 1.5 + 2 * rand();     // a wide line or a wobble
    t += lap;
  }
  // Before the first pass, the quad is already on its way round.
  times.unshift(pilot.offsetS - pilot.lapS);
  return times;
}

// Distance from the timer (m) at lap fraction f (0 = at the gate).
function trackDistance(f) {
  const far = 8 + 40 * Math.pow(Math.sin(Math.PI * f), 0.8);
  // The back of the course loops round towards the timer side again.
  const near = 26 * Math.exp(-(((f - 0.62) / 0.07) ** 2));
  return Math.max(1.1, far - near);
}
function sharpGate(f) {
  // Close to the gate the quad comes in fast: the last few metres.
  const g = Math.min(f, 1 - f);
  return 1.1 + 300 * g;   // ~300 m lap
}

export function createSim({ channels, pilots, seed = 1, endS = 600 }) {
  const rand = mulberry32(seed);
  const ch = channels.map((mhz, k) => ({
    mhz,
    floor: -2.4 + 0.9 * (rand() - 0.5),
    driftPhase: rand() * 6.28,
    noiseSd: 0.75 + 0.25 * rand(),
    med: [],
    ema: null,
  }));
  const quads = pilots.map((p, i) => ({
    ...p,
    passes: passTimes(p, endS, seed * 7919 + i * 104729),
    gainDb: p.gainDb ?? 45,
    fadeRe: 0, fadeIm: 0,
    slow: 0,
    lastT: null,
    rand: mulberry32(seed * 31 + i * 1009),
  }));

  // Received power of quad q (dB over the noise floor) at time t, updating its
  // fading state. Called once per time step, before the channels read it.
  function quadPower(q, t) {
    let n = 0;
    while (n + 1 < q.passes.length && q.passes[n + 1] <= t) n++;
    const t0 = q.passes[n], t1 = q.passes[n + 1] ?? t0 + q.lapS;
    const f = Math.min(0.999, Math.max(0, (t - t0) / (t1 - t0)));
    const d = Math.min(trackDistance(f), sharpGate(f));
    const dt = q.lastT === null ? 0.001 : Math.min(0.05, Math.max(1e-5, t - q.lastT));
    q.lastT = t;
    // Banking and antenna orientation: slow, a few dB.
    const a = Math.exp(-dt / 0.45);
    q.slow = a * q.slow + Math.sqrt(1 - a * a) * 1.8 * gauss(q.rand);
    // Behind the trees on the far corner.
    const occl = 7 * Math.exp(-(((f - 0.4) / 0.06) ** 2));
    // Fast multipath: correlated complex Gaussian, Rician with a strong line
    // of sight near the gate and a weak one far away.
    const r = Math.exp(-dt / 0.006);
    const s = Math.sqrt((1 - r * r) / 2);
    q.fadeRe = r * q.fadeRe + s * gauss(q.rand);
    q.fadeIm = r * q.fadeIm + s * gauss(q.rand);
    const K = d < 4 ? 9 : d < 12 ? 5 : 2.5;
    const los = Math.sqrt(K / (K + 1)), sc = Math.sqrt(1 / (K + 1));
    const fade = (los + sc * q.fadeRe) ** 2 + (sc * q.fadeIm) ** 2;
    return q.gainDb - 32 * Math.log10(d) + q.slow - occl + 10 * Math.log10(Math.max(1e-3, fade));
  }

  let stepT = null, powers = [];
  // One reading for channel k at time t (seconds). Call in time order; all
  // channels in one scan cycle may share t (the quads move slowly enough).
  function read(k, t) {
    if (t !== stepT) { stepT = t; powers = quads.map(q => quadPower(q, t)); }
    const c = ch[k];
    let lin = 1;
    quads.forEach((q, i) => {
      const iso = isolationDb(q.mhz - c.mhz);
      if (iso !== Infinity) lin += 10 ** ((powers[i] - iso) / 10);
    });
    const floor = c.floor + 0.35 * Math.sin(t / 23 + c.driftPhase) + 0.15 * Math.sin(t / 3.1 + 2 * c.driftPhase);
    let raw = floor + 10 * Math.log10(lin) + c.noiseSd * gauss(rand);
    if (rand() < 0.0015) raw += 3 + 7 * rand();     // post-hop spike
    raw = Math.round(raw * 100) / 100;
    c.med.push(raw);
    if (c.med.length > 3) c.med.shift();
    const m = [...c.med].sort((x, y) => x - y)[c.med.length >> 1];
    c.ema = c.ema === null ? m : c.ema + 0.3 * (m - c.ema);
    return { raw, filt: Math.round(c.ema * 100) / 100 };
  }

  return { read, quads, channels: ch };
}

// Pilots and channels for the documentation captures.
export const RACEBAND = [5658, 5695, 5732, 5769, 5806, 5843, 5880, 5917];
// Dashboard: six quads in the air, R3 and R6 empty.
export const DASHBOARD_PILOTS = [
  { mhz: 5658, lapS: 17.4, offsetS: 4.1, gainDb: 46 },
  { mhz: 5695, lapS: 16.2, offsetS: 13.0, gainDb: 49 },
  { mhz: 5769, lapS: 18.9, offsetS: 9.6, gainDb: 44 },
  { mhz: 5806, lapS: 15.8, offsetS: 17.3, gainDb: 47 },
  { mhz: 5880, lapS: 19.6, offsetS: 1.8, gainDb: 43 },
  { mhz: 5917, lapS: 16.9, offsetS: 7.2, gainDb: 45 },
];
// Lap timer: four pilots on R1, R3, R6 and R8.
export const TIMER_PILOTS = [
  { mhz: 5658, lapS: 15.6, offsetS: 2.4, gainDb: 47 },
  { mhz: 5732, lapS: 17.1, offsetS: 6.3, gainDb: 44 },
  { mhz: 5843, lapS: 16.3, offsetS: 10.8, gainDb: 46 },
  { mhz: 5917, lapS: 18.4, offsetS: 14.9, gainDb: 43 },
];
