using System.Diagnostics;
using System.Drawing;

namespace GeekMagicClaudeUsageTray;

internal sealed class MainForm : Form
{
    private readonly AppPaths _paths = new(AppContext.BaseDirectory);
    private readonly CompanionLogger _logger;
    private readonly ClaudeUsageCompanionService _service;

    private readonly TextBox _deviceUrlText = new() { Anchor = AnchorStyles.Left | AnchorStyles.Right };
    private readonly TextBox _pairingCodeText = new()
    {
        Anchor = AnchorStyles.Left | AnchorStyles.Right,
        CharacterCasing = CharacterCasing.Upper,
        Width = 140,
        PlaceholderText = "화면 코드를 입력"
    };
    private readonly CheckBox _startLoopCheck = new() { Text = "앱 시작 시 백그라운드 동기화를 시작합니다", AutoSize = true };
    private readonly CheckBox _launchOnWindowsCheck = new() { Text = "Windows 로그인 시 트레이 앱을 시작합니다", AutoSize = true };
    private readonly CheckBox _psmuxAutoContinueCheck = new() { Text = "사용량 100% 시 psmux pane으로 자동 재개 메시지를 보냅니다", AutoSize = true };
    private readonly TextBox _psmuxTargetsText = new()
    {
        Anchor = AnchorStyles.Left | AnchorStyles.Right,
        Multiline = true,
        ScrollBars = ScrollBars.Vertical,
        Height = 54,
        PlaceholderText = "%1, %2 또는 session:window.pane (쉼표/줄바꿈 가능)"
    };
    private readonly TextBox _psmuxMessageText = new()
    {
        Anchor = AnchorStyles.Left | AnchorStyles.Right,
        PlaceholderText = "이어서 해"
    };
    private readonly Label _pairingStatusLabel = new() { AutoSize = true, Anchor = AnchorStyles.Left };
    private readonly TextBox _statusText = new()
    {
        Multiline = true,
        ReadOnly = true,
        ScrollBars = ScrollBars.Vertical,
        Dock = DockStyle.Fill
    };

    private readonly Button _saveButton = new() { Text = "저장" };
    private readonly Button _pairButton = new() { Text = "페어링" };
    private readonly Button _captureButton = new() { Text = "로그인 캡처" };
    private readonly Button _pushButton = new() { Text = "Push Now" };
    private readonly Button _sendPsmuxButton = new() { Text = "psmux 수동 전송" };
    private readonly Button _startLoopButton = new() { Text = "동기화 시작" };
    private readonly Button _stopLoopButton = new() { Text = "동기화 중지" };
    private readonly Button _deviceSettingsButton = new() { Text = "장치 설정" };
    private readonly Button _openLogButton = new() { Text = "로그/설정 열기" };

    private readonly NotifyIcon _notifyIcon = new();
    private readonly System.Windows.Forms.Timer _statusTimer = new() { Interval = 5000 };

    private CompanionConfig _config = new();
    private bool _allowExit;

    public MainForm()
    {
        _logger = new CompanionLogger(_paths.LogPath);
        _service = new ClaudeUsageCompanionService(_paths, _logger);

        Directory.CreateDirectory(_paths.AppDataDir);

        Text = "GeekMagic Claude Usage";
        Size = new Size(820, 660);
        MinimumSize = new Size(760, 560);
        StartPosition = FormStartPosition.CenterScreen;
        Icon = AppIconProvider.Load();

        ConfigureButtons();
        BuildLayout();
        BuildTray();

        Load += async (_, _) => await LoadStateAsync();
        FormClosing += OnFormClosing;
        Disposed += (_, _) => _service.Dispose();
        Resize += (_, _) =>
        {
            if (WindowState == FormWindowState.Minimized)
            {
                HideToTray();
            }
        };

        _saveButton.Click += async (_, _) => await SaveStateAsync();
        _pairButton.Click += async (_, _) => await PairDeviceAsync();
        _captureButton.Click += async (_, _) => await CaptureSessionAsync();
        _pushButton.Click += async (_, _) => await PushNowAsync();
        _sendPsmuxButton.Click += async (_, _) => await SendPsmuxNowAsync();
        _startLoopButton.Click += async (_, _) => await StartLoopAsync();
        _stopLoopButton.Click += (_, _) => StopLoop();
        _deviceSettingsButton.Click += async (_, _) => await OpenDeviceSettingsAsync();
        _openLogButton.Click += (_, _) => OpenAppDataFolder();

        _statusTimer.Tick += (_, _) => RefreshStatus();
        _statusTimer.Start();
        _logger.LineWritten += OnLogWritten;
    }

