import { toComponentWorld } from "./game-modules.js";
import { partContour, partInstances, pipeEndCap, resolveAttachmentEdges, resolveContourEdge, resolveDockingFace }
  from "./project.js";

export const connectionThresholds = Object.freeze({
  maxAngle: 5,
  maxGap: .05,
  minOverlap: .05,
  legacySnapRadius: .75,
  modernSurfaceSnapRadius: .7,
  buildFaceClearance: .002,
});

const EPSILON = 1e-9;
const nativeSnapDedup = .001;
const difference = (a, b) => ({ x: a.x - b.x, y: a.y - b.y });
const dot = (a, b) => a.x * b.x + a.y * b.y;
const cross = (a, b) => a.x * b.y - a.y * b.x;
const turn = (a, b, c) => cross(difference(b, a), difference(c, a));
const distance = (a, b) => Math.hypot(a.x - b.x, a.y - b.y);
const pointAt = (a, b, t) => ({ x: a.x + (b.x - a.x) * t, y: a.y + (b.y - a.y) * t });

function direction(a, b) {
  const delta = difference(b, a);
  const length = Math.hypot(delta.x, delta.y);
  return { x: delta.x / length, y: delta.y / length };
}

function gapOnAxis(a, b, c, d) {
  return Math.min(Math.max(a, b), Math.max(c, d)) - Math.max(Math.min(a, b), Math.min(c, d));
}

function segmentsMeet(a, b, c, d) {
  if (gapOnAxis(a.x, b.x, c.x, d.x) < -EPSILON || gapOnAxis(a.y, b.y, c.y, d.y) < -EPSILON) return false;
  return Math.sign(turn(a, b, c)) * Math.sign(turn(a, b, d)) <= 0 &&
    Math.sign(turn(c, d, a)) * Math.sign(turn(c, d, b)) <= 0;
}

function pointSegmentGap(point, a, b) {
  const vector = difference(b, a);
  const t = Math.max(0, Math.min(1, dot(difference(point, a), vector) / dot(vector, vector)));
  return distance(point, pointAt(a, b, t));
}

function segmentGap(a, b, c, d) {
  if (segmentsMeet(a, b, c, d)) return 0;
  return Math.min(pointSegmentGap(a, c, d), pointSegmentGap(b, c, d),
    pointSegmentGap(c, a, b), pointSegmentGap(d, a, b));
}

function uniqueSnaps(points) {
  const result = [];
  for (const point of points) {
    if (!result.some(other => distance(point, other) <= nativeSnapDedup + EPSILON)) result.push(point);
  }
  return result;
}

function usefulRail(edge) {
  return edge && distance(edge.start, edge.end) >= connectionThresholds.minOverlap - 1e-8;
}

function authoredRails(project, component, getInstances) {
  const references = component.attachments?.edges ?? [];
  const segments = resolveAttachmentEdges(project, { ...component, attachments: {
    edges: references.filter(edge => edge.start),
  } });
  const rails = [];
  const identities = new Map();
  let index = 0;
  for (const reference of references) {
    const edge = reference.start ? segments[index++] : resolveContourEdge(project, component, reference, getInstances());
    if (!usefulRail(edge)) continue;
    const key = [edge.start, edge.end].map(point => point.x + "," + point.y).sort().join("/");
    const existing = identities.get(key);
    if (existing?.nativeWithoutNormal && !edge.nativeWithoutNormal) {
      existing.normal = edge.normal;
      existing.nativeWithoutNormal = false;
    }
    if (existing) continue;
    const rail = { start: edge.start, end: edge.end, normal: edge.normal, nativeWithoutNormal: Boolean(edge.nativeWithoutNormal),
      source: "authored" };
    identities.set(key, rail);
    rails.push(rail);
  }
  return rails;
}

function polygonArea(points) {
  if (points.length < 3) return 0;
  const first = points[0];
  let total = 0;
  for (let i = 2; i < points.length; i++) total += turn(first, points[i - 1], points[i]);
  return total / 2;
}

