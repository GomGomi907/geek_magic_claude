using System.Diagnostics;
using System.Globalization;
using System.Text.Json;
using System.Text.Json.Nodes;
using System.Text.RegularExpressions;

namespace GeekMagicClaudeUsageTray;

internal sealed class ClaudeBrowserUsageClient : IDisposable
{
    private static readonly Regex EnglishResetCountdownRegex = new(
        @"(?:(?<days>\d+)\s*d(?:ays?)?\s*)?(?:(?<hours>\d+)\s*h(?:ours?)?\s*)?(?:(?<minutes>\d+)\s*m(?:in(?:utes?)?)?\s*)?(?:(?<seconds>\d+)\s*s(?:ec(?:onds?)?)?\s*)?left\b",
        RegexOptions.IgnoreCase | RegexOptions.CultureInvariant | RegexOptions.Compiled);
    private static readonly Regex KoreanResetCountdownRegex = new(
        @"(?:(?<days>\d+)\s*일\s*)?(?:(?<hours>\d+)\s*시간\s*)?(?:(?<minutes>\d+)\s*분\s*)?(?:(?<seconds>\d+)\s*초\s*)?후\s*재설정",
        RegexOptions.CultureInvariant | RegexOptions.Compiled);

    private readonly AppPaths _paths;
    private readonly CompanionLogger _logger;
    private readonly HttpClient _httpClient;
    private Process? _managedBrowserProcess;

    public ClaudeBrowserUsageClient(AppPaths paths, CompanionLogger logger, HttpClient httpClient)
    {
        _paths = paths;
        _logger = logger;
        _httpClient = httpClient;
    }

    public async Task<JsonObject> CollectUsageAsync(CompanionConfig config, CancellationToken cancellationToken)
    {
        try
        {
            return await CollectUsageCoreAsync(config, cancellationToken);
        }
        catch (Exception ex) when (!cancellationToken.IsCancellationRequested && _managedBrowserProcess is { HasExited: false })
        {
            await _logger.LogAsync($"브라우저 세션을 재시작한 뒤 사용량 조회를 다시 시도합니다: {ex.Message}", cancellationToken);
            StopManagedBrowser();
            return await CollectUsageCoreAsync(config, cancellationToken);
        }
    }

    public void Dispose()
    {
        StopManagedBrowser();
    }

    public void ResetManagedBrowser()
    {
        StopManagedBrowser();
    }

    private async Task<JsonNode> ReadClaudeJsonAsync(CompanionConfig config, string apiPath, CancellationToken cancellationToken)
    {
        ChromeDevToolsClient cdp = await ConnectToClaudePageAsync(config, cancellationToken);
        try
        {
            string url = $"{ClaudeApiConstants.Host}{apiPath}";
            string urlLiteral = JsonSerializer.Serialize(url);
            string expression = $$"""
                (async () => {
                  const response = await fetch({{urlLiteral}}, {
                    method: "GET",
                    credentials: "include",
                    headers: {
                      "accept": "application/json, text/plain, */*"
                    }
                  });
                  const body = await response.text();
                  let json = null;
                  try {
                    json = JSON.parse(body);
                  } catch {
                  }
                  return {
                    ok: response.ok,
                    status: response.status,
                    body,
                    json
                  };
                })()
                """;

            JsonObject runtimeResult = await EvaluateInPageContextAsync(cdp, expression, cancellationToken);
            JsonNode? exceptionDetails = runtimeResult["exceptionDetails"];
            if (exceptionDetails is not null)
            {
                throw new InvalidOperationException($"브라우저 컨텍스트 평가에 실패했습니다: {exceptionDetails.ToJsonString()}");
            }

            JsonObject resultPayload = runtimeResult["result"]?.AsObject()
                ?? throw new InvalidOperationException("브라우저 응답 결과를 찾지 못했습니다.");
            JsonObject responsePayload = resultPayload["value"]?.AsObject()
                ?? throw new InvalidOperationException("브라우저 응답 payload를 읽지 못했습니다.");

            bool ok = responsePayload["ok"]?.GetValue<bool>() ?? false;
            int status = responsePayload["status"]?.GetValue<int>() ?? 0;
            string body = responsePayload["body"]?.GetValue<string>() ?? string.Empty;
            JsonNode? json = responsePayload["json"];

            if (!ok)
            {
                throw new InvalidOperationException($"{apiPath} 호출에 실패했습니다. HTTP {status}: {body[..Math.Min(240, body.Length)]}");
            }

            return json?.DeepClone() ?? throw new InvalidOperationException($"{apiPath} 응답을 JSON으로 해석하지 못했습니다.");
        }
        finally
        {
            await cdp.DisposeAsync();
        }
    }

