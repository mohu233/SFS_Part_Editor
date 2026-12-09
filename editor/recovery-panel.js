import { isDockPanelOpen, setDockPanelOpen } from "./mod-dock-panels.js";
import { RECOVERY_TUNING } from "./project.js";
import { advanceRecoveryTrial, createRecoveryTrial } from "./recovery-cable.js";

const resultLabels = {
  "alignment": "偏离捕获范围",
  "single-hook": "仅一侧挂索，已释放",
  "folded": "抓钩未展开，未捕获",
  "capture-speed": "超出捕获限速",
  "extension": "超出拦阻索伸长极限",
  "deck-impact": "触板速度过高",
  "unstable": "未稳定，已释放",
  "timeout": "捕获超时",
};

const phaseLabels = {
  approach: "下降接近", single: "单侧挂索", brake: "双钩捕获 · 缓冲",
  lower: "放索下降", landed: "已落到甲板", missed: "未捕获", overload: "捕获过载",
};

function setText(element, value) {
  if (element.textContent !== value) element.textContent = value;
}

function drawLine(context, points, color, width) {
  context.beginPath();
  points.forEach(({ x, y }, index) => index ? context.lineTo(x, -y) : context.moveTo(x, -y));
  context.strokeStyle = color;
  context.lineWidth = width;
  context.stroke();
}

function isArtworkReady(artwork) {
  if (!artwork?.canvas?.width || !artwork?.canvas?.height || !artwork?.bounds) return false;
  const { minX, minY, maxX, maxY } = artwork.bounds;
  return [minX, minY, maxX, maxY].every(Number.isFinite) && maxX > minX && maxY > minY;
}

function drawArtwork(context, artwork) {
  if (!isArtworkReady(artwork)) return false;
  const { minX, minY, maxX, maxY } = artwork.bounds;
  context.drawImage(artwork.canvas, minX, -maxY, maxX - minX, maxY - minY);
  return true;
}

function shipSchematic(context, trial) {
  const [left, right] = trial.anchors;
  const low = trial.deckY;
  context.fillStyle = "#314f64";
  context.fillRect(left.x - 2, -low, right.x - left.x + 4, 2.25);
  context.fillStyle = "#9babb5";
  context.fillRect(left.x - 2, -low, right.x - left.x + 4, .32);
  for (const anchor of trial.anchors) {
    context.fillStyle = "#a96d3d";
    context.fillRect(anchor.x - .26, -anchor.y, .52, anchor.y - low);
    context.fillStyle = "#a0acb4";
    context.fillRect(anchor.x - .45, -anchor.y - .33, .9, .66);
  }
}

function rocketSchematic(context, trial, setup) {
  const halfWidth = Math.min(3, (trial.hooks[1].x - trial.hooks[0].x) * .3);
  const shading = context.createLinearGradient(-halfWidth, 0, halfWidth, 0);
  shading.addColorStop(0, "#6b7981");
  shading.addColorStop(.42, "#f1f3f4");
  shading.addColorStop(1, "#919da2");
  context.fillStyle = shading;
  context.fillRect(-halfWidth, -trial.keel, halfWidth * 2, trial.keel * 2);
  context.fillStyle = "#303c44";
  context.fillRect(-halfWidth, trial.keel - 1.4, halfWidth * 2, 1.4);
  if (trial.armed && setup.hookPolygons?.length) {
    context.fillStyle = "#a8b8bb";
    for (const polygon of setup.hookPolygons) {
      context.beginPath();
      polygon.forEach(({ x, y }, index) => index ? context.lineTo(x, -y) : context.moveTo(x, -y));
      context.closePath();
      context.fill();
    }
    return;
  }
  for (const hook of trial.hooks) {
    const localX = Math.sign(hook.x) * halfWidth;
    const base = { x: localX, y: hook.y - 1.6 };
    const tip = trial.armed ? hook : { x: localX, y: hook.y + 1.1 };
    drawLine(context, [base, tip], "#7f929e", .32);
  }
}

