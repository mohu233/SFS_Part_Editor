import { createBlueprintSkinRenderer } from "./blueprint-skin-renderer.js";

const MIN_SCALE = 1.5;
const MAX_SCALE = 480;
const DEFAULT_SCALE = 48;
const DRAG_THRESHOLD = 3;
const RADIANS = Math.PI / 180;
const MIN_HANDLE_FRAME = 30;
const HANDLE_PADDING = 3;
const ROTATION_OFFSET = 30;
const MIN_PART_SPAN = .01;
const GEOMETRY_KEYS = ["x", "y", "rotation", "sx", "sy", "width", "height", "pivotX", "pivotY"];
const STRETCH_POINTS = [[0, 0], [.5, 0], [1, 0], [1, .5], [1, 1], [.5, 1], [0, 1], [0, .5]];
const RESIZE_CURSORS = ["ew-resize", "nwse-resize", "ns-resize", "nesw-resize"];
const SHAPES = {
  generic: [[-.43, -.5], [.43, -.5], [.5, -.4], [.5, .4], [.43, .5], [-.43, .5], [-.5, .4], [-.5, -.4]],
  tank: [[-.44, -.5], [.44, -.5], [.5, -.42], [.5, .42], [.44, .5], [-.44, .5], [-.5, .42], [-.5, -.42]],
  engine: [[-.39, -.5], [.39, -.5], [.36, -.31], [.19, -.22], [.45, .43], [.39, .5], [-.39, .5], [-.45, .43], [-.19, -.22], [-.36, -.31]],
  capsule: [[-.27, -.5], [.27, -.5], [.47, .28], [.5, .43], [.4, .5], [-.4, .5], [-.5, .43], [-.47, .28]],
  fairing: [[-.11, -.5], [.11, -.5], [.38, -.31], [.5, .08], [.5, .5], [-.5, .5], [-.5, .08], [-.38, -.31]],
  separator: [[-.47, -.5], [.47, -.5], [.5, -.35], [.5, .32], [.43, .5], [-.43, .5], [-.5, .32], [-.5, -.35]],
  solar: [[-.5, -.46], [-.34, -.46], [-.34, -.5], [.5, -.5], [.5, .5], [-.34, .5], [-.34, .46], [-.5, .46]],
  wheel: Array.from({ length: 16 }, (_, index) => {
    const angle = index * Math.PI / 8;
    return [.5 * Math.cos(angle), .5 * Math.sin(angle)];
  }),
};
const SHAPE_ALIASES = {
  fuel: "tank", cylinder: "tank", pipe: "tank", nose: "fairing", cone: "fairing",
  leg: "generic", capsule: "capsule", command: "capsule", probe: "capsule",
  heatShield: "separator", docking: "separator", dock: "separator", decoupler: "separator",
  panel: "solar", wing: "solar", tire: "wheel",
};
const PATHS = new Map();

function number(value, fallback) {
  return typeof value === "number" && Number.isFinite(value) ? value : fallback;
}

function positive(value, fallback) {
  return typeof value === "number" && Number.isFinite(value) && value > 0 ? value : fallback;
}

function clamp(value, lo, hi) {
  return Math.max(lo, Math.min(hi, value));
}

function artworkSource(value) {
  if (typeof value !== "string" || !value) return null;
  if (/^data:image\/(?:png|jpeg|webp|gif|bmp|avif);base64,[a-z\d+/=\r\n]+$/i.test(value)) return value;
  try {
    const url = new URL(value, document.baseURI);
    if (url.origin === location.origin && ["http:", "https:", "file:"].includes(url.protocol)) return url.href;
  } catch {
    // Invalid thumbnail paths use the normal silhouette.
  }
  return null;
}

function thumbnailMask(image) {
  const width = image.naturalWidth, height = image.naturalHeight;
  const scale = Math.min(1, 80 / Math.max(width, height));
  const mask = document.createElement("canvas");
  mask.width = Math.max(1, Math.round(width * scale));
  mask.height = Math.max(1, Math.round(height * scale));
  try {
    const ctx = mask.getContext("2d", { willReadFrequently: true });
    ctx.drawImage(image, 0, 0, mask.width, mask.height);
    const { data } = ctx.getImageData(0, 0, mask.width, mask.height);
    let left = mask.width, top = mask.height, right = -1, bottom = -1;
    for (let y = 0; y < mask.height; y++) {
      for (let x = 0; x < mask.width; x++) {
        if (data[(y * mask.width + x) * 4 + 3] <= 24) continue;
        left = Math.min(left, x);
        right = Math.max(right, x);
        top = Math.min(top, y);
        bottom = Math.max(bottom, y);
      }
    }
    const frame = right >= left && bottom >= top ? {
      x: left / mask.width, y: top / mask.height,
      width: (right - left + 1) / mask.width, height: (bottom - top + 1) / mask.height,
    } : null;
    return { data, width: mask.width, height: mask.height, frame };
  } catch {
    return null;
  }
}

function artworkOf(part, catalog) {
  const key = part.preset ?? part.modelId ?? part.name ?? part.id;
  return (catalog instanceof Map ? catalog.get(key) : catalog?.[key]) ?? {};
}