    private async Task<ChromeDevToolsClient> ConnectToClaudePageAsync(CompanionConfig config, CancellationToken cancellationToken)
    {
        string websocketUrl = await EnsureClaudeTargetAsync(config, cancellationToken);

        var cdp = new ChromeDevToolsClient();
        await cdp.ConnectAsync(websocketUrl, cancellationToken);
        await cdp.SendAsync("Runtime.enable", new JsonObject(), sessionId: null, cancellationToken);

        return cdp;
    }

    private async Task<string> EnsureClaudeTargetAsync(CompanionConfig config, CancellationToken cancellationToken)
    {
        try
        {
            string existingTarget = await FindClaudeTargetWebSocketAsync(config.CdpPort, cancellationToken);
            if (!string.IsNullOrWhiteSpace(existingTarget))
            {
                return existingTarget;
            }
        }
        catch
        {
            // Start the managed browser below.
        }

        StartManagedBrowser(config);
        await _logger.LogAsync("Claude 사용량 동기화를 위해 전용 브라우저 컨텍스트를 시작했습니다.", cancellationToken);

        DateTimeOffset deadline = DateTimeOffset.UtcNow.AddSeconds(30);
        while (DateTimeOffset.UtcNow < deadline)
        {
            string targetWebSocket = await FindClaudeTargetWebSocketAsync(config.CdpPort, cancellationToken);
            if (!string.IsNullOrWhiteSpace(targetWebSocket))
            {
                return targetWebSocket;
            }

            await Task.Delay(250, cancellationToken);
        }

        throw new InvalidOperationException("Claude 페이지가 열릴 때까지 기다렸지만 CDP 대상이 준비되지 않았습니다.");
    }

    private void StartManagedBrowser(CompanionConfig config)
    {
        if (_managedBrowserProcess is { HasExited: false })
        {
            return;
        }

        Directory.CreateDirectory(_paths.ProfileDir);
        string browserPath = ResolveBrowserPath(config);

        var startInfo = new ProcessStartInfo
        {
            FileName = browserPath,
            WorkingDirectory = Path.GetDirectoryName(browserPath) ?? _paths.BaseDir,
            UseShellExecute = false,
            CreateNoWindow = false,
            WindowStyle = ProcessWindowStyle.Hidden
        };

        startInfo.ArgumentList.Add($"--remote-debugging-port={config.CdpPort}");
        startInfo.ArgumentList.Add($"--user-data-dir={_paths.ProfileDir}");
        startInfo.ArgumentList.Add("--no-first-run");
        startInfo.ArgumentList.Add("--disable-first-run-ui");
        startInfo.ArgumentList.Add("--window-position=-32000,-32000");
        startInfo.ArgumentList.Add("--window-size=1280,800");
        startInfo.ArgumentList.Add(ClaudeApiConstants.UsageUrl);

        _managedBrowserProcess = Process.Start(startInfo)
            ?? throw new InvalidOperationException("Claude 동기화용 브라우저를 실행하지 못했습니다.");
    }

    private async Task<string> FindClaudeTargetWebSocketAsync(int port, CancellationToken cancellationToken)
    {
        JsonArray targets = (await ReadLocalJsonAsync($"http://127.0.0.1:{port}/json/list", cancellationToken)).AsArray();
        foreach (JsonNode? target in targets)
        {
            string? type = target?["type"]?.GetValue<string>();
            string? url = target?["url"]?.GetValue<string>();
            if (type == "page" && !string.IsNullOrWhiteSpace(url) && url.StartsWith(ClaudeApiConstants.Host, StringComparison.Ordinal))
            {
                return target?["webSocketDebuggerUrl"]?.GetValue<string>() ?? string.Empty;
            }
        }

        return string.Empty;
    }

    private async Task<JsonNode> ReadLocalJsonAsync(string url, CancellationToken cancellationToken)
    {
        using HttpResponseMessage response = await _httpClient.GetAsync(url, cancellationToken);
        string body = await response.Content.ReadAsStringAsync(cancellationToken);
        if (!response.IsSuccessStatusCode)
        {
            throw new InvalidOperationException($"{url} 호출에 실패했습니다. HTTP {(int)response.StatusCode}");
        }

        return JsonNode.Parse(body) ?? throw new InvalidOperationException($"{url} 응답을 해석하지 못했습니다.");
    }

