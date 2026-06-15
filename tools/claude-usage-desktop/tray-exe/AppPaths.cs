namespace GeekMagicClaudeUsageTray;

internal sealed class AppPaths
{
    public string BaseDir { get; }
    public string AppDataDir { get; }
    public string ConfigPath { get; }
    public string LogPath { get; }
    public string ProfileDir { get; }
    public string StartupShortcutPath { get; }

    public AppPaths(string baseDir)
    {
        BaseDir = baseDir;
        AppDataDir = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.ApplicationData), "GeekMagicClaudeUsage");
        ConfigPath = Path.Combine(AppDataDir, "config.json");
        LogPath = Path.Combine(AppDataDir, "companion.log");
        ProfileDir = Path.Combine(AppDataDir, "browser-profile");
        StartupShortcutPath = Path.Combine(
            Environment.GetFolderPath(Environment.SpecialFolder.Startup),
            "GeekMagic Claude Usage.lnk");
    }
}
