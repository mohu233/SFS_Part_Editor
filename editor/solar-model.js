export const DEFAULT_ANIMATION_DURATION = 2;
export const MIN_ANIMATION_DURATION = .1;
export const MAX_ANIMATION_DURATION = 60;
export const MAX_ANIMATION_TRACKS = 64;
export const MAX_ANIMATION_KEYS = 64;
export const MAX_SEQUENCE_STEPS = MAX_ANIMATION_TRACKS;

const SEQUENCE_TICKS_PER_SECOND = 10000;
const AUTO_TRACK_STEP_PREFIX = "auto-track:";
const LIMIT = 200;
const DEFAULT_FOLD_AXIS = 90;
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
  if (raw.hingeType === "rotate") return { hingeType: "rotate" };
  if (raw.hingeType !== "fold") throw new Error("太阳翼铰链类型无效");
  return {
    hingeType: "fold",
    axisAngle: bounded(raw.axisAngle ?? DEFAULT_FOLD_AXIS, -360, 360, "折线铰链方向"),
    ...(raw.axisLength !== undefined ? {
      axisLength: bounded(raw.axisLength, .005, MAX_HINGE_LENGTH, "折线铰链长度"),
    } : {}),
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

function normalizeKey(raw, folding) {
  if (!raw || typeof raw !== "object" || Array.isArray(raw)) {
    throw new Error("太阳翼关键帧无效");
  }
  if (raw.visible !== undefined && typeof raw.visible !== "boolean") {
    throw new Error("太阳翼关键帧的可见性无效");
  }
  const key = {
    t: bounded(raw.t, 0, 1, "关键帧时间"),
    x: bounded(raw.x ?? 0, -LIMIT, LIMIT, "关键帧 X 偏移"),
    y: bounded(raw.y ?? 0, -LIMIT, LIMIT, "关键帧 Y 偏移"),
    rotation: bounded(raw.rotation ?? 0, -360, 360, "关键帧旋转角"),
    scaleX: bounded(raw.scaleX ?? 1, -1, 1, "关键帧投影宽度比例"),
    visible: raw.visible ?? true,
  };
  if (folding || raw.foldAngle !== undefined) {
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

function normalizeSequence(raw, tracks) {
  if (!Array.isArray(raw?.steps)) throw new Error("动作顺序格式无效");
  if (raw.steps.length > MAX_SEQUENCE_STEPS) {
    throw new Error("动作顺序最多 " + MAX_SEQUENCE_STEPS + " 步");
  }
  const ids = new Set();
  const modes = new Map();
  let elapsed = 0;
  const steps = raw.steps.map(step => {
    const id = step?.id;
    const componentId = step?.componentId;
    const mode = step?.mode;
    if (typeof id !== "string" || !id.trim() || id.length > 128 + AUTO_TRACK_STEP_PREFIX.length || ids.has(id)) {
      throw new Error("动作步骤标识无效或重复");
    }
    ids.add(id);
    const track = tracks.get(componentId);
    if (!track) throw new Error("动作步骤需要指向一个已有铰链");
    if (mode !== undefined && mode !== "angle" && mode !== "track") throw new Error("动作步骤模式无效");
    if (modes.get(componentId) === "track" || (mode === "track" && modes.has(componentId))) {
      throw new Error("使用原关键帧的铰链只能有一个步骤。若要添加多步，请改用角度动作。");
    }
    modes.set(componentId, mode);
    const folding = track.hingeType === "fold";
    const minAngle = folding ? 0 : -360;
    const maxAngle = folding ? 180 : 360;
    const duration = bounded(step.duration, MIN_ANIMATION_DURATION, MAX_ANIMATION_DURATION, "动作时长");
    elapsed += sequenceTicks(duration);
    const from = mode === "track" && step.fromAngle === undefined ? trackKeyAngle(track, 0) : step.fromAngle;
    const to = mode === "track" && step.toAngle === undefined ? trackKeyAngle(track, 1) : step.toAngle;
    return {
      id, componentId,
      ...(mode !== undefined ? { mode } : {}),
      fromAngle: bounded(from, minAngle, maxAngle, "动作起始角度"),
      toAngle: bounded(to, minAngle, maxAngle, "动作结束角度"),
      duration,
    };
  });
  if (elapsed > sequenceTicks(MAX_ANIMATION_DURATION)) {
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
      const frame = normalizeKey(key, hinge.hingeType === "fold");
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
  let totalTicks = 0;
  const timelines = new Map();
  for (const step of stages) {
    const start = totalTicks;
    totalTicks += sequenceTicks(step.duration);
    if (step.mode === "track") {
      timelines.set(step.componentId, { start, end: totalTicks });
      continue;
    }
    let timeline = timelines.get(step.componentId);
    if (!timeline) {
      timeline = { angle: step.fromAngle, keys: new Map([[0, step.fromAngle]]) };
      timelines.set(step.componentId, timeline);
    }
    timeline.keys.set(start, timeline.angle);
    timeline.angle = step.toAngle;
    timeline.keys.set(totalTicks, timeline.angle);
  }

  const tracks = animation.tracks.map(track => {
    const timeline = timelines.get(track.componentId);
    const rest = keyAt(track.keys, 1);
    if (!timeline) return { ...track, keys: [{ ...rest, t: 0 }, { ...rest, t: 1 }] };
    if (!timeline.keys) return { ...track, keys: retimeTrack(track, timeline, totalTicks) };
    timeline.keys.set(totalTicks, timeline.angle);
    const angleField = track.hingeType === "fold" ? "foldAngle" : "rotation";
    const keys = [...timeline.keys].map(([elapsed, angle]) => ({
      ...rest, t: elapsed / totalTicks, [angleField]: angle,
    }));
    return { ...track, keys };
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
  return {
    ...frame,
    ...reflectedHingePoint(frame, axis),
    rotation: -authoredRotation - spriteRotation,
    spriteRotation,
  };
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
  return rotateOffset(x * frame.scaleX, y, frame.rotation);
}

function frameAt(track, t, tracks, memo) {
  const cached = memo.get(track.componentId);
  if (cached) return cached;
  const key = keyAt(track.keys, t);
  const folding = track.hingeType === "fold";
  const spriteRotation = trackSpriteRotation(track);
  const projection = folding ? Math.cos(keyFoldAngle(key) * DEGREES_TO_RADIANS) : key.scaleX;
  const parent = tracks.get(track.parentId);
  const frame = {
    x: track.x + key.x,
    y: track.y + key.y,
    rotation: key.rotation - spriteRotation,
    scaleX: folding && Math.abs(projection) < 1e-12 ? 0 : projection,
    visible: key.visible,
    ...(folding || spriteRotation ? { spriteRotation } : {}),
  };
  if (parent) {
    const pose = frameAt(parent, t, tracks, memo);
    // Project the hinge separation, while each child keeps its own plate projection.
    const offset = poseOffset(pose, frame.x - parent.x, frame.y - parent.y);
    frame.x = pose.x + offset.x;
    frame.y = pose.y + offset.y;
    frame.rotation += pose.rotation + (pose.spriteRotation ?? 0);
    frame.visible = frame.visible && pose.visible;
  }
  memo.set(track.componentId, frame);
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