    private static string ResolveBrowserPath(CompanionConfig config)
    {
        string[] candidates =
        [
            config.BrowserPath,
            Environment.GetEnvironmentVariable("GEEKMAGIC_BROWSER") ?? string.Empty,
            @"C:\Program Files\Google\Chrome\Application\chrome.exe",
            @"C:\Program Files (x86)\Google\Chrome\Application\chrome.exe",
            @"C:\Program Files\Microsoft\Edge\Application\msedge.exe",
            @"C:\Program Files (x86)\Microsoft\Edge\Application\msedge.exe"
        ];

        foreach (string candidate in candidates)
        {
            if (!string.IsNullOrWhiteSpace(candidate) && File.Exists(candidate))
            {
                return candidate;
            }
        }

        throw new FileNotFoundException("Chrome 또는 Edge를 찾지 못했습니다. BrowserPath를 설정해 주십시오.");
    }

    private static async Task<JsonObject> EvaluateInPageContextAsync(
        ChromeDevToolsClient cdp,
        string expression,
        CancellationToken cancellationToken)
    {
        DateTimeOffset deadline = DateTimeOffset.UtcNow.AddSeconds(15);
        while (true)
        {
            try
            {
                return await cdp.SendAsync(
                    "Runtime.evaluate",
                    new JsonObject
                    {
                        ["expression"] = expression,
                        ["awaitPromise"] = true,
                        ["returnByValue"] = true
                    },
                    sessionId: null,
                    cancellationToken);
            }
            catch (InvalidOperationException ex)
                when (ex.Message.Contains("Cannot find default execution context", StringComparison.Ordinal) &&
                      DateTimeOffset.UtcNow < deadline)
            {
                await Task.Delay(250, cancellationToken);
            }
        }
    }

    private async Task<JsonObject> CollectUsageCoreAsync(CompanionConfig config, CancellationToken cancellationToken)
    {
        JsonArray organizations = (await ReadClaudeJsonAsync(config, "/api/organizations", cancellationToken)).AsArray();
        string orgUuid = organizations
            .Select(node => node?["uuid"]?.GetValue<string>())
            .FirstOrDefault(value => !string.IsNullOrWhiteSpace(value))
            ?? throw new InvalidOperationException("Claude organization을 찾지 못했습니다. 로그인 캡처를 다시 실행해 주십시오.");

        JsonObject usage = (await ReadClaudeJsonAsync(config, $"/api/organizations/{orgUuid}/usage", cancellationToken)).AsObject();
        uint? parsedFiveHourResetEpoch = null;
        try
        {
            parsedFiveHourResetEpoch = await TryReadFiveHourResetEpochFromUsagePageAsync(config, cancellationToken);
        }
        catch
        {
            // Ignore usage page parsing failures and keep API-provided resets_at.
        }

        JsonObject extra;
        try
        {
            extra = (await ReadClaudeJsonAsync(config, $"/api/organizations/{orgUuid}/overage_spend_limit", cancellationToken)).AsObject();
        }
        catch (Exception ex)
        {
            extra = new JsonObject
            {
                ["is_enabled"] = false,
                ["error"] = ex.Message
            };
        }

        var payload = new JsonObject
        {
            ["source"] = "claude.ai-browser-context-native",
            ["org_uuid"] = orgUuid,
            ["fetched_at_epoch"] = DateTimeOffset.UtcNow.ToUnixTimeSeconds(),
            ["timezone_offset_minutes"] = (int)TimeZoneInfo.Local.GetUtcOffset(DateTimeOffset.Now).TotalMinutes,
            ["extra_enabled"] = ReadBool(extra["is_enabled"], false),
            ["extra_used_cents"] = ReadUInt32(extra["used_credits"], 0U),
            ["extra_limit_cents"] = ReadUInt32(extra["monthly_credit_limit"], 0U)
        };

        AddCompactLimit(payload, "five_hour", usage["five_hour"], parsedFiveHourResetEpoch);
        AddCompactLimit(payload, "seven_day", usage["seven_day"]);
        AddCompactLimit(payload, "seven_day_opus", usage["seven_day_opus"]);
        AddCompactLimit(payload, "seven_day_sonnet", usage["seven_day_sonnet"]);

        return payload;
    }

