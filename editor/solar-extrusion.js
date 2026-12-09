const MAX_SEGMENTS = 32;
const ALPHA_CUTOFF = 128;
const PIXEL_TOLERANCE = 1.25;
const cachedEdges = new WeakMap();

function silhouetteRuns(pixels, width, height, side) {
  const runs = [];
  let previous;
  let run;
  for (let row = height - 1; row >= 0; row--) {
    const rowStart = row * width * 4;
    const opaque = x => pixels[rowStart + 4 * x + 3] >= ALPHA_CUTOFF;
    const inRow = x => x >= 0 && x < width;
    let edge = side === -1 ? 0 : width - 1;
    while (inRow(edge) && !opaque(edge)) edge -= side;
    if (!inRow(edge)) {
      previous = undefined;
      continue;
    }

    let inner = edge;
    while (inRow(inner - side) && opaque(inner - side)) inner -= side;
    const left = Math.min(edge, inner), right = Math.max(edge, inner);
    // An empty row or a switch to an unrelated alpha island starts a separate face.
    if (!previous || left > previous.right + 1 || right < previous.left - 1) {
      run = [];
      runs.push(run);
    }
    previous = { left, right };
    const sample = rowStart + 4 * (edge === inner ? edge : edge - side);
    run.push({ x: edge + Number(side === 1), y: height - row - .5, sample });
  }
  return runs;
}

function fitSegment(points, start, end) {
  const a = points[start], b = points[end];
  const dx = b.x - a.x, dy = b.y - a.y;
  const length = Math.hypot(dx, dy);
  let index = start, error = 0;
  for (let i = start + 1; i < end; i++) {
    const p = points[i];
    const distance = Math.abs(dx * (p.y - a.y) - dy * (p.x - a.x)) / length;
    if (distance > error) {
      index = i;
      error = distance;
    }
  }
  return { points, start, end, index, error };
}

function reduceRuns(runs) {
  if (runs.length > MAX_SEGMENTS) {
    runs = [...runs].sort((a, b) => b.length - a.length).slice(0, MAX_SEGMENTS)
      .sort((a, b) => a[0].y - b[0].y);
  }
  const segments = runs.map(points => {
    if (points.length === 1) points.push({ ...points[0] });
    points[0].y -= .5;
    points.at(-1).y += .5;
    return fitSegment(points, 0, points.length - 1);
  });
  while (segments.length < MAX_SEGMENTS) {
    let largest = -1;
    let error = PIXEL_TOLERANCE;
    for (const [index, segment] of segments.entries()) {
      if (segment.error > error) {
        largest = index;
        error = segment.error;
      }
    }
    if (largest < 0) break;
    const { points, start, end, index } = segments[largest];
    segments.splice(largest, 1, fitSegment(points, start, index), fitSegment(points, index, end));
  }
  return segments;
}

function alignArtwork(canvas, bounds, angle) {
  if (!angle) return { canvas, bounds, toWorld: (x, y) => [x, y] };
  const radians = angle * Math.PI / 180;
  const cos = Math.cos(radians), sin = Math.sin(radians);
  const projectedWidth = Math.abs(canvas.width * cos) + Math.abs(canvas.height * sin);
  const projectedHeight = Math.abs(canvas.width * sin) + Math.abs(canvas.height * cos);
  const scale = Math.min(1, Math.sqrt(4_000_000 / (projectedWidth * projectedHeight)));
  const width = Math.ceil(projectedWidth * scale), height = Math.ceil(projectedHeight * scale);
  const centerX = (bounds.minX + bounds.maxX) / 2, centerY = (bounds.minY + bounds.maxY) / 2;
  const density = canvas.width * scale / (bounds.maxX - bounds.minX);
  const aligned = canvas.ownerDocument.createElement("canvas");
  aligned.width = width;
  aligned.height = height;
  const context = aligned.getContext("2d");
  context.translate(width / 2, height / 2);
  context.rotate(radians);
  context.scale(scale, scale);
  context.drawImage(canvas, -canvas.width / 2, -canvas.height / 2);
  return { canvas: aligned,
    bounds: { minX: -width / (2 * density), minY: -height / (2 * density),
      maxX: width / (2 * density), maxY: height / (2 * density) },
    toWorld: (x, y) => [centerX + x * cos - y * sin, centerY + x * sin + y * cos],
  };
}

export function extrusionEdges(plate, side = -1, angle = 0) {
  const canvas = plate?.canvas, bounds = plate?.bounds;
  if (!canvas || !bounds || (side !== -1 && side !== 1)) return [];
  const { width, height } = canvas;
  const { minX, minY, maxX, maxY } = bounds;
  if (!width || !height || ![minX, minY, maxX, maxY].every(Number.isFinite) || maxX <= minX || maxY <= minY) return [];

  const key = [width, height, minX, minY, maxX, maxY].join();
  let cache = cachedEdges.get(canvas);
  if (cache?.key !== key) {
    cache = { key, sides: new Map() };
    cachedEdges.set(canvas, cache);
  }
  const sideKey = [side, angle % 360].join();
  if (cache.sides.has(sideKey)) return cache.sides.get(sideKey);

  let pixels, aligned;
  try {
    aligned = alignArtwork(canvas, bounds, angle % 360);
    pixels = aligned.canvas.getContext("2d")?.getImageData(0, 0, aligned.canvas.width, aligned.canvas.height).data;
  } catch {
    return [];
  }
  if (!pixels) return [];

  const raster = aligned.canvas;
  const origin = aligned.bounds;
  const scaleX = (origin.maxX - origin.minX) / raster.width, scaleY = (origin.maxY - origin.minY) / raster.height;
  const toWorld = ({ x, y }) => aligned.toWorld(origin.minX + x * scaleX, origin.minY + y * scaleY);
  const edges = reduceRuns(silhouetteRuns(pixels, raster.width, raster.height, side)).map(({ points, start, end }) => {
    const a = points[start], b = points[end];
    const [x0, y0] = toWorld(a), [x1, y1] = toWorld(b);
    const color = points[Math.round((start + end) / 2)].sample;
    const channels = [pixels[color], pixels[color + 1], pixels[color + 2]];
    return {
      x0, y0, x1, y1,
      color: `rgb(${channels.map(channel => Math.round(channel * .78)).join(",")})`,
    };
  });
  cache.sides.set(sideKey, edges);
  return edges;
}
