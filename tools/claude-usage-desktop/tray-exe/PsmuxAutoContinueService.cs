using System.ComponentModel;
using System.Diagnostics;
using System.Globalization;
using System.Text.Json;
using System.Text.Json.Nodes;

namespace GeekMagicClaudeUsageTray;

internal sealed class PsmuxAutoContinueService : IDisposable
{
    private static readonly (string Key, string Label)[] UsageLimits =
    [
        ("five_hour", "SESSION"),
        ("seven_day", "7D"),
        ("seven_day_opus", "7D OPUS"),
        ("seven_day_sonnet", "7D SONNET")
    ];

    private readonly CompanionLogger _logger;
    private readonly object _gate = new();

    private CancellationTokenSource? _scheduledCts;
    private string _scheduledSignature = "";
    private string _lastFiredSignature = "";

    public PsmuxAutoContinueService(CompanionLogger logger)
    {
        _logger = logger;
    }

    public async Task UpdateFromUsageAsync(CompanionConfig config, JsonObject payload, CancellationToken cancellationToken)
    {
        if (!config.PsmuxAutoContinueEnabled)
        {
            CancelPending();
            return;
        }

        string[] targets = ParseTargets(config.PsmuxTargets).Distinct(StringComparer.OrdinalIgnoreCase).ToArray();
        if (targets.Length == 0)
        {
            CancelPending();
            return;
        }

        UsageResetCandidate? candidate = FindEarliestFullUsageReset(payload);
        if (candidate is null)
        {
            CancelPending();
            ResetLastFiredSignature();
            return;
        }

        string message = NormalizeMessage(config.PsmuxMessage);
        long resetEpoch = Math.Max(candidate.ResetEpoch, DateTimeOffset.UtcNow.ToUnixTimeSeconds());
        string signature = BuildSignature(resetEpoch, targets, message);

        lock (_gate)
        {
            if (signature == _scheduledSignature || signature == _lastFiredSignature)
            {
                return;
            }
        }

        CancellationTokenSource nextCts = new();
        CancellationTokenSource? previousCts;
        lock (_gate)
        {
            previousCts = _scheduledCts;
            _scheduledCts = nextCts;
            _scheduledSignature = signature;
        }

        previousCts?.Cancel();
        DateTimeOffset resetTime = DateTimeOffset.FromUnixTimeSeconds(resetEpoch).ToLocalTime();
        await _logger.LogAsync(
            $"Claude {candidate.Label} 사용량 100% 감지. {resetTime:yyyy-MM-dd HH:mm:ss}에 psmux pane {targets.Length}개로 자동 재개 메시지를 보냅니다.",
            cancellationToken);

        _ = Task.Run(
            () => WaitThenSendAsync(resetEpoch, targets, message, signature, nextCts),
            CancellationToken.None);
    }

    public async Task SendManualAsync(CompanionConfig config, CancellationToken cancellationToken)
    {
        string[] targets = ParseTargets(config.PsmuxTargets).Distinct(StringComparer.OrdinalIgnoreCase).ToArray();
        if (targets.Length == 0)
        {
            throw new InvalidOperationException("psmux panes를 입력해 주십시오.");
        }

        string message = NormalizeMessage(config.PsmuxMessage);
        await SendToTargetsAsync(targets, message, cancellationToken);
        await _logger.LogAsync($"psmux 수동 재개 메시지를 보냈습니다. targets={string.Join(", ", targets)}", cancellationToken);
    }

    public void CancelPending()
    {
        CancellationTokenSource? previousCts;
        lock (_gate)
        {
            previousCts = _scheduledCts;
            _scheduledCts = null;
            _scheduledSignature = "";
        }

        previousCts?.Cancel();
    }

    public void Dispose()
    {
        CancelPending();
    }

    private async Task WaitThenSendAsync(
        long resetEpoch,
        IReadOnlyList<string> targets,
        string message,
        string signature,
        CancellationTokenSource cancellationTokenSource)
    {
        CancellationToken cancellationToken = cancellationTokenSource.Token;
        try
        {
            TimeSpan delay = DateTimeOffset.FromUnixTimeSeconds(resetEpoch) - DateTimeOffset.UtcNow;
            if (delay > TimeSpan.Zero)
            {
                await Task.Delay(delay, cancellationToken);
            }

            await SendToTargetsAsync(targets, message, cancellationToken);
            MarkFired(signature);
            await _logger.LogAsync($"psmux 자동 재개 메시지를 보냈습니다. targets={string.Join(", ", targets)}");
        }
        catch (OperationCanceledException) when (cancellationToken.IsCancellationRequested)
        {
            // Expected when usage drops below 100%, settings change, sync stops, or the app exits.
        }
        catch (Exception ex)
        {
            MarkFired(signature);
            await _logger.LogAsync($"psmux 자동 재개 메시지 전송에 실패했습니다: {ex.Message}");
        }
        finally
        {
            ClearScheduleIfCurrent(signature);
            cancellationTokenSource.Dispose();
        }
    }

