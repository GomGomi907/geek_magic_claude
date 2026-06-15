using System.Diagnostics;
using System.Runtime.InteropServices;
using System.Text.Json.Nodes;

namespace GeekMagicClaudeUsageTray;

internal sealed class ClaudeSessionCaptureService
{
    private const int SW_RESTORE = 9;
    private const int SW_MAXIMIZE = 3;
    private readonly AppPaths _paths;
    private readonly CompanionLogger _logger;
    private readonly HttpClient _httpClient;

    public ClaudeSessionCaptureService(AppPaths paths, CompanionLogger logger, HttpClient httpClient)
    {
        _paths = paths;
        _logger = logger;
        _httpClient = httpClient;
    }

    public async Task CaptureLoginAsync(CompanionConfig config, CancellationToken cancellationToken)
    {
        Directory.CreateDirectory(_paths.ProfileDir);

        string browserPath = ResolveBrowserPath(config);
        await _logger.LogAsync($"Claude 로그인 캡처용 브라우저를 실행했습니다: {browserPath}", cancellationToken);

        using Process browserProcess = StartBrowser(config, browserPath);
        await BringBrowserWindowToFrontAsync(browserProcess, cancellationToken);

        await WaitForCdpAsync(config.CdpPort, cancellationToken);
        await BringBrowserWindowToFrontAsync(browserProcess, cancellationToken);
        await _logger.LogAsync("브라우저가 열렸습니다. Claude에 로그인하시면 자동으로 세션을 저장합니다.", cancellationToken);

        string sessionKey = await WaitForSessionKeyFromCdpAsync(config.CdpPort, TimeSpan.FromMinutes(10), cancellationToken);
        if (string.IsNullOrWhiteSpace(sessionKey))
        {
            throw new InvalidOperationException("Claude sessionKey 쿠키를 찾지 못했습니다.");
        }

        await _logger.LogAsync("Claude 세션 쿠키를 확인했습니다. 로그인 완료 상태를 검증하는 중입니다.", cancellationToken);

        bool authenticated = await WaitForAuthenticatedClaudeAsync(config.CdpPort, TimeSpan.FromMinutes(2), cancellationToken);
        if (!authenticated)
        {
            throw new InvalidOperationException("Claude 로그인은 감지됐지만 인증된 사용량 API 호출이 확인되지 않았습니다. 로그인 후 잠시 더 기다리거나 로그인 캡처를 다시 실행해 주십시오.");
        }

        await _logger.LogAsync("Claude 로그인 상태를 전용 브라우저 프로필에 저장했습니다.", cancellationToken);
        await StopBrowserAsync(browserProcess, cancellationToken);
    }

    private Process StartBrowser(CompanionConfig config, string browserPath)
    {
        var startInfo = new ProcessStartInfo
        {
            FileName = browserPath,
            WorkingDirectory = Path.GetDirectoryName(browserPath) ?? _paths.BaseDir,
            UseShellExecute = false,
            CreateNoWindow = false,
            WindowStyle = ProcessWindowStyle.Normal
        };

        startInfo.ArgumentList.Add($"--remote-debugging-port={config.CdpPort}");
        startInfo.ArgumentList.Add($"--user-data-dir={_paths.ProfileDir}");
        startInfo.ArgumentList.Add("--no-first-run");
        startInfo.ArgumentList.Add("--disable-first-run-ui");
        startInfo.ArgumentList.Add("--new-window");
        startInfo.ArgumentList.Add("--start-maximized");
        startInfo.ArgumentList.Add("--window-position=120,120");
        startInfo.ArgumentList.Add("--window-size=1440,960");
        startInfo.ArgumentList.Add(ClaudeApiConstants.UsageUrl);

        return Process.Start(startInfo) ?? throw new InvalidOperationException("브라우저를 실행하지 못했습니다.");
    }

