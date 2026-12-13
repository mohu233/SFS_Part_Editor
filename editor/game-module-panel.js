import { DEFAULT_FLAME_SCALE, DEFAULT_FLAME_STYLE, DEFAULT_GIMBAL_ANGLE, FLAME_STYLES, MAX_FLAME_SCALE,
  MAX_GIMBAL_ANGLE, MAX_GIMBAL_POINTS, MIN_FLAME_SCALE, MODULE_EXHAUST_LIMIT, MODULE_POSITION_RANGE,
  MODULE_SIZE_RANGE, ENGINE_GROUP_COLORS, MAX_ENGINE_GROUPS, MAX_ENGINE_GROUP_ZONES, gameModuleDefinitions,
  isInteractiveModule, MAX_RCS_ACTIVATION_AREAS, moduleActivationField, moduleActivationMode,
  rcsActivationAreas, rcsActivationMirrors } from "./game-modules.js";

const kinds = {
  heatShield: { label: "隔热罩", fields: [["tolerance", "耐热等级"]] },
  control: { label: "控制模块", fields: [["torque", "扭矩", "kN"]] },
  solar: { label: "太阳能板", fields: [] },
  engine: { label: "发动机", fields: [["thrust", "推力", "t"], ["isp", "比冲", "s"]],
    point: ["mount", "安装点"], width: ["mountWidth", "安装宽度"] },
  rcs: { label: "姿控喷口（RCS）", fields: [["thrust", "推力", "t"], ["isp", "比冲", "s"], ["propellant", "姿控推进剂", "t"]] },
  separator: { label: "分离环", fields: [["force", "分离力度", "kN"]],
    point: ["position", "分离点"], width: ["width", "分离宽度"] },
  fairing: { label: "整流罩", fields: [] },
  fuel: { label: "液体燃料箱", fields: [["capacity", "燃料容量", "t"], ["amount", "初始燃料", "t"]] },
  escapeTower: { label: "逃逸塔", fields: [["thrust", "推力", "t"], ["isp", "比冲", "s"], ["propellant", "固体推进剂", "t"]],
    point: ["position", "推力点"] },
  docking: { label: "对接", fields: [] },
  parachute: { label: "降落伞", fields: [["canopyCount", "主伞数量", "具"], ["canopyScale", "单伞尺寸", "×"]] },
};

const coordinate = new Intl.NumberFormat("zh-CN", { maximumFractionDigits: 3, useGrouping: false });

function activationText(vertices) {
  const xs = vertices.map(({ x }) => x), ys = vertices.map(({ y }) => y);
  const range = values => [Math.min(...values), Math.max(...values)].map(number => coordinate.format(number)).join(" 至 ");
  return "本地 X " + range(xs) + " m，Y " + range(ys) + " m";
}

function fieldInput(key, label, unit, [, min, max], commit) {
  const field = document.createElement("label");
  field.className = "field";
  const heading = document.createElement("span");
  heading.textContent = label;
  field.append(heading);
  const level = key === "tolerance";
  const control = document.createElement(level ? "select" : "input");
  control.id = "game-module-" + key;
  if (level) {
    ["低", "中", "高"].forEach((name, value) => control.add(new Option(name, String(value))));
    field.append(control);
  } else {
    control.type = "number";
    control.step = key === "canopyCount" ? "1" : "any";
    control.min = String(min);
    control.max = String(max);
    const number = document.createElement("span");
    number.className = "number-field";
    number.append(control);
    if (unit) {
      const suffix = document.createElement("span");
      suffix.textContent = unit;
      number.append(suffix);
    }
    field.append(number);
    control.addEventListener("keydown", event => {
      if (event.key === "Enter") {
        event.preventDefault();
        control.blur();
      }
    });
  }
  control.addEventListener("change", () => commit(key, control, level ? Number(control.value) : control.valueAsNumber));
  return { field, control };
}