function previewBounds(pose, artwork) {
  const [left, right] = pose.anchors;
  const rocket = (pose.armed ? artwork?.rocketDeployed ?? artwork?.rocket : artwork?.rocketFolded)?.bounds;
  const ship = artwork?.ship?.bounds;
  return {
    minX: Math.min(left.x - 2, ship?.minX ?? Infinity, pose.x + (rocket?.minX ?? pose.hooks[0].x)),
    maxX: Math.max(right.x + 2, ship?.maxX ?? -Infinity, pose.x + (rocket?.maxX ?? pose.hooks[1].x)),
    minY: Math.min(pose.deckY - 2.5, ship?.minY ?? Infinity),
    maxY: pose.y + Math.max(rocket?.maxY ?? pose.keel, ...pose.hooks.map(hook => hook.y)),
  };
}

function paintPreview(canvas, trial, start, setup, artwork) {
  const width = canvas.clientWidth;
  const height = canvas.clientHeight;
  if (!trial || width <= 0 || height <= 0) return;
  const pixelRatio = window.devicePixelRatio || 1;
  const pixelWidth = Math.round(width * pixelRatio);
  const pixelHeight = Math.round(height * pixelRatio);
  if (canvas.width !== pixelWidth || canvas.height !== pixelHeight) {
    canvas.width = pixelWidth;
    canvas.height = pixelHeight;
  }
  const context = canvas.getContext("2d");
  const bounds = previewBounds(start, artwork);
  const scale = Math.min((width - 44) / (bounds.maxX - bounds.minX), (height - 56) / (bounds.maxY - bounds.minY));
  if (scale <= 0) return;
  const originX = width / 2 - (bounds.minX + bounds.maxX) * scale / 2;
  const originY = height / 2 + (bounds.minY + bounds.maxY) * scale / 2 + 6;
  context.setTransform(pixelRatio, 0, 0, pixelRatio, 0, 0);
  context.fillStyle = "#17334d";
  context.fillRect(0, 0, width, height);
  context.strokeStyle = "#2a4a65";
  context.lineWidth = 1;
  context.beginPath();
  const spacing = Math.max(1, Math.ceil(25 / scale)) * scale;
  for (let x = ((originX % spacing) + spacing) % spacing; x < width; x += spacing) {
    context.moveTo(x, 0);
    context.lineTo(x, height);
  }
  for (let y = ((originY % spacing) + spacing) % spacing; y < height; y += spacing) {
    context.moveTo(0, y);
    context.lineTo(width, y);
  }
  context.stroke();

  context.translate(originX, originY);
  context.scale(scale, scale);
  const waterY = (artwork?.ship?.bounds?.minY ?? trial.deckY - 2.25) + .6;
  context.fillStyle = "#174154";
  context.fillRect(-originX / scale, -waterY, width / scale, height / scale);
  if (!drawArtwork(context, artwork?.ship)) shipSchematic(context, trial);

  context.save();
  context.translate(trial.x, -trial.y);
  context.rotate(-trial.angle);
  const rocket = trial.armed ? artwork?.rocketDeployed ?? artwork?.rocket : artwork?.rocketFolded;
  if (!drawArtwork(context, rocket)) rocketSchematic(context, trial, setup);
  context.restore();

  context.lineJoin = "round";
  const cableWidth = Math.max(.12, 1.5 / scale);
  drawLine(context, trial.rope, trial.rope.length > 2 ? "#ffd58a" : "#c5ad75", cableWidth);

  if (!trial.armed) return;
  trial.tips.forEach(({ x, y }, index) => {
    context.beginPath();
    context.arc(x, -y, (trial.latched[index] ? 3.4 : 2.5) / scale, 0, Math.PI * 2);
    context.fillStyle = trial.latched[index] ? "#a5e8c0" : "#abe3ff";
    context.fill();
  });
}

