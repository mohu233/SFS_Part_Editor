export const gameModuleDefinitions = {
  heatShield: { fields: { tolerance: [2, 0, 2] } },
  fairing: { interactive: true, fields: {} },
  control: { fields: { torque: [2, 0.001, 10000] } },
  docking: { interactive: true, fields: {} },
  parachute: { interactive: true, fields: { canopyCount: [1, 1, 3], canopyScale: [1, .25, 3] } },
  solar: { interactive: true, fields: {} },
  engine: { interactive: true, fields: { thrust: [105, 0.001, 100000], isp: [280, 0.001, 100000] } },
  rcs: { interactive: true, fields: {
    thrust: [0.18, 0.001, 100000], isp: [120, 0.001, 100000], propellant: [0.14, 0.001, 100000],
  } },
  separator: { interactive: true, fields: { force: [40, 0.001, 10000] } },
  fuel: { fields: { capacity: [12, 0.001, 100000], amount: [12, 0, 100000] } },
  escapeTower: { interactive: true, fields: {
    thrust: [35, 0.001, 100000], isp: [200, 0.001, 100000], propellant: [0.55, 0.001, 100000],
  } },
};

export const isInteractiveModule = (kind, module) => Object.hasOwn(gameModuleDefinitions, kind) &&
  Boolean(gameModuleDefinitions[kind].interactive) && (kind !== "fairing" || module?.jettison === true);

export function moduleActivationMode(module) {
  return module?.activationMode ?? (module?.activation || module?.activationOpen || module?.activationAreas?.length
    ? "custom" : "whole");
}

export function moduleActivationField(state) {
  return state === "open" ? "activationOpen" : "activation";
}

export const MAX_GIMBAL_POINTS = 16;
export const MAX_ENGINE_GROUPS = 16;
export const MAX_ENGINE_GROUP_ZONES = 16;
export const MAX_RCS_ACTIVATION_AREAS = 16;
export const rcsActivationAreas = module => module?.activationAreas ?? (module?.activation ? [module.activation] : []);
export const rcsActivationMirrors = module =>
  module?.activationAreaMirrors ?? (!module?.activationAreas && module?.activation ? [0] : []);
export const ENGINE_GROUP_COLORS = ["#f47777", "#a6dc6d", "#84c6ed", "#f4ca75", "#caabff", "#69d8bc"];
export const DEFAULT_GIMBAL_ANGLE = 5;
export const MAX_GIMBAL_ANGLE = 30;
export const FLAME_STYLES = { frontier: "Frontier 真空尾焰", valiant: "Valiant 尾焰", vacuum: "真空扩散尾焰" };
export const DEFAULT_FLAME_STYLE = "frontier";
export const DEFAULT_FLAME_SCALE = 1;
export const MIN_FLAME_SCALE = .1;
export const MAX_FLAME_SCALE = 5;
export const MAX_ATTACHMENT_ITEMS = 128;
export const MIN_ATTACHMENT_EDGE_WIDTH = .05;
export const MIN_ATTACHMENT_SNAP_SPACING = .05;
export const GIMBAL_ARTWORK_FIELDS = ["partIds", "mirroredPartIds"];
export const gimbalArtworkField = part => part.reflected ? "mirroredPartIds" : "partIds";
export const gimbalInstanceKey = part => (part.reflected ? "mirror/" : "part/") + part.id;

export function gimbalArtworkRefs(point) {
  return GIMBAL_ARTWORK_FIELDS.flatMap(key => (point?.[key] ?? []).map(id => ({ id, reflected: key === "mirroredPartIds" })));
}

export function gimbalArtworkOwners(points) {
  const owners = new Map();
  for (const [index, point] of (points ?? []).entries()) {
    for (const part of gimbalArtworkRefs(point)) owners.set(gimbalInstanceKey(part), index);
  }
  return owners;
}

function finitePoint(point) {
  return Number.isFinite(point?.x) && Math.abs(point.x) <= 600 &&
    Number.isFinite(point?.y) && Math.abs(point.y) <= 600;
}

