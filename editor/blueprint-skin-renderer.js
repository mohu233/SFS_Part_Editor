import { createRenderer } from "./renderer.js";

const MAX_DENSITY = 96;
const MAX_LAYER_RESOLUTION = 960;
const IDENTITY = [1, 0, 0, 1, 0, 0];

function indexAssets(assets) {
  return new Map(assets.filter(asset => asset.images?.some(image => image.url)).map(asset => [asset.id, asset]));
}

function nativeClip(profile, intervals) {
  if (!Array.isArray(intervals) || intervals.length !== profile.length ||
      intervals.some(pair => !Array.isArray(pair) || pair.length !== 2 || !pair.every(Number.isFinite) ||
        pair[0] < 0 || pair[1] > 1 || pair[0] > pair[1])) return null;
  const path = new Path2D();
  for (const [index, point] of profile.entries()) {
    const x = (intervals[index][0] - .5) * point.width;
    if (index === 0) path.moveTo(x, -point.y);
    else path.lineTo(x, -point.y);
  }
  for (let index = profile.length - 1; index >= 0; index--) {
    const point = profile[index];
    path.lineTo((intervals[index][1] - .5) * point.width, -point.y);
  }
  path.closePath();
  return path;
}

function prepare(layer, { colors, shapes, shadows }) {
  const { profile, material, transform = IDENTITY } = layer ?? {};
  if (!Array.isArray(transform) || transform.length !== 6 || !transform.every(Number.isFinite)) return null;
  const [a, b, c, d, x, y] = transform;
  if (a * d === b * c) return null;
  // Game metadata uses +Y up. The canvas maps both local coordinate systems to +Y down.
  const matrix = [a, -b, -c, d, x, -y];
  if (layer?.polygon) {
    const { polygon, fill } = layer;
    if (!Array.isArray(polygon) || polygon.length < 3 || !/^#[0-9a-f]{6}([0-9a-f]{2})?$/i.test(fill) ||
        polygon.some(p => !Array.isArray(p) || p.length !== 2 || !p.every(Number.isFinite))) return null;
    const path = new Path2D();
    polygon.forEach(([px, py], index) => {
      if (index === 0) path.moveTo(px, -py);
      else path.lineTo(px, -py);
    });
    path.closePath();
    return { path, fill, matrix };
  }
  if (!Array.isArray(profile) || profile.length < 2 || !material) return null;
  const shape = shapes.get(material.shape);
  const shadow = !material.shadow || material.shadow === "auto" ? shape?.shadow : material.shadow;
  // Missing original layers use the stock preview rather than substituting a different skin.
  if (!colors.has(material.color) || !shape || !shadows.has(shadow)) return null;

  let minY = Infinity, maxY = -Infinity, width = 0;
  for (const point of profile) {
    if (!Number.isFinite(point?.y) || !Number.isFinite(point?.width) || point.width < 0) return null;
    minY = Math.min(minY, point.y);
    maxY = Math.max(maxY, point.y);
    width = Math.max(width, point.width);
  }
  if (maxY <= minY || !width) return null;
  const clip = layer.clip ? nativeClip(profile, layer.clip) : null;
  if (layer.clip && !clip) return null;
  const rasterDensity = Math.min(MAX_DENSITY, MAX_LAYER_RESOLUTION / Math.max(maxY - minY, width));
  const part = { profile, material: { ...material, shadow }, depthMultiplier: layer.depthMultiplier, nominalWidth: layer.nominalWidth };
  const opacity = Number.isFinite(layer.opacity) ? Math.max(0, Math.min(1, layer.opacity)) : 1;
  return { part, clip, matrix, opacity, settings: { originX: 0, originY: 0, scale: 1, rasterDensity } };
}

export function createBlueprintSkinRenderer(catalog, onInvalidate) {
  let renderer;
  let ready = false;
  const prepared = new WeakMap();
  const textures = Object.fromEntries(["colors", "shapes", "shadows"].map(key => [key, indexAssets(catalog[key] ?? [])]));

  function layersFor(skin) {
    if (!Array.isArray(skin?.layers) || !skin.layers.length) return null;
    if (!prepared.has(skin)) {
      const layers = skin.layers.map(layer => prepare(layer, textures));
      prepared.set(skin, layers.every(Boolean) ? layers : null);
    }
    return prepared.get(skin);
  }

  function draw(context, skin) {
    const layers = layersFor(skin);
    if (!layers) return false;
    if (!renderer) {
      renderer = createRenderer(catalog);
      renderer.ready.then(() => {
        ready = true;
        onInvalidate?.();
      }, () => {});
    }
    if (!ready) return false;
    for (const { part, clip, matrix, settings, path, fill, opacity = 1 } of layers) {
      context.save();
      context.transform(...matrix);
      context.globalAlpha *= opacity;
      if (path) {
        context.fillStyle = fill;
        context.fill(path);
      } else {
        if (clip) context.clip(clip);
        renderer.draw(context, part, settings);
      }
      context.restore();
    }
    return true;
  }

  return { draw, canRender: skin => Boolean(layersFor(skin) && (!skin.foreground || layersFor(skin.foreground))) };
}
