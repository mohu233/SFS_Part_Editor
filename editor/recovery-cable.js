const gravity = 9.81;
const fixedStep = 1 / 120;
const singleHookWindow = 0.42;
const maxCatchTilt = Math.PI / 6;
const maxTouchdownTilt = Math.PI / 12;
const epsilon = 1e-8;

const clamp = (value, min, max) => Math.min(max, Math.max(min, value));
const bounded = (value, minimum, maximum, fallback) => Number.isFinite(value)
  ? clamp(value, minimum, maximum) : fallback;

function readPair(points, defaults) {
  return defaults.map((fallback, index) => {
    const point = points?.[index];
    return {
      x: Number.isFinite(point?.x) ? point.x : fallback.x,
      y: Number.isFinite(point?.y) ? point.y : fallback.y,
    };
  });
}

function hookOffsets(trial) {
  const c = Math.cos(trial.angle), s = Math.sin(trial.angle);
  return trial.hooks.map(({ x, y }) => ({ x: c * x - s * y, y: s * x + c * y }));
}

function updateTips(trial) {
  trial.tips = hookOffsets(trial).map(offset => ({
    x: trial.x + offset.x,
    y: trial.y + offset.y,
  }));
}

function ropePoints(trial, tips) {
  return [trial.anchors[0], ...trial.attachedHooks.map(index => tips[index]), trial.anchors[1]];
}

function ropeHeight(trial, x) {
  const [left, right] = trial.anchors;
  const t = clamp((x - left.x) / (right.x - left.x), 0, 1);
  return left.y + t * (right.y - left.y);
}

function setPhase(trial, phase) {
  if (trial.phase === phase) return;
  trial.phase = phase;
  trial.phaseTime = 0;
}

function finish(trial, phase, reason) {
  setPhase(trial, phase);
  trial.reason = reason;
  trial.terminal = true;
  trial.latched.fill(false);
  trial.attachedHooks.length = 0;
  trial.rope = ropePoints(trial, trial.tips);
  trial.tension = trial.extension = 0;
}

/**
 * Local positions are in the ship's plane with Y pointing up. The stage has
 * unit mass, so stiffness and damping are tuned per unit stage mass.
 */
export function createRecoveryTrial(setup = {}, options = {}) {
  const anchors = readPair(setup.anchors, [{ x: -8, y: 20 }, { x: 8, y: 20 }]);
  const hooks = readPair(setup.hooks, [{ x: -3, y: 3 }, { x: 3, y: 3 }]);
  const [left, right] = anchors;
  if (right.x - left.x < 0.5 || hooks[1].x - hooks[0].x < 0.1) {
    throw new Error("拦阻索需要从左到右设置锚点和钩尖");
  }
  const deckY = Number.isFinite(setup.deckY) ? setup.deckY : 0;
  const keel = bounded(setup.keel, 0.1, 500, 6);
  if (Math.min(left.y - hooks[0].y, right.y - hooks[1].y) <= deckY + keel) {
    throw new Error("捕获线与甲板之间需要留出缓冲空间");
  }
  const midX = (left.x + right.x) / 2;
  const trial = {
    anchors, hooks, deckY, keel,
    stiffness: bounded(setup.stiffness, 0.1, 2000, 120),
    damping: bounded(setup.damping, 0, 180, 28),
    payoutSpeed: bounded(setup.payoutSpeed, 0.1, 12, 2),
    maxExtension: bounded(setup.maxExtension, 0.1, 300, 4),
    maxSpeed: bounded(setup.maxSpeed, 0.1, 100, 10),
    inertia: Math.max(0.5, (keel * keel + Math.max(Math.abs(hooks[0].y), Math.abs(hooks[1].y)) ** 2) / 3),
    armed: options.armed !== false,
    x: midX + bounded(options.offset, -500, 500, 0),
    y: 0,
    angle: bounded(options.tilt, -Math.PI / 2, Math.PI / 2, 0),
    vx: 0,
    vy: -bounded(options.speed, 0.05, 100, 4),
    omega: 0,
    phase: "approach",
    terminal: false,
    latched: [false, false],
    attachedHooks: [],
    tips: [],
    rope: anchors.slice(),
    restLength: Math.hypot(right.x - left.x, right.y - left.y),
    tension: 0,
    extension: 0,
    elapsed: 0,
    phaseTime: 0,
    stableTime: 0,
    carry: 0,
  };
  const offsets = hookOffsets(trial);
  const startAbove = Math.min(7, Math.max(3, -trial.vy * 0.8));
  trial.y = Math.max(...offsets.map(offset => ropeHeight(trial, trial.x + offset.x) - offset.y)) + startAbove;
  updateTips(trial);
  return trial;
}

