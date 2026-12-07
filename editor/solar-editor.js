import { effectiveAnimation, removeComponentMotion } from "./project.js";
import { DEFAULT_ANIMATION_DURATION, MAX_ANIMATION_KEYS, MAX_ANIMATION_TRACKS,
  mirrorHingeFrame, mirrorHingeTrack, newTrack, resolveSequence, sampleAnimation, sampleTrack, sequenceSteps } from "./solar-model.js";

const degreesToRadians = Math.PI / 180;
const round = (number) => Math.round(number * 10000) / 10000;
const angleText = (number) => Math.round(number * 100) / 100 + "°";
const clamp = (number, min, max) => Math.max(min, Math.min(number, max));
const percent = (time) => round(time * 100) + "%";
const rectangle = ({ minX, minY, maxX, maxY }) => [[minX, minY], [minX, maxY], [maxX, minY], [maxX, maxY]];

function foldHalfVector(track, frame) {
  const radians = (frame.rotation + 90) * degreesToRadians;
  const halfLength = track.axisLength / 2;
  return { x: Math.cos(radians) * halfLength, y: Math.sin(radians) * halfLength };
}

function previewGeometry(art, animation) {
  const base = new Map(animation.tracks.map((track) => [track.componentId, { track, source: track }]));
  const mirrored = new Map();
  const plates = [];
  for (const plate of art?.tracks ?? []) {
    const original = base.get(plate.componentId);
    if (!original) continue;
    let hinge = original;
    const axis = plate.mirrorAxis;
    if (axis) {
      const key = JSON.stringify([plate.componentId, axis.cos, axis.sin, axis.distance]);
      hinge = mirrored.get(key);
      if (!hinge) {
        hinge = { track: mirrorHingeTrack(original.track, axis), source: original.track, axis };
        mirrored.set(key, hinge);
      }
    }
    plates.push({ ...plate, hinge });
  }
  return { hinges: [...base.values(), ...mirrored.values()], plates };
}

function posedHinges(geometry, animation, time, isolation) {
  const original = sampleAnimation(animation, time);
  for (const [id, frame] of isolation?.frames ?? []) {
    if (id !== isolation.activeId) original.set(id, frame);
  }
  const frames = new Map(geometry.hinges.map((hinge) => {
    const { track, source, axis } = hinge;
    const frame = original.get(source.componentId);
    return [hinge, axis ? mirrorHingeFrame(frame, source, track, axis) : frame];
  }));
  return { original, frames };
}

function animationBounds(art, animation, geometry, isolation, from = 0, to = 1) {
  const bounds = { minX: Infinity, minY: Infinity, maxX: -Infinity, maxY: -Infinity };
  function include(x, y) {
    bounds.minX = Math.min(bounds.minX, x);
    bounds.minY = Math.min(bounds.minY, y);
    bounds.maxX = Math.max(bounds.maxX, x);
    bounds.maxY = Math.max(bounds.maxY, y);
  }
  if (art?.body) {
    for (const [x, y] of rectangle(art.body.bounds)) include(x, y);
  }
  const times = new Set(Array.from({ length: 25 }, (_, index) => from + (to - from) * index / 24));
  const authored = [...new Set(animation.tracks.flatMap((track) => track.keys.map(({ t }) => t)))]
    .filter((time) => time >= from && time <= to).sort((a, b) => a - b);
  const step = Math.max(1, Math.ceil(authored.length / 48));
  authored.forEach((time, index) => { if (index % step === 0) times.add(time); });
  for (const time of times) {
    const { frames } = posedHinges(geometry, animation, time, isolation);
    for (const [hinge, frame] of frames) {
      const { track } = hinge;
      include(frame.x, frame.y);
      if (track.hingeType === "fold" && track.axisLength !== undefined) {
        const axis = foldHalfVector(track, frame);
        include(frame.x - axis.x, frame.y - axis.y);
        include(frame.x + axis.x, frame.y + axis.y);
      }
    }
    for (const plate of geometry.plates) {
      const { track } = plate.hinge;
      const frame = frames.get(plate.hinge);
      if (!frame.visible) continue;
      const radians = frame.rotation * degreesToRadians;
      const c = Math.cos(radians), s = Math.sin(radians);
      for (const [x, y] of rectangle(plate.bounds)) {
        const dx = (x - track.x) * frame.scaleX, dy = y - track.y;
        include(frame.x + dx * c - dy * s, frame.y + dx * s + dy * c);
      }
    }
  }
  return Number.isFinite(bounds.minX) ? bounds : { minX: -2, minY: -2, maxX: 2, maxY: 2 };
}

