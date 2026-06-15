using System.Net.WebSockets;
using System.Text;
using System.Text.Json.Nodes;

namespace GeekMagicClaudeUsageTray;

internal sealed class ChromeDevToolsClient : IAsyncDisposable
{
    private readonly ClientWebSocket _socket = new();
    private int _nextId;

    public async Task ConnectAsync(string websocketUrl, CancellationToken cancellationToken)
    {
        await _socket.ConnectAsync(new Uri(websocketUrl), cancellationToken);
    }

    public async Task<JsonObject> SendAsync(
        string method,
        JsonNode? parameters,
        string? sessionId,
        CancellationToken cancellationToken)
    {
        int id = Interlocked.Increment(ref _nextId);
        var payload = new JsonObject
        {
            ["id"] = id,
            ["method"] = method,
            ["params"] = parameters ?? new JsonObject()
        };

        if (!string.IsNullOrWhiteSpace(sessionId))
        {
            payload["sessionId"] = sessionId;
        }

        await SendTextAsync(payload.ToJsonString(), cancellationToken);

        while (true)
        {
            JsonObject message = await ReceiveMessageAsync(cancellationToken);
            int? responseId = message["id"]?.GetValue<int?>();
            if (responseId != id)
            {
                continue;
            }

            JsonNode? errorNode = message["error"];
            if (errorNode is not null)
            {
                throw new InvalidOperationException($"CDP 요청이 실패했습니다: {errorNode.ToJsonString()}");
            }

            return message["result"]?.AsObject() ?? new JsonObject();
        }
    }

    public async ValueTask DisposeAsync()
    {
        try
        {
            if (_socket.State == WebSocketState.Open || _socket.State == WebSocketState.CloseReceived)
            {
                await _socket.CloseAsync(WebSocketCloseStatus.NormalClosure, "closing", CancellationToken.None);
            }
        }
        catch
        {
            // Ignore socket close failures.
        }

        _socket.Dispose();
    }

    private async Task SendTextAsync(string message, CancellationToken cancellationToken)
    {
        byte[] buffer = Encoding.UTF8.GetBytes(message);
        await _socket.SendAsync(buffer, WebSocketMessageType.Text, true, cancellationToken);
    }

    private async Task<JsonObject> ReceiveMessageAsync(CancellationToken cancellationToken)
    {
        using var stream = new MemoryStream();
        byte[] buffer = new byte[4096];

        while (true)
        {
            WebSocketReceiveResult result = await _socket.ReceiveAsync(buffer, cancellationToken);
            if (result.MessageType == WebSocketMessageType.Close)
            {
                throw new InvalidOperationException("CDP 연결이 예기치 않게 종료되었습니다.");
            }

            stream.Write(buffer, 0, result.Count);
            if (result.EndOfMessage)
            {
                break;
            }
        }

        string json = Encoding.UTF8.GetString(stream.ToArray());
        return JsonNode.Parse(json)?.AsObject() ?? throw new InvalidOperationException("CDP 응답을 해석하지 못했습니다.");
    }
}
