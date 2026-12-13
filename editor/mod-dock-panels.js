const storageKey = "sfs-texture-editor/mod-sidebar-panels";
const root = document.querySelector('main.workspace[data-workspace-mode="mod"]');
const preferences = Object.create(null);
const panels = new Map();

try {
  const saved = JSON.parse(localStorage.getItem(storageKey));
  if (saved && typeof saved === "object") Object.assign(preferences, saved);
} catch {
  // Sidebar preferences are optional when local storage is unavailable.
}

function sectionOf(panel) {
  return typeof panel === "string" ? document.getElementById(panel) : panel;
}

function apply(panel, open) {
  const { section, toggle, content } = panel;
  if (!open && content.contains(document.activeElement)) toggle.focus({ preventScroll: true });
  toggle.setAttribute("aria-expanded", String(open));
  section.toggleAttribute("data-collapsed", !open);
  content.hidden = !open;
}

export function isDockPanelOpen(section) {
  return panels.get(sectionOf(section))?.toggle.getAttribute("aria-expanded") === "true";
}

export function setDockPanelOpen(section, open, { remember = true } = {}) {
  section = sectionOf(section);
  const panel = panels.get(section);
  if (!panel || open === isDockPanelOpen(section)) return;
  apply(panel, open);
  if (remember && !section.hasAttribute("data-dock-transient")) {
    preferences[section.id] = open;
    try {
      localStorage.setItem(storageKey, JSON.stringify(preferences));
    } catch {
      // Folding remains available in the current window.
    }
  }
  section.dispatchEvent(new CustomEvent("dock-panel-toggle", { bubbles: true, detail: { open } }));
}

for (const section of root?.querySelectorAll("section[data-dock-panel]") ?? []) {
  const toggle = section.querySelector(":scope > .dock-heading .dock-toggle");
  const content = document.getElementById(toggle?.getAttribute("aria-controls"));
  if (!toggle || content?.parentElement !== section) continue;
  const panel = { section, toggle, content };
  panels.set(section, panel);
  const saved = preferences[section.id];
  const restore = !section.hasAttribute("data-dock-transient") && typeof saved === "boolean";
  apply(panel, restore ? saved : isDockPanelOpen(section));
  toggle.onclick = () => setDockPanelOpen(section, !isDockPanelOpen(section));
}


function enableSidebarResize(separator) {
  const widthKey = "sfs-texture-editor/mod-sidebar-width";
  const minWidth = 137, maxWidth = 640, minCanvasWidth = 300;
  const sidebar = document.getElementById(separator.getAttribute("aria-controls"));
  const toolrail = root.querySelector(".toolrail");
  const inspector = root.querySelector(".inspector");
  let preferred, width, limit, drag;
  const bounded = value => Math.round(Math.max(minWidth, Math.min(limit, value)));

  try {
    const saved = Number(localStorage.getItem(widthKey));
    if (Number.isFinite(saved) && saved >= minWidth && saved <= maxWidth) preferred = saved;
  } catch {
    // The panel can still be resized when local storage is unavailable.
  }

  function applyWidth() {
    if (preferred === undefined) {
      root.style.removeProperty("--tree-width");
      width = sidebar.offsetWidth;
    } else {
      width = bounded(preferred);
      root.style.setProperty("--tree-width", width + "px");
    }
    separator.setAttribute("aria-valuenow", width);
    separator.setAttribute("aria-valuetext", width + " 像素");
  }

  function fitWidth() {
    if (!separator.offsetWidth) return;
    const available = root.clientWidth - toolrail.offsetWidth - inspector.offsetWidth - separator.offsetWidth;
    limit = Math.max(minWidth, Math.min(maxWidth, available - minCanvasWidth));
    separator.setAttribute("aria-valuemin", minWidth);
    separator.setAttribute("aria-valuemax", limit);
    applyWidth();
  }

  function saveWidth() {
    try {
      if (preferred === undefined) localStorage.removeItem(widthKey);
      else localStorage.setItem(widthKey, String(preferred));
    } catch {
      // Only the current window keeps its width when preferences cannot be saved.
    }
  }

  function updateDrag(event) {
    const next = bounded(drag.width + event.clientX - drag.x);
    preferred = next === drag.width ? drag.previous : next;
    applyWidth();
  }

  separator.addEventListener("pointerdown", event => {
    if (event.button !== 0 || drag) return;
    fitWidth();
    event.preventDefault();
    separator.focus({ preventScroll: true });
    drag = { id: event.pointerId, x: event.clientX, width, previous: preferred };
    separator.classList.add("is-resizing");
    separator.setPointerCapture(event.pointerId);
  });

  separator.addEventListener("pointermove", event => {
    if (drag?.id === event.pointerId) updateDrag(event);
  });

  function finishDrag(event, canceled) {
    if (drag?.id !== event.pointerId) return;
    if (canceled) {
      preferred = drag.previous;
      applyWidth();
    } else {
      updateDrag(event);
      saveWidth();
    }
    drag = undefined;
    separator.classList.remove("is-resizing");
  }

  separator.addEventListener("pointerup", event => finishDrag(event, false));
  separator.addEventListener("pointercancel", event => finishDrag(event, true));
  separator.addEventListener("lostpointercapture", event => finishDrag(event, true));
  separator.addEventListener("dblclick", () => {
    preferred = undefined;
    applyWidth();
    saveWidth();
  });

  separator.addEventListener("keydown", event => {
    const step = event.shiftKey ? 48 : 16;
    const next = { ArrowLeft: width - step, ArrowRight: width + step, Home: minWidth, End: limit }[event.key];
    if (next === undefined) return;
    event.preventDefault();
    event.stopPropagation();
    preferred = bounded(next);
    applyWidth();
    saveWidth();
  });

  new ResizeObserver(fitWidth).observe(root);
  fitWidth();
}

const sidebarSeparator = document.getElementById("tree-sidebar-resizer");
if (sidebarSeparator) enableSidebarResize(sidebarSeparator);
