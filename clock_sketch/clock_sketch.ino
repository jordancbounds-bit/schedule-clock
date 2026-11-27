#include <WiFi.h>
#include <Wire.h>
#include <time.h>
#include <math.h>
#include "PCA9557.h"
#include "gfx_conf.h"
#include "images.h"

// ==========================================
// 1. ENTER YOUR WI-FI CREDENTIALS HERE
// ==========================================
const char* ssid     = "watchtower_bou";
const char* password = "moogiewoogieboogie72";

// Eastern Time (EST/EDT automatic DST)
const char* ntpServer = "pool.ntp.org";
const char* tzInfo    = "EST5EDT,M3.2.0,M11.1.0";

// ==========================================
// 2. NIGHTTIME DIMMING & CLOCK GEOMETRY
// ==========================================
const int DIM_START_HOUR   = 20;  // 8:00 PM
const int DIM_END_HOUR     = 6;   // 6:30 AM
const int DIM_END_MINUTE   = 30;
const int DAY_BRIGHTNESS   = 255; // 100%
const int NIGHT_BRIGHTNESS = 38;  // ~15%

// Clock hand pivot center (400, 240 is dead-center of 800x480)
const int CLOCK_CX = 400;
const int CLOCK_CY = 240;

PCA9557 Out;
LGFX_Sprite canvas(&lcd);

int last_min = -1;
bool holidayMode = false;
int previewIndex = -1; // -1 = normal auto mode, 0..5 = previewing specific face
unsigned long previewStartMs = 0;
unsigned long lastTouchMs = 0;

void updateBacklight(struct tm* timeinfo) {
  if (timeinfo == nullptr) {
    ledcWrite(0, DAY_BRIGHTNESS);
    return;
  }
  int h = timeinfo->tm_hour;
  int m = timeinfo->tm_min;
  bool isNight = (h >= DIM_START_HOUR) || (h < DIM_END_HOUR) || (h == DIM_END_HOUR && m < DIM_END_MINUTE);
  ledcWrite(0, isNight ? NIGHT_BRIGHTNESS : DAY_BRIGHTNESS);
}

void drawThickHand(int cx, int cy, float angle_rad, int length, int thickness, uint32_t color) {
  int ex = cx + cos(angle_rad) * length;
  int ey = cy + sin(angle_rad) * length;

  float dx = (ex - cx);
  float dy = (ey - cy);
  float steps = max(abs(dx), abs(dy));
  if (steps < 1) steps = 1;
  float x_inc = dx / steps;
  float y_inc = dy / steps;

  float x = cx;
  float y = cy;
  int r = thickness / 2;
  for (int i = 0; i <= (int)steps; i++) {
    canvas.fillCircle((int)x, (int)y, r, color);
    x += x_inc;
    y += y_inc;
  }
}

