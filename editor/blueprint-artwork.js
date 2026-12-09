const thumbnails = new Map();
const CACHE_LIMIT = 192;
const LONG_EDGE = 256;
const INK = "#101b29";
const BLACK = "#172233";
const SILVER = ["#52657e", "#d7e4e6", "#8faab7", "#34495c"];
const GRAPHITE = ["#182336", "#8294a8", "#526981", "#24374b"];
const WARM = ["#6c3d36", "#eed2a1", "#bc8063", "#704737"];
const TEAL = ["#274751", "#bbdfd1", "#60979e", "#305564"];
const PURPLE = ["#34334d", "#dacebb", "#7d769a", "#464259"];
const GOLD = "#eabd72";
const GREEN = "#92d1b9";
const BLUE = "#abd1ed";
let buffer;

function metal(ctx, left, right, stops = SILVER) {
  const fill = ctx.createLinearGradient(left, 0, right, 0);
  stops.forEach((color, index) => fill.addColorStop([0, .25, .59, 1][index], color));
  return fill;
}

function outline(ctx, points, fill, stroke = INK, width = 2) {
  ctx.beginPath();
  points.forEach(([x, y], index) => index ? ctx.lineTo(x, y) : ctx.moveTo(x, y));
  ctx.closePath();
  ctx.fillStyle = fill;
  ctx.fill();
  if (stroke) {
    ctx.strokeStyle = stroke;
    ctx.lineWidth = width;
    ctx.stroke();
  }
}

function trace(ctx, points, color, width = 2, join = "round") {
  ctx.beginPath();
  points.forEach(([x, y], index) => index ? ctx.lineTo(x, y) : ctx.moveTo(x, y));
  ctx.strokeStyle = color;
  ctx.lineWidth = width;
  ctx.lineJoin = join;
  ctx.lineCap = "round";
  ctx.stroke();
}

function plate(ctx, x, y, w, h, fill, trim = INK, bevel = 3) {
  const c = Math.min(bevel, w / 3, h / 3);
  outline(ctx, [[x + c, y], [x + w - c, y], [x + w, y + c], [x + w, y + h - c],
    [x + w - c, y + h], [x + c, y + h], [x, y + h - c], [x, y + c]], fill, trim);
}

function disc(ctx, x, y, radiusX, radiusY, fill, stroke = INK, width = 2) {
  ctx.beginPath();
  ctx.ellipse(x, y, radiusX, radiusY, 0, 0, 2 * Math.PI);
  ctx.fillStyle = fill;
  ctx.fill();
  if (stroke) {
    ctx.strokeStyle = stroke;
    ctx.lineWidth = width;
    ctx.stroke();
  }
}

function bolts(ctx, xValues, y, color = "#d3d8cd") {
  for (const x of xValues) disc(ctx, x, y, 1.8, 2.1, color, INK, .8);
}

function pipe(ctx, points, color = GOLD, width = 3) {
  trace(ctx, points, INK, width + 2.5);
  trace(ctx, points, color, width);
}

function mount(ctx, x, y, w, h, tint = SILVER) {
  plate(ctx, x, y, w, h, metal(ctx, x, x + w, tint));
  trace(ctx, [[x + 6, y + 2.8], [x + w - 6, y + 2.8]], "#dae3d499", 1.1);
  if (h >= 9) bolts(ctx, [x + 9, x + w - 9], y + h / 2);
}

function bell(ctx, x, y, width, height, profile, palette, rings) {
  const radius = width / 2;
  const side = profile.map(([v, w]) => [x + radius * w, y + v * height]);
  const other = profile.toReversed().map(([v, w]) => [x - radius * w, y + v * height]);
  outline(ctx, [...side, ...other], metal(ctx, x - radius, x + radius, palette), INK, 2.2);
  for (const [fraction, relativeWidth] of rings) {
    const level = y + height * fraction;
    const reach = radius * relativeWidth;
    trace(ctx, [[x - reach, level], [x, level + .9], [x + reach, level]], "#121e2bbd", 2);
    trace(ctx, [[x - reach * .84, level + 1.6], [x + reach * .78, level + 1.6]], "#cfdbd85c", .8);
  }
  const top = radius * profile[0][1];
  const edge = radius * profile.at(-1)[1];
  trace(ctx, [[x - top, y], [x + top, y]], "#e4dbc4a0", 1.4);
  trace(ctx, [[x - edge, y + height - .6], [x + edge, y + height - .6]], "#182534", 2.8);
}

