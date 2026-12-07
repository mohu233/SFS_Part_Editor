export const gameModuleDefinitions = {
  heatShield: { fields: { tolerance: [2, 0, 2] } },
  control: { fields: { torque: [2, 0.001, 10000] } },
  docking: { interactive: true, fields: {} },
  parachute: { interactive: true, fields: {} },
  solar: { interactive: true, fields: {} },
  engine: { interactive: true, fields: { thrust: [105, 0.001, 100000], isp: [280, 0.001, 100000] } },
  rcs: { interactive: true, fields: { thrust: [0.18, 0.001, 100000], isp: [120, 0.001, 100000] } },
  separator: { interactive: true, fields: { force: [40, 0.001, 10000] } },
};

export const isInteractiveModule = kind => Object.hasOwn(gameModuleDefinitions, kind) && Boolean(gameModuleDefinitions[kind].interactive);

export const MAX_GIMBAL_POINTS = 16;
export const DEFAULT_GIMBAL_ANGLE = 5;
export const MAX_GIMBAL_ANGLE = 30;
export const FLAME_STYLES = { frontier: "Frontier 真空尾焰", valiant: "Valiant 尾焰" };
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
    const normalized = normalizeContourEdgeReference(face);
    faces.set(JSON.stringify(normalized), normalized);
  }
  return { snaps: points, edges: [...faces.values()] };
}

function normalizeEngineSettings(raw, module) {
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

export function normalizeGameModule(kind, raw = {}) {
  if (!Object.hasOwn(gameModuleDefinitions, kind) || !raw || typeof raw !== "object" || Array.isArray(raw)) {
    throw new Error("零件功能模块格式无效");
  }
  const module = {};
  for (const [key, [fallback, min, max]] of Object.entries(gameModuleDefinitions[kind].fields)) {
    const value = raw[key] ?? fallback;
    if (!Number.isFinite(value) || value < min || value > max ||
        (key === "tolerance" && !Number.isInteger(value))) {
      throw new Error("零件功能参数超出范围");
    }
    module[key] = value;
  }

  if (isInteractiveModule(kind) && raw.activation !== undefined) {
    const corners = raw.activation;
    if (!Array.isArray(corners) || corners.length !== 4 || !corners.every(finitePoint)) {
      throw new Error("激活区需要四个有效角点");
    }
    module.activation = corners.map(pointRecord);
    const turns = module.activation.map((a, index, points) => {
      const b = points[(index + 1) % 4], c = points[(index + 2) % 4];
      return (b.x - a.x) * (c.y - b.y) - (b.y - a.y) * (c.x - b.x);
    });
    if (!turns.every(turn => turn > 1e-8) && !turns.every(turn => turn < -1e-8)) {
      throw new Error("激活区面积太小或轮廓无效");
    }
  }
  if (kind === "engine") normalizeEngineSettings(raw, module);
  if (kind === "docking" && raw.face !== undefined) module.face = normalizeContourEdgeReference(raw.face);
  if (kind === "parachute" && raw.position !== undefined) {
    if (!finitePoint(raw.position)) throw new Error("降落伞位置坐标无效");
    module.position = pointRecord(raw.position);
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