    private void BuildLayout()
    {
        var layout = new TableLayoutPanel
        {
            Dock = DockStyle.Fill,
            ColumnCount = 2,
            RowCount = 10,
            Padding = new Padding(12)
        };
        layout.ColumnStyles.Add(new ColumnStyle(SizeType.Absolute, 120));
        layout.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100));
        layout.RowStyles.Add(new RowStyle(SizeType.AutoSize));
        layout.RowStyles.Add(new RowStyle(SizeType.AutoSize));
        layout.RowStyles.Add(new RowStyle(SizeType.AutoSize));
        layout.RowStyles.Add(new RowStyle(SizeType.AutoSize));
        layout.RowStyles.Add(new RowStyle(SizeType.AutoSize));
        layout.RowStyles.Add(new RowStyle(SizeType.AutoSize));
        layout.RowStyles.Add(new RowStyle(SizeType.AutoSize));
        layout.RowStyles.Add(new RowStyle(SizeType.AutoSize));
        layout.RowStyles.Add(new RowStyle(SizeType.AutoSize));
        layout.RowStyles.Add(new RowStyle(SizeType.Percent, 100));

        layout.Controls.Add(new Label { Text = "Device URL", AutoSize = true, Anchor = AnchorStyles.Left }, 0, 0);
        layout.Controls.Add(_deviceUrlText, 1, 0);

        layout.Controls.Add(new Label { Text = "인증 문자열", AutoSize = true, Anchor = AnchorStyles.Left }, 0, 1);
        var pairingRow = new FlowLayoutPanel
        {
            AutoSize = true,
            AutoSizeMode = AutoSizeMode.GrowAndShrink,
            Dock = DockStyle.Fill,
            FlowDirection = FlowDirection.LeftToRight,
            Margin = Padding.Empty,
            WrapContents = true
        };
        pairingRow.Controls.Add(_pairingCodeText);
        pairingRow.Controls.Add(_pairButton);
        pairingRow.Controls.Add(_pairingStatusLabel);
        layout.Controls.Add(pairingRow, 1, 1);

        layout.Controls.Add(_startLoopCheck, 1, 2);
        layout.Controls.Add(_launchOnWindowsCheck, 1, 3);
        layout.Controls.Add(_psmuxAutoContinueCheck, 1, 4);

        layout.Controls.Add(new Label { Text = "psmux panes", AutoSize = true, Anchor = AnchorStyles.Left }, 0, 5);
        layout.Controls.Add(_psmuxTargetsText, 1, 5);

        layout.Controls.Add(new Label { Text = "psmux 메시지", AutoSize = true, Anchor = AnchorStyles.Left }, 0, 6);
        layout.Controls.Add(_psmuxMessageText, 1, 6);

        var buttonRow = new FlowLayoutPanel
        {
            AutoSize = true,
            AutoSizeMode = AutoSizeMode.GrowAndShrink,
            Dock = DockStyle.Fill,
            FlowDirection = FlowDirection.LeftToRight,
            Margin = new Padding(0, 8, 0, 0),
            WrapContents = true
        };
        buttonRow.Controls.AddRange([
            _saveButton,
            _pushButton,
            _sendPsmuxButton,
            _captureButton,
            _startLoopButton,
            _stopLoopButton,
            _deviceSettingsButton,
            _openLogButton
        ]);

        layout.SetColumnSpan(buttonRow, 2);
        layout.Controls.Add(buttonRow, 0, 7);

        var help = new Label
        {
            Text = "장치 화면의 인증 문자열로 페어링하면 브라우저가 자동으로 열립니다. psmux 자동 재개는 입력한 여러 pane에만 각각 전송합니다.",
            AutoSize = true
        };
        layout.SetColumnSpan(help, 2);
        layout.Controls.Add(help, 0, 8);

        layout.SetColumnSpan(_statusText, 2);
        layout.Controls.Add(_statusText, 0, 9);

        Controls.Add(layout);
    }

    private void BuildTray()
    {
        var menu = new ContextMenuStrip();
        menu.Items.Add("열기", null, (_, _) => ShowFromTray());
        menu.Items.Add("페어링", null, async (_, _) => await PairDeviceAsync());
        menu.Items.Add("Push Now", null, async (_, _) => await PushNowAsync());
        menu.Items.Add("psmux 수동 전송", null, async (_, _) => await SendPsmuxNowAsync());
        menu.Items.Add("로그인 캡처", null, async (_, _) => await CaptureSessionAsync());
        menu.Items.Add("장치 설정", null, async (_, _) => await OpenDeviceSettingsAsync());
        menu.Items.Add("동기화 시작", null, async (_, _) => await StartLoopAsync());
        menu.Items.Add("동기화 중지", null, (_, _) => StopLoop());
        menu.Items.Add(new ToolStripSeparator());
        menu.Items.Add("종료", null, (_, _) => ExitApplication());

        _notifyIcon.Text = "GeekMagic Claude Usage";
        _notifyIcon.Icon = AppIconProvider.Load();
        _notifyIcon.ContextMenuStrip = menu;
        _notifyIcon.Visible = true;
        _notifyIcon.DoubleClick += (_, _) => ShowFromTray();
    }

    private async Task LoadStateAsync()
    {
        _config = CompanionConfig.Load(_paths.ConfigPath);
        _config.Save(_paths.ConfigPath);
        _deviceUrlText.Text = _config.DeviceUrl;
        _startLoopCheck.Checked = _config.StartLoopOnTrayLaunch;
        _launchOnWindowsCheck.Checked = File.Exists(_paths.StartupShortcutPath);
        _psmuxAutoContinueCheck.Checked = _config.PsmuxAutoContinueEnabled;
        _psmuxTargetsText.Text = _config.PsmuxTargets;
        _psmuxMessageText.Text = _config.PsmuxMessage;

        RefreshStatus();
        UpdatePairingStatus();

        if (_config.StartLoopOnTrayLaunch)
        {
            await StartLoopAsync();
        }
    }

    private async Task SaveStateAsync()
    {
        await PersistStateAsync();
        UpdatePairingStatus();
        await SetStatusAsync("설정을 저장했습니다.");
    }

    private async Task PersistStateAsync()
    {
        string newDeviceUrl = _deviceUrlText.Text.Trim().TrimEnd('/');
        if (!string.Equals(_config.DeviceUrl, newDeviceUrl, StringComparison.OrdinalIgnoreCase))
        {
            _config.Token = string.Empty;
        }

        _config.DeviceUrl = newDeviceUrl;
        _config.StartLoopOnTrayLaunch = _startLoopCheck.Checked;
        _config.PsmuxAutoContinueEnabled = _psmuxAutoContinueCheck.Checked;
        _config.PsmuxTargets = _psmuxTargetsText.Text.Trim();
        _config.PsmuxMessage = string.IsNullOrWhiteSpace(_psmuxMessageText.Text)
            ? "이어서 해"
            : _psmuxMessageText.Text.Trim();
        _config.Save(_paths.ConfigPath);
        _psmuxMessageText.Text = _config.PsmuxMessage;
        SetLaunchOnWindows(_launchOnWindowsCheck.Checked);
        UpdatePairingStatus();
        await Task.CompletedTask;
    }

    private void SetLaunchOnWindows(bool enabled)
    {
        if (!enabled)
        {
            if (File.Exists(_paths.StartupShortcutPath))
            {
                File.Delete(_paths.StartupShortcutPath);
            }
            return;
        }

        var shellType = Type.GetTypeFromProgID("WScript.Shell") ?? throw new InvalidOperationException("WScript.Shell COM을 찾지 못했습니다.");
        dynamic shell = Activator.CreateInstance(shellType)!;
        dynamic shortcut = shell.CreateShortcut(_paths.StartupShortcutPath);
        shortcut.TargetPath = Application.ExecutablePath;
        shortcut.WorkingDirectory = _paths.BaseDir;
        shortcut.Description = "GeekMagic Claude Usage";
        shortcut.Save();
    }

    private async Task CaptureSessionAsync()
    {
        try
        {
            await PersistStateAsync();
            await SetStatusAsync("Claude 로그인 캡처를 시작했습니다.");
            await _service.CaptureLoginAsync(_config.Clone(), CancellationToken.None);
            (bool loopStarted, string? loopError) = await TryStartLoopIfConfiguredAsync();
            if (loopStarted)
            {
                await SetStatusAsync("Claude 로그인 상태를 저장했고 백그라운드 동기화를 시작했습니다.");
            }
            else if (!string.IsNullOrWhiteSpace(loopError))
            {
                await SetStatusAsync($"Claude 로그인 상태를 저장했지만 자동 동기화 시작은 실패했습니다. {loopError}");
            }
            else
            {
                await SetStatusAsync("Claude 로그인 상태를 저장했습니다.");
            }
        }
        catch (Exception ex)
        {
            await _logger.LogAsync($"Claude 로그인 캡처에 실패했습니다: {ex.Message}");
            await SetStatusAsync($"Claude 로그인 캡처에 실패했습니다. {ex.Message}");
        }

        RefreshStatus();
    }

    private async Task PushNowAsync()
    {
        try
        {
            await PersistStateAsync();
            await EnsureDeviceTokenAsync();
            await SetStatusAsync("즉시 전송을 시작했습니다.");
            await _service.PushOnceAsync(_config.Clone(), CancellationToken.None);
            await SetStatusAsync("사용량 정보를 전송했습니다.");
        }
        catch (Exception ex)
        {
            await _logger.LogAsync($"즉시 전송에 실패했습니다: {ex.Message}");
            await SetStatusAsync($"즉시 전송에 실패했습니다. {ex.Message}");
        }

        RefreshStatus();
        UpdatePairingStatus();
    }

    private async Task SendPsmuxNowAsync()
    {
        try
        {
            await PersistStateAsync();
            await SetStatusAsync("psmux 수동 전송을 시작했습니다.");
            await _service.SendPsmuxMessageNowAsync(_config.Clone(), CancellationToken.None);
            await SetStatusAsync("psmux 수동 재개 메시지를 전송했습니다.");
        }
        catch (Exception ex)
        {
            await _logger.LogAsync($"psmux 수동 전송에 실패했습니다: {ex.Message}");
            await SetStatusAsync($"psmux 수동 전송에 실패했습니다. {ex.Message}");
        }

        RefreshStatus();
    }

    private async Task StartLoopAsync()
    {
        try
        {
            await PersistStateAsync();
            await EnsureDeviceTokenAsync();
            await _service.StartLoopAsync(_config.Clone(), CancellationToken.None);
            await SetStatusAsync("백그라운드 동기화를 시작했습니다.");
        }
        catch (Exception ex)
        {
            await _logger.LogAsync($"백그라운드 동기화를 시작하지 못했습니다: {ex.Message}");
            await SetStatusAsync($"백그라운드 동기화를 시작하지 못했습니다. {ex.Message}");
        }

        RefreshStatus();
        UpdatePairingStatus();
    }

    private void StopLoop()
    {
        _service.StopLoop();
        _ = SetStatusAsync("백그라운드 동기화를 중지했습니다.");
        RefreshStatus();
    }

    private async Task SetStatusAsync(string message)
    {
        string lastLog = _logger.ReadLastLine();
        _statusText.Text = $"{message}{Environment.NewLine}{Environment.NewLine}{lastLog}";
        await Task.CompletedTask;
    }

    private void RefreshStatus()
    {
        string state = _service.IsLoopRunning ? "실행 중" : "중지";
        _statusText.Text =
            $"동기화 상태: {state}{Environment.NewLine}" +
            $"설정 파일: {_paths.ConfigPath}{Environment.NewLine}" +
            $"로그 파일: {_paths.LogPath}{Environment.NewLine}{Environment.NewLine}" +
            $"{_logger.ReadLastLine()}";
        UpdatePairingStatus();
    }

    private void OpenAppDataFolder()
    {
        Directory.CreateDirectory(_paths.AppDataDir);
        Process.Start(new ProcessStartInfo
        {
            FileName = _paths.AppDataDir,
            UseShellExecute = true
        });
    }

    private async Task OpenDeviceSettingsAsync()
    {
        await PersistStateAsync();

        using var settingsForm = new DeviceSettingsForm(_config.Clone(), _paths);
        settingsForm.ShowDialog(this);
    }

    private void HideToTray()
    {
        Hide();
        ShowInTaskbar = false;
    }

    private void ShowFromTray()
    {
        Show();
        WindowState = FormWindowState.Normal;
        ShowInTaskbar = true;
        Activate();
    }

    private void ExitApplication()
    {
        _allowExit = true;
        _service.StopLoop();
        _notifyIcon.Visible = false;
        Close();
    }

    private void OnFormClosing(object? sender, FormClosingEventArgs e)
    {
        if (_allowExit)
        {
            _notifyIcon.Visible = false;
            return;
        }

        e.Cancel = true;
        HideToTray();
    }

    private void OnLogWritten(object? sender, string line)
    {
        if (IsDisposed || !IsHandleCreated)
        {
            return;
        }

        try
        {
            if (InvokeRequired)
            {
                BeginInvoke(new Action(RefreshStatus));
                return;
            }

            RefreshStatus();
        }
        catch (ObjectDisposedException)
        {
        }
        catch (InvalidOperationException)
        {
        }
    }

    private async Task PairDeviceAsync()
    {
        try
        {
            await PersistStateAsync();
            string pairingCode = _pairingCodeText.Text.Trim();
            if (string.IsNullOrWhiteSpace(pairingCode))
            {
                throw new InvalidOperationException("장치 화면에 표시된 인증 문자열을 입력해 주십시오.");
            }

            await SetStatusAsync("장치 페어링을 시작했습니다.");
            GeekMagicPairingResult pairing = await _service.PairDeviceAsync(_config.Clone(), pairingCode, CancellationToken.None);
            ApplyPairing(pairing);
            _pairingCodeText.Clear();
            await _logger.LogAsync($"장치 페어링이 완료되었습니다: {pairing.DeviceUrl}");
            await SetStatusAsync("장치 페어링이 완료되었습니다. Claude 로그인 캡처를 시작합니다.");

            try
            {
                await _service.CaptureLoginAsync(_config.Clone(), CancellationToken.None);
                (bool loopStarted, string? loopError) = await TryStartLoopIfConfiguredAsync();
                if (loopStarted)
                {
                    await SetStatusAsync("장치 페어링, Claude 로그인 캡처, 백그라운드 동기화 시작을 완료했습니다.");
                }
                else if (!string.IsNullOrWhiteSpace(loopError))
                {
                    await SetStatusAsync($"장치 페어링과 Claude 로그인 캡처는 완료했지만 자동 동기화 시작은 실패했습니다. {loopError}");
                }
                else
                {
                    await SetStatusAsync("장치 페어링과 Claude 로그인 캡처를 완료했습니다.");
                }
            }
            catch (Exception ex)
            {
                await _logger.LogAsync($"장치 페어링 후 로그인 캡처에 실패했습니다: {ex.Message}");
                await SetStatusAsync($"장치 페어링은 완료되었지만 로그인 캡처에 실패했습니다. {ex.Message}");
            }
        }
        catch (Exception ex)
        {
            await _logger.LogAsync($"장치 페어링에 실패했습니다: {ex.Message}");
            await SetStatusAsync($"장치 페어링에 실패했습니다. {ex.Message}");
        }

        RefreshStatus();
    }

    private void ApplyPairing(GeekMagicPairingResult pairing)
    {
        _config.DeviceUrl = pairing.DeviceUrl.Trim().TrimEnd('/');
        _config.Token = pairing.ApiToken.Trim();
        _deviceUrlText.Text = _config.DeviceUrl;
        _config.Save(_paths.ConfigPath);
        UpdatePairingStatus();
    }

    private async Task EnsureDeviceTokenAsync()
    {
        if (!string.IsNullOrWhiteSpace(_config.Token))
        {
            return;
        }

        string pairingCode = _pairingCodeText.Text.Trim();
        if (string.IsNullOrWhiteSpace(pairingCode))
        {
            throw new InvalidOperationException("장치 화면의 인증 문자열을 입력한 뒤 페어링해 주십시오.");
        }

        GeekMagicPairingResult pairing = await _service.PairDeviceAsync(_config.Clone(), pairingCode, CancellationToken.None);
        ApplyPairing(pairing);
        _pairingCodeText.Clear();
        await _logger.LogAsync($"장치 페어링이 완료되었습니다: {pairing.DeviceUrl}");
    }

    private async Task<(bool Started, string? ErrorMessage)> TryStartLoopIfConfiguredAsync()
    {
        if (!_config.StartLoopOnTrayLaunch || _service.IsLoopRunning || string.IsNullOrWhiteSpace(_config.Token))
        {
            return (false, null);
        }

        try
        {
            await _service.StartLoopAsync(_config.Clone(), CancellationToken.None);
            return (true, null);
        }
        catch (Exception ex)
        {
            await _logger.LogAsync($"자동 백그라운드 동기화를 시작하지 못했습니다: {ex.Message}");
            return (false, ex.Message);
        }
    }

    private void UpdatePairingStatus()
    {
        _pairingStatusLabel.Text = string.IsNullOrWhiteSpace(_config.Token)
            ? "미페어링"
            : "페어링 완료";
    }

    private void ConfigureButtons()
    {
        _pairingCodeText.Width = 180;
        _pairingCodeText.Margin = new Padding(0, 0, 8, 0);
        _pairingStatusLabel.Margin = new Padding(0, 10, 0, 0);

        ConfigureButton(_pairButton, 96, new Padding(0, 0, 8, 0));
        ConfigureButton(_saveButton, 112);
        ConfigureButton(_pushButton, 112);
        ConfigureButton(_sendPsmuxButton, 152);
        ConfigureButton(_captureButton, 136);
        ConfigureButton(_startLoopButton, 136);
        ConfigureButton(_stopLoopButton, 136);
        ConfigureButton(_deviceSettingsButton, 120);
        ConfigureButton(_openLogButton, 152);
    }

    private static void ConfigureButton(Button button, int minimumWidth, Padding? margin = null)
    {
        button.AutoSize = true;
        button.AutoSizeMode = AutoSizeMode.GrowAndShrink;
        button.MinimumSize = new Size(minimumWidth, 38);
        button.Padding = new Padding(12, 6, 12, 6);
        button.Margin = margin ?? new Padding(0, 0, 8, 8);
        button.UseMnemonic = false;
    }
}