const BELLS = {
  flare: [[0, .40], [.19, .53], [.60, .82], [1, 1]],
  extended: [[0, .24], [.28, .53], [.66, .80], [.94, .91], [1, 1]],
  tapered: [[0, .49], [.22, .63], [.61, .86], [1, 1]],
  short: [[0, .68], [.42, .73], [.86, .97], [1, 1]],
};
const ENGINE_DESIGNS = {
  "Engine Frontier": { head: "shroud", bell: "extended", split: 29, color: TEAL, trim: GREEN },
  "Engine Hawk": { head: "struts", bell: "flare", split: 52, color: GRAPHITE, trim: GOLD },
  "Titan Engine": { head: "frame", bell: "tapered", split: 41, color: GRAPHITE, trim: BLUE },
  "Engine Titan": { head: "frame", bell: "tapered", split: 38, color: GRAPHITE, trim: GOLD },
  "Engine Valiant": { head: "pipes", bell: "extended", split: 40, color: PURPLE, trim: GOLD },
  "Engine Valiant Double": { head: "manifold", bell: "extended", split: 33, color: PURPLE, trim: BLUE, count: 2 },
  "Engine Kolibri": { head: "ring", bell: "extended", split: 36, color: TEAL, trim: GREEN },
  "Engine Peregrine": { head: "frame", bell: "flare", split: 44, color: WARM, trim: GOLD },
  "Albatross Engine": { head: "manifold", bell: "extended", split: 23, color: TEAL, trim: BLUE, count: 2 },
  "Cerberus Engine": { head: "manifold", bell: "short", split: 43, color: GRAPHITE, trim: GOLD, count: 3 },
  "Harrier Engine": { head: "struts", bell: "short", split: 35, color: TEAL, trim: BLUE },
  "Hornet Engine": { head: "pipes", bell: "short", split: 52, color: WARM, trim: GOLD },
  "Kinglet Engine": { head: "ring", bell: "short", split: 52, color: PURPLE, trim: BLUE },
  "Martin Engine": { head: "manifold", bell: "short", split: 52, color: TEAL, trim: GREEN, count: 2 },
  "Osprey Engine": { head: "shroud", bell: "extended", split: 19, color: PURPLE, trim: BLUE },
  "Sparrow Engine": { head: "pipes", bell: "tapered", split: 46, color: TEAL, trim: GOLD },
  "A Eng Center": { head: "frame", bell: "tapered", split: 44, color: WARM, trim: GOLD },
  "A Eng Side": { head: "struts", bell: "flare", split: 49, color: WARM, trim: BLUE },
  "R Engine": { head: "ring", bell: "short", split: 35, color: WARM, trim: GREEN },
};

function engineHead(ctx, head, split, trim) {
  const center = split / 2 + 4;
  if (head === "shroud") {
    outline(ctx, [[8, 2], [92, 2], [83, split * .73], [65, split], [35, split], [17, split * .73]],
      metal(ctx, 8, 92, SILVER));
    plate(ctx, 34, 9, 32, Math.max(4, split - 20), BLACK);
    trace(ctx, [[22, 9], [31, split - 5], [69, split - 5], [78, 9]], trim, 2.5);
    return;
  }
  mount(ctx, 3, 2, 94, head === "manifold" ? 13 : 8);
  const chamberWidth = head === "ring" ? 47 : 32;
  const chamberX = (100 - chamberWidth) / 2;
  plate(ctx, chamberX, 10, chamberWidth, split - 9,
    metal(ctx, chamberX, chamberX + chamberWidth, head === "pipes" ? WARM : SILVER), INK, 5);
  trace(ctx, [[chamberX + 4, center], [100 - chamberX - 4, center]], "#e9f1d996", 1.7);
  if (head === "struts") {
    for (const x of [13, 79]) {
      plate(ctx, x, 10, 8, split - 20, metal(ctx, x, x + 8, GRAPHITE));
      pipe(ctx, [[x + 4, split - 10], [x + 4, split - 4], [x + (x < 50 ? 20 : -12), split - 2]], trim, 2.6);
    }
  } else if (head === "frame") {
    pipe(ctx, [[14, 12], [31, split - 4], [69, split - 4], [86, 12]], BLUE, 3.5);
    pipe(ctx, [[20, center], [80, center]], trim, 2.4);
  } else if (head === "pipes") {
    pipe(ctx, [[26, 10], [15, 17], [15, split - 6], [37, split - 6]], trim, 4);
    pipe(ctx, [[62, 15], [84, 17], [87, center], [76, split - 4], [63, split - 4]], "#98bcb3", 4);
    mount(ctx, 76, 11, 15, 8, TEAL);
  } else if (head === "ring") {
    mount(ctx, 20, center - 4, 60, 8, GRAPHITE);
    bolts(ctx, [29, 50, 71], center, trim);
  } else {
    pipe(ctx, [[18, 15], [18, center], [82, center], [82, 15]], trim, 4);
    mount(ctx, 9, split - 9, 82, 10, GRAPHITE);
  }
}