void drawScheduleClock(struct tm* timeinfo) {
  const uint8_t* imgPtr = school_am_png;
  uint32_t imgLen = school_am_len;
  const char* badgeText = nullptr;

  if (previewIndex >= 0) {
    switch (previewIndex) {
      case 0: imgPtr = school_am_png;  imgLen = school_am_len;  badgeText = "PREVIEW: SCHOOL AM";  break;
      case 1: imgPtr = school_pm_png;  imgLen = school_pm_len;  badgeText = "PREVIEW: SCHOOL PM";  break;
      case 2: imgPtr = weekend_am_png; imgLen = weekend_am_len; badgeText = "PREVIEW: WEEKEND AM"; break;
      case 3: imgPtr = weekend_pm_png; imgLen = weekend_pm_len; badgeText = "PREVIEW: WEEKEND PM"; break;
      case 4: imgPtr = holiday_am_png; imgLen = holiday_am_len; badgeText = "PREVIEW: HOLIDAY AM"; break;
      case 5: imgPtr = holiday_pm_png; imgLen = holiday_pm_len; badgeText = "PREVIEW: HOLIDAY PM"; break;
    }
  } else if (timeinfo != nullptr) {
    bool isWeekend = (timeinfo->tm_wday == 0 || timeinfo->tm_wday == 6);
    bool isPM      = (timeinfo->tm_hour >= 12);

    if (holidayMode) {
      imgPtr = isPM ? holiday_pm_png : holiday_am_png;
      imgLen = isPM ? holiday_pm_len : holiday_am_len;
      badgeText = "HOLIDAY SCHEDULE";
    } else if (isWeekend) {
      imgPtr = isPM ? weekend_pm_png : weekend_am_png;
      imgLen = isPM ? weekend_pm_len : weekend_am_len;
    } else {
      imgPtr = isPM ? school_pm_png : school_am_png;
      imgLen = isPM ? school_pm_len : school_am_len;
    }
  }

  canvas.fillScreen(0xF8FAFCU);
  canvas.drawJpg(imgPtr, imgLen, 0, 0);

  // Subtle status badge when Holiday Mode or Touch Preview is active
  if (badgeText != nullptr) {
    canvas.fillRoundRect(16, 14, 230, 30, 8, 0x0F172AU);
    canvas.setTextDatum(MC_DATUM);
    canvas.setTextColor(0xFFFFFFU);
    canvas.setFont(&fonts::FreeSansBold9pt7b);
    canvas.drawString(badgeText, 131, 29);
  }

  float min = 0;
  float hr  = 0;
  if (timeinfo != nullptr) {
    min = timeinfo->tm_min;
    hr  = (timeinfo->tm_hour % 12) + (min / 60.0);
  }

  float hr_ang  = (hr * 30.0 - 90.0) * DEG_TO_RAD;
  float min_ang = (min * 6.0 - 90.0) * DEG_TO_RAD;

  drawThickHand(CLOCK_CX, CLOCK_CY, hr_ang, 115, 10, 0x0F172AU);
  drawThickHand(CLOCK_CX, CLOCK_CY, min_ang, 165, 6, 0x334155U);

  canvas.fillCircle(CLOCK_CX, CLOCK_CY, 10, 0x0F172AU);
  canvas.fillCircle(CLOCK_CX, CLOCK_CY, 4, 0xFFFFFFU);

  canvas.pushSprite(0, 0);
}

void setup() {
  Serial.begin(115200);

  pinMode(38, OUTPUT);
  digitalWrite(38, LOW);
  delay(20);
  digitalWrite(38, HIGH);
  delay(20);

  Wire.begin(19, 20);
  Out.reset();
  Out.setMode(IO_OUTPUT);
  Out.setState(IO0, IO_LOW);
  Out.setState(IO1, IO_LOW);
  delay(20);
  Out.setState(IO0, IO_HIGH);
  delay(100);
  Out.setMode(IO1, IO_INPUT);

  // Setup PWM brightness control on GPIO2 for nighttime dimming
  ledcSetup(0, 1220, 8);
  ledcAttachPin(2, 0);
  ledcWrite(0, DAY_BRIGHTNESS);

  lcd.begin();
  lcd.fillScreen(TFT_BLACK);
  delay(200);

  // Initialize capacitive touch screen (GT911)
  touch_init();

  canvas.setPsram(true);
  canvas.setColorDepth(16);
  canvas.createSprite(800, 480);

  drawScheduleClock(nullptr);

  WiFi.begin(ssid, password);
  configTzTime(tzInfo, ntpServer);
}

void loop() {
  struct tm timeinfo;
  bool hasTime = getLocalTime(&timeinfo, 10);

  // 1-Tap Cycle on Touch-Down: 6 Previews -> Holiday Mode ON -> Normal Schedule
  static bool wasTouched = false;
  bool isTouchedNow = touch_touched();
  unsigned long nowMs = millis();

  if (isTouchedNow && !wasTouched && (nowMs - lastTouchMs > 300)) {
    lastTouchMs = nowMs;
    if (holidayMode) {
      // Currently locked in Holiday Mode -> tap returns to Normal Live Schedule
      holidayMode = false;
      previewIndex = -1;
    } else if (previewIndex < 5) {
      // Cycle through previews 0..5 (School AM -> Holiday PM)
      previewIndex++;
      previewStartMs = nowMs;
    } else {
      // After 6th preview -> lock ON Holiday Schedule
      previewIndex = -1;
      holidayMode = true;
    }
    drawScheduleClock(hasTime ? &timeinfo : nullptr);
  }
  wasTouched = isTouchedNow;

  // Auto-exit preview mode after 10 seconds
  if (previewIndex >= 0 && (millis() - previewStartMs > 10000)) {
    previewIndex = -1;
    drawScheduleClock(hasTime ? &timeinfo : nullptr);
  }

  // Normal once-per-minute update & nighttime dimming check
  if (hasTime && timeinfo.tm_min != last_min) {
    last_min = timeinfo.tm_min;
    updateBacklight(&timeinfo);
    if (previewIndex < 0) {
      drawScheduleClock(&timeinfo);
    }
  }

  delay(20);
}
