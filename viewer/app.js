"use strict";
const $ = selector => document.querySelector(selector);
const evidence = JSON.parse($("#archive").textContent);
const pages = {
  load: ["Can flood warnings survive CPU overload?", "A simulated sensor sent 20 readings per second. With both CPUs saturated, we compared two sets of QNX thread priorities.", "stress"],
  device: ["What if the gateway stops replying?", "Two real ESP32 captures under the same CPU load show when the sensor switches to local thresholds. Replay the serial output side by side.", "real-node-cpu-load"],
  cloud: ["Does a stalled upload delay a reply?", "A simulated sensor kept sending readings while a separate uploader process stalled, stopped and restarted on QNX.", "cloud_check"],
  forecast: ["How early can a warning arrive?", "A simulated canal rises at a steady four centimeters per minute. The closer the surface gets to the sensor, the smaller the measured distance.", "e2e"],
  architecture: ["Where does the warning happen?", "The ESP32 can act locally. A QNX gateway adds predictive warnings while a separate process handles cloud updates.", "real-node"]
};
const fmt = n => n.toLocaleString("en-US");
const micros = n => fmt(n) + " µs";
const clock = n => Math.floor(n / 60) + ":" + String(n % 60).padStart(2,"0");
const stat = (title, value, description) => `<div><span class="label">${title}</span><div class="stat">${value}</div><p class="small">${description}</p></div>`;
const item = (no, title, description) => `<div class="event"><span class="step">${no}</span><div><strong>${title}</strong><small>${description}</small></div></div>`;
const card = html => $("#experiment").innerHTML = '<div class="card">' + html + '</div>';
let cancel = () => {};
let route;

function load() {
  const rows = evidence.load;
  card(`<div class="row"><div><h2>Replies within 40 ms</h2>
        <p class="small">Simulator round trip · 30 seconds per trial · 2 vCPUs</p></div>
        <select id="trial" aria-label="Choose a scheduling trial"><option value="-1">All five trials</option>
        ${rows.map((_, i) => `<option value="${i}">Trial 0${i + 1}</option>`).join("")}</select></div>
        <div id="comparison" aria-live="polite"></div>
        <details><summary>Inspect latency and all five trials</summary>
        <div class="table" tabindex="0">
          <table aria-label="Scheduling trials. Latencies in microseconds with priorities enabled.">
            <thead><tr><th>Trial</th><th>Idle replies</th><th>RT on</th><th>RT off</th><th>RT p50</th><th>RT p99</th><th>RT peak</th><th>RT misses</th></tr></thead>
            <tbody>${rows.map(({baseline,on,off},i) => `<tr><td>0${i+1}</td><td>${baseline.replies}/${baseline.sent}</td>
               <td class="mint">${on.replies}/${on.sent}</td><td class="red">${off.replies}/${off.sent}</td>
               <td>${micros(on.p50)}</td><td>${micros(on.p99)}</td><td>${micros(on.max)}</td>
               <td class="${on.misses ? "gold" : ""}">${on.misses}</td></tr>`).join("")}</tbody>
          </table>
        </div>
        <p class="small">The idle baseline had real-time priorities enabled and no load. In the loaded tests, priority-15 tasks ran on each CPU. The simulator ran at 30, the network stack at 21. With priorities disabled, the gateway ran below the load at 10. Late or missing replies count as timeouts.</p>
        <p class="small">RT latency runs from packet arrival at io-sock to the return of sendto(). It excludes the physical sensor and display. The first run failed its strict zero-miss check. The cause of the outlier is unconfirmed. A VM cannot establish a hardware timing guarantee.</p>
        </details>`);
  const update = () => {
    const index = Number($("#trial").value);
    const group = index === -1 ? rows : [rows[index]];
    const sum = (mode, field) => group.reduce((total,row) => total + row[mode][field], 0);
    const comparison = (key,label,detail,color) => {
      const total = sum(key,"sent"), replies = sum(key,"replies");
      const rate = Math.round(replies / total * 100);
      return `<div style="--hue:var(--${color});--value:${rate}%">
        <h3>${label}</h3><div class="metric"><strong>${rate}%</strong><span>${fmt(replies)} / ${fmt(total)} replies</span></div>
        <div class="bar" aria-hidden="true"></div><p class="small">${detail}</p></div>`;
    };
    const total = sum("on","decisions"), missed = sum("on","misses");
    $("#comparison").innerHTML = `<div class="split">
      ${comparison("on","Real-time priorities on","Alert at 50 and receiver at 40, above the load at 15.","mint")}
      ${comparison("off","Real-time priorities off","Both threads at 10, below the load at 15.","red")}</div>
      <p class="note"><strong>${fmt(total - missed)} of ${fmt(total)}</strong> real-time decisions also met the gateway’s separate 10 ms internal deadline.
      ${missed ? "One took 30.549 ms, still inside the simulator’s 40 ms window." : "There were no internal deadline misses in this trial."}</p>`;
  };
  $("#trial").onchange = update;
  update();
}

