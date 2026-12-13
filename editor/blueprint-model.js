// SFS PartSave stores world position as p and signed scale plus a CCW angle as o.
const importedWithBom = new WeakSet();
const numericSources = new WeakMap();
const hasRawNumbers = typeof JSON.rawJSON === "function";
const transformKeys = ["x", "y", "rotation", "scaleX", "scaleY"];

function record(value) {
  return value !== null && typeof value === "object" && !Array.isArray(value);
}

function finite(value, label) {
  if (!Number.isFinite(value)) throw new TypeError(`${label} 必须是有限数字`);
  return value;
}

function validatePart(part, label = "零件") {
  if (!record(part) || typeof part.n !== "string" || !part.n.trim()) {
    throw new TypeError(`${label}缺少有效零件名 n`);
  }
  if (!record(part.p)) throw new TypeError(`${label}缺少坐标 p`);
  finite(part.p.x, `${label} p.x`);
  finite(part.p.y, `${label} p.y`);
  if (part.o != null) {
    if (!record(part.o)) throw new TypeError(`${label}的方向 o 必须是对象`);
    for (const key of ["x", "y", "z"]) {
      if (Object.hasOwn(part.o, key)) finite(part.o[key], `${label} o.${key}`);
    }
  }
  return part;
}

function validateBlueprint(blueprint) {
  if (!record(blueprint) || !Array.isArray(blueprint.parts)) {
    throw new TypeError("需要 SFS Blueprint.txt，文件必须包含 parts 零件列表");
  }
  if (blueprint.stages != null && !Array.isArray(blueprint.stages)) {
    throw new TypeError("stages 分级必须是列表");
  }
  blueprint.parts.forEach((part, index) => validatePart(part, `零件 ${index + 1}`));
  return blueprint;
}

function rememberNumber(owner, key, value, source) {
  let numbers = numericSources.get(owner);
  if (!numbers) numericSources.set(owner, numbers = new Map());
  numbers.set(String(key), { value, source });
}

function readNumber(owner, key, value) {
  const original = numericSources.get(owner)?.get(String(key));
  return original && Object.is(original.value, value) ? original.source : undefined;
}

function parseNativeJson(input) {
  const text = typeof input === "string" ? input : new TextDecoder("utf-8", {
    fatal: true, ignoreBOM: true,
  }).decode(input);
  const bom = text.startsWith("\uFEFF");
  const value = JSON.parse(bom ? text.slice(1) : text, function (key, value, context) {
    if (hasRawNumbers && typeof value === "number" && context?.source !== undefined &&
        context.source !== String(value)) {
      rememberNumber(this, key, value, context.source);
    }
    return value;
  });
  return { value, bom };
}

function serializeNativeJson(data, indent) {
  return JSON.stringify(data, function (key, value) {
    if (typeof value === "number") {
      const literal = readNumber(this, key, value);
      if (literal !== undefined) return JSON.rawJSON(literal);
      return finite(value, `字段 ${key}`);
    }
    if (["bigint", "undefined", "function", "symbol"].includes(typeof value)) {
      throw new TypeError(`字段 ${key} 不能写入蓝图 JSON`);
    }
    return value;
  }, indent);
}

export function parseBlueprint(input) {
  const { value: blueprint, bom } = parseNativeJson(input);
  validateBlueprint(blueprint);
  if (bom) importedWithBom.add(blueprint);
  return blueprint;
}

export function serializeBlueprint(blueprint, { indent = 2, bom = importedWithBom.has(blueprint) } = {}) {
  return (bom ? "\uFEFF" : "") + serializeNativeJson(validateBlueprint(blueprint), indent) + "\n";
}

export function parseBlueprintPart(input) {
  return validatePart(parseNativeJson(input).value);
}

export function serializeBlueprintPart(part, { indent = 2 } = {}) {
  return serializeNativeJson(validatePart(part), indent);
}