function drawEngine(ctx, entry) {
  if (entry.id === "Placeholder ION") {
    mount(ctx, 9, 2, 82, 14, TEAL);
    plate(ctx, 4, 17, 92, 76, metal(ctx, 4, 96, GRAPHITE), INK, 12);
    disc(ctx, 50, 61, 32, 27, "#1c3a50", BLUE, 3);
    disc(ctx, 50, 61, 23, 19, "#285372", "#62b4e0", 2);
    for (const x of [39, 50, 61]) trace(ctx, [[x, 49], [x, 73]], "#bcf0e3", 1.8);
    for (const y of [55, 62, 69]) trace(ctx, [[36, y], [64, y]], "#8abed6", 1.5);
    return;
  }
  const design = ENGINE_DESIGNS[entry.id] ?? ENGINE_DESIGNS["Engine Hawk"];
  const count = design.count ?? 1;
  const nozzleWidth = count > 1 ? 90 / count : 90;
  const profile = BELLS[design.bell];
  engineHead(ctx, design.head, design.split, design.trim);
  for (let index = 0; index < count; index++) {
    const x = 50 + (index - (count - 1) / 2) * nozzleWidth;
    bell(ctx, x, design.split, nozzleWidth, 97 - design.split, profile, design.color,
      [[.26, profile[1][1] * .84], [.49, profile[2][1] * .86], [.70, profile[2][1]], [.86, .85]]);
    const cap = count > 1 ? nozzleWidth * .51 : 48;
    mount(ctx, x - cap / 2, design.split - 4, cap, 9, design.head === "pipes" ? WARM : SILVER);
  }
}

function drawTank(ctx, entry) {
  const fairing = entry.id === "Fairing";
  const sided = entry.id === "Side Fuselage";
  const historical = /^(A|R) /.test(entry.id);
  const walls = historical ? WARM : fairing ? TEAL : SILVER;
  const left = sided ? 13 : 2;
  plate(ctx, left, 7, 97 - left, 86, metal(ctx, left, 98, walls), INK, 6);
  mount(ctx, left + 1, 3, 96 - left, 13, historical ? GRAPHITE : SILVER);
  mount(ctx, left + 1, 84, 96 - left, 13, historical ? GRAPHITE : SILVER);
  if (fairing || sided) {
    trace(ctx, [[53, 17], [53, 83]], "#355264", 3);
    for (const y of [31, 70]) plate(ctx, 45, y, 17, 7, GOLD, INK, 2);
  } else {
    trace(ctx, [[71, 19], [71, 80]], "#172c4060", 1.3);
    plate(ctx, 65, 31, 13, 34, historical ? "#6b4d48" : "#3e687b", INK);
    for (const y of [40, 50, 59]) trace(ctx, [[68, y], [75, y]], historical ? GOLD : "#bce0cf", 1.6);
  }
}

const BOOSTER_STYLES = {
  "Basilisk Booster": [TEAL, 1], "Behemoth Booster": [PURPLE, 1], "Centaur Booster": [WARM, 2],
  "Chimera Booster": [PURPLE, 3], "Gargantua Booster": [GRAPHITE, 4], "Manticore Booster": [TEAL, 3],
  "Minotaur Booster": [SILVER, 3], "Pegasus Booster": [WARM, 1], "Python Booster": [TEAL, 2],
};

