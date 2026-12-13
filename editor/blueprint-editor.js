import {
  addBlueprintPart, addBlueprintStage, addBlueprintStageParts, appendBlueprintParts,
  blueprintPartTransform, blueprintStageRows, blueprintWorldPoint, cloneBlueprint, createBlueprint, createBlueprintPart,
  duplicateBlueprintParts, getBlueprintPart, mirrorBlueprintParts, moveBlueprintStage, parseBlueprint, parseBlueprintPart,
  removeBlueprintParts, removeBlueprintStage, removeBlueprintStageParts, serializeBlueprint, serializeBlueprintPart,
  setBlueprintPartTransform, translateBlueprintParts,
} from "./blueprint-model.js";
import { createBlueprintCanvas } from "./blueprint-canvas.js";
import { createBlueprintAdb } from "./blueprint-adb.js";
import { createBlueprintArtStore } from "./blueprint-art-store.js";
import { createBlueprintArtDialog } from "./blueprint-art-dialog.js";
import { createBlueprintSkinPanel, createBlueprintSkinSource } from "./blueprint-skin-panel.js";
import { nativeStackSize } from "./blueprint-native-stack.js";
import { resolveBlueprintInterstages, stockSeparatorIds } from "./blueprint-interstages.js";
import { createBlueprintStagesPanel } from "./blueprint-stages-panel.js";
import { createBlueprintConnectionPanel } from "./blueprint-connection-panel.js";
import { download } from "./project.js";

const $ = (id) => document.getElementById(id);
const maxFileBytes = 24 * 1024 * 1024;
const historyBudget = 8 * 1024 * 1024;
const defaultName = "未命名火箭";
const stockVersion = "1.7.00.0";
const validVersion = /^\d{1,4}(?:\.\d{1,4}){1,4}$/;
const numberFormat = new Intl.NumberFormat("zh-CN", { maximumFractionDigits: 3, useGrouping: false });
const native = window.chrome?.webview;
const originalArtworkDirectory = "./blueprint-originals/";
const originalArtworkRepository = "https://github.com/Cratior/SFS-parts-and-images";
const nativeArtworkFile = originalArtworkDirectory + "native-previews.json";
const nativePreviewStates = new Set(["waiting-build", "collecting", "ready"]);
const nativePngPrefix = "data:image/png;base64,";
const stockFairingIds = new Set(["Fairing", "Fairing Cone", "Fairing Cone Round"]);
const transformFields = {
  "bp-x": "x", "bp-y": "y", "bp-sx": "scaleX", "bp-sy": "scaleY", "bp-angle": "rotation",
};
const parameterNames = {
  N: "数值",
  B: "开关",
  T: "文本",
};

function readNativePreviews(source) {
  if (source?.schema !== 1 || !nativePreviewStates.has(source.state) ||
      !source.parts || typeof source.parts !== "object" || Array.isArray(source.parts)) return;
  const parts = new Map(Object.entries(source.parts).filter(([key, image]) =>
    key && typeof image === "string" && image.startsWith(nativePngPrefix) && image.length > nativePngPrefix.length));
  return {
    parts, state: source.state, version: typeof source.version === "string" ? source.version : "",
    total: Number.isSafeInteger(source.total) && source.total >= 0 ? source.total : parts.size,
  };
}

function sameNativeImages(previous, next) {
  const oldParts = previous?.parts, newParts = next?.parts;
  return oldParts?.size === newParts?.size &&
    (!newParts || [...newParts].every(([key, image]) => oldParts.get(key) === image));
}

function node(tag, text, className) {
  const element = document.createElement(tag);
  if (text !== undefined) element.textContent = text;
  if (className) element.className = className;
  return element;
}

function icon(name) {
  const namespace = "http://www.w3.org/2000/svg";
  const svg = document.createElementNS(namespace, "svg");
  const use = document.createElementNS(namespace, "use");
  svg.setAttribute("aria-hidden", "true");
  use.setAttribute("href", "#i-" + name);
  svg.append(use);
  return svg;
}

function partArt(part, entry, interstage) {
  const bounds = entry?.bounds;
  let width = entry?.w || 1;
  let height = entry?.h || 1;
  // An imported tank can specify sizes beyond the game's build palette.
  if (part.n === "Fuel Tank") {
    const storedHeight = part.N?.height;
    const storedWidth = Math.max(Math.abs(part.N?.width_a ?? 0), Math.abs(part.N?.width_b ?? 0));
    if (Number.isFinite(storedHeight) && storedHeight > 0) height = storedHeight;
    if (Number.isFinite(storedWidth) && storedWidth > 0) width = storedWidth;
  }
  const nativeSize = nativeStackSize(part, entry, interstage);
  if (nativeSize) ({ width, height } = nativeSize);
  return {
    width, height, shape: entry?.shape,
    pivotX: bounds?.maxX > bounds?.minX ? -bounds.minX / (bounds.maxX - bounds.minX) : .5,
    pivotY: bounds?.maxY > bounds?.minY ? bounds.maxY / (bounds.maxY - bounds.minY) : .5,
  };
}

function visibleBounds(part, artwork) {
  const { width, height, pivotX, pivotY } = artwork;
  const left = -width * pivotX, bottom = height * (pivotY - 1);
  const corners = [
    { x: left, y: bottom }, { x: left + width, y: bottom },
    { x: left, y: bottom + height }, { x: left + width, y: bottom + height },
  ].map(point => blueprintWorldPoint(part, point));
  return {
    centerX: (Math.min(...corners.map(point => point.x)) + Math.max(...corners.map(point => point.x))) / 2,
    minY: Math.min(...corners.map(point => point.y)),
    maxY: Math.max(...corners.map(point => point.y)),
  };
}

function presetDifference(part, entry) {
  let score = 0;
  for (const group of ["N", "B", "T"]) {
    for (const [key, expected] of Object.entries(entry.defaults?.[group] ?? {})) {
      if (!Object.hasOwn(part[group] ?? {}, key)) {
        score += .05;
      } else if (part[group][key] !== expected) {
        score += typeof expected === "number" && typeof part[group][key] === "number"
          ? Math.min(3, Math.abs(part[group][key] - expected))
          : 1;
      }
    }
  }
  return score;
}

function blueprintName(file) {
  if (file.webkitRelativePath) {
    const folders = file.webkitRelativePath.split("/");
    if (folders.length > 1) return folders.at(-2);
  }
  const name = file.name.replace(/\.(?:txt|json)$/i, "");
  return /^Blueprint(?:Persistent)?$/i.test(name) ? "导入的火箭" : name;
}

