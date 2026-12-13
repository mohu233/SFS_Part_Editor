import { filterSequenceSteps, normalizeAnimation } from "./solar-model.js";
import { GIMBAL_ARTWORK_FIELDS, MIN_ATTACHMENT_EDGE_WIDTH, normalizeAttachments, normalizeGameModules,
  toComponentWorld } from "./game-modules.js";

export const LIMIT = 200;
export const MIN_INTERVAL = .01;
export const MAX_IMAGE_BYTES = 768 * 1024;
export const MAX_REFERENCE_BYTES = 1024 * 1024;
export const MAX_PROJECT_PARTS = 2000;
export const MAX_STROKE_POINTS = 1024;
export const MAX_PIPE_BEND = 150;
export const MAX_PANEL_VERTICES = 300;
export const MAX_PANEL_FEATHER = LIMIT;
export const MAX_PANEL_MASKS = 64;
export const RECOVERY_TUNING = Object.freeze({
  stiffness: [120, 0.1, 2000],
  damping: [28, 0, 180],
  payoutSpeed: [2, 0.1, 12],
  maxExtension: [4, 0.1, 300],
  maxSpeed: [10, 0.1, 100],
});
export const tidy = (value) => Math.round(value * 10000) / 10000;
export const signedAngle = (angle) => ((angle + 180) % 360 + 360) % 360 - 180;
export const clamp = (value, min, max) => Math.min(max, Math.max(min, value));
export const createId = () => crypto.randomUUID();
const STORAGE_KEY = "sfs-texture-editor/project-v1";
const LEGACY_AUTOSAVE_BYTES = 8 * 1024 * 1024;
const DRAFT_STORE = "drafts";
const CURRENT_DRAFT = "current";
const DEFAULT_PIPE_BEND = 45;
const RAD_PER_DEGREE = Math.PI / 180;
const PANEL_EPSILON = 1e-9;
const isHex = (value) => typeof value === "string" && /^#[0-9a-f]{6}$/i.test(value);
const label = (value, fallback) => (typeof value === "string" ? value.trim().slice(0, 80) : "") || fallback;
const storageBytes = (serialized) => 2 * (STORAGE_KEY.length + serialized.length);

function defaultMaterial(catalog) {
  const { color, shape, shadow, intensity } = catalog.default;
  return { color, shape, shadow, intensity, tint: "#ffffff" };
}

export function createTank(catalog, options = {}) {
  const pipe = options.kind === "pipe";
  const panel = options.kind === "panel";
  const fairing = options.kind === "fairing";
  const width = number(options.width ?? (pipe ? .32 : catalog.default.width ?? 2), .02, LIMIT);
  const height = number(options.height ?? (fairing ? 1 : pipe ? 2 : catalog.default.height ?? 4), MIN_INTERVAL, LIMIT);
  return setPipeShape({
    id: createId(), name: label(options.name, fairing ? "整流罩" : panel ? "面片" : "油箱零件"),
    x: number(options.x ?? 0, -LIMIT, LIMIT), y: number(options.y ?? 0, -LIMIT, LIMIT),
    rotation: number(options.rotation ?? 0, -360, 360),
    profile: [{ id: createId(), y: 0, width }, { id: createId(), y: height, width }],
    material: defaultMaterial(catalog), decals: [],
    ...(fairing ? { kind: "fairing" } : {}),
    ...(panel ? { kind: "panel", vertices: rectangularPanel(width, height) } : {}),
    ...(options.mirror === true ? { mirror: true } : {}),
    ...((options.front === true || (fairing && options.front !== false)) ? { front: true } : {}),
  }, options);
}

export function newProject(catalog) {
  const tank = createTank(catalog);
  return { version: 2, name: tank.name, parts: [tank] };
}

export function createComponent(name, memberIds = [], x = 0, y = 0) {
  return componentRecord(createId(), name, [...new Set(memberIds)], x, y);
}

function componentRecord(id, name, memberIds, x = 0, y = 0, rotation = 0) {
  return { id, name: label(name, "组件"), memberIds,
    x: number(x, -LIMIT, LIMIT), y: number(y, -LIMIT, LIMIT), rotation: number(rotation, -360, 360) };
}

export function createAssemblyFolder(project, name) {
  const folder = { id: createId(), name: label(name, "装配文件夹") };
  (project.assemblyFolders ??= []).push(folder);
  return folder;
}

export function renameAssemblyFolder(project, folderId, name) {
  const folder = project.assemblyFolders?.find(item => item.id === folderId);
  const nextName = label(name, "");
  if (!folder || !nextName) return false;
  folder.name = nextName;
  return true;
}

export function setAssemblyFolderCollapsed(project, folderId, collapsed) {
  const folder = project.assemblyFolders?.find(item => item.id === folderId);
  if (!folder || typeof collapsed !== "boolean") return false;
  if (collapsed) folder.collapsed = true;
  else delete folder.collapsed;
  return true;
}

export function setAssemblyFolderHidden(project, folderId, hidden) {
  const folder = project.assemblyFolders?.find(item => item.id === folderId);
  if (!folder || typeof hidden !== "boolean") return false;
  if (hidden) folder.hidden = true;
  else delete folder.hidden;
  return true;
}

export function removeAssemblyFolder(project, folderId) {
  const folders = project.assemblyFolders ?? [];
  const remaining = folders.filter(folder => folder.id !== folderId);
  if (remaining.length === folders.length) return false;
  if (remaining.length) project.assemblyFolders = remaining;
  else delete project.assemblyFolders;
  for (const component of project.components ?? []) {
    if (component.folderId === folderId) delete component.folderId;
  }
  return true;
}

export function setAssemblyFolder(project, componentId, folderId = null) {
  const component = project.components?.find(item => item.id === componentId);
  if (!component || component.parentId != null) return false;
  if (folderId === null) delete component.folderId;
  else {
    if (!project.assemblyFolders?.some(folder => folder.id === folderId)) return false;
    component.folderId = folderId;
  }
  return true;
}

function splitLayers(parts, matches) {
  const below = [], above = [];
  for (const part of parts) (matches(part) ? above : below).push(part);
  return [below, above];
}

export function baseLayerOrder(parts, customLayerOrder = false) {
  return customLayerOrder ? parts : splitLayers(parts, part => part.kind === "pipe").flat();
}

export function isFairingArtwork(part, markedIds) {
  return part?.kind === "fairing" || markedIds?.has(part?.id) === true;
}

export function markedFairingIds(project) {
  if (project.fairingRoleIds) return project.fairingRoleIds;
  const components = project.components?.filter(component => component.gameModules?.fairing) ?? [];
  const ids = new Set();
  if (!components.length) return ids;
  const authored = new Set(project.parts.filter(part => part.kind === "fairing").map(part => part.id));
  for (const { memberIds } of components) {
    // A mixed assembly can already distinguish the shell from its accessories.
    if (memberIds.some(id => authored.has(id))) continue;
    for (const id of memberIds) ids.add(id);
  }
  return ids;
}

function fairingUnderlay(parts, markedIds) {
  return splitLayers(parts, part => !isFairingArtwork(part, markedIds)).flat();
}

export function layeredParts(parts, customLayerOrder = false, { fairingsBehind = false, markedIds } = {}) {
  const ordered = splitLayers(baseLayerOrder(parts, customLayerOrder), part => part.front === true).flat();
  return fairingsBehind ? fairingUnderlay(ordered, markedIds) : ordered;
}

function reorderLayerTier(parts, selected, action, layerGroup = () => "all") {
  if (action === "front" || action === "back") {
    const [unselected, moving] = splitLayers(parts, part => selected.has(part.id));
    return action === "front" ? unselected.concat(moving) : moving.concat(unselected);
  }

  const upward = action === "up";
  const neighbors = new Map(), moving = new Set(), swaps = new Map();
  // Move the selected run across the next row in its visible group.
  for (const part of upward ? [...parts].reverse() : parts) {
    const group = layerGroup(part);
    if (group === undefined) continue;
    if (!selected.has(part.id)) {
      neighbors.set(group, part);
      continue;
    }
    const neighbor = neighbors.get(group);
    if (!neighbor) continue;
    if (!swaps.has(neighbor)) swaps.set(neighbor, []);
    swaps.get(neighbor).push(part);
    moving.add(part);
  }
  if (!moving.size) return parts;
  const ordered = [];
  for (const part of parts) {
    if (moving.has(part)) continue;
    const adjacent = swaps.get(part);
    if (!adjacent) ordered.push(part);
    else if (upward) ordered.push(part, ...adjacent.reverse());
    else ordered.push(...adjacent, part);
  }
  return ordered;
}

function refillLayerSlots(base, lower, upper, isPinned) {
  let normalIndex = 0;
  let pinnedIndex = 0;
  return base.map(part => isPinned(part) ? upper[pinnedIndex++] : lower[normalIndex++]);
}

function lowerPartLayers(base, normal, pinned, selected, action, layerGroup) {
  const current = normal.concat(pinned);
  const reordered = reorderLayerTier(current, selected, action, layerGroup);
  if (reordered.every((part, index) => part === current[index])) return null;

  // A foreground part moving below an ordinary part must leave the foreground tier.
  const split = reordered.findLastIndex(part => part.front !== true) + 1;
  const demoted = new Set();
  const lower = reordered.slice(0, split).map(part => {
    if (part.front !== true) return part;
    demoted.add(part.id);
    const ordinary = { ...part };
    delete ordinary.front;
    return ordinary;
  });
  return refillLayerSlots(base, lower, reordered.slice(split),
    part => part.front === true && !demoted.has(part.id));
}