function simplePolygon(points) {
  if (points.length < 3 || Math.abs(polygonArea(points)) < EPSILON) return false;
  for (let i = 0; i < points.length; i++) {
    const next = (i + 1) % points.length;
    if (distance(points[i], points[next]) <= EPSILON) return false;
    for (let j = i + 2; j < points.length; j++) {
      const after = (j + 1) % points.length;
      if (after !== i && segmentsMeet(points[i], points[next], points[j], points[after])) return false;
    }
  }
  return true;
}

function convexHull(points) {
  const ordered = [...points].sort((a, b) => a.x - b.x || a.y - b.y);
  const unique = ordered.filter((point, i) => !i || distance(point, ordered[i - 1]) > EPSILON);
  if (unique.length < 3) return [];
  function half(sequence) {
    const path = [];
    for (const point of sequence) {
      while (path.length >= 2 && turn(path.at(-2), path.at(-1), point) <= 0) path.pop();
      path.push(point);
    }
    return path.slice(0, -1);
  }
  return half(unique).concat(half(unique.reverse()));
}

function approximateHull(component, instances) {
  const ids = new Set(component.memberIds);
  const points = [];
  for (const part of instances) {
    if (!ids.has(part.id)) continue;
    const contour = partContour(part);
    const cap = pipeEndCap(part);
    if (cap) {
      for (let angle = 0; angle < Math.PI * 2; angle += Math.PI / 12) {
        contour.push({ x: cap.x + cap.radius * Math.cos(angle), y: cap.y + cap.radius * Math.sin(angle) });
      }
    }
    for (const point of contour) {
      points.push(toComponentWorld(part, { x: part.reflected ? -point.x : point.x, y: point.y }));
    }
  }
  return convexHull(points);
}

function contactingRail(polygon, rail) {
  const vector = difference(rail.end, rail.start);
  const lengthSquared = dot(vector, vector);
  let minDistance = Infinity, maxDistance = -Infinity, minSpan = Infinity, maxSpan = -Infinity;
  for (const vertex of polygon) {
    const delta = difference(vertex, rail.start);
    const d = dot(delta, rail.normal), span = dot(delta, vector);
    minDistance = Math.min(minDistance, d);
    maxDistance = Math.max(maxDistance, d);
    minSpan = Math.min(minSpan, span);
    maxSpan = Math.max(maxSpan, span);
  }
  return minDistance < 0 && maxDistance + connectionThresholds.buildFaceClearance >= 0 &&
    maxSpan > 0 && minSpan < lengthSquared;
}

function trimHull(polygon, rails) {
  let trimmed = polygon;
  for (const rail of rails) {
    const signedDistance = p => dot(difference(p, rail.start), rail.normal) + connectionThresholds.buildFaceClearance;
    const clipped = [];
    let previous = trimmed.at(-1), before = signedDistance(previous);
    for (const vertex of trimmed) {
      const after = signedDistance(vertex);
      if ((before <= 0) !== (after <= 0)) clipped.push(pointAt(previous, vertex, before / (before - after)));
      if (after <= 0) clipped.push(vertex);
      previous = vertex;
      before = after;
    }
    trimmed = clipped.filter((point, i) => distance(point, clipped[(i + clipped.length - 1) % clipped.length]) > EPSILON);
    if (trimmed.length < 3) return polygon;
  }
  // Export keeps the input hull when clipping would split a concave outline into invalid geometry.
  return trimmed === polygon || simplePolygon(trimmed) ? trimmed : polygon;
}