// A common transport keeps each replay paused on entry. Never advance on hidden tabs.
function transport(start, end, step, format, draw) {
  const slider = $("#seek");
  const button = $("#play");
  const speed = $("#speed");
  slider.min = start;
  slider.max = end;
  slider.step = step;
  slider.value = start;
  let timer;
  const render = () => {
    const t = slider.valueAsNumber;
    $("#elapsed").textContent = format(t);
    slider.setAttribute("aria-valuetext",format(t));
    draw(t);
  };
  const pause = () => {
    clearInterval(timer);
    timer = null;
    button.textContent = slider.valueAsNumber >= end ? "↺ Replay" : "▶ Play";
  };
  cancel = () => {
    pause();
    document.removeEventListener("visibilitychange",pause);
  };
  document.addEventListener("visibilitychange",pause);
  slider.oninput = () => { pause(); render(); };
  button.onclick = () => {
    if (timer) return pause();
    if (slider.valueAsNumber >= end) slider.value = start;
    button.textContent = "Ⅱ Pause";
    let position = slider.valueAsNumber, previous = performance.now();
    timer = setInterval(() => {
      const now = performance.now();
      position += (now - previous) / 1000 * Number(speed.value);
      previous = now;
      slider.value = Math.min(end, position);
      render();
      if (slider.valueAsNumber >= end) pause();
    }, 80);
  };
  render();
}
function controls(speeds) {
  return `<div class="toolbar"><button id="play">▶ Play</button>
    <input aria-label="Replay position" type="range" id="seek"><output id="elapsed" aria-live="off"></output>
    <select id="speed" aria-label="Replay speed">${speeds.map(s => `<option value="${s}">${s}×</option>`).join("")}</select></div>`;
}

function device() {
  const {runs,baseline} = evidence.device;
  const fallback = runs[1].events.find(e => e.mode === "FALLBACK");
  card(`<div class="row"><div><h2>ESP32 serial excerpts</h2><p class="small">Seconds since capture start</p></div>
    <button class="outline" id="jump">Jump to fallback · ${fallback.t} s</button></div>
    ${controls([1,2,4])}<div class="split">${runs.map((r,i) => `<div><h3>Priorities ${i ? "off" : "on"}</h3>
    <p class="small">Full load window · ${r.replies}/${r.replies+r.timeouts} replies · ${r.fallback} fallback cycles</p>
    <div id="serial${i}"></div></div>`).join("")}</div>
    <p class="note">Each excerpt contains seven samples from a separate run. Readouts show the last observed values through the end of each excerpt. Display commands come from firmware logs. Mechanical movement was not measured.</p>
    <details><summary>What counts as fallback?</summary>
    <p class="small">The node waits 300 ms for a reply per cycle. It may reuse the last gateway warning until 10 seconds of silence have elapsed, then uses its own thresholds. The first logged fallback in the second capture is at 20.8 s.</p>
    <p class="small">In a separate five-minute baseline, Wi-Fi round trip had a median of ${baseline.median} ms. Gateway latency at the 99th percentile was ${micros(baseline.p99)}. These exclude the physical display response.</p></details>`);
  transport(11,29.8,0.1,t => t.toFixed(1) + " s", t => {
    runs.forEach((run,i) => {
      const recent = run.events.filter(event => event.t <= t);
      const packet = recent.filter(e => e.kind === "GATEWAY").pop();
      const alert = recent.filter(e => e.kind === "ALERT").pop();
      const ended = t > run.events[run.events.length-1].t;
      const blank = "No sample";
      const stamp = e => e ? e.t.toFixed(1) + "s" : "—";
      const mode = alert ? alert.mode === "FALLBACK" ? "Local fallback" : "Gateway mode" : blank;
      const reply = packet ? packet.rtt == null ? "No reply in 300 ms" : packet.rtt + " ms round trip" : blank;
      $("#serial"+i).innerHTML =
        item(stamp(packet), reply, packet ? "Packet #" + packet.seq : "Waiting for an observation") +
        item(stamp(alert), mode, alert ? "Display command · " + alert.command + " (green)" : "Waiting for a command") +
        (ended ? '<p class="small">End of excerpt · no further samples</p>' : "");
    });
  });
  $("#jump").onclick = () => {
    $("#seek").value = fallback.t;
    $("#seek").oninput();
  };
}

