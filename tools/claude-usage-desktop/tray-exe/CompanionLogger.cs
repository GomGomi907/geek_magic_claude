using System.Text;

namespace GeekMagicClaudeUsageTray;

internal sealed class CompanionLogger
{
    private readonly string _logPath;
    private readonly SemaphoreSlim _gate = new(1, 1);

    public event EventHandler<string>? LineWritten;

    public CompanionLogger(string logPath)
    {
        _logPath = logPath;
    }

    public async Task LogAsync(string message, CancellationToken cancellationToken = default)
    {
        string line = $"[{DateTimeOffset.Now:O}] {message}";
        string? directory = Path.GetDirectoryName(_logPath);
        if (!string.IsNullOrWhiteSpace(directory))
        {
            Directory.CreateDirectory(directory);
        }

        await _gate.WaitAsync(cancellationToken);
        try
        {
            await File.AppendAllTextAsync(_logPath, line + Environment.NewLine, Encoding.UTF8, cancellationToken);
        }
        finally
        {
            _gate.Release();
        }

        if (LineWritten is null)
        {
            return;
        }

        foreach (EventHandler<string> handler in LineWritten.GetInvocationList())
        {
            try
            {
                handler(this, line);
            }
            catch
            {
                // UI notification failures must not break background work.
            }
        }
    }

    public string ReadLastLine()
    {
        try
        {
            if (!File.Exists(_logPath))
            {
                return "로그가 아직 없습니다.";
            }

            return File.ReadLines(_logPath).LastOrDefault() ?? "로그가 아직 없습니다.";
        }
        catch (Exception ex)
        {
            return $"로그를 읽지 못했습니다: {ex.Message}";
        }
    }
}
