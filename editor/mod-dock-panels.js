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
