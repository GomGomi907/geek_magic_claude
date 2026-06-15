using System.Diagnostics;
using System.Text.Json;
using Microsoft.Web.WebView2.Core;
using Microsoft.Web.WebView2.WinForms;

namespace GeekMagicClaudeUsageTray;

internal sealed class DeviceSettingsForm : Form
{
    private readonly CompanionConfig _config;
    private readonly AppPaths _paths;
    private readonly TextBox _deviceUrlText = new()
    {
        ReadOnly = true,
        Dock = DockStyle.Fill
    };
    private readonly Label _statusLabel = new()
    {
        AutoSize = true,
        Dock = DockStyle.Fill,
        Text = "장치 설정 페이지를 불러오는 중입니다."
    };
    private readonly WebView2 _webView = new()
    {
        Dock = DockStyle.Fill
    };
    private readonly Button _homeButton = new() { Text = "홈" };
    private readonly Button _refreshButton = new() { Text = "새로고침" };
    private readonly Button _openBrowserButton = new() { Text = "브라우저로 열기" };

    private bool _initialized;
    private bool _tokenInjected;

    public DeviceSettingsForm(CompanionConfig config, AppPaths paths)
    {
        _config = config;
        _paths = paths;

        Text = "장치 설정";
        Width = 1180;
        Height = 840;
        MinimumSize = new Size(960, 680);
        StartPosition = FormStartPosition.CenterParent;
        Icon = AppIconProvider.Load();

        ConfigureButton(_homeButton, 92);
        ConfigureButton(_refreshButton, 92);
        ConfigureButton(_openBrowserButton, 124);

        _homeButton.Click += (_, _) => NavigateHome();
        _refreshButton.Click += (_, _) => _webView.Reload();
        _openBrowserButton.Click += (_, _) => OpenCurrentUrlInBrowser();

        BuildLayout();
        Shown += async (_, _) => await EnsureInitializedAsync();
    }