export function reorderPartLayers(project, ids, action, { scopedIds, fairingsBehind, markedIds } = {}) {
  if (!["up", "down", "front", "back"].includes(action)) return null;
  const selected = new Set(ids);
  if (!selected.size) return null;
  const base = baseLayerOrder(project.parts, project.customLayerOrder === true);
  const [normal, pinned] = splitLayers(base, part => part.front === true);
  if ((fairingsBehind || action === "front") && !markedIds) markedIds = markedFairingIds(project);
  const layerGroup = part => {
    if (scopedIds && !scopedIds.has(part.id)) return;
    return fairingsBehind && isFairingArtwork(part, markedIds) ? "shell" : "body";
  };
  if (action === "back" || action === "down") return lowerPartLayers(base, normal, pinned, selected, action, layerGroup);

  // Fairings are pinned by default. An explicit foreground move can put an accessory outside the cover.
  const aboveCover = action === "front" && pinned.some(part => isFairingArtwork(part, markedIds) && !selected.has(part.id));
  const [ordinary, promoted] = aboveCover
    ? splitLayers(normal, part => !isFairingArtwork(part, markedIds) && selected.has(part.id)) : [normal, []];
  const promotedIds = new Set(promoted.map(part => part.id));
  // Promoted parts were behind every pinned part, so preserve that order within a mixed selection.
  const foreground = promoted.map(part => ({ ...part, front: true })).concat(pinned);
  const lower = reorderLayerTier(ordinary, selected, action, layerGroup);
  const upper = reorderLayerTier(foreground, selected, action, layerGroup);
  // Refill the base slots for each tier, including any slots that moved to the foreground.
  const ordered = refillLayerSlots(base, lower, upper, part => part.front === true || promotedIds.has(part.id));
  return ordered.some((part, index) => part !== base[index]) ? ordered : null;
}

export function mirrorFrame(project, component, axis) {
  const configured = axis ?? (component ? component.symmetry : project.symmetry);
  const axisX = Number.isFinite(configured?.axisX) ? configured.axisX : 0;
  const rotation = (component?.rotation ?? 0) + (component || axis ? configured?.rotation ?? 0 : 0);
  const radians = rotation * RAD_PER_DEGREE;
  const cos = Math.cos(radians), sin = Math.sin(radians);
  const distance = component ? component.x * cos + component.y * sin + axisX : axisX;
  return { axisX, rotation, cos, sin, distance };
}

function componentsByPart(project) {
  const owners = new Map();
  for (const component of project.components ?? []) {
    for (const id of component.memberIds) owners.set(id, component);
  }
  return owners;
}

function componentParents(components) {
  return new Map(components.map(({ id, parentId }) => [id, parentId ?? null]));
}

function validParentLinks(parents) {
  const checked = new Set();
  for (const start of parents.keys()) {
    const path = new Set();
    for (let id = start; id !== null && !checked.has(id); id = parents.get(id)) {
      if (path.has(id) || !parents.has(id)) return false;
      path.add(id);
    }
    for (const id of path) checked.add(id);
  }
  return true;
}

function componentDescendants(components, roots) {
  const children = new Map();
  for (const component of components) {
    if (component.parentId == null) continue;
    if (!children.has(component.parentId)) children.set(component.parentId, []);
    children.get(component.parentId).push(component);
  }
  const result = [...roots];
  const seen = new Set(roots.map(({ id }) => id));
  for (const { id } of result) {
    for (const child of children.get(id) ?? []) {
      if (seen.has(child.id)) continue;
      seen.add(child.id);
      result.push(child);
    }
  }
  return result;
}

export function componentSubtree(project, component) {
  const id = typeof component === "string" ? component : component?.id;
  const components = project.components ?? [];
  const root = components.find(item => item.id === id);
  return root ? componentDescendants(components, [root]) : [];
}

export function hiddenComponentIds(project) {
  const components = project.components ?? [];
  const hiddenFolders = new Set((project.assemblyFolders ?? []).filter(folder => folder.hidden === true).map(folder => folder.id));
  const roots = components.filter(component => component.hidden === true ||
    (component.parentId == null && hiddenFolders.has(component.folderId)));
  return new Set(roots.length ? componentDescendants(components, roots).map(({ id }) => id) : []);
}

export function animatedComponentOwners(project, animation = project.animation) {
  const tracks = new Set((animation?.tracks ?? []).map(track => track.componentId));
  if (!tracks.size) return new Map();
  const parents = componentParents(project.components ?? []);
  const resolved = new Map();
  for (const id of parents.keys()) {
    if (resolved.has(id)) continue;
    const path = new Set();
    let at = id;
    while (at !== null && !tracks.has(at) && !resolved.has(at) && !path.has(at)) {
      path.add(at);
      at = parents.get(at) ?? null;
    }
    const owner = tracks.has(at) ? at : resolved.get(at) ?? null;
    resolved.set(id, owner);
    for (const member of path) resolved.set(member, owner);
  }
  return new Map([...resolved].filter(([, owner]) => owner !== null));
}

export function effectiveAnimation(project, animation = project.animation) {
  if (!animation?.tracks.length) return animation;
  const parents = componentParents(project.components ?? []);
  const owners = animatedComponentOwners(project, animation);
  const tracks = animation.tracks.map(track => {
    const parentId = track.parentId ?? (track.fixedToBody ? null : owners.get(parents.get(track.componentId)));
    return parentId == null || parentId === track.parentId ? track : { ...track, parentId };
  });
  if (!validParentLinks(new Map(tracks.map(track => [track.componentId, track.parentId ?? null])))) {
    throw new Error("组件层级与太阳翼父铰链形成循环");
  }
  return { ...animation, tracks };
}

function selectionRoots(components, parents, selected) {
  return components.filter(({ id }) => {
    if (!selected.has(id)) return false;
    const seen = new Set();
    for (let ancestor = parents.get(id); ancestor != null; ancestor = parents.get(ancestor)) {
      if (selected.has(ancestor) || seen.has(ancestor)) return false;
      seen.add(ancestor);
    }
    return true;
  });
}

export function selectedComponentRoots(project, ids) {
  const components = project.components ?? [];
  return selectionRoots(components, componentParents(components), new Set(ids));
}

export function setComponentParents(project, ids, parentId = null) {
  const components = project.components ?? [];
  const selected = new Set(ids);
  const parents = componentParents(components);
  if (!selected.size || [...selected].some(id => !parents.has(id)) ||
      (parentId !== null && !parents.has(parentId)) || !validParentLinks(parents)) {
    return false;
  }

  // Reparent only selection roots, so selected children keep their hierarchy.
  const roots = selectionRoots(components, parents, selected);
  const changed = roots.filter(item => parents.get(item.id) !== parentId);
  if (!changed.length) return true;
  const changedIds = new Set(changed.map(item => item.id));
  for (const id of changedIds) parents.set(id, parentId);
  if (!validParentLinks(parents)) return false;

  const candidate = components.map(item => changedIds.has(item.id) ? { ...item, parentId } : item);
  try {
    effectiveAnimation({ ...project, components: candidate });
  } catch {
    return false;
  }
  for (const component of changed) {
    if (parentId === null) delete component.parentId;
    else component.parentId = parentId;
    delete component.folderId;
  }
  return true;
}

export function setComponentParent(project, id, parentId = null) {
  return setComponentParents(project, [id], parentId);
}

function mirroredGroupMembers(project) {
  return new Set((project.groups ?? []).filter(group => group.mirror === true).flatMap(group => group.memberIds));
}

export function partInstances(project, { fairingsBehind = false } = {}) {
  const markedIds = fairingsBehind ? markedFairingIds(project) : undefined;
  if (project.resolvedInstances === true) return fairingsBehind ? fairingUnderlay(project.parts, markedIds) : project.parts;
  const owners = componentsByPart(project);
  const mirroredMembers = mirroredGroupMembers(project);
  return layeredParts(project.parts, project.customLayerOrder === true, { fairingsBehind, markedIds }).flatMap(source => {
    if (source.mirror !== true && !mirroredMembers.has(source.id)) return [source];
    const frame = mirrorFrame(project, owners.get(source.id), source.mirrorAxis);
    const offset = 2 * (source.x * frame.cos + source.y * frame.sin - frame.distance);
    return [source, {
      ...source, x: tidy(source.x - offset * frame.cos), y: tidy(source.y - offset * frame.sin),
      rotation: 2 * frame.rotation - source.rotation, mirrorAngle: frame.rotation,
      mirrorDistance: frame.distance, reflected: true,
    }];
  });
}

function pruneGimbalArtwork(project) {
  const bound = (project.components ?? []).filter(component => component.gameModules?.engine?.gimbalPoints
    ?.some(point => GIMBAL_ARTWORK_FIELDS.some(key => point[key]?.length)));
  if (!bound.length) return;
  const mirrored = mirroredGroupMembers(project);
  for (const part of project.parts) if (part.mirror) mirrored.add(part.id);
  for (const component of bound) {
    const members = new Set(component.memberIds);
    const assigned = { partIds: new Set(), mirroredPartIds: new Set() };
    for (const point of component.gameModules.engine.gimbalPoints) {
      for (const key of GIMBAL_ARTWORK_FIELDS) {
        if (!point[key]) continue;
        const available = point[key].filter(id => members.has(id) && !assigned[key].has(id) &&
          (key !== "mirroredPartIds" || mirrored.has(id)));
        for (const id of available) assigned[key].add(id);
        if (available.length) point[key] = available;
        else delete point[key];
      }
    }
  }
}

