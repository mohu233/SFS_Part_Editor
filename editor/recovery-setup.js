import {
  componentSubtree, createComponent, createId, createTank, effectiveAnimation, LIMIT,
  MAX_PROJECT_PARTS, partContour, partInstances, RECOVERY_TUNING, tidy,
} from "./project.js";
import { toComponentLocal, toComponentWorld } from "./game-modules.js";
import { mirrorHingeFrame, mirrorHingeTrack, poseOffset, resolveSequence, sampleAnimation } from "./solar-model.js";

const artworkVersion = 2;
const originalBoatParts = new Set([
  "船体", "船体标线", "甲板着陆标线", "左侧支架", "右侧支架", "左侧支座", "右侧支座",
]);

function instanceContour(part) {
  return partContour(part).map(({ x, y }) => toComponentWorld(part, { x: part.reflected ? -x : x, y }));
}

function boundsOf(polygons) {
  const bounds = { minX: Infinity, minY: Infinity, maxX: -Infinity, maxY: -Infinity };
  for (const polygon of polygons) for (const { x, y } of polygon) {
    bounds.minX = Math.min(bounds.minX, x);
    bounds.minY = Math.min(bounds.minY, y);
    bounds.maxX = Math.max(bounds.maxX, x);
    bounds.maxY = Math.max(bounds.maxY, y);
  }
  return bounds;
}

function memberIds(components) {
  return new Set(components.flatMap(component => component.memberIds));
}

function selectedInstances(instances, ids) {
  return instances.filter(part => ids.has(part.id));
}

function posedHook(part, contour, track, frame) {
  if (part.reflected) {
    const rotation = part.mirrorAngle;
    const radians = rotation * Math.PI / 180;
    const axis = { rotation, cos: Math.cos(radians), sin: Math.sin(radians), distance: part.mirrorDistance };
    const mirroredTrack = mirrorHingeTrack(track, axis);
    frame = mirrorHingeFrame(frame, track, mirroredTrack, axis);
    track = mirroredTrack;
  }
  return contour.map(({ x, y }) => {
    const offset = poseOffset(frame, x - track.x, y - track.y);
    return { x: frame.x + offset.x, y: frame.y + offset.y };
  });
}

function subjectGeometry(project, stageIds, hookId, instances) {
  const hook = project.components?.find(component => component.id === hookId);
  const stageComponents = [...new Map(stageIds.flatMap(id => componentSubtree(project, id))
    .map(component => [component.id, component])).values()];
  const stageIdsSet = memberIds(stageComponents);
  const hookIds = memberIds(componentSubtree(project, hook));
  const stage = selectedInstances(instances, stageIdsSet);
  const hookParts = selectedInstances(stage, hookIds);
  const bodyBounds = boundsOf(stage.filter(part => !hookIds.has(part.id)).map(instanceContour));
  if (stage.length === hookParts.length || !Number.isFinite(bodyBounds.minY) || !hookParts.length) {
    throw new Error("回收预览需要芯级和抓钩的轮廓");
  }
  const motion = resolveSequence(effectiveAnimation(project));
  const track = motion?.tracks.find(item => item.componentId === hook.id);
  if (!track?.keys.length) throw new Error("请先为抓钩设置展开动画");
  const frame = sampleAnimation(motion, track.keys.at(-1).t).get(hook.id);
  if (!frame.visible) throw new Error("抓钩在动画结束时需要可见");
  const worldPoses = hookParts.map(part => {
    const contour = instanceContour(part);
    return { contour, deployed: posedHook(part, contour, track, frame) };
  });
  const stageOrigin = { x: hook.x, y: (bodyBounds.minY + bodyBounds.maxY) / 2 };
  const toStageLocal = ({ x, y }) => ({ x: tidy(x - stageOrigin.x), y: tidy(y - stageOrigin.y) });
  const hooks = [-1, 1].map(side => {
    const edge = worldPoses.flatMap(({ contour, deployed }) => contour.map((point, index) =>
      ({ point, deployed: deployed[index] }))).filter(({ point }) => side * (point.x - hook.x) > 0);
    if (!edge.length) throw new Error("回收预览需要左右两侧的抓钩");
    // Both loop tips lie at the top of their authored hook, before the linkage folds down.
    const top = edge.reduce((value, { point }) => Math.max(value, point.y), -Infinity);
    const mouth = boundsOf([edge.filter(({ point }) => point.y >= top - 0.25).map(item => item.deployed)]);
    return toStageLocal({ x: (mouth.minX + mouth.maxX) / 2, y: (mouth.minY + mouth.maxY) / 2 });
  }).sort((left, right) => left.x - right.x);
  if (hooks[0].x + stageOrigin.x >= bodyBounds.minX || hooks[1].x + stageOrigin.x <= bodyBounds.maxX) {
    throw new Error("展开后的两个抓钩需要伸出箭体两侧");
  }
  return {
    stagePartIds: [...stageIdsSet], hookPartIds: [...hookIds], stageOrigin, hooks, bodyBounds,
    hookPolygons: worldPoses.map(({ deployed }) => deployed.map(toStageLocal)),
    keel: tidy(stageOrigin.y - bodyBounds.minY),
  };
}