    private void BuildLayout()
    {
        var root = new TableLayoutPanel
        {
            Dock = DockStyle.Fill,
            ColumnCount = 1,
            RowCount = 3,
            Padding = new Padding(12)
        };
        root.RowStyles.Add(new RowStyle(SizeType.AutoSize));
        root.RowStyles.Add(new RowStyle(SizeType.AutoSize));
        root.RowStyles.Add(new RowStyle(SizeType.Percent, 100));

        var buttonRow = new FlowLayoutPanel
        {
            AutoSize = true,
            AutoSizeMode = AutoSizeMode.GrowAndShrink,
            Dock = DockStyle.Fill,
            WrapContents = true,
            Margin = Padding.Empty
        };
        buttonRow.Controls.AddRange([_homeButton, _refreshButton, _openBrowserButton]);

        var header = new TableLayoutPanel
        {
            Dock = DockStyle.Fill,
            ColumnCount = 2,
            AutoSize = true,
            Margin = new Padding(0, 8, 0, 8)
        };
        header.ColumnStyles.Add(new ColumnStyle(SizeType.Absolute, 100));
        header.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100));
        header.Controls.Add(new Label { Text = "장치 URL", AutoSize = true, Anchor = AnchorStyles.Left }, 0, 0);
        header.Controls.Add(_deviceUrlText, 1, 0);
        header.Controls.Add(new Label { Text = "상태", AutoSize = true, Anchor = AnchorStyles.Left }, 0, 1);
        header.Controls.Add(_statusLabel, 1, 1);

        root.Controls.Add(buttonRow, 0, 0);
        root.Controls.Add(header, 0, 1);
        root.Controls.Add(_webView, 0, 2);

        Controls.Add(root);
    }

    private async Task EnsureInitializedAsync()
    {
        if (_initialized)
        {
            return;
        }

        string baseUrl = GetBaseUrl();
        _deviceUrlText.Text = baseUrl;

        try
        {
            string webViewDataDir = Path.Combine(_paths.AppDataDir, "device-settings-webview");
            Directory.CreateDirectory(webViewDataDir);

            CoreWebView2Environment environment = await CoreWebView2Environment.CreateAsync(userDataFolder: webViewDataDir);
            await _webView.EnsureCoreWebView2Async(environment);

            _webView.CoreWebView2.NavigationCompleted += OnNavigationCompleted;
            _webView.CoreWebView2.NewWindowRequested += OnNewWindowRequested;
            await _webView.CoreWebView2.AddScriptToExecuteOnDocumentCreatedAsync(BuildTokenBootstrapScript());

            _initialized = true;
            NavigateHome();
        }
        catch (Exception ex)
        {
            _statusLabel.Text = $"WebView2 초기화에 실패했습니다. {ex.Message}";
        }
    }

    private string BuildTokenBootstrapScript()
    {
        string tokenJson = JsonSerializer.Serialize(_config.Token ?? string.Empty);
        return $$"""
(() => {
  try {
    const token = {{tokenJson}};
    if (token && token.trim().length > 0) {
      localStorage.setItem("Authorization", token);
    } else {
      localStorage.removeItem("Authorization");
    }
  } catch (error) {
    console.error("Failed to seed token", error);
  }
})();
""";
    }

    private void NavigateHome()
    {
        string baseUrl = GetBaseUrl();
        _deviceUrlText.Text = baseUrl;
        _statusLabel.Text = string.IsNullOrWhiteSpace(_config.Token)
            ? "장치 페이지를 열었습니다. API Token 페이지에서 토큰을 저장해 주십시오."
            : "장치 설정 페이지를 여는 중입니다.";

        _webView.Source = new Uri(baseUrl);
    }

    private string GetBaseUrl()
    {
        string baseUrl = _config.DeviceUrl?.Trim().TrimEnd('/') ?? string.Empty;
        return string.IsNullOrWhiteSpace(baseUrl) ? "http://192.168.4.1/" : $"{baseUrl}/";
    }

    private async void OnNavigationCompleted(object? sender, CoreWebView2NavigationCompletedEventArgs e)
    {
        if (!e.IsSuccess || _webView.CoreWebView2 is null)
        {
            _statusLabel.Text = $"페이지 로드에 실패했습니다. 오류 코드: {e.WebErrorStatus}";
            return;
        }

        if (!_tokenInjected && !string.IsNullOrWhiteSpace(_config.Token))
        {
            _tokenInjected = true;
            await _webView.CoreWebView2.ExecuteScriptAsync(
                $"localStorage.setItem('Authorization', {JsonSerializer.Serialize(_config.Token)});");
        }

        _deviceUrlText.Text = _webView.Source?.ToString() ?? GetBaseUrl();
        _statusLabel.Text = string.IsNullOrWhiteSpace(_config.Token)
            ? "토큰이 없어서 인증이 필요한 기능은 제한될 수 있습니다."
            : "장치 설정 페이지가 준비되었습니다.";
    }

    private void OnNewWindowRequested(object? sender, CoreWebView2NewWindowRequestedEventArgs e)
    {
        e.Handled = true;
        Process.Start(new ProcessStartInfo
        {
            FileName = e.Uri,
            UseShellExecute = true
        });
    }

    private void OpenCurrentUrlInBrowser()
    {
        string targetUrl = _webView.Source?.ToString() ?? GetBaseUrl();
        Process.Start(new ProcessStartInfo
        {
            FileName = targetUrl,
            UseShellExecute = true
        });
    }

    private static void ConfigureButton(Button button, int minimumWidth)
    {
        button.AutoSize = true;
        button.AutoSizeMode = AutoSizeMode.GrowAndShrink;
        button.MinimumSize = new Size(minimumWidth, 38);
        button.Padding = new Padding(12, 6, 12, 6);
        button.Margin = new Padding(0, 0, 8, 8);
        button.UseMnemonic = false;
    }
}
