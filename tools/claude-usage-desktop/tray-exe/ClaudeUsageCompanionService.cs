using System.Net;
using System.Text.Json.Nodes;

namespace GeekMagicClaudeUsageTray;

internal sealed class ClaudeUsageCompanionService : IDisposable
{
    private readonly CompanionLogger _logger;
    private readonly HttpClient _httpClient;
    private readonly ClaudeSessionCaptureService _sessionCapture;
    private readonly ClaudeUsageClient _deviceClient;
    private readonly GeekMagicPairingClient _pairingClient;
    private readonly ClaudeBrowserUsageClient _browserUsageClient;
    private readonly PsmuxAutoContinueService _psmuxAutoContinue;
    private readonly SemaphoreSlim _operationGate = new(1, 1);

    private CancellationTokenSource? _loopCts;
    private Task? _loopTask;

    public ClaudeUsageCompanionService(AppPaths paths, CompanionLogger logger)
    {
        _logger = logger;

        var handler = new HttpClientHandler
        {
            AutomaticDecompression = DecompressionMethods.Brotli | DecompressionMethods.Deflate | DecompressionMethods.GZip
        };

        _httpClient = new HttpClient(handler)
        {
            Timeout = TimeSpan.FromSeconds(30)
        };

        _sessionCapture = new ClaudeSessionCaptureService(paths, logger, _httpClient);
        _deviceClient = new ClaudeUsageClient(_httpClient);
        _pairingClient = new GeekMagicPairingClient();
        _browserUsageClient = new ClaudeBrowserUsageClient(paths, logger, _httpClient);
        _psmuxAutoContinue = new PsmuxAutoContinueService(logger);
    }

    public bool IsLoopRunning => _loopTask is { IsCompleted: false };

    public async Task CaptureLoginAsync(CompanionConfig config, CancellationToken cancellationToken)
    {
        await _operationGate.WaitAsync(cancellationToken);
        try
        {
            _browserUsageClient.ResetManagedBrowser();
            await _sessionCapture.CaptureLoginAsync(config, cancellationToken);
        }
        finally
        {
            _operationGate.Release();
        }
    }

    public async Task PushOnceAsync(CompanionConfig config, CancellationToken cancellationToken)
    {
        await _operationGate.WaitAsync(cancellationToken);
        try
        {
            await PushOnceCoreAsync(config, cancellationToken);
        }
        finally
        {
            _operationGate.Release();
        }
    }

    public async Task<GeekMagicPairingResult> PairDeviceAsync(
        CompanionConfig config,
        string pairingCode,
        CancellationToken cancellationToken)
    {
        await _operationGate.WaitAsync(cancellationToken);
        try
        {
            return await _pairingClient.PairAsync(config.DeviceUrl, pairingCode, cancellationToken);
        }
        finally
        {
            _operationGate.Release();
        }
    }

    public async Task StartLoopAsync(CompanionConfig config, CancellationToken cancellationToken)
    {
        cancellationToken.ThrowIfCancellationRequested();

        if (IsLoopRunning)
        {
            await SafeLogAsync("백그라운드 동기화가 이미 실행 중입니다.", cancellationToken);
            return;
        }

        var loopConfig = config.Clone();
        _loopCts = new CancellationTokenSource();
        CancellationTokenSource linkedCts = CancellationTokenSource.CreateLinkedTokenSource(_loopCts.Token, cancellationToken);
        _loopTask = Task.Run(() => RunLoopAsync(loopConfig, linkedCts.Token), CancellationToken.None);
        await SafeLogAsync("백그라운드 동기화를 시작했습니다.", cancellationToken);
    }

    public void StopLoop()
    {
        _loopCts?.Cancel();
        _loopCts = null;
        _loopTask = null;
        _psmuxAutoContinue.CancelPending();
    }

    public async Task SendPsmuxMessageNowAsync(CompanionConfig config, CancellationToken cancellationToken)
    {
        await _operationGate.WaitAsync(cancellationToken);
        try
        {
            await _psmuxAutoContinue.SendManualAsync(config, cancellationToken);
        }
        finally
        {
            _operationGate.Release();
        }
    }

