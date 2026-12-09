import { connectionThresholds, diagnoseConnections } from "./connection-diagnostics.js";
import { isDockPanelOpen, setDockPanelOpen } from "./mod-dock-panels.js";
import { hiddenComponentIds } from "./project.js";

const measurement = new Intl.NumberFormat("zh-CN", { maximumFractionDigits: 3 });
const meters = value => measurement.format(value) + " m";
const degrees = value => measurement.format(value) + "°";
const conclusions = {
  blocked: ["fail", "建造碰撞体重叠"],
  "possible-overlap": ["warn", "按外形估算可能重叠"],
  aligned: ["pass", "接触边已对齐（编辑器估算）"],
  misaligned: ["fail", "接触边尚未对齐"],
  "points-only": ["warn", "缺少成对连接边，可检查吸附点距离"],
  "no-guides": ["warn", "没有成对的已设置吸附点或连接边"],
};
const edgeFailures = {
  gap: "间隙过大",
  angle: "角度超差",
  overlap: "重合不足",
  facing: "法线同向",
};

export function createConnectionDiagnosticsPanel({ project, selection, redraw }) {
  const control = name => document.getElementById("connection-diagnostics-" + name);
  const panel = control("panel"), toggle = control("toggle");
  const source = control("source"), target = control("target");
  const useSelection = control("use-selection"), swap = control("swap");
  const outputs = Object.fromEntries(["summary", "snap", "edge", "collision"].map(name => [name, control(name)]));
  const { legacySnapRadius, maxGap, maxAngle, minOverlap } = connectionThresholds;
  outputs.snap.title = "旧版磁吸距离参考 " + meters(legacySnapRadius);
  outputs.edge.title = "连接边参考值 · 间隙 ≤ " + meters(maxGap) + " · 角差 ≤ " + degrees(maxAngle)
    + " · 重合 ≥ " + meters(minOverlap);
  let available = new Set();
  let choicesKey, result;

  function write(name, state, value) {
    const field = outputs[name];
    if (field.dataset.state !== state) field.dataset.state = state;
    if (field.textContent !== value) field.textContent = value;
  }

  function sync() {
    if (panel.hidden) return;
    const subject = project(), hidden = hiddenComponentIds(subject);
    const choices = (subject.components ?? []).filter(component => !hidden.has(component.id))
      .map(component => [component.id, component.name]);
    const key = JSON.stringify(choices);
    if (choicesKey !== key) {
      choicesKey = key;
      available = new Set(choices.map(([id]) => id));
      const nameTotals = new Map(), nameIndexes = new Map();
      for (const [, name] of choices) nameTotals.set(name, (nameTotals.get(name) ?? 0) + 1);
      const labels = choices.map(([id, name]) => {
        const index = (nameIndexes.get(name) ?? 0) + 1;
        nameIndexes.set(name, index);
        return [id, nameTotals.get(name) > 1 ? name + " (" + index + ")" : name];
      });
      for (const select of [source, target]) {
        const value = select.value;
        select.replaceChildren(new Option("选择装配零件", ""),
          ...labels.map(([id, name]) => new Option(name, id)));
        select.value = available.has(value) ? value : "";
      }
    }
    useSelection.disabled = selection().filter(id => available.has(id)).length !== 2;
  }

  function update() {
    if (panel.hidden) return;
    const a = source.value, b = target.value;
    swap.disabled = !a || !b || a === b;
    result = a && b && a !== b ? diagnoseConnections(project(), a, b) : null;
    if (!result) {
      const message = available.size < 2 ? "画布上至少需要两个可见的装配零件。"
        : a && a === b ? "请选择两个不同的装配零件。" : "请选择两个装配零件。";
      write("summary", "idle", message);
      for (const name of ["snap", "edge", "collision"]) write(name, "idle", "待检查");
      return;
    }
    const { first, second, points, rails, collision, status } = result;
    write("summary", ...conclusions[status]);
    write("snap", points ? points.withinLegacySnap ? "pass" : "warn" : "idle", points
      ? "最近 " + meters(points.distance) + (points.withinLegacySnap ? " · 在参考吸附范围内" : " · 超出参考吸附范围")
      : "缺少成对吸附点");
    if (rails) {
      const failures = rails.failures.map(failure => edgeFailures[failure] ?? failure);
      const measured = "间隙 " + meters(rails.gap) + " · 角差 " + degrees(rails.angle) + " · 重合 " + meters(rails.overlap);
      write("edge", rails.compatible ? "pass" : "fail", failures.length ? measured + " · " + failures.join("、") : measured);
    } else write("edge", "idle", "缺少成对连接边");
    const disabled = [first, second].some(side => side.geometry === "disabled");
    if (disabled) write("collision", "idle", "至少一个零件已禁用建造碰撞体");
    else if (collision.overlap === null) write("collision", "idle", "缺少可检查的碰撞轮廓");
    else {
      const resultText = collision.overlap ? "轮廓重叠" : "轮廓分开或仅在边缘接触";
      write("collision", collision.overlap ? collision.approximate ? "warn" : "fail" : "pass",
        (collision.approximate ? "按外形估算 · " : "") + resultText);
    }
  }

  function compare() {
    update();
    redraw();
  }

  function setOpen(open) {
    panel.hidden = !open;
    toggle.setAttribute("aria-pressed", String(open));
    if (open) {
      setDockPanelOpen(panel, true, { remember: false });
      sync();
      if (!source.value && !target.value) {
        const [a, b] = selection().filter(id => available.has(id));
        if (a) source.value = a;
        if (b) target.value = b;
      }
      panel.parentElement.scrollTop = 0;
    } else result = null;
    compare();
  }

  source.onchange = target.onchange = compare;
  toggle.onclick = () => setOpen(panel.hidden || !isDockPanelOpen(panel));
  control("close").onclick = () => { setOpen(false); toggle.focus(); };
  useSelection.onclick = () => {
    const [a, b] = selection().filter(id => available.has(id));
    if (a && b) {
      source.value = a;
      target.value = b;
      compare();
    }
  };
  swap.onclick = () => {
    [source.value, target.value] = [target.value, source.value];
    compare();
  };

  return { sync, update, get result() { return result; } };
}