export function createBlueprint({ center = 10 } = {}) {
  return { center: finite(center, "蓝图中心"), parts: [], stages: [], rotation: 0,
    offset: { x: 0, y: 0 }, interiorView: false };
}

function cloneNative(source) {
  const clone = structuredClone(source);
  const visited = new WeakSet();
  function copyNumbers(from, to) {
    if (!from || typeof from !== "object" || visited.has(from)) return;
    visited.add(from);
    const sources = numericSources.get(from);
    if (sources) numericSources.set(to, new Map(sources));
    for (const key of Object.keys(from)) copyNumbers(from[key], to[key]);
  }
  copyNumbers(source, clone);
  return clone;
}

export function cloneBlueprint(blueprint) {
  const clone = cloneNative(validateBlueprint(blueprint));
  if (importedWithBom.has(blueprint)) importedWithBom.add(clone);
  return clone;
}

export function createBlueprintPart(entry, transform = {}) {
  if (!record(entry) || typeof entry.id !== "string" || !entry.id.trim()) {
    throw new TypeError("需要带有效 id 的游戏目录零件");
  }
  const part = {
    n: entry.id, p: { x: 0, y: 0 }, o: { x: 1, y: 1, z: 0 }, t: "-Infinity",
    ...cloneNative(entry.defaults ?? {}),
  };
  part.p = { x: 0, y: 0, ...part.p };
  part.o = { x: 1, y: 1, z: 0, ...part.o };
  return setBlueprintPartTransform(validatePart(part), transform);
}

export function getBlueprintPart(blueprint, index) {
  return Number.isInteger(index) && index >= 0 ? blueprint.parts[index] : undefined;
}

export function findBlueprintPartIndexes(blueprint, partName) {
  return blueprint.parts.flatMap((part, index) => part.n === partName ? [index] : []);
}

export function blueprintPartTransform(part) {
  return { x: part.p.x, y: part.p.y, rotation: part.o?.z ?? 0,
    scaleX: part.o?.x ?? 1, scaleY: part.o?.y ?? 1 };
}

export function setBlueprintPartTransform(part, changes) {
  const previous = blueprintPartTransform(part);
  const next = { ...previous };
  for (const key of transformKeys) {
    if (changes[key] !== undefined) next[key] = finite(changes[key], key);
  }
  // Preserve zero scales already stored in old blueprints, but do not collapse a visible part.
  if (["scaleX", "scaleY"].some(key => next[key] === 0 && previous[key] !== 0)) {
    throw new RangeError("拉伸倍率不能为 0。");
  }
  for (const key of ["x", "y"]) {
    if (next[key] !== previous[key]) part.p[key] = next[key];
  }
  // Translating a part preserves a missing optional orientation, while an orientation edit writes a complete one.
  if (["scaleX", "scaleY", "rotation"].some(field => next[field] !== previous[field])) {
    const orientation = part.o ??= {};
    for (const [target, field] of [["x", "scaleX"], ["y", "scaleY"], ["z", "rotation"]]) {
      if (!Object.hasOwn(orientation, target) || next[field] !== previous[field]) orientation[target] = next[field];
    }
  }
  return part;
}

export function blueprintWorldPoint(part, point) {
  const { x, y, rotation, scaleX, scaleY } = blueprintPartTransform(part);
  const angle = (rotation % 360) * Math.PI / 180;
  const cos = Math.cos(angle), sin = Math.sin(angle);
  const dx = point.x * scaleX, dy = point.y * scaleY;
  return { x: x + dx * cos - dy * sin, y: y + dx * sin + dy * cos };
}

export function blueprintLocalPoint(part, point) {
  const { x, y, rotation, scaleX, scaleY } = blueprintPartTransform(part);
  if (!scaleX || !scaleY) return null;
  const angle = (rotation % 360) * Math.PI / 180;
  const cos = Math.cos(angle), sin = Math.sin(angle);
  const dx = point.x - x, dy = point.y - y;
  return { x: (dx * cos + dy * sin) / scaleX, y: (-dx * sin + dy * cos) / scaleY };
}