function pruneModuleGeometry(project) {
  const recovery = project.recoveryCable;
  if (recovery && !(project.components ?? []).some(component =>
    component.id === recovery.shipComponentId || component.id === recovery.cableComponentId)) {
    delete project.recoveryCable;
  }
  pruneGimbalArtwork(project);
  let instances;
  for (const component of project.components ?? []) {
    const docking = component.gameModules?.docking;
    const attachments = component.attachments;
    if (!docking?.face && !docking?.faces?.length && !attachments?.edges.length) continue;
    instances ??= partInstances(project);
    const validFace = face => {
      const edge = resolveContourEdge(project, component, face, instances);
      return edge && edge.width >= MIN_ATTACHMENT_EDGE_WIDTH - 1e-8;
    };
    if (docking?.face && !validFace(docking.face)) delete docking.face;
    if (docking?.faces?.length) {
      docking.faces = docking.faces.filter(validFace);
      if (!docking.face && !docking.edge && docking.faces.length) {
        docking.face = docking.faces.shift();
        delete docking.activation;
        delete docking.activationMode;
      }
      if (!docking.faces.length) delete docking.faces;
    }
    if (attachments?.edges.length) {
      attachments.edges = attachments.edges.filter(ref => {
        if (ref.start) return true;
        const edge = resolveContourEdge(project, component, ref, instances);
        return edge && edge.width >= MIN_ATTACHMENT_EDGE_WIDTH - 1e-8;
      });
      if (!attachments.edges.length && !attachments.snaps.length) delete component.attachments;
    }
  }
}

function keepMirrorAxis(project, part, owner, target, targetFrame) {
  const source = mirrorFrame(project, owner, part.mirrorAxis);
  const direction = source.cos * targetFrame.cos + source.sin * targetFrame.sin >= 0 ? 1 : -1;
  const sameAxis = Math.abs(source.cos - direction * targetFrame.cos) < 1e-8 &&
    Math.abs(source.sin - direction * targetFrame.sin) < 1e-8 &&
    Math.abs(source.distance - direction * targetFrame.distance) < 1e-8;
  if (sameAxis) {
    delete part.mirrorAxis;
    return;
  }
  const relativeAngle = source.rotation - target.rotation;
  part.mirrorAxis = {
    axisX: source.distance - target.x * source.cos - target.y * source.sin,
    rotation: ((relativeAngle + 180) % 360 + 360) % 360 - 180,
  };
}

export function removeComponentMotion(project, id) {
  const animation = project.animation;
  if (!animation) return;
  const detached = new Set(animation.tracks.filter(track => track.parentId === id).map(track => track.componentId));
  project.animation = {
    ...animation,
    tracks: animation.tracks.filter(track => track.componentId !== id).map(track =>
      detached.has(track.componentId) ? { ...track, parentId: null } : track),
    ...(animation.sequence ? {
      sequence: { ...animation.sequence, steps: filterSequenceSteps(animation.sequence.steps, step => step.componentId !== id) },
    } : {}),
  };
  if (!detached.size) return;
  try {
    effectiveAnimation(project);
  } catch {
    // Dropping an explicit hinge link must not leave a cycle through implicit assembly links.
    project.animation.tracks = project.animation.tracks.map(track =>
      detached.has(track.componentId) ? { ...track, fixedToBody: true } : track);
  }
}

export function transferPartsToComponent(project, ids, targetId) {
  const components = project.components ?? [];
  const target = components.find(component => component.id === targetId);
  if (!target) return null;
  const selected = new Set(ids);
  for (const group of project.groups ?? []) {
    if (group.memberIds.some(id => selected.has(id))) group.memberIds.forEach(id => selected.add(id));
  }
  const targetIds = new Set(target.memberIds);
  const moving = project.parts.filter(part => selected.has(part.id) && !targetIds.has(part.id));
  if (!moving.length) return null;

  const owners = componentsByPart(project);
  const mirroredMembers = mirroredGroupMembers(project);
  const targetFrame = mirrorFrame(project, target);
  for (const part of moving) {
    if (part.mirror || part.mirrorAxis || mirroredMembers.has(part.id)) {
      keepMirrorAxis(project, part, owners.get(part.id), target, targetFrame);
    }
  }

  const movingIds = new Set(moving.map(part => part.id));
  const emptied = [];
  for (const component of components) {
    if (component === target || !component.memberIds.some(id => movingIds.has(id))) continue;
    component.memberIds = component.memberIds.filter(id => !movingIds.has(id));
    if (!component.memberIds.length) emptied.push(component.id);
  }

  // An otherwise empty destination can take over a complete wing and its hinge.
  const source = owners.get(moving[0].id);
  const tracks = project.animation?.tracks ?? [];
  if (!targetIds.size && emptied.length === 1 && source?.id === emptied[0] &&
      moving.every(part => owners.get(part.id) === source) &&
      !tracks.some(track => track.componentId === targetId)) {
    const track = tracks.find(track => track.componentId === source.id);
    if (track) {
      track.componentId = targetId;
      for (const child of tracks) {
        if (child.parentId === source.id) child.parentId = targetId;
      }
      for (const step of project.animation.sequence?.steps ?? []) {
        if (step.componentId === source.id) step.componentId = targetId;
      }
    }
  }
  for (const id of emptied) removeComponentMotion(project, id);
  target.memberIds.push(...movingIds);
  const removedTracks = tracks.length - (project.animation?.tracks.length ?? 0);
  return { target, movedIds: [...movingIds], removedTracks };
}

export function makePartClipboard(project, ids) {
  const selected = new Set(ids);
  const groups = [];
  const ungroupedMirrors = new Set();
  for (const group of project.groups ?? []) {
    if (group.memberIds.every(id => selected.has(id))) {
      groups.push(group);
    } else if (group.mirror === true) {
      for (const id of group.memberIds) ungroupedMirrors.add(id);
    }
  }

  const customLayerOrder = project.customLayerOrder === true;
  const parts = baseLayerOrder(project.parts, customLayerOrder)
    .filter(part => selected.has(part.id))
    .map(part => ungroupedMirrors.has(part.id) ? { ...part, mirror: true } : part);
  return structuredClone({
    version: 2, name: "剪贴板", parts,
    ...(groups.length ? { groups } : {}),
    ...(customLayerOrder ? { customLayerOrder: true } : {}),
    ...(project.decalsOnTop === false ? { decalsOnTop: false } : {}),
  });
}

function clipboardOffset(positions, requested) {
  if (!Number.isFinite(requested)) return 0;
  const lower = -LIMIT - Math.min(...positions);
  const upper = LIMIT - Math.max(...positions);
  const amount = tidy(clamp(requested, -2 * LIMIT, 2 * LIMIT));
  const forward = clamp(amount, lower, upper);
  const backward = clamp(-amount, lower, upper);
  return Math.abs(backward) > Math.abs(forward) ? backward : forward;
}

export function clonePartClipboard(fragment, dx = 0, dy = 0) {
  const { parts, groups = [] } = structuredClone({ parts: fragment.parts, groups: fragment.groups });
  if (!parts.length) return { parts };

  const moving = parts.concat(groups);
  const offsetX = clipboardOffset(moving.map(item => item.x), dx);
  const offsetY = clipboardOffset(moving.map(item => item.y), dy);
  const partIds = new Map();
  for (const part of parts) {
    const id = createId();
    partIds.set(part.id, id);
    part.id = id;
    for (const item of part.profile.concat(part.decals, part.vertices ?? [])) item.id = createId();
  }
  for (const group of groups) {
    group.id = createId();
    group.memberIds = group.memberIds.map(id => partIds.get(id));
  }
  for (const item of moving) {
    item.x = tidy(item.x + offsetX);
    item.y = tidy(item.y + offsetY);
  }
  return { parts, ...(groups.length ? { groups } : {}) };
}

function groupSubjects(project, group) {
  if (!Array.isArray(group?.memberIds)) return null;
  const subtree = project.components?.includes(group) ? componentSubtree(project, group) : [];
  const isComponent = subtree.length > 0;
  const ids = isComponent ? subtree.flatMap(component => component.memberIds) : group.memberIds;
  const members = new Set(ids);
  if ((!isComponent && ids.length < 2) || members.size !== ids.length) return null;
  const byId = new Map(project.parts.map(part => [part.id, part]));
  const parts = ids.map(id => byId.get(id));
  if (!parts.every(Boolean)) return null;
  const componentIds = new Set(subtree.map(component => component.id));
  return {
    parts,
    groups: isComponent ? (project.groups ?? []).filter(group => group.memberIds.every(id => members.has(id))) : [],
    components: subtree.slice(1),
    tracks: (project.animation?.tracks ?? []).filter(track => componentIds.has(track.componentId)),
  };
}

export function captureGroup(project, group) {
  const subjects = groupSubjects(project, group);
  if (!subjects) return null;
  const capturePose = ({ id, x, y, rotation }) => ({ id, x, y, rotation });
  return {
    x: group.x, y: group.y, rotation: group.rotation,
    parts: subjects.parts.map(capturePose),
    groups: subjects.groups.map(capturePose),
    components: subjects.components.map(capturePose),
    hinges: subjects.tracks.map(track => ({
      id: track.componentId, x: track.x, y: track.y,
      rotation: track.axisAngle ?? (track.hingeType === "fold" ? 90 : 0),
    })),
  };
}

function applyGroupPose(project, group, origin, pose, poseForItem) {
  const subjects = groupSubjects(project, group);
  if (!subjects) return false;
  const items = subjects.parts.concat(subjects.groups, subjects.components);
  const previous = origin.parts.concat(origin.groups, origin.components);
  const { tracks } = subjects;
  if (items.length !== previous.length || items.some((item, i) => item.id !== previous[i].id) ||
      tracks.length !== origin.hinges.length || tracks.some((track, i) => track.componentId !== origin.hinges[i].id)) {
    return false;
  }

  if (!applyPoses(items, previous.map(poseForItem), tracks, origin.hinges.map(poseForItem))) return false;
  Object.assign(group, pose);
  return true;
}

