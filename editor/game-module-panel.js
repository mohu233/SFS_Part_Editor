import { DEFAULT_FLAME_SCALE, DEFAULT_FLAME_STYLE, DEFAULT_GIMBAL_ANGLE, FLAME_STYLES, MAX_FLAME_SCALE,
  MAX_GIMBAL_ANGLE, MAX_GIMBAL_POINTS, MIN_FLAME_SCALE, gameModuleDefinitions } from "./game-modules.js";

const kinds = {
  heatShield: { label: "隔热罩", fields: [["tolerance", "耐热等级"]] },
  control: { label: "控制模块", fields: [["torque", "扭矩", "kN"]] },
  solar: { label: "太阳能板", fields: [] },
  engine: { label: "发动机", fields: [["thrust", "推力", "t"], ["isp", "比冲", "s"]] },
  rcs: { label: "姿控喷口（RCS）", fields: [["thrust", "推力", "t"], ["isp", "比冲", "s"]] },
  separator: { label: "分离环", fields: [["force", "分离力度", "kN"]] },
  docking: { label: "对接", fields: [] },
  parachute: { label: "降落伞", fields: [] },
};

const coordinate = new Intl.NumberFormat("zh-CN", { maximumFractionDigits: 3, useGrouping: false });

function activationText(vertices) {
  if (vertices.length < 3) return "点击范围使用零件本体";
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
    control.step = "any";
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

export function createGameModulePanel({ addModule, removeModule, updateModule, startActivation,
  clearActivation, exportPack, onSelectionChange, startGimbalPlacement, selectGimbalPoint, removeGimbalPoint,
  toggleFlamePreview, setGimbalPreview, commitGimbalMembers, cancelGimbalMembers, clearGimbalMembers,
  startDockingPlacement, clearDockingFace, startParachutePlacement, clearParachutePosition }) {
  const $ = id => document.getElementById("game-module-" + id);
  const panel = $("panel"), picker = $("kind"), list = $("list"), detail = $("detail");
  const values = $("values"), remove = $("remove"), add = $("add");
  const activation = $("activation"), draw = $("activation-draw"), clear = $("activation-clear");
  const status = $("activation-status"), solarStatus = $("solar-status"), pack = $("pack-export");
  const docking = $("docking"), dockingSelect = $("docking-select");
  const dockingClear = $("docking-clear"), dockingStatus = $("docking-status");
  const parachute = $("parachute"), parachutePlace = $("parachute-place");
  const parachuteClear = $("parachute-clear"), parachuteStatus = $("parachute-status");
  const gimbal = $("gimbal"), gimbalList = $("gimbal-list"), place = $("gimbal-place");
  const outlet = $("gimbal-exit"), resetOutlet = $("gimbal-exit-clear");
  const membersStart = $("gimbal-members-start"), membersCommit = $("gimbal-members-commit");
  const membersCancel = $("gimbal-members-cancel"), membersClear = $("gimbal-members-clear");
  const membersStatus = $("gimbal-members-status"), membersHint = $("gimbal-members-hint");
  const angle = fieldInput("gimbalAngle", "最大偏转角", "°", [DEFAULT_GIMBAL_ANGLE, 0, MAX_GIMBAL_ANGLE], commit);
  $("gimbal-angle-field").append(angle.field);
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

  function commit(key, control, value) {
    const module = selectedModule();
    if (!module) return;
    if (!Number.isFinite(value) || !control.checkValidity()) {
      control.value = module[key] ?? (key === "gimbalAngle" ? DEFAULT_GIMBAL_ANGLE : "");
      return;
    }
    if (value !== module[key]) updateModule(module.kind, { [key]: value });
    const updated = selectedModule();
    if (updated?.kind === module.kind) control.value = updated[key] ?? (key === "gimbalAngle" ? DEFAULT_GIMBAL_ANGLE : "");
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
    const opts = Object.keys(kinds).filter(kind => !used.has(kind));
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
    flamePreview.querySelector("span").textContent = previewing ? "关闭尾焰预览" : "预览尾焰";
    $("flame-swing").hidden = !previewing || !module.gimbalPoints?.length || module.gimbalAngle === 0;
    const percent = Math.round(100 * (state.gimbalPreview ?? 0));
    deflection.value = String(percent);
    showDeflection(deflection.valueAsNumber);
  }

  function refreshDocking(kind) {
    docking.hidden = kind !== "docking";
    if (docking.hidden) return;

    const { dockingStage: stage, dockingFace: face, dockingPartName: partName } = state;
    const picking = stage === "part" || stage === "edge";
    dockingSelect.setAttribute("aria-pressed", String(picking));
    dockingSelect.querySelector("span").textContent = picking ? "取消选择" : "选择对接边";
    dockingClear.disabled = !face;
    dockingStatus.dataset.state = picking ? "picking" : face ? "bound" : "";
    if (stage === "part") {
      dockingStatus.textContent = "第一步 在画布点击零件，原件和镜像均可 · Esc 取消";
    } else if (stage === "edge") {
      const target = partName ? "「" + partName + "」" : "所选零件";
      dockingStatus.textContent = "第二步 点击" + target + "的轮廓边 · Esc 取消";
    } else if (face) {
      const name = "「" + face.partName + "」" + (face.reflected ? "（镜像）" : "");
      dockingStatus.textContent = name + " · 对接宽度 " + coordinate.format(face.width) + " m";
    } else {
      dockingStatus.textContent = "选择用于对接的轮廓边";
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

  function refreshDetails() {
    const module = selectedModule();
    detail.hidden = !module;
    if (!module) return;

    const kind = module.kind;
    const spec = kinds[kind];
    const definition = gameModuleDefinitions[kind];
    $("selected").textContent = spec.label;
    refreshGimbal(module);
    refreshFlame(module);
    refreshDocking(kind);
    refreshParachute(kind);
    if (displayedKind !== kind) {
      values.replaceChildren();
      fields.clear();
      for (const [key, label, unit] of spec.fields) {
        const { field, control } = fieldInput(key, label, unit, definition.fields[key], commit);
        fields.set(key, control);
        values.append(field);
      }
      displayedKind = kind;
    }
    for (const [key, control] of fields) {
      if (document.activeElement !== control) control.value = module[key] ?? "";
    }

    solarStatus.hidden = kind !== "solar";
    if (kind === "solar") {
      const count = state.solarTrackCount ?? 0;
      solarStatus.textContent = count ? "使用已设置的 " + count + " 个铰链" : "请先用铰链工具设置太阳翼动作";
    }

    activation.hidden = !definition.interactive;
    activation.dataset.kind = kind;
    $("activation-heading").hidden = kind !== "docking" && kind !== "parachute";
    if (definition.interactive) {
      const vertices = module.activation ?? [];
      const capturing = state.activationKind === kind;
      draw.setAttribute("aria-pressed", String(capturing));
      draw.querySelector("span").textContent = capturing ? "正在框选" : "框选激活区";
      clear.disabled = vertices.length < 3;
      status.dataset.state = vertices.length >= 3 && !capturing ? "ready" : "";
      status.textContent = capturing ? "在画布拖出矩形，按 Esc 取消" : activationText(vertices);
    }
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
  draw.addEventListener("click", () => startActivation(selectedKind()));
  clear.addEventListener("click", () => clearActivation(selectedKind()));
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
  dockingClear.addEventListener("click", () => clearDockingFace());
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
