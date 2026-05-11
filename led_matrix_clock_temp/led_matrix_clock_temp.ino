/**
 * ================================================================
 *  Arduino UNO R4 WiFi — LED 매트릭스 시간·온도 스크롤 디스플레이
 * ================================================================
 *
 * [작성 정보]
 *   최초 작성: 2026-03-26
 *   최종 수정: 2026-03-26
 *
 * [동작 방식]
 *   1) WiFi 접속 후 NTP로 RTC 시각 동기화 (KST = UTC+9)
 *   2) 공공데이터포털 기상청 초단기실황 API로 현재 기온 조회
 *   3) LED 매트릭스에 오른→왼 스크롤:
 *        TIME HH:MM:SS  →  TEMP XX.XC  →  HAVE A NICE DAY!
 *   4) 30초 주기 반복 (온도는 10분마다 API 재조회)
 *
 * [사전 준비]
 *  [1] Arduino IDE → 라이브러리 매니저에서 "ArduinoJson" 설치
 *      (Benoit Blanchon 작, v6.x 또는 v7.x)
 *
 *  [2] 공공데이터포털(data.go.kr) 회원가입 후
 *      "기상청_단기예보 ((구)_동네예보) 조회서비스" 활용신청 → API 키 발급
 *      ※ 마이페이지 → 활용 중인 서비스 → 「인코딩 키」를 사용하세요.
 *         (URL에 직접 삽입할 수 있는 형태)
 *
 *  [3] 아래 "사용자 설정" 항목을 본인 환경에 맞게 수정하세요.
 *
 * [기상청 격자 좌표 조회 방법]
 *  기상청 공식 엑셀 파일: https://www.kma.go.kr 에서
 *  "기상청 동네예보 격자 좌표" 검색 후 본인 지역 nx/ny 확인
 *  주요 도시 예시:
 *    서울 중구  : nx=60, ny=127
 *    부산 해운대: nx=98, ny=76
 *    대구 중구  : nx=89, ny=90
 *    인천 남동구: nx=55, ny=124
 *    대전 유성구: nx=67, ny=100
 *    광주 북구  : nx=58, ny=74
 * ================================================================
 */

// ── 라이브러리 포함 ──────────────────────────────────────────────
#include <WiFiS3.h>          // UNO R4 WiFi 전용 WiFi 드라이버
#include <ArduinoJson.h>     // JSON 파싱 라이브러리 (v6 / v7 공용)
#include "ArduinoGraphics.h"     // 텍스트·그래픽 렌더링 — Arduino_LED_Matrix.h보다 반드시 먼저 포함
#include "Arduino_LED_Matrix.h" // 12×8 LED 매트릭스 제어 (ArduinoGraphics 상속)
#include "RTC.h"             // 내장 실시간 시계(Real-Time Clock)
#include <time.h>            // gmtime(), time_t 등 C 표준 시간 함수


// ══════════════════════════════════════════════════════════════
//  ★ 사용자 설정 — 여기만 수정하세요
// ══════════════════════════════════════════════════════════════

// [WiFi 자격증명]
#define WIFI_SSID   "G156_IoT_2.4G"       // 연결할 WiFi 네트워크 이름(SSID)
#define WIFI_PASS   "smart20_156@"   // WiFi 비밀번호

// [공공데이터포털 API 키]
// data.go.kr에서 발급받은 인코딩 키를 그대로 붙여넣으세요.
#define API_KEY     "JhVGz5LPHpsU1aO3uo3JuNA1rR5Z6h%2FnHqkjsXadrx578H7Cl%2Ba7woXBzbG9%2Ffz8iIs9UXNbKdWuKc42so9oiQ%3D%3D"

// [기상청 격자 좌표] — 위 주석의 도시 예시 또는 기상청 엑셀 파일 참조
#define NX  60    // 격자 X 좌표 (기본값: 서울 중구)
#define NY  127   // 격자 Y 좌표 (기본값: 서울 중구)

// [타이밍 설정]
const int  SCROLL_SPEED         = 55;       // 픽셀 1칸 이동에 걸리는 시간(ms). 클수록 느림. 권장: 40~70
const long REPEAT_INTERVAL      = 30000L;   // 전체 메시지(시각·온도·인사말) 표시 반복 주기 (ms) = 30초
const long TEMP_UPDATE_INTERVAL = 600000L;  // 기상청 API 재호출 주기 (ms) = 10분 (과호출 방지)

// ══════════════════════════════════════════════════════════════