    private async Task<uint?> TryReadFiveHourResetEpochFromUsagePageAsync(CompanionConfig config, CancellationToken cancellationToken)
    {
        ChromeDevToolsClient cdp = await ConnectToClaudePageAsync(config, cancellationToken);
        try
        {
            string expression = """
                (() => {
                  const nodes = Array.from(document.querySelectorAll(".font-base.text-text-400.whitespace-nowrap"));
                  const texts = [];
                  for (const node of nodes) {
                    const text = (node.textContent || "").replace(/\s+/g, " ").trim();
                    if (!text) {
                      continue;
                    }
                    if ((/left/i.test(text) || /후\s*재설정/.test(text)) && /\d/.test(text)) {
                      texts.push(text);
                    }
                  }
                  return { texts };
                })()
                """;

            JsonObject runtimeResult = await EvaluateInPageContextAsync(cdp, expression, cancellationToken);
            if (runtimeResult["exceptionDetails"] is not null)
            {
                return null;
            }

            JsonArray? texts = runtimeResult["result"]?["value"]?["texts"]?.AsArray();
            uint? bestRemainingSeconds = null;
            if (texts is not null)
            {
                foreach (JsonNode? node in texts)
                {
                    string text = node?.GetValue<string>() ?? string.Empty;
                    if (!TryParseResetCountdownToSeconds(text, out uint candidateSeconds))
                    {
                        continue;
                    }

                    if (!bestRemainingSeconds.HasValue || candidateSeconds < bestRemainingSeconds.Value)
                    {
                        bestRemainingSeconds = candidateSeconds;
                    }
                }
            }

            if (!bestRemainingSeconds.HasValue)
            {
                return null;
            }

            long epoch = DateTimeOffset.UtcNow.ToUnixTimeSeconds() + bestRemainingSeconds.Value;
            if (epoch <= 0)
            {
                return null;
            }

            return (uint)Math.Min(epoch, uint.MaxValue);
        }
        finally
        {
            await cdp.DisposeAsync();
        }
    }

    private static bool TryParseResetCountdownToSeconds(string text, out uint seconds)
    {
        seconds = 0U;
        if (string.IsNullOrWhiteSpace(text))
        {
            return false;
        }

        Match match = EnglishResetCountdownRegex.Match(text);
        if (!match.Success)
        {
            match = KoreanResetCountdownRegex.Match(text);
        }

        if (!match.Success)
        {
            return false;
        }

        long days = ReadGroupNumber(match, "days");
        long hours = ReadGroupNumber(match, "hours");
        long minutes = ReadGroupNumber(match, "minutes");
        long secondsPart = ReadGroupNumber(match, "seconds");
        long totalSeconds = (days * 86400L) + (hours * 3600L) + (minutes * 60L) + secondsPart;
        if (totalSeconds <= 0L)
        {
            return false;
        }

        if (totalSeconds > uint.MaxValue)
        {
            totalSeconds = uint.MaxValue;
        }

        seconds = (uint)totalSeconds;
        return true;
    }

    private static long ReadGroupNumber(Match match, string groupName)
    {
        if (!match.Groups[groupName].Success)
        {
            return 0L;
        }

        return long.TryParse(match.Groups[groupName].Value, NumberStyles.Integer, CultureInfo.InvariantCulture, out long value)
            ? value
            : 0L;
    }

    private static void AddCompactLimit(JsonObject payload, string key, JsonNode? rawLimit, uint? overrideResetEpoch = null)
    {
        if (payload is null || string.IsNullOrWhiteSpace(key) || rawLimit is not JsonObject rawObject)
        {
            return;
        }

        var compact = new JsonObject
        {
            ["utilization"] = ReadDouble(rawObject["utilization"], 0.0)
        };

        if (TryReadEpochNode(rawObject["resets_at"], out JsonNode? epochNode))
        {
            compact["resets_at"] = epochNode;
        }
        else if (overrideResetEpoch.HasValue && overrideResetEpoch.Value > 0U)
        {
            compact["resets_at"] = overrideResetEpoch.Value;
        }

        payload[key] = compact;
    }

    private static bool TryReadEpochNode(JsonNode? node, out JsonNode? epochNode)
    {
        epochNode = null;
        if (node is null)
        {
            return false;
        }

        if (TryReadUInt32(node, out uint epoch) && epoch > 0U)
        {
            epochNode = epoch;
            return true;
        }

        if (TryReadScalarString(node, out string text) &&
            TryParseEpochText(text, out uint parsedEpoch) &&
            parsedEpoch > 0U)
        {
            epochNode = parsedEpoch;
            return true;
        }

        if (!string.IsNullOrWhiteSpace(text))
        {
            epochNode = text;
            return true;
        }

        return false;
    }

