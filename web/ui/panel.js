// The TD-3-SR front panel. Coordinates are pixels of a 2000x1091 straight-on product photo, so it can be
// checked by overlaying the two. The SVG is only the picture; each control has an HTML hit target over it
// (iOS Safari ignores touch-action on SVG elements).
(() => {
"use strict";
const H = window.TD3Handlers;
const NS = "http://www.w3.org/2000/svg";
const svg = document.getElementById("panel");
const controls = document.getElementById("controls");
const INK = "#141516", PAPER = "#eceded";
const api = window.TD3UI = { knobs: {}, selectors: {}, switches: {}, leds: {} };

function el(tag, attrs = {}, parent = svg) {
  const e = document.createElementNS(NS, tag);
  for (const [k, v] of Object.entries(attrs)) e.setAttribute(k, v);
  parent.appendChild(e);
  return e;
}
// y is the text's vertical centre; w, when given, pins the printed width whatever font loads
function text(x, y, s, size, { w, fill = INK, weight = 600, anchor = "middle", family, style, parent = svg } = {}) {
  const t = el("text", { x, y: y + size * 0.35, "font-size": size, "font-weight": weight, "text-anchor": anchor, fill }, parent);
  if (w) { t.setAttribute("textLength", w); t.setAttribute("lengthAdjust", "spacingAndGlyphs"); }
  if (family) t.setAttribute("font-family", family);
  if (style) t.setAttribute("font-style", style);
  t.textContent = s;
  return t;
}
const rect = (x, y, width, height, attrs = {}, parent) => el("rect", { x, y, width, height, ...attrs }, parent);
const path = (d, attrs = {}, parent) => el("path", { d, fill: "none", stroke: INK, "stroke-width": 2.5, ...attrs }, parent);
const black = (x, y, w, h, r = 6) => rect(x, y, w, h, { rx: r, fill: INK });
const box = (x, y, w, h, r = 8) => rect(x, y, w, h, { rx: r, fill: "none", stroke: INK, "stroke-width": 2.5 });
// white text on a black tag
function tag(x, y, w, h, s, size = 23, tw) { black(x, y, w, h, 5); text(x + w / 2, y + h / 2, s, size, { fill: PAPER, weight: 700, w: tw }); }
const polar = (cx, cy, r, deg) => [cx + r * Math.sin(deg * Math.PI / 180), cy - r * Math.cos(deg * Math.PI / 180)];

// ------------------------------------------------------------------ materials
const defs = el("defs");
function gradient(id, type, stops, attrs = {}) {
  const g = el(type, { id, ...attrs }, defs);
  for (const [offset, color] of stops) el("stop", { offset, "stop-color": color }, g);
}
gradient("case", "linearGradient", [[0, "#e4e5e6"], [.5, "#cfd0d2"], [1, "#c6c7c9"]], { x1: 0, y1: 0, x2: 0, y2: 1 });
gradient("lip", "linearGradient", [[0, "#eef0f0"], [.93, "#b4b6b8"], [1, "#d6d7d9"]], { x1: 0, y1: 0, x2: 0, y2: 1 });
gradient("skirt", "linearGradient", [[0, "#f2f3f3"], [.5, "#a7a9ac"], [1, "#77797c"]], { x1: 0, y1: 0, x2: 1, y2: 1 });
gradient("top", "linearGradient", [[0, "#fbfbfb"], [.55, "#d3d4d6"], [1, "#a9abae"]], { x1: 0, y1: 0, x2: 1, y2: 1 });
gradient("button", "linearGradient", [[0, "#f4f5f5"], [1, "#b9bbbe"]], { x1: 0, y1: 0, x2: 1, y2: 1 });
const grain = el("filter", { id: "grain", x: 0, y: 0, width: "100%", height: "100%" }, defs);   // brushed silver
el("feTurbulence", { type: "fractalNoise", baseFrequency: ".8", numOctaves: 2, seed: 3 }, grain);
el("feColorMatrix", { type: "saturate", values: 0 }, grain);

// ------------------------------------------------------------------ case
rect(12, 10, 1976, 1036, { rx: 22, fill: "url(#lip)", stroke: "#8f9194", "stroke-width": 3 });
rect(18, 14, 1964, 970, { rx: 16, fill: "url(#case)", stroke: "#f6f7f7", "stroke-width": 4 });
rect(18, 14, 1964, 970, { rx: 16, filter: "url(#grain)", opacity: .09 });
text(1000, 1015, "T D - 3", 50, { w: 310, fill: "#8f9194", weight: 700 });

text(82, 80, "TD-3", 56, { w: 160, weight: 700, anchor: "start", family: "Barlow, Arial, sans-serif" }).setAttribute("stroke", INK);
const futura = "Futura, 'Century Gothic', Jost, Barlow, sans-serif";
text(286, 83, "Computer Controlled", 34, { w: 292, anchor: "start", family: futura });
text(1920, 84, "Analog Bass Line Synthesizer", 34, { w: 403, anchor: "end", family: futura });

// ------------------------------------------------------------------ section frames
for (const x of [244, 444, 763, 1163, 1558, 1760]) path(`M${x} 312V555`);
for (const [x, w, s, tw] of [[26, 209, "TEMPO", 78], [252, 184, "WAVEFORM", 128], [771, 385, "MODE", 66], [1566, 185, "DISTORTION", 138], [1768, 210, "VOLUME", 92]]) {
  box(x, 313, w, 34, 9); text(x + w / 2, 330, s, 26, { w: tw, weight: 700 });
}
box(452, 313, 303, 34, 9); tag(453, 314, 92, 32, "TRACK", 26, 76);
text(649, 330, "PATTERN GROUP", 26, { w: 188, weight: 700 });
path("M20 566H1980", { stroke: "#77797c" });

// ------------------------------------------------------------------ controls plumbing
function hitTarget(x, y, w, h, attrs, cls = "") {
  const d = document.createElement("div");
  d.className = "hit " + cls;
  Object.assign(d.style, { left: `${(x - 8) / 19.84}%`, top: `${(y - 8) / 10.42}%`, width: `${w / 19.84}%`, height: `${h / 10.42}%` });
  d.tabIndex = 0;
  for (const [k, v] of Object.entries(attrs)) d.setAttribute(k, v);
  d.addEventListener("contextmenu", (e) => e.preventDefault());
  controls.appendChild(d);
  return d;
}
const clamp = (v, lo, hi) => Math.min(hi, Math.max(lo, v));
// drag up / right to increase; `move` gets the running distance in screen pixels, `tap` fires if it never moved
function drag(d, start, move, tap) {
  let from = null;
  d.addEventListener("pointerdown", (e) => {
    e.preventDefault(); d.focus({ preventScroll: true, focusVisible: false }); d.setPointerCapture(e.pointerId);
    from = { id: e.pointerId, x: e.clientX, y: e.clientY, moved: false }; start();
  });
  d.addEventListener("pointermove", (e) => {
    if (!from || e.pointerId !== from.id) return;
    const dist = (e.clientX - from.x) + (from.y - e.clientY);
    if (Math.abs(dist) > 4) from.moved = true;
    if (from.moved) move(dist);
  });
  d.addEventListener("pointerup", (e) => {
    if (!from || e.pointerId !== from.id) return;
    const moved = from.moved; from = null;
    if (!moved && tap) tap();
  });
  d.addEventListener("pointercancel", () => { from = null; });
}

// ------------------------------------------------------------------ knobs
function knob(id, name, x, y, r, tickR, value = .5) {
  for (let i = 0; i <= 10; i++) {
    const a = -150 + i * 30;
    path(`M${polar(x, y, tickR - 9, a)}L${polar(x, y, tickR + (i % 5 ? 0 : 3), a)}`);
  }
  el("circle", { cx: x, cy: y, r: r + 4, fill: "#85878a" });
  el("circle", { cx: x + 3, cy: y + 5, r, fill: "#000", opacity: .22 });
  const g = el("g");
  el("circle", { cx: x, cy: y, r, fill: "url(#skirt)" }, g);
  el("circle", { cx: x, cy: y, r: r - 4, fill: "none", stroke: "#5f6164", "stroke-width": 7, "stroke-dasharray": "2 3", opacity: .55 }, g);
  el("circle", { cx: x, cy: y, r: r * .7, fill: "url(#top)", stroke: "#8a8c8f", "stroke-width": 1.5 }, g);
  rect(x - 3, y - r + 2, 6, r * .5, { rx: 2, fill: "#f8f9f9", stroke: "#55575a", "stroke-width": 1.5 }, g);
  const d = hitTarget(x - tickR, y - tickR, tickR * 2, tickR * 2, { role: "slider", "aria-label": name, "aria-valuemin": 0, "aria-valuemax": 100 }, "knob");
  let v, base;
  const set = (next, notify = true) => {
    next = clamp(next, 0, 1);
    if (next === v) return;
    v = next;
    g.setAttribute("transform", `rotate(${-150 + 300 * v} ${x} ${y})`);
    d.setAttribute("aria-valuenow", Math.round(v * 100));
    if (notify) H.onKnob(id, v);
  };
  set(value, false);
  drag(d, () => { base = v; }, (dist) => set(base + dist / 200));
  d.addEventListener("wheel", (e) => { e.preventDefault(); set(v - Math.sign(e.deltaY) * .03); }, { passive: false });
  d.addEventListener("keydown", (e) => {
    const step = { ArrowUp: .02, ArrowRight: .02, ArrowDown: -.02, ArrowLeft: -.02, PageUp: .1, PageDown: -.1, Home: -1, End: 1 }[e.key];
    if (step) { e.preventDefault(); set(v + step); }
  });
  api.knobs[id] = { set: (n) => set(n, false), get: () => v };
}

for (const [id, label, x, tw] of [["tune", "TUNE", 129, 48], ["cutoff", "CUTOFF", 288, 72], ["resonance", "RESONANCE", 446, 112],
  ["envelope", "ENVELOPE", 603, 96], ["decay", "DECAY", 762, 60], ["accent", "ACCENT", 920, 74],
  ["distortion", "DISTORTION", 1559, 112], ["tone", "TONE", 1718, 48], ["level", "LEVEL", 1877, 58]]) {
  text(x, 145, label, 22, { w: tw });
  knob(id, label, x, x > 1000 ? 241 : 243, 43, 58);
}
knob("tempo", "TEMPO", 127, 463, 62, 87);
knob("volume", "VOLUME", 1880, 462, 62, 87);
text(50, 544, "SLOW", 18, { w: 40 }); text(204, 544, "FAST", 18, { w: 37 });
text(1808, 544, "MIN", 18, { w: 26 }); text(1953, 544, "MAX", 18, { w: 32 });

// ------------------------------------------------------------------ rotary selectors
function selector(id, name, x, y, r, angles, labels, initial) {
  el("circle", { cx: x, cy: y, r: r + 5, fill: "#909295" });
  el("circle", { cx: x + 4, cy: y + 6, r, fill: "#000", opacity: .22 });
  el("circle", { cx: x, cy: y, r, fill: "url(#skirt)" });
  el("circle", { cx: x, cy: y, r: r - 9, fill: "url(#top)" });
  const g = el("g");
  rect(x - r * .33, y - r + 3, r * .66, r * 2 - 6, { rx: 10, fill: "url(#button)", stroke: "#77797c", "stroke-width": 2 }, g);
  rect(x - 3, y - r + 7, 6, r * .36, { rx: 2, fill: "#66686b" }, g);
  const d = hitTarget(x - r - 6, y - r - 6, 2 * r + 12, 2 * r + 12, { role: "slider", "aria-label": name, "aria-valuemin": 0, "aria-valuemax": labels.length - 1 }, "knob");
  let i, base, dir = 1;
  const set = (n, notify = true) => {
    n = clamp(Math.round(n), 0, labels.length - 1);
    if (n === i) return;
    i = n;
    g.setAttribute("transform", `rotate(${angles[i]} ${x} ${y})`);
    d.setAttribute("aria-valuenow", i); d.setAttribute("aria-valuetext", labels[i]);
    if (notify) H.onSelector(id, i, labels[i]);
  };
  set(initial, false);
  // a tap steps one position, turning back at each end
  const tap = () => { if (i === labels.length - 1) dir = -1; if (i === 0) dir = 1; set(i + dir); };
  drag(d, () => { base = i; }, (dist) => set(base + dist / 30), tap);
  d.addEventListener("wheel", (e) => { e.preventDefault(); set(i - Math.sign(e.deltaY)); }, { passive: false });
  d.addEventListener("keydown", (e) => {
    const step = { ArrowUp: 1, ArrowRight: 1, ArrowDown: -1, ArrowLeft: -1 }[e.key];
    if (step) { e.preventDefault(); set(i + step); }
  });
  api.selectors[id] = { set: (n) => set(n, false), get: () => i };
}
for (const [n, x, y] of [[1, 499, 462], [2, 514, 411], [3, 551, 375], [4, 603, 361], [5, 654, 374], [6, 691, 411], [7, 705, 462]])
  tag(x - 11, y - 12, 22, 24, n, 19);
path("M487 462H477V411H502M466 437H477");
path("M538 375H480V361H590M469 368H480");
path("M667 374H717V411H704M717 393H726");
path("M717 462H725");
for (const [s, x, y] of [["I", 463, 437], ["II", 459, 368], ["III", 742, 393], ["IV", 741, 462]]) text(x, y, s, 22);
selector("group", "Track / pattern group", 598, 462, 66, [-90, -60, -30, 0, 30, 60, 90],
  ["1 (I)", "2 (I)", "3 (II)", "4 (II)", "5 (III)", "6 (III)", "7 (IV)"], 0);

tag(985, 382, 69, 23, "WRITE", 21, 55); tag(1010, 430, 48, 23, "PLAY", 21, 38);
path("M1055 393H1077V441H1059M1077 417H1087");
tag(1086, 405, 73, 23, "TRACK", 21, 58);
text(1034, 489, "PLAY", 21, { w: 39 }); text(1021, 537, "WRITE", 21, { w: 50 });
path("M1058 489H1071V537H1050M1071 513H1081");
text(1120, 513, "PATTERN", 21, { w: 74 });
selector("mode", "Mode", 928, 464, 72, [45, 75, 105, 135], ["Track write", "Track play", "Pattern play", "Pattern write"], 0);

// ------------------------------------------------------------------ slide switches
function toggle(id, name, x, y, labels, initial) {
  rect(x, y, 72, 29, { rx: 4, fill: "#1a1b1d" });
  const k = rect(x + 3, y + 2, 38, 25, { rx: 2, fill: "#36383b", stroke: "#000" });
  const ridges = path("", { stroke: "#111", "stroke-width": 2 });
  const d = hitTarget(x - 14, y - 22, 100, 72, { role: "switch", "aria-label": name });
  let i;
  const set = (n, notify = true) => {
    if (n === i) return;
    i = n;
    const kx = x + 3 + i * 28;
    k.setAttribute("x", kx);
    ridges.setAttribute("d", [9, 16, 23, 30].map((o) => `M${kx + o} ${y + 4}v21`).join(""));
    d.setAttribute("aria-checked", !!i); d.title = labels[i];
    if (notify) H.onSwitch(id, i, labels[i]);
  };
  set(initial, false);
  d.addEventListener("click", () => set(1 - i));
  d.addEventListener("keydown", (e) => { if (e.key === " " || e.key === "Enter") { e.preventDefault(); set(1 - i); } });
  api.switches[id] = { set: (n) => set(n, false), get: () => i };
}
toggle("waveform", "Waveform: saw / square", 308, 447, ["saw", "square"], 0);
path("M260 470V453L287 470V455", { "stroke-width": 3 });
path("M393 470V455H402V470H411V455H420V470H428", { "stroke-width": 3 });
toggle("distortionOn", "Distortion off / on", 1624, 447, ["off", "on"], 0);
text(1592, 464, "OFF", 22, { w: 34 }); text(1722, 464, "ON", 22, { w: 26 });

// ------------------------------------------------------------------ jacks
for (const [id, x, l1, l2, down] of [["filterIn", 1048, "FILTER", "IN", 1], ["syncIn", 1144, "SYNC", "IN", 1],
  ["cvOut", 1240, "CV", "OUT"], ["gateOut", 1336, "GATE", "OUT"], ["phones", 1433, "PHONES", ""]]) {
  path(down ? `M${x - 6} 119h12l-6 9Z` : `M${x - 6} 128h12l-6-9Z`, { fill: INK, stroke: "none" });
  el("circle", { cx: x, cy: 161, r: 28, fill: "#161719" });
  el("circle", { cx: x, cy: 161, r: 17, fill: "#3b3a38", stroke: "#8d8577", "stroke-width": 3 });
  el("circle", { cx: x, cy: 161, r: 9, fill: "#050505" });
  text(x, 207, l1, 17); if (l2) text(x, 224, l2, 17);
  const d = hitTarget(x - 34, 127, 68, 68, { role: "button", "aria-label": `${l1} ${l2} jack` });
  d.style.borderRadius = "50%";
  d.addEventListener("click", () => H.onJack(id));
  d.addEventListener("keydown", (e) => { if (e.key === " " || e.key === "Enter") { e.preventDefault(); H.onJack(id); } });
}

// ------------------------------------------------------------------ badge
el("circle", { cx: 1363, cy: 328, r: 10, fill: "#ffd83a", filter: "drop-shadow(0 0 6px #ffd83a)" });
path("M1356 389Q1363 379 1370 389L1419 470Q1423 480 1412 480H1314Q1303 480 1307 470Z", { "stroke-width": 5 });
const ear = el("g", { transform: "rotate(-28 1360 447)" });
path("M1343 431C1400 424 1398 470 1343 467C1372 462 1378 438 1343 431Z", { fill: INK, stroke: "none" }, ear);
el("circle", { cx: 1350, cy: 456, r: 7 }, ear);
text(1361, 516, "behringer", 44, { w: 196, weight: 600, family: "Barlow, Arial, sans-serif" });

// ------------------------------------------------------------------ lower panel printing
// left column
box(30, 599, 195, 152, 8);
box(37, 605, 56, 30, 2); text(65, 620, "D.C.", 24, { family: "'Times New Roman', serif", style: "italic" });
box(98, 605, 118, 30, 2); text(157, 620, "BAR RESET", 22, { w: 106 });
text(126, 658, "CLEAR", 21, { w: 58 });
black(30, 753, 194, 225, 12);
rect(160, 746, 62, 28, { fill: PAPER, stroke: INK, "stroke-width": 2.5 }); text(191, 760, "RAND", 21, { w: 48 });
path("M178 712H193V742"); path("M193 778V840H178", { stroke: PAPER }); el("circle", { cx: 178, cy: 712, r: 5 }); el("circle", { cx: 178, cy: 840, r: 5, fill: PAPER });
text(126, 915, "START / STOP", 21, { w: 122, fill: PAPER });
// pitch mode, function
tag(236, 593, 222, 33, "PITCH MODE", 25, 138);
path("M236 753H458M225 599V972M466 599V832");
text(315, 776, "FUNCTION", 25, { w: 114, weight: 700 });
text(411, 806, "NORMAL", 19, { w: 78 }); text(411, 826, "MODE", 19, { w: 52 });
tag(260, 904, 52, 31, "BAR", 21, 38);
// keyboard
black(474, 593, 856, 33, 4);
for (const [s, x] of [["C", 520], ["C♯", 581], ["D", 629], ["D♯", 689], ["E", 738], ["F", 847], ["F♯", 908], ["G", 956], ["G♯", 1018], ["A", 1065], ["A♯", 1127], ["B", 1174], ["C", 1283]])
  text(x, 609, s, 21, { fill: PAPER });
for (const [s, x, w] of [["INT", 520, 30], ["MIDI", 629, 39], ["USB", 738, 37], ["TRIG", 842, 43], ["1PPS", 956, 37], ["2PPQ", 1064, 40], ["24PPQ", 1189, 59], ["48PPQ", 1283, 61]])
  text(x, 646, s, 21, { w });
// dividers between the white keys: full height where no black key sits above
for (const x of [793, 1229]) path(`M${x} 626V883`);
for (const x of [574, 684, 902, 1011, 1120]) path(`M${x} 798V883`);
for (const x of [574, 684, 793, 902, 1011, 1120, 1229]) path(`M${x - 10} 893Q${x} 893 ${x} 883Q${x} 893 ${x + 10} 893`);
path("M476 893H564M584 893H674M694 893H783M803 893H892M912 893H1001M1021 893H1110M1130 893H1219M1239 893H1328M476 893Q466 893 466 883M1338 599V933");
box(349, 897, 981, 38, 8); text(411, 916, "PATTERN", 20, { w: 84 });
for (const [i, x] of [520, 628, 738, 847, 956, 1065, 1174, 1283].entries()) text(x, 916, i + 1, 20);
path("M224 940H466");
text(411, 963, "SELECTOR", 25, { w: 118, weight: 700 });
for (const [s, x] of [["1", 520], ["2", 628], ["3", 738], ["4", 847], ["5", 956], ["6", 1065], ["7", 1174], ["8", 1283], ["9", 1391], ["0", 1502], ["100", 1611], ["200", 1720]])
  tag(x - 25, 952, 50, 29, s, 23);
for (const [s, x, w] of [["DEL", 574, 42], ["INS", 683, 36], ["CH", 901, 40], ["CPY", 1012, 42], ["PST", 1119, 41]]) tag(x - w / 2, 936, w, 27, s, 20);
// time mode
tag(1345, 593, 425, 33, "TIME MODE", 25, 124);
path("M1345 599V940M1777 599V978M1453 629V652M1453 697V893M1556 629V652M1556 697V893M1666 629V652M1666 697V893");
el("circle", { cx: 1374, cy: 683, r: 8 }); el("circle", { cx: 1482, cy: 683, r: 7, fill: "none", stroke: INK, "stroke-width": 2.5 });
function note(x, y) { el("ellipse", { cx: x, cy: y, rx: 9, ry: 7, transform: `rotate(-20 ${x} ${y})` }); path(`M${x + 8} ${y}V${y - 36}q2 8 11 16`, { "stroke-width": 3 }); }
note(1406, 692); note(1515, 692); path("M1488 703Q1500 710 1514 701");
path("M1576 686H1595", { "stroke-width": 3 }); path("M1627 710L1637 665M1636 669q-7 12-16 5M1631 690q-7 12-16 5", { "stroke-width": 3.5 });
el("circle", { cx: 1620, cy: 673, r: 4 }); el("circle", { cx: 1615, cy: 694, r: 4 });
box(1347, 713, 202, 44, 9); text(1448, 724, "TRANSPOSE", 17, { w: 87 }); path("M1355 735H1541M1448 737V757");
text(1392, 746, "DOWN", 17, { w: 45 }); text(1501, 746, "UP", 17);
box(1564, 713, 206, 44, 9); path("M1666 713V757");
text(1615, 735, "ACCENT", 20, { w: 74 }); text(1717, 735, "SLIDE", 20, { w: 52 });
box(1564, 896, 206, 40, 6); path("M1666 896V916M1572 916H1762");
text(1611, 906, "A", 15); text(1720, 906, "B", 15); text(1667, 927, "PATTERN SECTION", 16, { w: 138 });
text(1392, 917, "STEP", 21, { w: 46 });
for (const x of [1488, 1503, 1518]) { el("ellipse", { cx: x - 3, cy: 919, rx: 5, ry: 4 }); path(`M${x + 1} 919V901`); }
path("M1489 901H1519M1486 923v7h9M1518 923v7h-9"); text(1502, 930, "3", 16);
// right column
box(1783, 594, 192, 154, 8);
box(1851, 598, 55, 34, 2); text(1878, 615, "S", 30, { family: "'Times New Roman', serif", style: "italic" });   // segno, drawn: few fonts have the glyph
path("M1866 627L1890 603", { "stroke-width": 2 }); el("circle", { cx: 1867, cy: 610, r: 2.5 }); el("circle", { cx: 1889, cy: 620, r: 2.5 });
text(1878, 659, "BACK", 21, { w: 49 });
black(1782, 758, 195, 220, 12);
rect(1783, 749, 60, 28, { fill: PAPER, stroke: INK, "stroke-width": 2.5 }); text(1813, 763, "SYNC", 21, { w: 46 });
path("M1825 717H1811V746"); el("circle", { cx: 1825, cy: 717, r: 5 });
path("M1811 778V846H1825", { stroke: PAPER }); el("circle", { cx: 1825, cy: 846, r: 5, fill: PAPER });
rect(1849, 764, 62, 30, { fill: "none", stroke: PAPER, "stroke-width": 2 }); text(1880, 779, "D.S.", 24, { fill: PAPER, family: "'Times New Roman', serif", style: "italic" });
rect(1810, 902, 140, 30, { fill: "none", stroke: PAPER, "stroke-width": 2 }); text(1880, 917, "WRITE / NEXT", 21, { w: 124, fill: PAPER });
text(1880, 948, "TAP", 21, { w: 34, fill: PAPER });

// ------------------------------------------------------------------ LEDs
function led(id, x, y) { api.leds[id] = el("circle", { cx: x, cy: y, r: 10.5, class: "led", stroke: "#e9eaea", "stroke-width": 3 }); }
api.setLed = (id, on) => api.leds[id]?.classList.toggle("lit", !!on);

// ------------------------------------------------------------------ buttons and keys
const releaseAll = [];
function button(id, key, name, x, y, w, h, hit, dark = false) {
  const g = el("g");
  rect(x - 3, y - 3, w + 6, h + 6, { rx: 4, fill: dark ? "#000" : "#55575a" }, g);
  const cap = el("g", { class: "cap" }, g);
  rect(x, y, w, h, { rx: 3, class: "face", fill: dark ? "#161718" : "url(#button)" }, cap);
  rect(x + 3, y + 3, w - 6, h - 8, { rx: 2, fill: "none", stroke: dark ? "#333537" : "#f8f9f9", "stroke-width": 2 }, cap);
  const d = hitTarget(...hit, { role: "button", "aria-label": name, "aria-pressed": "false", "data-id": id });
  const by = new Set();       // pointers / keyboard / latch currently holding it
  let down = false;
  const sync = () => {
    const now = by.size > 0;
    g.classList.toggle("held", now); g.classList.toggle("latched", by.has("latch"));
    d.setAttribute("aria-pressed", now);
    if (now !== down) { down = now; H[now ? "onButtonDown" : "onButtonUp"](id, key); }
  };
  const press = (who) => { by.add(who); sync(); }, release = (who) => { if (by.delete(who)) sync(); };
  // Shift-click or right-click holds a button down until clicked again (for two-button combos with a mouse)
  d.addEventListener("pointerdown", (e) => {
    e.preventDefault(); d.focus({ preventScroll: true, focusVisible: false });
    if (by.has("latch")) return release("latch");
    if (e.shiftKey || e.button === 2) return press("latch");
    if (e.button) return;
    d.setPointerCapture(e.pointerId); press(e.pointerId);
  });
  for (const ev of ["pointerup", "pointercancel", "lostpointercapture"]) d.addEventListener(ev, (e) => release(e.pointerId));
  d.addEventListener("keydown", (e) => { if (e.key === " " || e.key === "Enter") { e.preventDefault(); if (!e.repeat) press("kbd"); } });
  d.addEventListener("keyup", (e) => { if (e.key === " " || e.key === "Enter") release("kbd"); });
  d.addEventListener("blur", () => release("kbd"));
  releaseAll.push(() => { by.clear(); sync(); });
}
window.addEventListener("blur", () => releaseAll.forEach((f) => f()));

button("clear", 0, "Clear", 83, 687, 87, 50, [44, 672, 126, 74]);
button("startStop", 1, "Start / stop", 83, 800, 84, 82, [44, 784, 160, 150]); led("startStop", 126, 773);
button("pitchMode", 2, "Pitch mode", 305, 687, 86, 50, [270, 660, 156, 90]); led("pitchMode", 348, 645);
button("function", 3, "Function", 260, 798, 50, 87, [240, 784, 100, 116]); led("function", 410, 774);
for (const [id, key, name, x, num] of [["c", 4, "C", 520, "1"], ["d", 6, "D", 628, "2"], ["e", 8, "E", 737, "3"], ["f", 9, "F", 847, "4"],
  ["g", 11, "G", 956, "5"], ["a", 13, "A", 1065, "6"], ["b", 15, "B", 1174, "7"], ["c2", 16, "High C", 1283, "8"],
  ["down", 17, "Step / transpose down (9)", 1392, ""], ["up", 18, "Triplet / transpose up (0)", 1502, ""],
  ["accentKey", 19, "Accent (100, pattern section A)", 1611, ""], ["slide", 21, "Slide (200, pattern section B)", 1720, ""]]) {
  button(id, key, num ? `${name}, pattern ${num}` : name, x - 25, 798, 50, 86, [x - 50, 764, 100, 170]);
  led(id, x, 774);
}
for (const [id, key, name, x] of [["cs", 5, "C sharp (delete)", 576], ["ds", 7, "D sharp (insert)", 685], ["fs", 10, "F sharp (channel)", 902],
  ["gs", 12, "G sharp (copy)", 1011], ["as", 14, "A sharp (paste)", 1120]]) {
  black(x - 34, 660, 68, 138, 5);
  button(id, key, name, x - 26, 670, 52, 83, [x - 40, 630, 80, 132], true);
  led(id, x, 645);
}
for (const [s, x, w] of [["DEL", 574, 37], ["INS", 684, 33], ["CH", 901, 27], ["COPY", 1011, 49], ["PASTE", 1121, 54]]) text(x, 772, s, 21, { w, fill: PAPER, weight: 700 });
button("timeMode", 20, "Time mode", 1678, 646, 85, 49, [1670, 630, 105, 82]); led("timeMode", 1556, 645);
button("back", 22, "Back", 1835, 688, 87, 50, [1826, 672, 130, 76]);
button("writeNext", 23, "Write / next (tap)", 1838, 800, 84, 84, [1812, 784, 150, 150]);

document.getElementById("stay").addEventListener("click", () => document.getElementById("rotate").classList.add("dismissed"));
})();
