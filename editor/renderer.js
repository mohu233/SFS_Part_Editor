import { barePipeTip, bendPoint, isFairingArtwork, markedFairingIds, panelBounds, partHull, partInstances,
  pipeBend, pipeEndCap, unbendInto } from "./project.js";

const DEFAULT_MATERIAL = {
  color: "Color_White",
  shape: "Edges Faces",
  shadow: "Smooth",
  tint: "#ffffff",
  intensity: 1.54,
};

const FAIRING_INSIDE = {
  depthMultiplier: -1,
  material: { color: "Color_White", shape: "Fairing", shadow: "Smooth 4", tint: "#3b3b3b", intensity: 1.4935 },
};
const FAIRING_EDGE = {
  material: { color: "Color_Gray", shape: "Flat", shadow: "Flat_Shadow", tint: "#ffffff", intensity: 1.4935 },
};
const FAIRING_EDGE_SWATCH = [{ y: 0, width: 1 }, { y: 1, width: 1 }];
const FAIRING_EDGE_WIDTH = .1;

const PREVIEW_DENSITY = 160;
const MAX_PIXELS = 2_000_000;
const MAX_DIMENSION = 4096;
const RASTER_CACHE_PIXELS = 7_500_000;
const RASTER_CACHE_SIZE = 256;
const IMAGE_CACHE_SPARES = 8;
const MAX_FEATHER_SAMPLES = 18_000_000;
const SOCKET_INSET = .86;
export const EXPORT_LIMIT = { pixels: 8_000_000, dimension: 8192 };
const EPSILON = 1e-8;
const clamp = (value, low, high) => Math.max(low, Math.min(high, value));
const lerp = (a, b, t) => a + (b - a) * t;
const finite = (value, fallback) => value != null && value !== "" && Number.isFinite(Number(value))
  ? Number(value)
  : fallback;

function stationsFor(document) {
  const points = (document?.profile ?? document?.stations ?? [])
    .filter(point => Number.isFinite(Number(point.y)) && Number.isFinite(Number(point.width)))
    .map(point => ({ y: Number(point.y), width: Math.max(0, Number(point.width)), material: point.material }))
    .sort((a, b) => a.y - b.y);
  return points.filter((point, index) => points[index + 1]?.y !== point.y);
}

function profileBounds(stations) {
  if (!stations.length) return null;
  const halfWidth = Math.max(...stations.map(point => point.width)) / 2;
  return {
    minX: -halfWidth,
    minY: stations[0].y,
    maxX: halfWidth,
    maxY: stations.at(-1).y,
  };
}

export function partBounds(tank) {
  if (tank?.kind === "panel") return panelBounds(tank);
  const bounds = tank && pipeBend(tank) ? outlineBounds(partHull(tank)) : profileBounds(stationsFor(tank));
  const cap = tank && pipeEndCap(tank);
  if (bounds && cap) includeCircle(bounds, cap.x, cap.y, cap.radius);
  const tip = tank && barePipeTip(tank);
  if (bounds && tip) includeLowerSemicircle(bounds, tip.x, tip.y, tip.radius, 0, 1);
  return bounds;
}

function includePoint(bounds, x, y) {
  bounds.minX = Math.min(bounds.minX, x);
  bounds.minY = Math.min(bounds.minY, y);
  bounds.maxX = Math.max(bounds.maxX, x);
  bounds.maxY = Math.max(bounds.maxY, y);
}

function includeCircle(bounds, x, y, radius) {
  includePoint(bounds, x - radius, y - radius);
  includePoint(bounds, x + radius, y + radius);
}

function includeLowerSemicircle(bounds, x, y, radius, sin, cos) {
  const endX = Math.abs(cos) * radius, endY = Math.abs(sin) * radius;
  // Where an axis extremum lies above the diameter, an endpoint bounds it.
  includePoint(bounds, x - (sin < 0 ? radius : endX), y - (cos > 0 ? radius : endY));
  includePoint(bounds, x + (sin > 0 ? radius : endX), y + (cos < 0 ? radius : endY));
}

function outlineBounds(points) {
  if (!points.length) return null;
  const bounds = { minX: Infinity, minY: Infinity, maxX: -Infinity, maxY: -Infinity };
  for (const { x, y } of points) includePoint(bounds, x, y);
  return bounds;
}

function partList(projectOrTank, options) {
  return Array.isArray(projectOrTank?.parts) ? partInstances(projectOrTank, options) : [projectOrTank];
}

function pose(tank) {
  return {
    x: finite(tank?.x, 0),
    y: finite(tank?.y, 0),
    radians: finite(tank?.rotation, 0) % 360 * Math.PI / 180,
  };
}

function sceneBounds(projectOrTank) {
  let bounds = null;
  for (const tank of partList(projectOrTank)) {
    const { x, y, radians } = pose(tank);
    const rawSin = Math.sin(radians);
    const rawCos = Math.cos(radians);
    const sin = Math.abs(rawSin) < EPSILON ? 0 : rawSin;
    const cos = Math.abs(rawCos) < EPSILON ? 0 : rawCos;
    const reflection = tank?.reflected === true ? -1 : 1;
    const cap = tank && pipeEndCap(tank);
    const fitting = cap ?? (tank && barePipeTip(tank));
    if (fitting) {
      const centerX = x + cos * fitting.x * reflection - sin * fitting.y;
      const centerY = y + sin * fitting.x * reflection + cos * fitting.y;
      bounds ??= { minX: centerX, minY: centerY, maxX: centerX, maxY: centerY };
      if (cap) includeCircle(bounds, centerX, centerY, cap.radius);
      else includeLowerSemicircle(bounds, centerX, centerY, fitting.radius, sin, cos);
    }
    if (tank?.kind === "panel" || (tank && pipeBend(tank))) {
      for (const point of partHull(tank)) {
        const worldX = x + cos * point.x * reflection - sin * point.y;
        const worldY = y + sin * point.x * reflection + cos * point.y;
        bounds ??= { minX: worldX, minY: worldY, maxX: worldX, maxY: worldY };
        includePoint(bounds, worldX, worldY);
      }
      continue;
    }
    for (const point of stationsFor(tank)) {
      // Every edge between stations is straight, so the transformed limits
      // occur at the actual hull vertices, including narrow tapered ends.
      const centerX = x - sin * point.y;
      const centerY = y + cos * point.y;
      const halfX = Math.abs(cos) * point.width / 2;
      const halfY = Math.abs(sin) * point.width / 2;
      if (!bounds) {
        bounds = {
          minX: centerX - halfX, maxX: centerX + halfX,
          minY: centerY - halfY, maxY: centerY + halfY,
        };
      } else {
        bounds.minX = Math.min(bounds.minX, centerX - halfX);
        bounds.minY = Math.min(bounds.minY, centerY - halfY);
        bounds.maxX = Math.max(bounds.maxX, centerX + halfX);
        bounds.maxY = Math.max(bounds.maxY, centerY + halfY);
      }
    }
  }
  return bounds;
}

function boundsOverlap(first, second) {
  return first && second && first.minX < second.maxX && second.minX < first.maxX &&
    first.minY < second.maxY && second.minY < first.maxY;
}

function overlappingBounds(first, second) {
  if (!boundsOverlap(first, second)) return null;
  return {
    minX: Math.min(first.minX, second.minX), maxX: Math.max(first.maxX, second.maxX),
    minY: Math.min(first.minY, second.minY), maxY: Math.max(first.maxY, second.maxY),
  };
}

function sameMirroredProfile(part, reflection) {
  if (Math.abs(part.x - reflection.x) > EPSILON || Math.abs(part.y - reflection.y) > EPSILON ||
      Math.abs(Math.sin((part.rotation - reflection.rotation) * Math.PI / 360)) > EPSILON || pipeBend(part)) return false;
  if (part.kind !== "panel") return true;

  const masks = part.panelMasks;
  if (masks?.some(({ x, y, width, height }) => !masks.some(other =>
    Math.abs(x + width + other.x) <= EPSILON && Math.abs(y - other.y) <= EPSILON &&
    Math.abs(width - other.width) <= EPSILON && Math.abs(height - other.height) <= EPSILON))) return false;
  const vertices = part.vertices;
  const count = vertices.length;
  const first = vertices[0];
  const start = vertices.findIndex(({ x, y }) => Math.abs(x + first.x) <= EPSILON && Math.abs(y - first.y) <= EPSILON);
  return start >= 0 && vertices.every(({ x, y, feather }, index) => {
    const reverse = (start - index + count) % count;
    const other = vertices[reverse];
    const otherEdge = vertices[(reverse - 1 + count) % count];
    return Math.abs(x + other.x) <= EPSILON && Math.abs(y - other.y) <= EPSILON &&
      Math.abs((feather ?? 0) - (otherEdge.feather ?? 0)) <= EPSILON;
  });
}

function onAxisEllipse(decal) {
  return decal.type === "ellipse" && Math.abs(decal.x) <= EPSILON &&
    (Math.abs(decal.width - decal.height) <= EPSILON ||
      Math.abs(Math.sin(finite(decal.rotation, 0) * Math.PI / 90)) <= EPSILON);
}

function isLinkedReflection(part, reflection) {
  return part?.decals?.length && !part.reflected && reflection?.reflected &&
    reflection.id === part.id && reflection.decals === part.decals;
}

function hasDecalsCoveredByOtherParts(parts, boundsFor) {
  return parts.some((part, index) => {
    if (!part?.decals?.length) return false;
    for (let next = index + 1; next < parts.length; next++) {
      if (parts[next].id !== part.id && boundsOverlap(boundsFor(part), boundsFor(parts[next]))) return true;
    }
    return false;
  });
}