function drawBooster(ctx, entry) {
  const [palette, seams] = BOOSTER_STYLES[entry.id] ?? [GRAPHITE, 2];
  outline(ctx, [[18, 14], [34, 3], [69, 3], [91, 14], [98, 80], [82, 87], [17, 87], [2, 80]],
    metal(ctx, 2, 98, palette), INK, 2.4);
  mount(ctx, 12, 76, 76, 10, SILVER);
  for (let i = 1; i <= seams; i++) {
    const y = 13 + i * 60 / (seams + 1);
    trace(ctx, [[8, y], [92, y]], "#1425359c", 2);
    trace(ctx, [[12, y + 2], [88, y + 2]], "#d6e8df82", 1);
  }
  trace(ctx, [[23, 16], [20, 75]], "#f0e5c781", 1.8);
  bell(ctx, 50, 86, 60, 11, BELLS.short, GRAPHITE, [[.66, .82]]);
}

function drawFairing(ctx, entry) {
  const side = entry.id.includes("Side");
  const round = entry.id.includes("Round");
  const tower = entry.id === "RA LES";
  const tip = side ? 24 : 50;
  ctx.beginPath();
  ctx.moveTo(3, 94);
  ctx.bezierCurveTo(5, 51, tip - 25, round ? 9 : 28, tip - 9, 4);
  ctx.quadraticCurveTo(tip, -1, tip + 8, 4);
  ctx.bezierCurveTo(tip + 26, round ? 13 : 40, 90, 60, 97, 94);
  ctx.closePath();
  ctx.fillStyle = metal(ctx, 3, 97, tower ? WARM : SILVER);
  ctx.fill();
  ctx.strokeStyle = INK;
  ctx.lineWidth = 2.4;
  ctx.stroke();
  pipe(ctx, [[tip, 9], [side ? 31 : 50, 47], [50, 85]], tower ? GOLD : "#8eb6b7", 1.8);
  mount(ctx, 2, 87, 96, 10, tower ? GRAPHITE : TEAL);
  if (tower) bolts(ctx, [28, 50, 72], 79, GOLD);
}

function drawCapsule(ctx, entry) {
  const lander = entry.id === "Lander Can";
  const probe = entry.id.includes("Probe");
  const historical = entry.id === "RA Capsule";
  const top = lander ? 23 : probe ? 10 : 29;
  const paint = historical ? PURPLE : lander ? TEAL : SILVER;
  outline(ctx, [[top + 10, 3], [90 - top, 3], [100 - top, 13], [95, 59], [98, 82], [88, 95],
    [12, 95], [2, 82], [5, 59], [top, 13]], metal(ctx, 2, 98, paint), INK, 2.4);
  const gasket = historical ? WARM : GRAPHITE;
  mount(ctx, 3, 82, 94, 13, gasket);
  if (probe) {
    plate(ctx, 18, 28, 64, 43, BLACK, INK, 7);
    disc(ctx, 50, 49, 17, 12, "#37596a", "#9ec6db", 2);
    disc(ctx, 50, 49, 7, 5, "#b0dfcb");
    return;
  }
  plate(ctx, 26, 30, 48, 20, BLACK, INK, 4);
  plate(ctx, 30, 34, 17, 12, "#376077", null, 3);
  plate(ctx, 53, 34, 17, 12, "#82abb5", null, 3);
  plate(ctx, 35, 57, 30, 20, historical ? "#665a68" : "#687e89", INK, 4);
  trace(ctx, [[42, 62], [58, 62]], GOLD, 1.5);
}

function drawAttachment(ctx, entry) {
  const id = entry.id;
  if (id.includes("Heat Shield")) {
    outline(ctx, [[3, 12], [97, 12], [91, 47], [73, 76], [50, 93], [27, 76], [9, 47]],
      metal(ctx, 3, 97, WARM), INK, 2.2);
    trace(ctx, [[9, 28], [91, 28]], "#eed2a3", 4);
    if (id.includes("Hollow")) plate(ctx, 33, 17, 34, 30, BLACK);
  } else if (id.includes("Docking")) {
    plate(ctx, 5, 56, 90, 37, metal(ctx, 5, 95, GRAPHITE), INK, 8);
    plate(ctx, 17, 13, 66, 54, metal(ctx, 17, 83, TEAL), INK, 8);
    plate(ctx, 27, 24, 46, 22, BLACK, INK, 8);
    bolts(ctx, [16, 84], 72, GOLD);
  } else {
    plate(ctx, 3, 11, 94, 77, "#213345", INK, 5);
    for (let x = 15; x < 85; x += 18) {
      pipe(ctx, [[x - 5, 29], [x + 7, 69], [x + 13, 29]], id.includes("New") ? "#a6d6bc" : GOLD, 3);
    }
    mount(ctx, 2, 4, 96, 18, TEAL);
    mount(ctx, 2, 78, 96, 18, SILVER);
  }
}

