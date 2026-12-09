const DEVICES_REQUEST = "adb-devices";
const DEVICES_TIMEOUT = 25_000;
const TRANSPORTS = Object.freeze({ usb: "USB", network: "网络", emulator: "模拟器" });
const BLUEPRINT = {
  prefix: "bp-adb", type: "adb-blueprint-install", title: "安装蓝图到手机", install: "安装当前蓝图",
  subject: "蓝图", timeout: 120_000,
  timeoutHelp: "等待安装结果超时。请先到设备的蓝图列表检查结果，再决定是否重新安装。",
  help: "在这台设备上打开《航天模拟器》，进入火箭建造界面，在「蓝图」菜单中加载 <strong data-installed-name></strong>。如果列表尚未显示，退出建造界面后重新进入。",
  desktopHelp: "手机安装功能可在 Windows 桌面应用中使用。当前页面仍可通过「导出蓝图」保存文件。",
};
const PACK = {
  prefix: "mod-pack-adb", type: "adb-pack-install", title: "安装 MOD 到手机", install: "打包并安装",
  subject: "零件包", timeout: 540_000,
  timeoutHelp: "等待安装结果超时。请先到设备的 MOD 列表检查结果，再决定是否重新安装。",
  help: "重新打开《航天模拟器》，在 MOD 列表启用 <strong data-installed-name></strong>，然后到建造界面的零件列表查看。",
  desktopHelp: "请用 Qt 桌面版打包并安装 MOD。",
};

function deviceStatus(state) {
  switch (state) {
    case "device": return "可安装";
    case "unauthorized": return "未授权 · 请在设备上允许 USB 调试";
    case "offline": return "离线 · 请解锁设备并重新连接";
    default: return "无法使用 · " + (state || "状态未知");
  }
}

function newDialog({ prefix, title, install, help }) {
  const dialog = document.createElement("dialog");
  dialog.id = `${prefix}-dialog`;
  dialog.className = "bp-adb-dialog";
  dialog.setAttribute("aria-labelledby", `${prefix}-title`);
  dialog.innerHTML = `
    <header class="panel-heading">
      <h2 id="${prefix}-title">${title}</h2>
    </header>
    <div class="bp-adb-content">
      <section aria-labelledby="${prefix}-guide">
        <h3 id="${prefix}-guide">开启 Android USB 调试</h3>
        <ol>
          <li>打开手机的「设置 → 关于手机」，连续点击「版本号」七次，开启开发者选项。</li>
          <li>返回设置，打开「开发者选项」，开启「USB 调试」。</li>
          <li>用支持数据传输的 USB 线连接电脑。解锁设备，在弹窗中点击「允许 USB 调试」，然后刷新设备列表。</li>
        </ol>
        <p class="bp-adb-vendor-note">小米或 Redmi 可在「关于手机 → 详细信息与规格」点击「OS 版本」或「MIUI 版本」，然后到「更多设置」打开开发者选项。</p>
      </section>
      <section id="${prefix}-device-panel" aria-labelledby="${prefix}-devices-title">
        <div class="bp-adb-section-heading">
          <h3 id="${prefix}-devices-title">选择安装设备</h3>
          <button type="button" id="${prefix}-refresh" class="command" autofocus>刷新设备</button>
        </div>
        <div id="${prefix}-devices" class="bp-adb-devices" role="group" aria-labelledby="${prefix}-devices-title"></div>
      </section>
      <section id="${prefix}-result" class="bp-adb-result" aria-labelledby="${prefix}-result-title" hidden>
        <h3 id="${prefix}-result-title">已安装</h3>
        <code id="${prefix}-path"></code>
        <p>${help}</p>
      </section>
      <p id="${prefix}-status" class="bp-adb-status" role="status" aria-atomic="true"></p>
    </div>
    <footer class="bp-adb-actions">
      <button type="button" id="${prefix}-close" class="command">关闭</button>
      <button type="button" id="${prefix}-install" class="command primary-command" disabled>${install}</button>
    </footer>`;
  dialog.querySelector("[data-installed-name]").id = `${prefix}-installed-name`;
  document.body.append(dialog);
  return dialog;
}

function deviceLabel(device, group) {
  const row = document.createElement("label");
  row.className = "bp-adb-device";
  const radio = document.createElement("input");
  radio.type = "radio";
  radio.name = group;
  radio.dataset.serial = device.serial;
  radio.value = device.serial;
  radio.disabled = device.state !== "device";

  const info = document.createElement("span");
  const name = document.createElement("strong");
  name.textContent = device.model || device.device || device.product || device.serial;
  const serial = document.createElement("code");
  serial.textContent = device.serial;
  info.append(name, serial);

  const state = document.createElement("small");
  state.className = "bp-adb-device-state";
  state.dataset.state = device.state;
  state.textContent = [TRANSPORTS[device.transport], deviceStatus(device.state)].filter(Boolean).join(" · ");
  row.append(radio, info, state);
  return row;
}

