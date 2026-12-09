const MAX_IMAGE_BYTES = 12 * 1024 * 1024;

function createDialog() {
  const dialog = document.createElement("dialog");
  dialog.id = "bp-art-dialog";
  dialog.className = "bp-art-dialog";
  dialog.setAttribute("aria-labelledby", "bp-art-title");
  dialog.innerHTML = `
    <header class="panel-heading"><h2 id="bp-art-title">零件图片</h2></header>
    <div class="bp-art-body">
      <div class="bp-art-content">
        <section class="bp-art-library" aria-labelledby="bp-art-library-heading">
          <h3 id="bp-art-library-heading">零件预设</h3>
          <label for="bp-art-search" class="sr-only">搜索零件</label>
          <input id="bp-art-search" type="search" placeholder="搜索名称、分类或 ID" autocomplete="off">
          <label for="bp-art-preset" class="sr-only">选择零件预设</label>
          <select id="bp-art-preset" size="8"></select>
          <p id="bp-art-empty" hidden>没有匹配的零件。</p>
          <p id="bp-art-native-preview-status" class="bp-art-hint"></p>
          <label id="bp-art-offline-preview" class="bp-art-hint" hidden>
            <input id="bp-offline-preview-toggle" type="checkbox"> 启用 Cratior 离线图库
          </label>
        </section>
        <section class="bp-art-editor" aria-labelledby="bp-art-editor-heading">
          <h3 id="bp-art-editor-heading">替换图片</h3>
          <fieldset id="bp-art-scope">
            <legend>应用范围</legend>
            <label><input type="radio" name="bp-art-scope" value="preset" checked> 当前预设</label>
            <label><input type="radio" name="bp-art-scope" value="part"> 这个零件的所有预设</label>
          </fieldset>
          <figure class="bp-art-figure">
            <div class="bp-art-preview-frame">
              <img id="bp-art-preview" alt="零件图片预览" hidden>
              <span id="bp-art-preview-empty">暂无可预览图片</span>
            </div>
            <figcaption id="bp-art-caption"></figcaption>
          </figure>
          <p id="bp-art-precedence" class="bp-art-hint" hidden>当前预设有专用图片，仍会优先显示。</p>
          <div class="bp-art-file">
            <input id="bp-art-file" type="file" accept="image/png,image/jpeg,image/webp,.png,.jpg,.jpeg,.webp" hidden>
            <button id="bp-art-choose" class="command" type="button">选择图片</button>
            <p class="bp-art-hint">使用自制或获授权的 PNG、JPG、WebP，最大 12 MB。图片仅保存在本机编辑器。</p>
          </div>
        </section>
      </div>
      <p id="bp-art-status" class="bp-art-status" role="status" aria-atomic="true"></p>
    </div>
    <footer class="bp-art-actions">
      <button id="bp-art-restore" class="command" type="button">恢复默认图片</button>
      <button id="bp-art-close" class="command" type="button">关闭</button>
      <button id="bp-art-apply" class="command primary-command" type="button" disabled>应用图片</button>
    </footer>`;
  document.body.append(dialog);
  return dialog;
}

function labelFor(entry) {
  const name = entry.label || entry.id;
  return entry.categoryLabel ? name + " · " + entry.categoryLabel : name;
}

function matches(entry, words) {
  return words.every(word => [entry.label, entry.categoryLabel, entry.id, entry.key]
    .some(value => typeof value === "string" && value.toLowerCase().includes(word)));
}