function panel(catalog, origin, name, color, corners, front = false) {
  const bounds = boundsOf([corners.map(([x, y]) => ({ x, y }))]);
  const center = { x: (bounds.minX + bounds.maxX) / 2, y: (bounds.minY + bounds.maxY) / 2 };
  const pivot = toComponentWorld(origin, center);
  const part = createTank(catalog, {
    kind: "panel", name, ...pivot, rotation: origin.rotation, front,
    width: bounds.maxX - bounds.minX, height: bounds.maxY - bounds.minY,
  });
  part.vertices = corners.map(([x, y]) => ({
    id: createId(), x: tidy(x - center.x), y: tidy(y - center.y), feather: 0,
  }));
  part.material = { ...part.material, color: "Color_White", shape: "Flat", shadow: "none", tint: color };
  return part;
}

function rectangle(left, bottom, right, top) {
  return [[left, bottom], [left, top], [right, top], [right, bottom]];
}

function beam(x0, y0, x1, y1, width) {
  const length = Math.hypot(x1 - x0, y1 - y0);
  const dx = (y0 - y1) * width / (2 * length), dy = (x1 - x0) * width / (2 * length);
  return [[x0 + dx, y0 + dy], [x1 + dx, y1 + dy], [x1 - dx, y1 - dy], [x0 - dx, y0 - dy]];
}