function pointRecord({ x, y }) {
  return { x, y };
}

function validObjectId(id) {
  return typeof id === "string" && Boolean(id.trim()) && id.length <= 128;
}

export function normalizeContourEdgeReference(face) {
  const edge = face?.edge;
  if (!validObjectId(face?.partId) || typeof face.reflected !== "boolean" || !edge) {
    throw new Error("轮廓边引用无效");
  }
  const isProfile = edge.kind === "profile" && ["top", "bottom", "left", "right"].includes(edge.side);
  const isPanel = edge.kind === "panel";
  const usesEndpoints = isPanel || (isProfile && ["left", "right"].includes(edge.side));
  if ((!isProfile && !isPanel) || (usesEndpoints &&
      (!validObjectId(edge.from) || !validObjectId(edge.to) || edge.from === edge.to))) {
    throw new Error("轮廓边格式无效");
  }
  return {
    partId: face.partId, reflected: face.reflected,
    edge: {
      kind: edge.kind,
      ...(isProfile ? { side: edge.side } : {}),
      ...(usesEndpoints ? { from: edge.from, to: edge.to } : {}),
    },
  };
}

export function contourEdgeKey(face) {
  return JSON.stringify(normalizeContourEdgeReference(face));
}

export function normalizeAttachmentSegment({ start, end, normal } = {}) {
  if (!finitePoint(start) || !finitePoint(end)) throw new Error("连接边的端点无效");
  const dx = end.x - start.x, dy = end.y - start.y;
  const length = Math.hypot(dx, dy);
  if (length < MIN_ATTACHMENT_EDGE_WIDTH - 1e-8) throw new Error("连接边至少需要 0.05 m");
  if (normal === undefined) return { start: pointRecord(start), end: pointRecord(end) };
  const magnitude = finitePoint(normal) ? Math.hypot(normal.x, normal.y) : 0;
  const alignment = magnitude && (dx * normal.y - dy * normal.x) / (length * magnitude);
  if (Math.abs(alignment) < .999) throw new Error("连接边法线必须垂直于边");
  return { start: pointRecord(start), end: pointRecord(end),
    normal: { x: -Math.sign(alignment) * dy / length, y: Math.sign(alignment) * dx / length } };
}

export function normalizeAttachments(raw) {
  if (!raw || typeof raw !== "object" || Array.isArray(raw)) throw new Error("装配连接数据无效");
  const { snaps = [], edges = [] } = raw;
  if (!Array.isArray(snaps) || !Array.isArray(edges) ||
      snaps.length > MAX_ATTACHMENT_ITEMS || edges.length > MAX_ATTACHMENT_ITEMS || !snaps.every(finitePoint)) {
    throw new Error("吸附点或连接边列表无效");
  }
  const points = [];
  for (const point of snaps) {
    // SFS treats another marker within this distance as occupying the point.
    if (!points.some(a => Math.hypot(a.x - point.x, a.y - point.y) < MIN_ATTACHMENT_SNAP_SPACING - 1e-8)) {
      points.push(pointRecord(point));
    }
  }
  const faces = new Map();
  for (const face of edges) {
    const normalized = face?.start || face?.end ? normalizeAttachmentSegment(face) : normalizeContourEdgeReference(face);
    faces.set(JSON.stringify(normalized), normalized);
  }
  return { snaps: points, edges: [...faces.values()] };
}

export const MODULE_POSITION_RANGE = [undefined, -600, 600];
export const MODULE_SIZE_RANGE = [undefined, .001, 1200];
export const MODULE_EXHAUST_LIMIT = 16;

function optionalPoint(raw, key, target, error) {
  if (raw[key] === undefined) return;
  if (!finitePoint(raw[key])) throw new Error(error);
  target[key] = pointRecord(raw[key]);
}

