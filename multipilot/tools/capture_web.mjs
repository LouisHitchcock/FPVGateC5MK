// Generate README screenshots and GIFs from the real pages, fed with
// simulated receiver readings (sim_rssi.mjs). No receiver is needed and no
// hosted site is modified.
// Run: node multipilot/tools/capture_web.mjs [path/to/chrome]
// GIFs need ffmpeg on the PATH; without it they are skipped.
import http from "node:http";
import fs from "node:fs/promises";
import os from "node:os";
import path from "node:path";
import { fileURLToPath, pathToFileURL } from "node:url";
import { spawn, spawnSync } from "node:child_process";

const root = fileURLToPath(new URL("../../", import.meta.url));
const web = path.join(root, "multipilot/web");
const output = path.join(root, "docs/screenshots");
const browser = process.argv[2] || (process.platform === "win32" ? "C:/Program Files/Google/Chrome/Application/chrome.exe" : "chromium");
const profile = await fs.mkdtemp(path.join(os.tmpdir(), "c5mk-screenshots-"));
await fs.mkdir(output, { recursive:true });

// ---- the simulated signal -------------------------------------------------------
const simFile = path.join(root, "multipilot/tools/sim_rssi.mjs");
const sim = await import(pathToFileURL(simFile).href);
const simSource = (await fs.readFile(simFile, "utf8")).replace(/^export /gm, "");
const DASH_SEED = 5, TIMER_SEED = 3;

// Before capturing anything: the browser timer's own detector must find every
// simulated pass at Medium sensitivity, with no extras, so the screenshots
// show laps the timer would really record.
{
  const { PassDetector, SENSITIVITY } = await import(pathToFileURL(path.join(web, "laps.js")).href);
  const pilots = sim.TIMER_PILOTS;
  const s = sim.createSim({ channels: pilots.map(p => p.mhz), pilots, seed: TIMER_SEED });
  const det = pilots.map(() => new PassDetector(SENSITIVITY.medium));
  const found = pilots.map(() => []);
  for (let n = 0; n <= 120000; n++) {
    const t = n / 1000;
    pilots.forEach((p, i) => { const pass = det[i].push(t, s.read(i, t).filt); if (pass && !pass.rejected) found[i].push(pass.t); });
  }
  pilots.forEach((p, i) => {
    const truth = s.quads[i].passes.filter(t => t > 1 && t < 119);
    const extra = found[i].filter(t => !truth.some(x => Math.abs(x - t) < 0.1));
    const missed = truth.filter(x => !found[i].some(t => Math.abs(x - t) < 0.1));
    if (extra.length || missed.length) throw new Error(`Simulated pilot ${p.mhz}: ${missed.length} passes missed, ${extra.length} extra`);
  });
  console.log("simulated passes · detected by laps.js at Medium · verified");
}

// ---- page fixtures --------------------------------------------------------------
const finish = `
  await document.fonts.ready;
  await new Promise(r=>setTimeout(r,150));
  if (document.documentElement.scrollWidth > innerWidth) throw new Error('Horizontal page overflow');
  const marker=document.createElement('meta'); marker.name='c5mk-capture'; marker.content='PASS'; document.head.appendChild(marker);
} catch(error) {
  const marker=document.createElement('meta'); marker.name='c5mk-capture'; marker.content='FAIL '+error.message; document.head.appendChild(marker);
  console.error(error);
}})();`;

// Dashboard: eight Raceband channels scanned at the C5's ~1.02 ms cycle,
// six quads flying. `pre` seconds are fed at once; with `live`, readings then
// keep arriving in real time.
const dashboardFixture = ({ pre, live }) => `${simSource}
(async()=>{try {
  for(let attempts=0;!spectrumView && attempts<100;attempts++) await new Promise(r=>setTimeout(r,10));
  if(!spectrumView) throw new Error('Spectrum did not mount');
  setAdvanced(false);
  port={close:async()=>{},getInfo:()=>({})};
  setConnected(true);
  setRadio('radio live','');
  const SIM=createSim({channels:RACEBAND,pilots:DASHBOARD_PILOTS,seed:${DASH_SEED}});
  const CYCLE=0.00102, T0=412.5;
  let n=0;
  const cycle=()=>{
    const t=n*CYCLE, dv=new DataView(new ArrayBuffer(12+14*8));
    dv.setUint16(0,n&0xFFFF,true); dv.setUint8(2,8); dv.setUint32(8,1020,true);
    RACEBAND.forEach((mhz,k)=>{ const o=12+14*k, r=SIM.read(k,t);
      dv.setUint32(o,Math.round((T0+t+k*CYCLE/8)*1e6),true); dv.setInt16(o+4,Math.round(r.raw*100),true); dv.setInt16(o+6,Math.round(r.filt*100),true);
      dv.setUint16(o+8,mhz,true); dv.setUint8(o+10,30);
    });
    onRecord(dv); n++;
  };
  while(n*CYCLE<${pre}) cycle();
  ${live ? `const p0=performance.now(), n0=n; setInterval(()=>{const target=n0+Math.floor((performance.now()-p0)/1.02); while(n<target) cycle();},15);` : ""}
  renderCards(); renderWaterfall();
  if(document.querySelectorAll('#wf').length!==1 || document.querySelectorAll('.sp-waterfall').length) throw new Error('Duplicate waterfall');
${finish}`;

