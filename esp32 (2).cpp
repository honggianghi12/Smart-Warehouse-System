#include <Arduino.h>
#include <Wire.h>
#include <DHT.h>
#include <Adafruit_SSD1306.h>
#include <Adafruit_GFX.h>
#include <RtcDS3231.h>

// ===== Chân kết nối =====
#define DO_PIN     34
#define AO_PIN     35
#define DHT_PIN    4
#define DHT_TYPE   DHT11
#define OLED_RESET -1

#define TRIG_PIN  14
#define ECHO_PIN  27
#define LED_GREEN_PIN  25
#define LED_YELLOW_PIN 26
#define LED_RED_PIN    33

DHT dht(DHT_PIN, DHT_TYPE);

// ===== I2C riêng cho OLED + DS3231 =====
TwoWire customWire(0);  // SDA = 19, SCL = 18
#define SDA_PIN 19
#define SCL_PIN 18

// ===== OLED SSD1306 =====
#define SCREEN_WIDTH 128
#define SCREEN_HEIGHT 64
Adafruit_SSD1306 display(SCREEN_WIDTH, SCREEN_HEIGHT, &customWire, OLED_RESET);

// ===== DS3231 (thư viện Makuna) =====
RtcDS3231<TwoWire> rtc(customWire);

// ===== Biến thời gian cửa mở =====
RtcDateTime doorOpenTime;
bool isDoorJustOpened = false;
unsigned long doorDisplayStart = 0;
const unsigned long doorDisplayDuration = 30000; // 30 giây

// ===== DHT update timing =====
unsigned long lastDHTUpdate = 0;
const unsigned long dhtInterval = 2000;

// ===== Gas state =====
bool isGasDetected = false;

// ===== UART buffer =====
String uartBuffer = "";

// ===== HC-SR04 =====
float distanceCm = 0;
const float MAX_DISTANCE = 20.0; // Chiều ngang kho tối đa 120cm (chỉnh theo kho thực tế)

void setup() {
  Serial.begin(9600);
  Serial2.begin(9600, SERIAL_8N1, 21, 22); // RX, TX UART

  pinMode(DO_PIN, INPUT);
  delay(5000); // MQ2 warm-up

  dht.begin();

  // ===== I2C khởi tạo =====
  customWire.begin(SDA_PIN, SCL_PIN);

  // ===== OLED init =====
  if (!display.begin(SSD1306_SWITCHCAPVCC, 0x3C)) {
    Serial.println("OLED not found!");
    while (true);
  }

  // ===== RTC init =====
rtc.Begin();

// ⚠️ ÉP cập nhật lại thời gian 1 lần (chính xác thời điểm biên dịch)
// RtcDateTime currentTime(__DATE__, __TIME__);
// rtc.SetDateTime(currentTime);

Serial.println("Đã cập nhật lại thời gian!");
RtcDateTime now = rtc.GetDateTime();
Serial.printf("RTC: %02d:%02d:%02d %02d/%02d/%04d\n",
              now.Hour(), now.Minute(), now.Second(),
              now.Day(), now.Month(), now.Year());


  display.clearDisplay();
  display.setTextSize(1);
  display.setTextColor(SSD1306_WHITE);
  display.setCursor(0, 0);
  display.println("OLED & RTC Ready");
  display.display();
  delay(1000);

  // ===== Khởi tạo chân HC-SR04 + LED =====
  pinMode(TRIG_PIN, OUTPUT);
  pinMode(ECHO_PIN, INPUT);
  pinMode(LED_GREEN_PIN, OUTPUT);
  pinMode(LED_YELLOW_PIN, OUTPUT);
  pinMode(LED_RED_PIN, OUTPUT);

  digitalWrite(LED_GREEN_PIN, LOW);
  digitalWrite(LED_YELLOW_PIN, LOW);
  digitalWrite(LED_RED_PIN, LOW);
}

float readDistanceCM() {
  digitalWrite(TRIG_PIN, LOW);
  delayMicroseconds(2);
  digitalWrite(TRIG_PIN, HIGH);
  delayMicroseconds(10);
  digitalWrite(TRIG_PIN, LOW);

  long duration = pulseIn(ECHO_PIN, HIGH, 30000); // timeout 30ms
  if (duration == 0) {
    return -1; // lỗi đo
  }

  float distance = duration * 0.034 / 2; // cm
  return distance;
}

