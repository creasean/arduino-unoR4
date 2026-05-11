# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## 작성 이력

| 버전 | 날짜 | 내용 |
|---|---|---|
| 1.0 | 2026-03-26 | 최초 작성 — LED 매트릭스 시각·온도 스크롤 스케치 |
| 1.1 | 2026-03-26 | 전체 코드 주석 추가, CLAUDE.md 작성 이력 섹션 추가 |

> 코드를 수정할 때마다 `.ino` 파일 상단 `[작성 정보]` 블록의 **최종 수정** 날짜와 이 표를 함께 갱신하세요.

## Project Overview

Arduino UNO R4 WiFi 보드용 스케치 — LED 매트릭스에 현재 시각·기온을 스크롤 표시합니다.

동작 순서:
1. WiFi 접속 → NTP로 RTC 시각 동기화 (KST = UTC+9)
2. 공공데이터포털 기상청 초단기실황 API로 현재 기온(T1H) 조회
3. 12×8 LED 매트릭스에 오른→왼 스크롤: `TIME HH:MM:SS` → `TEMP XX.XC` → `HAVE A NICE DAY!`
4. 30초 주기 반복, 온도는 10분마다 재조회

## Required Libraries (Arduino IDE Library Manager)

- **ArduinoJson** (Benoit Blanchon, v6.x 또는 v7.x)
- **WiFiS3**, **Arduino_LED_Matrix**, **ArduinoGraphics**, **RTC** — UNO R4 WiFi 보드 패키지에 포함

## Build & Upload

Arduino IDE 또는 Arduino CLI 사용:

```bash
# Arduino CLI 예시
arduino-cli compile --fqbn arduino:renesas_uno:unor4wifi led_matrix_clock_temp.ino
arduino-cli upload  --fqbn arduino:renesas_uno:unor4wifi --port COM3 led_matrix_clock_temp.ino

# 시리얼 모니터 (115200 baud)
arduino-cli monitor --port COM3 --config baudrate=115200
```

## User Configuration (파일 상단 `사용자 설정` 블록만 수정)

| 매크로 | 설명 |
|---|---|
| `WIFI_SSID` / `WIFI_PASS` | WiFi 자격증명 |
| `API_KEY` | 공공데이터포털 인코딩 키 |
| `NX` / `NY` | 기상청 격자 좌표 (지역별 상이) |
| `SCROLL_SPEED` | 픽셀당 ms, 권장 40–70 |
| `REPEAT_INTERVAL` | 표시 반복 주기 (기본 30초) |
| `TEMP_UPDATE_INTERVAL` | API 재조회 주기 (기본 10분) |

기상청 격자 좌표는 기상청 공식 엑셀 파일("기상청 동네예보 격자 좌표")에서 확인합니다.

## Architecture

단일 파일 스케치(`led_matrix_clock_temp.ino`), 함수별 역할:

| 함수 | 역할 |
|---|---|
| `connectWiFi()` | WiFi 연결 (이미 연결 시 즉시 반환) |
| `syncRTCfromNTP()` | `WiFi.getTime()` → KST 변환 후 RTC 설정 |
| `fetchTemperature()` | 기상청 API HTTP GET → ArduinoJson 파싱 → `currentTemp` 업데이트 |
| `scrollText(text)` | LED 매트릭스 스크롤 (블로킹, 완료까지 대기) |
| `setup()` | 초기화 순서: Serial → matrix → RTC → WiFi → NTP → 첫 기온 조회 |
| `loop()` | 온도 갱신 조건 확인 → RTC 읽기 → 3개 메시지 스크롤 → 주기 대기 |

**ArduinoJson 버전 분기**: `ARDUINOJSON_VERSION_MAJOR >= 7` 이면 `JsonDocument`, 아니면 `StaticJsonDocument<2048>` 사용.

**API 엔드포인트**: `http://apis.data.go.kr/1360000/VilageFcstInfoService_2.0/getUltraSrtNcst` (HTTP/1.0, 포트 80)

초단기실황은 매 정시 10분 후 갱신되므로, 현재 분이 10 미만이면 직전 시간 데이터를 요청합니다.
