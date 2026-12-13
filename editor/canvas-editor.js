import { barePipeTip, bendPoint, captureGroup, capturePartSelection, clamp, createId, dockingEdges, isFairingArtwork, LIMIT, markedFairingIds, MAX_STROKE_POINTS, MIN_INTERVAL, mirrorFrame, moveGroup, movePartSelection,
  movePanelVertex, panelArea, panelBounds, panelMaskContains, partContour, partInstances, pipeBend, pipeBendLimit, pipeEndCap, profileWidth, rotateGroup, signedAngle, tidy,
  unbendPoint, updateStation } from "./project.js";
import { strokePath } from "./renderer.js";
import { gimbalInstanceKey } from "./game-modules.js";

const xy = (x, y) => ({ x, y });
const font = '"Microsoft YaHei UI", sans-serif';
const radians = (degrees) => degrees * Math.PI / 180;
const degrees = (angle) => angle * 180 / Math.PI;
const REFERENCE_MIN_SIZE = .005;
const REFERENCE_MAX_SIZE = 2 * LIMIT;
const MODIFIED_CLICK_DISTANCE = 4;
const ZOOM_SETTLE_MS = 110;
const RASTER_PREPARE_MS = 4;
const NO_HOVER_TOOLS = new Set(["select", "pan", "reference", "box"]);
const referenceCorners = [xy(-1, 1), xy(1, 1), xy(1, -1), xy(-1, -1)];

function referenceCorner(reference, sign) {
  return rigidToWorld(reference, xy(sign.x * reference.width / 2, sign.y * reference.height / 2));
}

function referenceBounds(reference) {
  const corners = referenceCorners.map(sign => referenceCorner(reference, sign));
  return {
    minX: Math.min(...corners.map(p => p.x)), maxX: Math.max(...corners.map(p => p.x)),
    minY: Math.min(...corners.map(p => p.y)), maxY: Math.max(...corners.map(p => p.y)),
  };
}

function resizeReference(origin, sign, delta) {
  const diagonal = rotate(xy(sign.x * origin.width, sign.y * origin.height), origin.rotation);
  const opposite = xy(origin.x - diagonal.x / 2, origin.y - diagonal.y / 2);
  const moving = xy(diagonal.x + delta.x, diagonal.y + delta.y);
  const candidate = (moving.x * diagonal.x + moving.y * diagonal.y) /
    (diagonal.x ** 2 + diagonal.y ** 2);
  let minScale = Math.max(REFERENCE_MIN_SIZE / origin.width, REFERENCE_MIN_SIZE / origin.height);
  let maxScale = Math.min(REFERENCE_MAX_SIZE / origin.width, REFERENCE_MAX_SIZE / origin.height);
  for (const axis of ["x", "y"]) {
    if (Math.abs(diagonal[axis]) < 1e-10) continue;
    const a = 2 * (-LIMIT - opposite[axis]) / diagonal[axis];
    const b = 2 * (LIMIT - opposite[axis]) / diagonal[axis];
    minScale = Math.max(minScale, Math.min(a, b));
    maxScale = Math.min(maxScale, Math.max(a, b));
  }
  const scale = clamp(candidate, minScale, maxScale);
  return {
    x: tidy(opposite.x + diagonal.x * scale / 2), y: tidy(opposite.y + diagonal.y * scale / 2),
    width: tidy(origin.width * scale), height: tidy(origin.height * scale),
  };
}

function rotate(point, angle) {
  const s = Math.sin(radians(angle)), c = Math.cos(radians(angle));
  return xy(point.x * c - point.y * s, point.x * s + point.y * c);
}

function dragDelta(point, from, instance) {
  const dx = point.x - from.x, dy = point.y - from.y;
  if (!instance?.reflected) return xy(dx, dy);
  const angle = radians(instance.mirrorAngle ?? 0);
  const cos = Math.cos(angle), sin = Math.sin(angle);
  const alongNormal = 2 * (dx * cos + dy * sin);
  return xy(dx - alongNormal * cos, dy - alongNormal * sin);
}

function rigidToWorld(part, point) {
  const p = rotate(part.reflected ? xy(-point.x, point.y) : point, part.rotation);
  return xy(p.x + part.x, p.y + part.y);
}

function worldToRigid(part, point) {
  const local = rotate(xy(point.x - part.x, point.y - part.y), -part.rotation);
  return part.reflected ? xy(-local.x, local.y) : local;
}

function partToWorld(part, point) {
  return rigidToWorld(part, part.kind === "pipe" ? bendPoint(part, point) : point);
}

function worldToPart(part, point) {
  const local = worldToRigid(part, point);
  return part.kind === "pipe" ? unbendPoint(part, local) : local;
}

function hullVertices(part) {
  return partContour(part).map(point => rigidToWorld(part, point));
}

function socketInWorld(part) {
  const cap = pipeEndCap(part);
  return cap ? { ...rigidToWorld(part, cap), radius: cap.radius } : null;
}

function withinPolygon(vertices, point) {
  let inside = false;
  const tolerance = 1e-8;
  let a = vertices.at(-1);
  for (const b of vertices) {
    if (point.x >= Math.min(a.x, b.x) - tolerance && point.x <= Math.max(a.x, b.x) + tolerance &&
        point.y >= Math.min(a.y, b.y) - tolerance && point.y <= Math.max(a.y, b.y) + tolerance &&
        distanceToSegment(point, a, b) <= tolerance) return true;
    if ((a.y > point.y) !== (b.y > point.y) &&
        point.x < a.x + (b.x - a.x) * (point.y - a.y) / (b.y - a.y)) inside = !inside;
    a = b;
  }
  return inside;
}

function withinHull(part, point) {
  if (part.kind === "panel") return withinPolygon(part.vertices, point);
  return point.y >= part.profile[0].y && point.y <= part.profile.at(-1).y &&
    Math.abs(point.x) <= profileWidth(part.profile, point.y) / 2;
}

function withinBareTip(part, world) {
  const tip = barePipeTip(part);
  if (!tip) return false;
  const local = worldToRigid(part, world);
  return local.y <= tip.y + 1e-9 && withinCircle(local, tip);
}

function bareTipBoundsCorners(part, projectPoint) {
  const tip = barePipeTip(part);
  if (!tip) return [];
  const center = projectPoint(rigidToWorld(part, tip));
  const east = projectPoint(rigidToWorld(part, xy(tip.x + tip.radius, tip.y)));
  const north = projectPoint(rigidToWorld(part, xy(tip.x, tip.y + tip.radius)));
  const radius = Math.hypot(east.x - center.x, east.y - center.y);
  const width = Math.abs(east.x - center.x), height = Math.abs(east.y - center.y);
  // An extremum on the wrong side of the diameter is bounded by its endpoint.
  return [
    xy(center.x - (north.x >= center.x ? radius : width), center.y - (north.y >= center.y ? radius : height)),
    xy(center.x + (north.x <= center.x ? radius : width), center.y + (north.y <= center.y ? radius : height)),
  ];
}

function withinCircle(point, circle) {
  return Math.hypot(point.x - circle.x, point.y - circle.y) <= circle.radius;
}

function circleCrossesBox(circle, box) {
  const closest = xy(clamp(circle.x, box.minX, box.maxX), clamp(circle.y, box.minY, box.maxY));
  return withinCircle(closest, circle);
}

function circleBoundsCorners(circle) {
  return [xy(circle.x - circle.radius, circle.y - circle.radius),
    xy(circle.x + circle.radius, circle.y + circle.radius)];
}

function pointBounds(points) {
  if (!points.length) return null;
  const bounds = { minX: Infinity, minY: Infinity, maxX: -Infinity, maxY: -Infinity };
  for (const { x, y } of points) {
    bounds.minX = Math.min(bounds.minX, x);
    bounds.minY = Math.min(bounds.minY, y);
    bounds.maxX = Math.max(bounds.maxX, x);
    bounds.maxY = Math.max(bounds.maxY, y);
  }
  return bounds;
}

function inBounds(point, bounds) {
  return point.x >= bounds.minX && point.x <= bounds.maxX &&
    point.y >= bounds.minY && point.y <= bounds.maxY;
}

function clipPolygonToBox(vertices, { minX, maxX, minY, maxY }) {
  for (const [axis, limit, direction] of [["x", minX, 1], ["x", maxX, -1], ["y", minY, 1], ["y", maxY, -1]]) {
    if (!vertices.length) break;
    const clipped = [];
    let previous = vertices.at(-1);
    let previousInside = (previous[axis] - limit) * direction >= 0;
    for (const point of vertices) {
      const inside = (point[axis] - limit) * direction >= 0;
      if (inside !== previousInside) {
        const t = (limit - previous[axis]) / (point[axis] - previous[axis]);
        const at = xy(previous.x + (point.x - previous.x) * t, previous.y + (point.y - previous.y) * t);
        at[axis] = limit;
        clipped.push(at);
      }
      if (inside) clipped.push(point);
      previous = point;
      previousInside = inside;
    }
    vertices = clipped;
  }
  return vertices;
}

function maskedPanelInBox(panel, box, crossing, projectPoint) {
  const epsilon = 1e-7;
  let visible = false;
  for (const { x, y, width, height } of panel.panelMasks) {
    const masked = clipPolygonToBox(panel.vertices, { minX: x, maxX: x + width, minY: y, maxY: y + height });
    const outline = masked.map(projectPoint);
    const area = panelArea(outline);
    if (area <= epsilon) continue;
    visible = true;
    // Area comparison also handles concave panels split into separate visible regions by a mask.
    const insideArea = panelArea(clipPolygonToBox(outline, box));
    if (crossing && insideArea > epsilon) return true;
    if (!crossing && area - insideArea > Math.max(epsilon, area * 1e-12)) return false;
  }
  return !crossing && visible;
}

function segmentCrossesBox(a, b, box) {
  let from = 0, to = 1;
  for (const [axis, min, max] of [["x", box.minX, box.maxX], ["y", box.minY, box.maxY]]) {
    const delta = b[axis] - a[axis];
    if (!delta) {
      if (a[axis] < min || a[axis] > max) return false;
      continue;
    }
    const u = (min - a[axis]) / delta, v = (max - a[axis]) / delta;
    from = Math.max(from, Math.min(u, v));
    to = Math.min(to, Math.max(u, v));
    if (from > to) return false;
  }
  return true;
}

function distanceToSegment(point, a, b) {
  const dx = b.x - a.x, dy = b.y - a.y;
  const lengthSquared = dx * dx + dy * dy;
  const t = lengthSquared ? clamp(((point.x - a.x) * dx + (point.y - a.y) * dy) / lengthSquared, 0, 1) : 0;
  return Math.hypot(point.x - a.x - t * dx, point.y - a.y - t * dy);
}

function decalOutline(shape, width, height, segments) {
  const corners = [xy(-width / 2, -height / 2), xy(width / 2, -height / 2),
    xy(width / 2, height / 2), xy(-width / 2, height / 2)];
  return corners.flatMap((start, edge) => {
    const end = corners[(edge + 1) % corners.length];
    return Array.from({ length: segments }, (_, index) => {
      const t = index / segments;
      const point = rotate(xy(start.x + (end.x - start.x) * t, start.y + (end.y - start.y) * t), shape.rotation);
      return xy(point.x + shape.x, point.y + shape.y);
    });
  });
}

function strokeDecal(brush) {
  const { points, id, color, lineWidth } = brush;
  let minX = points[0].x, maxX = minX, minY = points[0].y, maxY = minY;
  for (const { x, y } of points) {
    minX = Math.min(minX, x);
    maxX = Math.max(maxX, x);
    minY = Math.min(minY, y);
    maxY = Math.max(maxY, y);
  }
  const x = tidy((minX + maxX) / 2), y = tidy((minY + maxY) / 2);
  return { id, type: "stroke", x, y, width: Math.max(.005, tidy(maxX - minX)),
    height: Math.max(.005, tidy(maxY - minY)), rotation: 0, opacity: 1, color, lineWidth,
    points: points.map((point) => xy(tidy(point.x - x), tidy(point.y - y))) };
}