// Lap timer: 1-4 pilots on R1, R3, R6 and R8 at 1 kHz.
//   screen setup/tuning: `pre` seconds of readings on the setup screen;
//   run: start a practice session at `pre`, then readings until `until`;
//   results: as run, then stop. With `live`, readings continue in real time.
const timerFixture = ({ open, desktop, screen, count, pre, until, live }) => `${simSource}
(async()=>{try {
  const SIMP=TIMER_PILOTS.slice(0,${count});
  cfg.pilots=SIMP.map((p,i)=>({name:${desktop} ? ['Alex','Sam','Jordan','Casey'][i] : 'Pilot '+(i+1),mhz:p.mhz,enterDb:10,exitDb:5})); cfg.mode='practice';cfg.sens='medium';cfg.voice=false;cfg.customThresholds=${open};
  link.send=async()=>{};link.connected=true;link._state('Connected');
  const SIM=createSim({channels:SIMP.map(p=>p.mhz),pilots:SIMP,seed:${TIMER_SEED}});
  let n=0;
  const sample=()=>{const t=n/1000;link.dispatchEvent(new CustomEvent('record',{detail:{entries:cfg.pilots.map((p,i)=>({t,mhz:p.mhz,filt:SIM.read(i,t).filt}))}}));n++;};
  const feedTo=s=>{while(n/1000<=s) sample();};
  feedTo(${pre});
  if(!$('signalBody').hidden || $('btnToggleGraph').getAttribute('aria-expanded')!=='false') throw new Error('Graph is not collapsed by default');
  $('btnSignalHelp').click();
  if($('signalHelp').hidden || $('signalBody').hidden!==true) throw new Error('Help cannot open independently');
  $('btnSignalHelp').click();
  ${open ? `$('btnToggleGraph').click();$('advanced').open=true;graphs[0].draw(nowChip(),detectors[0]);
  if($('signalBody').hidden) throw new Error('Graph did not open');
  const handle=document.querySelector('.signal-handle[data-key="enterDb"]');
  const rect=handle.getBoundingClientRect();
  if(rect.height<44 || rect.width<44) throw new Error('Drag handle too small');
  if(!document.querySelector('.signal-controls input').value) throw new Error('Threshold field empty');` : ""}
  ${screen !== "setup" ? `await start();feedTo(${until});` : ""}
  ${screen === "results" ? `stop();if(document.querySelectorAll('.pilot-result').length!==cfg.pilots.length) throw new Error('Missing pilot results');` : ""}
  ${live ? `const p0=performance.now(), t0=n/1000; setInterval(()=>feedTo(t0+(performance.now()-p0)/1000),15);` : ""}
  await new Promise(r=>setTimeout(r,100));
  if(innerWidth>=960) {
    if(document.querySelector('main').getBoundingClientRect().width<900) throw new Error('Desktop timer is still phone width');
    ${screen === "setup" ? `if($('setupOptions').getBoundingClientRect().left<=$('setupPilots').getBoundingClientRect().left) throw new Error('Setup columns did not expand');` : ""}
    ${screen === "run" ? `const boxes=[...document.querySelectorAll('.lane')].map(el=>el.getBoundingClientRect());
    if(boxes.length>1 && Math.abs(boxes[0].top-boxes[1].top)>1) throw new Error('Race lanes did not expand into columns');` : ""}
  }
${finish}`;
const vtxFixture = `(async()=>{try {
  link.send=async()=>{};link.connected=true;link._state('Connected');
${finish}`;