function readVersion(text) {
  const version = text.trim().replace(/^"(.*)"$/, "$1");
  if (!validVersion.test(version)) throw new Error("Version.txt 里的游戏版本号无效。");
  return version;
}

function makeBlueprintEditor() {
  let blueprint = createBlueprint();
  let name = defaultName;
  let version = stockVersion;
  let selection = [], selectionTool = "select", clipboard = [], pasteCount = 0;
  let activeMode = "mod";
  let fitWhenVisible = true;
  let catalogLoading = false;
  let catalogLoaded = false;
  let entries = [];
  let byId = new Map();
  let importedArtwork = new Map();
  let artworkLoading;
  let skinSource, skinsLoading;
  let interstageCatalog, interstagesLoading;
  let interstages;
  let originalArtwork = new Map();
  let originalsLoading;
  let offlineArtwork = false;
  let gamePreviews, cachedPreviews, cachedPreviewsRequest;
  let gamePreviewChecked = !native;
  let previewId;
  let previewRequestTimer;
  let previewPollTimer;
  let grid = true;
  let snap = false;
  let inputRun = 0;
  let exportId;
  let editedRaw;
  let partsShown;
  let pickedShown = [];
  const past = [];
  const future = [];
  const blueprintFields = new WeakMap();
  const openedGroups = new Set(["N", "B", "T"]);
  const artworkStore = createBlueprintArtStore();
  const catalogList = $("bp-catalog");
  const nativePreviewStatus = node("p", undefined, "bp-note");
  nativePreviewStatus.id = "bp-native-preview-status";
  const credit = node("p", undefined, "bp-note");
  const creditLink = node("a", "Cratior / GitHub");
  creditLink.id = "bp-originals-credit";
  creditLink.href = originalArtworkRepository;
  creditLink.target = "_blank";
  creditLink.rel = "noopener noreferrer";
  credit.append("离线图库 · ", creditLink);
  credit.hidden = true;
  catalogList.before(nativePreviewStatus, credit);
  const previewEntries = new WeakMap();
  const previews = new IntersectionObserver(records => {
    for (const { target, isIntersecting } of records) {
      if (!isIntersecting) continue;
      previews.unobserve(target);
      const entry = previewEntries.get(target);
      if (!entry) continue;
      const { source, label } = resolveArtwork(entry, entry.id);
      if (source) {
        const image = target.querySelector("img");
        const glyph = target.querySelector("svg");
        image.addEventListener("error", () => {
          image.hidden = true;
          glyph?.removeAttribute("hidden");
        }, { once: true });
        image.src = source;
        image.title = label;
        image.hidden = false;
        glyph?.setAttribute("hidden", "");
      }
    }
  }, { root: catalogList, rootMargin: "96px 0px" });

  const status = (text) => { $("bp-status").textContent = text; };
  const currentName = () => name.trim() || defaultName;
  const selectedIndex = () => selection.length === 1 ? selection[0] : null;
  const selectedPart = () => getBlueprintPart(blueprint, selectedIndex());
  const view = createBlueprintCanvas($("bp-canvas"), {
    onSelect: select,
    onSelectMany(indices, { additive } = {}) {
      setSelection(additive ? [...selection, ...indices] : indices);
    },
    onMove(index, position) {
      const part = getBlueprintPart(blueprint, index);
      if (part) change(() => setBlueprintPartTransform(part, position));
    },
    onMoveMany(indices, { dx, dy }) {
      change(() => translateBlueprintParts(blueprint, indices, dx, dy));
    },
    onTransform(index, patch) {
      const part = getBlueprintPart(blueprint, index);
      if (part) change(() => setBlueprintPartTransform(part, patch),
        patch.rotation === undefined ? "已拉伸零件。" : "已旋转零件。");
    },
    onTransformPreview(index, patch) {
      const part = index === selectedIndex() ? selectedPart() : null;
      if (part) showTransform({ ...blueprintPartTransform(part), ...patch }, true);
    },
    onViewChange({ scale }) {
      $("bp-scale").textContent = numberFormat.format(scale) + " px/m";
    },
  });
  const skinPanel = createBlueprintSkinPanel({
    apply(values) {
      const part = selectedPart();
      if (part) change(() => Object.assign(part.T ??= {}, values), "已更新零件贴图。");
    },
  });
  const stagingPanel = createBlueprintStagesPanel({
    toggle: $("bp-staging-toggle"),
    host: document.querySelector(".bp-inspector"),
    onAdd() { change(() => addBlueprintStage(blueprint), "已添加阶段。"); },
    onAddSelected(index) {
      if (selection.length) change(() => addBlueprintStageParts(blueprint, index, selection), "已将所选零件加入阶段。");
    },
    onRemoveStage(index) { change(() => removeBlueprintStage(blueprint, index), "已删除阶段。"); },
    onRemovePart(index, partIndex) {
      change(() => removeBlueprintStageParts(blueprint, index, [partIndex]), "已从阶段移除零件。");
    },
    onMove(index, delta) {
      const rows = blueprintStageRows(blueprint);
      const at = rows.findIndex(row => row.index === index);
      const target = at >= 0 ? rows[at + delta] : undefined;
      if (target && change(() => moveBlueprintStage(blueprint, index, target.index), "已调整分离顺序。")) return target.index;
    },
    onSelectPart(index) { select(index); },
  });
  const connectionPanel = createBlueprintConnectionPanel({
    entryFor,
    onOverlay: view.setConnectionOverlay,
    onFocus(ids) {
      setSelection(ids);
      view.focusParts(ids);
    },
    onOpen() { stagingPanel.setOpen(false); },
  });
  $("bp-staging-toggle").addEventListener("click", () => connectionPanel.setOpen(false));

  function entryFor(part) {
    const options = byId.get(part.n) ?? [];
    let best = options[0];
    let bestScore = Infinity;
    for (const option of options) {
      const score = presetDifference(part, option);
      if (score < bestScore) {
        best = option;
        bestScore = score;
      }
      if (!score) break;
    }
    return best;
  }

  function artworkKey(entry, scope) {
    return scope === "preset" ? "preset:" + (entry.key ?? entry.id) : "part:" + entry.id;
  }

  function artworkForEntry(entry) {
    const original = defaultArtwork(entry, entry.id);
    return {
      preset: entry.customOnly ? undefined : importedArtwork.get(artworkKey(entry, "preset")),
      part: importedArtwork.get(artworkKey(entry, "part")),
      original: original.source,
      originalLabel: original.label,
    };
  }

  function defaultArtwork(entry, id) {
    const key = entry && !entry.customOnly ? entry.key : id + ":0:0";
    const live = gamePreviews?.parts.get(key);
    if (live) return { source: live, label: steamLabel(gamePreviews) + " 实时预览", native: true };
    const cached = cachedPreviews?.parts.get(key);
    if (cached) return { source: cached, label: steamLabel(cachedPreviews) + " 本机缓存", native: true };
    return { source: offlineArtwork ? originalArtwork.get(id) : undefined, label: "Cratior 离线图库" };
  }

  function resolveArtwork(entry, id) {
    const preset = entry && !entry.customOnly ? importedArtwork.get(artworkKey(entry, "preset")) : undefined;
    const custom = preset ?? importedArtwork.get("part:" + id);
    return custom ? { source: custom, label: "当前替换图片", custom: true } : defaultArtwork(entry, id);
  }

  function steamLabel(previews) {
    return previews.version ? "Steam " + previews.version : "Steam";
  }

  function previewDetails() {
    const liveParts = gamePreviews?.parts, storedParts = cachedPreviews?.parts;
    const cacheKeys = catalogLoaded ? entries.map(entry => entry.key) : [...(storedParts?.keys() ?? [])];
    const liveCount = catalogLoaded ? cacheKeys.filter(key => liveParts?.has(key)).length : liveParts?.size ?? 0;
    const cachedCount = cacheKeys.filter(key => !liveParts?.has(key) && storedParts?.has(key)).length;
    const count = catalogLoaded ? entries.length : Math.max(gamePreviews?.total ?? 0, cachedPreviews?.total ?? 0,
      liveCount + cachedCount);
    const coverage = liveCount + cachedCount;
    const cratiorCount = offlineArtwork ? entries.filter(entry =>
      !liveParts?.has(entry.key) && !storedParts?.has(entry.key) && originalArtwork.has(entry.id)).length : 0;

    const text = [];
    if (gamePreviews) text.push(steamLabel(gamePreviews) + " 实时预览 " + liveCount + " 项");
    if (cachedCount) text.push(steamLabel(cachedPreviews) + " 本机缓存 " + cachedCount + " 项");
    if (gamePreviews || cachedCount) {
      if (count) text.push("游戏预览 " + coverage + " / " + count);
    } else {
      text.push(gamePreviewChecked ? "未连接游戏预览" : "正在连接游戏预览…");
    }
    const state = gamePreviews?.state ?? (cachedCount ? "cached" : gamePreviewChecked ? "offline" : "connecting");
    if (state === "waiting-build") text.push("请在游戏中进入建造界面");
    if (state === "collecting") text.push("正在采集");
    if (cratiorCount) text.push("Cratior 补充 " + cratiorCount + " 项");
    if (count > coverage + cratiorCount) text.push("缺图项显示轮廓");
    return {
      text: text.join(" · "), state, cratiorCount,
      offlineAvailable: !catalogLoaded || coverage < count,
      offlineEnabled: offlineArtwork,
    };
  }

  function refreshPreviewStatus() {
    const details = previewDetails();
    if (nativePreviewStatus.textContent !== details.text) nativePreviewStatus.textContent = details.text;
    nativePreviewStatus.dataset.state = details.state;
    credit.hidden = details.cratiorCount === 0;
    artDialog.refreshSources();
  }

  function acceptPreviewResult(data) {
    const previous = gamePreviews;
    gamePreviews = data?.ok ? readNativePreviews(data.source) : undefined;
    gamePreviewChecked = true;
    const imagesChanged = !sameNativeImages(previous, gamePreviews);
    const versionChanged = previous?.version !== gamePreviews?.version;
    if (imagesChanged || versionChanged) refreshArtwork();
    if ((!gamePreviews && previous?.state === "ready") ||
        (gamePreviews?.state === "ready" && (imagesChanged || versionChanged || previous?.state !== "ready"))) {
      void loadCachedPreviews();
    }
    refreshPreviewStatus();
  }

  function loadCachedPreviews() {
    cachedPreviewsRequest ??= fetch(nativeArtworkFile, { cache: "no-store" })
      .then(response => response.ok ? response.json() : undefined)
      .then(source => {
        const next = readNativePreviews(source);
        if (next?.state !== "ready" || !next.parts.size) return;
        const previous = cachedPreviews;
        cachedPreviews = next;
        if (!sameNativeImages(previous, next) || previous?.version !== next.version) refreshArtwork();
        refreshPreviewStatus();
      }).catch(() => {
        // A missing or unreadable local game cache does not prevent editing.
      }).finally(() => { cachedPreviewsRequest = undefined; });
    return cachedPreviewsRequest;
  }

  function stopPreviewPolling() {
    clearTimeout(previewRequestTimer);
    clearTimeout(previewPollTimer);
    previewId = undefined;
  }

  function finishPreviewRequest(data) {
    clearTimeout(previewRequestTimer);
    previewId = undefined;
    if (activeMode !== "blueprint") return;
    acceptPreviewResult(data);
    const delay = gamePreviews?.state === "collecting" ? 850 : gamePreviews?.state === "waiting-build" ? 1250 : 4000;
    previewPollTimer = setTimeout(requestGamePreviews, delay);
  }

  function requestGamePreviews() {
    if (!native || activeMode !== "blueprint" || previewId) return;
    previewId = crypto.randomUUID();
    previewRequestTimer = setTimeout(finishPreviewRequest, 5000);
    try {
      native.postMessage({ type: "native-part-previews", id: previewId, payload: {} });
    } catch {
      finishPreviewRequest();
    }
  }

  function loadOriginalArtwork() {
    originalsLoading ??= fetch(originalArtworkDirectory + "index.json")
      .then(response => response.ok ? response.json() : null)
      .then(manifest => {
        if (manifest?.source !== originalArtworkRepository || !manifest.parts ||
            typeof manifest.parts !== "object" || Array.isArray(manifest.parts)) return;
        const files = Object.entries(manifest.parts).filter(([id, file]) =>
          id && typeof file === "string" && /^[^\\/]+[.]png$/i.test(file));
        originalArtwork = new Map(files.map(([id, file]) =>
          [id, originalArtworkDirectory + encodeURIComponent(file)]));
        refreshArtwork();
        refreshPreviewStatus();
      }).catch(() => {
        // The part catalog and user's local previews are available independently.
      });
    return originalsLoading;
  }

  function artworkEntries() {
    const unknown = [...new Set(blueprint.parts.map(part => part.n))]
      .filter(id => !byId.has(id))
      .map(id => ({ id, key: id, label: id, categoryLabel: "当前蓝图", customOnly: true }));
    return [...entries, ...unknown];
  }

  function refreshArtwork() {
    if (catalogLoaded) applyCatalogFilter(true);
    if (activeMode === "blueprint") {
      const part = selectedPart();
      renderSkinPanel(part, part && entryFor(part));
      renderCanvas();
    }
  }

  function loadArtwork() {
    artworkLoading ??= artworkStore.list().then(value => {
      importedArtwork = value;
      refreshArtwork();
      artDialog.refresh?.();
    }).catch(error => status("本机贴图库无法读取：" + error.message));
    return artworkLoading;
  }

  const artDialog = createBlueprintArtDialog({
    catalog: artworkEntries,
    imports: artworkForEntry,
    previewDetails,
    setOfflineArtwork(enabled) {
      offlineArtwork = enabled;
      if (enabled) void loadOriginalArtwork();
      refreshArtwork();
      refreshPreviewStatus();
    },
    async put(entry, scope, file) {
      await loadArtwork();
      const key = artworkKey(entry, scope);
      const source = await artworkStore.put(key, file);
      importedArtwork.set(key, source);
      refreshArtwork();
      return source;
    },
    async remove(entry, scope) {
      await loadArtwork();
      const key = artworkKey(entry, scope);
      await artworkStore.remove(key);
      importedArtwork.delete(key);
      refreshArtwork();
    },
    onStatus: status,
  });

  function renderCanvas() {
    const interior = blueprint.interiorView === true;
    const partEntries = blueprint.parts.map(entryFor);
    const sleeves = currentInterstages(partEntries);
    view.render({
      selectedId: selectedIndex(),
      selectedIds: selection,
      parts: blueprint.parts.map((part, id) => {
        const entry = partEntries[id];
        const { x, y, rotation, scaleX, scaleY } = blueprintPartTransform(part);
        const { source: thumbnail, native, custom } = resolveArtwork(entry, part.n);
        const shell = stockFairingIds.has(part.n);
        const appearance = skinSource?.inspector(part, entry);
        const changedMaterial = Object.values(appearance?.slots ?? {}).some(slot => slot.changed && slot.id !== slot.default);
        const insideShell = shell && interior;
        const interstage = sleeves.get(id);
        const separator = stockSeparatorIds.has(part.n);
        const sleeveHeight = interstage?.height ?? part.N?.height;
        const extendedSeparator = separator && sleeveHeight > 0 &&
          !(part.n === "Separator New" && part.B?.truss_interstage === true);
        const ringIcon = extendedSeparator && sleeveHeight <= .7 && native && !changedMaterial &&
          Math.abs((part.N?.width ?? entry?.defaults?.N?.width) - entry?.defaults?.N?.width) < 1e-6;
        const useShellGeometry = shell && !custom && (!thumbnail || native);
        const skin = !custom || insideShell
          ? skinSource?.preview(part, entry, appearance,
            { insideShell, interior, interstage, hasRingIcon: ringIcon, useDefault: useShellGeometry || extendedSeparator })
          : undefined;
        return {
          id, name: part.n, x, y, angle: rotation, scaleX, scaleY,
          ...partArt(part, entry, interstage), thumbnail,
          nativeFraming: native === true,
          skin,
          // The game picker can return either side, depending on its build scene state.
          hideThumbnail: insideShell || (shell && native),
          thumbnailOverlay: ringIcon ? { width: entry.defaults.N.width, height: .5 } : undefined,
          layer: shell ? interior ? -1 : 1 : extendedSeparator ? .5 : 0,
        };
      }),
    });
  }

  function currentInterstages(partEntries) {
    interstages ??= resolveBlueprintInterstages(blueprint.parts, partEntries ?? blueprint.parts.map(entryFor), interstageCatalog);
    return interstages;
  }

  function loadInterstages() {
    interstagesLoading ??= fetch("./blueprint-interstages.json")
      .then(response => {
        if (!response.ok) throw new Error("分离环适配规则无法读取");
        return response.json();
      }).then(data => {
        interstageCatalog = data;
        interstages = undefined;
        if (activeMode === "blueprint") renderCanvas();
      }).catch(error => {
        interstagesLoading = undefined;
        if (activeMode === "blueprint") status(error.message);
      });
    return interstagesLoading;
  }

  function loadSkins() {
    skinsLoading ??= Promise.all(["./blueprint-skins.json", "./catalog.json"].map(async path => {
      const response = await fetch(path);
      if (!response.ok) throw new Error("贴图目录无法读取");
      return response.json();
    })).then(([metadata, catalog]) => {
      skinSource = createBlueprintSkinSource(metadata, catalog);
      view.setSkinCatalog(catalog);
      if (activeMode === "blueprint") refresh(false);
    }).catch(error => {
      skinsLoading = undefined;
      if (activeMode === "blueprint") status(error.message);
    });
    return skinsLoading;
  }

  function renderSkinPanel(part, entry) {
    const appearance = skinSource?.inspector(part, entry);
    if (appearance && Object.values(appearance.slots).some(slot => slot.changed)) {
      const custom = resolveArtwork(entry, part.n).custom;
      const skin = skinSource.preview(part, entry, appearance);
      if (custom) appearance.note = "画布使用自定义显示图，贴图设置会写入存档。";
      else if (!skin || !view.canRenderSkin(skin)) appearance.note = "此贴图会写入存档，画布显示零件原版预览。";
    }
    skinPanel.render(appearance);
    return appearance?.slots ?? {};
  }

  function snapshot() {
    return { text: serializeBlueprint(blueprint, { indent: 0 }), name, version, selection };
  }

  function record(stack, state) {
    stack.push(state);
    let remaining = stack.reduce((total, step) => total + step.text.length, 0);
    while (stack.length > 1 && (remaining > historyBudget || stack.length > 60)) {
      remaining -= stack.shift().text.length;
    }
  }

  function restore(state) {
    blueprint = parseBlueprint(state.text);
    interstages = undefined;
    ({ name, version, selection } = state);
  }

  function change(run, description) {
    view.cancelGesture?.();
    const previous = snapshot();
    const original = blueprint;
    const savedSleeves = new Set();
    for (const [id, { height, widthB }] of interstages ?? []) {
      const part = blueprint.parts[id];
      if (part.N?.height > 0 && Math.abs(part.N.height - height) < 1e-5 &&
          Math.abs(part.N.width_b - widthB) < 1e-5) savedSleeves.add(part);
    }
    try {
      run();
      interstages = undefined;
      if (blueprint === original && savedSleeves.size) {
        const sleeves = currentInterstages();
        for (const [id, part] of blueprint.parts.entries()) {
          if (savedSleeves.has(part) && !sleeves.has(id)) {
            // A previously snapped sleeve must collapse when its mating part is removed.
            part.N.height = 0;
            part.N.width_b = part.N.width ?? entryFor(part)?.defaults?.N?.width ?? 2;
          }
        }
      }
      const current = snapshot();
      if (current.text !== previous.text || current.name !== previous.name || current.version !== previous.version) {
        record(past, previous);
        future.length = 0;
        if (description) status(description);
      }
      refresh();
      return true;
    } catch (error) {
      restore(previous);
      refresh();
      status(error.message);
      return false;
    }
  }

  function stepHistory(redo) {
    view.cancelGesture?.();
    const from = redo ? future : past;
    const state = from.pop();
    if (!state) return;
    record(redo ? past : future, snapshot());
    restore(state);
    refresh();
    status(redo ? "已重做编辑。" : "已撤销编辑。");
  }

  function setSelection(indices) {
    const next = [...new Set(indices)].filter(index => getBlueprintPart(blueprint, index)).sort((a, b) => a - b);
    if (next.length === selection.length && next.every((index, item) => index === selection[item])) return;
    selection = next;
    refresh(false);
    if (selection.length === 1) $("bp-part-list").children[selection[0]]?.scrollIntoView({ block: "nearest" });
  }

  function select(index, { additive } = {}) {
    if (!additive) setSelection(index === null ? [] : [index]);
    else if (index !== null) setSelection(selection.includes(index) ? selection.filter(item => item !== index) : [...selection, index]);
  }

  function setSelectionTool(tool) {
    if (selectionTool === tool) return;
    selectionTool = tool;
    view.setTool(tool);
    refresh(false);
  }

  function registerPart(entry) {
    const previous = selectedPart();
    const center = Number.isFinite(blueprint.center) ? blueprint.center : 10;
    const wasEmpty = !blueprint.parts.length;
    if (change(() => {
      const part = createBlueprintPart(entry, { x: 0, y: 0 });
      const artwork = visibleBounds(part, partArt(part, entry));
      const stacking = previous
        ? visibleBounds(previous, partArt(previous, entryFor(previous), interstages?.get(selectedIndex()))) : null;
      const position = wasEmpty ? { x: center, y: 4 } : view.viewCenter();
      const x = (stacking?.centerX ?? position.x) - artwork.centerX;
      const y = (stacking ? stacking.maxY + .125 : position.y) - artwork.minY;
      selection = [addBlueprintPart(blueprint,
        setBlueprintPartTransform(part, { x: Number(x.toFixed(6)), y: Number(y.toFixed(6)) }))];
    }, "已添加 " + entry.label)) {
      if (wasEmpty) view.fit();
      $("bp-part-list").querySelector('button[aria-pressed="true"]')?.scrollIntoView({ block: "nearest" });
    }
  }

  function removePart() {
    if (!selection.length) return;
    change(() => {
      const first = selection[0];
      removeBlueprintParts(blueprint, selection);
      selection = blueprint.parts.length ? [Math.min(first, blueprint.parts.length - 1)] : [];
    }, "已删除所选零件。");
  }

  function duplicatePart() {
    if (!selection.length) return;
    if (change(() => { selection = duplicateBlueprintParts(blueprint, selection); }, "已复制所选零件。")) setSelectionTool("select");
  }

  function copyParts() {
    if (!selection.length) return;
    clipboard = selection.map(index => serializeBlueprintPart(getBlueprintPart(blueprint, index), { indent: 0 }));
    pasteCount = 0;
    $("bp-paste").disabled = false;
    status("已复制 " + clipboard.length + " 个零件，按 Ctrl+V 粘贴。");
  }

  function pasteParts() {
    if (!clipboard.length) return;
    const offset = .25 * (pasteCount + 1);
    if (change(() => {
      const copies = clipboard.map(text => {
        const part = parseBlueprintPart(text);
        return setBlueprintPartTransform(part, { x: part.p.x + offset, y: part.p.y + offset });
      });
      selection = appendBlueprintParts(blueprint, copies);
    }, "已粘贴 " + clipboard.length + " 个零件。")) {
      pasteCount++;
      setSelectionTool("select");
    }
  }

  function openMirror() {
    if (!selection.length) return;
    view.cancelGesture?.();
    $("bp-mirror-axis").value = Number.isFinite(blueprint.center) ? blueprint.center : 10;
    $("bp-mirror-dialog").showModal();
    view.setMirrorAxis?.($("bp-mirror-axis").valueAsNumber);
  }

  function applyMirror(event) {
    event.preventDefault();
    const axisX = $("bp-mirror-axis").valueAsNumber;
    if (!selection.length || !Number.isFinite(axisX)) return;
    const duplicate = event.submitter?.value !== "move";
    if (change(() => { selection = mirrorBlueprintParts(blueprint, selection, { axisX, duplicate }); },
      duplicate ? "已镜像复制所选零件。" : "已镜像所选零件。")) {
      $("bp-mirror-dialog").close();
      setSelectionTool("select");
    }
  }

  function moveOrRotate(changes) {
    const part = selectedPart();
    return Boolean(part && change(() => setBlueprintPartTransform(part, changes)));
  }

  function stepAngle(amount) {
    const current = selectedPart();
    if (current) moveOrRotate({ rotation: blueprintPartTransform(current).rotation + amount });
  }

  function applyCatalogFilter(keepScroll = false) {
    const query = $("bp-search").value.trim().toLowerCase();
    const category = $("bp-category").value;
    const shown = entries.filter((entry) =>
      (!category || entry.category === category || entry.categories?.includes(category)) &&
      (!query || [entry.label, entry.id, entry.categoryLabel].some(text => text?.toLowerCase().includes(query))));
    $("bp-catalog-count").textContent = catalogLoaded ? shown.length + " / " + entries.length : "";
    const scroll = keepScroll ? catalogList.scrollTop : 0;
    previews.disconnect();
    const list = document.createDocumentFragment();
    for (const entry of shown) {
      const row = node("li");
      const button = node("button");
      button.type = "button";
      button.dataset.catalogKey = entry.key ?? entry.id;
      button.title = "添加 " + entry.label;
      button.addEventListener("click", () => registerPart(entry));
      const thumb = node("span", undefined, "bp-catalog-thumb");
      const image = node("img");
      image.alt = "";
      image.decoding = "async";
      image.hidden = true;
      previewEntries.set(thumb, entry);
      thumb.append(image, icon("component"));
      const text = node("span", undefined, "bp-row-text");
      text.append(node("span", entry.label), node("small", entry.id));
      button.append(thumb, text, icon("plus"));
      row.append(button);
      list.append(row);
    }
    catalogList.replaceChildren(list);
    catalogList.scrollTop = scroll;
    for (const tile of catalogList.querySelectorAll(".bp-catalog-thumb")) previews.observe(tile);
    $("bp-palette-message").hidden = !catalogLoaded || Boolean(shown.length);
    if (catalogLoaded && !shown.length) $("bp-palette-message").textContent = "没有符合筛选条件的零件。";
  }

  async function loadCatalog() {
    if (catalogLoaded || catalogLoading) return;
    catalogLoading = true;
    $("bp-palette-message").hidden = false;
    $("bp-palette-message").textContent = "正在载入零件目录…";
    try {
      const result = await fetch("./blueprint-parts.json");
      if (!result.ok) throw new Error("资源加载失败");
      const data = await result.json();
      if (!Array.isArray(data) || !data.length) throw new Error("目录为空");
      entries = data;
      byId = new Map();
      const categories = new Map();
      for (const entry of entries) {
        if (!byId.has(entry.id)) byId.set(entry.id, []);
        byId.get(entry.id).push(entry);
        categories.set(entry.category, entry.categoryLabel ?? entry.category);
      }
      for (const [key, category] of categories) {
        const option = node("option", category);
        option.value = key;
        $("bp-category").append(option);
      }
      catalogLoaded = true;
      interstages = undefined;
      applyCatalogFilter();
      refresh();
      artDialog.refresh?.();
      refreshPreviewStatus();
      if (activeMode === "blueprint") view.fit();
    } catch (error) {
      $("bp-palette-message").hidden = false;
      $("bp-palette-message").textContent = "无法载入游戏零件目录。";
      status("零件目录加载失败：" + error.message);
    } finally {
      catalogLoading = false;
    }
  }

  function renderPartList(rebuild) {
    const list = $("bp-part-list");
    const picked = new Set(selection);
    if (rebuild || partsShown !== blueprint.parts) {
      const scroll = list.scrollTop;
      const fragment = document.createDocumentFragment();
      blueprint.parts.forEach((part, index) => {
        const row = node("li");
        const button = node("button");
        button.type = "button";
        button.dataset.partIndex = index;
        button.setAttribute("aria-pressed", String(picked.has(index)));
        const text = node("span", undefined, "bp-row-text");
        text.append(node("span", entryFor(part)?.label ?? part.n), node("small", part.n));
        button.append(node("span", String(index + 1), "bp-index"), text);
        button.addEventListener("click", event => select(index, { additive: event.ctrlKey || event.metaKey || event.shiftKey }));
        row.append(button);
        fragment.append(row);
      });
      list.replaceChildren(fragment);
      list.scrollTop = scroll;
      partsShown = blueprint.parts;
    } else if (pickedShown !== selection) {
      const previous = new Set(pickedShown);
      for (const index of previous) if (!picked.has(index)) {
        list.children[index]?.firstElementChild?.setAttribute("aria-pressed", "false");
      }
      for (const index of picked) if (!previous.has(index)) {
        list.children[index]?.firstElementChild?.setAttribute("aria-pressed", "true");
      }
    }
    pickedShown = selection;
  }

  function bindBlueprintField(input, commit) {
    const apply = () => commit(input);
    blueprintFields.set(input, apply);
    input.addEventListener("change", apply);
  }

  function parameterInput(part, group, key, value) {
    const input = node("input", undefined, "bp-param-input");
    input.setAttribute("aria-label", group + "." + key);
    if (typeof value === "boolean") {
      input.type = "checkbox";
      input.checked = value;
    } else {
      input.type = typeof value === "number" ? "number" : "text";
      input.step = "any";
      input.spellcheck = false;
      input.value = String(value);
    }
    bindBlueprintField(input, () => {
      const next = input.type === "checkbox" ? input.checked :
        input.type === "number" ? input.valueAsNumber : input.value;
      if (input.type === "number" && !Number.isFinite(next)) {
        input.value = String(value);
        status("请输入有效数字。");
        return false;
      }
      return next === value || change(() => { part[group][key] = next; });
    });
    return input;
  }

  function renderParameters(part, skinSlots) {
    const groups = document.createDocumentFragment();
    const skinKeys = new Set(Object.values(skinSlots).map(slot => slot.key));
    for (const [group, label] of Object.entries(parameterNames)) {
      const original = part[group];
      if (!original || typeof original !== "object" || Array.isArray(original)) continue;
      const values = Object.entries(original).filter(([key, value]) =>
        (group !== "T" || !skinKeys.has(key)) &&
        (typeof value === "number" && Number.isFinite(value) || ["string", "boolean"].includes(typeof value)));
      if (!values.length) continue;
      const details = node("details");
      details.open = openedGroups.has(group);
      details.addEventListener("toggle", () => details.open ? openedGroups.add(group) : openedGroups.delete(group));
      details.append(node("summary", label + " " + group));
      for (const [key, value] of values) {
        const row = node("label", undefined, "bp-var-row");
        const title = node("code", key);
        title.title = key;
        row.append(title, parameterInput(part, group, key, value));
        details.append(row);
      }
      groups.append(details);
    }
    $("bp-variables").replaceChildren(groups);
  }

  function showTransform(transform, preserveInput = false) {
    for (const [id, key] of Object.entries(transformFields)) {
      const field = $(id);
      if (!preserveInput || field !== document.activeElement) field.value = String(transform[key]);
    }
  }

  function refresh(rebuild = true) {
    const part = selectedPart();
    const entry = part && entryFor(part);
    $("bp-name").value = name;
    $("bp-undo").disabled = !past.length;
    $("bp-redo").disabled = !future.length;
    $("bp-interior-toggle").setAttribute("aria-pressed", String(blueprint.interiorView === true));
    $("bp-box").setAttribute("aria-pressed", String(selectionTool === "box"));
    $("bp-paste").disabled = !clipboard.length;
    $("bp-part-count").value = blueprint.parts.length + " 件";
    $("bp-empty").hidden = Boolean(blueprint.parts.length);
    $("bp-none").hidden = Boolean(selection.length);
    $("bp-selection-actions").hidden = !selection.length;
    $("bp-fields").hidden = !part;
    $("bp-selection").value = selection.length ? "已选 " + selection.length + " 件" : "";
    const hint = $("bp-canvas-hint");
    hint.textContent = selectionTool === "box" ? "拖动框选 · Shift 追加 · 中键平移"
      : selection.length > 1 ? "拖动所选可一起移动 · Ctrl+D 复制"
      : part ? "拖方块拉伸 · 拖圆柄旋转" : "滚轮缩放 · 拖动空白处平移";
    hint.title = selectionTool === "box" || selection.length > 1 ? "Ctrl+C 复制，Ctrl+V 粘贴。"
      : part ? "按住 Shift 拖角点可等比拉伸，旋转时按住 Shift 可按 15° 吸附。" : "";
    renderPartList(rebuild);
    const skinSlots = renderSkinPanel(part, entry);
    if (part) {
      $("bp-part-title").textContent = entry?.label ?? part.n;
      $("bp-part-id").textContent = part.n;
      showTransform(blueprintPartTransform(part));
      renderParameters(part, skinSlots);
    }
    stagingPanel.render({
      stages: blueprintStageRows(blueprint), selectedIds: selection,
      partLabel(index) {
        const item = getBlueprintPart(blueprint, index);
        return item ? entryFor(item)?.label ?? item.n : undefined;
      },
    });
    connectionPanel.render({ parts: blueprint.parts, selection });
    if (activeMode === "blueprint") renderCanvas();
  }

  function setMode(mode) {
    if (activeMode === mode) return;
    view.cancelGesture?.();
    activeMode = mode;
    document.body.dataset.editorMode = mode;
    for (const element of document.querySelectorAll("[data-workspace-mode]")) {
      element.hidden = element.dataset.workspaceMode !== mode;
    }
    $("editor-mode-mod").setAttribute("aria-pressed", String(mode === "mod"));
    $("editor-mode-blueprint").setAttribute("aria-pressed", String(mode === "blueprint"));
    document.dispatchEvent(new CustomEvent("editor-mode-change", { detail: mode }));
    if (mode !== "blueprint") {
      stopPreviewPolling();
      stagingPanel.setOpen(false);
      connectionPanel.setOpen(false);
      gamePreviews = undefined;
      gamePreviewChecked = !native;
      return;
    }
    refresh();
    if (catalogLoaded) applyCatalogFilter(true);
    if (fitWhenVisible) {
      view.fit();
      fitWhenVisible = false;
    }
    void loadCatalog();
    void loadSkins();
    void loadInterstages();
    void loadArtwork();
    void loadCachedPreviews();
    refreshPreviewStatus();
    requestGamePreviews();
  }

  function newBlueprint() {
    inputRun++;
    if (change(() => {
      blueprint = createBlueprint();
      name = defaultName;
      version = stockVersion;
      selection = [];
    }, "已新建火箭。")) view.fit();
  }

  async function importFiles(files) {
    if (!files.length) return;
    const request = ++inputRun;
    const versionFile = files.find(file => /^version\.txt$/i.test(file.name));
    const candidates = files.filter(file => file !== versionFile);
    const file = candidates.find(item => /^blueprint\.txt$/i.test(item.name)) ??
      (candidates.length === 1 ? candidates[0] : null);
    if (!file) { status("请选择一份 Blueprint.txt，可同时选择 Version.txt。"); return; }
    if (file.size > maxFileBytes || (versionFile?.size ?? 0) > 1024) {
      status("文件过大，无法载入。");
      return;
    }
    try {
      const loaded = parseBlueprint(await file.arrayBuffer());
      const loadedVersion = versionFile ? readVersion(await versionFile.text()) : stockVersion;
      if (request !== inputRun) return;
      if (change(() => {
        blueprint = loaded;
        name = blueprintName(file);
        version = loadedVersion;
        selection = [];
      }, "已打开 " + file.name + " · " + loaded.parts.length + " 个零件。")) view.fit();
    } catch (error) {
      if (request === inputRun) status("打开失败：" + error.message);
    }
  }

  function blueprintPayload() {
    const sleeves = currentInterstages();
    const saved = sleeves.size ? cloneBlueprint(blueprint) : blueprint;
    for (const [id, { height, widthB }] of sleeves) {
      const part = saved.parts[id];
      if (!part.N || typeof part.N !== "object" || Array.isArray(part.N)) part.N = {};
      part.N.height = Math.max(0, height);
      part.N.width_b = widthB;
    }
    const text = serializeBlueprint(saved);
    if (new Blob([text]).size > maxFileBytes) throw new Error("蓝图大小超过 24 MB。");
    return { name: currentName(), version, blueprint: text };
  }

  function exportBlueprint() {
    if (exportId) return;
    const commit = blueprintFields.get(document.activeElement);
    if (commit && !commit()) return;
    let payload;
    try { payload = blueprintPayload(); }
    catch (error) { status("导出失败：" + error.message); return; }
    if (!native) {
      download(new Blob([payload.blueprint], { type: "text/plain;charset=utf-8" }), "Blueprint.txt");
      status("已下载 Blueprint.txt。");
      return;
    }
    exportId = crypto.randomUUID();
    $("bp-export").disabled = true;
    try {
      native.postMessage({ type: "export-blueprint", id: exportId, payload });
    } catch (error) {
      exportId = undefined;
      $("bp-export").disabled = false;
      status("导出失败：" + error.message);
    }
  }

  function openJson(part) {
    if (part && !selectedPart()) return;
    editedRaw = part ? selectedIndex() : null;
    $("bp-json-heading").textContent = part ? "零件 JSON" : "蓝图 JSON";
    $("bp-json-text").value = part ? serializeBlueprintPart(selectedPart()) : serializeBlueprint(blueprint, { bom: false });
    $("bp-json-message").textContent = "";
    $("bp-json-dialog").showModal();
    $("bp-json-text").focus();
  }

  function applyJson(event) {
    event.preventDefault();
    const source = $("bp-json-text").value;
    if (new Blob([source]).size > maxFileBytes) {
      $("bp-json-message").textContent = "JSON 文件过大。";
      return;
    }
    try {
      const edited = editedRaw === null
        ? parseBlueprint((serializeBlueprint(blueprint, { indent: 0 }).startsWith("\uFEFF") ? "\uFEFF" : "") + source)
        : parseBlueprintPart(source);
      if (change(() => {
        if (editedRaw === null) {
          blueprint = edited;
          selection = selection.filter(index => getBlueprintPart(blueprint, index));
        } else {
          blueprint.parts[editedRaw] = edited;
        }
      }, "已应用 JSON 参数。")) $("bp-json-dialog").close();
    } catch (error) {
      $("bp-json-message").textContent = error.message;
    }
  }

  $("editor-mode-mod").addEventListener("click", () => setMode("mod"));
  $("editor-mode-blueprint").addEventListener("click", () => setMode("blueprint"));
  $("bp-search").addEventListener("input", () => applyCatalogFilter());
  $("bp-category").addEventListener("change", () => applyCatalogFilter());
  $("bp-art-library").addEventListener("click", () => artDialog.open());
  $("bp-part-art").addEventListener("click", () => {
    const part = selectedPart();
    if (!part) return;
    const entry = entryFor(part);
    artDialog.open(entry?.key ?? part.n);
  });
  $("bp-new").addEventListener("click", newBlueprint);
  $("bp-open").addEventListener("click", () => $("bp-file").click());
  $("bp-file").addEventListener("change", (event) => {
    const files = [...event.target.files];
    event.target.value = "";
    void importFiles(files);
  });
  $("bp-export").addEventListener("click", exportBlueprint);
  const adb = createBlueprintAdb({ payload: blueprintPayload, native, onStatus: status });
  $("bp-adb-open").addEventListener("click", () => adb.open());
  bindBlueprintField($("bp-name"), input => input.value === name || change(() => { name = input.value; }));
  $("bp-undo").addEventListener("click", () => stepHistory(false));
  $("bp-redo").addEventListener("click", () => stepHistory(true));
  $("bp-out").addEventListener("click", () => view.zoom(1 / 1.25));
  $("bp-in").addEventListener("click", () => view.zoom(1.25));
  $("bp-fit").addEventListener("click", () => view.fit());
  $("bp-box").addEventListener("click", () => setSelectionTool(selectionTool === "box" ? "select" : "box"));
  $("bp-paste").addEventListener("click", pasteParts);
  $("bp-grid").addEventListener("click", () => {
    grid = !grid;
    $("bp-grid").setAttribute("aria-pressed", String(grid));
    view.setGrid(grid, snap ? .25 : 0);
  });
  $("bp-snap").addEventListener("click", () => {
    snap = !snap;
    $("bp-snap").setAttribute("aria-pressed", String(snap));
    view.setGrid(grid, snap ? .25 : 0);
  });
  $("bp-interior-toggle").addEventListener("click", () => {
    const interior = blueprint.interiorView !== true;
    change(() => { blueprint.interiorView = interior; }, interior ? "内部视图已开启。" : "内部视图已关闭。");
  });
  $("bp-duplicate").addEventListener("click", duplicatePart);
  $("bp-mirror").addEventListener("click", openMirror);
  $("bp-mirror-dialog").querySelector("form").addEventListener("submit", applyMirror);
  $("bp-mirror-dialog").addEventListener("close", () => view.setMirrorAxis?.(null));
  $("bp-mirror-axis").addEventListener("input", (event) => {
    const axisX = event.target.valueAsNumber;
    view.setMirrorAxis?.(Number.isFinite(axisX) ? axisX : null);
  });
  $("bp-mirror-close").addEventListener("click", () => $("bp-mirror-dialog").close());
  $("bp-remove").addEventListener("click", removePart);
  $("bp-rotate-left").addEventListener("click", () => stepAngle(90));
  $("bp-rotate-right").addEventListener("click", () => stepAngle(-90));
  $("bp-raw").addEventListener("click", () => openJson(false));
  $("bp-part-raw").addEventListener("click", () => openJson(true));
  $("bp-json-dialog").querySelector("form").addEventListener("submit", applyJson);
  $("bp-json-close").addEventListener("click", () => $("bp-json-dialog").close());
  for (const [id, field] of Object.entries(transformFields)) {
    bindBlueprintField($(id), input => {
      const value = input.valueAsNumber;
      if (Number.isFinite(value)) {
        const part = selectedPart();
        return (part && blueprintPartTransform(part)[field] === value) || moveOrRotate({ [field]: value });
      }
      refresh(false);
      status("请输入有效数字。");
      return false;
    });
  }
  native?.addEventListener("message", ({ data }) => {
    if (data?.type === "native-part-previews-result" && previewId && data.id === previewId) {
      finishPreviewRequest(data);
      return;
    }
    if (data?.type !== "blueprint-export-result" || data.id !== exportId) return;
    exportId = undefined;
    $("bp-export").disabled = false;
    status(data.canceled ? "已取消导出。" : data.ok ? data.message : "导出失败：" + data.message);
  });

  document.addEventListener("keydown", (event) => {
    if (activeMode !== "blueprint" || event.defaultPrevented || document.querySelector("dialog:modal") || event.isComposing) return;
    const key = event.key.toLowerCase();
    const shortcut = event.ctrlKey || event.metaKey;
    const inField = event.target.closest("input, select, textarea, [contenteditable]");
    if (key === "escape" && view.cancelGesture?.()) event.preventDefault();
    else if (!inField && !shortcut && key === "escape" && selectionTool === "box") {
      setSelectionTool("select");
      event.preventDefault();
    } else if (!inField && !shortcut && !event.altKey && key === "q" && !event.repeat) {
      setSelectionTool(selectionTool === "box" ? "select" : "box");
      event.preventDefault();
    }
    else if (shortcut && key === "o") { event.preventDefault(); $("bp-file").click(); }
    else if (shortcut && key === "s") { event.preventDefault(); exportBlueprint(); }
    else if (!inField && shortcut && (key === "z" || key === "y")) {
      event.preventDefault();
      stepHistory(event.shiftKey || key === "y");
    } else if (!inField && shortcut && key === "c" && selection.length && !window.getSelection()?.toString()) {
      event.preventDefault();
      copyParts();
    } else if (!inField && shortcut && key === "v" && clipboard.length) {
      event.preventDefault();
      pasteParts();
    } else if (!inField && shortcut && key === "d") {
      event.preventDefault();
      duplicatePart();
    } else if (!inField && key === "delete") {
      event.preventDefault();
      removePart();
    }
  });
}

makeBlueprintEditor();