function paintPlate(context, plate, x, y, pivotX, pivotY, rotation, widthScale) {
  const { minX, minY, maxX, maxY } = plate.bounds;
  context.save();
  context.translate(x, y);
  context.rotate(rotation * degreesToRadians);
  // Artwork rows go down, while every authored pose uses an upward Y axis.
  context.scale(widthScale, -1);
  context.drawImage(plate.canvas, minX - pivotX, pivotY - maxY, maxX - minX, maxY - minY);
  context.restore();
}

export function createSolarEditor({ getProject, getActiveComponent, commitAnimation, renderAssets, exportPack, editOrder, message }) {
  const $ = (name) => document.getElementById("solar-" + name);
  const dialog = $("animation-dialog");
  const canvas = $("preview");
  const context = canvas.getContext("2d");
  let trackId, keyTime = 1, time = 1, advancedTime = 1;
  let art, bounds, geometry, requestedArt, requestNumber = 0;
  let playing, playFrame, playTarget, exporting = false;
  let sequencePreview = false, playbackAnimation, draftPreview, isolation, sequenceTimeline = [], authoredTrackSteps = [];
  const timelineEnds = dialog.querySelector(".solar-timeline-ends").children;
  const trackList = $("track-list");
  const trackHeading = trackList.closest(".solar-section").querySelector("h3");

  const project = () => draftPreview?.project ?? getProject();
  const current = () => project().animation ?? { duration: DEFAULT_ANIMATION_DURATION, tracks: [] };
  const pickedTrack = () => current().tracks.find((track) => track.componentId === trackId);
  const pickedKey = () => pickedTrack()?.keys.find((key) => key.t === keyTime);
  const componentName = (id) => project().components?.find((component) => component.id === id)?.name ?? "装配零件";
  const runtimeTime = () => draftPreview ? draftPreview.from + (draftPreview.to - draftPreview.from) * time : time;
  const runtimeDuration = () => (playbackAnimation ?? current()).duration *
    (draftPreview ? draftPreview.to - draftPreview.from : 1);
  const activeStep = () => draftPreview ? sequenceTimeline[draftPreview.stepIndex] :
    sequenceTimeline.findLast((step) => time >= step.start);
  const authoredSteps = (animation, id) => (animation.sequence?.steps ?? [])
    .filter((step) => step.componentId === id && step.mode !== "track");
  const orderedPlayback = () => sequencePreview || Boolean(authoredTrackSteps.length);

  function angleAt(track, time) {
    const sample = sampleTrack(track, time);
    return track.hingeType === "fold" ? sample.foldAngle : sample.rotation;
  }

  function updateSequenceCursor() {
    const step = sequencePreview ? activeStep() : null;
    const output = $("current-step");
    if (step) trackId = step.componentId;
    const animated = (!sequencePreview || step) && playbackAnimation?.tracks.find((track) => track.componentId === trackId);
    const readout = $("current-angle");
    readout.hidden = !animated;
    if (animated) {
      const prefix = animated.hingeType === "fold" ? "翻折" : "旋转";
      const angle = `${prefix} ${angleText(angleAt(animated, runtimeTime()))}`;
      if (readout.textContent !== angle) readout.textContent = angle;
    }
    const label = step ? `第 ${step.index + 1}/${sequenceTimeline.length} 步 · ${componentName(step.componentId)}` :
      !sequencePreview && trackId ? `当前翼板 · ${componentName(trackId)}` : "";
    output.hidden = !label;
    if (output.textContent === label) return;
    output.textContent = output.title = label;
    if (step) {
      for (const row of trackList.children) row.setAttribute("aria-pressed", String(row.dataset.value === step.id));
    }
  }

  function status(text, error = false) {
    const line = $("status");
    line.textContent = text;
    line.dataset.error = String(error);
  }

  function previewMessage(text) {
    const note = $("preview-message");
    note.textContent = text;
    note.hidden = !text;
  }

  function seek(value) {
    time = clamp(value, 0, 1);
    if (!sequencePreview) advancedTime = time;
    $("scrub").value = round(time * 100);
    $("time-value").textContent = percent(time);
    updateSequenceCursor();
  }

  function paint() {
    if (!dialog.open) return;
    const width = canvas.clientWidth, height = canvas.clientHeight;
    if (!(width && height)) return;
    const dpr = Math.min(2, window.devicePixelRatio || 1);
    const canvasWidth = Math.round(width * dpr), canvasHeight = Math.round(height * dpr);
    if (canvas.width !== canvasWidth || canvas.height !== canvasHeight) {
      canvas.width = canvasWidth;
      canvas.height = canvasHeight;
    }
    context.setTransform(dpr, 0, 0, dpr, 0, 0);
    context.fillStyle = "#3c638e";
    context.fillRect(0, 0, width, height);

    const b = bounds ?? { minX: -2, minY: -2, maxX: 2, maxY: 2 };
    const pad = Math.min(42, width * .14, height * .16);
    const scale = Math.max(.01, Math.min((width - 2 * pad) / Math.max(.4, b.maxX - b.minX),
      (height - 2 * pad) / Math.max(.4, b.maxY - b.minY), 160));
    const originX = width / 2 - (b.maxX + b.minX) / 2 * scale;
    const originY = height / 2 + (b.maxY + b.minY) / 2 * scale;
    const grid = Math.max(1, Math.ceil(25 / scale)) * scale;
    context.strokeStyle = "#31567f";
    context.lineWidth = 1;
    context.beginPath();
    for (let x = (originX % grid + grid) % grid; x < width; x += grid) {
      context.moveTo(x, 0);
      context.lineTo(x, height);
    }
    for (let y = (originY % grid + grid) % grid; y < height; y += grid) {
      context.moveTo(0, y);
      context.lineTo(width, y);
    }
    context.stroke();

    if (!geometry) return;
    const { original, frames } = posedHinges(geometry, playbackAnimation, runtimeTime(), isolation);
    if (art) {
      context.setTransform(scale * dpr, 0, 0, -scale * dpr, originX * dpr, originY * dpr);
      for (const plate of geometry.plates) {
        const { track } = plate.hinge;
        const frame = frames.get(plate.hinge);
        if (frame.visible && Math.abs(frame.scaleX) > 1e-8) {
          paintPlate(context, plate, frame.x, frame.y, track.x, track.y, frame.rotation, frame.scaleX);
        }
      }
      if (art.body) paintPlate(context, art.body, 0, 0, 0, 0, 0, 1);
    }

    context.setTransform(dpr, 0, 0, dpr, 0, 0);
    for (const [hinge, frame] of frames) {
      const { track, source, axis: mirror } = hinge;
      const parent = !mirror && original.get(source.parentId);
      const selected = source.componentId === trackId;
      const x = originX + frame.x * scale, y = originY - frame.y * scale;
      if (parent) {
        context.beginPath();
        context.strokeStyle = "rgba(213,237,255,.52)";
        context.setLineDash([4, 4]);
        context.moveTo(originX + parent.x * scale, originY - parent.y * scale);
        context.lineTo(x, y);
        context.stroke();
        context.setLineDash([]);
      }
      if (track.hingeType === "fold" && track.axisLength !== undefined) {
        const axis = foldHalfVector(track, frame);
        context.beginPath();
        context.strokeStyle = selected ? "#ffdca2" : "#a6daf2";
        context.setLineDash([6, 4]);
        context.moveTo(x - axis.x * scale, y + axis.y * scale);
        context.lineTo(x + axis.x * scale, y - axis.y * scale);
        context.stroke();
        context.setLineDash([]);
      }
      context.fillStyle = selected ? "#ffdca2" : "#a6daf2";
      context.strokeStyle = "#214263";
      context.beginPath();
      context.arc(x, y, selected ? 5 : 3, 0, 2 * Math.PI);
      context.fill();
      context.stroke();
    }
  }

  function controls() {
    const animation = current();
    const canPlay = Boolean(art) && (sequencePreview ? Boolean(sequenceTimeline.length) : Boolean(trackId));
    $("play-deploy").disabled = !canPlay;
    $("play-retract").disabled = !canPlay;
    $("play-pause").disabled = !canPlay || playTarget === undefined;
    $("play-pause").textContent = playing || playTarget === undefined ? "暂停" : "继续";
    $("scrub").disabled = !canPlay;
    $("pack-export").disabled = exporting || Boolean(draftPreview) || !sequenceSteps(animation).length;
  }

  function stopPlayback(keepTarget = false) {
    if (playFrame) cancelAnimationFrame(playFrame);
    playing = false;
    playFrame = 0;
    if (!keepTarget) playTarget = undefined;
    controls();
  }

  function play(target, resume = false) {
    if (!art || !current().tracks.length) return;
    stopPlayback();
    if ((!resume && orderedPlayback()) || target === time) seek(1 - target);
    const from = time;
    const duration = runtimeDuration() * 1000 * Math.abs(target - from);
    if (duration <= 0) return;
    let began;
    playing = true;
    playTarget = target;
    keyTime = null;
    updateFields(current());
    function tick(now) {
      if (!dialog.open) return stopPlayback();
      began ??= now;
      const progress = Math.min(1, (now - began) / duration);
      seek(from + (target - from) * progress);
      paint();
      if (progress < 1) playFrame = requestAnimationFrame(tick);
      else { stopPlayback(); selectKeyAtCursor(); refresh(); }
    }
    playFrame = requestAnimationFrame(tick);
  }

  function selectKeyAtCursor() {
    const at = round(time);
    keyTime = pickedTrack()?.keys.some((key) => key.t === at) ? at : null;
  }

  function rows(host, items, selectedId, choose) {
    const focused = document.activeElement?.parentElement === host ? document.activeElement.dataset.value : null;
    host.replaceChildren(...items.map(({ id, label, meta }) => {
      const button = document.createElement("button");
      const text = document.createElement("span");
      const details = document.createElement("small");
      button.type = "button";
      button.className = "list-item";
      button.dataset.value = id;
      button.setAttribute("aria-pressed", String(id === selectedId));
      text.textContent = label;
      details.textContent = meta;
      if (meta) button.append(text, details);
      else button.append(text);
      button.addEventListener("click", () => choose(id));
      return button;
    }));
    if (focused !== null) [...host.children].find((item) => item.dataset.value === focused)?.focus({ preventScroll: true });
  }

  function parentOptions(track, tracks) {
    const byId = new Map(tracks.map((item) => [item.componentId, item]));
    return tracks.filter((candidate) => {
      for (let parent = candidate; parent; parent = byId.get(parent.parentId)) {
        if (parent.componentId === track.componentId) return false;
      }
      return true;
    });
  }

  function updateFields(animation) {
    const components = (project().components ?? []).filter((component) => component.memberIds.length);
    const existing = new Set(animation.tracks.map((track) => track.componentId));
    const available = components.filter((component) => !existing.has(component.id));
    const selector = $("component");
    const candidate = selector.value || getActiveComponent()?.id;
    selector.replaceChildren(...available.map((part) => new Option(part.name, part.id)));
    if (!available.length) selector.add(new Option("没有可添加的装配零件", ""));
    if (available.some((part) => part.id === candidate)) selector.value = candidate;
    selector.disabled = sequencePreview || !available.length;
    selector.closest(".solar-track-add").hidden = sequencePreview;
    $("track-add").disabled = sequencePreview || !available.length || animation.tracks.length >= MAX_ANIMATION_TRACKS;

    const track = pickedTrack();
    const key = pickedKey();
    const fold = track?.hingeType === "fold";
    const keysLocked = orderedPlayback();
    timelineEnds[0].textContent = keysLocked ? "开始" : "收起";
    timelineEnds[1].textContent = keysLocked ? "结束" : "展开";
    $("play-deploy").textContent = keysLocked ? "从头播放" : "播放展开";
    $("play-retract").textContent = keysLocked ? "从尾倒放" : "播放收起";
    if (sequencePreview) {
      const visible = draftPreview ? sequenceTimeline.slice(draftPreview.stepIndex, draftPreview.stepIndex + 1) : sequenceTimeline;
      rows(trackList, visible.map((step) => {
        const animated = playbackAnimation.tracks.find((item) => item.componentId === step.componentId);
        const range = animated && step.mode !== "track" ?
          `${angleText(angleAt(animated, step.start))} → ${angleText(step.toAngle)} · ` : "";
        return { id: step.id, label: `${step.index + 1}. ${componentName(step.componentId)}`,
          meta: `${range}${step.duration} s` };
      }), activeStep()?.id, (id) => {
        stopPlayback();
        const step = sequenceTimeline.find((item) => item.id === id);
        seek(draftPreview ? 0 : step.start);
        paint();
      });
    } else {
      rows(trackList, animation.tracks.map((item) => {
        const steps = authoredSteps(animation, item.componentId);
        return { id: item.componentId, label: componentName(item.componentId),
          meta: [item.hingeType === "fold" ? "翻折" : item.hingeType === "rotate" ? "旋转" : "",
            steps.length ? `${steps.length} 步` : `${item.keys.length} 帧`].filter(Boolean).join(" · ") };
      }), trackId, (id) => {
        stopPlayback();
        trackId = id;
        if (authoredSteps(animation, id).length) seek(0);
        selectKeyAtCursor();
        refresh();
      });
    }

    $("track-fields").hidden = !track || sequencePreview;
    $("hinge-mode").hidden = !track?.hingeType;
    $("hinge-mode").textContent = fold ? `翻折轴方向 ${track.axisAngle ?? 90}°` : "铰点旋转";
    $("key-sequence-note").hidden = sequencePreview || !authoredTrackSteps.length;
    $("key-fields").closest(".solar-section").hidden = keysLocked;
    $("key-fields").hidden = !key || keysLocked;
    for (const input of $("key-fields").querySelectorAll("input")) input.disabled = keysLocked;
    $("key-fold-field").hidden = !fold;
    $("key-scale-field").hidden = Boolean(track?.hingeType);
    $("key-add").disabled = keysLocked || !track || track.keys.length >= MAX_ANIMATION_KEYS ||
      track.keys.some((item) => item.t === round(time));
    $("key-delete").disabled = keysLocked || !key || track.keys.length <= 1;
    $("duration").disabled = keysLocked;
    $("duration").value = round(runtimeDuration());
    rows($("key-list"), (keysLocked ? [] : (track?.keys ?? [])).map((item) => ({
      id: item.t, label: percent(item.t), meta: item.visible ? "" : "隐藏",
    })), keyTime, (value) => {
      stopPlayback();
      keyTime = value;
      seek(value);
      refresh();
    });
    if (track) {
      const selector = $("parent");
      const resolved = effectiveAnimation(project(), animation).tracks;
      const inherited = !track.parentId && resolved.find(item => item.componentId === track.componentId)?.parentId;
      const rootLabel = inherited ? "随装配层级 · " + componentName(inherited) : "随装配层级";
      const fixed = new Option("固定于本体", "");
      fixed.dataset.fixed = "true";
      selector.replaceChildren(new Option(rootLabel, ""), fixed, ...parentOptions(track, resolved)
        .map(item => new Option(componentName(item.componentId), item.componentId)));
      if (track.fixedToBody) fixed.selected = true;
      else selector.value = track.parentId ?? "";
      $("pivot-x").value = track.x;
      $("pivot-y").value = track.y;
    }
    if (key) {
      $("key-time").value = round(key.t * 100);
      $("key-x").value = key.x;
      $("key-y").value = key.y;
      $("key-rotation").value = key.rotation;
      $("key-fold-angle").value = key.foldAngle ?? 0;
      $("key-scale-x").value = key.scaleX ?? 1;
      $("key-visible").checked = key.visible;
    }
    controls();
  }

  function updateArt(project, animation) {
    const hinges = animation.tracks.map((track) => [track.componentId, track.x, track.y, track.hingeType, track.axisAngle]);
    const identity = JSON.stringify([project.parts, project.groups, project.components, project.symmetry,
      project.customLayerOrder, project.decalsOnTop, hinges]);
    if (identity === requestedArt) return;
    requestedArt = identity;
    const request = ++requestNumber;
    art = undefined;
    stopPlayback();
    previewMessage("正在生成零件预览…");
    Promise.resolve().then(() => renderAssets(structuredClone(project))).then((result) => {
      if (!dialog.open || request !== requestNumber) return;
      art = result;
      updateGeometry();
      previewMessage(sequencePreview && !sequenceTimeline.length ? "通过「设置执行顺序」添加动作步骤。" :
        art.body || art.tracks.length ? "" : "请选择装配零件并添加翼板。");
      controls();
      paint();
    }).catch((error) => {
      if (!dialog.open || request !== requestNumber) return;
      previewMessage("预览失败：" + error.message);
    });
  }

  function updateGeometry() {
    geometry = previewGeometry(art, playbackAnimation);
    bounds = animationBounds(art, playbackAnimation, geometry, isolation, draftPreview?.from, draftPreview?.to);
  }

  function refresh() {
    if (!dialog.open) return;
    const animation = current();
    const authoredMotion = effectiveAnimation(project(), animation);
    if (sequencePreview) {
      playbackAnimation = resolveSequence(authoredMotion);
      authoredTrackSteps = [];
      isolation = undefined;
    } else {
      if (!animation.tracks.some((track) => track.componentId === trackId)) {
        trackId = animation.tracks[0]?.componentId;
        selectKeyAtCursor();
      }
      authoredTrackSteps = authoredSteps(animation, trackId);
      const scoped = authoredTrackSteps.length ?
        resolveSequence({ ...authoredMotion, sequence: { steps: authoredTrackSteps } }) : authoredMotion;
      const rest = authoredTrackSteps.length ? resolveSequence(authoredMotion) : authoredMotion;
      const restTracks = new Map(rest.tracks.map((track) => [track.componentId, track]));
      isolation = { activeId: trackId, frames: sampleAnimation(rest, 1) };
      // Freeze the selected wing's parents at their final poses too.
      playbackAnimation = { ...scoped, tracks: scoped.tracks.map((track) => {
        if (track.componentId === trackId) return track;
        const end = sampleTrack(restTracks.get(track.componentId), 1);
        return { ...track, keys: [{ ...end, t: 0 }, end] };
      }) };
    }
    const total = Math.round(playbackAnimation.duration * 10000);
    let elapsed = 0;
    sequenceTimeline = sequencePreview ? sequenceSteps(animation).map((step, index) => {
      const start = elapsed / total;
      elapsed += Math.round(step.duration * 10000);
      return { ...step, index, start };
    }) : [];
    updateSequenceCursor();
    updateFields(animation);
    updateArt(project(), animation);
    updateGeometry();
    paint();
  }

  function change(edit) {
    stopPlayback();
    const next = structuredClone(current());
    const before = { trackId, keyTime, time };
    try {
      edit(next);
      commitAnimation(next);
      status("");
    } catch (error) {
      trackId = before.trackId;
      keyTime = before.keyTime;
      seek(before.time);
      status(error.message, true);
    }
    refresh();
  }

  function setNumber(name, edit) {
    $(name).addEventListener("change", (event) => {
      if (event.target.disabled) return;
      const value = event.target.valueAsNumber;
      if (!Number.isFinite(value)) {
        status("请输入有效数字。", true);
        return refresh();
      }
      change((animation) => edit(animation, value));
    });
  }

  const findTrack = (animation) => animation.tracks.find((track) => track.componentId === trackId);
  const findKey = (animation) => findTrack(animation)?.keys.find((key) => key.t === keyTime);
  function showPreview(componentId, startTime, useSequence) {
    stopPlayback();
    sequencePreview = useSequence;
    sequenceTimeline = [];
    const title = draftPreview ? `第 ${draftPreview.stepIndex + 1} 步 · 草稿预览` :
      sequencePreview ? "铰链步骤预览" : "翼板关键帧";
    $("title").lastChild.textContent = title;
    trackHeading.textContent = sequencePreview ? "动作步骤" : "翼板轨道";
    trackList.setAttribute("aria-label", sequencePreview ? "动作步骤列表" : "翼板轨道列表");
    $("sequence-order").hidden = $("edit-keyframes").hidden = Boolean(draftPreview);
    $("sequence-order").disabled = !editOrder;
    $("edit-keyframes").textContent = sequencePreview ? "编辑关键帧" : "预览执行顺序";
    $("export-include-body").closest("label").hidden = Boolean(draftPreview);
    if (componentId) trackId = componentId;
    seek(startTime);
    selectKeyAtCursor();
    if (!dialog.open) {
      status("");
      dialog.showModal();
      $("animation-open").setAttribute("aria-expanded", "true");
    }
    refresh();
  }

  function open(componentId, startTime = 1, useSequence = false) {
    draftPreview = undefined;
    const animation = current(), selected = componentId ?? trackId;
    const scope = animation.tracks.find((track) => track.componentId === selected) ?? animation.tracks[0];
    const orderedTrack = !useSequence && authoredSteps(animation, scope?.componentId).length;
    const start = orderedTrack ? 0 : (componentId || useSequence ? startTime : advancedTime);
    showPreview(componentId, start, useSequence);
  }

  function openDraft(candidate, componentId, { from, to, stepIndex }) {
    if (candidate.animation?.sequence?.steps[stepIndex]?.componentId !== componentId ||
      !Number.isFinite(from) || !Number.isFinite(to) || from < 0 || to > 1 || to <= from) {
      throw new Error("无法预览当前草稿步骤");
    }
    draftPreview = { project: structuredClone(candidate), from, to, stepIndex };
    showPreview(componentId, 0, true);
  }

  $("animation-open").addEventListener("click", () => open(undefined, 0, true));
  $("sequence-order").addEventListener("click", () => {
    if (draftPreview || !editOrder) return;
    dialog.addEventListener("close", () => editOrder(), { once: true });
    dialog.close();
  });
  $("edit-keyframes").addEventListener("click", () => {
    if (draftPreview) return;
    if (sequencePreview) open(trackId, advancedTime, false);
    else open(undefined, 0, true);
  });
  $("animation-close").addEventListener("click", () => dialog.close());
  dialog.addEventListener("keydown", (event) => event.stopPropagation());
  dialog.addEventListener("close", () => {
    if (dialog.open) return;
    stopPlayback();
    $("animation-open").setAttribute("aria-expanded", "false");
    requestNumber++;
    requestedArt = undefined;
    art = undefined;
    geometry = undefined;
    draftPreview = undefined;
  });
  new ResizeObserver(paint).observe(canvas.parentElement);

  $("scrub").addEventListener("input", (event) => {
    stopPlayback();
    seek(event.target.valueAsNumber / 100);
    selectKeyAtCursor();
    updateFields(current());
    paint();
  });
  $("play-deploy").addEventListener("click", () => play(1));
  $("play-retract").addEventListener("click", () => play(0));
  $("play-pause").addEventListener("click", () => {
    if (playing) {
      stopPlayback(true);
      selectKeyAtCursor();
      updateFields(current());
    } else if (playTarget !== undefined) play(playTarget, true);
  });

  $("track-add").addEventListener("click", () => {
    const id = $("component").value;
    const component = getProject().components?.find((item) => item.id === id && item.memberIds.length);
    if (!component) return;
    change((animation) => {
      animation.tracks.push(newTrack(component, component.x, component.y));
      trackId = id;
      seek(1);
      keyTime = 1;
    });
  });
  $("track-remove").addEventListener("click", () => change((animation) => {
    const candidate = { ...project(), animation };
    removeComponentMotion(candidate, trackId);
    Object.assign(animation, candidate.animation);
    trackId = undefined;
    keyTime = null;
  }));
  $("parent").addEventListener("change", (event) => {
    const value = event.target.value;
    const fixed = event.target.selectedOptions[0]?.dataset.fixed === "true";
    change((animation) => {
      const track = findTrack(animation);
      track.parentId = value || null;
      if (fixed) track.fixedToBody = true;
      else delete track.fixedToBody;
    });
  });
  setNumber("pivot-x", (animation, value) => { findTrack(animation).x = value; });
  setNumber("pivot-y", (animation, value) => { findTrack(animation).y = value; });
  setNumber("duration", (animation, value) => { animation.duration = value; });

  function changeKey(edit) {
    if (!orderedPlayback()) change(edit);
  }

  $("key-add").addEventListener("click", () => changeKey((animation) => {
    const track = findTrack(animation);
    if (!track) return;
    keyTime = round(time);
    track.keys.push(sampleTrack(track, keyTime));
    seek(keyTime);
  }));
  $("key-delete").addEventListener("click", () => changeKey((animation) => {
    const track = findTrack(animation);
    if (!track || track.keys.length <= 1) return;
    track.keys = track.keys.filter((key) => key.t !== keyTime);
    keyTime = null;
  }));
  setNumber("key-time", (animation, value) => {
    const track = findTrack(animation), key = findKey(animation);
    if (!key) return;
    const next = round(value / 100);
    if (next < 0 || next > 1) throw new Error("关键帧进度须介于 0% 和 100%。");
    if (track.keys.some((other) => other !== key && other.t === next)) throw new Error("该进度已有关键帧。");
    key.t = next;
    keyTime = next;
    seek(next);
  });
  for (const [id, field] of [["x", "x"], ["y", "y"], ["rotation", "rotation"], ["scale-x", "scaleX"]]) {
    setNumber("key-" + id, (animation, value) => {
      const key = findKey(animation);
      if (key) key[field] = value;
    });
  }
  setNumber("key-fold-angle", (animation, value) => {
    const key = findKey(animation);
    if (key && findTrack(animation)?.hingeType === "fold") key.foldAngle = value;
  });
  $("key-visible").addEventListener("change", (event) => {
    const visible = event.target.checked;
    changeKey((animation) => {
      const key = findKey(animation);
      if (key) key.visible = visible;
    });
  });

  $("pack-export").addEventListener("click", async () => {
    if (draftPreview || exporting || !sequenceSteps(current()).length) return;
    stopPlayback();
    exporting = true;
    controls();
    status("正在导出 Android 零件包…");
    try {
      const result = await exportPack(getProject(), { includeBody: $("export-include-body").checked,
        useSequence: true });
      status(result ?? "");
      if (!dialog.open && result) message?.(result);
    } catch (error) {
      status("导出失败：" + error.message, true);
      if (!dialog.open) message?.("导出失败：" + error.message);
    } finally {
      exporting = false;
      controls();
    }
  });
  return { open, openDraft, refresh };
}