    public void Dispose()
    {
        StopLoop();
        _psmuxAutoContinue.Dispose();
        _browserUsageClient.Dispose();
        _pairingClient.Dispose();
        _httpClient.Dispose();
        _operationGate.Dispose();
    }

    private async Task RunLoopAsync(CompanionConfig config, CancellationToken cancellationToken)
    {
        try
        {
            while (!cancellationToken.IsCancellationRequested)
            {
                try
                {
                    await PushOnceAsync(config, cancellationToken);
                }
                catch (OperationCanceledException) when (cancellationToken.IsCancellationRequested)
                {
                    break;
                }
                catch (Exception ex)
                {
                    await SafeLogAsync($"백그라운드 동기화에 실패했습니다: {ex.Message}", cancellationToken);
                }

                if (cancellationToken.IsCancellationRequested)
                {
                    break;
                }

                try
                {
                    int waitMs = CompanionIntervals.NextAlignedDelayMs(config.IntervalMs, DateTimeOffset.Now);
                    DateTimeOffset nextSync = DateTimeOffset.Now.AddMilliseconds(waitMs);
                    await SafeLogAsync(
                        $"다음 동기화는 {nextSync:HH:mm:ss}에 실행합니다. ({Math.Round(waitMs / 1000.0)}초 후)",
                        cancellationToken);
                    await Task.Delay(waitMs, cancellationToken);
                }
                catch (OperationCanceledException) when (cancellationToken.IsCancellationRequested)
                {
                    break;
                }
                catch (Exception ex)
                {
                    int fallbackWaitMs = CompanionIntervals.NormalizeIntervalMs(config.IntervalMs);
                    await SafeLogAsync(
                        $"다음 동기화 예약 중 문제가 발생했습니다. 기본 주기({Math.Round(fallbackWaitMs / 1000.0)}초) 후 다시 시도합니다. {ex.Message}",
                        CancellationToken.None);
                    await Task.Delay(fallbackWaitMs, cancellationToken);
                }
            }
        }
        catch (OperationCanceledException)
        {
            // Expected during shutdown.
        }
        finally
        {
            await SafeLogAsync("백그라운드 동기화를 중지했습니다.");
        }
    }

    private async Task PushOnceCoreAsync(CompanionConfig config, CancellationToken cancellationToken)
    {
        ValidateConfig(config);

        JsonObject payload = await _browserUsageClient.CollectUsageAsync(config, cancellationToken);
        await _deviceClient.PushToGeekMagicAsync(config, payload, cancellationToken);
        await TryUpdatePsmuxAutoContinueAsync(config, payload, cancellationToken);

        await _logger.LogAsync(
            $"Claude 사용량을 전송했습니다. ({_deviceClient.CreateLogSummary(payload)})",
            cancellationToken);
    }

    private async Task TryUpdatePsmuxAutoContinueAsync(
        CompanionConfig config,
        JsonObject payload,
        CancellationToken cancellationToken)
    {
        try
        {
            await _psmuxAutoContinue.UpdateFromUsageAsync(config, payload, cancellationToken);
        }
        catch (OperationCanceledException) when (cancellationToken.IsCancellationRequested)
        {
            throw;
        }
        catch (Exception ex)
        {
            await SafeLogAsync($"psmux 자동 재개 예약에 실패했습니다: {ex.Message}", cancellationToken);
        }
    }

    private static void ValidateConfig(CompanionConfig config)
    {
        if (string.IsNullOrWhiteSpace(config.DeviceUrl))
        {
            throw new InvalidOperationException("Device URL을 입력해 주십시오.");
        }

        if (string.IsNullOrWhiteSpace(config.Token))
        {
            throw new InvalidOperationException("장치 페어링이 필요합니다. 화면의 인증 문자열로 먼저 페어링해 주십시오.");
        }
    }

    private async Task SafeLogAsync(string message, CancellationToken cancellationToken = default)
    {
        try
        {
            await _logger.LogAsync(message, cancellationToken);
        }
        catch (OperationCanceledException) when (cancellationToken.IsCancellationRequested)
        {
            throw;
        }
        catch
        {
            // Logging issues must not stop the companion loop.
        }
    }
}