function optionalNumber(raw, key, target, range, error) {
  const value = raw[key];
  const [, min, max] = range;
  if (value === undefined) return;
  if (!Number.isFinite(value) || value < min || value > max) throw new Error(error);
  target[key] = value;
}

function normalizeEngineSettings(raw, module) {
  optionalPoint(raw, "mount", module, "发动机安装点坐标无效");
  optionalNumber(raw, "mountWidth", module, MODULE_SIZE_RANGE, "发动机安装宽度超出范围");
  if (raw.gimbalAngle !== undefined) {
    if (!Number.isFinite(raw.gimbalAngle) || raw.gimbalAngle < 0 || raw.gimbalAngle > MAX_GIMBAL_ANGLE) {
      throw new Error("偏转角超出范围");
    }
    module.gimbalAngle = raw.gimbalAngle;
  }
  if (raw.gimbalPoints !== undefined) {
    const points = raw.gimbalPoints;
    if (!Array.isArray(points) || points.length > MAX_GIMBAL_POINTS ||
        !points.every(point => finitePoint(point) && (point.exit === undefined || finitePoint(point.exit)))) {
      throw new Error("喷口偏转点数据无效");
    }
    if (points.length) module.gimbalPoints = points.map(point => {
      const normalized = { ...pointRecord(point), ...(point.exit ? { exit: pointRecord(point.exit) } : {}) };
      optionalNumber(point, "width", normalized, MODULE_SIZE_RANGE, "喷口宽度超出范围");
      for (const key of GIMBAL_ARTWORK_FIELDS) {
        if (point[key] === undefined) continue;
        const ids = point[key];
        if (!Array.isArray(ids) || ids.length > 500 ||
            !ids.every(validObjectId)) {
          throw new Error("偏转零件列表无效");
        }
        if (ids.length) normalized[key] = [...new Set(ids)];
      }
      return normalized;
    });
  }
  if (raw.flame !== undefined) {
    if (!raw.flame || typeof raw.flame !== "object" || Array.isArray(raw.flame)) {
      throw new Error("尾焰参数格式无效");
    }
    const { style = DEFAULT_FLAME_STYLE, widthScale = DEFAULT_FLAME_SCALE, lengthScale = DEFAULT_FLAME_SCALE } = raw.flame;
    if (typeof style !== "string" || !Object.hasOwn(FLAME_STYLES, style) ||
        ![widthScale, lengthScale].every(scale => Number.isFinite(scale) && scale >= MIN_FLAME_SCALE && scale <= MAX_FLAME_SCALE)) {
      throw new Error("尾焰样式或尺寸超出范围");
    }
    module.flame = { style, widthScale, lengthScale };
  }
}

function normalizeExhausts(raw, key) {
  const isRcs = key === "nozzles";
  if (!Array.isArray(raw) || raw.length > MODULE_EXHAUST_LIMIT || !raw.every(finitePoint)) {
    throw new Error("喷口列表无效");
  }
  return raw.map(exhaust => {
    const result = pointRecord(exhaust);
    optionalNumber(exhaust, "width", result, MODULE_SIZE_RANGE, "喷口宽度超出范围");
    if (isRcs) {
      const { dx, dy } = exhaust;
      if (!finitePoint({ x: dx, y: dy }) || Math.hypot(dx, dy) <= 1e-8) {
        throw new Error("姿控喷口需要有效的推力方向");
      }
      Object.assign(result, { dx, dy });
      optionalNumber(exhaust, "length", result, MODULE_SIZE_RANGE, "尾焰长度超出范围");
      optionalNumber(exhaust, "thrust", result, gameModuleDefinitions.rcs.fields.thrust, "喷口推力超出范围");
    } else {
      optionalNumber(exhaust, "angle", result, [0, -360, 360], "尾焰角超出范围");
    }
    return result;
  });
}

