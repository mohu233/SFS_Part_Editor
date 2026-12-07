const coordinates = new Intl.NumberFormat("zh-CN", { maximumFractionDigits: 4, useGrouping: false });

const stages = {
  snap: "在画布点击放置。靠近轮廓边会贴边，按 Alt 可自由放置 · Esc 结束",
  part: "第一步 点击装配中要连接的零件 · Esc 取消",
  edge: "第二步 点击该零件的轮廓边 · Esc 取消",
};

function describePoint({ x, y }) {
  return "世界 X " + coordinates.format(x) + " m，Y " + coordinates.format(y) + " m";
}

function describeEdge({ partName, reflected, width } = {}) {
  if (!partName || !Number.isFinite(width)) return "未找到对应轮廓边";
  const part = partName + (reflected ? "（镜像）" : "");
  return part + " · 边长 " + coordinates.format(width) + " m";
}

export function createAttachmentPanel({ startSnapPlacement, startEdgePlacement, selectAttachment, removeAttachment }) {
  const $ = id => document.getElementById("attachment-" + id);
  const panel = $("panel"), owner = $("owner"), status = $("status"), template = $("row-template");
  const snap = $("snap-add"), edge = $("edge-add");
  const items = {
    snap: { label: "吸附点", describe: describePoint, list: $("snap-list"), count: $("snap-count"), rows: [] },
    edge: { label: "连接边", describe: describeEdge, list: $("edge-list"), count: $("edge-count"), rows: [] },
  };

  snap.addEventListener("click", () => startSnapPlacement());
  edge.addEventListener("click", () => startEdgePlacement());

  function makeRow(type, index) {
    const item = items[type];
    const row = template.content.firstElementChild.cloneNode(true);
    const [button, remove] = row.children;
    const name = item.label + " " + (index + 1);
    const description = button.querySelector("small");
    button.querySelector(".attachment-row-name").textContent = name;
    button.dataset.attachmentType = type;
    button.dataset.attachmentIndex = String(index);
    button.addEventListener("click", () => selectAttachment(type, index));
    remove.dataset.attachmentRemove = type;
    remove.dataset.attachmentRemoveIndex = String(index);
    remove.title = "删除" + name;
    remove.setAttribute("aria-label", remove.title);
    remove.addEventListener("click", () => removeAttachment(type, index));
    item.list.append(row);
    return { row, button, description };
  }

  function refreshList(type, entries, selected) {
    const item = items[type];
    for (const [index, entry] of entries.entries()) {
      const instance = item.rows[index] ?? (item.rows[index] = makeRow(type, index));
      const active = selected?.type === type && selected.index === index;
      const description = item.describe(entry);
      instance.description.textContent = description;
      instance.button.title = description;
      instance.button.setAttribute("aria-pressed", String(active));
      instance.button.classList.toggle("is-selected", active);
    }
    for (const { row } of item.rows.splice(entries.length)) row.remove();
    item.count.textContent = entries.length;
  }

  function render({ component, points = [], edges = [], stage, selected }) {
    panel.hidden = !component;
    if (!component) return;
    owner.textContent = component.name ?? "";
    owner.title = owner.textContent;
    const placing = stage === "snap";
    const choosing = stage === "part" || stage === "edge";
    snap.setAttribute("aria-pressed", String(placing));
    edge.setAttribute("aria-pressed", String(choosing));
    snap.querySelector("span").textContent = placing ? "完成放置" : "添加吸附点";
    edge.querySelector("span").textContent = choosing ? "取消选边" : "选择连接边";
    status.textContent = stages[stage] ?? "吸附点对齐零件。连接边重合可接合，配合分离模块可解开。";
    refreshList("snap", points, selected);
    refreshList("edge", edges, selected);
  }

  function reveal() {
    if (panel.hidden) return;
    panel.scrollIntoView({ block: "start", inline: "nearest" });
    const target = edge.getAttribute("aria-pressed") === "true" ? edge : snap;
    target.focus({ preventScroll: true });
  }

  return { render, reveal };
}