export function createBlueprintArtDialog({ catalog, imports, put, remove, previewDetails, setOfflineArtwork, onStatus = () => {} }) {
  const dialog = createDialog();
  const byId = suffix => dialog.querySelector("#bp-art-" + suffix);
  const search = byId("search");
  const preset = byId("preset");
  const scope = byId("scope");
  const single = scope.querySelector('input[value="preset"]');
  const all = scope.querySelector('input[value="part"]');
  const preview = byId("preview");
  const fileInput = byId("file");
  const choose = byId("choose");
  const apply = byId("apply");
  const restore = byId("restore");
  const close = byId("close");
  const status = byId("status");
  const nativeStatus = byId("native-preview-status");
  const offlineOption = byId("offline-preview");
  const offlineToggle = offlineOption.querySelector("input");
  let entries = [];
  let entry;
  let initial;
  let preferred;
  let lastFocus;
  let draft;
  let busy = false;

  const scopeValue = () => all.checked ? "part" : "preset";
  const report = (message = "", state = "") => {
    status.textContent = message;
    status.dataset.state = state;
  };

  function discardDraft() {
    if (draft) URL.revokeObjectURL(draft.uri);
    draft = undefined;
    fileInput.value = "";
  }

  function renderPreview(uri) {
    if (uri) {
      if (preview.getAttribute("src") !== uri) preview.src = uri;
      preview.hidden = false;
    } else {
      preview.hidden = true;
      preview.removeAttribute("src");
    }
    byId("preview-empty").hidden = Boolean(uri);
  }

  function renderEditor() {
    const details = previewDetails?.();
    nativeStatus.textContent = details?.text ?? "";
    offlineOption.hidden = !details?.offlineAvailable;
    offlineToggle.checked = Boolean(details?.offlineEnabled);
    offlineToggle.disabled = busy;

    const pictures = entry ? imports(entry) ?? {} : {};
    const chosen = scopeValue();
    const custom = pictures[chosen];
    const usesInherited = chosen === "preset" && !pictures.preset && Boolean(pictures.part);
    const source = draft?.uri || custom || (usesInherited ? pictures.part : pictures.original);
    renderPreview(entry ? source : undefined);
    byId("caption").textContent = !entry ? "" : draft ? "待应用 · " + draft.file.name :
      custom ? "当前替换图片" : usesInherited ? "沿用系列图片" :
      pictures.original ? pictures.originalLabel ?? "默认图片" : "无预览图片，画布显示轮廓";
    byId("precedence").hidden = chosen !== "part" || !pictures.preset;
    restore.textContent = chosen === "preset" && pictures.part ? "恢复系列图片" : "恢复默认图片";

    dialog.setAttribute("aria-busy", String(busy));
    search.disabled = busy || entries.length === 0;
    preset.disabled = busy || preset.options.length === 0;
    scope.disabled = busy || !entry;
    single.disabled = Boolean(entry?.customOnly);
    choose.disabled = busy || !entry;
    fileInput.disabled = choose.disabled;
    apply.disabled = busy || !entry || !draft;
    restore.disabled = busy || !entry || !custom;
    close.disabled = busy;
  }

  function renderList() {
    const words = search.value.toLowerCase().trim().split(/\s+/).filter(Boolean);
    const matchesSearch = entries.filter(candidate => matches(candidate, words));
    const next = matchesSearch.find(candidate => candidate.key === preferred)
      || matchesSearch.find(candidate => candidate.id === preferred) || matchesSearch[0];
    preset.replaceChildren(...matchesSearch.map(candidate => new Option(labelFor(candidate), candidate.key)));
    preset.value = next?.key ?? "";
    entry = next;
    if (entry?.customOnly) all.checked = true;
    byId("empty").hidden = Boolean(matchesSearch.length);
    byId("empty").textContent = entries.length ? "没有匹配的零件。" : "零件库尚未就绪。";
    renderEditor();
  }

  function refresh() {
    if (!dialog.open || busy) return;
    const catalogEntries = [...(catalog() ?? [])];
    if (initial && typeof initial === "object" && !catalogEntries.some(item => item.key === initial.key)) {
      catalogEntries.unshift(initial);
    }
    entries = [...new Map(catalogEntries.map(item => [item.key, item])).values()];
    renderList();
  }

  function open(initialKey) {
    if (dialog.open) return;
    initial = initialKey;
    preferred = typeof initialKey === "object" ? initialKey?.key : initialKey;
    lastFocus = document.activeElement;
    search.value = "";
    single.checked = true;
    discardDraft();
    report();
    dialog.showModal();
    refresh();
    const focus = preferred && !preset.disabled ? preset : !search.disabled ? search : close;
    focus.focus({ preventScroll: true });
    dialog.querySelector(".bp-art-body").scrollTop = 0;
  }

  async function updatePicture(clear) {
    if (busy || !entry || (clear ? restore.disabled : !draft)) return;
    const target = entry;
    const chosen = scopeValue();
    const scopeDescription = chosen === "preset" ? "当前预设" : "整个零件系列";
    busy = true;
    report(clear ? "正在恢复图片…" : "正在保存图片…");
    renderEditor();
    let success;
    try {
      if (clear) await remove(target, chosen);
      else await put(target, chosen, draft.file);
      discardDraft();
      success = (clear ? "已恢复" : "已替换") + scopeDescription + "的图片。";
      report(success, "success");
    } catch (error) {
      report(error?.message || "处理图片失败，请重试。", "error");
    } finally {
      busy = false;
      renderEditor();
      const focus = apply.disabled ? choose : apply;
      focus.focus();
    }
    if (success) onStatus(success);
  }

  search.addEventListener("input", renderList);
  offlineToggle.addEventListener("change", () => setOfflineArtwork?.(offlineToggle.checked));
  preset.addEventListener("change", () => {
    entry = entries.find(candidate => candidate.key === preset.value);
    preferred = entry?.key;
    if (entry?.customOnly) all.checked = true;
    report();
    renderEditor();
  });
  scope.addEventListener("change", () => {
    report();
    renderEditor();
  });
  choose.addEventListener("click", () => fileInput.click());
  fileInput.addEventListener("change", () => {
    if (busy) return;
    const file = fileInput.files[0];
    if (!file) return;
    discardDraft();
    if (!file.size || file.size > MAX_IMAGE_BYTES) {
      report(file.size ? "图片超过 12 MB。" : "所选图片为空。", "error");
    } else {
      draft = { file, uri: URL.createObjectURL(file) };
      report();
    }
    renderEditor();
  });
  preview.addEventListener("error", () => {
    if (preview.getAttribute("src") === draft?.uri) {
      discardDraft();
      report("无法预览所选图片，请选择有效的 PNG、JPG 或 WebP。", "error");
      renderEditor();
    } else {
      renderPreview(undefined);
    }
  });
  apply.addEventListener("click", () => updatePicture(false));
  restore.addEventListener("click", () => updatePicture(true));
  close.addEventListener("click", () => dialog.close());
  dialog.addEventListener("cancel", event => { if (busy) event.preventDefault(); });
  dialog.addEventListener("close", () => {
    discardDraft();
    if (lastFocus?.isConnected) lastFocus.focus();
  });
  dialog.addEventListener("keydown", event => event.stopPropagation());
  return { open, refresh, refreshSources() { if (dialog.open && !busy) renderEditor(); } };
}