function cloud() {
  const c = evidence.cloud;
  card(`<div class="row"><h2>Cloud process isolation</h2><span class="label">QNX measurement · dry run</span></div>
      <div class="thirds">${stat("Replies within 40 ms",c.replies+" / "+c.sent,"Simulated input at 20 readings per second")}
        ${stat("Gateway p99",micros(c.p99),"99th percentile · arrival to sendto()")}
        ${stat("Deadline misses",c.misses,"Peak gateway latency of "+micros(c.max))}
      </div>
      <div class="timeline">
        ${item("01","The uploader reads the gateway","Process " + c.pids[0] + " reads /dev/canalguard-test/status via devctl() at one-second intervals.")}
        ${item("02","An upload stalls", "SIGUSR1 inserts a "+c.delay+"-second delay in the uploader. The alert thread keeps processing incoming packets.")}
        ${item("03","The uploader restarts", "The test stops the uploader and starts process "+c.pids[1]+". The gateway runs throughout.")}
      </div>
      <p class="small">These are ordered observations and whole-run statistics. The excerpt has no per-event timestamps. This dry run exercised process isolation without contacting Firebase.</p>`);
}

function forecast() {
  const f = evidence.forecast;
  const elapsed = value => Math.round((f.start-value)/f.rate*60);
  const early = elapsed(f.predictive), yellow = elapsed(f.threshold), red = elapsed(f.red);
  card(`<div class="row"><h2>Simulated water rise</h2><span class="label">Reconstructed · node time</span></div>
    ${controls([20,40,80])}
    <div class="layout"><div>
      <svg class="canal-chart" viewBox="0 0 430 222" role="img" aria-label="Simulated distance falls from 80 to 30 centimeters. The predictive warning arrives at 69.6 centimeters.">
      <defs><linearGradient id="water" x2="0" y2="1"><stop stop-color="#188eac"/><stop offset="1" stop-color="#093850"/></linearGradient></defs>
      <path d="M24 15h280v192H24Z" fill="#081622"/>
      <rect x="24" id="waterline" width="280" fill="url(#water)"/>
      <path d="M24 15v192h280V15" stroke="#546c82" fill="none" stroke-width="6"/>
      <path d="M164 15v190" stroke="white" stroke-dasharray="2 5" opacity=".6"/>
      <rect x="141" y="5" width="46" height="15" rx="4" fill="#b7cad9"/>
      ${[[f.red,"Red","var(--red)"],[f.threshold,"Yellow","var(--gold)"],[f.predictive,"Early","var(--gold)"]].map(([n,title,color]) =>
        `<g transform="translate(0 ${20+2*n})"><path d="M28 0H311" stroke="${color}" stroke-width="2" stroke-dasharray="6 5"/><text x="316" y="5" font-size="14" fill="${color}">${title} · ${n} cm</text></g>`).join("")}
      <path id="surface" stroke="#8fe6ff" stroke-width="3"/>
      </svg></div>
      <div><div class="label">Distance to surface</div><div class="stat" id="distance"></div>
      <h3 id="level"></h3><p class="small" id="reason"></p>
      <div class="steps"><button data-jump="${early}">Predictive yellow <span>${clock(early)}</span></button>
      <button data-jump="${yellow}">Local yellow threshold <span>${clock(yellow)}</span></button>
      <button data-jump="${red}">Measured red threshold <span>${clock(red)}</span></button></div></div>
    </div>
    <p class="note"><strong>${clock(f.lead_s)} earlier</strong> than the 50 cm threshold in this scenario. The log records the predictive and red transitions. The water animation and elapsed times derive from the 80 cm start and ${f.rate} cm/min input ramp. Playback starts at 20× node time.</p>`);
  transport(0,red,1,clock,t => {
    const distance = f.start-t*f.rate/60;
    const y = 20+2*distance;
    $("#waterline").setAttribute("y",y);
    $("#waterline").setAttribute("height",205-y);
    $("#surface").setAttribute("d","M28 "+y+"H301");
    $("#distance").textContent = distance.toFixed(1) + " cm";
    $("#level").className = t < early ? "mint" : t < red ? "gold" : "red";
    $("#level").textContent = t < early ? "Green · HIJAU" : t < yellow ? "Predictive yellow · KUNING" : t < red ? "Yellow · KUNING" : "Red · MERAH";
    $("#reason").textContent = t < early ? "The surface is still far from the threshold." :
      t < yellow ? "The estimated time to red is under ten minutes. The local threshold is still green." :
      t < red ? "The sensor distance has reached the local warning band." : "Red requires a measured distance at or below 30 cm.";
  });
  document.querySelectorAll("[data-jump]").forEach(button => button.onclick = () => {
    $("#seek").value = button.dataset.jump;
    $("#seek").oninput();
  });
}