function blueprintEntry(part, catalog, getThumbnail) {
  const art = artworkOf(part, catalog);
  const width = positive(part.width ?? part.w, positive(art.width ?? art.w, 1.6));
  const height = positive(part.height ?? part.h, positive(art.height ?? art.h, 1.4));
  const pivotX = clamp(number(part.pivotX ?? art.pivotX, .5), 0, 1);
  const pivotY = clamp(number(part.pivotY ?? art.pivotY, .5), 0, 1);
  const shapeName = part.shape ?? art.shape ?? "generic";
  const alias = Object.hasOwn(SHAPE_ALIASES, shapeName) ? SHAPE_ALIASES[shapeName] : "generic";
  const shape = Object.hasOwn(SHAPES, shapeName) ? shapeName : alias;
  return posedPart({
    id: part.id, width, height, pivotX, pivotY, shape,
    thumbnail: getThumbnail(part.thumbnail ?? art.thumbnail), nativeFraming: part.nativeFraming === true,
    skin: part.skin,
    layer: part.layer ?? 0, hideThumbnail: part.hideThumbnail === true, thumbnailOverlay: part.thumbnailOverlay,
    x: number(part.x, 0), y: number(part.y, 0), rotation: number(part.angle ?? part.rotation, 0),
    sx: number(part.scaleX, 1), sy: number(part.scaleY, 1),
  });
}

function posedPart(part, patch = {}) {
  const { width, height, pivotX, pivotY } = part;
  const { x = part.x, y = part.y, rotation = part.rotation, scaleX: sx = part.sx, scaleY: sy = part.sy } = patch;
  const angle = rotation % 360 * RADIANS;
  const cos = Math.cos(angle), sin = Math.sin(angle);
  const halfX = Math.abs(width * sx) / 2, halfY = Math.abs(height * sy) / 2;
  const shiftX = (.5 - pivotX) * width * sx, shiftY = (pivotY - .5) * height * sy;
  const centerX = cos * shiftX - sin * shiftY, centerY = sin * shiftX + cos * shiftY;
  const extentX = Math.abs(cos) * halfX + Math.abs(sin) * halfY;
  const extentY = Math.abs(sin) * halfX + Math.abs(cos) * halfY;
  const relativeBounds = {
    minX: centerX - extentX, minY: centerY - extentY,
    maxX: centerX + extentX, maxY: centerY + extentY,
  };
  return { ...part, x, y, sx, sy, rotation, angle, cos, sin, relativeBounds };
}

function snapLength(length, step) {
  return step ? Math.round(length / step) * step : length;
}

function stretchAxis(scale, span, offset, step) {
  if (!span || Math.abs(offset) < 1e-9) return scale;
  const spanLength = Math.abs(span);
  const startLength = Math.abs(scale * span);
  const length = Math.max(Math.min(startLength, MIN_PART_SPAN),
    snapLength(startLength + Math.sign(scale * span) * offset, step));
  return Math.sign(scale) * length / spanLength;
}

function stretchPart(part, { u, v }, dx, dy, proportional, step) {
  const { cos, sin, width, height, pivotX, pivotY, sx, sy } = part;
  const localX = cos * dx + sin * dy, localY = -sin * dx + cos * dy;
  const anchorU = 1 - u, anchorV = 1 - v;
  const spanX = (u - anchorU) * width, spanY = (anchorV - v) * height;
  let scaleX, scaleY;
  if (proportional && spanX && spanY) {
    const x = spanX * sx, y = spanY * sy, diagonal = Math.hypot(x, y);
    const change = (localX * (x / diagonal) + localY * (y / diagonal)) / diagonal;
    const longSide = Math.max(Math.abs(x), Math.abs(y));
    const minRatio = Math.min(1, MIN_PART_SPAN / Math.min(Math.abs(x), Math.abs(y)));
    const ratio = Math.abs(change) < 1e-9 ? 1
      : Math.max(minRatio, snapLength((1 + change) * longSide, step) / longSide);
    scaleX = sx * ratio;
    scaleY = sy * ratio;
  } else {
    scaleX = stretchAxis(sx, spanX, localX, step);
    scaleY = stretchAxis(sy, spanY, localY, step);
  }
  // Offset the part pivot so the opposite edge or corner stays in place.
  const offsetX = (anchorU - pivotX) * width * (sx - scaleX);
  const offsetY = (pivotY - anchorV) * height * (sy - scaleY);
  return { x: part.x + cos * offsetX - sin * offsetY, y: part.y + sin * offsetX + cos * offsetY, scaleX, scaleY };
}

function silhouettePath(shape) {
  if (!PATHS.has(shape)) {
    const path = new Path2D();
    SHAPES[shape].forEach(([x, y], index) => {
      if (index === 0) path.moveTo(x, y);
      else path.lineTo(x, y);
    });
    path.closePath();
    PATHS.set(shape, path);
  }
  return PATHS.get(shape);
}

function pointInSilhouette(shape, x, y) {
  const hull = SHAPES[shape];
  let inside = false;
  for (let index = 0, previous = hull.length - 1; index < hull.length; previous = index++) {
    const [aX, aY] = hull[previous], [bX, bY] = hull[index];
    if ((aY > y) !== (bY > y) && x < aX + (bX - aX) * (y - aY) / (bY - aY)) inside = !inside;
  }
  return inside;
}

