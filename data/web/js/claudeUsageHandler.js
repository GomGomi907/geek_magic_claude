function claudeUsageHandler() {
  return {
    loading: false,
    layoutLoading: false,
    status: "",
    layoutStatus: "",
    usage: null,
    displayLayout: "B",
    layoutOptions: ["B"],

    fetchStatus() {
      this.loading = true;
      apiFetch("/api/v1/claude/usage")
        .then((r) => r.json())
        .then((data) => {
          this.usage = data;
          this.status = data.valid
            ? "Latest usage snapshot received"
            : "Waiting for usage push";
        })
        .catch((err) => {
          this.status = "Failed to fetch Claude usage";
          console.error(err);
        })
        .finally(() => {
          this.loading = false;
        });
    },

    fetchLayout() {
      this.layoutLoading = true;
      apiFetch("/api/v1/claude/usage/layout")
        .then((r) => r.json())
        .then((data) => {
          this.displayLayout = this.layoutOptions.includes(data.layout)
            ? data.layout
            : "B";
          this.layoutStatus = "Usage display layout fixed to B";
        })
        .catch((err) => {
          this.layoutStatus = "Failed to load display layout";
          console.error(err);
        })
        .finally(() => {
          this.layoutLoading = false;
        });
    },

    saveLayout() {
      this.layoutLoading = true;
      const payload = { layout: this.displayLayout };

      apiFetch("/api/v1/claude/usage/layout", {
        method: "POST",
        headers: { "Content-Type": "application/json" },
        body: JSON.stringify(payload),
      })
        .then((r) => r.json())
        .then((data) => {
          if (data.status === "ok") {
            this.displayLayout = this.layoutOptions.includes(data.layout)
              ? data.layout
              : payload.layout;
            this.layoutStatus = "Layout fixed to B";
            this.fetchStatus();
          } else {
            this.layoutStatus = data.message || "Failed to save layout";
          }
        })
        .catch((err) => {
          this.layoutStatus = "Failed to save layout";
          console.error(err);
        })
        .finally(() => {
          this.layoutLoading = false;
        });
    },

    layoutLabel(layout) {
      if (layout === "B") return "B - Dual Bars (Fixed)";
      return layout;
    },

    clearUsage() {
      this.loading = true;
      apiFetch("/api/v1/claude/usage", { method: "DELETE" })
        .then((r) => r.json())
        .then((data) => {
          this.status = data.message || "Claude usage cleared";
          this.fetchStatus();
        })
        .catch((err) => {
          this.status = "Failed to clear Claude usage";
          console.error(err);
        })
        .finally(() => {
          this.loading = false;
        });
    },

    limitText(limit) {
      if (!limit || !limit.present) return "not available";
      return `${Math.round(limit.utilization || 0)}%`;
    },

    resetText(limit) {
      if (!limit || !limit.present || !limit.resets_at) return "";
      return `resets ${new Date(limit.resets_at * 1000).toLocaleString()}`;
    },

    ageText() {
      if (!this.usage || !this.usage.valid) return "never";
      const age = this.usage.age_seconds || 0;
      if (age < 60) return `${age}s ago`;
      if (age < 3600) return `${Math.floor(age / 60)}m ago`;
      return `${Math.floor(age / 3600)}h ${Math.floor((age % 3600) / 60)}m ago`;
    },

    extraText() {
      if (!this.usage || !this.usage.extra_enabled) return "not enabled";
      const used = (this.usage.extra_used_cents || 0) / 100;
      const limit = this.usage.extra_limit_cents || 0;
      if (limit > 0) return `$${used.toFixed(2)} / $${(limit / 100).toFixed(2)}`;
      return `$${used.toFixed(2)}`;
    },

    init() {
      this.fetchStatus();
      this.fetchLayout();
    },
  };
}
