import { createRenderer, EXPORT_LIMIT } from "./renderer.js";
import { createViewport } from "./canvas-editor.js";
import { createSolarEditor } from "./solar-editor.js";
import { createHingeSequenceEditor } from "./hinge-sequence.js";
import { createAssemblyList } from "./assembly-list.js";
import { createGameModulePanel } from "./game-module-panel.js";
import { createAttachmentPanel } from "./attachment-panel.js";
import { activationToLocal, activationToWorld, contourEdgeKey, DEFAULT_FLAME_STYLE, DEFAULT_GIMBAL_ANGLE, GIMBAL_ARTWORK_FIELDS,
  gimbalArtworkField, gimbalArtworkOwners, gimbalArtworkRefs, gimbalInstanceKey, isInteractiveModule, MAX_GIMBAL_POINTS,
  MAX_ATTACHMENT_ITEMS, MIN_ATTACHMENT_EDGE_WIDTH, MIN_ATTACHMENT_SNAP_SPACING, normalizeAttachments,
  normalizeGameModule, toComponentLocal, toComponentWorld } from "./game-modules.js";
import { bakeAnimation, DEFAULT_ANIMATION_DURATION, MAX_ANIMATION_TRACKS, mirrorHingeFrame, mirrorHingeTrack,
  newTrack, normalizeAnimation, resolveSequence, sequenceSteps, trackSpriteRotation } from "./solar-model.js";
import { animatedComponentOwners, baseLayerOrder, captureGroup, clamp, clonePartClipboard, componentSubtree, createComponent,
  createId, createTank, dockingEdges, download, effectiveAnimation, hiddenComponentIds, importDecal, importProject, layeredParts, LIMIT, makeHistory,
  makePartClipboard,
  MAX_AUTOSAVE_BYTES, MAX_IMAGE_BYTES, MAX_PROJECT_PARTS, MAX_REFERENCE_BYTES, MIN_INTERVAL, mirrorFrame, moveGroup, newProject,
  movePanelVertex, panelBounds, partArea, partInstances, pipeBend, pipeBendLimit, pipeEndCap, profileWidth, projectBytes,
  removePanelVertex, reorderPartLayers, resolveAttachmentEdges, resolveDockingFace, rotateGroup, rotatePartSelection,
  selectedComponentRoots, setPanelFeather, splitPanelEdge,
  tidy, removeComponentMotion, setComponentParent, setComponentParents,
  transferPartsToComponent as transferPartMembership, updateStation, validateImageSource } from "./project.js";

const $ = (id) => document.getElementById(id);
const MIN_DOCKING_WIDTH = .05;
const toolHints = {
  select: "Ctrl/⌘ 单击增减选择 · 拖动移动 · Ctrl/⌘ 拖动穿过贴花 · Alt 暂停吸附 · Shift 旋转按 15°吸附",
  box: "左到右选中框内零件 · 右到左选中相交零件 · 拖到左侧装配零件可转移 · Shift 可追加",
  station: "点取截面 · 横向距离为半宽",
  rect: "拖动绘制矩形",
  circle: "拖动绘制椭圆 · Shift 锁定为正圆",
  line: "拖动绘制直线 · Shift 锁定横向或纵向",
  brush: "在油箱表面按下并拖动，可在右侧设置画笔颜色和线宽",
  measure: "拖动测量两点的距离",
  pan: "拖动平移 · 滚轮缩放",
  reference: "拖动底图移动，拖动四角等比缩放 · Esc 退出底图编辑",
};
const names = { rect: "矩形", ellipse: "椭圆", line: "直线", image: "图片贴花", stroke: "画笔" };
const numericFields = { x: "x", y: "y", width: "width", height: "height",
  rotation: "rotation", opacity: "opacity", "line-width": "lineWidth" };
const sources = { color: "colors", shape: "shapes", shadow: "shadows" };
const layerActions = { up: "已前移一层", down: "已后移一层", front: "已置顶", back: "已置底" };
const partClipboardHeader = "SFS-PARTS-1";
const decalClipboardHeader = "SFS-DECAL-1";
const scene = $("scene-canvas");
const status = (name, value) => { $("status-" + name).textContent = value; };
const message = (text) => status("message", text);

function applyMaterialChoice(material, key, value) {
  if (key === "shape" && value !== material.shape) material.shadow = "auto";
  material[key] = value;
  return material;
}

function decalFrame(part) {
  if (part.kind === "panel") return panelBounds(part);
  const half = Math.max(...part.profile.map(station => station.width)) / 2;
  return { minX: -half, maxX: half, minY: part.profile[0].y, maxY: part.profile.at(-1).y };
}

function insideRange(value, min, max) {
  const inset = Math.min(.005, (max - min) / 4);
  return clamp(value, min + inset, max - inset);
}

function decalXAtHeight(part, x, y) {
  if (part.kind !== "panel") {
    const half = profileWidth(part.profile, y) / 2;
    return insideRange(x, -half, half);
  }

  // A concave panel can have several separate spans at this height.
  const crossings = [];
  let a = part.vertices.at(-1);
  for (const b of part.vertices) {
    if ((a.y > y) !== (b.y > y)) crossings.push(a.x + (y - a.y) * (b.x - a.x) / (b.y - a.y));
    a = b;
  }
  crossings.sort((first, second) => first - second);
  let closest = x, distance = Infinity;
  for (let index = 0; index + 1 < crossings.length; index += 2) {
    const next = insideRange(x, crossings[index], crossings[index + 1]);
    if (Math.abs(next - x) < distance) {
      closest = next;
      distance = Math.abs(next - x);
    }
  }
  return closest;
}

function createMaterialPickers(catalog, renderer, { preview, commit }) {
  let material, open, ready;
  const sampleWidth = 2.4, sampleHeight = 1.24;
  const sample = { profile: [{ y: 0, width: sampleWidth }, { y: sampleHeight, width: sampleWidth }], decals: [] };
  const pickers = Object.entries(sources).map(([kind, key]) => {
    const id = "material-" + kind;
    const trigger = $(id), list = $(id + "-options");
    const items = catalog[key].map(({ id, label }) => [id, label || id]);
    if (kind === "shadow") items.unshift(["auto", "跟随形状（官方）"], ["none", "无阴影"]);
    const rows = items.map(([value, label], index) => {
      const row = document.createElement("div");
      row.id = id + "-option-" + index;
      row.className = "material-option";
      row.dataset.value = value;
      row.setAttribute("role", "option");
      row.setAttribute("aria-selected", "false");
      const thumb = document.createElement("canvas"), name = document.createElement("span");
      thumb.className = "material-thumb";
      thumb.width = 128;
      thumb.height = 64;
      thumb.setAttribute("aria-hidden", "true");
      name.textContent = label;
      row.append(thumb, name);
      return { value, label, row, thumb };
    });
    list.replaceChildren(...rows.map(({ row }) => row));
    return { kind, trigger, list, rows, value: $(id + "-value"), thumb: trigger.querySelector("canvas"), index: -1 };
  });

  function renderThumb(canvas, appearance) {
    const { width, height } = canvas;
    const context = canvas.getContext("2d");
    context.clearRect(0, 0, width, height);
    if (!ready || !appearance) return;
    const scale = Math.min((width - 10) / sampleWidth, (height - 8) / sampleHeight);
    renderer.draw(context, { ...sample, material: appearance }, {
      originX: width / 2, originY: (height + sampleHeight * scale) / 2, scale, rasterDensity: scale,
    });
  }

  function position(picker) {
    const { trigger, list } = picker;
    const anchor = trigger.getBoundingClientRect();
    const viewportWidth = document.documentElement.clientWidth;
    const viewportHeight = document.documentElement.clientHeight;
    const inspector = trigger.closest(".inspector").getBoundingClientRect();
    if (anchor.bottom <= Math.max(0, inspector.top) || anchor.top >= Math.min(viewportHeight, inspector.bottom)) {
      close();
      return;
    }
    const gap = 5, margin = 8;
    const width = Math.min(Math.max(anchor.width, 224), viewportWidth - 2 * margin);
    const below = viewportHeight - margin - anchor.bottom - gap;
    const above = anchor.top - gap - margin;
    const desired = Math.min(352, list.scrollHeight + 2);
    const useAbove = below < desired && above > below;
    const limit = Math.max(1, Math.min(desired, useAbove ? above : below));
    list.style.width = width + "px";
    list.style.left = clamp(anchor.right - width, margin, viewportWidth - width - margin) + "px";
    list.style.maxHeight = limit + "px";
    list.style.top = (useAbove ? anchor.top - gap - list.offsetHeight : anchor.bottom + gap) + "px";
  }

  function highlight(picker, index, keyboard = false) {
    if (index === picker.index) return;
    picker.rows[picker.index]?.row.classList.remove("is-previewed");
    picker.index = index;
    const item = picker.rows[index];
    if (item) {
      item.row.classList.add("is-previewed");
      picker.trigger.setAttribute("aria-activedescendant", item.row.id);
      if (keyboard) reveal(picker, item.row);
    } else picker.trigger.removeAttribute("aria-activedescendant");
    preview(picker.kind, item?.value);
  }

  function reveal(picker, row) {
    if (!row) return;
    const list = picker.list;
    const delta = row.getBoundingClientRect().top - list.getBoundingClientRect().top - list.clientTop;
    if (delta < 0) list.scrollTop += delta;
    else if (delta + row.offsetHeight > list.clientHeight) list.scrollTop += delta + row.offsetHeight - list.clientHeight;
  }

  function selectedIndex(picker) {
    return picker.rows.findIndex((item) => item.value === material?.[picker.kind]);
  }

  function drawRows(picker) {
    if (!ready || !material) return;
    const key = JSON.stringify(material);
    if (key === picker.appearanceKey) return;
    picker.appearanceKey = key;
    for (const { value, thumb } of picker.rows) renderThumb(thumb, applyMaterialChoice({ ...material }, picker.kind, value));
  }

  function close() {
    if (!open) return;
    const picker = open;
    open = null;
    highlight(picker, -1);
    picker.trigger.setAttribute("aria-expanded", "false");
    picker.list.hidePopover();
  }

  function show(picker) {
    if (!material || open === picker) return;
    close();
    open = picker;
    picker.list.showPopover();
    picker.trigger.setAttribute("aria-expanded", "true");
    position(picker);
    if (open !== picker) return;
    reveal(picker, picker.rows[selectedIndex(picker)]?.row);
    drawRows(picker);
  }

  function choose(picker, index) {
    const value = picker.rows[index]?.value;
    close();
    picker.trigger.focus({ preventScroll: true });
    if (value !== undefined && value !== material?.[picker.kind]) commit(picker.kind, value);
  }

  for (const picker of pickers) {
    const { trigger, list, rows } = picker;
    trigger.addEventListener("click", () => open === picker ? close() : show(picker));
    trigger.addEventListener("keydown", (event) => {
      const key = event.key;
      if (key === "Tab" && open === picker) return close();
      if (event.ctrlKey || event.metaKey) return;
      if (!["ArrowDown", "ArrowUp", "Home", "End", "Enter", " ", "Escape"].includes(key)) return;
      if (key === "Escape" && open !== picker) return;
      event.preventDefault();
      event.stopPropagation();
      if (key === "Escape") return close();
      const wasOpen = open === picker;
      if (!wasOpen) show(picker);
      if (open !== picker) return;
      if (key === "Enter" || key === " ") {
        if (wasOpen) choose(picker, picker.index);
      } else {
        const at = picker.index >= 0 ? picker.index : Math.max(0, selectedIndex(picker));
        const index = key === "Home" ? 0 : key === "End" ? rows.length - 1 : at + (key === "ArrowDown" ? 1 : -1);
        highlight(picker, clamp(index, 0, rows.length - 1), true);
      }
    });
    const indexAt = (target) => rows.findIndex(({ row }) => row === target.closest(".material-option"));
    list.addEventListener("pointermove", (event) => highlight(picker, indexAt(event.target)));
    list.addEventListener("pointerleave", () => highlight(picker, -1));
    list.addEventListener("pointerdown", (event) => {
      if (event.pointerType === "mouse" && indexAt(event.target) >= 0) event.preventDefault();
    });
    list.addEventListener("click", (event) => {
      const index = indexAt(event.target);
      if (index >= 0) choose(picker, index);
    });
  }
  document.addEventListener("pointerdown", (event) => {
    if (open && !open.list.contains(event.target) && !open.trigger.contains(event.target)) close();
  });
  document.addEventListener("focusin", (event) => {
    if (open && !open.list.contains(event.target) && !open.trigger.contains(event.target)) close();
  });
  document.addEventListener("scroll", (event) => {
    if (open && event.target !== open.list) position(open);
  }, { capture: true, passive: true });
  window.addEventListener("resize", () => { if (open) position(open); });
  window.addEventListener("blur", close);

  let shown;
  function sync(next) {
    material = next;
    const key = JSON.stringify([ready, material]);
    if (key === shown) return;
    shown = key;
    for (const picker of pickers) {
      const value = material?.[picker.kind];
      picker.trigger.disabled = !material;
      picker.value.textContent = picker.rows.find((row) => row.value === value)?.label ?? "—";
      for (const item of picker.rows) item.row.setAttribute("aria-selected", String(item.value === value));
      renderThumb(picker.thumb, material);
    }
    if (open) drawRows(open);
  }

  renderer.ready.then(() => { ready = true; sync(material); }, () => {});
  return { close, sync };
}

function readImageData(blob) {
  return new Promise((resolve, reject) => {
    const reader = new FileReader();
    reader.onload = () => resolve(reader.result);
    reader.onerror = () => reject(new Error("无法读取图片"));
    reader.readAsDataURL(blob);
  });
}

async function prepareImage(file, reference = false) {
  const type = /\.png$/i.test(file.name) ? "image/png" : /\.jpe?g$/i.test(file.name) ? "image/jpeg"
    : /\.webp$/i.test(file.name) ? "image/webp" : file.type;
  if (!["image/png", "image/jpeg", "image/webp"].includes(type)) throw new Error("请选择 PNG、JPEG 或 WebP 图片");
  if (file.size > 25 * 1024 * 1024) throw new Error("图片文件超过 25 MiB");
  const byteLimit = reference ? MAX_REFERENCE_BYTES : MAX_IMAGE_BYTES;
  const maxEdge = reference ? 2560 : 2048;
  const bitmap = await createImageBitmap(file);
  try {
    const { width, height } = bitmap;
    if (file.size <= byteLimit && Math.max(width, height) <= maxEdge) {
      const src = await readImageData(file.slice(0, file.size, type));
      return { src: validateImageSource(src, byteLimit), width, height, resized: false };
    }
    const picture = document.createElement("canvas");
    const context = picture.getContext("2d");
    const format = reference ? type : "image/png";
    for (let edge = reference ? maxEdge : 1536; edge > 32; edge = Math.floor(edge * .7)) {
      const scale = Math.min(1, edge / Math.max(width, height));
      picture.width = Math.max(1, Math.round(width * scale));
      picture.height = Math.max(1, Math.round(height * scale));
      context.drawImage(bitmap, 0, 0, picture.width, picture.height);
      const blob = await new Promise((resolve) => picture.toBlob(resolve, format, .88));
      if (blob && blob.size <= byteLimit) {
        return { src: validateImageSource(await readImageData(blob), byteLimit), width, height,
          resized: picture.width !== width || picture.height !== height };
      }
    }
    throw new Error("无法处理这张图片");
  } finally {
    bitmap.close();
  }
}

async function decodeReference(src) {
  const image = new Image();
  image.src = src;
  try {
    await image.decode();
    return image;
  } catch {
    throw new Error("无法读取底图图像");
  }
}