export function createViewport(canvas, renderer, editor) {
  const ctx = canvas.getContext("2d");
  const view = { x: 0, y: 2, scale: 96, width: 0, height: 0, ratio: 1 };
  let gesture, hover, measurement, raf, fitted, space, partsContext;
  let rasterDensity, densityPreview, densityTimer, densityFrame;
  let numericPreviewPending = false;
  const flameImages = new Map();

  const options = editor.options;
  const project = () => editor.history.project;
  const visibleProject = () => editor.visibleProject?.() ?? project();
  const orderedInstances = (scene = visibleProject()) => partInstances(scene, { fairingsBehind: options.interiorPreview });
  const componentMembers = component => editor.componentMemberIds?.(component) ?? component.memberIds;
  const visibleReference = () => project().reference?.visible ? project().reference : null;
  const screen = () => ({ originX: view.width / 2 - view.x * view.scale,
    originY: view.height / 2 + view.y * view.scale, scale: view.scale });
  const toScreen = (x, y) => {
    const s = screen();
    return xy(s.originX + x * s.scale, s.originY - y * s.scale);
  };
  const toWorld = (x, y) => {
    const s = screen();
    return xy((x - s.originX) / s.scale, (s.originY - y) / s.scale);
  };
  const partScreen = (part, x, y) => {
    const p = partToWorld(part, xy(x, y));
    return toScreen(p.x, p.y);
  };
  const screenCenter = () => xy(view.x, view.y);
  const selectedPartIds = () => editor.selectedPartIds?.() ?? [];
  const activeTransform = () => editor.activeComponent?.() ?? editor.activeGroup?.();
  const collectiveSelection = () => Boolean(activeTransform()) || selectedPartIds().length > 1;

  function polygonPath(points) {
    const path = new Path2D();
    for (const [index, point] of points.entries()) {
      const p = toScreen(point.x, point.y);
      if (index) path.lineTo(p.x, p.y);
      else path.moveTo(p.x, p.y);
    }
    path.closePath();
    return path;
  }

  function partOutline(part) {
    const body = polygonPath(hullVertices(part));
    const cap = socketInWorld(part);
    if (!cap) return { body, union: body };

    const center = toScreen(cap.x, cap.y);
    const radius = cap.radius * view.scale;
    const socket = new Path2D();
    const reflected = Boolean(part.reflected);
    socket.moveTo(center.x + radius, center.y);
    socket.arc(center.x, center.y, radius, 0, reflected ? -2 * Math.PI : 2 * Math.PI, reflected);
    socket.closePath();
    // The reflected tube reverses winding, so its socket arc must too.
    const union = new Path2D(body);
    union.addPath(socket);
    return { body, socket, union };
  }

  function strokeOutside(path, excluded) {
    const clip = new Path2D();
    clip.rect(-2, -2, view.width + 4, view.height + 4);
    clip.addPath(excluded);
    ctx.save();
    ctx.clip(clip, "evenodd");
    ctx.stroke(path);
    ctx.restore();
  }

  function strokeOutline({ body, socket }) {
    if (!socket) return ctx.stroke(body);
    strokeOutside(body, socket);
    strokeOutside(socket, body);
  }

  function drawReference() {
    const reference = visibleReference();
    const image = reference?.opacity > 0 && editor.referenceImage?.();
    if (!image) return;
    const center = toScreen(reference.x, reference.y);
    const width = reference.width * view.scale, height = reference.height * view.scale;
    ctx.save();
    ctx.globalAlpha *= reference.opacity;
    ctx.translate(center.x, center.y);
    ctx.rotate(-radians(reference.rotation));
    ctx.drawImage(image, -width / 2, -height / 2, width, height);
    ctx.restore();
  }

  function grid() {
    ctx.fillStyle = "#3c638e";
    ctx.fillRect(0, 0, view.width, view.height);
    drawReference();
    if (!options.grid) return;
    const a = toWorld(0, 0), b = toWorld(view.width, view.height);
    function repeat(step, color, dashed, lineWidth) {
      if (step * view.scale < 7) return;
      ctx.beginPath();
      ctx.setLineDash(dashed ? [1, 4] : []);
      ctx.lineWidth = lineWidth;
      ctx.strokeStyle = color;
      for (let ix = Math.ceil(a.x / step); ix * step <= b.x; ix++) {
        const x = toScreen(ix * step, 0).x;
        ctx.moveTo(x, 0); ctx.lineTo(x, view.height);
      }
      for (let iy = Math.ceil(b.y / step); iy * step <= a.y; iy++) {
        const y = toScreen(0, iy * step).y;
        ctx.moveTo(0, y); ctx.lineTo(view.width, y);
      }
      ctx.stroke();
      ctx.setLineDash([]);
    }
    repeat(options.step, "#31557f", true, 1);
    repeat(Math.max(1, options.step), "#2c4c73", false, 1.15);
    const zero = toScreen(0, 0);
    ctx.beginPath();
    ctx.strokeStyle = "#263e60";
    ctx.lineWidth = 1.7;
    ctx.moveTo(zero.x, 0); ctx.lineTo(zero.x, view.height);
    ctx.moveTo(0, zero.y); ctx.lineTo(view.width, zero.y);
    ctx.stroke();
  }

  function tag(x, y, text) {
    ctx.font = "12px " + font;
    ctx.fillStyle = "#152f49";
    ctx.fillRect(x, y - 15, ctx.measureText(text).width + 13, 21);
    ctx.fillStyle = "#e4f4ff";
    ctx.fillText(text, x + 6, y);
  }

  function drawCollisions() {
    if (!options.collisions) return;
    const activeId = editor.activePart()?.id;
    const scene = visibleProject();
    const fairingIds = options.interiorPreview ? markedFairingIds(scene) : undefined;
    const outlines = orderedInstances(scene).map(part => ({
      outline: partOutline(part), active: part.id === activeId && !part.reflected,
      behind: options.interiorPreview && isFairingArtwork(part, fairingIds),
    })).sort((a, b) => Number(b.behind) - Number(a.behind) || Number(a.active) - Number(b.active));

    ctx.save();
    ctx.setLineDash([]);
    ctx.lineJoin = "miter";
    for (const { outline, active } of outlines) {
      ctx.fillStyle = active ? "rgba(255, 209, 105, .14)" : "rgba(110, 240, 204, .09)";
      ctx.fill(outline.union);
    }
    for (const { outline, active } of outlines) {
      ctx.strokeStyle = active ? "#ffdb80" : "#a0e9d9";
      ctx.lineWidth = active ? 2 : 1.25;
      strokeOutline(outline);
    }
    ctx.restore();
  }

  function panelInstances(partId) {
    return orderedInstances().filter(instance => instance.id === partId && instance.kind === "panel");
  }

  function drawPanelHandles(part) {
    const selected = editor.panelSelection;
    const active = !selected?.partId || selected.partId === part.id ? selected : null;
    ctx.save();
    for (const instance of panelInstances(part.id)) {
      ctx.strokeStyle = instance.reflected ? "rgba(175,216,245,.65)" : "#afd8f5";
      ctx.lineWidth = 1;
      ctx.setLineDash(instance.reflected ? [4, 4] : []);
      strokeOutline(partOutline(instance));

      const vertices = instance.vertices;
      const start = active?.type === "edge" ? vertices.findIndex(vertex => vertex.id === active.id) : -1;
      ctx.setLineDash([]);
      if (start !== -1) {
        const first = vertices[start];
        const last = vertices[(start + 1) % vertices.length];
        const a = partScreen(instance, first.x, first.y), b = partScreen(instance, last.x, last.y);
        ctx.strokeStyle = "#ffdca1";
        ctx.lineWidth = 2.5;
        ctx.beginPath();
        ctx.moveTo(a.x, a.y);
        ctx.lineTo(b.x, b.y);
        ctx.stroke();
      }

      ctx.lineWidth = 1.2;
      for (const vertex of vertices) {
        const { x, y } = partScreen(instance, vertex.x, vertex.y);
        const picked = active?.type === "vertex" && active.id === vertex.id;
        ctx.fillStyle = picked ? "#a6edff" : "#254669";
        ctx.strokeStyle = picked ? "#a6edff" : "#afd8f5";
        ctx.fillRect(x - 4, y - 4, 8, 8);
        ctx.strokeRect(x - 4, y - 4, 8, 8);
      }
    }
    ctx.restore();
  }

  function handles() {
    if (space || collectiveSelection() || !["select", "station"].includes(options.tool)) return;
    if (options.tool === "select" && !editor.selection) return;
    const part = editor.activePart();
    if (!part) return;
    if (part.kind === "panel") {
      if (options.tool === "select" && selectedPart()) drawPanelHandles(part);
      return;
    }
    const { profile } = part;
    ctx.strokeStyle = "#afd8f5";
    ctx.lineWidth = 1;
    strokeOutline(partOutline(part));
    for (const station of profile) {
      const left = partScreen(part, -station.width / 2, station.y);
      const right = partScreen(part, station.width / 2, station.y);
      const active = editor.selection?.kind === "station" && editor.selection.id === station.id;
      ctx.strokeStyle = active ? "#90e7ff" : "rgba(201,233,255,.67)";
      ctx.setLineDash(active ? [] : [4, 4]);
      ctx.beginPath(); ctx.moveTo(left.x, left.y); ctx.lineTo(right.x, right.y); ctx.stroke();
      ctx.setLineDash([]);
      ctx.fillStyle = active ? "#a6edff" : "#254669";
      for (const p of [left, right]) {
        ctx.fillRect(p.x - 4, p.y - 4, 8, 8);
        ctx.strokeRect(p.x - 4, p.y - 4, 8, 8);
      }
      if (active) tag(right.x + 10, right.y + 4, "宽 " + station.width + " m");
    }
  }

  function selectedPart() {
    const part = editor.activePart();
    return editor.selection?.kind === "part" && editor.selection.id === part?.id ? part : null;
  }

  function rotationHandle(part) {
    if (part.kind === "panel") {
      const bounds = panelBounds(part);
      if (!bounds) return null;
      const x = (bounds.minX + bounds.maxX) / 2;
      return {
        tip: partScreen(part, x, bounds.maxY),
        position: partScreen(part, x, bounds.maxY + 30 / view.scale),
        pivot: toScreen(part.x, part.y),
      };
    }
    const axialTip = part.profile.at(-1).y;
    const localTip = part.kind === "pipe" ? bendPoint(part, xy(0, axialTip)) : xy(0, axialTip);
    const tangent = radians(pipeBend(part));
    const lever = 30 / view.scale;
    const end = rigidToWorld(part, xy(localTip.x + lever * Math.sin(tangent), localTip.y + lever * Math.cos(tangent)));
    return {
      tip: partScreen(part, 0, axialTip),
      position: toScreen(end.x, end.y),
      pivot: toScreen(part.x, part.y),
    };
  }

  function bendHandle(part) {
    return partScreen(part, 0, part.profile.at(-1).y);
  }

  function drawBendHandle() {
    if (space || options.tool !== "select" || collectiveSelection()) return;
    const part = selectedPart();
    if (part?.kind !== "pipe") return;
    const { x, y } = bendHandle(part);
    ctx.save();
    ctx.lineWidth = 1.5;
    ctx.strokeStyle = "#ffdca1";
    ctx.fillStyle = "#294762";
    ctx.setLineDash([]);
    ctx.beginPath();
    ctx.moveTo(x, y - 7); ctx.lineTo(x + 7, y); ctx.lineTo(x, y + 7); ctx.lineTo(x - 7, y);
    ctx.closePath();
    ctx.fill(); ctx.stroke();
    ctx.restore();
    if (gesture?.type === "bend") tag(x + 12, y + 5, "弯曲 " + pipeBend(part) + "°");
  }

  function groupFrame(group) {
    const doc = visibleProject();
    const component = editor.activeComponent?.()?.id === group.id;
    const members = new Set(component ? componentMembers(group) : group.memberIds);
    const parts = (component ? orderedInstances(doc) : doc.parts).filter(part => members.has(part.id));
    return pointBounds(parts.flatMap((part) => {
      const toGroup = (point) => worldToRigid(group, point);
      const vertices = hullVertices(part).map(toGroup);
      vertices.push(...bareTipBoundsCorners(part, toGroup));
      const cap = socketInWorld(part);
      if (cap) vertices.push(...circleBoundsCorners({ ...toGroup(cap), radius: cap.radius }));
      return vertices;
    }));
  }

  function groupRotationHandle(group, frame = groupFrame(group)) {
    if (!frame) return null;
    const midX = (frame.minX + frame.maxX) / 2;
    return {
      tip: partScreen(group, midX, frame.maxY),
      position: partScreen(group, midX, frame.maxY + 30 / view.scale),
      pivot: partScreen(group, 0, 0),
    };
  }

  function drawRotationHandle() {
    if (space || options.tool !== "select") return;
    const group = activeTransform();
    const part = !group && !collectiveSelection() ? selectedPart() : null;
    const handle = group ? groupRotationHandle(group) : (part && rotationHandle(part));
    if (!handle) return;
    drawRotationControl(handle);
    if (gesture?.type === "rotate" || gesture?.type === "group-rotate") {
      tag(handle.position.x + 13, handle.position.y + 4, (group ?? part).rotation + "°");
    }
  }

  function drawRotationControl({ tip, position, pivot }) {
    ctx.strokeStyle = "#a6edff";
    ctx.lineWidth = 1;
    ctx.setLineDash([3, 3]);
    ctx.beginPath();
    ctx.moveTo(tip.x, tip.y); ctx.lineTo(position.x, position.y);
    ctx.stroke();
    ctx.setLineDash([]);
    ctx.beginPath();
    ctx.moveTo(pivot.x - 4, pivot.y); ctx.lineTo(pivot.x + 4, pivot.y);
    ctx.moveTo(pivot.x, pivot.y - 4); ctx.lineTo(pivot.x, pivot.y + 4);
    ctx.stroke();

    ctx.save();
    ctx.translate(position.x, position.y);
    ctx.fillStyle = "#254669";
    ctx.beginPath(); ctx.arc(0, 0, 9, 0, 2 * Math.PI); ctx.fill(); ctx.stroke();
    ctx.beginPath();
    ctx.arc(0, 0, 4, -.55, 1.61 * Math.PI);
    ctx.lineTo(4.4, -4.2);
    ctx.moveTo(1.4, -3.8); ctx.lineTo(2.1, -6.2);
    ctx.stroke();
    ctx.restore();
  }

  function drawPartSelection(scene) {
    if (space || !["select", "box"].includes(options.tool) || !collectiveSelection()) return;
    const component = editor.activeComponent?.();
    const selection = new Set(component ? componentMembers(component) : selectedPartIds());
    const group = activeTransform();
    ctx.save();
    ctx.lineWidth = 1.4;
    const instances = orderedInstances(scene).filter(part => selection.has(part.id));
    for (const part of instances) {
      ctx.strokeStyle = part.reflected ? "rgba(166,237,255,.66)" : "#a6edff";
      ctx.setLineDash(part.reflected ? [4, 4] : []);
      strokeOutline(partOutline(part));
    }
    if (!group && instances.length) {
      const pivot = editor.batchRotationPivot?.();
      if (pivot) {
        const { x, y } = toScreen(pivot.x, pivot.y);
        ctx.strokeStyle = "#a6edff";
        ctx.setLineDash([]);
        ctx.beginPath();
        ctx.moveTo(x - 5, y); ctx.lineTo(x + 5, y);
        ctx.moveTo(x, y - 5); ctx.lineTo(x, y + 5);
        ctx.stroke();
      }
    }
    const frame = group && groupFrame(group);
    if (frame) {
      const padding = 5 / view.scale;
      const { minX, minY, maxX, maxY } = frame;
      const corners = [
        xy(minX - padding, minY - padding), xy(maxX + padding, minY - padding),
        xy(maxX + padding, maxY + padding), xy(minX - padding, maxY + padding),
      ];
      ctx.strokeStyle = "#cbf0ff";
      ctx.setLineDash([6, 4]);
      ctx.stroke(polygonPath(corners.map(point => partToWorld(group, point))));
    }
    ctx.restore();
  }

  function drawSelectionBox() {
    const pickingMembers = gesture?.type === "gimbal" && gesture.placement.mode === "members";
    if (gesture?.type !== "box" && !pickingMembers) return;
    const { start, to } = gesture;
    const bounds = pointBounds([start, to]);
    ctx.save();
    ctx.strokeStyle = "#bbf1ff";
    ctx.fillStyle = "rgba(166,237,255,.13)";
    ctx.lineWidth = 1;
    ctx.setLineDash(to.x < start.x ? [4, 4] : []);
    const { minX, minY, maxX, maxY } = bounds;
    ctx.fillRect(minX, minY, maxX - minX, maxY - minY);
    ctx.strokeRect(minX, minY, maxX - minX, maxY - minY);
    ctx.restore();
  }

  function rectangleCorners(from, to) {
    const { minX, minY, maxX, maxY } = pointBounds([from, to]);
    return [xy(minX, minY), xy(maxX, minY), xy(maxX, maxY), xy(minX, maxY)];
  }

  function panelMaskPath(instance, { x, y, width, height }) {
    const corners = rectangleCorners(xy(x, y), xy(x + width, y + height));
    return polygonPath(corners.map(corner => partToWorld(instance, corner)));
  }

  function maskRect(from, to) {
    const { minX, minY, maxX, maxY } = pointBounds([from, to]);
    return { x: minX, y: minY, width: tidy(maxX - minX), height: tidy(maxY - minY) };
  }

  function drawPanelMaskGuides(placement, selection) {
    const { partId, selectedIndex } = placement ?? selection;
    const current = gesture?.type === "panel-mask" ? gesture : null;
    ctx.save();
    for (const instance of panelInstances(partId)) {
      if (placement) {
        ctx.strokeStyle = "#b2d3f0";
        ctx.lineWidth = 1;
        ctx.setLineDash([5, 4]);
        strokeOutline(partOutline(instance));
      }
      for (const [index, rect] of (instance.panelMasks ?? []).entries()) {
        const selected = index === selectedIndex;
        if (!placement && !selected) continue;
        ctx.strokeStyle = selected ? "#ffdca1" : "#adf0ff";
        ctx.lineWidth = selected ? 1.8 : 1.1;
        ctx.setLineDash(selected ? [] : [3, 3]);
        ctx.stroke(panelMaskPath(instance, rect));
      }
      if (current) {
        const path = panelMaskPath(instance, maskRect(current.from, current.to));
        ctx.setLineDash([]);
        ctx.fillStyle = "rgba(166,237,255,.15)";
        ctx.strokeStyle = "#a6edff";
        ctx.lineWidth = 1.5;
        ctx.fill(path);
        ctx.stroke(path);
      }
    }
    ctx.restore();
  }

  function drawActivationZones() {
    const draft = gesture?.type === "activation" ? gesture : null;
    if (gesture && !draft && gesture.type !== "pan") return;
    let zones = editor.activeZones?.() ?? [];
    if (draft) {
      const corners = rectangleCorners(draft.from, draft.to);
      zones = [...zones, ...(editor.activationDraftZones?.(corners) ?? [{ points: corners, highlighted: true }])];
    }
    ctx.save();
    for (const { points, highlighted, mirrored, whole, color } of zones) {
      const path = polygonPath(points);
      ctx.strokeStyle = color ?? (whole || mirrored ? "rgba(255,224,160,.72)" : "#ffe0a0");
      ctx.fillStyle = color ? color + (highlighted ? "30" : "18") :
        mirrored ? "rgba(255,202,113,.1)" : "rgba(255,202,113,.2)";
      ctx.lineWidth = highlighted && !whole ? 2 : 1;
      ctx.setLineDash(whole || color ? [] : mirrored ? [3, 4] : [5, 4]);
      if (!whole) ctx.fill(path);
      ctx.stroke(path);
    }
    ctx.restore();
  }

  function hoveredDockingEdge(part, point) {
    if (!part) return;
    let best, tolerance = 10;
    for (const edge of dockingEdges(part)) {
      const a = toScreen(edge.start.x, edge.start.y), b = toScreen(edge.end.x, edge.end.y);
      const distance = distanceToSegment(point, a, b);
      if (distance < tolerance) {
        best = edge;
        tolerance = distance;
      }
    }
    return best;
  }

  function drawDockingEdge({ start, end, normal }, color) {
    const a = toScreen(start.x, start.y), b = toScreen(end.x, end.y);
    const center = xy((a.x + b.x) / 2, (a.y + b.y) / 2);
    const direction = xy(normal.x, -normal.y);
    const tip = xy(center.x + 24 * direction.x, center.y + 24 * direction.y);
    const stem = xy(tip.x - 6 * direction.x, tip.y - 6 * direction.y);
    ctx.save();
    ctx.beginPath();
    ctx.moveTo(a.x, a.y); ctx.lineTo(b.x, b.y);
    ctx.moveTo(center.x, center.y); ctx.lineTo(tip.x, tip.y);
    ctx.moveTo(stem.x - 4 * direction.y, stem.y + 4 * direction.x);
    ctx.lineTo(tip.x, tip.y);
    ctx.lineTo(stem.x + 4 * direction.y, stem.y - 4 * direction.x);
    ctx.strokeStyle = "#183955";
    ctx.lineWidth = 5;
    ctx.stroke();
    ctx.strokeStyle = color;
    ctx.lineWidth = 2.5;
    ctx.stroke();
    ctx.restore();
  }

  function drawDockingGuide() {
    const placement = editor.edgePlacement?.tool === "docking" ? editor.edgePlacement : null;
    for (const [index, edge] of (editor.activeDockingFaces?.() ?? []).entries()) {
      drawDockingEdge(edge, index === 0 ? "#86f0ec" : "#ffce85");
      const at = toScreen((edge.start.x + edge.end.x) / 2, (edge.start.y + edge.end.y) / 2);
      tag(at.x + 10, at.y + 4, String(index + 1));
    }
    drawContourPickGuide(placement, "#86f0ec", edge => drawDockingEdge(edge, "#bbfffb"));
  }

  function drawContourPickGuide(placement, color, drawEdge) {
    if (!placement || space || gesture?.type === "pan") return;
    const part = placement.stage === "part" && hover ? hitPart(hover, placement.memberIds, true)?.instance
      : editor.edgeTargetPart?.();
    if (!part) return;
    ctx.save();
    ctx.strokeStyle = color;
    ctx.lineWidth = placement.stage === "part" ? 2.5 : 1;
    if (placement.stage === "edge") ctx.setLineDash([4, 4]);
    strokeOutline(partOutline(part));
    ctx.restore();
    if (placement.stage === "edge" && hover) {
      const edge = hoveredDockingEdge(part, toScreen(hover.x, hover.y));
      if (edge) drawEdge(edge);
    }
  }

  function drawAttachmentMarker(point, selected) {
    const screen = toScreen(point.x, point.y);
    ctx.save();
    ctx.beginPath();
    ctx.arc(screen.x, screen.y, selected ? 6 : 4, 0, Math.PI * 2);
    ctx.fillStyle = "#69cfff";
    ctx.strokeStyle = selected ? "#d7f6ff" : "#17394e";
    ctx.lineWidth = 1.6;
    ctx.fill();
    ctx.stroke();
    ctx.restore();
  }

  function drawAttachmentEdge({ start, end }, selected) {
    const a = toScreen(start.x, start.y), b = toScreen(end.x, end.y);
    ctx.save();
    ctx.beginPath();
    ctx.moveTo(a.x, a.y);
    ctx.lineTo(b.x, b.y);
    ctx.strokeStyle = "#193646";
    ctx.lineWidth = selected ? 5 : 4;
    ctx.stroke();
    ctx.lineWidth = selected ? 3 : 2;
    ctx.strokeStyle = "#82f4bd";
    ctx.stroke();
    ctx.restore();
  }

  function drawAttachmentGuide() {
    const overlay = editor.attachmentOverlay?.();
    if (!overlay) return;
    const { points, edges, selected } = overlay;
    edges.forEach((edge, index) => {
      if (edge) drawAttachmentEdge(edge, selected?.type === "edge" && selected.index === index);
    });
    points.forEach((point, index) => drawAttachmentMarker(point, selected?.type === "snap" && selected.index === index));
    const placement = editor.edgePlacement?.tool === "attachment-edge" ? editor.edgePlacement : null;
    drawContourPickGuide(placement, "#82f4bd", edge => drawAttachmentEdge(edge, true));
    if (editor.snapPlacement && hover && !space && gesture?.type !== "pan") drawAttachmentMarker(hover, true);
  }

  function drawConnectionDiagnostics() {
    const comparison = editor.connectionDiagnostics?.();
    if (!comparison) return;
    const { points, rails, collision } = comparison;
    const sourceColor = "#8ce7ff", targetColor = "#ffd584";
    ctx.save();
    if (collision.pair) {
      ctx.fillStyle = "#ff66551d";
      ctx.strokeStyle = "#ffafa2";
      ctx.lineWidth = 1.5;
      ctx.setLineDash([4, 4]);
      for (const vertices of [collision.pair.first, collision.pair.second]) {
        const path = polygonPath(vertices);
        ctx.fill(path);
        ctx.stroke(path);
      }
    }
    if (rails) {
      for (const [edge, color, dash] of [[rails.first, sourceColor, []], [rails.second, targetColor, [6, 4]]]) {
        const a = toScreen(edge.start.x, edge.start.y), b = toScreen(edge.end.x, edge.end.y);
        ctx.beginPath();
        ctx.moveTo(a.x, a.y);
        ctx.lineTo(b.x, b.y);
        if (edge.normal && !edge.nativeWithoutNormal) {
          const x = (a.x + b.x) / 2, y = (a.y + b.y) / 2;
          ctx.moveTo(x, y);
          ctx.lineTo(x + 13 * edge.normal.x, y - 13 * edge.normal.y);
        }
        ctx.setLineDash(dash);
        ctx.lineWidth = 3.5;
        ctx.strokeStyle = color;
        ctx.stroke();
      }
    }
    if (points) {
      const a = toScreen(points.first.x, points.first.y), b = toScreen(points.second.x, points.second.y);
      ctx.beginPath();
      ctx.moveTo(a.x, a.y);
      ctx.lineTo(b.x, b.y);
      ctx.setLineDash([3, 3]);
      ctx.strokeStyle = "#edfaff";
      ctx.lineWidth = 1.2;
      ctx.stroke();
      ctx.setLineDash([]);
      ctx.lineWidth = 2;
      for (const [p, radius, color] of [[b, 8, targetColor], [a, 5, sourceColor]]) {
        ctx.beginPath();
        ctx.arc(p.x, p.y, radius, 0, Math.PI * 2);
        ctx.strokeStyle = color;
        ctx.stroke();
      }
    }
    ctx.restore();
  }

  function drawParachuteMarker(point, color) {
    const { x, y } = toScreen(point.x, point.y);
    ctx.save();
    ctx.beginPath();
    ctx.moveTo(x - 12, y - 11);
    ctx.bezierCurveTo(x - 11, y - 25, x + 11, y - 25, x + 12, y - 11);
    ctx.lineTo(x - 12, y - 11);
    ctx.lineTo(x, y);
    ctx.lineTo(x + 12, y - 11);
    ctx.moveTo(x, y - 11);
    ctx.lineTo(x, y);
    ctx.moveTo(x + 2, y);
    ctx.arc(x, y, 2, 0, Math.PI * 2);
    ctx.strokeStyle = "#183955";
    ctx.lineWidth = 4.5;
    ctx.stroke();
    ctx.strokeStyle = color;
    ctx.lineWidth = 1.8;
    ctx.stroke();
    ctx.restore();
  }

  function drawParachuteGuide() {
    const saved = editor.showParachutePosition?.();
    if (saved) drawParachuteMarker(saved, editor.parachutePlacement ? "#b8a886" : "#ffdc8c");
    if (editor.parachutePlacement && hover && !space && gesture?.type !== "pan") {
      drawParachuteMarker(hover, "#ffdc8c");
    }
  }

  function drawEngineFlames(preview) {
    if (!preview?.flames.length) return;
    let texture = flameImages.get(preview.style);
    if (!texture) {
      texture = new Image();
      texture.addEventListener("load", redraw, { once: true });
      texture.src = "./assets/engine-flames/" + preview.style + ".png";
      flameImages.set(preview.style, texture);
    }
    if (!texture.naturalWidth) return;
    // The expanded preview includes the space outside the nozzle at low ambient pressure.
    const envelopeScale = preview.style === "vacuum" ? 3.5 : 1;
    for (const { pivot, exit, width: nozzleWidth } of preview.flames) {
      const plumeWidth = (nozzleWidth ?? preview.nozzleWidth) * view.scale;
      const width = plumeWidth * envelopeScale * preview.widthScale;
      const height = plumeWidth * envelopeScale * (texture.naturalHeight / texture.naturalWidth) * preview.lengthScale;
      const base = pivot ?? exit;
      const screen = toScreen(base.x, base.y);
      ctx.save();
      ctx.translate(screen.x, screen.y);
      if (pivot) ctx.rotate(-radians(preview.angle));
      ctx.translate((exit.x - base.x) * view.scale, (base.y - exit.y) * view.scale);
      ctx.drawImage(texture, -width / 2, 0, width, height);
      ctx.restore();
    }
  }

  function drawGimbalPoints(preview) {
    if (!preview) return;
    ctx.save();
    ctx.font = "12px " + font;
    ctx.textBaseline = "bottom";
    for (const [index, { pivot, exit, explicitExit }] of preview.nozzles.entries()) {
      const at = toScreen(pivot.x, pivot.y);
      const selected = index === preview.selectedIndex;
      ctx.strokeStyle = selected ? "#85f0eb" : "#b3d7e0";
      ctx.fillStyle = "#16394b";
      ctx.lineWidth = selected ? 2 : 1;
      if (exit && explicitExit) {
        const tip = toScreen(exit.x, exit.y);
        ctx.setLineDash([4, 4]);
        ctx.beginPath();
        ctx.moveTo(at.x, at.y);
        ctx.lineTo(tip.x, tip.y);
        ctx.stroke();
        ctx.setLineDash([]);
        ctx.fillRect(tip.x - 3, tip.y - 3, 6, 6);
        ctx.strokeRect(tip.x - 3, tip.y - 3, 6, 6);
      }
      ctx.beginPath();
      ctx.arc(at.x, at.y, 5, 0, Math.PI * 2);
      ctx.fill();
      ctx.stroke();
      ctx.beginPath();
      ctx.moveTo(at.x - 8, at.y); ctx.lineTo(at.x + 8, at.y);
      ctx.moveTo(at.x, at.y - 8); ctx.lineTo(at.x, at.y + 8);
      ctx.stroke();
      ctx.lineWidth = 3;
      ctx.strokeStyle = "#12354b";
      ctx.fillStyle = "#c7fffb";
      ctx.strokeText(String(index + 1), at.x + 9, at.y - 3);
      ctx.fillText(String(index + 1), at.x + 9, at.y - 3);
    }
    if (editor.gimbalPlacement && !preview.choosingMembers && hover && !space && gesture?.type !== "pan") {
      const at = toScreen(hover.x, hover.y);
      ctx.lineWidth = 1;
      ctx.strokeStyle = "#85f0eb";
      if (editor.gimbalPlacement.mode === "exit") ctx.strokeRect(at.x - 5, at.y - 5, 10, 10);
      else {
        ctx.beginPath();
        ctx.moveTo(at.x - 10, at.y); ctx.lineTo(at.x + 10, at.y);
        ctx.moveTo(at.x, at.y - 10); ctx.lineTo(at.x, at.y + 10);
        ctx.stroke();
      }
    }
    ctx.restore();
  }

  function poseGimbalArtwork(scene, preview) {
    if (!preview?.artworkOwners?.size) return scene;
    const parts = orderedInstances(scene).map(part => {
      const index = preview.artworkOwners.get(gimbalInstanceKey(part));
      const pivot = preview.nozzles[index]?.pivot;
      if (!pivot) return part;
      const offset = rotate(xy(part.x - pivot.x, part.y - pivot.y), preview.angle);
      return { ...part, x: pivot.x + offset.x, y: pivot.y + offset.y, rotation: part.rotation + preview.angle };
    });
    return { ...scene, parts, resolvedInstances: true };
  }

  function drawGimbalArtworkSelection(scene, preview) {
    if (!preview?.selectedMembers.size || space) return;
    ctx.save();
    ctx.strokeStyle = "#81f5bf";
    ctx.lineWidth = 2;
    for (const part of orderedInstances(scene)) {
      if (!preview.selectedMembers.has(gimbalInstanceKey(part))) continue;
      ctx.setLineDash(part.reflected ? [4, 3] : []);
      strokeOutline(partOutline(part));
    }
    ctx.restore();
  }

  function drawHingeMark(from, to) {
    const a = toScreen(from.x, from.y);
    const b = to ? toScreen(to.x, to.y) : null;

    ctx.save();
    ctx.strokeStyle = "#ffeaaa";
    ctx.fillStyle = "#143759";
    ctx.lineWidth = 1.5;
    if (b && (b.x !== a.x || b.y !== a.y)) {
      ctx.setLineDash([6, 4]);
      ctx.beginPath(); ctx.moveTo(a.x, a.y); ctx.lineTo(b.x, b.y); ctx.stroke();
      ctx.setLineDash([]);
      ctx.fillRect(b.x - 4, b.y - 4, 8, 8);
      ctx.strokeRect(b.x - 4, b.y - 4, 8, 8);
    }
    ctx.beginPath(); ctx.arc(a.x, a.y, 5, 0, 2 * Math.PI); ctx.fill(); ctx.stroke();
    ctx.beginPath();
    ctx.moveTo(a.x - 9, a.y); ctx.lineTo(a.x + 9, a.y);
    ctx.moveTo(a.x, a.y - 9); ctx.lineTo(a.x, a.y + 9);
    ctx.stroke();
    ctx.restore();
  }

  function drawParallelogramHinge({ x, y, rectWidth, rectHeight, axisAngle = 0, direction = 1 }) {
    if (!(rectWidth > 0) || !(rectHeight > 0)) return;
    const halfWidth = rectWidth / 2;
    const fromLocal = (point) => {
      const rotated = rotate(point, axisAngle);
      return xy(x + rotated.x, y + rotated.y);
    };
    const corners = [
      xy(-halfWidth, 0), xy(halfWidth, 0), xy(halfWidth, rectHeight), xy(-halfWidth, rectHeight),
    ].map(fromLocal);

    ctx.save();
    ctx.strokeStyle = "#ffeaaa";
    ctx.lineWidth = 1.5;
    ctx.setLineDash([6, 4]);
    ctx.stroke(polygonPath(corners));
    ctx.setLineDash([]);

    const arrowStart = fromLocal(xy(direction < 0 ? halfWidth * .45 : -halfWidth * .45, rectHeight * .72));
    const arrowEnd = fromLocal(xy(direction < 0 ? -halfWidth * .62 : halfWidth * .62, rectHeight * .28));
    const a = toScreen(arrowStart.x, arrowStart.y);
    const b = toScreen(arrowEnd.x, arrowEnd.y);
    const length = Math.hypot(b.x - a.x, b.y - a.y);
    if (length > 2) {
      const dx = (b.x - a.x) / length, dy = (b.y - a.y) / length;
      const head = Math.min(8, length / 3);
      const base = xy(b.x - dx * head, b.y - dy * head);
      ctx.beginPath();
      ctx.moveTo(a.x, a.y); ctx.lineTo(b.x, b.y);
      ctx.moveTo(base.x - dy * head / 2, base.y + dx * head / 2);
      ctx.lineTo(b.x, b.y);
      ctx.lineTo(base.x + dy * head / 2, base.y - dx * head / 2);
      ctx.stroke();
    }
    ctx.restore();
    drawHingeMark(xy(x, y));
  }

  function drawHingePlacement() {
    const current = gesture?.type === "hinge" ? gesture : null;
    const from = current?.from ?? hover;
    if (!from) return;
    if (current?.placement === "parallelogram") {
      const { minX, minY, maxX, maxY } = pointBounds([from, current.to]);
      if (maxX > minX && maxY > minY) {
        drawParallelogramHinge({ x: (minX + maxX) / 2, y: minY, rectWidth: maxX - minX, rectHeight: maxY - minY });
        return;
      }
    }
    drawHingeMark(from, ["fold", "move"].includes(current?.placement) ? current.to : null);
  }

  function drawTrackHinge() {
    const concreteSelection = ["part", "group"].includes(editor.selection?.kind);
    const component = editor.activeComponent?.() ?? (concreteSelection ? editor.currentComponent?.() : null);
    if (!component || !visibleProject().components?.some(item => item.id === component.id)) return;
    const track = project().animation?.tracks.find((item) => item.componentId === component.id);
    if (!track?.hingeType || track.hingeType === "move") return;
    if (track.hingeType === "parallelogram") {
      drawParallelogramHinge(track);
    } else if (track.hingeType === "fold" && track.axisLength > 0) {
      const angle = radians(track.axisAngle);
      const dx = Math.cos(angle) * track.axisLength / 2;
      const dy = Math.sin(angle) * track.axisLength / 2;
      drawHingeMark(xy(track.x - dx, track.y - dy), xy(track.x + dx, track.y + dy));
    } else drawHingeMark(track);
  }

  function drawSelection() {
    const part = editor.activePart();
    const shape = editor.selection?.kind === "decal" ? editor.selected() : null;
    if (!part || !shape || ["brush", "reference"].includes(options.tool)) return;
    const padding = ["line", "stroke"].includes(shape.type) ? shape.lineWidth : 0;
    const width = Math.max(8 / view.scale, Math.abs(shape.width) + padding);
    const height = Math.max(8 / view.scale, Math.abs(shape.height) + padding);
    const segments = Math.max(1, Math.ceil(Math.abs(pipeBend(part)) / 4));
    const outline = decalOutline(shape, width, height, segments);
    ctx.save();
    ctx.lineWidth = 1;
    ctx.setLineDash([4, 4]);
    for (const instance of orderedInstances()) {
      if (instance.id !== part.id) continue;
      ctx.strokeStyle = instance.reflected ? "rgba(166,237,255,.65)" : "#a6edff";
      ctx.stroke(polygonPath(outline.map(point => partToWorld(instance, point))));
    }
    ctx.restore();
  }

  function drawMeasure() {
    const m = gesture?.type === "measure" ? gesture : measurement;
    if (!m) return;
    const a = toScreen(m.from.x, m.from.y), b = toScreen(m.to.x, m.to.y);
    ctx.strokeStyle = "#ffeaaa";
    ctx.fillStyle = "#ffeaaa";
    ctx.setLineDash([6, 4]);
    ctx.beginPath(); ctx.moveTo(a.x, a.y); ctx.lineTo(b.x, b.y); ctx.stroke();
    ctx.setLineDash([]);
    ctx.fillRect(a.x - 3, a.y - 3, 6, 6); ctx.fillRect(b.x - 3, b.y - 3, 6, 6);
    const distance = tidy(Math.hypot(m.to.x - m.from.x, m.to.y - m.from.y)) + " m";
    tag((a.x + b.x) / 2 + 8, (a.y + b.y) / 2 - 8, distance);
    editor.status("measurement", "距离 " + distance);
  }

  function referenceRotationHandle(reference) {
    const top = reference.height / 2;
    return {
      tip: partScreen(reference, 0, top),
      position: partScreen(reference, 0, top + 30 / view.scale),
      pivot: toScreen(reference.x, reference.y),
    };
  }

  function drawReferenceFrame() {
    const reference = options.tool === "reference" && !space ? visibleReference() : null;
    if (!reference) return;
    const corners = referenceCorners.map(sign => {
      const p = referenceCorner(reference, sign);
      return toScreen(p.x, p.y);
    });
    ctx.save();
    ctx.strokeStyle = "#bcf5e8";
    ctx.fillStyle = "#254669";
    ctx.lineWidth = 1.5;
    ctx.setLineDash([5, 4]);
    ctx.beginPath();
    ctx.moveTo(corners[0].x, corners[0].y);
    for (const p of corners.slice(1)) ctx.lineTo(p.x, p.y);
    ctx.closePath();
    ctx.stroke();
    ctx.setLineDash([]);
    for (const p of corners) {
      ctx.fillRect(p.x - 4, p.y - 4, 8, 8);
      ctx.strokeRect(p.x - 4, p.y - 4, 8, 8);
    }
    const handle = referenceRotationHandle(reference);
    drawRotationControl(handle);
    if (gesture?.type === "reference" && gesture.angle !== undefined) {
      tag(handle.position.x + 13, handle.position.y + 4, reference.rotation + "°");
    }
    ctx.restore();
  }

  function drawSymmetryGuide() {
    if (!options.symmetryGuide) return;
    const component = editor.currentComponent?.() ?? editor.activeComponent?.();
    const frame = mirrorFrame(project(), component, editor.currentMirrorPart?.()?.mirrorAxis);
    let start, end;
    if (component || frame.rotation) {
      const { cos, sin, distance } = frame;
      const offset = distance - cos * view.x - sin * view.y;
      const x = view.x + offset * cos, y = view.y + offset * sin;
      const extent = Math.hypot(view.width, view.height) / (2 * view.scale);
      start = toScreen(x - extent * sin, y + extent * cos);
      end = toScreen(x + extent * sin, y - extent * cos);
    } else {
      const x = toScreen(frame.distance, 0).x;
      start = xy(x, 0);
      end = xy(x, view.height);
    }
    ctx.save();
    ctx.strokeStyle = "rgba(166,237,255,.8)";
    ctx.lineWidth = 1.25;
    ctx.setLineDash([7, 5]);
    ctx.beginPath();
    ctx.moveTo(start.x, start.y);
    ctx.lineTo(end.x, end.y);
    ctx.stroke();
    ctx.restore();
  }

  function targetRasterDensity() {
    return Math.min(160, Math.max(32, 2 ** Math.ceil(Math.log2(view.scale * view.ratio * 1.25))));
  }

  function clearDensitySchedule() {
    clearTimeout(densityTimer);
    cancelAnimationFrame(densityFrame);
    densityTimer = densityFrame = undefined;
  }

  function deferRasterDensity() {
    const target = targetRasterDensity();
    clearDensitySchedule();
    const visible = view.width > 0 && view.height > 0 && !document.hidden;
    if (!visible || densityPreview?.targetDensity !== target) densityPreview = undefined;
    if (!visible) return;
    if (!rasterDensity || !renderer.createDensityPreview) rasterDensity = target;
    if (target === rasterDensity) return;
    densityTimer = setTimeout(() => {
      densityTimer = undefined;
      if (!canvas.isConnected || !view.width || !view.height || document.hidden) return;
      densityPreview ??= renderer.createDensityPreview(rasterDensity, target);
      redraw();
    }, ZOOM_SETTLE_MS);
  }

  function prepareRasterFrame(preview) {
    if (densityTimer || densityFrame || gesture || document.hidden) return;
    densityFrame = requestAnimationFrame(() => {
      densityFrame = undefined;
      if (densityPreview !== preview || !canvas.isConnected || !view.width || !view.height || gesture || document.hidden) return;
      const { changed, pending } = preview.advance(performance.now() + RASTER_PREPARE_MS);
      if (changed || !pending) redraw();
      if (pending) prepareRasterFrame(preview);
    });
  }

  function drawPartPreview(scene, activationArtwork) {
    const opacity = Number.isFinite(options.partsOpacity) ? clamp(options.partsOpacity, 0, 1) : 1;
    if (opacity === 0 || !view.width || !view.height) return;
    const halfWidth = view.width / (2 * view.scale), halfHeight = view.height / (2 * view.scale);
    // Keep the last painted density while zooming. After input settles, replace cached rasters in small batches.
    rasterDensity ??= targetRasterDensity();
    const preview = densityPreview;
    const settings = { ...screen(), fairingsBehind: options.interiorPreview,
      rasterDensity: preview?.targetDensity ?? rasterDensity, densityPreview: preview,
      viewportBounds: { minX: view.x - halfWidth, maxX: view.x + halfWidth,
        minY: view.y - halfHeight, maxY: view.y + halfHeight } };
    const subject = activationArtwork ? { ...scene,
      parts: scene.parts.filter(part => !activationArtwork.dynamicParts.has(part.id)) } : scene;
    function paint(context) {
      preview?.beginFrame();
      renderer.draw(context, subject, settings);
      if (preview) {
        if (preview.endFrame()) prepareRasterFrame(preview);
        else if (!densityTimer && preview.promote()) {
          rasterDensity = preview.targetDensity;
          densityPreview = undefined;
          redraw();
        }
      }
      if (!activationArtwork) return;
      context.save();
      context.transform(settings.scale, 0, 0, -settings.scale, settings.originX, settings.originY);
      activationArtwork.paint(context);
      context.restore();
    }
    if (opacity === 1) {
      paint(ctx);
      return;
    }
    partsContext ??= canvas.ownerDocument.createElement("canvas").getContext("2d");
    const layer = partsContext.canvas;
    if (layer.width !== canvas.width) layer.width = canvas.width;
    if (layer.height !== canvas.height) layer.height = canvas.height;
    partsContext.resetTransform();
    partsContext.clearRect(0, 0, layer.width, layer.height);
    partsContext.setTransform(view.ratio, 0, 0, view.ratio, 0, 0);
    paint(partsContext);

    // Composite the entire layer once in backing pixels, so rear parts cannot
    // build up opacity through the opaque faces in front of them.
    ctx.save();
    ctx.resetTransform();
    ctx.globalAlpha = opacity;
    ctx.drawImage(layer, 0, 0);
    ctx.restore();
  }

  function draw() {
    raf = false;
    if (numericPreviewPending) {
      numericPreviewPending = false;
      editor.updateNumericPreview();
    }
    ctx.setTransform(view.ratio, 0, 0, view.ratio, 0, 0);
    grid();
    const doc = editor.drawingProject?.() ?? visibleProject();
    const draft = gesture?.type === "brush" ? strokeDecal(gesture) : gesture?.object;
    const scene = draft ? { ...doc, parts: doc.parts.map((part) =>
      part.id === gesture.part.id ? { ...part, decals: [...part.decals, draft] } : part) } : doc;
    const enginePreview = editor.enginePreviewState?.();
    const displayedScene = poseGimbalArtwork(scene, enginePreview);
    const activationArtwork = (!gesture || ["activation", "pan"].includes(gesture.type)) && editor.activationArtwork?.();
    drawEngineFlames(enginePreview);
    drawPartPreview(displayedScene, activationArtwork);
    drawCollisions();
    drawSymmetryGuide();
    const maskPlacement = editor.panelMaskPlacement;
    const maskSelection = editor.panelMaskSelection;
    if (maskPlacement || maskSelection) drawPanelMaskGuides(maskPlacement, maskSelection);
    if (!maskPlacement) handles();
    if (!activationArtwork && !enginePreview?.choosingMembers) drawPartSelection(displayedScene);
    drawSelection();
    if (!maskPlacement) drawRotationHandle();
    drawBendHandle();
    drawMeasure();
    drawReferenceFrame();
    drawSelectionBox();
    drawActivationZones();
    drawDockingGuide();
    drawAttachmentGuide();
    drawConnectionDiagnostics();
    drawParachuteGuide();
    drawGimbalArtworkSelection(displayedScene, enginePreview);
    drawGimbalPoints(enginePreview);
    if (editor.placementTool && editor.placementTool !== "hinge") return;
    if (editor.hingePlacement) {
      if (!space && gesture?.type !== "pan") drawHingePlacement();
      return;
    }
    drawTrackHinge();
    if (hover && !gesture && !space && !NO_HOVER_TOOLS.has(options.tool)) {
      const p = toScreen(hover.x, hover.y);
      ctx.strokeStyle = "#a6e8ff";
      ctx.lineWidth = 1;
      ctx.beginPath();
      if (options.tool === "brush") {
        if (!hitPart(hover)?.body) return;
        ctx.arc(p.x, p.y, Math.max(3, editor.brushStyle().lineWidth * view.scale / 2), 0, 2 * Math.PI);
      } else {
        ctx.moveTo(p.x - 11, p.y); ctx.lineTo(p.x + 11, p.y);
        ctx.moveTo(p.x, p.y - 11); ctx.lineTo(p.x, p.y + 11);
      }
      ctx.stroke();
    }
  }

  function redraw() {
    if (raf) return;
    raf = true;
    requestAnimationFrame(draw);
  }

  function reportView() {
    editor.viewChanged(view);
    redraw();
  }

  function zoom(scale, at = xy(view.width / 2, view.height / 2)) {
    const anchor = toWorld(at.x, at.y);
    view.scale = clamp(scale, 5, 1000);
    view.x = anchor.x - (at.x - view.width / 2) / view.scale;
    view.y = anchor.y + (at.y - view.height / 2) / view.scale;
    deferRasterDensity();
    reportView();
  }

  function fit() {
    const reference = visibleReference();
    fitTo(renderer.bounds(visibleProject()) ?? (reference && referenceBounds(reference)));
  }

  function fitTo(b) {
    fitted = true;
    if (!b) {
      reportView();
      return;
    }
    view.x = (b.maxX + b.minX) / 2;
    view.y = (b.maxY + b.minY) / 2;
    view.scale = clamp(Math.min((view.width - 100) / Math.max(.5, b.maxX - b.minX),
                                (view.height - 100) / Math.max(.5, b.maxY - b.minY)), 5, 240);
    deferRasterDensity();
    reportView();
  }

  function snapGrid(value, event) {
    return options.snap && !event.altKey ? Math.round(value / options.step) * options.step : value;
  }

  function snap(p, event) {
    const q = (value) => tidy(clamp(snapGrid(value, event), -LIMIT, LIMIT));
    return xy(q(p.x), q(p.y));
  }

  function snapAttachmentPoint(p, event) {
    const point = snap(p, event);
    if (event.altKey || !options.snap) return point;
    let guide, distance = Math.min(.15, 11 / view.scale);
    for (const edge of editor.snapPlacement?.guides ?? []) {
      const gap = distanceToSegment(p, edge.start, edge.end);
      if (gap < distance) {
        guide = edge;
        distance = gap;
      }
    }
    if (!guide) return point;
    const { start, end } = guide, dx = end.x - start.x, dy = end.y - start.y;
    const t = clamp(((point.x - start.x) * dx + (point.y - start.y) * dy) / (dx * dx + dy * dy), 0, 1);
    return xy(start.x + t * dx, start.y + t * dy);
  }

  function hingeEndpoint(from, world, event) {
    const point = snap(world, event);
    if (!event.shiftKey) return point;
    if (Math.abs(world.x - from.x) >= Math.abs(world.y - from.y)) point.y = from.y;
    else point.x = from.x;
    return point;
  }

  function pixel(event) {
    const r = canvas.getBoundingClientRect();
    return xy(event.clientX - r.left, event.clientY - r.top);
  }

  function hitPanelItem(part, point) {
    let vertexDistance = 10, edgeDistance = 7, vertex, edge;
    for (const instance of panelInstances(part.id)) {
      const corners = instance.vertices.map(item => partScreen(instance, item.x, item.y));
      for (const [index, item] of instance.vertices.entries()) {
        const a = corners[index], b = corners[(index + 1) % corners.length];
        const vertexGap = Math.hypot(point.x - a.x, point.y - a.y);
        if (vertexGap < vertexDistance) {
          vertex = { type: "panel-vertex", instance, item };
          vertexDistance = vertexGap;
        }
        const edgeGap = distanceToSegment(point, a, b);
        if (edgeGap < edgeDistance) {
          edge = { type: "panel-edge", instance, item };
          edgeDistance = edgeGap;
        }
      }
    }
    return vertex ?? edge;
  }

  function hitStation(part, p) {
    if (part.kind === "panel") return;
    let distance = 12, result;
    for (const item of part.profile) {
      for (const sign of [-1, 1]) {
        const pos = partScreen(part, sign * item.width / 2, item.y);
        const d = Math.hypot(p.x - pos.x, p.y - pos.y);
        if (d < distance) { distance = d; result = { item, sign }; }
      }
    }
    return result;
  }

  function hitPart(world, memberIds, geometryOnly = false) {
    const doc = visibleProject();
    const instances = orderedInstances(doc);
    for (let i = instances.length - 1; i >= 0; i--) {
      const instance = instances[i];
      if (memberIds && !memberIds.has(instance.id)) continue;
      const local = worldToPart(instance, world);
      const body = withinHull(instance, local) && (geometryOnly || panelMaskContains(instance, local.x, local.y));
      const socket = body ? null : socketInWorld(instance);
      if (body || (socket && withinCircle(world, socket)) || withinBareTip(instance, world)) {
        const part = instance.reflected ? doc.parts.find((source) => source.id === instance.id) : instance;
        return { part, instance, local, body };
      }
    }
    return null;
  }

  function bareTipCrossesBox(part, box) {
    const tip = barePipeTip(part);
    if (!tip) return false;
    const center = rigidToWorld(part, tip);
    if (inBounds(toScreen(center.x, center.y), box)) return true;

    const { minX, minY, maxX, maxY } = box;
    const corners = [xy(minX, minY), xy(maxX, minY), xy(maxX, maxY), xy(minX, maxY)]
      .map(point => worldToRigid(part, toWorld(point.x, point.y)));
    return corners.some((first, i) => {
      let a = first, b = corners[(i + 1) % corners.length];
      if (a.y > tip.y && b.y > tip.y) return false;
      if (a.y > tip.y || b.y > tip.y) {
        // Only the segment on the rounded side of the root can reach the tip.
        const t = (tip.y - a.y) / (b.y - a.y);
        const cut = xy(a.x + t * (b.x - a.x), tip.y);
        if (a.y > tip.y) a = cut;
        else b = cut;
      }
      return distanceToSegment(tip, a, b) <= tip.radius;
    });
  }

  function boxParts(start, end, memberIds) {
    if (Math.hypot(end.x - start.x, end.y - start.y) < MODIFIED_CLICK_DISTANCE) {
      const hit = hitPart(toWorld(end.x, end.y), memberIds);
      return hit ? [hit.instance] : [];
    }
    const box = pointBounds([start, end]);
    const center = toWorld((box.minX + box.maxX) / 2, (box.minY + box.maxY) / 2);
    const crossing = end.x < start.x;
    const parts = [];
    const worldToScreen = (point) => toScreen(point.x, point.y);
    for (const instance of orderedInstances()) {
      if (memberIds && !memberIds.has(instance.id)) continue;
      if (instance.kind === "panel" && instance.panelMasks?.length) {
        if (maskedPanelInBox(instance, box, crossing, point => worldToScreen(rigidToWorld(instance, point)))) {
          parts.push(instance);
        }
        continue;
      }
      const vertices = hullVertices(instance).map(worldToScreen);
      const bodyIncluded = crossing
        ? withinHull(instance, worldToPart(instance, center)) ||
          withinBareTip(instance, center) ||
          vertices.some((point, i) => segmentCrossesBox(point, vertices[(i + 1) % vertices.length], box)) ||
          bareTipCrossesBox(instance, box)
        : [...vertices, ...bareTipBoundsCorners(instance, worldToScreen)].every(point => inBounds(point, box));
      const cap = socketInWorld(instance);
      const circle = cap ? { ...toScreen(cap.x, cap.y), radius: cap.radius * view.scale } : null;
      const included = !circle ? bodyIncluded : crossing
        ? bodyIncluded || circleCrossesBox(circle, box)
        : bodyIncluded && circleBoundsCorners(circle).every(point => inBounds(point, box));
      if (included) parts.push(instance);
    }
    return parts;
  }

  function boxPartIds(start, end) {
    return [...new Set(boxParts(start, end).map(part => part.id))];
  }

  function editingInstance(part, world) {
    if (project().decalsOnTop !== false) {
      return orderedInstances().findLast(instance =>
        instance.id === part.id && withinHull(instance, worldToPart(instance, world))) ?? part;
    }
    const hit = hitPart(world);
    return hit?.part.id === part.id ? hit.instance : part;
  }

  function panelMaskInstance(partId, world) {
    let nearest, distance = Infinity;
    for (const instance of panelInstances(partId).reverse()) {
      const local = worldToPart(instance, world);
      if (withinHull(instance, local)) return instance;
      const vertices = instance.vertices;
      for (const [index, vertex] of vertices.entries()) {
        const gap = distanceToSegment(local, vertex, vertices[(index + 1) % vertices.length]);
        if (gap < distance) {
          distance = gap;
          nearest = instance;
        }
      }
    }
    return nearest;
  }

  function hitDecal(part, local) {
    return part.decals.findLastIndex((item) => {
      const point = rotate(xy(local.x - item.x, local.y - item.y), -item.rotation);
      const { x, y } = point;
      if (item.type === "line") {
        return distanceToSegment(point, xy(-item.width / 2, -item.height / 2), xy(item.width / 2, item.height / 2))
          < item.lineWidth / 2 + 5 / view.scale;
      }
      if (item.type === "stroke") {
        const padding = item.lineWidth / 2 + 5 / view.scale;
        const path = strokePath(item.points, item.width, item.height);
        return path.some((b, i) => distanceToSegment(point, path[Math.max(0, i - 1)], b) <= padding);
      }
      if (item.type === "ellipse") return (2 * x / item.width) ** 2 + (2 * y / item.height) ** 2 <= 1;
      return Math.abs(x) <= item.width / 2 && Math.abs(y) <= item.height / 2;
    });
  }

  function hitInstanceDecal(instance, world, local) {
    if (!instance.decals.length) return null;
    local ??= worldToPart(instance, world);
    if (!withinHull(instance, local) || !panelMaskContains(instance, local.x, local.y)) return null;
    const index = hitDecal(instance, local);
    return index < 0 ? null : { item: instance.decals[index], index, instance, local };
  }

  function frontDecal(source, reflection) {
    return source && (!reflection || source.index > reflection.index) ? source : reflection;
  }

  function hitSurfaceDecal(hit, world) {
    if (!hit) return null;
    const front = hit.body ? hitInstanceDecal(hit.instance, world, hit.local) : null;
    return hit.instance.reflected ? frontDecal(hitInstanceDecal(hit.part, world), front) : front;
  }

  function hitTopDecal(world, surface, fairingIds) {
    const instances = orderedInstances();
    let coveredByNormalLayer = false;
    for (let index = instances.length - 1; index >= 0; index--) {
      const front = instances[index];
      const coversPoint = front.id === surface?.part.id;
      if (isFairingArtwork(front, fairingIds)) {
        // The renderer draws each fairing normally and only promotes decals within one adjacent run of other parts.
        if (coveredByNormalLayer) break;
        if (coversPoint) {
          const hit = hitSurfaceDecal(surface, world);
          return hit ? { ...hit, part: surface.part } : null;
        }
        continue;
      }
      let part = front;
      let hit = hitInstanceDecal(front, world);
      // Mirror instances are adjacent within their original part's layer.
      if (front.reflected && instances[index - 1]?.id === front.id) {
        part = instances[--index];
        hit = frontDecal(hitInstanceDecal(part, world), hit);
      }
      if (hit) return { ...hit, part };
      coveredByNormalLayer ||= coversPoint;
    }
    return null;
  }

  function beginDecal(part, { item, instance, local }, start) {
    const before = editor.history.snapshot;
    selectPartItem(part, "decal", item.id);
    return { type: "decal", item, part, instance, start, before, from: local, origin: xy(item.x, item.y) };
  }

  function shape(from, to, tool, shift, id) {
    let dx = clamp(to.x - from.x, -LIMIT, LIMIT);
    let dy = clamp(to.y - from.y, -LIMIT, LIMIT);
    if (shift && tool === "line") {
      if (Math.abs(dx) >= Math.abs(dy)) dy = 0;
      else dx = 0;
    } else if (shift) {
      const size = Math.max(Math.abs(dx), Math.abs(dy));
      dx = Math.sign(dx || 1) * size; dy = Math.sign(dy || 1) * size;
    }
    return { id, type: tool === "circle" ? "ellipse" : tool,
      x: tidy(from.x + dx / 2), y: tidy(from.y + dy / 2),
      width: tool === "line" ? tidy(dx) : Math.max(.005, tidy(Math.abs(dx))),
      height: tool === "line" ? tidy(dy) : Math.max(.005, tidy(Math.abs(dy))),
      color: editor.ink(), lineWidth: .035, opacity: 1, rotation: 0 };
  }

  function selectPartItem(part, kind, id) {
    if (part.id !== editor.activePart()?.id) editor.activatePart(part.id);
    editor.select(kind, id);
  }

  function appendBrushPoint(brush, world, final = false) {
    const local = worldToPart(brush.instance, world);
    const next = xy(clamp(local.x, -LIMIT, LIMIT), clamp(local.y, -LIMIT, LIMIT));
    const last = brush.points.at(-1);
    if (last && Math.hypot(next.x - last.x, next.y - last.y) < (final ? .0001 : brush.spacing)) return;
    if (brush.points.length === MAX_STROKE_POINTS) {
      brush.points = brush.points.filter((_, index) => index % 2 === 0 || index === MAX_STROKE_POINTS - 1);
      brush.spacing *= 2;
    }
    brush.points.push(next);
  }

  function beginGroup(group, start, world, type, instance) {
    const origin = captureGroup(project(), group);
    if (!origin) return null;
    if (activeTransform()?.id !== group.id) editor.select("group", group.id);
    return { group, start, from: world, origin, type, instance, before: editor.history.snapshot,
      transferIds: type === "group-move" ? [...group.memberIds] : undefined,
      angle: degrees(Math.atan2(world.y - origin.y, world.x - origin.x)) };
  }

  function updateGroupGesture(current, p, world, event) {
    const { group, start, from, origin, instance, angle, type } = current;
    const moving = Math.hypot(p.x - start.x, p.y - start.y) > 2;
    if (moving) current.moved = true;
    if (type === "group-move") {
      const delta = dragDelta(world, from, instance);
      const target = moving ? snap(xy(origin.x + delta.x, origin.y + delta.y), event) : origin;
      moveGroup(project(), group, origin, target.x, target.y);
    } else if (!moving || Math.hypot(world.x - origin.x, world.y - origin.y) * view.scale > 3) {
      const currentAngle = degrees(Math.atan2(world.y - origin.y, world.x - origin.x));
      const target = origin.rotation + signedAngle(currentAngle - angle);
      const snapped = event.shiftKey ? Math.round(target / 15) * 15 : target;
      rotateGroup(project(), group, origin, moving ? tidy(signedAngle(snapped)) : origin.rotation);
    }
    numericPreviewPending = true;
  }

  function moveSelection(current, p, world, event) {
    if (Math.hypot(p.x - current.start.x, p.y - current.start.y) <= 2) {
      movePartSelection(current.selection, 0, 0);
      return;
    }
    const { anchor, from, instance, selection } = current;
    const delta = dragDelta(world, from, instance);
    movePartSelection(selection, snapGrid(anchor.x + delta.x, event) - anchor.x,
      snapGrid(anchor.y + delta.y, event) - anchor.y);
  }

  function movePartOrDecal(current, p, world, event) {
    const { part, instance, from, origin, start, type, item } = current;
    const point = type === "part" ? world : worldToPart(instance, world);
    const delta = dragDelta(point, from, type === "part" ? instance : undefined);
    const moving = Math.hypot(p.x - start.x, p.y - start.y) > 2;
    Object.assign(item ?? part, moving ? snap(xy(origin.x + delta.x, origin.y + delta.y), event) : origin);
    numericPreviewPending = true;
  }

  function findComponentDrop(current, p, event) {
    if (!current?.transferIds?.length) return null;
    if (Math.hypot(p.x - current.start.x, p.y - current.start.y) <= 2) {
      editor.clearComponentDrop?.();
      return null;
    }
    return editor.componentDropAt?.(event.clientX, event.clientY, current.transferIds) ?? null;
  }

  function resetMovePreview(current) {
    if (current.type === "multi-move") {
      movePartSelection(current.selection, 0, 0);
    } else if (current.type === "group-move") {
      const { group, origin } = current;
      moveGroup(project(), group, origin, origin.x, origin.y);
    } else {
      Object.assign(current.part, current.origin);
    }
    numericPreviewPending = true;
  }

  function bendDirection(part, world) {
    const local = worldToRigid(part, world);
    return xy(local.x, local.y - part.profile[0].y);
  }

  function updateBendGesture(current, p, world, event) {
    const { part, start, angle, bend } = current;
    const moving = Math.hypot(p.x - start.x, p.y - start.y) > 2;
    const direction = bendDirection(part, world);
    if (moving && Math.hypot(direction.x, direction.y) * view.scale <= 3) return;
    // The chord from the base to the tip turns through half the arc angle.
    const currentAngle = degrees(Math.atan2(direction.x, direction.y));
    const target = bend + 2 * signedAngle(currentAngle - angle);
    const snapped = event.shiftKey ? Math.round(target / 15) * 15 : target;
    const limit = pipeBendLimit(part);
    part.bend = moving ? tidy(clamp(snapped, -limit, limit)) : bend;
    numericPreviewPending = true;
  }

  function startPanelItem(part, start, world) {
    const target = hitPanelItem(part, start);
    if (!target) return null;
    const { instance, item, type } = target;
    if (type === "panel-edge") return { type, part, id: item.id, start };
    editor.selectPanelItem(part.id, "vertex", item.id);
    return { type, part, instance, id: item.id, start, before: editor.history.snapshot,
      from: worldToPart(instance, world), origin: xy(item.x, item.y) };
  }

  function updatePanelVertex({ part, instance, id, start, from, origin }, point, world, event) {
    const local = worldToPart(instance, world);
    const target = Math.hypot(point.x - start.x, point.y - start.y) > 2
      ? snap(xy(origin.x + local.x - from.x, origin.y + local.y - from.y), event)
      : origin;
    const valid = movePanelVertex(part, id, target.x, target.y);
    if (valid) numericPreviewPending = true;
    return valid;
  }

  function beginSelection(start, world, movePart) {
    const activeGroup = activeTransform();
    const groupBounds = activeGroup && groupFrame(activeGroup);
    const groupHandle = groupBounds && groupRotationHandle(activeGroup, groupBounds);
    if (!movePart && groupHandle &&
        Math.hypot(start.x - groupHandle.position.x, start.y - groupHandle.position.y) <= 12) {
      return beginGroup(activeGroup, start, world, "group-rotate");
    }

    const hit = hitPart(world);
    const fairingIds = markedFairingIds(visibleProject());
    const hitForeground = options.interiorPreview && hit && !isFairingArtwork(hit.instance, fairingIds);
    const individual = !collectiveSelection();
    const selected = !movePart && individual && selectedPart();
    const part = hitForeground && isFairingArtwork(selected, fairingIds) ? null : selected;
    if (part?.kind === "panel") {
      const operation = startPanelItem(part, start, world);
      if (operation) return operation;
    }
    const pickedIds = editor.selection?.kind === "multiple" ? selectedPartIds() : [];
    if (hit && pickedIds.includes(hit.part.id)) {
      const selection = capturePartSelection(project(), pickedIds, editor.selectedAssemblyIds?.() ?? []);
      if (selection) {
        const movesWithMirrorAxis = selection.movingAxes.has(hit.part.id);
        const anchor = movesWithMirrorAxis ? hit.instance : hit.part;
        return { type: "multi-move", start, from: world, selection, before: editor.history.snapshot,
          transferIds: [...pickedIds], anchor: xy(anchor.x, anchor.y),
          instance: movesWithMirrorAxis ? undefined : hit.instance };
      }
    }

    const component = editor.activeComponent?.();
    if (hit && component && componentMembers(component).includes(hit.part.id)) {
      const operation = beginGroup(component, start, world, "group-move");
      if (operation) return { ...operation, clickedPart: hit.part.id };
    }
    const active = editor.activePart();
    const editingPart = hit && active?.id === hit.part.id &&
      ["part", "station", "decal"].includes(editor.selection?.kind);
    const topDecal = individual && !movePart && project().decalsOnTop !== false
      ? hitTopDecal(world, hit, fairingIds) : null;
    const hoveredGroup = hit && !editingPart && !topDecal && editor.groupForPart?.(hit.part.id);
    if (hoveredGroup) {
      const operation = beginGroup(hoveredGroup, start, world, "group-move", hit.instance);
      if (operation) return operation;
    }
    if (!hit && groupBounds && inBounds(worldToPart(activeGroup, world), groupBounds)) {
      return beginGroup(activeGroup, start, world, "group-move");
    }

    if (part) {
      if (part.kind === "pipe") {
        const point = bendHandle(part);
        if (Math.hypot(start.x - point.x, start.y - point.y) <= 11) {
          const direction = bendDirection(part, world);
          return { type: "bend", part, start, before: editor.history.snapshot,
            angle: degrees(Math.atan2(direction.x, direction.y)), bend: pipeBend(part) };
        }
      }
      const handle = rotationHandle(part);
      if (handle && Math.hypot(start.x - handle.position.x, start.y - handle.position.y) <= 12) {
        return { type: "rotate", part, start, before: editor.history.snapshot,
          angle: degrees(Math.atan2(world.y - part.y, world.x - part.x)), rotation: part.rotation };
      }
    }

    const station = !movePart && individual && active && !(hitForeground && isFairingArtwork(active, fairingIds))
      && hitStation(active, start);
    if (station) {
      const { item, sign } = station;
      selectPartItem(active, "station", item.id);
      const projection = active.kind === "pipe" ? { ...active, bend: pipeBend(active),
        profile: active.profile.map(point => ({ ...point })) } : active;
      return { type: "station", item, part: active, projection, before: editor.history.snapshot,
        from: worldToPart(projection, world), origin: xy(sign * item.width / 2, item.y) };
    }

    if (topDecal) return beginDecal(topDecal.part, topDecal, start);
    if (!hit) {
      if (!component) editor.select("part");
      return null;
    }
    const decal = !movePart && hitSurfaceDecal(hit, world);
    if (decal) return beginDecal(hit.part, decal, start);
    const before = editor.history.snapshot;
    selectPartItem(hit.part, "part", hit.part.id);
    return { type: "part", part: hit.part, instance: hit.instance, start, from: world, before,
      transferIds: [hit.part.id], origin: xy(hit.part.x, hit.part.y) };
  }

  function beginReference(start, world) {
    const reference = visibleReference();
    if (!reference) return null;
    const { x, y, width, height, rotation } = reference;
    const origin = { x, y, width, height, rotation };
    const handle = referenceRotationHandle(reference).position;
    const drag = { type: "reference", start, from: world, origin, reference };
    if (Math.hypot(start.x - handle.x, start.y - handle.y) <= 12) {
      const angle = degrees(Math.atan2(world.y - y, world.x - x));
      return { ...drag, angle, before: editor.history.snapshot };
    }

    let corner, distance = 11;
    for (const sign of referenceCorners) {
      const point = referenceCorner(reference, sign);
      const p = toScreen(point.x, point.y);
      const d = Math.hypot(p.x - start.x, p.y - start.y);
      if (d < distance) {
        distance = d;
        corner = sign;
      }
    }
    const local = worldToRigid(reference, world);
    const inside = Math.abs(local.x) <= width / 2 && Math.abs(local.y) <= height / 2;
    if (!inside && !corner) return null;
    return { ...drag, corner, before: editor.history.snapshot };
  }

  function moveReference(current, p, world, event) {
    const { start, from, origin, corner, reference, angle } = current;
    const moved = Math.hypot(p.x - start.x, p.y - start.y) > 2;
    let geometry = origin;
    if (moved && angle !== undefined) {
      const dx = world.x - origin.x, dy = world.y - origin.y;
      if (Math.hypot(dx, dy) * view.scale < 3) return;
      const target = origin.rotation + signedAngle(degrees(Math.atan2(dy, dx)) - angle);
      const rotation = event.shiftKey ? Math.round(target / 15) * 15 : target;
      geometry = { rotation: tidy(signedAngle(rotation)) };
    } else if (moved) {
      const delta = xy(world.x - from.x, world.y - from.y);
      if (corner) {
        const { x, y } = referenceCorner(origin, corner);
        geometry = resizeReference(origin, corner, xy(
          snapGrid(x + delta.x, event) - x,
          snapGrid(y + delta.y, event) - y,
        ));
      } else {
        geometry = snap(xy(origin.x + delta.x, origin.y + delta.y), event);
      }
    }
    Object.assign(reference, geometry);
    editor.updateReferencePreview?.();
  }

  canvas.addEventListener("pointerdown", (event) => {
    if (gesture || (event.button !== 0 && event.button !== 1)) return;
    event.preventDefault();
    canvas.focus({ preventScroll: true });
    const start = pixel(event), world = toWorld(start.x, start.y);
    const placement = editor.hingePlacement?.type;
    const activation = editor.activationPlacement;
    const edge = editor.edgePlacement;
    const snapGuide = editor.snapPlacement;
    const parachute = editor.parachutePlacement;
    const gimbal = editor.gimbalPlacement;
    const tool = space || event.button === 1 ? "pan" : editor.placementTool ?? options.tool;
    if (tool === "pan") gesture = { type: "pan", start, center: xy(view.x, view.y) };
    else if (tool === "docking" || tool === "attachment-edge") gesture = { type: tool, placement: edge, start };
    else if (tool === "attachment-snap") gesture = { type: tool, placement: snapGuide, start };
    else if (tool === "parachute") gesture = { type: "parachute", placement: parachute, start };
    else if (tool === "gimbal") gesture = { type: "gimbal", placement: gimbal, start, to: start };
    else if (tool === "activation") {
      const from = snap(world, event);
      gesture = { type: "activation", placement: activation, start, from, to: from };
    }
    else if (tool === "panel-mask") {
      const partId = editor.panelMaskPlacement?.partId;
      const instance = panelMaskInstance(partId, world);
      if (!instance) return;
      const from = snap(worldToPart(instance, world), event);
      gesture = { type: "panel-mask", partId, instance, start, from, to: from };
    }
    else if (tool === "hinge") {
      const from = snap(world, event);
      gesture = { type: "hinge", placement, start, from, to: from };
    }
    else if (tool === "measure") {
      const at = snap(world, event);
      gesture = { type: "measure", from: at, to: at };
    } else if (tool === "select" && editor.sequencePicking === "point") {
      const hit = hitPart(world);
      if (!hit) return editor.status("message", "请点击需要设铰链的零件");
      gesture = { type: "sequence-pick", start, id: hit.part.id };
    } else if (tool === "select" && (event.ctrlKey || event.metaKey)) {
      const hit = hitPart(world);
      if (hit) gesture = { type: "toggle-part", start, from: world, id: hit.part.id };
    } else if (tool === "select") gesture = beginSelection(start, world, false);
    else if (tool === "box") {
      const modified = event.ctrlKey || event.metaKey;
      gesture = { type: "box", start, to: start, additive: modified || event.shiftKey, modified };
    }
    else if (tool === "reference") gesture = beginReference(start, world);
    else if (tool === "brush") {
      const hit = hitPart(world);
      if (!hit?.body) return editor.status("message", "请在零件表面开始绘制");
      if (hit.part.id !== editor.activePart()?.id) editor.activatePart(hit.part.id);
      const { color, lineWidth } = editor.brushStyle();
      gesture = { type: "brush", part: hit.part, instance: hit.instance, id: createId(), color, lineWidth,
        points: [], spacing: Math.max(.001, 1.25 / view.scale) };
      appendBrushPoint(gesture, world);
    } else {
      const part = editor.activePart();
      if (!part) return editor.status("message", "请先添加或选择零件");
      const instance = editingInstance(part, world);
      const at = snap(worldToPart(instance, world), event);
      if (tool === "station") {
        if (part.kind === "panel") return editor.status("message", "请使用选择工具编辑装甲板顶点");
        if (editor.insert(at.y, Math.abs(at.x) > .025 ? 2 * Math.abs(at.x) : profileWidth(part.profile, at.y))) {
          editor.setTool("select", false);
        }
        return;
      }
      gesture = { type: "draw", tool, part, instance, start, from: at, object: shape(at, at, tool, false, createId()) };
    }
    if (!gesture) return;
    gesture.pointerId = event.pointerId;
    canvas.setPointerCapture(event.pointerId);
    redraw();
  });

  canvas.addEventListener("pointermove", (event) => {
    if (gesture && gesture.pointerId !== event.pointerId) return;
    const p = pixel(event), world = toWorld(p.x, p.y);
    if (editor.placementTool && editor.placementTool !== "hinge" && !space &&
        (!gesture || gesture.type === editor.placementTool)) {
      hover = editor.edgePlacement ? world : editor.snapPlacement ? snapAttachmentPoint(world, event) : snap(world, event);
      if (gesture?.type === "activation") gesture.to = hover;
      if (gesture?.type === "gimbal" && gesture.placement.mode === "members") gesture.to = p;
      if (gesture?.type === "panel-mask") {
        gesture.to = snap(worldToPart(gesture.instance, world), event);
        hover = partToWorld(gesture.instance, gesture.to);
      }
      editor.status("coordinates", "X " + tidy(hover.x) + "   Y " + tidy(hover.y) + " m");
      redraw();
      return;
    }
    if (editor.hingePlacement && !space && (!gesture || gesture.type === "hinge")) {
      hover = ["fold", "move"].includes(gesture?.placement) ? hingeEndpoint(gesture.from, world, event) : snap(world, event);
      if (gesture) gesture.to = hover;
      editor.status("coordinates", "X " + hover.x + "   Y " + hover.y + " m");
      redraw();
      return;
    }
    hover = options.tool === "brush" ? world : snap(world, event);
    if (!gesture && !space && ["station", "rect", "circle", "line"].includes(options.tool)) {
      const part = editor.activePart();
      if (part) {
        const instance = editingInstance(part, world);
        hover = partToWorld(instance, snap(worldToPart(instance, world), event));
      }
    }
    editor.status("coordinates", "X " + tidy(hover.x) + "   Y " + tidy(hover.y) + " m");
    if (gesture?.type === "toggle-part" && Math.hypot(p.x - gesture.start.x, p.y - gesture.start.y) >= MODIFIED_CLICK_DISTANCE) {
      const { start, from, pointerId } = gesture;
      gesture = beginSelection(start, from, true);
      if (gesture) gesture.pointerId = pointerId;
    }
    if (gesture?.transferIds) {
      gesture.overComponentSection = Boolean(findComponentDrop(gesture, p, event));
      if (gesture.overComponentSection) {
        gesture.moved = true;
        resetMovePreview(gesture);
        redraw();
        return;
      }
    }
    if (gesture?.type === "pan") {
      view.x = gesture.center.x - (p.x - gesture.start.x) / view.scale;
      view.y = gesture.center.y + (p.y - gesture.start.y) / view.scale;
      reportView();
    } else if (gesture?.type === "reference") {
      moveReference(gesture, p, world, event);
    } else if (gesture?.type === "box") {
      gesture.to = p;
    } else if (gesture?.type === "group-move" || gesture?.type === "group-rotate") {
      updateGroupGesture(gesture, p, world, event);
    } else if (gesture?.type === "multi-move") {
      moveSelection(gesture, p, world, event);
    } else if (gesture?.type === "bend") {
      updateBendGesture(gesture, p, world, event);
    } else if (gesture?.type === "panel-vertex") {
      updatePanelVertex(gesture, p, world, event);
    } else if (gesture?.type === "station") {
      const { part, projection, origin, from, item } = gesture;
      const local = worldToPart(projection, world);
      const dx = local.x - from.x, dy = local.y - from.y;
      const point = snap(xy(origin.x + dx, origin.y + dy), event);
      const y = !event.shiftKey ? (Math.abs(dy) * view.scale > 1 ? point.y : origin.y) : NaN;
      const width = 2 * Math.abs(Math.abs(dx) * view.scale > 1 ? point.x : origin.x);
      updateStation(part.profile, item, y, width);
      if (part.kind === "pipe") part.bend = pipeBend({ ...part, bend: projection.bend });
      numericPreviewPending = true;
    } else if (gesture?.type === "part" || gesture?.type === "decal") {
      movePartOrDecal(gesture, p, world, event);
    } else if (gesture?.type === "rotate") {
      const { part, start, angle, rotation } = gesture;
      if (Math.hypot(world.x - part.x, world.y - part.y) * view.scale > 3) {
        const moving = Math.hypot(p.x - start.x, p.y - start.y) > 2;
        const current = degrees(Math.atan2(world.y - part.y, world.x - part.x));
        const target = rotation + signedAngle(current - angle);
        part.rotation = moving ? tidy(signedAngle(event.shiftKey ? Math.round(target / 15) * 15 : target)) : rotation;
        numericPreviewPending = true;
      }
    } else if (gesture?.type === "draw") {
      const to = snap(worldToPart(gesture.instance, world), event);
      gesture.object = shape(gesture.from, to, gesture.tool, event.shiftKey, gesture.object.id);
    } else if (gesture?.type === "brush") {
      for (const sample of event.getCoalescedEvents?.() ?? []) {
        const point = pixel(sample);
        appendBrushPoint(gesture, toWorld(point.x, point.y));
      }
      appendBrushPoint(gesture, world);
    } else if (gesture?.type === "measure") gesture.to = hover;
    if (gesture || (!space && !NO_HOVER_TOOLS.has(options.tool))) redraw();
  });

  function finish(event, canceled) {
    if (!gesture || gesture.pointerId !== event.pointerId) return;
    const current = gesture;
    gesture = null;
    if (canvas.hasPointerCapture(event.pointerId)) canvas.releasePointerCapture(event.pointerId);
    if (current.type === "parachute") {
      if (!canceled && editor.parachutePlacement === current.placement) {
        const p = pixel(event);
        if (Math.hypot(p.x - current.start.x, p.y - current.start.y) < MODIFIED_CLICK_DISTANCE) {
          editor.placeParachute(current.placement, snap(toWorld(p.x, p.y), event));
        }
      }
      redraw();
      return;
    }
    if (current.type === "attachment-snap") {
      if (!canceled && editor.snapPlacement === current.placement) {
        const p = pixel(event);
        if (Math.hypot(p.x - current.start.x, p.y - current.start.y) < MODIFIED_CLICK_DISTANCE) {
          editor.placeAttachmentSnap(current.placement, snapAttachmentPoint(toWorld(p.x, p.y), event));
        }
      }
      redraw();
      return;
    }
    if (current.type === "docking" || current.type === "attachment-edge") {
      if (!canceled && editor.edgePlacement === current.placement) {
        const p = pixel(event);
        if (Math.hypot(p.x - current.start.x, p.y - current.start.y) < MODIFIED_CLICK_DISTANCE) {
          if (current.placement.stage === "part") {
            editor.selectEdgePart(current.placement, hitPart(toWorld(p.x, p.y), current.placement.memberIds, true)?.instance);
          } else {
            editor.placeContourEdge(current.placement, hoveredDockingEdge(editor.edgeTargetPart?.(), p));
          }
        }
      }
      redraw();
      return;
    }
    if (current.type === "gimbal") {
      if (!canceled && editor.gimbalPlacement === current.placement) {
        const p = pixel(event);
        const click = Math.hypot(p.x - current.start.x, p.y - current.start.y) < MODIFIED_CLICK_DISTANCE;
        if (current.placement.mode === "members") {
          const picked = boxParts(current.start, p, current.placement.memberIds);
          editor.selectGimbalMembers(current.placement, picked, click ? "toggle" : event.shiftKey ? "remove" : "add");
        } else if (click) {
          editor.placeGimbalPoint(current.placement, snap(toWorld(p.x, p.y), event));
        } else {
          editor.status("message", "请单击蓝图设置位置");
        }
      }
      redraw();
      return;
    }
    if (current.type === "activation") {
      if (!canceled && editor.activationPlacement === current.placement) {
        const p = pixel(event);
        const to = snap(toWorld(p.x, p.y), event);
        if (Math.abs(p.x - current.start.x) >= 4 && Math.abs(p.y - current.start.y) >= 4 &&
            Math.abs(to.x - current.from.x) >= .005 && Math.abs(to.y - current.from.y) >= .005) {
          editor.placeActivation(current.placement, rectangleCorners(current.from, to));
        } else {
          editor.status("message", "请拖出一个有宽度和高度的激活区");
        }
      }
      redraw();
      return;
    }
    if (current.type === "panel-mask") {
      if (!canceled && editor.panelMaskPlacement?.partId === current.partId) {
        const p = pixel(event);
        const rect = maskRect(current.from, snap(worldToPart(current.instance, toWorld(p.x, p.y)), event));
        if (Math.hypot(p.x - current.start.x, p.y - current.start.y) >= MODIFIED_CLICK_DISTANCE &&
            rect.width >= MIN_INTERVAL && rect.height >= MIN_INTERVAL) editor.placePanelMask(rect);
        else editor.status("message", "请拖出宽高至少 " + MIN_INTERVAL + " m 的蒙版矩形");
      }
      redraw();
      return;
    }
    if (current.type === "hinge") {
      if (!canceled && editor.hingePlacement?.type === current.placement) {
        const p = pixel(event);
        const drag = Math.hypot(p.x - current.start.x, p.y - current.start.y) >= 4;
        if (["fold", "move"].includes(current.placement)) {
          const end = hingeEndpoint(current.from, toWorld(p.x, p.y), event);
          if (drag && (end.x !== current.from.x || end.y !== current.from.y)) editor.placeHinge(current.from, end);
          else editor.status("message", current.placement === "move" ? "在蓝图上拖出移动方向" : "在蓝图上拖出一条折叠轴");
        } else if (current.placement === "parallelogram") {
          if (drag) editor.placeHinge(current.from, snap(toWorld(p.x, p.y), event));
          else editor.status("message", "在蓝图上拖出平行四边形铰链的定位矩形");
        } else if (!drag) editor.placeHinge(current.from, null);
        else editor.status("message", "在蓝图上单击放置旋转铰点");
      }
      redraw();
      return;
    }
    if (current.type === "sequence-pick") {
      const p = pixel(event);
      if (!canceled && editor.sequencePicking === "point" &&
          Math.hypot(p.x - current.start.x, p.y - current.start.y) < 4) {
        editor.selectParts([current.id]);
      }
      return;
    }
    if (current.type === "toggle-part") {
      const p = pixel(event);
      if (!canceled && Math.hypot(p.x - current.start.x, p.y - current.start.y) < MODIFIED_CLICK_DISTANCE) {
        editor.togglePartSelection(current.id);
      }
      return;
    }
    const drop = canceled ? null : findComponentDrop(current, pixel(event), event);
    if (drop) {
      editor.history.replace(current.before);
      editor.clearComponentDrop?.();
      if (drop.id !== null) editor.transferPartsToComponent(current.transferIds, drop.id);
      else editor.refresh();
      return;
    }
    editor.clearComponentDrop?.();
    if (current.before) {
      if (canceled) editor.history.replace(current.before);
      else {
        if (current.type === "reference") {
          const p = pixel(event);
          moveReference(current, p, toWorld(p.x, p.y), event);
        } else if (current.type === "group-move" || current.type === "group-rotate") {
          const p = pixel(event);
          updateGroupGesture(current, p, toWorld(p.x, p.y), event);
          if (current.clickedPart && !current.moved && Math.hypot(p.x - current.start.x, p.y - current.start.y) <= 2) {
            editor.select("part", current.clickedPart);
          }
        } else if (current.type === "multi-move") {
          const p = pixel(event);
          moveSelection(current, p, toWorld(p.x, p.y), event);
        } else if (current.type === "part" && current.overComponentSection) {
          const p = pixel(event);
          movePartOrDecal(current, p, toWorld(p.x, p.y), event);
        } else if (current.type === "bend") {
          const p = pixel(event);
          updateBendGesture(current, p, toWorld(p.x, p.y), event);
        } else if (current.type === "panel-vertex") {
          const p = pixel(event);
          if (!updatePanelVertex(current, p, toWorld(p.x, p.y), event)) {
            editor.status("message", "顶点位置无效");
          }
        }
        editor.history.commit(current.before);
      }
    } else if (!canceled && current.type === "panel-edge") {
      const p = pixel(event);
      if (Math.hypot(p.x - current.start.x, p.y - current.start.y) <= 3) {
        editor.selectPanelItem(current.part.id, "edge", current.id);
      }
    } else if (!canceled && current.type === "box") {
      const choosingStep = editor.sequencePicking === "box";
      const end = pixel(event);
      if (!choosingStep && current.modified && Math.hypot(end.x - current.start.x, end.y - current.start.y) < MODIFIED_CLICK_DISTANCE) {
        const hit = hitPart(toWorld(end.x, end.y));
        if (hit) editor.togglePartSelection(hit.part.id);
        else redraw();
        return;
      }
      editor.selectParts(boxPartIds(current.start, end),
        current.additive || event.ctrlKey || event.metaKey || event.shiftKey);
      if (editor.sequencePicking === "box") editor.status("message", "请重新框选需要设铰链的零件");
      else editor.setTool("select", false);
      if (!choosingStep && selectedPartIds().length > 1) {
        editor.status("message", "拖动所选油箱可一起移动，拖到左侧装配零件可更换归属");
      }
    } else if (!canceled && current.type === "brush") {
      const p = pixel(event);
      appendBrushPoint(current, toWorld(p.x, p.y), true);
      if (current.part.id !== editor.activePart()?.id) editor.activatePart(current.part.id);
      editor.addDecal(strokeDecal(current));
    } else if (!canceled && current.type === "draw") {
      const p = pixel(event);
      if (Math.hypot(p.x - current.start.x, p.y - current.start.y) >= 4) {
        if (current.part.id !== editor.activePart()?.id) editor.activatePart(current.part.id);
        const to = snap(worldToPart(current.instance, toWorld(p.x, p.y)), event);
        editor.addDecal(shape(current.from, to, current.tool, event.shiftKey, current.object.id));
      }
    } else if (!canceled && current.type === "measure") measurement = current;
    editor.refresh();
  }
  canvas.addEventListener("pointerup", (event) => finish(event, false));
  canvas.addEventListener("pointercancel", (event) => finish(event, true));
  canvas.addEventListener("lostpointercapture", (event) => {
    if (gesture?.pointerId !== event.pointerId) return;
    const point = pixel(event);
    if (event.pointerType === "mouse" && event.buttons && point.x >= 0 && point.y >= 0 &&
        point.x < view.width && point.y < view.height) {
      // WebView2 can release capture during a pressed mouse move inside the canvas.
      canvas.setPointerCapture(event.pointerId);
      if (canvas.hasPointerCapture(event.pointerId)) return;
    }
    finish(event, true);
  });
  canvas.addEventListener("pointerleave", () => {
    hover = null;
    if (editor.placementTool || (!space && !NO_HOVER_TOOLS.has(options.tool))) redraw();
  });
  canvas.addEventListener("contextmenu", (event) => event.preventDefault());
  canvas.addEventListener("wheel", (event) => {
    event.preventDefault();
    zoom(view.scale * Math.exp(-.0015 * event.deltaY), pixel(event));
  }, { passive: false });

  new ResizeObserver(([entry]) => {
    view.width = entry.contentRect.width;
    view.height = entry.contentRect.height;
    view.ratio = Math.min(2, devicePixelRatio || 1);
    canvas.width = Math.max(1, Math.round(view.width * view.ratio));
    canvas.height = Math.max(1, Math.round(view.height * view.ratio));
    if (!fitted && view.width > 100 && view.height > 100) fit();
    else {
      deferRasterDensity();
      reportView();
    }
  }).observe(canvas.parentElement);

  document.addEventListener("visibilitychange", () => {
    deferRasterDensity();
    if (!document.hidden) redraw();
  });

  function clearMeasure() {
    measurement = null;
    editor.status("measurement", "");
    redraw();
  }

  function cancel() {
    const current = gesture;
    gesture = null;
    editor.clearComponentDrop?.();
    if (current?.before) editor.history.replace(current.before);
    if (current && canvas.hasPointerCapture(current.pointerId)) canvas.releasePointerCapture(current.pointerId);
    if (editor.hingePlacement) {
      hover = null;
      editor.cancelHingePlacement?.();
    }
    if (editor.activationPlacement) {
      hover = null;
      editor.cancelActivation?.();
    }
    if (editor.edgePlacement) {
      hover = null;
      editor.cancelEdgePlacement?.();
    }
    if (editor.snapPlacement) {
      hover = null;
      editor.cancelSnapPlacement?.();
    }
    if (editor.parachutePlacement) {
      hover = null;
      editor.cancelParachutePlacement?.();
    }
    if (editor.gimbalPlacement) {
      hover = null;
      editor.cancelGimbalPlacement?.();
    }
    if (editor.panelMaskPlacement) {
      hover = null;
      editor.cancelPanelMaskPlacement?.();
    }
    clearMeasure();
    editor.refresh();
  }

  window.addEventListener("blur", () => {
    if (gesture?.overComponentSection || (gesture && gesture.type === editor.placementTool)) cancel();
    else editor.clearComponentDrop?.();
  });

  return { redraw, fit, fitTo, zoom, view, screenCenter, clearMeasure, cancel,
    space(active) {
      space = active;
      canvas.parentElement.dataset.tool = space ? "pan" : editor.placementTool ?? options.tool;
      redraw();
    },
  };
}
