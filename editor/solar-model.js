export const DEFAULT_ANIMATION_DURATION = 2;
export const MIN_ANIMATION_DURATION = .1;
export const MAX_ANIMATION_DURATION = 60;
export const MAX_ANIMATION_TRACKS = 64;
export const MAX_ANIMATION_KEYS = 64;
export const MAX_SEQUENCE_STEPS = MAX_ANIMATION_TRACKS;
export const DEFAULT_HINGE_EXTRUSION = .15;

const SEQUENCE_TICKS_PER_SECOND = 10000;
const AUTO_TRACK_STEP_PREFIX = "auto-track:";
const LIMIT = 200;
const DEFAULT_FOLD_AXIS = 90;
const DEFAULT_PARALLELOGRAM_STRETCH = .2;
const MAX_HINGE_LENGTH = 2 * LIMIT * Math.SQRT2;
const DEGREES_TO_RADIANS = Math.PI / 180;
const VISIBILITY_LEAD = .00001;
const tidy = (value) => Math.round(value * 10000) / 10000;
const clamp = (value, min, max) => Math.max(min, Math.min(max, value));

function bounded(value, min, max, label) {
  if (!Number.isFinite(value) || value < min || value > max) {
    throw new Error(label + "超出范围");
  }
  return tidy(value);
}

function normalizeHinge(raw) {
  if (raw.hingeType === undefined) return {};
  if (raw.hingeType === "rotate" || raw.hingeType === "move") return { hingeType: raw.hingeType };
  if (raw.hingeType === "parallelogram") {
    const direction = raw.direction ?? 1;
    if (direction !== 1 && direction !== -1) throw new Error("平行四边形变形方向无效");
    const extrusionSide = raw.extrusionSide ?? -1;
    if (extrusionSide !== -1 && extrusionSide !== 1) throw new Error("侧面拉伸方向无效");
    return {
      hingeType: "parallelogram",
      rectWidth: bounded(raw.rectWidth, .005, MAX_HINGE_LENGTH, "矩形宽度"),
      rectHeight: bounded(raw.rectHeight, .005, MAX_HINGE_LENGTH, "矩形高度"),
      axisAngle: bounded(raw.axisAngle ?? 0, -360, 360, "矩形底边方向"),
      direction,
      stretch: bounded(raw.stretch ?? DEFAULT_PARALLELOGRAM_STRETCH, .05, 1, "最小高度比例"),
      extrusion: bounded(raw.extrusion ?? 0, 0, 5, "侧面拉伸"),
      extrusionSide,
    };
  }
  if (raw.hingeType !== "fold") throw new Error("太阳翼铰链类型无效");
  const extrusionSide = raw.extrusionSide ?? -1;
  if (extrusionSide !== -1 && extrusionSide !== 1) throw new Error("侧面拉伸方向无效");
  return {
    hingeType: "fold",
    axisAngle: bounded(raw.axisAngle ?? DEFAULT_FOLD_AXIS, -360, 360, "折线铰链方向"),
    ...(raw.axisLength !== undefined ? {
      axisLength: bounded(raw.axisLength, .005, MAX_HINGE_LENGTH, "折线铰链长度"),
    } : {}),
    ...(raw.stretch === undefined ? {} : { stretch: bounded(raw.stretch, 0, 1, "最小投影比例") }),
    ...(raw.extrusion === undefined ? {} : { extrusion: bounded(raw.extrusion, 0, 5, "侧面拉伸") }),
    ...(raw.extrusionSide === undefined ? {} : { extrusionSide }),
  };
}

export function newTrack(component, x = component.x, y = component.y, options = {}) {
  const hinge = normalizeHinge(options);
  const keys = [
    { t: 0, x: 0, y: 0, rotation: 0, scaleX: .08, visible: true },
    { t: 1, x: 0, y: 0, rotation: 0, scaleX: 1, visible: true },
  ];
  if (hinge.hingeType === "fold") {
    keys[0].scaleX = 1;
    keys[0].foldAngle = 180;
    keys[1].foldAngle = 0;
  } else if (hinge.hingeType === "rotate") {
    keys[0].rotation = 90;
    keys[0].scaleX = 1;
  } else if (hinge.hingeType === "move" || hinge.hingeType === "parallelogram") {
    keys[0].scaleX = 1;
    if (hinge.hingeType === "parallelogram") keys[1].rotation = 90;
  }
  return {
    componentId: component.id,
    parentId: null,
    x: bounded(x, -LIMIT, LIMIT, "铰点 X"),
    y: bounded(y, -LIMIT, LIMIT, "铰点 Y"),
    ...hinge,
    keys,
  };
}

