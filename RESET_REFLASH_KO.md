# GeekMagic Serial Reset / Reflash Notes

## 대상

- `Times-Z/GeekMagic-Open-Firmware`
- `HelloCubic Lite` 와 `SmallTV-Ultra`
- MCU: `ESP8266`

## 시리얼 핀

저장소의 핀아웃 이미지를 기준으로 두 모델 모두 동일하다.

- `GND`
- `TX`
- `RX`
- `Flash (GPIO0)`
- `3V3`

어댑터 연결은 교차로 한다.

- USB-TTL `GND` -> 보드 `GND`
- USB-TTL `TX` -> 보드 `RX`
- USB-TTL `RX` -> 보드 `TX`
- USB-TTL `3.3V` -> 보드 `3V3`
- 플래시 모드 진입 시 보드 `GPIO0` -> `GND`

주의:

- `5V`를 넣지 말 것. `3.3V TTL`만 사용.
- `GPIO0`는 평소에는 떼어 두고, 부트로더 진입할 때만 `GND`에 묶는다.

## 부트로더 진입

1. `GPIO0`를 `GND`에 연결
2. `RESET` 버튼을 누르거나 전원을 다시 인가
3. 플래싱이 끝날 때까지 유지
4. 완료 후 `GPIO0`를 떼고 다시 리셋

## 로컬에 준비된 것

- 저장소 클론 완료
- `PlatformIO 6.1.19` 설치 완료
- `esptool 5.2.0` 설치 완료
- 로컬 `PLATFORMIO_CORE_DIR`: `.platformio-core`
- 확인된 산출물 경로:
  - `.pio/build/esp12e/firmware.bin`
  - `.pio/build/esp12e/littlefs.bin`

## 자동 재설치 스크립트

직렬 포트 확인:

```powershell
powershell -ExecutionPolicy Bypass -File .\scripts\reflash-geekmagic.ps1 -ListPorts
```

빌드만 수행:

```powershell
powershell -ExecutionPolicy Bypass -File .\scripts\reflash-geekmagic.ps1 `
  -Model hellocubic `
  -Token "change-this-token" `
  -BuildOnly
```

완전 초기화 후 재플래시:

```powershell
powershell -ExecutionPolicy Bypass -File .\scripts\reflash-geekmagic.ps1 `
  -Model hellocubic `
  -Port COM5 `
  -Token "change-this-token"
```

SmallTV는 `-Model smarttv` 를 사용.

Wi-Fi까지 미리 넣으려면:

```powershell
powershell -ExecutionPolicy Bypass -File .\scripts\reflash-geekmagic.ps1 `
  -Model smarttv `
  -Port COM5 `
  -Token "change-this-token" `
  -WifiSsid "YOUR_WIFI" `
  -WifiPassword "YOUR_PASS"
```

## 수동 플래싱 오프셋

PlatformIO가 실제로 사용하는 쓰기 주소는 아래와 같다.

- 펌웨어: `0x0`
- LittleFS: `0x200000`

즉, 수동으로는 아래 순서다.

1. `erase_flash`
2. `write_flash 0x0 firmware.bin 0x200000 littlefs.bin`

## 토큰 관련 메모

이 펌웨어는 첫 부팅 시 `config.json` 안의 `api_token`, `wifi_ssid`, `wifi_password` 를 장치 내부 secure storage 로 옮긴다. 토큰을 잃어버렸다면 가장 확실한 복구는 `full erase` 후 새 토큰으로 다시 플래시하는 것이다.

Wi-Fi를 비워 두고 플래시하면 AP 모드로 올라올 수 있지만, API 보호 때문에 새 토큰을 넣어 두고 시작하는 편이 안전하다.
