const svgNS = "http://www.w3.org/2000/svg";
const treeDragType = "application/x-sfs-assembly";
const sizeStorageKey = "sfs-texture-editor/assembly-list-height";
const defaultListHeight = 142;
const minListHeight = 96;

function enableListResize(list, separator) {
  const section = list.closest(".component-section");
  const sidebar = section.parentElement;
  let preferred = defaultListHeight, height = defaultListHeight, maxHeight = defaultListHeight, drag;
  try {
    const saved = Number(localStorage.getItem(sizeStorageKey));
    if (Number.isFinite(saved) && saved >= minListHeight) preferred = saved;
  } catch {
    // Resizing still works for this session when storage is unavailable.
  }

  function applyHeight() {
    height = Math.round(Math.max(minListHeight, Math.min(maxHeight, preferred)));
    list.style.setProperty("--component-list-height", height + "px");
    separator.setAttribute("aria-valuemin", minListHeight);
    separator.setAttribute("aria-valuemax", maxHeight);
    separator.setAttribute("aria-valuenow", height);
    separator.setAttribute("aria-valuetext", height + " 像素");
  }

  function fitHeight() {
    if (!list.getClientRects().length) return;
    const furniture = section.offsetHeight - list.offsetHeight;
    const nextHeading = section.nextElementSibling?.firstElementChild?.offsetHeight ?? 0;
    const spacing = Number.parseFloat(getComputedStyle(sidebar).rowGap) || 0;
    const available = Math.min(window.innerHeight, sidebar.clientHeight);
    maxHeight = Math.max(minListHeight, available - furniture - nextHeading - spacing);
    applyHeight();
  }

  function changeHeight(value) {
    preferred = Math.max(minListHeight, Math.min(maxHeight, value));
    applyHeight();
  }

  function saveHeight() {
    try {
      if (preferred === defaultListHeight) localStorage.removeItem(sizeStorageKey);
      else localStorage.setItem(sizeStorageKey, String(Math.round(preferred)));
    } catch {
      // The current height does not depend on persistence.
    }
  }

  separator.addEventListener("pointerdown", event => {
    if (event.button !== 0 || drag) return;
    fitHeight();
    event.preventDefault();
    separator.focus({ preventScroll: true });
    drag = { id: event.pointerId, y: event.clientY, height, previous: preferred };
    separator.classList.add("is-resizing");
    separator.setPointerCapture(event.pointerId);
  });
  separator.addEventListener("pointermove", event => {
    if (drag?.id === event.pointerId) changeHeight(drag.height + event.clientY - drag.y);
  });

  function finishDrag(event, canceled) {
    if (drag?.id !== event.pointerId) return;
    if (canceled) {
      preferred = drag.previous;
      applyHeight();
    } else saveHeight();
    drag = undefined;
    separator.classList.remove("is-resizing");
  }
  separator.addEventListener("pointerup", event => finishDrag(event, false));
  separator.addEventListener("pointercancel", event => finishDrag(event, true));
  separator.addEventListener("lostpointercapture", event => finishDrag(event, true));
  separator.addEventListener("dblclick", () => {
    preferred = defaultListHeight;
    applyHeight();
    saveHeight();
  });
  separator.addEventListener("keydown", event => {
    const step = event.shiftKey ? 48 : 16;
    const next = { ArrowUp: height - step, ArrowDown: height + step, Home: minListHeight, End: maxHeight }[event.key];
    if (next === undefined) return;
    event.preventDefault();
    event.stopPropagation();
    changeHeight(next);
    saveHeight();
  });

  new ResizeObserver(fitHeight).observe(sidebar);
  section.addEventListener("dock-panel-toggle", fitHeight);
  window.addEventListener("resize", fitHeight);
  fitHeight();
}

function svgIcon(symbol) {
  const svg = document.createElementNS(svgNS, "svg");
  const icon = document.createElementNS(svgNS, "use");
  svg.setAttribute("aria-hidden", "true");
  icon.setAttribute("href", "#" + symbol);
  svg.append(icon);
  return { svg, icon };
}

