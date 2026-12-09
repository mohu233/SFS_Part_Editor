import { blueprintWorldPoint } from "./blueprint-model.js";
import { connectionThresholds } from "./connection-diagnostics.js";

export const blueprintConnectionThresholds = Object.freeze({
  maxAngle: connectionThresholds.maxAngle,
  maxGap: connectionThresholds.maxGap,
  minOverlap: connectionThresholds.minOverlap,
  snapRadius: connectionThresholds.legacySnapRadius,
  minColliderDepth: .08,
});

const epsilon = 1e-7;
const maxRows = 80;
const maxChecks = 12000;
const maxBroadPhaseVisits = maxChecks * 8;
const maxEdgeChecks = 120000;
const nearbyRange = 1;
const delta = (a, b) => ({ x: a.x - b.x, y: a.y - b.y });
const dot = (a, b) => a.x * b.x + a.y * b.y;
const cross = (a, b) => a.x * b.y - a.y * b.x;
const magnitude = p => Math.hypot(p.x, p.y);
const distance = (a, b) => magnitude(delta(a, b));

function stockGeometry(part, entry, data) {
  if (!entry || entry.id !== part.n) return null;
  const stock = data?.[entry.key];
  if (!stock) return null;
  if (part.n === "Fuel Tank") {
    const original = part.N?.width_original ?? stock.vars.N.width_original;
    const bottom = part.N?.width_a ?? original;
    const top = part.N?.width_b ?? original;
    const height = part.N?.height ?? stock.vars.N.height;
    if (![bottom, top, height].every(n => Number.isFinite(n) && n > 0)) return null;
    // The stock fuel tank's SimplePipe and magnets use the persisted widths and height directly.
    const polygon = [[-bottom / 2, 0], [bottom / 2, 0], [top / 2, height], [-top / 2, height]];
    return { ...stock, colliders: [polygon], points: [[0, 0], [0, height]],
      lines: polygon.map((point, index) => [point, polygon[(index + 1) % polygon.length]]) };
  }
  if (part.n === "Probe" && part.N?.width !== undefined) {
    const width = part.N.width;
    if (!Number.isFinite(width) || width <= .1) return null;
    // All three stock probe pipes use width; the middle keeps a fixed .1 m inset.
    const shift = (width - stock.vars.N.width) / 2;
    const resize = ([x, y]) => [x + Math.sign(x) * shift, y];
    return { ...stock, lines: stock.lines.map(line => line.map(resize)),
      colliders: stock.colliders.map(polygon => polygon.map(resize)) };
  }
  if ((part.n === "Solar Array 2" || part.n === "Solar Array 3") && (part.N?.state ?? 0) !== 0) {
    // The animated panel changes its overlap collider. Its authored mount edges are fixed.
    return { ...stock, colliders: [], complete: false };
  }
  for (const kind of ["N", "B"]) {
    for (const [key, expected] of Object.entries(stock.vars[kind])) {
      const actual = part[kind]?.[key];
      if (actual !== undefined && actual !== expected) return null;
    }
  }
  return stock;
}

function partBox(entry) {
  if (!entry?.bounds) return [];
  const { minX, minY, maxX, maxY } = entry.bounds;
  return [[minX, minY], [maxX, minY], [maxX, maxY], [minX, maxY]];
}

function extent(points) {
  const bounds = { minX: Infinity, minY: Infinity, maxX: -Infinity, maxY: -Infinity };
  for (const p of points) {
    bounds.minX = Math.min(bounds.minX, p.x);
    bounds.minY = Math.min(bounds.minY, p.y);
    bounds.maxX = Math.max(bounds.maxX, p.x);
    bounds.maxY = Math.max(bounds.maxY, p.y);
  }
  return bounds;
}

function finitePoint({ x, y }) {
  return Number.isFinite(x) && Number.isFinite(y);
}