function normalizeActivation(corners) {
  if (!Array.isArray(corners) || corners.length !== 4 || !corners.every(finitePoint)) {
    throw new Error("激活区需要四个有效角点");
  }
  const turns = corners.map((a, index) => {
    const b = corners[(index + 1) % 4], c = corners[(index + 2) % 4];
    return (b.x - a.x) * (c.y - b.y) - (b.y - a.y) * (c.x - b.x);
  });
  if (!turns.every(turn => turn > 1e-8) && !turns.every(turn => turn < -1e-8)) {
    throw new Error("激活区面积太小或轮廓无效");
  }
  return corners.map(pointRecord);
}

function normalizeEngineActivationGroups(raw, pointCount) {
  if (!Array.isArray(raw) || raw.length > MAX_ENGINE_GROUPS) throw new Error("发动机分组列表无效");
  const groupIds = new Set(), assigned = new Set();
  return raw.map(group => {
    const { id, name, pointIndices, zones } = group ?? {};
    if (!validObjectId(id) || groupIds.has(id) || typeof name !== "string" || !name.trim() || name.length > 60 ||
        !Array.isArray(pointIndices) || pointIndices.length > pointCount || !Array.isArray(zones) ||
        zones.length > MAX_ENGINE_GROUP_ZONES) throw new Error("发动机分组的名称、喷口或激活区无效");
    groupIds.add(id);
    for (const index of pointIndices) {
      if (!Number.isInteger(index) || index < 0 || index >= pointCount || assigned.has(index)) {
        throw new Error("一个喷口只能分配给一个发动机组");
      }
      assigned.add(index);
    }
    return { id, name: name.trim(), pointIndices: [...pointIndices], zones: zones.map(normalizeActivation) };
  });
}