// Named fixtures, selected with ?shot=<name>.
const fixtures = {
  "dashboard": dashboardFixture({ pre: 28.65 }),
  "dashboard-live": dashboardFixture({ pre: 26, live: true }),
  "timer": timerFixture({ open: false, desktop: false, screen: "setup", count: 1, pre: 20 }),
  "tuning": timerFixture({ open: true, desktop: false, screen: "setup", count: 1, pre: 19.2 }),
  "mobile-race": timerFixture({ open: false, desktop: false, screen: "run", count: 4, pre: 20, until: 75 }),
  "mobile-waiting": timerFixture({ open: false, desktop: false, screen: "run", count: 4, pre: 20, until: 20 }),
  "tablet-race": timerFixture({ open: false, desktop: false, screen: "run", count: 4, pre: 20, until: 75 }),
  "desktop-timer": timerFixture({ open: false, desktop: true, screen: "setup", count: 4, pre: 20 }),
  "desktop-tuning": timerFixture({ open: true, desktop: true, screen: "setup", count: 4, pre: 19.2 }),
  "desktop-race": timerFixture({ open: false, desktop: true, screen: "run", count: 4, pre: 20, until: 66.4 }),
  "desktop-race-live": timerFixture({ open: false, desktop: true, screen: "run", count: 4, pre: 20, until: 57, live: true }),
  "desktop-results": timerFixture({ open: false, desktop: true, screen: "results", count: 4, pre: 20, until: 116 }),
  "vtx": vtxFixture,
};

const server = http.createServer(async(req,res)=>{
  try {
    const url=new URL(req.url,"http://localhost");
    if(url.pathname==="/dashboard-transport.js") {
      res.setHeader("Content-Type","text/javascript");
      res.end("export const receiverProblem=()=>null;export const knownReceivers=async()=>[];export function watchReceivers(){};");
      return;
    }
    const relative=url.pathname.endsWith("/") ? url.pathname+"index.html" : url.pathname;
    const filename=path.resolve(web,"."+relative);
    if(!filename.startsWith(web+path.sep)) {res.writeHead(403);res.end();return;}
    let source=await fs.readFile(filename);
    if(filename.endsWith(".html")) {
      const shot=url.searchParams.get("shot");
      if(shot) {
        const code=fixtures[shot];
        if(!code) throw new Error("Unknown fixture "+shot);
        // Inject into the page's first real script, skipping JSON-LD data blocks.
        source=source.toString().replace(/(<script(?![^>]*ld\+json)[^>]*>[\s\S]*?)<\/script>/,(_,body)=>body+code+"\n</script>");
      }
    }
    const types={".js":"text/javascript",".css":"text/css",".svg":"image/svg+xml",".png":"image/png",".woff2":"font/woff2",".html":"text/html"};
    res.setHeader("Content-Type",types[path.extname(filename)]||"application/octet-stream");
    res.end(source);
  } catch(error) {res.writeHead(404);res.end(error.message);}
});
await new Promise(resolve=>server.listen(0,"127.0.0.1",resolve));
const origin=`http://127.0.0.1:${server.address().port}`;

// gif: record `seconds` of the live page, cropped to the union of `clip`
// selectors, scaled to `width`.
const captures=[
  {name:"connect",width:1280,height:1100,url:"/"},
  {name:"dashboard",width:1440,height:1350,url:"/?shot=dashboard"},
  {name:"timer-desktop",width:1440,height:1100,url:"/timer/?shot=desktop-timer"},
  {name:"timer-rssi-desktop",width:1440,height:1450,url:"/timer/?shot=desktop-tuning",fullPage:true},
  {name:"timer-race-desktop",width:1440,height:1000,url:"/timer/?shot=desktop-race"},
  {name:"timer-results-desktop",width:1440,height:1100,url:"/timer/?shot=desktop-results"},
  {name:"dashboard-mobile",width:390,height:1250,url:"/?shot=dashboard"},
  {name:"timer-mobile",width:390,height:1100,url:"/timer/?shot=timer"},
  {name:"timer-rssi-mobile",width:390,height:1450,url:"/timer/?shot=tuning"},
  {name:"dashboard-signals",width:1280,height:1250,url:"/?shot=dashboard-live",gif:{seconds:10,fps:8,width:880,colors:128,clip:["header","#channelsSection","#spectrumSection"]}},
  {name:"timer-practice",width:1280,height:1000,url:"/timer/?shot=desktop-race-live",gif:{seconds:12,fps:8,width:960,clip:["header","#scrRun"]}},
  {name:"timer-phone-race-check",width:320,height:900,url:"/timer/?shot=mobile-race",checkOnly:true},
  {name:"timer-phone-waiting-check",width:320,height:900,url:"/timer/?shot=mobile-waiting",checkOnly:true},
  {name:"timer-tablet-race-check",width:768,height:1024,url:"/timer/?shot=tablet-race",checkOnly:true},
  {name:"timer-laptop-race-check",width:1024,height:900,url:"/timer/?shot=desktop-race",checkOnly:true},
  {name:"timer-laptop-results-check",width:1024,height:900,url:"/timer/?shot=desktop-results",checkOnly:true},
  {name:"timer-laptop-setup-check",width:1024,height:900,url:"/timer/?shot=desktop-timer",checkOnly:true},
  {name:"timer-wide-race-check",width:1920,height:1080,url:"/timer/?shot=desktop-race",checkOnly:true},
  {name:"vtx-phone-brand-check",width:390,height:900,url:"/vtx/?shot=vtx",checkOnly:true},
  {name:"vtx-desktop-brand-check",width:1280,height:900,url:"/vtx/?shot=vtx",checkOnly:true},
];
const haveFfmpeg = spawnSync("ffmpeg", ["-version"], { stdio: "ignore" }).status === 0;
if (!haveFfmpeg) console.warn("ffmpeg not found: skipping GIFs");