function worldGeometry(part, entry, data, index) {
  const degenerate = part.o?.x === 0 || part.o?.y === 0;
  const stock = degenerate ? null : stockGeometry(part, entry, data);
  const world = ([x, y]) => blueprintWorldPoint(part, { x, y });
  const points = (stock?.points ?? []).map(world);
  const lines = [];
  let finite = points.every(finitePoint);
  for (const [a, b] of stock?.lines ?? []) {
    const start = world(a), end = world(b);
    const axis = delta(end, start), length = magnitude(axis);
    finite &&= finitePoint(start) && finitePoint(end) && Number.isFinite(length);
    if (finite && length > epsilon) lines.push({ start, end, axis: { x: axis.x / length, y: axis.y / length } });
  }
  const polygons = (stock?.colliders ?? []).map(polygon => polygon.map(world));
  finite &&= polygons.every(polygon => polygon.every(finitePoint));
  const colliders = finite ? polygons.map(polygon => ({ polygon, bounds: extent(polygon), convex: isConvex(polygon) })) : [];
  const samples = finite ? [...points, ...lines.flatMap(line => [line.start, line.end]), ...polygons.flat()] : [];
  if (!samples.length) samples.push(...partBox(entry).map(world).filter(finitePoint), part.p);
  return { index, points: finite ? points : [], lines: finite ? lines : [], colliders, bounds: extent(samples),
    complete: Boolean(stock?.complete) && finite, missing: !stock || !finite };
}

function closestOnSegment(p, line) {
  const length = distance(line.end, line.start);
  const travel = Math.max(0, Math.min(length, dot(delta(p, line.start), line.axis)));
  return { x: line.start.x + line.axis.x * travel, y: line.start.y + line.axis.y * travel };
}

function closestBetweenLines(a, b) {
  const determinant = cross(a.axis, b.axis);
  if (Math.abs(determinant) > epsilon) {
    const offset = delta(b.start, a.start);
    const t = cross(offset, b.axis) / determinant;
    const u = cross(offset, a.axis) / determinant;
    if (t >= 0 && t <= distance(a.start, a.end) && u >= 0 && u <= distance(b.start, b.end)) {
      const p = { x: a.start.x + t * a.axis.x, y: a.start.y + t * a.axis.y };
      return { a: p, b: p, gap: 0 };
    }
  }
  let best = null;
  for (const [p, q] of [[a.start, closestOnSegment(a.start, b)], [a.end, closestOnSegment(a.end, b)],
    [closestOnSegment(b.start, a), b.start], [closestOnSegment(b.end, a), b.end]]) {
    const gap = distance(p, q);
    if (!best || gap < best.gap) best = { a: p, b: q, gap };
  }
  return best;
}

function projectedOverlap(a, b, axis) {
  return Math.min(Math.max(a.start[axis], a.end[axis]), Math.max(b.start[axis], b.end[axis])) -
    Math.max(Math.min(a.start[axis], a.end[axis]), Math.min(b.start[axis], b.end[axis]));
}

function compareLines(first, second, matchOnly = false) {
  const { maxAngle, maxGap, minOverlap } = blueprintConnectionThresholds;
  let best = null;
  for (const a of first.lines) {
    for (const b of second.lines) {
      const angle = Math.acos(Math.min(1, Math.abs(dot(a.axis, b.axis)))) * 180 / Math.PI;
      if (matchOnly && angle > maxAngle + epsilon) continue;
      const overlap = Math.max(0, projectedOverlap(a, b, "x"), projectedOverlap(a, b, "y"));
      if (matchOnly && overlap < minOverlap - epsilon) continue;
      const nearest = closestBetweenLines(a, b);
      const aligned = nearest.gap <= maxGap + epsilon && angle <= maxAngle + epsilon && overlap >= minOverlap - epsilon;
      if (matchOnly) {
        if (aligned) return true;
        continue;
      }
      const score = nearest.gap / maxGap + angle / maxAngle + Math.max(0, minOverlap - overlap) / minOverlap;
      if (!best || Number(aligned) > Number(best.aligned) ||
          (aligned === best.aligned && (score < best.score - epsilon ||
            (Math.abs(score - best.score) <= epsilon && overlap > best.overlap)))) {
        best = { ...nearest, first: a, second: b, angle, overlap, aligned, score };
      }
    }
  }
  return best;
}

function comparePoints(first, second) {
  let best = null;
  for (const a of first.points) {
    for (const b of second.points) {
      const gap = distance(a, b);
      if (!best || gap < best.gap) best = { a, b, gap };
    }
  }
  return best;
}