    private async Task SendToTargetsAsync(IReadOnlyList<string> targets, string message, CancellationToken cancellationToken)
    {
        List<string> failures = [];
        foreach (string target in targets)
        {
            try
            {
                await RunPsmuxAsync(["send-keys", "-t", target, "Enter"], cancellationToken);
                await RunPsmuxAsync(["send-keys", "-t", target, "-l", message], cancellationToken);
                await RunPsmuxAsync(["send-keys", "-t", target, "Enter"], cancellationToken);
            }
            catch (Exception ex) when (ex is not OperationCanceledException)
            {
                failures.Add($"{target}: {ex.Message}");
            }
        }

        if (failures.Count > 0)
        {
            throw new InvalidOperationException(string.Join("; ", failures));
        }
    }

    private static async Task RunPsmuxAsync(IReadOnlyList<string> arguments, CancellationToken cancellationToken)
    {
        using var process = new Process
        {
            StartInfo =
            {
                FileName = "psmux",
                UseShellExecute = false,
                RedirectStandardOutput = true,
                RedirectStandardError = true,
                CreateNoWindow = true
            }
        };

        foreach (string argument in arguments)
        {
            process.StartInfo.ArgumentList.Add(argument);
        }

        try
        {
            if (!process.Start())
            {
                throw new InvalidOperationException("psmux 프로세스를 시작하지 못했습니다.");
            }
        }
        catch (Win32Exception ex)
        {
            throw new InvalidOperationException("psmux 명령을 찾지 못했습니다. psmux가 PATH에 있는지 확인해 주십시오.", ex);
        }

        Task<string> stdoutTask = process.StandardOutput.ReadToEndAsync(cancellationToken);
        Task<string> stderrTask = process.StandardError.ReadToEndAsync(cancellationToken);

        await process.WaitForExitAsync(cancellationToken);
        string stdout = await stdoutTask;
        string stderr = await stderrTask;

        if (process.ExitCode != 0)
        {
            string output = string.Join(" ", new[] { stderr.Trim(), stdout.Trim() }.Where(value => value.Length > 0));
            throw new InvalidOperationException(
                output.Length == 0
                    ? $"psmux가 종료 코드 {process.ExitCode}로 실패했습니다."
                    : $"psmux가 종료 코드 {process.ExitCode}로 실패했습니다. {output}");
        }
    }

    private static UsageResetCandidate? FindEarliestFullUsageReset(JsonObject payload)
    {
        UsageResetCandidate? best = null;
        foreach ((string key, string label) in UsageLimits)
        {
            if (!TryReadFullUsageReset(payload[key], label, out UsageResetCandidate? candidate))
            {
                continue;
            }

            UsageResetCandidate confirmedCandidate = candidate!;
            if (best is null || confirmedCandidate.ResetEpoch < best.ResetEpoch)
            {
                best = confirmedCandidate;
            }
        }

        return best;
    }

    private static bool TryReadFullUsageReset(JsonNode? node, string label, out UsageResetCandidate? candidate)
    {
        candidate = null;
        if (node is not JsonObject limit)
        {
            return false;
        }

        if (!ReadOptionalBoolean(limit["present"], defaultValue: true))
        {
            return false;
        }

        if (!TryReadDouble(limit["utilization"], out double utilization) || utilization < 100.0)
        {
            return false;
        }

        if (!TryReadEpoch(limit["resets_at"], out long resetEpoch) || resetEpoch <= 0L)
        {
            return false;
        }

        candidate = new UsageResetCandidate(label, resetEpoch);
        return true;
    }

    private static bool TryReadDouble(JsonNode? node, out double value)
    {
        value = 0.0;
        if (node is null)
        {
            return false;
        }

        try
        {
            value = node.GetValue<double>();
            return true;
        }
        catch
        {
            try
            {
                string? text = node.GetValue<string?>();
                return double.TryParse(text, NumberStyles.Float, CultureInfo.InvariantCulture, out value);
            }
            catch
            {
                return false;
            }
        }
    }