function orderedIndexes(blueprint, indices) {
  const values = [...new Set(typeof indices === "number" ? [indices] : indices)];
  if (values.some(index => !Number.isInteger(index) || index < 0 || index >= blueprint.parts.length)) {
    throw new RangeError("零件索引超出蓝图范围");
  }
  return values.sort((a, b) => a - b);
}

function stageUpdates(blueprint, newCount, update) {
  const oldCount = blueprint.parts.length;
  const updates = [];
  for (const stage of blueprint.stages ?? []) {
    if (!Array.isArray(stage?.partIndexes)) continue;
    const before = stage.partIndexes;
    const after = [];
    let changed = false;
    before.forEach((index, slot) => {
      const valid = Number.isInteger(index) && index >= 0 && index < oldCount;
      if (!valid && Number.isInteger(index) && index >= oldCount && index < newCount) {
        throw new RangeError("分级引用了缺失的零件，新增会将该分级误绑定到新零件");
      }
      const next = valid ? update(index) : index;
      changed ||= next !== index;
      if (valid && next === undefined) return;
      const literal = readNumber(before, slot, index);
      if (literal !== undefined && next === index) rememberNumber(after, after.length, next, literal);
      after.push(next);
    });
    if (changed) updates.push([stage, after]);
  }
  return updates;
}

function applyStageUpdates(updates) {
  for (const [stage, indexes] of updates) stage.partIndexes = indexes;
}

export function blueprintStageRows(blueprint) {
  return (blueprint.stages ?? []).map((stage, index) => ({
    index,
    stageId: stage?.stageId,
    partIndexes: Array.isArray(stage?.partIndexes)
      ? [...new Set(stage.partIndexes.filter(Number.isInteger))]
      : [],
  }));
}

function stageAt(blueprint, index) {
  if (!Number.isInteger(index) || index < 0 || index >= (blueprint.stages?.length ?? 0)) {
    throw new RangeError("分级索引超出蓝图范围");
  }
  return blueprint.stages[index];
}

function numberStages(stages) {
  // SFS activates the first array entry and numbers each editable row by that order.
  stages.forEach((stage, index) => {
    if (record(stage)) stage.stageId = index + 1;
  });
}

export function addBlueprintStage(blueprint, indices = []) {
  const partIndexes = orderedIndexes(blueprint, indices);
  const stages = blueprint.stages ??= [];
  const index = stages.length;
  stages.push({ stageId: index + 1, partIndexes });
  numberStages(stages);
  return index;
}

export function removeBlueprintStage(blueprint, index) {
  const removed = stageAt(blueprint, index);
  blueprint.stages.splice(index, 1);
  numberStages(blueprint.stages);
  return removed;
}

export function moveBlueprintStage(blueprint, index, toIndex) {
  const stage = stageAt(blueprint, index);
  stageAt(blueprint, toIndex);
  if (index !== toIndex) {
    blueprint.stages.splice(index, 1);
    blueprint.stages.splice(toIndex, 0, stage);
    numberStages(blueprint.stages);
  }
  return toIndex;
}

function editableStage(blueprint, index) {
  const stage = stageAt(blueprint, index);
  if (!record(stage) || (stage.partIndexes != null && !Array.isArray(stage.partIndexes))) {
    throw new TypeError("分级的零件列表格式无效");
  }
  return stage;
}

export function addBlueprintStageParts(blueprint, index, indices) {
  const stage = editableStage(blueprint, index);
  const existing = new Set(stage.partIndexes ?? []);
  const added = orderedIndexes(blueprint, indices).filter(partIndex => !existing.has(partIndex));
  if (added.length) {
    const indexes = stage.partIndexes ??= [];
    for (const partIndex of added) indexes.push(partIndex);
  }
  return added;
}