    private static async Task BringBrowserWindowToFrontAsync(Process browserProcess, CancellationToken cancellationToken)
    {
        DateTimeOffset deadline = DateTimeOffset.UtcNow.AddSeconds(10);

        try
        {
            browserProcess.WaitForInputIdle(5000);
        }
        catch
        {
            // Some browser launch paths do not expose an input-idle state.
        }

        while (DateTimeOffset.UtcNow < deadline && !cancellationToken.IsCancellationRequested)
        {
            browserProcess.Refresh();
            IntPtr handle = browserProcess.MainWindowHandle;
            if (handle != IntPtr.Zero)
            {
                ShowWindowAsync(handle, SW_RESTORE);
                ShowWindowAsync(handle, SW_MAXIMIZE);
                SetForegroundWindow(handle);
                return;
            }

            await Task.Delay(250, cancellationToken);
        }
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

    private async Task<JsonObject> WaitForCdpAsync(int port, CancellationToken cancellationToken)
    {
        DateTimeOffset deadline = DateTimeOffset.UtcNow.AddSeconds(30);
        Exception? lastError = null;

        while (DateTimeOffset.UtcNow < deadline)
        {
            try
            {
                JsonNode version = await ReadLocalJsonAsync($"http://127.0.0.1:{port}/json/version", cancellationToken);
                return version.AsObject();
            }
            catch (Exception ex)
            {
                lastError = ex;
            }

            await Task.Delay(250, cancellationToken);
        }

        throw new InvalidOperationException($"Chrome DevTools를 시작하지 못했습니다. {lastError?.Message}");
    }

    private async Task<string> WaitForSessionKeyFromCdpAsync(int port, TimeSpan timeout, CancellationToken cancellationToken)
    {
        DateTimeOffset deadline = DateTimeOffset.UtcNow.Add(timeout);
        while (DateTimeOffset.UtcNow < deadline)
        {
            string sessionKey = await ReadSessionKeyFromCdpAsync(port, cancellationToken);
            if (!string.IsNullOrWhiteSpace(sessionKey))
            {
                return sessionKey;
            }

            await Task.Delay(TimeSpan.FromSeconds(3), cancellationToken);
        }

        return string.Empty;
    }

    private async Task<bool> WaitForAuthenticatedClaudeAsync(int port, TimeSpan timeout, CancellationToken cancellationToken)
    {
        DateTimeOffset deadline = DateTimeOffset.UtcNow.Add(timeout);
        while (DateTimeOffset.UtcNow < deadline)
        {
            if (await IsClaudeSessionAuthenticatedAsync(port, cancellationToken))
            {
                return true;
            }

            await Task.Delay(TimeSpan.FromSeconds(2), cancellationToken);
        }

        return false;
    }

    private async Task<string> ReadSessionKeyFromCdpAsync(int port, CancellationToken cancellationToken)
    {
        string targetId = await FindClaudeTargetIdAsync(port, cancellationToken);
        if (string.IsNullOrWhiteSpace(targetId))
        {
            return string.Empty;
        }

        JsonObject version = await WaitForCdpAsync(port, cancellationToken);
        string websocketUrl = version["webSocketDebuggerUrl"]?.GetValue<string>()
            ?? throw new InvalidOperationException("CDP websocket URL을 찾지 못했습니다.");

        await using var cdp = new ChromeDevToolsClient();
        await cdp.ConnectAsync(websocketUrl, cancellationToken);

        JsonObject attachResult = await cdp.SendAsync(
            "Target.attachToTarget",
            new JsonObject
            {
                ["targetId"] = targetId,
                ["flatten"] = true
            },
            sessionId: null,
            cancellationToken);

        string sessionId = attachResult["sessionId"]?.GetValue<string>()
            ?? throw new InvalidOperationException("CDP 세션을 열지 못했습니다.");

        try
        {
            JsonObject cookieResult = await cdp.SendAsync(
                "Network.getCookies",
                new JsonObject
                {
                    ["urls"] = new JsonArray(ClaudeApiConstants.Host, ClaudeApiConstants.UsageUrl)
                },
                sessionId,
                cancellationToken);

            JsonArray cookies = cookieResult["cookies"]?.AsArray() ?? [];
            foreach (JsonNode? cookie in cookies)
            {
                if (cookie?["name"]?.GetValue<string>() == "sessionKey")
                {
                    return cookie["value"]?.GetValue<string>() ?? string.Empty;
                }
            }

            return string.Empty;
        }
        finally
        {
            try
            {
                await cdp.SendAsync(
                    "Target.detachFromTarget",
                    new JsonObject
                    {
                        ["sessionId"] = sessionId
                    },
                    sessionId: null,
                    cancellationToken);
            }
            catch
            {
                // Ignore detach failures during browser shutdown.
            }
        }
    }

    private async Task<bool> IsClaudeSessionAuthenticatedAsync(int port, CancellationToken cancellationToken)
    {
        string targetWebSocket = await FindClaudeTargetWebSocketAsync(port, cancellationToken);
        if (string.IsNullOrWhiteSpace(targetWebSocket))
        {
            return false;
        }

        await using var cdp = new ChromeDevToolsClient();
        await cdp.ConnectAsync(targetWebSocket, cancellationToken);
        await cdp.SendAsync("Runtime.enable", new JsonObject(), sessionId: null, cancellationToken);

        string expression = """
            (async () => {
              const response = await fetch("https://claude.ai/api/organizations", {
                method: "GET",
                credentials: "include",
                headers: {
                  "accept": "application/json, text/plain, */*"
                }
              });
              const body = await response.text();
              return {
                ok: response.ok,
                status: response.status,
                body
              };
            })()
            """;

        try
        {
            JsonObject runtimeResult = await cdp.SendAsync(
                "Runtime.evaluate",
                new JsonObject
                {
                    ["expression"] = expression,
                    ["awaitPromise"] = true,
                    ["returnByValue"] = true
                },
                sessionId: null,
                cancellationToken);

            JsonNode? exceptionDetails = runtimeResult["exceptionDetails"];
            if (exceptionDetails is not null)
            {
                return false;
            }

            JsonObject resultPayload = runtimeResult["result"]?.AsObject() ?? new JsonObject();
            JsonObject responsePayload = resultPayload["value"]?.AsObject() ?? new JsonObject();
            bool ok = responsePayload["ok"]?.GetValue<bool>() ?? false;
            int status = responsePayload["status"]?.GetValue<int>() ?? 0;

            return ok && status == 200;
        }
        catch
        {
            return false;
        }
    }

    private async Task<string> FindClaudeTargetIdAsync(int port, CancellationToken cancellationToken)
    {
        JsonArray targets = (await ReadLocalJsonAsync($"http://127.0.0.1:{port}/json/list", cancellationToken)).AsArray();
        foreach (JsonNode? target in targets)
        {
            string? type = target?["type"]?.GetValue<string>();
            string? url = target?["url"]?.GetValue<string>();
            if (type == "page" && !string.IsNullOrWhiteSpace(url) && url.StartsWith(ClaudeApiConstants.Host, StringComparison.Ordinal))
            {
                return target?["id"]?.GetValue<string>() ?? string.Empty;
            }
        }

        return string.Empty;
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

    private static async Task StopBrowserAsync(Process browserProcess, CancellationToken cancellationToken)
    {
        try
        {
            if (browserProcess.HasExited)
            {
                return;
            }

            if (browserProcess.MainWindowHandle != IntPtr.Zero)
            {
                browserProcess.CloseMainWindow();
                using var waitCts = CancellationTokenSource.CreateLinkedTokenSource(cancellationToken);
                waitCts.CancelAfter(TimeSpan.FromSeconds(10));
                try
                {
                    await browserProcess.WaitForExitAsync(waitCts.Token);
                    return;
                }
                catch (OperationCanceledException)
                {
                    // Fall back to force kill below.
                }
            }

            if (!browserProcess.HasExited)
            {
                browserProcess.Kill(true);
            }
        }
        catch
        {
            // Ignore browser shutdown failures.
        }
    }

    [DllImport("user32.dll")]
    private static extern bool ShowWindowAsync(IntPtr hWnd, int nCmdShow);

    [DllImport("user32.dll")]
    private static extern bool SetForegroundWindow(IntPtr hWnd);
}