function drawSolar(ctx, entry) {
  const large = entry.id.endsWith("3");
  const panels = large ? 5 : 3;
  plate(ctx, 16, 3, 82, 94, metal(ctx, 16, 98, WARM), INK, 4);
  plate(ctx, 23, 8, 69, 84, "#141f39", INK, 2);
  for (let row = 0; row < panels; row++) {
    const y = 11 + row * 78 / panels;
    const h = 78 / panels - 2;
    for (const [x, color] of [[27, "#4777b4"], [48, "#638ad0"], [69, "#3b60a3"]]) {
      plate(ctx, x, y, 19, h, color, null, 1);
      trace(ctx, [[x + 2, y + h * .51], [x + 16, y + h * .51]], "#a8c8f282", 1);
    }
  }
  mount(ctx, 2, 36, 18, 27, SILVER);
  trace(ctx, [[11, 42], [11, 56]], GOLD, 2);
}

function drawWheel(ctx, entry) {
  disc(ctx, 50, 50, 47, 47, "#1d2a3b", "#0a111b", 2.4);
  disc(ctx, 50, 50, 35, 35, "#40526a", "#91a9b6", 2);
  const count = entry.id === "Wheel Big" ? 8 : 5;
  for (let i = 0; i < count; i++) {
    const a = 2 * Math.PI * i / count;
    const point = (r, d) => [50 + r * Math.cos(a + d), 50 + r * Math.sin(a + d)];
    outline(ctx, [point(34, -.16), point(34, .16), point(14, .23), point(14, -.23)], "#94afbd");
    trace(ctx, [point(42, -.12), point(46, .13)], "#627990", 2.4);
  }
  disc(ctx, 50, 50, 15, 15, metal(ctx, 35, 65, WARM), INK, 2);
  disc(ctx, 50, 50, 5.5, 5.5, BLACK);
}

function drawStrut(ctx) {
  plate(ctx, 2, 5, 96, 90, "#1f3145", INK, 3);
  for (let x = 12; x <= 76; x += 16) {
    pipe(ctx, [[x, 18], [x + 8, 83], [x + 16, 18]], "#7aa7ad", 3);
  }
  trace(ctx, [[5, 19], [95, 19]], "#c0d2ce", 6);
  trace(ctx, [[5, 82], [95, 82]], "#8daab5", 6);
}