function iconButton(symbol) {
  const button = document.createElement("button");
  const { svg, icon } = svgIcon(symbol);
  button.type = "button";
  button.className = "icon-button";
  button.append(svg);
  return { button, icon };
}

function assemblyTree(components, folders = []) {
  const byId = new Map(components.map((component) => [component.id, component]));
  const folderById = new Map(folders.map((folder) => [folder.id, folder]));
  const children = new Map();
  for (const component of components) {
    const parent = byId.get(component.parentId)?.id ?? null;
    if (!children.has(parent)) children.set(parent, []);
    children.get(parent).push(component);
  }

  const seen = new Set();
  const ordered = [];
  function visit(component, depth, inheritedHidden) {
    if (seen.has(component.id)) return;
    seen.add(component.id);
    ordered.push({ component, depth, inheritedHidden });
    for (const child of children.get(component.id) ?? []) visit(child, depth + 1, inheritedHidden || component.hidden);
  }
  const folderRoots = new Map(folders.map((folder) => [folder.id, []]));
  const unfiled = [];
  for (const component of children.get(null) ?? []) {
    (folderRoots.get(component.folderId) ?? unfiled).push(component);
  }
  for (const folder of folders) {
    const roots = folderRoots.get(folder.id);
    ordered.push({ folder, count: roots.length });
    if (folder.collapsed) {
      for (const id of subtree(roots.map(({ id }) => id), children)) seen.add(id);
    } else {
      for (const component of roots) visit(component, 1, folder.hidden === true);
    }
  }
  for (const component of unfiled) visit(component, 0, false);
  for (const component of components) visit(component, 0, false);
  return { byId, folderById, children, ordered };
}

function subtree(ids, children) {
  const pending = [...ids];
  const result = new Set();
  while (pending.length) {
    const id = pending.pop();
    if (result.has(id)) continue;
    result.add(id);
    for (const child of children.get(id) ?? []) pending.push(child.id);
  }
  return result;
}