function componentGeometry(project, component, getInstances) {
  const snaps = uniqueSnaps((component.attachments?.snaps ?? []).map(point => toComponentWorld(component, point)));
  const rails = authoredRails(project, component, getInstances);
  const dock = component.gameModules?.docking;
  const docking = dock?.edge ? resolveDockingFace(project, component)
    : dock?.face && resolveContourEdge(project, component, dock.face, getInstances());
  const buildRails = rails.filter(rail => !rail.nativeWithoutNormal).map(rail => {
    const axis = direction(rail.start, rail.end);
    const perpendicular = { x: -axis.y, y: axis.x };
    const side = Math.sign(dot(perpendicular, rail.normal));
    return { ...rail, normal: { x: side * perpendicular.x, y: side * perpendicular.y } };
  });
  if (usefulRail(docking)) {
    rails.push({ start: docking.start, end: docking.end, normal: docking.normal,
      nativeWithoutNormal: Boolean(docking.nativeWithoutNormal), source: "docking" });
  }
  const summary = { id: component.id, name: component.name, snaps, rails };
  const pack = component.packGeometry;
  if (pack?.skipBuildCollider) return { ...summary, geometry: "disabled", buildPolygons: [] };
  const supplemental = pack?.collisionPieces ?? [];
  const worldPolygon = polygon => polygon.map(point => toComponentWorld(component, point));
  const main = pack?.collision ? worldPolygon(pack.collision) : approximateHull(component, getInstances());
  const pieces = supplemental.map(worldPolygon);
  const validMain = pack?.collision ? simplePolygon(main) : Math.abs(polygonArea(main)) >= EPSILON;
  if (!validMain || !pieces.every(simplePolygon)) return { ...summary, geometry: "unknown", buildPolygons: [] };
  const hulls = [main, ...pieces];
  const buildPolygons = hulls.map(hull => trimHull(hull,
    supplemental.length ? buildRails.filter(rail => contactingRail(hull, rail)) : buildRails));
  return { ...summary, geometry: pack?.collision ? "authored" : "approximate", buildPolygons };
}

function nearestPoints(first, second) {
  let closest = null;
  for (const a of first) {
    for (const b of second) {
      const gap = distance(a, b);
      if (!closest || gap < closest.distance) {
        closest = { first: a, second: b, distance: gap, withinLegacySnap: gap <= connectionThresholds.legacySnapRadius + EPSILON };
      }
    }
  }
  return closest;
}

function railMeasurements(first, second) {
  const { start: a, end: b } = first, { start: c, end: d } = second;
  const { maxAngle, maxGap, minOverlap } = connectionThresholds;
  const angle = Math.acos(Math.min(1, Math.abs(dot(direction(a, b), direction(c, d))))) * 180 / Math.PI;
  const gap = segmentGap(a, b, c, d);
  // The game uses the larger projection on the world X or Y axis, not length along the rail.
  const overlap = Math.max(0, gapOnAxis(a.x, b.x, c.x, d.x), gapOnAxis(a.y, b.y, c.y, d.y));
  const facing = first.nativeWithoutNormal || second.nativeWithoutNormal || !first.normal || !second.normal
    ? "unknown" : dot(first.normal, second.normal) < 0 ? "opposed" : "same";
  const failures = [];
  if (angle > maxAngle + EPSILON) failures.push("angle");
  if (gap > maxGap + EPSILON) failures.push("gap");
  if (overlap < minOverlap - EPSILON) failures.push("overlap");
  const nativeMatch = !failures.length;
  if (facing === "same") failures.push("facing");
  return { first, second, gap, angle, overlap, facing, nativeMatch, compatible: !failures.length, failures };
}

function nearestRails(first, second) {
  let best = null, bestScore = Infinity, compatibleCount = 0;
  const { maxGap, maxAngle, minOverlap } = connectionThresholds;
  for (const a of first) {
    for (const b of second) {
      const report = railMeasurements(a, b);
      if (report.compatible) compatibleCount++;
      const score = report.gap / maxGap + report.angle / maxAngle +
        Math.max(0, minOverlap - report.overlap) / minOverlap + Number(report.facing === "same");
      if (!best || (report.compatible && !best.compatible) ||
          (report.compatible === best.compatible && (score < bestScore - EPSILON ||
            (Math.abs(score - bestScore) <= EPSILON && report.overlap > best.overlap)))) {
        best = report;
        bestScore = score;
      }
    }
  }
  return best ? { ...best, compatibleCount } : null;
}

function bounds(polygon) {
  const box = { minX: Infinity, maxX: -Infinity, minY: Infinity, maxY: -Infinity };
  for (const { x, y } of polygon) {
    box.minX = Math.min(box.minX, x);
    box.maxX = Math.max(box.maxX, x);
    box.minY = Math.min(box.minY, y);
    box.maxY = Math.max(box.maxY, y);
  }
  return box;
}

function boxesOverlap(a, b) {
  return Math.min(a.maxX, b.maxX) - Math.max(a.minX, b.minX) > EPSILON &&
    Math.min(a.maxY, b.maxY) - Math.max(a.minY, b.minY) > EPSILON;
}