// ── 기상청 API 서버 정보 ─────────────────────────────────────────
// HTTPS(443)가 아닌 HTTP(80)를 사용합니다.
// UNO R4의 WiFiClient는 평문 HTTP만 지원하므로 HTTP/1.0으로 요청합니다.
static const char* API_HOST = "apis.data.go.kr"; // 공공데이터포털 API 서버 호스트
static const int   API_PORT = 80;                 // HTTP 기본 포트


// ── 전역 변수 ────────────────────────────────────────────────────
ArduinoLEDMatrix matrix;          // LED 매트릭스 객체

float currentTemp      = 0.0f;   // 마지막으로 성공적으로 조회한 기온(°C)
bool  tempValid        = false;  // currentTemp 값이 유효한지 여부 (API 호출 성공 전: false)
unsigned long lastTempUpdate = 0; // 마지막 온도 조회 시각 (millis() 기준, 단위: ms)


// ──────────────────────────────────────────────────────────────
// [함수] connectWiFi — WiFi 네트워크에 연결
// ──────────────────────────────────────────────────────────────
// 이미 연결되어 있으면 즉시 반환합니다.
// 최대 12초(500ms × 24회) 동안 연결을 시도하며, 실패해도 재부팅하지 않습니다.
// ──────────────────────────────────────────────────────────────
void connectWiFi() {
    // 이미 연결된 경우 재연결 불필요
    if (WiFi.status() == WL_CONNECTED) return;

    Serial.print("WiFi 연결 중 [");
    Serial.print(WIFI_SSID);
    Serial.print("] ");

    // SSID와 비밀번호로 연결 시작
    WiFi.begin(WIFI_SSID, WIFI_PASS);

    // 500ms 간격으로 최대 24회(12초) 상태 확인
    for (int i = 0; i < 24 && WiFi.status() != WL_CONNECTED; i++) {
        delay(500);
        Serial.print(".");  // 진행 상황 시리얼 출력
    }

    if (WiFi.status() == WL_CONNECTED) {
        Serial.print("\n연결 성공! IP: ");
        Serial.println(WiFi.localIP()); // 할당받은 IP 주소 출력
    } else {
        // 실패해도 프로그램은 계속 진행 (loop에서 재시도)
        Serial.println("\n연결 실패 — 이후 재시도합니다.");
    }
}


// ──────────────────────────────────────────────────────────────
// [함수] syncRTCfromNTP — NTP 서버에서 시각을 받아 RTC에 설정
// ──────────────────────────────────────────────────────────────
// WiFi.getTime()은 UNO R4 WiFi 펌웨어 내장 NTP 클라이언트를 사용합니다.
// UTC 기준 Unix epoch(초)를 반환하므로, KST(+9시간)로 변환 후 RTC에 씁니다.
// 최대 10초(1초 × 10회) 재시도하며, 실패 시 수동 설정 시각을 유지합니다.
// ──────────────────────────────────────────────────────────────
void syncRTCfromNTP() {
    Serial.print("NTP 동기화 중");

    unsigned long epoch = 0; // UTC Unix epoch (초)

    // 1초 간격으로 최대 10회 NTP 조회 시도
    for (int i = 0; i < 10; i++) {
        epoch = WiFi.getTime(); // 성공 시 0이 아닌 epoch 반환
        if (epoch != 0) break;
        delay(1000);
        Serial.print(".");
    }

    if (epoch == 0) {
        // NTP 실패: setup()에서 설정한 임시 시각으로 RTC가 계속 동작
        Serial.println("\nNTP 실패 — RTC를 수동 시각으로 유지합니다.");
        return;
    }

    // UTC epoch → KST(UTC+9) 변환: 9시간 = 9 × 3600 초
    time_t kst = (time_t)(epoch + 9UL * 3600UL);

    // gmtime()으로 struct tm 분해 (이미 KST offset이 적용된 값을 UTC로 해석)
    struct tm* t = gmtime(&kst);

    // RTCTime 객체 생성 후 RTC에 설정
    RTCTime rtcTime(
        t->tm_mday,                    // 일 (1~31)
        (Month)(t->tm_mon + 1),        // 월 (tm_mon은 0-based → 1-based로 변환)
        t->tm_year + 1900,             // 년 (tm_year는 1900년 기준 offset)
        t->tm_hour, t->tm_min, t->tm_sec, // 시·분·초
        DayOfWeek::MONDAY,             // 요일: 표시에 사용하지 않으므로 고정값 사용
        SaveLight::SAVING_TIME_INACTIVE // 서머타임 미적용
    );
    RTC.setTime(rtcTime);

    // 동기화 결과를 시리얼로 출력
    Serial.print("\nNTP 동기화 완료: ");
    Serial.print(t->tm_year + 1900); Serial.print("-");
    Serial.print(t->tm_mon + 1);     Serial.print("-");
    Serial.print(t->tm_mday);        Serial.print(" ");
    Serial.print(t->tm_hour);        Serial.print(":");
    Serial.print(t->tm_min);         Serial.print(":");
    Serial.print(t->tm_sec);         Serial.println(" KST");
}