function isConvex(polygon) {
  let winding = 0;
  for (let index = 0; index < polygon.length; index++) {
    const a = polygon[index], b = polygon[(index + 1) % polygon.length], c = polygon[(index + 2) % polygon.length];
    const turn = cross(delta(b, a), delta(c, b));
    if (Math.abs(turn) <= epsilon) continue;
    if (winding && Math.sign(turn) !== winding) return false;
    winding = Math.sign(turn);
  }
  return Boolean(winding);
}

function projectedExtent(polygon, axis) {
  let low = Infinity, high = -Infinity;
  for (const point of polygon) {
    const position = dot(point, axis);
    low = Math.min(low, position);
    high = Math.max(high, position);
  }
  return { low, high };
}

function colliderDistance(a, b) {
  let separation = -Infinity;
  for (const polygon of [a, b]) {
    for (let index = 0; index < polygon.length; index++) {
      const edge = delta(polygon[index], polygon[(index + 1) % polygon.length]);
      const length = magnitude(edge);
      if (length <= epsilon) continue;
      const axis = { x: -edge.y / length, y: edge.x / length };
      const first = projectedExtent(a, axis), second = projectedExtent(b, axis);
      separation = Math.max(separation, first.low < second.low ? second.low - first.high : first.low - second.high);
    }
  }
  return separation;
}

function boundingGap(first, second) {
  return Math.hypot(Math.max(0, first.minX - second.maxX, second.minX - first.maxX),
    Math.max(0, first.minY - second.maxY, second.minY - first.maxY));
}

function colliderMatch(first, second) {
  let possible = false;
  for (const a of first.colliders) {
    for (const b of second.colliders) {
      if (boundingGap(a.bounds, b.bounds) > epsilon) continue;
      // The native fallback tests convex pieces. For an overlapping concave outline,
      // we cannot infer its decomposition from one extracted boundary.
      if (!a.convex || !b.convex) possible = true;
      else if (colliderDistance(a.polygon, b.polygon) <= -blueprintConnectionThresholds.minColliderDepth + epsilon) return true;
    }
  }
  return possible ? null : false;
}

function compare(first, second) {
  const edges = compareLines(first, second);
  const snap = comparePoints(first, second);
  const collision = edges?.aligned ? false : colliderMatch(first, second);
  const method = edges?.aligned ? "surface" : collision ? "overlap" : null;
  const uncertain = !first.complete || !second.complete || collision === null;
  const state = method ? "connected" : uncertain ? "unknown" : "disconnected";
  let message;
  if (method === "surface") message = "连接边满足间隙、夹角和重叠要求";
  else if (method === "overlap") message = "可连接碰撞体达到原版重叠要求";
  else if (first.missing || second.missing) message = "缺少零件或当前尺寸的连接数据";
  else if (collision === null) message = "碰撞轮廓相交，无法确认凹形碰撞体是否可连接";
  else if (uncertain) message = "连接数据不完整，无法确认能否连接";
  else if (!edges) message = "至少一个零件没有可配对的连接边";
  else {
    const reasons = [];
    if (edges.gap > blueprintConnectionThresholds.maxGap + epsilon) reasons.push("空隙过大");
    if (edges.angle > blueprintConnectionThresholds.maxAngle + epsilon) reasons.push("夹角过大");
    if (edges.overlap < blueprintConnectionThresholds.minOverlap - epsilon) reasons.push("重叠过短");
    message = reasons.join("、");
  }
  const lines = [], points = [];
  if (edges) {
    lines.push({ start: edges.first.start, end: edges.first.end, role: "first" },
      { start: edges.second.start, end: edges.second.end, role: "second" });
    if (edges.gap > epsilon) lines.push({ start: edges.a, end: edges.b, role: "joint" });
  }
  if (snap) points.push({ ...snap.a, role: "first" }, { ...snap.b, role: "second" });
  return { first: first.index, second: second.index, state, method, message,
    metrics: { gap: edges?.gap ?? null, angle: edges?.angle ?? null, overlap: edges?.overlap ?? null,
      snapDistance: snap?.gap ?? null }, overlays: { lines, points } };
}

function classify(first, second, gap) {
  if (gap <= blueprintConnectionThresholds.maxGap + epsilon && compareLines(first, second, true)) return "connected";
  const collision = gap <= epsilon ? colliderMatch(first, second) : false;
  if (collision) return "connected";
  return !first.complete || !second.complete || collision === null ? "unknown" : "disconnected";
}

