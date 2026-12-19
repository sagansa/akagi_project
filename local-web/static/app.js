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
  refreshButton: document.getElementById("refresh-button"),
  tabDashboard: document.getElementById("tab-dashboard"),
  tabRiwayat: document.getElementById("tab-riwayat"),
  dashboardView: document.getElementById("dashboard-view"),
  historyView: document.getElementById("history-view"),
  openHistory: document.getElementById("open-history"),
  historyBody: document.getElementById("history-body"),
  historySummary: document.getElementById("history-summary"),
  historyStatus: document.getElementById("history-status"),
  historyPrev: document.getElementById("history-prev"),
  historyNext: document.getElementById("history-next"),
  soundToggle: document.getElementById("sound-toggle"),
};

let latestEventId = null;
let refreshing = false;
let activeTab = "dashboard";
let historyPage = 1;
let historyPages = 1;
const HISTORY_PAGE_SIZE = 25;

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

// Prototype default while the GPS module is not installed: the monitored
// site's coordinates. Every displayed location links to Google Maps.
const DEFAULT_COORDINATES = {
  latitude: -6.201236634139627,
  longitude: 106.79802373772011,
};

function hasCoordinates(item) {
  return item && item.gps_fix === true &&
    Number.isFinite(item.latitude) && Number.isFinite(item.longitude);
}

function locationFor(item) {
  return hasCoordinates(item) ? item : DEFAULT_COORDINATES;
}

function googleMapsUrl(coords) {
  return "https://www.google.com/maps/search/?api=1&query=" +
    coords.latitude + "," + coords.longitude;
}

function setLocationLink(element, item) {
  const coords = locationFor(item);
  const text = coords.latitude.toFixed(5) + ", " + coords.longitude.toFixed(5);
  const href = googleMapsUrl(coords);
  const link = element.querySelector("a");
  if (link) {
    link.href = href;
    link.textContent = text;
    return;
  }
  element.replaceChildren();
  const created = document.createElement("a");
  created.className = "location-link";
  created.href = href;
  created.target = "_blank";
  created.rel = "noopener";
  created.title = "Buka di Google Maps";
  created.textContent = text;
  element.append(created);
}

// --- Notification chime (Web Audio, no external assets) ---
// Browsers only allow audio after a user gesture, so the context is
// created/resumed on the first interaction and kept for later beeps.
let audioContext = null;
let soundEnabled = localStorage.getItem("firelink-sound") !== "off";

function ensureAudioContext() {
  if (!soundEnabled) return null;
  if (audioContext === null) {
    const Ctx = window.AudioContext || window.webkitAudioContext;
    if (!Ctx) return null;
    audioContext = new Ctx();
  }
  if (audioContext.state === "suspended") audioContext.resume();
  return audioContext;
}

function playNotificationChime() {
  const ctx = ensureAudioContext();
  if (!ctx || ctx.state !== "running") return;
  const now = ctx.currentTime;
  [880, 1174.7].forEach((frequency, index) => {  // two-note chirp
    const oscillator = ctx.createOscillator();
    const gain = ctx.createGain();
    oscillator.type = "sine";
    oscillator.frequency.value = frequency;
    const start = now + index * 0.18;
    gain.gain.setValueAtTime(0, start);
    gain.gain.linearRampToValueAtTime(0.25, start + 0.02);
    gain.gain.exponentialRampToValueAtTime(0.001, start + 0.15);
    oscillator.connect(gain).connect(ctx.destination);
    oscillator.start(start);
    oscillator.stop(start + 0.16);
  });
}