// ──────────────────────────────────────────────────────────────
// [함수] fetchTemperature — 기상청 초단기실황 API로 현재 기온 조회
// ──────────────────────────────────────────────────────────────
// 반환값: true = 성공 (currentTemp, tempValid, lastTempUpdate 갱신)
//         false = 실패 (currentTemp 변경 없음)
//
// API: 공공데이터포털 기상청_단기예보 조회서비스 → getUltraSrtNcst
//   - 초단기실황은 매 정시 + 약 10분 후에 갱신됩니다.
//   - 현재 분이 10 미만이면 직전 시간의 데이터를 요청합니다.
//   - 응답 JSON에서 category == "T1H" (기온) 항목 값을 추출합니다.
// ──────────────────────────────────────────────────────────────
bool fetchTemperature() {
    // WiFi가 끊겼으면 재연결 시도
    if (WiFi.status() != WL_CONNECTED) {
        connectWiFi();
        if (WiFi.status() != WL_CONNECTED) return false; // 재연결도 실패 시 종료
    }

    // ── base_date / base_time 계산 ────────────────────────────
    RTCTime now;
    RTC.getTime(now); // 현재 RTC 시각 읽기

    int yr = now.getYear();
    int mo = (int)now.getMonth();
    int dy = now.getDayOfMonth();
    int hr = now.getHour();
    int mn = now.getMinutes();

    // 초단기실황은 매 정시 10분 후에 제공됨
    // 현재 분이 10 미만이면 아직 해당 시간 데이터가 없으므로 직전 시간 사용
    if (mn < 10) {
        hr--;
        if (hr < 0) {  // 자정 이전 → 전날 23시로 롤백
            hr = 23;
            dy--;
            if (dy < 1) { // 1일 이전 → 전월 말일로 롤백
                mo--;
                if (mo < 1) { mo = 12; yr--; } // 1월 이전 → 전년 12월로 롤백

                // 각 월의 말일 계산 (윤년 고려)
                int lastDay[] = {0, 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
                if ((yr % 4 == 0 && yr % 100 != 0) || yr % 400 == 0) lastDay[2] = 29; // 윤년: 2월 = 29일
                dy = lastDay[mo];
            }
        }
    }

    // API 요청에 필요한 날짜·시각 문자열 생성 (예: "20260326", "1200")
    char baseDate[9], baseTime[5];
    snprintf(baseDate, sizeof(baseDate), "%04d%02d%02d", yr, mo, dy);
    snprintf(baseTime, sizeof(baseTime), "%02d00", hr); // 항상 정시(분=00)

    // ── HTTP GET 경로 조합 ────────────────────────────────────
    // 경로에 서비스키, 날짜·시각, 격자 좌표를 쿼리스트링으로 포함
    char path[512];
    snprintf(path, sizeof(path),
        "/1360000/VilageFcstInfoService_2.0/getUltraSrtNcst"
        "?serviceKey=%s"
        "&pageNo=1&numOfRows=10&dataType=JSON"  // JSON 형식으로 최대 10개 항목 요청
        "&base_date=%s&base_time=%s"
        "&nx=%d&ny=%d",
        API_KEY, baseDate, baseTime, NX, NY);

    Serial.print("[API] GET ");
    Serial.print(baseDate); Serial.print(" "); Serial.println(baseTime);

    // ── TCP 연결 및 HTTP 요청 전송 ────────────────────────────
    WiFiClient client;
    if (!client.connect(API_HOST, API_PORT)) {
        Serial.println("[API] 서버 연결 실패");
        return false;
    }

    // HTTP/1.0으로 요청 (chunked 인코딩 없이 바디를 한 번에 수신하기 위해)
    client.print("GET ");  client.print(path); client.println(" HTTP/1.0");
    client.print("Host: "); client.println(API_HOST);
    client.println("Connection: close"); // 응답 후 서버가 연결 종료하도록 지시
    client.println();                    // 헤더 종료 빈 줄

    // ── HTTP 응답 헤더 스킵 ───────────────────────────────────
    // 빈 줄(\r 또는 빈 String)이 나올 때까지 한 줄씩 읽어 헤더를 건너뜀
    unsigned long timeout = millis() + 8000UL; // 헤더 수신 타임아웃: 8초
    while (client.connected() && millis() < timeout) {
        String line = client.readStringUntil('\n');
        if (line == "\r" || line == "") break; // 빈 줄 = 헤더 끝
    }

    // ── HTTP 응답 바디 수집 ───────────────────────────────────
    String body = "";
    body.reserve(1024); // 메모리 단편화 방지를 위해 미리 공간 예약
    timeout = millis() + 6000UL; // 바디 수신 타임아웃: 6초

    while ((client.connected() || client.available()) && millis() < timeout) {
        while (client.available()) {
            body += (char)client.read();
            timeout = millis() + 2000UL; // 데이터가 들어올 때마다 타임아웃 연장 (스트리밍 대응)
        }
    }
    client.stop(); // TCP 연결 명시적 종료

    if (body.isEmpty()) {
        Serial.println("[API] 응답 없음");
        return false;
    }

    // ── JSON 파싱 ─────────────────────────────────────────────
    // ArduinoJson 버전에 따라 문서 객체 타입이 다름
#if ARDUINOJSON_VERSION_MAJOR >= 7
    JsonDocument doc;              // v7: 동적 할당 (크기 자동 결정)
#else
    StaticJsonDocument<2048> doc;  // v6: 스택에 2048바이트 고정 할당
#endif

    DeserializationError err = deserializeJson(doc, body);
    if (err) {
        Serial.print("[API] JSON 파싱 오류: ");
        Serial.println(err.c_str()); // 오류 원인 출력 (예: IncompleteInput, NoMemory)
        return false;
    }

    // ── API 응답 코드 확인 ────────────────────────────────────
    // resultCode "00" = 정상, 그 외는 오류 (예: "03" = 서비스키 오류)
    const char* resultCode = doc["response"]["header"]["resultCode"];
    if (resultCode && strcmp(resultCode, "00") != 0) {
        Serial.print("[API] 오류 코드: ");
        Serial.println(resultCode);
        return false;
    }

    // ── items 배열에서 기온(T1H) 항목 추출 ───────────────────
    // 초단기실황 응답에는 T1H(기온), RN1(강수량), WSD(풍속) 등 여러 항목이 포함됨
    JsonArray items = doc["response"]["body"]["items"]["item"].as<JsonArray>();
    for (JsonObject item : items) {
        const char* cat = item["category"]; // 항목 구분 코드
        if (cat && strcmp(cat, "T1H") == 0) {
            // T1H 항목 발견: obsrValue(실황값)를 float으로 읽어 전역 변수에 저장
            currentTemp    = item["obsrValue"].as<float>();
            tempValid      = true;           // 유효한 온도 값이 있음을 표시
            lastTempUpdate = millis();       // 마지막 갱신 시각 기록

            Serial.print("[API] 현재 기온: ");
            Serial.print(currentTemp, 1);   // 소수점 1자리로 출력
            Serial.println(" °C");
            return true;
        }
    }

    // T1H 항목이 없을 경우 (예상치 못한 응답 구조)
    Serial.println("[API] T1H 항목 없음 — 응답 바디:");
    Serial.println(body.substring(0, 300)); // 앞 300자만 출력하여 메모리 절약
    return false;
}


// ──────────────────────────────────────────────────────────────
// [함수] scrollText — LED 매트릭스에 텍스트를 오른→왼 방향으로 스크롤
// ──────────────────────────────────────────────────────────────
// 인자: text — 표시할 ASCII 문자열
// 스크롤이 완전히 끝날 때까지 블로킹(delay)합니다.
//
// 스크롤 소요 시간 계산:
//   Font_5x7 기준으로 문자 1개 = 5px 너비 + 1px 간격 = 6px
//   전체 이동 거리 = 텍스트 길이(px) + 매트릭스 너비(12px) + 여유(12px)
//   소요 시간(ms) = 총 이동 거리(px) × SCROLL_SPEED(ms/px)
// ──────────────────────────────────────────────────────────────
void scrollText(const char* text) {
    int len = strlen(text); // 문자열 길이 (문자 수)

    // 스크롤이 화면을 완전히 벗어날 때까지의 소요 시간 계산
    // 오버플로 방지를 위해 unsigned long 캐스팅
    unsigned long duration = (unsigned long)(len * 6 + 24) * (unsigned long)SCROLL_SPEED;

    // LED 매트릭스 드로잉 시작
    matrix.beginDraw();
    matrix.stroke(0xFFFFFFFF);           // 픽셀 색상: 흰색(최대 밝기)
    matrix.textScrollSpeed(SCROLL_SPEED); // 스크롤 속도 설정
    matrix.textFont(Font_5x7);            // 5×7 픽셀 폰트 사용
    matrix.beginText(0, 1, 0xFFFFFF);    // 텍스트 시작 위치: (x=0, y=1), 색상: 흰색
    matrix.println(text);                 // 출력할 텍스트 버퍼에 추가
    matrix.endText(SCROLL_LEFT);          // 왼쪽 방향으로 스크롤 시작
    matrix.endDraw();                     // 드로잉 종료 및 렌더링 적용

    // 스크롤 완료까지 대기 (비동기 API가 없으므로 계산된 시간만큼 블로킹)
    delay(duration);
}


// ──────────────────────────────────────────────────────────────
// [함수] setup — 보드 초기화 (전원 인가 또는 리셋 시 1회 실행)
// ──────────────────────────────────────────────────────────────
void setup() {
    Serial.begin(115200); // 시리얼 통신 시작 (디버깅용, 115200 baud)
    matrix.begin();       // LED 매트릭스 초기화
    RTC.begin();          // 내장 RTC 초기화

    // NTP 동기화 전 대비용 임시 초기 시각 설정
    // (NTP 실패 시 이 값으로 RTC가 동작하므로 현재 날짜에 맞게 수정 권장)
    RTCTime tmp(26, Month::MARCH, 2026, 12, 0, 0,
                DayOfWeek::THURSDAY, SaveLight::SAVING_TIME_INACTIVE);
    RTC.setTime(tmp);

    connectWiFi();      // WiFi 연결
    syncRTCfromNTP();   // WiFi 연결 후 RTC를 NTP 시각으로 보정
    fetchTemperature(); // 첫 기온 조회 (tempValid = true가 되면 이후 loop에서 표시 가능)

    Serial.println("=== 준비 완료 — 30초 간격으로 표시합니다 ===");
}


// ──────────────────────────────────────────────────────────────
// [함수] loop — 메인 루프 (setup 완료 후 무한 반복)
// ──────────────────────────────────────────────────────────────
// 한 사이클 흐름:
//   1. 필요 시 온도 재조회 (10분 경과 또는 아직 조회 성공 없음)
//   2. RTC에서 현재 시각 읽기
//   3. 시각·온도·인사말 순서로 LED 매트릭스에 스크롤 표시
//   4. 사이클 시작부터 30초가 될 때까지 대기
// ──────────────────────────────────────────────────────────────
void loop() {
    unsigned long cycleStart = millis(); // 현재 사이클 시작 시각 기록

    // 온도 재조회 조건: 아직 성공한 적 없거나 마지막 조회 후 10분 경과
    if (!tempValid || (millis() - lastTempUpdate) >= TEMP_UPDATE_INTERVAL) {
        fetchTemperature();
    }

    // 현재 RTC 시각 읽기
    RTCTime now;
    RTC.getTime(now);
    int h = now.getHour();     // 시 (0~23)
    int m = now.getMinutes();  // 분 (0~59)
    int s = now.getSeconds();  // 초 (0~59)

    // 디버깅용 시리얼 출력: 현재 시각과 기온
    Serial.print("[");
    Serial.print(h); Serial.print(":");
    Serial.print(m); Serial.print(":");
    Serial.print(s); Serial.print("]  ");
    if (tempValid) {
        Serial.print(currentTemp, 1); Serial.println(" °C");
    } else {
        Serial.println("온도 정보 없음");
    }

    // ── LED 매트릭스 스크롤 표시 ─────────────────────────────
    char buf[48]; // 표시할 문자열을 담는 임시 버퍼 (48바이트로 충분)

    // 1. 시각 표시: " TIME 12:34:56 "
    snprintf(buf, sizeof(buf), " TIME %02d:%02d:%02d ", h, m, s);
    scrollText(buf); // 스크롤 완료까지 블로킹

    // 2. 온도 표시: " TEMP 25.3C " 또는 온도 조회 실패 시 " TEMP --.--C "
    if (tempValid) {
        snprintf(buf, sizeof(buf), " TEMP %.1fC ", currentTemp); // 소수점 1자리
    } else {
        snprintf(buf, sizeof(buf), " TEMP --.--C "); // 미조회 상태 표시
    }
    scrollText(buf);

    // 3. 인사말 표시 (고정 문자열)
    scrollText(" HAVE A NICE DAY! ");

    // ── 30초 주기 맞추기 ─────────────────────────────────────
    // 스크롤에 소요된 시간을 제외하고 남은 시간만큼 대기
    long remaining = (long)REPEAT_INTERVAL - (long)(millis() - cycleStart);
    if (remaining > 0) {
        delay(remaining); // 남은 시간 대기 (스크롤이 30초를 초과하면 즉시 다음 사이클)
    }
}