function keyFoldAngle(key) {
  return key.foldAngle ?? Math.acos(clamp(key.scaleX ?? 1, -1, 1)) / DEGREES_TO_RADIANS;
}

export function trackAngleRange(track) {
  if (track?.hingeType === "fold") return { min: 0, max: 180 };
  if (track?.hingeType === "parallelogram") return { min: 0, max: 90 };
  return { min: -360, max: 360 };
}

function normalizeKey(raw, hinge) {
  if (!raw || typeof raw !== "object" || Array.isArray(raw)) {
    throw new Error("太阳翼关键帧无效");
  }
  if (raw.visible !== undefined && typeof raw.visible !== "boolean") {
    throw new Error("太阳翼关键帧的可见性无效");
  }
  const parallelogram = hinge.hingeType === "parallelogram";
  const { min, max } = trackAngleRange(parallelogram ? hinge : null);
  const key = {
    t: bounded(raw.t, 0, 1, "关键帧时间"),
    x: bounded(raw.x ?? 0, -LIMIT, LIMIT, "关键帧 X 偏移"),
    y: bounded(raw.y ?? 0, -LIMIT, LIMIT, "关键帧 Y 偏移"),
    rotation: bounded(raw.rotation ?? 0, min, max, parallelogram ? "关键帧变形角" : "关键帧旋转角"),
    scaleX: bounded(raw.scaleX ?? 1, -1, 1, "关键帧投影宽度比例"),
    visible: raw.visible ?? true,
  };
  if (hinge.hingeType === "fold" || raw.foldAngle !== undefined) {
    key.foldAngle = bounded(raw.foldAngle === undefined ? keyFoldAngle(key) : raw.foldAngle, 0, 180, "折叠角");
  }
  return key;
}

function sequenceTicks(seconds) {
  return Math.round(seconds * SEQUENCE_TICKS_PER_SECOND);
}

function trackKeyAngle(track, time) {
  const key = keyAt(track.keys, time);
  return track.hingeType === "fold" ? keyFoldAngle(key) : key.rotation;
}

function moveEndpoints(step, start) {
  if (step.fromX !== undefined) {
    const { fromX, fromY, toX, toY } = step;
    return { fromX, fromY, toX, toY };
  }
  const { x, y } = start;
  return { fromX: x, fromY: y, toX: tidy(x + step.dx), toY: tidy(y + step.dy) };
}

export function moveStepEndpoints(step, steps, track) {
  if (step.fromX !== undefined) return moveEndpoints(step);
  let position = track ? keyAt(track.keys, 1) : { x: 0, y: 0 };
  for (const earlier of steps) {
    if (earlier.id === step.id) break;
    if (earlier.componentId !== step.componentId || earlier.mode !== "move") continue;
    const { toX, toY } = moveEndpoints(earlier, position);
    position = { x: toX, y: toY };
  }
  return moveEndpoints(step, position);
}

export function sequenceSteps(animation) {
  if (animation?.sequence) return animation.sequence.steps;
  const tracks = animation?.tracks ?? [];
  if (!tracks.length) return [];
  const duration = Number.isFinite(animation.duration) ? animation.duration : DEFAULT_ANIMATION_DURATION;
  const total = Math.max(
    tracks.length * sequenceTicks(MIN_ANIMATION_DURATION),
    sequenceTicks(clamp(duration, MIN_ANIMATION_DURATION, MAX_ANIMATION_DURATION)),
  );
  const share = Math.floor(total / tracks.length);
  const remainder = total % tracks.length;
  return tracks.map((track, index) => ({
    id: AUTO_TRACK_STEP_PREFIX + track.componentId,
    componentId: track.componentId,
    mode: "track",
    fromAngle: trackKeyAngle(track, 0),
    toAngle: trackKeyAngle(track, 1),
    duration: (share + Number(index < remainder)) / SEQUENCE_TICKS_PER_SECOND,
  }));
}

export function sequenceTiming(steps) {
  let start = 0, elapsed = 0;
  return steps.map((step) => {
    if (step.withPrevious !== true) start = elapsed;
    const end = start + sequenceTicks(step.duration);
    elapsed = Math.max(elapsed, end);
    return { start, end, elapsed };
  });
}