function offsetScenario(setup, direction, step) {
  const halfSpan = (setup.anchors[1].x - setup.anchors[0].x) / 2;
  const [leftHook, rightHook] = setup.hooks;
  const clearance = Math.min(.5, halfSpan * .05);
  const available = direction < 0 ? halfSpan + leftHook.x : halfSpan - rightHook.x;
  const distance = Math.max(0, Math.min(halfSpan / 2, available - clearance));
  return direction * Math.floor(distance / step) * step;
}

export function createRecoveryPanel({ getSetup, hasConfig, onAdd, onSelectShip, onChange, loadArtwork }) {
  const element = id => document.getElementById(`recovery-${id}`);
  const panel = element("panel");
  const shortcut = element("panel-open");
  const add = element("add");
  const select = element("select");
  const preview = element("preview");
  const error = element("error");
  const dialog = element("dialog");
  const canvas = element("canvas");
  const speed = element("speed");
  const offset = element("offset");
  const armed = element("armed");
  const run = element("run");
  const settings = element("settings");
  const artworkNotice = element("artwork-notice");
  const fields = [...settings.querySelectorAll("[data-recovery-setting]")];
  const hookStatus = [element("hook-left"), element("hook-right")];
  const phase = element("phase");

  let setup, trial, start, artwork;
  let request = 0, frame = 0, previousFrame = 0;
  let started = false, adding = false;

  function showError(message = "") {
    setText(error, message);
    error.hidden = !message;
  }

  function refresh({ updateFocused = false, force = false } = {}) {
    const expanded = isDockPanelOpen(panel);
    shortcut.setAttribute("aria-expanded", String(expanded));
    if (!expanded && !force) {
      if (hasConfig) setText(element("owner"), hasConfig() ? "布置已保存" : "待布置");
      return;
    }
    let current;
    try {
      current = getSetup();
      showError();
    } catch (exception) {
      showError(exception.message);
    }
    const ready = Boolean(current);
    add.disabled = ready || adding;
    select.disabled = !ready;
    preview.disabled = !ready;
    settings.hidden = !ready;
    setText(element("owner"), current?.shipName ?? (ready ? "已布置" : "待布置"));
    setText(element("description"), ready ? "试验不同落点，查看索在钩尖处的弯曲和缓冲。" : "添加回收船和拦阻索后可预览抓钩捕获。");
    if (ready) {
      for (const input of fields) {
        if (input !== document.activeElement || updateFocused) input.value = current[input.dataset.recoverySetting];
      }
    }
    return current;
  }

  function reveal() {
    setDockPanelOpen(panel, true);
    panel.scrollIntoView({ block: "nearest" });
  }

  function render() {
    paintPreview(canvas, trial, start, setup, artwork);
    let label = started ? phaseLabels[trial.phase] : "待开始";
    if (started && trial.terminal && resultLabels[trial.reason]) label = resultLabels[trial.reason];
    setText(phase, label);
    phase.dataset.result = trial.phase === "landed" ? "good" : trial.terminal ? "warn" : "";
    trial.latched.forEach((latched, index) => {
      const text = latched ? "已挂索" : !trial.armed ? "已收拢" : trial.phase === "landed" ? "已释放" : "未挂索";
      setText(hookStatus[index], text);
      hookStatus[index].dataset.latched = String(latched);
    });
  }

  function stop() {
    if (frame) cancelAnimationFrame(frame);
    frame = 0;
    previousFrame = 0;
    setText(run, "开始试验");
  }

  function reset() {
    stop();
    started = false;
    trial = createRecoveryTrial(setup, { armed: armed.checked, speed: Number(speed.value), offset: Number(offset.value) });
    start = { ...trial };
    setText(element("speed-value"), `${speed.value} m/s`);
    setText(element("offset-value"), `${offset.value} m`);
    render();
  }

  function tick(timestamp) {
    if (previousFrame) advanceRecoveryTrial(trial, Math.min((timestamp - previousFrame) / 1000, .05));
    previousFrame = timestamp;
    render();
    if (trial.terminal) stop();
    else frame = requestAnimationFrame(tick);
  }

  function selectScenario(name) {
    speed.value = name === "fast" ? Math.max(14, (setup.maxSpeed ?? 10) + 2) : 4;
    offset.value = name === "left" || name === "right" ? offsetScenario(setup, name === "left" ? -1 : 1, Number(offset.step)) : 0;
    armed.checked = name !== "folded";
    reset();
  }

  function setArtworkStatus(status) {
    canvas.dataset.artwork = status;
    run.disabled = status === "loading";
    artworkNotice.hidden = status === "project";
    setText(artworkNotice, status === "loading" ? "正在读入项目零件…" : "部分项目零件无法绘制，正在使用示意轮廓");
  }

  async function open() {
    const current = refresh({ force: true });
    if (!current || dialog.open) return;
    setup = current;
    artwork = undefined;
    const extent = Math.ceil((setup.anchors[1].x - setup.anchors[0].x) * .65);
    offset.min = -extent;
    offset.max = extent;
    speed.max = Math.min(100, Math.max(14, setup.maxSpeed + 2));
    try {
      selectScenario("center");
    } catch (exception) {
      showError(exception.message);
      return;
    }
    setArtworkStatus("loading");
    dialog.showModal();
    render();
    const id = ++request;
    try {
      const images = await loadArtwork?.(current);
      if (dialog.open && id === request) {
        const choices = { ship: images?.ship, rocketDeployed: images?.rocketDeployed ?? images?.rocket,
          rocketFolded: images?.rocketFolded };
        artwork = Object.fromEntries(Object.entries(choices).filter(([, image]) => isArtworkReady(image)));
        setArtworkStatus(Object.keys(artwork).length === Object.keys(choices).length ? "project" : "fallback");
        render();
      }
    } catch (exception) {
      if (dialog.open && id === request) setArtworkStatus("fallback");
      console.warn("回收预览零件绘制失败", exception);
    }
  }

  function close() {
    if (dialog.open) {
      stop();
      dialog.close();
    }
  }

  shortcut.addEventListener("click", () => {
    if (isDockPanelOpen(panel)) setDockPanelOpen(panel, false);
    else reveal();
  });
  panel.addEventListener("dock-panel-toggle", () => refresh());
  add.addEventListener("click", async () => {
    adding = true;
    add.disabled = true;
    try {
      await onAdd();
      adding = false;
      refresh();
    } catch (exception) {
      adding = false;
      add.disabled = false;
      showError(exception.message);
    }
  });
  select.addEventListener("click", () => onSelectShip());
  for (const input of fields) {
    const key = input.dataset.recoverySetting;
    const [, min, max] = RECOVERY_TUNING[key];
    input.min = min;
    input.max = max;
    input.addEventListener("change", () => {
      if (input.value === "" || !input.validity.valid) {
        refresh({ updateFocused: true });
        showError(`请输入 ${min} 到 ${max} 之间的数值。`);
        return;
      }
      try {
        onChange(key, input.valueAsNumber);
        refresh({ updateFocused: true });
      } catch (exception) {
        refresh({ updateFocused: true });
        showError(exception.message);
      }
    });
  }

  preview.addEventListener("click", open);
  element("close").addEventListener("click", close);
  dialog.addEventListener("close", () => {
    if (dialog.open) return;
    request += 1;
    stop();
    artwork = undefined;
  });
  dialog.querySelectorAll("[data-recovery-scenario]").forEach(button => {
    button.addEventListener("click", () => selectScenario(button.dataset.recoveryScenario));
  });
  for (const input of [speed, offset, armed]) input.addEventListener("input", reset);
  element("reset").addEventListener("click", reset);
  run.addEventListener("click", () => {
    if (frame) {
      stop();
      setText(run, "继续试验");
      return;
    }
    if (!started || trial.terminal) reset();
    started = true;
    setText(run, "暂停试验");
    frame = requestAnimationFrame(tick);
  });
  new ResizeObserver(() => { if (dialog.open && trial) render(); }).observe(canvas);
  refresh();
  return { refresh, open, close, reveal };
}
