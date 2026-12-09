import { stockSeparatorIds } from "./blueprint-interstages.js";
import { blueprintPartTransform } from "./blueprint-model.js";

const ringHeight = .5;
const fairingRimAllowance = .4;
const separatorInteriorTint = [1, 1, 1, 167 / 255];
const separatorPanelFaces = [
  { polygon: [[-.225, .075], [.225, .075], [.225, .425], [-.225, .425]], fill: "#dbdbdb" },
  { polygon: [[-.3, 0], [-.225, .075], [-.225, .425], [-.3, .5]], fill: "#f5f5f5" },
  { polygon: [[.225, .075], [.3, 0], [.3, .5], [.225, .425]], fill: "#acacac" },
  { polygon: [[-.225, .425], [.225, .425], [.3, .5], [-.3, .5]], fill: "#e9e9e9" },
  { polygon: [[-.3, 0], [.3, 0], [.225, .075], [-.225, .075]], fill: "#b8b8b8" },
];
const separatorArrow = { polygon: [[-.15, .15], [.15, .15], [0, .35]], fill: "#b8b8b8" };

function appendSeparatorPanel(layers, part, height, interior) {
  // Keep the bevel lit from the upper left as the part rotates or mirrors.
  const { rotation, scaleX, scaleY } = blueprintPartTransform(part);
  const radians = rotation * Math.PI / 180;
  const c = Math.cos(radians), s = Math.sin(radians);
  const faceX = (c - s) * scaleX > 0 ? 1 : -1;
  const faceY = (c + s) * scaleY < 0 ? -1 : 1;
  const raised = height > .7 ? height : 0;
  const transform = [faceX, 0, 0, faceY, 0, raised + .25 * (1 - faceY)];
  for (const face of separatorPanelFaces) {
    layers.push({ ...face, foreground: true, transform, fill: interior && height > 1 ? face.fill + "a6" : face.fill });
  }
  layers.push({ ...separatorArrow, foreground: true, transform: [1, 0, 0, 1, 0, raised] });
}

function positive(value, fallback) {
  return Number.isFinite(value) && value > 0 ? value : fallback;
}

function dimensions(part, entry) {
  return { ...entry?.defaults?.N, ...part.N };
}

function separatorDimensions(part, entry, interstage) {
  const values = dimensions(part, entry);
  if (!(Number.isFinite(values.width) && values.width > 0)) return null;
  const height = positive(interstage?.height ?? values.height, 0);
  if (height > 0 && part.n === "Separator New" && part.B?.truss_interstage === true) return null;
  return {
    width: values.width,
    widthB: positive(interstage?.widthB ?? values.width_b, values.width),
    height,
  };
}

export function nativeStackSize(part, entry, interstage) {
  if (stockSeparatorIds.has(part.n)) {
    const size = separatorDimensions(part, entry, interstage);
    if (!size) return null;
    return { width: size.height ? Math.max(size.width, size.widthB) : size.width, height: ringHeight + size.height };
  }
  const values = dimensions(part, entry);
  if (part.n === "Fairing") {
    const width = Math.max(positive(values.width_a, 0), positive(values.width_b, 0));
    const height = positive(values.height, 0);
    if (width && height) return { width: width + fairingRimAllowance, height };
  } else if (part.n === "Heat Shield" || part.n === "Heat Shield Hollow") {
    const width = positive(values.width, 0);
    if (width) return { width, height: .11 * width + .03 };
  }
  return null;
}

export function adaptNativeSeparator(part, entry, meshes, { interior, interstage, drawPanel }) {
  if (!stockSeparatorIds.has(part.n) || !meshes?.length) return meshes;
  const size = separatorDimensions(part, entry, interstage);
  const ring = meshes.find(mesh => mesh.shape === "Interstage Full");
  if (!size || !ring?.stations?.length) return meshes;
  const { width, widthB, height } = size;
  const ringChanged = ring.stations.some(station => station.width !== width);
  const body = meshes.find(mesh => mesh.shape === "Interstage");
  if (!height && !ringChanged && !body) return meshes;

  const layers = meshes.filter(mesh => mesh !== body).map(mesh => mesh === ring && ringChanged
    ? { ...ring, stations: ring.stations.map(station => ({ ...station, width })) }
    : mesh);
  if (height > 0) {
    // The craft's stock ring ends at y=.5. Its adaptive sleeve starts there.
    layers.push({
      ...body,
      color: "Color_White",
      shape: "Interstage",
      shadow: "Smooth",
      tint: interior && height > 1 ? separatorInteriorTint : "#ffffff",
      transform: [1, 0, 0, 1, 0, ringHeight],
      stations: [{ y: 0, width }, { y: height, width: widthB }],
      depthMultiplier: 1,
      sort: 3.1,
      foreground: true,
    });
    if (drawPanel) appendSeparatorPanel(layers, part, height, interior);
  }
  return layers;
}

export function adaptNativeFairing(part, entry, meshes) {
  if (part.n !== "Fairing" || !meshes?.length) return meshes;
  const nominal = entry?.defaults?.N;
  if (!nominal?.height || !nominal.width_a || !nominal.width_b) return meshes;
  const values = dimensions(part, entry);
  const lowerWidth = positive(values.width_a, nominal.width_a);
  const upperWidth = positive(values.width_b, nominal.width_b);
  const height = positive(values.height, nominal.height);
  const hideSupports = part.B?.occupied_a === true || height <= .3;
  const geometryChanged = lowerWidth !== nominal.width_a || upperWidth !== nominal.width_b || height !== nominal.height;
  if (!geometryChanged && !hideSupports) return meshes;

  const layers = hideSupports ? meshes.filter(mesh => mesh.role !== "support") : meshes;
  if (!geometryChanged) return layers;
  const lowerChange = (lowerWidth - nominal.width_a) / 2;
  const upperChange = (upperWidth - nominal.width_b) / 2;
  return layers.map(mesh => {
    if (mesh.polygon && mesh.role === "support") {
      // The stock support stays fixed within the first .3 m, referenced to the bottom width.
      return { ...mesh, polygon: mesh.polygon.map(([x, y]) => [x + Math.sign(x) * lowerChange, y]) };
    }
    if (mesh.polygon && mesh.role === "rim") {
      return { ...mesh, polygon: mesh.polygon.map(([x, y]) => {
        const position = Math.max(0, Math.min(1, y / nominal.height));
        const shift = lowerChange + position * (upperChange - lowerChange);
        return [x + Math.sign(x) * shift, y + position * (height - nominal.height)];
      }) };
    }
    if (mesh.stations?.length === 2 && mesh.role !== "support" && mesh.role !== "rim") {
      return { ...mesh, stations: [
        { ...mesh.stations[0], y: 0, width: lowerWidth + fairingRimAllowance },
        { ...mesh.stations[1], y: height, width: upperWidth + fairingRimAllowance },
      ] };
    }
    return mesh;
  });
}