function drawUtility(ctx, entry) {
  const id = entry.id;
  if (id.includes("Landing Leg")) {
    mount(ctx, 3, 4, 34, 27, TEAL);
    pipe(ctx, [[23, 24], [53, 51], [71, 83]], "#aec3c6", 14);
    pipe(ctx, [[29, 13], [72, 39], [72, 64], [55, 58]], GOLD, 7);
    disc(ctx, 53, 52, 8, 7, BLACK, BLUE, 2);
    mount(ctx, 34, 83, 62, 13, WARM);
  } else if (id.includes("Parachute")) {
    outline(ctx, [[24, 10], [74, 10], [96, 48], [96, 85], [4, 85], [4, 48]], metal(ctx, 4, 96, TEAL));
    mount(ctx, 3, 77, 94, 16, SILVER);
    plate(ctx, 26, 32, 48, 25, BLACK, INK, 4);
    pipe(ctx, [[34, 43], [44, 39], [56, 39], [66, 43]], GOLD, 3);
    trace(ctx, [[34, 44], [50, 53], [66, 44]], BLUE, 2);
  } else if (id.includes("Fuel Pipe")) {
    const route = id.endsWith("Corner") ? [[18, 91], [18, 48], [37, 23], [89, 23]] : [[49, 8], [49, 92]];
    pipe(ctx, route, "#8bb5bd", 20);
    pipe(ctx, route, "#cee1db", 6);
    mount(ctx, route[0][0] - 16, route[0][1] - 6, 32, 12, WARM);
    const end = route.at(-1);
    mount(ctx, end[0] - 10, end[1] - 6, 20, 12, WARM);
  } else if (id.includes("RCS") || id === "RA Retro") {
    plate(ctx, 21, 20, 58, 63, metal(ctx, 21, 79, TEAL), INK, 8);
    mount(ctx, 32, 33, 36, 21, WARM);
    for (const [x, y] of [[8, 37], [8, 62], [92, 49]]) {
      disc(ctx, x, y, 6, 8, "#102130", "#8ab4bf", 2);
      pipe(ctx, [[x + (x < 50 ? 7 : -7), y], [x < 50 ? 24 : 77, y]], GOLD, 2.8);
    }
  } else if (id === "Crew Seat") {
    plate(ctx, 19, 4, 44, 69, metal(ctx, 19, 63, PURPLE), INK, 8);
    plate(ctx, 15, 60, 64, 22, "#53768e", INK, 6);
    pipe(ctx, [[25, 83], [25, 93], [87, 93]], "#adbec3", 7);
    pipe(ctx, [[27, 56], [78, 56], [78, 73]], GOLD, 4);
  } else if (id.includes("Cover")) {
    const left = id.includes("Left");
    outline(ctx, [[left ? 17 : 38, 5], [left ? 66 : 87, 5], [96, 20], [96, 95], [4, 95], [4, 21]],
      metal(ctx, 4, 96, PURPLE), INK, 2.3);
    trace(ctx, [[31, 17], [31, 84]], BLUE, 4);
    for (const y of [25, 52, 77]) plate(ctx, 56, y, 25, 8, WARM, INK, 2);
  } else if (/Adapter|Bulkhead|Base/.test(id)) {
    outline(ctx, [[18, 4], [82, 4], [88, 45], [98, 74], [95, 95], [5, 95], [2, 74], [12, 45]],
      metal(ctx, 2, 98, TEAL), INK, 2.3);
    mount(ctx, 18, 4, 64, 13, SILVER);
    mount(ctx, 3, 84, 94, 13, WARM);
  } else {
    plate(ctx, 5, 4, 90, 92, metal(ctx, 5, 95, TEAL), INK, 8);
    plate(ctx, 21, 16, 58, 62, BLACK, INK, 6);
    for (const x of [35, 51, 67]) trace(ctx, [[x, 26], [x, 67]], "#95b8b8", 2.5);
    bolts(ctx, [15, 85], 87, GOLD);
  }
}

function draw(ctx, entry) {
  const id = entry.id;
  if (Object.hasOwn(ENGINE_DESIGNS, id) || entry.shape === "engine") drawEngine(ctx, entry);
  else if (id.includes("Booster")) drawBooster(ctx, entry);
  else if (id.includes("Strut")) drawStrut(ctx);
  else if (entry.shape === "tank") drawTank(ctx, entry);
  else if (entry.shape === "capsule") drawCapsule(ctx, entry);
  else if (entry.shape === "fairing") drawFairing(ctx, entry);
  else if (entry.shape === "separator") drawAttachment(ctx, entry);
  else if (entry.shape === "solar") drawSolar(ctx, entry);
  else if (entry.shape === "wheel") drawWheel(ctx, entry);
  else drawUtility(ctx, entry);
}

export function originalBlueprintThumbnail(entry) {
  if (typeof entry?.id !== "string" || !entry.id || !Number.isFinite(entry.w) || !Number.isFinite(entry.h)
      || entry.w <= 0 || entry.h <= 0) return undefined;
  const key = JSON.stringify([entry.id, entry.shape, entry.w, entry.h]);
  if (thumbnails.has(key)) return thumbnails.get(key);
  buffer ??= document.createElement("canvas");
  const dimension = Math.max(entry.w, entry.h);
  buffer.width = Math.max(7, Math.round(entry.w / dimension * LONG_EDGE));
  buffer.height = Math.max(7, Math.round(entry.h / dimension * LONG_EDGE));
  const ctx = buffer.getContext("2d");
  if (!ctx) return undefined;
  ctx.scale(buffer.width / 100, buffer.height / 100);
  ctx.lineJoin = "round";
  draw(ctx, entry);
  const image = buffer.toDataURL("image/png");
  if (thumbnails.size === CACHE_LIMIT) thumbnails.delete(thumbnails.keys().next().value);
  thumbnails.set(key, image);
  return image;
}