function boatArt(catalog, geometry, existingSite, installed) {
  const { bodyBounds, hooks, keel } = geometry;
  const span = Math.max(13, Math.ceil(Math.max(...hooks.map(point => Math.abs(point.x))) + 4));
  const height = tidy(Math.max(...hooks.map(point => point.y)) + keel + 7);
  const [leftAnchor, rightAnchor] = installed?.anchors ?? [{ x: -span, y: height }, { x: span, y: height }];
  const deckY = installed?.deckY ?? 0;
  const port = leftAnchor.x - 7.2, starboard = rightAnchor.x + 13.6;
  const right = bodyBounds.maxX - port + 4.5, left = bodyBounds.minX - starboard - 4.5;
  const origin = existingSite ?? { x: right + starboard <= LIMIT ? right : left, y: bodyBounds.minY, rotation: 0 };
  const roof = Math.max(leftAnchor.y, rightAnchor.y) - deckY + 1.25;
  if (Math.abs(origin.x) > LIMIT || Math.abs(origin.y) > LIMIT || roof > LIMIT || starboard - port > LIMIT) {
    throw new Error("画布没有容纳回收船和拦阻索支架的空间");
  }
  const base = [];
  const create = (name, color, points, front = false) => panel(catalog, origin, name, color,
    points.map(([x, y]) => [x, y + deckY]), front);
  const add = (name, color, corners) => base.push(create(name, color, corners));
  const box = (name, color, x0, y0, x1, y1) => add(name, color, rectangle(x0, y0, x1, y1));
  const steel = "#222d36", steelEdge = "#4d626d", rearSteel = "#344854";
  const deckWhite = "#dae2e1", navy = "#1b3d59", red = "#b6492f";
  const a = leftAnchor.x, b = rightAnchor.x;

  // Rear face appears through the aperture. Its cables are thin so the recovery path stays legible.
  for (const [side, x] of [["左", a + 2.9], ["右", b + 1.8]]) {
    box(`后排${side}塔柱`, rearSteel, x - .44, .25, x + .44, roof - .9);
    box(`后排${side}塔柱边梁`, steelEdge, x - .43, .25, x - .29, roof - .9);
  }
  add("后框交叉拉索一", steelEdge, beam(a + 3, .8, b + 1.75, roof - 2.6, .18));
  add("后框交叉拉索二", steelEdge, beam(b + 1.75, .8, a + 3, roof - 2.6, .18));
  add("后框中段横撑", rearSteel, beam(a + 2.7, 3.1, b + 1.8, 3.1, .30));

  add("蓝色船体", navy, [[port, -.28], [port + 2.1, -3.65], [starboard - 3.5, -4.15],
    [starboard - 1.1, -3.15], [starboard, -.28]]);
  add("船壳侧面高光", "#295779", [[port + 1.0, -1.1], [port + 2.2, -2.26], [starboard - 1.65, -2.64],
    [starboard - .6, -1.52]]);
  add("左舷红色浮体", red, [[port + .35, -.84], [port + 1.18, -3.02], [a + 4.2, -3.28],
    [a + 4.95, -1.8], [a + 4.7, -.88]]);
  add("右舷红色浮体", red, [[b - 5.6, -1.15], [b - 5.3, -3.35], [b + 3.85, -3.65],
    [b + 4.6, -2.71], [b + 4.6, -1.24]]);
  add("左浮体外沿", "#cf7753", beam(port + .55, -1.02, a + 4.7, -1.05, .21));
  add("右浮体外沿", "#cf7753", beam(b - 5.55, -1.34, b + 4.55, -1.42, .21));
  const deck = create("回收甲板", deckWhite, rectangle(port, -.42, starboard, 0));
  base.push(deck);
  box("左工作甲板", "#eef1e7", port + .2, -.14, a - 1.12, .24);
  box("回收平台黑色围板", steel, a - 1.45, .02, b + 1.4, .72);
  box("回收平台围板饰条", steelEdge, a - 1.48, .56, b + 1.39, .76);
  box("回收甲板着陆标线", "#ecbf63", (a + b) / 2 - 2.8, -.17, (a + b) / 2 + 2.8, -.03);

  box("驾驶舱底座", "#214e73", b + 2.85, -.18, starboard - .65, 2.37);
  box("驾驶舱下层", deckWhite, b + 4.3, 2.12, starboard - 1.18, 4.55);
  box("驾驶舱红色腰线", red, b + 4.3, 2.5, starboard - 1.15, 3.08);
  add("驾驶舱上层", "#f0f2ea", [[b + 6, 4.54], [b + 6, 6.15], [starboard - 2.5, 6.15],
    [starboard - 1.92, 5.54], [starboard - 1.92, 4.54]]);
  box("驾驶台全景窗", "#23465f", b + 6.12, 4.8, starboard - 2.05, 5.61);
  for (let x = b + 6.95; x < starboard - 2.35; x += 1.14) {
    box("驾驶台窗柱", "#a0b4bb", x, 4.8, x + .11, 5.6);
  }
  box("驾驶舱顶板", "#f7f6e9", b + 5.8, 5.95, starboard - 2.1, 6.27);
  box("蓝色设备舱", "#4c8fb6", b + .95, .97, b + 4.6, 2.15);
  box("驾驶台雷达桅杆", "#e5e9e7", b + 8.15, 6.2, b + 8.38, 8.38);
  box("驾驶台雷达横杆", "#d3ddd8", b + 7.65, 7.74, b + 8.92, 7.95);
  add("驾驶台桅杆斜撑", "#a7b9c2", beam(b + 7.17, 6.25, b + 8.25, 7.46, .15));

  // Both faces of the gantry and the open-sided tower lattice are separate editable panels.
  const topLeft = a - 1.15, topRight = b + 1.15;
  add("塔顶后缘", steelEdge, [[topLeft, roof -.08], [topLeft + 2.65, roof + 1.3],
    [topRight + 2.25, roof + 1.3], [topRight, roof -.08]]);
  add("塔顶右侧腹板", rearSteel, [[topRight, roof - 2.9], [topRight, roof],
    [topRight + 2.25, roof + 1.3], [topRight + 2.25, roof - 1.65]]);
  box("塔顶前横梁上弦", steel, topLeft, roof -.62, topRight, roof + .06);
  box("塔顶前横梁下弦", steel, topLeft, roof - 3.22, topRight, roof - 2.64);
  for (let index = 0; index < 9; index++) {
    const x0 = topLeft + (topRight - topLeft) * index / 9;
    const x1 = topLeft + (topRight - topLeft) * (index + 1) / 9;
    add(`顶梁斜腹杆 ${index + 1}`, rearSteel,
      beam(x0, roof - (index % 2 ? .55 : 2.83), x1, roof - (index % 2 ? 2.83 : .55), .22));
  }
  for (const [side, x] of [["左", a], ["右", b]]) {
    const outer = side === "左" ? -.94 : .94;
    box(`${side}塔柱外弦`, steel, x + outer - .22, .38, x + outer + .22, roof -.19);
    box(`${side}塔柱内弦`, steel, x - outer - .23, .38, x - outer + .23, roof -.19);
    box(`${side}塔柱边缘高光`, steelEdge, x + outer -.22, .42, x + outer -.11, roof -.20);
    box(`${side}塔柱底座`, steel, x - 1.6, .29, x + 1.6, .98);
    for (let index = 0; index < 7; index++) {
      const y0 = .86 + (roof - 1.3) * index / 7;
      const y1 = .86 + (roof - 1.3) * (index + 1) / 7;
      box(`${side}塔柱横腹杆 ${index + 1}`, steel, x -.94, y0 -.11, x + .94, y0 + .11);
      add(`${side}塔柱斜腹杆 ${index + 1}`, rearSteel,
        beam(x + (index % 2 ? -.94 : .94), y0, x + (index % 2 ? .94 : -.94), y1, .24));
    }
  }
  const anchors = [leftAnchor, rightAnchor].map(({ x, y }, index) => create(index ? "右锚点" : "左锚点", "#98a6a6",
    rectangle(x -.6, y - deckY -.42, x + .6, y - deckY + .42), true));
  const rope = create("拦阻索（静止）", "#d2b472",
    beam(a, leftAnchor.y - deckY, b, rightAnchor.y - deckY, .11), true);
  const collision = [[port, 0], [port + 2.1, -3.65], [starboard - 3.5, -4.15], [starboard, 0]]
    .map(([x, y]) => ({ x: tidy(x), y: tidy(y + deckY) }));
  return { origin, deck, base, anchors, rope, collision };
}

