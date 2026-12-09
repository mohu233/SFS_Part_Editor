import { adaptNativeSeparator, adaptNativeFairing } from "./blueprint-native-stack.js";

const $ = id => document.getElementById(id);
const kinds = ["color", "shape"];

function textureValue(part, slot) {
  const value = part.T?.[slot.key];
  if ((value === "_" || value === "") && (slot.reset === "_" || slot.reset === "")) return slot.reset;
  return typeof value === "string" ? value : slot.reset;
}

export function createBlueprintSkinPanel({ apply }) {
  const panel = $("bp-skin-panel"), reset = $("bp-skin-reset");
  const controls = Object.fromEntries(kinds.map(kind => [kind, {
    row: $("bp-skin-" + kind + "-row"),
    select: $("bp-skin-" + kind),
    image: $("bp-skin-" + kind + "-swatch"),
  }]));
  const shadowRow = $("bp-skin-shadow-row"), shadow = $("bp-skin-shadow");
  const note = $("bp-skin-preview-note");
  let active = null;

  for (const kind of kinds) {
    const { select } = controls[kind];
    select.onchange = () => {
      const slot = active?.slots[kind];
      if (slot) apply({ [slot.key]: select.value });
    };
  }
  reset.onclick = () => {
    if (!active) return;
    const values = Object.fromEntries(Object.values(active.slots)
      .filter(slot => slot.changed).map(slot => [slot.key, slot.reset]));
    if (Object.keys(values).length) apply(values);
  };

  function render(state) {
    active = state;
    panel.hidden = !state;
    if (!state) return;
    reset.disabled = !Object.values(state.slots).some(slot => slot.changed);
    for (const kind of kinds) {
      const slot = state.slots[kind];
      const { row, select, image } = controls[kind];
      row.hidden = !slot;
      if (!slot) continue;
      const options = [new Option(slot.default ? "默认 · " + slot.default : "默认", slot.reset),
        ...slot.choices.map(texture => new Option((texture.label || texture.id) + (texture.redstone ? " · 扩展" : ""), texture.id))];
      if (slot.changed && !slot.choices.some(texture => texture.id === slot.value)) {
        options.push(new Option("存档贴图 · " + slot.value, slot.value));
      }
      select.replaceChildren(...options);
      select.value = slot.value;
      image.hidden = !slot.swatch;
      if (slot.swatch && image.getAttribute("src") !== slot.swatch) image.src = slot.swatch;
    }
    shadowRow.hidden = !state.slots.shape;
    shadow.value = state.shadow ? "跟随形状 · " + state.shadow : "跟随形状";
    note.hidden = !state.note;
    note.textContent = state.note ?? "";
  }

  return { render };
}

export function createBlueprintSkinSource(metadata, catalog) {
  const assets = {
    color: new Map(catalog.colors.map(item => [item.id, item])),
    shape: new Map(catalog.shapes.map(item => [item.id, item])),
    shadow: new Map(catalog.shadows.map(item => [item.id, item])),
  };
  const textures = {
    color: new Map(metadata.colors.map(item => [item.id, item])),
    shape: new Map(metadata.shapes.map(item => [item.id, item])),
  };
  const choicesByPart = new Map();

  function getSlots(part, entry) {
    if (!part || !entry || (part.T != null && (typeof part.T !== "object" || Array.isArray(part.T)))) return null;
    const skin = Object.hasOwn(metadata.parts, part.n) ? metadata.parts[part.n] : null;
    if (!skin) return null;
    let choices = choicesByPart.get(part.n);
    if (!choices) {
      choices = Object.fromEntries(Object.entries(skin.slots).map(([kind, slot]) => [kind,
        [...textures[kind].values()].filter(item => item.id !== slot.reset && item.tags?.includes(slot.tag ?? skin.tag))]));
      choicesByPart.set(part.n, choices);
    }
    return Object.fromEntries(Object.entries(skin.slots).map(([kind, slot]) => {
      const value = textureValue(part, slot);
      const id = value === slot.reset ? slot.default : value;
      const swatch = assets[kind].get(id)?.images?.[0]?.url;
      return [kind, { ...slot, value, id, changed: value !== slot.reset, swatch, choices: choices[kind] }];
    }));
  }

  function inspector(part, entry) {
    const slots = getSlots(part, entry);
    if (!slots) return null;
    const shape = slots.shape?.id;
    return { slots, shadow: textures.shape.get(shape)?.shadow ?? assets.shape.get(shape)?.shadow };
  }

  function preview(part, entry, appearance = inspector(part, entry), options = {}) {
    if (!part || !entry || !Object.hasOwn(metadata.parts, part.n)) return undefined;
    const skin = metadata.parts[part.n];
    const slots = appearance?.slots ?? {};
    if (!options.insideShell && !options.useDefault && !Object.values(slots).some(slot => slot.changed)) return undefined;
    let meshes = options.insideShell ? skin.interiorVariants?.[entry.key] : skin.variants?.[entry.key] ?? skin.meshes;
    if (!meshes?.length) return undefined;
    const { color, shape } = slots;
    meshes = adaptNativeFairing(part, entry, adaptNativeSeparator(part, entry, meshes, {
      ...options, drawPanel: !options.hasRingIcon && color?.id === "Color_White",
    }));
    function skinLayer(mesh) {
      if (mesh.polygon) return mesh;
      const profile = mesh.stations.map(({ y, width }) => ({ y, width }));
      if (part.n === "Fuel Tank" && profile.length === 2) {
        const { width_a, width_b, height } = part.N ?? {};
        if (Number.isFinite(width_a)) profile[0].width = Math.abs(width_a);
        if (Number.isFinite(width_b)) profile[1].width = Math.abs(width_b);
        if (Number.isFinite(height) && height > 0) profile[1].y = profile[0].y + height;
      }
      return {
        profile, clip: mesh.clip, transform: mesh.transform,
        nominalWidth: mesh.nominalWidth, depthMultiplier: mesh.depthMultiplier, opacity: mesh.opacity,
        material: {
          color: color?.changed && mesh.paintColor !== false ? color.id : mesh.color,
          shape: shape?.changed && mesh.paintShape !== false ? shape.id : mesh.shape,
          shadow: shape?.changed && mesh.paintShape !== false ? "auto" : mesh.shadow ?? "auto",
          intensity: mesh.intensity, tint: mesh.tint,
        },
      };
    }
    const layers = [], foreground = [];
    for (const mesh of meshes) {
      (mesh.foreground ? foreground : layers).push(skinLayer(mesh));
    }
    return { layers, foreground: foreground.length ? { layers: foreground } : undefined };
  }

  return { inspector, preview };
}
