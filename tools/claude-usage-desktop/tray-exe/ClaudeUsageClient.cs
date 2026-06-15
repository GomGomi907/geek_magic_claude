using System.Net.Http.Headers;
using System.Text;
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
        return $"SESSION={FormatLimit(payload["five_hour"])}, 7D={FormatLimit(payload["seven_day"])}";
    }

    private static string FormatLimit(JsonNode? limitNode)
    {
        double? utilization = limitNode?["utilization"]?.GetValue<double?>();
        return utilization.HasValue ? $"{Math.Round(utilization.Value)}%" : "n/a";
    }
}
