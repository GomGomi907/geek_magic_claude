using System.Net.Http.Headers;
using System.Text;
using System.Globalization;
using System.Text.Json;
using System.Text.Json.Nodes;

namespace GeekMagicClaudeUsageTray;

internal sealed class ClaudeUsageClient
{
    private readonly HttpClient _httpClient;

    public ClaudeUsageClient(HttpClient httpClient)
    {
        _httpClient = httpClient;
    }

    public async Task PushToGeekMagicAsync(CompanionConfig config, JsonObject payload, CancellationToken cancellationToken)
    {
        string payloadJson = payload.ToJsonString();
        int payloadBytes = Encoding.UTF8.GetByteCount(payloadJson);

        using var request = new HttpRequestMessage(HttpMethod.Post, $"{config.DeviceUrl.TrimEnd('/')}/api/v1/claude/usage");
        request.Headers.Authorization = new AuthenticationHeaderValue("Bearer", config.Token);
        request.Content = new StringContent(payloadJson, Encoding.UTF8, "application/json");

        using HttpResponseMessage response = await _httpClient.SendAsync(request, cancellationToken);
        string body = await response.Content.ReadAsStringAsync(cancellationToken);
        if (!response.IsSuccessStatusCode)
        {
            throw new InvalidOperationException(
                $"GeekMagic 전송에 실패했습니다. HTTP {(int)response.StatusCode} (payload={payloadBytes}B): {body[..Math.Min(240, body.Length)]}");
        }
    }

    public string CreateLogSummary(JsonObject payload)
    {
        return string.Join(", ", new[]
        {
            FormatLimit("SESSION", payload["five_hour"], includeWhenMissing: true),
            FormatLimit("7D", payload["seven_day"], includeWhenMissing: true),
            FormatLimit("OPUS", payload["seven_day_opus"]),
            FormatLimit("SONNET", payload["seven_day_sonnet"])
        }.Where(summary => !string.IsNullOrWhiteSpace(summary)));
    }

    private static string FormatLimit(string label, JsonNode? limitNode, bool includeWhenMissing = false)
    {
        if (limitNode is not JsonObject limit)
        {
            return includeWhenMissing ? $"{label}=n/a" : "";
        }

        string percent = TryReadDouble(limit["utilization"], out double utilization)
            ? $"{Math.Round(utilization)}%"
            : "n/a";

        return TryReadEpoch(limit["resets_at"], out long resetEpoch)
            ? $"{label}={percent} (리셋까지 {FormatRemaining(resetEpoch)})"
            : $"{label}={percent}";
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
            return epoch > 0L;
        }
        catch
        {
            try
            {
                double numeric = node.GetValue<double>();
                if (numeric > 0.0)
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
                return epoch > 0L;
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

    private static string FormatRemaining(long resetEpoch)
    {
        TimeSpan remaining = DateTimeOffset.FromUnixTimeSeconds(resetEpoch) - DateTimeOffset.UtcNow;
        if (remaining <= TimeSpan.Zero)
        {
            return "곧";
        }

        int days = (int)remaining.TotalDays;
        if (days > 0)
        {
            return $"{days}일 {remaining.Hours}시간";
        }

        if (remaining.Hours > 0)
        {
            return $"{remaining.Hours}시간 {remaining.Minutes}분";
        }

        if (remaining.Minutes > 0)
        {
            return $"{remaining.Minutes}분 {remaining.Seconds}초";
        }

        return $"{Math.Max(1, remaining.Seconds)}초";
    }
}
