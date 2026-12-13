import { describeHingeSequence } from "./hinge-sequence.js";
import { isDockPanelOpen } from "./mod-dock-panels.js";
import { sequencePhases } from "./solar-model.js";

const hingeLabels = { rotate: "旋转", fold: "翻折", parallelogram: "平行四边形" };

export function createActionGroupPanel({ editor, getOwner, getScope, getTrack, preview, movePhase, removeStep }) {
  const $ = name => document.getElementById("action-group-" + name);
  const panel = $("panel"), add = $("add"), picker = $("mode-picker");
  const host = $("steps"), inline = $("inline"), newSlot = $("new");
  const rows = new Map();
  let ownerId, editingId, highlightedId, opener;

  function showPicker(open, focus = false) {
    picker.hidden = !open;
    add.setAttribute("aria-expanded", String(open));
    if (!focus) return;
    if (open) picker.querySelector("button:not(:disabled)")?.focus();
    else if (!add.disabled) add.focus({ preventScroll: true });
  }

  function startInline({ stepId, mode }, trigger) {
    if (!ownerId || editor.inlineActive || editor.captureMode) return;
    showPicker(false);
    editingId = stepId;
    opener = stepId ? trigger : add;
    (rows.get(stepId)?.element ?? newSlot).append(inline);
    inline.hidden = false;
    if (editor.startInline({ host: inline, stepId, mode })) {
      inline.scrollIntoView({ block: "nearest" });
    } else {
      inlineChanged({ active: false });
    }
  }

  function createRow(id) {
    const element = $("row-template").content.firstElementChild.cloneNode(true);
    const toggle = element.querySelector(".action-group-step-toggle");
    const menu = element.querySelector("details");
    const summary = menu.querySelector("summary");
    const earlier = menu.querySelector('[data-step-action="earlier"]');
    const later = menu.querySelector('[data-step-action="later"]');
    const remove = menu.querySelector('[data-step-action="remove"]');
    toggle.dataset.stepId = id;
    toggle.onclick = () => startInline({ stepId: id }, toggle);
    menu.addEventListener("toggle", () => {
      if (menu.open) earlier.parentElement.scrollIntoView({ block: "nearest" });
    });
    earlier.onclick = () => { menu.open = false; movePhase(id, -1, ownerId); summary.focus(); };
    later.onclick = () => { menu.open = false; movePhase(id, 1, ownerId); summary.focus(); };
    remove.onclick = () => {
      removeStep(id, ownerId);
      if (!add.disabled) add.focus({ preventScroll: true });
    };
    return { element, toggle, menu, earlier, later,
      number: element.querySelector(".action-group-step-number"),
      name: element.querySelector(".action-group-step-name"),
      detail: toggle.querySelector("small"), summary };
  }

  function renderSteps(scope, editing, capturing) {
    const steps = scope?.steps ?? [];
    const phases = sequencePhases(steps);
    const descriptions = new Map(describeHingeSequence(steps, scope?.components ?? []).map(item => [item.id, item]));
    const ordered = [];
    const present = new Set();
    for (const [index, phase] of phases.entries()) {
      for (const [within, step] of phase.entries()) {
        const { id, componentId } = step;
        const row = rows.get(id) ?? createRow(id);
        const { partName, timing } = descriptions.get(id);
        const synchronized = within > 0;
        const active = editing && editingId === id;
        const kind = step.mode === "move" ? "移动" : hingeLabels[getTrack(componentId)?.hingeType] ?? hingeLabels.rotate;
        const number = synchronized ? "↳" : String(index + 1);
        const detail = step.mode === "track" ? timing : kind + " · " + timing;
        if (row.number.textContent !== number) row.number.textContent = number;
        if (row.name.textContent !== partName) row.name.textContent = partName;
        if (row.detail.textContent !== detail) row.detail.textContent = detail;
        row.toggle.setAttribute("aria-expanded", String(active));
        row.toggle.setAttribute("aria-label", (synchronized ? "与上一步同步，" : "第 " + number + " 步，") + partName + "，" + detail);
        row.toggle.disabled = capturing || (editing && !active);
        row.element.toggleAttribute("data-synchronized", synchronized);
        row.element.toggleAttribute("data-highlighted", id === highlightedId);
        row.element.toggleAttribute("data-editing", active);
        row.menu.hidden = editing || capturing;
        if (row.menu.hidden) row.menu.open = false;
        row.earlier.disabled = index === 0;
        row.later.disabled = index === phases.length - 1;
        ordered.push(row.element);
        present.add(id);
        rows.set(id, row);
      }
    }
    for (const [id, row] of rows) {
      if (present.has(id)) continue;
      row.element.remove();
      rows.delete(id);
    }
    for (const [index, element] of ordered.entries()) {
      const before = host.children[index] ?? null;
      if (before === element) continue;
      if (element.parentElement === host && typeof host.moveBefore === "function") host.moveBefore(element, before);
      else host.insertBefore(element, before);
    }
    host.hidden = !ordered.length;
  }

  function refresh() {
    const owner = getOwner();
    const scope = owner && getScope(owner.id);
    const total = scope?.steps.length ?? 0;
    const label = owner ? `${owner.name} · ${total} 个动作` : "";
    const heading = $("owner");
    if (heading.textContent !== label) heading.textContent = heading.title = label;
    if (owner?.id !== ownerId) {
      ownerId = owner?.id;
      highlightedId = undefined;
      showPicker(false);
    }
    if (!isDockPanelOpen(panel)) return;
    const editing = editor.inlineActive;
    const capturing = Boolean(editor.captureMode);
    panel.toggleAttribute("data-editing", editing);
    $("controls").hidden = !scope;
    add.disabled = editing || capturing || !scope?.partIds.size;
    $("preview").disabled = editing || capturing || !total;
    if (add.disabled && !picker.hidden) showPicker(false);
    if (!picker.hidden) {
      const track = picker.querySelector('[data-mode="track"]');
      track.disabled = !editor.isModeAvailable("track");
      track.title = track.disabled ? "当前装配没有可用于新增动作的关键帧轨道" : "";
    }
    const empty = $("empty");
    empty.hidden = Boolean(total || editing);
    const message = scope ? "暂无动作步骤。" : "选择装配零件以查看动作组。";
    if (empty.textContent !== message) empty.textContent = message;
    renderSteps(scope, editing, capturing);
  }

  function inlineChanged({ active, savedId }) {
    const restoreFocus = opener;
    if (!active) {
      inline.hidden = true;
      newSlot.append(inline);
      if (savedId) highlightedId = savedId;
      editingId = opener = undefined;
    }
    refresh();
    if (!active) {
      const focus = rows.get(savedId)?.toggle ?? restoreFocus;
      if (focus?.getClientRects().length) {
        if (savedId) focus.scrollIntoView({ block: "nearest" });
        focus.focus({ preventScroll: true });
      }
    }
  }

  function close() {
    showPicker(false);
    editor.cancelInline();
  }

  add.onclick = () => {
    const open = picker.hidden;
    showPicker(open);
    refresh();
    if (open && !picker.hidden) picker.querySelector("button:not(:disabled)")?.focus();
  };
  picker.addEventListener("click", event => {
    const { mode } = event.target.closest("button[data-mode]")?.dataset ?? {};
    if (mode) startInline({ mode }, add);
  });
  $("preview").onclick = () => preview(ownerId);
  panel.addEventListener("dock-panel-toggle", ({ detail: { open } }) => {
    if (!open) {
      showPicker(false);
      editor.cancelCapture();
    }
    refresh();
  });
  panel.addEventListener("keydown", event => {
    if (event.key !== "Escape") return;
    const menu = event.target.closest(".action-group-row-menu[open]");
    if (menu) {
      menu.open = false;
      menu.querySelector("summary").focus();
    } else if (!picker.hidden) {
      showPicker(false, true);
    } else return;
    event.stopPropagation();
    event.preventDefault();
  });

  return { refresh, inlineChanged, close };
}