function insideEntry(part, worldX, worldY) {
  if (!part.sx || !part.sy) return false;
  const x = worldX - part.x, y = worldY - part.y;
  const { minX, minY, maxX, maxY } = part.relativeBounds;
  if (x < minX || x > maxX || y < minY || y > maxY) return false;
  const u = (part.cos * x + part.sin * y) / (part.width * part.sx) + part.pivotX;
  const v = (part.sin * x - part.cos * y) / (part.height * part.sy) + part.pivotY;
  if (u < 0 || u > 1 || v < 0 || v > 1) return false;
  if (!part.thumbnail?.ready) return pointInSilhouette(part.shape, u - .5, v - .5);
  const mask = part.thumbnail.mask;
  if (!mask) return true;
  const frame = part.nativeFraming && mask.frame;
  const sourceU = frame ? frame.x + u * frame.width : u;
  const sourceV = frame ? frame.y + v * frame.height : v;
  const column = Math.min(mask.width - 1, Math.floor(sourceU * mask.width));
  const row = Math.min(mask.height - 1, Math.floor(sourceV * mask.height));
  return mask.data[(row * mask.width + column) * 4 + 3] > 24;
}

function intersectsMarquee(part, box) {
  if (!part.sx || !part.sy) return false;
  const { x, y, cos, sin, width, height, sx, sy, relativeBounds: bounds } = part;
  if (x + bounds.maxX < box.minX || x + bounds.minX > box.maxX ||
      y + bounds.maxY < box.minY || y + bounds.minY > box.maxY) return false;

  // World X and Y were checked above. Project both rectangles on the part's axes too.
  const halfX = (box.maxX - box.minX) / 2, halfY = (box.maxY - box.minY) / 2;
  const dx = box.minX + halfX - x - (bounds.minX + bounds.maxX) / 2;
  const dy = box.minY + halfY - y - (bounds.minY + bounds.maxY) / 2;
  return Math.abs(dx * cos + dy * sin) <= Math.abs(width * sx) / 2 + halfX * Math.abs(cos) + halfY * Math.abs(sin) &&
    Math.abs(dy * cos - dx * sin) <= Math.abs(height * sy) / 2 + halfX * Math.abs(sin) + halfY * Math.abs(cos);
}

function worldBounds(entries) {
  const bounds = { minX: Infinity, minY: Infinity, maxX: -Infinity, maxY: -Infinity };
  for (const { x, y, sx, sy, relativeBounds } of entries) {
    if (!sx || !sy) continue;
    bounds.minX = Math.min(bounds.minX, x + relativeBounds.minX);
    bounds.minY = Math.min(bounds.minY, y + relativeBounds.minY);
    bounds.maxX = Math.max(bounds.maxX, x + relativeBounds.maxX);
    bounds.maxY = Math.max(bounds.maxY, y + relativeBounds.maxY);
  }
  return bounds;
}

function gridPaths(view, width, height) {
  const { x, y, scale } = view;
  const extentX = width / (2 * scale), extentY = height / (2 * scale);
  const gridMajor = 10 ** Math.ceil(Math.log10(28 / scale));
  const gridMinor = gridMajor / 4;
  const major = new Path2D(), minor = new Path2D(), axes = new Path2D();
  const firstX = Math.ceil((x - extentX) / gridMinor);
  const firstY = Math.ceil((y - extentY) / gridMinor);
  const lastX = Math.floor((x + extentX) / gridMinor);
  const lastY = Math.floor((y + extentY) / gridMinor);
  for (let offset = 0; offset <= Math.min(512, lastX - firstX); offset++) {
    const i = firstX + offset;
    const pixelX = width / 2 + (i * gridMinor - x) * scale;
    const path = i === 0 ? axes : i % 4 === 0 ? major : minor;
    path.moveTo(pixelX, 0);
    path.lineTo(pixelX, height);
  }
  for (let offset = 0; offset <= Math.min(512, lastY - firstY); offset++) {
    const i = firstY + offset;
    const pixelY = height / 2 - (i * gridMinor - y) * scale;
    const path = i === 0 ? axes : i % 4 === 0 ? major : minor;
    path.moveTo(0, pixelY);
    path.lineTo(width, pixelY);
  }
  return { major, minor, axes };
}

