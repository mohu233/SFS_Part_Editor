import { blueprintPartTransform } from "./blueprint-model.js";

export const stockSeparatorIds = new Set(["Separator", "Separator New"]);
const positionMargin = .05;
const widthMargin = .001;
const fairingOffset = .4;
const identity = [1, 0, 0, 1, 0, 0];

function value(expression, variables) {
  if (typeof expression === "string") return variables[expression];
  if (!Array.isArray(expression)) return expression;
  const [operator, ...operands] = expression;
  const args = operands.map(item => value(item, variables));
  const [a, b] = args;
  switch (operator) {
    case "+": return a + b;
    case "-": return a - b;
    case "*": return a * b;
    case "/": return a / b;
    case "%": return a % b;
    case "^": return a ** b;
    case "min": return Math.min(...args);
    case "max": return Math.max(...args);
    case "abs": return Math.abs(a);
    case "sqrt": return Math.sqrt(a);
    case "sign": return Math.sign(a);
    default: return NaN;
  }
}

function values(expressions, variables) {
  return expressions.map(expression => value(expression, variables));
}

function matrix(x, y, sx, sy, degrees) {
  const radians = degrees * Math.PI / 180;
  const c = Math.cos(radians), s = Math.sin(radians);
  return [c * sx, s * sx, -s * sy, c * sy, x, y];
}

function point([a, b, c, d, tx, ty], [x, y]) {
  return [a * x + c * y + tx, b * x + d * y + ty];
}

function inverse([a, b, c, d, tx, ty]) {
  const determinant = a * d - b * c;
  return determinant && [d / determinant, -b / determinant, -c / determinant, a / determinant,
    (c * ty - d * tx) / determinant, (b * tx - a * ty) / determinant];
}

function moduleTransform(root, steps, variables) {
  if (!steps?.length) return root;
  let result = identity;
  for (const step of steps) {
    const [x, y] = values(step.position, variables);
    const [sx, sy] = values(step.scale, variables);
    result = multiply(matrix(x, y, sx, sy, value(step.angle, variables)), result);
  }
  return multiply(root, result);
}

function multiply([a, b, c, d, tx, ty], [u, v, w, z, x, y]) {
  return [a * u + c * v, b * u + d * v, a * w + c * z, b * w + d * z,
    a * x + c * y + tx, b * x + d * y + ty];
}

function normal([a, b, c, d], [x, y]) {
  // Unity divides by the unsigned world scale, preserving reflections.
  x /= Math.hypot(a, b);
  y /= Math.hypot(c, d);
  return [a * x + c * y, b * x + d * y];
}

function distanceSquared([ax, ay], [bx, by]) {
  return (ax - bx) ** 2 + (ay - by) ** 2;
}

function boundsOf(corners) {
  const xs = corners.map(([x]) => x), ys = corners.map(([, y]) => y);
  return [[Math.min(...xs), Math.min(...ys)], [Math.max(...xs), Math.max(...ys)]];
}

function localArea(rule, variables) {
  const [x, y, width, height] = values(rule.area, variables);
  return [[x - positionMargin, y - positionMargin], [x + width + positionMargin, y + height + positionMargin]];
}

function lowerBound(ordered, axis, minimum) {
  let first = 0, end = ordered.length;
  while (first < end) {
    const middle = (first + end) >>> 1;
    if (ordered[middle].position[axis] < minimum) first = middle + 1;
    else end = middle;
  }
  return first;
}

function candidateTriggers(receiver, ordered) {
  const { area, transform, toLocal, position, direction } = receiver;
  const bounds = area ? boundsOf([
    point(transform, area[0]), point(transform, area[1]),
    point(transform, [area[0][0], area[1][1]]), point(transform, [area[1][0], area[0][1]]),
  ]) : [position.map(v => v - positionMargin), position.map(v => v + positionMargin)];
  if (!bounds.every(corner => corner.every(Number.isFinite))) return [];
  const [min, max] = bounds;
  // Choose the narrowest axis to avoid scanning unrelated rows or columns.
  const axis = max[0] - min[0] <= max[1] - min[1] ? 0 : 1;
  const other = 1 - axis;
  const matches = [];
  for (let i = lowerBound(ordered[axis], axis, min[axis]); i < ordered[axis].length; i++) {
    const trigger = ordered[axis][i];
    const [x, y] = trigger.direction;
    if (trigger.position[axis] > max[axis]) break;
    if (trigger.position[other] < min[other] || trigger.position[other] > max[other] ||
        (x + direction[0]) ** 2 + (y + direction[1]) ** 2 >= .01) continue;
    const outputOffset = receiver.types.get(trigger.rule.type);
    if (outputOffset === undefined) continue;
    const squaredDistance = distanceSquared(position, trigger.position);
    const local = area && point(toLocal, trigger.position);
    if (local ? local.some((v, j) => v <= area[0][j] || v >= area[1][j]) : squaredDistance >= positionMargin ** 2) continue;
    const difference = local ? local.map((v, j) => Math.fround(v - receiver.localPosition[j])) : [0, 0];
    matches.push({ trigger, outputOffset, squaredDistance, difference });
  }
  return matches.sort((a, b) => a.trigger.order - b.trigger.order);
}

function priorityScore(priority, candidate, currentWidth, defaultOutput) {
  switch (priority) {
    case 0: return -candidate.squaredDistance;
    case 1: return candidate.squaredDistance;
    case 2: return -currentWidth;
    case 3: return currentWidth;
    case 4: return -Math.abs(defaultOutput - currentWidth - candidate.trigger.rule.offset);
    default: return 0;
  }
}