function createAdbDialog(config, { payload, native, onStatus = () => {} }) {
  const dialog = newDialog(config);
  const find = (id) => dialog.querySelector(`#${config.prefix}-${id}`);
  const requestType = kind => kind === "install" ? config.type : DEVICES_REQUEST;
  const deviceGroup = config.prefix + "-device";
  const list = find("devices");
  const refreshButton = find("refresh");
  const installButton = find("install");
  const closeButton = find("close");
  const result = find("result");
  const detail = find("status");
  const available = typeof native?.postMessage === "function" && typeof native?.addEventListener === "function";
  let devices = [];
  let selected = "";
  let pending = null;
  let preparing = false;
  const installing = () => preparing || pending?.kind === "install";

  function announce(message, state = "idle") {
    detail.textContent = message;
    detail.dataset.state = state;
  }

  function renderControls() {
    const busy = preparing || Boolean(pending);
    refreshButton.disabled = busy;
    closeButton.disabled = installing();
    installButton.disabled = busy || !devices.some(device => device.serial === selected && device.state === "device");
    list.setAttribute("aria-busy", String(pending?.kind === "devices"));
    for (const radio of list.querySelectorAll("input")) {
      const device = devices.find(item => item.serial === radio.value);
      radio.disabled = busy || device?.state !== "device";
    }
  }

  function renderDevices() {
    if (!devices.some(device => device.serial === selected && device.state === "device")) selected = "";
    list.replaceChildren(...devices.map(device => {
      const row = deviceLabel(device, deviceGroup);
      row.firstElementChild.checked = device.serial === selected;
      return row;
    }));
    renderControls();
  }

  function showListStatus() {
    if (!devices.length) {
      announce("未检测到设备。请检查数据线和 USB 调试，完成设备授权后点击「刷新设备」。");
    } else if (devices.some(device => device.state === "device")) {
      announce(`请选择要安装${config.subject}的设备。`);
    } else if (devices.some(device => device.state === "unauthorized")) {
      announce("请解锁设备并确认 USB 调试授权，再点击「刷新设备」。");
    } else {
      announce("没有可安装的设备。请重新连接离线设备，再点击「刷新设备」。");
    }
  }

  function finish(message) {
    if (!pending || message?.id !== pending.id || message.type !== requestType(pending.kind) + "-result") return;
    const { kind, serial, name, timer } = pending;
    clearTimeout(timer);
    pending = null;
    if (kind === "devices") {
      devices = message.ok && Array.isArray(message.devices)
        ? message.devices.filter(device => typeof device?.serial === "string" && device.serial)
        : [];
      renderDevices();
      if (message.ok) showListStatus();
      else announce(message.message || "无法检测设备，请刷新重试。", "error");
      return;
    }
    renderControls();
    if (!message.ok) {
      announce(message.message || "安装失败。请检查设备连接和 SFS 是否已安装。", "error");
      onStatus(message.timedOut ? "等待手机安装结果超时。" : `手机${config.subject}安装失败。`);
      return;
    }
    find("path").textContent = message.path || "";
    find("path").hidden = !message.path;
    const installedName = message.name || name;
    find("installed-name").textContent = "「" + installedName + "」";
    result.hidden = false;
    announce(message.message || config.subject + "已安装到 " + serial + "。", "success");
    onStatus(message.alreadyInstalled ? "设备上已有相同的「" + installedName + "」。"
      : "已将「" + installedName + "」安装到 " + serial + "。");
  }

  function request(kind, snapshot) {
    const type = requestType(kind);
    const id = crypto.randomUUID();
    const timeoutMessage = kind === "install"
      ? config.timeoutHelp
      : "等待设备检测超时。请检查 ADB 连接并刷新。";
    pending = {
      id, kind, name: snapshot?.name, serial: snapshot?.serial,
      timer: setTimeout(() => finish({ type: type + "-result", id, ok: false, timedOut: true, message: timeoutMessage }),
        kind === "install" ? config.timeout : DEVICES_TIMEOUT),
    };
    renderControls();
    try {
      native.postMessage(snapshot ? { type, id, payload: snapshot } : { type, id });
    } catch (error) {
      finish({ type: type + "-result", id, ok: false, message: error.message });
    }
  }

  function refresh() {
    if (!available || pending || preparing) return;
    result.hidden = true;
    announce("正在检测 Android 设备…");
    request("devices");
  }

  async function install() {
    if (!available || pending || preparing || !devices.some(device => device.serial === selected && device.state === "device")) return;
    const serial = selected;
    preparing = true;
    result.hidden = true;
    renderControls();
    announce(config === PACK ? "正在准备零件贴图和动画…" : "正在准备蓝图…");
    try {
      const snapshot = await payload();
      preparing = false;
      announce(config === PACK ? `正在打包并安装「${snapshot.name}」到 ${serial}…`
        : `正在将「${snapshot.name}」安装到 ${serial}…`);
      request("install", { ...snapshot, serial });
    } catch (error) {
      preparing = false;
      renderControls();
      announce(error.message || `无法读取当前${config.subject}。`, "error");
    }
  }

  function open() {
    if (dialog.open) return;
    dialog.showModal();
    if (available) {
      devices = [];
      selected = "";
      renderDevices();
      refresh();
    } else {
      find("device-panel").hidden = true;
      installButton.hidden = true;
      closeButton.focus();
      announce(config.desktopHelp);
    }
  }

  list.addEventListener("change", event => {
    if (event.target.name !== deviceGroup || event.target.disabled) return;
    selected = event.target.value;
    renderControls();
    announce(`已选中 ${selected}。点击「${config.install}」开始。`);
  });
  refreshButton.addEventListener("click", refresh);
  installButton.addEventListener("click", install);
  closeButton.addEventListener("click", () => dialog.close());
  dialog.addEventListener("cancel", event => { if (installing()) event.preventDefault(); });
  dialog.addEventListener("keydown", event => event.stopPropagation());
  if (available) native.addEventListener("message", event => finish(event.data));
  return { open };
}

export function createBlueprintAdb({ payload, ...options }) {
  return createAdbDialog(BLUEPRINT, { ...options, payload() {
    const { name, version, blueprint } = payload();
    if (typeof blueprint !== "string" || !blueprint) throw new Error("当前蓝图无法安装，请重新打开或创建蓝图。");
    return { name, version, blueprint };
  } });
}

export function createPackAdb(options) {
  return createAdbDialog(PACK, options);
}
