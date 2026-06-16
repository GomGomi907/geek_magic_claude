# GeekMagic Claude Usage

이 앱은 Windows 트레이에서 Claude 사용량을 읽어 GeekMagic 장치로 전송합니다.

## 포함 내용

- `GeekMagicClaudeUsageTray.exe`
- `install.ps1`
- `README.md`

`node.exe`, Chrome 확장, 별도 워커 스크립트는 더 이상 필요하지 않습니다.

## 설치

1. 압축을 풉니다.
2. `install.ps1`를 실행합니다.
3. 설치가 끝나면 시작 메뉴의 `GeekMagic Claude Usage`를 실행합니다.

## 처음 설정

1. `Device URL`에 장치 주소를 입력합니다. 예: `http://192.168.0.134`
2. 장치 화면의 `DESK SIGNAL` 시작 화면에 보이는 인증 문자열을 앱에 입력합니다.
3. `페어링`을 눌러 장치 토큰을 자동 저장합니다.
4. 앱에서 페어링이 완료되면 브라우저가 자동으로 열리고 `claude.ai` 로그인 캡처를 시작합니다.
5. 브라우저가 자동으로 열리지 않았거나 다시 로그인해야 하면 `로그인 캡처`를 눌러 브라우저를 다시 엽니다.
6. 로그인 후 잠시 기다리면 로그인 상태가 전용 브라우저 프로필에 저장됩니다.
6. `Push Now`를 눌러 즉시 전송을 확인합니다.

## 백그라운드 동기화

- `동기화 시작`을 누르면 주기적으로 사용량을 전송합니다.
- 현재 지원 간격은 1분, 5분, 10분입니다.
- 앱을 최소화하면 트레이에서 계속 실행됩니다.
- 동기화 로그에는 각 사용량의 퍼센트와 리셋까지 남은 시간이 함께 표시됩니다.

## psmux 자동 재개

- `사용량 100% 시 psmux pane으로 자동 재개 메시지를 보냅니다`를 켜면 Claude 사용량이 100%인 항목들이 모두 풀릴 수 있도록 가장 늦은 리셋 시간까지 기다린 뒤 메시지를 보냅니다.
- `psmux panes`에는 `%1, %2`처럼 여러 pane을 쉼표, 공백, 또는 줄바꿈으로 입력할 수 있습니다.
- `psmux 메시지`의 기본값은 `이어서 해`이며 원하는 문구로 바꿀 수 있습니다.
- psmux가 PATH에 있어야 하며, 입력한 pane에만 `Enter → 메시지 입력 → Enter` 순서로 `psmux send-keys`를 전송합니다.
- `psmux 수동 전송` 버튼 또는 트레이 메뉴를 누르면 사용량 상태와 무관하게 현재 설정된 pane들로 같은 메시지를 즉시 보냅니다.

## 로그와 설정

- 설정 파일: `%APPDATA%\GeekMagicClaudeUsage\config.json`
- 로그 파일: `%APPDATA%\GeekMagicClaudeUsage\companion.log`
- 로그 파일은 자동 삭제/회전하지 않고 계속 누적됩니다. 필요하면 이 파일을 직접 지워도 다음 실행 때 다시 생성됩니다.
- 브라우저 프로필: `%APPDATA%\GeekMagicClaudeUsage\browser-profile`

## 문제 해결

- 로그인 캡처가 실패하면 Chrome 또는 Edge가 설치되어 있는지 확인해 주십시오.
- 장치 페어링이 실패하면 화면의 인증 문자열과 장치 주소를 다시 확인해 주십시오.
- Claude 로그인 상태가 만료되면 `로그인 캡처`를 다시 실행해 주십시오.
- Claude 로그인 상태를 완전히 초기화하려면 `%APPDATA%\GeekMagicClaudeUsage\browser-profile` 폴더를 삭제해 주십시오.