export function filterSequenceSteps(steps, keep) {
  let hasPrevious = false;
  const result = [];
  for (const step of steps) {
    if (!step.withPrevious) hasPrevious = false;
    if (!keep(step)) continue;
    const { withPrevious, ...fields } = step;
    result.push(withPrevious && hasPrevious ? step : fields);
    hasPrevious = true;
  }
  return result;
}

export function sequencePhases(steps) {
  const phases = [];
  for (const step of steps) {
    if (!step.withPrevious || !phases.length) phases.push([]);
    phases.at(-1).push(step);
  }
  return phases;
}

function normalizeSequence(raw, tracks) {
  if (!Array.isArray(raw?.steps)) throw new Error("动作顺序格式无效");
  if (raw.steps.length > MAX_SEQUENCE_STEPS) {
    throw new Error("动作顺序最多 " + MAX_SEQUENCE_STEPS + " 步");
  }
  const ids = new Set();
  const modes = new Map();
  const positions = new Map();
  const simultaneous = new Set();
  const steps = raw.steps.map((step, index) => {
    const id = step?.id;
    const componentId = step?.componentId;
    const mode = step?.mode;
    if (typeof id !== "string" || !id.trim() || id.length > 128 + AUTO_TRACK_STEP_PREFIX.length || ids.has(id)) {
      throw new Error("动作步骤标识无效或重复");
    }
    ids.add(id);
    const track = tracks.get(componentId);
    if (!track) throw new Error("动作步骤需要指向一个已有铰链");
    if (mode !== undefined && !["angle", "track", "move"].includes(mode)) throw new Error("动作步骤模式无效");
    if (modes.get(componentId) === "track" || (mode === "track" && modes.has(componentId))) {
      throw new Error("使用原关键帧的铰链只能有一个步骤。若要添加多步，请改用角度动作。");
    }
    modes.set(componentId, mode);
    if (step.withPrevious !== undefined && typeof step.withPrevious !== "boolean") {
      throw new Error("动作同步设置无效");
    }
    const withPrevious = index > 0 && step.withPrevious === true;
    if (!withPrevious) simultaneous.clear();
    if (simultaneous.has(componentId)) throw new Error("同一铰链在同一时刻只能执行一个动作");
    simultaneous.add(componentId);
    const duration = bounded(step.duration, MIN_ANIMATION_DURATION, MAX_ANIMATION_DURATION, "动作时长");
    const common = { id, componentId, duration,
      ...(mode !== undefined ? { mode } : {}),
      ...(withPrevious ? { withPrevious } : {}),
    };
    if (mode === "move") {
      if (["fromX", "fromY", "toX", "toY"].some(field => step[field] !== undefined)) {
        const fromX = bounded(step.fromX, -LIMIT, LIMIT, "初始 X 偏移");
        const fromY = bounded(step.fromY, -LIMIT, LIMIT, "初始 Y 偏移");
        const toX = bounded(step.toX, -LIMIT, LIMIT, "最终 X 偏移");
        const toY = bounded(step.toY, -LIMIT, LIMIT, "最终 Y 偏移");
        if (fromX === toX && fromY === toY) throw new Error("初始位置和最终位置不能相同");
        positions.set(componentId, { x: toX, y: toY });
        return { ...common, fromX, fromY, toX, toY };
      }
      const dx = bounded(step.dx, -LIMIT, LIMIT, "横向移动距离");
      const dy = bounded(step.dy, -LIMIT, LIMIT, "纵向移动距离");
      if (dx === 0 && dy === 0) throw new Error("请输入横向或纵向移动距离");
      const previous = positions.get(componentId) ?? keyAt(track.keys, 1);
      positions.set(componentId, {
        x: bounded(tidy(previous.x + dx), -LIMIT, LIMIT, "累计横向偏移"),
        y: bounded(tidy(previous.y + dy), -LIMIT, LIMIT, "累计纵向偏移"),
      });
      return { ...common, dx, dy };
    }
    const { min: minAngle, max: maxAngle } = trackAngleRange(track);
    const from = mode === "track" && step.fromAngle === undefined ? trackKeyAngle(track, 0) : step.fromAngle;
    const to = mode === "track" && step.toAngle === undefined ? trackKeyAngle(track, 1) : step.toAngle;
    return {
      ...common,
      fromAngle: bounded(from, minAngle, maxAngle, "动作起始角度"),
      toAngle: bounded(to, minAngle, maxAngle, "动作结束角度"),
    };
  });
  if ((sequenceTiming(steps).at(-1)?.elapsed ?? 0) > sequenceTicks(MAX_ANIMATION_DURATION)) {
    throw new Error("动作总时长不能超过 " + MAX_ANIMATION_DURATION + " 秒");
  }
  return { steps };
}