export function createAssemblyList({
  onSelect, onRename, onVisibility, onDelete, onParentChange, onToggleMultiple,
  onFolderToggle, onFolderVisibility, onFolderRename, onFolderDelete, onFolderMove
}) {
  const $ = (name) => document.getElementById("component-" + name);
  const host = $("list");
  const multiToggle = $("multi-toggle");
  enableListResize(host, $("list-resizer"));
  const rootDrop = $("root-drop");
  const deleteDialog = $("delete-dialog");
  const rows = new Map();
  const folderRows = new Map();
  let tree = assemblyTree([]), currentId, editing, drag, scrollFrame, rangeAnchor, multiple;
  let selectedIds = new Set();

  const row = (id) => rows.get(id)?.select;

  function describe(button, label) {
    button.title = label;
    button.setAttribute("aria-label", label);
  }

  function selectRow(event, id) {
    const range = event.shiftKey;
    const additive = Boolean(multiple || event.ctrlKey || event.metaKey);
    if (!range) {
      rangeAnchor = id;
      onSelect(id, { additive, range });
      return;
    }
    const ids = tree.ordered.filter(({ component }) => component).map(({ component }) => component.id);
    const to = ids.indexOf(id);
    const anchor = ids.indexOf(rangeAnchor ?? currentId);
    const from = anchor < 0 ? to : anchor;
    const rangeIds = ids.slice(Math.min(from, to), Math.max(from, to) + 1);
    onSelect(id, { additive, range, rangeIds });
  }

  function createRow(id) {
    const wrapper = document.createElement("div");
    wrapper.className = "assembly-row";
    wrapper.dataset.componentRowId = id;
    const select = document.createElement("button");
    select.type = "button";
    select.draggable = true;
    select.className = "list-item";
    select.dataset.componentId = id;
    select.append(document.createElement("span"), document.createElement("small"));
    select.onclick = (event) => selectRow(event, id);
    select.ondblclick = (event) => {
      if (!multiple && !event.ctrlKey && !event.metaKey && !event.shiftKey) beginRename(tree.byId.get(id));
    };
    select.addEventListener("dragstart", (event) => startDrag(event, id));
    select.addEventListener("dragend", stopDrag);

    const eye = iconButton("i-eye");
    eye.button.dataset.componentVisibility = id;
    eye.button.onclick = () => {
      const component = tree.byId.get(id);
      if (component) onVisibility(id, component.hidden === true);
    };
    const trash = iconButton("i-delete");
    trash.button.dataset.componentDelete = id;
    trash.button.setAttribute("aria-haspopup", "dialog");
    trash.button.onclick = () => onDelete(id);
    wrapper.append(select, eye.button, trash.button);
    return { wrapper, select, eye, trash };
  }

  function updateRow(entry, { component, depth, inheritedHidden }, dropId) {
    const { wrapper, select, eye, trash } = entry;
    const selected = selectedIds.has(component.id);
    const localVisible = component.hidden !== true;
    const visible = localVisible && !inheritedHidden;
    const choosing = editing?.button === select ? editing.field : select;
    const parent = tree.byId.get(component.parentId);
    wrapper.dataset.depth = String(depth);
    wrapper.style.setProperty("--assembly-indent", depth * 8 + "px");
    wrapper.dataset.visible = String(visible);
    wrapper.dataset.inheritedHidden = String(Boolean(inheritedHidden));
    choosing.classList.toggle("is-selected", selected);
    choosing.classList.toggle("is-drop-target", component.id === dropId);
    choosing.lastElementChild.textContent = component.memberIds.length + " 个油箱";
    select.setAttribute("aria-pressed", String(selected));
    select.setAttribute("aria-description", parent ? "父级装配 " + parent.name : "顶层装配");
    select.title = component.name + (parent ? " · 拖到另一装配行可设为其子装配" :
      " · 拖到文件夹归类，拖到另一装配行可设为其子装配");
    select.firstElementChild.textContent = component.name;
    select.lastElementChild.textContent = choosing.lastElementChild.textContent;

    eye.icon.setAttribute("href", visible ? "#i-eye" : "#i-eye-off");
    eye.button.setAttribute("aria-pressed", String(localVisible));
    const action = localVisible ? "隐藏 " : "显示 ";
    describe(eye.button, (inheritedHidden ? "上级已隐藏 · " : "") + action + component.name);
    describe(trash.button, "删除 " + component.name);
  }

  function createFolderRow(id) {
    const wrapper = document.createElement("div");
    wrapper.className = "assembly-row assembly-folder-row";
    wrapper.dataset.depth = "0";
    wrapper.dataset.assemblyFolderId = id;
    const { button: toggle } = iconButton("i-folder");
    toggle.className = "list-item assembly-folder-toggle";
    const { svg: chevron } = svgIcon("i-chevron");
    chevron.classList.add("assembly-folder-chevron");
    toggle.prepend(chevron);
    const name = document.createElement("span");
    const count = document.createElement("small");
    toggle.append(name, count);
    toggle.onclick = () => onFolderToggle?.(id);

    const eye = iconButton("i-eye");
    eye.button.dataset.assemblyFolderVisibility = id;
    eye.button.onclick = () => {
      const folder = tree.folderById.get(id);
      if (folder) onFolderVisibility(id, folder.hidden === true);
    };
    const { button: rename } = iconButton("i-pencil");
    rename.classList.add("assembly-folder-rename");
    rename.onclick = () => beginFolderRename(id);
    const { button: remove } = iconButton("i-delete");
    remove.classList.add("assembly-folder-delete");
    remove.onclick = () => onFolderDelete?.(id);
    wrapper.append(toggle, eye.button, rename, remove);
    return { wrapper, toggle, name, count, eye, rename, remove };
  }

  function updateFolderRow(entry, { folder, count }) {
    const { wrapper, toggle, name, count: badge, eye, rename, remove } = entry;
    const visible = folder.hidden !== true;
    wrapper.dataset.collapsed = String(Boolean(folder.collapsed));
    wrapper.dataset.visible = String(visible);
    toggle.setAttribute("aria-expanded", String(!folder.collapsed));
    name.textContent = folder.name;
    badge.textContent = String(count);
    badge.setAttribute("aria-label", count + " 个装配");
    if (editing?.button === toggle) editing.field.lastElementChild.textContent = badge.textContent;
    describe(toggle, (folder.collapsed ? "展开 " : "折叠 ") + folder.name);
    eye.icon.setAttribute("href", visible ? "#i-eye" : "#i-eye-off");
    eye.button.setAttribute("aria-pressed", String(visible));
    describe(eye.button, (visible ? "隐藏文件夹 " : "显示文件夹 ") + folder.name);
    describe(rename, "重命名文件夹 " + folder.name);
    describe(remove, "删除文件夹 " + folder.name + "（保留装配）");
  }

  function updateRootDrop() {
    const component = tree.byId.get(drag?.id ?? currentId);
    const canDetach = Boolean(component?.parentId);
    const canUnfile = drag ? validFolder(undefined) : Boolean(component?.folderId);
    const action = canDetach ? "设为顶层装配" : "移出文件夹";
    const target = drag?.roots.length > 1 ? "选中的装配" : component?.name;
    rootDrop.setAttribute("aria-disabled", String(!canDetach && !canUnfile));
    rootDrop.setAttribute("aria-label", canDetach || canUnfile ? `将 ${target} ${action}` : "拖到此处设为顶层装配");
    rootDrop.lastElementChild.textContent = canDetach || canUnfile ? action : "拖到此处设为顶层";
  }

  function validParent(parentId) {
    const source = tree.byId.get(drag?.id);
    if (!source || (source.parentId ?? null) === parentId) return false;
    return parentId === null || (tree.byId.has(parentId) && !drag.excluded.has(parentId));
  }

  function validFolder(folderId) {
    return Boolean(onFolderMove && (folderId === undefined || tree.folderById.has(folderId)) &&
      drag?.roots.some(id => tree.byId.get(id)?.folderId !== folderId));
  }

  function startDrag(event, id) {
    if (!event.dataTransfer || !tree.byId.has(id)) return;
    stopDrag();
    event.dataTransfer.setData(treeDragType, id);
    event.dataTransfer.effectAllowed = "move";
    const dragged = tree.byId.get(id);
    const roots = dragged.parentId ? [] : [...(selectedIds.has(id) ? selectedIds : [id])]
      .filter(rootId => rows.has(rootId) && !tree.byId.get(rootId).parentId);
    drag = { id, roots, excluded: subtree([id], tree.children) };
    rows.get(id).wrapper.classList.add("is-parent-dragging");
    updateRootDrop();
  }

  function markTarget(element) {
    if (drag.target === element) return;
    drag.target?.classList.remove("is-parent-drop-target");
    drag.target = element;
    element?.classList.add("is-parent-drop-target");
  }

  function stopEdgeScroll() {
    if (drag) drag.pointer = undefined;
    cancelAnimationFrame(scrollFrame);
    scrollFrame = undefined;
  }

  function stopDrag() {
    if (!drag) return;
    stopEdgeScroll();
    markTarget(null);
    rows.get(drag.id)?.wrapper.classList.remove("is-parent-dragging");
    drag = undefined;
    updateRootDrop();
  }

  function overTree(event) {
    return drag && Array.from(event.dataTransfer?.types ?? []).includes(treeDragType);
  }

  function rowTarget(element) {
    const folder = element?.closest("[data-assembly-folder-id]");
    if (folder && host.contains(folder)) return validFolder(folder.dataset.assemblyFolderId) ? folder : null;
    const match = element?.closest("[data-component-row-id]");
    return match && host.contains(match) && validParent(match.dataset.componentRowId) ? match : null;
  }

  function edgeSpeed(y) {
    const { top, bottom, height } = host.getBoundingClientRect();
    const edge = Math.min(27, height / 3);
    if (y < top || y > bottom || host.scrollHeight <= host.clientHeight) return 0;
    if (y - top < edge) return -Math.ceil((edge - y + top) / 2);
    if (bottom - y < edge) return Math.ceil((edge - bottom + y) / 2);
    return 0;
  }

  function tickEdgeScroll() {
    scrollFrame = undefined;
    if (!drag?.pointer) return;
    const { x, y } = drag.pointer;
    const before = host.scrollTop;
    host.scrollTop += edgeSpeed(y);
    if (before === host.scrollTop) return;
    markTarget(rowTarget(document.elementFromPoint(x, y)));
    scrollFrame = requestAnimationFrame(tickEdgeScroll);
  }

  function acceptDrop(event, target) {
    if (!overTree(event)) return;
    event.preventDefault();
    const id = event.dataTransfer.getData(treeDragType);
    const folderId = target?.dataset.assemblyFolderId;
    const unfile = target === rootDrop && validFolder(undefined);
    const moveToFolder = (folderId !== undefined && validFolder(folderId)) || unfile;
    const roots = drag.roots;
    const parentId = target === rootDrop ? null : target?.dataset.componentRowId;
    const accepted = id === drag.id;
    const moveToParent = parentId !== undefined && validParent(parentId);
    stopDrag();
    if (!accepted) return;
    if (moveToFolder) onFolderMove(roots, folderId);
    else if (moveToParent) onParentChange(id, parentId);
  }

  function refresh(components, selectedId, dropId, selection = {}) {
    tree = assemblyTree(components, selection.folders);
    currentId = selectedId;
    selectedIds = new Set(selection.selectedIds ?? (selectedId ? [selectedId] : []));
    multiple = Boolean(selection.multiple);
    if (!tree.byId.has(rangeAnchor)) rangeAnchor = undefined;
    multiToggle.setAttribute("aria-pressed", String(multiple));
    const visibleIds = new Set(tree.ordered.filter(({ component }) => component).map(({ component }) => component.id));
    if (drag) {
      if (!visibleIds.has(drag.id)) stopDrag();
      else {
        drag.excluded = subtree([drag.id], tree.children);
        drag.roots = drag.roots.filter(id => tree.byId.has(id) && !tree.byId.get(id).parentId);
      }
    }
    if (editing && !(editing.folder ? tree.folderById : visibleIds).has(editing.id)) cancelRename();
    for (const [id, entry] of rows) {
      if (visibleIds.has(id)) continue;
      entry.wrapper.remove();
      rows.delete(id);
    }
    for (const [id, entry] of folderRows) {
      if (tree.folderById.has(id)) continue;
      entry.wrapper.remove();
      folderRows.delete(id);
    }
    tree.ordered.forEach((item, index) => {
      const id = (item.folder ?? item.component).id;
      const entries = item.folder ? folderRows : rows;
      let entry = entries.get(id);
      if (!entry) {
        entry = item.folder ? createFolderRow(id) : createRow(id);
        entries.set(id, entry);
      }
      if (item.folder) updateFolderRow(entry, item);
      else updateRow(entry, item, dropId);
      if (host.children[index] !== entry.wrapper) host.insertBefore(entry.wrapper, host.children[index] ?? null);
    });
    updateRootDrop();
  }

  function finishRename(commit, restoreFocus) {
    if (!editing) return false;
    const { field, input, id, button, folder } = editing;
    editing = undefined;
    field.replaceWith(button);
    if (commit) {
      if (folder && tree.folderById.has(id)) onFolderRename?.(id, input.value);
      else if (!folder && tree.byId.has(id)) onRename(id, input.value);
    }
    if (restoreFocus) button.focus({ preventScroll: true });
    return true;
  }

  function cancelRename() {
    return finishRename(false, false);
  }

  function beginRename(component) {
    return editName(component, row(component?.id), false);
  }

  function beginFolderRename(id) {
    return editName(tree.folderById.get(id), folderRows.get(id)?.toggle, true);
  }

  function editName(item, button, folder) {
    if (!button || editing) return false;
    const field = document.createElement("div");
    field.className = button.className + " is-renaming";
    if (!folder) field.dataset.componentId = item.id;
    const input = document.createElement("input");
    input.className = "component-name-input";
    input.type = "text";
    input.maxLength = 80;
    input.spellcheck = false;
    input.value = item.name;
    input.setAttribute("aria-label", folder ? "文件夹名称" : "装配零件名称");
    field.append(input, button.lastElementChild.cloneNode(true));
    editing = { id: item.id, field, input, button, folder };
    button.replaceWith(field);
    input.addEventListener("blur", () => finishRename(true, false));
    input.addEventListener("keydown", (event) => {
      if (event.isComposing || event.keyCode === 229 || !["Enter", "Escape"].includes(event.key)) return;
      event.preventDefault();
      event.stopPropagation();
      finishRename(event.key === "Enter", true);
    });
    input.focus();
    input.select();
    return true;
  }

  function confirmDelete(component, childCount) {
    if (!component || deleteDialog.open) return Promise.resolve(false);
    $("delete-name").textContent = component.name;
    $("delete-count").textContent = component.memberIds.length;
    $("delete-child-count").textContent = childCount;
    $("delete-children").hidden = !childCount;
    deleteDialog.setAttribute("aria-describedby", childCount ?
      "component-delete-description component-delete-children" : "component-delete-description");
    deleteDialog.returnValue = "";
    return new Promise((resolve) => {
      deleteDialog.addEventListener("close", () => resolve(deleteDialog.returnValue === "delete"), { once: true });
      deleteDialog.showModal();
    });
  }

  host.addEventListener("dragover", (event) => {
    if (!overTree(event)) return;
    event.preventDefault();
    const target = rowTarget(event.target);
    event.dataTransfer.dropEffect = target ? "move" : "none";
    markTarget(target);
    drag.pointer = { x: event.clientX, y: event.clientY };
    if (!scrollFrame && edgeSpeed(event.clientY)) scrollFrame = requestAnimationFrame(tickEdgeScroll);
  });
  host.addEventListener("dragleave", (event) => {
    if (!overTree(event) || (event.relatedTarget && host.contains(event.relatedTarget))) return;
    stopEdgeScroll();
    markTarget(null);
  });
  host.addEventListener("drop", (event) => acceptDrop(event, rowTarget(event.target)));
  rootDrop.addEventListener("dragover", (event) => {
    if (!overTree(event)) return;
    event.preventDefault();
    const accepted = validParent(null) || validFolder(undefined);
    event.dataTransfer.dropEffect = accepted ? "move" : "none";
    stopEdgeScroll();
    markTarget(accepted ? rootDrop : null);
  });
  rootDrop.addEventListener("dragleave", (event) => {
    if (overTree(event) && !rootDrop.contains(event.relatedTarget)) markTarget(null);
  });
  rootDrop.addEventListener("drop", (event) => acceptDrop(event, rootDrop));
  rootDrop.addEventListener("click", () => {
    const component = tree.byId.get(currentId);
    if (component?.parentId) onParentChange(currentId, null);
    else if (component?.folderId) onFolderMove?.([currentId], undefined);
  });
  multiToggle.addEventListener("click", () => onToggleMultiple?.(!multiple));
  deleteDialog.addEventListener("keydown", (event) => event.stopPropagation());
  return { row, refresh, beginRename, beginFolderRename, cancelRename, confirmDelete };
}