export function removeBlueprintStageParts(blueprint, index, indices) {
  const stage = editableStage(blueprint, index);
  const requested = new Set(typeof indices === "number" ? [indices] : indices);
  const before = stage.partIndexes ?? [];
  const removed = new Set();
  const after = [];
  before.forEach((partIndex, slot) => {
    if (Number.isInteger(partIndex) && requested.has(partIndex)) removed.add(partIndex);
    else {
      const literal = readNumber(before, slot, partIndex);
      if (literal !== undefined) rememberNumber(after, after.length, partIndex, literal);
      after.push(partIndex);
    }
  });
  if (removed.size) stage.partIndexes = after;
  return [...removed];
}

export function addBlueprintPart(blueprint, part, index = blueprint.parts.length) {
  validatePart(part);
  if (!Number.isInteger(index) || index < 0 || index > blueprint.parts.length) {
    throw new RangeError("插入位置超出蓝图范围");
  }
  const updates = stageUpdates(blueprint, blueprint.parts.length + 1, before => before + (before >= index ? 1 : 0));
  blueprint.parts.splice(index, 0, part);
  applyStageUpdates(updates);
  return index;
}

export function removeBlueprintParts(blueprint, indices) {
  const ordered = orderedIndexes(blueprint, indices);
  if (!ordered.length) return [];
  const dead = new Set(ordered);
  const survivors = [], removed = [], newIndexes = new Map();
  blueprint.parts.forEach((part, index) => {
    if (dead.has(index)) removed.push(part);
    else {
      newIndexes.set(index, survivors.length);
      survivors.push(part);
    }
  });
  const updates = stageUpdates(blueprint, survivors.length, before => newIndexes.get(before));
  blueprint.parts = survivors;
  applyStageUpdates(updates);
  return removed;
}

export function appendBlueprintParts(blueprint, parts) {
  if (!Array.isArray(parts)) throw new TypeError("需要蓝图零件列表");
  if (!parts.length) return [];
  const entries = [...parts];
  for (const part of entries) validatePart(part);
  const start = blueprint.parts.length;
  stageUpdates(blueprint, start + entries.length, before => before);
  for (const part of entries) blueprint.parts.push(part);
  return entries.map((_, index) => start + index);
}

export function duplicateBlueprintParts(blueprint, indices, { dx = .25, dy = .25 } = {}) {
  finite(dx, "水平偏移");
  finite(dy, "竖直偏移");
  const selected = orderedIndexes(blueprint, indices);
  const copies = selected.map(index => {
    const part = cloneNative(blueprint.parts[index]);
    return setBlueprintPartTransform(part, { x: part.p.x + dx, y: part.p.y + dy });
  });
  // Appended duplicates never inherit a launch-stage action from the source.
  return appendBlueprintParts(blueprint, copies);
}

export function mirrorBlueprintParts(blueprint, indices, {
  axisX = Number.isFinite(blueprint.center) ? blueprint.center : 10, duplicate = true,
} = {}) {
  finite(axisX, "镜像轴");
  const selected = orderedIndexes(blueprint, indices);
  const edits = selected.map(index => {
    const source = blueprint.parts[index];
    const { x, rotation, scaleX } = blueprintPartTransform(source);
    return {
      part: duplicate ? cloneNative(source) : source,
      changes: { x: finite(axisX + (axisX - x), "x"), rotation: -rotation, scaleX: -scaleX },
    };
  });
  // Reflecting world X reverses the angle and the local X scale, even for a rotated part.
  const mirrored = edits.map(({ part, changes }) => setBlueprintPartTransform(part, changes));
  return duplicate ? appendBlueprintParts(blueprint, mirrored) : selected;
}

export function translateBlueprintParts(blueprint, indices, dx, dy) {
  finite(dx, "水平偏移");
  finite(dy, "竖直偏移");
  const selected = orderedIndexes(blueprint, indices);
  const moves = selected.map(index => {
    const part = blueprint.parts[index];
    return { part, x: finite(part.p.x + dx, "x"), y: finite(part.p.y + dy, "y") };
  });
  for (const { part, x, y } of moves) setBlueprintPartTransform(part, { x, y });
  return selected;
}