async function recordGif(call, shot) {
  const { seconds, fps, width, clip, colors = 160 } = shot.gif;
  const rect = JSON.parse((await call("Runtime.evaluate", { expression: `JSON.stringify((()=>{
    const rs=${JSON.stringify(clip)}.map(s=>document.querySelector(s).getBoundingClientRect());
    const x=Math.min(...rs.map(r=>r.left)), y=Math.min(...rs.map(r=>r.top));
    return {x:0,y:Math.max(0,y),width:innerWidth,height:Math.ceil(Math.max(...rs.map(r=>r.bottom))-Math.max(0,y)),scale:1};
  })())`, returnByValue: true })).result.value);
  const dir = await fs.mkdtemp(path.join(os.tmpdir(), "c5mk-gif-"));
  try {
    const frames = [];
    const start = Date.now();
    while (Date.now() - start < seconds * 1000) {
      const at = Date.now();
      const shotData = await call("Page.captureScreenshot", { format: "jpeg", quality: 92, clip: rect });
      const file = `f${String(frames.length).padStart(4, "0")}.jpg`;
      await fs.writeFile(path.join(dir, file), Buffer.from(shotData.data, "base64"));
      frames.push({ file, at });
    }
    const list = frames.map((f, i) => `file '${f.file}'\nduration ${(((frames[i + 1]?.at ?? Date.now()) - f.at) / 1000).toFixed(3)}`).join("\n")
      + `\nfile '${frames.at(-1).file}'\n`;
    await fs.writeFile(path.join(dir, "list.txt"), list);
    const out = path.join(output, shot.name + ".gif");
    const filter = `fps=${fps},scale=${width}:-1:flags=lanczos,split[a][b];[a]palettegen=max_colors=${colors}:stats_mode=diff[p];[b][p]paletteuse=dither=bayer:bayer_scale=4:diff_mode=rectangle`;
    const r = spawnSync("ffmpeg", ["-y", "-loglevel", "error", "-f", "concat", "-safe", "0", "-i", "list.txt", "-vf", filter, "-loop", "0", out], { cwd: dir });
    if (r.status !== 0) throw new Error(`${shot.name}: ffmpeg failed ${r.stderr}`);
    const size = (await fs.stat(out)).size;
    return `${frames.length} frames captured, ${(size / 1e6).toFixed(1)} MB`;
  } finally {
    await fs.rm(dir, { recursive: true, force: true });
  }
}

