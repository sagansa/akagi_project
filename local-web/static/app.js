const DEVICE_ID = "firelink-esp32";
const POLL_INTERVAL_MS = 5000;

const elements = {
  serverStatus: document.getElementById("server-status"),
  latestState: document.getElementById("latest-state"),
  latestTitle: document.getElementById("latest-title"),
  latestDescription: document.getElementById("latest-description"),
  latestTime: document.getElementById("latest-time"),
  latestCode: document.getElementById("latest-code"),
  latestLocation: document.getElementById("latest-location"),
  signalAge: document.getElementById("signal-age"),
  signalWave: document.getElementById("signal-wave"),
  deviceCount: document.getElementById("device-count"),
  esp32Dot: document.getElementById("esp32-dot"),
  esp32State: document.getElementById("esp32-state"),
  esp32Age: document.getElementById("esp32-age"),
  gpsDot: document.getElementById("gps-dot"),
  gpsState: document.getElementById("gps-state"),
  gpsAge: document.getElementById("gps-age"),
  rfDot: document.getElementById("rf-dot"),
  rfState: document.getElementById("rf-state"),
  rfAge: document.getElementById("rf-age"),
  eventsSummary: document.getElementById("events-summary"),
  eventsBody: document.getElementById("events-body"),
  refreshButton: document.getElementById("refresh-button"),
};

let latestEventId = null;
let refreshing = false;

function setText(element, value) {
  if (element.textContent !== value) element.textContent = value;
}

function setDot(element, state) {
  element.className = "status-dot status-dot--" + state;
}

function parseDate(value) {
  if (typeof value !== "string") return null;
  const date = new Date(value);
  return Number.isNaN(date.getTime()) ? null : date;
}

function formatTime(value) {
  const date = parseDate(value);
  if (!date) return "—";
  return new Intl.DateTimeFormat("id-ID", {
    dateStyle: "medium",
    timeStyle: "medium",
  }).format(date);
}

function formatAge(value) {
  const date = parseDate(value);
  if (!date) return "—";
  const seconds = Math.max(0, Math.floor((Date.now() - date.getTime()) / 1000));
  if (seconds < 10) return "baru saja";
  if (seconds < 60) return seconds + " dtk lalu";
  const minutes = Math.floor(seconds / 60);
  if (minutes < 60) return minutes + " mnt lalu";
  return formatTime(value);
}

function hasCoordinates(item) {
  return item && item.gps_fix === true &&
    Number.isFinite(item.latitude) && Number.isFinite(item.longitude);
}

function formatCoordinates(item) {
  if (!hasCoordinates(item)) return "Lokasi belum tersedia";
  return item.latitude.toFixed(5) + ", " + item.longitude.toFixed(5);
}

function findDevice(devices) {
  return devices.find((device) => device.device_id === DEVICE_ID) || devices[0] || null;
}

function renderDeviceStatus(devices) {
  const onlineCount = devices.filter((device) => device.online === true).length;
  const device = findDevice(devices);
  setText(elements.deviceCount, onlineCount + " perangkat online");

  if (!device) {
    setDot(elements.esp32Dot, "unknown");
    setText(elements.esp32State, "Menunggu heartbeat");
    setText(elements.esp32Age, "—");
    setDot(elements.gpsDot, "unknown");
    setText(elements.gpsState, "Menunggu data GPS");
    setText(elements.gpsAge, "—");
    return;
  }

  const online = device.online === true;
  setDot(elements.esp32Dot, online ? "online" : "offline");
  setText(elements.esp32State, online ? "Terhubung ke server lokal" : "Heartbeat terputus");
  setText(elements.esp32Age, formatAge(device.last_seen));

  const hasFix = device.gps_fix === true;
  setDot(elements.gpsDot, hasFix ? "fixed" : "no-fix");
  setText(elements.gpsState, hasFix ? formatCoordinates(device) : "Lokasi belum tersedia");
  setText(elements.gpsAge, formatAge(device.last_seen));
}