export function normalizeAnimation(raw, components = []) {
  if (raw === undefined) return undefined;
  const duration = raw?.duration ?? DEFAULT_ANIMATION_DURATION;
  if (!raw || !Array.isArray(raw.tracks) || !Number.isFinite(duration)) {
    throw new Error("太阳翼动画格式无效");
  }
  if (raw.tracks.length > MAX_ANIMATION_TRACKS) {
    throw new Error("太阳翼轨道最多 " + MAX_ANIMATION_TRACKS + " 条");
  }

  const componentIds = new Set(components.map((component) => component.id));
  const tracks = new Map();
  for (const track of raw.tracks) {
    const componentId = track?.componentId;
    if (typeof componentId !== "string" || !componentIds.has(componentId)) {
      throw new Error("太阳翼轨道引用了不存在的装配零件");
    }
    if (tracks.has(componentId)) throw new Error("一个装配零件只能拥有一条太阳翼轨道");
    if (!Array.isArray(track.keys) || !track.keys.length || track.keys.length > MAX_ANIMATION_KEYS) {
      throw new Error("每条太阳翼轨道需要 1 至 " + MAX_ANIMATION_KEYS + " 个关键帧");
    }

    const hinge = normalizeHinge(track);
    const keys = new Map();
    for (const key of track.keys) {
      const frame = normalizeKey(key, hinge);
      keys.set(frame.t, frame);
    }
    tracks.set(componentId, {
      componentId,
      parentId: track.parentId ?? null,
      ...(track.parentId == null && track.fixedToBody === true ? { fixedToBody: true } : {}),
      x: bounded(track.x, -LIMIT, LIMIT, "铰点 X"),
      y: bounded(track.y, -LIMIT, LIMIT, "铰点 Y"),
      ...hinge,
      keys: [...keys.values()].sort((a, b) => a.t - b.t),
    });
  }

  for (const track of tracks.values()) {
    if (track.parentId !== null && !tracks.has(track.parentId)) {
      throw new Error("太阳翼父铰链需要指向另一条轨道");
    }
  }
  const validated = new Set();
  for (const track of tracks.values()) {
    const path = new Set();
    let next = track;
    while (next && !validated.has(next.componentId)) {
      if (path.has(next.componentId)) throw new Error("太阳翼铰链不能互相循环引用");
      path.add(next.componentId);
      next = tracks.get(next.parentId);
    }
    for (const id of path) validated.add(id);
  }

  return {
    duration: tidy(clamp(duration, MIN_ANIMATION_DURATION, MAX_ANIMATION_DURATION)),
    tracks: [...tracks.values()],
    ...(raw.sequence !== undefined ? { sequence: normalizeSequence(raw.sequence, tracks) } : {}),
  };
}

function retimeTrack(track, { start, end }, totalTicks) {
  const first = keyAt(track.keys, 0), last = keyAt(track.keys, 1);
  const keys = new Map();
  function place(key, elapsed) {
    keys.set(elapsed, { ...key, t: elapsed / totalTicks });
  }
  place(first, 0);
  place(first, start);
  for (const key of track.keys) place(key, start + (end - start) * key.t);
  place(last, end);
  place(last, totalTicks);
  return [...keys.values()];
}

