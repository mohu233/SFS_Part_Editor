const databaseName = "sfs-blueprint-preview-art";
const storeName = "previews";
const maxInputBytes = 12 * 1024 * 1024;
const maxInputEdge = 8192;
const maxInputPixels = 25_000_000;
const maxPreviewEdge = 640;
const maxStoredBytes = 32 * 1024 * 1024;
const allowedMime = new Set(["image/png", "image/jpeg", "image/webp"]);
const pngSignature = [137, 80, 78, 71, 13, 10, 26, 10];

function checkKey(key) {
  if (typeof key !== "string" || key.length === 0 || key.length > 1024) {
    throw new Error("需要有效的零件或预设标识。");
  }
  return key;
}

function ascii(data, offset, text) {
  return offset + text.length <= data.length && [...text].every((char, i) => data[offset + i] === char.charCodeAt(0));
}

function pngInfo(data, view) {
  if (data.length < 24 || !pngSignature.every((byte, i) => data[i] === byte)
      || view.getUint32(8) !== 13 || !ascii(data, 12, "IHDR")) return null;
  return { mime: "image/png", width: view.getUint32(16), height: view.getUint32(20) };
}

function jpegInfo(data, view) {
  for (let offset = 2; offset + 3 < data.length;) {
    if (data[offset++] !== 0xff) return null;
    while (data[offset] === 0xff) offset++;
    const marker = data[offset++];
    if (marker === 0xda || marker === 0xd9) return null;
    if (marker === 1 || (marker >= 0xd0 && marker <= 0xd7)) continue;
    if (offset + 2 > data.length) return null;
    const length = view.getUint16(offset);
    if (length < 2 || offset + length > data.length) return null;
    if (marker >= 0xc0 && marker <= 0xcf && ![0xc4, 0xc8, 0xcc].includes(marker)) {
      if (length < 8) return null;
      return { mime: "image/jpeg", width: view.getUint16(offset + 5), height: view.getUint16(offset + 3) };
    }
    offset += length;
  }
  return null;
}

function webpInfo(data, view) {
  const end = view.getUint32(4, true) + 8;
  const uint24 = offset => data[offset] + 256 * data[offset + 1] + 65536 * data[offset + 2];
  if (end > data.length) return null;
  for (let offset = 12; offset + 8 <= end;) {
    const length = view.getUint32(offset + 4, true);
    const start = offset + 8;
    if (start + length > end) return null;
    if (ascii(data, offset, "VP8X") && length >= 10) {
      return { mime: "image/webp", width: uint24(start + 4) + 1, height: uint24(start + 7) + 1 };
    }
    if (ascii(data, offset, "VP8L") && length >= 5 && data[start] === 0x2f) {
      const size = view.getUint32(start + 1, true);
      return { mime: "image/webp", width: (size & 0x3fff) + 1, height: ((size >>> 14) & 0x3fff) + 1 };
    }
    if (ascii(data, offset, "VP8 ") && length >= 10
        && data[start + 3] === 0x9d && data[start + 4] === 1 && data[start + 5] === 0x2a) {
      return { mime: "image/webp", width: view.getUint16(start + 6, true) & 0x3fff,
        height: view.getUint16(start + 8, true) & 0x3fff };
    }
    offset = start + length + (length & 1);
  }
  return null;
}

function imageInfo(bytes) {
  const view = new DataView(bytes);
  const data = new Uint8Array(bytes);
  const png = pngInfo(data, view);
  if (png) return png;
  if (data.length >= 4 && data[0] === 0xff && data[1] === 0xd8) return jpegInfo(data, view);
  if (data.length >= 12 && ascii(data, 0, "RIFF") && ascii(data, 8, "WEBP")) return webpInfo(data, view);
  return null;
}

function checkDimensions(width, height) {
  if (width < 1 || height < 1) throw new Error("图片尺寸无效。");
  if (width > maxInputEdge || height > maxInputEdge || width * height > maxInputPixels) {
    throw new Error("图片尺寸过大。边长不能超过 8192 像素，总像素不能超过 2500 万。");
  }
}