function renderSoundToggle() {
  setText(elements.soundToggle, soundEnabled ? "Suara: aktif" : "Suara: mati");
  elements.soundToggle.setAttribute("aria-pressed", String(soundEnabled));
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
  setLocationLink(elements.gpsState, device);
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
    setLocationLink(elements.latestLocation, null);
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
  setText(elements.latestDescription, "Pola sinyal cocok dengan sidik jari alarm Daytech (protokol lengkap masih dalam penelitian).");
  setText(elements.latestTime, formatTime(event.received_at));
  setText(elements.latestCode, event.rf_code || "Tidak terdekode");
  setLocationLink(elements.latestLocation, event);
  setText(elements.signalAge, formatAge(event.received_at).toUpperCase());
  setDot(elements.rfDot, "received");
  setText(elements.rfState, "Sinyal terakhir diterima");
  setText(elements.rfAge, formatAge(event.received_at));

  const previousEventId = latestEventId;
  if (event.event_id && event.event_id !== latestEventId) {
    elements.signalWave.classList.remove("is-new");
    void elements.signalWave.offsetWidth;
    elements.signalWave.classList.add("is-new");
    window.setTimeout(() => elements.signalWave.classList.remove("is-new"), 1000);
    latestEventId = event.event_id;
    if (previousEventId !== null) playNotificationChime();  // skip the initial load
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
    : "Sinyal RF diterima · pola cocok alarm Daytech";
  cell.append(label);
  return cell;
}

function renderEventsSummary(total) {
  setText(elements.eventsSummary,
    total > 0 ? total + " kejadian tercatat." : "Belum ada kejadian tercatat.");
}

function renderHistoryTable(events) {
  elements.historyBody.replaceChildren();
  if (events.length === 0) {
    const row = document.createElement("tr");
    row.className = "empty-row";
    const cell = document.createElement("td");
    cell.colSpan = 5;
    cell.textContent = "Belum ada sinyal. Tekan tombol TEST pada alarm untuk uji penerimaan.";
    row.append(cell);
    elements.historyBody.append(row);
    return;
  }

  events.forEach((event) => {
    const row = document.createElement("tr");
    const locationCell = document.createElement("td");
    setLocationLink(locationCell, event);
    row.append(
      makeCell(formatTime(event.received_at)),
      makeEventKindCell(event),
      makeCell(event.rf_code || "Tidak terdekode"),
      makeCell(event.rf_protocol == null ? "—" : String(event.rf_protocol)),
      locationCell,
    );
    elements.historyBody.append(row);
  });
}

function renderHistoryMeta(meta) {
  historyPages = meta.pages;
  setText(elements.historySummary,
    meta.total > 0 ? meta.total + " kejadian tercatat." : "Belum ada kejadian tercatat.");
  setText(elements.historyStatus, "Halaman " + meta.page + " dari " + meta.pages);
  elements.historyPrev.disabled = meta.page <= 1;
  elements.historyNext.disabled = meta.page >= meta.pages;
}

async function loadHistory() {
  const response = await fetchJson(
    "/api/events?limit=" + HISTORY_PAGE_SIZE + "&page=" + historyPage);
  const events = Array.isArray(response.events) ? response.events : [];
  const meta = {
    total: Number.isFinite(response.total) ? response.total : events.length,
    page: Number.isFinite(response.page) ? response.page : historyPage,
    pages: Number.isFinite(response.pages) && response.pages >= 1 ? response.pages : 1,
  };
  if (historyPage > meta.pages) {  // entries were removed; clamp to the last page
    historyPage = meta.pages;
    return loadHistory();
  }
  renderHistoryTable(events);
  renderHistoryMeta(meta);
}

function setTab(tab) {
  if (activeTab === tab) return;
  activeTab = tab;
  const history = tab === "riwayat";
  elements.tabDashboard.classList.toggle("is-active", !history);
  elements.tabRiwayat.classList.toggle("is-active", history);
  elements.tabDashboard.setAttribute("aria-selected", String(!history));
  elements.tabRiwayat.setAttribute("aria-selected", String(history));
  elements.dashboardView.hidden = history;
  elements.historyView.hidden = !history;
  if (history) loadHistory().catch(() => {});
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
      fetchJson("/api/events?limit=1"),
    ]);
    const devices = Array.isArray(statusData.devices) ? statusData.devices : [];
    const events = Array.isArray(eventData.events) ? eventData.events : [];
    setText(elements.serverStatus, "Server lokal terhubung");
    renderDeviceStatus(devices);
    renderLatestEvent(events[0] || null);
    renderEventsSummary(Number.isFinite(eventData.total) ? eventData.total : events.length);
    if (activeTab === "riwayat") await loadHistory();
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
elements.tabDashboard.addEventListener("click", () => setTab("dashboard"));
elements.tabRiwayat.addEventListener("click", () => setTab("riwayat"));
elements.openHistory.addEventListener("click", () => setTab("riwayat"));
elements.historyPrev.addEventListener("click", () => {
  if (historyPage > 1) {
    historyPage -= 1;
    loadHistory().catch(() => {});
  }
});
elements.historyNext.addEventListener("click", () => {
  if (historyPage < historyPages) {
    historyPage += 1;
    loadHistory().catch(() => {});
  }
});
elements.soundToggle.addEventListener("click", () => {
  soundEnabled = !soundEnabled;
  localStorage.setItem("firelink-sound", soundEnabled ? "on" : "off");
  renderSoundToggle();
  if (soundEnabled) ensureAudioContext();  // the click also unlocks audio
});
renderSoundToggle();
document.addEventListener("pointerdown", () => ensureAudioContext(), { once: true });
loadDashboard();
window.setInterval(loadDashboard, POLL_INTERVAL_MS);