export function addRecoveryAssembly(project, catalog) {
  const existing = project.recoveryCable;
  const components = project.components ?? [];
  if (components.some(component => component.id === existing?.shipComponentId)) {
    resolveRecoverySetup(project);
    return existing;
  }
  // Removing a parent assembly promotes its children to the next level.
  const survivingCable = components.find(component => component.id === existing?.cableComponentId);
  const keptCableParts = survivingCable && [existing.ropePartId, ...existing.anchorPartIds];
  if (survivingCable && !keptCableParts.every(id => survivingCable.memberIds.includes(id) &&
      project.parts.some(part => part.id === id))) throw new Error("已有拦阻索缺少索体或锚点零件");
  const control = components.find(component => component.name === "回收控制");
  const hook = componentSubtree(project, control).find(component => component.name === "抓钩");
  const core = components.find(component => component.name === "芯级");
  if (!control || !hook || !core) throw new Error("当前项目需要回收控制、抓钩和芯级装配");
  const engine = components.filter(component => component.name === "发动机")
    .sort((a, b) => a.y - b.y)[0];
  const stageComponentIds = [...new Set([control.id, core.id, ...(engine ? [engine.id] : [])])];
  const geometry = subjectGeometry(project, stageComponentIds, hook.id, partInstances(project));
  const { origin, deck, base, anchors, rope, collision } = boatArt(catalog, geometry, survivingCable);
  const added = survivingCable ? base : [...base, rope, ...anchors];
  if (project.parts.length + added.length > MAX_PROJECT_PARTS) {
    throw new Error(`加装回收船后超过项目的 ${MAX_PROJECT_PARTS} 个零件上限`);
  }
  const ship = createComponent("回收船", base.map(part => part.id), origin.x, origin.y);
  ship.rotation = origin.rotation;
  ship.packGeometry = { origin: { x: 0, y: 0 }, collision };
  const cable = survivingCable ?? createComponent("弹性拦阻索",
    [rope.id, ...anchors.map(part => part.id)], origin.x, origin.y);
  cable.parentId = ship.id;
  const tuning = existing?.tuning ??
    Object.fromEntries(Object.entries(RECOVERY_TUNING).map(([key, [fallback]]) => [key, fallback]));
  project.parts.push(...added);
  project.components.push(ship);
  if (!survivingCable) project.components.push(cable);
  const config = {
    version: 1, artworkVersion, shipComponentId: ship.id, cableComponentId: cable.id, hookComponentId: hook.id,
    stageComponentIds, deckPartId: deck.id,
    ropePartId: keptCableParts?.[0] ?? rope.id, anchorPartIds: keptCableParts?.slice(1) ?? anchors.map(part => part.id),
    tuning,
  };
  project.recoveryCable = config;
  return config;
}

