import { DEFAULT_HINGE_EXTRUSION, moveStepEndpoints, trackAngleRange } from "./solar-model.js";
import { setDockPanelOpen } from "./mod-dock-panels.js";
import { tidy } from "./project.js";

const prefix = "hinge-sequence-";
const hingeNames = { rotate: "旋转锚点", fold: "翻折线", parallelogram: "平行四边形", move: "移动" };
const inlineModeNames = { rotate: "旋转", fold: "翻折", parallelogram: "平行四边形", move: "移动", track: "已有关键帧" };
const trackType = (track) => track && (track.hingeType ?? "rotate");
const captureHints = {
  box: "在蓝图上拖出选框，选中要一起活动的零件。",
  point: "在蓝图上点选要活动的零件。",
  rotate: "在蓝图上单击放置旋转锚点。按 Alt 可暂时关闭吸附。",
  move: "拖出移动方向和距离，初始位置会随之调整。按 Shift 可约束为水平或垂直。",
  fold: "在蓝图上拖出翻折线。按 Shift 可约束为水平或垂直。",
  parallelogram: "在蓝图上拖出覆盖活动零件的参考矩形，底边中心作为锚点。按 Alt 可暂时关闭吸附。",
};
const moveFields = { "move-from-x": "fromX", "move-from-y": "fromY", "move-to-x": "toX", "move-to-y": "toY" };
const numericFields = { "start-angle": "startAngle", "target-angle": "targetAngle", ...moveFields, duration: "duration" };
const shapeFields = ["direction", "stretch", "extrusion-side", "extrusion"];

export function describeHingeSequence(steps, components) {
  const names = new Map(components.map(({ id, name }) => [id, name]));
  const previousTargets = new Map();
  return steps.map((step, index) => {
    const partName = names.get(step.componentId) ?? "铰链";
    const name = (index + 1) + ". " + partName;
    const fromAngle = previousTargets.get(step.componentId) ?? step.fromAngle;
    const usesKeys = step.mode === "track";
    const moving = step.mode === "move";
    if (!usesKeys && !moving) previousTargets.set(step.componentId, step.toAngle);
    const motion = moving ? (step.fromX === undefined ? `X ${step.dx} m / Y ${step.dy} m`
      : `(${step.fromX}, ${step.fromY}) → (${step.toX}, ${step.toY}) m`)
      : usesKeys ? "轨道关键帧" : fromAngle + "° → " + step.toAngle + "°";
    const timing = motion + " · " + step.duration + " s";
    const detail = timing + (step.withPrevious ? " · 同步" : "");
    return { id: step.id, name, detail, partName, timing, withPrevious: step.withPrevious };
  });
}