async function boot() {
  const result = await fetch("./catalog.json");
  if (!result.ok) throw new Error("未找到官方贴图目录");
  const catalog = await result.json();
  let viewport, solarEditor, sequenceEditor, assemblyList;
  const renderer = createRenderer(catalog, { onInvalidate: () => viewport?.redraw() });
  const history = makeHistory(catalog, message);
  const doc = () => history.project;
  const options = { tool: "select", grid: true, snap: true, collisions: false, partsOpacity: 1, step: Number($("grid-step").value),
    symmetryGuide: Boolean(doc().symmetry || doc().parts.some((part) => part.mirror) || doc().groups?.some((group) => group.mirror)) };
  let activeId = doc().parts[0]?.id;
  let selection = initialSelection(), multiIds = [], multiAssemblyIds = [];
  let assemblyMultiMode = false;
  let componentDropId, hingePlacement, sequencePicking, panelSelection;
  let activationPlacement, edgePlacement, snapPlacement, pickedAttachment, parachutePlacement, gimbalPlacement, pickedGimbal;
  let flamePreview = false, gimbalPreview = 0, exportingGamePack = false;
  let intensityBefore, materialHover, pipeBendBefore;
  let imageTarget;
  let recentPaste;
  let referencePanelOpen = Boolean(doc().reference);
  let referenceAsset, referenceOpacityBefore, referenceRequest;
  const materialPickers = createMaterialPickers(catalog, renderer, {
    preview: previewMaterial,
    commit: (key, value) => change(() => applyMaterialChoice(activeMaterial(), key, value)),
  });
  const modulesPanel = createGameModulePanel({
    addModule(kind) {
      const component = activeComponent();
      if (!component || Object.hasOwn(component.gameModules ?? {}, kind)) return;
      change(() => { (component.gameModules ??= {})[kind] = normalizeGameModule(kind); }, "已添加零件功能");
    },
    removeModule(kind) {
      const component = activeComponent();
      if (!component?.gameModules?.[kind]) return;
      change(() => {
        delete component.gameModules[kind];
        if (!Object.keys(component.gameModules).length) delete component.gameModules;
      }, "已移除零件功能");
    },
    updateModule(kind, patch) {
      const component = activeComponent(), module = component?.gameModules?.[kind];
      if (!module) return;
      try {
        const value = normalizeGameModule(kind, { ...module, ...patch });
        change(() => { component.gameModules[kind] = value; });
      } catch (error) {
        refresh();
        message(error.message);
      }
    },
    startActivation,
    startDockingPlacement,
    clearDockingFace,
    startParachutePlacement,
    clearParachutePosition,
    startGimbalPlacement,
    selectGimbalPoint,
    removeGimbalPoint,
    commitGimbalMembers,
    cancelGimbalMembers() { viewport.cancel(); },
    clearGimbalMembers,
    toggleFlamePreview() {
      flamePreview = !flamePreview;
      refresh();
    },
    setGimbalPreview(value) {
      if (!Number.isFinite(value)) return;
      gimbalPreview = clamp(value, -1, 1);
      viewport.redraw();
    },
    clearActivation(kind) {
      const module = activeComponent()?.gameModules?.[kind];
      if (!module?.activation) return;
      activationPlacement = undefined;
      change(() => { delete module.activation; }, "已清除自定义激活区");
    },
    onSelectionChange(kind) {
      if (activationPlacement && activationPlacement.kind !== kind) {
        cancelActivation();
        refresh();
      }
      if (gimbalPlacement && kind !== "engine") {
        cancelGimbalPlacement();
        refresh();
      }
      if (edgePlacement?.tool === "docking" && kind !== "docking") {
        cancelEdgePlacement();
        refresh();
      }
      if (parachutePlacement && kind !== "parachute") {
        cancelParachutePlacement();
        refresh();
      }
      viewport?.redraw();
    },
    exportPack: exportGamePack,
  });
  const attachmentPanel = createAttachmentPanel({
    startSnapPlacement,
    startEdgePlacement: () => beginEdgePlacement("attachment-edge"),
    selectAttachment,
    removeAttachment,
  });

  function activePart() {
    if (activeComponent()) return;
    return doc().parts.find((p) => p.id === activeId) ?? doc().parts[0];
  }

  function componentForPart(id) {
    return doc().components?.find((component) => component.memberIds.includes(id));
  }

  function activeComponent() {
    if (selection?.kind === "component") return doc().components?.find((component) => component.id === selection.id);
  }

  function currentComponent() {
    if (!multiAssemblyIds.length) return activeComponent() ?? componentForPart(activeId);
  }

  function gameModuleTarget() {
    if (selection?.kind === "multiple" && !canGroupMembers(multiIds)) return;
    return currentComponent();
  }

  function revealComponentPanel(panel) {
    const component = gameModuleTarget();
    if (!component) return;
    if (sequencePicking || hingePlacement?.sequence) sequenceEditor.cancelCapture();
    viewport.cancel();
    selectComponent(component);
    refresh();
    panel.reveal();
  }

  function groupForPart(id) {
    return doc().groups?.find((group) => group.memberIds.includes(id));
  }

  function initialSelection() {
    const group = groupForPart(activeId);
    const component = doc().components?.[0];
    if (group) return { kind: "group", id: group.id };
    if (activeId) return { kind: "part", id: activeId };
    return component ? { kind: "component", id: component.id } : null;
  }

  function activeGroup() {
    if (selection?.kind === "group") return doc().groups?.find((group) => group.id === selection.id);
  }

  function selected() {
    if (selection?.kind === "group") return activeGroup();
    if (selection?.kind === "component") return activeComponent();
    const part = activePart();
    if (!selection || !part || selection.kind === "multiple") return null;
    if (selection.kind === "part") return part.id === selection.id ? part : null;
    return (selection.kind === "station" ? part.profile : part.decals).find((p) => p.id === selection.id);
  }

  function activatePart(id) {
    if ((id === activeId && !activeComponent() && !multiAssemblyIds.length) ||
        !doc().parts.some(part => part.id === id)) return;
    activeId = id;
    multiIds = [];
    multiAssemblyIds = [];
    panelSelection = undefined;
    selection = { kind: "part", id };
  }

  function setSelection(kind, id) {
    multiIds = [];
    multiAssemblyIds = [];
    panelSelection = undefined;
    if (kind === "part" && id) activeId = id;
    if (kind === "group") {
      const group = doc().groups?.find((candidate) => candidate.id === id);
      if (group && !group.memberIds.includes(activeId)) activeId = group.memberIds[0];
    }
    if (kind === "component") {
      activeId = doc().components?.find((component) => component.id === id)?.memberIds[0];
    }
    selection = id ? { kind, id } : null;
  }

  function select(kind, id) {
    if (placementTool()) viewport.cancel();
    setSelection(kind, id);
    if (kind === "part" || kind === "group" || kind === "component") acceptSequenceSelection();
    refresh();
  }

  function selectedPartIds() {
    if (multiAssemblyIds.length) {
      return selectedComponentRoots(doc(), multiAssemblyIds)
        .flatMap(component => componentSubtree(doc(), component).flatMap(item => item.memberIds));
    }
    if (selection?.kind === "multiple") return multiIds;
    if (selection?.kind === "group") return activeGroup()?.memberIds ?? [];
    if (selection?.kind === "component") return activeComponent()?.memberIds ?? [];
    return selected() ? [activeId] : [];
  }

  function applySelection(ids) {
    multiAssemblyIds = [];
    panelSelection = undefined;
    const members = new Set(ids);
    const groups = doc().groups ?? [];
    for (const group of groups) {
      if (group.memberIds.some((id) => members.has(id))) group.memberIds.forEach((id) => members.add(id));
    }
    const ordered = doc().parts.filter((part) => members.has(part.id)).map((part) => part.id);
    const group = groups.find((candidate) => candidate.memberIds.length === ordered.length &&
      candidate.memberIds.every((id) => members.has(id)));
    if (group) setSelection("group", group.id);
    else if (ordered.length <= 1) setSelection("part", ordered[0]);
    else {
      activeId = ordered[0];
      multiIds = ordered;
      selection = { kind: "multiple" };
    }
  }

  function selectParts(ids, additive = false) {
    applySelection(additive ? [...selectedPartIds(), ...ids] : ids);
    acceptSequenceSelection();
    refresh();
  }

  function togglePartSelection(id) {
    if (hingePlacement) viewport.cancel();
    const ids = groupForPart(id)?.memberIds ?? [id];
    const fromAssemblies = activeComponent() || multiAssemblyIds.length;
    const picked = new Set(fromAssemblies ? [] : selectedPartIds());
    if (picked.has(id)) ids.forEach(member => picked.delete(member));
    else ids.forEach(member => picked.add(member));
    options.tool = "select";
    viewport.clearMeasure();
    selectParts([...picked]);
  }

  function applyAssemblySelection(ids) {
    const unique = new Set(ids);
    const picked = (doc().components ?? []).filter(component => unique.has(component.id));
    if (picked.length < 2) {
      setSelection(picked.length ? "component" : "part", picked[0]?.id);
      return;
    }
    multiAssemblyIds = picked.map(component => component.id);
    multiIds = [];
    panelSelection = undefined;
    activeId = picked.find(component => component.memberIds.length)?.memberIds[0];
    selection = { kind: "multiple" };
  }

  function selectAssemblyRow(id, { additive, range, rangeIds } = {}) {
    viewport.cancel();
    options.tool = "select";
    if (sequencePicking || (!additive && !range)) {
      select("component", id);
      return;
    }
    const previous = multiAssemblyIds.length ? multiAssemblyIds : activeComponent() ? [activeComponent().id] : [];
    const next = new Set(additive || !range ? previous : []);
    if (range && rangeIds?.length) {
      for (const member of rangeIds) next.add(member);
    } else if (next.has(id)) next.delete(id);
    else next.add(id);
    applyAssemblySelection(next);
    refresh();
  }

  function partsForIds(ids) {
    const members = new Set(ids);
    return doc().parts.filter((part) => members.has(part.id));
  }

  function componentProject(project, component, components = component ? [component] : []) {
    const assigned = component ? null : new Set((project.components ?? []).flatMap(item => item.memberIds));
    const members = new Set(component ? components.flatMap(item => item.memberIds)
      : project.parts.filter(part => !assigned.has(part.id)).map(part => part.id));
    const groups = (project.groups ?? []).filter(group => members.has(group.memberIds[0]));
    const ids = new Set(components.map(item => item.id));
    const included = components.map(item => {
      if (!item.parentId || ids.has(item.parentId)) return item;
      const { parentId, ...root } = item;
      return root;
    });
    return {
      version: project.version, name: component?.name ?? project.name,
      parts: project.parts.filter(part => members.has(part.id)),
      ...(included.length ? { components: included } : {}),
      ...(groups.length ? { groups } : {}),
      ...(project.customLayerOrder ? { customLayerOrder: true } : {}),
      ...(project.decalsOnTop === false ? { decalsOnTop: false } : {}),
      ...(project.symmetry ? { symmetry: project.symmetry } : {}),
    };
  }

  function scopedAnimation(project, components) {
    if (!project.animation?.tracks.length) return;
    const ids = new Set(components.map(({ id }) => id));
    const tracks = project.animation.tracks.filter(track => ids.has(track.componentId));
    if (!tracks.length) return;
    const trackIds = new Set(tracks.map(track => track.componentId));
    const { sequence, ...animation } = project.animation;
    return {
      ...animation,
      tracks: tracks.map(track => track.parentId && !trackIds.has(track.parentId)
        ? { ...track, parentId: null } : track),
      ...(sequence ? { sequence: { steps: sequence.steps.filter(step => trackIds.has(step.componentId)) } } : {}),
    };
  }

  function solarComponentFamily(project, root) {
    const subtree = componentSubtree(project, root);
    const owners = animatedComponentOwners(project);
    const inSubtree = new Set(subtree.map(({ id }) => id));
    return subtree.filter(component => component.id === root.id || inSubtree.has(owners.get(component.id)));
  }

  function trackArtwork(subject, component, track) {
    const instances = partInstances(subject);
    const mirrored = new Map(), groupByPart = new Map();
    for (const part of instances) {
      if (!part.reflected) continue;
      const rotation = ((part.mirrorAngle % 180) + 180) % 180;
      const normal = rotation * Math.PI / 180;
      const cos = Math.cos(normal), sin = Math.sin(normal);
      const sign = Math.cos((rotation - part.mirrorAngle) * Math.PI / 180) < 0 ? -1 : 1;
      const distance = sign * part.mirrorDistance;
      const key = rotation.toFixed(8) + "/" + Math.round(distance * 1e8);
      let group = mirrored.get(key);
      if (!group) {
        group = { axis: { cos, sin, distance, rotation }, reflected: [], parts: [] };
        mirrored.set(key, group);
      }
      group.reflected.push(part);
      groupByPart.set(part.id, group);
    }
    if (!mirrored.size) return [{ subject, hinge: track, name: component.name }];

    const sideOf = ({ x, y }, axis) => {
      const offset = x * axis.cos + y * axis.sin - axis.distance;
      return Math.abs(offset) < 1e-6 ? 0 : Math.sign(offset);
    };
    const groups = [...mirrored.values()];
    for (const group of groups) {
      const sides = new Set(group.reflected.map(part => sideOf(part, group.axis)));
      sides.delete(0);
      group.side = sides.size === 1 ? [...sides][0] : 0;
      group.swap = group.side !== 0 && sideOf(track, group.axis) === group.side;
    }

    const unique = groups.length === 1 && groups[0].side ? groups[0] : null;
    const authored = [];
    for (const part of instances) {
      const group = groupByPart.get(part.id);
      if (group) {
        (Boolean(part.reflected) !== group.swap ? group.parts : authored).push(part);
      } else if (unique && sideOf(part, unique.axis) &&
          (sideOf(part, unique.axis) === unique.side) !== unique.swap) {
        unique.parts.push(part);
      } else {
        authored.push(part);
      }
    }

    // Use resolved instances so a sprite never regenerates a second copy of its mirror.
    const sprite = parts => ({
      parts: parts.map(part => part.mirror ? { ...part, mirror: false } : part),
      customLayerOrder: true,
      ...(subject.decalsOnTop === false ? { decalsOnTop: false } : {}),
    });
    return [
      { subject: sprite(authored), hinge: track, name: component.name },
      ...groups.map(({ axis, parts }, index) => ({
        subject: sprite(parts),
        hinge: mirrorHingeTrack(track, axis),
        name: component.name + (groups.length === 1 ? "（镜像）" : "（镜像 " + (index + 1) + "）"),
        mirrorAxis: axis,
      })),
    ];
  }

  async function renderSolarAssets(project, density = 64, includeBody = true, includeHinges = false, gimbalPoints) {
    const motions = project.animation?.tracks ?? [];
    const components = project.components ?? [];
    const byId = new Map(components.map(component => [component.id, component]));
    const owners = animatedComponentOwners(project);
    const followers = new Map(motions.map(track => [track.componentId, []]));
    for (const component of components) followers.get(owners.get(component.id))?.push(component);
    const dynamicParts = new Set(components.filter(component => owners.has(component.id))
      .flatMap(component => component.memberIds));
    const staticParts = project.parts.filter((part) => !dynamicParts.has(part.id));
    const body = {
      ...project, parts: staticParts,
      components: components.filter(component => !owners.has(component.id)),
      groups: (project.groups ?? []).filter((group) => !dynamicParts.has(group.memberIds[0])),
    };

    let usedPixels = 0;
    async function draw(subject, hinge, includeHinge = false) {
      let b = renderer.bounds(subject);
      if (!b) return null;
      const angle = hinge ? trackSpriteRotation(hinge) * Math.PI / 180 : 0;
      if (angle) {
        const c = Math.cos(angle), s = Math.sin(angle);
        const corners = [b.minX, b.maxX].flatMap(x => [b.minY, b.maxY].map(y => [
          hinge.x + (x - hinge.x) * c - (y - hinge.y) * s,
          hinge.y + (x - hinge.x) * s + (y - hinge.y) * c,
        ]));
        const xs = corners.map(point => point[0]), ys = corners.map(point => point[1]);
        b = { minX: Math.min(...xs), minY: Math.min(...ys), maxX: Math.max(...xs), maxY: Math.max(...ys) };
      }
      const pivot = includeHinge ? hinge : undefined;
      const left = Math.floor(Math.min(b.minX, pivot?.x ?? b.minX) * density) - 1;
      const bottom = Math.floor(Math.min(b.minY, pivot?.y ?? b.minY) * density) - 1;
      const right = Math.ceil(Math.max(b.maxX, pivot?.x ?? b.maxX) * density) + 1;
      const top = Math.ceil(Math.max(b.maxY, pivot?.y ?? b.maxY) * density) + 1;
      const width = right - left, height = top - bottom;
      usedPixels += width * height;
      if (width > EXPORT_LIMIT.dimension || height > EXPORT_LIMIT.dimension ||
          width * height > EXPORT_LIMIT.pixels || usedPixels > 16_000_000) {
        throw new Error("零件贴图过大，请缩小设计或降低 PNG 导出密度");
      }
      await renderer.readyFor(subject);
      const canvas = document.createElement("canvas");
      canvas.width = width;
      canvas.height = height;
      const context = canvas.getContext("2d");
      if (angle) {
        // SFS scales sprite-local X. The pre-rotated sprite uses it as the fold normal.
        const x = hinge.x * density - left, y = top - hinge.y * density;
        context.translate(x, y);
        context.rotate(-angle);
        context.translate(-x, -y);
      }
      renderer.draw(context, subject, {
        originX: -left, originY: top, scale: density, rasterDensity: density, export: true,
      });
      return { canvas, bounds: {
        minX: left / density, minY: bottom / density, maxX: right / density, maxY: top / density,
      } };
    }

    const artworkOwners = gimbalArtworkOwners(gimbalPoints);
    const gimbalLayers = [];
    let staticArt = null;
    if (includeBody && artworkOwners.size) {
      const ordered = partInstances(body);
      const included = new Set(ordered.map(gimbalInstanceKey));
      if ([...artworkOwners.keys()].some(key => !included.has(key))) {
        throw new Error("同一图形无法同时绑定喷口偏转和太阳翼铰链");
      }
      const runs = [];
      for (const part of ordered) {
        const pointIndex = artworkOwners.get(gimbalInstanceKey(part)) ?? null;
        if (runs.at(-1)?.pointIndex !== pointIndex) runs.push({ pointIndex, parts: [] });
        runs.at(-1).parts.push(part);
      }
      for (const { pointIndex, parts } of runs) {
        const art = await draw({ ...body, parts, resolvedInstances: true });
        if (art) gimbalLayers.push({ pointIndex, ...art });
      }
    } else if (includeBody) {
      staticArt = await draw(body);
    }
    const tracks = [];
    for (const track of motions) {
      const component = byId.get(track.componentId);
      const members = component && componentProject(project, component, followers.get(component.id));
      if (!members?.parts.length) throw new Error("每块活动翼板至少需要一个油箱");
      for (const { subject, hinge, name, mirrorAxis } of trackArtwork(members, component, track)) {
        const image = await draw(subject, hinge, includeHinges);
        if (image) tracks.push({ ...image, componentId: component.id, name, hinge, mirrorAxis });
      }
    }
    return { body: staticArt, tracks, gimbalLayers };
  }

  async function packArtwork(project, animation, pixelsPerMeter, includeBody, gimbalPoints) {
    const art = await renderSolarAssets(project, pixelsPerMeter, includeBody, true, gimbalPoints);
    const record = ({ canvas, bounds }) => ({ image: canvas.toDataURL("image/png"), bounds });
    const poses = animation && bakeAnimation(animation);
    const authoredTracks = new Map(animation?.tracks.map(track => [track.componentId, track]));
    return {
      body: art.body && record(art.body),
      ...(art.gimbalLayers.length ? { gimbalArtworkLayers: art.gimbalLayers.map(layer =>
        ({ pointIndex: layer.pointIndex, ...record(layer) })) } : {}),
      tracks: art.tracks.map((item) => {
        const track = authoredTracks.get(item.componentId);
        const frames = poses.get(track.componentId);
        const { hinge, mirrorAxis } = item;
        return { ...record(item), name: item.name, hinge: { x: hinge.x, y: hinge.y },
          frames: mirrorAxis ? frames.map(frame => mirrorHingeFrame(frame, track, hinge, mirrorAxis)) : frames };
      }),
    };
  }

  async function exportSolarPack(current, { includeBody = false } = {}) {
    const project = structuredClone(current);
    const authored = effectiveAnimation(project, normalizeAnimation(project.animation, project.components ?? []));
    if (!sequenceSteps(authored).length) throw new Error("请先设置至少一个执行步骤");
    const animation = resolveSequence(authored);
    const pixelsPerMeter = Number($("export-density").value);
    return requestNativePack({
      format: "sfs-solar-animation-v1", name: project.name, duration: animation.duration, pixelsPerMeter,
      ...await packArtwork(project, animation, pixelsPerMeter, includeBody),
    });
  }

  async function exportGamePack() {
    const component = activeComponent();
    if (!component || exportingGamePack) return;
    exportingGamePack = true;
    try {
      viewport.cancel();
      const modules = component.gameModules ?? {};
      const family = modules.solar ? solarComponentFamily(doc(), component) : [component];
      const project = structuredClone(componentProject(doc(), component, family));
      if (!project.parts.length) throw new Error("请先为这个装配零件添加油箱");
      const pixelsPerMeter = Number($("export-density").value);
      const systems = {}, activation = {};
      for (const [kind, { activation: corners, ...parameters }] of Object.entries(modules)) {
        if (kind === "heatShield") systems[kind] = { heatTolerance: parameters.tolerance };
        else if (kind === "docking") {
          const face = resolveDockingFace(project, component);
          if (!face) throw new Error("请先为对接模块选择一条对接边");
          if (face.width < MIN_DOCKING_WIDTH - 1e-8) throw new Error("对接边至少需要 0.05 m");
          const { start, end, normal } = face;
          systems[kind] = { edge: { start, end, normal } };
        } else if (kind === "engine") {
          const { gimbalAngle, gimbalPoints, ...engine } = parameters;
          if (gimbalPoints?.length) {
            engine.gimbal = {
              maxAngle: gimbalAngle ?? DEFAULT_GIMBAL_ANGLE,
              points: gimbalPoints.map(point => {
                const pivot = toComponentWorld(component, point);
                const exit = point.exit && toComponentWorld(component, point.exit);
                return { ...pivot, ...(exit ? { exitX: exit.x, exitY: exit.y } : {}) };
              }),
            };
          }
          systems[kind] = engine;
        } else if (kind === "parachute") {
          const { position } = parameters;
          systems[kind] = position ? { position: toComponentWorld(component, position) } : {};
        } else if (kind !== "solar") systems[kind] = parameters;
        if (corners) activation[kind] = activationToWorld(component, corners);
      }
      let animation;
      if (modules.solar) {
        project.animation = scopedAnimation(doc(), family);
        const authored = effectiveAnimation(project, project.animation);
        if (!sequenceSteps(authored).length) throw new Error("请先设置太阳翼铰链和执行步骤");
        animation = resolveSequence(authored);
      }
      const attachments = component.attachments ? {
        snaps: component.attachments.snaps.map(point => toComponentWorld(component, point)),
        edges: resolveAttachmentEdges(project, component).filter(Boolean).map(({ start, end, normal }) => ({ start, end, normal })),
      } : undefined;
      const art = await packArtwork(project, animation, pixelsPerMeter, true, modules.engine?.gimbalPoints);
      const detail = await requestNativePack({
        format: "sfs-assembly-parts-v1", name: project.name, pixelsPerMeter,
        parts: [{ id: component.id, name: project.name, ...art, systems, activation,
          ...(attachments ? { attachments } : {}),
          ...(animation ? { duration: animation.duration } : {}) }],
      });
      if (detail) message(detail);
    } catch (error) {
      message("导出失败 · " + error.message);
    } finally {
      exportingGamePack = false;
      refresh();
    }
  }

  function requestNativePack(payload) {
    const native = window.chrome?.webview;
    if (!native) throw new Error("请用 Qt 桌面版导出 SFS 零件包");
    const id = createId();
    return new Promise((resolve, reject) => {
      const receive = ({ data }) => {
        if (data?.type !== "solar-pack-result" || data.id !== id) return;
        native.removeEventListener("message", receive);
        if (data.ok || data.canceled) resolve(data.canceled ? null : data.message);
        else reject(new Error(data.message || "SFS 打包失败"));
      };
      native.addEventListener("message", receive);
      try {
        native.postMessage({ type: "export-solar-pack", id, payload });
      } catch (error) {
        native.removeEventListener("message", receive);
        reject(error);
      }
    });
  }

  function componentFromParts(name, parts, source = doc()) {
    const bounds = renderer.bounds({ ...source, parts });
    return createComponent(name, parts.map((part) => part.id),
      bounds ? clamp((bounds.minX + bounds.maxX) / 2, -LIMIT, LIMIT) : 0,
      bounds ? clamp((bounds.minY + bounds.maxY) / 2, -LIMIT, LIMIT) : 0);
  }

  function keepProjectMirrorAxis(component, source) {
    component.symmetry = {
      axisX: tidy((source.symmetry?.axisX ?? 0) - component.x),
      rotation: -component.rotation,
    };
    return component;
  }

  function wrapExistingParts(project) {
    const assigned = new Set((project.components ?? []).flatMap((component) => component.memberIds));
    const loose = project.parts.filter((part) => !assigned.has(part.id));
    if (!loose.length) return;
    const component = componentFromParts(project.name, loose, project);
    (project.components ??= []).push(keepProjectMirrorAxis(component, project));
  }

  function selectComponent(component) {
    setSelection("component", component.id);
    options.tool = "select";
    viewport.clearMeasure();
  }

  function placeComponents(project, components, previousBounds, localBounds) {
    if (!previousBounds || !localBounds) return;
    const gap = options.snap ? options.step : .25;
    const above = previousBounds.maxY + gap - localBounds.minY;
    const snapped = options.snap ? Math.ceil((above - 1e-8) / gap) * gap : above;
    const below = previousBounds.minY - gap - localBounds.maxY;
    const ids = new Set(components.map(component => component.id));
    const roots = components.filter(component => !ids.has(component.parentId));
    const origins = roots.map(component => captureGroup(project, component));
    const positions = origins.flatMap(origin => [origin.y, ...origin.parts.map(part => part.y),
      ...[...(origin.groups ?? []), ...(origin.components ?? []), ...(origin.hinges ?? [])].map(item => item.y)]);
    const maxY = Math.max(...positions), minY = Math.min(...positions);
    const dy = clamp(maxY + snapped <= LIMIT ? snapped : below, -LIMIT - minY, LIMIT - maxY);
    roots.forEach((component, index) => {
      const origin = origins[index];
      moveGroup(project, component, origin, origin.x, origin.y + dy);
    });
  }

  function addComponent() {
    if (doc().parts.length >= MAX_PROJECT_PARTS) return message(`一个项目最多 ${MAX_PROJECT_PARTS} 个油箱`);
    viewport.cancel();
    const project = doc(), previous = renderer.bounds(project);
    const center = viewport.screenCenter();
    const x = currentComponent()?.x ?? (previous ? (previous.minX + previous.maxX) / 2 : center.x);
    let component, tank;
    change(() => {
      wrapExistingParts(project);
      const components = (project.components ??= []);
      let suffix = components.length + 1;
      while (components.some((item) => item.name === "零件 " + suffix)) suffix++;
      tank = createTank(catalog, { name: "油箱 1", x: clamp(x, -LIMIT, LIMIT),
        y: previous ? 0 : clamp(center.y, -LIMIT, LIMIT) });
      component = componentFromParts("零件 " + suffix, [tank]);
      project.parts.push(tank);
      components.push(component);
      placeComponents(project, [component], previous, renderer.bounds(tank));
      selectComponent(component);
    }, "已添加装配零件，点选油箱可编辑轮廓和贴花");
    fitIfPartsOutsideView([tank]);
  }

  async function importComponents(files) {
    try {
      const fragments = await Promise.all(files.map(async (file) => {
        const fragment = importProject(JSON.parse(await file.text()), catalog);
        if (!fragment.parts.length) throw new Error(file.name + " 没有油箱");
        await renderer.readyFor(fragment);
        return fragment;
      }));
      const count = fragments.reduce((total, fragment) => total + fragment.parts.length, 0);
      if (doc().parts.length + count > MAX_PROJECT_PARTS) {
        return message(`导入后会超过 ${MAX_PROJECT_PARTS} 个油箱的上限`);
      }
      viewport.cancel();
      const project = history.snapshot;
      const added = [];
      let withMirrors = false;
      wrapExistingParts(project);
      for (const fragment of fragments) {
        const previous = renderer.bounds(project);
        const cloned = clonePartClipboard(fragment);
        const copiesById = new Map(fragment.parts.map((part, index) => [part.id, cloned.parts[index]]));
        if (fragment.customLayerOrder && !project.customLayerOrder) {
          project.parts = baseLayerOrder(project.parts);
          project.customLayerOrder = true;
        }
        if (project.customLayerOrder) cloned.parts = baseLayerOrder(cloned.parts, fragment.customLayerOrder);
        const originalComponents = fragment.components ?? [];
        const componentIds = new Map(originalComponents.map(component => [component.id, createId()]));
        const components = originalComponents.map(({ memberIds, parentId, ...source }) => {
          const memberIdMap = new Map(memberIds.map(id => [id, copiesById.get(id).id]));
          const dockFace = source.gameModules?.docking?.face;
          const edges = source.attachments?.edges ?? [];
          for (const face of dockFace ? [dockFace, ...edges] : edges) {
            const original = fragment.parts.find(part => part.id === face.partId);
            const copy = copiesById.get(face.partId);
            const before = face.edge.kind === "panel" ? original.vertices : original.profile;
            const after = face.edge.kind === "panel" ? copy.vertices : copy.profile;
            for (const key of ["from", "to"]) {
              if (face.edge[key]) face.edge[key] = after[before.findIndex(item => item.id === face.edge[key])].id;
            }
            face.partId = copy.id;
          }
          const copiedIds = memberIds.map((id) => {
            copiesById.delete(id);
            return memberIdMap.get(id);
          });
          for (const point of source.gameModules?.engine?.gimbalPoints ?? []) {
            for (const key of GIMBAL_ARTWORK_FIELDS) {
              if (point[key]) point[key] = point[key].map(id => memberIdMap.get(id));
            }
          }
          return { ...source, id: componentIds.get(source.id), memberIds: copiedIds,
            ...(parentId ? { parentId: componentIds.get(parentId) } : {}) };
        });
        if (copiesById.size) {
          const loose = [...copiesById.values()];
          const component = componentFromParts(fragment.name, loose, { ...fragment, groups: cloned.groups });
          components.push(keepProjectMirrorAxis(component, fragment));
        }
        project.parts.push(...cloned.parts);
        if (cloned.groups?.length) (project.groups ??= []).push(...cloned.groups);
        (project.components ??= []).push(...components);
        if (fragment.animation?.tracks.length) {
          const original = project.animation;
          const remap = id => componentIds.get(id);
          const incoming = fragment.animation.tracks.map(track => ({
            ...track, componentId: remap(track.componentId), parentId: remap(track.parentId) ?? null,
          }));
          const steps = sequenceSteps(fragment.animation).map(step => ({
            ...step, id: createId(), componentId: remap(step.componentId),
          }));
          project.animation = normalizeAnimation({
            duration: original?.duration ?? fragment.animation.duration,
            tracks: [...(original?.tracks ?? []), ...incoming],
            sequence: { steps: [...sequenceSteps(original), ...steps] },
          }, project.components);
        }
        withMirrors ||= cloned.parts.some((part) => part.mirror) || cloned.groups?.some((group) => group.mirror);
        const importedScene = { ...project, parts: cloned.parts, components, groups: cloned.groups };
        placeComponents(project, components, previous, renderer.bounds(importedScene));
        added.push(...cloned.parts);
      }
      change(() => {
        history.replace(project);
        if (withMirrors) options.symmetryGuide = true;
        selectComponent(project.components.at(-1));
      }, "已导入 " + fragments.length + " 个装配零件");
      fitIfPartsOutsideView(added);
    } catch (err) {
      message("无法导入零件：" + err.message);
    }
  }

  async function removeComponent(id) {
    const current = doc();
    const candidate = current.components?.find(component => component.id === id);
    if (!candidate) return;
    const childCount = current.components.filter(component => component.parentId === candidate.id).length;
    if (!await assemblyList.confirmDelete(candidate, childCount) || doc() !== current) return;
    viewport.cancel();
    const project = history.snapshot;
    const component = project.components?.find(item => item.id === id);
    if (!component) return;
    const members = new Set(component.memberIds);
    project.parts = project.parts.filter(part => !members.has(part.id));
    const groups = (project.groups ?? []).filter(group => !members.has(group.memberIds[0]));
    if (groups.length) project.groups = groups;
    else delete project.groups;
    project.components = project.components.filter(item => item !== component);
    const children = project.components.filter(item => item.parentId === component.id);
    for (const child of children) delete child.parentId;
    removeComponentMotion(project, component.id);
    for (const child of children) setComponentParent(project, child.id, component.parentId ?? null);

    const next = project.components.find(item => item.id === component.parentId) ?? project.components[0];
    if (!next) delete project.components;
    const changeSelection = currentComponent()?.id === id || !selection;
    change(() => {
      history.replace(project);
      if (!changeSelection) return;
      if (next) selectComponent(next);
      else setSelection("part", project.parts[0]?.id);
    }, "已删除装配零件，可撤销");
  }

  function onCopy(event) {
    if (!event.clipboardData || event.target.closest?.("input, select, textarea, [contenteditable]") ||
        document.getSelection()?.isCollapsed === false) return;
    if (selection?.kind === "decal") {
      const part = canvasPart(), decal = selected();
      if (!part || !decal) return;
      const frame = decalFrame(part);
      const anchor = {
        x: clamp((decal.x - frame.minX) / (frame.maxX - frame.minX), 0, 1),
        y: clamp((decal.y - frame.minY) / (frame.maxY - frame.minY), 0, 1),
      };
      event.clipboardData.setData("text/plain", decalClipboardHeader + "\n" + JSON.stringify({ partId: part.id, anchor, decal }));
      event.preventDefault();
      recentPaste = undefined;
      message("已复制" + names[decal.type]);
      return;
    }
    const ids = selectedPartIds();
    if (!ids.length) return;
    const fragment = makePartClipboard(doc(), ids);
    event.clipboardData.setData("text/plain", partClipboardHeader + "\n" + JSON.stringify(fragment));
    event.preventDefault();
    recentPaste = undefined;
    message("已复制 " + ids.length + " 个零件");
  }

  async function pasteDecal(data) {
    const target = ["part", "station", "decal"].includes(selection?.kind) && selected() && canvasPart();
    if (!target) return message("请先选择目标零件");
    const current = doc();
    try {
      if (data.length > 2 * MAX_IMAGE_BYTES) throw new Error("贴花数据过大");
      const { partId, anchor, decal: raw } = JSON.parse(data) ?? {};
      if (typeof partId !== "string" || ![anchor?.x, anchor?.y].every(value => Number.isFinite(value) && value >= 0 && value <= 1)) {
        throw new Error("贴花位置无效");
      }
      const decal = importDecal(raw);
      if (decal.type === "line" && !decal.width && !decal.height) throw new Error("直线长度为零");
      if (decal.type === "image") await renderer.readyFor({ decals: [decal] });
      if (doc() !== current || !current.parts.includes(target)) return;
      viewport.cancel();
      const part = doc().parts.find(item => item.id === target.id);
      if (!part) return;
      if (part.decals.length >= 250) return message("每个油箱最多 250 个贴花");

      const frame = decalFrame(part);
      const width = frame.maxX - frame.minX, height = frame.maxY - frame.minY;
      const count = recentPaste?.data === data && recentPaste?.target === part.id ? recentPaste.count + 1 : 1;
      const samePart = partId === part.id;
      const offset = Math.min(options.snap ? options.step : .1, width / 4, height / 4) * (samePart ? count : count - 1);
      const x = (samePart ? decal.x : frame.minX + anchor.x * width) + offset;
      const y = (samePart ? decal.y : frame.minY + anchor.y * height) - offset;
      decal.y = tidy(insideRange(y, frame.minY, frame.maxY));
      decal.x = tidy(decalXAtHeight(part, x, decal.y));
      addDecal(decal, part, "已粘贴" + names[decal.type]);
      if (decal.type === "stroke") setTool("select", false);
      recentPaste = { data, target: part.id, count };
    } catch (error) {
      message("无法粘贴贴花：" + error.message);
    }
  }

  function pasteParts(data) {
    try {
      const fragment = importProject(JSON.parse(data), catalog);
      if (!fragment.parts.length) return message("剪贴板中没有可粘贴的零件");
      if (doc().parts.length + fragment.parts.length > MAX_PROJECT_PARTS) {
        return message(`粘贴后会超过 ${MAX_PROJECT_PARTS} 个油箱的上限`);
      }
      const count = recentPaste?.data === data ? recentPaste.count + 1 : 1;
      const step = options.snap ? options.step : .25;
      const pasted = clonePartClipboard(fragment, step * count, -step * count);
      viewport.cancel();
      change(() => {
        const project = doc();
        const component = currentComponent();
        if (fragment.customLayerOrder && !project.customLayerOrder) {
          project.parts = baseLayerOrder(project.parts);
          project.customLayerOrder = true;
        }
        project.parts.push(...pasted.parts);
        if (pasted.groups?.length) (project.groups ??= []).push(...pasted.groups);
        component?.memberIds.push(...pasted.parts.map((part) => part.id));
        applySelection(pasted.parts.map((part) => part.id));
      }, "已粘贴 " + pasted.parts.length + " 个零件");
      recentPaste = { data, count };
      setTool("select", false);
      fitIfPartsOutsideView(pasted.parts);
    } catch (error) {
      message("无法粘贴零件：" + error.message);
    }
  }

  function onPaste(event) {
    if (!event.clipboardData || event.target.closest?.("input, select, textarea, [contenteditable]")) return;
    const text = event.clipboardData.getData("text/plain");
    const firstLine = text.indexOf("\n");
    if (firstLine < 0) return;
    const header = text.slice(0, firstLine).trimEnd();
    if (header !== partClipboardHeader && header !== decalClipboardHeader) return;
    event.preventDefault();
    const data = text.slice(firstLine + 1);
    if (header === decalClipboardHeader) void pasteDecal(data);
    else pasteParts(data);
  }

  function groupSelection() {
    const memberIds = selectedPartIds();
    if (memberIds.length < 2 || activeGroup() || activeComponent() || multiAssemblyIds.length) return;
    if (!canGroupMembers(memberIds)) return message("请在同一个装配零件内编组");
    const members = partsForIds(memberIds);
    const selectedIds = new Set(memberIds);
    const bounds = renderer.bounds({ parts: members.map(({ mirror, ...source }) => source) });
    const groups = doc().groups ?? [];
    const absorbed = groups.filter((group) => group.memberIds.some((id) => selectedIds.has(id)));
    const retained = groups.filter((group) => !absorbed.includes(group));
    const inheritedMirrors = new Set(absorbed.filter((group) => group.mirror).flatMap((group) => group.memberIds));
    const mirrorsEveryMember = members.every((part) => part.mirror || inheritedMirrors.has(part.id));
    let index = 1;
    while (retained.some((group) => group.name === "组合 " + index)) index++;
    const group = { id: createId(), name: "组合 " + index, memberIds: [...memberIds], rotation: 0,
      x: tidy(clamp((bounds.maxX + bounds.minX) / 2, -LIMIT, LIMIT)),
      y: tidy(clamp((bounds.maxY + bounds.minY) / 2, -LIMIT, LIMIT)) };
    change(() => {
      if (mirrorsEveryMember) group.mirror = true;
      for (const part of members) {
        if (mirrorsEveryMember) delete part.mirror;
        else if (inheritedMirrors.has(part.id)) part.mirror = true;
      }
      doc().groups = [...retained, group];
      setSelection("group", group.id);
    }, "已将 " + memberIds.length + " 个油箱编组");
    setTool("select", false);
  }

  function canGroupMembers(ids) {
    const component = componentForPart(ids[0]);
    return ids.every((id) => componentForPart(id) === component);
  }

  function unwrapGroup(group) {
    if (group.mirror) for (const part of partsForIds(group.memberIds)) part.mirror = true;
    const remaining = doc().groups.filter((candidate) => candidate !== group);
    if (remaining.length) doc().groups = remaining;
    else delete doc().groups;
  }

  function ungroupSelection() {
    const group = activeGroup();
    if (!group) return;
    change(() => {
      unwrapGroup(group);
      applySelection(group.memberIds);
    }, "已解组，保留各油箱的位置与镜像");
  }

  function change(update, description) {
    const previous = history.snapshot;
    update();
    if (description) message(description);
    history.commit(previous);
    refresh();
  }

  function updateNumericPreview() {
    const item = selected();
    if (["part", "group", "component"].includes(selection?.kind) && item) {
      const kind = selection.kind;
      if (document.activeElement !== $(kind + "-name")) $(kind + "-name").value = item.name;
      for (const field of ["x", "y", "rotation"]) $(kind + "-" + field).value = item[field];
      if (kind === "part" && item.kind === "pipe") updatePipeControls(item);
      if (kind === "part" && item.kind === "panel") updatePanelCoordinates(item);
    } else if (selection?.kind === "station" && item) {
      $("station-y").value = item.y;
      $("station-width").value = item.width;
    } else if (selection?.kind === "decal" && item) {
      for (const [key, field] of Object.entries(numericFields)) $("decal-" + key).value = item[field] ?? "";
      if (item.color) $("decal-color").value = item.color;
      $("decal-width").min = $("decal-height").min = item.type === "line" ? -LIMIT : .005;
    }
    const tank = ["group", "multiple"].includes(selection?.kind) ? null : activePart();
    const component = activeComponent();
    const size = component ? renderer.bounds(componentProject(doc(), component)) : renderer.partBounds(tank);
    $("size-readout").textContent = size
      ? tidy(size.maxX - size.minX) + " × " + tidy(size.maxY - size.minY) + " m" : "";
    const collision = $("collision-readout");
    collision.hidden = !options.collisions || !size || Boolean(component);
    if (!collision.hidden) collision.textContent =
      "碰撞轮廓 " + $("size-readout").textContent + " · 面积 " + tidy(partArea(tank)) + " m²";
  }

  function selectedPanelItem(part = activePart()) {
    if (selection?.kind !== "part" || part?.kind !== "panel" ||
        panelSelection?.partId !== part.id) return;
    return part.vertices.find(vertex => vertex.id === panelSelection.id);
  }

  function selectPanelItem(partId, type, id) {
    const part = doc().parts.find(item => item.id === partId);
    if (part?.kind !== "panel" || !part.vertices.some(vertex => vertex.id === id)) return;
    setSelection("part", part.id);
    panelSelection = { partId, type, id };
    refresh();
  }

  function updatePanelCoordinates(panel) {
    const item = selectedPanelItem(panel);
    if (!item) return;
    if (panelSelection.type === "vertex") {
      $("panel-vertex-x").value = item.x;
      $("panel-vertex-y").value = item.y;
    } else $("panel-feather").value = item.feather;
  }

  function refreshPanelControls(part) {
    const panel = part?.kind === "panel" ? part : null;
    $("panel-settings").hidden = !panel;
    if (!panel) return;
    const select = $("panel-element");
    const signature = panel.vertices.map(vertex => vertex.id).join("|");
    if (select.dataset.partId !== panel.id || select.dataset.vertices !== signature) {
      select.dataset.partId = panel.id;
      select.dataset.vertices = signature;
      select.replaceChildren(new Option("选择顶点或边", ""));
      for (const [type, label] of [["vertex", "顶点"], ["edge", "边"]]) {
        const group = document.createElement("optgroup");
        group.label = label;
        panel.vertices.forEach((vertex, index) => {
          const option = new Option(label + " " + (index + 1), type + ":" + vertex.id);
          option.dataset.type = type;
          option.dataset.id = vertex.id;
          group.append(option);
        });
        select.append(group);
      }
    }
    const item = selectedPanelItem(panel);
    const type = item && panelSelection.type;
    select.value = item ? type + ":" + item.id : "";
    $("panel-edit-hint").hidden = Boolean(item);
    $("panel-vertex-fields").hidden = $("panel-vertex-remove").hidden = type !== "vertex";
    $("panel-edge-field").hidden = $("panel-edge-split").hidden = type !== "edge";
    $("panel-vertex-remove").disabled = panel.vertices.length <= 3;
    updatePanelCoordinates(panel);
  }

  function deletePanelVertex() {
    const panel = activePart(), vertex = selectedPanelItem(panel);
    if (!vertex || panelSelection.type !== "vertex") return;
    const before = history.snapshot;
    if (!removePanelVertex(panel, vertex.id)) return message("至少保留三个顶点，且轮廓不能相交");
    panelSelection = undefined;
    history.commit(before);
    message("已删除面片顶点");
    refresh();
  }

  function updatePipeControls(pipe) {
    const limit = pipeBendLimit(pipe);
    const value = pipeBend(pipe);
    for (const id of ["pipe-bend", "pipe-bend-range"]) {
      const input = $(id);
      input.min = -limit;
      input.max = limit;
      input.value = value;
    }
    $("pipe-straight").disabled = value === 0;
    const end = pipeEndCap(pipe);
    $("pipe-end").value = pipe.endCap ?? "flat";
    $("pipe-end-diameter-field").hidden = !end;
    if (end) {
      $("pipe-end-diameter").min = pipe.profile[0].width;
      $("pipe-end-diameter").value = tidy(end.radius * 2);
    }
  }

  function fitBendToProfile(tank) {
    if (tank.kind === "pipe") tank.bend = tidy(pipeBend(tank));
  }

  function renameComponent(component, value) {
    const name = value.trim().slice(0, 80);
    if (!component || !name || name === component.name) return false;
    change(() => { component.name = name; }, "已重命名装配零件");
    return true;
  }

  function renameCandidate() {
    if (selection?.kind === "multiple" && !canGroupMembers(selectedPartIds())) return;
    return currentComponent();
  }

  function componentRow(id) {
    return assemblyList.row(id);
  }

  function setComponentDrop(id) {
    if (componentDropId === id) return;
    componentRow(componentDropId)?.classList.remove("is-drop-target");
    componentDropId = id;
    componentRow(id)?.classList.add("is-drop-target");
  }

  function componentDropAt(x, y, ids) {
    const element = document.elementFromPoint(x, y);
    if (!element?.closest(".tree-sidebar")) {
      setComponentDrop();
      return null;
    }
    const row = element.closest("#component-list [data-component-row-id]");
    const target = doc().components?.find(component => component.id === row?.dataset.componentRowId);
    const members = new Set(target?.memberIds);
    const eligible = target && (multiAssemblyIds.length
      ? batchDestinations().some(component => component.id === target.id)
      : ids.some(partId => !members.has(partId)));
    const id = eligible ? target.id : null;
    setComponentDrop(id ?? undefined);
    return { id };
  }

  function transferPartsToComponent(ids, targetId) {
    if (multiAssemblyIds.length) return moveAssemblyBatch(targetId);
    const project = history.snapshot;
    const result = transferPartMembership(project, ids, targetId);
    if (!result) return false;
    try {
      effectiveAnimation(project);
    } catch (error) {
      message(error.message);
      refresh();
      return false;
    }
    change(() => {
      history.replace(project);
      applySelection(ids);
      options.tool = "select";
      viewport.clearMeasure();
      const animationNotice = result.removedTracks ? " · 已移除 " + result.removedTracks + " 条空动画轨道" : "";
      message("已将 " + result.movedIds.length + " 个油箱移至「" + result.target.name + "」" + animationNotice);
    });
    return true;
  }

  function refreshHingeControls() {
    const hasSelection = !multiAssemblyIds.length && Boolean(selectedPartIds().length);
    for (const type of ["rotate", "fold"]) {
      const button = $("hinge-" + type);
      button.disabled = !hasSelection;
      button.setAttribute("aria-pressed", String(hingePlacement?.type === type));
    }
    $("viewport").dataset.tool = placementTool() ?? options.tool;
  }

  function placementTool() {
    if (edgePlacement) return edgePlacement.tool;
    if (snapPlacement) return "attachment-snap";
    if (parachutePlacement) return "parachute";
    if (gimbalPlacement) return "gimbal";
    if (activationPlacement) return "activation";
    if (hingePlacement) return "hinge";
  }

  function startParachutePlacement() {
    const component = activeComponent();
    if (!component?.gameModules?.parachute) return;
    if (hiddenComponentIds(doc()).has(component.id)) return message("请先显示此装配零件");
    if (parachutePlacement) {
      viewport.cancel();
      return;
    }
    if (sequencePicking || hingePlacement?.sequence) sequenceEditor.cancelCapture();
    viewport.cancel();
    parachutePlacement = { componentId: component.id };
    message("在蓝图上点击降落伞安装点 · Alt 暂停吸附 · Esc 取消");
    scene.focus({ preventScroll: true });
    refresh();
  }

  function cancelParachutePlacement() {
    if (!parachutePlacement) return;
    parachutePlacement = undefined;
    message("已取消放置降落伞");
  }

  function placeParachute(placement, world) {
    const component = activeComponent(), module = component?.gameModules?.parachute;
    if (parachutePlacement !== placement || component?.id !== placement.componentId || !module) return;
    const position = toComponentLocal(component, world);
    const next = normalizeGameModule("parachute", { ...module, position });
    parachutePlacement = undefined;
    change(() => { component.gameModules.parachute = next; }, "已保存降落伞安装点");
  }

  function clearParachutePosition() {
    const module = activeComponent()?.gameModules?.parachute;
    if (!module?.position) return;
    if (parachutePlacement) viewport.cancel();
    change(() => { delete module.position; }, "降落伞使用零件顶部的默认位置");
  }

  function activeParachutePosition(component = activeComponent()) {
    const position = component?.gameModules?.parachute?.position;
    if (position) return toComponentWorld(component, position);
  }

  function showParachutePosition() {
    const component = activeComponent();
    if (!component || modulesPanel.selectedKind() !== "parachute" || hiddenComponentIds(doc()).has(component.id)) return;
    return activeParachutePosition(component);
  }

  function startDockingPlacement() {
    beginEdgePlacement("docking");
  }

  function beginEdgePlacement(tool) {
    const component = activeComponent();
    if (!component || (tool === "docking" && !component.gameModules?.docking)) return;
    if (hiddenComponentIds(doc()).has(component.id)) return message("请先显示此装配零件");
    if (!component.memberIds.length) return message("请先为装配零件添加油箱或面片");
    if (edgePlacement?.tool === tool) {
      viewport.cancel();
      return;
    }
    if (tool === "attachment-edge" && component.attachments?.edges.length >= MAX_ATTACHMENT_ITEMS) {
      return message("此装配零件的连接边已满");
    }
    if (sequencePicking || hingePlacement?.sequence) sequenceEditor.cancelCapture();
    viewport.cancel();
    edgePlacement = { tool, stage: "part", componentId: component.id, memberIds: new Set(component.memberIds) };
    message(tool === "docking" ? "在蓝图上点击对接口所属的零件 · Esc 取消" : "在蓝图上点击连接边所属的零件 · Esc 取消");
    scene.focus({ preventScroll: true });
    refresh();
  }

  function cancelEdgePlacement() {
    if (!edgePlacement) return;
    const { tool } = edgePlacement;
    edgePlacement = undefined;
    message(tool === "docking" ? "已取消选择对接边" : "已取消选择连接边");
  }

  function edgeTargetPart() {
    if (edgePlacement?.stage !== "edge") return;
    const { partId, reflected } = edgePlacement;
    return partInstances(visibleProject()).find(part => part.id === partId && Boolean(part.reflected) === reflected);
  }

  function selectEdgePart(placement, part) {
    if (edgePlacement !== placement || placement.stage !== "part") return;
    if (!part || !placement.memberIds.has(part.id)) return message("请点击当前装配零件里的图形");
    if (!dockingEdges(part).length) return message("请选择带有直边的零件");
    edgePlacement = { ...placement, stage: "edge", partId: part.id, reflected: Boolean(part.reflected) };
    message("沿零件轮廓移动鼠标，点击高亮的直边 · Esc 取消");
    refresh();
  }

  function placeContourEdge(placement, edge) {
    const component = activeComponent();
    if (edgePlacement !== placement || placement.stage !== "edge" || component?.id !== placement.componentId) return;
    if (!edge) return message("请点击选中零件上的高亮直边");
    if (edge.width < MIN_ATTACHMENT_EDGE_WIDTH - 1e-8) return message("请选择长度至少 0.05 m 的直边");
    const face = { partId: placement.partId, reflected: placement.reflected, edge: edge.edge };
    edgePlacement = undefined;
    if (placement.tool === "docking") {
      const next = normalizeGameModule("docking", { ...component.gameModules.docking, face });
      change(() => { component.gameModules.docking = next; }, "已保存对接边");
      return;
    }
    const properties = component.attachments ?? { snaps: [], edges: [] };
    const key = contourEdgeKey(face);
    const existing = properties.edges.findIndex(ref => contourEdgeKey(ref) === key);
    pickedAttachment = { componentId: component.id, type: "edge", index: existing < 0 ? properties.edges.length : existing };
    if (existing >= 0) {
      refresh();
      return message("这条边已设置为连接边");
    }
    change(() => { component.attachments = { ...properties, edges: [...properties.edges, face] }; }, "已添加连接边");
  }

  function clearDockingFace() {
    const module = activeComponent()?.gameModules?.docking;
    if (!module?.face) return;
    if (edgePlacement?.tool === "docking") viewport.cancel();
    change(() => { delete module.face; }, "已清除对接边");
  }

  function activeDockingFace() {
    const component = activeComponent();
    if (!component?.gameModules?.docking || modulesPanel.selectedKind() !== "docking" ||
        hiddenComponentIds(doc()).has(component.id)) return;
    return resolveDockingFace(doc(), component);
  }

  function startSnapPlacement() {
    const component = activeComponent();
    if (!component) return;
    if (hiddenComponentIds(doc()).has(component.id)) return message("请先显示此装配零件");
    if (snapPlacement) {
      viewport.cancel();
      return;
    }
    if (component.attachments?.snaps.length >= MAX_ATTACHMENT_ITEMS) return message("此装配零件的吸附点已满");
    if (sequencePicking || hingePlacement?.sequence) sequenceEditor.cancelCapture();
    viewport.cancel();
    const memberIds = new Set(component.memberIds);
    const guides = partInstances(visibleProject()).filter(part => memberIds.has(part.id)).flatMap(dockingEdges);
    snapPlacement = { componentId: component.id, guides };
    message("在蓝图上依次点击吸附点 · Alt 自由放置 · Esc 结束");
    scene.focus({ preventScroll: true });
    refresh();
  }

  function cancelSnapPlacement() {
    if (!snapPlacement) return;
    snapPlacement = undefined;
    message("已结束放置吸附点");
  }

  function placeAttachmentSnap(placement, world) {
    const component = activeComponent();
    if (snapPlacement !== placement || component?.id !== placement.componentId) return;
    const properties = component.attachments ?? { snaps: [], edges: [] };
    if (properties.snaps.length >= MAX_ATTACHMENT_ITEMS) return;
    const point = toComponentLocal(component, world);
    const existing = properties.snaps.findIndex(p =>
      Math.hypot(p.x - point.x, p.y - point.y) < MIN_ATTACHMENT_SNAP_SPACING - 1e-8);
    pickedAttachment = { componentId: component.id, type: "snap", index: existing < 0 ? properties.snaps.length : existing };
    if (existing >= 0) {
      refresh();
      return message("这个位置已有吸附点");
    }
    const attachments = normalizeAttachments({ ...properties, snaps: [...properties.snaps, point] });
    if (attachments.snaps.length >= MAX_ATTACHMENT_ITEMS) snapPlacement = undefined;
    change(() => { component.attachments = attachments; }, "已添加吸附点");
  }

  function selectAttachment(type, index) {
    const component = activeComponent();
    if (!component?.attachments?.[type === "snap" ? "snaps" : "edges"]?.[index]) return;
    if (edgePlacement?.tool === "attachment-edge" || snapPlacement) viewport.cancel();
    pickedAttachment = { componentId: component.id, type, index };
    refresh();
  }

  function removeAttachment(type, index) {
    const component = activeComponent();
    const properties = component?.attachments;
    const key = type === "snap" ? "snaps" : "edges";
    if (!properties?.[key]?.[index]) return;
    if (edgePlacement?.tool === "attachment-edge" || snapPlacement) viewport.cancel();
    if (pickedAttachment?.componentId === component.id && pickedAttachment.type === type) {
      if (pickedAttachment.index === index) pickedAttachment = undefined;
      else if (pickedAttachment.index > index) pickedAttachment.index--;
    }
    const next = { ...properties, [key]: properties[key].filter((_, i) => i !== index) };
    change(() => {
      if (next.snaps.length || next.edges.length) component.attachments = next;
      else delete component.attachments;
    }, type === "snap" ? "已移除吸附点" : "已移除连接边");
  }

  function attachmentOverlay(component = activeComponent()) {
    const attachments = component?.attachments;
    if (!attachments || hiddenComponentIds(doc()).has(component.id)) return { points: [], edges: [] };
    const points = attachments.snaps.map(point => toComponentWorld(component, point));
    const edges = resolveAttachmentEdges(doc(), component);
    const selected = pickedAttachment?.componentId === component.id ? pickedAttachment : undefined;
    return { points, edges, selected };
  }

  function gimbalPointIndex(component = activeComponent()) {
    const count = component?.gameModules?.engine?.gimbalPoints?.length ?? 0;
    if (!count) return;
    return pickedGimbal?.componentId === component.id ? Math.min(pickedGimbal.index, count - 1) : 0;
  }

  function selectGimbalPoint(index) {
    const component = activeComponent();
    if (!component?.gameModules?.engine?.gimbalPoints?.[index]) return;
    if (gimbalPlacement && gimbalPlacement.mode !== "pivot" && gimbalPlacement.index !== index) viewport.cancel();
    pickedGimbal = { componentId: component.id, index };
    refresh();
  }

  function startGimbalPlacement(mode, index) {
    const component = activeComponent(), engine = component?.gameModules?.engine;
    if (!engine || !["pivot", "exit", "members"].includes(mode)) return;
    if (hiddenComponentIds(doc()).has(component.id)) return message("请先显示此装配零件");
    const points = engine.gimbalPoints ?? [];
    if (mode !== "pivot" && !points[index]) return;
    if (gimbalPlacement?.mode === mode && gimbalPlacement.index === index) {
      viewport.cancel();
      return;
    }
    if (mode === "pivot" && points.length >= MAX_GIMBAL_POINTS) return;
    if (sequencePicking || hingePlacement?.sequence) sequenceEditor.cancelCapture();
    viewport.cancel();
    if (mode !== "pivot") pickedGimbal = { componentId: component.id, index };
    gimbalPlacement = { componentId: component.id, mode, index };
    if (mode === "members") {
      gimbalPlacement.draft = new Map(gimbalArtworkRefs(points[index]).map(ref => [gimbalInstanceKey(ref), ref]));
      gimbalPlacement.memberIds = new Set(component.memberIds);
    }
    message({
      pivot: "在蓝图上单击喷口转轴 · 可连续放置 · Esc 结束",
      exit: "在蓝图上单击喷口出口 · Esc 取消",
      members: "点击增减零件 · 拖框添加 · Shift 拖框移除 · Esc 取消",
    }[mode]);
    scene.focus({ preventScroll: true });
    refresh();
  }

  function cancelGimbalPlacement() {
    if (!gimbalPlacement) return;
    const { mode } = gimbalPlacement;
    gimbalPlacement = undefined;
    message({ pivot: "已结束放置偏转点", exit: "已取消设置喷口出口", members: "已取消选择偏转零件" }[mode]);
  }

  function selectGimbalMembers(placement, instances, operation) {
    if (gimbalPlacement !== placement || placement.mode !== "members") return;
    const draft = placement.draft;
    for (const { id, reflected } of instances) {
      if (!placement.memberIds.has(id)) continue;
      const ref = { id, reflected: Boolean(reflected) };
      const key = gimbalInstanceKey(ref);
      if (operation === "remove" || (operation === "toggle" && draft.has(key))) draft.delete(key);
      else draft.set(key, ref);
    }
    refresh();
  }

  function saveGimbalMembers(component, index, members) {
    const engine = component.gameModules.engine;
    const points = engine.gimbalPoints.map((point, offset) => {
      const updated = { ...point };
      for (const key of GIMBAL_ARTWORK_FIELDS) {
        const picked = members[key];
        const ids = offset === index ? [...picked] : point[key]?.filter(id => !picked.has(id));
        if (ids?.length) updated[key] = ids;
        else delete updated[key];
      }
      return updated;
    });
    const count = members.partIds.size + members.mirroredPartIds.size;
    const settings = normalizeGameModule("engine", { ...engine, gimbalPoints: points });
    change(() => { component.gameModules.engine = settings; }, count
      ? "喷口 " + (index + 1) + " 已绑定 " + count + " 个偏转零件" : "已清除喷口偏转零件");
  }

  function commitGimbalMembers() {
    const component = activeComponent(), placement = gimbalPlacement;
    if (placement?.mode !== "members" || component?.id !== placement.componentId) return;
    const members = { partIds: new Set(), mirroredPartIds: new Set() };
    for (const ref of placement.draft.values()) members[gimbalArtworkField(ref)].add(ref.id);
    gimbalPlacement = undefined;
    saveGimbalMembers(component, placement.index, members);
  }

  function clearGimbalMembers(index) {
    const component = activeComponent();
    if (!gimbalArtworkRefs(component?.gameModules?.engine?.gimbalPoints?.[index]).length) return;
    if (gimbalPlacement) viewport.cancel();
    saveGimbalMembers(component, index, { partIds: new Set(), mirroredPartIds: new Set() });
  }

  function placeGimbalPoint(placement, world) {
    const component = activeComponent(), engine = component?.gameModules?.engine;
    if (gimbalPlacement !== placement || component?.id !== placement.componentId || !engine) return;
    const points = [...(engine.gimbalPoints ?? [])], local = toComponentLocal(component, world);
    const isPivot = placement.mode === "pivot";
    if (!isPivot && !points[placement.index]) return;
    if (isPivot && points.length >= MAX_GIMBAL_POINTS) return;
    const existing = isPivot && points.findIndex(point => Math.hypot(point.x - local.x, point.y - local.y) < .001);
    if (isPivot && existing >= 0) {
      selectGimbalPoint(existing);
      message("这里已有偏转点");
      return;
    }
    const index = isPivot ? points.length : placement.index;
    points[index] = isPivot ? local : { ...points[index], exit: local };
    const settings = normalizeGameModule("engine", { ...engine, gimbalPoints: points });
    pickedGimbal = { componentId: component.id, index };
    if (!isPivot || points.length === MAX_GIMBAL_POINTS) gimbalPlacement = undefined;
    change(() => { component.gameModules.engine = settings; },
      "已设置喷口 " + (index + 1) + (isPivot ? " 的偏转点" : " 的出口"));
  }

  function removeGimbalPoint(index) {
    const component = activeComponent(), engine = component?.gameModules?.engine;
    if (!engine?.gimbalPoints?.[index]) return;
    if (gimbalPlacement && gimbalPlacement.mode !== "pivot") viewport.cancel();
    const points = engine.gimbalPoints.filter((_, item) => item !== index);
    const selected = gimbalPointIndex(component);
    pickedGimbal = { componentId: component.id, index: Math.max(0, selected - Number(index < selected)) };
    const settings = normalizeGameModule("engine", { ...engine, gimbalPoints: points });
    change(() => { component.gameModules.engine = settings; }, "已移除偏转点");
  }

  function enginePreviewState() {
    const component = activeComponent();
    const engine = component?.gameModules?.engine;
    if (!engine || modulesPanel.selectedKind() !== "engine" || hiddenComponentIds(doc()).has(component.id)) return;
    const points = engine.gimbalPoints ?? [];
    const subject = flamePreview ? componentProject(doc(), component) : null;
    const bounds = subject && renderer.bounds(subject);
    const artworkOwners = flamePreview ? gimbalArtworkOwners(points) : null;
    const nozzleBottoms = new Map();
    if (subject && artworkOwners.size && points.some(point => !point.exit)) {
      for (const part of partInstances(subject)) {
        const index = artworkOwners.get(gimbalInstanceKey(part));
        if (index === undefined || points[index].exit) continue;
        const shape = renderer.bounds(part);
        if (shape) nozzleBottoms.set(index, Math.min(nozzleBottoms.get(index) ?? Infinity, shape.minY));
      }
    }
    const nozzles = points.map((point, index) => {
      const pivot = toComponentWorld(component, point);
      return { pivot, exit: point.exit ? toComponentWorld(component, point.exit)
        : bounds && { x: pivot.x, y: nozzleBottoms.get(index) ?? bounds.minY }, explicitExit: Boolean(point.exit) };
    });
    const choosingMembers = gimbalPlacement?.mode === "members";
    const angle = flamePreview && !choosingMembers ? gimbalPreview * (engine.gimbalAngle ?? DEFAULT_GIMBAL_ANGLE) : 0;
    const settings = engine.flame ?? {};
    const flames = !flamePreview ? [] : nozzles.length ? nozzles.filter(nozzle => nozzle.exit)
      : bounds ? [{ exit: { x: (bounds.minX + bounds.maxX) / 2, y: bounds.minY } }] : [];
    const selectedIndex = gimbalPointIndex(component);
    const selectedMembers = choosingMembers ? new Set(gimbalPlacement.draft.keys())
      : new Set(gimbalArtworkRefs(points[selectedIndex]).map(gimbalInstanceKey));
    return {
      nozzles, selectedIndex, flames, angle, selectedMembers, choosingMembers,
      artworkOwners: angle ? artworkOwners : null,
      nozzleWidth: bounds && nozzles.length ? clamp((bounds.maxX - bounds.minX) / nozzles.length, .08, .75) : .75,
      style: settings.style ?? DEFAULT_FLAME_STYLE, widthScale: settings.widthScale ?? 1,
      lengthScale: settings.lengthScale ?? 1,
    };
  }

  function startActivation(kind) {
    const component = activeComponent();
    if (!component?.gameModules?.[kind] || !isInteractiveModule(kind)) return;
    if (hiddenComponentIds(doc()).has(component.id)) return message("请先显示此装配零件");
    if (activationPlacement?.componentId === component.id && activationPlacement.kind === kind) {
      viewport.cancel();
      return;
    }
    if (sequencePicking || hingePlacement?.sequence) sequenceEditor.cancelCapture();
    viewport.cancel();
    activationPlacement = { componentId: component.id, kind };
    message("在蓝图上拖出激活区 · Alt 暂停吸附 · Esc 取消");
    scene.focus({ preventScroll: true });
    refresh();
  }

  function cancelActivation() {
    if (!activationPlacement) return;
    activationPlacement = undefined;
    message("已取消框选激活区");
  }

  function placeActivation(placement, corners) {
    const component = activeComponent();
    if (placement !== activationPlacement || component?.id !== placement.componentId ||
        !component.gameModules?.[placement.kind]) return;
    try {
      const kind = placement.kind;
      const module = normalizeGameModule(kind, {
        ...component.gameModules[kind], activation: activationToLocal(component, corners),
      });
      activationPlacement = undefined;
      change(() => { component.gameModules[kind] = module; }, "已保存激活区");
    } catch (error) {
      message(error.message);
    }
  }

  function activeZones() {
    const component = activeComponent();
    if (!component || hiddenComponentIds(doc()).has(component.id)) return [];
    const zones = Object.entries(component.gameModules ?? {}).flatMap(([kind, module]) =>
      module.activation ? [{ points: activationToWorld(component, module.activation), highlighted: kind === modulesPanel.selectedKind() }] : []);
    return zones.sort((a, b) => Number(a.highlighted) - Number(b.highlighted));
  }

  function cancelHingePlacement() {
    if (!hingePlacement) return;
    const { sequence } = hingePlacement;
    hingePlacement = undefined;
    refreshHingeControls();
    message("已取消铰链放置");
    if (sequence) sequenceEditor.cancelCapture();
  }

  function armHingePlacement(type, ids, sequence = false) {
    cancelActivation();
    cancelEdgePlacement();
    cancelSnapPlacement();
    cancelParachutePlacement();
    cancelGimbalPlacement();
    hingePlacement = { type, ids, sequence };
    options.tool = "select";
    message(type === "rotate" ? "在画布上点击旋转锚点 · Alt 暂停吸附 · Esc 取消"
      : "沿接缝拖一条翻折线 · Shift 锁定水平或垂直 · Alt 暂停吸附 · Esc 取消");
    scene.focus({ preventScroll: true });
    refresh();
  }

  function beginHingePlacement(type) {
    const ids = [...selectedPartIds()];
    const pressed = hingePlacement?.type === type && !hingePlacement.sequence;
    if (sequencePicking || hingePlacement?.sequence) sequenceEditor.cancelCapture();
    viewport.cancel();
    if (!pressed && ids.length) armHingePlacement(type, ids);
  }

  function componentForSelection(project, ids) {
    const members = new Set(ids);
    return project.components?.find(item => item.memberIds.length === members.size &&
      item.memberIds.every(id => members.has(id)));
  }

  function defineHinge(project, ids, { type, x, y, axisAngle, axisLength }, stationary = false) {
    const selectedIds = new Set(ids);
    const parts = project.parts.filter(part => selectedIds.has(part.id));
    if (!parts.length || parts.length !== selectedIds.size) throw new Error("所选零件已变更，请重新选择");
    const components = (project.components ??= []);
    const animation = project.animation ?? { duration: DEFAULT_ANIMATION_DURATION, tracks: [] };
    let component = componentForSelection(project, ids);
    const original = animation.tracks.find(track => track.componentId === component?.id);
    const scheduledIds = new Set(animation.sequence?.steps.map(step => step.componentId));
    if (original && scheduledIds.has(component.id) &&
        (original.hingeType ?? "rotate") !== type) {
      throw new Error("该铰链已有步骤。请选择同一种铰链，或先移除该铰链的步骤。");
    }
    if (!original && animation.tracks.length >= MAX_ANIMATION_TRACKS) {
      throw new Error("太阳翼轨道最多 " + MAX_ANIMATION_TRACKS + " 条");
    }

    if (!component) {
      const replacesScheduledPart = components.some(item => scheduledIds.has(item.id) && item.memberIds.length &&
        item.memberIds.every(id => selectedIds.has(id)));
      if (replacesScheduledPart) throw new Error("所选范围包含已有步骤的完整翼板。请单独选择该翼板，或缩小框选范围。");
      const names = new Set(components.map(item => item.name));
      let index = 1;
      while (names.has("翼板 " + index)) index++;
      component = componentFromParts("翼板 " + index, parts, project);
      component.memberIds = [];
      components.push(component);
      transferPartMembership(project, ids, component.id);
    }

    const track = newTrack(component, x, y, { hingeType: type, axisAngle, axisLength });
    const current = project.animation ?? animation;
    const tracks = current.tracks;
    if (original) {
      track.parentId = original.parentId;
      if (original.fixedToBody) track.fixedToBody = true;
      const sameType = (original.hingeType ?? "rotate") === type;
      track.keys = sameType ? original.keys : original.keys.map(({ t, x, y, visible }) => ({
        t, x, y, visible, scaleX: 1, rotation: type === "rotate" ? 90 * (1 - t) : 0,
        ...(type === "fold" ? { foldAngle: 180 * (1 - t) } : {}),
      }));
      tracks[tracks.findIndex(item => item.componentId === component.id)] = track;
    } else {
      if (stationary) track.keys[0] = { ...track.keys[1], t: 0 };
      tracks.push(track);
    }
    const animationWithTrack = normalizeAnimation({ ...current, tracks }, components);
    effectiveAnimation(project, animationWithTrack);
    project.animation = animationWithTrack;
    return component;
  }

  function placeHinge(start, end) {
    const placement = hingePlacement;
    if (!placement) return;
    const { type, ids, sequence } = placement;
    const hinge = { ...start, type };
    if (type === "fold") {
      if (!end) return;
      const dx = end.x - start.x, dy = end.y - start.y;
      const length = Math.hypot(dx, dy);
      if (length < .005) return message("请拖出一条长度大于 0.005 m 的翻折线");
      hinge.x += dx / 2;
      hinge.y += dy / 2;
      hinge.axisAngle = Math.atan2(dy, dx) * 180 / Math.PI;
      hinge.axisLength = length;
    }
    if (sequence) {
      hingePlacement = undefined;
      sequenceEditor.acceptHinge(hinge);
      refresh();
      return;
    }
    const project = history.snapshot;
    let component;
    try {
      component = defineHinge(project, ids, hinge);
    } catch (error) {
      message(error.message);
      return;
    }
    hingePlacement = undefined;
    change(() => {
      history.replace(project);
      selectComponent(component);
    }, type === "rotate" ? "已放置旋转锚点" : "已放置翻折线");
    solarEditor.open(component.id);
  }

  function acceptSequenceSelection() {
    if (!sequencePicking) return;
    const ids = [...selectedPartIds()];
    if (!ids.length) return;
    sequencePicking = undefined;
    options.tool = "select";
    const component = componentForSelection(doc(), ids);
    const track = doc().animation?.tracks.find(item => item.componentId === component?.id);
    sequenceEditor.acceptSelection(ids, track);
  }

  function leaveSequenceCanvas() {
    const picking = sequencePicking;
    sequencePicking = undefined;
    const placing = hingePlacement?.sequence;
    if (placing) hingePlacement = undefined;
    if (picking || placing) viewport.cancel();
    if (picking && options.tool === "box") setTool("select", false);
  }

  function requestSequenceSelection(mode) {
    viewport.cancel();
    sequencePicking = mode;
    setTool(mode === "box" ? "box" : "select");
    message(mode === "box" ? "在蓝图框选同一步要动作的零件 · Esc 返回步骤"
      : "点击蓝图上的零件，或在左侧选择装配零件 · Esc 返回步骤");
    scene.focus({ preventScroll: true });
  }

  function editHingeSteps(project, steps) {
    const { animation } = project;
    if (!animation) throw new Error("请先为步骤设置铰链");
    project.animation = normalizeAnimation({ ...animation, sequence: { steps } }, project.components ?? []);
  }

  function prepareHingeStep(draft) {
    const project = history.snapshot;
    const implicitOrder = !project.animation?.sequence;
    const prior = sequenceSteps(project.animation);
    if (draft.id && !prior.some(item => item.id === draft.id)) throw new Error("该步骤已变更，请重新选择");
    const component = draft.hinge ? defineHinge(project, draft.partIds, draft.hinge, true)
      : project.components?.find(item => item.id === draft.componentId && item.memberIds.length);
    if (!component || !project.animation?.tracks.some(item => item.componentId === component.id)) {
      throw new Error("请为所选零件设置铰链");
    }
    const trackIds = new Set(project.animation.tracks.map(item => item.componentId));
    const steps = [...(project.animation.sequence?.steps ?? prior.filter(item => trackIds.has(item.componentId)))];
    const replaceId = draft.id ?? (implicitOrder
      ? steps.find(item => item.componentId === component.id)?.id : undefined);
    const at = steps.findIndex(item => item.id === replaceId);
    const step = { id: replaceId ?? createId(), componentId: component.id, duration: draft.duration,
      ...(draft.mode === "track" ? { mode: "track" } : { fromAngle: draft.startAngle, toAngle: draft.targetAngle }) };
    const index = at < 0 ? steps.length : at;
    steps[index] = step;
    editHingeSteps(project, steps);
    return { project, component, index, id: step.id };
  }

  function saveHingeStep(draft) {
    const { project, component, id } = prepareHingeStep(draft);
    change(() => {
      history.replace(project);
      selectComponent(component);
    }, draft.id ? "已更新铰链步骤" : "已完成铰链步骤");
    return id;
  }

  function previewHingeDraft(draft) {
    const { project, component, index } = prepareHingeStep(draft);
    const steps = project.animation.sequence.steps;
    const total = Math.round(resolveSequence(project.animation).duration * 10000);
    const elapsed = steps.slice(0, index).reduce((sum, step) => sum + Math.round(step.duration * 10000), 0);
    const end = elapsed + Math.round(steps[index].duration * 10000);
    solarEditor.openDraft(project, component.id, { from: elapsed / total, to: end / total, stepIndex: index });
  }

  function moveHingeStep(id, offset) {
    const project = history.snapshot;
    const steps = [...sequenceSteps(project.animation)];
    const at = steps.findIndex(item => item.id === id);
    const to = at + offset;
    if (at < 0 || to < 0 || to >= steps.length) return;
    [steps[at], steps[to]] = [steps[to], steps[at]];
    editHingeSteps(project, steps);
    change(() => { history.replace(project); }, "已调整铰链步骤顺序");
  }

  function removeHingeStep(id) {
    const project = history.snapshot;
    const steps = sequenceSteps(project.animation);
    if (!steps.some(item => item.id === id)) return;
    editHingeSteps(project, steps.filter(item => item.id !== id));
    change(() => { history.replace(project); }, "已删除铰链步骤");
  }

  function previewHingeSteps() {
    const first = sequenceSteps(doc().animation)[0];
    if (first) solarEditor.open(first.componentId, 0, true);
  }

  function startComponentRename(component) {
    return assemblyList.beginRename(component);
  }

  function refreshComponentList() {
    const gameTarget = gameModuleTarget();
    const gameButton = $("component-game-modules");
    gameButton.disabled = !gameTarget;
    gameButton.title = gameTarget ? "为「" + gameTarget.name + "」添加属性" : "请先选中一个装配零件";
    const attachmentButton = $("component-attachments");
    attachmentButton.disabled = !gameTarget;
    attachmentButton.title = gameTarget ? "编辑「" + gameTarget.name + "」的吸附点和连接边" : "请先选中一个装配零件";
    assemblyList.refresh(doc().components ?? [], currentComponent()?.id, componentDropId, {
      selectedIds: multiAssemblyIds.length ? multiAssemblyIds : undefined,
      multiple: assemblyMultiMode,
    });
  }

  function toggleComponentVisibility(id, visible) {
    viewport.cancel();
    const component = doc().components?.find(item => item.id === id);
    if (!component) return;
    change(() => {
      if (visible) delete component.hidden;
      else component.hidden = true;
      if (selection?.kind === "multiple" && !multiAssemblyIds.length) {
        const shown = new Set(visibleProject().parts.map(part => part.id));
        applySelection(multiIds.filter(memberId => shown.has(memberId)));
      }
    }, (visible ? "已显示「" : "已在蓝图隐藏「") + component.name + "」");
  }

  function changeComponentParent(id, parentId) {
    viewport.cancel();
    const project = history.snapshot;
    const component = project.components?.find(item => item.id === id);
    if (!component || (component.parentId ?? null) === parentId) return false;
    if (!setComponentParent(project, id, parentId)) {
      message("无法设置父零件，装配层级或铰链关系会形成循环");
      refresh();
      return false;
    }
    const parent = project.components.find(item => item.id === parentId);
    change(() => {
      history.replace(project);
      selectComponent(component);
    }, parent ? "已将「" + component.name + "」拖入「" + parent.name + "」" : "已将「" + component.name + "」移至顶层");
    return true;
  }

  function batchDestinations(partIds = selectedPartIds()) {
    const project = doc();
    const components = project.components ?? [];
    if (!multiAssemblyIds.length) {
      return components.filter(component => {
        const members = new Set(component.memberIds);
        return partIds.some(id => !members.has(id));
      });
    }
    const roots = selectedComponentRoots(project, multiAssemblyIds);
    const excluded = new Set(roots.flatMap(root => componentSubtree(project, root).map(item => item.id)));
    return components.filter(component => !excluded.has(component.id) &&
      roots.some(root => root.parentId !== component.id));
  }

  function batchRotationPivot() {
    const group = activeGroup();
    if (group) return { x: group.x, y: group.y };
    if (selection?.kind !== "multiple") return;
    const project = doc();
    const subjects = multiAssemblyIds.length ? selectedComponentRoots(project, multiAssemblyIds)
      : partsForIds(multiIds);
    if (!subjects.length) return;
    const sum = subjects.reduce((point, item) => ({ x: point.x + item.x, y: point.y + item.y }), { x: 0, y: 0 });
    return { x: sum.x / subjects.length, y: sum.y / subjects.length };
  }

  function rotateBatch(delta) {
    if (!Number.isFinite(delta)) return message("请输入旋转角度");
    if (delta % 360 === 0) return;
    viewport.cancel();
    const pivot = batchRotationPivot();
    if (!pivot) return;
    const project = history.snapshot;
    if (!rotatePartSelection(project, selectedPartIds(), pivot, delta, multiAssemblyIds)) {
      message("旋转后有零件或铰点超出范围");
      return;
    }
    $("multi-angle").value = 0;
    change(() => { history.replace(project); }, "所选零件已旋转 " + delta + "°");
  }

  function moveAssemblyBatch(targetId) {
    const ids = [...multiAssemblyIds];
    viewport.cancel();
    const project = history.snapshot;
    const target = project.components?.find(component => component.id === targetId);
    if (!target || !setComponentParents(project, ids, targetId)) {
      message("无法移入，装配层级或铰链关系会形成循环");
      return false;
    }
    change(() => { history.replace(project); }, "已将所选装配移入「" + target.name + "」");
    return true;
  }

  function refreshBatchControls(batch, partIds) {
    $("properties-multiple").hidden = !batch;
    if (batch) {
      const assembly = Boolean(multiAssemblyIds.length);
      $("multi-selection-count").textContent = "已选 " + (assembly ? multiAssemblyIds.length + " 个装配零件" : partIds.length + " 个油箱");
    }
    const transfer = $("part-transfer-controls");
    transfer.hidden = !batch && !(selection?.kind === "part" && partIds.length);
    if (transfer.hidden) return;

    const destination = $("multi-destination");
    const selected = destination.value;
    const options = batchDestinations(partIds).map(({ id, name }) => [id, name]);
    const choices = [["", options.length ? "选择目标装配" : "暂无可移入的装配"], ...options];
    if (destination.options.length !== choices.length || choices.some(([value, label], index) =>
      destination.options[index].value !== value || destination.options[index].text !== label)) {
      destination.replaceChildren(...choices.map(([value, label]) => new Option(label, value)));
      if (options.some(([id]) => id === selected)) destination.value = selected;
    }
    destination.disabled = !options.length;
    $("multi-move").disabled = !destination.value;
  }

  function makeList(host, items, kind, content) {
    if (!items.length) {
      const empty = document.createElement("p");
      empty.className = "list-empty";
      empty.textContent = { part: "暂无油箱", group: "暂无组合", station: "暂无截面", decal: "暂无贴花" }[kind];
      host.replaceChildren(empty);
      return;
    }
    const picked = new Set(selectedPartIds());
    host.replaceChildren(...items.map((item, index) => {
      const button = document.createElement("button");
      button.type = "button";
      if (kind === "part") button.dataset.partId = item.id;
      const active = kind === "part" ? picked.has(item.id)
        : selection?.id === item.id;
      button.className = "list-item" + (active ? " is-selected" : "");
      button.setAttribute("aria-pressed", String(active));
      const name = document.createElement("span"), meta = document.createElement("small");
      [name.textContent, meta.textContent] = content(item, index);
      button.title = name.textContent;
      button.append(name, meta);
      button.onclick = (event) => {
        if (kind === "part" && (event.ctrlKey || event.metaKey)) togglePartSelection(item.id);
        else select(kind, item.id);
      };
      return button;
    }));
  }

  function viewChanged(view) {
    $("zoom-level").textContent = Math.round(view.scale) + " px/m";
    $("view-width").value = tidy(view.width / view.scale);
  }

  function syncReferenceImage() {
    const src = doc().reference?.src;
    if (src === referenceAsset?.src) return;
    referenceAsset = src ? { src } : undefined;
    if (!referenceAsset) return;
    const requested = referenceAsset;
    decodeReference(src).then((image) => {
      if (requested !== referenceAsset) return;
      referenceAsset.image = image;
      viewport.redraw();
    }, (error) => {
      if (requested === referenceAsset) message(error.message);
    });
  }

  function updateReferencePreview() {
    const reference = doc().reference;
    if (!reference) return;
    for (const name of ["x", "y", "width", "height", "opacity"]) $("reference-" + name).value = reference[name];
    $("reference-opacity-value").textContent = Math.round(reference.opacity * 100) + "%";
  }

  function refreshReference() {
    const reference = doc().reference;
    if (options.tool === "reference" && (!referencePanelOpen || !reference?.visible)) options.tool = "select";
    $("reference-toggle").setAttribute("aria-expanded", String(referencePanelOpen));
    $("reference-panel").hidden = !referencePanelOpen;
    $("reference-fields").hidden = !reference;
    $("reference-move").setAttribute("aria-pressed", String(options.tool === "reference"));
    $("reference-move").disabled = !reference?.visible;
    const name = $("reference-name");
    name.textContent = name.title = reference?.name ?? "";
    $("reference-visible").checked = Boolean(reference?.visible);
    syncReferenceImage();
    updateReferencePreview();
  }

  function referenceSize(width, height, preferredScale) {
    const min = .005 / Math.min(width, height), max = 2 * LIMIT / Math.max(width, height);
    const scale = clamp(preferredScale, min, max);
    return { width: tidy(width * scale), height: tidy(height * scale) };
  }

  function removeReference() {
    viewport.cancel();
    change(() => { delete doc().reference; }, "已移除底图");
  }

  function currentMirrorPart() {
    if (["part", "station", "decal"].includes(selection?.kind)) {
      const part = activePart();
      if (part?.mirrorAxis) return part;
    }
  }

  function symmetrySettings() {
    return { ...mirrorFrame(doc(), currentComponent(), currentMirrorPart()?.mirrorAxis),
      autoMirror: doc().symmetry?.autoMirror ?? false };
  }

  function symmetryTarget() {
    if (selection?.kind !== "multiple") return activeGroup() ?? activePart();
  }

  function refreshSymmetry() {
    const settings = symmetrySettings();
    const group = activeGroup();
    const item = symmetryTarget();
    const linked = Boolean(item?.mirror);
    const subject = group ? "组合" : "当前油箱";
    $("symmetry-toggle").setAttribute("aria-expanded", String(options.symmetryGuide));
    $("symmetry-panel").hidden = !options.symmetryGuide;
    $("symmetry-axis").value = settings.axisX;
    const limit = currentMirrorPart() ? Math.max(2 * LIMIT, Math.ceil(Math.abs(settings.axisX)))
      : currentComponent() ? 2 * LIMIT : LIMIT;
    $("symmetry-axis").min = -limit;
    $("symmetry-axis").max = limit;
    $("symmetry-axis-label").textContent = currentMirrorPart() ? "油箱专用轴偏移"
      : currentComponent() ? "零件局部轴偏移" : "对称轴 X";
    $("symmetry-auto").checked = settings.autoMirror;
    $("symmetry-link").disabled = !item;
    $("symmetry-link").setAttribute("aria-pressed", String(linked));
    $("symmetry-link-value").textContent = linked ? "移除" + subject + "的镜像" : "为" + subject + "添加镜像";
    $("symmetry-link-target").textContent = item?.name ?? "请选择油箱或组合";
    $("group-mirror").setAttribute("aria-pressed", String(Boolean(group?.mirror)));
    $("group-mirror-value").textContent = group?.mirror ? "移除组合镜像" : "添加组合镜像";
  }

  function updateSymmetrySetting(key, value) {
    const settings = symmetrySettings();
    if (settings[key] === value) return refreshSymmetry();
    const component = currentComponent(), part = currentMirrorPart();
    change(() => {
      if (part && key === "axisX") {
        part.mirrorAxis.axisX = value;
      } else if (component && key === "axisX") {
        component.symmetry = { rotation: component.symmetry?.rotation ?? 0, axisX: value };
      } else {
        doc().symmetry = { axisX: 0, autoMirror: false, ...doc().symmetry, [key]: value };
      }
    });
  }

  function fitIfPartsOutsideView(parts) {
    const bounds = renderer.bounds({ ...doc(), parts });
    if (!bounds) return;
    const view = viewport.view;
    const halfWidth = view.width / view.scale / 2, halfHeight = view.height / view.scale / 2;
    if (bounds.minX < view.x - halfWidth || bounds.maxX > view.x + halfWidth ||
        bounds.minY < view.y - halfHeight || bounds.maxY > view.y + halfHeight) viewport.fit();
  }

  function stationSupportsMaterial() {
    return selection?.kind === "station" && selected() && selected() !== activePart().profile.at(-1);
  }

  function activeMaterial() {
    if (["group", "multiple"].includes(selection?.kind)) return;
    const item = selected();
    return stationSupportsMaterial() && item.material ? item.material : activePart()?.material;
  }

  function previewMaterial(key, value) {
    const material = activeMaterial();
    if (value == null || material?.[key] === value || !material) {
      if (!materialHover) return;
      materialHover = undefined;
    } else {
      materialHover = { partId: activePart().id,
        stationId: stationSupportsMaterial() && selected().material ? selected().id : undefined,
        material: applyMaterialChoice({ ...material }, key, value) };
    }
    viewport?.redraw();
  }

  function visibleProject() {
    const project = doc(), hidden = hiddenComponentIds(project);
    if (!hidden.size) return project;
    const components = project.components.filter(component => !hidden.has(component.id));
    const hiddenParts = new Set(project.components.filter(component => hidden.has(component.id))
      .flatMap(component => component.memberIds));
    return { ...project, components, parts: project.parts.filter(part => !hiddenParts.has(part.id)),
      groups: (project.groups ?? []).filter(group => !hiddenParts.has(group.memberIds[0])) };
  }

  function canvasPart() {
    const part = activePart();
    const owner = part && componentForPart(part.id);
    return owner && hiddenComponentIds(doc()).has(owner.id) ? undefined : part;
  }

  function drawingProject() {
    const project = visibleProject(), hover = materialHover;
    if (!hover) return project;
    return { ...project, parts: project.parts.map((part) => {
      if (part.id !== hover.partId) return part;
      if (!hover.stationId) return { ...part, material: hover.material };
      return { ...part, profile: part.profile.map((station) =>
        station.id === hover.stationId ? { ...station, material: hover.material } : station) };
    }) };
  }

  function refresh() {
    if (multiAssemblyIds.length) {
      const available = new Set((doc().components ?? []).map(component => component.id));
      const picked = multiAssemblyIds.filter(id => available.has(id));
      if (picked.length !== multiAssemblyIds.length) applyAssemblySelection(picked);
    }
    materialPickers.close();
    refreshReference();
    const tank = activePart();
    if (!activeComponent() && tank?.id !== activeId) {
      activeId = tank?.id;
      if (selection?.kind !== "multiple") selection = initialSelection();
    }
    const item = selected();
    if (!item && selection?.kind !== "multiple") selection = null;
    refreshSymmetry();
    const station = selection?.kind === "station";
    const decal = selection?.kind === "decal";
    const part = selection?.kind === "part";
    const group = selection?.kind === "group";
    const component = activeComponent();
    if (activationPlacement && (activationPlacement.componentId !== component?.id ||
        !component.gameModules?.[activationPlacement.kind] || component.hidden)) cancelActivation();
    if (gimbalPlacement && (gimbalPlacement.componentId !== component?.id ||
        !component.gameModules?.engine || component.hidden)) cancelGimbalPlacement();
    if (edgePlacement && (edgePlacement.componentId !== component?.id || component.hidden ||
        (edgePlacement.tool === "docking" && !component.gameModules?.docking) ||
        (edgePlacement.stage === "edge" && !edgeTargetPart()))) cancelEdgePlacement();
    if (snapPlacement && (snapPlacement.componentId !== component?.id || component.hidden)) cancelSnapPlacement();
    if (parachutePlacement && (parachutePlacement.componentId !== component?.id ||
        !component.gameModules?.parachute || component.hidden)) cancelParachutePlacement();
    const multiple = selection?.kind === "multiple";
    const editingPart = Boolean(tank && !group && !multiple);
    const pickedIds = selectedPartIds();
    const count = pickedIds.length;
    const index = station ? tank.profile.indexOf(item) : -1;
    const layer = decal ? tank.decals.indexOf(item) : -1;
    $("properties-empty").hidden = Boolean(item) || multiple;
    $("properties-part").hidden = !part;
    $("pipe-settings").hidden = !part || item.kind !== "pipe";
    const isPanel = tank?.kind === "panel";
    refreshPanelControls(part ? item : null);
    $("part-name-label").textContent = isPanel ? "面片名称" : "油箱名称";
    $("part-png-label").textContent = isPanel ? "导出此面片 PNG" : "导出此油箱 PNG";
    $("profile-section").hidden = editingPart && isPanel;
    $("material-local-label").hidden = editingPart && isPanel;
    $("properties-group").hidden = !group;
    $("properties-component").hidden = !component;
    attachmentPanel.render({ component, ...attachmentOverlay(component),
      stage: snapPlacement ? "snap" : edgePlacement?.tool === "attachment-edge" ? edgePlacement.stage : undefined });
    const family = !component ? [] : component.gameModules?.solar ? solarComponentFamily(doc(), component) : [component];
    const modules = Object.entries(component?.gameModules ?? {}).map(([kind, module]) => ({ kind, ...module }));
    const solarTrackCount = component?.gameModules?.solar ? scopedAnimation(doc(), family)?.tracks.length ?? 0 : 0;
    modulesPanel.render({ component, modules, activationKind: activationPlacement?.kind, solarTrackCount,
      gimbalPlacement: gimbalPlacement?.mode, gimbalPointIndex: gimbalPointIndex(component), flamePreview, gimbalPreview,
      gimbalMemberDraftCount: gimbalPlacement?.draft?.size,
      dockingStage: edgePlacement?.tool === "docking" ? edgePlacement.stage : undefined,
      dockingPartName: edgePlacement?.tool === "docking" ? edgeTargetPart()?.name : undefined,
      dockingFace: resolveDockingFace(doc(), component),
      parachutePlacing: Boolean(parachutePlacement), parachutePosition: activeParachutePosition(component),
      canExport: Boolean(window.chrome?.webview && family.some(item => item.memberIds.length)), exporting: exportingGamePack });
    $("component-rename").disabled = !renameCandidate();
    $("component-remove").disabled = !component;
    $("component-json-export").disabled = !family.some(item => item.memberIds.length);
    $("component-png-export").disabled = exportingPng || !component?.memberIds.length;
    refreshBatchControls(multiple || group, pickedIds);
    $("properties-station").hidden = !station;
    $("properties-decal").hidden = !decal;
    $("brush-options").hidden = options.tool !== "brush";
    $("decal-image-name").hidden = item?.type !== "image";
    $("decal-image-name").textContent = item?.type === "image" ? item.name : "";
    $("decal-line-field").hidden = !["line", "stroke"].includes(item?.type);
    $("decal-color-field").hidden = item?.type === "image";
    $("part-remove").disabled = !editingPart;
    refreshPartLayerControls(pickedIds);
    $("profile-add").disabled = !editingPart || isPanel;
    $("layer-add").disabled = $("image-add").disabled = !editingPart;
    $("group-create").disabled = count < 2 || group || Boolean(component) || Boolean(multiAssemblyIds.length) ||
      !canGroupMembers(pickedIds);
    $("group-ungroup").disabled = !group;
    $("group-selection-count").textContent = count >= 2 ? "已选 " + count + " 个油箱" : "";
    $("profile-remove").disabled = !station || tank.profile.length <= 2;
    $("decals-on-top").checked = doc().decalsOnTop !== false;
    $("layer-remove").disabled = !decal;
    $("layer-up").disabled = !decal || layer === tank.decals.length - 1;
    $("layer-down").disabled = !decal || layer === 0;
    $("undo").disabled = !history.canUndo;
    $("redo").disabled = !history.canRedo;
    $("material-local").disabled = !stationSupportsMaterial();
    $("material-local").checked = Boolean(stationSupportsMaterial() && item.material);
    if ($("project-name") !== document.activeElement) $("project-name").value = doc().name;
    const material = activeMaterial();
    materialPickers.sync(material);
    for (const key of ["tint", "intensity"]) {
      const control = $("material-" + key);
      control.disabled = !material;
      if (material) control.value = material[key];
    }
    document.querySelectorAll("button[data-tool]").forEach((element) =>
      element.setAttribute("aria-pressed", String(element.dataset.tool === options.tool)));
    refreshHingeControls();
    $("grid-toggle").setAttribute("aria-pressed", String(options.grid));
    $("snap-toggle").setAttribute("aria-pressed", String(options.snap));
    $("collision-toggle").setAttribute("aria-pressed", String(options.collisions));
    status("grid", (options.snap ? "吸附 " : "网格 ") + options.step + " m");
    status("selection", station ? "截面 " + (index + 1) : decal ? names[item.type]
      : part || group || component ? item.name : multiAssemblyIds.length ? "已选 " + multiAssemblyIds.length + " 个装配零件"
        : multiple ? "已选 " + count + " 个油箱" : "未选择");
    const scope = multiple ? null : currentComponent();
    const scopedIds = scope && new Set(scope.memberIds);
    refreshComponentList();
    makeList($("part-list"), [...layeredParts(doc().parts, doc().customLayerOrder)].reverse()
      .filter((part) => !scopedIds || scopedIds.has(part.id)), "part", (p) =>
      [p.name, [p.front && "前景", p.kind === "pipe" && "管路", p.kind === "panel" && "面片", p.mirror && "镜像", p.rotation + "°"].filter(Boolean).join(" · ")]);
    makeList($("group-list"), [...(doc().groups ?? [])].reverse().filter((group) => !scopedIds || scopedIds.has(group.memberIds[0])), "group", (g) =>
      [g.name, g.memberIds.length + " 件" + (g.mirror ? " · 镜像" : "")]);
    makeList($("profile-list"), editingPart && !isPanel ? tank.profile : [], "station", (p, i) => [
      "截面 " + (i + 1) + (p.material && i + 1 < tank.profile.length ? " · 局部" : ""),
      "Y " + p.y + " · 宽 " + p.width,
    ]);
    makeList($("layer-list"), editingPart ? [...tank.decals].reverse() : [], "decal", (p, i) => [
      p.type === "image" ? p.name : names[p.type] + " " + (tank.decals.length - i),
      p.type === "image" ? "贴图" : p.color.toUpperCase(),
    ]);
    updateNumericPreview();
    viewport?.redraw();
    solarEditor?.refresh();
    sequenceEditor?.refresh();
  }

  function setTool(tool, announce = true) {
    if (placementTool()) viewport.cancel();
    options.tool = tool;
    if (tool !== "measure") viewport.clearMeasure();
    if (announce) message(toolHints[tool]);
    refresh();
  }

  function insert(y, width) {
    const tank = activePart(), profile = tank?.profile;
    if (!profile || tank.kind === "panel") return false;
    if (profile.length >= 300) { message("每个油箱最多 300 个截面"); return false; }
    if (profile.some((station) => Math.abs(station.y - y) < MIN_INTERVAL - 1e-8)) {
      message("该高度已有截面"); return false;
    }
    const station = { id: createId(), y, width: tidy(clamp(width, .02, LIMIT)) };
    const prior = [...profile].reverse().find((p) => p.y < y);
    if (prior?.material) station.material = structuredClone(prior.material);
    change(() => {
      profile.push(station);
      profile.sort((a, b) => a.y - b.y);
      fitBendToProfile(tank);
      selection = { kind: "station", id: station.id };
    }, "已添加截面");
    return true;
  }

  function addDecal(item, tank = activePart(), description = "已添加" + names[item.type]) {
    if (!tank) return;
    if (tank.decals.length >= 250) return message("每个油箱最多 250 个贴花");
    if (item.type === "line" && !item.width && !item.height) return;
    change(() => {
      tank.decals.push(item);
      activeId = tank.id;
      setSelection("decal", item.id);
    }, description);
    if (item.type !== "stroke") setTool("select", false);
  }

  function addPart(kind) {
    const { parts } = doc();
    if (parts.length >= MAX_PROJECT_PARTS) return message(`一个项目最多 ${MAX_PROJECT_PARTS} 个油箱`);
    const center = viewport.screenCenter();
    const component = currentComponent();
    const active = activePart() ?? partsForIds(component?.memberIds ?? []).at(-1);
    const pipe = kind === "pipe", panel = kind === "panel";
    const { cos, sin, distance } = mirrorFrame(doc(), component);
    const autoMirror = doc().symmetry?.autoMirror ?? false;
    const label = panel ? "面片" : pipe ? "管路油箱" : "油箱";
    let index = parts.length + 1;
    while (parts.some((part) => part.name === label + " " + index)) index++;
    const tank = createTank(catalog, { kind, name: label + " " + index, mirror: autoMirror,
      ...(panel ? { width: 1.5, height: .75, front: true } : {}) });
    if (panel && catalog.shapes.some(shape => shape.id === "Flat Smooth")) tank.material.shape = "Flat Smooth";
    const width = tank.profile[0].width, height = tank.profile.at(-1).y - tank.profile[0].y;
    const gap = width / 2 + .5;
    const bounds = renderer.bounds(component ? componentProject(doc(), component) : doc());
    const beside = bounds && (bounds.maxX + gap <= LIMIT ? bounds.maxX + gap : bounds.minX - gap);
    const placed = (value) => tidy(clamp(options.snap ? Math.round(value / options.step) * options.step : value, -LIMIT, LIMIT));
    const under = pipe && active && active.kind !== "pipe" && !autoMirror ? renderer.bounds(active) : null;
    tank.x = placed(under ? (under.minX + under.maxX) / 2 : active ? beside : center.x);
    tank.y = placed(under ? under.minY + .15 * (under.maxY - under.minY) : active ? active.y : center.y - height / 2);
    const fromAxis = tank.x * cos + tank.y * sin - distance;
    if (autoMirror && Math.abs(fromAxis) < gap) {
      const ahead = gap - fromAxis;
      const inRange = (value) => Math.abs(value) <= LIMIT;
      const step = inRange(tank.x + ahead * cos) && inRange(tank.y + ahead * sin) ? ahead : -gap - fromAxis;
      tank.x = placed(tank.x + step * cos);
      tank.y = placed(tank.y + step * sin);
    }
    change(() => {
      const firstPipe = !pipe && doc().customLayerOrder ? parts.findIndex((part) => part.kind === "pipe" && !part.front) : -1;
      if (firstPipe < 0) parts.push(tank);
      else parts.splice(firstPipe, 0, tank);
      component?.memberIds.push(tank.id);
      activatePart(tank.id);
    }, autoMirror ? "已添加一对镜像" + label : "已添加" + label);
    setTool("select", false);
    fitIfPartsOutsideView([tank]);
    if (panel) message("已添加面片 · 拖顶点改形，点边设置虚化");
  }

  function removePart() {
    const tank = activePart();
    if (!tank || ["group", "multiple"].includes(selection?.kind)) return;
    const group = groupForPart(tank.id);
    const component = componentForPart(tank.id);
    change(() => {
      const index = doc().parts.indexOf(tank);
      doc().parts.splice(index, 1);
      if (component) component.memberIds = component.memberIds.filter((id) => id !== tank.id);
      if (group) {
        group.memberIds = group.memberIds.filter((id) => id !== tank.id);
        if (group.memberIds.length < 2) unwrapGroup(group);
      }
      if (component && !component.memberIds.length) {
        removeComponentMotion(doc(), component.id);
        setSelection("component", component.id);
      } else {
        activeId = component?.memberIds[0] ?? (doc().parts[index] ?? doc().parts.at(-1))?.id;
        selection = initialSelection();
      }
    }, "已删除油箱");
  }

  function remove() {
    if (selection?.kind === "component") return void removeComponent(selection.id);
    if (selection?.kind === "part") {
      if (!selectedPanelItem()) return removePart();
      if (panelSelection.type === "vertex") return deletePanelVertex();
      return;
    }
    const tank = activePart();
    const field = selection?.kind === "station" ? "profile" : selection?.kind === "decal" ? "decals" : null;
    if (!tank || !field || (field === "profile" && tank.profile.length <= 2)) return;
    change(() => {
      tank[field] = tank[field].filter((p) => p.id !== selection.id);
      if (field === "profile") fitBendToProfile(tank);
      selection = { kind: "part", id: tank.id };
    });
  }

  function refreshPartLayerControls(ids) {
    for (const action of Object.keys(layerActions)) {
      $("part-" + action).disabled = reorderPartLayers(doc(), ids, action) === null;
    }
    const selectedParts = partsForIds(ids);
    const frontCount = selectedParts.filter((part) => part.front).length;
    $("part-pin").disabled = !selectedParts.length;
    $("part-pin").setAttribute("aria-pressed", !frontCount ? "false" :
      frontCount === selectedParts.length ? "true" : "mixed");
  }

  function revealPartLayer(ids) {
    const list = $("part-list");
    const row = [...list.children].find((node) => ids.includes(node.dataset.partId));
    if (!row) return;
    const frame = list.getBoundingClientRect(), item = row.getBoundingClientRect();
    if (item.top < frame.top) list.scrollTop += item.top - frame.top;
    else if (item.bottom > frame.bottom) list.scrollTop += item.bottom - frame.bottom;
  }

  function movePartLayer(action) {
    const project = doc(), ids = selectedPartIds();
    const order = reorderPartLayers(project, ids, action);
    if (!order) return;
    change(() => {
      project.parts = order;
      project.customLayerOrder = true;
    }, layerActions[action]);
    revealPartLayer(ids);
  }

  function toggleFrontLayer() {
    const ids = selectedPartIds(), parts = partsForIds(ids);
    if (!parts.length) return;
    const pin = parts.some((part) => !part.front);
    change(() => {
      for (const part of parts) {
        if (pin) part.front = true;
        else delete part.front;
      }
    }, pin ? "已设为始终在最前" : "已取消前景固定");
    revealPartLayer(ids);
  }

  function moveInList(list, item, offset) {
    const from = list.indexOf(item), to = from + offset;
    if (from < 0 || to < 0 || to >= list.length) return;
    change(() => { [list[from], list[to]] = [list[to], list[from]]; });
  }

  function historyStep(forward) {
    const componentSelection = selection?.kind === "component";
    const decalOwner = selection?.kind === "decal" ? activeId : undefined;
    const pickedAssemblies = [...multiAssemblyIds];
    const selectedBefore = ["group", "multiple", "component"].includes(selection?.kind) ? [...selectedPartIds()] : null;
    viewport.cancel();
    history.step(forward);
    if (pickedAssemblies.length) applyAssemblySelection(pickedAssemblies);
    else if (selectedBefore && (!componentSelection || !activeComponent())) applySelection(selectedBefore);
    else if (decalOwner && !selected() && doc().parts.some(part => part.id === decalOwner)) setSelection("part", decalOwner);
    refresh();
  }

  const bridge = { history, options, drawingProject, visibleProject, get selection() { return selection; }, selected, status, refresh, viewChanged,
    referenceImage: () => referenceAsset?.src === doc().reference?.src ? referenceAsset?.image : undefined,
    updateReferencePreview,
    updateNumericPreview, select, activePart: canvasPart, activatePart, activeGroup, activeComponent, currentComponent,
    componentMemberIds: component => componentSubtree(doc(), component).flatMap(item => item.memberIds),
    groupForPart, selectedPartIds, selectParts, togglePartSelection, selectedAssemblyIds: () => multiAssemblyIds, batchRotationPivot,
    componentDropAt, clearComponentDrop: setComponentDrop, transferPartsToComponent, currentMirrorPart,
    get placementTool() { return placementTool(); },
    get hingePlacement() { return hingePlacement; }, placeHinge, cancelHingePlacement,
    get activationPlacement() { return activationPlacement; }, placeActivation, cancelActivation, activeZones,
    get edgePlacement() { return edgePlacement; }, cancelEdgePlacement, edgeTargetPart, selectEdgePart, placeContourEdge,
    activeDockingFace,
    get snapPlacement() { return snapPlacement; }, cancelSnapPlacement, placeAttachmentSnap, attachmentOverlay,
    get parachutePlacement() { return parachutePlacement; }, placeParachute, cancelParachutePlacement, showParachutePosition,
    get gimbalPlacement() { return gimbalPlacement; }, placeGimbalPoint, selectGimbalMembers, cancelGimbalPlacement, enginePreviewState,
    get panelSelection() { return selectedPanelItem() ? panelSelection : undefined; }, selectPanelItem,
    get sequencePicking() { return sequencePicking; },
    insert, setTool, addDecal,
    ink: () => $("decal-color").value || "#47647c",
    brushStyle: () => ({ color: $("brush-color").value,
      lineWidth: tidy(clamp($("brush-width").valueAsNumber || .035, .005, 5)) }) };
  viewport = createViewport(scene, renderer, bridge);
  assemblyList = createAssemblyList({
    onSelect: selectAssemblyRow,
    onToggleMultiple(value) {
      assemblyMultiMode = value;
      refreshComponentList();
    },
    onRename: (id, name) => renameComponent(doc().components?.find(item => item.id === id), name),
    onVisibility: toggleComponentVisibility,
    onDelete: id => { void removeComponent(id); },
    onParentChange: changeComponentParent,
  });
  solarEditor = createSolarEditor({
    getProject: doc, getActiveComponent: currentComponent, renderAssets: renderSolarAssets,
    commitAnimation(value) {
      const animation = normalizeAnimation(value, doc().components ?? []);
      effectiveAnimation(doc(), animation);
      change(() => { doc().animation = animation; });
    },
    exportPack: exportSolarPack, editOrder: () => sequenceEditor.open(), message,
  });
  sequenceEditor = createHingeSequenceEditor({
    getProject: doc, requestSelection: requestSequenceSelection,
    requestPlacement(type, ids) {
      if (!ids.length) throw new Error("请先选择零件");
      viewport.cancel();
      armHingePlacement(type, ids, true);
    },
    saveStep: saveHingeStep, moveStep: moveHingeStep, removeStep: removeHingeStep,
    preview: previewHingeSteps, previewDraft: previewHingeDraft, onLeaveCapture: leaveSequenceCanvas,
  });

  document.querySelectorAll("button[data-tool]").forEach((button) =>
    button.addEventListener("click", () => setTool(button.dataset.tool)));
  $("multi-rotate-apply").onclick = () => rotateBatch($("multi-angle").valueAsNumber);
  $("multi-rotate-back").onclick = () => rotateBatch(-90);
  $("multi-rotate-forward").onclick = () => rotateBatch(90);
  $("multi-angle").addEventListener("keydown", event => {
    if (event.key !== "Enter") return;
    event.preventDefault();
    rotateBatch(event.target.valueAsNumber);
  });
  $("multi-destination").onchange = event => { $("multi-move").disabled = !event.target.value; };
  $("multi-move").onclick = () => {
    const destination = $("multi-destination"), targetId = destination.value;
    if (!targetId) return;
    const ids = selectedPartIds();
    if (!multiAssemblyIds.length) viewport.cancel();
    if (transferPartsToComponent(ids, targetId)) {
      destination.value = "";
      $("multi-move").disabled = true;
    }
  };
  $("hinge-rotate").onclick = () => beginHingePlacement("rotate");
  $("hinge-fold").onclick = () => beginHingePlacement("fold");
  $("solar-animation-open").addEventListener("click", () => {
    if (sequencePicking || hingePlacement?.sequence) sequenceEditor.cancelCapture();
    if (hingePlacement) viewport.cancel();
  }, { capture: true });
  $("zoom-in").onclick = () => viewport.zoom(viewport.view.scale * 1.25);
  $("zoom-out").onclick = () => viewport.zoom(viewport.view.scale / 1.25);
  $("zoom-fit").onclick = viewport.fit;
  $("view-width").onchange = (event) => {
    if (event.target.valueAsNumber > 0) viewport.zoom(viewport.view.width / event.target.valueAsNumber);
  };
  $("grid-toggle").onclick = () => { options.grid = !options.grid; refresh(); };
  $("snap-toggle").onclick = () => { options.snap = !options.snap; refresh(); };
  $("collision-toggle").onclick = () => { options.collisions = !options.collisions; refresh(); };
  $("grid-step").onchange = (event) => { options.step = Number(event.target.value); refresh(); };
  $("symmetry-toggle").onclick = () => {
    options.symmetryGuide = !options.symmetryGuide;
    refresh();
    if (options.symmetryGuide) $("symmetry-panel").scrollIntoView({ block: "nearest" });
  };
  $("symmetry-axis").onchange = (event) => {
    const number = event.target.valueAsNumber;
    if (!Number.isFinite(number)) return refreshSymmetry();
    const { min, max } = event.target;
    updateSymmetrySetting("axisX", tidy(clamp(number, Number(min), Number(max))));
  };
  $("symmetry-auto").onchange = (event) => updateSymmetrySetting("autoMirror", event.target.checked);
  function toggleSelectionMirror() {
    const group = activeGroup(), item = symmetryTarget();
    if (!item) return;
    const adding = !item.mirror;
    const { cos, sin, distance } = symmetrySettings();
    const onAxis = adding && !group && Math.abs(item.x * cos + item.y * sin - distance) < 1e-8;
    change(() => {
      if (adding) item.mirror = true;
      else delete item.mirror;
    }, onAxis ? "已添加镜像 · 拖动油箱离开对称轴可拉开两侧"
      : (adding ? "已添加" : "已移除") + (group ? "组合镜像" : "镜像"));
    if (adding) fitIfPartsOutsideView(group ? partsForIds(group.memberIds) : [item]);
  }
  $("symmetry-link").onclick = $("group-mirror").onclick = toggleSelectionMirror;
  $("reference-toggle").onclick = () => {
    referencePanelOpen = !referencePanelOpen;
    refresh();
    if (referencePanelOpen) $("reference-panel").scrollIntoView({ block: "nearest" });
  };
  $("parts-preview-transparency").oninput = (event) => {
    const percent = event.target.valueAsNumber;
    options.partsOpacity = 1 - percent / 100;
    $("parts-preview-transparency-value").value = percent + "%";
    viewport.redraw();
  };
  $("reference-import").onclick = () => $("reference-file").click();
  $("reference-file").onchange = async (event) => {
    const file = event.target.files[0];
    event.target.value = "";
    if (!file) return;
    const request = referenceRequest = {};
    const project = doc(), previous = project.reference;
    try {
      const picture = await prepareImage(file, true);
      const image = await decodeReference(picture.src);
      if (referenceRequest !== request || doc() !== project || project.reference !== previous) return;
      const view = viewport.view;
      const center = viewport.screenCenter();
      const startingScale = Math.min(view.width / picture.width, view.height / picture.height) * .8 / view.scale;
      const size = referenceSize(picture.width, picture.height, previous ? previous.width / picture.width : startingScale);
      change(() => {
        project.reference = { src: picture.src, name: file.name.slice(0, 80) || "实物参考底图", ...size,
          x: previous?.x ?? tidy(clamp(center.x, -LIMIT, LIMIT)),
          y: previous?.y ?? tidy(clamp(center.y, -LIMIT, LIMIT)),
          opacity: previous?.opacity ?? .5, visible: true };
        referenceAsset = { src: picture.src, image };
        referencePanelOpen = true;
      }, "已导入底图");
    } catch (error) {
      if (referenceRequest === request) message("无法导入底图：" + error.message);
    }
  };
  $("reference-visible").onchange = (event) => {
    const reference = doc().reference;
    if (reference) change(() => { reference.visible = event.target.checked; });
  };
  $("reference-opacity").oninput = (event) => {
    const reference = doc().reference;
    if (!reference) return;
    referenceOpacityBefore ??= history.snapshot;
    reference.opacity = event.target.valueAsNumber;
    $("reference-opacity-value").textContent = Math.round(reference.opacity * 100) + "%";
    viewport.redraw();
  };
  $("reference-opacity").onchange = () => {
    if (referenceOpacityBefore) history.commit(referenceOpacityBefore);
    referenceOpacityBefore = undefined;
    refresh();
  };
  for (const field of ["x", "y", "width", "height"]) {
    $("reference-" + field).onchange = (event) => {
      const reference = doc().reference, value = event.target.valueAsNumber;
      if (!reference || !Number.isFinite(value)) return updateReferencePreview();
      change(() => {
        if (field === "x" || field === "y") reference[field] = tidy(clamp(value, -LIMIT, LIMIT));
        else Object.assign(reference, referenceSize(reference.width, reference.height, value / reference[field]));
      });
    };
  }
  $("reference-move").onclick = () => {
    if (options.tool === "reference") return setTool("select");
    if (!doc().reference?.visible) return;
    setTool("reference");
    scene.scrollIntoView({ block: "nearest" });
  };
  $("reference-delete").onclick = removeReference;
  $("undo").onclick = () => historyStep(false);
  $("redo").onclick = () => historyStep(true);
  $("group-create").onclick = groupSelection;
  $("group-ungroup").onclick = ungroupSelection;
  $("group-name").onchange = (event) => {
    const group = activeGroup();
    if (group) change(() => { group.name = event.target.value.trim().slice(0, 80) || "组合"; });
  };
  function rotateSelectedGroup(angle) {
    const project = doc(), group = activeGroup();
    if (!group) return;
    const origin = captureGroup(project, group);
    let applied;
    change(() => { applied = rotateGroup(project, group, origin, angle); });
    if (!applied) message("旋转后有油箱超出坐标范围");
  }
  for (const field of ["x", "y", "rotation"]) {
    $("group-" + field).onchange = (event) => {
      const project = doc(), group = activeGroup(), value = event.target.valueAsNumber;
      if (!group || !Number.isFinite(value)) return updateNumericPreview();
      if (field === "rotation") rotateSelectedGroup(value);
      else change(() => moveGroup(project, group, captureGroup(project, group),
        field === "x" ? value : group.x, field === "y" ? value : group.y));
    };
  }
  $("group-rotate-back").onclick = () => { const group = activeGroup(); if (group) rotateSelectedGroup(group.rotation - 90); };
  $("group-rotate-forward").onclick = () => { const group = activeGroup(); if (group) rotateSelectedGroup(group.rotation + 90); };
  $("component-add").onclick = addComponent;
  $("component-game-modules").onclick = () => revealComponentPanel(modulesPanel);
  $("component-attachments").onclick = () => revealComponentPanel(attachmentPanel);
  $("component-rename").onclick = () => startComponentRename(renameCandidate());
  $("component-remove").onclick = () => { void removeComponent(activeComponent()?.id); };
  $("component-import").onclick = () => $("component-import-file").click();
  $("component-import-file").onchange = (event) => {
    const files = [...event.target.files];
    event.target.value = "";
    if (files.length) void importComponents(files);
  };
  $("component-name").onchange = (event) => {
    const component = activeComponent();
    if (component) {
      renameComponent(component, event.target.value);
      event.target.value = component.name;
    }
  };
  for (const field of ["x", "y", "rotation"]) {
    $("component-" + field).onchange = (event) => {
      const project = doc(), component = activeComponent(), value = event.target.valueAsNumber;
      if (!component || !Number.isFinite(value)) return updateNumericPreview();
      const origin = captureGroup(project, component);
      let applied;
      change(() => {
        applied = field === "rotation" ? rotateGroup(project, component, origin, value)
          : moveGroup(project, component, origin, field === "x" ? value : component.x, field === "y" ? value : component.y);
      });
      if (!applied) message("变换后有油箱超出坐标范围");
    };
  }
  $("part-add").onclick = () => addPart("tank");
  $("pipe-add").onclick = () => addPart("pipe");
  $("panel-add").onclick = () => addPart("panel");
  $("panel-element").onchange = event => {
    const part = activePart(), option = event.target.selectedOptions[0];
    if (option?.dataset.type) selectPanelItem(part?.id, option.dataset.type, option.dataset.id);
    else {
      panelSelection = undefined;
      refresh();
    }
  };
  for (const axis of ["x", "y"]) {
    $("panel-vertex-" + axis).onchange = event => {
      const panel = activePart(), vertex = selectedPanelItem(panel);
      if (!vertex || panelSelection.type !== "vertex") return;
      const value = event.target.valueAsNumber;
      const before = history.snapshot;
      const moved = movePanelVertex(panel, vertex.id, axis === "x" ? value : vertex.x, axis === "y" ? value : vertex.y);
      if (moved) history.commit(before);
      else message("顶点位置无效，边太短、超出范围或轮廓相交");
      refresh();
    };
  }
  $("panel-feather").onchange = event => {
    const panel = activePart(), edge = selectedPanelItem(panel);
    if (!edge || panelSelection.type !== "edge") return;
    const before = history.snapshot;
    if (setPanelFeather(panel, edge.id, event.target.valueAsNumber)) history.commit(before);
    else message("请输入有效的虚化宽度");
    refresh();
  };
  $("panel-edge-split").onclick = () => {
    const panel = activePart(), edge = selectedPanelItem(panel);
    if (!edge || panelSelection.type !== "edge") return;
    const before = history.snapshot;
    const vertex = splitPanelEdge(panel, edge.id);
    if (!vertex) return message("无法在这条边上继续加点");
    history.commit(before);
    selectPanelItem(panel.id, "vertex", vertex.id);
  };
  $("panel-vertex-remove").onclick = deletePanelVertex;
  $("part-remove").onclick = removePart;
  for (const action of Object.keys(layerActions)) $("part-" + action).onclick = () => movePartLayer(action);
  $("part-pin").onclick = toggleFrontLayer;
  $("part-name").onchange = (e) => {
    const tank = activePart();
    if (tank) change(() => { tank.name = e.target.value.trim().slice(0, 80) || (tank.kind === "panel" ? "面片" : tank.kind === "pipe" ? "管路油箱" : "油箱"); });
  };
  function rotatePart(tank, angle) {
    change(() => { tank.rotation = tidy(Math.abs(angle) <= 360 ? angle : angle % 360); });
  }
  for (const field of ["x", "y", "rotation"]) {
    $("part-" + field).onchange = (e) => {
      const tank = activePart(), value = e.target.valueAsNumber;
      if (!tank || !Number.isFinite(value)) return refresh();
      if (field === "rotation") rotatePart(tank, value);
      else change(() => { tank[field] = tidy(clamp(value, -LIMIT, LIMIT)); });
    };
  }
  $("part-rotate-back").onclick = () => { const tank = activePart(); if (tank) rotatePart(tank, tank.rotation - 90); };
  $("part-rotate-forward").onclick = () => { const tank = activePart(); if (tank) rotatePart(tank, tank.rotation + 90); };
  function setPipeBend(value) {
    const tank = activePart();
    if (selection?.kind !== "part" || tank?.kind !== "pipe") return;
    if (!Number.isFinite(value)) return updatePipeControls(tank);
    change(() => {
      tank.bend = value;
      fitBendToProfile(tank);
    });
  }
  $("pipe-bend").onchange = (event) => setPipeBend(event.target.valueAsNumber);
  $("pipe-straight").onclick = () => setPipeBend(0);
  $("pipe-bend-range").oninput = (event) => {
    const tank = activePart();
    if (selection?.kind !== "part" || tank?.kind !== "pipe") return;
    pipeBendBefore ??= history.snapshot;
    tank.bend = event.target.valueAsNumber;
    fitBendToProfile(tank);
    updateNumericPreview();
    viewport.redraw();
  };
  $("pipe-bend-range").onchange = () => {
    if (pipeBendBefore) history.commit(pipeBendBefore);
    pipeBendBefore = undefined;
    refresh();
  };
  $("pipe-end").onchange = (event) => {
    const tank = activePart();
    if (selection?.kind !== "part" || tank?.kind !== "pipe") return;
    const end = event.target.value;
    change(() => {
      if (end === "round" || end === "nose") tank.endCap = end;
      else {
        delete tank.endCap;
        delete tank.endDiameter;
      }
    });
  };
  $("pipe-end-diameter").onchange = (event) => {
    const tank = activePart(), value = event.target.valueAsNumber;
    if (selection?.kind !== "part" || !pipeEndCap(tank)) return;
    if (!Number.isFinite(value)) return updatePipeControls(tank);
    change(() => { tank.endDiameter = tidy(clamp(value, tank.profile[0].width, LIMIT)); });
  };
  $("profile-add").onclick = () => {
    const p = activePart()?.profile;
    if (!p) return;
    const chosen = p.indexOf(selected());
    const top = chosen >= 0 && chosen + 1 < p.length ? chosen + 1 : p.length - 1;
    const y = tidy((p[top].y + p[top - 1].y) / 2);
    insert(y, profileWidth(p, y));
  };
  $("profile-remove").onclick = $("layer-remove").onclick = remove;
  $("layer-add").onclick = () => setTool("rect");
  $("decals-on-top").onchange = (event) => change(() => {
    if (event.target.checked) delete doc().decalsOnTop;
    else doc().decalsOnTop = false;
  });
  $("layer-up").onclick = () => moveInList(activePart().decals, selected(), 1);
  $("layer-down").onclick = () => moveInList(activePart().decals, selected(), -1);
  $("image-add").onclick = () => {
    imageTarget = activePart()?.id;
    if (imageTarget) $("image-import-file").click();
  };
  $("image-import-file").onchange = async (event) => {
    const file = event.target.files[0], target = imageTarget ?? activePart()?.id;
    imageTarget = undefined;
    event.target.value = "";
    if (!file || !target) return;
    try {
      const picture = await prepareImage(file);
      const tank = doc().parts.find((part) => part.id === target);
      if (!tank) return message("目标油箱已移除，请重新选择油箱");
      const geometry = tank.kind === "panel" ? panelBounds(tank) : null;
      const first = geometry?.minY ?? tank.profile[0].y, last = geometry?.maxY ?? tank.profile.at(-1).y;
      const x = geometry ? tidy((geometry.minX + geometry.maxX) / 2) : 0;
      const y = tidy((first + last) / 2), height = last - first;
      const width = geometry ? geometry.maxX - geometry.minX : profileWidth(tank.profile, y);
      const factor = Math.min(width * .8 / picture.width, height * .65 / picture.height);
      addDecal({ id: createId(), type: "image", name: file.name.slice(0, 80), src: picture.src, x, y,
        width: Math.max(.005, tidy(picture.width * factor)), height: Math.max(.005, tidy(picture.height * factor)),
        rotation: 0, opacity: 1 }, tank, picture.resized ? "已缩小图片并添加贴花" : "已添加图片贴花");
    } catch (error) {
      message("无法导入贴图：" + error.message);
    }
  };
  function setStationSize(y, width) {
    const tank = activePart(), station = selected();
    if (!tank || selection?.kind !== "station" || !station) return;
    change(() => {
      updateStation(tank.profile, station, y, width);
      fitBendToProfile(tank);
    });
  }
  $("station-y").onchange = (e) => setStationSize(e.target.valueAsNumber, NaN);
  $("station-width").onchange = (e) => setStationSize(NaN, e.target.valueAsNumber);
  for (const [key, field] of Object.entries(numericFields)) {
    $("decal-" + key).onchange = (event) => {
      const num = event.target.valueAsNumber, item = selected();
      if (selection?.kind !== "decal" || !item || !Number.isFinite(num)) return refresh();
      const min = key === "rotation" ? -360 : key === "opacity" ? 0
        : key === "line-width" || (["width", "height"].includes(key) && item.type !== "line") ? .005 : -LIMIT;
      const max = key === "rotation" ? 360 : key === "opacity" ? 1 : key === "line-width" ? 5
        : item.type === "stroke" && ["width", "height"].includes(key) ? 2 * LIMIT : LIMIT;
      change(() => { item[field] = tidy(clamp(num, min, max)); });
    };
  }
  $("decal-color").onchange = (e) => {
    if (selected()?.color && selection?.kind === "decal") change(() => { selected().color = e.target.value; });
  };
  $("material-local").onchange = (event) => {
    if (!stationSupportsMaterial()) return;
    change(() => {
      const station = selected();
      if (event.target.checked) station.material = structuredClone(activePart().material);
      else delete station.material;
    });
  };
  $("material-tint").onchange = (e) => change(() => applyMaterialChoice(activeMaterial(), "tint", e.target.value));
  $("material-intensity").oninput = (event) => {
    const material = activeMaterial();
    if (!material) return;
    intensityBefore ??= history.snapshot;
    material.intensity = Number(event.target.value);
    viewport.redraw();
  };
  $("material-intensity").onchange = () => {
    if (intensityBefore) history.commit(intensityBefore);
    intensityBefore = null;
    refresh();
  };
  $("project-name").onchange = (e) => change(() => { doc().name = e.target.value.trim().slice(0, 80) || "未命名零件"; });
  function openProject(project, description, referenceImage) {
    assemblyList.cancelRename();
    sequenceEditor.close(true);
    viewport.cancel();
    change(() => {
      history.replace(project);
      recentPaste = undefined;
      activeId = project.parts[0]?.id;
      multiIds = [];
      multiAssemblyIds = [];
      panelSelection = undefined;
      selection = initialSelection();
      referencePanelOpen = Boolean(project.reference);
      options.symmetryGuide = Boolean(project.symmetry || project.parts.some((part) => part.mirror) ||
        project.groups?.some((group) => group.mirror));
      referenceAsset = referenceImage ? { src: project.reference.src, image: referenceImage } : undefined;
      if (options.tool === "reference") options.tool = "select";
    }, description);
    viewport.fit();
  }
  $("project-reset").onclick = () => {
    openProject(newProject(catalog), "已打开官方油箱模板");
  };
  $("project-import").onclick = () => $("project-import-file").click();
  $("project-import-file").onchange = async (e) => {
    const file = e.target.files[0];
    if (!file) return;
    try {
      const imported = importProject(JSON.parse(await file.text()), catalog);
      const [, image] = await Promise.all([renderer.readyFor(imported),
        imported.reference && decodeReference(imported.reference.src)]);
      openProject(imported, "已打开项目", image);
    } catch (err) { message("无法打开项目：" + err.message); }
    finally { e.target.value = ""; }
  };
  const fileName = (name) => name.replace(/[<>:"/\\|?*]/g, "_") || "part";
  function downloadJson(project, suffix = "") {
    download(new Blob([JSON.stringify(project, null, 2)], { type: "application/json" }),
      fileName(project.name) + suffix + ".sfs-texture.json");
  }
  $("project-export").onclick = () => {
    downloadJson(doc(), "-装配图");
    message(projectBytes(doc()) > MAX_AUTOSAVE_BYTES ? "已保存装配图 · 超出浏览器自动保存上限" : "已保存整张装配图 JSON");
  };
  function savePartJson() {
    if (multiAssemblyIds.length || (selection?.kind === "multiple" && !canGroupMembers(selectedPartIds()))) {
      return message("已跨零件选择，请先选定一个装配零件再保存");
    }
    const component = currentComponent();
    const family = component?.gameModules?.solar ? solarComponentFamily(doc(), component) : undefined;
    const project = componentProject(doc(), component, family);
    const animation = scopedAnimation(doc(), project.components ?? []);
    if (animation) project.animation = animation;
    if (!project.parts.length) return message("请先为当前零件添加油箱");
    downloadJson(project);
    message("已保存零件 JSON");
  }
  $("part-json-export").onclick = $("component-json-export").onclick = savePartJson;
  let exportingPng = false;
  async function exportPng(scope = "project") {
    if (exportingPng) return;
    const current = history.snapshot;
    const single = scope === "part";
    const tank = current.parts.find((part) => part.id === activeId);
    const component = current.components?.find((component) => component.id === activeComponent()?.id);
    if ((single && !tank) || (scope === "component" && !component?.memberIds.length) || !current.parts.length) {
      return message("请先添加油箱");
    }
    const subject = single ? { ...tank, x: 0, y: 0, rotation: 0 }
      : scope === "component" ? componentProject(current, component) : current;
    const name = fileName(subject.name);
    const ppu = Number($("export-density").value), b = renderer.bounds(subject), pad = 2;
    const w = Math.ceil((b.maxX - b.minX) * ppu) + 2 * pad;
    const h = Math.ceil((b.maxY - b.minY) * ppu) + 2 * pad;
    if (!(ppu > 0) || w * h > EXPORT_LIMIT.pixels || Math.max(w, h) > EXPORT_LIMIT.dimension) {
      return message("贴图过大，请降低导出密度");
    }
    let originX = pad - b.minX * ppu, originY = pad + b.maxY * ppu;
    if (!single) {
      const mirrors = partInstances(subject).filter((part) => part.reflected);
      if (mirrors.length) {
        const source = new Map(subject.parts.map((part) => [part.id, part]));
        const normalAngle = (part) => (part.mirrorAngle % 180 + 180) % 180;
        const midpoint = (part, field) => (part[field] + source.get(part.id)[field]) / 2;
        const alignment = (field, angle, origin, direction, size, min, max) => {
          const axis = midpoint(mirrors[0], field);
          if (!mirrors.every((part) => Math.abs(normalAngle(part) - angle) < 1e-8 &&
            Math.abs(midpoint(part, field) - axis) < 1e-8)) return origin;
          const pixel = origin + direction * axis * ppu;
          // When the entire export has one common axis, align opposite pixel centers.
          const centered = Math.abs(2 * axis - min - max) < 1e-8;
          return origin + (centered ? size / 2 : Math.round(2 * pixel) / 2) - pixel;
        };
        originX = alignment("x", 0, originX, 1, w, b.minX, b.maxX);
        originY = alignment("y", 90, originY, -1, h, b.minY, b.maxY);
      }
    }
    exportingPng = true;
    $("png-export").disabled = $("part-png-export").disabled = $("component-png-export").disabled = true;
    try {
      await renderer.readyFor(subject);
      const picture = document.createElement("canvas");
      picture.width = w; picture.height = h;
      renderer.draw(picture.getContext("2d"), subject, {
        originX, originY, scale: ppu, rasterDensity: ppu, export: true,
      });
      const blob = await new Promise((resolve) => picture.toBlob(resolve, "image/png"));
      if (!blob) throw new Error("无法编码 PNG");
      download(blob, name + "-" + ppu + "pxm.png");
      message(({ part: "已导出油箱", component: "已导出装配零件", project: "已合成组合" })[scope] + " PNG · " + w + " × " + h);
    } catch (err) { message("导出失败：" + err.message); }
    finally {
      exportingPng = false;
      $("png-export").disabled = $("part-png-export").disabled = false;
      $("component-png-export").disabled = !activeComponent()?.memberIds.length;
    }
  }
  $("png-export").onclick = () => exportPng();
  $("part-png-export").onclick = () => exportPng("part");
  $("component-png-export").onclick = () => exportPng("component");

  document.addEventListener("copy", onCopy);
  document.addEventListener("paste", onPaste);
  document.addEventListener("keydown", (event) => {
    const key = event.key.toLowerCase();
    if ((edgePlacement || snapPlacement || parachutePlacement || gimbalPlacement?.mode === "members") && key === "escape") {
      event.preventDefault();
      viewport.cancel();
      return;
    }
    if (gimbalPlacement?.mode === "members" && event.target === scene && ["enter", "delete"].includes(key)) {
      event.preventDefault();
      if (key === "enter") commitGimbalMembers();
      return;
    }
    if ((edgePlacement || snapPlacement || parachutePlacement) && key === "delete" && event.target === scene) return;
    const checkboxHistory = event.target.id === "decals-on-top" &&
      (event.ctrlKey || event.metaKey) && (key === "z" || key === "y");
    if (!checkboxHistory && event.target.closest("input, select, textarea, [contenteditable]")) return;
    if (event.ctrlKey || event.metaKey) {
      if (key === "z" || key === "y") { event.preventDefault(); historyStep(event.shiftKey || key === "y"); }
      if (key === "g") {
        event.preventDefault();
        if (event.shiftKey) ungroupSelection();
        else groupSelection();
      }
      return;
    }
    if (event.target.closest(".material-trigger")) return;
    if (key === "f2") {
      const row = event.target.closest("#component-list button[data-component-id]");
      const component = row ? doc().components?.find((item) => item.id === row.dataset.componentId) : renameCandidate();
      if (startComponentRename(component)) event.preventDefault();
      return;
    }
    if (key === " ") {
      if (!event.target.closest("button")) { event.preventDefault(); viewport.space(true); }
      return;
    }
    const tool = { v: "select", q: "box", a: "station", r: "rect", c: "circle", l: "line", b: "brush", m: "measure", h: "pan" }[key];
    if (tool) setTool(tool);
    if (key === "delete") {
      if (options.tool === "reference") removeReference();
      else remove();
    }
    if (key === "0") viewport.fit();
    if (key === "escape") {
      if (sequencePicking || hingePlacement?.sequence) sequenceEditor.cancelCapture();
      else { viewport.cancel(); setTool("select"); }
    }
  });
  document.addEventListener("keyup", (e) => { if (e.key === " ") viewport.space(false); });
  window.addEventListener("blur", () => viewport.space(false));
  refresh();
  await renderer.readyFor(doc());
  viewport.redraw();
  if ($("status-message").textContent === "就绪") message("已载入官方油箱材质 · " + toolHints.select);
}

boot().catch((error) => { message("加载失败：" + error.message); console.error(error); });