export function resolveSequence(animation) {
  if (!animation?.tracks.length) return animation;
  const stages = sequenceSteps(animation);
  const timing = sequenceTiming(stages);
  const totalTicks = timing.at(-1)?.elapsed ?? 0;
  const stagesByTrack = new Map();
  for (const [index, step] of stages.entries()) {
    const entries = stagesByTrack.get(step.componentId) ?? [];
    entries.push({ step, ...timing[index] });
    stagesByTrack.set(step.componentId, entries);
  }

  const tracks = animation.tracks.map(track => {
    const entries = stagesByTrack.get(track.componentId);
    const rest = keyAt(track.keys, 1);
    if (!entries) return { ...track, keys: [{ ...rest, t: 0 }, { ...rest, t: 1 }] };
    if (entries[0].step.mode === "track") return { ...track, keys: retimeTrack(track, entries[0], totalTicks) };
    const angleField = track.hingeType === "fold" ? "foldAngle" : "rotation";
    const initialAngle = entries.find(({ step }) => step.mode !== "move")?.step.fromAngle ?? trackKeyAngle(track, 1);
    let pose = { ...rest, [angleField]: initialAngle };
    const firstMove = entries.find(({ step }) => step.mode === "move")?.step;
    if (firstMove?.fromX !== undefined) pose = { ...pose, x: firstMove.fromX, y: firstMove.fromY };
    const keys = new Map([[0, pose]]);
    for (const { step, start, end } of entries) {
      if (step.mode === "move") {
        const { fromX, fromY, toX, toY } = moveEndpoints(step, pose);
        if (start > 0 && (fromX !== pose.x || fromY !== pose.y)) {
          // Keep the preceding pose until one tick before a disconnected move starts.
          keys.set(start - 1, pose);
        }
        keys.set(start, { ...pose, x: fromX, y: fromY });
        pose = { ...pose, x: toX, y: toY };
      } else {
        keys.set(start, pose);
        pose = { ...pose, [angleField]: step.toAngle };
      }
      keys.set(end, pose);
    }
    keys.set(totalTicks, pose);
    return { ...track, keys: [...keys].sort(([a], [b]) => a - b).map(([elapsed, key]) => ({ ...key, t: elapsed / totalTicks })) };
  });

  return { duration: stages.length ? totalTicks / SEQUENCE_TICKS_PER_SECOND : animation.duration, tracks };
}

function keyAt(keys, t) {
  if (t <= keys[0].t) return keys[0];
  if (t >= keys.at(-1).t) return keys.at(-1);

  let left = 0, right = keys.length - 1;
  while (right - left > 1) {
    const mid = Math.floor((left + right) / 2);
    if (keys[mid].t <= t) left = mid;
    else right = mid;
  }
  const a = keys[left], b = keys[right];
  const fraction = (t - a.t) / (b.t - a.t);
  const linear = (start, end) => start + (end - start) * fraction;
  const key = {
    x: linear(a.x, b.x),
    y: linear(a.y, b.y),
    rotation: linear(a.rotation, b.rotation),
    scaleX: linear(a.scaleX, b.scaleX),
    visible: a.visible,
  };
  if (a.foldAngle !== undefined || b.foldAngle !== undefined) {
    key.foldAngle = linear(keyFoldAngle(a), keyFoldAngle(b));
  }
  return key;
}

export function sampleTrack(track, t) {
  const time = Number.isFinite(t) ? clamp(t, 0, 1) : 0;
  const key = keyAt(track.keys, time);
  return {
    ...key,
    ...(track.hingeType === "fold" ? { foldAngle: keyFoldAngle(key) } : {}),
    t: time,
  };
}

export function trackSpriteRotation(track) {
  // The native scale acts on X. Pre-rotate the artwork so Y lies along the folding axis.
  if (track.hingeType === "parallelogram") return 0;
  return track.hingeType === "fold"
    ? DEFAULT_FOLD_AXIS - (track.axisAngle ?? DEFAULT_FOLD_AXIS)
    : track.spriteRotation ?? 0;
}

function reflectedHingePoint({ x, y }, { cos, sin, distance }) {
  const offset = 2 * (x * cos + y * sin - distance);
  return { x: x - offset * cos, y: y - offset * sin };
}

function centeredDegrees(angle, period) {
  const half = period / 2;
  return ((angle + half) % period + period) % period - half;
}

export function mirrorHingeTrack(track, axis) {
  const hinge = { ...track, ...reflectedHingePoint(track, axis) };
  if (track.hingeType === "fold") {
    hinge.axisAngle = centeredDegrees(2 * axis.rotation + 180 - (track.axisAngle ?? DEFAULT_FOLD_AXIS), 360);
    if (track.extrusion) hinge.extrusionSide = -(track.extrusionSide ?? -1);
  } else if (track.hingeType === "parallelogram") {
    // Reverse the reflected bottom tangent so its left-hand normal still points into the plate.
    hinge.axisAngle = centeredDegrees(2 * axis.rotation - (track.axisAngle ?? 0), 360);
    hinge.direction = -(track.direction ?? 1);
    hinge.extrusionSide = -(track.extrusionSide ?? -1);
  } else {
    // A point hinge's legacy width projection also follows the reflected world basis.
    hinge.spriteRotation = centeredDegrees(-2 * axis.rotation - trackSpriteRotation(track), 180);
  }
  return hinge;
}

