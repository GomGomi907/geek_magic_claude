function normalizeBrightness(value, fallback = 100) {
  const numeric = Number(value);

  if (!Number.isFinite(numeric)) {
    return fallback;
  }

  return Math.min(100, Math.max(0, Math.round(numeric)));
}

function brightnessHandler() {
  return {
    fetching: false,
    saving: false,
    brightness: 100,
    statusMsg: "",
    saveTimer: null,
    saveVersion: 0,

    async fetchBrightness() {
      if (this.saveTimer) {
        clearTimeout(this.saveTimer);
        this.saveTimer = null;
      }

      this.fetching = true;

      try {
        const response = await apiFetch("/api/v1/display/brightness");
        const data = await response.json().catch(() => ({}));

        if (!response.ok) {
          throw new Error(data.message || "Failed to load brightness");
        }

        this.brightness = normalizeBrightness(data.brightness);
        this.statusMsg = "";
      } catch (err) {
        this.statusMsg = err.message || "Failed to load brightness";
        console.error(err);
      } finally {
        this.fetching = false;
      }
    },

    queueBrightnessSave(value) {
      this.brightness = normalizeBrightness(value, this.brightness);

      if (this.saveTimer) {
        clearTimeout(this.saveTimer);
      }

      this.saveTimer = setTimeout(() => {
        this.saveTimer = null;
        this.saveBrightness();
      }, 180);
    },

    async saveBrightness() {
      if (this.saveTimer) {
        clearTimeout(this.saveTimer);
        this.saveTimer = null;
      }

      const version = ++this.saveVersion;
      const payload = { brightness: normalizeBrightness(this.brightness) };
      this.brightness = payload.brightness;
      this.saving = true;

      try {
        const response = await apiFetch("/api/v1/display/brightness", {
          method: "POST",
          headers: { "Content-Type": "application/json" },
          body: JSON.stringify(payload),
        });
        const data = await response.json().catch(() => ({}));

        if (!response.ok || data.status !== "ok") {
          throw new Error(data.message || "Failed to save brightness");
        }

        if (version === this.saveVersion) {
          this.brightness = normalizeBrightness(
            data.brightness,
            payload.brightness,
          );
          this.statusMsg = "Brightness updated";
        }
      } catch (err) {
        if (version === this.saveVersion) {
          this.statusMsg = err.message || "Failed to save brightness";
        }
        console.error(err);
      } finally {
        if (version === this.saveVersion) {
          this.saving = false;
        }
      }
    },

    init() {
      this.fetchBrightness();
    },
  };
}