function applyPoses(items, poses, tracks, hingePoses) {
  const inRange = value => Number.isFinite(value) && Math.abs(value) <= LIMIT + 1e-8;
  if (!poses.concat(hingePoses).every(({ x, y, rotation }) =>
    inRange(x) && inRange(y) && Number.isFinite(rotation) && Math.abs(rotation) <= 360)) return false;
  items.forEach((item, i) => {
    const { x, y, rotation } = poses[i];
    Object.assign(item, { x: tidy(x), y: tidy(y), rotation });
  });
  tracks.forEach((track, i) => {
    const { x, y, rotation } = hingePoses[i];
    Object.assign(track, { x: tidy(x), y: tidy(y) });
    if (track.hingeType === "fold" || track.hingeType === "parallelogram") track.axisAngle = rotation;
  });
  return true;
}

function limitTranslation(origins, dx, dy) {
  const xs = origins.map(({ x }) => x);
  const ys = origins.map(({ y }) => y);
  return {
    dx: clamp(dx, -LIMIT - Math.min(...xs), LIMIT - Math.max(...xs)),
    dy: clamp(dy, -LIMIT - Math.min(...ys), LIMIT - Math.max(...ys)),
  };
}

function fullySelected({ memberIds }, picked) {
  return memberIds.length > 0 && memberIds.every(id => picked.has(id));
}

function selectionSubjects(project, ids, componentIds) {
  const explicitComponents = new Set(componentIds);
  const allComponents = project.components ?? [];
  const roots = allComponents.filter(item => explicitComponents.has(item.id));
  if (roots.length !== explicitComponents.size) return null;
  const subtree = componentDescendants(allComponents, roots);
  const selectedComponentIds = new Set(subtree.map(item => item.id));
  const picked = new Set(ids);
  for (const component of subtree) component.memberIds.forEach(id => picked.add(id));
  const parts = project.parts.filter(part => picked.has(part.id));
  if (parts.length !== picked.size || (!parts.length && !subtree.length)) return null;

  // Oil selections move a complete owner's pivot, but never expand to its children.
  const components = allComponents.filter(item => selectedComponentIds.has(item.id) || fullySelected(item, picked));
  const movingComponents = new Set(components.map(item => item.id));
  const groups = (project.groups ?? []).filter(group => fullySelected(group, picked));
  const tracks = (project.animation?.tracks ?? []).filter(track => movingComponents.has(track.componentId));
  return { parts, groups, components, tracks, hasExplicitComponents: roots.length > 0 };
}

export function capturePartSelection(project, ids, componentIds = []) {
  const selection = selectionSubjects(project, ids, componentIds);
  if (!selection || (!selection.hasExplicitComponents && selection.parts.length < 2)) return null;
  const { parts, groups, components, tracks } = selection;
  return {
    origins: [...parts, ...groups, ...components, ...tracks].map((item) => ({ item, x: item.x, y: item.y })),
    movingAxes: new Set(components.flatMap((component) => component.memberIds)),
  };
}

export function movePartSelection({ origins }, dx, dy) {
  if (!Number.isFinite(dx) || !Number.isFinite(dy)) return;
  const delta = limitTranslation(origins, tidy(dx), tidy(dy));
  for (const { item, x, y } of origins) {
    item.x = tidy(x + delta.dx);
    item.y = tidy(y + delta.dy);
  }
}

export function moveGroup(project, group, origin, x, y) {
  if (!origin || !Number.isFinite(x) || !Number.isFinite(y)) return false;
  const items = [origin, ...origin.parts, ...origin.groups, ...origin.components, ...origin.hinges];
  const { dx, dy } = limitTranslation(items, tidy(x) - origin.x, tidy(y) - origin.y);
  return applyGroupPose(project, group, origin,
    { x: tidy(origin.x + dx), y: tidy(origin.y + dy), rotation: origin.rotation },
    part => ({ x: part.x + dx, y: part.y + dy, rotation: part.rotation }));
}

const wrapRotation = degrees => tidy(degrees % 360) % 360;

function rotationPose(pivot, delta) {
  const radians = delta * RAD_PER_DEGREE;
  const cos = Math.cos(radians);
  const sin = Math.sin(radians);
  return ({ x, y, rotation }) => {
    const dx = x - pivot.x;
    const dy = y - pivot.y;
    return { x: pivot.x + dx * cos - dy * sin, y: pivot.y + dx * sin + dy * cos,
      rotation: wrapRotation(rotation + delta) };
  };
}

export function rotateGroup(project, group, origin, angle) {
  if (!origin || !Number.isFinite(angle)) return false;
  const rotation = wrapRotation(angle);
  const delta = (rotation - origin.rotation) % 360;
  return applyGroupPose(project, group, origin, { x: origin.x, y: origin.y, rotation }, rotationPose(origin, delta));
}

export function rotatePartSelection(project, ids, pivot, deltaDegrees, componentIds = []) {
  if (![pivot?.x, pivot?.y, deltaDegrees].every(Number.isFinite)) return false;
  const selection = selectionSubjects(project, ids, componentIds);
  if (!selection) return false;
  const { parts, groups, components, tracks } = selection;
  const items = parts.concat(groups, components);
  const poseForItem = rotationPose(pivot, deltaDegrees % 360);
  const hinges = tracks.map(track => ({
    x: track.x, y: track.y, rotation: track.axisAngle ?? (track.hingeType === "fold" ? 90 : 0),
  }));
  return applyPoses(items, items.map(poseForItem), tracks, hinges.map(poseForItem));
}

// Web Storage stores UTF-16 strings. Include the existing key in the payload budget.
function number(value, min, max) {
  if (typeof value !== "number" || !Number.isFinite(value) || value < min || value > max) {
    throw new Error("项目坐标或尺寸超出范围");
  }
  return tidy(value);
}

function setPipeShape(part, { kind, bend, endCap, endDiameter }) {
  if (kind !== "pipe") return part;
  part.kind = kind;
  part.bend = number(bend ?? DEFAULT_PIPE_BEND, -MAX_PIPE_BEND, MAX_PIPE_BEND);
  part.bend = pipeBend(part);
  if (endCap === "round" || endCap === "nose") {
    part.endCap = endCap;
    if (endDiameter !== undefined) part.endDiameter = number(endDiameter, .02, LIMIT);
  }
  return part;
}

function rectangularPanel(width, height) {
  const half = tidy(width / 2);
  return [[-half, 0], [-half, height], [half, height], [half, 0]]
    .map(([x, y]) => ({ id: createId(), x, y, feather: 0 }));
}