export function createGameModulePanel({ addModule, removeModule, updateModule, beginActivation,
  clearActivation, changeActivationMode, changeActivationState, exportPack, onSelectionChange,
  beginRcsZone, selectRcsZone, removeRcsZone,
  addEngineGroup, selectEngineGroup, renameEngineGroup, removeEngineGroup, assignEnginePoint,
  selectEngineZone, beginEngineZone, removeEngineZone,
  startGimbalPlacement, selectGimbalPoint, removeGimbalPoint,
  toggleFlamePreview, setGimbalPreview, commitGimbalMembers, cancelGimbalMembers, clearGimbalMembers,
  startDockingPlacement, removeDockingFace, startParachutePlacement, clearParachutePosition }) {
  const $ = id => document.getElementById("game-module-" + id);
  const panel = $("panel"), picker = $("kind"), list = $("list"), detail = $("detail");
  const values = $("values"), remove = $("remove"), add = $("add");
  const activation = $("activation"), draw = $("activation-draw"), clear = $("activation-clear");
  const activationMode = $("activation-mode"), activationState = $("activation-state");
  const activationEdgeOption = activationMode.querySelector('option[value="edge"]');
  const activationActions = $("activation-actions");
  const rcsActivation = $("rcs-activation"), rcsZones = $("rcs-zones");
  const addRcsZone = $("rcs-zone-add"), redrawRcsZone = $("rcs-zone-redraw"), rcsZoneRows = [];
  const status = $("activation-status"), solarStatus = $("solar-status"), pack = $("pack-export");
  const fairingJettison = $("fairing-jettison"), fairingJettisonField = $("fairing-jettison-field");
  const docking = $("docking"), dockingSelect = $("docking-select");
  const dockingList = $("docking-list"), dockingStatus = $("docking-status");
  const parachute = $("parachute"), parachutePlace = $("parachute-place");
  const parachuteClear = $("parachute-clear"), parachuteStatus = $("parachute-status");
  const engineGroups = $("engine-groups"), groupList = $("engine-group-list"), zoneList = $("engine-group-zones");
  const groupDetail = $("engine-group-detail"), groupName = $("engine-group-name"), groupStatus = $("engine-group-status");
  const addGroup = $("engine-group-add"), removeGroup = $("engine-group-remove");
  const addZone = $("engine-group-zone-add"), redrawZone = $("engine-group-zone-redraw");
  const gimbalGroup = $("gimbal-group"), gimbalGroupField = $("gimbal-group-field");
  const groupRows = new Map(), zoneRows = [];
  const gimbal = $("gimbal"), gimbalList = $("gimbal-list"), place = $("gimbal-place");
  const outlet = $("gimbal-exit"), resetOutlet = $("gimbal-exit-clear");
  const membersStart = $("gimbal-members-start"), membersCommit = $("gimbal-members-commit");
  const membersCancel = $("gimbal-members-cancel"), membersClear = $("gimbal-members-clear");
  const membersStatus = $("gimbal-members-status"), membersHint = $("gimbal-members-hint");
  const angle = fieldInput("gimbalAngle", "最大偏转角", "°", [DEFAULT_GIMBAL_ANGLE, 0, MAX_GIMBAL_ANGLE], commit);
  $("gimbal-angle-field").append(angle.field);
  const nozzleWidth = optionalInput("gimbal-width", "喷口宽度", "m", MODULE_SIZE_RANGE, value => {
    const points = selectedModule()?.gimbalPoints;
    const index = state.gimbalPointIndex;
    const point = points?.[index];
    if (!point || point.width === value) return;
    const updated = points.slice();
    updated[index] = { ...point, width: value };
    updateModule("engine", { gimbalPoints: updated });
  }, () => selectedModule()?.gimbalPoints?.[state.gimbalPointIndex]?.width);
  $("gimbal-exit-status").after(nozzleWidth.field);
  const gimbalRows = [];
  const flame = $("flame"), flameStyle = $("flame-style"), flamePreview = $("flame-preview");
  const deflection = $("flame-deflection"), deflectionValue = $("flame-deflection-value");
  Object.entries(FLAME_STYLES).forEach(([style, name]) => flameStyle.add(new Option(name, style)));
  const flameScales = new Map();
  for (const [key, id, label] of [["widthScale", "flame-width-scale", "宽度倍率"],
    ["lengthScale", "flame-length-scale", "长度倍率"]]) {
    const { field, control } = fieldInput(id, label, "×", [DEFAULT_FLAME_SCALE, MIN_FLAME_SCALE, MAX_FLAME_SCALE],
      (_, target, value) => commitFlameScale(key, target, value));
    $("flame-scales").append(field);
    flameScales.set(key, control);
  }
  const selection = new Map(), rows = new Map(), fields = new Map();
  const detailInputs = new Map();
  const exhaustEditor = createExhaustEditor();
  values.after(exhaustEditor.panel);
  const empty = document.createElement("p");
  empty.className = "list-empty";
  empty.textContent = "尚未添加功能模块";
  let state = {};
  let available = "";
  let displayedKind;

  function selectedKind() {
    return selection.get(state.component?.id) ?? null;
  }

  function selectedModule() {
    return state.modules?.find(({ kind }) => kind === selectedKind());
  }

  function selectedEngineGroup(module = selectedModule()) {
    const groups = module?.kind === "engine" ? module.activationGroups ?? [] : [];
    return groups.find(group => group.id === state.engineGroupId) ?? groups[0];
  }

  function setSelectedRow(button, selected) {
    button.classList.toggle("is-selected", selected);
    button.setAttribute("aria-pressed", String(selected));
  }

  function engineGroupRow(id) {
    const button = document.createElement("button");
    button.type = "button";
    button.className = "list-item";
    button.dataset.engineGroupId = id;
    const title = document.createElement("span");
    title.className = "game-module-engine-group-indicator";
    const summary = document.createElement("small");
    button.append(title, summary);
    button.addEventListener("click", () => selectEngineGroup(id));
    return { button, title, summary };
  }

  function activationZoneRow(index, host, kind, selectZone, removeZone) {
    const row = document.createElement("div");
    row.className = "game-module-zone-row";
    const button = document.createElement("button");
    button.type = "button";
    button.className = "list-item";
    button.dataset[kind + "ZoneIndex"] = String(index);
    const title = document.createElement("span");
    title.textContent = "区域 " + (index + 1);
    const coords = document.createElement("small");
    button.append(title, coords);
    button.addEventListener("click", () => selectZone(index));
    const remove = document.createElement("button");
    remove.type = "button";
    remove.className = "icon-button";
    remove.dataset[kind + "ZoneRemove"] = String(index);
    remove.title = "删除区域 " + (index + 1);
    remove.setAttribute("aria-label", remove.title);
    const svg = document.createElementNS("http://www.w3.org/2000/svg", "svg");
    svg.setAttribute("aria-hidden", "true");
    const use = document.createElementNS(svg.namespaceURI, "use");
    use.setAttribute("href", "#i-delete");
    svg.append(use);
    remove.append(svg);
    remove.addEventListener("click", () => removeZone(index));
    row.append(button, remove);
    host.append(row);
    return { row, button, coords };
  }

  function engineZoneRow(index) {
    return activationZoneRow(index, zoneList, "engine", offset => {
      const group = selectedEngineGroup();
      if (group) selectEngineZone(group.id, offset);
    }, offset => {
      const group = selectedEngineGroup();
      if (group) removeEngineZone(group.id, offset);
    });
  }

  function refreshRcsZones(module) {
    const areas = rcsActivationAreas(module);
    const mirrored = rcsActivationMirrors(module);
    for (const [index, corners] of areas.entries()) {
      const row = rcsZoneRows[index] ?? (rcsZoneRows[index] = activationZoneRow(index, rcsZones, "rcs", selectRcsZone, removeRcsZone));
      row.coords.textContent = activationText(corners) + (mirrored.includes(index) ? " · 随零件镜像" : "");
      setSelectedRow(row.button, state.rcsZoneIndex === index);
    }
    for (const { row } of rcsZoneRows.splice(areas.length)) row.remove();

    const capture = state.rcsZoneCapture;
    const adding = Boolean(capture && capture.zoneIndex == null);
    const redrawing = Number.isInteger(capture?.zoneIndex);
    addRcsZone.disabled = !adding && areas.length >= MAX_RCS_ACTIVATION_AREAS;
    addRcsZone.setAttribute("aria-pressed", String(adding));
    addRcsZone.querySelector("span").textContent = adding ? "取消框选" : "添加激活区";
    redrawRcsZone.hidden = !areas[state.rcsZoneIndex] && !redrawing;
    redrawRcsZone.setAttribute("aria-pressed", String(redrawing));
    redrawRcsZone.textContent = redrawing ? "取消重新框选" : "重新框选所选区域";
    status.dataset.state = !capture && areas.length ? "ready" : "";
    status.textContent = capture ? "在画布拖出矩形，按 Esc 取消"
      : areas.length ? "已设置 " + areas.length + " 个激活区" : "尚未设置激活区，可逐个框选添加。";
  }

  function refreshEngineGroups(module) {
    engineGroups.hidden = module?.kind !== "engine";
    if (engineGroups.hidden) return;
    const groups = module.activationGroups ?? [];
    const pointCount = module.gimbalPoints?.length ?? 0;
    const group = selectedEngineGroup(module);
    const groupIds = new Set(groups.map(item => item.id));
    for (const [id, row] of groupRows) {
      if (groupIds.has(id)) continue;
      row.button.remove();
      groupRows.delete(id);
    }
    for (const [index, item] of groups.entries()) {
      if (!groupRows.has(item.id)) groupRows.set(item.id, engineGroupRow(item.id));
      const { button, title, summary } = groupRows.get(item.id);
      if (groupList.children[index] !== button) groupList.insertBefore(button, groupList.children[index] ?? null);
      title.textContent = item.name;
      title.style.setProperty("--engine-group-color", ENGINE_GROUP_COLORS[index % ENGINE_GROUP_COLORS.length]);
      const count = item.pointIndices.length;
      const thrust = pointCount ? module.thrust * count / pointCount : 0;
      summary.textContent = count + " 个喷口 · " + coordinate.format(thrust) + " t · " + item.zones.length + " 个区域";
      setSelectedRow(button, item.id === group?.id);
    }
    addGroup.disabled = !pointCount || groups.length >= MAX_ENGINE_GROUPS;
    addGroup.title = !pointCount ? "先在喷口偏转中放置喷口" : groups.length >= MAX_ENGINE_GROUPS ? "已达分组上限" : "";
    const empty = $("engine-group-empty");
    empty.hidden = Boolean(group);
    empty.textContent = pointCount ? "按喷口分组后，可在游戏里分别点火。" : "先在喷口偏转中放置喷口，再创建分组。";
    groupDetail.hidden = !group;
    if (!group) return;

    if (document.activeElement !== groupName || groupName.dataset.groupId !== group.id) {
      groupName.value = group.name;
      groupName.dataset.groupId = group.id;
    }
    for (const [index, corners] of group.zones.entries()) {
      const row = zoneRows[index] ?? (zoneRows[index] = engineZoneRow(index));
      row.coords.textContent = activationText(corners);
      setSelectedRow(row.button, index === state.engineZoneIndex);
    }
    for (const { row } of zoneRows.splice(group.zones.length)) row.remove();

    const adding = state.engineGroupCapture?.groupId === group.id && state.engineGroupCapture.zoneIndex == null;
    const replacingIndex = state.engineGroupCapture?.groupId === group.id ? state.engineGroupCapture.zoneIndex : undefined;
    const redrawing = Number.isInteger(replacingIndex);
    addZone.disabled = !adding && group.zones.length >= MAX_ENGINE_GROUP_ZONES;
    addZone.setAttribute("aria-pressed", String(adding));
    addZone.querySelector("span").textContent = adding ? "取消框选" : "框选区域";
    redrawZone.hidden = !group.zones[state.engineZoneIndex] && !redrawing;
    redrawZone.setAttribute("aria-pressed", String(redrawing));
    redrawZone.textContent = redrawing ? "取消重新框选" : "重新框选所选区域";
    groupStatus.textContent = adding || redrawing ? "在画布拖出矩形 · Esc 取消"
      : !group.pointIndices.length ? "在喷口偏转中为本组分配喷口。"
        : !group.zones.length ? "框选可触发本组的区域，可添加多个。" : "";
  }

  function refreshGroupAssignment(groups, point, index) {
    gimbalGroupField.hidden = !point || !groups.length;
    if (gimbalGroupField.hidden) return;
    const signature = JSON.stringify(groups.map(({ id, name }) => [id, name]));
    if (gimbalGroup.dataset.options !== signature) {
      gimbalGroup.replaceChildren(new Option("未分组", ""), ...groups.map(({ id, name }) => new Option(name, id)));
      gimbalGroup.dataset.options = signature;
    }
    gimbalGroup.value = groups.find(({ pointIndices }) => pointIndices.includes(index))?.id ?? "";
  }

  function commit(key, control, value) {
    const module = selectedModule();
    if (!module) return;
    if (!Number.isFinite(value) || !control.checkValidity()) {
      control.value = module[key] ?? (key === "gimbalAngle" ? DEFAULT_GIMBAL_ANGLE : "");
      return;
    }
    if (value !== module[key]) {
      const patch = { [key]: value };
      if (module.kind === "fuel" && key === "capacity" && module.amount > value) patch.amount = value;
      updateModule(module.kind, patch);
    }
    const updated = selectedModule();
    if (updated?.kind === module.kind) control.value = updated[key] ?? (key === "gimbalAngle" ? DEFAULT_GIMBAL_ANGLE : "");
  }

  function optionalInput(key, label, unit, range, write, read, placeholder = "自动") {
    const { field, control } = fieldInput(key, label, unit, range, (_, input, value) => {
      if (input.checkValidity()) write(Number.isFinite(value) ? value : undefined);
      input.value = read() ?? "";
    });
    control.placeholder = placeholder;
    return { field, control, refresh() { if (document.activeElement !== control) control.value = read() ?? ""; } };
  }

  function appendLocationInputs(kind, spec) {
    if (spec.point) {
      const [key, label] = spec.point;
      for (const axis of ["x", "y"]) {
        const input = optionalInput(key + "-" + axis, label + "本地 " + axis.toUpperCase(), "m", MODULE_POSITION_RANGE,
          value => {
            const point = selectedModule()?.[key];
            if (value !== point?.[axis]) updateModule(kind, { [key]: value === undefined ? undefined : { x: 0, y: 0, ...point, [axis]: value } });
          }, () => selectedModule()?.[key]?.[axis]);
        detailInputs.set(key + axis, input);
        values.append(input.field);
      }
    }
    if (spec.width) {
      const [key, label] = spec.width;
      const input = optionalInput(key, label, "m", MODULE_SIZE_RANGE,
        value => { if (value !== selectedModule()?.[key]) updateModule(kind, { [key]: value }); },
        () => selectedModule()?.[key]);
      detailInputs.set(key, input);
      values.append(input.field);
    }
    if (kind === "separator") appendSettingToggle(kind, "activatedByLES", "逃逸点火时联动分离");
    if (kind === "escapeTower") {
      appendSettingToggle(kind, "poweredJettison", "正常抛塔时点火");
      appendSettingToggle(kind, "orangeFlame", "橙黄色尾焰");
    }
  }

  function appendSettingToggle(kind, key, text) {
    const field = document.createElement("label");
    field.className = "check-field";
    const checkbox = document.createElement("input");
    checkbox.type = "checkbox";
    checkbox.id = "game-module-" + key;
    const caption = document.createElement("span");
    caption.textContent = text;
    field.append(checkbox, caption);
    checkbox.addEventListener("change", () => updateModule(kind, { [key]: checkbox.checked }));
    detailInputs.set(key, { refresh() { checkbox.checked = selectedModule()?.[key] === true; } });
    values.append(field);
  }

  function createExhaustEditor() {
    const panel = document.createElement("details");
    panel.id = "game-module-exhausts";
    panel.className = "game-module-gimbal";
    panel.hidden = true;
    const caption = document.createElement("summary");
    const actions = document.createElement("div");
    actions.className = "game-module-gimbal-member-actions";
    const picker = document.createElement("select");
    picker.id = "game-module-exhaust-index";
    picker.setAttribute("aria-label", "选择喷口");
    const button = (label, id) => {
      const button = document.createElement("button");
      button.type = "button";
      button.className = "command";
      button.id = "game-module-exhaust-" + id;
      button.textContent = label;
      return button;
    };
    const append = button("添加", "add");
    const remove = button("删除", "remove");
    const note = document.createElement("p");
    note.className = "game-module-note";
    const inputs = document.createElement("div");
    inputs.className = "game-module-values";
    actions.append(picker, append, remove);
    panel.append(caption, actions, inputs, note);
    let currentKind, currentId, index = 0, renderedCount = -1;
    const fields = [];
    const fieldSpecs = [
      ["x", "本地 X", "m", MODULE_POSITION_RANGE], ["y", "本地 Y", "m", MODULE_POSITION_RANGE],
      ["width", "尾焰宽度", "m", MODULE_SIZE_RANGE],
    ];
    const rcsSpecs = [["length", "尾焰长度", "m", MODULE_SIZE_RANGE],
      ["dx", "推力方向 X", "", [0, -600, 600]], ["dy", "推力方向 Y", "", [1, -600, 600]],
      ["thrust", "单喷口推力", "t", gameModuleDefinitions.rcs.fields.thrust]];
    const listKey = () => currentKind === "rcs" ? "nozzles" : "exhausts";
    const currentList = () => selectedModule()?.[listKey()] ?? [];

    function refresh(module) {
      const kind = module?.kind;
      panel.hidden = kind !== "rcs" && kind !== "escapeTower";
      if (panel.hidden) return;
      const records = module[kind === "rcs" ? "nozzles" : "exhausts"] ?? [];
      if (currentKind !== kind || currentId !== state.component.id) {
        currentId = state.component.id;
        index = 0;
        panel.open = false;
      }
      if (currentKind !== kind) {
        currentKind = kind;
        fields.length = 0;
        inputs.replaceChildren();
        const extras = kind === "rcs" ? rcsSpecs : [["angle", "尾焰角", "°", [0, -360, 360]]];
        for (const [key, label, unit, range] of [...fieldSpecs, ...extras]) {
          const input = optionalInput("exhaust-" + key, label, unit, range, value => {
            const list = currentList().slice();
            if (!list[index]) return;
            if (["x", "y", "dx", "dy"].includes(key) && value === undefined) return;
            if (list[index][key] === value) return;
            list[index] = { ...list[index], [key]: value };
            updateModule(currentKind, { [listKey()]: list });
          }, () => currentList()[index]?.[key]);
          inputs.append(input.field);
          fields.push(input);
        }
      }
      caption.textContent = "喷口参数（" + records.length + "）";
      if (records.length !== renderedCount) {
        picker.replaceChildren(...records.map((_, i) => new Option("喷口 " + (i + 1), String(i))));
        renderedCount = records.length;
      }
      index = Math.min(index, Math.max(0, records.length - 1));
      picker.value = String(index);
      picker.disabled = !records.length;
      remove.disabled = !records.length;
      append.disabled = records.length >= MODULE_EXHAUST_LIMIT;
      inputs.hidden = !records.length;
      note.hidden = Boolean(records.length);
      note.textContent = kind === "rcs" ? "未添加时，导出会使用默认的四向喷口。" : "添加尾焰喷口后，逃逸点火时会显示尾焰。";
      fields.forEach(input => input.refresh());
    }

    picker.addEventListener("change", () => {
      index = Number(picker.value);
      refresh(selectedModule());
    });
    append.addEventListener("click", () => {
      const list = currentList();
      if (list.length >= MODULE_EXHAUST_LIMIT) return;
      const nozzle = currentKind === "rcs" ? { x: 0, y: 0, dx: 0, dy: 1 } : { x: 0, y: 0 };
      index = list.length;
      updateModule(currentKind, { [listKey()]: [...list, nozzle] });
    });
    remove.addEventListener("click", () => {
      const list = currentList().filter((_, i) => i !== index);
      index = Math.min(index, Math.max(0, list.length - 1));
      updateModule(currentKind, { [listKey()]: list });
    });
    return { panel, refresh };
  }

  function select(kind) {
    if (!state.component || (kind !== null && !state.modules.some(module => module.kind === kind))) return;
    if (selectedKind() === kind) return;
    selection.set(state.component.id, kind);
    refreshRows();
    refreshDetails();
    onSelectionChange?.(kind);
  }

  function refreshPicker() {
    const used = new Set(state.modules.map(({ kind }) => kind));
    const opts = Object.keys(kinds).filter(kind => Object.hasOwn(gameModuleDefinitions, kind) && !used.has(kind));
    const key = opts.join(",");
    if (key !== available || !picker.options.length) {
      const previous = picker.value;
      picker.replaceChildren(new Option(opts.length ? "选择功能模块" : "所有模块已添加", ""),
        ...opts.map(kind => new Option(kinds[kind].label, kind)));
      if (opts.includes(previous)) picker.value = previous;
      available = key;
    }
    picker.disabled = !opts.length;
    add.disabled = !picker.value;
  }

  function refreshRows() {
    const modules = state.modules;
    const wanted = new Set(modules.map(({ kind }) => kind));
    for (const [kind, row] of rows) {
      if (!wanted.has(kind)) {
        row.remove();
        rows.delete(kind);
      }
    }
    empty.remove();
    if (!modules.length) list.append(empty);
    for (const [index, { kind }] of modules.entries()) {
      let row = rows.get(kind);
      if (!row) {
        row = document.createElement("button");
        row.type = "button";
        row.className = "list-item";
        row.dataset.moduleKind = kind;
        const name = document.createElement("span");
        name.textContent = kinds[kind].label;
        row.append(name);
        row.addEventListener("click", () => select(kind));
        rows.set(kind, row);
      }
      if (list.children[index] !== row) list.insertBefore(row, list.children[index] ?? null);
      const chosen = kind === selectedKind();
      row.classList.toggle("is-selected", chosen);
      row.setAttribute("aria-pressed", String(chosen));
    }
  }

  function pointText({ x, y }, frame = "本地") {
    return frame + " X " + coordinate.format(x) + " m，Y " + coordinate.format(y) + " m";
  }

  function gimbalRow(index) {
    const row = document.createElement("div");
    row.className = "game-module-gimbal-row";
    const button = document.createElement("button");
    button.type = "button";
    button.className = "list-item";
    button.dataset.gimbalIndex = index;
    const title = document.createElement("span");
    title.className = "game-module-gimbal-row-title";
    const name = document.createElement("span");
    name.textContent = "喷口 " + (index + 1);
    const memberCount = document.createElement("span");
    memberCount.className = "game-module-gimbal-row-count";
    title.append(name, memberCount);
    const coords = document.createElement("small");
    button.append(title, coords);
    button.addEventListener("click", () => {
      state.gimbalPointIndex = index;
      refreshGimbal(selectedModule());
      selectGimbalPoint?.(index);
    });

    const removePoint = document.createElement("button");
    removePoint.type = "button";
    removePoint.className = "icon-button";
    removePoint.dataset.gimbalRemove = index;
    removePoint.title = "移除喷口 " + (index + 1) + " 的偏转点";
    removePoint.setAttribute("aria-label", removePoint.title);
    removePoint.append(remove.querySelector("svg").cloneNode(true));
    removePoint.addEventListener("click", () => removeGimbalPoint(index));
    row.append(button, removePoint);
    gimbalList.append(row);
    return { row, button, coords, memberCount };
  }

  function boundGimbalCount(point) {
    return (point.partIds?.length ?? 0) + (point.mirroredPartIds?.length ?? 0);
  }

  function refreshGimbalMembers(point, selecting) {
    const bound = boundGimbalCount(point);
    const count = selecting ? state.gimbalMemberDraftCount ?? bound : bound;
    membersStart.hidden = selecting;
    membersCommit.hidden = !selecting;
    membersCancel.hidden = !selecting;
    membersClear.hidden = selecting || !bound;
    membersHint.hidden = !selecting;
    membersStatus.dataset.selecting = String(selecting);
    membersStatus.textContent = selecting ? "已选 " + count + " 个零件" : "已绑定 " + count + " 个零件";
  }

  function refreshGimbal(module) {
    gimbal.hidden = module?.kind !== "engine";
    if (gimbal.hidden) return;

    if (document.activeElement !== angle.control) angle.control.value = module.gimbalAngle ?? DEFAULT_GIMBAL_ANGLE;
    const points = module.gimbalPoints ?? [];
    const index = state.gimbalPointIndex;
    const point = points[index];
    refreshGroupAssignment(module.activationGroups ?? [], point, index);
    const selectingMembers = Boolean(point && state.gimbalPlacement === "members");
    for (const [offset, point] of points.entries()) {
      const row = gimbalRows[offset] ?? (gimbalRows[offset] = gimbalRow(offset));
      row.coords.textContent = pointText(point);
      const editing = selectingMembers && offset === index;
      const bound = boundGimbalCount(point);
      const count = editing ? state.gimbalMemberDraftCount ?? bound : bound;
      row.memberCount.dataset.gimbalMemberCount = String(count);
      row.memberCount.textContent = (editing ? "已选 " : "已绑定 ") + count + " 件";
      row.button.setAttribute("aria-pressed", String(offset === index));
      row.button.classList.toggle("is-selected", offset === index);
    }
    for (const { row } of gimbalRows.splice(points.length)) row.remove();

    const placing = state.gimbalPlacement === "pivot";
    place.setAttribute("aria-pressed", String(placing));
    place.disabled = !placing && points.length >= MAX_GIMBAL_POINTS;
    place.querySelector("span").textContent = placing ? "完成放置" : "放置偏转点";
    $("gimbal-status").textContent = placing && points.length < MAX_GIMBAL_POINTS
      ? "在画布依次点击喷口转轴，按 Esc 结束"
      : points.length
        ? "已放置 " + points.length + " / " + MAX_GIMBAL_POINTS + " 个偏转点"
        : "在画布标出每个喷口的转轴";

    $("gimbal-point-options").hidden = !point;
    if (point) {
      const setting = state.gimbalPlacement === "exit";
      outlet.setAttribute("aria-pressed", String(setting));
      outlet.querySelector("span").textContent = setting ? "取消设置" : "设置喷口出口";
      resetOutlet.disabled = !point.exit;
      $("gimbal-exit-status").textContent = setting ? "在画布点击喷口出口，按 Esc 取消"
        : point.exit ? "喷口出口 " + pointText(point.exit) : "喷口出口由零件轮廓推断";
      nozzleWidth.refresh();
      refreshGimbalMembers(point, selectingMembers);
    }
  }

  function editFlame(key, value) {
    const module = selectedModule();
    if (module?.kind === "engine") updateModule("engine", { flame: { ...module.flame, [key]: value } });
  }

  function commitFlameScale(key, control, value) {
    const previous = selectedModule()?.flame?.[key] ?? DEFAULT_FLAME_SCALE;
    if (Number.isFinite(value) && control.checkValidity() && previous !== value) editFlame(key, value);
    control.value = selectedModule()?.flame?.[key] ?? DEFAULT_FLAME_SCALE;
  }

  function showDeflection(percent) {
    const value = String(percent) + "%";
    deflectionValue.textContent = value;
    deflection.setAttribute("aria-valuetext", value);
  }

  function refreshFlame(module) {
    flame.hidden = module?.kind !== "engine";
    if (flame.hidden) return;

    const settings = module.flame;
    flameStyle.value = settings?.style ?? DEFAULT_FLAME_STYLE;
    for (const [key, control] of flameScales) {
      if (document.activeElement !== control) control.value = settings?.[key] ?? DEFAULT_FLAME_SCALE;
    }
    const previewing = Boolean(state.flamePreview);
    flamePreview.setAttribute("aria-pressed", String(previewing));
    const group = selectedEngineGroup(module);
    flamePreview.querySelector("span").textContent = previewing ? "关闭尾焰预览" : group ? "预览本组尾焰" : "预览尾焰";
    flamePreview.title = group?.name ?? "";
    $("flame-swing").hidden = !previewing || !module.gimbalPoints?.length || module.gimbalAngle === 0;
    const percent = Math.round(100 * (state.gimbalPreview ?? 0));
    deflection.value = String(percent);
    showDeflection(deflection.valueAsNumber);
  }

  function refreshDocking(kind) {
    docking.hidden = kind !== "docking";
    if (docking.hidden) return;

    const { dockingStage: stage, dockingFaces: faces, dockingPartName: partName } = state;
    const picking = stage === "part" || stage === "edge";
    dockingSelect.setAttribute("aria-pressed", String(picking));
    dockingSelect.querySelector("span").textContent = picking ? "结束选择" : "添加对接边";
    dockingStatus.dataset.state = picking ? "picking" : faces.length ? "bound" : "";
    dockingList.replaceChildren(...faces.map((face, index) => {
      const row = document.createElement("li");
      const info = document.createElement("span");
      const remove = document.createElement("button");
      const mirror = face.reflected ? "（镜像）" : "";
      const title = index === 0 ? "1 主对接口" : index + 1 + " 附加对接口";
      info.textContent = title + " · " + face.partName + mirror + " · " + coordinate.format(face.width) + " m";
      remove.type = "button";
      remove.className = "command";
      remove.textContent = "移除";
      remove.setAttribute("aria-label", "移除" + title);
      remove.onclick = () => removeDockingFace(index);
      row.append(info, remove);
      return row;
    }));
    if (stage === "part") {
      dockingStatus.textContent = "点击对接口所在的零件。可连续添加 · Esc 结束";
    } else if (stage === "edge") {
      const target = partName ? "「" + partName + "」" : "所选零件";
      dockingStatus.textContent = "点击" + target + "的高亮轮廓边 · Esc 结束";
    } else if (faces.length > 1) {
      dockingStatus.textContent = "主对接口随舱体导出，附加口在游戏中各自吸附安装。";
    } else if (faces.length === 1) {
      dockingStatus.textContent = "已设置主对接口，可继续添加。";
    } else {
      dockingStatus.textContent = "添加一条或多条对接边。";
    }
  }

  function refreshParachute(kind) {
    parachute.hidden = kind !== "parachute";
    if (parachute.hidden) return;

    const { parachutePlacing: placing, parachutePosition: position } = state;
    parachutePlace.setAttribute("aria-pressed", String(Boolean(placing)));
    parachutePlace.querySelector("span").textContent = placing ? "取消放置" : "设置伞的位置";
    parachuteClear.disabled = !position;
    parachuteStatus.dataset.state = placing ? "picking" : position ? "bound" : "";
    if (placing) parachuteStatus.textContent = "在画布点击伞的位置 · Esc 取消";
    else parachuteStatus.textContent = position ? pointText(position, "世界") : "默认使用零件顶部";
  }

  function selectedActivationState(kind) {
    return kind === "solar" && state.activationState === "open" ? "open" : "closed";
  }

  function refreshActivation(module) {
    const { kind } = module;
    const fairing = kind === "fairing";
    const rcs = kind === "rcs";
    rcsActivation.hidden = true;
    activation.hidden = !isInteractiveModule(kind, module) || (kind === "engine" && Boolean(module.activationGroups?.length));
    if (activation.hidden) return;
    activation.dataset.kind = kind;
    const dockingModule = kind === "docking";
    const defaultDocking = dockingModule && !module.activationMode && !module.activation;
    const escape = state.modules.find(module => module.kind === "escapeTower");
    const escapeIgnition = kind === "escapeTower";
    const escapeJettison = kind === "separator" && Boolean(escape);
    const separateArea = escapeIgnition || escapeJettison;
    const poweredAction = separateArea && escape?.poweredJettison === true;
    const actionHint = escapeIgnition ? "点火并带载人舱逃离火箭。" : "点火并仅分离逃逸塔。";
    const mode = separateArea ? "custom" : defaultDocking ? "edge" : moduleActivationMode(module);
    const custom = mode === "custom", canDraw = custom || mode === "edge", phase = selectedActivationState(kind);
    const capturing = canDraw && state.activationKind === kind && (state.activationCaptureState ?? "closed") === phase;
    const vertices = module[moduleActivationField(phase)] ?? [];
    const otherVertices = kind === "solar" && module[moduleActivationField(phase === "open" ? "closed" : "open")];
    $("activation-heading").textContent = poweredAction ? (escapeIgnition ? "紧急逃生区（红色）" : "正常抛塔区（绿色）")
      : escapeIgnition ? "逃逸点火区" : escapeJettison ? "逃逸塔抛离区" : fairing ? "抛罩激活区"
        : kind === "docking" && state.dockingFaces.length > 1 ? "主对接口点击区" : "点击激活区";
    activationMode.disabled = separateArea;
    activationEdgeOption.hidden = activationEdgeOption.disabled = !dockingModule;
    activationMode.value = mode;
    activationState.value = phase;
    activationState.hidden = kind !== "solar";
    activationActions.hidden = !canDraw || rcs;
    if (rcs && custom) {
      rcsActivation.hidden = false;
      refreshRcsZones(module);
      return;
    }
    draw.setAttribute("aria-pressed", String(capturing));
    draw.querySelector("span").textContent = capturing ? "取消框选" : "框选激活区";
    clear.disabled = !custom || !vertices.length;
    status.dataset.state = custom && vertices.length && !capturing ? "ready" : "";
    if (!canDraw) status.textContent = fairing ? "点击罩体后，两侧分开抛离。" : "点击零件本体即可激活。";
    else if (capturing) status.textContent = "在画布拖出矩形，按 Esc 取消";
    else if (mode === "edge" || (dockingModule && !vertices.length)) {
      status.textContent = "当前使用所选对接边。";
    }
    else if (separateArea && (!vertices.length || module.activationMode === "whole")) {
      if (poweredAction) {
        status.textContent = escapeIgnition ? "框选塔身喷口附近，并在分离环模块中另设正常抛塔区。" : "框选塔底，避开红色紧急逃生区。";
      } else {
        status.textContent = escapeIgnition ? "框选逃逸点火区，并在分离环模块中另设抛离区。" : "框选逃逸塔抛离区，避开逃逸点火区。";
      }
    }
    else if (vertices.length) status.textContent = (poweredAction ? actionHint + " " : "") + activationText(vertices);
    else if (otherVertices?.length) status.textContent = phase === "open" ? "沿用收起状态的激活区。" : "沿用展开状态的激活区。";
    else status.textContent = "尚未框选，当前使用零件本体。";
  }

  function refreshDetails() {
    const module = selectedModule();
    detail.hidden = !module;
    if (!module) return;

    const kind = module.kind;
    const spec = kinds[kind];
    const definition = gameModuleDefinitions[kind];
    $("selected").textContent = spec.label;
    fairingJettisonField.hidden = kind !== "fairing";
    fairingJettison.checked = kind === "fairing" && module.jettison === true;
    refreshEngineGroups(module);
    refreshGimbal(module);
    refreshFlame(module);
    refreshDocking(kind);
    refreshParachute(kind);
    if (displayedKind !== kind) {
      values.replaceChildren();
      fields.clear();
      detailInputs.clear();
      for (const [key, label, unit] of spec.fields) {
        const { field, control } = fieldInput(key, label, unit, definition.fields[key], commit);
        fields.set(key, control);
        values.append(field);
      }
      appendLocationInputs(kind, spec);
      displayedKind = kind;
    }
    for (const [key, control] of fields) {
      if (kind === "fuel" && key === "amount") control.max = String(module.capacity);
      if (document.activeElement !== control) control.value = module[key] ?? "";
    }
    detailInputs.forEach(input => input.refresh());
    exhaustEditor.refresh(module);

    solarStatus.hidden = kind !== "solar";
    $("fairing-status").hidden = kind !== "fairing";
    if (kind === "solar") {
      const count = state.solarTrackCount ?? 0;
      solarStatus.textContent = count ? "使用已设置的 " + count + " 个铰链" : "请先用铰链工具设置太阳翼动作";
    }

    refreshActivation(module);
  }

  picker.addEventListener("change", () => { add.disabled = !picker.value; });
  add.addEventListener("click", () => {
    if (!picker.value || !state.component) return;
    const kind = picker.value;
    selection.set(state.component.id, kind);
    addModule(kind);
    onSelectionChange?.(selectedKind());
  });
  remove.addEventListener("click", () => {
    const kind = selectedKind();
    if (!kind) return;
    const index = state.modules.findIndex(module => module.kind === kind);
    const next = state.modules[index + 1] ?? state.modules[index - 1];
    selection.set(state.component.id, next?.kind ?? null);
    removeModule(kind);
    onSelectionChange?.(selectedKind());
  });
  activationMode.addEventListener("change", () => {
    const kind = selectedKind();
    if (kind) changeActivationMode(kind, activationMode.value);
  });
  fairingJettison.addEventListener("change", () => {
    if (selectedKind() === "fairing") updateModule("fairing", { jettison: fairingJettison.checked });
  });
  activationState.addEventListener("change", () => {
    if (selectedKind() === "solar") changeActivationState(activationState.value);
  });
  draw.addEventListener("click", () => {
    const kind = selectedKind();
    if (kind) beginActivation(kind, selectedActivationState(kind));
  });
  clear.addEventListener("click", () => {
    const kind = selectedKind();
    if (kind) clearActivation(kind, selectedActivationState(kind));
  });
  addRcsZone.addEventListener("click", () => beginRcsZone());
  redrawRcsZone.addEventListener("click", () => {
    const index = state.rcsZoneCapture?.zoneIndex ?? state.rcsZoneIndex;
    if (Number.isInteger(index)) beginRcsZone(index);
  });
  addGroup.addEventListener("click", () => addEngineGroup());
  removeGroup.addEventListener("click", () => {
    const group = selectedEngineGroup();
    if (group) removeEngineGroup(group.id);
  });
  groupName.addEventListener("change", () => {
    const group = selectedEngineGroup();
    const name = groupName.value.trim();
    if (group && name && name !== group.name) renameEngineGroup(group.id, name);
    groupName.value = selectedEngineGroup()?.name ?? "";
  });
  groupName.addEventListener("keydown", event => {
    if (event.key === "Enter") {
      event.preventDefault();
      groupName.blur();
    } else if (event.key === "Escape") {
      event.stopPropagation();
      groupName.value = selectedEngineGroup()?.name ?? "";
      groupName.blur();
    }
  });
  addZone.addEventListener("click", () => {
    const group = selectedEngineGroup();
    if (group) beginEngineZone(group.id);
  });
  redrawZone.addEventListener("click", () => {
    const group = selectedEngineGroup();
    const index = state.engineGroupCapture?.zoneIndex ?? state.engineZoneIndex;
    if (group?.zones[index]) beginEngineZone(group.id, index);
  });
  gimbalGroup.addEventListener("change", () => {
    if (Number.isInteger(state.gimbalPointIndex)) assignEnginePoint(state.gimbalPointIndex, gimbalGroup.value || null);
  });
  place.addEventListener("click", () => startGimbalPlacement("pivot"));
  outlet.addEventListener("click", () => startGimbalPlacement("exit", state.gimbalPointIndex));
  resetOutlet.addEventListener("click", () => {
    const points = selectedModule()?.gimbalPoints;
    const index = state.gimbalPointIndex;
    if (!points?.[index]?.exit) return;
    const updated = points.slice();
    updated[index] = { ...points[index] };
    delete updated[index].exit;
    updateModule("engine", { gimbalPoints: updated });
  });

  membersStart.addEventListener("click", () => startGimbalPlacement("members", state.gimbalPointIndex));
  membersCommit.addEventListener("click", () => commitGimbalMembers());
  membersCancel.addEventListener("click", () => cancelGimbalMembers());
  membersClear.addEventListener("click", () => clearGimbalMembers(state.gimbalPointIndex));

  flameStyle.addEventListener("change", () => editFlame("style", flameStyle.value));
  flamePreview.addEventListener("click", () => toggleFlamePreview());
  deflection.addEventListener("input", () => {
    const percent = deflection.valueAsNumber;
    showDeflection(percent);
    setGimbalPreview(percent / 100);
  });

  dockingSelect.addEventListener("click", () => startDockingPlacement());
  parachutePlace.addEventListener("click", () => startParachutePlacement());
  parachuteClear.addEventListener("click", () => clearParachutePosition());
  pack.addEventListener("click", () => exportPack());

  function render(next) {
    const { component, modules = Object.entries(component?.gameModules ?? {}).map(([kind, settings]) => ({ kind, ...settings })) } = next;
    panel.hidden = !component;
    state = { ...next, modules };
    if (!component) return;
    $("owner").textContent = component.name;
    $("owner").title = component.name;
    const current = selection.get(component.id);
    if (!selection.has(component.id) || (current && !modules.some(module => module.kind === current))) {
      selection.set(component.id, modules[0]?.kind ?? null);
    }
    refreshPicker();
    refreshRows();
    refreshDetails();
    pack.disabled = next.exporting || next.canExport === false;
    pack.querySelector("span").textContent = next.exporting ? "正在导出…" : "导出 Android .pack";
  }

  function reveal() {
    if (panel.hidden) return;
    panel.scrollIntoView({ block: "start", inline: "nearest" });
    const target = picker.disabled ? rows.get(selectedKind()) ?? list.querySelector("button") : picker;
    target?.focus();
  }

  return { render, select, selectedKind, reveal };
}
