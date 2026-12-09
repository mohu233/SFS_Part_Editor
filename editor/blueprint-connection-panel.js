import { blueprintConnectionThresholds, diagnoseBlueprintConnections } from "./blueprint-connection-diagnostics.js";

const stateLabels = {
  connected: "连接边已对齐",
  disconnected: "连接边未对齐",
  unknown: "连接待确认",
};

const metricLabels = {
  gap: ["连接边间隙", " m"],
  angle: ["连接边角差", "°"],
  overlap: ["连接边重合", " m"],
  snapDistance: ["最近吸附点距离", " m"],
};

const number = new Intl.NumberFormat("zh-CN", { maximumFractionDigits: 4, useGrouping: false });
const pairKey = ({ first, second }) => `${first}:${second}`;
const pairLabel = pair => pair.method === "overlap" ? "碰撞体重叠可连接" : stateLabels[pair.state];
const { maxGap, maxAngle, minOverlap, snapRadius } = blueprintConnectionThresholds;
const metricHelp = {
  gap: `连接边间隙须不超过 ${maxGap} m`,
  angle: `连接边角差须不超过 ${maxAngle}°`,
  overlap: `连接边在 X 或 Y 轴上的投影须至少重合 ${minOverlap} m`,
  snapDistance: `旧版拖放吸附范围参考 ${snapRadius} m`,
};

export function createBlueprintConnectionPanel({ entryFor, onOverlay, onFocus, onOpen }) {
  const control = name => document.getElementById("bp-connection-" + name);
  const toggle = control("toggle"), panel = control("panel"), scope = control("scope");
  const results = control("results"), details = control("detail"), overlay = control("overlay");
  const conclusion = control("conclusion"), reason = control("reason"), metrics = control("metrics");
  const focus = control("focus");
  let current, geometry, loading, loadFailed = false, activeKey, activePair, frame = 0;

  function redrawOverlay() {
    onOverlay(!panel.hidden && overlay.checked ? activePair?.overlays : null);
  }

  function showPair(pair) {
    activePair = pair;
    activeKey = pair ? pairKey(pair) : undefined;
    details.hidden = !pair;
    focus.disabled = !pair;
    overlay.disabled = !(pair?.overlays?.lines?.length || pair?.overlays?.points?.length);
    for (const row of results.querySelectorAll("button")) {
      row.setAttribute("aria-pressed", String(row.dataset.key === activeKey));
    }
    if (pair) {
      conclusion.textContent = pairLabel(pair);
      conclusion.dataset.state = pair.state;
      reason.textContent = pair.message ?? "";
      reason.hidden = !reason.textContent;
      const measurements = [];
      for (const [key, [label, unit]] of Object.entries(metricLabels)) {
        const value = pair.metrics?.[key];
        if (!Number.isFinite(value)) continue;
        const term = document.createElement("dt"), definition = document.createElement("dd");
        term.textContent = label;
        definition.textContent = number.format(value) + unit;
        term.title = definition.title = metricHelp[key];
        measurements.push(term, definition);
      }
      metrics.replaceChildren(...measurements);
      metrics.hidden = !measurements.length;
    }
    redrawOverlay();
  }

  function paint() {
    frame = 0;
    if (panel.hidden || !current) return;
    const { parts, selection } = current;
    if (parts.length < 2 || !geometry) {
      results.replaceChildren();
      results.hidden = true;
      scope.textContent = parts.length < 2 ? "添加两个零件后即可检查。"
        : loadFailed ? "无法载入原版连接数据。请重新打开连接诊断。" : "正在载入原版连接数据…";
      showPair(null);
      return;
    }

    const { pairs, coverage, groups, truncated, limited } = diagnoseBlueprintConnections(parts, entryFor, selection, geometry);
    const coverageText = coverage.known < coverage.total
      ? `有 ${coverage.total - coverage.known} 个零件的连接数据不完整。` : "";
    const where = selection.length > 1 ? `比较所选 ${selection.length} 件。`
      : selection.length === 1 ? "检查所选零件与附近零件。" : "检查蓝图中的零件。";
    const groupText = !selection.length && groups?.length > 1 ? `检测到 ${groups.length} 组独立零件。` : "";
    const scanText = limited ? "扫描已达上限，选中两件可直接比较。"
      : !pairs.length ? "没有可比较的邻近零件。选中两件可直接比较。"
      : truncated ? `显示 ${pairs.length} 对优先结果。` : "";
    scope.textContent = where + groupText + coverageText + scanText;

    const scroll = results.scrollTop;
    const focused = results.contains(document.activeElement) ? document.activeElement.dataset.key : null;
    const items = pairs.map(pair => {
      const row = document.createElement("li"), button = document.createElement("button");
      const label = document.createElement("span"), state = document.createElement("small");
      const name = index => `#${index + 1} ${entryFor(parts[index], index)?.label ?? parts[index].n}`;
      label.textContent = `${name(pair.first)} / ${name(pair.second)}`;
      label.title = label.textContent;
      state.textContent = pairLabel(pair);
      button.className = "command";
      button.type = "button";
      button.dataset.key = pairKey(pair);
      button.dataset.first = pair.first;
      button.dataset.second = pair.second;
      button.dataset.state = pair.state;
      button.append(label, state);
      button.addEventListener("click", () => showPair(pair));
      row.append(button);
      return row;
    });
    results.replaceChildren(...items);
    results.hidden = !pairs.length;
    results.scrollTop = scroll;
    if (focused) [...results.querySelectorAll("button")].find(item => item.dataset.key === focused)?.focus({ preventScroll: true });
    showPair(pairs.find(pair => pairKey(pair) === activeKey) ?? pairs[0]);
  }

  function schedule() {
    if (!panel.hidden && !frame) frame = requestAnimationFrame(paint);
  }

  function render(data) {
    if (!current || current.selection !== data.selection) activeKey = undefined;
    current = data;
    schedule();
  }

  function setOpen(open) {
    if (open === !panel.hidden) return;
    panel.hidden = !open;
    toggle.setAttribute("aria-pressed", String(open));
    if (!open) {
      showPair(null);
      if (frame) cancelAnimationFrame(frame);
      frame = 0;
      return;
    }
    onOpen?.();
    if (!geometry && !loading) {
      loadFailed = false;
      loading = fetch("./blueprint-connections.json")
        .then(response => {
          if (!response.ok) throw new Error("连接数据加载失败");
          return response.json();
        })
        .then(data => { geometry = data; })
        .catch(() => { loadFailed = true; })
        .finally(() => { loading = null; schedule(); });
    }
    paint();
    panel.parentElement.scrollTop = 0;
  }

  function close() {
    setOpen(false);
    toggle.focus();
  }

  toggle.addEventListener("click", () => setOpen(panel.hidden));
  control("close").addEventListener("click", close);
  overlay.addEventListener("change", redrawOverlay);
  focus.addEventListener("click", () => {
    if (activePair) onFocus([activePair.first, activePair.second]);
  });
  panel.addEventListener("keydown", event => {
    if (event.key === "Delete") {
      event.preventDefault();
      event.stopPropagation();
    } else if (event.key === "Escape") {
      event.stopPropagation();
      close();
    }
  });

  // Place the panel before the properties, keeping transform inputs available while checking a connection.
  panel.parentElement.prepend(panel);
  return { render, setOpen };
}
