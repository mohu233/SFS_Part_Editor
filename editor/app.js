import { createRenderer, EXPORT_LIMIT } from "./renderer.js";
import { createViewport } from "./canvas-editor.js";
import { createSolarEditor, solarEndpointArtwork, solarPosePainter } from "./solar-editor.js";
import { extrusionEdges } from "./solar-extrusion.js";
import { createHingeSequenceEditor } from "./hinge-sequence.js";
import { createActionGroupPanel } from "./action-group-panel.js";
import { createRecoveryPanel } from "./recovery-panel.js";
import { addRecoveryAssembly, resolveRecoverySetup } from "./recovery-setup.js";
import { createAssemblyList } from "./assembly-list.js";
import { createGameModulePanel } from "./game-module-panel.js";
import { createAttachmentPanel } from "./attachment-panel.js";
import { createConnectionDiagnosticsPanel } from "./connection-diagnostics-panel.js";
import { isDockPanelOpen, setDockPanelOpen } from "./mod-dock-panels.js";
import { createPackAdb } from "./blueprint-adb.js";
import { activationToLocal, activationToWorld, contourEdgeKey, DEFAULT_FLAME_STYLE, DEFAULT_GIMBAL_ANGLE, ENGINE_GROUP_COLORS, GIMBAL_ARTWORK_FIELDS,
  gimbalArtworkField, gimbalArtworkOwners, gimbalArtworkRefs, gimbalInstanceKey, isInteractiveModule, MAX_GIMBAL_POINTS,
  MAX_ATTACHMENT_ITEMS, MAX_ENGINE_GROUPS, MAX_ENGINE_GROUP_ZONES, MAX_RCS_ACTIVATION_AREAS,
  MIN_ATTACHMENT_EDGE_WIDTH, MIN_ATTACHMENT_SNAP_SPACING,
  moduleActivationField, moduleActivationMode, normalizeAttachments,
  normalizeGameModule, rcsActivationAreas, rcsActivationMirrors, toComponentLocal, toComponentWorld } from "./game-modules.js";
import { bakeAnimation, DEFAULT_ANIMATION_DURATION, DEFAULT_HINGE_EXTRUSION, MAX_ANIMATION_TRACKS, mirrorHingeFrame, mirrorHingeTrack,
  filterSequenceSteps, newTrack, normalizeAnimation, poseOffset, resolveSequence, sampleAnimation, sequencePhases, sequenceSteps, sequenceTiming,
  trackSpriteRotation } from "./solar-model.js";
import { animatedComponentOwners, baseLayerOrder, captureGroup, clamp, clonePartClipboard, componentSubtree, createAssemblyFolder, createComponent,
  createId, createTank, dockingEdges, download, effectiveAnimation, hiddenComponentIds, importDecal, importProject, isFairingArtwork,
  layeredParts, LIMIT, makeHistory, markedFairingIds,
  makePartClipboard,
  MAX_IMAGE_BYTES, MAX_PANEL_MASKS, MAX_PROJECT_PARTS, MAX_REFERENCE_BYTES, MIN_INTERVAL, mirrorFrame, moveGroup, newProject, normalizePanelMask, RECOVERY_TUNING,
  movePanelVertex, panelBounds, partArea, partContour, partInstances, pipeBend, pipeBendLimit, pipeEndCap, profileWidth,
  removeAssemblyFolder, removePanelVertex, renameAssemblyFolder, reorderPartLayers, resolveAttachmentEdges, resolveDockingFace, resolveDockingFaces, rotateGroup, rotatePartSelection,
  selectedComponentRoots, setAssemblyFolder, setAssemblyFolderCollapsed, setAssemblyFolderHidden, setPanelFeather, signedAngle, splitPanelEdge,
  tidy, removeComponentMotion, setComponentParent, setComponentParents,
  transferPartsToComponent as transferPartMembership, updateStation, validateImageSource } from "./project.js";

const $ = (id) => document.getElementById(id);
const PACK_PART_PIXEL_LIMIT = 16_000_000;

function rasterFits({ width, height }) {
  return width > 0 && height > 0 &&
    width <= EXPORT_LIMIT.dimension && height <= EXPORT_LIMIT.dimension &&
    width * height <= EXPORT_LIMIT.pixels;
}

function fitExportDensity(requested, fits) {
  if (!Number.isFinite(requested) || requested <= 0) {
    throw new Error("请选择有效的导出分辨率");
  }
  if (fits(requested)) return requested;
  let lower = 0, upper = Math.ceil(requested);
  while (upper - lower > 1) {
    const center = Math.floor((lower + upper) / 2);
    if (fits(center)) lower = center;
    else upper = center;
  }
  return lower;
}

function packDensityNotice(pack) {
  return pack.parts.filter(part => part.pixelsPerMeter < pack.pixelsPerMeter)
    .map(part => `「${part.name}」${pack.pixelsPerMeter} → ${part.pixelsPerMeter} px/m`).join("、");
}
const MIN_DOCKING_WIDTH = .05;
const RECOVERY_GANTRY_SORT = 80;
const escapeActivationColors = { escapeTower: "#ff6864", separator: "#a2d755" };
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
  reference: "拖动底图移动，四角缩放，圆形手柄旋转 · Shift 按 15° 吸附 · Esc 退出",
};
const partTypeNames = { tank: "油箱", pipe: "管路油箱", panel: "面片", fairing: "整流罩" };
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