void updateWarehouseStatus() {
  distanceCm = readDistanceCM();
  if (distanceCm < 0) {
    Serial.println("Loi cam bien khoang cach");
    return;
  }

  float fillRatio = 1.0 - (distanceCm / MAX_DISTANCE); // 0.0 -> 1.0 (càng gần thì đầy)

  if (fillRatio < 0.33) {
    digitalWrite(LED_GREEN_PIN, HIGH);
    digitalWrite(LED_YELLOW_PIN, LOW);
    digitalWrite(LED_RED_PIN, LOW);
    Serial.println("Kho còn ít hàng (LED xanh)");
  }
  else if (fillRatio < 0.66) {
    digitalWrite(LED_GREEN_PIN, LOW);
    digitalWrite(LED_YELLOW_PIN, HIGH);
    digitalWrite(LED_RED_PIN, LOW);
    Serial.println("Kho trung bình (LED vàng)");
  }
  else {
    digitalWrite(LED_GREEN_PIN, LOW);
    digitalWrite(LED_YELLOW_PIN, LOW);
    digitalWrite(LED_RED_PIN, HIGH);
    Serial.println("Kho gần đầy (LED đỏ)");
  }
}

void loop() {
  static unsigned long lastWarehouseUpdate = 0;
  static unsigned long lastDHTRead = 0;

  // ===== GAS MQ2 =====
  int gasDigital = digitalRead(DO_PIN);
  int gasAnalog = analogRead(AO_PIN);

  bool gasNow = (gasDigital == LOW || gasAnalog > 800);
  if (gasNow != isGasDetected) {
    isGasDetected = gasNow;
    Serial2.println(isGasDetected ? "GAS_ON" : "GAS_OFF");
    Serial.println(isGasDetected ? "Sending GAS_ON" : "Sending GAS_OFF");
  }

  // ===== Nhận lệnh từ ESP chính =====
  while (Serial2.available()) {
    char c = Serial2.read();
    if (c == '\n') {
      uartBuffer.trim();
      if (uartBuffer.length() > 0) {
        Serial.print("Received: ");
        Serial.println(uartBuffer);

        if (uartBuffer == "DOOR_OPEN") {
          doorOpenTime = rtc.GetDateTime();
          isDoorJustOpened = true;
          doorDisplayStart = millis();
          Serial.println("Cửa mở - cập nhật thời gian");

          // Gửi ngược thời gian mở cửa cho ESP chính
          char buffer[50];
          snprintf(buffer, sizeof(buffer), "TIME_OPEN:%02d:%02d:%02d %02d/%02d/%04d",
                   doorOpenTime.Hour(), doorOpenTime.Minute(), doorOpenTime.Second(),
                   doorOpenTime.Day(), doorOpenTime.Month(), doorOpenTime.Year());
          Serial2.println(buffer);
          Serial.println(buffer);
        } else {
          Serial.println("Unknown command: " + uartBuffer);
        }
      }
      uartBuffer = "";
    } else {
      if (uartBuffer.length() < 50) {
        uartBuffer += c;
      } else {
        uartBuffer = ""; // chống quá dài gây lỗi
      }
    }
  }

  // ===== Reset hiển thị cửa mở sau 30 giây =====
  if (isDoorJustOpened && millis() - doorDisplayStart > doorDisplayDuration) {
    isDoorJustOpened = false;
  }

  // ===== Update warehouse status mỗi 200ms =====
  if (millis() - lastWarehouseUpdate > 200) {
    lastWarehouseUpdate = millis();
    updateWarehouseStatus();
  }

  // ===== DHT và OLED update mỗi 2s =====
  if (millis() - lastDHTRead > dhtInterval) {
    lastDHTRead = millis();

    float temp = dht.readTemperature();
    float humi = dht.readHumidity();

    if (isnan(temp) || isnan(humi)) {
      Serial.println("Failed to read from DHT sensor");
      return;
    }

    display.clearDisplay();
    display.setTextSize(1);
    display.setTextColor(SSD1306_WHITE);

    RtcDateTime now = rtc.GetDateTime();

    // Dòng 1: Giờ
    display.setCursor(0, 0);
    char timeStr[30];
    snprintf(timeStr, sizeof(timeStr), "Gio: %02d:%02d:%02d",
             now.Hour(), now.Minute(), now.Second());
    display.println(timeStr);

    // Dòng 2: Ngày
    char dateStr[30];
    snprintf(dateStr, sizeof(dateStr), "Ngay: %02d/%02d/%04d",
             now.Day(), now.Month(), now.Year());
    display.println(dateStr);

    // Dòng 3: Nhiệt độ
    display.print("Nhiet do: ");
    display.print(temp);
    display.println(" C");

    // Dòng 4: Độ ẩm
    display.print("Do am: ");
    display.print(humi);
    display.println(" %");

    // Dòng 5: Cửa mở (nếu có)
    if (isDoorJustOpened) {
      char doorStr[30];
      snprintf(doorStr, sizeof(doorStr), "Cua mo: %02d:%02d:%02d",
           doorOpenTime.Hour(), doorOpenTime.Minute(), doorOpenTime.Second());
      display.println(doorStr);
    }

display.display();
  }
}