const difference = (a, b) => ({ x: a.x - b.x, y: a.y - b.y });
const cross = (a, b) => a.x * b.y - a.y * b.x;
const dot = (a, b) => a.x * b.x + a.y * b.y;
const interpolate = (a, b, fraction) => ({ x: a.x + (b.x - a.x) * fraction, y: a.y + (b.y - a.y) * fraction });

function descendingContact(before, after, oldLeft, oldRight, newLeft, newRight, dt) {
  const span = difference(oldRight, oldLeft);
  const offset = difference(before, oldLeft);
  const spanDelta = difference(difference(newRight, newLeft), span);
  const offsetDelta = difference(difference(after, newLeft), offset);
  // Select the downward root of cross(span(t), offset(t)). Its negative derivative
  // gives contact speed normal to the moving rope segment.
  const a = cross(spanDelta, offsetDelta);
  const b = cross(span, offsetDelta) + cross(spanDelta, offset);
  const c = cross(span, offset);
  let fraction;
  let derivative;
  if (Math.abs(a) <= epsilon * Math.abs(b)) {
    if (b >= 0) return null;
    fraction = -c / b;
    derivative = b;
  } else {
    const discriminant = b * b - 4 * a * c;
    if (discriminant <= 0) return null;
    const root = Math.sqrt(discriminant);
    fraction = b < 0 ? 2 * c / (-b + root) : (-b - root) / (2 * a);
    derivative = -root;
  }
  if (fraction < -epsilon || fraction > 1 + epsilon) return null;
  fraction = clamp(fraction, 0, 1);
  const hitSpan = difference(interpolate(oldRight, newRight, fraction), interpolate(oldLeft, newLeft, fraction));
  const hitOffset = difference(interpolate(before, after, fraction), interpolate(oldLeft, newLeft, fraction));
  const squaredLength = dot(hitSpan, hitSpan);
  if (squaredLength <= epsilon) return null;
  const along = dot(hitSpan, hitOffset) / squaredLength;
  if (along <= epsilon || along >= 1 - epsilon) return null;
  return { fraction, speed: -derivative / (Math.sqrt(squaredLength) * dt) };
}

function firstContact(trial, previousTips, remaining) {
  const before = ropePoints(trial, previousTips);
  const after = ropePoints(trial, trial.tips);
  let first = null;
  for (const [hook, tip] of trial.tips.entries()) {
    if (trial.latched[hook]) continue;
    for (let segment = 0; segment < before.length - 1; segment++) {
      const hit = descendingContact(previousTips[hook], tip, before[segment], before[segment + 1],
        after[segment], after[segment + 1], remaining);
      if (hit && (!first || hit.fraction < first.fraction)) first = { ...hit, hook, segment };
    }
  }
  return first;
}

function catchHooks(trial, previousTips) {
  if (trial.armed && Math.abs(trial.angle) <= maxCatchTilt) {
    let remaining = fixedStep;
    let before = previousTips;
    while (trial.attachedHooks.length < trial.tips.length) {
      const hit = firstContact(trial, before, remaining);
      if (!hit) break;
      if (hit.speed > trial.maxSpeed) return finish(trial, "overload", "capture-speed");
      trial.attachedHooks.splice(hit.segment, 0, hit.hook);
      trial.latched[hit.hook] = true;
      // Keep an interval for a simultaneous second hit at the end of the step.
      const fraction = Math.min(hit.fraction, 1 - 1e-6);
      before = before.map((tip, index) => interpolate(tip, trial.tips[index], fraction));
      remaining *= 1 - fraction;
    }
  }
  const count = trial.attachedHooks.length;
  if (count === 2) {
    setPhase(trial, "brake");
  } else if (count === 1) {
    setPhase(trial, "single");
    if (trial.phaseTime >= singleHookWindow) finish(trial, "missed", "single-hook");
  } else if (trial.tips.every(tip => tip.y < ropeHeight(trial, tip.x) - 1.2)) {
    finish(trial, "missed", trial.armed ? "alignment" : "folded");
  }
}

