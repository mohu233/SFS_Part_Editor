import { sequenceSteps } from "./solar-model.js";

const prefix = "hinge-sequence-";
const hingeNames = { rotate: "旋转锚点", fold: "翻折线" };
const trackType = (track) => track && (track.hingeType ?? "rotate");
const captureHints = {
  box: "在蓝图上拖出选框，选中要一起活动的零件。",
  point: "在蓝图上点选要活动的零件。",
  rotate: "在蓝图上单击放置旋转锚点。按 Alt 可暂时关闭吸附。",
  fold: "在蓝图上拖出翻折线。按 Shift 可约束为水平或垂直。",
};
const numericFields = { "start-angle": "startAngle", "target-angle": "targetAngle", duration: "duration" };

export function createHingeSequenceEditor({ getProject, requestSelection, requestPlacement,
  saveStep, moveStep, removeStep, preview, previewDraft, onLeaveCapture }) {
  const $ = (name) => document.getElementById(prefix + name);
  const dialog = $("dialog");
  let draft, capture, selectedId, previewBusy;

  const steps = () => sequenceSteps(getProject().animation);
  const components = () => getProject().components ?? [];
  const trackFor = (id) => getProject().animation?.tracks?.find((track) => track.componentId === id);
  const componentFor = (id) => components().find((component) => component.id === id);
  const draftType = () => draft?.hinge?.type ?? trackType(trackFor(draft?.componentId));
  const selectedStep = () => steps().find((step) => step.id === selectedId);

  function status(text = "", error = false) {
    $("status").textContent = text;
    $("status").dataset.error = String(error);
  }

  function priorOperation() {
    if (!draft?.componentId) return;
    const list = steps();
    const currentIndex = list.findIndex((step) => step.id === draft.id);
    const earlier = currentIndex < 0 ? list : list.slice(0, currentIndex);
    return earlier.findLast((step) => step.componentId === draft.componentId && step.mode !== "track");
  }

  function renderList() {
    const host = $("list"), list = steps();
    const oldRows = [...host.children];
    const byId = new Map(oldRows.map((row) => [row.dataset.stepId, row]));
    const previousTargets = new Map();
    const rows = list.map((step, index) => {
      let row = byId.get(step.id);
      if (!row) {
        row = document.createElement("button");
        row.type = "button";
        row.className = "list-item";
        row.dataset.stepId = step.id;
        row.append(document.createElement("span"), document.createElement("small"));
        row.onclick = () => { selectedId = step.id; status(); refresh(); };
        row.ondblclick = () => beginDraft(step.id);
      }
      const name = componentFor(step.componentId)?.name ?? "铰链";
      const fromAngle = previousTargets.get(step.componentId) ?? step.fromAngle;
      const usesKeys = step.mode === "track";
      if (!usesKeys) previousTargets.set(step.componentId, step.toAngle);
      row.firstElementChild.textContent = (index + 1) + ". " + name;
      row.lastElementChild.textContent = (usesKeys ? "轨道关键帧" : fromAngle + "° → " + step.toAngle + "°")
        + " · " + step.duration + " s";
      row.setAttribute("aria-pressed", String(step.id === selectedId));
      row.disabled = Boolean(draft);
      return row;
    });
    if (rows.length !== oldRows.length || rows.some((row, index) => row !== oldRows[index])) {
      host.replaceChildren(...rows);
    }
    const index = list.findIndex((step) => step.id === selectedId), canEdit = !draft && index >= 0;
    $("add").disabled = Boolean(draft);
    $("edit").disabled = $("remove").disabled = !canEdit;
    $("up").disabled = !canEdit || index === 0;
    $("down").disabled = !canEdit || index === list.length - 1;
    $("preview").disabled = Boolean(draft || previewBusy) || !list.length;
  }

  function renderHingeChoices() {
    const select = $("hinge");
    const choices = components()
      .map((component) => [component, trackType(trackFor(component.id))])
      .filter(([, type]) => hingeNames[type]);
    const rows = [["", "选择已有铰链"], ...choices.map(([component, type]) =>
      [component.id, `${component.name} · ${hingeNames[type]}`])];
    if (select.options.length !== rows.length || rows.some(([value, label], index) =>
      select.options[index].value !== value || select.options[index].text !== label)) {
      select.replaceChildren(...rows.map(([value, label]) => new Option(label, value)));
    }
    const componentId = draft.componentId ?? "";
    if (select.value !== componentId) select.value = componentId;
    select.disabled = !choices.length;
  }

  function renderDraft() {
    $("draft").hidden = !draft;
    if (!draft) return;
    renderHingeChoices();
    const canUseKeys = Boolean(trackFor(draft.componentId)) && !draft.hinge;
    if (!canUseKeys) draft.mode = "angle";
    const usesKeys = draft.mode === "track";
    $("mode").closest("label").hidden = !canUseKeys;
    $("mode").value = draft.mode;
    const kind = draftType(), prior = usesKeys ? undefined : priorOperation();
    const min = kind === "fold" ? 0 : -360;
    const max = kind === "fold" ? 180 : 360;
    $("draft-title").textContent = draft.id ? "编辑步骤" : "新建步骤";
    const partCount = draft.partIds.length;
    $("parts").textContent = partCount ? `已选 ${partCount} 个零件` : "";
    $("rotate").disabled = $("fold").disabled = !partCount;
    $("placement").textContent = kind ? `${hingeNames[kind]}已就绪` : "";
    for (const [key, field] of Object.entries(numericFields)) {
      const input = $(key);
      const angle = key !== "duration", inherited = key === "start-angle" && prior;
      input.disabled = Boolean(inherited || (angle && (!kind || usesKeys)));
      if (angle) {
        input.closest("label").hidden = usesKeys;
        input.min = min;
        input.max = max;
      }
      const value = String(inherited ? inherited.toAngle : draft[field]);
      if (input.value !== value) input.value = value;
    }
    $("start-hint").hidden = !prior;
    const pendingHinge = !kind || (!draft.componentId && (!draft.partIds.length || !draft.hinge));
    $("save").disabled = $("draft-preview").disabled = pendingHinge;
  }

  function refresh() {
    if (!dialog.open) return;
    if (selectedId && !selectedStep()) selectedId = undefined;
    renderList();
    renderDraft();
  }

  function open() {
    if (!dialog.open) dialog.show();
    $("open").setAttribute("aria-expanded", "true");
    if (!selectedStep()) selectedId = steps()[0]?.id;
    refresh();
    $(draft ? "box" : "add").focus({ preventScroll: true });
  }

  function close(discard = false) {
    if (capture) cancelCapture();
    if (discard) {
      draft = selectedId = undefined;
      status();
    }
    if (dialog.open) dialog.close();
  }

  function beginDraft(id) {
    if (draft) return;
    const step = id ? steps().find((item) => item.id === id) : null;
    if (id && !step) return;
    const track = trackFor(step?.componentId);
    const angleField = track?.hingeType === "fold" ? "foldAngle" : "rotation";
    draft = { id: step?.id, componentId: step?.componentId, mode: step?.mode ?? "angle",
      partIds: [...(componentFor(step?.componentId)?.memberIds ?? [])], hinge: null,
      startAngle: String(step?.fromAngle ?? track?.keys[0]?.[angleField] ?? 0),
      targetAngle: String(step?.toAngle ?? track?.keys.at(-1)?.[angleField] ?? 90),
      duration: String(step?.duration ?? 1) };
    status();
    refresh();
    $(id ? (draft.mode === "track" ? "duration" : "target-angle") : "box").focus({ preventScroll: true });
  }

  function discardDraft() {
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

  function showCapture(mode) {
    capture = mode;
    dialog.dataset.capture = mode;
    $("capture-hint").textContent = captureHints[mode];
    $("capture").hidden = false;
    $("content").hidden = true;
  }

  function leaveCapture(focus) {
    capture = undefined;
    delete dialog.dataset.capture;
    $("capture").hidden = true;
    $("content").hidden = false;
    refresh();
    $(focus)?.focus({ preventScroll: true });
  }

  function cancelCapture() {
    if (!capture) return false;
    const mode = capture;
    leaveCapture(mode);
    onLeaveCapture?.(mode);
    return true;
  }

  function startCapture(mode) {
    if (!draft || capture) return;
    status();
    showCapture(mode);
    try {
      const accepted = hingeNames[mode] ? requestPlacement(mode, [...draft.partIds]) : requestSelection(mode);
      if (accepted === false && capture === mode) leaveCapture(mode);
    } catch (error) {
      if (capture === mode) leaveCapture(mode);
      status(error.message, true);
    }
  }

  function acceptSelection(ids, track) {
    if (!draft || (capture !== "box" && capture !== "point")) return false;
    const parts = new Set(getProject().parts.map((part) => part.id));
    const usable = [...new Set(ids ?? [])].filter((id) => parts.has(id));
    if (!usable.length) return false;
    const previous = draftType();
    draft.hinge = null;
    draft.componentId = hingeNames[trackType(track)] ? track.componentId : undefined;
    draft.partIds = usable;
    useAngleDefaults(previous);
    leaveCapture(draftType() ? (draft.mode === "track" ? "duration" : "target-angle") : "rotate");
    status();
    return true;
  }

  function acceptHinge(hinge) {
    if (!draft || !hinge || capture !== hinge.type || !hingeNames[hinge.type]) return false;
    const previous = draftType();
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
        status(key === "duration" ? "请输入 0.1 至 60 秒的时长。" : "请输入范围内的角度。", true);
        input.focus();
        return;
      }
    }
    if (draft.mode === "track") return { ...draft, duration: $("duration").valueAsNumber };
    const saved = steps().find(step => step.id === draft.id);
    const startField = $("start-angle");
    const keepSavedAngle = saved?.mode !== "track" && Number.isFinite(saved?.fromAngle) &&
      startField.disabled && saved.componentId === draft.componentId;
    const startAngle = keepSavedAngle ? saved.fromAngle : startField.valueAsNumber;
    return { ...draft, startAngle,
      targetAngle: $("target-angle").valueAsNumber, duration: $("duration").valueAsNumber };
  }

  function save(event) {
    event.preventDefault();
    const candidate = readDraft();
    if (!candidate) return;
    try {
      const id = saveStep(candidate);
      selectedId = id;
      draft = undefined;
      status("已保存步骤");
      refresh();
      $("add").focus({ preventScroll: true });
    } catch (error) {
      status(error.message, true);
    }
  }

  function showDraftPreview() {
    const candidate = readDraft();
    if (!candidate) return;
    status();
    try {
      previewDraft(candidate);
    } catch (error) {
      status(error.message, true);
    }
  }

  function changeStep(action) {
    if (!selectedStep() || draft) return;
    try {
      action(selectedId);
      status();
    } catch (error) {
      status(error.message, true);
    }
    refresh();
  }

  $("open").onclick = open;
  $("close").onclick = () => close();
  dialog.addEventListener("close", () => {
    if (dialog.open) return;
    $("open").setAttribute("aria-expanded", "false");
    if (capture) cancelCapture();
  });
  dialog.addEventListener("cancel", (event) => { event.preventDefault(); close(); });
  document.addEventListener("keydown", (event) => {
    if (!dialog.open || event.key !== "Escape" || (!capture && !dialog.contains(event.target))) return;
    event.preventDefault();
    event.stopPropagation();
    if (capture) cancelCapture();
    else if (draft) discardDraft();
    else close();
  }, true);
  $("add").onclick = () => beginDraft();
  $("edit").onclick = () => beginDraft(selectedId);
  $("up").onclick = () => changeStep((id) => moveStep(id, -1));
  $("down").onclick = () => changeStep((id) => moveStep(id, 1));
  $("remove").onclick = () => changeStep(removeStep);
  $("preview").onclick = async () => {
    previewBusy = true;
    status();
    refresh();
    try { await preview(); }
    catch (error) { status(error.message, true); }
    finally { previewBusy = false; refresh(); }
  };

  $("capture-cancel").onclick = cancelCapture;
  $("mode").onchange = (event) => {
    draft.mode = event.target.value;
    status();
    renderDraft();
  };
  for (const mode of Object.keys(captureHints)) $(mode).onclick = () => startCapture(mode);
  $("hinge").onchange = (event) => {
    const previous = draftType(), component = componentFor(event.target.value);
    draft.componentId = component?.id;
    draft.partIds = [...(component?.memberIds ?? [])];
    draft.hinge = null;
    useAngleDefaults(previous);
    status();
    renderDraft();
  };
  for (const [key, field] of Object.entries(numericFields)) {
    $(key).oninput = (event) => { if (draft) draft[field] = event.target.value; };
  }
  $("draft").onsubmit = save;
  $("draft-preview").onclick = showDraftPreview;
  $("draft-cancel").onclick = discardDraft;

  return { open, close, refresh, acceptSelection, acceptHinge, cancelCapture,
    get captureMode() { return capture; } };
}