    private static bool TryReadEpoch(JsonNode? node, out long epoch)
    {
        epoch = 0L;
        if (node is null)
        {
            return false;
        }

        try
        {
            epoch = node.GetValue<long>();
            return true;
        }
        catch
        {
            try
            {
                double numeric = node.GetValue<double>();
                if (numeric > 0)
                {
                    epoch = Convert.ToInt64(Math.Floor(numeric));
                    return true;
                }
            }
            catch
            {
                // Fall through to string parsing.
            }
        }

        try
        {
            if (TryReadEpochText(ReadScalarText(node), out epoch))
            {
                return true;
            }
        }
        catch
        {
            // Unsupported JSON value type.
        }

        return false;
    }

    private static bool TryReadEpochText(string? text, out long epoch)
    {
        epoch = 0L;
        if (string.IsNullOrWhiteSpace(text))
        {
            return false;
        }

        if (long.TryParse(text, NumberStyles.Integer, CultureInfo.InvariantCulture, out epoch))
        {
            return true;
        }

        if (DateTimeOffset.TryParse(
                text,
                CultureInfo.InvariantCulture,
                DateTimeStyles.RoundtripKind | DateTimeStyles.AllowWhiteSpaces,
                out DateTimeOffset parsed) ||
            DateTimeOffset.TryParse(
                text,
                CultureInfo.InvariantCulture,
                DateTimeStyles.AssumeUniversal | DateTimeStyles.AllowWhiteSpaces,
                out parsed) ||
            DateTimeOffset.TryParse(
                text,
                CultureInfo.CurrentCulture,
                DateTimeStyles.AssumeLocal | DateTimeStyles.AllowWhiteSpaces,
                out parsed))
        {
            epoch = parsed.ToUnixTimeSeconds();
            return true;
        }

        return false;
    }

    private static string? ReadScalarText(JsonNode node)
    {
        if (node is not JsonValue jsonValue)
        {
            return node.ToJsonString().Trim('"');
        }

        if (jsonValue.TryGetValue<string>(out string? text))
        {
            return text;
        }

        if (jsonValue.TryGetValue<JsonElement>(out JsonElement element))
        {
            return element.ValueKind switch
            {
                JsonValueKind.String => element.GetString(),
                JsonValueKind.Number => element.GetRawText(),
                _ => element.ToString()
            };
        }

        return node.ToJsonString().Trim('"');
    }

    private static bool ReadOptionalBoolean(JsonNode? node, bool defaultValue)
    {
        if (node is null)
        {
            return defaultValue;
        }

        try
        {
            return node.GetValue<bool>();
        }
        catch
        {
            try
            {
                string? text = node.GetValue<string?>();
                return string.IsNullOrWhiteSpace(text) ? defaultValue : bool.Parse(text);
            }
            catch
            {
                return defaultValue;
            }
        }
    }

    private static IEnumerable<string> ParseTargets(string? rawTargets)
    {
        if (string.IsNullOrWhiteSpace(rawTargets))
        {
            yield break;
        }

        char[] separators = ['\r', '\n', '\t', ' ', ',', ';'];
        foreach (string target in rawTargets.Split(separators, StringSplitOptions.RemoveEmptyEntries | StringSplitOptions.TrimEntries))
        {
            yield return target;
        }
    }

    private static string NormalizeMessage(string? message)
    {
        return string.IsNullOrWhiteSpace(message) ? "이어서 해" : message.Trim();
    }

    private static string BuildSignature(long resetEpoch, IEnumerable<string> targets, string message)
    {
        return $"{resetEpoch}|{string.Join(",", targets)}|{message}";
    }

    private void ResetLastFiredSignature()
    {
        lock (_gate)
        {
            _lastFiredSignature = "";
        }
    }

    private void MarkFired(string signature)
    {
        lock (_gate)
        {
            _lastFiredSignature = signature;
        }
    }

    private void ClearScheduleIfCurrent(string signature)
    {
        CancellationTokenSource? completedCts = null;
        lock (_gate)
        {
            if (_scheduledSignature != signature)
            {
                return;
            }

            completedCts = _scheduledCts;
            _scheduledCts = null;
            _scheduledSignature = "";
        }

        completedCts?.Dispose();
    }

    private sealed record UsageResetCandidate(string Label, long ResetEpoch);
}