function wins(priorities, candidate, width, best, bestWidth, defaultOutput) {
  for (const priority of priorities) {
    const score = priorityScore(priority, candidate, width, defaultOutput);
    const previous = priorityScore(priority, best, bestWidth, defaultOutput);
    if (score !== previous) return score > previous;
  }
  return false;
}

function adapt(receiver, occupied, claimOnly) {
  const { rule, variables } = receiver;
  const [minimum, maximum] = values(rule.range, variables);
  const defaultOutput = value(rule.defaultOutput, variables);
  let best, bestWidth;
  for (const candidate of receiver.candidates) {
    const { trigger, difference } = candidate;
    const free = !occupied.has(trigger.share) || occupied.get(trigger.share) === receiver;
    if ((!rule.ignoreOccupied && !free) || value(trigger.rule.enabled, trigger.variables) !== true) continue;
    if (rule.applySeparatorFix && trigger.rule.offset === fairingOffset && (!free || difference[1] < widthMargin)) continue;
    const width = value(trigger.rule.output, trigger.variables);
    if (width > minimum - widthMargin && width < maximum + widthMargin &&
        (!best || wins(rule.priorities, candidate, width, best, bestWidth, defaultOutput))) {
      best = candidate;
      bestWidth = width;
    }
  }
  const output = Math.fround(best ? bestWidth + best.outputOffset + best.trigger.rule.offset : defaultOutput);
  const [dx, dy] = best?.difference ?? [0, 0];
  if (claimOnly) {
    const unchanged = (!rule.outputVariable || Math.fround(variables[rule.outputVariable]) === output) &&
      (!rule.differenceXVariable || Math.fround(variables[rule.differenceXVariable]) === dx) &&
      (!rule.differenceYVariable || Math.fround(variables[rule.differenceYVariable]) === dy);
    if (best && !rule.ignoreOccupied && unchanged) occupied.set(best.trigger.share, receiver);
    return;
  }
  if (rule.outputVariable) variables[rule.outputVariable] = output;
  if (rule.differenceXVariable) variables[rule.differenceXVariable] = dx;
  if (rule.differenceYVariable) variables[rule.differenceYVariable] = dy;
  if (rule.occupiedVariable) variables[rule.occupiedVariable] = Boolean(best);
  if (best && !rule.ignoreOccupied) occupied.set(best.trigger.share, receiver);
  receiver.match = best ? { height: dy, widthB: output } : undefined;
}

export function resolveBlueprintInterstages(parts, entries, catalog) {
  const resolved = new Map();
  if (catalog?.version !== 1 || !parts.some(part => stockSeparatorIds.has(part.n))) return resolved;
  const triggers = [], receivers = [];
  for (const [owner, part] of parts.entries()) {
    if (!Object.hasOwn(catalog.parts, part.n)) continue;
    const definition = catalog.parts[part.n], entry = entries[owner];
    const variables = Object.assign(Object.create(null), definition.defaults.N, definition.defaults.B,
      entry?.defaults?.N, entry?.defaults?.B, part.N, part.B);
    const { x, y, rotation, scaleX, scaleY } = blueprintPartTransform(part);
    if (!scaleX || !scaleY) continue;
    const root = matrix(x, y, scaleX, scaleY, rotation);
    for (const rule of definition.triggers) {
      const transform = moduleTransform(root, rule.transform, variables);
      const position = point(transform, values(rule.position, variables)).map(Math.fround);
      const direction = normal(transform, rule.normal);
      if (!position.every(Number.isFinite) || !direction.every(Number.isFinite)) continue;
      const order = triggers.length;
      const share = rule.module === undefined ? order : `${owner}/${rule.module}/${rule.shareIndex}`;
      triggers.push({ rule, variables, position, direction, order, share });
    }
    for (const rule of definition.receivers) {
      const transform = moduleTransform(root, rule.transform, variables);
      const toLocal = inverse(transform);
      if (!toLocal) continue;
      const localPosition = values(rule.position, variables);
      const position = point(transform, localPosition).map(Math.fround);
      const direction = normal(transform, rule.normal);
      if (!position.every(Number.isFinite) || !direction.every(Number.isFinite)) continue;
      const area = rule.kind === 1 ? localArea(rule, variables) : null;
      const types = new Map([[rule.type, rule.outputOffset]]);
      for (const extra of rule.extraTypes) {
        if (!types.has(extra.type) && value(extra.enabled, variables) === true) types.set(extra.type, extra.outputOffset);
      }
      receivers.push({ owner, rule, variables, transform, toLocal, localPosition, position, direction, area, types });
    }
  }
  const ordered = [0, 1].map(axis => [...triggers].sort((a, b) => a.position[axis] - b.position[axis]));
  for (const receiver of receivers) receiver.candidates = candidateTriggers(receiver, ordered);
  // Reverse the parts while preserving the module order within each part.
  const reverse = [...receivers].sort((a, b) => b.owner - a.owner);
  for (let pass = 0; pass < 2; pass++) {
    const occupied = new Map();
    for (const receiver of receivers) adapt(receiver, occupied, true);
    for (const receiver of reverse) adapt(receiver, occupied, false);
  }
  for (const { owner, match } of receivers) {
    if (match && stockSeparatorIds.has(parts[owner].n)) resolved.set(owner, match);
  }
  return resolved;
}