function applyCableForces(trial, clearance) {
  const directions = trial.rope.slice(1).map((point, index) => {
    const span = difference(point, trial.rope[index]);
    const length = Math.hypot(span.x, span.y);
    return length > epsilon ? { x: span.x / length, y: span.y / length, length } : { x: 0, y: 0, length };
  });
  let length = 0;
  for (const span of directions) length += span.length;
  let pullX = 0, pullY = 0, twist = 0;
  for (const [index, hook] of trial.attachedHooks.entries()) {
    const pull = difference(directions[index + 1], directions[index]);
    const arm = difference(trial.tips[hook], trial);
    pullX += pull.x;
    pullY += pull.y;
    twist += cross(arm, pull);
  }
  const payout = trial.phase === "lower" ? trial.payoutSpeed * clamp(pullY, 0, 2) * clamp(clearance / 3, .22, 1) : 0;
  trial.restLength += payout * fixedStep;
  trial.extension = Math.max(0, length - trial.restLength);
  if (trial.extension > trial.maxExtension) return finish(trial, "overload", "extension");
  const stretchRate = -pullX * trial.vx - pullY * trial.vy - twist * trial.omega - payout;
  // One tension along the entire cable. Both outer spans contribute at a hook,
  // including when the two hooks lie on the same side of the midpoint.
  trial.tension = trial.extension > 0 ? Math.max(0, (trial.stiffness * trial.extension + trial.damping * stretchRate) * .5) : 0;
  trial.vx += trial.tension * pullX * fixedStep;
  trial.vy += (trial.tension * pullY - gravity) * fixedStep;
  trial.omega += trial.tension * twist / trial.inertia * fixedStep;
}

function hullDepth(trial) {
  const guideWidth = Math.max(...trial.hooks.map(hook => Math.abs(hook.x))) * 0.65;
  return trial.keel * Math.cos(trial.angle) + guideWidth * Math.abs(Math.sin(trial.angle));
}

function physicsStep(trial) {
  trial.elapsed += fixedStep;
  trial.phaseTime += fixedStep;
  const before = trial.tips;
  if (trial.attachedHooks.length) {
    applyCableForces(trial, trial.y - hullDepth(trial) - trial.deckY);
    if (trial.terminal) return;
  }
  trial.x += trial.vx * fixedStep;
  trial.y += trial.vy * fixedStep;
  trial.angle += trial.omega * fixedStep;
  updateTips(trial);

  if (trial.phase === "approach" || trial.phase === "single") catchHooks(trial, before);
  if (trial.terminal) return;
  trial.rope = ropePoints(trial, trial.tips);

  const supportY = trial.deckY + hullDepth(trial);
  if (trial.y <= supportY) {
    trial.y = supportY;
    updateTips(trial);
    const stable = trial.phase === "lower" && Math.abs(trial.vy) <= 2.5 &&
      Math.abs(trial.angle) <= maxTouchdownTilt && trial.x >= trial.anchors[0].x && trial.x <= trial.anchors[1].x;
    if (stable) {
      trial.vx = trial.vy = trial.omega = 0;
      finish(trial, "landed", "deck");
    } else if (trial.latched.some(Boolean)) finish(trial, "overload", "deck-impact");
    else finish(trial, "missed", trial.armed ? "alignment" : "folded");
    return;
  }

  if (trial.phase === "brake") {
    const stable = Math.abs(trial.vx) < 0.4 && Math.abs(trial.vy) < 0.5 && Math.abs(trial.omega) < 0.12;
    trial.stableTime = stable ? trial.stableTime + fixedStep : 0;
    if (trial.phaseTime > 0.4 && trial.stableTime >= 0.22) setPhase(trial, "lower");
    else if (trial.phaseTime > 14) finish(trial, "overload", "unstable");
  }
  if (trial.elapsed > 90) finish(trial, "missed", "timeout");
}

/** Advance by seconds, keeping the cable solver independent of the paint rate. */
export function advanceRecoveryTrial(trial, dt) {
  if (!Number.isFinite(dt) || dt <= 0 || trial.terminal) return trial;
  trial.carry += Math.min(dt, 2);
  while (trial.carry + 1e-9 >= fixedStep && !trial.terminal) {
    trial.carry -= fixedStep;
    physicsStep(trial);
  }
  return trial;
}