function createMaterialPickers(catalog, renderer, { prefix = "material", preview, commit }) {
  let material, open, ready;
  const sampleWidth = 2.4, sampleHeight = 1.24;
  const sample = { profile: [{ y: 0, width: sampleWidth }, { y: sampleHeight, width: sampleWidth }], decals: [] };
  const pickers = Object.entries(sources).map(([kind, key]) => {
    const id = prefix + "-" + kind;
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
    if (!material || picker.trigger.matches(":disabled") || open === picker) return;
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
    if (!picker.trigger.matches(":disabled") && value !== undefined && value !== material?.[picker.kind]) commit(picker.kind, value);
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
  let viewport, solarEditor, sequenceEditor, assemblyList, actionGroupPanel, recoveryPanel;
  const renderer = createRenderer(catalog, { onInvalidate: () => viewport?.redraw() });
  const history = await makeHistory(catalog, message);
  const listRows = new WeakMap();
  const doc = () => history.project;
  const options = { tool: "select", grid: true, snap: true, collisions: false, interiorPreview: false, partsOpacity: 1, step: Number($("grid-step").value),
    symmetryGuide: Boolean(doc().symmetry || doc().parts.some((part) => part.mirror) || doc().groups?.some((group) => group.mirror)) };
  let activeId = doc().parts[0]?.id;
  let selection = initialSelection(), multiIds = [], multiAssemblyIds = [];
  let assemblyMultiMode = false;
  let componentDropId, hingePlacement, sequencePicking, sequenceAssemblyId, panelSelection;
  let panelMaskPlacement, panelMaskSelection;
  let activationPlacement, edgePlacement, snapPlacement, pickedAttachment, parachutePlacement, gimbalPlacement, pickedGimbal;
  let activationState = "closed", activationOwner, activationView, solarActivationArt;
  let selectedEngineGroupId, selectedEngineZoneIndex;
  let selectedRcsZoneIndex;
  let flamePreview = false, gimbalPreview = 0, exportingGamePack = false;
  let intensityBefore, materialHover, pipeBendBefore;
  let imageTarget;
  let recentPaste;
  let referenceAsset, referenceOpacityBefore, referenceRequest;
  const connectionDiagnostics = createConnectionDiagnosticsPanel({
    project: doc,
    selection: () => multiAssemblyIds.length ? multiAssemblyIds : [currentComponent()?.id].filter(Boolean),
    redraw: () => viewport?.redraw(),
  });
  const materialPickers = createMaterialPickers(catalog, renderer, {
    preview: previewMaterial,
    commit: (key, value) => commitMaterial(false, key, value),
  });
  const mirrorMaterialPickers = createMaterialPickers(catalog, renderer, {
    prefix: "mirror-material",
    preview: (key, value) => previewMaterial(key, value, true),
    commit: (key, value) => commitMaterial(true, key, value),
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
    beginActivation: startActivation,
    addEngineGroup, selectEngineGroup, renameEngineGroup, removeEngineGroup, assignEnginePoint,
    selectEngineZone, beginEngineZone, removeEngineZone,
    beginRcsZone, selectRcsZone, removeRcsZone,
    startDockingPlacement,
    removeDockingFace,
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
    clearActivation(kind, state) {
      const module = activeComponent()?.gameModules?.[kind];
      const field = moduleActivationField(kind === "solar" && state === "open" ? "open" : "closed");
      if (!module?.[field]) return;
      activationPlacement = undefined;
      change(() => {
        delete module[field];
        if (kind === "docking" && module.activationMode === "custom") delete module.activationMode;
      }, kind === "docking" ? "已恢复对接边激活区" : "已清除自定义激活区");
    },
    changeActivationMode(kind, mode) {
      const module = activeComponent()?.gameModules?.[kind];
      if (!module || !isInteractiveModule(kind, module)) return;
      if (activationPlacement) viewport.cancel();
      change(() => { module.activationMode = mode; });
    },
    changeActivationState(state) {
      if (state !== "closed" && state !== "open") return;
      if (activationPlacement) viewport.cancel();
      activationState = state;
      refresh();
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
      refreshActivationView();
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
    if (activeId === null || activeComponent()) return;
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

  function revealComponentPanel(panel, panelId) {
    const component = gameModuleTarget();
    if (!component) return;
    if (sequencePicking || hingePlacement?.sequence) sequenceEditor.cancelCapture();
    viewport.cancel();
    selectComponent(component);
    refresh();
    setDockPanelOpen(panelId, true, { remember: false });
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
      if (!item.folderId && (!item.parentId || ids.has(item.parentId))) return item;
      const { folderId, ...scoped } = item;
      if (!ids.has(scoped.parentId)) delete scoped.parentId;
      return scoped;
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
      ...(sequence ? { sequence: { steps: filterSequenceSteps(sequence.steps, step => trackIds.has(step.componentId)) } } : {}),
    };
  }

  function animationAssembly(project, id) {
    const assemblies = project.components ?? [];
    let component = assemblies.find(item => item.id === id);
    while (component?.parentId) {
      const parent = assemblies.find(item => item.id === component.parentId);
      if (!parent) break;
      component = parent;
    }
    return component;
  }

  function selectedAnimationAssembly() {
    if (!selection) return;
    const project = doc();
    if (selection.kind !== "multiple") return animationAssembly(project, currentComponent()?.id);
    const owners = selectedPartIds().map(id => animationAssembly(project, componentForPart(id)?.id));
    const first = owners[0];
    if (first && owners.every(owner => owner?.id === first.id)) return first;
  }

  function animationScope(project, id) {
    const component = animationAssembly(project, id);
    if (!component) return;
    const components = componentSubtree(project, component);
    const componentIds = new Set(components.map(item => item.id));
    const partIds = new Set(components.flatMap(item => item.memberIds));
    const steps = filterSequenceSteps(sequenceSteps(project.animation), step => componentIds.has(step.componentId));
    return { component, components, componentIds, partIds, steps };
  }

  function previewAnimationProject(project, ownerId) {
    const scope = animationScope(project, ownerId);
    if (!scope) return { name: "动作组", parts: [], components: [] };
    const subject = componentProject(project, scope.component, scope.components);
    const animation = scopedAnimation(project, scope.components);
    if (animation) subject.animation = { ...animation, sequence: { steps: scope.steps } };
    return subject;
  }

  function recoverySetup() {
    const project = doc();
    if (!project.recoveryCable) return null;
    const setup = resolveRecoverySetup(project);
    return { ...setup, shipName: setup.shipComponent.name,
      hookName: project.components.find(component => component.id === project.recoveryCable.hookComponentId)?.name ?? "抓钩" };
  }

  function locateRecoveryShip() {
    const setup = recoverySetup();
    if (!setup) return;
    const ship = setup.shipComponent;
    select("component", ship.id);
    const bounds = renderer.bounds(componentProject(doc(), ship, componentSubtree(doc(), ship)));
    viewport.fitTo(bounds);
  }

  function addRecoveryShip() {
    try {
      change(() => {
        const config = addRecoveryAssembly(doc(), catalog);
        setSelection("component", config.shipComponentId);
      }, "已添加回收船、索架和拦阻索");
      viewport.fit();
    } catch (error) {
      message(error.message);
      throw error;
    }
  }

  function recoveryCanvas(bounds, density) {
    const canvas = document.createElement("canvas");
    canvas.width = Math.max(1, Math.ceil((bounds.maxX - bounds.minX) * density));
    canvas.height = Math.max(1, Math.ceil((bounds.maxY - bounds.minY) * density));
    if (canvas.width > EXPORT_LIMIT.dimension || canvas.height > EXPORT_LIMIT.dimension ||
        canvas.width * canvas.height > EXPORT_LIMIT.pixels) throw new Error("回收预览范围过大");
    return canvas;
  }

  function densityForRecoveryShip(bounds, preferred) {
    const width = Math.max(1, bounds.maxX - bounds.minX);
    const height = Math.max(1, bounds.maxY - bounds.minY);
    return Math.min(preferred, Math.floor(Math.min(
      (EXPORT_LIMIT.dimension - 4) / Math.max(width, height), Math.sqrt(.99 * EXPORT_LIMIT.pixels / (width * height)),
    )));
  }

  async function recoveryArtwork(setup) {
    const project = structuredClone(doc());
    const cableIds = new Set(setup.cablePartIds);
    const shipIds = new Set(setup.shipPartIds);
    const boatParts = partInstances(project).filter(part => shipIds.has(part.id) && !cableIds.has(part.id));
    const shipView = { parts: boatParts.map(part => ({ ...part,
      ...toComponentLocal(setup.shipComponent, part), rotation: part.rotation - setup.shipComponent.rotation,
    })), resolvedInstances: true, decalsOnTop: project.decalsOnTop };
    const density = 32;
    const shipBounds = renderer.bounds(shipView);
    const shipDensity = densityForRecoveryShip(shipBounds, density);
    const shipCanvas = recoveryCanvas(shipBounds, shipDensity);
    await renderer.readyFor(shipView);
    renderer.draw(shipCanvas.getContext("2d"), shipView, {
      originX: -shipBounds.minX * shipDensity, originY: shipBounds.maxY * shipDensity,
      scale: shipDensity, rasterDensity: shipDensity, export: true,
    });

    const stageIds = new Set(setup.stagePartIds);
    const components = project.components.filter(component => component.memberIds.some(id => stageIds.has(id)));
    const stage = componentProject(project, components[0], components);
    const animation = scopedAnimation(project, components);
    if (!animation) throw new Error("回收级没有可预览的抓钩动作");
    stage.parts = stage.parts.filter(part => stageIds.has(part.id));
    stage.animation = animation;
    const motion = resolveSequence(effectiveAnimation(stage));
    const art = await renderSolarAssets(stage, density, true, false, undefined, true);
    const { bounds, painters } = solarEndpointArtwork(art, motion);
    const { x, y } = setup.stageOrigin;
    const stageBounds = { minX: bounds.minX - x, minY: bounds.minY - y,
      maxX: bounds.maxX - x, maxY: bounds.maxY - y };
    const [rocketFolded, rocketDeployed] = painters.map(paint => {
      const canvas = recoveryCanvas(bounds, density);
      const context = canvas.getContext("2d");
      context.setTransform(density, 0, 0, -density, -bounds.minX * density, bounds.maxY * density);
      paint(context);
      return { canvas, bounds: stageBounds };
    });
    return { ship: { canvas: shipCanvas, bounds: shipBounds }, rocketFolded, rocketDeployed };
  }

  function selectAnimationAssembly(id) {
    const assembly = animationAssembly(doc(), id);
    if (!assembly || selectedAnimationAssembly()?.id === assembly.id) return;
    select("component", assembly.id);
  }

  function openAnimationKeyframes(id) {
    const project = doc();
    const scope = animationScope(project, id);
    if (!scope) return;
    const tracks = project.animation?.tracks ?? [];
    const active = currentComponent()?.id;
    const track = tracks.find(item => item.componentId === active && scope.componentIds.has(active))
      ?? tracks.find(item => scope.componentIds.has(item.componentId));
    solarEditor.open(track?.componentId, 1, false, scope.component.id);
  }

  function solarComponentFamily(project, root) {
    const subtree = componentSubtree(project, root);
    const owners = animatedComponentOwners(project);
    const inSubtree = new Set(subtree.map(({ id }) => id));
    return subtree.filter(component => component.id === root.id || inSubtree.has(owners.get(component.id)));
  }

  function mirroredInstanceAxis(part) {
    const rotation = ((part.mirrorAngle % 180) + 180) % 180;
    const radians = rotation * Math.PI / 180;
    const sign = Math.cos((rotation - part.mirrorAngle) * Math.PI / 180) < 0 ? -1 : 1;
    const distance = sign * part.mirrorDistance;
    return { cos: Math.cos(radians), sin: Math.sin(radians), distance, rotation,
      key: rotation.toFixed(8) + "/" + Math.round(distance * 1e8) };
  }

  function activationMirrors(subject) {
    const instances = partInstances(subject);
    const authored = new Map(instances.filter(part => !part.reflected).map(part => [part.id, part]));
    const groups = new Map();
    for (const part of instances) {
      if (!part.reflected) continue;
      const axis = mirroredInstanceAxis(part);
      if (!groups.has(axis.key)) groups.set(axis.key, { axis, parts: [] });
      groups.get(axis.key).parts.push(authored.get(part.id), part);
    }
    return [...groups.values()];
  }

  function mirrorActivation(points, groups) {
    const result = [points];
    const xs = points.map(point => point.x), ys = points.map(point => point.y);
    const minX = Math.min(...xs), maxX = Math.max(...xs), minY = Math.min(...ys), maxY = Math.max(...ys);
    for (const { axis: { cos, sin, distance }, parts } of groups) {
      if (groups.length > 1 && !parts.some(part => {
        const bounds = part && renderer.bounds(part);
        return bounds && bounds.minX <= maxX && bounds.maxX >= minX && bounds.minY <= maxY && bounds.maxY >= minY;
      })) continue;
      const reflected = points.map(({ x, y }) => {
        const offset = 2 * (x * cos + y * sin - distance);
        return { x: x - offset * cos, y: y - offset * sin };
      }).reverse();
      if (!result.some(other => sameActivationOutline(other, reflected))) result.push(reflected);
    }
    return result;
  }

  function sameActivationOutline(a, b) {
    return a.length === b.length && a.every(point =>
      b.some(other => Math.hypot(point.x - other.x, point.y - other.y) < 1e-7));
  }

  function rcsActivationOutlines(component, module, mirrors, redraw, selected) {
    const outlines = [];
    const reflectedAreas = rcsActivationMirrors(module);
    for (const [index, area] of rcsActivationAreas(module).entries()) {
      if (index === redraw) continue;
      const authored = activationToWorld(component, area);
      const polygons = reflectedAreas.includes(index) ? mirrorActivation(authored, mirrors) : [authored];
      for (const [copy, points] of polygons.entries()) {
        const existing = outlines.find(outline => sameActivationOutline(outline.points, points));
        const mirrored = copy > 0, highlighted = index === selected;
        if (existing) {
          existing.mirrored &&= mirrored;
          existing.highlighted ||= highlighted;
        } else outlines.push({ points, mirrored, highlighted });
      }
    }
    return outlines;
  }

  function activationSpec(component, kind, module, mirrors) {
    if (kind === "docking" && (module.activationMode === "edge" ||
        (module.activationMode !== "whole" && !module.activation))) return;
    if (moduleActivationMode(module) === "whole") {
      return kind === "solar" || kind === "fairing" || module.activationMode === "whole" ? { wholePart: true } : undefined;
    }
    if (kind === "rcs") {
      const outlines = rcsActivationOutlines(component, module, mirrors);
      return outlines.length ? outlines.map(({ points }) => points) : { wholePart: true };
    }
    const polygons = points => mirrorActivation(activationToWorld(component, points), mirrors);
    if (kind !== "solar") return module.activation ? polygons(module.activation) : { wholePart: true };
    const closed = module.activation ?? module.activationOpen, open = module.activationOpen ?? closed;
    return closed ? { closed: polygons(closed), open: polygons(open) } : { wholePart: true };
  }

  function trackArtwork(subject, component, track) {
    const instances = partInstances(subject);
    const mirrored = new Map(), groupByPart = new Map();
    for (const part of instances) {
      if (!part.reflected) continue;
      const axis = mirroredInstanceAxis(part), { key } = axis;
      let group = mirrored.get(key);
      if (!group) {
        group = { axis, reflected: [], parts: [] };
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

  async function renderSolarAssets(project, density = 64, includeBody = true, includeHinges = false,
    gimbalPoints, separateFairing = false, foregroundPartIds, { fitDensity = false } = {}) {
    const motions = project.animation?.tracks ?? [];
    const components = project.components ?? [];
    const byId = new Map(components.map(component => [component.id, component]));
    const owners = animatedComponentOwners(project);
    const followers = new Map(motions.map(track => [track.componentId, []]));
    for (const component of components) followers.get(owners.get(component.id))?.push(component);
    const dynamicParts = new Set(components.filter(component => owners.has(component.id))
      .flatMap(component => component.memberIds));
    const staticParts = project.parts.filter((part) => !dynamicParts.has(part.id));
    const fairingIds = markedFairingIds(project);
    const forcedForeground = foregroundPartIds && new Set(foregroundPartIds);
    const isFairing = part => !forcedForeground?.has(part.id) && isFairingArtwork(part, fairingIds);
    const fairings = separateFairing ? staticParts.filter(isFairing) : [];
    const gimballedParts = new Set(gimbalPoints?.flatMap(point => gimbalArtworkRefs(point).map(({ id }) => id)));
    const orderedStaticParts = !forcedForeground && fairings.length ? layeredParts(staticParts, project.customLayerOrder) : [];
    const lastFairing = orderedStaticParts.findLastIndex(isFairing);
    const foreground = forcedForeground ? staticParts.filter(part => forcedForeground.has(part.id))
      : orderedStaticParts.slice(lastFairing + 1).filter(part => part.front === true && !gimballedParts.has(part.id));
    const separateIds = new Set([...fairings, ...foreground].map(part => part.id));
    const body = {
      ...project, parts: staticParts.filter(part => !separateIds.has(part.id)),
      fairingRoleIds: fairingIds,
      components: components.filter(component => !owners.has(component.id)),
      groups: (project.groups ?? []).filter((group) => !dynamicParts.has(group.memberIds[0])),
    };

    const plans = [];
    function planArtwork(subject, hinge, includeHinge = false, fairingsBehind = false) {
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
      const plan = {
        subject, angle, hinge, fairingsBehind,
        minX: Math.min(b.minX, pivot?.x ?? b.minX), minY: Math.min(b.minY, pivot?.y ?? b.minY),
        maxX: Math.max(b.maxX, pivot?.x ?? b.maxX), maxY: Math.max(b.maxY, pivot?.y ?? b.maxY),
      };
      plans.push(plan);
      return plan;
    }

    function layout(plan, pixelsPerMeter) {
      const left = Math.floor(plan.minX * pixelsPerMeter) - 1;
      const bottom = Math.floor(plan.minY * pixelsPerMeter) - 1;
      const right = Math.ceil(plan.maxX * pixelsPerMeter) + 1;
      const top = Math.ceil(plan.maxY * pixelsPerMeter) + 1;
      return { left, bottom, right, top, width: right - left, height: top - bottom };
    }

    async function draw(plan) {
      const { subject, angle, hinge, fairingsBehind } = plan;
      const { left, bottom, right, top, width, height } = layout(plan, density);
      await renderer.readyFor(subject);
      const canvas = document.createElement("canvas");
      canvas.width = width;
      canvas.height = height;
      const context = canvas.getContext("2d");
      if (!context) throw new Error("无法创建贴图画布");
      if (angle) {
        // SFS scales sprite-local X. The pre-rotated sprite uses it as the fold normal.
        const x = hinge.x * density - left, y = top - hinge.y * density;
        context.translate(x, y);
        context.rotate(-angle);
        context.translate(-x, -y);
      }
      renderer.draw(context, subject, {
        originX: -left, originY: top, scale: density, rasterDensity: density, export: true, fairingsBehind,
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
        const plan = planArtwork({ ...body, parts, resolvedInstances: true });
        if (plan) gimbalLayers.push({ pointIndex, plan });
      }
    } else if (includeBody) {
      staticArt = planArtwork(body);
    }
    const tracks = [];
    for (const track of motions) {
      const component = byId.get(track.componentId);
      const members = component && componentProject(project, component, followers.get(component.id));
      if (!members?.parts.length) throw new Error("每块活动翼板至少需要一个油箱");
      for (const { subject, hinge, name, mirrorAxis } of trackArtwork(members, component, track)) {
        const plan = planArtwork(subject, hinge, includeHinges);
        if (plan) tracks.push({ plan, componentId: component.id, name, hinge, mirrorAxis });
      }
    }
    let fairingArtwork;
    if (includeBody && fairings.length) {
      const subject = { ...body, parts: fairings };
      fairingArtwork = {
        exterior: planArtwork(subject),
        interior: planArtwork(subject, undefined, false, true),
      };
    }
    const foregroundArt = includeBody && foreground.length ? planArtwork({ ...body, parts: foreground }) : null;
    function fits(candidate) {
      let usedPixels = 0;
      return plans.every(plan => {
        const size = layout(plan, candidate);
        usedPixels += size.width * size.height;
        return rasterFits(size) && usedPixels <= PACK_PART_PIXEL_LIMIT;
      });
    }
    density = fitDensity ? fitExportDensity(density, fits) : (fits(density) ? density : 0);
    if (!density) throw new Error("零件贴图超出可导出范围");

    const rendered = new Map();
    for (const plan of plans) rendered.set(plan, await draw(plan));
    const complete = ({ plan, ...metadata }) => ({ ...rendered.get(plan), ...metadata });
    return {
      pixelsPerMeter: density,
      body: rendered.get(staticArt) ?? null,
      tracks: tracks.map(complete),
      gimbalLayers: gimbalLayers.map(complete),
      ...(fairingArtwork ? { fairingArtwork: {
        exterior: rendered.get(fairingArtwork.exterior),
        interior: rendered.get(fairingArtwork.interior),
      } } : {}),
      foregroundArt: rendered.get(foregroundArt) ?? null,
    };
  }

  async function packArtwork(project, animation, pixelsPerMeter, includeBody, gimbalPoints, separateFairing = false,
    foregroundPartIds, motionControls = []) {
    const art = await renderSolarAssets(project, pixelsPerMeter, includeBody, true, gimbalPoints, separateFairing,
      foregroundPartIds, { fitDensity: true });
    const record = ({ canvas, bounds }) => ({ image: canvas.toDataURL("image/png"), bounds });
    const poses = animation && bakeAnimation(animation);
    const authoredTracks = new Map(animation?.tracks.map(track => [track.componentId, track]));
    for (const control of motionControls) {
      for (const [trackId, frames] of bakeAnimation(control.animation)) poses.set(trackId, frames);
    }
    return {
      pixelsPerMeter: art.pixelsPerMeter,
      body: art.body && record(art.body),
      ...(art.foregroundArt ? { foregroundArtwork: record(art.foregroundArt) } : {}),
      ...(art.fairingArtwork ? { fairingArtwork: {
        exterior: record(art.fairingArtwork.exterior), interior: record(art.fairingArtwork.interior),
      } } : {}),
      ...(art.gimbalLayers.length ? { gimbalArtworkLayers: art.gimbalLayers.map(layer =>
        ({ pointIndex: layer.pointIndex, ...record(layer) })) } : {}),
      ...(motionControls.length ? { motionControls: motionControls.map(({ id, name, animation, zones }) => ({
        id, name, zones, duration: animation.duration, trackIndices: art.tracks.flatMap(({ componentId }, index) =>
          animation.tracks.some(track => track.componentId === componentId) ? [index] : []),
      })) } : {}),
      tracks: art.tracks.map((item) => {
        const track = authoredTracks.get(item.componentId);
        const frames = poses.get(track.componentId);
        const { hinge, mirrorAxis } = item;
        const sideAngle = hinge.hingeType === "fold" ? 0 : hinge.axisAngle;
        const sideFaces = track.extrusion ? extrusionEdges(item, hinge.extrusionSide, sideAngle).map(edge => ({
          x0: edge.x0 - hinge.x, y0: edge.y0 - hinge.y, x1: edge.x1 - hinge.x, y1: edge.y1 - hinge.y,
          color: edge.color,
        })) : [];
        return { ...record(item), name: item.name, hinge: { x: hinge.x, y: hinge.y },
          ...(sideFaces.length ? { sideFaces } : {}),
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
    const solar = project.components?.find(component => !component.parentId && component.gameModules?.solar);
    const art = await packArtwork(project, animation, pixelsPerMeter, includeBody, undefined, Boolean(solar));
    if (solar) {
      return requestNativePack({
        format: "sfs-assembly-parts-v1", name: project.name, pixelsPerMeter: art.pixelsPerMeter,
        parts: [{ id: solar.id, name: project.name, ...art, duration: animation.duration,
          activation: { solar: activationSpec(solar, "solar", solar.gameModules.solar, activationMirrors(project)) } }],
      });
    }
    return requestNativePack({
      format: "sfs-solar-animation-v1", name: project.name, duration: animation.duration,
      ...art,
    });
  }

  function auxiliaryDockingPart(component, face, index, density) {
    const half = face.width / 2;
    const depth = .1;
    const rear = { start: { x: -half, y: 0 }, end: { x: half, y: 0 } };
    const front = { start: { x: -half, y: depth }, end: { x: half, y: depth }, normal: { x: 0, y: 1 } };
    const collision = [rear.start, rear.end, front.end, front.start];
    const canvas = document.createElement("canvas");
    canvas.width = Math.ceil(face.width * density);
    canvas.height = Math.ceil(depth * density);
    const ctx = canvas.getContext("2d");
    const finish = ctx.createLinearGradient(0, 0, canvas.width, 0);
    finish.addColorStop(0, "#5d6872");
    finish.addColorStop(.45, "#d9e2e8");
    finish.addColorStop(1, "#5d6872");
    ctx.fillStyle = finish;
    ctx.fillRect(0, 0, canvas.width, canvas.height);
    return {
      id: component.id + ":dock:" + contourEdgeKey(face.ref),
      name: component.name + " · 对接口 " + index,
      pixelsPerMeter: density, mass: .01,
      body: { image: canvas.toDataURL("image/png"), bounds: { minX: -half, minY: 0, maxX: half, maxY: depth } },
      systems: { docking: { edge: front } },
      attachments: { snaps: [{ x: 0, y: 0 }], edges: [rear] },
      activation: { docking: [collision] },
      collision,
    };
  }

  async function buildAssemblyPackParts(source, component, pixelsPerMeter, family) {
    const modules = component.gameModules ?? {};
    if (modules.escapeTower && ![modules.escapeTower, modules.separator].every(module =>
      module?.activation?.length && moduleActivationMode(module) === "custom")) {
      throw new Error("请分别框选逃逸点火区和塔底分离区");
    }
    family ??= modules.solar ? solarComponentFamily(source, component) : [component];
    const project = componentProject(source, component, family);
    if (!project.parts.length) throw new Error("请先为这个装配零件添加油箱");
    const systems = {}, activation = {};
    const mirrors = activationMirrors(project);
    const dockingFaces = resolveDockingFaces(project, component);
    for (const [kind, module] of Object.entries(modules)) {
      const { activation: _closed, activationOpen: _open, activationAreas: _areas, activationAreaMirrors: _mirrors,
        activationMode: _mode, ...parameters } = module;
      if (kind === "heatShield") systems[kind] = { heatTolerance: parameters.tolerance };
      else if (kind === "docking") {
        const face = dockingFaces[0];
        if (!face) throw new Error("请先为对接模块选择一条对接边");
        if (face.width < MIN_DOCKING_WIDTH - 1e-8) throw new Error("对接边至少需要 0.05 m");
        const { start, end, normal } = face;
        systems[kind] = { edge: { start, end, normal } };
      } else if (kind === "engine") {
        const { gimbalAngle, gimbalPoints, activationGroups, ...engine } = parameters;
        if (engine.mount) engine.mount = toComponentWorld(component, engine.mount);
        if (gimbalPoints?.length) {
          engine.gimbal = {
            maxAngle: gimbalAngle ?? DEFAULT_GIMBAL_ANGLE,
            points: gimbalPoints.map(point => {
              const pivot = toComponentWorld(component, point);
              const exit = point.exit && toComponentWorld(component, point.exit);
              return { ...pivot, ...(exit ? { exitX: exit.x, exitY: exit.y } : {}),
                ...(point.width !== undefined ? { width: point.width } : {}) };
            }),
          };
        }
        if (activationGroups?.length) {
          const count = gimbalPoints?.length ?? 0;
          const assigned = activationGroups.reduce((total, group) => total + group.pointIndices.length, 0);
          if (assigned !== count) throw new Error("请先为每个喷口分配发动机组");
          engine.groups = activationGroups.map(({ id, name, pointIndices, zones }) => {
            if (!pointIndices.length || !zones.length) throw new Error(`请为「${name}」分配喷口并框选激活区`);
            return { id, name, pointIndices, thrust: engine.thrust * pointIndices.length / count,
              activation: zones.map(points => activationToWorld(component, points)) };
          });
        }
        systems[kind] = engine;
      } else if (kind === "parachute") {
        systems[kind] = { ...parameters,
          ...(parameters.position ? { position: toComponentWorld(component, parameters.position) } : {}) };
      } else if (kind === "rcs" && parameters.nozzles) {
        systems[kind] = { ...parameters, nozzles: parameters.nozzles.map(nozzle => {
          const direction = toComponentWorld(component, { x: nozzle.dx, y: nozzle.dy });
          return { ...nozzle, ...toComponentWorld(component, nozzle),
            dx: direction.x - component.x, dy: direction.y - component.y };
        }) };
      } else if (kind === "escapeTower") {
        const { position, exhausts, ...escape } = parameters;
        systems[kind] = { ...escape,
          ...(position ? { position: toComponentWorld(component, position) } : {}),
          ...(exhausts ? { exhausts: exhausts.map(nozzle => ({ ...nozzle, ...toComponentWorld(component, nozzle),
            angle: (nozzle.angle ?? 0) + component.rotation })) } : {}) };
      } else if (kind === "separator" && parameters.position) {
        systems[kind] = { ...parameters, position: toComponentWorld(component, parameters.position) };
      } else if (kind === "fairing") {
        if (module.jettison) systems.fairing = {};
      } else if (kind !== "solar") systems[kind] = parameters;
      if (isInteractiveModule(kind, module) && !(kind === "engine" && module.activationGroups?.length)) {
        const spec = activationSpec(component, kind, module, mirrors);
        if (spec) activation[kind] = spec;
      }
    }
    const { origin, collision, collisionPieces, recoveryContact, foregroundSort, foregroundPartIds, motionControls: controls,
      ...geometry } = component.packGeometry ?? {};
    let animation;
    let motionControls;
    project.animation = scopedAnimation(source, family);
    if (modules.solar || project.animation?.tracks.length) {
      const authored = effectiveAnimation(project, project.animation);
      if (!sequenceSteps(authored).length) throw new Error("请先设置太阳翼铰链和执行步骤");
      animation = resolveSequence(authored);
      if (controls?.length) {
        motionControls = controls.map(({ id, name, trackIds, zones }) => {
          const scope = scopedAnimation({ ...project, animation: authored }, trackIds.map(id => ({ id })));
          if (!scope || scope.tracks.length !== trackIds.length || !sequenceSteps(scope).length) {
            throw new Error(`「${name}」缺少已配置执行步骤的动画轨道`);
          }
          return { id, name, animation: resolveSequence(scope),
            zones: zones.map(points => activationToWorld(component, points)) };
        });
        delete activation.solar;
      }
    }
    const attachments = component.attachments || dockingFaces.length > 1 ? {
      snaps: (component.attachments?.snaps ?? []).map(point => toComponentWorld(component, point)),
      edges: resolveAttachmentEdges(project, component).filter(Boolean).map(({ start, end, normal, nativeWithoutNormal }) =>
        ({ start, end, ...(nativeWithoutNormal ? {} : { normal }) })),
    } : undefined;
    for (const { start, end } of dockingFaces.slice(1)) {
      const center = { x: (start.x + end.x) / 2, y: (start.y + end.y) / 2 };
      if (attachments.snaps.some(({ x, y }) => Math.hypot(x - center.x, y - center.y) <= .001)) continue;
      if (attachments.snaps.length >= MAX_ATTACHMENT_ITEMS) throw new Error("安装附加对接口需要可用的吸附点");
      attachments.snaps.push(center);
    }
    const recovery = source.recoveryCable;
    const gantry = component.id === recovery?.shipComponentId &&
      family.find(item => item.id === recovery.cableComponentId);
    const foregroundParts = foregroundSort === undefined ? gantry?.memberIds
      : foregroundPartIds ?? project.parts.map(part => part.id);
    const art = await packArtwork(project, animation, pixelsPerMeter, true, modules.engine?.gimbalPoints, true,
      foregroundParts, motionControls);
    if (systems.fairing && (!art.fairingArtwork || art.body || art.foregroundArtwork || art.tracks.length ||
        Object.keys(modules).length > 1)) {
      throw new Error("点击抛离需要独立的整流罩装配，请把罩内零件和其他游戏功能放在各自的装配中");
    }
    const bodySort = modules.separator && project.parts.every(part => part.front === true) ? 2 : undefined;
    const worldPolygon = points => points.map(point => toComponentWorld(component, point));
    let contact;
    if (recoveryContact) {
      const { role, trackId, boxes, mountOnly } = recoveryContact;
      contact = { role, boxes: boxes.map(box => ({ ...toComponentWorld(component, box),
        width: box.width, height: box.height, rotation: component.rotation })),
        ...(mountOnly ? { mountOnly } : {}) };
      if (role === "hook") {
        const control = motionControls?.find(group => group.animation.tracks.some(item => item.componentId === trackId));
        const track = (control?.animation ?? animation)?.tracks.find(item => item.componentId === trackId);
        const deployed = track?.keys.at(-1);
        const motionKey = track?.keys.findLast(key => ["x", "y", "rotation", "scaleX", "visible"]
          .some(field => key[field] !== deployed[field]));
        if (!deployed?.visible || !motionKey) throw new Error("挂索碰撞需要一段抓钩展开动画");
        contact.deployAt = track.keys[track.keys.indexOf(motionKey) + 1].t;
        if (control) contact.motionControlId = control.id;
      }
    }
    const body = { id: component.id, name: project.name, ...art, systems, activation,
        ...(art.foregroundArtwork && (foregroundSort !== undefined || gantry)
          ? { foregroundSort: foregroundSort ?? RECOVERY_GANTRY_SORT } : {}),
        ...(bodySort === undefined ? {} : { bodySort }),
        ...geometry,
        ...(origin ? { origin: toComponentWorld(component, origin) } : {}),
        ...(collision ? { collision: worldPolygon(collision) } : {}),
        ...(collisionPieces ? { collisionPieces: collisionPieces.map(worldPolygon) } : {}),
        ...(contact ? { recoveryContact: contact } : {}),
        ...(attachments ? { attachments } : {}),
        ...(animation ? { duration: animation.duration } : {}) };
    return [body, ...dockingFaces.slice(1).map((face, index) =>
      auxiliaryDockingPart(component, face, index + 2, pixelsPerMeter))];
  }

  function packScopes(source) {
    const components = source.components ?? [];
    const byId = new Map(components.map(component => [component.id, component]));
    const trackRoots = new Map();
    for (const { componentId } of source.animation?.tracks ?? []) {
      let root = byId.get(componentId);
      while (root?.parentId && !root.gameModules?.solar && byId.has(root.parentId)) root = byId.get(root.parentId);
      if (root) trackRoots.set(componentId, root.id);
    }
    const rootIds = new Set(trackRoots.values());
    const owners = animatedComponentOwners(source);
    const recovery = source.recoveryCable;
    const recoveryShipId = byId.get(recovery?.cableComponentId)?.parentId === recovery?.shipComponentId
      && byId.has(recovery?.shipComponentId) ? recovery.shipComponentId : undefined;
    const scopes = new Map();
    const byMember = new Map();
    for (const item of components) {
      const id = recoveryShipId && item.id === recovery.cableComponentId ? recoveryShipId :
        rootIds.has(item.id) ? item.id : trackRoots.get(owners.get(item.id)) ?? item.id;
      const scope = scopes.get(id) ?? { component: byId.get(id), family: [] };
      scope.family.push(item);
      scopes.set(id, scope);
      byMember.set(item.id, scope);
    }
    const assigned = new Set(components.flatMap(component => component.memberIds));
    const loose = source.parts.filter(part => !assigned.has(part.id));
    if (loose.length) {
      let id = "editor-loose-artwork";
      while (byId.has(id)) id += "-";
      const component = keepProjectMirrorAxis({ id, name: scopes.size ? "未编组零件" : source.name,
        x: 0, y: 0, rotation: 0, memberIds: loose.map(part => part.id) }, source);
      scopes.set(id, { component, family: [component] });
    }
    return { scopes: [...scopes.values()].filter(({ family }) => family.some(component => component.memberIds.length)), byMember };
  }

  async function buildScopedPack(selectedId) {
    viewport.cancel();
    const source = structuredClone(doc());
    const { scopes, byMember } = packScopes(source);
    const targets = selectedId ? scopes.filter(scope => scope === byMember.get(selectedId)) : scopes;
    if (!targets.length) throw new Error("当前范围没有可打包的零件。");
    const pixelsPerMeter = Number($("export-density").value);
    const authored = effectiveAnimation(source);
    const parts = [];
    for (const { component, family } of targets) {
      try {
        const configuredChild = family.find(item => item !== component && Object.keys(item.gameModules ?? {}).length);
        if (configuredChild) throw new Error(`活动子零件「${configuredChild.name}」带有独立游戏功能，请将它设为独立装配。`);
        const crossAssemblyHinge = authored?.tracks.find(track => track.parentId &&
          byMember.get(track.componentId)?.component === component && byMember.get(track.parentId)?.component !== component);
        if (crossAssemblyHinge) throw new Error("存在跨装配的父铰链，请把相关铰链移到同一个动画装配。");
        parts.push(...await buildAssemblyPackParts(source, component, pixelsPerMeter, family));
      } catch (error) {
        throw new Error(`「${component.name}」 ${error.message}`);
      }
    }
    return { format: "sfs-assembly-parts-v1", name: selectedId ? targets[0].component.name : source.name,
      pixelsPerMeter, parts };
  }

  async function exportGamePack() {
    const current = activeComponent();
    if (!current || exportingGamePack) return;
    exportingGamePack = true;
    try {
      viewport.cancel();
      const source = structuredClone(doc());
      const component = source.components.find(item => item.id === current.id);
      const pixelsPerMeter = Number($("export-density").value);
      const parts = await buildAssemblyPackParts(source, component, pixelsPerMeter);
      const payload = { format: "sfs-assembly-parts-v1", name: parts[0].name, pixelsPerMeter, parts };
      const notice = packDensityNotice(payload);
      const detail = await requestNativePack(payload);
      if (detail) message(notice ? detail + " · " + notice : detail);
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
        const components = originalComponents.map(({ memberIds, parentId, folderId, ...source }) => {
          const memberIdMap = new Map(memberIds.map(id => [id, copiesById.get(id).id]));
          const docking = source.gameModules?.docking;
          const edges = source.attachments?.edges ?? [];
          for (const face of [docking?.face, ...(docking?.faces ?? []), ...edges].filter(face => face?.partId)) {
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
    for (const child of children) {
      setComponentParent(project, child.id, component.parentId ?? null);
      if (component.folderId) setAssemblyFolder(project, child.id, component.folderId);
    }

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
    if (document.body.dataset.editorMode === "blueprint") return;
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
    const component = activeComponent();
    const ids = component ? componentSubtree(visibleProject(), component).flatMap(item => item.memberIds) : selectedPartIds();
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
    if (document.body.dataset.editorMode === "blueprint") return;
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
    connectionDiagnostics.update();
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

  function panelForMask() {
    const part = selection?.kind === "part" && selected();
    return part?.kind === "panel" ? part : undefined;
  }

  function selectedPanelMask(panel) {
    return panel && panelMaskSelection?.partId === panel.id
      ? panel.panelMasks?.[panelMaskSelection.selectedIndex] : undefined;
  }

  function refreshPanelMaskControls(panel) {
    const visible = Boolean(panel && canvasPart());
    if (panelMaskPlacement && (panelMaskPlacement !== panel?.id || !visible)) panelMaskPlacement = undefined;
    const mask = selectedPanelMask(panel);
    if (!mask) panelMaskSelection = undefined;
    if (!panel) return;
    const list = $("panel-mask-list");
    const count = panel.panelMasks?.length ?? 0;
    const placing = Boolean(panelMaskPlacement);
    const add = $("panel-mask-add");
    add.disabled = !placing && (!visible || count >= MAX_PANEL_MASKS);
    add.setAttribute("aria-pressed", String(placing));
    add.lastElementChild.textContent = placing ? "结束框选" : "添加矩形";
    $("panel-mask-hint").hidden = !placing;
    $("panel-mask-list-field").hidden = !count;
    if (list.options.length !== count + 1) {
      list.replaceChildren(new Option("选择矩形", ""), ...Array.from({ length: count }, (_, index) =>
        new Option("矩形 " + (index + 1), String(index))));
    }
    list.value = mask ? String(panelMaskSelection.selectedIndex) : "";
    $("panel-mask-fields").hidden = placing || !mask;
    if (mask && !placing) {
      for (const name of ["x", "y", "width", "height"]) $("panel-mask-" + name).value = mask[name];
    }
  }

  function cancelPanelMaskPlacement() {
    panelMaskPlacement = undefined;
    message("已结束蒙版框选");
  }

  function togglePanelMaskPlacement() {
    const panel = panelForMask();
    if (panelMaskPlacement) {
      viewport.cancel();
      return;
    }
    if (!panel || !canvasPart() || (panel.panelMasks?.length ?? 0) >= MAX_PANEL_MASKS) return;
    if (sequencePicking || hingePlacement?.sequence) sequenceEditor.cancelCapture();
    viewport.cancel();
    viewport.clearMeasure();
    options.tool = "select";
    panelMaskPlacement = panel.id;
    scene.focus({ preventScroll: true });
    message("拖出矩形保留区域 · 可连续框选 · Esc 结束");
    refresh();
  }

  function placePanelMask(rect) {
    const panel = panelForMask();
    if (!panel || panelMaskPlacement !== panel.id) return;
    const index = panel.panelMasks?.length ?? 0;
    if (index >= MAX_PANEL_MASKS) return;
    let mask;
    try { mask = normalizePanelMask(rect); }
    catch (error) { return message(error.message); }
    change(() => {
      (panel.panelMasks ??= []).push(mask);
      panelMaskSelection = { partId: panel.id, selectedIndex: index };
      if (index + 1 === MAX_PANEL_MASKS) panelMaskPlacement = undefined;
    }, "已添加蒙版矩形");
  }

  function refreshPanelControls(part) {
    const panel = part?.kind === "panel" ? part : null;
    $("panel-settings").hidden = !panel;
    refreshPanelMaskControls(panel);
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
    for (const type of ["rotate", "fold", "parallelogram"]) {
      const button = $("hinge-" + type);
      button.disabled = !hasSelection;
      button.setAttribute("aria-pressed", String(hingePlacement?.type === type));
    }
    $("viewport").dataset.tool = placementTool() ?? options.tool;
  }

  function placementTool() {
    if (panelMaskPlacement) return "panel-mask";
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
    if (placement.tool === "docking") {
      const module = component.gameModules.docking;
      const existing = resolveDockingFaces(doc(), component);
      if (existing.length >= MAX_ATTACHMENT_ITEMS) return message("此装配的对接边已满");
      const midpoint = ({ start, end }) => ({ x: (start.x + end.x) / 2, y: (start.y + end.y) / 2 });
      const center = midpoint(edge);
      if (existing.some(item => {
        const previous = midpoint(item);
        return Math.hypot(previous.x - center.x, previous.y - center.y) < MIN_ATTACHMENT_SNAP_SPACING - 1e-8;
      })) return message("这里已有对接口，请选择另一条轮廓边");
      edgePlacement = { ...placement, stage: "part" };
      change(() => {
        if (module.face || module.edge) (module.faces ??= []).push(face);
        else module.face = face;
      }, "已添加对接边，可继续选择零件");
      return;
    }
    edgePlacement = undefined;
    const properties = component.attachments ?? { snaps: [], edges: [] };
    const key = contourEdgeKey(face);
    const existing = properties.edges.findIndex(ref => ref.partId && contourEdgeKey(ref) === key);
    pickedAttachment = { componentId: component.id, type: "edge", index: existing < 0 ? properties.edges.length : existing };
    if (existing >= 0) {
      refresh();
      return message("这条边已设置为连接边");
    }
    change(() => { component.attachments = { ...properties, edges: [...properties.edges, face] }; }, "已添加连接边");
  }

  function removeDockingFace(index) {
    const module = activeComponent()?.gameModules?.docking;
    if (!module || !Number.isInteger(index) || index < 0 || index > (module.faces?.length ?? 0)) return;
    if (edgePlacement?.tool === "docking") viewport.cancel();
    change(() => {
      if (index === 0) {
        delete module.face;
        delete module.edge;
        if (module.faces?.length) {
          module.face = module.faces.shift();
          delete module.activation;
          delete module.activationMode;
        }
      } else module.faces.splice(index - 1, 1);
      if (!module.faces?.length) delete module.faces;
    }, "已移除对接边");
  }

  function activeDockingFaces() {
    const component = activeComponent();
    if (!component?.gameModules?.docking || modulesPanel.selectedKind() !== "docking" ||
        hiddenComponentIds(doc()).has(component.id)) return [];
    return resolveDockingFaces(doc(), component);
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
    const guides = partInstances(visibleProject())
      .filter(part => memberIds.has(part.id))
      .flatMap(dockingEdges);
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
    const activationGroups = engine.activationGroups?.map(group => ({ ...group,
      pointIndices: group.pointIndices.filter(item => item !== index).map(item => item - Number(item > index)),
    }));
    const selected = gimbalPointIndex(component);
    pickedGimbal = { componentId: component.id, index: Math.max(0, selected - Number(index < selected)) };
    const settings = normalizeGameModule("engine", { ...engine, gimbalPoints: points, activationGroups });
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
    const previewGroup = activeEngineGroup(component);
    const previewIndices = previewGroup && new Set(previewGroup.pointIndices);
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
        : bounds && { x: pivot.x, y: nozzleBottoms.get(index) ?? bounds.minY },
        explicitExit: Boolean(point.exit), width: point.width };
    });
    const choosingMembers = gimbalPlacement?.mode === "members";
    const angle = flamePreview && !choosingMembers ? gimbalPreview * (engine.gimbalAngle ?? DEFAULT_GIMBAL_ANGLE) : 0;
    const settings = engine.flame ?? {};
    const flames = !flamePreview ? [] : nozzles.length ? nozzles.filter((nozzle, index) =>
      nozzle.exit && (!previewIndices || previewIndices.has(index)))
      : bounds ? [{ exit: { x: (bounds.minX + bounds.maxX) / 2, y: bounds.minY } }] : [];
    if (previewIndices && artworkOwners) {
      for (const [key, index] of artworkOwners) if (!previewIndices.has(index)) artworkOwners.delete(key);
    }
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

  function activeEngineGroup(component = activeComponent()) {
    const groups = component?.gameModules?.engine?.activationGroups;
    return groups?.find(group => group.id === selectedEngineGroupId) ?? groups?.[0];
  }

  function updateEngineGroups(transform, description) {
    const component = activeComponent(), engine = component?.gameModules?.engine;
    if (!engine) return;
    try {
      const activationGroups = transform(engine.activationGroups ?? []);
      const normalized = normalizeGameModule("engine", { ...engine, activationGroups });
      change(() => { component.gameModules.engine = normalized; }, description);
    } catch (error) {
      refresh();
      message(error.message);
    }
  }

  function updateEngineGroup(groupId, transform, description) {
    updateEngineGroups(groups => groups.map(group => group.id === groupId ? transform(group) : group), description);
  }

  function addEngineGroup() {
    const engine = activeComponent()?.gameModules?.engine;
    if (!engine?.gimbalPoints?.length || (engine.activationGroups?.length ?? 0) >= MAX_ENGINE_GROUPS) return;
    viewport.cancel();
    const group = { id: createId(), name: "发动机组 " + ((engine.activationGroups?.length ?? 0) + 1),
      pointIndices: [], zones: [] };
    selectedEngineGroupId = group.id;
    selectedEngineZoneIndex = undefined;
    updateEngineGroups(groups => [...groups, group]);
  }

  function selectEngineGroup(groupId) {
    const group = activeComponent()?.gameModules?.engine?.activationGroups?.find(item => item.id === groupId);
    if (!group) return;
    if (activationPlacement?.groupId && activationPlacement.groupId !== groupId) viewport.cancel();
    selectedEngineGroupId = groupId;
    selectedEngineZoneIndex = group.zones.length ? 0 : undefined;
    refresh();
  }

  function renameEngineGroup(groupId, name) {
    updateEngineGroup(groupId, group => ({ ...group, name }));
  }

  function removeEngineGroup(groupId) {
    if (activationPlacement?.groupId === groupId) viewport.cancel();
    if (selectedEngineGroupId === groupId) {
      selectedEngineGroupId = selectedEngineZoneIndex = undefined;
    }
    updateEngineGroups(groups => groups.filter(group => group.id !== groupId), "已移除发动机组");
  }

  function assignEnginePoint(index, groupId) {
    if (!activeComponent()?.gameModules?.engine?.gimbalPoints?.[index]) return;
    updateEngineGroups(groups => groups.map(group => {
      const pointIndices = group.pointIndices.filter(item => item !== index);
      if (group.id === groupId) pointIndices.push(index);
      return { ...group, pointIndices: pointIndices.sort((a, b) => a - b) };
    }));
  }

  function selectEngineZone(groupId, index) {
    const group = activeEngineGroup();
    if (group?.id !== groupId || !group.zones[index]) return;
    if (activationPlacement?.groupId) viewport.cancel();
    selectedEngineZoneIndex = index;
    refresh();
  }

  function beginEngineZone(groupId, index) {
    const group = activeEngineGroup();
    if (group?.id !== groupId || (index == null ? group.zones.length >= MAX_ENGINE_GROUP_ZONES : !group.zones[index])) return;
    selectedEngineZoneIndex = index;
    startActivation("engine", "closed", groupId, index ?? undefined);
  }

  function removeEngineZone(groupId, index) {
    const group = activeEngineGroup();
    if (group?.id !== groupId || !group.zones[index]) return;
    if (activationPlacement?.groupId) viewport.cancel();
    selectedEngineZoneIndex = group.zones.length > 1 ? Math.min(index, group.zones.length - 2) : undefined;
    updateEngineGroup(groupId, item => ({ ...item, zones: item.zones.filter((_, offset) => offset !== index) }), "已移除激活区");
  }

  function beginRcsZone(index) {
    const rcs = activeComponent()?.gameModules?.rcs;
    const zones = rcsActivationAreas(rcs);
    if (!rcs || moduleActivationMode(rcs) !== "custom" ||
        (index == null ? zones.length >= MAX_RCS_ACTIVATION_AREAS : !zones[index])) return;
    selectedRcsZoneIndex = index;
    startActivation("rcs", "closed", undefined, index ?? undefined);
  }

  function selectRcsZone(index) {
    if (!rcsActivationAreas(activeComponent()?.gameModules?.rcs)[index]) return;
    if (activationPlacement?.kind === "rcs") viewport.cancel();
    selectedRcsZoneIndex = index;
    refresh();
  }

  function saveRcsZones(component, patch, index, description) {
    const next = normalizeGameModule("rcs", { ...component.gameModules.rcs, activationMode: "custom", ...patch });
    activationPlacement = undefined;
    selectedRcsZoneIndex = index;
    change(() => { component.gameModules.rcs = next; }, description);
  }

  function removeRcsZone(index) {
    const component = activeComponent(), zones = rcsActivationAreas(component?.gameModules?.rcs);
    if (!zones[index]) return;
    if (activationPlacement?.kind === "rcs") viewport.cancel();
    const remaining = zones.filter((_, offset) => offset !== index);
    const activationAreaMirrors = rcsActivationMirrors(component.gameModules.rcs)
      .filter(offset => offset !== index).map(offset => offset > index ? offset - 1 : offset);
    saveRcsZones(component, { activation: undefined, activationAreas: remaining, activationAreaMirrors },
      remaining.length ? Math.min(index, remaining.length - 1) : undefined, "已移除姿控激活区");
  }

  function startActivation(kind, state = "closed", groupId, zoneIndex) {
    const component = activeComponent();
    const module = component?.gameModules?.[kind];
    if (!module || !isInteractiveModule(kind, module)) return;
    if (hiddenComponentIds(doc()).has(component.id)) return message("请先显示此装配零件");
    const phase = kind === "solar" && state === "open" ? "open" : "closed";
    if (activationPlacement?.componentId === component.id && activationPlacement.kind === kind &&
        activationPlacement.phase === phase && activationPlacement.groupId === groupId && activationPlacement.zoneIndex === zoneIndex) {
      viewport.cancel();
      return;
    }
    if (sequencePicking || hingePlacement?.sequence) sequenceEditor.cancelCapture();
    viewport.cancel();
    activationPlacement = { componentId: component.id, kind, phase, groupId, zoneIndex };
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
    const local = activationToLocal(component, corners);
    if (placement.groupId) {
      const group = activeEngineGroup(component);
      if (group?.id !== placement.groupId) return;
      const zones = [...group.zones], index = placement.zoneIndex ?? zones.length;
      zones[index] = local;
      activationPlacement = undefined;
      selectedEngineZoneIndex = index;
      updateEngineGroup(group.id, item => ({ ...item, zones }), "已保存发动机组激活区");
      return;
    }
    try {
      const { kind, phase } = placement;
      if (kind === "rcs") {
        const rcs = component.gameModules.rcs;
        const zones = [...rcsActivationAreas(rcs)];
        const index = placement.zoneIndex ?? zones.length;
        const activationAreaMirrors = [...new Set([...rcsActivationMirrors(rcs), index])];
        zones[index] = local;
        saveRcsZones(component, { activation: undefined, activationAreas: zones, activationAreaMirrors },
          index, "已保存姿控激活区");
        return;
      }
      const module = normalizeGameModule(kind, {
        ...component.gameModules[kind], activationMode: "custom",
        [moduleActivationField(phase)]: local,
      });
      activationPlacement = undefined;
      change(() => { component.gameModules[kind] = module; }, "已保存激活区");
    } catch (error) {
      message(error.message);
    }
  }

  function activeZones() {
    return activationView?.zones ?? [];
  }

  function activationDraftZones(points) {
    const { groupId } = activationPlacement ?? {};
    if (groupId) {
      const index = activeComponent()?.gameModules?.engine?.activationGroups?.findIndex(group => group.id === groupId) ?? -1;
      return [{ points, highlighted: true, color: ENGINE_GROUP_COLORS[index % ENGINE_GROUP_COLORS.length] }];
    }
    const powered = activeComponent()?.gameModules?.escapeTower?.poweredJettison;
    const color = powered ? escapeActivationColors[activationPlacement?.kind] : undefined;
    return mirrorActivation(points, activationView?.mirrors ?? []).map((polygon, index) =>
      ({ points: polygon, mirrored: index > 0, highlighted: true, color }));
  }

  function activationContour(part) {
    const vertices = partContour(part), cap = pipeEndCap(part);
    const radians = part.rotation * Math.PI / 180;
    const cos = Math.cos(radians), sin = Math.sin(radians);
    const toWorld = ({ x, y }) => {
      const u = part.reflected ? -x : x;
      return { x: part.x + u * cos - y * sin, y: part.y + u * sin + y * cos };
    };
    const polygons = [vertices.map(toWorld)];
    if (cap) polygons.push(Array.from({ length: 24 }, (_, index) => {
      const angle = Math.PI * index / 12;
      return toWorld({ x: cap.x + cap.radius * Math.cos(angle), y: cap.y + cap.radius * Math.sin(angle) });
    }));
    return polygons.filter(points => points.length >= 3);
  }

  function solarActivationContours(project, motion, time, owners) {
    const movingParts = new Set(project.components.filter(component => owners.has(component.id)).flatMap(item => item.memberIds));
    const polygons = partInstances(project).filter(part => !movingParts.has(part.id)).flatMap(activationContour);
    const poses = sampleAnimation(motion, time);
    for (const track of motion.tracks) {
      const frame = poses.get(track.componentId);
      if (!frame.visible || (!frame.matrix && Math.abs(frame.scaleX) < 1e-8)) continue;
      const components = project.components.filter(component => owners.get(component.id) === track.componentId);
      const root = components.find(component => component.id === track.componentId);
      for (const { subject, hinge, mirrorAxis } of trackArtwork(componentProject(project, root, components), root, track)) {
        const pose = mirrorAxis ? mirrorHingeFrame(frame, track, hinge, mirrorAxis) : frame;
        for (const part of subject.parts) {
          for (const contour of activationContour(part)) {
            polygons.push(contour.map(({ x, y }) => {
              const offset = poseOffset(pose, x - hinge.x, y - hinge.y);
              return { x: pose.x + offset.x, y: pose.y + offset.y };
            }));
          }
        }
      }
    }
    return polygons;
  }

  function refreshActivationView() {
    const component = activeComponent();
    const kind = modulesPanel.selectedKind(), module = component?.gameModules?.[kind];
    activationView = undefined;
    if (!module || !isInteractiveModule(kind, module) || hiddenComponentIds(doc()).has(component.id)) return;
    if (kind === "engine" && module.activationGroups?.length) {
      const selected = activeEngineGroup(component);
      activationView = { zones: module.activationGroups.flatMap(({ id, zones }, groupIndex) => zones.flatMap((points, index) => {
        if (activationPlacement?.groupId === id && activationPlacement.zoneIndex === index) return [];
        return [{ points: activationToWorld(component, points),
          highlighted: id === selected?.id && index === selectedEngineZoneIndex,
          color: ENGINE_GROUP_COLORS[groupIndex % ENGINE_GROUP_COLORS.length] }];
      })) };
      return;
    }
    const solar = kind === "solar";
    const family = solar ? solarComponentFamily(doc(), component) : [component];
    const subject = componentProject(doc(), component, family);
    const mirrors = activationMirrors(subject);
    const view = activationView = { mirrors, zones: [] };
    if (kind === "rcs" && moduleActivationMode(module) === "custom" && rcsActivationAreas(module).length) {
      const redraw = activationPlacement?.kind === "rcs" ? activationPlacement.zoneIndex : undefined;
      view.zones = rcsActivationOutlines(component, module, mirrors, redraw, selectedRcsZoneIndex);
      return;
    }
    const spec = activationSpec(component, kind, module, mirrors);
    if (component.gameModules.escapeTower?.poweredJettison && escapeActivationColors[kind]) {
      for (const [action, color] of Object.entries(escapeActivationColors)) {
        const target = component.gameModules[action];
        if (!target || moduleActivationMode(target) !== "custom" || activationPlacement?.kind === action) continue;
        const polygons = action === kind ? spec : activationSpec(component, action, target, mirrors);
        if (Array.isArray(polygons)) {
          view.zones.push(...polygons.map(points => ({ points, highlighted: action === kind, color })));
        }
      }
      return;
    }
    const time = activationState === "open" ? 1 : 0;
    let motion, owners;
    if (solar) {
      subject.animation = scopedAnimation(doc(), family);
      if (subject.animation?.tracks.length) {
        owners = animatedComponentOwners(subject);
        motion = resolveSequence(effectiveAnimation(subject));
      }
    }
    if (!spec && kind === "docking") {
      const face = resolveDockingFace(doc(), component);
      if (face) {
        const inset = point => ({ x: point.x - .28 * face.normal.x, y: point.y - .28 * face.normal.y });
        view.zones = [{ points: [face.start, face.end, inset(face.end), inset(face.start)], highlighted: true }];
      }
    } else if (!spec || spec.wholePart) {
      const shapes = motion ? solarActivationContours(subject, motion, time, owners)
        : partInstances(subject).flatMap(activationContour);
      view.zones = shapes.map(points => ({ points, whole: true, highlighted: true }));
    } else {
      const shapes = solar ? spec[activationState] : spec;
      view.zones = shapes.map((points, index) => ({ points, mirrored: index > 0, highlighted: true }));
    }
    if (!motion) return;

    const dynamicParts = new Set(family.filter(item => owners.has(item.id)).flatMap(item => item.memberIds));
    const key = JSON.stringify([subject.parts, subject.groups, subject.symmetry, subject.customLayerOrder,
      subject.decalsOnTop, subject.animation, subject.components.map(({ id, memberIds, parentId, x, y, rotation, symmetry }) =>
        [id, memberIds, parentId, x, y, rotation, symmetry])]);
    if (solarActivationArt?.key !== key) {
      const entry = { key, painters: [] };
      solarActivationArt = entry;
      entry.ready = renderSolarAssets(structuredClone(subject), 64, false).then(art => {
        entry.painters = [solarPosePainter(art, motion, 0), solarPosePainter(art, motion, 1)];
      }).catch(error => { console.warn("无法生成太阳能板状态预览", error); });
    }
    const entry = solarActivationArt;
    const setArtwork = () => {
      if (activationView !== view || !entry.painters[time]) return;
      view.artwork = { dynamicParts, paint: entry.painters[time] };
      viewport?.redraw();
    };
    if (entry.painters.length) setArtwork();
    else entry.ready.then(setArtwork);
  }

  function cancelHingePlacement() {
    if (!hingePlacement) return;
    const { sequence } = hingePlacement;
    hingePlacement = undefined;
    refreshHingeControls();
    message("已取消铰链放置");
    if (sequence) sequenceEditor.cancelCapture();
  }

  function armHingePlacement(type, ids, sequence = false, ownerId) {
    cancelActivation();
    cancelEdgePlacement();
    cancelSnapPlacement();
    cancelParachutePlacement();
    cancelGimbalPlacement();
    hingePlacement = { type, ids, sequence, ownerId };
    options.tool = "select";
    const hint = {
      rotate: "在画布上点击旋转锚点 · Alt 暂停吸附 · Esc 取消",
      fold: "沿接缝拖一条翻折线 · Shift 锁定水平或垂直 · Alt 暂停吸附 · Esc 取消",
      move: "从初始位置拖向最终位置，保留已填的最终偏移 · Shift 锁定方向 · Alt 暂停吸附 · Esc 取消",
      parallelogram: "在画布上拖出参考矩形，底边是转轴 · Alt 暂停吸附 · Esc 取消",
    };
    message(hint[type]);
    scene.focus({ preventScroll: true });
    refresh();
  }

  function beginHingePlacement(type) {
    const ids = [...selectedPartIds()];
    const owner = selectedAnimationAssembly();
    const pressed = hingePlacement?.type === type && !hingePlacement.sequence;
    if (sequencePicking || hingePlacement?.sequence) sequenceEditor.cancelCapture();
    viewport.cancel();
    if (!pressed && ids.length) {
      sequenceEditor.close();
      armHingePlacement(type, ids, false, owner?.id);
    }
  }

  function componentForSelection(project, ids) {
    const members = new Set(ids);
    return project.components?.find(item => item.memberIds.length === members.size &&
      item.memberIds.every(id => members.has(id)));
  }

  function defineHinge(project, ids, { type, x, y, ...geometry }, stationary = false, ownerId) {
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
      const label = type === "move" ? "活动件 " : "翼板 ";
      let index = 1;
      while (names.has(label + index)) index++;
      component = componentFromParts(label + index, parts, project);
      component.memberIds = [];
      if (ownerId) component.parentId = ownerId;
      components.push(component);
      transferPartMembership(project, ids, component.id);
    }

    const track = newTrack(component, type === "move" ? component.x : x, type === "move" ? component.y : y, {
      ...((type === "fold" || type === "parallelogram") && original?.hingeType === type ? {
        direction: original.direction, stretch: original.stretch,
        extrusion: original.extrusion, extrusionSide: original.extrusionSide,
      } : {}),
      ...(type === "parallelogram" && original?.hingeType !== type ? { extrusion: DEFAULT_HINGE_EXTRUSION } : {}),
      ...geometry, hingeType: type,
    });
    const current = project.animation ?? animation;
    const tracks = current.tracks;
    if (original) {
      track.parentId = original.parentId;
      if (original.fixedToBody) track.fixedToBody = true;
      const sameType = (original.hingeType ?? "rotate") === type;
      track.keys = sameType ? original.keys : original.keys.map(({ t, x, y, visible }) => ({
        t, x, y, visible, scaleX: 1, rotation: type === "rotate" ? 90 * (1 - t) : type === "parallelogram" ? 90 * t : 0,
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
    const { type, ids, sequence, ownerId } = placement;
    const hinge = { ...start, type };
    if (type === "move") {
      if (!end) return;
      hinge.dx = tidy(end.x - start.x);
      hinge.dy = tidy(end.y - start.y);
      if (!hinge.dx && !hinge.dy) return message("在画布上拖出移动方向和距离");
    } else if (type === "fold") {
      if (!end) return;
      const dx = end.x - start.x, dy = end.y - start.y;
      const length = Math.hypot(dx, dy);
      if (length < .005) return message("请拖出一条长度大于 0.005 m 的翻折线");
      hinge.x += dx / 2;
      hinge.y += dy / 2;
      hinge.axisAngle = Math.atan2(dy, dx) * 180 / Math.PI;
      hinge.axisLength = length;
    } else if (type === "parallelogram") {
      if (!end) return;
      const rectWidth = Math.abs(end.x - start.x), rectHeight = Math.abs(end.y - start.y);
      if (rectWidth < .005 || rectHeight < .005) return message("参考矩形的宽和高都需至少 0.005 m");
      Object.assign(hinge, { x: (start.x + end.x) / 2, y: Math.min(start.y, end.y),
        axisAngle: 0, rectWidth, rectHeight });
    }
    if (sequence) {
      hingePlacement = undefined;
      sequenceAssemblyId = undefined;
      sequenceEditor.acceptHinge(hinge);
      refresh();
      return;
    }
    const project = history.snapshot;
    let component;
    try {
      component = defineHinge(project, ids, hinge, false, ownerId);
    } catch (error) {
      message(error.message);
      return;
    }
    hingePlacement = undefined;
    change(() => {
      history.replace(project);
      selectComponent(component);
    }, ({ rotate: "已放置旋转锚点", fold: "已放置翻折线", parallelogram: "已设置平行四边形铰链" })[type]);
    solarEditor.open(component.id, 1, false, animationAssembly(project, component.id)?.id);
  }

  function sequenceSelection(ids) {
    const project = doc();
    const component = componentForSelection(project, ids);
    const track = project.animation?.tracks.find(item => item.componentId === component?.id);
    return { ids, track };
  }

  function acceptSequenceSelection() {
    if (!sequencePicking) {
      if (sequenceEditor?.inlineActive && !multiAssemblyIds.length && selection?.kind !== "component") {
        const { ids, track } = sequenceSelection(selectedPartIds());
        sequenceEditor.updateInlineSelection(ids, track);
      }
      return;
    }
    const picked = selectedPartIds();
    const scope = animationScope(doc(), sequenceAssemblyId);
    const ids = picked.filter(id => scope?.partIds.has(id));
    if (!ids.length) {
      return message("请选择「" + (scope?.component.name ?? "当前装配零件") + "」内的活动零件");
    }
    if (ids.length !== picked.length) applySelection(ids);
    options.tool = "select";
    const { track } = sequenceSelection(ids);
    sequenceEditor.acceptSelection(ids, track);
    sequencePicking = sequenceAssemblyId = undefined;
  }

  function leaveSequenceCanvas() {
    const picking = sequencePicking;
    sequencePicking = sequenceAssemblyId = undefined;
    const placing = hingePlacement?.sequence;
    if (placing) hingePlacement = undefined;
    if (picking || placing) viewport.cancel();
    if (picking && options.tool === "box") setTool("select", false);
  }

  function requestSequenceSelection(mode, ownerId) {
    viewport.cancel();
    sequenceAssemblyId = ownerId;
    sequencePicking = mode;
    setTool(mode === "box" ? "box" : "select");
    message(mode === "box" ? "框选当前动作组内要一起动作的零件 · Esc 返回步骤"
      : "点选当前动作组内的零件 · Esc 返回步骤");
    scene.focus({ preventScroll: true });
  }

  function editHingeSteps(project, steps) {
    const { animation } = project;
    if (!animation) throw new Error("请先为步骤设置铰链");
    project.animation = normalizeAnimation({ ...animation, sequence: { steps } }, project.components ?? []);
  }

  function replaceAnimationGroupSteps(project, scope, replacements, steps = sequenceSteps(project.animation)) {
    const belongs = step => scope.componentIds.has(step.componentId);
    let index = steps.findIndex(belongs);
    if (index < 0) index = steps.length;
    // Insert at a phase boundary so another assembly's simultaneous actions stay together.
    while (index > 0 && steps[index]?.withPrevious) index--;
    const other = step => !belongs(step);
    editHingeSteps(project, [
      ...filterSequenceSteps(steps.slice(0, index), other),
      ...replacements,
      ...filterSequenceSteps(steps.slice(index), other),
    ]);
  }

  function prepareHingeStep(draft, ownerId) {
    const project = history.snapshot;
    const scope = animationScope(project, ownerId);
    if (!scope) throw new Error("请先选择一个装配零件");
    const implicitOrder = !project.animation?.sequence;
    const prior = sequenceSteps(project.animation);
    if (draft.id && !scope.steps.some(item => item.id === draft.id)) throw new Error("该步骤已变更，请重新选择");
    if (draft.partIds.some(id => !scope.partIds.has(id))) throw new Error("活动零件必须属于当前动作组");
    const targetId = draft.hinge ? componentForSelection(project, draft.partIds)?.id : draft.componentId;
    if (draft.append && prior.some(step => step.componentId === targetId && step.mode === "track")) {
      throw new Error("所选铰链正在使用关键帧。要添加多步动作，请先将原动作改为按角度执行。");
    }
    const component = draft.hinge ? defineHinge(project, draft.partIds, draft.hinge, true, scope.component.id)
      : project.components?.find(item => item.id === draft.componentId && item.memberIds.length);
    const updatedScope = animationScope(project, ownerId);
    if (!updatedScope.componentIds.has(component?.id)) throw new Error("请选择当前动作组内的铰链");
    const track = component && project.animation?.tracks.find(item => item.componentId === component.id);
    if (!track) throw new Error("请为所选零件设置铰链");
    if ((track.hingeType === "fold" || track.hingeType === "parallelogram") && draft.hingeOptions) {
      Object.assign(track, draft.hingeOptions);
    }
    const trackIds = new Set(project.animation.tracks.map(item => item.componentId));
    const canonical = project.animation.sequence?.steps ?? filterSequenceSteps(prior, item => trackIds.has(item.componentId));
    const steps = filterSequenceSteps(canonical, item => updatedScope.componentIds.has(item.componentId));
    const replaceId = draft.id ?? (implicitOrder && !draft.append
      ? steps.find(item => item.componentId === component.id)?.id : undefined);
    const at = steps.findIndex(item => item.id === replaceId);
    const { dx, dy, fromX, fromY, toX, toY } = draft;
    const movement = fromX === undefined ? { dx, dy } : { fromX, fromY, toX, toY };
    const step = { id: replaceId ?? createId(), componentId: component.id, duration: draft.duration,
      ...(draft.withPrevious ? { withPrevious: true } : {}),
      ...(draft.mode === "track" ? { mode: "track" } : draft.mode === "move" ? { mode: "move", ...movement }
        : { fromAngle: draft.startAngle, toAngle: draft.targetAngle }) };
    const index = at < 0 ? steps.length : at;
    steps[index] = step;
    replaceAnimationGroupSteps(project, updatedScope, steps, canonical);
    return { project, component, id: step.id };
  }

  function saveHingeStep(draft, ownerId) {
    const { project, component, id } = prepareHingeStep(draft, ownerId);
    change(() => {
      history.replace(project);
      selectComponent(component);
    }, draft.id ? "已更新动作步骤" : "已添加动作步骤");
    return id;
  }

  function previewHingeDraft(draft, ownerId) {
    const { project, component, id } = prepareHingeStep(draft, ownerId);
    const { steps } = animationScope(project, ownerId);
    const index = steps.findIndex(step => step.id === id);
    const timing = sequenceTiming(steps);
    const { start } = timing[index];
    const end = timing.findLast(entry => entry.start === start).elapsed;
    const total = timing.at(-1).elapsed;
    solarEditor.openDraft(project, component.id, { from: start / total, to: end / total, stepIndex: index, ownerId });
  }

  function moveHingeStep(id, offset, ownerId) {
    const project = history.snapshot;
    const scope = animationScope(project, ownerId);
    if (!scope) return;
    const { steps } = scope;
    const at = steps.findIndex(item => item.id === id);
    const to = at + offset;
    if (at < 0 || to < 0 || to >= steps.length) return;
    const { withPrevious: atSync, ...atFields } = steps[at];
    const { withPrevious: toSync, ...toFields } = steps[to];
    steps[at] = { ...toFields, ...(atSync ? { withPrevious: true } : {}) };
    steps[to] = { ...atFields, ...(toSync ? { withPrevious: true } : {}) };
    replaceAnimationGroupSteps(project, scope, steps);
    change(() => { history.replace(project); }, "已调整铰链步骤顺序");
  }

  function moveActionPhase(id, offset, ownerId) {
    const project = history.snapshot;
    const scope = animationScope(project, ownerId);
    if (!scope) return;
    const phases = sequencePhases(scope.steps);
    const index = phases.findIndex(phase => phase.some(step => step.id === id));
    const target = index + offset;
    if (index < 0 || target < 0 || target >= phases.length) return;
    [phases[index], phases[target]] = [phases[target], phases[index]];
    replaceAnimationGroupSteps(project, scope, phases.flat());
    change(() => { history.replace(project); }, "已调整动作顺序");
  }

  function removeHingeStep(id, ownerId) {
    const project = history.snapshot;
    const scope = animationScope(project, ownerId);
    if (!scope?.steps.some(item => item.id === id)) return;
    const steps = sequenceSteps(project.animation);
    editHingeSteps(project, filterSequenceSteps(steps, item => item.id !== id));
    change(() => { history.replace(project); }, "已删除铰链步骤");
  }

  function previewHingeSteps(ownerId) {
    const first = animationScope(doc(), ownerId)?.steps[0];
    if (first) solarEditor.open(first.componentId, 0, true, ownerId);
  }

  function startComponentRename(component) {
    if (!component) return false;
    setDockPanelOpen("component-section", true, { remember: false });
    let root = component;
    while (root.parentId) {
      const parent = doc().components.find(item => item.id === root.parentId);
      if (!parent) break;
      root = parent;
    }
    const folder = doc().assemblyFolders?.find(item => item.id === root.folderId);
    if (folder?.collapsed) toggleAssemblyFolder(folder.id);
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
      folders: doc().assemblyFolders,
    });
  }

  function addAssemblyFolder() {
    const names = new Set(doc().assemblyFolders?.map(folder => folder.name));
    const base = "新建文件夹";
    let name = base;
    for (let number = 2; names.has(name); number++) name = base + " " + number;
    let folder;
    change(() => { folder = createAssemblyFolder(doc(), name); });
    if (folder) assemblyList.beginFolderRename(folder.id);
  }

  function toggleAssemblyFolder(id) {
    const folder = doc().assemblyFolders?.find(item => item.id === id);
    if (folder) change(() => setAssemblyFolderCollapsed(doc(), id, !folder.collapsed));
  }

  function toggleAssemblyFolderVisibility(id, visible) {
    viewport.cancel();
    const folder = doc().assemblyFolders?.find(item => item.id === id);
    if (!folder) return;
    change(() => {
      setAssemblyFolderHidden(doc(), id, !visible);
      if (!visible) trimHiddenSelection();
    }, (visible ? "已显示文件夹「" : "已在蓝图隐藏文件夹「") + folder.name + "」");
  }

  function trimHiddenSelection() {
    const hidden = hiddenComponentIds(doc());
    if (!hidden.size) return;
    const clear = () => {
      setSelection("part");
      activeId = null;
      panelMaskSelection = undefined;
    };
    if (multiAssemblyIds.length) {
      const shown = multiAssemblyIds.filter(id => !hidden.has(id));
      if (shown.length !== multiAssemblyIds.length) {
        if (shown.length) applyAssemblySelection(shown);
        else clear();
      }
      return;
    }
    const partHidden = id => hidden.has(componentForPart(id)?.id);
    if (selection?.kind === "multiple") {
      const shown = multiIds.filter(id => !partHidden(id));
      if (shown.length !== multiIds.length) {
        if (shown.length) applySelection(shown);
        else clear();
      }
    } else if (hidden.has(activeComponent()?.id) || partHidden(activeId) || activeGroup()?.memberIds.some(partHidden)) {
      clear();
    }
  }

  function moveAssembliesToFolder(ids, folderId) {
    const project = doc();
    const folder = project.assemblyFolders?.find(item => item.id === folderId);
    if (folderId && !folder) return;
    const selected = new Set(ids);
    const roots = (project.components ?? []).filter(component =>
      !component.parentId && selected.has(component.id) && component.folderId !== folderId);
    if (!roots.length) return;
    change(() => {
      for (const component of roots) setAssemblyFolder(project, component.id, folderId);
      if (folder?.hidden) trimHiddenSelection();
    }, folder ? "已移入「" + folder.name + "」" : "已移出文件夹");
  }

  function toggleComponentVisibility(id, visible) {
    viewport.cancel();
    const component = doc().components?.find(item => item.id === id);
    if (!component) return;
    change(() => {
      if (visible) delete component.hidden;
      else {
        component.hidden = true;
        trimHiddenSelection();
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
      if (host.firstElementChild?.className === "list-empty") return;
      const empty = document.createElement("p");
      empty.className = "list-empty";
      empty.textContent = { part: "暂无油箱", group: "暂无组合", station: "暂无截面", decal: "暂无贴花" }[kind];
      host.replaceChildren(empty);
      listRows.delete(host);
      return;
    }
    const existing = listRows.get(host) ?? new Map();
    const rows = new Map();
    const picked = kind === "part" ? new Set(selectedPartIds()) : null;
    const ordered = items.map((item, index) => {
      const { id } = item;
      let button = existing.get(id);
      if (!button) {
        button = document.createElement("button");
        button.type = "button";
        button.className = "list-item";
        button.append(document.createElement("span"), document.createElement("small"));
        if (kind === "part") button.dataset.partId = id;
        button.onclick = (event) => {
          if (kind === "part" && (event.ctrlKey || event.metaKey)) togglePartSelection(id);
          else select(kind, id);
        };
      }
      const active = picked ? picked.has(id) : selection?.id === id;
      if (button.getAttribute("aria-pressed") !== String(active)) {
        button.classList.toggle("is-selected", active);
        button.setAttribute("aria-pressed", String(active));
      }
      const [name, meta] = content(item, index);
      if (button.firstElementChild.textContent !== name) button.firstElementChild.textContent = name;
      if (button.lastElementChild.textContent !== meta) button.lastElementChild.textContent = meta;
      if (button.title !== name) button.title = name;
      rows.set(id, button);
      return button;
    });
    listRows.set(host, rows);
    const children = [...host.children];
    if (children.length === ordered.length && ordered.every((button, index) => button === children[index])) return;

    const focused = host.contains(document.activeElement) ? document.activeElement : null;
    const { scrollTop, scrollLeft } = host;
    const retained = new Set(ordered);
    for (const child of children) if (!retained.has(child)) child.remove();
    ordered.forEach((button, index) => {
      const before = host.children[index] ?? null;
      if (before === button) return;
      if (button.parentElement === host && typeof host.moveBefore === "function") host.moveBefore(button, before);
      else host.insertBefore(button, before);
    });
    if (focused?.isConnected && document.activeElement !== focused) focused.focus({ preventScroll: true });
    host.scrollTop = scrollTop;
    host.scrollLeft = scrollLeft;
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
    for (const name of ["x", "y", "width", "height", "rotation", "opacity"]) $("reference-" + name).value = reference[name];
    $("reference-opacity-value").textContent = Math.round(reference.opacity * 100) + "%";
  }

  function refreshReference() {
    const reference = doc().reference;
    const referencePanelOpen = isDockPanelOpen("reference-panel");
    if (options.tool === "reference" && (!referencePanelOpen || !reference?.visible)) options.tool = "select";
    $("reference-toggle").setAttribute("aria-expanded", String(referencePanelOpen));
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
    $("symmetry-toggle").setAttribute("aria-expanded", String(isDockPanelOpen("symmetry-panel")));
    $("symmetry-guide-visible").checked = options.symmetryGuide;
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

  function mirrorMaterialPart() {
    if (["group", "multiple"].includes(selection?.kind)) return;
    const part = activePart();
    if (part && (part.mirror || doc().groups?.some(group => group.mirror && group.memberIds.includes(part.id)))) return part;
  }

  function editableMirrorMaterial(part = mirrorMaterialPart()) {
    const material = part?.mirrorMaterial;
    return material?.follow ? undefined : material;
  }

  function refreshMirrorMaterial(source) {
    const part = mirrorMaterialPart();
    const override = editableMirrorMaterial(part);
    const appearance = override ? { ...source, ...override } : source;
    if (override?.shape && override.shadow === undefined) appearance.shadow = "auto";
    $("material-mirror").hidden = !part;
    $("mirror-material-follow").checked = !override;
    $("mirror-material-fields").disabled = !override;
    $("mirror-material-tint").value = appearance?.tint ?? "#ffffff";
    $("mirror-material-intensity").value = appearance?.intensity ?? 1.54;
    $("mirror-material-flip").checked = appearance?.flipX === true;
    mirrorMaterialPickers.sync(part ? appearance : undefined);
  }

  function closeMaterialPickers() {
    materialPickers.close();
    mirrorMaterialPickers.close();
  }

  function commitMaterial(mirrored, key, value) {
    const material = mirrored ? editableMirrorMaterial() : activeMaterial();
    if (material) change(() => applyMaterialChoice(material, key, value));
  }

  function previewMaterial(key, value, mirrored = false) {
    const material = mirrored ? editableMirrorMaterial() : activeMaterial();
    if (value == null || material?.[key] === value || !material) {
      if (materialHover?.mirrored !== mirrored) return;
      materialHover = undefined;
    } else {
      materialHover = { partId: activePart().id, mirrored,
        stationId: !mirrored && stationSupportsMaterial() && selected().material ? selected().id : undefined,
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
      if (hover.mirrored) return { ...part, mirrorMaterial: hover.material };
      if (!hover.stationId) return { ...part, material: hover.material };
      return { ...part, profile: part.profile.map((station) =>
        station.id === hover.stationId ? { ...station, material: hover.material } : station) };
    }) };
  }

  function refresh() {
    $("mod-pack-export").disabled = !doc().parts.length || exportingGamePack;
    if (multiAssemblyIds.length) {
      const available = new Set((doc().components ?? []).map(component => component.id));
      const picked = multiAssemblyIds.filter(id => available.has(id));
      if (picked.length !== multiAssemblyIds.length) applyAssemblySelection(picked);
    }
    closeMaterialPickers();
    refreshReference();
    const tank = activePart();
    if (!activeComponent() && activeId !== null && tank?.id !== activeId) {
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
    const componentHidden = component && hiddenComponentIds(doc()).has(component.id);
    if (component?.id !== activationOwner) {
      activationOwner = component?.id;
      activationState = "closed";
      selectedEngineGroupId = selectedEngineZoneIndex = undefined;
      selectedRcsZoneIndex = undefined;
    }
    if (activationPlacement && (activationPlacement.componentId !== component?.id ||
        !component.gameModules?.[activationPlacement.kind] || componentHidden ||
        !isInteractiveModule(activationPlacement.kind, component.gameModules[activationPlacement.kind]))) cancelActivation();
    if (gimbalPlacement && (gimbalPlacement.componentId !== component?.id ||
        !component.gameModules?.engine || componentHidden)) cancelGimbalPlacement();
    if (edgePlacement && (edgePlacement.componentId !== component?.id || componentHidden ||
        (edgePlacement.tool === "docking" && !component.gameModules?.docking) ||
        (edgePlacement.stage === "edge" && !edgeTargetPart()))) cancelEdgePlacement();
    if (snapPlacement && (snapPlacement.componentId !== component?.id || componentHidden)) cancelSnapPlacement();
    if (parachutePlacement && (parachutePlacement.componentId !== component?.id ||
        !component.gameModules?.parachute || componentHidden)) cancelParachutePlacement();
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
    const partType = partTypeNames[tank?.kind] ?? partTypeNames.tank;
    $("part-name-label").textContent = partType + "名称";
    $("part-png-label").textContent = "导出此" + partType + " PNG";
    $("profile-section").hidden = editingPart && isPanel;
    $("material-local-label").hidden = editingPart && isPanel;
    $("properties-group").hidden = !group;
    $("properties-component").hidden = !component;
    attachmentPanel.render({ component, ...attachmentOverlay(component),
      stage: snapPlacement ? "snap" : edgePlacement?.tool === "attachment-edge" ? edgePlacement.stage : undefined });
    const family = !component ? [] : component.gameModules?.solar ? solarComponentFamily(doc(), component) : [component];
    const modules = Object.entries(component?.gameModules ?? {}).map(([kind, module]) => ({ kind, ...module }));
    const solarTrackCount = component?.gameModules?.solar ? scopedAnimation(doc(), family)?.tracks.length ?? 0 : 0;
    const engineGroup = activeEngineGroup(component);
    selectedEngineZoneIndex = engineGroup?.zones.length
      ? Math.min(selectedEngineZoneIndex ?? 0, engineGroup.zones.length - 1) : undefined;
    const rcsZoneCount = rcsActivationAreas(component?.gameModules?.rcs).length;
    selectedRcsZoneIndex = rcsZoneCount ? Math.min(selectedRcsZoneIndex ?? 0, rcsZoneCount - 1) : undefined;
    modulesPanel.render({ component, modules, activationKind: activationPlacement?.kind, activationState,
      activationCaptureState: activationPlacement?.phase, solarTrackCount,
      engineGroupId: engineGroup?.id, engineZoneIndex: selectedEngineZoneIndex,
      engineGroupCapture: activationPlacement?.groupId ? activationPlacement : undefined,
      rcsZoneIndex: selectedRcsZoneIndex,
      rcsZoneCapture: activationPlacement?.kind === "rcs" ? activationPlacement : undefined,
      gimbalPlacement: gimbalPlacement?.mode, gimbalPointIndex: gimbalPointIndex(component), flamePreview, gimbalPreview,
      gimbalMemberDraftCount: gimbalPlacement?.draft?.size,
      dockingStage: edgePlacement?.tool === "docking" ? edgePlacement.stage : undefined,
      dockingPartName: edgePlacement?.tool === "docking" ? edgeTargetPart()?.name : undefined,
      dockingFaces: resolveDockingFaces(doc(), component),
      parachutePlacing: Boolean(parachutePlacement), parachutePosition: activeParachutePosition(component),
      canExport: Boolean(window.chrome?.webview && family.some(item => item.memberIds.length)), exporting: exportingGamePack });
    refreshActivationView();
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
    const layerView = partLayerView();
    refreshPartLayerControls(pickedIds, layerView);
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
    const appearance = material && { ...material, flipX: material.flipX ?? tank.material.flipX };
    materialPickers.sync(appearance);
    refreshMirrorMaterial(appearance);
    $("material-flip").disabled = !material;
    $("material-flip").checked = appearance?.flipX === true;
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
    $("interior-preview-toggle").setAttribute("aria-pressed", String(options.interiorPreview));
    status("grid", (options.snap ? "吸附 " : "网格 ") + options.step + " m");
    status("selection", station ? "截面 " + (index + 1) : decal ? names[item.type]
      : part || group || component ? item.name : multiAssemblyIds.length ? "已选 " + multiAssemblyIds.length + " 个装配零件"
        : multiple ? "已选 " + count + " 个油箱" : "未选择");
    const { scopedIds, markedIds: fairingIds } = layerView;
    refreshComponentList();
    const frontFirst = layeredParts(doc().parts, doc().customLayerOrder, layerView).reverse();
    makeList($("part-list"), frontFirst.filter((part) => !scopedIds || scopedIds.has(part.id)), "part", (p) =>
      [p.name, [p.front && !(options.interiorPreview && isFairingArtwork(p, fairingIds)) && "前景",
        p.kind === "pipe" && "管路", p.kind === "panel" && "面片",
        isFairingArtwork(p, fairingIds) && (options.interiorPreview ? "预览底层" : "整流罩"),
        p.mirror && "镜像", p.rotation + "°"].filter(Boolean).join(" · ")]);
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
    connectionDiagnostics.sync();
    updateNumericPreview();
    viewport?.redraw();
    solarEditor?.refresh();
    sequenceEditor?.refresh();
    actionGroupPanel?.refresh();
    recoveryPanel?.refresh();
  }

  function setTool(tool, announce = true) {
    if (placementTool()) viewport.cancel();
    options.tool = tool;
    if (tool === "brush") setDockPanelOpen("brush-options", true, { remember: false });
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
    const pipe = kind === "pipe", panel = kind === "panel", fairing = kind === "fairing";
    const { cos, sin, distance } = mirrorFrame(doc(), component);
    const autoMirror = doc().symmetry?.autoMirror ?? false;
    const label = partTypeNames[kind];
    let index = parts.length + 1;
    while (parts.some((part) => part.name === label + " " + index)) index++;
    const tank = createTank(catalog, { kind, name: label + " " + index, mirror: autoMirror,
      ...(panel ? { width: 1.5, height: .75, front: true } : {}) });
    if (panel && catalog.shapes.some(shape => shape.id === "Flat Smooth")) tank.material.shape = "Flat Smooth";
    const width = Math.max(...tank.profile.map(station => station.width));
    const height = tank.profile.at(-1).y - tank.profile[0].y;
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
    if (fairing) message("已添加" + (autoMirror ? "一对镜像" : "") + "整流罩 · 拖动摆放，编辑截面调整外形");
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

  function partLayerView(project = doc()) {
    const scope = selection?.kind === "multiple" ? null : currentComponent();
    return {
      scopedIds: scope && new Set(scope.memberIds),
      fairingsBehind: options.interiorPreview,
      markedIds: markedFairingIds(project),
    };
  }

  function refreshPartLayerControls(ids, view) {
    for (const action of Object.keys(layerActions)) {
      $("part-" + action).disabled = reorderPartLayers(doc(), ids, action, view) === null;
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
    const order = reorderPartLayers(project, ids, action, partLayerView(project));
    if (!order) return;
    const pinned = new Set(partsForIds(ids).filter(part => part.front === true).map(part => part.id));
    const unpinned = order.some(part => part.front !== true && pinned.has(part.id));
    change(() => {
      project.parts = order;
      project.customLayerOrder = true;
    }, layerActions[action] + (unpinned ? " · 已取消所移零件的前景固定" : ""));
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
    trimHiddenSelection();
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
    activationArtwork: () => activationView?.artwork,
    activationDraftZones,
    get edgePlacement() { return edgePlacement; }, cancelEdgePlacement, edgeTargetPart, selectEdgePart, placeContourEdge,
    activeDockingFaces,
    get snapPlacement() { return snapPlacement; }, cancelSnapPlacement, placeAttachmentSnap, attachmentOverlay,
    connectionDiagnostics: () => connectionDiagnostics.result,
    get parachutePlacement() { return parachutePlacement; }, placeParachute, cancelParachutePlacement, showParachutePosition,
    get gimbalPlacement() { return gimbalPlacement; }, placeGimbalPoint, selectGimbalMembers, cancelGimbalPlacement, enginePreviewState,
    get panelSelection() { return selectedPanelItem() ? panelSelection : undefined; }, selectPanelItem,
    get panelMaskPlacement() {
      return panelMaskPlacement ? { partId: panelMaskPlacement, selectedIndex: panelMaskSelection?.selectedIndex } : undefined;
    },
    get panelMaskSelection() {
      return selectedPanelMask(panelForMask()) ? panelMaskSelection : undefined;
    },
    placePanelMask, cancelPanelMaskPlacement,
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
    onFolderToggle: toggleAssemblyFolder,
    onFolderVisibility: toggleAssemblyFolderVisibility,
    onFolderRename(id, name) {
      change(() => renameAssemblyFolder(doc(), id, name));
    },
    onFolderDelete(id) {
      change(() => removeAssemblyFolder(doc(), id), "已移除文件夹，装配零件保留");
    },
    onFolderMove: moveAssembliesToFolder,
  });
  solarEditor = createSolarEditor({
    getProject: doc, getActiveComponent: selectedAnimationAssembly, scopeProject: previewAnimationProject,
    renderAssets: project => renderSolarAssets(project, 64, true, false, undefined, true),
    commitAnimation(value) {
      const animation = normalizeAnimation(value, doc().components ?? []);
      effectiveAnimation(doc(), animation);
      change(() => { doc().animation = animation; });
    },
    exportPack: exportSolarPack, editOrder(ownerId) {
      selectAnimationAssembly(ownerId);
      sequenceEditor.open();
    }, message,
  });
  sequenceEditor = createHingeSequenceEditor({
    getProject: doc,
    getScope: () => animationScope(doc(), sequenceAssemblyId ?? selectedAnimationAssembly()?.id),
    getAssemblies: () => (doc().components ?? []).filter(component => !component.parentId),
    getCanvasSelection: (mode) => {
      const partSelection = ["part", "group", "multiple"].includes(selection?.kind);
      const childSelection = mode === "move" && selection?.kind === "component" && activeComponent()?.parentId;
      return !multiAssemblyIds.length && (partSelection || childSelection)
        ? sequenceSelection(selectedPartIds()) : { ids: [] };
    },
    selectAssembly: selectAnimationAssembly, openKeyframes: openAnimationKeyframes,
    requestSelection: requestSequenceSelection,
    requestPlacement(type, ids, ownerId) {
      if (!ids.length) throw new Error("请先选择零件");
      viewport.cancel();
      sequenceAssemblyId = ownerId;
      armHingePlacement(type, ids, true, ownerId);
    },
    saveStep: saveHingeStep, moveStep: moveHingeStep, removeStep: removeHingeStep,
    preview: previewHingeSteps, previewDraft: previewHingeDraft, onLeaveCapture: leaveSequenceCanvas,
    onInlineChange: state => actionGroupPanel?.inlineChanged(state),
  });
  actionGroupPanel = createActionGroupPanel({
    editor: sequenceEditor,
    getOwner: () => animationAssembly(doc(), sequenceAssemblyId) ?? selectedAnimationAssembly(),
    getScope: id => animationScope(doc(), id),
    getTrack: id => doc().animation?.tracks.find(track => track.componentId === id),
    preview: previewHingeSteps, movePhase: moveActionPhase, removeStep: removeHingeStep,
  });
  recoveryPanel = createRecoveryPanel({
    hasConfig: () => Boolean(doc().recoveryCable),
    getSetup: recoverySetup,
    onAdd: addRecoveryShip,
    onSelectShip: locateRecoveryShip,
    onChange(key, value) {
      const tuning = doc().recoveryCable?.tuning;
      if (!tuning || !Object.hasOwn(RECOVERY_TUNING, key) || !Number.isFinite(value)) return;
      const [, min, max] = RECOVERY_TUNING[key];
      const next = tidy(clamp(value, min, max));
      if (next !== tuning[key]) change(() => { tuning[key] = next; }, "已更新拦阻索参数");
    },
    loadArtwork: recoveryArtwork,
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
  $("hinge-parallelogram").onclick = () => beginHingePlacement("parallelogram");
  $("zoom-in").onclick = () => viewport.zoom(viewport.view.scale * 1.25);
  $("zoom-out").onclick = () => viewport.zoom(viewport.view.scale / 1.25);
  $("zoom-fit").onclick = viewport.fit;
  $("view-width").onchange = (event) => {
    if (event.target.valueAsNumber > 0) viewport.zoom(viewport.view.width / event.target.valueAsNumber);
  };
  $("grid-toggle").onclick = () => { options.grid = !options.grid; refresh(); };
  $("snap-toggle").onclick = () => { options.snap = !options.snap; refresh(); };
  $("collision-toggle").onclick = () => { options.collisions = !options.collisions; refresh(); };
  $("interior-preview-toggle").onclick = () => {
    viewport.cancel();
    options.interiorPreview = !options.interiorPreview;
    message(options.interiorPreview ? "正在预览内部 · 整流罩显示在零件后面" : "已退出内部预览");
    refresh();
  };
  $("grid-step").onchange = (event) => { options.step = Number(event.target.value); refresh(); };
  $("symmetry-panel").addEventListener("dock-panel-toggle", () => refreshSymmetry());
  $("symmetry-toggle").onclick = () => {
    const open = !isDockPanelOpen("symmetry-panel");
    options.symmetryGuide = open;
    setDockPanelOpen("symmetry-panel", open);
    refresh();
    if (open) $("symmetry-panel").scrollIntoView({ block: "nearest" });
  };
  $("symmetry-guide-visible").onchange = (event) => {
    options.symmetryGuide = event.target.checked;
    viewport.redraw();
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
  $("reference-panel").addEventListener("dock-panel-toggle", ({ detail: { open } }) => {
    if (!open && options.tool === "reference") {
      viewport.cancel();
      setTool("select", false);
    } else refreshReference();
  });
  $("material-panel").addEventListener("dock-panel-toggle", ({ detail: { open } }) => {
    if (!open) closeMaterialPickers();
  });
  $("reference-toggle").onclick = () => {
    const open = !isDockPanelOpen("reference-panel");
    setDockPanelOpen("reference-panel", open);
    if (open) $("reference-panel").scrollIntoView({ block: "nearest" });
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
          rotation: previous?.rotation ?? 0, opacity: previous?.opacity ?? .5, visible: true };
        referenceAsset = { src: picture.src, image };
        setDockPanelOpen("reference-panel", true);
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
  for (const field of ["x", "y", "width", "height", "rotation"]) {
    $("reference-" + field).onchange = (event) => {
      const reference = doc().reference, value = event.target.valueAsNumber;
      if (!reference || !Number.isFinite(value)) return updateReferencePreview();
      change(() => {
        if (field === "x" || field === "y") reference[field] = tidy(clamp(value, -LIMIT, LIMIT));
        else if (field === "rotation") reference.rotation = tidy(signedAngle(value));
        else Object.assign(reference, referenceSize(reference.width, reference.height, value / reference[field]));
      });
    };
  }
  for (const [button, delta] of [["reference-rotate-back", -90], ["reference-rotate-forward", 90]]) {
    $(button).onclick = () => {
      const reference = doc().reference;
      if (reference) change(() => { reference.rotation = tidy(signedAngle(reference.rotation + delta)); });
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
  $("assembly-folder-add").onclick = addAssemblyFolder;
  $("component-game-modules").onclick = () => revealComponentPanel(modulesPanel, "game-module-panel");
  $("component-attachments").onclick = () => revealComponentPanel(attachmentPanel, "attachment-panel");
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
  $("fairing-add").onclick = () => addPart("fairing");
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
  $("panel-mask-add").onclick = togglePanelMaskPlacement;
  $("panel-mask-list").onchange = event => {
    const panel = panelForMask(), value = event.target.value;
    panelMaskSelection = panel && value !== "" ? { partId: panel.id, selectedIndex: Number(value) } : undefined;
    refreshPanelMaskControls(panel);
    viewport.redraw();
  };
  for (const name of ["x", "y", "width", "height"]) {
    $("panel-mask-" + name).onchange = event => {
      const panel = panelForMask(), mask = selectedPanelMask(panel);
      if (!mask) return;
      let next;
      try { next = normalizePanelMask({ ...mask, [name]: event.target.valueAsNumber }); }
      catch (error) {
        message(error.message);
        refreshPanelMaskControls(panel);
        return;
      }
      change(() => { panel.panelMasks[panelMaskSelection.selectedIndex] = next; }, "已调整蒙版矩形");
    };
  }
  $("panel-mask-remove").onclick = () => {
    const panel = panelForMask();
    if (!selectedPanelMask(panel)) return;
    change(() => {
      const index = panelMaskSelection.selectedIndex;
      panel.panelMasks.splice(index, 1);
      if (panel.panelMasks.length) panelMaskSelection.selectedIndex = Math.min(index, panel.panelMasks.length - 1);
      else {
        delete panel.panelMasks;
        panelMaskSelection = undefined;
      }
    }, "已移除蒙版矩形");
  };
  $("part-remove").onclick = removePart;
  for (const action of Object.keys(layerActions)) $("part-" + action).onclick = () => movePartLayer(action);
  $("part-pin").onclick = toggleFrontLayer;
  $("part-name").onchange = (e) => {
    const tank = activePart();
    if (tank) change(() => { tank.name = e.target.value.trim().slice(0, 80) || (partTypeNames[tank.kind] ?? partTypeNames.tank); });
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
  $("mirror-material-follow").onchange = ({ target }) => {
    const part = mirrorMaterialPart();
    if (!part) return;
    change(() => {
      const settings = { ...part.mirrorMaterial };
      if (target.checked) settings.follow = true;
      else delete settings.follow;
      part.mirrorMaterial = settings;
    });
  };
  for (const [prefix, mirrored] of [["material", false], ["mirror-material", true]]) {
    $(prefix + "-flip").onchange = ({ target }) => commitMaterial(mirrored, "flipX", target.checked);
    $(prefix + "-tint").onchange = ({ target }) => commitMaterial(mirrored, "tint", target.value);
    $(prefix + "-intensity").oninput = ({ target }) => {
      const material = mirrored ? editableMirrorMaterial() : activeMaterial();
      if (!material) return;
      intensityBefore ??= history.snapshot;
      material.intensity = target.valueAsNumber;
      if (!mirrored && mirrorMaterialPart() && editableMirrorMaterial()?.intensity === undefined) {
        $("mirror-material-intensity").value = material.intensity;
      }
      viewport.redraw();
    };
    $(prefix + "-intensity").onchange = () => {
      if (intensityBefore) history.commit(intensityBefore);
      intensityBefore = undefined;
      refresh();
    };
  }
  $("project-name").onchange = (e) => change(() => { doc().name = e.target.value.trim().slice(0, 80) || "未命名零件"; });
  function openProject(project, description, referenceImage) {
    assemblyList.cancelRename();
    solarEditor.close();
    sequenceEditor.close(true);
    viewport.cancel();
    change(() => {
      history.replace(project);
      recentPaste = undefined;
      activeId = project.parts[0]?.id;
      multiIds = [];
      multiAssemblyIds = [];
      panelSelection = undefined;
      panelMaskSelection = undefined;
      selection = initialSelection();
      options.symmetryGuide = Boolean(project.symmetry || project.parts.some((part) => part.mirror) ||
        project.groups?.some((group) => group.mirror));
      referenceAsset = referenceImage ? { src: project.reference.src, image: referenceImage } : undefined;
      if (options.tool === "reference") options.tool = "select";
    }, description);
    viewport.fit();
  }
  const packDialog = $("mod-pack-dialog"), packScope = $("mod-pack-scope");
  const packClose = $("mod-pack-close"), packPhone = $("mod-pack-phone"), packSave = $("mod-pack-save");
  const packStatus = $("mod-pack-status");
  const desktop = window.chrome?.webview;
  let selectedPackId, mobilePackId, savingPack = false;
  const packAdb = createPackAdb({ native: desktop, onStatus: message, async payload() {
    const pack = await buildScopedPack(mobilePackId);
    const notice = packDensityNotice(pack);
    if (notice) message("已调整贴图密度 · " + notice);
    return { name: pack.name, pack };
  } });

  function packScopeId() {
    return packScope.value === "selected" ? selectedPackId : undefined;
  }

  function showPackStatus(text = "", state = "idle") {
    packStatus.textContent = text;
    packStatus.dataset.state = state;
    packStatus.hidden = !text;
  }

  function showPackControls() {
    const selected = packScope.value === "selected";
    const title = packScope.options[1].dataset.assemblyName;
    $("mod-pack-scope-note").textContent = selected ? `打包「${title}」及随它运动的零件。`
      : "每个独立装配生成一个游戏零件。未编组的绘制件合成一个零件。";
    packScope.disabled = packClose.disabled = savingPack;
    packPhone.disabled = packSave.disabled = savingPack || !desktop;
  }

  $("mod-pack-export").onclick = () => {
    if (packDialog.open || exportingGamePack) return;
    const current = currentComponent();
    const { scopes, byMember } = packScopes(doc());
    const candidate = current && byMember.get(current.id);
    const selected = scopes.includes(candidate) ? candidate.component : undefined;
    selectedPackId = selected?.id;
    packScope.options[1].disabled = !selected;
    packScope.options[1].dataset.assemblyName = selected?.name ?? "";
    packScope.value = "project";
    showPackStatus(desktop ? "" : "请用 Qt 桌面版导出零件包。");
    showPackControls();
    packDialog.showModal();
  };
  packScope.onchange = () => {
    showPackStatus(desktop ? "" : "请用 Qt 桌面版导出零件包。");
    showPackControls();
  };
  packClose.onclick = () => packDialog.close();
  packPhone.onclick = () => {
    mobilePackId = packScopeId();
    packDialog.close();
    packAdb.open();
  };
  packSave.onclick = async () => {
    if (savingPack) return;
    savingPack = true;
    showPackControls();
    showPackStatus("正在准备零件贴图和动画…");
    try {
      const payload = await buildScopedPack(packScopeId());
      const notice = packDensityNotice(payload);
      showPackStatus(notice ? "正在导出零件包 · " + notice : "正在导出零件包…");
      const detail = await requestNativePack(payload);
      if (detail) {
        message(notice ? detail + " · " + notice : detail);
        packDialog.close();
      } else showPackStatus();
    } catch (error) {
      showPackStatus(error.message, "error");
      message("导出失败 · " + error.message);
    } finally {
      savingPack = false;
      showPackControls();
    }
  };
  packDialog.addEventListener("cancel", event => { if (savingPack) event.preventDefault(); });
  packDialog.addEventListener("keydown", event => event.stopPropagation());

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
  async function downloadJson(project, label, suffix = "") {
    message("请选择" + label + "的保存位置");
    try {
      const result = await download(new Blob([JSON.stringify(project, null, 2)], { type: "application/json" }),
        fileName(project.name) + suffix + ".sfs-texture.json");
      message(result?.canceled ? "已取消保存" + label : result ? "已保存" + label : "已发起" + label + "下载");
    } catch (err) { message("保存失败：" + err.message); }
  }
  $("project-export").onclick = () => downloadJson(doc(), "整张装配图 JSON", "-装配图");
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
    return downloadJson(project, "零件 JSON");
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
    const requested = Number($("export-density").value), b = renderer.bounds(subject), pad = 2;
    if (!b) return message("没有可导出的贴图");
    const raster = density => ({
      width: Math.ceil((b.maxX - b.minX) * density) + 2 * pad,
      height: Math.ceil((b.maxY - b.minY) * density) + 2 * pad,
    });
    const ppu = fitExportDensity(requested, candidate => rasterFits(raster(candidate)));
    if (!ppu) return message("贴图超出可导出范围，请按装配分别导出");
    const { width: w, height: h } = raster(ppu);
    const densityNote = ppu < requested ? ` · ${requested} → ${ppu} px/m` : "";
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
      message("正在生成 PNG" + densityNote);
      await renderer.readyFor(subject);
      const picture = document.createElement("canvas");
      picture.width = w; picture.height = h;
      const context = picture.getContext("2d");
      if (!context) throw new Error("无法创建 PNG 画布");
      renderer.draw(context, subject, {
        originX, originY, scale: ppu, rasterDensity: ppu, export: true,
      });
      const blob = await new Promise((resolve) => picture.toBlob(resolve, "image/png"));
      if (!blob) throw new Error("无法编码 PNG");
      message("请选择 PNG 的保存位置");
      const result = await download(blob, name + "-" + ppu + "pxm.png");
      const label = single ? partTypeNames[tank.kind] ?? partTypeNames.tank
        : scope === "component" ? "装配零件" : "组合";
      message(result?.canceled ? "已取消导出 PNG" : (result ? "已导出" + label : "已发起下载") +
        " PNG · " + w + " × " + h + densityNote);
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
    if (document.body.dataset.editorMode === "blueprint") return;
    const key = event.key.toLowerCase();
    if ((panelMaskPlacement || edgePlacement || snapPlacement || parachutePlacement || gimbalPlacement?.mode === "members") && key === "escape") {
      event.preventDefault();
      viewport.cancel();
      return;
    }
    if (gimbalPlacement?.mode === "members" && event.target === scene && ["enter", "delete"].includes(key)) {
      event.preventDefault();
      if (key === "enter") commitGimbalMembers();
      return;
    }
    if ((panelMaskPlacement || edgePlacement || snapPlacement || parachutePlacement) && key === "delete" && event.target === scene) return;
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
  document.addEventListener("editor-mode-change", (e) => {
    if (e.detail === "mod") {
      viewport.redraw();
    } else {
      if (panelMaskPlacement) viewport.cancel();
      solarEditor.close();
      actionGroupPanel.close();
      recoveryPanel.close();
      sequenceEditor.close();
      closeMaterialPickers();
      viewport.space(false);
    }
  });
  window.addEventListener("blur", () => viewport.space(false));
  refresh();
  await renderer.readyFor(doc());
  viewport.redraw();
  if ($("status-message").textContent === "就绪") message("已载入官方油箱材质 · " + toolHints.select);
}

boot().catch((error) => { message("加载失败：" + error.message); console.error(error); });