export function updateRecoveryShipArtwork(project, catalog) {
  const config = project.recoveryCable;
  if (!config || !project.components.some(component => component.id === config.shipComponentId)) {
    return addRecoveryAssembly(project, catalog);
  }
  if (config.artworkVersion === artworkVersion) return config;

  const current = resolveRecoverySetup(project);
  const ship = current.shipComponent;
  const geometry = subjectGeometry(project, config.stageComponentIds, config.hookComponentId, partInstances(project));
  const oldSpan = Math.max(13, Math.ceil(Math.max(...geometry.hooks.map(point => Math.abs(point.x))) + 4));
  const oldDefaultX = geometry.bodyBounds.maxX + oldSpan + 7.8;
  const origin = { x: ship.x, y: ship.y, rotation: ship.rotation };
  if (Math.abs(ship.rotation) < .0001 && Math.abs(ship.x - oldDefaultX) < .001) {
    origin.x = tidy(Math.max(ship.x, geometry.bodyBounds.maxX - current.anchors[0].x + 8.7));
  }
  const deltaX = origin.x - ship.x;
  const { deck, base, collision } = boatArt(catalog, geometry, origin, current);
  deck.id = config.deckPartId;

  const oldMembers = new Set(ship.memberIds);
  const replaced = new Set(project.parts.filter(part => oldMembers.has(part.id) &&
    (part.id === deck.id || originalBoatParts.has(part.name))).map(part => part.id));
  if (project.parts.length - replaced.size + base.length > MAX_PROJECT_PARTS) {
    throw new Error(`新版回收船超过项目的 ${MAX_PROJECT_PARTS} 个零件上限`);
  }
  // Preserve custom parts and their world positions when the default ship's placement needs more clearance.
  const preserved = [...oldMembers].filter(id => !replaced.has(id));
  const cables = new Set([config.ropePartId, ...config.anchorPartIds]);
  const first = project.parts.findIndex(part => replaced.has(part.id));
  const remaining = project.parts.filter(part => !replaced.has(part.id)).map(part =>
    deltaX && cables.has(part.id) ? { ...part, x: tidy(part.x + deltaX) } : part);
  remaining.splice(first < 0 ? remaining.length : first, 0, ...base);
  project.parts = remaining;
  ship.memberIds = [...base.map(part => part.id), ...preserved];
  ship.x = origin.x;
  const cable = project.components.find(component => component.id === config.cableComponentId);
  cable.x = tidy(cable.x + deltaX);
  ship.packGeometry = { ...ship.packGeometry, origin: ship.packGeometry?.origin ?? { x: 0, y: 0 }, collision };
  config.artworkVersion = artworkVersion;
  return config;
}

export function resolveRecoverySetup(project) {
  const config = project.recoveryCable;
  if (!config) throw new Error("请先添加回收船和拦阻索");
  const ship = project.components?.find(component => component.id === config.shipComponentId);
  const shipComponents = componentSubtree(project, ship);
  const cable = shipComponents.find(component => component.id === config.cableComponentId);
  const shipIds = memberIds(shipComponents);
  const { deckPartId, ropePartId, anchorPartIds } = config;
  const partsById = new Map(project.parts.map(part => [part.id, part]));
  if (!cable || !shipIds.has(deckPartId) || ![ropePartId, ...anchorPartIds].every(id => cable.memberIds.includes(id)) ||
      ![deckPartId, ropePartId, ...anchorPartIds].every(id => partsById.has(id))) {
    throw new Error("回收船缺少甲板、锚点或拦阻索零件");
  }
  const instances = partInstances(project);
  const toShipLocal = point => toComponentLocal(ship, point);
  const shipBounds = id => boundsOf([instanceContour(partsById.get(id)).map(toShipLocal)]);
  const geometry = subjectGeometry(project, config.stageComponentIds, config.hookComponentId, instances);
  const anchors = anchorPartIds.map(id => {
    const { minX, minY, maxX, maxY } = shipBounds(id);
    return { x: tidy((minX + maxX) / 2), y: tidy((minY + maxY) / 2) };
  }).sort((left, right) => left.x - right.x);
  const { bodyBounds, ...stage } = geometry;
  return {
    ...config.tuning, ...stage, anchors, deckY: tidy(shipBounds(deckPartId).maxY),
    shipComponent: ship, shipOrigin: { x: ship.x, y: ship.y }, shipPartIds: [...shipIds],
    cablePartIds: [ropePartId],
  };
}