function architecture() {
  const nodes = [
    ["ESP32 sensor","Every 3 s",35,36,"The sensor sends distance, its own level and validity flags over UDP. It chooses the higher of its local level and the current gateway warning."],
    ["Receiver","FIFO 40",265,36,"The receiver checks packet format and CRC, enqueues valid telemetry and signals the alert thread with MsgSendPulse()."],
    ["Alert thread","FIFO 50",265,144,"A fixed-priority QNX channel receives pulses. The thread applies thresholds and a rise-rate forecast, replies over UDP and checks connectivity on a 500 ms timer."],
    ["Local display","ESP-NOW",35,144,"The sensor drives the three-color display over ESP-NOW. A forecast can raise yellow only. The sensor applies its own thresholds if the gateway disappears."],
    ["Resource manager","Client priority",265,252,"A read of /dev/canalguard/status becomes a QNX message. The resource manager serves each request at the caller’s priority."],
    ["Cloud uploader","Priority 10",35,252,"cg-cloud calls devctl() for a snapshot and sends it to Firebase over HTTPS. When the node falls back it can resume synchronous uploads itself."]
  ];
  card(`<div class="layout"><svg class="map" viewBox="0 0 475 350" role="img" aria-label="ESP32 telemetry flows to the receiver and alert thread, which replies to the sensor. A separate cloud uploader reads from the resource manager.">
    <defs><marker id="arrow" viewBox="0 0 10 10" refX="9" refY="5" markerWidth="6" markerHeight="6" orient="auto-start-reverse"><path d="M0 0 10 5 0 10Z" fill="#69b4c9"/></marker></defs>
    <g stroke="#69b4c9" stroke-width="2" marker-end="url(#arrow)" fill="none">
    <path d="M207 72H263"/><path d="M351 108V142"/><path d="M265 180H236V91H209"/><path d="M121 108V142"/><path d="M351 216V250"/><path d="M265 288H209"/></g>
    ${nodes.map(([label,prio,x,y],i) => `<g transform="translate(${x} ${y})"><rect id="node${i}" width="172" height="72" rx="10" stroke-width="2"/>
    <text x="86" y="30" fill="white" font-size="16" text-anchor="middle" font-weight="600">${label}</text>
    <text x="86" y="53" fill="#95c5d3" font-size="14" text-anchor="middle">${prio}</text></g>`).join("")}</svg>
    <div><h2>Explore the data path</h2><div class="steps">
    ${nodes.map(([label,prio],i)=>`<button data-node="${i}">${label}<span>${prio}</span></button>`).join("")}</div>
    <p id="explain" aria-live="polite"></p></div></div>`);
  const buttons = document.querySelectorAll("[data-node]");
  const select = index => {
    buttons.forEach((button,i) => {
      button.setAttribute("aria-pressed",i===index);
      $("#node"+i).setAttribute("fill",i===index ? "#123c40" : "#102738");
      $("#node"+i).setAttribute("stroke",i===index ? "#52e8c2" : "#284d61");
    });
    $("#explain").textContent = nodes[index][4];
  };
  buttons.forEach((button,i) => button.onclick = () => select(i));
  select(2);
}

function navigate() {
  cancel();
  cancel = () => {};
  const path = location.hash.slice(1);
  route = Object.hasOwn(pages,path) ? path : "load";
  const [title,intro] = pages[route];
  $("#title").textContent = title;
  $("#intro").textContent = intro;
  document.querySelectorAll("nav a").forEach(link => {
    if (link.hash === "#"+route) link.setAttribute("aria-current","page");
    else link.removeAttribute("aria-current");
  });
  ({load,device,forecast,cloud,architecture})[route]();
}
for (const [name,source] of Object.entries(evidence.sources)) {
  $("#files").add(new Option(source.file,name));
}
$("#files").onchange = () => {
  const source = evidence.sources[$("#files").value];
  $("#logtext").textContent = source.raw;
  $("#logtext").scrollTop = 0;
  $("#logtext").scrollLeft = 0;
  $("#time").textContent = source.time;
};
$("#logs").onclick = () => {
  $("#files").value = route === "load" && $("#trial").value > 0 ? "stress-repeat" : pages[route][2];
  $("#files").onchange();
  $("dialog").showModal();
};
$("#close").onclick = () => $("dialog").close();
document.querySelectorAll("nav svg").forEach(icon => {
  icon.setAttribute("aria-hidden","true");
  icon.setAttribute("viewBox","0 0 24 24");
});
window.addEventListener("hashchange",navigate);
navigate();