function panelTurn(a, b, c) {
  return (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
}

export function panelArea(vertices) {
  let doubleArea = 0;
  for (let i = 1; i < vertices.length - 1; i++) doubleArea += panelTurn(vertices[0], vertices[i], vertices[i + 1]);
  return Math.abs(doubleArea) / 2;
}

function panelEdgesMeet(a, b, c, d) {
  const overlaps = (lo, hi, start, end) =>
    Math.max(lo, hi) >= Math.min(start, end) - PANEL_EPSILON &&
    Math.max(start, end) >= Math.min(lo, hi) - PANEL_EPSILON;
  if (!overlaps(a.x, b.x, c.x, d.x) || !overlaps(a.y, b.y, c.y, d.y)) return false;
  const opposite = (first, second) =>
    (first <= PANEL_EPSILON && second >= -PANEL_EPSILON) ||
    (first >= -PANEL_EPSILON && second <= PANEL_EPSILON);
  return opposite(panelTurn(a, b, c), panelTurn(a, b, d)) &&
    opposite(panelTurn(c, d, a), panelTurn(c, d, b));
}

function simplePanel(vertices) {
  const count = vertices.length;
  if (count < 3 || count > MAX_PANEL_VERTICES || panelArea(vertices) <= PANEL_EPSILON) return false;
  for (let index = 0; index < count; index++) {
    const a = vertices[index], b = vertices[(index + 1) % count], c = vertices[(index + 2) % count];
    const dx = b.x - a.x, dy = b.y - a.y;
    if (Math.hypot(dx, dy) < MIN_INTERVAL - PANEL_EPSILON) return false;
    // Adjacent edges may meet in a straight continuation, as when splitting one edge.
    if (Math.abs(panelTurn(a, b, c)) <= PANEL_EPSILON && dx * (c.x - b.x) + dy * (c.y - b.y) < 0) return false;
    for (let other = index + 2; other < count; other++) {
      if (index === 0 && other === count - 1) continue;
      if (panelEdgesMeet(a, b, vertices[other], vertices[(other + 1) % count])) return false;
    }
  }
  return true;
}

export function panelBounds(part) {
  if (part?.kind !== "panel" || !part.vertices?.length) return null;
  const xs = part.vertices.map(vertex => vertex.x), ys = part.vertices.map(vertex => vertex.y);
  return { minX: Math.min(...xs), minY: Math.min(...ys), maxX: Math.max(...xs), maxY: Math.max(...ys) };
}

export function normalizePanelMask(rect) {
  if (![rect?.x, rect?.y, rect?.width, rect?.height].every(Number.isFinite) ||
      Math.abs(rect.x) > LIMIT || Math.abs(rect.y) > LIMIT ||
      rect.width < MIN_INTERVAL || rect.height < MIN_INTERVAL) {
    throw new Error("蒙版坐标超出面片的局部范围，或宽高小于 0.01 m");
  }
  const x = tidy(rect.x), y = tidy(rect.y);
  const right = tidy(rect.x + rect.width), top = tidy(rect.y + rect.height);
  const width = tidy(right - x), height = tidy(top - y);
  if (right > LIMIT || top > LIMIT || width < MIN_INTERVAL || height < MIN_INTERVAL) {
    throw new Error("蒙版坐标超出面片的局部范围，或宽高小于 0.01 m");
  }
  return { x, y, width, height };
}

function normalizePanelMasks(raw) {
  if (raw === undefined) return [];
  if (!Array.isArray(raw) || raw.length > MAX_PANEL_MASKS) {
    throw new Error(`每个面片最多可设置 ${MAX_PANEL_MASKS} 个矩形蒙版`);
  }
  return raw.map(normalizePanelMask);
}

export function panelMaskContains(part, x, y) {
  if (part?.kind !== "panel" || !part.panelMasks?.length) return true;
  return part.panelMasks.some(rect => x >= rect.x && x <= rect.x + rect.width &&
    y >= rect.y && y <= rect.y + rect.height);
}

function panelVertexIndex(part, id) {
  return part?.kind === "panel" ? part.vertices.findIndex(vertex => vertex.id === id) : -1;
}

export function movePanelVertex(part, id, x, y) {
  const index = panelVertexIndex(part, id);
  if (index < 0 || ![x, y].every(value => Number.isFinite(value) && Math.abs(value) <= LIMIT)) return false;
  const positions = part.vertices.slice();
  const vertex = part.vertices[index];
  positions[index] = { ...vertex, x: tidy(x), y: tidy(y) };
  if (!simplePanel(positions)) return false;
  Object.assign(vertex, positions[index]);
  return true;
}

export function splitPanelEdge(part, id) {
  const index = panelVertexIndex(part, id);
  if (index < 0 || part.vertices.length >= MAX_PANEL_VERTICES) return null;
  const a = part.vertices[index], b = part.vertices[(index + 1) % part.vertices.length];
  const vertex = { id: createId(), x: tidy((a.x + b.x) / 2), y: tidy((a.y + b.y) / 2), feather: a.feather };
  const positions = part.vertices.slice();
  positions.splice(index + 1, 0, vertex);
  if (!simplePanel(positions)) return null;
  part.vertices.splice(index + 1, 0, vertex);
  return vertex;
}

export function removePanelVertex(part, id) {
  const index = panelVertexIndex(part, id);
  if (index < 0 || part.vertices.length <= 3) return false;
  const positions = part.vertices.filter((_, position) => position !== index);
  if (!simplePanel(positions)) return false;
  part.vertices.splice(index, 1);
  return true;
}

export function setPanelFeather(part, id, distance) {
  const index = panelVertexIndex(part, id);
  if (index < 0 || !Number.isFinite(distance) || distance < 0 || distance > MAX_PANEL_FEATHER) return false;
  part.vertices[index].feather = tidy(distance);
  return true;
}

export function pipeEndCap(part) {
  const root = part?.profile?.[0];
  if (part?.kind !== "pipe" || part.endCap !== "round" || !root) return null;
  const diameter = clamp(part.endDiameter ?? 1.5 * root.width, root.width, LIMIT);
  return { x: 0, y: root.y, radius: diameter / 2 };
}

export function barePipeTip(part) {
  const root = part?.profile?.[0];
  if (part?.kind !== "pipe" || part.endCap !== "nose" || !root) return null;
  return { x: 0, y: root.y, radius: root.width / 2 };
}

export function pipeBendLimit(part) {
  if (part?.kind !== "pipe" || !(part.profile?.length >= 2)) return 0;
  const length = part.profile.at(-1).y - part.profile[0].y;
  const halfWidth = Math.max(...part.profile.map(section => section.width)) / 2;
  if (!(length > 0) || !(halfWidth > 0)) return 0;
  // Keep the inner edge away from the center of curvature so the pipe can
  // be mapped back to its straight profile. Round down to project precision.
  const limit = Math.min(MAX_PIPE_BEND, .9 * length / (halfWidth * RAD_PER_DEGREE));
  return Math.floor(limit * 10000) / 10000;
}

export function pipeBend(part) {
  if (part?.kind !== "pipe") return 0;
  const limit = pipeBendLimit(part);
  return clamp(Number.isFinite(part.bend) ? part.bend : DEFAULT_PIPE_BEND, -limit, limit);
}

function pipeCurve(part) {
  const angle = pipeBend(part);
  if (!angle) return null;
  const y0 = part.profile[0].y;
  const k = angle * RAD_PER_DEGREE / (part.profile.at(-1).y - y0);
  return k ? { y0, k } : null;
}

function bendLocal({ x, y }, { y0, k }) {
  const angle = k * (y - y0);
  const sin = Math.sin(angle);
  const halfSin = Math.sin(angle / 2);
  return { x: 2 * halfSin * halfSin / k + x * Math.cos(angle), y: y0 + sin / k - x * sin };
}

export function bendPoint(part, point) {
  const curve = pipeCurve(part);
  return curve ? bendLocal(point, curve) : point;
}

export function unbendInto(k, y0, x, y, target) {
  if (!k) {
    target.x = x;
    target.y = y;
    return target;
  }
  const offsetY = y - y0;
  const radialX = 1 - k * x;
  const radialY = k * offsetY;
  const radial = Math.hypot(radialX, radialY);
  const angle = Math.atan2(radialY, radialX);
  // Rationalized form of (1 - radial) / k avoids subtraction near zero bend.
  target.x = (2 * x - k * (x * x + offsetY * offsetY)) / (1 + radial);
  target.y = y0 + angle / k;
  return target;
}

export function unbendPoint(part, point) {
  const curve = pipeCurve(part);
  return curve ? unbendInto(curve.k, curve.y0, point.x, point.y, {}) : point;
}

export function partHull(part) {
  if (part?.kind === "panel") return part.vertices.map(({ x, y }) => ({ x, y }));
  const profile = part?.profile ?? [];
  if (!profile.length) return [];
  const curve = pipeCurve(part);
  const left = [], right = [];
  function addSection(y, width) {
    const a = { x: -width / 2, y };
    const b = { x: width / 2, y };
    left.push(curve ? bendLocal(a, curve) : a);
    right.push(curve ? bendLocal(b, curve) : b);
  }
  addSection(profile[0].y, profile[0].width);
  for (let i = 1; i < profile.length; i++) {
    const previous = profile[i - 1];
    const next = profile[i];
    if (curve) {
      const height = next.y - previous.y;
      const steps = Math.ceil(Math.abs(curve.k * height) / RAD_PER_DEGREE);
      for (let step = 1; step < steps; step++) {
        const t = step / steps;
        addSection(previous.y + t * height, previous.width + t * (next.width - previous.width));
      }
    }
    addSection(next.y, next.width);
  }
  return left.concat(right.reverse());
}

export function partContour(part) {
  const contour = partHull(part);
  const tip = barePipeTip(part);
  if (tip) {
    // The straight ends of the arc are already the two root hull vertices.
    for (let degrees = 1; degrees < 180; degrees++) {
      const angle = degrees * RAD_PER_DEGREE;
      contour.push({
        x: tip.x + tip.radius * Math.cos(angle),
        y: tip.y - tip.radius * Math.sin(angle),
      });
    }
  }
  return contour;
}

export function dockingEdges(part) {
  const edges = [];
  function world({ x, y }) {
    return toComponentWorld(part, { x: part.reflected ? -x : x, y });
  }
  function add(edge, a, b, winding = -1) {
    a = bendPoint(part, a);
    b = bendPoint(part, b);
    const dx = b.x - a.x, dy = b.y - a.y;
    const width = Math.hypot(dx, dy);
    if (width < MIN_INTERVAL - PANEL_EPSILON) return;
    const start = world(a), end = world(b);
    const outward = toComponentWorld({ x: 0, y: 0, rotation: part.rotation }, {
      x: (part.reflected ? -1 : 1) * winding * dy / width, y: -winding * dx / width,
    });
    edges.push({ edge, start, end, normal: outward, width });
  }
  if (part.kind === "panel") {
    const vertices = part.vertices;
    const winding = Math.sign(vertices.reduce((sum, a, index) => {
      const b = vertices[(index + 1) % vertices.length];
      return sum + a.x * b.y - a.y * b.x;
    }, 0));
    for (const [index, from] of vertices.entries()) {
      const to = vertices[(index + 1) % vertices.length];
      add({ kind: "panel", from: from.id, to: to.id }, from, to, winding);
    }
    return edges;
  }
  const profile = part.profile;
  const first = profile[0], last = profile.at(-1);
  const at = (station, sign) => ({ x: sign * station.width / 2, y: station.y });
  add({ kind: "profile", side: "top" }, at(last, -1), at(last, 1));
  if (!pipeEndCap(part) && !barePipeTip(part)) {
    add({ kind: "profile", side: "bottom" }, at(first, 1), at(first, -1));
  }
  if (!pipeBend(part)) {
    for (let index = 1; index < profile.length; index++) {
      const a = profile[index - 1], b = profile[index];
      const endpoints = { kind: "profile", from: a.id, to: b.id };
      add({ ...endpoints, side: "left" }, at(a, -1), at(b, -1));
      add({ ...endpoints, side: "right" }, at(b, 1), at(a, 1));
    }
  }
  return edges;
}

export function resolveContourEdge(project, component, face, instances) {
  if (!face || !component.memberIds.includes(face.partId)) return;
  const instance = (instances ?? partInstances(project)).find(part =>
    part.id === face.partId && Boolean(part.reflected) === face.reflected);
  if (!instance) return;
  const matching = dockingEdges(instance).find(({ edge }) =>
    edge.kind === face.edge.kind && edge.side === face.edge.side &&
    edge.from === face.edge.from && edge.to === face.edge.to);
  if (matching) return { ...matching, part: instance, partName: instance.name, reflected: face.reflected };
}

export function resolveDockingFace(project, component, instances) {
  const docking = component?.gameModules?.docking;
  return docking?.edge ? resolveAttachmentSegment(component, docking.edge)
    : resolveContourEdge(project, component, docking?.face, instances);
}

export function resolveDockingFaces(project, component) {
  const module = component?.gameModules?.docking;
  if (!module?.face && !module?.edge && !module?.faces?.length) return [];
  const instances = module.face || module.faces?.length ? partInstances(project) : undefined;
  const primary = resolveDockingFace(project, component, instances);
  const additional = (module.faces ?? []).flatMap(ref => {
    const face = resolveContourEdge(project, component, ref, instances);
    return face ? [{ ...face, ref }] : [];
  });
  return [primary, ...additional].filter(Boolean);
}

function resolveAttachmentSegment(component, segment) {
  const start = toComponentWorld(component, segment.start), end = toComponentWorld(component, segment.end);
  const dx = end.x - start.x, dy = end.y - start.y, width = Math.hypot(dx, dy);
  const outward = segment.normal && toComponentWorld(component, segment.normal);
  const normal = outward ? { x: outward.x - component.x, y: outward.y - component.y }
    : { x: -dy / width, y: dx / width };
  return { start, end, normal, width, partName: "装配连接边", nativeWithoutNormal: !outward };
}

export function resolveAttachmentEdges(project, component) {
  const references = component?.attachments?.edges;
  if (!references?.length) return [];
  let instances;
  return references.map(ref => ref.start ? resolveAttachmentSegment(component, ref)
    : resolveContourEdge(project, component, ref, instances ??= partInstances(project)));
}

function circleEdgeArea(start, end, radiusSquared) {
  const dx = end.x - start.x;
  const dy = end.y - start.y;
  const lengthSquared = dx * dx + dy * dy;
  if (!lengthSquared) return 0;

  const cuts = [0];
  const cross = start.x * dy - start.y * dx;
  const chordSquared = (radiusSquared - cross * cross / lengthSquared) / lengthSquared;
  if (chordSquared > 0) {
    const center = -(start.x * dx + start.y * dy) / lengthSquared;
    const halfChord = Math.sqrt(chordSquared);
    for (const t of [center - halfChord, center + halfChord]) {
      if (t > 0 && t < 1) cuts.push(t);
    }
  }
  cuts.push(1);

  // Sections inside the circle add a triangle. Sections outside add a sector.
  let area = 0;
  for (let i = 1; i < cuts.length; i++) {
    const from = cuts[i - 1];
    const to = cuts[i];
    const midX = start.x + dx * (from + to) / 2;
    const midY = start.y + dy * (from + to) / 2;
    const wedge = cross * (to - from);
    if (midX * midX + midY * midY < radiusSquared) {
      area += wedge / 2;
    } else {
      const dot = (start.x + from * dx) * (start.x + to * dx) +
        (start.y + from * dy) * (start.y + to * dy);
      area += radiusSquared * Math.atan2(wedge, dot) / 2;
    }
  }
  return area;
}

export function partArea(part) {
  if (part?.kind === "panel") return panelArea(part.vertices);
  const profile = part?.profile ?? [];
  const tube = profile.slice(1).reduce((sum, top, index) => {
    const bottom = profile[index];
    return sum + (bottom.width + top.width) * (top.y - bottom.y) / 2;
  }, 0);
  const tip = barePipeTip(part);
  if (tip) return tube + Math.PI * tip.radius * tip.radius / 2;

  const cap = pipeEndCap(part);
  if (!cap) return tube;

  const radiusSquared = cap.radius * cap.radius;
  const disk = Math.PI * radiusSquared;
  const hull = partHull(part).map(({ x, y }) => ({ x: x - cap.x, y: y - cap.y }));
  const signedOverlap = hull.reduce((sum, point, index) =>
    sum + circleEdgeArea(point, hull[(index + 1) % hull.length], radiusSquared), 0);
  return tube + disk - Math.min(tube, disk, Math.abs(signedOverlap));
}

export function validateImageSource(src, maxBytes = MAX_IMAGE_BYTES) {
  if (!Number.isSafeInteger(maxBytes) || maxBytes < 1) throw new Error("图片大小上限无效");
  if (typeof src !== "string") throw new Error("缺少图像数据");
  const header = /^data:image\/(png|jpeg|webp);base64,/.exec(src);
  if (!header) throw new Error("只接受内嵌 PNG、JPEG 或 WebP 图片");
  const data = src.slice(header[0].length);
  const padding = data.endsWith("==") ? 2 : Number(data.endsWith("="));
  if ((data.length / 4) * 3 - padding > maxBytes) throw new Error(`图片超过 ${maxBytes / 1024} KiB`);
  if (data.length < 16 || data.length % 4 || !/^[A-Za-z0-9+/]+={0,2}$/.test(data) || /\s/.test(data)) {
    throw new Error("图像数据格式无效");
  }

  const signature = atob(data.slice(0, 16));
  const valid = {
    png: signature.startsWith("\x89PNG\r\n\x1a\n"),
    jpeg: signature.startsWith("\xff\xd8\xff"),
    webp: signature.startsWith("RIFF") && signature.slice(8, 12) === "WEBP",
  };
  if (!valid[header[1]]) throw new Error("图像数据与声明格式不符");
  return src;
}

function normalizeReference(raw) {
  if (!raw || typeof raw !== "object" || Array.isArray(raw) ||
      (raw.visible !== undefined && typeof raw.visible !== "boolean")) {
    throw new Error("参考图设置无效");
  }
  return {
    src: validateImageSource(raw.src, MAX_REFERENCE_BYTES),
    name: label(raw.name, "参考图"),
    x: number(raw.x, -LIMIT, LIMIT), y: number(raw.y, -LIMIT, LIMIT),
    width: number(raw.width, .005, 2 * LIMIT), height: number(raw.height, .005, 2 * LIMIT),
    rotation: number(raw.rotation === undefined ? 0 : raw.rotation, -360, 360),
    opacity: number(raw.opacity, 0, 1), visible: raw.visible ?? true,
  };
}

function normalizeSymmetry(raw) {
  if (!raw || typeof raw !== "object" || Array.isArray(raw) ||
      (raw.autoMirror !== undefined && typeof raw.autoMirror !== "boolean")) {
    throw new Error("镜像设置无效");
  }
  return {
    axisX: number(raw.axisX === undefined ? 0 : raw.axisX, -LIMIT, LIMIT),
    autoMirror: raw.autoMirror ?? false,
  };
}

function normalizeComponentSymmetry(raw) {
  if (!raw || typeof raw !== "object" || Array.isArray(raw)) {
    throw new Error("组件镜像设置无效");
  }
  return {
    axisX: number(raw.axisX === undefined ? 0 : raw.axisX, -2 * LIMIT, 2 * LIMIT),
    rotation: number(raw.rotation === undefined ? 0 : raw.rotation, -360, 360),
  };
}

function referenceablePartIds(parts, source) {
  const available = new Set(parts.map(part => part.id));
  const seen = new Set();
  for (const part of source) {
    if (seen.has(part.id)) available.delete(part.id);
    seen.add(part.id);
  }
  return available;
}

function normalizeGroups(raw, parts, source, getId) {
  if (!Array.isArray(raw) || raw.length > Math.floor(parts.length / 2)) {
    throw new Error("零件组合列表无效");
  }
  const available = referenceablePartIds(parts, source);
  return raw.map(group => {
    if (!Array.isArray(group?.memberIds) || group.memberIds.length < 2 ||
        group.memberIds.length > parts.length) {
      throw new Error("每个组合至少需要两个零件");
    }
    const memberIds = [...group.memberIds];
    if (memberIds.some(id => !available.delete(id))) {
      throw new Error("组合成员必须是唯一且存在的零件");
    }
    return {
      id: getId(group.id), name: label(group.name, "零件组合"), memberIds,
      x: number(group.x, -LIMIT, LIMIT), y: number(group.y, -LIMIT, LIMIT),
      rotation: number(group.rotation, -360, 360),
      ...(group.mirror === true ? { mirror: true } : {}),
    };
  });
}

function normalizePackGeometry(raw) {
  if (!raw || typeof raw !== "object" || Array.isArray(raw)) throw new Error("Pack 装配几何数据无效");
  const point = item => ({ x: number(item?.x, -3 * LIMIT, 3 * LIMIT), y: number(item?.y, -3 * LIMIT, 3 * LIMIT) });
  const polygon = items => {
    if (!Array.isArray(items) || items.length < 3 || items.length > 300) throw new Error("Pack 碰撞轮廓无效");
    return items.map(point);
  };
  const result = {};
  if (raw.origin !== undefined) result.origin = point(raw.origin);
  if (raw.collision !== undefined) result.collision = polygon(raw.collision);
  if (raw.collisionPieces !== undefined) {
    if (!Array.isArray(raw.collisionPieces) || raw.collisionPieces.length > 64) throw new Error("Pack 碰撞体列表无效");
    result.collisionPieces = raw.collisionPieces.map(polygon);
  }
  if (raw.mass !== undefined) result.mass = number(raw.mass, .001, 100000);
  if (raw.recoveryContact !== undefined) {
    const { role, trackId, boxes, mountOnly } = raw.recoveryContact ?? {};
    if (!["hook", "pad"].includes(role) || (role === "hook" && typeof trackId !== "string") ||
        (mountOnly !== undefined && (role !== "pad" || typeof mountOnly !== "boolean")) ||
        !Array.isArray(boxes) || boxes.length !== 2) throw new Error("回收碰撞设置无效");
    result.recoveryContact = {
      role, ...(role === "hook" ? { trackId } : {}),
      ...(mountOnly ? { mountOnly } : {}),
      boxes: boxes.map(box => ({ ...point(box), width: number(box?.width, .05, LIMIT),
        height: number(box?.height, .05, LIMIT) })),
    };
  }
  for (const [field, min, max] of [["bodySort", -16, 16], ["fairingExteriorSort", 0, 128], ["foregroundSort", 0, 128]]) {
    if (raw[field] === undefined) continue;
    if (!Number.isInteger(raw[field])) throw new Error("Pack 显示图层无效");
    result[field] = number(raw[field], min, max);
  }
  if (raw.foregroundPartIds !== undefined) {
    const ids = raw.foregroundPartIds;
    if (!Array.isArray(ids) || ids.length > MAX_PROJECT_PARTS || ids.some(id => typeof id !== "string") ||
        new Set(ids).size !== ids.length) throw new Error("Pack 前景零件列表无效");
    result.foregroundPartIds = [...ids];
  }
  if (raw.motionControls !== undefined) {
    if (!Array.isArray(raw.motionControls) || raw.motionControls.length > 16) throw new Error("Pack 动画控制列表无效");
    const assigned = new Set();
    const ids = new Set();
    result.motionControls = raw.motionControls.map(control => {
      const { id, name, trackIds, zones } = control ?? {};
      if (typeof id !== "string" || !/^[a-z][a-z0-9_]{0,31}$/.test(id) || ids.has(id) ||
          !Array.isArray(trackIds) || !trackIds.length || !Array.isArray(zones) || !zones.length || zones.length > 16) {
        throw new Error("Pack 动画控制设置无效");
      }
      ids.add(id);
      for (const trackId of trackIds) {
        if (typeof trackId !== "string" || assigned.has(trackId)) throw new Error("动画轨道只能分配给一个控制区域");
        assigned.add(trackId);
      }
      return { id, name: label(name, id), trackIds: [...trackIds], zones: zones.map(polygon) };
    });
  }
  if (raw.skipBuildCollider !== undefined) {
    if (typeof raw.skipBuildCollider !== "boolean") throw new Error("Pack 建造碰撞设置无效");
    result.skipBuildCollider = raw.skipBuildCollider;
  }
  return result;
}

function normalizeComponents(raw, project, source, getId) {
  if (!Array.isArray(raw)) throw new Error("组件列表无效");
  const available = referenceablePartIds(project.parts, source);
  const componentByPart = new Map();
  const components = raw.map(component => {
    if (!Array.isArray(component?.memberIds)) throw new Error("组件成员列表无效");
    const memberIds = [...component.memberIds];
    const entry = componentRecord(getId(component.id), component.name, memberIds,
      component.x, component.y, component.rotation);
    if (component.gameModules !== undefined) {
      const modules = normalizeGameModules(component.gameModules);
      if (Object.keys(modules).length) entry.gameModules = modules;
    }
    if (component.attachments !== undefined) {
      const attachments = normalizeAttachments(component.attachments);
      if (attachments.snaps.length || attachments.edges.length) entry.attachments = attachments;
    }
    if (component.packGeometry !== undefined) entry.packGeometry = normalizePackGeometry(component.packGeometry);
    if (component.symmetry !== undefined) entry.symmetry = normalizeComponentSymmetry(component.symmetry);
    if (component.hidden !== undefined && typeof component.hidden !== "boolean") {
      throw new Error("装配零件的隐藏状态无效");
    }
    if (component.hidden === true) entry.hidden = true;
    if (component.parentId != null) entry.parentId = component.parentId;
    for (const id of memberIds) {
      if (!available.delete(id)) throw new Error("组件成员必须是唯一且存在的零件");
      componentByPart.set(id, entry);
    }
    return entry;
  });
  if (!validParentLinks(componentParents(components))) {
    throw new Error("装配零件父级不存在或形成循环");
  }
  for (const group of project.groups ?? []) {
    const component = componentByPart.get(group.memberIds[0]);
    if (group.memberIds.some(id => componentByPart.get(id) !== component)) {
      throw new Error("编组成员必须位于同一组件，或全部未分配组件");
    }
  }
  return components;
}

function importAssemblyFolders(raw, project, getId) {
  if (!Array.isArray(raw.assemblyFolders)) throw new Error("装配文件夹列表无效");
  const folderIds = new Map();
  const folders = raw.assemblyFolders.map(folder => {
    if (!folder || typeof folder !== "object" || Array.isArray(folder)) throw new Error("装配文件夹无效");
    const id = getId(folder.id);
    if (typeof folder.id === "string" && folder.id.trim() && folder.id.length <= 128 && !folderIds.has(folder.id)) {
      folderIds.set(folder.id, id);
    }
    return { id, name: label(folder.name, "装配文件夹"),
      ...(folder.collapsed === true ? { collapsed: true } : {}),
      ...(folder.hidden === true ? { hidden: true } : {}) };
  });
  if (folders.length) project.assemblyFolders = folders;
  for (const [index, component] of (project.components ?? []).entries()) {
    const folderId = folderIds.get(raw.components[index].folderId);
    if (component.parentId == null && folderId !== undefined) component.folderId = folderId;
  }
}

function normalizeMaterial(raw, base, catalog) {
  const material = { ...base };
  for (const [key, collection] of Object.entries({ color: "colors", shape: "shapes", shadow: "shadows" })) {
    if (catalog[collection].some((entry) => entry.id === raw?.[key]) ||
        (key === "shadow" && ["auto", "none"].includes(raw?.shadow))) material[key] = raw[key];
  }
  if (isHex(raw?.tint)) material.tint = raw.tint;
  if (raw?.intensity != null) material.intensity = number(raw.intensity, 0, 2.5);
  if (typeof raw?.flipX === "boolean") material.flipX = raw.flipX;
  else delete material.flipX;
  return material;
}

function normalizeMirrorMaterial(part, catalog) {
  const { mirrorMaterial, mirrorShadow } = part;
  let raw = mirrorMaterial;
  if (raw === undefined && mirrorShadow) {
    const { shadow, intensity, flipX } = mirrorShadow;
    raw = { shadow, intensity, flipX };
  }
  if (!raw || typeof raw !== "object" || Array.isArray(raw)) return;
  const settings = normalizeMaterial(raw, {}, catalog);
  if (raw.follow === true) settings.follow = true;
  if (mirrorMaterial !== undefined || Object.keys(settings).length) return settings;
}

function normalizePanelVertices(raw, getId) {
  if (!Array.isArray(raw) || raw.length < 3 || raw.length > MAX_PANEL_VERTICES) {
    throw new Error(`面片需要 3 到 ${MAX_PANEL_VERTICES} 个顶点`);
  }
  const vertices = raw.map(vertex => ({
    id: getId(vertex?.id),
    x: number(vertex?.x, -LIMIT, LIMIT),
    y: number(vertex?.y, -LIMIT, LIMIT),
    feather: number(vertex?.feather ?? 0, 0, MAX_PANEL_FEATHER),
  }));
  if (!simplePanel(vertices)) throw new Error("面片轮廓不能相交、重叠或含有短于 0.01 m 的边");
  return vertices;
}

function normalizeDecal(decal, getId) {
  if (!["rect", "ellipse", "line", "image", "stroke"].includes(decal?.type)) throw new Error("未知表面图形");
  const minSize = { line: -LIMIT, stroke: 0 }[decal.type] ?? .005;
  const maxSize = decal.type === "stroke" ? 2 * LIMIT : LIMIT;
  const common = { id: getId(decal.id), type: decal.type,
    x: number(decal.x, -LIMIT, LIMIT), y: number(decal.y, -LIMIT, LIMIT),
    width: number(decal.width, minSize, maxSize), height: number(decal.height, minSize, maxSize),
    rotation: number(decal.rotation ?? 0, -360, 360), opacity: number(decal.opacity ?? 1, 0, 1),
  };
  if (decal.type === "image") {
    return { ...common, src: validateImageSource(decal.src), name: label(decal.name, "图片贴花") };
  }
  const vector = { ...common, color: isHex(decal.color) ? decal.color : "#47647c",
    lineWidth: number(decal.lineWidth ?? .035, .005, 5) };
  if (decal.type === "stroke") {
    if (!Array.isArray(decal.points) || !decal.points.length || decal.points.length > MAX_STROKE_POINTS) {
      throw new Error(`每笔需要 1 到 ${MAX_STROKE_POINTS} 个点`);
    }
    vector.points = decal.points.map((point) => ({
      x: number(point?.x, -LIMIT, LIMIT), y: number(point?.y, -LIMIT, LIMIT),
    }));
  }
  return vector;
}

export function importDecal(raw) {
  return normalizeDecal(raw, createId);
}

function normalizeRecoveryCable(raw) {
  const validId = id => typeof id === "string" && id.trim().length > 0 && id.length <= 128;
  if (raw?.version !== 1) return;
  const { shipComponentId, cableComponentId, hookComponentId, stageComponentIds,
    deckPartId, ropePartId, anchorPartIds } = raw;
  if (![shipComponentId, cableComponentId, hookComponentId, deckPartId, ropePartId].every(validId) ||
      !Array.isArray(stageComponentIds) || !stageComponentIds.length || stageComponentIds.length > MAX_PROJECT_PARTS ||
      !stageComponentIds.every(validId) || !Array.isArray(anchorPartIds) || anchorPartIds.length !== 2 ||
      !anchorPartIds.every(validId) || new Set(anchorPartIds).size !== 2) return;
  if (new Set([shipComponentId, cableComponentId, hookComponentId]).size !== 3 ||
      new Set([deckPartId, ropePartId, ...anchorPartIds]).size !== 4 ||
      stageComponentIds.includes(shipComponentId) || stageComponentIds.includes(cableComponentId)) return;
  const tuning = {};
  for (const [key, [fallback, min, max]] of Object.entries(RECOVERY_TUNING)) {
    const value = raw.tuning?.[key];
    tuning[key] = Number.isFinite(value) ? tidy(clamp(value, min, max)) : fallback;
  }
  return { version: 1, ...(raw.artworkVersion === 2 ? { artworkVersion: 2 } : {}),
    shipComponentId, cableComponentId, hookComponentId,
    stageComponentIds: [...new Set(stageComponentIds)], deckPartId, ropePartId, anchorPartIds: [...anchorPartIds], tuning };
}

function normalizePart(raw, catalog, getId) {
  if (!Array.isArray(raw?.profile) || raw.profile.length < 2 || raw.profile.length > 300) {
    throw new Error("每个零件需要 2 到 300 个截面");
  }
  const id = getId(raw.id);
  const material = normalizeMaterial(raw.material, defaultMaterial(catalog), catalog);
  const mirrorMaterial = normalizeMirrorMaterial(raw, catalog);
  const profile = raw.profile.map((station) => ({ id: getId(station?.id),
    y: number(station?.y, -LIMIT, LIMIT), width: number(station?.width, .02, LIMIT),
    ...(station?.material ? { material: normalizeMaterial(station.material, material, catalog) } : {}),
  })).sort((a, b) => a.y - b.y);
  if (profile.some((p, i) => i && p.y - profile[i - 1].y < MIN_INTERVAL - 1e-8)) {
    throw new Error("各截面间距须至少为 0.01 m");
  }
  if (!Array.isArray(raw.decals) || raw.decals.length > 250) throw new Error("表面图形列表无效");
  const decals = raw.decals.map(decal => normalizeDecal(decal, getId));
  const axis = raw.mirrorAxis;
  if (axis !== undefined && (!Number.isFinite(axis?.axisX) || !Number.isFinite(axis?.rotation) ||
      Math.abs(axis.rotation) > 360 || !Number.isFinite(2 * axis.axisX))) {
    throw new Error("油箱镜像轴无效");
  }
  const panelMasks = raw.kind === "panel" ? normalizePanelMasks(raw.panelMasks) : [];
  return setPipeShape({
    id, name: label(raw.name, raw.kind === "fairing" ? "整流罩" : "未命名零件"),
    x: number(raw.x ?? 0, -LIMIT, LIMIT), y: number(raw.y ?? 0, -LIMIT, LIMIT),
    rotation: number(raw.rotation ?? 0, -360, 360), profile, material, decals,
    ...(raw.kind === "fairing" ? { kind: "fairing" } : {}),
    ...(raw.kind === "panel" ? { kind: "panel", vertices: normalizePanelVertices(raw.vertices, getId) } : {}),
    ...(panelMasks.length ? { panelMasks } : {}),
    ...(raw.mirror === true ? { mirror: true } : {}),
    ...(mirrorMaterial ? { mirrorMaterial } : {}),
    ...(axis ? { mirrorAxis: { axisX: axis.axisX, rotation: axis.rotation } } : {}),
    ...(raw.front === true ? { front: true } : {}),
  }, raw);
}

export function importProject(raw, catalog) {
  let source;
  if (raw?.version === 1) {
    source = [{ name: raw.name, profile: raw.profile, material: raw.material, decals: raw.decals }];
  } else if (raw?.version === 2 && Array.isArray(raw.parts)) {
    if (raw.parts.length > MAX_PROJECT_PARTS) throw new Error(`一个项目最多 ${MAX_PROJECT_PARTS} 个油箱`);
    source = raw.parts;
  } else {
    throw new Error("需要本编辑器导出的版本 1 或 2 项目");
  }

  const ids = new Set();
  const getId = (value) => {
    let id = typeof value === "string" && value.trim() && value.length <= 128 ? value : createId();
    while (ids.has(id)) id = createId();
    ids.add(id);
    return id;
  };
  const parts = source.map((part) => normalizePart(part, catalog, getId));
  const name = label(raw.name, raw.version === 1 ? "未命名零件" : "未命名项目");
  const project = { version: 2, name, parts };
  if (raw.version === 2 && raw.customLayerOrder === true) project.customLayerOrder = true;
  if (raw.version === 2 && raw.decalsOnTop === false) project.decalsOnTop = false;
  if (raw.version === 2 && raw.reference !== undefined) project.reference = normalizeReference(raw.reference);
  if (raw.version === 2 && raw.symmetry !== undefined) project.symmetry = normalizeSymmetry(raw.symmetry);
  if (raw.version === 2 && raw.groups !== undefined) {
    const groups = normalizeGroups(raw.groups, parts, source, getId);
    if (groups.length) project.groups = groups;
  }
  if (raw.version === 2 && raw.components !== undefined) {
    const components = normalizeComponents(raw.components, project, source, getId);
    if (components.length) project.components = components;
  }
  if (raw.version === 2 && raw.assemblyFolders !== undefined) importAssemblyFolders(raw, project, getId);
  if (raw.version === 2 && raw.animation !== undefined) {
    project.animation = normalizeAnimation(raw.animation, project.components ?? []);
    effectiveAnimation(project);
  }
  if (raw.version === 2) {
    const recoveryCable = normalizeRecoveryCable(raw.recoveryCable);
    if (recoveryCable) project.recoveryCable = recoveryCable;
  }
  pruneModuleGeometry(project);
  return project;
}

function openDraftDatabase() {
  return new Promise((resolve, reject) => {
    const request = indexedDB.open(STORAGE_KEY, 1);
    request.onupgradeneeded = () => request.result.createObjectStore(DRAFT_STORE);
    request.onsuccess = () => {
      const database = request.result;
      database.onversionchange = () => database.close();
      resolve(database);
    };
    request.onerror = () => reject(request.error);
  });
}

function readDraft(database) {
  return new Promise((resolve, reject) => {
    const request = database.transaction(DRAFT_STORE).objectStore(DRAFT_STORE).get(CURRENT_DRAFT);
    request.onsuccess = () => resolve(request.result);
    request.onerror = () => reject(request.error);
  });
}

function writeDraft(database, serialized) {
  return new Promise((resolve, reject) => {
    const transaction = database.transaction(DRAFT_STORE, "readwrite", { durability: "strict" });
    transaction.oncomplete = resolve;
    transaction.onabort = () => reject(transaction.error);
    transaction.objectStore(DRAFT_STORE).put(serialized, CURRENT_DRAFT);
  });
}

export async function makeHistory(catalog, notify) {
  let project = newProject(catalog);
  const undo = [], redo = [];
  const database = await openDraftDatabase().catch(() => undefined);
  let saveProblem = null;
  const reportSaveProblem = (message) => {
    if (saveProblem !== message) notify(message);
    saveProblem = message;
  };
  const save = (serialized = JSON.stringify(project)) => {
    if (database) {
      writeDraft(database, serialized).then(() => { saveProblem = null; }, () => {
        reportSaveProblem("项目自动保存失败，请导出 JSON 项目");
      });
      return;
    }
    if (storageBytes(serialized) > LEGACY_AUTOSAVE_BYTES) {
      reportSaveProblem("项目超过备用自动保存容量，请导出 JSON 项目");
      return;
    }
    try {
      localStorage.setItem(STORAGE_KEY, serialized);
      saveProblem = null;
    } catch {
      reportSaveProblem("浏览器无法自动保存，请导出 JSON 项目");
    }
  };
  try {
    const storedDraft = database ? await readDraft(database) : undefined;
    const stored = storedDraft ?? localStorage.getItem(STORAGE_KEY);
    if (stored) {
      const previous = JSON.parse(stored);
      project = importProject(previous, catalog);
      if (previous.version === 1 || (database && storedDraft === undefined)) save();
    }
  } catch {
    notify("上次项目无法恢复，已打开油箱模板");
  }
  return {
    get project() { return project; },
    get canUndo() { return Boolean(undo.length); },
    get canRedo() { return Boolean(redo.length); },
    get snapshot() { return structuredClone(project); },
    replace(value) { project = value; },
    commit(previous) {
      pruneModuleGeometry(project);
      const serialized = JSON.stringify(project);
      if (serialized === JSON.stringify(previous)) return;
      undo.push(previous);
      if (undo.length > 80) undo.shift();
      redo.length = 0;
      save(serialized);
    },
    step(forward) {
      const from = forward ? redo : undo;
      const to = forward ? undo : redo;
      if (!from.length) return;
      to.push(project);
      project = from.pop();
      save();
    },
  };
}

export function profileWidth(profile, y) {
  const next = profile.findIndex((station) => station.y >= y);
  if (next < 0) return profile.at(-1).width;
  if (next === 0) return profile[0].width;
  const a = profile[next - 1], b = profile[next];
  return a.width + (b.width - a.width) * (y - a.y) / (b.y - a.y);
}

export function updateStation(profile, station, y, width) {
  const index = profile.indexOf(station);
  const lower = index ? profile[index - 1].y + MIN_INTERVAL : -LIMIT;
  const upper = index < profile.length - 1 ? profile[index + 1].y - MIN_INTERVAL : LIMIT;
  if (Number.isFinite(y)) station.y = tidy(clamp(y, lower, upper));
  if (Number.isFinite(width)) station.width = tidy(clamp(width, .02, LIMIT));
}

export function download(blob, name) {
  const url = URL.createObjectURL(blob);
  const anchor = document.createElement("a");
  anchor.href = url;
  anchor.download = name;
  const native = window.chrome?.webview;
  if (!native) {
    anchor.click();
    setTimeout(() => URL.revokeObjectURL(url), 1000);
    return;
  }

  return new Promise((resolve, reject) => {
    const cleanup = () => {
      native.removeEventListener("message", receive);
      URL.revokeObjectURL(url);
    };
    function receive({ data }) {
      if (data?.type !== "editor-download-result" || data.id !== url) return;
      cleanup();
      if (data.ok || data.canceled) resolve(data);
      else reject(new Error(data.message || "无法写入文件"));
    }
    native.addEventListener("message", receive);
    try { anchor.click(); }
    catch (error) {
      cleanup();
      reject(error);
    }
  });
}