function hasFeather(tank) {
  return tank?.kind === "panel" && tank.vertices.some(vertex => vertex.feather > 0);
}

function isolatedFeatheredIds(parts, boundsFor) {
  const ids = new Set(parts.filter(part => part.decals?.length && hasFeather(part)).map(part => part.id));
  if (!ids.size) return ids;
  const layers = parts.map(part => ({ id: part.id, bounds: boundsFor(part) }));
  for (const layer of layers) {
    if (ids.has(layer.id) && layers.some(other => other.id !== layer.id && boundsOverlap(layer.bounds, other.bounds))) {
      ids.delete(layer.id);
    }
  }
  return ids;
}

function widthAt(stations, y) {
  for (let index = 1; index < stations.length; index++) {
    const bottom = stations[index - 1];
    const top = stations[index];
    if (y <= top.y) return lerp(bottom.width, top.width, clamp((y - bottom.y) / (top.y - bottom.y), 0, 1));
  }
  return stations.at(-1).width;
}

function expandedBounds(bounds, amount) {
  return { minX: bounds.minX - amount, maxX: bounds.maxX + amount,
    minY: bounds.minY - amount, maxY: bounds.maxY + amount };
}

function decalBounds(decal) {
  const { type } = decal;
  if (type === "polygon") {
    const points = (decal.points ?? []).map(point => Array.isArray(point) ? { x: point[0], y: point[1] } : point);
    const bounds = outlineBounds(points);
    return bounds && expandedBounds(bounds, decal.stroke ? finite(decal.lineWidth, .035) / 2 : 0);
  }
  const width = finite(decal.width, 0), height = finite(decal.height, 0);
  const hw = Math.abs(width) / 2, hh = Math.abs(height) / 2;
  const padding = type === "stroke" || type === "line" || decal.stroke ? finite(decal.lineWidth, .035) / 2 : 0;
  const angle = type === "line" ? 0 : finite(decal.rotation, 0) * Math.PI / 180;
  const c = Math.cos(angle), s = Math.sin(angle);
  const points = type === "stroke" ? strokePath(decal.points, width, height)
    : [{ x: -hw, y: -hh }, { x: -hw, y: hh }, { x: hw, y: -hh }, { x: hw, y: hh }];
  const x0 = finite(decal.x, 0), y0 = finite(decal.y, 0);
  const bounds = outlineBounds(points.map(({ x, y }) => ({ x: x0 + c * x - s * y, y: y0 + s * x + c * y })));
  return bounds && expandedBounds(bounds, padding);
}

function decalsBounds(decals) {
  let bounds;
  for (const decal of decals) {
    const next = decalBounds(decal);
    if (!next) continue;
    bounds ??= { ...next };
    includePoint(bounds, next.minX, next.minY);
    includePoint(bounds, next.maxX, next.maxY);
  }
  return bounds;
}

function bentBounds(part, bounds, curvature) {
  const root = part.profile[0].y;
  const first = curvature * (bounds.minY - root), last = curvature * (bounds.maxY - root);
  const quarter = Math.PI / 2;
  const ys = [bounds.minY, bounds.maxY];
  // Both local coordinates can turn between the endpoints of the cropped arc.
  const from = Math.ceil(Math.min(first, last) / quarter);
  const to = Math.floor(Math.max(first, last) / quarter);
  for (let index = from; index <= to; index++) ys.push(root + index * quarter / curvature);
  return outlineBounds([bounds.minX, bounds.maxX].flatMap(x => ys.map(y => bendPoint(part, { x, y }))));
}

function decalProjection(part, bounds, bend) {
  const { x, y, radians } = pose(part);
  const direction = part.reflected ? -1 : 1;
  const s = Math.sin(radians), c = Math.cos(radians);
  const world = point => ({ x: x + c * direction * point.x - s * point.y,
    y: y + s * direction * point.x + c * point.y });
  if (!bend) {
    return outlineBounds([bounds.minX, bounds.maxX].flatMap(x =>
      [bounds.minY, bounds.maxY].map(y => world({ x, y }))));
  }
  const a = Math.max(bounds.minY, part.profile[0].y), b = Math.min(bounds.maxY, part.profile.at(-1).y);
  if (a > b) return null;
  const xp = (bounds.minX + bounds.maxX) / 2;
  const center = world(bendPoint(part, { x: xp, y: (a + b) / 2 }));
  const curvature = Math.abs(bend) * Math.PI / 180 / (part.profile.at(-1).y - part.profile[0].y);
  // The bent projection has unit scale across its width and at most this stretch along its length.
  const stretch = 1 + curvature * Math.max(Math.abs(bounds.minX), Math.abs(bounds.maxX));
  const radius = Math.hypot((bounds.maxX - bounds.minX) / 2, stretch * (b - a) / 2);
  return { minX: center.x - radius, maxX: center.x + radius, minY: center.y - radius, maxY: center.y + radius };
}

function entries(catalog, kind) {
  const values = catalog.textures?.[kind] ?? catalog[kind] ?? catalog[kind + "s"] ?? [];
  return new Map(
    Array.isArray(values) ? values.map(entry => [entry.id ?? entry.label, entry]) : Object.entries(values)
  );
}