try {
  // Chrome's window-size flag has a minimum desktop viewport. Explicit device
  // emulation is essential: otherwise a 390px PNG can crop a 500px layout.
  const child=spawn(browser,["--headless","--disable-gpu","--no-first-run","--no-default-browser-check","--hide-scrollbars","--autoplay-policy=no-user-gesture-required",`--user-data-dir=${profile}`,"--remote-debugging-port=0","about:blank"],{windowsHide:true});
  let launchError=null; child.on("error",error=>launchError=error);
  child.stderr.resume(); child.stdout.resume();
  let socket;
  try {
    let debugPort;
    for(let attempt=0;attempt<100;attempt++) {
      if(launchError) throw launchError;
      try {debugPort=(await fs.readFile(path.join(profile,"DevToolsActivePort"),"utf8")).split("\n")[0];break;}
      catch {await new Promise(r=>setTimeout(r,50));}
    }
    if(!debugPort) throw new Error("Chrome debug endpoint did not start");
    const pages=await (await fetch(`http://127.0.0.1:${debugPort}/json/list`)).json();
    const page=pages.find(p=>p.type==="page");
    socket=new WebSocket(page.webSocketDebuggerUrl);
    await new Promise((resolve,reject)=>{socket.addEventListener("open",resolve,{once:true});socket.addEventListener("error",reject,{once:true});});
    let next=0; const pending=new Map();
    socket.addEventListener("message",event=>{
      const message=JSON.parse(event.data), callback=pending.get(message.id);
      if(callback) {pending.delete(message.id);message.error?callback.reject(new Error(message.error.message)):callback.resolve(message.result);}
    });
    const call=(method,params={})=>new Promise((resolve,reject)=>{const id=++next;pending.set(id,{resolve,reject});socket.send(JSON.stringify({id,method,params}));});
    await call("Page.enable");
    for(const shot of captures) {
      if(shot.gif && !haveFfmpeg) continue;
      await call("Emulation.setDeviceMetricsOverride",{width:shot.width,height:shot.height,deviceScaleFactor:1,mobile:shot.width<500});
      await call("Page.navigate",{url:origin+shot.url});
      let checked=false;
      for(let attempt=0;attempt<300;attempt++) {
        await new Promise(r=>setTimeout(r,50));
        const state=await call("Runtime.evaluate",{expression:`JSON.stringify({url:location.href,ready:document.readyState,marker:document.querySelector('meta[name="c5mk-capture"]')?.content,width:innerWidth,scroll:document.documentElement.scrollWidth})`,returnByValue:true});
        const check=JSON.parse(state.result.value);
        if(check.url!==origin+shot.url) continue;
        if(check.marker?.startsWith("FAIL")) throw new Error(`${shot.name}: ${check.marker}`);
        if(check.ready!=="complete" || (shot.url.includes("shot=") && check.marker!=="PASS")) continue;
        if(check.width!==shot.width || check.scroll>shot.width) throw new Error(`${shot.name}: viewport ${check.width}, content ${check.scroll}, expected ${shot.width}`);
        checked=true;break;
      }
      if(!checked) throw new Error(`${shot.name}: page did not finish loading`);
      const brand=await call("Runtime.evaluate",{expression:`document.fonts.ready.then(()=>JSON.stringify({font:document.fonts.check('16px "IBM Plex Sans"'),background:getComputedStyle(document.body).backgroundColor,overflow:document.documentElement.scrollWidth>innerWidth,gradient:[...document.querySelectorAll('body *')].some(el=>getComputedStyle(el).backgroundImage.includes('gradient(')),laneBorders:[...document.querySelectorAll('.lane')].every(el=>getComputedStyle(el).borderLeftWidth==='1px')}))`,awaitPromise:true,returnByValue:true});
      const branding=JSON.parse(brand.result.value);
      if(!branding.font || branding.background!=="rgb(20, 22, 26)" || branding.overflow || branding.gradient || !branding.laneBorders) throw new Error(`${shot.name}: brand check failed ${JSON.stringify(branding)}`);
      if(shot.url.startsWith('/vtx/')) {
        const button=await call("Runtime.evaluate",{expression:"JSON.stringify({fill:getComputedStyle(document.querySelector('.vx-primary')).backgroundColor,radius:getComputedStyle(document.querySelector('.vx-primary')).borderRadius})",returnByValue:true});
        const style=JSON.parse(button.result.value);
        if(style.fill!=="rgb(31, 111, 204)"||style.radius!=="5px") throw new Error(`${shot.name}: VTX branding mismatch ${button.result.value}`);
      }
      let note="verified";
      if(shot.gif) {
        note=await recordGif(call,shot);
      } else if(!shot.checkOnly) {
        await call("Runtime.evaluate",{expression:"window.scrollTo(0,0);new Promise(resolve=>requestAnimationFrame(()=>requestAnimationFrame(resolve)))",awaitPromise:true});
        const metrics=shot.fullPage ? await call("Page.getLayoutMetrics") : null;
        const screenshot=await call("Page.captureScreenshot",{format:"png",captureBeyondViewport:!!shot.fullPage,
          ...(metrics?{clip:{x:0,y:0,width:shot.width,height:Math.ceil(metrics.cssContentSize.height),scale:1}}:{}),
        });
        await fs.writeFile(path.join(output,shot.name+".png"),Buffer.from(screenshot.data,"base64"));
      }
      console.log(`${shot.name}${shot.checkOnly?'':shot.gif?'.gif':'.png'} · ${shot.width} × ${shot.height} · ${note}`);
    }
  } finally {
    socket?.close();child.kill();
  }
} finally {
  server.closeAllConnections();
  await new Promise(resolve=>server.close(resolve));
}
