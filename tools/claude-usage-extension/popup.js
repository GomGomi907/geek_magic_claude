const deviceUrlInput = document.querySelector("#deviceUrl");
const tokenInput = document.querySelector("#token");
const intervalInput = document.querySelector("#interval");
const statusEl = document.querySelector("#status");

function setStatus(message) {
  statusEl.textContent = message;
}

function sendMessage(message) {
  return new Promise((resolve, reject) => {
    chrome.runtime.sendMessage(message, (response) => {
      if (chrome.runtime.lastError) {
        reject(new Error(chrome.runtime.lastError.message));
        return;
      }
      if (!response?.ok) {
        reject(new Error(response?.error || "Request failed."));
        return;
      }
      resolve(response);
    });
  });
}

async function loadStatus() {
  try {
    const response = await sendMessage({ type: "status" });
    const hostConfig = response.host?.config || {};
    const hostUrl = hostConfig.deviceUrl || "";
    const extensionUrl = response.settings.deviceUrl || "";
    deviceUrlInput.value =
      extensionUrl === "http://192.168.4.1" && hostUrl ? hostUrl : extensionUrl;
    tokenInput.value = response.settings.token || "";
    tokenInput.placeholder = hostConfig.hasToken ? "Stored in native helper" : "";
    intervalInput.value = response.settings.intervalMinutes || 5;
    const helper = response.host?.config?.nativeHostName || "native helper";
    const last = response.settings.lastStatus || "Ready";
    setStatus(`${helper} connected.\n${last}`);
  } catch (err) {
    const stored = await chrome.storage.local.get({
      deviceUrl: "http://192.168.4.1",
      token: "",
      intervalMinutes: 5,
    });
    deviceUrlInput.value = stored.deviceUrl;
    tokenInput.value = stored.token;
    intervalInput.value = stored.intervalMinutes;
    setStatus(`Native helper not connected.\n${err.message}`);
  }
}

async function saveSettings() {
  setStatus("Saving settings...");
  const response = await sendMessage({
    type: "configure",
    deviceUrl: deviceUrlInput.value,
    token: tokenInput.value,
    intervalMinutes: Number(intervalInput.value || 5),
  });
  setStatus(`Saved.\nHelper: ${response.host?.type || "configured"}`);
}

async function pushNow() {
  setStatus("Pushing usage...");
  const response = await sendMessage({ type: "push" });
  const result = response.response;
  setStatus(`Pushed.\n5H ${result.fiveHour ?? "?"}% / 7D ${result.sevenDay ?? "?"}%`);
}

document.querySelector("#save").addEventListener("click", () => {
  saveSettings().catch((err) => setStatus(`Save failed.\n${err.message}`));
});

document.querySelector("#push").addEventListener("click", () => {
  pushNow().catch((err) => setStatus(`Push failed.\n${err.message}`));
});

document.querySelector("#openClaude").addEventListener("click", () => {
  sendMessage({ type: "openClaude" }).catch((err) => setStatus(`Could not open Claude.ai.\n${err.message}`));
});

document.addEventListener("DOMContentLoaded", () => {
  loadStatus();
});