function parseTint(tint) {
  if (Array.isArray(tint)) {
    const divisor = tint.slice(0, 3).some(value => value > 1) ? 255 : 1;
    const rgb = tint.slice(0, 3).map(value => clamp(finite(value, divisor) / divisor, 0, 1));
    if (rgb.length === 3) return [...rgb, clamp(finite(tint[3], 1) / (tint[3] > 1 ? 255 : 1), 0, 1)];
  }
  if (tint && typeof tint === "object" && "r" in tint) return parseTint([tint.r, tint.g, tint.b, tint.a]);
  const hex = typeof tint === "string" && tint.match(/^#([0-9a-f]{3,4}|[0-9a-f]{6}|[0-9a-f]{8})$/i)?.[1];
  if (hex) {
    const digits = hex.length < 5 ? Array.from(hex, digit => digit.repeat(2)).join("") : hex;
    return [0, 2, 4, 6].map(offset => offset < digits.length ? parseInt(digits.slice(offset, offset + 2), 16) / 255 : 1);
  }
  return [1, 1, 1, 1];
}

async function readTexture(path) {
  const url = new URL(path, import.meta.url);
  const decode = async () => {
    const image = new Image();
    image.src = url.href;
    await image.decode();
    return image;
  };
  let image;
  try {
    image = await decode();
  } catch {
    url.searchParams.set("retry", "1");
    image = await decode();
  }
  const canvas = document.createElement("canvas");
  canvas.width = image.naturalWidth;
  canvas.height = image.naturalHeight;
  const context = canvas.getContext("2d", { willReadFrequently: true });
  context.drawImage(image, 0, 0);
  const { data, width, height } = context.getImageData(0, 0, canvas.width, canvas.height);
  return { data, width, height };
}

function closestImage(images, targetWidth) {
  let closest;
  for (const image of images ?? []) {
    if (!closest || Math.abs(finite(image.ideal, 0) - targetWidth) <= Math.abs(finite(closest.ideal, 0) - targetWidth)) {
      closest = image;
    }
  }
  return closest;
}

const mirrorMaterialFor = part => part.reflected && part.mirrorMaterial?.follow !== true ? part.mirrorMaterial : undefined;
const shadowFlipped = (material, section, mirror) => (mirror?.flipX ?? section?.flipX ?? material?.flipX) === true;

function materialSpans(stations, settings, textureEntries, defaults, mirrorMaterial) {
  const spans = [];
  for (let index = 0; index < stations.length - 1; index++) {
    const bottom = stations[index];
    const top = stations[index + 1];
    const override = bottom.material ?? {};
    const shape = mirrorMaterial?.shape ?? override.shape ?? settings.shape ?? defaults.shape;
    const linkedShadow = textureEntries.shape.get(shape)?.shadow;
    const originalShadow = override.shadow ??
      (override.shape ? linkedShadow : settings.shadow ?? linkedShadow) ?? defaults.shadow;
    const shadow = mirrorMaterial?.shadow ?? (mirrorMaterial?.shape ? "auto" : originalShadow);
    const material = {
      color: mirrorMaterial?.color ?? override.color ?? settings.color ?? defaults.color,
      shape,
      shadow: shadow === "auto" ? linkedShadow ?? DEFAULT_MATERIAL.shadow : shadow,
      tint: parseTint(mirrorMaterial?.tint ?? override.tint ?? settings.tint ?? defaults.tint),
      intensity: finite(mirrorMaterial?.intensity ?? override.intensity ?? settings.intensity, defaults.intensity),
      flipShadowX: shadowFlipped(settings, override, mirrorMaterial),
    };
    const key = JSON.stringify(material);
    if (spans.at(-1)?.key === key) {
      spans.at(-1).end = top.y;
    } else {
      spans.push({ start: bottom.y, end: top.y, material, key });
    }
  }
  return spans;
}

function textureBands(entry, image, span, stations) {
  const height = span.end - span.start;
  if (!entry || !image) return [{ lo: span.start, hi: span.end, v0: 0, v1: 1, fixedWidth: 0 }];

  const aspect = image.height / image.width;
  const fixed = Number(entry.fixedWidth) ? Math.max(EPSILON, finite(entry.width ?? entry.fixedWidthValue, 1)) : 0;
  const bottom = entry.border_Bottom ?? {};
  const top = entry.border_Top ?? {};
  const v0 = clamp(finite(bottom.uvSize, 0), 0, 0.5);
  const v1 = 1 - clamp(finite(top.uvSize, 0), 0, 0.5);
  const border = (spec, fraction, y) => fraction > 0 ? clamp(
    Number(spec.sizeMode) === 1 ? finite(spec.size, 0) : fraction * aspect * widthAt(stations, y),
    0, height / 2,
  ) : 0;
  const centerStart = span.start + border(bottom, v0, span.start);
  const centerEnd = span.end - border(top, 1 - v1, span.end);
  const bands = [];

  function add(lo, hi, from, to, fixedWidth = fixed) {
    if (hi - lo > EPSILON) bands.push({ lo, hi, v0: from, v1: to, fixedWidth });
  }

  function clipped(lo, hi, from, to, fixedWidth) {
    const start = clamp(lo, centerStart, centerEnd);
    const end = clamp(hi, centerStart, centerEnd);
    if (hi > lo) {
      add(start, end, lerp(from, to, (start - lo) / (hi - lo)), lerp(from, to, (end - lo) / (hi - lo)), fixedWidth);
    }
  }

  const center = entry.center ?? {};
  const sizeAt = y => Number(center.sizeMode) === 1
    ? finite(center.size, 0)
    : (v1 - v0) * aspect * (fixed || widthAt(stations, y));
  const mode = Number(center.mode ?? 0);
  add(span.start, centerStart, 0, v0);
  if (mode === 1 && centerEnd > centerStart) {
    const placement = clamp(finite(center.logoHeightPercent, 0.5), 0, 1);
    let size = sizeAt(lerp(centerStart, centerEnd, placement));
    let logoWidth = fixed;
    if (Number(center.scaleLogoToFit) && size > (centerEnd - centerStart) * 0.85) {
      const fitted = Math.max(size * 0.75, (centerEnd - centerStart) * 0.85);
      logoWidth *= fitted / size;
      size = fitted;
    }
    const start = lerp(centerStart, centerEnd - size, placement);
    add(centerStart, Math.min(start, centerEnd), v0, v0, logoWidth);
    clipped(start, start + size, v0, v1, logoWidth);
    add(Math.max(start + size, centerStart), centerEnd, v1, v1, logoWidth);
  } else if (mode === 2 && sizeAt(centerStart) > EPSILON) {
    const size = sizeAt(centerStart);
    const count = Math.ceil((centerEnd - centerStart) / size);
    if (count <= 4096) {
      for (let index = 0; index < count; index++) {
        const from = centerStart + index * size;
        clipped(from, from + size, v0, v1);
      }
    } else {
      add(centerStart, centerEnd, v0, v1);
    }
  } else {
    add(centerStart, centerEnd, v0, v1);
  }
  add(centerEnd, span.end, v1, 1);
  return bands.length ? bands : [{ lo: span.start, hi: span.end, v0, v1, fixedWidth: fixed }];
}

function compileQuads(document, stations, entries, textures, defaults) {
  const first = stations[0].width;
  const last = stations.at(-1).width;
  const standardWidth = (first + last) * 0.25 + Math.max(first, last) * 0.5;
  const nominalWidth = finite(document.nominalWidth, standardWidth);
  const depth = finite(document.depthMultiplier, 1);
  const quads = [];

  for (const span of materialSpans(stations, document.material ?? {}, entries, defaults, mirrorMaterialFor(document))) {
    const layers = ["color", "shape", "shadow"].map(kind => {
      const asset = entries[kind].get(span.material[kind]);
      const variation = closestImage(asset?.images, nominalWidth);
      const pixels = variation && textures.get(variation.url);
      const lightMapped = Boolean(Number(asset?.flipToLight_X));
      const metalHighlight = kind === "color" && lightMapped && Boolean(Number(asset?.metalTexture));
      const flipLight = span.material.flipShadowX && (kind === "shadow" || metalHighlight);
      return {
        variation, pixels, bands: textureBands(asset, pixels, span, stations),
        flipX: (lightMapped && depth < 0) !== flipLight,
      };
    });
    const splitPoints = [span.start, span.end];
    for (const station of stations) {
      if (station.y > span.start && station.y < span.end) splitPoints.push(station.y);
    }
    for (const layer of layers) {
      for (const band of layer.bands) splitPoints.push(band.lo, band.hi);
    }
    splitPoints.sort((a, b) => a - b);
    const cuts = splitPoints.filter((value, index) => index === 0 || value - splitPoints[index - 1] > EPSILON);
    const indices = [0, 0, 0];

    for (let index = 1; index < cuts.length; index++) {
      const bottom = cuts[index - 1];
      const top = cuts[index];
      const center = (bottom + top) / 2;
      const lowerWidth = widthAt(stations, bottom);
      const upperWidth = widthAt(stations, top);
      const uv = layers.map((layer, index) => {
        const { bands } = layer;
        while (indices[index] < bands.length - 1 && bands[indices[index]].hi <= center) indices[index]++;
        const band = bands[indices[index]];
        const at = y => lerp(band.v0, band.v1, clamp((y - band.lo) / (band.hi - band.lo), 0, 1));
        // Local up faces the vertical light component in the upright editor.
        return {
          pixels: layer.pixels, variation: layer.variation, fixedWidth: band.fixedWidth,
          from: at(bottom), to: at(top), flipX: layer.flipX,
        };
      });
      quads.push({
        bottom, top, lowerWidth, upperWidth, uv, material: span.material,
        slope: -clamp((upperWidth - lowerWidth) / (top - bottom), -0.8, 0.8) * 0.2 * depth,
      });
    }
  }
  return quads;
}

function texelIndex(value, size, wrap) {
  if (wrap === 0) return ((value % size) + size) % size;
  if (wrap === 2) {
    const period = size * 2;
    const mirrored = ((value % period) + period) % period;
    return mirrored < size ? mirrored : period - 1 - mirrored;
  }
  if (wrap === 3 && value < 0) return clamp(-1 - value, 0, size - 1);
  return clamp(value, 0, size - 1);
}

function rowSampler(layer, lengthFraction, projectiveFraction) {
  if (!layer.pixels) return null;
  const { width, height, data } = layer.pixels;
  // Texture V grows from the bottom. Canvas stores rows from the top.
  const v = lerp(layer.from, layer.to, layer.fixedWidth ? lengthFraction : projectiveFraction);
  const point = Number(layer.variation.filterMode) === 0;
  const wrapU = Number(layer.variation.wrapU ?? 1);
  const wrapV = Number(layer.variation.wrapV ?? 1);
  const y = (1 - v) * height - (point ? 0 : 0.5);
  const y0 = Math.floor(y);
  return {
    width, data, point, wrapU, fixedWidth: layer.fixedWidth, flipX: layer.flipX,
    top: texelIndex(y0, height, wrapV) * width * 4,
    bottom: texelIndex(y0 + 1, height, wrapV) * width * 4,
    blend: y - y0,
  };
}

function sample(row, meshU, worldX, output, channels) {
  if (!row) {
    for (let channel = 0; channel < channels; channel++) output[channel] = 255;
    return;
  }
  const normalized = row.fixedWidth ? worldX / row.fixedWidth + 0.5 : meshU;
  const u = row.flipX ? 1 - normalized : normalized;
  const x = u * row.width - (row.point ? 0 : 0.5);
  const x0 = Math.floor(x);
  const left = texelIndex(x0, row.width, row.wrapU) * 4;
  if (row.point) {
    for (let channel = 0; channel < channels; channel++) output[channel] = row.data[row.top + left + channel];
    return;
  }
  const right = texelIndex(x0 + 1, row.width, row.wrapU) * 4;
  const fraction = x - x0;
  for (let channel = 0; channel < channels; channel++) {
    output[channel] = lerp(
      lerp(row.data[row.top + left + channel], row.data[row.top + right + channel], fraction),
      lerp(row.data[row.bottom + left + channel], row.data[row.bottom + right + channel], fraction),
      row.blend,
    );
  }
}

function rasterSize(bounds, density, fullResolution) {
  const worldWidth = bounds.maxX - bounds.minX;
  const worldHeight = bounds.maxY - bounds.minY;
  const rate = fullResolution ? density : Math.min(density, MAX_DIMENSION / worldWidth, MAX_DIMENSION / worldHeight,
    Math.sqrt(MAX_PIXELS / (worldWidth * worldHeight)));
  return [Math.max(1, Math.ceil(worldWidth * rate)), Math.max(1, Math.ceil(worldHeight * rate))];
}

function rasterArea(bounds, size, crop) {
  if (!crop) return { bounds, size, left: 0, top: 0 };
  const [width, height] = size;
  const dx = (bounds.maxX - bounds.minX) / width, dy = (bounds.maxY - bounds.minY) / height;
  // Keep the sample grid of the full raster, with room for antialiasing and bilinear filtering.
  const left = Math.max(0, Math.floor((crop.minX - bounds.minX) / dx) - 2);
  const top = Math.max(0, Math.floor((bounds.maxY - crop.maxY) / dy) - 2);
  const right = Math.min(width, Math.ceil((crop.maxX - bounds.minX) / dx) + 2);
  const bottom = Math.min(height, Math.ceil((bounds.maxY - crop.minY) / dy) + 2);
  if (right <= left || bottom <= top) return null;
  return { left, top, size: [right - left, bottom - top], bounds: {
    minX: bounds.minX + left * dx, maxX: bounds.minX + right * dx,
    minY: bounds.maxY - bottom * dy, maxY: bounds.maxY - top * dy,
  } };
}

function rasterWork(documentData, stations, bounds, size, entries, textures, defaults) {
  const canvas = document.createElement("canvas");
  [canvas.width, canvas.height] = size;
  const context = canvas.getContext("2d");
  const frame = context.createImageData(canvas.width, canvas.height);
  const { data, width, height } = frame;
  const scaleX = width / (bounds.maxX - bounds.minX);
  const scaleY = height / (bounds.maxY - bounds.minY);
  const quads = compileQuads(documentData, stations, entries, textures, defaults);
  const color = [0, 0, 0, 0];
  const shape = [0];
  const shadow = [0];
  let index = quads.length - 1;
  let row = 0;

  function drawRow(row) {
    const y = bounds.maxY - (row + 0.5) / scaleY;
    while (index > 0 && y < quads[index].bottom) index--;
    const quad = quads[index];
    const t = clamp((y - quad.bottom) / (quad.top - quad.bottom), 0, 1);
    const rowWidth = lerp(quad.lowerWidth, quad.upperWidth, t);
    if (rowWidth <= EPSILON) return;
    // The PipeMesh homogeneous q weights for a symmetric trapezoid are
    // proportional to its endpoint widths. A zero-width end is a triangle.
    const p = quad.lowerWidth > EPSILON && quad.upperWidth > EPSILON ? t * quad.upperWidth / rowWidth : t;
    const rows = quad.uv.map(layer => rowSampler(layer, t, p));
    const left = (-rowWidth / 2 - bounds.minX) * scaleX;
    const right = (rowWidth / 2 - bounds.minX) * scaleX;
    const start = Math.max(0, Math.floor(left));
    const end = Math.min(width, Math.ceil(right));
    const { tint, intensity } = quad.material;

    for (let column = start; column < end; column++) {
      const u = clamp((column + 0.5 - left) / (right - left), 0, 1);
      const x = (u - 0.5) * rowWidth;
      sample(rows[0], u, x, color, 4);
      sample(rows[1], u, x, shape, 1);
      sample(rows[2], u, x, shadow, 1);
      const edge = Math.abs(2 * u - 1);
      // SFS/Part's texture math, in authored gamma-space RGB. ImageData takes
      // straight alpha; Canvas handles the equivalent premultiplied blend.
      const shapeValue = rows[1] ? shape[0] / 255 : 1 / 1.9;
      const albedo = shapeValue * 1.9 * (1 - (1 - shadow[0] / 255) * intensity) * (1 + quad.slope * edge);
      const pixel = (row * width + column) * 4;
      data[pixel] = color[0] * tint[0] * albedo;
      data[pixel + 1] = color[1] * tint[1] * albedo;
      data[pixel + 2] = color[2] * tint[2] * albedo;
      data[pixel + 3] = color[3] * tint[3] * Math.max(0, Math.min(column + 1, right) - Math.max(column, left));
    }
  }

  return deadline => {
    if (!quads.length) return canvas;
    for (; row < height; row++) {
      if (deadline !== Infinity && performance.now() >= deadline) return undefined;
      drawRow(row);
    }
    context.putImageData(frame, 0, 0);
    return canvas;
  };
}

function clipProfile(context, stations) {
  context.beginPath();
  context.moveTo(-stations[0].width / 2, stations[0].y);
  for (const station of stations.slice(1)) context.lineTo(-station.width / 2, station.y);
  for (let index = stations.length - 1; index >= 0; index--) {
    context.lineTo(stations[index].width / 2, stations[index].y);
  }
  context.closePath();
  context.clip();
}

function clipPanel(context, panel, scale) {
  const { vertices, panelMasks } = panel;
  context.beginPath();
  context.moveTo(vertices[0].x * scale, -vertices[0].y * scale);
  for (let index = 1; index < vertices.length; index++) {
    context.lineTo(vertices[index].x * scale, -vertices[index].y * scale);
  }
  context.closePath();
  context.clip();
  if (!panelMasks?.length) return;
  // The masks hide finished artwork without changing the material's sampling bounds.
  context.beginPath();
  for (const { x, y, width, height } of panelMasks) {
    context.rect(x * scale, -(y + height) * scale, width * scale, height * scale);
  }
  context.clip();
}

function featherEdges(vertices) {
  const edges = [];
  for (const [index, { x, y, feather }] of vertices.entries()) {
    if (!(feather > 0)) continue;
    const next = vertices[(index + 1) % vertices.length];
    const dx = next.x - x, dy = next.y - y;
    const length = Math.hypot(dx, dy);
    if (length > EPSILON) edges.push({ x, y, dx, dy, length, feather });
  }
  return edges;
}

function featherSize(bounds, size, edges) {
  const [width, height] = size;
  const area = (bounds.maxX - bounds.minX) * (bounds.maxY - bounds.minY);
  const coverage = edges.reduce((sum, { dx, dy, feather }) =>
    sum + Math.min(1, (2 * feather * (Math.abs(dx) + Math.abs(dy)) + 4 * feather ** 2) / area), 0);
  const cost = width * height * Math.max(1, coverage) + 2 * height * edges.length;
  // Limit only the gradient matte. The polygon clip and the artwork keep their own resolution.
  const quality = Math.min(1, Math.sqrt(MAX_FEATHER_SAMPLES / cost));
  return [Math.max(1, Math.floor(width * quality)), Math.max(1, Math.floor(height * quality))];
}

function featherMaskWork(bounds, [width, height], edges) {
  const canvas = document.createElement("canvas");
  [canvas.width, canvas.height] = [width, height];
  const context = canvas.getContext("2d");
  const frame = context.createImageData(width, height);
  const { data } = frame;
  data.fill(255);
  const xStep = (bounds.maxX - bounds.minX) / width;
  const yStep = (bounds.maxY - bounds.minY) / height;
  const spans = edges.map(({ x, y, dx, dy, length, feather }) => {
    const from = Math.max(0, Math.floor((bounds.maxY - Math.max(y, y + dy) - feather) / yStep));
    const to = Math.min(height, Math.ceil((bounds.maxY - Math.min(y, y + dy) + feather) / yStep));
    return { x, y, dx, dy, feather, from, to, featherSquared: feather ** 2,
      opacityScale: 255 / feather, inverseLengthSquared: 1 / (length ** 2) };
  });
  let edgeIndex = 0, row;

  return deadline => {
    for (; edgeIndex < spans.length; edgeIndex++) {
      const { x, y, dx, dy, feather, from, to, featherSquared, opacityScale, inverseLengthSquared } = spans[edgeIndex];
      row ??= from;
      for (; row < to; row++) {
        if (deadline !== Infinity && performance.now() >= deadline) return undefined;
        const offsetY = bounds.maxY - (row + .5) * yStep - y;
        // Only points near this finite segment can affect the row, even for a diagonal edge.
        const a = x + (dy ? dx * clamp((offsetY - feather) / dy, 0, 1) : Math.min(0, dx));
        const b = x + (dy ? dx * clamp((offsetY + feather) / dy, 0, 1) : Math.max(0, dx));
        const first = Math.max(0, Math.floor((Math.min(a, b) - feather - bounds.minX) / xStep));
        const last = Math.min(width, Math.ceil((Math.max(a, b) + feather - bounds.minX) / xStep));
        for (let column = first; column < last; column++) {
          const pixel = (row * width + column) * 4 + 3;
          if (!data[pixel]) continue;
          const offsetX = bounds.minX + (column + .5) * xStep - x;
          const t = clamp((offsetX * dx + offsetY * dy) * inverseLengthSquared, 0, 1);
          const distanceSquared = (offsetX - t * dx) ** 2 + (offsetY - t * dy) ** 2;
          if (distanceSquared < featherSquared) {
            data[pixel] = Math.min(data[pixel], Math.sqrt(distanceSquared) * opacityScale);
          }
        }
      }
      row = undefined;
    }
    context.putImageData(frame, 0, 0);
    return canvas;
  };
}

export function strokePath(points, width, height) {
  const path = [];
  let left = Infinity;
  let bottom = Infinity;
  let right = -Infinity;
  let top = -Infinity;
  for (const point of points ?? []) {
    if (!Number.isFinite(point?.x) || !Number.isFinite(point?.y)) continue;
    const { x, y } = point;
    left = Math.min(left, x);
    bottom = Math.min(bottom, y);
    right = Math.max(right, x);
    top = Math.max(top, y);
    path.push(point);
  }
  if (!path.length) return path;

  const naturalWidth = right - left;
  const naturalHeight = top - bottom;
  if (naturalWidth <= EPSILON && naturalHeight <= EPSILON) return [path[0]];

  // A point span below the editor's minimum still keeps its original
  // coordinates until the corresponding size is deliberately changed.
  const resize = (size, natural) => natural <= EPSILON || size === Math.max(.005, natural) || size <= 0
    ? 1
    : size / natural;
  const scaleX = resize(finite(width, 0), naturalWidth);
  const scaleY = resize(finite(height, 0), naturalHeight);
  return scaleX === 1 && scaleY === 1 ? path : path.map(({ x, y }) => ({ x: x * scaleX, y: y * scaleY }));
}

function drawStroke(context, points, width, height, lineWidth, color) {
  if (lineWidth <= 0) return;
  const path = strokePath(points, width, height);
  if (!path.length) return;
  if (path.length === 1) {
    context.fillStyle = color;
    context.arc(path[0].x, path[0].y, lineWidth / 2, 0, 2 * Math.PI);
    context.fill();
    return;
  }
  context.moveTo(path[0].x, path[0].y);
  for (let index = 1; index < path.length; index++) {
    context.lineTo(path[index].x, path[index].y);
  }
  context.strokeStyle = color;
  context.lineWidth = lineWidth;
  context.lineCap = "round";
  context.lineJoin = "round";
  context.stroke();
}

export function paintDecal(context, decal, image) {
  const type = decal.type;
  const width = finite(decal.width, 0);
  const height = finite(decal.height, 0);
  const x = finite(decal.x, 0);
  const y = finite(decal.y, 0);
  const color = decal.color ?? decal.fill ?? "#ffffff";
  const lineWidth = Math.max(0, finite(decal.lineWidth, 0.035));
  context.save();
  context.globalAlpha *= clamp(finite(decal.opacity, 1), 0, 1);
  context.beginPath();
  if (type === "image" || type === "stroke" || ["rect", "rectangle", "ellipse"].includes(type)) {
    context.translate(x, y);
    context.rotate(finite(decal.rotation, 0) * Math.PI / 180);
  }
  if (type === "image" && image && width && height) {
    // Artwork stores its first row at the top, unlike world coordinates.
    context.scale(1, -1);
    const w = Math.abs(width);
    const h = Math.abs(height);
    context.drawImage(image, -w / 2, -h / 2, w, h);
  } else if (type === "stroke") {
    drawStroke(context, decal.points, width, height, lineWidth, color);
  } else if (type === "line") {
    context.moveTo(x - width / 2, y - height / 2);
    context.lineTo(x + width / 2, y + height / 2);
    context.lineWidth = lineWidth;
    context.lineCap = "round";
    context.strokeStyle = color;
    if (lineWidth) context.stroke();
  } else if (["rect", "rectangle", "ellipse", "polygon"].includes(type)) {
    if (type === "polygon") {
      const points = (decal.points ?? []).map(point => Array.isArray(point) ? point : [point.x, point.y]);
      if (points.length >= 3) {
        context.moveTo(...points[0]);
        for (const point of points.slice(1)) context.lineTo(...point);
        context.closePath();
      }
    } else if (type === "ellipse") {
      context.ellipse(0, 0, Math.abs(width) / 2, Math.abs(height) / 2, 0, 0, 2 * Math.PI);
    } else {
      context.rect(-Math.abs(width) / 2, -Math.abs(height) / 2, Math.abs(width), Math.abs(height));
    }
    context.fillStyle = color;
    context.fill();
    if (decal.stroke && lineWidth) {
      context.strokeStyle = decal.stroke;
      context.lineWidth = lineWidth;
      context.stroke();
    }
  }
  context.restore();
}

function drawDecals(context, decals, stations, scale, images) {
  if (!decals?.length) return;
  context.save();
  context.scale(scale, -scale);
  clipProfile(context, stations);
  for (const decal of decals) {
    paintDecal(context, decal, images.get(decal.src)?.image);
  }
  context.restore();
}

function decalSurface(stations, bounds, size, decals, images, body) {
  const canvas = document.createElement("canvas");
  [canvas.width, canvas.height] = size;
  const context = canvas.getContext("2d", { willReadFrequently: true });
  if (body) context.drawImage(body, 0, 0);
  context.scale(canvas.width / (bounds.maxX - bounds.minX), canvas.height / (bounds.maxY - bounds.minY));
  context.translate(-bounds.minX, bounds.maxY);
  drawDecals(context, decals, stations, 1, images);
  return canvas;
}

function panelSurface(region, decals, images, body, mask, fullSize) {
  const { bounds, size: [width, height], left, top } = region;
  const canvas = document.createElement("canvas");
  [canvas.width, canvas.height] = [width, height];
  const context = canvas.getContext("2d");
  if (body) context.drawImage(body, 0, 0);
  if (decals.length) {
    const sx = width / (bounds.maxX - bounds.minX), sy = height / (bounds.maxY - bounds.minY);
    context.setTransform(sx, 0, 0, -sy, -bounds.minX * sx, bounds.maxY * sy);
    for (const decal of decals) paintDecal(context, decal, images.get(decal.src)?.image);
    context.resetTransform();
  }
  if (mask) {
    context.globalCompositeOperation = "destination-in";
    context.drawImage(mask, -left, -top, ...fullSize);
  }
  return canvas;
}

function sampleTransparent(source, x, y, destination, pixel) {
  const { data, width, height } = source;
  if (x <= -1 || y <= -1 || x >= width || y >= height) return;
  const x0 = Math.floor(x), y0 = Math.floor(y);
  const dx = x - x0, dy = y - y0;
  const upper = y0 >= 0, lower = y0 + 1 < height;
  const left = x0 >= 0, right = x0 + 1 < width;
  const a = upper && left ? (y0 * width + x0) * 4 : 0;
  const b = upper && right ? (y0 * width + x0 + 1) * 4 : 0;
  const c = lower && left ? ((y0 + 1) * width + x0) * 4 : 0;
  const d = lower && right ? ((y0 + 1) * width + x0 + 1) * 4 : 0;
  const wa = upper && left ? data[a + 3] * (1 - dx) * (1 - dy) : 0;
  const wb = upper && right ? data[b + 3] * dx * (1 - dy) : 0;
  const wc = lower && left ? data[c + 3] * (1 - dx) * dy : 0;
  const wd = lower && right ? data[d + 3] * dx * dy : 0;
  const alpha = wa + wb + wc + wd;
  if (alpha < .5) return;
  // Interpolate premultiplied RGB first so transparent neighbors cannot
  // darken the colored edge of the pipe or any decal.
  for (let channel = 0; channel < 3; channel++) {
    destination[pixel + channel] =
      (data[a + channel] * wa + data[b + channel] * wb + data[c + channel] * wc + data[d + channel] * wd) / alpha;
  }
  destination[pixel + 3] = alpha;
}

function warpRasterWork(source, input, output, curvature, root) {
  const canvas = document.createElement("canvas");
  [canvas.width, canvas.height] = output.size;
  const straight = input.bounds, curved = output.bounds;
  const context = canvas.getContext("2d");
  const frame = context.createImageData(canvas.width, canvas.height);
  const xStep = (curved.maxX - curved.minX) / frame.width;
  const yStep = (curved.maxY - curved.minY) / frame.height;
  const sourceX = source.width / (straight.maxX - straight.minX);
  const sourceY = source.height / (straight.maxY - straight.minY);
  const raw = { x: 0, y: 0 };
  let row = 0;
  return deadline => {
    for (; row < frame.height; row++) {
      if (deadline !== Infinity && performance.now() >= deadline) return undefined;
      const y = curved.maxY - (row + .5) * yStep;
      for (let column = 0; column < frame.width; column++) {
        const x = curved.minX + (column + .5) * xStep;
        unbendInto(curvature, root, x, y, raw);
        sampleTransparent(source, (raw.x - straight.minX) * sourceX - .5,
          (straight.maxY - raw.y) * sourceY - .5, frame.data, (row * frame.width + column) * 4);
      }
    }
    context.putImageData(frame, 0, 0);
    return canvas;
  };
}

function sourceDensity(bounds, density, fullResolution) {
  if (!fullResolution) return density;
  const width = bounds.maxX - bounds.minX;
  const height = bounds.maxY - bounds.minY;
  return Math.min(density, EXPORT_LIMIT.dimension / width, EXPORT_LIMIT.dimension / height,
    Math.sqrt(EXPORT_LIMIT.pixels / (width * height)));
}

function drawRaster(context, canvas, bounds, scale) {
  context.drawImage(canvas, bounds.minX * scale, -bounds.maxY * scale,
    (bounds.maxX - bounds.minX) * scale, (bounds.maxY - bounds.minY) * scale);
}

function addFairingEdgePath(context, stations, side, scale) {
  const x = (width, inset = 0) => side * Math.max(0, width / 2 - inset) * scale;
  const first = stations[0];
  context.moveTo(x(first.width), -first.y * scale);
  for (const station of stations.slice(1)) context.lineTo(x(station.width), -station.y * scale);
  for (let index = stations.length - 1; index >= 0; index--) {
    const station = stations[index];
    context.lineTo(x(station.width, FAIRING_EDGE_WIDTH), -station.y * scale);
  }
  context.closePath();
}

function drawEndCap(context, { x, y, radius }, scale, flipX) {
  const r = radius * scale;
  context.save();
  context.translate(x * scale, -y * scale);
  const horizontal = flipX ? -r : r;

  const rim = context.createLinearGradient(-horizontal * .72, -r * .72, horizontal * .72, r * .72);
  rim.addColorStop(0, "#e3e7ec");
  rim.addColorStop(.4, "#b0b9c3");
  rim.addColorStop(.7, "#788491");
  rim.addColorStop(1, "#444e59");
  context.fillStyle = rim;
  context.beginPath();
  context.arc(0, 0, r, 0, 2 * Math.PI);
  context.fill();

  const recess = context.createLinearGradient(-horizontal * .56, -r * .56, horizontal * .56, r * .56);
  recess.addColorStop(0, "#3f4954");
  recess.addColorStop(.25, "#687583");
  recess.addColorStop(.72, "#8994a0");
  recess.addColorStop(1, "#b3bcc6");
  context.fillStyle = recess;
  context.beginPath();
  context.arc(0, 0, r * SOCKET_INSET, 0, 2 * Math.PI);
  context.fill();
  context.restore();
}

function rasterizePipeTip(body, stations, straight, bounds, overlap, density) {
  const canvas = document.createElement("canvas");
  [canvas.width, canvas.height] = rasterSize(bounds, density, false);
  const context = canvas.getContext("2d");
  const radius = bounds.maxX;
  const width = 2 * radius, height = radius + overlap;
  const xScale = canvas.width / width, yScale = canvas.height / height;
  context.setTransform(xScale, 0, 0, yScale, canvas.width / 2, overlap * yScale);
  context.beginPath();
  context.moveTo(radius, -overlap);
  context.lineTo(radius, 0);
  context.arc(0, 0, radius, 0, Math.PI);
  context.lineTo(-radius, -overlap);
  context.closePath();
  context.clip();

  // Stretch the pipe's own root material over the dome, with a small overlap
  // under the body to cover the sampling seam even on a bent pipe.
  const sampleY = straight.minY + (straight.maxY - straight.minY) / (2 * body.height);
  const bandWidth = body.width * widthAt(stations, sampleY) / (straight.maxX - straight.minX);
  context.drawImage(body, (body.width - bandWidth) / 2, body.height - 1, bandWidth, 1,
    -radius, -overlap, width, height);
  context.globalCompositeOperation = "source-atop";
  const shadow = context.createLinearGradient(0, 0, 0, radius);
  shadow.addColorStop(0, "rgba(0,0,0,0)");
  shadow.addColorStop(.5, "rgba(0,0,0,.06)");
  shadow.addColorStop(1, "rgba(0,0,0,.28)");
  context.fillStyle = shadow;
  context.fillRect(-radius, 0, width, radius);
  return canvas;
}

function transformToPart(context, tank, { originX, originY, scale }) {
  const { x, y, radians } = pose(tank);
  context.translate(originX + x * scale, originY - y * scale);
  context.rotate(-radians);
  if (tank.reflected === true) context.scale(-1, 1);
}

function resetLayer(context, width, height, matrix) {
  const { canvas } = context;
  if (canvas.width !== width) canvas.width = width;
  if (canvas.height !== height) canvas.height = height;
  context.resetTransform();
  context.clearRect(0, 0, width, height);
  context.setTransform(matrix);
}

function pixelRegion(context, bounds, { originX, originY, scale }) {
  if (!bounds) return null;
  const matrix = context.getTransform();
  const corners = [bounds.minX, bounds.maxX].flatMap(x => [bounds.minY, bounds.maxY].map(y =>
    matrix.transformPoint({ x: originX + x * scale, y: originY - y * scale })));
  const xs = corners.map(point => point.x), ys = corners.map(point => point.y);
  const left = Math.max(0, Math.floor(Math.min(...xs)) - 1);
  const top = Math.max(0, Math.floor(Math.min(...ys)) - 1);
  const right = Math.min(context.canvas.width, Math.ceil(Math.max(...xs)) + 1);
  const bottom = Math.min(context.canvas.height, Math.ceil(Math.max(...ys)) + 1);
  if (right <= left || bottom <= top) return null;
  matrix.e -= left;
  matrix.f -= top;
  return { left, top, width: right - left, height: bottom - top, matrix };
}

function embeddedSources(parts) {
  const sources = new Set();
  for (const tank of parts) {
    for (const decal of tank?.decals ?? []) {
      if (decal.type === "image") sources.add(decal.src);
    }
  }
  return sources;
}

export function createRenderer(catalog, { onInvalidate } = {}) {
  const textureEntries = {
    color: entries(catalog, "color"),
    shape: entries(catalog, "shape"),
    shadow: entries(catalog, "shadow"),
  };
  const catalogDefault = catalog.default ?? catalog.defaults?.material ?? catalog.defaults ?? {};
  const defaults = { ...DEFAULT_MATERIAL, ...catalogDefault, tint: catalogDefault.tint ?? catalogDefault.colorBasic ?? DEFAULT_MATERIAL.tint };
  const textures = new Map();
  const urls = new Set();
  for (const group of Object.values(textureEntries)) {
    for (const entry of group.values()) {
      for (const image of entry.images ?? []) if (image.url) urls.add(image.url);
    }
  }
  const rasters = new Map();
  let rasterPixels = 0;
  let rasterRevision = 0;
  const images = new Map();
  const sourcePixels = new WeakMap();
  let nextImageId = 0;
  let pairContext;
  let sceneContext;
  let densityStage;
  const stageYield = Symbol("defer raster rows");
  const stageFull = Symbol("preview raster budget reached");

  function clearRasters() {
    rasters.clear();
    rasterPixels = 0;
    rasterRevision++;
  }

  const ready = (async () => {
    const paths = [...urls];
    const batchSize = 4;
    for (let start = 0; start < paths.length; start += batchSize) {
      await Promise.all(paths.slice(start, start + batchSize).map(async (path) => {
        textures.set(path, await readTexture(path));
      }));
    }
    clearRasters();
  })();

  function imageRecord(source) {
    const cached = images.get(source);
    if (cached) {
      images.delete(source);
      images.set(source, cached);
      return cached;
    }
    const record = {
      id: ++nextImageId,
      image: null,
      promise: (async () => {
        if (typeof source !== "string" || !/^data:image\/(?:png|jpe?g|webp|gif|bmp|avif)(?:;|,)/i.test(source)) {
          throw new Error("Image decals require an embedded raster image.");
        }
        const image = new Image();
        image.src = source;
        try {
          await image.decode();
        } catch {
          throw new Error("An embedded decal image could not be decoded.");
        }
        return image;
      })(),
    };
    images.set(source, record);
    record.promise.then(image => {
      if (images.get(source) === record) {
        record.image = image;
        if (onInvalidate) queueMicrotask(onInvalidate);
      }
    }, () => { });
    return record;
  }

  function prepareImages(parts) {
    const active = embeddedSources(parts);
    const records = Array.from(active, imageRecord);
    for (const source of images.keys()) {
      if (images.size <= active.size + IMAGE_CACHE_SPARES) break;
      if (!active.has(source)) images.delete(source);
    }
    return records;
  }

  function rememberRaster(key, create, size) {
    if (densityStage) {
      densityStage.job?.uses.add(key);
      const cached = densityStage.rasters.get(key);
      if (cached) return cached;
      if (size) densityStage.admit(...size);
      return densityStage.keep(key, rasters.get(key) ?? create());
    }
    const cached = rasters.get(key);
    if (cached) {
      rasters.delete(key);
      rasters.set(key, cached);
      return cached;
    }
    return storeRaster(key, create());
  }

  function storeRaster(key, canvas) {
    const previous = rasters.get(key);
    if (previous) {
      rasterPixels -= previous.width * previous.height;
      rasters.delete(key);
    }
    const pixels = canvas.width * canvas.height;
    if (pixels > RASTER_CACHE_PIXELS) return canvas;
    while (rasters.size >= RASTER_CACHE_SIZE || rasterPixels + pixels > RASTER_CACHE_PIXELS) {
      const [id, previous] = rasters.entries().next().value;
      rasterPixels -= previous.width * previous.height;
      rasters.delete(id);
    }
    rasters.set(key, canvas);
    rasterPixels += pixels;
    return canvas;
  }

  function baseKey(tank, stations, density, fullResolution) {
    return JSON.stringify([stations, tank.material, mirrorMaterialFor(tank), tank.nominalWidth, tank.depthMultiplier, density, fullResolution]);
  }

  function partRaster(tank, stations, bounds, density, fullResolution, key = baseKey(tank, stations, density, fullResolution)) {
    const size = rasterSize(bounds, density, fullResolution);
    return rememberRasterWork(key, size, () => rasterWork(tank, stations, bounds, size, textureEntries, textures, defaults));
  }

  function rememberRasterWork(key, size, prepare) {
    return rememberRaster(key, () => {
      const work = prepare();
      if (densityStage?.job) {
        densityStage.job.work = { key, advance: work };
        throw stageYield;
      }
      return work(Infinity);
    }, size);
  }

  function withDensityStage(stage, draw) {
    const previous = densityStage;
    densityStage = stage;
    try {
      return draw();
    } finally {
      densityStage = previous;
    }
  }

  function createDensityPreview(fallbackDensity, targetDensity) {
    const jobs = new Map();
    const completed = new Map();
    const staged = new Map();
    let revision = rasterRevision;
    let pixels = 0;
    let scratch;
    const stage = {
      rasters: staged,
      job: null,
      admit(width, height) {
        if (pixels + width * height > RASTER_CACHE_PIXELS || staged.size >= RASTER_CACHE_SIZE) throw stageFull;
      },
      keep(key, canvas) {
        stage.admit(canvas.width, canvas.height);
        staged.set(key, canvas);
        pixels += canvas.width * canvas.height;
        return canvas;
      },
    };

    function refreshRevision() {
      if (revision === rasterRevision) return;
      revision = rasterRevision;
      jobs.clear();
      completed.clear();
      staged.clear();
      pixels = 0;
    }

    return {
      targetDensity,
      beginFrame() {
        refreshRevision();
        for (const job of jobs.values()) job.visible = false;
        for (const job of completed.values()) job.visible = false;
      },
      endFrame() {
        let retired = false;
        for (const active of [jobs, completed]) {
          for (const [key, job] of active) {
            if (!job.visible) {
              active.delete(key);
              retired = true;
            }
          }
        }
        if (retired) {
          const previousSize = staged.size;
          const keep = new Set();
          for (const job of jobs.values()) for (const key of job.uses) keep.add(key);
          for (const job of completed.values()) {
            if (job.ready) for (const key of job.uses) keep.add(key);
          }
          for (const [key, canvas] of staged) {
            if (!keep.has(key)) {
              pixels -= canvas.width * canvas.height;
              staged.delete(key);
            }
          }
          if (staged.size < previousSize) {
            for (const [key, job] of completed) {
              if (!job.ready) {
                completed.delete(key);
                job.uses.clear();
                jobs.set(key, job);
              }
            }
          }
        }
        return Boolean(jobs.size);
      },
      paint(context, part, options, artwork) {
        const { includeBody, decals } = artwork;
        // Raster identity excludes world pose so mirrored and translated parts can share work.
        const key = JSON.stringify([part.kind, part.profile ?? part.stations, part.vertices, part.material, mirrorMaterialFor(part),
          part.nominalWidth, part.depthMultiplier, part.bend, part.endCap, options.fairingsBehind,
          isFairingArtwork(part, options.fairingIds), includeBody, decalKey(decals)]);
        const exact = { ...options, densityPreview: undefined, density: targetDensity };
        const finished = completed.get(key);
        if (finished) finished.visible = true;
        if (finished?.ready) {
          withDensityStage(stage, () => drawPart(context, part, exact, artwork));
          return;
        }
        let job = finished ?? jobs.get(key);
        if (!job) jobs.set(key, job = { uses: new Set() });
        job.visible = true;
        job.paint = ctx => drawPart(ctx, part, exact, artwork);
        drawPart(context, part, { ...exact, density: fallbackDensity }, artwork);
      },
      advance(deadline) {
        refreshRevision();
        let changed = false;
        scratch ??= document.createElement("canvas");
        while (jobs.size && performance.now() < deadline) {
          const [key, job] = jobs.entries().next().value;
          try {
            if (job.work) {
              const canvas = job.work.advance(deadline);
              if (!canvas) break;
              if (!staged.has(job.work.key)) stage.keep(job.work.key, canvas);
              job.work = undefined;
              if (performance.now() >= deadline) break;
            }
            // A scratch draw may pause on a raster miss while Canvas state is saved.
            scratch.width = 1;
            scratch.height = 1;
            stage.job = job;
            withDensityStage(stage, () => job.paint(scratch.getContext("2d")));
            jobs.delete(key);
            job.ready = true;
            completed.set(key, job);
            changed = true;
          } catch (error) {
            if (error === stageYield) continue;
            if (error !== stageFull) throw error;
            job.work = undefined;
            job.ready = false;
            completed.set(key, job);
            jobs.delete(key);
          } finally {
            stage.job = null;
          }
        }
        return { pending: Boolean(jobs.size), changed };
      },
      promote() {
        if ([...completed.values()].some(job => !job.ready)) return false;
        for (const [key, canvas] of staged) storeRaster(key, canvas);
        return true;
      },
    };
  }

  function pixelsFor(canvas) {
    let data = sourcePixels.get(canvas);
    if (!data) {
      data = canvas.getContext("2d").getImageData(0, 0, canvas.width, canvas.height);
      sourcePixels.set(canvas, data);
    }
    return data;
  }

  function decalKey(decals) {
    return decals.length ? JSON.stringify(decals.map(decal => {
      if (decal.type !== "image") return decal;
      const record = images.get(decal.src);
      return { ...decal, src: [record?.id, Boolean(record?.image)] };
    })) : "";
  }

  function curvedRaster(tank, stations, straight, curved, angle, density, fullResolution, decals, includeBody) {
    const inputDensity = sourceDensity(straight, density, fullResolution);
    const bodyKey = baseKey(tank, stations, inputDensity, fullResolution);
    const crop = includeBody ? undefined : decalsBounds(decals);
    if (!includeBody && !crop) return null;
    const input = rasterArea(straight, rasterSize(straight, inputDensity, fullResolution), crop);
    if (!input) return null;
    const curvature = angle * Math.PI / 180 / (straight.maxY - straight.minY);
    const output = rasterArea(curved, rasterSize(curved, density, fullResolution),
      crop && bentBounds(tank, input.bounds, curvature));
    if (!output) return null;
    const decalsKey = decalKey(decals);
    const sourceKey = decalsKey ? JSON.stringify([includeBody ? "composite" : "decals", bodyKey, decalsKey]) : bodyKey;
    const key = JSON.stringify(["bend", sourceKey, angle, density, fullResolution]);
    const canvas = rememberRasterWork(key, output.size, () => {
      const body = includeBody ? partRaster(tank, stations, straight, inputDensity, fullResolution, bodyKey) : null;
      const buildSource = () => decalSurface(stations, input.bounds, input.size, decals, images, body);
      const source = !decals.length ? body : includeBody ? rememberRaster(sourceKey, buildSource, input.size) : buildSource();
      return warpRasterWork(pixelsFor(source), input, output, curvature, straight.minY);
    });
    return { canvas, bounds: output.bounds };
  }

  function drawPanel(context, panel, options, decals, includeBody) {
    const { scale, density, fullResolution } = options;
    const { vertices } = panel;
    const bounds = panelBounds(panel);
    if (!bounds || vertices.length < 3 || bounds.maxX <= bounds.minX || bounds.maxY <= bounds.minY) return;
    const width = bounds.maxX - bounds.minX;
    const stations = [{ y: bounds.minY, width }, { y: bounds.maxY, width }];
    const centered = profileBounds(stations);
    const inputDensity = sourceDensity(bounds, density, fullResolution);
    const size = rasterSize(centered, inputDensity, fullResolution);
    const bodyKey = baseKey(panel, stations, inputDensity, fullResolution);
    const geometryKey = JSON.stringify(vertices.map(({ x, y, feather }) => [x, y, feather ?? 0]));
    const edges = featherEdges(vertices);
    const region = rasterArea(bounds, size, !includeBody && edges.length ? decalsBounds(decals) : undefined);
    if (!region) return;
    const body = () => partRaster(panel, stations, centered, inputDensity, fullResolution, bodyKey);
    const composite = () => {
      const maskSize = edges.length ? featherSize(bounds, size, edges) : null;
      const mask = maskSize ? rememberRasterWork(JSON.stringify(["panel-mask", geometryKey, maskSize]), maskSize,
        () => featherMaskWork(bounds, maskSize, edges)) : null;
      return panelSurface(region, decals, images, includeBody ? body() : null, mask, size);
    };
    context.save();
    transformToPart(context, panel, options);
    if (options.fairingsBehind && isFairingArtwork(panel, options.fairingIds)) context.filter = "grayscale(1) brightness(.32)";
    clipPanel(context, panel, scale);
    if (!includeBody && !edges.length) {
      context.scale(scale, -scale);
      for (const decal of decals) paintDecal(context, decal, images.get(decal.src)?.image);
    } else {
      const raster = decals.length || edges.length ? rememberRaster(
        JSON.stringify(["panel", bodyKey, geometryKey, includeBody, decalKey(decals)]), composite, region.size) : body();
      drawRaster(context, raster, region.bounds, scale);
    }
    context.restore();
  }

  function drawPipeTip(context, tank, cap, stations, straight, density, fullResolution, scale) {
    const root = stations[0];
    const radius = root.width / 2;
    const inputDensity = sourceDensity(straight, density, fullResolution);
    const overlap = Math.min(radius * .25, 1.25 / inputDensity);
    const bounds = { minX: -radius, maxX: radius, minY: root.y - radius, maxY: root.y + overlap };
    const bodyKey = baseKey(tank, stations, inputDensity, fullResolution);
    const key = JSON.stringify(["pipe-tip", bodyKey]);
    const tip = rememberRaster(key, () => {
      const body = partRaster(tank, stations, straight, inputDensity, fullResolution, bodyKey);
      return rasterizePipeTip(body, stations, straight, bounds, overlap, inputDensity);
    });
    if (!cap) {
      drawRaster(context, tip, bounds, scale);
      return;
    }
    context.save();
    context.beginPath();
    context.arc(cap.x * scale, -cap.y * scale, cap.radius * SOCKET_INSET * scale, 0, 2 * Math.PI);
    context.clip();
    drawRaster(context, tip, bounds, scale);
    context.restore();
  }

  function drawFairingInside(context, stations, bounds, { scale, density, fullResolution }) {
    const interior = stations.map(({ y, width }) => ({ y, width }));
    const back = partRaster(FAIRING_INSIDE, interior, bounds, density, fullResolution);
    drawRaster(context, back, bounds, scale);

    const swatch = partRaster(FAIRING_EDGE, FAIRING_EDGE_SWATCH, profileBounds(FAIRING_EDGE_SWATCH), 1, false);
    context.save();
    context.beginPath();
    addFairingEdgePath(context, stations, -1, scale);
    addFairingEdgePath(context, stations, 1, scale);
    context.clip();
    drawRaster(context, swatch, bounds, scale);
    context.restore();
  }

  function renderOptions(options) {
    return { ...options, density: Math.max(1, finite(options.rasterDensity, PREVIEW_DENSITY)),
      fullResolution: options.export === true };
  }

  function drawPart(context, tank, options, { includeBody = true, decals = tank?.decals ?? [] } = {}) {
    if (!includeBody && !decals.length) return;
    if (options.visiblePart && !options.visiblePart(tank)) return;
    if (options.densityPreview && !options.fullResolution) {
      options.densityPreview.paint(context, tank, options, { includeBody, decals });
      return;
    }
    if (tank?.kind === "panel") {
      drawPanel(context, tank, options, decals, includeBody);
      return;
    }
    const { scale, density, fullResolution } = options;
    const stations = stationsFor(tank);
    const straight = profileBounds(stations);
    if (stations.length < 2 || straight.maxX <= straight.minX) return;
    const angle = pipeBend(tank);
    const insideFairing = options.fairingsBehind && isFairingArtwork(tank, options.fairingIds);
    context.save();
    transformToPart(context, tank, options);
    if (insideFairing && (angle || tank.kind === "pipe")) context.filter = "grayscale(1) brightness(.32)";
    if (includeBody) {
      const cap = pipeEndCap(tank);
      if (cap) drawEndCap(context, cap, scale, shadowFlipped(tank.material, stations[0].material, mirrorMaterialFor(tank)));
      if (cap || barePipeTip(tank)) drawPipeTip(context, tank, cap, stations, straight, density, fullResolution, scale);
    }
    if (angle) {
      const bounds = outlineBounds(partHull(tank));
      const raster = curvedRaster(tank, stations, straight, bounds, angle, density, fullResolution, decals, includeBody);
      if (raster) drawRaster(context, raster.canvas, raster.bounds, scale);
    } else {
      if (includeBody) {
        if (insideFairing && tank.kind !== "pipe") {
          drawFairingInside(context, stations, straight, options);
        } else {
          const body = partRaster(tank, stations, straight, density, fullResolution);
          drawRaster(context, body, straight, scale);
        }
      }
      drawDecals(context, decals, stations, scale, images);
    }
    context.restore();
  }

  function paintMirroredDecals(part, reflection, options, sameProfile, paint) {
    const bend = pipeBend(part);
    const padding = 2 / options.scale + 2 / options.density;
    let sources = [], mirrors = [], mirrorBounds = [];
    const flush = () => {
      if (sources.length) paint(part, sources);
      if (mirrors.length) paint(reflection, mirrors);
      sources = [];
      mirrors = [];
      mirrorBounds = [];
    };
    for (const decal of part.decals) {
      const bounds = decalBounds(decal);
      if (!bounds) continue;
      if (!(sameProfile && onAxisEllipse(decal))) {
        const projected = decalProjection(part, bounds, bend);
        const padded = projected && expandedBounds(projected, padding);
        // Batch each side only while moving earlier reflected decals behind this one cannot change any pixels.
        if (mirrorBounds.some(previous => boundsOverlap(previous, padded))) flush();
        sources.push(decal);
      }
      mirrors.push(decal);
      const projected = decalProjection(reflection, bounds, bend);
      if (projected) mirrorBounds.push(expandedBounds(projected, padding));
    }
    flush();
  }

  function drawMirrorPair(context, part, reflection, bounds, options) {
    const sameProfile = sameMirroredProfile(part, reflection);
    const paint = (target, preserveAlpha) => {
      // Linked decals share a layer, so neither body can cover the other's artwork.
      drawPart(target, part, options, { decals: [] });
      drawPart(target, reflection, options, { decals: [] });
      if (preserveAlpha) target.globalCompositeOperation = "source-atop";
      paintMirroredDecals(part, reflection, options, sameProfile, (instance, decals) =>
        drawPart(target, instance, options, { includeBody: false, decals }));
    };
    if (!hasFeather(part)) {
      paint(context, false);
      return;
    }

    // Isolate the pair so its decals can color the feathered surface without filling in its transparency.
    const region = pixelRegion(context, bounds, options);
    if (!region) return;
    const { left, top, width, height, matrix } = region;
    pairContext ??= document.createElement("canvas").getContext("2d", { willReadFrequently: true });
    resetLayer(pairContext, width, height, matrix);
    pairContext.save();
    if (sameProfile) {
      paint(pairContext, true);
    } else {
      // Keep each panel's ordinary composite anywhere its mirror does not meet it.
      drawPart(pairContext, part, options);
      drawPart(pairContext, reflection, options);
      sceneContext ??= document.createElement("canvas").getContext("2d", { willReadFrequently: true });
      resetLayer(sceneContext, width, height, matrix);
      sceneContext.save();
      paint(sceneContext, true);
      sceneContext.restore();
      for (const panel of [part, reflection]) {
        transformToPart(pairContext, panel, options);
        clipPanel(pairContext, panel, options.scale);
        pairContext.setTransform(matrix);
      }
      pairContext.resetTransform();
      // Apply complementary coverage at the antialiased intersection boundary.
      pairContext.globalCompositeOperation = "destination-out";
      pairContext.fillStyle = "#000000";
      pairContext.fillRect(0, 0, width, height);
      pairContext.globalCompositeOperation = "lighter";
      pairContext.drawImage(sceneContext.canvas, 0, 0);
    }
    pairContext.restore();
    context.save();
    context.resetTransform();
    context.drawImage(pairContext.canvas, left, top);
    context.restore();
  }

  function drawFeatheredDecals(context, part, decals, options) {
    const artworkBounds = decalsBounds(decals);
    if (!artworkBounds) return;
    const panel = options.boundsFor(part);
    const marks = expandedBounds(decalProjection(part, artworkBounds, 0), 2 / options.density + 2 / options.scale);
    if (!boundsOverlap(panel, marks)) return;
    const region = pixelRegion(context, {
      minX: Math.max(panel.minX, marks.minX), maxX: Math.min(panel.maxX, marks.maxX),
      minY: Math.max(panel.minY, marks.minY), maxY: Math.min(panel.maxY, marks.maxY),
    }, options);
    if (!region) return;
    const { left, top, width, height, matrix } = region;
    pairContext ??= document.createElement("canvas").getContext("2d", { willReadFrequently: true });
    resetLayer(pairContext, width, height, matrix);
    drawPart(pairContext, part, options, { includeBody: false, decals });
    const overlay = pairContext.getImageData(0, 0, width, height).data;
    const artwork = context.getImageData(left, top, width, height);
    const pixels = artwork.data;
    for (let offset = 0; offset < overlay.length; offset += 4) {
      const inkAlpha = overlay[offset + 3];
      if (!inkAlpha) continue;
      const bodyAlpha = pixels[offset + 3];
      // The decal already carries the edge matte. Blend against the visible coverage once
      // so feathering keeps the same transparency and pigment as ordinary panel artwork.
      const amount = bodyAlpha ? Math.min(1, inkAlpha / bodyAlpha) : 1;
      for (let channel = 0; channel < 3; channel++) {
        const index = offset + channel;
        pixels[index] = lerp(pixels[index], overlay[index], amount);
      }
      if (!bodyAlpha) pixels[offset + 3] = inkAlpha;
    }
    context.putImageData(artwork, left, top);
  }

  function drawWithDecalsOnTop(context, parts, options) {
    const isolated = isolatedFeatheredIds(parts, options.boundsFor);
    if (isolated.size) {
      drawPartStack(context, parts.filter(part => isolated.has(part.id)), options);
      parts = parts.filter(part => !isolated.has(part.id));
    }
    const preserveAlpha = parts.some(part => part.decals?.length && hasFeather(part));
    let layer = context;
    if (preserveAlpha) {
      // Keep the editor grid and any reference image out of the artwork's alpha channel.
      sceneContext ??= document.createElement("canvas").getContext("2d", { willReadFrequently: true });
      layer = sceneContext;
      const { width, height } = context.canvas;
      resetLayer(layer, width, height, context.getTransform());
    }

    for (const part of parts) drawPart(layer, part, options, { decals: [] });
    const paint = (part, decals) => {
      if (hasFeather(part)) drawFeatheredDecals(layer, part, decals, options);
      else drawPart(layer, part, options, { includeBody: false, decals });
    };
    for (let index = 0; index < parts.length; index++) {
      const part = parts[index];
      const reflection = parts[index + 1];
      if (isLinkedReflection(part, reflection) &&
          boundsOverlap(options.boundsFor(part), options.boundsFor(reflection))) {
        if (!options.visiblePart || options.visiblePart(part) || options.visiblePart(reflection)) {
          paintMirroredDecals(part, reflection, options, sameMirroredProfile(part, reflection), paint);
        }
        index++;
      } else if (part.decals?.length) paint(part, part.decals);
    }
    if (preserveAlpha) {
      context.save();
      context.resetTransform();
      context.drawImage(layer.canvas, 0, 0);
      context.restore();
    }
  }

  function drawPartStack(context, parts, options) {
    for (let index = 0; index < parts.length; index++) {
      const part = parts[index], reflection = parts[index + 1];
      const overlap = isLinkedReflection(part, reflection) &&
        overlappingBounds(options.boundsFor(part), options.boundsFor(reflection));
      if (!overlap) {
        drawPart(context, part, options);
        continue;
      }
      if (!options.visiblePart || options.visiblePart(part) || options.visiblePart(reflection)) {
        drawMirrorPair(context, part, reflection, overlap, options);
      }
      index++;
    }
  }

  return {
    ready,
    async readyFor(projectOrTank) {
      await Promise.all([ready, ...prepareImages(partList(projectOrTank)).map(record => record.promise)]);
    },
    clear() {
      clearRasters();
      images.clear();
    },
    partBounds,
    bounds: sceneBounds,
    createDensityPreview,
    drawPartDecal(context, tank, decal, options) {
      if (!(options.scale > 0)) return;
      if (decal.type === "image") imageRecord(decal.src);
      drawPart(context, tank, renderOptions(options), { includeBody: false, decals: [decal] });
    },
    draw(context, projectOrTank, options) {
      if (!(options.scale > 0)) return;
      const settings = renderOptions(options);
      if (Array.isArray(projectOrTank?.parts)) settings.fairingIds = markedFairingIds(projectOrTank);
      const parts = partList(projectOrTank, settings);
      prepareImages(parts);
      // Gestures mutate part geometry in place, so these bounds only live for one draw.
      const bounds = new Map();
      settings.boundsFor = part => {
        if (!bounds.has(part)) bounds.set(part, sceneBounds(part));
        return bounds.get(part);
      };
      if (options.viewportBounds) {
        const clip = expandedBounds(options.viewportBounds, 4 / settings.scale);
        settings.visiblePart = part => boundsOverlap(settings.boundsFor(part), clip);
      }
      if (projectOrTank?.decalsOnTop === false) {
        drawPartStack(context, parts, settings);
        return;
      }
      // A fairing covers artwork below it, including decals on the enclosed payload.
      let start = 0;
      while (start < parts.length) {
      const cover = isFairingArtwork(parts[start], settings.fairingIds);
        let end = start + 1;
      while (end < parts.length && isFairingArtwork(parts[end], settings.fairingIds) === cover) end++;
        const layer = start === 0 && end === parts.length ? parts : parts.slice(start, end);
        if (!cover && hasDecalsCoveredByOtherParts(layer, settings.boundsFor)) drawWithDecalsOnTop(context, layer, settings);
        else drawPartStack(context, layer, settings);
        start = end;
      }
    },
  };
}
