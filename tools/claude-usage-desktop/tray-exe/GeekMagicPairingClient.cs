using System.Net;
using System.Text;
using System.Text.Json.Nodes;

namespace GeekMagicClaudeUsageTray;

internal sealed class GeekMagicPairingClient : IDisposable
{
    private readonly HttpClient _httpClient;

    public GeekMagicPairingClient()
    {
        var handler = new HttpClientHandler
        {
            UseProxy = false,
            AutomaticDecompression = DecompressionMethods.Brotli | DecompressionMethods.Deflate | DecompressionMethods.GZip
        };

        _httpClient = new HttpClient(handler)
        {
            Timeout = TimeSpan.FromSeconds(10)
        };
    }

    public async Task<GeekMagicPairingResult> PairAsync(
        string? deviceUrl,
        string pairingCode,
        CancellationToken cancellationToken)
    {
        string normalizedDeviceUrl = NormalizeDeviceUrl(deviceUrl);
        string pairingUrl = $"{normalizedDeviceUrl}/api/v1/pairing/token";
        string normalizedPairingCode = NormalizePairingCode(pairingCode);
        if (string.IsNullOrWhiteSpace(normalizedPairingCode))
        {
            throw new InvalidOperationException("장치 화면에 표시된 인증 문자열을 입력해 주십시오.");
        }

        using var request = new HttpRequestMessage(HttpMethod.Post, pairingUrl)
        {
            Content = new StringContent(
                new JsonObject
                {
                    ["code"] = normalizedPairingCode
                }.ToJsonString(),
                Encoding.UTF8,
                "application/json")
        };

        using HttpResponseMessage response = await _httpClient.SendAsync(request, cancellationToken);
        string body = await response.Content.ReadAsStringAsync(cancellationToken);
        JsonObject? payload = TryParseJson(body);

        if (!response.IsSuccessStatusCode)
        {
            string message = payload?["message"]?.GetValue<string>() ?? body;
            if (message.Contains("pairing code is invalid", StringComparison.OrdinalIgnoreCase))
            {
                throw new InvalidOperationException("인증 문자열이 맞지 않습니다. 화면에 보이는 코드를 다시 입력해 주십시오.");
            }

            if (message.Contains("code field is required", StringComparison.OrdinalIgnoreCase))
            {
                throw new InvalidOperationException("장치 화면에 표시된 인증 문자열을 입력해 주십시오.");
            }

            throw new InvalidOperationException($"장치 페어링에 실패했습니다. HTTP {(int)response.StatusCode}: {message}");
        }

        if (!string.Equals(payload?["status"]?.GetValue<string>(), "ok", StringComparison.OrdinalIgnoreCase))
        {
            throw new InvalidOperationException(payload?["message"]?.GetValue<string>() ?? "장치 페어링에 실패했습니다.");
        }

        string pairedDeviceUrl = payload?["device_url"]?.GetValue<string>()?.Trim().TrimEnd('/')
            ?? throw new InvalidOperationException("장치 주소를 받지 못했습니다.");
        string token = payload?["api_token"]?.GetValue<string>()?.Trim()
            ?? throw new InvalidOperationException("장치 토큰을 받지 못했습니다.");

        if (string.IsNullOrWhiteSpace(token))
        {
            throw new InvalidOperationException("장치 토큰을 받지 못했습니다.");
        }

        return new GeekMagicPairingResult(pairedDeviceUrl, token);
    }

    public void Dispose()
    {
        _httpClient.Dispose();
    }

    private static string NormalizeDeviceUrl(string? deviceUrl)
    {
        if (string.IsNullOrWhiteSpace(deviceUrl))
        {
            return "http://192.168.4.1";
        }

        string normalized = deviceUrl.Trim().TrimEnd('/');
        if (!normalized.StartsWith("http://", StringComparison.OrdinalIgnoreCase) &&
            !normalized.StartsWith("https://", StringComparison.OrdinalIgnoreCase))
        {
            normalized = $"http://{normalized}";
        }

        return normalized;
    }

    private static JsonObject? TryParseJson(string body)
    {
        try
        {
            return JsonNode.Parse(body)?.AsObject();
        }
        catch
        {
            return null;
        }
    }

    private static string NormalizePairingCode(string pairingCode)
    {
        var builder = new StringBuilder(pairingCode.Length);
        foreach (char ch in pairingCode.Trim().ToUpperInvariant())
        {
            if (char.IsLetterOrDigit(ch))
            {
                builder.Append(ch);
            }
        }

        return builder.ToString();
    }
}

internal sealed record GeekMagicPairingResult(string DeviceUrl, string ApiToken);