export function diagnoseBlueprintConnections(parts, entryFor, selection = [], geometry = null) {
  const items = parts.map((part, index) => worldGeometry(part, entryFor(part, index), geometry, index));
  const selected = [...new Set(selection)].filter(index => items[index]);
  function reportScope(scopedItems) {
    const unknownIndices = scopedItems.filter(item => !item.complete).map(item => item.index);
    return { coverage: { known: scopedItems.length - unknownIndices.length, total: scopedItems.length }, unknownIndices };
  }
  if (selected.length === 2) {
    const pair = selected.map(index => items[index]);
    return { pairs: [compare(...pair)], ...reportScope(pair) };
  }

  // Spatial broad phase for large blueprints. Only the selected part(s) or nearby bounds need comparison.
  const candidates = selected.length > 1 ? selected.map(index => items[index]) : items;
  const source = selected.length === 1 ? items[selected[0]] : null;
  const centers = extent(candidates.map(({ bounds }) => ({
    x: bounds.minX / 2 + bounds.maxX / 2, y: bounds.minY / 2 + bounds.maxY / 2,
  })));
  const vertical = centers.maxY - centers.minY > centers.maxX - centers.minX;
  const low = vertical ? "minY" : "minX", high = vertical ? "maxY" : "maxX";
  const ordered = [...candidates].sort((a, b) => a.bounds[low] - b.bounds[low]);
  const groups = items.map((_, index) => index);
  let visits = 0, edgeChecks = 0, uncertain = false, limited = false;
  let omittedRows = false;
  const displayed = [];
  const findGroup = index => {
    while (groups[index] !== index) {
      groups[index] = groups[groups[index]];
      index = groups[index];
    }
    return index;
  };
  function add(first, second, gap) {
    const state = classify(first, second, gap);
    if (state === "connected") groups[findGroup(second.index)] = findGroup(first.index);
    if (state === "unknown") uncertain = true;
    displayed.push({ first, second, state, gap });
  }
  if (source) {
    const near = ordered.filter(item => item !== source).map(item => ({ item, gap: boundingGap(source.bounds, item.bounds) }))
      .sort((a, b) => a.gap - b.gap);
    for (const { item, gap } of near.slice(0, maxRows)) {
      if (gap > nearbyRange && displayed.length) break;
      add(source, item, gap);
    }
    omittedRows = near.length > maxRows && near[maxRows].gap <= nearbyRange;
  } else {
    scan: for (let index = 0; index < ordered.length; index++) {
      const first = ordered[index];
      for (let next = index + 1; next < ordered.length; next++) {
        const second = ordered[next];
        if (second.bounds[low] - first.bounds[high] > nearbyRange) break;
        if (++visits > maxBroadPhaseVisits || displayed.length >= maxChecks || edgeChecks >= maxEdgeChecks) {
          limited = true;
          break scan;
        }
        const gap = boundingGap(first.bounds, second.bounds);
        if (gap <= nearbyRange) {
          if (gap <= blueprintConnectionThresholds.maxGap + epsilon) edgeChecks += first.lines.length * second.lines.length;
          add(first, second, gap);
        }
      }
    }
  }
  const priority = { disconnected: 0, unknown: 1, connected: 2 };
  displayed.sort((a, b) => priority[a.state] - priority[b.state] || a.gap - b.gap);
  const shown = [];
  let detailChecks = 0;
  for (const row of displayed) {
    if (shown.length >= maxRows || detailChecks >= maxEdgeChecks) break;
    shown.push(row);
    detailChecks += row.first.lines.length * row.second.lines.length + row.first.points.length * row.second.points.length;
  }
  const scopedItems = source ? [source, ...shown.map(row => row.second)] : candidates;
  const result = { pairs: shown.map(row => compare(row.first, row.second)), ...reportScope(scopedItems),
    limited, truncated: limited || omittedRows || displayed.length > shown.length };
  if (!selected.length && !result.unknownIndices.length && !uncertain && !limited) {
    const assemblies = new Map();
    items.forEach((item, index) => {
      const root = findGroup(index);
      if (!assemblies.has(root)) assemblies.set(root, []);
      assemblies.get(root).push(item.index);
    });
    result.groups = [...assemblies.values()];
  }
  return result;
}