export function createHingeSequenceEditor({ getProject, getScope, getAssemblies, getCanvasSelection, selectAssembly, openKeyframes,
  requestSelection, requestPlacement, saveStep, moveStep, removeStep, preview, previewDraft, onLeaveCapture, onInlineChange }) {
  const $ = (name) => document.getElementById(prefix + name);
  const dialog = $("dialog");
  const form = $("draft");
  const capturePanel = $("capture");
  const statusField = $("status");
  const inlineElements = [form, capturePanel, statusField].map(element =>
    ({ element, parent: element.parentNode, next: element.nextSibling }));
  let scope, draft, capture, selectedId, previewBusy, inline;

  const ownerId = () => scope?.component.id;
  const steps = () => scope?.steps ?? [];
  const components = () => scope?.components ?? [];
  const trackFor = (id) => scope?.componentIds.has(id)
    ? getProject().animation?.tracks?.find((track) => track.componentId === id) : undefined;
  const componentFor = (id) => components().find((component) => component.id === id);
  const draftType = () => draft?.mode === "move" ? "move" : draft?.hinge?.type ?? trackType(trackFor(draft?.componentId));
  const selectedStep = () => steps().find((step) => step.id === selectedId);

  function status(text = "", error = false) {
    statusField.textContent = text;
    statusField.dataset.error = String(error);
  }

  function syncScope() {
    if (capture) return;
    const next = getScope();
    if (ownerId() !== next?.component.id) {
      scope = next;
      if (inline) finishInline();
      draft = selectedId = undefined;
      status();
    }
    scope = next;
    if (inline && draft?.id && !steps().some(step => step.id === draft.id)) finishInline();
  }

  function inlineTracks(targetScope, mode) {
    if (!targetScope) return [];
    const tracks = getProject().animation?.tracks ?? [];
    return tracks.filter(track => targetScope.componentIds.has(track.componentId) &&
      (mode === "track" || mode === "move" || trackType(track) === mode) &&
      !targetScope.steps.some(step => step.componentId === track.componentId &&
        (mode === "track" || step.mode === "track")));
  }

  function isModeAvailable(mode) {
    const targetScope = getScope();
    return Boolean(targetScope?.partIds.size) && (mode === "track"
      ? inlineTracks(targetScope, mode).length > 0
      : Object.hasOwn(hingeNames, mode));
  }

  function setChoices(select, choices, value) {
    if (select.options.length !== choices.length || choices.some(([id, label], index) =>
      select.options[index].value !== id || select.options[index].text !== label)) {
      select.replaceChildren(...choices.map(([id, label]) => new Option(label, id)));
    }
    if (select.value !== value) select.value = value;
  }

  function renderScope() {
    const select = $("assembly"), assemblies = getAssemblies();
    const choices = assemblies.map(({ id, name }) => [id, name]);
    setChoices(select, [["", choices.length ? "选择装配零件" : "暂无装配零件"], ...choices], ownerId() ?? "");
    select.disabled = Boolean(capture) || !choices.length;
    $("owner").textContent = scope?.component.name ?? "未选择装配零件";
    $("keyframes").disabled = !scope?.partIds.size || Boolean(draft || capture);
    $("list-section").hidden = Boolean(draft);
    const empty = $("empty");
    if (empty) {
      empty.hidden = Boolean(draft || steps().length);
      empty.textContent = scope ? "此装配还没有铰链步骤。" : "请选择一个装配零件。";
    }
  }

  function draftStepIndex(list) {
    const id = draft.id ?? (!inline && !getProject().animation?.sequence
      ? list.find(step => step.componentId === draft.componentId)?.id : undefined);
    const index = list.findIndex(step => step.id === id);
    return index >= 0 ? index : list.length;
  }

  function priorOperation() {
    if (!draft?.componentId) return;
    const list = steps();
    const earlier = list.slice(0, draftStepIndex(list));
    return earlier.findLast((step) => step.componentId === draft.componentId && step.mode !== "track" && step.mode !== "move");
  }

  function renderList() {
    const host = $("list"), list = steps();
    const oldRows = [...host.children];
    const byId = new Map(oldRows.map((row) => [row.dataset.stepId, row]));
    const rows = describeHingeSequence(list, components()).map(({ id, name, detail }) => {
      let row = byId.get(id);
      if (!row) {
        row = document.createElement("button");
        row.type = "button";
        row.className = "list-item";
        row.dataset.stepId = id;
        row.append(document.createElement("span"), document.createElement("small"));
        row.onclick = () => { selectedId = id; status(); refresh(); };
        row.ondblclick = () => beginDraft(id);
      }
      row.firstElementChild.textContent = name;
      row.lastElementChild.textContent = detail;
      row.setAttribute("aria-pressed", String(id === selectedId));
      row.disabled = Boolean(draft);
      return row;
    });
    if (rows.length !== oldRows.length || rows.some((row, index) => row !== oldRows[index])) {
      host.replaceChildren(...rows);
    }
    const index = list.findIndex((step) => step.id === selectedId), canEdit = !draft && index >= 0;
    $("add").disabled = !scope?.partIds.size || Boolean(draft);
    $("edit").disabled = $("remove").disabled = !canEdit;
    $("up").disabled = !canEdit || index === 0;
    $("down").disabled = !canEdit || index === list.length - 1;
    $("preview").disabled = Boolean(draft || previewBusy) || !list.length;
  }

  function renderHingeChoices() {
    const select = $("hinge");
    const tracks = inline ? inlineTracks(scope, inline.mode) : components().map(component => trackFor(component.id));
    const choices = tracks.filter(Boolean).map(track => [componentFor(track.componentId), trackType(track)])
      .filter(([component, type]) => component && Object.hasOwn(hingeNames, type));
    const label = select.closest("label");
    const usesKeys = inline?.mode === "track";
    const moving = inline?.mode === "move";
    label.hidden = Boolean(inline && (draft.id || (!usesKeys && !choices.length)));
    label.firstElementChild.textContent = usesKeys || moving ? "已有轨道" : "已有铰链";
    const prompt = usesKeys || moving ? "选择已有轨道" : "选择已有铰链";
    const rows = [["", choices.length || !inline ? prompt : usesKeys ? "暂无可用轨道" : "暂无同类铰链"],
      ...choices.map(([component, type]) =>
      [component.id, `${component.name} · ${hingeNames[type]}`])];
    setChoices(select, rows, draft.componentId ?? "");
    select.disabled = !choices.length;
  }

  function canSynchronizeDraft() {
    const list = steps();
    let i = draftStepIndex(list) - 1;
    if (i < 0) return false;
    // A hinge cannot repeat within one parallel phase.
    for (; i >= 0; i--) {
      if (list[i].componentId === draft.componentId) return false;
      if (!list[i].withPrevious) break;
    }
    return true;
  }

  function renderDraft() {
    form.hidden = !draft || Boolean(inline && capture);
    if (form.hidden) return;
    renderHingeChoices();
    const canUseKeys = Boolean(trackFor(draft.componentId)) && !draft.hinge;
    if (!canUseKeys && draft.mode === "track") draft.mode = "angle";
    const usesKeys = draft.mode === "track";
    $("mode").closest("label").hidden = Boolean(inline) || !canUseKeys;
    $("mode").value = draft.mode;
    const moving = draft.mode === "move";
    const kind = draftType(), prior = usesKeys || moving ? undefined : priorOperation();
    $("mode").querySelector('option[value="angle"]').disabled = trackType(trackFor(draft.componentId)) === "move";
    const { min, max } = trackAngleRange({ hingeType: kind });
    const parallelogram = kind === "parallelogram";
    const fold = kind === "fold";
    const hasShape = (fold || parallelogram) && (!inline || Boolean(draft.hinge));
    $("draft-title").textContent = inline
      ? (draft.id ? "编辑动作 · " + inlineModeNames[inline.mode] : "添加动作 · " + inlineModeNames[inline.mode])
      : draft.id ? "编辑步骤" : "新建步骤";
    $("save").textContent = inline ? "保存" : "完成步骤";
    const partCount = draft.partIds.length;
    $("parts").textContent = partCount ? `已选 ${partCount} 个零件` : "";
    const pickNew = Boolean(inline && !draft.id && !usesKeys);
    $("box").parentElement.hidden = Boolean(inline) && !pickNew;
    $("rotate").parentElement.hidden = Boolean(inline) && !(partCount && (moving || (pickNew && !draft.componentId)));
    for (const mode of Object.keys(hingeNames)) {
      const button = $(mode);
      button.hidden = Boolean(inline && inline.mode !== mode);
      button.disabled = !partCount;
      button.classList.toggle("primary-command", Boolean(!moving && pickNew && inline.mode === mode && !draft.hinge));
    }
    $("placement").textContent = kind && !moving ? hingeNames[kind] + "已就绪" : "";
    $("parallelogram-fields").hidden = !hasShape;
    $("direction").closest("label").hidden = !parallelogram;
    $("stretch").min = fold ? 0 : 5;
    $("stretch-label").textContent = fold ? "最小投影高度" : "最小高度";
    for (const field of shapeFields) {
      const input = $(field);
      input.disabled = field === "direction" ? !parallelogram : !hasShape;
      if (!input.disabled && input.value !== draft.shapeSettings[field]) input.value = draft.shapeSettings[field];
    }
    const pendingHinge = !kind || (!draft.componentId && (!partCount || (!draft.hinge && !moving))) || (usesKeys && !canUseKeys);
    const hideNumerics = Boolean(inline && pendingHinge);
    $("duration").closest(".hinge-sequence-numerics").hidden = hideNumerics;
    $("move-fields").hidden = !moving;
    for (const [key, field] of Object.entries(numericFields)) {
      const input = $(key);
      const angle = key.endsWith("-angle");
      const isOffset = Object.hasOwn(moveFields, key);
      const hidden = angle ? moving || usesKeys : isOffset && !moving;
      const inherited = key === "start-angle" && prior;
      input.closest("label").hidden = hidden;
      input.disabled = Boolean(hideNumerics || hidden || inherited || (angle && !kind));
      if (angle) {
        input.min = min;
        input.max = max;
      }
      const value = String(inherited ? inherited.toAngle : (isOffset ? draft.move : draft)[field]);
      if (input.value !== value) input.value = value;
    }
    $("start-hint").hidden = !prior;
    const sync = $("with-previous");
    const hideSync = Boolean(inline && (pendingHinge || (!draft.id && usesKeys)));
    sync.closest("label").hidden = hideSync;
    sync.disabled = hideSync || pendingHinge || (inline ? !canSynchronizeDraft() : draftStepIndex(steps()) === 0);
    sync.checked = !sync.disabled && draft.withPrevious;
    $("save").disabled = $("draft-preview").disabled = pendingHinge;
  }

  function refresh() {
    if (!dialog.open && !inline) return;
    syncScope();
    if (!dialog.open && !inline) return;
    if (dialog.open) {
      if (selectedId && !selectedStep()) selectedId = undefined;
      renderScope();
      renderList();
    }
    renderDraft();
  }

  function open({ stepId } = {}) {
    if (inline) {
      setDockPanelOpen(inline.host.closest("[data-dock-panel]"), true);
      if (!capture) focusDraft();
      return;
    }
    if (!dialog.open) dialog.show();
    $("open").setAttribute("aria-expanded", "true");
    syncScope();
    if (!selectedStep()) selectedId = steps()[0]?.id;
    refresh();
    if (stepId && !draft && steps().some(step => step.id === stepId)) {
      selectedId = stepId;
      beginDraft(stepId);
      return;
    }
    $(draft ? "box" : scope?.partIds.size ? "add" : "assembly").focus({ preventScroll: true });
  }

  function close(discard = false) {
    if (inline) cancelInline();
    if (capture) cancelCapture();
    if (discard) {
      draft = selectedId = undefined;
      status();
    }
    if (dialog.open) dialog.close();
  }

  function focusDraft() {
    const field = draft?.mode === "move" && draft.partIds.length ? "move-from-x"
      : draft?.componentId || draft?.hinge
      ? draft.mode === "track" ? "duration" : "target-angle"
      : draft?.mode === "track" ? "hinge" : "box";
    $(field).focus({ preventScroll: true });
  }

  function startInline({ host, stepId, mode }) {
    if (!host?.isConnected || inline || capture || (dialog.open && draft)) return false;
    syncScope();
    if (!scope?.partIds.size) return false;
    const step = stepId && steps().find(item => item.id === stepId);
    if (stepId) {
      if (!step) return false;
      mode = step.mode === "move" || step.mode === "track" ? step.mode : trackType(trackFor(step.componentId));
    } else if (!isModeAvailable(mode)) return false;
    if (!Object.hasOwn(inlineModeNames, mode)) return false;
    if (dialog.open) dialog.close();
    inline = { host, mode, owner: ownerId(), parkedDraft: draft };
    draft = undefined;
    host.hidden = false;
    host.append(...inlineElements.map(({ element }) => element));
    beginDraft(stepId);
    onInlineChange?.({ active: true });
    return true;
  }

  function finishInline(savedId) {
    if (!inline) return;
    const { host, parkedDraft, owner } = inline;
    inline = undefined;
    draft = ownerId() === owner && !savedId ? parkedDraft : undefined;
    form.hidden = true;
    status();
    for (const { element, parent, next } of inlineElements) parent.insertBefore(element, next);
    host.hidden = true;
    onInlineChange?.({ active: false, savedId });
  }

  function cancelInline() {
    if (!inline) return false;
    if (capture) cancelCapture();
    finishInline();
    return true;
  }

  function beginDraft(id) {
    if (draft || !scope?.partIds.size) return;
    const step = id ? steps().find((item) => item.id === id) : null;
    if (id && !step) return;
    const available = inline && inlineTracks(scope, inline.mode);
    const selection = inline && !step && inline.mode !== "track" ? getCanvasSelection?.(inline.mode) : undefined;
    const partIds = selection ? scopeSelection(selection.ids) : [];
    const track = step ? trackFor(step.componentId)
      : partIds.length ? available.find(item => item.componentId === selection.track?.componentId)
      : inline?.mode === "move" ? undefined
      : inline ? available.find(item => item.componentId === ownerId()) ?? available[0]
      : trackFor(ownerId()) ?? components().map(component => trackFor(component.id)).find(Boolean);
    const componentId = step?.componentId ?? track?.componentId;
    const kind = inline && inline.mode !== "track" ? inline.mode : trackType(track);
    const fold = kind === "fold";
    const angleField = fold ? "foldAngle" : "rotation";
    const mode = step?.mode ?? (inline?.mode === "track" ? "track" : kind === "move" ? "move" : "angle");
    const offsets = step?.mode === "move" ? moveStepEndpoints(step, steps(), track) : {};
    const move = Object.fromEntries(Object.values(moveFields).map(field => [field, String(offsets[field] ?? 0)]));
    draft = { id: step?.id, componentId, mode, move,
      partIds: partIds.length ? partIds : [...(componentFor(componentId)?.memberIds ?? [])], hinge: null,
      startAngle: String(step?.fromAngle ?? track?.keys[0]?.[angleField] ?? (inline && fold ? 180 : 0)),
      targetAngle: String(step?.toAngle ?? track?.keys.at(-1)?.[angleField] ?? (inline && fold ? 0 : 90)),
      duration: String(step?.duration ?? 1), withPrevious: Boolean(step?.withPrevious) };
    loadShapeSettings(track);
    status();
    refresh();
    if (draft) focusDraft();
  }

  function discardDraft() {
    if (inline) {
      cancelInline();
      return;
    }
    draft = undefined;
    status();
    refresh();
    $(selectedStep() ? "edit" : "add").focus({ preventScroll: true });
  }

  function useAngleDefaults(previous) {
    const kind = draftType();
    if (!kind || kind === previous) return;
    draft.startAngle = kind === "fold" ? "180" : "0";
    draft.targetAngle = kind === "fold" ? "0" : "90";
  }

  function loadShapeSettings(hinge) {
    const parallelogram = (hinge?.hingeType ?? hinge?.type) === "parallelogram";
    draft.shapeSettings = {
      direction: String(hinge?.direction ?? 1),
      stretch: String(Math.round((hinge?.stretch ?? (parallelogram ? .2 : 0)) * 10000) / 100),
      "extrusion-side": String(hinge?.extrusionSide ?? -1),
      extrusion: String(hinge?.extrusion ?? 0),
    };
  }

  function showCapture(mode) {
    capture = mode;
    $("capture-hint").textContent = captureHints[mode];
    capturePanel.hidden = false;
    if (inline) {
      form.hidden = true;
      onInlineChange?.({ active: true });
    } else {
      dialog.dataset.capture = mode;
      $("content").hidden = true;
    }
  }

  function leaveCapture(focus) {
    capture = undefined;
    delete dialog.dataset.capture;
    capturePanel.hidden = true;
    $("content").hidden = false;
    refresh();
    if (inline) onInlineChange?.({ active: true });
    $(focus)?.focus({ preventScroll: true });
  }

  function cancelCapture() {
    if (!capture) return false;
    const mode = capture;
    // Clear the app's canvas mode before returning focus to the inline controls.
    if (inline) {
      capture = undefined;
      onLeaveCapture?.(mode);
      leaveCapture(mode);
      return true;
    }
    leaveCapture(mode);
    onLeaveCapture?.(mode);
    return true;
  }

  function startCapture(mode) {
    const owner = ownerId();
    if (!draft || capture || !owner) return;
    status();
    showCapture(mode);
    try {
      const accepted = hingeNames[mode] ? requestPlacement(mode, [...draft.partIds], owner) : requestSelection(mode, owner);
      if (accepted === false && capture === mode) leaveCapture(mode);
    } catch (error) {
      if (capture === mode) leaveCapture(mode);
      status(error.message, true);
    }
  }

  function scopeSelection(ids) {
    return [...new Set(ids ?? [])].filter((id) => scope.partIds.has(id));
  }

  function setDraftSelection(ids, track) {
    const matches = inline ? inlineTracks(scope, inline.mode).some(item => item.componentId === track?.componentId)
      : scope.componentIds.has(track?.componentId);
    const accepted = matches ? track : undefined;
    const previous = draftType();
    draft.hinge = null;
    draft.componentId = hingeNames[trackType(accepted)] ? accepted.componentId : undefined;
    draft.partIds = ids;
    if (!inline && trackType(accepted) === "move") draft.mode = "move";
    loadShapeSettings(accepted);
    useAngleDefaults(previous);
  }

  function acceptSelection(ids, track) {
    if (!scope || !draft || (capture !== "box" && capture !== "point")) return false;
    const usable = scopeSelection(ids);
    if (!usable.length) return false;
    setDraftSelection(usable, track);
    leaveCapture(draft.mode === "move" ? "move-from-x"
      : draftType() ? (draft.mode === "track" ? "duration" : "target-angle") : inline?.mode ?? "rotate");
    status();
    return true;
  }

  function updateInlineSelection(ids, track) {
    if (!scope || !inline || !draft || capture || draft.id || draft.mode === "track" || draft.hinge) return;
    const usable = scopeSelection(ids);
    if (usable.length !== ids.length || (usable.length === draft.partIds.length &&
      usable.every(id => draft.partIds.includes(id)))) return;
    setDraftSelection(usable, track);
    status();
  }

  function acceptHinge(hinge) {
    if (!draft || !hinge || capture !== hinge.type || !hingeNames[hinge.type]) return false;
    if (hinge.type === "move") {
      draft.mode = "move";
      draft.move.fromX = String(tidy(Number(draft.move.toX) - hinge.dx));
      draft.move.fromY = String(tidy(Number(draft.move.toY) - hinge.dy));
      leaveCapture("move-from-x");
      status();
      return true;
    }
    const previous = draftType();
    if (draft.mode === "move") draft.mode = "angle";
    if (previous !== hinge.type) {
      loadShapeSettings(hinge.type === "parallelogram"
        ? { ...hinge, extrusion: hinge.extrusion ?? DEFAULT_HINGE_EXTRUSION } : hinge);
    }
    draft.hinge = { ...hinge };
    useAngleDefaults(previous);
    leaveCapture("target-angle");
    status();
    return true;
  }

  function readDraft() {
    if (!draft || $("save").disabled) return;
    for (const key of Object.keys(numericFields)) {
      const input = $(key);
      if (!input.disabled && (!Number.isFinite(input.valueAsNumber) || !input.validity.valid)) {
        status(key === "duration" ? "请输入 0.1 至 60 秒的时长。" : Object.hasOwn(moveFields, key)
          ? "请输入 −200 至 200 m 的位置偏移。" : "请输入范围内的角度。", true);
        input.focus();
        return;
      }
    }
    const { shapeSettings, move, ...candidate } = draft;
    if (inline && !draft.id) candidate.append = true;
    const sync = $("with-previous");
    candidate.withPrevious = !sync.disabled && sync.checked;
    const kind = draftType(), parallelogram = kind === "parallelogram";
    if (!$("parallelogram-fields").hidden && (parallelogram || kind === "fold")) {
      for (const [field, error] of [["stretch", `请输入 ${$("stretch").min}% 至 100% 的${$("stretch-label").textContent}。`],
        ["extrusion", "请输入 0 至 5 m 的侧面拉伸。"]]) {
        const input = $(field);
        if (!Number.isFinite(input.valueAsNumber) || !input.validity.valid) {
          status(error, true);
          input.focus();
          return;
        }
      }
      candidate.hingeOptions = {
        ...(parallelogram ? { direction: Number(shapeSettings.direction) } : {}),
        stretch: $("stretch").valueAsNumber / 100,
        extrusionSide: Number(shapeSettings["extrusion-side"]), extrusion: $("extrusion").valueAsNumber,
      };
      if (candidate.hinge) candidate.hinge = { ...candidate.hinge, ...candidate.hingeOptions };
    }
    if (draft.mode === "move") {
      const offsets = Object.fromEntries(Object.entries(moveFields).map(([key, field]) => [field, tidy($(key).valueAsNumber)]));
      if (offsets.fromX === offsets.toX && offsets.fromY === offsets.toY) {
        status("初始位置和最终位置不能相同。", true);
        $("move-from-x").focus();
        return;
      }
      const saved = steps().find(step => step.id === draft.id);
      const legacy = saved?.mode === "move" && saved.fromX === undefined && saved.componentId === draft.componentId
        ? moveStepEndpoints(saved, steps(), trackFor(saved.componentId)) : undefined;
      const positions = legacy && Object.keys(offsets).every(field => offsets[field] === legacy[field])
        ? { dx: saved.dx, dy: saved.dy } : offsets;
      return { ...candidate, ...positions, hinge: draft.componentId ? null : { type: "move" },
        duration: $("duration").valueAsNumber };
    }
    if (draft.mode === "track") return { ...candidate, duration: $("duration").valueAsNumber };
    const saved = steps().find(step => step.id === draft.id);
    const startField = $("start-angle");
    const keepSavedAngle = saved?.mode !== "track" && Number.isFinite(saved?.fromAngle) &&
      startField.disabled && saved.componentId === draft.componentId;
    const startAngle = keepSavedAngle ? saved.fromAngle : startField.valueAsNumber;
    return { ...candidate, startAngle,
      targetAngle: $("target-angle").valueAsNumber, duration: $("duration").valueAsNumber };
  }

  function save(event) {
    event.preventDefault();
    const owner = ownerId();
    const candidate = readDraft();
    if (!owner || !candidate) return;
    try {
      const id = saveStep(candidate, owner);
      selectedId = id;
      if (inline) {
        finishInline(id);
        return;
      }
      draft = undefined;
      status("已保存步骤");
      refresh();
      $("add").focus({ preventScroll: true });
    } catch (error) {
      status(error.message, true);
    }
  }

  function showDraftPreview() {
    const owner = ownerId();
    const candidate = readDraft();
    if (!owner || !candidate) return;
    status();
    try {
      previewDraft(candidate, owner);
    } catch (error) {
      status(error.message, true);
    }
  }

  function changeStep(action) {
    const owner = ownerId();
    if (!owner || !selectedStep() || draft) return;
    try {
      action(selectedId, owner);
      status();
    } catch (error) {
      status(error.message, true);
    }
    refresh();
  }

  $("open").onclick = () => open();
  $("close").onclick = () => close();
  dialog.addEventListener("close", () => {
    if (dialog.open) return;
    $("open").setAttribute("aria-expanded", "false");
    if (capture && !inline) cancelCapture();
  });
  dialog.addEventListener("cancel", (event) => { event.preventDefault(); close(); });
  document.addEventListener("keydown", (event) => {
    const host = inline?.host ?? dialog;
    if ((!dialog.open && !inline) || event.key !== "Escape" || (!capture && !host.contains(event.target))) return;
    event.preventDefault();
    event.stopPropagation();
    if (capture) cancelCapture();
    else if (draft) discardDraft();
    else close();
  }, true);
  $("add").onclick = () => beginDraft();
  $("edit").onclick = () => beginDraft(selectedId);
  $("up").onclick = () => changeStep((id, owner) => moveStep(id, -1, owner));
  $("down").onclick = () => changeStep((id, owner) => moveStep(id, 1, owner));
  $("remove").onclick = () => changeStep(removeStep);
  $("assembly").onchange = (event) => {
    const id = event.target.value;
    if (!id || id === ownerId() || capture) return renderScope();
    try { selectAssembly(id); }
    catch (error) { status(error.message, true); }
    refresh();
  };
  $("keyframes").onclick = async () => {
    const owner = ownerId();
    if (!owner || $("keyframes").disabled) return;
    try { await openKeyframes(owner); }
    catch (error) { if (ownerId() === owner) status(error.message, true); }
  };
  $("preview").onclick = async () => {
    const owner = ownerId();
    if (!owner || $("preview").disabled) return;
    previewBusy = true;
    status();
    refresh();
    try { await preview(owner); }
    catch (error) { if (ownerId() === owner) status(error.message, true); }
    finally { previewBusy = false; refresh(); }
  };

  $("capture-cancel").onclick = cancelCapture;
  $("with-previous").oninput = (event) => { if (draft) draft.withPrevious = event.target.checked; };
  $("mode").onchange = (event) => {
    if (!draft) return;
    draft.mode = event.target.value;
    status();
    renderDraft();
  };
  for (const mode of Object.keys(captureHints)) $(mode).onclick = () => startCapture(mode);
  $("hinge").onchange = (event) => {
    if (!draft) return;
    const previous = draftType(), component = componentFor(event.target.value);
    draft.componentId = component?.id;
    draft.partIds = [...(component?.memberIds ?? [])];
    draft.hinge = null;
    const track = trackFor(component?.id);
    if (!inline && trackType(track) === "move") draft.mode = "move";
    loadShapeSettings(track);
    useAngleDefaults(previous);
    status();
    renderDraft();
  };
  for (const [key, field] of Object.entries(numericFields)) {
    $(key).oninput = (event) => { if (draft) (Object.hasOwn(moveFields, key) ? draft.move : draft)[field] = event.target.value; };
  }
  for (const field of shapeFields) {
    $(field).oninput = (event) => { if (draft) draft.shapeSettings[field] = event.target.value; };
  }
  $("draft").onsubmit = save;
  $("draft-preview").onclick = showDraftPreview;
  $("draft-cancel").onclick = discardDraft;

  return { open, close, refresh, startInline, cancelInline, isModeAvailable, acceptSelection, updateInlineSelection,
    acceptHinge, cancelCapture,
    get inlineActive() { return Boolean(inline); }, get captureMode() { return capture; }, get ownerId() { return ownerId(); } };
}
