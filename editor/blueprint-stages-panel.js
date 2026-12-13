function element(tag, className, label) {
  const node = document.createElement(tag);
  if (className) node.className = className;
  if (label) node.textContent = label;
  return node;
}

function icon(name) {
  const ns = "http://www.w3.org/2000/svg";
  const svg = document.createElementNS(ns, "svg");
  const use = document.createElementNS(ns, "use");
  svg.setAttribute("aria-hidden", "true");
  use.setAttribute("href", "#i-" + name);
  svg.append(use);
  return svg;
}

function button(label, click, symbol, iconOnly = false) {
  const node = element("button", iconOnly ? "icon-button" : "command", iconOnly ? null : label);
  node.type = "button";
  if (symbol) node.prepend(icon(symbol));
  if (iconOnly) {
    node.setAttribute("aria-label", label);
    node.title = label;
  }
  node.addEventListener("click", click);
  return node;
}

export function createBlueprintStagesPanel({
  toggle, host, onAdd, onAddSelected, onRemoveStage, onRemovePart, onMove, onSelectPart,
}) {
  const panel = element("section", "bp-stages-panel");
  panel.id = "bp-stages-panel";
  panel.hidden = true;
  toggle.setAttribute("aria-controls", panel.id);
  toggle.setAttribute("aria-pressed", "false");
  panel.setAttribute("aria-labelledby", "bp-stages-heading");
  const heading = element("header", "panel-heading bp-stages-heading");
  const title = element("h2", null, "分离顺序");
  title.id = "bp-stages-heading";
  title.prepend(icon("layers"));
  const add = button("新建阶段", () => onAdd(), "plus");
  add.id = "bp-stage-add";
  heading.append(title, add);

  const hint = element("p", "bp-note bp-stage-hint", "从上到下执行，同一阶段的零件成组激活。");
  const empty = element("p", "bp-note bp-stage-empty", "新建阶段后，选中零件即可加入。");
  const list = element("ol", "bp-stage-list");
  list.id = "bp-stage-list";
  list.setAttribute("aria-label", "蓝图分离阶段");
  panel.append(heading, hint, empty, list);
  host.prepend(panel);

  let current = { stages: [], selectedIds: [], partLabel: () => undefined };

  function moveStage(index, delta) {
    const movedIndex = onMove(index, delta);
    if (movedIndex === undefined) return;
    const row = list.querySelector(`[data-stage-index="${movedIndex}"]`);
    const direction = delta < 0 ? "up" : "down";
    (row?.querySelector(`[data-stage-focus="${movedIndex}:${direction}"]:enabled`) ?? row)?.focus();
  }

  function renderRows() {
    const { stages, selectedIds, partLabel } = current;
    const selected = new Set(selectedIds);
    hint.hidden = !stages.length;
    list.hidden = !stages.length;
    empty.hidden = Boolean(stages.length);
    const scroll = list.scrollTop;
    const focused = list.contains(document.activeElement) ? document.activeElement.dataset.stageFocus : null;
    const rows = stages.map(({ index, partIndexes }, at) => {
      const number = at + 1;
      const row = element("li", "bp-stage-row");
      row.dataset.stageIndex = index;
      row.tabIndex = -1;
      const bar = element("div", "bp-stage-bar");
      const label = element("strong", "bp-stage-label", "阶段 " + number);
      const up = button("上移阶段 " + number, () => moveStage(index, -1), "up", true);
      const down = button("下移阶段 " + number, () => moveStage(index, 1), "down", true);
      const remove = button("删除阶段 " + number, () => onRemoveStage(index), "delete", true);
      up.dataset.stageFocus = index + ":up";
      down.dataset.stageFocus = index + ":down";
      remove.dataset.stageFocus = index + ":delete";
      up.disabled = at === 0;
      down.disabled = at === stages.length - 1;
      bar.append(label, up, down, remove);
      row.append(bar);

      if (partIndexes.length) {
        const actions = element("ul", "bp-stage-actions");
        actions.setAttribute("aria-label", "阶段 " + number + " 的零件");
        for (const partIndex of partIndexes) {
          const title = partLabel(partIndex);
          const name = "#" + (partIndex + 1) + " " + (title ?? "缺失零件");
          const action = element("li", "bp-stage-action");
          action.dataset.partIndex = partIndex;
          const select = button(name, () => onSelectPart(partIndex));
          select.dataset.stageFocus = index + ":select:" + partIndex;
          select.classList.add("bp-stage-action-target");
          select.disabled = title == null;
          select.setAttribute("aria-pressed", String(selected.has(partIndex)));
          select.title = name;
          const removePart = button("从阶段 " + number + " 移除 " + name,
            () => onRemovePart(index, partIndex), "minus", true);
          removePart.dataset.stageFocus = index + ":remove:" + partIndex;
          action.append(select, removePart);
          actions.append(action);
        }
        row.append(actions);
      }
      const addSelected = button("加入所选", () => onAddSelected(index), "plus");
      addSelected.dataset.stageFocus = index + ":assign";
      addSelected.classList.add("bp-stage-add-selected");
      addSelected.setAttribute("aria-label", "加入所选到阶段 " + number);
      addSelected.disabled = !selectedIds.some(partIndex => !partIndexes.includes(partIndex));
      row.append(addSelected);
      return row;
    });
    list.replaceChildren(...rows);
    list.scrollTop = scroll;
    if (focused) {
      const match = [...list.querySelectorAll("button[data-stage-focus]")]
        .find(item => item.dataset.stageFocus === focused && !item.disabled);
      (match ?? add).focus({ preventScroll: true });
    }
  }

  function render(data) {
    current = data;
    if (!panel.hidden) renderRows();
  }

  function setOpen(open) {
    panel.hidden = !open;
    toggle.setAttribute("aria-pressed", String(open));
    if (open) {
      renderRows();
      panel.scrollIntoView({ block: "nearest" });
    }
  }

  toggle.addEventListener("click", () => setOpen(panel.hidden));
  panel.addEventListener("keydown", event => {
    if (event.key === "Delete" && !event.ctrlKey && !event.metaKey && !event.altKey && !event.shiftKey) {
      event.preventDefault();
      event.stopPropagation();
    }
    if (event.key === "Escape") {
      event.stopPropagation();
      setOpen(false);
      toggle.focus();
    }
  });
  return { render, setOpen };
}