async function normalizedPreview(file) {
  if (!(file instanceof Blob) || file.size === 0) throw new Error("请选择一张图片。");
  if (file.size > maxInputBytes) throw new Error("图片文件不能超过 12 MB。");
  let bytes;
  try {
    bytes = await file.arrayBuffer();
  } catch {
    throw new Error("无法读取所选图片，请重新选择文件。");
  }
  const info = imageInfo(bytes);
  if (!info) throw new Error("请选择有效的 PNG、JPEG 或 WebP 位图。");
  const declared = file.type.toLowerCase();
  const normalizedType = ["image/jpg", "image/pjpeg"].includes(declared) ? "image/jpeg" : declared;
  if (normalizedType && normalizedType !== "application/octet-stream"
      && (!allowedMime.has(normalizedType) || normalizedType !== info.mime)) {
    throw new Error("图片内容与文件类型不符。请重新保存为 PNG、JPEG 或 WebP。");
  }
  checkDimensions(info.width, info.height);
  let image;
  try {
    image = await createImageBitmap(new Blob([bytes], { type: info.mime }));
  } catch {
    throw new Error("无法解码图片。请确认文件完整，并使用常见的 PNG、JPEG 或 WebP 格式。");
  }
  try {
    checkDimensions(image.width, image.height);
    const scale = Math.min(1, maxPreviewEdge / Math.max(image.width, image.height));
    const canvas = document.createElement("canvas");
    canvas.width = Math.max(1, Math.round(image.width * scale));
    canvas.height = Math.max(1, Math.round(image.height * scale));
    const context = canvas.getContext("2d");
    if (!context) throw new Error("设备无法创建图片预览。");
    context.imageSmoothingQuality = "high";
    context.drawImage(image, 0, 0, canvas.width, canvas.height);
    return await new Promise((resolve, reject) => canvas.toBlob(blob => {
      if (blob?.type === "image/png") resolve(blob);
      else reject(new Error("无法生成 PNG 预览。"));
    }, "image/png"));
  } finally {
    image.close();
  }
}

function dataUrl(blob) {
  return new Promise((resolve, reject) => {
    const reader = new FileReader();
    reader.onload = () => resolve(reader.result);
    reader.onerror = reader.onabort = () => reject(new Error("无法读取预览图片。"));
    reader.readAsDataURL(blob);
  });
}

function storageError(error) {
  if (error?.name === "QuotaExceededError") return new Error("本机的图片存储空间不足，请先删除不用的预览。");
  return new Error("无法访问本机预览图库，请检查编辑器是否允许本地存储。");
}

function openLibrary(onClose) {
  return new Promise((resolve, reject) => {
    let request;
    try {
      request = globalThis.indexedDB.open(databaseName, 1);
    } catch (error) {
      reject(storageError(error));
      return;
    }
    request.onupgradeneeded = () => request.result.createObjectStore(storeName, { keyPath: "key" });
    request.onerror = () => reject(storageError(request.error));
    let blocked = false;
    request.onblocked = () => {
      blocked = true;
      reject(new Error("预览图库正被另一个编辑器窗口占用。请关闭该窗口后重试。"));
    };
    request.onsuccess = () => {
      const database = request.result;
      if (blocked) {
        database.close();
        return;
      }
      database.onclose = onClose;
      database.onversionchange = () => {
        database.close();
        onClose();
      };
      resolve(database);
    };
  });
}

function transact(database, mode, action) {
  return new Promise((resolve, reject) => {
    let transaction;
    try {
      transaction = database.transaction(storeName, mode);
    } catch (error) {
      reject(storageError(error));
      return;
    }
    let output, error;
    transaction.oncomplete = () => resolve(output);
    transaction.onabort = () => reject(error ?? storageError(transaction.error));
    const apply = callback => {
      try {
        callback();
      } catch (cause) {
        error = cause;
        transaction.abort();
      }
    };
    const whenReady = (request, callback) => {
      request.onsuccess = () => apply(() => callback(request.result));
    };
    apply(() => action(transaction.objectStore(storeName), whenReady, value => { output = value; }));
  });
}

async function isStoredPreview(row) {
  if (typeof row?.key !== "string" || !row.key || !(row.image instanceof Blob)
      || row.image.type !== "image/png" || row.image.size > maxStoredBytes) return false;
  const info = imageInfo(await row.image.slice(0, 24).arrayBuffer());
  return info?.mime === "image/png" && info.width > 0 && info.height > 0
    && info.width <= maxPreviewEdge && info.height <= maxPreviewEdge;
}

export function createBlueprintArtStore() {
  let pending;
  function library() {
    if (!pending) {
      const request = openLibrary(() => { if (pending === request) pending = undefined; });
      pending = request;
      request.catch(() => { if (pending === request) pending = undefined; });
    }
    return pending;
  }

  async function list() {
    const rows = await transact(await library(), "readonly", (store, ready, result) => ready(store.getAll(), result));
    const output = new Map();
    for (const row of rows) {
      if (await isStoredPreview(row)) output.set(row.key, await dataUrl(row.image));
    }
    return output;
  }

  async function put(key, file) {
    checkKey(key);
    const image = await normalizedPreview(file);
    const source = await dataUrl(image);
    await transact(await library(), "readwrite", (store, ready) => ready(store.getAll(), rows => {
      const storedBytes = rows.reduce((sum, row) => sum + (row.key !== key ? row.image?.size ?? 0 : 0), 0);
      if (storedBytes + image.size > maxStoredBytes) {
        throw new Error("预览图库超过 32 MB。请先删除不用的预览图片。");
      }
      store.put({ key, image });
    }));
    return source;
  }

  async function remove(key) {
    checkKey(key);
    return transact(await library(), "readwrite", (store, ready, result) => ready(store.getKey(key), existing => {
      if (existing !== undefined) store.delete(key);
      result(existing !== undefined);
    }));
  }

  return { list, put, remove };
}