function renderLatestEvent(event) {
  if (!event) {
    elements.latestState.dataset.state = "empty";
    setText(elements.latestState, "Belum ada sinyal");
    setText(elements.latestTitle, "Tekan TEST pada alarm untuk menguji penerimaan");
    setText(elements.latestDescription, "Alarm tetap berbunyi mandiri. Dashboard ini hanya memantau sinyal yang diterima.");
    setText(elements.latestTime, "—");
    setText(elements.latestCode, "Belum tersedia");
    setText(elements.latestLocation, "Lokasi belum tersedia");
    setText(elements.signalAge, "MENUNGGU");
    setDot(elements.rfDot, "unknown");
    setText(elements.rfState, "Belum ada sinyal");
    setText(elements.rfAge, "—");
    latestEventId = null;
    return;
  }

  elements.latestState.dataset.state = "received";
  setText(elements.latestState, "Sinyal RF diterima");
  setText(elements.latestTitle, "Sinyal RF diterima");
  setText(elements.latestDescription, "Sinyal RF tercatat secara lokal. Sumber belum dicocokkan dengan alarm Daytech.");
  setText(elements.latestTime, formatTime(event.received_at));
  setText(elements.latestCode, event.rf_code || "Tidak terdekode");
  setText(elements.latestLocation, formatCoordinates(event));
  setText(elements.signalAge, formatAge(event.received_at).toUpperCase());
  setDot(elements.rfDot, "received");
  setText(elements.rfState, "Sinyal terakhir diterima");
  setText(elements.rfAge, formatAge(event.received_at));

  if (event.event_id && event.event_id !== latestEventId) {
    elements.signalWave.classList.remove("is-new");
    void elements.signalWave.offsetWidth;
    elements.signalWave.classList.add("is-new");
    window.setTimeout(() => elements.signalWave.classList.remove("is-new"), 1000);
    latestEventId = event.event_id;
  }
}

function makeCell(text, className) {
  const cell = document.createElement("td");
  cell.textContent = text;
  if (className) cell.className = className;
  return cell;
}

function makeEventKindCell(event) {
  const cell = document.createElement("td");
  const label = document.createElement("span");
  label.className = "event-kind";
  label.textContent = event.event_kind === "unknown"
    ? "Sinyal RF diterima · belum terklasifikasi"
    : "Sinyal RF diterima · sumber belum dicocokkan";
  cell.append(label);
  return cell;
}

function renderEvents(events) {
  elements.eventsBody.replaceChildren();
  setText(elements.eventsSummary, events.length + " kejadian tercatat.");

  if (events.length === 0) {
    const row = document.createElement("tr");
    row.className = "empty-row";
    const cell = document.createElement("td");
    cell.colSpan = 5;
    cell.textContent = "Belum ada sinyal. Tekan tombol TEST pada alarm untuk uji penerimaan.";
    row.append(cell);
    elements.eventsBody.append(row);
    renderLatestEvent(null);
    return;
  }

  events.forEach((event) => {
    const row = document.createElement("tr");
    row.append(
      makeCell(formatTime(event.received_at)),
      makeEventKindCell(event),
      makeCell(event.rf_code || "Tidak terdekode"),
      makeCell(event.rf_protocol == null ? "—" : String(event.rf_protocol)),
      makeCell(formatCoordinates(event)),
    );
    elements.eventsBody.append(row);
  });

  renderLatestEvent(events[0]);
}

async function fetchJson(path) {
  const response = await fetch(path, { cache: "no-store" });
  if (!response.ok) throw new Error("HTTP " + response.status);
  return response.json();
}

async function loadDashboard() {
  if (refreshing) return;
  refreshing = true;
  elements.refreshButton.disabled = true;
  try {
    const [statusData, eventData] = await Promise.all([
      fetchJson("/api/status"),
      fetchJson("/api/events?limit=50"),
    ]);
    const devices = Array.isArray(statusData.devices) ? statusData.devices : [];
    const events = Array.isArray(eventData.events) ? eventData.events : [];
    setText(elements.serverStatus, "Server lokal terhubung");
    renderDeviceStatus(devices);
    renderEvents(events);
  } catch (error) {
    setText(elements.serverStatus, "Server lokal tidak merespons");
    setText(elements.deviceCount, "Status tidak tersedia");
    setText(elements.esp32State, "Data perangkat tidak tersedia");
    setDot(elements.esp32Dot, "unknown");
    setText(elements.gpsState, "Data GPS tidak tersedia");
    setDot(elements.gpsDot, "unknown");
  } finally {
    refreshing = false;
    elements.refreshButton.disabled = false;
  }
}

elements.refreshButton.addEventListener("click", loadDashboard);
loadDashboard();
window.setInterval(loadDashboard, POLL_INTERVAL_MS);
