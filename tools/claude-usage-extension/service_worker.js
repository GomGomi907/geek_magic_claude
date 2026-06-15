const HOST_NAME = "com.geekmagic.claude_usage";
const DEFAULT_DEVICE_URL = "http://192.168.4.1";
const DEFAULT_INTERVAL_MINUTES = 5;
const ALARM_NAME = "geekmagic-claude-usage-push";

function sendNativeMessage(message) {
  return new Promise((resolve, reject) => {
    chrome.runtime.sendNativeMessage(HOST_NAME, message, (response) => {
      if (chrome.runtime.lastError) {
        reject(new Error(chrome.runtime.lastError.message));
        return;
      }
      if (!response || response.ok !== true) {
        reject(new Error(response?.error || "Native helper returned an invalid response."));
        return;
      }
      resolve(response);
    });
  });
}

async function loadSettings() {
  const stored = await chrome.storage.local.get({
    deviceUrl: DEFAULT_DEVICE_URL,
    token: "",
    intervalMinutes: DEFAULT_INTERVAL_MINUTES,
    lastStatus: "",
    lastError: "",
    lastPush: null,
  });
  return {
    ...stored,
    deviceUrl: String(stored.deviceUrl || DEFAULT_DEVICE_URL).replace(/\/+$/, ""),
    intervalMinutes: Math.max(1, Number(stored.intervalMinutes) || DEFAULT_INTERVAL_MINUTES),
  };
}

async function getSessionKey() {
  const cookie = await chrome.cookies.get({
    url: "https://claude.ai",
    name: "sessionKey",
  });
  if (!cookie?.value) {
    throw new Error("Claude.ai login cookie was not found. Open claude.ai and log in first.");
  }
  return cookie.value;
}

async function configureHost(settings) {
  return sendNativeMessage({
    id: crypto.randomUUID(),
    type: "configure",
    deviceUrl: settings.deviceUrl,
    token: settings.token,
    intervalMs: settings.intervalMinutes * 60 * 1000,
  });
}

async function pushUsage(trigger = "manual") {
  const settings = await loadSettings();
  const sessionKey = await getSessionKey();
  const response = await sendNativeMessage({
    id: crypto.randomUUID(),
    type: "push",
    trigger,
    deviceUrl: settings.deviceUrl,
    token: settings.token,
    sessionKey,
    rememberConfig: true,
    intervalMs: settings.intervalMinutes * 60 * 1000,
  });

  await chrome.storage.local.set({
    lastPush: response,
    lastStatus: `Pushed ${response.fiveHour ?? "?"}% / ${response.sevenDay ?? "?"}%`,
    lastError: "",
  });
  return response;
}

async function setAlarm(intervalMinutes = DEFAULT_INTERVAL_MINUTES) {
  await chrome.alarms.clear(ALARM_NAME);
  await chrome.alarms.create(ALARM_NAME, {
    periodInMinutes: Math.max(1, Number(intervalMinutes) || DEFAULT_INTERVAL_MINUTES),
  });
}

chrome.runtime.onInstalled.addListener(async () => {
  const settings = await loadSettings();
  await setAlarm(settings.intervalMinutes);
});

chrome.alarms.onAlarm.addListener((alarm) => {
  if (alarm.name !== ALARM_NAME) {
    return;
  }
  pushUsage("alarm").catch((err) => {
    chrome.storage.local.set({
      lastError: err.message,
      lastStatus: "Push failed",
    });
  });
});

chrome.runtime.onMessage.addListener((message, _sender, sendResponse) => {
  (async () => {
    switch (message?.type) {
      case "status": {
        const settings = await loadSettings();
        const host = await sendNativeMessage({ id: crypto.randomUUID(), type: "status" });
        sendResponse({ ok: true, settings, host });
        return;
      }

      case "configure": {
        const nextSettings = {
          deviceUrl: String(message.deviceUrl || DEFAULT_DEVICE_URL).replace(/\/+$/, ""),
          token: String(message.token || ""),
          intervalMinutes: Math.max(1, Number(message.intervalMinutes) || DEFAULT_INTERVAL_MINUTES),
        };
        await chrome.storage.local.set(nextSettings);
        await setAlarm(nextSettings.intervalMinutes);
        const host = await configureHost(nextSettings);
        sendResponse({ ok: true, settings: nextSettings, host });
        return;
      }

      case "push": {
        const response = await pushUsage("manual");
        sendResponse({ ok: true, response });
        return;
      }

      case "openClaude":
        await chrome.tabs.create({ url: "https://claude.ai/" });
        sendResponse({ ok: true });
        return;

      default:
        throw new Error(`Unsupported extension message: ${message?.type || "missing"}`);
    }
  })().catch((err) => {
    chrome.storage.local.set({ lastError: err.message, lastStatus: "Error" });
    sendResponse({ ok: false, error: err.message });
  });
  return true;
});
