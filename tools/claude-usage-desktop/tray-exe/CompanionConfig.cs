using System.Text.Json;

namespace GeekMagicClaudeUsageTray;

internal sealed class CompanionConfig
{
    private static readonly JsonSerializerOptions JsonOptions = new()
    {
        PropertyNamingPolicy = JsonNamingPolicy.CamelCase,
        WriteIndented = true
    };

    public string DeviceUrl { get; set; } = "http://192.168.4.1";
    public string Token { get; set; } = "";
    public int IntervalMs { get; set; } = 300000;
    public int CdpPort { get; set; } = 9224;
    public string BrowserPath { get; set; } = "";
    public bool StartLoopOnTrayLaunch { get; set; }
    public bool PsmuxAutoContinueEnabled { get; set; }
    public string PsmuxTargets { get; set; } = "";
    public string PsmuxMessage { get; set; } = "이어서 해";

    public CompanionConfig Clone()
    {
        return new CompanionConfig
        {
            DeviceUrl = DeviceUrl,
            Token = Token,
            IntervalMs = IntervalMs,
            CdpPort = CdpPort,
            BrowserPath = BrowserPath,
            StartLoopOnTrayLaunch = StartLoopOnTrayLaunch,
            PsmuxAutoContinueEnabled = PsmuxAutoContinueEnabled,
            PsmuxTargets = PsmuxTargets,
            PsmuxMessage = PsmuxMessage
        };
    }

    public static CompanionConfig Load(string path)
    {
        try
        {
            if (!File.Exists(path))
            {
                return new CompanionConfig
                {
                    IntervalMs = CompanionIntervals.NormalizeIntervalMs(300000)
                };
            }

            var json = File.ReadAllText(path);
            var config = JsonSerializer.Deserialize<CompanionConfig>(json, JsonOptions) ?? new CompanionConfig();
            config.IntervalMs = CompanionIntervals.NormalizeIntervalMs(config.IntervalMs);
            config.NormalizePsmuxConfig();
            return config;
        }
        catch
        {
            return new CompanionConfig
            {
                IntervalMs = CompanionIntervals.NormalizeIntervalMs(300000)
            };
        }
    }

    public void Save(string path)
    {
        var directory = Path.GetDirectoryName(path);
        if (!string.IsNullOrWhiteSpace(directory))
        {
            Directory.CreateDirectory(directory);
        }

        DeviceUrl = DeviceUrl.Trim().TrimEnd('/');
        IntervalMs = CompanionIntervals.NormalizeIntervalMs(IntervalMs);
        NormalizePsmuxConfig();
        File.WriteAllText(path, JsonSerializer.Serialize(this, JsonOptions));
    }

    private void NormalizePsmuxConfig()
    {
        PsmuxTargets ??= "";
        PsmuxMessage = string.IsNullOrWhiteSpace(PsmuxMessage) ? "이어서 해" : PsmuxMessage.Trim();
    }
}