export function mirrorHingeFrame(frame, track, mirroredTrack, axis) {
  const sourceBasis = frame.spriteRotation ?? trackSpriteRotation(track);
  const spriteRotation = trackSpriteRotation(mirroredTrack);
  // The artwork was already reflected. Conjugating its rigid rotation reverses the angle.
  const authoredRotation = frame.rotation + sourceBasis;
  let matrix = frame.matrix;
  if (matrix) {
    const { cos, sin } = axis;
    const cross = -2 * cos * sin;
    const reflection = { a: 1 - 2 * cos * cos, b: cross, c: cross, d: 1 - 2 * sin * sin };
    const rawArtwork = multiplyMatrix(matrix, rotationMatrix(sourceBasis));
    const mirroredRaw = multiplyMatrix(multiplyMatrix(reflection, rawArtwork), reflection);
    matrix = multiplyMatrix(mirroredRaw, rotationMatrix(-spriteRotation));
  }
  return {
    ...frame,
    ...reflectedHingePoint(frame, axis),
    rotation: -authoredRotation - spriteRotation,
    spriteRotation,
    ...(matrix ? { matrix } : {}),
    ...(frame.lift ? { lift: reflectedHingePoint(frame.lift, { ...axis, distance: 0 }) } : {}),
  };
}

function multiplyMatrix(left, right) {
  return {
    a: left.a * right.a + left.c * right.b,
    b: left.b * right.a + left.d * right.b,
    c: left.a * right.c + left.c * right.d,
    d: left.b * right.c + left.d * right.d,
  };
}

function rotationMatrix(degrees) {
  const radians = degrees * DEGREES_TO_RADIANS;
  const cos = Math.cos(radians), sin = Math.sin(radians);
  return { a: cos, b: sin, c: -sin, d: cos };
}

function parallelogramMatrix(track, angle) {
  const radians = angle * DEGREES_TO_RADIANS;
  const stretch = track.stretch ?? DEFAULT_PARALLELOGRAM_STRETCH;
  const axis = track.axisAngle ?? 0;
  const shear = {
    a: 1, b: 0,
    c: (track.direction ?? 1) * Math.sin(radians),
    d: stretch + (1 - stretch) * Math.cos(radians),
  };
  return axis && angle ? multiplyMatrix(multiplyMatrix(rotationMatrix(axis), shear), rotationMatrix(-axis)) : shear;
}

function rotateOffset(x, y, degrees) {
  const radians = degrees * DEGREES_TO_RADIANS;
  const cos = Math.cos(radians), sin = Math.sin(radians);
  return { x: x * cos - y * sin, y: x * sin + y * cos };
}

export function poseOffset(frame, x, y) {
  if (frame.spriteRotation) {
    ({ x, y } = rotateOffset(x, y, frame.spriteRotation));
  }
  if (frame.matrix) {
    const { a, b, c, d } = frame.matrix;
    return { x: a * x + c * y, y: b * x + d * y };
  }
  return rotateOffset(x * frame.scaleX, y, frame.rotation);
}