export function normalizeGameModule(kind, raw = {}) {
  if (!Object.hasOwn(gameModuleDefinitions, kind) || !raw || typeof raw !== "object" || Array.isArray(raw)) {
    throw new Error("零件功能模块格式无效");
  }
  const module = {};
  for (const [key, [fallback, min, max]] of Object.entries(gameModuleDefinitions[kind].fields)) {
    const value = raw[key] ?? (kind === "fuel" && key === "amount" ? module.capacity : fallback);
    if (!Number.isFinite(value) || value < min || value > max ||
        ((key === "tolerance" || key === "canopyCount") && !Number.isInteger(value))) {
      throw new Error("零件功能参数超出范围");
    }
    module[key] = value;
  }
  if (kind === "fuel" && module.amount > module.capacity) throw new Error("初始燃料不能超过容量");

  // Keep the drafted click area when jettison is temporarily turned off.
  if (gameModuleDefinitions[kind].interactive) {
    if (raw.activationMode !== undefined) {
      if (raw.activationMode !== "whole" && raw.activationMode !== "custom" &&
          !(kind === "docking" && raw.activationMode === "edge")) {
        throw new Error("点击范围模式无效");
      }
      module.activationMode = raw.activationMode;
    }
    if (raw.activation !== undefined) module.activation = normalizeActivation(raw.activation);
    if (kind === "solar" && raw.activationOpen !== undefined) {
      module.activationOpen = normalizeActivation(raw.activationOpen);
    }
  }
  if (kind === "fairing" && raw.jettison !== undefined) {
    if (typeof raw.jettison !== "boolean") throw new Error("整流罩抛离设置无效");
    module.jettison = raw.jettison;
  }
  if (kind === "engine") {
    normalizeEngineSettings(raw, module);
    if (raw.activationGroups !== undefined) {
      const groups = normalizeEngineActivationGroups(raw.activationGroups, module.gimbalPoints?.length ?? 0);
      if (groups.length) module.activationGroups = groups;
    }
  }
  if (kind === "docking") {
    if (raw.face !== undefined) module.face = normalizeContourEdgeReference(raw.face);
    if (raw.faces !== undefined) {
      if (!Array.isArray(raw.faces) || raw.faces.length >= MAX_ATTACHMENT_ITEMS) {
        throw new Error("对接边列表无效");
      }
      const seen = new Set(module.face ? [contourEdgeKey(module.face)] : []);
      const faces = raw.faces.map(normalizeContourEdgeReference).filter(face => {
        const key = contourEdgeKey(face);
        if (seen.has(key)) return false;
        seen.add(key);
        return true;
      });
      if (faces.length) module.faces = faces;
    }
    if (raw.edge !== undefined) {
      module.edge = normalizeAttachmentSegment(raw.edge);
      if (!module.edge.normal) throw new Error("对接边需要指定朝向");
    }
  }
  if (kind === "parachute") optionalPoint(raw, "position", module, "降落伞位置坐标无效");
  if (kind === "separator") {
    optionalPoint(raw, "position", module, "分离位置坐标无效");
    optionalNumber(raw, "width", module, MODULE_SIZE_RANGE, "分离宽度超出范围");
    if (raw.activatedByLES !== undefined) {
      if (typeof raw.activatedByLES !== "boolean") throw new Error("逃逸联动参数无效");
      module.activatedByLES = raw.activatedByLES;
    }
  }
  if (kind === "rcs") {
    if (raw.nozzles !== undefined) module.nozzles = normalizeExhausts(raw.nozzles, "nozzles");
    optionalNumber(raw, "torqueAngleThreshold", module, [35, 0, 90], "姿控喷口转向角范围无效");
    if (raw.activationAreas !== undefined) {
      if (!Array.isArray(raw.activationAreas) || raw.activationAreas.length > MAX_RCS_ACTIVATION_AREAS) {
        throw new Error("姿控喷口激活区列表无效");
      }
      if (raw.activationAreas.length) module.activationAreas = raw.activationAreas.map(normalizeActivation);
    }
    if (raw.activationAreaMirrors !== undefined) {
      const count = module.activationAreas?.length ?? 0;
      if (!Array.isArray(raw.activationAreaMirrors) || raw.activationAreaMirrors.length > count ||
          raw.activationAreaMirrors.some(index => !Number.isInteger(index) || index < 0 || index >= count)) {
        throw new Error("姿控喷口激活区镜像列表无效");
      }
      if (raw.activationAreaMirrors.length) module.activationAreaMirrors = [...new Set(raw.activationAreaMirrors)].sort((a, b) => a - b);
    }
  }
  if (kind === "escapeTower") {
    optionalPoint(raw, "position", module, "逃逸塔推力点坐标无效");
    if (raw.exhausts !== undefined) module.exhausts = normalizeExhausts(raw.exhausts, "exhausts");
    if (raw.orangeFlame !== undefined) {
      if (typeof raw.orangeFlame !== "boolean") throw new Error("逃逸塔尾焰颜色设置无效");
      module.orangeFlame = raw.orangeFlame;
    }
    if (raw.poweredJettison !== undefined) {
      if (typeof raw.poweredJettison !== "boolean") throw new Error("正常抛塔点火设置无效");
      module.poweredJettison = raw.poweredJettison;
    }
  }
  return module;
}

export function normalizeGameModules(raw) {
  if (!raw || typeof raw !== "object" || Array.isArray(raw)) {
    throw new Error("零件功能列表格式无效");
  }
  return Object.fromEntries(Object.entries(raw).map(([kind, module]) => [kind, normalizeGameModule(kind, module)]));
}

function rotatePoint({ x, y }, degrees) {
  const angle = degrees * Math.PI / 180;
  const cos = Math.cos(angle), sin = Math.sin(angle);
  return { x: x * cos - y * sin, y: x * sin + y * cos };
}

export function activationToLocal(component, corners) {
  return corners.map(point => toComponentLocal(component, point));
}

export function activationToWorld(component, corners) {
  return corners.map(point => toComponentWorld(component, point));
}

export function toComponentLocal(component, { x, y }) {
  return rotatePoint({ x: x - component.x, y: y - component.y }, -component.rotation);
}

export function toComponentWorld(component, point) {
  const { x, y } = rotatePoint(point, component.rotation);
  return { x: x + component.x, y: y + component.y };
}