export function createBlueprintCanvas(canvas, {
  onSelect, onSelectMany, onMove, onMoveMany, onTransform, onTransformPreview, onViewChange,
} = {}) {
  const ctx = canvas.getContext("2d", { alpha: false });
  const view = { x: 0, y: 0, scale: DEFAULT_SCALE };
  const thumbnails = new Map();
  let parts = [], selected = new Set(), tool = "select", gesture = null, frame = 0, destroyed = false;
  let width = 0, height = 0, ratio = 1, fitPending = false, initialFit = true;
  let grid = true, snapStep = 0, gridCache = null, skinRenderer, mirrorAxis = null;
  let connectionOverlay = null;

  function schedule() {
    if (!frame && !destroyed) frame = requestAnimationFrame(draw);
  }

  function getThumbnail(value) {
    if (typeof value !== "string") return null;
    if (thumbnails.has(value)) return thumbnails.get(value);
    const source = artworkSource(value);
    if (!source) return null;
    const image = new Image();
    const entry = { image, ready: false, mask: null };
    thumbnails.set(value, entry);
    image.addEventListener("load", () => {
      if (destroyed) return;
      entry.ready = Boolean(image.naturalWidth && image.naturalHeight);
      if (entry.ready) entry.mask = thumbnailMask(image);
      schedule();
    }, { once: true });
    image.src = source;
    return entry;
  }

  function reportView() {
    onViewChange?.({ ...view });
  }

  function resize() {
    width = canvas.clientWidth;
    height = canvas.clientHeight;
    if (!width || !height) return false;
    ratio = clamp(globalThis.devicePixelRatio || 1, 1, 2);
    const pixelWidth = Math.round(width * ratio), pixelHeight = Math.round(height * ratio);
    if (canvas.width !== pixelWidth) canvas.width = pixelWidth;
    if (canvas.height !== pixelHeight) canvas.height = pixelHeight;
    return true;
  }

  function toWorld(x, y) {
    return { x: view.x + (x - width / 2) / view.scale, y: view.y - (y - height / 2) / view.scale };
  }

  function toScreen(x, y) {
    return { x: width / 2 + (x - view.x) * view.scale, y: height / 2 - (y - view.y) * view.scale };
  }

  function paintGrid() {
    const { x, y, scale } = view;
    if (!gridCache || gridCache.key !== width + "/" + height + "/" + x + "/" + y + "/" + scale) {
      gridCache = { ...gridPaths(view, width, height), key: width + "/" + height + "/" + x + "/" + y + "/" + scale };
    }
    ctx.lineWidth = 1;
    ctx.strokeStyle = "rgba(103,151,189,.15)";
    ctx.stroke(gridCache.minor);
    ctx.strokeStyle = "rgba(126,177,208,.29)";
    ctx.stroke(gridCache.major);
    ctx.strokeStyle = "rgba(153,203,232,.48)";
    ctx.stroke(gridCache.axes);
  }

  function paintThumbnail(part, x, y, width, height) {
    if (!part.thumbnail?.ready || part.hideThumbnail) return false;
    const { image, mask } = part.thumbnail;
    const frame = part.nativeFraming && mask?.frame;
    // The game picker pads its preview. Fit the visible pixels to the part on the blueprint.
    if (frame) ctx.drawImage(image, frame.x * image.naturalWidth, frame.y * image.naturalHeight,
      frame.width * image.naturalWidth, frame.height * image.naturalHeight, x, y, width, height);
    else ctx.drawImage(image, x, y, width, height);
    return true;
  }

  function paintPart(part, x, y, foreground = false) {
    const { width, height, sx, sy, angle, pivotX, pivotY } = part;
    const skin = foreground ? part.skin?.foreground : part.skin;
    const thumbnailOverlay = foreground ? null : part.thumbnailOverlay;
    if (!sx || !sy || (foreground && !skin)) return;
    const anchor = toScreen(x, y);
    const scaleX = view.scale * sx * width, scaleY = view.scale * sy * height;
    ctx.save();
    ctx.translate(anchor.x, anchor.y);
    ctx.rotate(-angle);
    if (skin || thumbnailOverlay) {
      ctx.save();
      ctx.scale(view.scale * sx, view.scale * sy);
      ctx.beginPath();
      ctx.rect(-pivotX * width, -pivotY * height, width, height);
      ctx.clip();
      const painted = skin && skinRenderer?.draw(ctx, skin);
      const overlay = thumbnailOverlay && paintThumbnail(part, -thumbnailOverlay.width / 2, -thumbnailOverlay.height,
        thumbnailOverlay.width, thumbnailOverlay.height);
      ctx.restore();
      if (painted || overlay || foreground) {
        ctx.restore();
        return;
      }
    }
    ctx.scale(scaleX, scaleY);
    ctx.translate(.5 - pivotX, .5 - pivotY);
    if (!paintThumbnail(part, -.5, -.5, 1, 1)) {
      ctx.strokeStyle = "#90afc5";
      ctx.lineWidth = 1 / Math.max(4, Math.max(Math.abs(scaleX), Math.abs(scaleY)));
      ctx.stroke(silhouettePath(part.shape));
    }
    ctx.restore();
  }

  function selectionFrame(part, x = part.x, y = part.y, withHandles = true) {
    const { width, height, sx, sy, cos, sin, pivotX, pivotY } = part;
    if (!sx || !sy) return null;
    const anchor = toScreen(x, y);
    const scaleX = view.scale * sx * width, scaleY = view.scale * sy * height;
    const midX = (.5 - pivotX) * scaleX, midY = (.5 - pivotY) * scaleY;
    const minimum = withHandles ? MIN_HANDLE_FRAME : 0;
    const frameWidth = Math.max(minimum, Math.abs(scaleX) + 2 * HANDLE_PADDING);
    const frameHeight = Math.max(minimum, Math.abs(scaleY) + 2 * HANDLE_PADDING);
    if (![anchor.x, anchor.y, frameWidth, frameHeight].every(Number.isFinite)) return null;
    const left = midX - frameWidth / 2, top = midY - frameHeight / 2;
    const bounds = { anchor, left, top, frameWidth, frameHeight };
    if (!withHandles) return bounds;
    const project = (px, py) => ({ x: anchor.x + cos * px + sin * py, y: anchor.y - sin * px + cos * py });
    const handles = STRETCH_POINTS.map(([u, v]) => {
      const dx = (u - .5) * frameWidth, dy = (v - .5) * frameHeight;
      const direction = Math.atan2(dy, dx) - part.angle;
      const cursor = RESIZE_CURSORS[(Math.round(direction / (Math.PI / 4)) + 16) % 4];
      return { ...project(midX + dx, midY + dy), cursor, type: "stretch", u: sx < 0 ? 1 - u : u, v: sy < 0 ? 1 - v : v };
    });
    const rotation = { ...project(midX, top - ROTATION_OFFSET), type: "rotate", cursor: "grab" };
    return { ...bounds, handles, rotation, tip: project(midX, top) };
  }

  function paintSelection(part, x, y, withHandles) {
    const frame = selectionFrame(part, x, y, withHandles);
    if (!frame) return;
    const { anchor, left, top, frameWidth, frameHeight, handles, rotation, tip } = frame;
    ctx.save();
    ctx.strokeStyle = "#bcecff";
    ctx.lineWidth = 1.25;
    ctx.setLineDash([4, 3]);
    ctx.save();
    ctx.translate(anchor.x, anchor.y);
    ctx.rotate(-part.angle);
    ctx.strokeRect(left, top, frameWidth, frameHeight);
    ctx.restore();
    if (!withHandles) {
      ctx.restore();
      return;
    }

    ctx.beginPath();
    ctx.moveTo(tip.x, tip.y);
    ctx.lineTo(rotation.x, rotation.y);
    ctx.stroke();
    ctx.setLineDash([]);
    ctx.fillStyle = "#254669";
    for (const handle of handles) {
      ctx.fillRect(handle.x - 4, handle.y - 4, 8, 8);
      ctx.strokeRect(handle.x - 4, handle.y - 4, 8, 8);
    }
    ctx.translate(rotation.x, rotation.y);
    ctx.beginPath();
    ctx.arc(0, 0, 9, 0, Math.PI * 2);
    ctx.fill();
    ctx.stroke();
    ctx.beginPath();
    ctx.arc(0, 0, 4, -.55, 1.61 * Math.PI);
    ctx.lineTo(4.4, -4.2);
    ctx.moveTo(1.4, -3.8);
    ctx.lineTo(2.1, -6.2);
    ctx.stroke();
    ctx.restore();
  }

  function paintMarquee(start, end) {
    const left = Math.min(start.x, end.x), top = Math.min(start.y, end.y);
    const boxWidth = Math.abs(end.x - start.x), boxHeight = Math.abs(end.y - start.y);
    ctx.save();
    ctx.fillStyle = "rgba(128,208,244,.19)";
    ctx.strokeStyle = "#bcecff";
    ctx.lineWidth = 1;
    ctx.setLineDash([5, 3]);
    ctx.fillRect(left, top, boxWidth, boxHeight);
    ctx.strokeRect(left, top, boxWidth, boxHeight);
    ctx.restore();
  }

  function paintMirrorAxis() {
    if (mirrorAxis === null) return;
    const { x } = toScreen(mirrorAxis, 0);
    ctx.save();
    ctx.beginPath();
    ctx.moveTo(x, 0);
    ctx.lineTo(x, height);
    ctx.strokeStyle = "#f6ce81";
    ctx.lineWidth = 1.5;
    ctx.setLineDash([5, 4]);
    ctx.stroke();
    ctx.restore();
  }

  function paintConnectionOverlay() {
    if (!connectionOverlay || (gesture?.moved && (gesture.handle || gesture.type === "parts"))) return;
    const colors = { first: "#8ce7ff", second: "#ffd584", joint: "#a1edb8" };
    ctx.save();
    ctx.lineCap = "round";
    for (const { start, end, role } of connectionOverlay.lines ?? []) {
      const a = toScreen(start.x, start.y), b = toScreen(end.x, end.y);
      ctx.beginPath();
      ctx.moveTo(a.x, a.y);
      ctx.lineTo(b.x, b.y);
      ctx.strokeStyle = colors[role] ?? colors.joint;
      ctx.lineWidth = role === "first" ? 4 : 2.5;
      ctx.setLineDash(role === "second" ? [6, 4] : []);
      ctx.stroke();
    }
    ctx.setLineDash([]);
    for (const { x, y, role } of connectionOverlay.points ?? []) {
      const position = toScreen(x, y);
      ctx.beginPath();
      ctx.arc(position.x, position.y, 4, 0, Math.PI * 2);
      ctx.fillStyle = colors[role] ?? colors.joint;
      ctx.strokeStyle = "#122638";
      ctx.lineWidth = 1.5;
      ctx.fill();
      ctx.stroke();
    }
    ctx.restore();
  }

  function draw() {
    frame = 0;
    if (!resize()) return;
    if (fitPending) fitVisible();
    ctx.setTransform(ratio, 0, 0, ratio, 0, 0);
    ctx.fillStyle = "#355a83";
    ctx.fillRect(0, 0, width, height);
    if (grid) paintGrid();
    const topLeft = toWorld(0, 0), bottomRight = toWorld(width, height);
    const outlines = [];
    const foreground = [];
    const paintForeground = () => {
      for (const { part, x, y } of foreground) paintPart(part, x, y, true);
      foreground.length = 0;
    };
    const moving = gesture?.type === "parts" ? gesture : null;
    for (const entry of parts) {
      if (entry.layer === 1 && foreground.length) paintForeground();
      const editing = gesture?.id === entry.id ? gesture : null;
      const part = editing?.preview ?? entry;
      const moves = moving?.origins.has(entry.id);
      const x = part.x + (moves ? moving.dx : 0), y = part.y + (moves ? moving.dy : 0);
      const { minX, minY, maxX, maxY } = part.relativeBounds;
      if (selected.has(part.id)) outlines.push({ part, x, y });
      if (x + maxX < topLeft.x || x + minX > bottomRight.x ||
          y + maxY < bottomRight.y || y + minY > topLeft.y) continue;
      paintPart(part, x, y);
      if (part.skin?.foreground) foreground.push({ part, x, y });
    }
    paintForeground();
    paintMirrorAxis();
    const withHandles = selected.size === 1 && tool === "select";
    for (const { part, x, y } of outlines) paintSelection(part, x, y, withHandles);
    paintConnectionOverlay();
    if (gesture?.type === "box" && gesture.moved) paintMarquee(gesture.start, gesture.end);
  }

  function fitVisible(entries = parts) {
    fitPending = false;
    const bounds = worldBounds(entries);
    if (!Number.isFinite(bounds.minX)) {
      Object.assign(view, { x: 0, y: 0, scale: DEFAULT_SCALE });
      reportView();
      return;
    }
    view.x = bounds.minX / 2 + bounds.maxX / 2;
    view.y = bounds.minY / 2 + bounds.maxY / 2;
    const padding = Math.min(56, width * .16, height * .16);
    const fitScale = Math.min(
      (width - 2 * padding) / Math.max(.1, bounds.maxX - bounds.minX),
      (height - 2 * padding) / Math.max(.1, bounds.maxY - bounds.minY),
    );
    view.scale = clamp(fitScale, MIN_SCALE, MAX_SCALE);
    initialFit = false;
    reportView();
  }

  function fit() {
    cancelGesture();
    fitPending = true;
    schedule();
  }

  function focusParts(indices) {
    const ids = new Set(indices);
    const entries = parts.filter(part => ids.has(part.id));
    if (!entries.length || !resize()) return;
    cancelGesture();
    fitVisible(entries);
    schedule();
  }

  function zoom(factor, anchorX, anchorY) {
    if (!resize() || !Number.isFinite(factor) || factor <= 0) return;
    cancelGesture();
    const centerX = anchorX ?? width / 2, centerY = anchorY ?? height / 2;
    const world = toWorld(centerX, centerY);
    view.scale = clamp(view.scale * factor, MIN_SCALE, MAX_SCALE);
    view.x = world.x - (centerX - width / 2) / view.scale;
    view.y = world.y + (centerY - height / 2) / view.scale;
    fitPending = false;
    initialFit = false;
    reportView();
    schedule();
  }

  function setGrid(visible, step = 0) {
    grid = Boolean(visible);
    snapStep = positive(step, 0);
    schedule();
  }

  function setTool(next) {
    if (next === tool || (next !== "select" && next !== "box")) return;
    tool = next;
    cancelGesture();
    setCursor(tool === "box" ? "crosshair" : "");
    schedule();
  }

  function setMirrorAxis(x) {
    mirrorAxis = Number.isFinite(x) ? x : null;
    schedule();
  }

  function setConnectionOverlay(overlay) {
    connectionOverlay = overlay;
    schedule();
  }

  function render({ parts: entries = [], selectedId = null, selectedIds, catalog, grid: visible, snapStep: step } = {}) {
    // The base ring is drawn in stock part order; its sleeve is painted over the normal parts.
    const baseLayer = part => part.skin?.foreground ? 0 : part.layer;
    parts = entries.map(part => blueprintEntry(part, catalog, getThumbnail)).sort((a, b) => baseLayer(a) - baseLayer(b));
    if (thumbnails.size > 192) {
      const visibleArtwork = new Set(parts.map(part => part.thumbnail));
      for (const [source, image] of thumbnails) {
        if (!visibleArtwork.has(image)) thumbnails.delete(source);
        if (thumbnails.size <= 192) break;
      }
    }
    selected = new Set(selectedIds ?? (selectedId === null ? [] : [selectedId]));
    if (visible !== undefined) grid = Boolean(visible);
    if (step !== undefined) snapStep = positive(step, 0);
    if (initialFit && parts.length) fitPending = true;
    if (gesture?.handle) {
      const current = parts.find(part => part.id === gesture.id);
      if (!current || GEOMETRY_KEYS.some(key => current[key] !== gesture.origin[key]) ||
          selected.size !== 1 || !selected.has(gesture.id)) cancelGesture();
      else if (gesture.patch) gesture.preview = posedPart(current, gesture.patch);
    } else if (gesture?.type === "parts") {
      const current = new Map(parts.map(part => [part.id, part]));
      if (selected.size !== gesture.origins.size || [...gesture.origins].some(([id, origin]) =>
        !selected.has(id) || !current.has(id) || GEOMETRY_KEYS.some(key => current.get(id)[key] !== origin[key]))) cancelGesture();
    }
    schedule();
  }

  function pointerPosition(event) {
    const rect = canvas.getBoundingClientRect();
    return { x: (event.clientX - rect.left) * width / rect.width, y: (event.clientY - rect.top) * height / rect.height };
  }

  function setCursor(cursor) {
    canvas.style.cursor = cursor;
  }

  function hitAt(pos) {
    const world = toWorld(pos.x, pos.y);
    let hit;
    for (let index = parts.length - 1; index >= 0; index--) {
      const part = parts[index];
      if ((!hit || part.layer > hit.layer) && insideEntry(part, world.x, world.y)) hit = part;
      if (hit?.layer === 1) break;
    }
    return hit ?? null;
  }

  function hitTransform(pos) {
    if (selected.size !== 1) return null;
    const [id] = selected;
    const part = parts.find(part => part.id === id);
    const frame = part && selectionFrame(part);
    if (!frame) return null;
    const handle = [frame.rotation, ...frame.handles].find(handle =>
      Math.hypot(pos.x - handle.x, pos.y - handle.y) <= (handle.type === "rotate" ? 11 : 8));
    return handle ? { part, handle, anchor: frame.anchor } : null;
  }

  function updateTransform(position, dx, dy, event) {
    const { origin, handle } = gesture;
    let patch;
    if (handle.type === "stretch") {
      patch = stretchPart(origin, handle, dx / view.scale, -dy / view.scale, event.shiftKey, event.altKey ? 0 : snapStep);
    } else {
      const { x, y } = toScreen(origin.x, origin.y);
      if (Math.hypot(position.x - x, position.y - y) < 4) return;
      const angle = Math.atan2(y - position.y, position.x - x);
      const change = angle - gesture.pointerAngle;
      gesture.rotationDelta += Math.atan2(Math.sin(change), Math.cos(change));
      gesture.pointerAngle = angle;
      const delta = Math.round(gesture.rotationDelta / RADIANS * 10000) / 10000;
      const rotation = origin.rotation + delta;
      patch = { rotation: event.shiftKey ? Math.round(rotation / 15) * 15 : rotation };
    }
    if (!Object.values(patch).every(Number.isFinite)) return;
    gesture.patch = patch;
    gesture.preview = posedPart(origin, patch);
    onTransformPreview?.(gesture.id, patch);
    setCursor(handle.type === "rotate" ? "grabbing" : handle.cursor);
    schedule();
  }

  function updateGesture(event) {
    const position = pointerPosition(event);
    const dx = position.x - gesture.start.x;
    const dy = position.y - gesture.start.y;
    gesture.moved ||= Math.hypot(dx, dy) >= DRAG_THRESHOLD;
    if (!gesture.moved) return;
    if (gesture.type === "box") {
      gesture.end = position;
      schedule();
      return;
    }
    if (gesture.type === "toggle") return;
    if (gesture.handle) {
      updateTransform(position, dx, dy, event);
      return;
    }

    let x = gesture.origin.x + dx / view.scale;
    let y = gesture.origin.y - dy / view.scale;
    if (gesture.type === "pan") {
      view.x = gesture.origin.x - dx / view.scale;
      view.y = gesture.origin.y + dy / view.scale;
      reportView();
    } else {
      if (snapStep && !event.altKey) {
        x = Math.round(x / snapStep) * snapStep;
        y = Math.round(y / snapStep) * snapStep;
      }
      gesture.dx = x - gesture.origin.x;
      gesture.dy = y - gesture.origin.y;
    }
    setCursor("grabbing");
    schedule();
  }

  function selectPart(id, additive) {
    if (!additive) selected = new Set(id === null ? [] : [id]);
    else if (id === null) return;
    else if (selected.has(id)) selected.delete(id);
    else selected.add(id);
    onSelect?.(id, { additive });
    schedule();
  }

  function selectBox(start, end, additive) {
    const a = toWorld(start.x, start.y), b = toWorld(end.x, end.y);
    const box = { minX: Math.min(a.x, b.x), minY: Math.min(a.y, b.y),
      maxX: Math.max(a.x, b.x), maxY: Math.max(a.y, b.y) };
    const ids = parts.filter(part => intersectsMarquee(part, box)).map(part => part.id);
    selected = new Set(additive ? [...selected, ...ids] : ids);
    onSelectMany?.(ids, { additive });
    schedule();
  }

  function pointerDown(event) {
    if (gesture || !event.isPrimary || (event.button !== 0 && event.button !== 1) || !resize()) return;
    event.preventDefault();
    canvas.focus({ preventScroll: true });
    const start = pointerPosition(event);
    const left = event.button === 0;
    const additive = event.shiftKey || event.ctrlKey || event.metaKey;
    const base = { pointerId: event.pointerId, start };
    const box = left && tool === "box";
    const transform = left && !box && !event.ctrlKey && !event.metaKey ? hitTransform(start) : null;
    const part = left && !box && !transform ? hitAt(start) : null;
    if (box) {
      gesture = { ...base, type: "box", end: start, additive };
    } else if (transform) {
      const { part, handle, anchor } = transform;
      gesture = {
        ...base, type: handle.type, id: part.id, handle, origin: part,
        pointerAngle: Math.atan2(anchor.y - start.y, start.x - anchor.x), rotationDelta: 0,
      };
    } else if (part && additive) {
      gesture = { ...base, type: "toggle", id: part.id };
    } else if (part) {
      const keepSelection = selected.has(part.id);
      const origins = keepSelection ? new Map(parts.filter(entry => selected.has(entry.id)).map(entry => [entry.id, entry]))
        : new Map([[part.id, part]]);
      gesture = { ...base, type: "parts", origin: part, origins, dx: 0, dy: 0 };
      if (!keepSelection) selectPart(part.id, false);
    } else {
      gesture = { ...base, type: "pan", origin: { x: view.x, y: view.y }, clearSelection: left && !additive };
    }
    if (gesture) canvas.setPointerCapture(event.pointerId);
    schedule();
  }

  function pointerMove(event) {
    if (gesture?.pointerId === event.pointerId) updateGesture(event);
    else if (!gesture && width && height && event.pointerType === "mouse") {
      if (tool === "box") {
        setCursor("crosshair");
        return;
      }
      const position = pointerPosition(event);
      setCursor(hitTransform(position)?.handle.cursor ?? (hitAt(position) ? "grab" : ""));
    }
  }

  function cancelGesture() {
    if (!gesture) return false;
    const { pointerId, id, patch } = gesture;
    gesture = null;
    if (canvas.hasPointerCapture(pointerId)) canvas.releasePointerCapture(pointerId);
    if (patch) onTransformPreview?.(id, null);
    setCursor(tool === "box" ? "crosshair" : "");
    schedule();
    return true;
  }

  function pointerUp(event) {
    if (gesture?.pointerId !== event.pointerId) return;
    updateGesture(event);
    const done = gesture;
    cancelGesture();
    if (done.handle) {
      if (done.preview && GEOMETRY_KEYS.some(key => done.preview[key] !== done.origin[key])) {
        const index = parts.findIndex(part => part.id === done.id);
        if (index >= 0) {
          parts[index] = posedPart(parts[index], done.patch);
          onTransform?.(done.id, done.patch);
        }
      }
    } else if (done.type === "box") {
      if (done.moved) selectBox(done.start, done.end, done.additive);
      else selectPart(hitAt(done.start)?.id ?? null, done.additive);
    } else if (done.type === "toggle") {
      if (!done.moved) selectPart(done.id, true);
    } else if (done.type === "parts") {
      if (done.moved && (done.dx || done.dy)) {
        const position = { x: done.origin.x + done.dx, y: done.origin.y + done.dy };
        for (const entry of parts) {
          if (!done.origins.has(entry.id)) continue;
          entry.x += done.dx;
          entry.y += done.dy;
        }
        if (done.origins.size === 1) onMove?.(done.origin.id, position);
        else onMoveMany?.([...done.origins.keys()], { dx: done.dx, dy: done.dy });
      }
    } else if (done.clearSelection && !done.moved) {
      selectPart(null, false);
    }
  }

  function pointerCancel(event) {
    if (gesture?.pointerId === event.pointerId) cancelGesture();
  }

  function wheel(event) {
    if (!width || !height || gesture) return;
    event.preventDefault();
    const position = pointerPosition(event);
    const delta = event.deltaY * (event.deltaMode === 1 ? 16 : event.deltaMode === 2 ? height : 1);
    zoom(Math.exp(-clamp(delta, -600, 600) * .0018), position.x, position.y);
  }

  const events = new AbortController();
  const listen = (name, handler, options) => canvas.addEventListener(name, handler, { signal: events.signal, ...options });
  listen("pointerdown", pointerDown);
  listen("pointermove", pointerMove);
  listen("pointerup", pointerUp);
  listen("pointercancel", pointerCancel);
  listen("lostpointercapture", pointerCancel);
  listen("pointerleave", () => { if (!gesture) setCursor(""); });
  listen("wheel", wheel, { passive: false });
  const observer = new ResizeObserver(schedule);
  observer.observe(canvas);
  schedule();

  function destroy() {
    destroyed = true;
    cancelGesture();
    events.abort();
    observer.disconnect();
    if (frame) cancelAnimationFrame(frame);
    thumbnails.clear();
  }

  function setSkinCatalog(catalog) {
    skinRenderer = createBlueprintSkinRenderer(catalog, schedule);
    schedule();
  }

  return { render, fit, focusParts, zoom, setGrid, setTool, setMirrorAxis, setConnectionOverlay, setSkinCatalog,
    canRenderSkin: skin => skinRenderer?.canRender(skin) ?? false,
    cancelGesture, destroy, viewCenter: () => ({ x: view.x, y: view.y }) };
}