function frameAt(track, t, tracks, memo) {
  const cached = memo.get(track.componentId);
  if (cached) return cached.frame;
  const key = keyAt(track.keys, t);
  const folding = track.hingeType === "fold";
  const parallelogram = track.hingeType === "parallelogram";
  const localRotation = parallelogram ? 0 : key.rotation;
  const spriteRotation = trackSpriteRotation(track);
  const foldRadians = folding ? keyFoldAngle(key) * DEGREES_TO_RADIANS : 0;
  const cosine = Math.cos(foldRadians);
  const projection = folding ? cosine + (track.stretch ?? 0) * (1 - Math.abs(cosine)) : parallelogram ? 1 : key.scaleX;
  const parent = tracks.get(track.parentId);
  const frame = {
    x: track.x + key.x,
    y: track.y + key.y,
    rotation: localRotation - spriteRotation,
    scaleX: folding && Math.abs(projection) < 1e-12 ? 0 : projection,
    visible: key.visible,
    ...(folding || spriteRotation ? { spriteRotation } : {}),
  };
  let childBasis = parallelogram ? parallelogramMatrix(track, key.rotation) : undefined;
  if (childBasis) frame.matrix = childBasis;
  if (parallelogram && track.extrusion) {
    const side = -(track.extrusionSide ?? -1) * (track.direction ?? 1);
    const lift = side * track.extrusion * Math.sin(key.rotation * DEGREES_TO_RADIANS);
    frame.lift = rotateOffset(0, lift, track.axisAngle ?? 0);
  } else if (folding && track.extrusion) {
    // The pre-rotated artwork's positive X points opposite the hinge's world normal.
    const lift = -(track.extrusionSide ?? -1) * track.extrusion * Math.sin(foldRadians);
    frame.lift = rotateOffset(0, lift, track.axisAngle ?? DEFAULT_FOLD_AXIS);
  }
  if (parent) {
    const pose = frameAt(parent, t, tracks, memo);
    const offset = poseOffset(pose, frame.x - parent.x, frame.y - parent.y);
    frame.x = pose.x + offset.x;
    frame.y = pose.y + offset.y;
    const parentRotation = pose.rotation + (pose.spriteRotation ?? 0);
    frame.rotation += parentRotation;
    frame.visible = frame.visible && pose.visible;
    const inherited = memo.get(parent.componentId).childBasis;
    if (frame.lift) {
      frame.lift = inherited ? poseOffset({ matrix: inherited }, frame.lift.x, frame.lift.y)
        : rotateOffset(frame.lift.x, frame.lift.y, parentRotation);
    }
    if (parallelogram) {
      const parentBasis = inherited ?? rotationMatrix(parentRotation);
      childBasis = multiplyMatrix(parentBasis, childBasis);
      frame.matrix = childBasis;
    } else if (inherited) {
      // The new affine carrier moves the full descendants. A legacy fold still projects only its own plate.
      childBasis = multiplyMatrix(inherited, rotationMatrix(localRotation));
      const plate = multiplyMatrix(
        rotationMatrix(localRotation - spriteRotation),
        { a: frame.scaleX, b: 0, c: 0, d: 1 },
      );
      frame.matrix = multiplyMatrix(inherited, plate);
    }
  }
  memo.set(track.componentId, { frame, childBasis });
  return frame;
}

export function sampleAnimation(animation, t) {
  const time = Number.isFinite(t) ? clamp(t, 0, 1) : 0;
  const tracks = new Map((animation?.tracks ?? []).map((track) => [track.componentId, track]));
  const frames = new Map();
  const memo = new Map();
  for (const [id, track] of tracks) frames.set(id, frameAt(track, time, tracks, memo));
  return frames;
}

export function bakeAnimation(animation) {
  const tracks = new Map((animation?.tracks ?? []).map((track) => [track.componentId, track]));
  const baked = new Map([...tracks.keys()].map((id) => [id, []]));
  if (!tracks.size) return baked;

  const steps = Math.max(120, Math.ceil(animation.duration * 30));
  const schedule = new Map();
  for (let i = 0; i <= steps; i++) {
    const t = i / steps;
    schedule.set(Math.fround(t), { t, ids: new Set(tracks.keys()) });
  }

  function include(t, id) {
    // Unity stores curve times as float32. Keep the authored time when a regular sample rounds to the same value.
    const floatTime = Math.fround(t);
    let sample = schedule.get(floatTime);
    if (!sample) {
      sample = { t, ids: new Set() };
      schedule.set(floatTime, sample);
    }
    sample.t = t;
    sample.ids.add(id);
  }

  for (const [id, track] of tracks) {
    for (let ancestor = track; ancestor; ancestor = tracks.get(ancestor.parentId)) {
      ancestor.keys.forEach((key, index) => {
        include(key.t, id);
        const previous = ancestor.keys[index - 1];
        if (previous && previous.visible !== key.visible) {
          // A close hold frame lets a linear runtime curve switch without a visible fade.
          const before = key.t - Math.min(VISIBILITY_LEAD, (key.t - previous.t) / 2);
          include(before, id);
        }
      });
    }
  }
  for (const { t, ids } of [...schedule.values()].sort((a, b) => a.t - b.t)) {
    const memo = new Map();
    for (const id of ids) {
      baked.get(id).push({ t, ...frameAt(tracks.get(id), t, tracks, memo) });
    }
  }
  return baked;
}