function triangulate(polygon) {
  const boundary = [...polygon];
  if (polygonArea(boundary) < 0) boundary.reverse();
  for (let i = boundary.length - 1; i >= 0 && boundary.length > 3; i--) {
    if (Math.abs(turn(boundary[(i + boundary.length - 1) % boundary.length], boundary[i],
      boundary[(i + 1) % boundary.length])) <= EPSILON) boundary.splice(i, 1);
  }
  if (boundary.every((p, i) => turn(p, boundary[(i + 1) % boundary.length],
    boundary[(i + 2) % boundary.length]) >= 0)) {
    return boundary.slice(2).map((p, i) => [boundary[0], boundary[i + 1], p]);
  }
  function insideTriangle(a, b, c, p) {
    return turn(a, b, p) >= -EPSILON && turn(b, c, p) >= -EPSILON && turn(c, a, p) >= -EPSILON;
  }
  const triangles = [];
  while (boundary.length > 3) {
    let ear = false;
    for (let i = 0; i < boundary.length; i++) {
      const before = (i + boundary.length - 1) % boundary.length, after = (i + 1) % boundary.length;
      const a = boundary[before], b = boundary[i], c = boundary[after];
      if (turn(a, b, c) <= EPSILON || boundary.some((p, j) => j !== before && j !== i &&
        j !== after && insideTriangle(a, b, c, p))) continue;
      triangles.push([a, b, c]);
      boundary.splice(i, 1);
      ear = true;
      break;
    }
    if (!ear) return null;
  }
  triangles.push(boundary);
  return triangles;
}

function trianglesOverlap(first, second) {
  for (const triangle of [first, second]) {
    for (let i = 0; i < triangle.length; i++) {
      const tangent = direction(triangle[i], triangle[(i + 1) % triangle.length]);
      const axis = { x: -tangent.y, y: tangent.x };
      const a = first.map(point => dot(point, axis)), b = second.map(point => dot(point, axis));
      if (Math.min(Math.max(...a), Math.max(...b)) - Math.max(Math.min(...a), Math.min(...b)) <= EPSILON) return false;
    }
  }
  return true;
}

function collisionReport(first, second) {
  const approximate = first.geometry === "approximate" || second.geometry === "approximate";
  if (first.geometry === "disabled" || second.geometry === "disabled") return { overlap: false, approximate: false };
  if (first.geometry === "unknown" || second.geometry === "unknown") return { overlap: null, approximate };
  let overlap = false;
  const primary = first.buildPolygons.map(polygon => ({ polygon, bounds: bounds(polygon) }));
  const secondary = second.buildPolygons.map(polygon => ({ polygon, bounds: bounds(polygon) }));
  for (const a of primary) {
    for (const b of secondary) {
      if (!boxesOverlap(a.bounds, b.bounds)) continue;
      a.triangles ??= triangulate(a.polygon);
      b.triangles ??= triangulate(b.polygon);
      if (!a.triangles || !b.triangles) overlap = null;
      else if (a.triangles.some(x => b.triangles.some(y => trianglesOverlap(x, y)))) {
        return { overlap: true, approximate, pair: { first: a.polygon, second: b.polygon } };
      }
    }
  }
  return { overlap, approximate };
}

export function diagnoseConnections(project, firstId, secondId) {
  if (firstId === secondId) return null;
  const chosen = [firstId, secondId].map(id => project.components?.find(component => component.id === id));
  if (chosen.some(component => !component)) return null;
  let instances;
  function getInstances() {
    if (!instances) {
      const selectedMembers = new Set(chosen.flatMap(component => component.memberIds));
      // Keep group ownership and symmetry rules, but only expand the two selected assemblies.
      instances = partInstances({ ...project, components: chosen, parts: project.parts.filter(part => selectedMembers.has(part.id)) });
    }
    return instances;
  }
  const [first, second] = chosen.map(component => componentGeometry(project, component, getInstances));
  const points = nearestPoints(first.snaps, second.snaps);
  const rails = nearestRails(first.rails, second.rails);
  const collision = collisionReport(first, second);
  let status = "no-guides";
  if (collision.overlap) status = collision.approximate ? "possible-overlap" : "blocked";
  else if (rails) status = rails.compatible ? "aligned" : "misaligned";
  else if (points) status = "points-only";
  return { first, second, points, rails, collision, status };
}