    private static bool TryParseEpochText(string text, out uint value)
    {
        value = 0U;
        if (string.IsNullOrWhiteSpace(text))
        {
            return false;
        }

        if (uint.TryParse(text, NumberStyles.Any, CultureInfo.InvariantCulture, out value))
        {
            return value > 0U;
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
            long epoch = parsed.ToUnixTimeSeconds();
            if (epoch > 0L && epoch <= uint.MaxValue)
            {
                value = (uint)epoch;
                return true;
            }
        }

        return false;
    }

    private static bool TryReadString(JsonNode? node, out string value)
    {
        value = string.Empty;
        if (node is JsonValue jsonValue && jsonValue.TryGetValue<string>(out string? text) && !string.IsNullOrWhiteSpace(text))
        {
            value = text;
            return true;
        }

        return false;
    }

    private static bool TryReadScalarString(JsonNode? node, out string value)
    {
        if (TryReadString(node, out value))
        {
            return true;
        }

        if (node is JsonValue jsonValue && jsonValue.TryGetValue<JsonElement>(out JsonElement element))
        {
            value = element.ValueKind switch
            {
                JsonValueKind.String => element.GetString() ?? string.Empty,
                JsonValueKind.Number => element.GetRawText(),
                _ => element.ToString()
            };
            return !string.IsNullOrWhiteSpace(value);
        }

        value = node?.ToJsonString().Trim('"') ?? string.Empty;
        return !string.IsNullOrWhiteSpace(value) && value != "null";
    }

    private static bool TryReadUInt32(JsonNode? node, out uint value)
    {
        value = 0U;
        if (node is not JsonValue jsonValue)
        {
            return false;
        }

        if (jsonValue.TryGetValue<uint>(out value))
        {
            return true;
        }

        if (jsonValue.TryGetValue<int>(out int intValue) && intValue >= 0)
        {
            value = (uint)intValue;
            return true;
        }

        if (jsonValue.TryGetValue<long>(out long longValue) && longValue >= 0 && longValue <= uint.MaxValue)
        {
            value = (uint)longValue;
            return true;
        }

        if (jsonValue.TryGetValue<double>(out double doubleValue) &&
            doubleValue >= 0.0 &&
            doubleValue <= uint.MaxValue)
        {
            value = (uint)Math.Round(doubleValue);
            return true;
        }

        if (jsonValue.TryGetValue<string>(out string? text) &&
            uint.TryParse(text, NumberStyles.Any, CultureInfo.InvariantCulture, out value))
        {
            return true;
        }

        return false;
    }

    private static double ReadDouble(JsonNode? node, double fallback)
    {
        if (node is not JsonValue jsonValue)
        {
            return fallback;
        }

        if (jsonValue.TryGetValue<double>(out double doubleValue))
        {
            return doubleValue;
        }

        if (jsonValue.TryGetValue<float>(out float floatValue))
        {
            return floatValue;
        }

        if (jsonValue.TryGetValue<int>(out int intValue))
        {
            return intValue;
        }

        if (jsonValue.TryGetValue<long>(out long longValue))
        {
            return longValue;
        }

        if (jsonValue.TryGetValue<string>(out string? text) &&
            double.TryParse(text, NumberStyles.Any, CultureInfo.InvariantCulture, out double parsed))
        {
            return parsed;
        }

        return fallback;
    }

    private static bool ReadBool(JsonNode? node, bool fallback)
    {
        if (node is not JsonValue jsonValue)
        {
            return fallback;
        }

        if (jsonValue.TryGetValue<bool>(out bool boolValue))
        {
            return boolValue;
        }

        if (jsonValue.TryGetValue<string>(out string? text) &&
            bool.TryParse(text, out bool parsed))
        {
            return parsed;
        }

        return fallback;
    }

    private static uint ReadUInt32(JsonNode? node, uint fallback)
    {
        return TryReadUInt32(node, out uint value) ? value : fallback;
    }

    private void StopManagedBrowser()
    {
        try
        {
            if (_managedBrowserProcess is { HasExited: false })
            {
                _managedBrowserProcess.Kill(true);
            }
        }
        catch
        {
            // Ignore shutdown failures.
        }
        finally
        {
            _managedBrowserProcess?.Dispose();
            _managedBrowserProcess = null;
        }
    }
}
