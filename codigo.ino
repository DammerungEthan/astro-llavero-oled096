// ╔══════════════════════════════════════════════════════════════╗
// ║  CENTRO DE JUEGOS Y CIENCIA - ESP32                          ║
// ╚══════════════════════════════════════════════════════════════╝

// ╔══════════════════════════════════════════════════════════════╗
// ║  CONFIGURACION: tus ajustes estan aqui                       ║
// ╚══════════════════════════════════════════════════════════════╝
#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include <Preferences.h>
#include <esp_timer.h>

#define USE_NTP 1          // 1 = hora y fecha por WiFi
#if USE_NTP
#include <WiFi.h>
#include <time.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#endif

// ── Pantalla ──
#define SCREEN_WIDTH  128
#define SCREEN_HEIGHT 64
#define OLED_RESET    -1
#define OLED_ADDRESS  0x3C
#define PIN_SDA       6
#define PIN_SCL       7

// ── Botones ──
#define BTN_UP   1
#define BTN_DOWN 0
#define BTN_FIRE 3

// ── WiFi y ubicacion ──
const char* WIFI_SSID = "NOMBRE_DE_TU_WIFI";   //======================================== WIFI ========================================================================
const char* WIFI_PASS = "CONTRASEÑA";
const double LAT_DEG  = 6.2442;
const double LON_DEG  = -75.5812;   // este (+) / oeste (-)
const double TZ_HOURS = -5.0;      // zona horaria respecto a UTC

// ── Records (agrega una clave por cada juego nuevo) ──
const char* hiKeys[] = {"hi", "hp", "hr", "hk"};
const int NUM_RECORDS = sizeof(hiKeys) / sizeof(hiKeys[0]);

Adafruit_SSD1306 display(SCREEN_WIDTH, SCREEN_HEIGHT, &Wire, OLED_RESET);
Preferences prefs;

// ╔══════════════════════════════════════════════════════════════╗
// ║  TIPOS DE DATOS                                              ║
// ╚══════════════════════════════════════════════════════════════╝

//   TIPOS (todos arriba para evitar errores de prototipos)
enum AppState { S_STANDBY, S_MENU, S_SHOOTER, S_PONG, S_RUNNER, S_KART, S_EQUATIONS, S_OVER, S_CAL, S_INFO, S_SOLAR, S_MORSE, S_TABLA, S_NEWS, S_LAUNCH };
enum Mood { M_NORMAL, M_HAPPY, M_TIRED, M_ANGRY, M_SLEEP, M_WIDE };

struct Bullet   { int x; int y; int8_t vy; bool active; };
struct Enemy    { float x, y, baseY, phase; uint8_t type, hp; bool active; };
struct PowerUp  { float x; int y; char kind; bool active; };
struct Particle { float x, y, vx, vy; uint8_t life; };
struct Star     { float x; uint8_t y; float spd; };
struct Obstacle { float x; uint8_t w, h; bool active; };
struct Equation { const char* f; const char* solution; };
struct HEvent    { uint8_t m, d; int16_t y; const char* t; };
struct AstroFix  { uint8_t m, d; const char* t; };
struct EclipseEv { int16_t y; uint8_t m, d; const char* t; };
struct DayInfo {
  double elong, age;
  int illum;
  uint8_t phaseIdx;
  bool sunOk;
  int rise, set;
  char phaseEvt[24];
  const char* eclipse;
  const char* yearly;
  const HEvent* hist;
  bool exact;
  int doy;
};

struct Pantalla {
  AppState id;
  const char* menu;                  // nombre en el menu (nullptr = no aparece)
  void (*abrir)();                   // al elegirla en el menu
  void (*botones)(unsigned long);    // en cada vuelta del loop
  void (*dibujar)(unsigned long);    // a ~30 fps
  unsigned long reposo;              // ms sin tocar nada (0 = nunca)
  uint8_t opciones;
};

// ╔══════════════════════════════════════════════════════════════╗
// ║  VARIABLES GENERALES                                         ║
// ╚══════════════════════════════════════════════════════════════╝

// ---------------- GLOBALES GENERALES ----------------
AppState state = S_STANDBY;

const unsigned long frameInterval = 33;
const unsigned long idleLimit = 15000;   // 15 s sin pulsar nada -> standby

unsigned long lastFrame = 0;
unsigned long lastActivity = 0;
unsigned long gameOverTime = 0;

int score = 0;
int lives = 3;
bool newRecord = false;
int lastGame = 0;
int hi[NUM_RECORDS] = {0};


// ╔══════════════════════════════════════════════════════════════╗
// ║  LECTURA DE BOTONES                                          ║
// ╚══════════════════════════════════════════════════════════════╝

// ---------------- ENTRADA ----------------
bool prevBtn[3] = {false, false, false};
unsigned long lastEdgeT[3] = {0, 0, 0};
unsigned long lastRepT[3] = {0, 0, 0};
unsigned long holdStart[3] = {0, 0, 0};
bool armed[3] = {false, false, false};   // solo repite si la pulsacion empezo en este estado
bool repeatOn = false;                   // repeticion al mantener (calendario)
bool evUp = false, evDown = false, evFire = false;
unsigned long bothSince = 0;

bool pressed(int pin) { return digitalRead(pin) == LOW; }
bool anyButtonPressed() { return pressed(BTN_UP) || pressed(BTN_DOWN) || pressed(BTN_FIRE); }

void pollButtons(unsigned long now) {
  const int pins[3] = {BTN_UP, BTN_DOWN, BTN_FIRE};
  bool ev[3] = {false, false, false};
  bool both = pressed(BTN_UP) && pressed(BTN_DOWN);
  for (int i = 0; i < 3; i++) {
    bool p = pressed(pins[i]);
    if (p && !prevBtn[i]) {
      holdStart[i] = now;
      lastRepT[i] = now;
      armed[i] = true;
      if (now - lastEdgeT[i] > 120) {
        ev[i] = true;
        lastEdgeT[i] = now;
      }
    } else if (p && prevBtn[i] && repeatOn && armed[i] && i < 2 && !both &&
               now - holdStart[i] > 450 &&
               now - lastRepT[i] > ((now - holdStart[i] > 1500) ? 160UL : 100UL)) {
      ev[i] = true;
      lastRepT[i] = now;
    }
    prevBtn[i] = p;
  }
  evUp = ev[0]; evDown = ev[1]; evFire = ev[2];
  if (anyButtonPressed()) lastActivity = now;
}

// ╔══════════════════════════════════════════════════════════════╗
// ║  OJOS ANIMADOS                                               ║
// ╚══════════════════════════════════════════════════════════════╝

//                      OJOS ANIMADOS
Mood eyeMood = M_NORMAL;

const int EYE_W = 34;
const int EYE_GAP = 12;
const int EYE_CY = 26;

float eH = 3, eTH = 34;
float eLX = 0, eLY = 0;
float eTLX = 0, eTLY = 0;
float eHappy = 0, eTHappy = 0;
float eLid = 0, eTLid = 0;
int8_t lidType = 0;

unsigned long nextLook = 0, nextBlink = 0, blinkUntil = 0;
unsigned long moodUntil = 0, standbyStart = 0, wakeAt = 0;
bool waking = false;

void setMood(Mood m) {
  eyeMood = m;
  eTH = 34; eTHappy = 0; eTLid = 0;
  switch (m) {
    case M_HAPPY: eTHappy = 15; break;
    case M_TIRED: eTLid = 13; lidType = 1; eTH = 30; break;
    case M_ANGRY: eTLid = 14; lidType = 2; break;
    case M_SLEEP: eTH = 3; break;
    case M_WIDE:  eTH = 42; break;
    default: break;
  }
}

void updateEyes(unsigned long now) {
  bool asleep = (eyeMood == M_SLEEP);

  if (!asleep && !waking && now >= nextBlink) {
    blinkUntil = now + 120;
    nextBlink = now + ((random(10) < 2) ? 280 : random(2200, 5500));
  }

  if (asleep || waking) { eTLX = 0; eTLY = 0; }
  if (eyeMood == M_HAPPY) eTLY = sin(now / 70.0) * 2.5;

  float th = eTH;
  if (now < blinkUntil && !asleep) th = 3;

  eH     += (th - eH) * 0.45;
  eLX    += (eTLX - eLX) * 0.25;
  eLY    += (eTLY - eLY) * 0.25;
  eHappy += (eTHappy - eHappy) * 0.3;
  eLid   += (eTLid - eLid) * 0.25;
}

void drawEyes() {
  int h = (int)(eH + 0.5);
  if (h < 3) h = 3;
  int r = min(9, h / 2);
  int y = EYE_CY - h / 2 + (int)eLY;
  int xl = 64 - EYE_GAP / 2 - EYE_W + (int)eLX;
  int xr = 64 + EYE_GAP / 2 + (int)eLX;
  int xs[2] = { xl, xr };

  for (int i = 0; i < 2; i++) {
    int x = xs[i];
    display.fillRoundRect(x, y, EYE_W, h, r, SSD1306_WHITE);

    int lid = (int)eLid;
    if (lid > 1) {
      bool leftEye = (i == 0);
      bool lowLeft = (lidType == 1) ? leftEye : !leftEye;
      if (lowLeft) {
        display.fillTriangle(x - 1, y - 1, x + EYE_W + 1, y - 1, x - 1, y + lid, SSD1306_BLACK);
      } else {
        display.fillTriangle(x - 1, y - 1, x + EYE_W + 1, y - 1, x + EYE_W + 1, y + lid, SSD1306_BLACK);
      }
    }

    int hp = (int)eHappy;
    if (hp > 1) {
      display.fillRoundRect(x - 2, y + h - hp, EYE_W + 4, h, r, SSD1306_BLACK);
    }
  }
}

void drawSleepZ(unsigned long now) {
  int bob = (now / 500) % 2;
  display.setTextColor(SSD1306_WHITE);
  display.setTextSize(1);
  display.setCursor(92, 14 - bob);
  display.print("z");
  display.setTextSize(2);
  display.setCursor(102, 2 - bob);
  display.print("Z");
}

void idleBehavior(unsigned long now) {
  if (waking) return;
  unsigned long idle = now - standbyStart;

  if (idle > 35000) {
    if (eyeMood != M_SLEEP) setMood(M_SLEEP);
    return;
  }
  if (idle > 25000) {
    if (eyeMood != M_TIRED) setMood(M_TIRED);
  } else if (now >= moodUntil) {
    int r = random(100);
    if (r < 30)      { setMood(M_HAPPY);  moodUntil = now + random(1500, 2500); }
    else if (r < 40) { setMood(M_ANGRY);  moodUntil = now + random(1200, 2000); }
    else             { setMood(M_NORMAL); moodUntil = now + random(2500, 6000); }
  }

  if (now >= nextLook) {
    if (random(100) < 30) { eTLX = 0; eTLY = 0; }
    else { eTLX = random(-14, 15); eTLY = random(-6, 7); }
    nextLook = now + random(800, 2600);
  }
}

// ╔══════════════════════════════════════════════════════════════╗
// ║  REPOSO Y ANIMACIONES                                        ║
// ╚══════════════════════════════════════════════════════════════╝

//            ANIMACIONES DE CIENCIA (standby)
const int ANIM_COUNT = 14;
const char* animNames[ANIM_COUNT] = {
  "OJOS", "FASES LUNARES", "GALAXIA", "AGUJERO NEGRO", "LISSAJOUS", "PROYECTIL", "RESORTE",
  "COHETE", "ROBOTICA", "BRAZO ROBOT", "ENGRANAJES", "OSCILOSCOPIO", "CIRCUITO", "SATELITE"
};
int anim = 0;
unsigned long labelUntil = 0;
 
void sdStars(unsigned long now, int n, int speed) {   // estrellas que titilan y se mueven
  for (int i = 0; i < n; i++) {
    int x = (i * 53 + 128000 - (speed ? (now / speed) % 128 : 0)) % 128;
    if ((now / 300 + i) % 7) display.drawPixel(x, (i * 29 + 5) % 64, SSD1306_WHITE);
  }
}
 
void sdEllipse(int cx, int cy, float rx, float ry, float rot, int n) {
  for (int k = 0; k < n; k++) {
    float a = k * 2 * PI / n;
    float x = rx * cos(a), y = ry * sin(a);
    display.drawPixel(cx + (int)(x * cos(rot) - y * sin(rot)),
                      cy + (int)(x * sin(rot) + y * cos(rot)), SSD1306_WHITE);
  }
}
 
void drawRocket(unsigned long now) {
  sdStars(now, 24, 12);
  int cx = 64 + (int)(3 * sin(now / 500.0f));
  int cy = 32 + (int)(3 * sin(now / 330.0f));
  display.fillRoundRect(cx - 14, cy - 8, 30, 17, 7, SSD1306_WHITE);      // vuelo horizontal
  display.fillTriangle(cx + 12, cy - 8, cx + 27, cy, cx + 12, cy + 8, SSD1306_WHITE);
  display.fillTriangle(cx - 14, cy - 6, cx - 14, cy - 17, cx - 1, cy - 8, SSD1306_WHITE);
  display.fillTriangle(cx - 14, cy + 6, cx - 14, cy + 17, cx - 1, cy + 8, SSD1306_WHITE);
  display.fillCircle(cx + 6, cy, 5, SSD1306_BLACK);
  display.drawCircle(cx + 6, cy, 3, SSD1306_WHITE);
  int f = 12 + (now / 50) % 4 * 3;
  display.fillTriangle(cx - 15, cy - 5, cx - 15, cy + 5, cx - 15 - f, cy, SSD1306_WHITE);
  for (int i = 0; i < 6; i++) {                       // humo
    int p = (now / 20 + i * 11) % 60;
    display.drawCircle(cx - 30 - p, cy + (i % 3 - 1) * p / 8, 1 + p / 20, SSD1306_WHITE);
  }
}
 
void drawRobot(unsigned long now) {
  int bob = (now / 350) % 2;
  int look = (int)(3 * sin(now / 900.0f));
  bool blink = (now % 2800) < 140;
  bool wave = (now / 250) % 2;
  display.drawRoundRect(44, 8 + bob, 40, 28, 7, SSD1306_WHITE);
  display.drawLine(64, 8 + bob, 64, 3, SSD1306_WHITE);
  display.fillCircle(64, 3, (now / 500) % 2 ? 2 : 1, SSD1306_WHITE);
  for (int e = 0; e < 2; e++)
    display.fillRoundRect(52 + e * 16 + look, 16 + bob + (blink ? 4 : 0), 8, blink ? 2 : 9, 1, SSD1306_WHITE);
  for (int x = 56; x < 73; x += 3)                    // boca que habla
    display.drawFastVLine(x, 30 + bob, 1 + (now / 120 + x) % 3, SSD1306_WHITE);
  display.drawRoundRect(48, 38, 32, 18, 3, SSD1306_WHITE);
  display.fillCircle(64, 47, 2 + (now / 400) % 3, SSD1306_WHITE);
  display.drawLine(48, 42, 36, 52, SSD1306_WHITE);
  display.drawLine(80, 42, 94, wave ? 24 : 30, SSD1306_WHITE);           // saluda
  display.drawCircle(95, wave ? 22 : 28, 3, SSD1306_WHITE);
  display.fillRect(52, 57, 8, 6, SSD1306_WHITE);
  display.fillRect(68, 57, 8, 6, SSD1306_WHITE);
}
 
void drawSatellite(unsigned long now) {
  float a = now / 1100.0f;
  sdStars(now, 18, 0);
  display.drawCircle(64, 32, 14, SSD1306_WHITE);      // Tierra girando
  for (int i = 0; i < 4; i++) {
    float f = fmod(now / 2500.0f + i * 0.25f, 1.0f);
    float w = 14 * fabs(cos(f * PI));
    if (w > 1) sdEllipse(64, 32, w, 14, 0, 24);
  }
  int sx = 64 + (int)(46 * cos(a)), sy = 32 + (int)(20 * sin(a));
  display.fillRect(sx - 3, sy - 3, 7, 7, SSD1306_WHITE);
  display.drawRect(sx - 12, sy - 3, 8, 7, SSD1306_WHITE);
  display.drawRect(sx + 5, sy - 3, 8, 7, SSD1306_WHITE);
  int r = (now / 90) % 18;                            // senal hacia la Tierra
  display.drawCircle(sx + (64 - sx) * r / 30, sy + (32 - sy) * r / 30, 1 + r / 6, SSD1306_WHITE);
}
 

//     MAS ANIMACIONES: ASTRONOMIA, FISICA, ROBOTICA, ELECTRONICA
void drawMoon(int cx, int cy, int r, double elong);   // definida mas abajo

void drawMoonPhases(unsigned long now) {
  for (int i = 0; i < 16; i++) {
    int sx = (i * 37 + 11) % 128, sy = (i * 23 + 5) % 62;
    int dx = sx - 64, dy = sy - 32;
    if (dx * dx + dy * dy < 28 * 28) continue;
    display.drawPixel(sx, sy, SSD1306_WHITE);
    if (i % 3 == 0 && ((now / 400 + i) % 5 != 0)) {      // estrellas que titilan
      display.drawPixel(sx + 1, sy, SSD1306_WHITE);
      display.drawPixel(sx, sy + 1, SSD1306_WHITE);
    }
  }
  double e = fmod(now / 1000.0 * 40.0, 360.0);
  drawMoon(64, 32, 24, e);
}

void drawGalaxy(unsigned long now) {
  float t = now / 1000.0f;
  for (int arm = 0; arm < 2; arm++) {
    for (int k = 0; k < 64; k++) {
      float r = 3 + k * 0.45f;
      float th = arm * PI + k * 0.16f + t * 0.5f;
      int x = 64 + (int)(r * cosf(th) * 2.0f);
      int y = 32 + (int)(r * sinf(th) * 0.95f);
      display.drawPixel(x, y, SSD1306_WHITE);
      if (k % 4 == 0) display.drawPixel(x + 1, y, SSD1306_WHITE);
      if (k % 7 == 0) display.drawPixel(x, y + 1, SSD1306_WHITE);
    }
  }
  display.fillCircle(64, 32, 3, SSD1306_WHITE);
}

void drawBlackHole(unsigned long now) {
  float t = now / 1000.0f;
  for (int pass = 0; pass < 2; pass++) {            // 0 = detras del agujero, 1 = delante
    for (int j = 0; j < 4; j++) {
      float r = 16 + j * 8;
      float w = 2.6f / powf(r / 16.0f, 1.5f);       // Kepler: mas rapido adentro
      for (int k = 0; k < 16; k++) {
        float a = k * (2 * PI / 16) + t * w;
        float s = sinf(a);
        if ((s > 0) != (pass == 1)) continue;
        int x = 64 + (int)(r * cosf(a) * 1.5f);
        int y = 32 + (int)(r * s * 0.22f);
        display.drawPixel(x, y, SSD1306_WHITE);
        if (j == 0) display.drawPixel(x, y + 1, SSD1306_WHITE);
      }
    }
    if (pass == 0) {
      display.fillCircle(64, 32, 11, SSD1306_BLACK);
      display.drawCircle(64, 32, 11, SSD1306_WHITE);
    }
  }
}

void drawLissajous(unsigned long now) {
  static const uint8_t RA[4] = {3, 5, 3, 1};
  static const uint8_t RB[4] = {2, 4, 4, 2};
  int idx = (now / 7000) % 4;
  float ph = now / 1000.0f * 0.9f;
  int px = 0, py = 0;
  for (int k = 0; k <= 160; k++) {
    float u = k * (2 * PI / 160);
    int x = 64 + (int)(58 * sinf(RA[idx] * u + ph));
    int y = 32 + (int)(29 * sinf(RB[idx] * u));
    if (k > 0) display.drawLine(px, py, x, y, SSD1306_WHITE);
    px = x; py = y;
  }
}

void drawProjectile(unsigned long now) {
  int cyc = (now / 3000) % 4;
  float tau = fmodf(now / 1000.0f, 3.0f) / 3.0f;
  float Hp = 20 + cyc * 8;                          // altura maxima de la parabola
  display.drawFastHLine(0, 59, 128, SSD1306_WHITE);
  for (int k = 0; k <= 40; k += 2) {                // trayectoria punteada
    float u = k / 40.0f;
    display.drawPixel(8 + (int)(112 * u), 58 - (int)(4 * Hp * u * (1 - u)), SSD1306_WHITE);
  }
  display.fillRect(1, 53, 7, 6, SSD1306_WHITE);     // canon
  display.drawFastVLine(122, 46, 13, SSD1306_WHITE);   // bandera objetivo
  display.fillTriangle(122, 46, 122, 52, 116, 49, SSD1306_WHITE);
  int x = 8 + (int)(112 * tau);
  int y = 58 - (int)(4 * Hp * tau * (1 - tau));
  display.fillCircle(x, y - 3, 3, SSD1306_WHITE);
}

void drawSpring(unsigned long now) {
  float t = now / 1000.0f;
  int mx = 68 + (int)(28 * sinf(t * 3.0f));         // borde izquierdo de la masa
  display.drawFastVLine(6, 14, 38, SSD1306_WHITE);  // pared con rayado
  for (int y = 14; y < 50; y += 4) display.drawLine(6, y, 2, y + 4, SSD1306_WHITE);
  display.drawFastHLine(6, 51, 120, SSD1306_WHITE); // suelo
  int px = 7, py = 43;
  for (int i = 1; i <= 14; i++) {                   // resorte en zigzag
    int nx = 7 + (mx - 7) * i / 14;
    int ny = (i == 14) ? 43 : ((i & 1) ? 36 : 50);
    display.drawLine(px, py, nx, ny, SSD1306_WHITE);
    px = nx; py = ny;
  }
  display.fillRect(mx, 35, 16, 16, SSD1306_WHITE);
  display.setTextSize(1);
  display.setTextColor(SSD1306_BLACK);
  display.setCursor(mx + 5, 39);
  display.print("m");
  display.setTextColor(SSD1306_WHITE);
}

void drawRobotArm(unsigned long now) {
  float t = now / 1000.0f;
  const float L1 = 27, L2 = 22;
  const int bx = 64, by = 58;
  for (float u = 0; u < 2 * PI; u += 0.3f) {         // recorrido objetivo (punteado)
    display.drawPixel(bx + (int)(26 * cosf(u)), by - 28 - (int)(8 * sinf(2 * u)), SSD1306_WHITE);
  }
  float tx = bx + 26 * cosf(t * 0.9f);
  float ty = by - 28 - 8 * sinf(t * 1.8f);
  float dx = tx - bx, dy = by - ty;
  float c2 = (dx * dx + dy * dy - L1 * L1 - L2 * L2) / (2 * L1 * L2);
  c2 = constrain(c2, -1.0f, 1.0f);
  float s2 = sqrtf(1.0f - c2 * c2);
  float th1 = atan2f(dy, dx) - atan2f(L2 * s2, L1 + L2 * c2);
  int ex = bx + (int)(L1 * cosf(th1));
  int ey = by - (int)(L1 * sinf(th1));
  int hx = (int)tx, hy = (int)ty;
  display.fillRect(bx - 9, 58, 19, 5, SSD1306_WHITE);   // base
  for (int o = -1; o <= 1; o++) {                       // eslabones gruesos
    display.drawLine(bx + o, by, ex + o, ey, SSD1306_WHITE);
    display.drawLine(ex + o, ey, hx + o, hy, SSD1306_WHITE);
  }
  display.fillCircle(bx, by, 3, SSD1306_WHITE);
  display.fillCircle(ex, ey, 3, SSD1306_WHITE);
  display.drawPixel(ex, ey, SSD1306_BLACK);
  display.drawCircle(hx, hy, 3, SSD1306_WHITE);          // pinza
  display.drawPixel(hx, hy, SSD1306_WHITE);
}

void drawGear(int cx, int cy, int pr, int n, float th) {
  display.drawCircle(cx, cy, pr - 3, SSD1306_WHITE);
  for (int k = 0; k < n; k++) {
    float a = th + k * (2 * PI / n);
    float d = PI / n * 0.55f;
    display.fillTriangle(cx + (int)((pr - 2) * cosf(a - d)), cy + (int)((pr - 2) * sinf(a - d)),
                         cx + (int)((pr - 2) * cosf(a + d)), cy + (int)((pr - 2) * sinf(a + d)),
                         cx + (int)((pr + 3) * cosf(a)),     cy + (int)((pr + 3) * sinf(a)),
                         SSD1306_WHITE);
  }
  for (int j = 0; j < 3; j++) {                          // radios
    float a = th + j * (2 * PI / 3);
    display.drawLine(cx, cy, cx + (int)((pr - 4) * cosf(a)), cy + (int)((pr - 4) * sinf(a)), SSD1306_WHITE);
  }
  display.fillCircle(cx, cy, 2, SSD1306_WHITE);
}

void drawGears(unsigned long now) {
  float thA = now / 1000.0f * 0.9f;
  float thB = PI + PI / 8 - thA * 12.0f / 8.0f;
  float thC = PI - (thB - 9 * PI / 8) * 8.0f / 16.0f;
  drawGear(36, 32, 15, 12, thA);
  drawGear(61, 32, 10, 8, thB);
  drawGear(91, 32, 20, 16, thC);
}

void drawScope(unsigned long now) {
  display.drawRect(0, 0, 128, 64, SSD1306_WHITE);
  for (int x = 16; x < 128; x += 16)
    for (int y = 2; y < 64; y += 4) display.drawPixel(x, y, SSD1306_WHITE);
  for (int y = 8; y < 64; y += 8)
    for (int x = 2; x < 128; x += 4) display.drawPixel(x, y, SSD1306_WHITE);
  display.drawFastHLine(0, 32, 128, SSD1306_WHITE);
  display.drawFastVLine(64, 0, 64, SSD1306_WHITE);

  int type = (now / 4000) % 4;
  float ph = now / 1000.0f * 1.6f;
  int px = 1, py = 32;
  for (int x = 1; x < 127; x++) {
    float u = fmodf(x / 42.0f + ph, 1.0f);
    float v;
    if (type == 0)      v = sinf(u * 2 * PI);
    else if (type == 1) v = (u < 0.5f) ? 1.0f : -1.0f;
    else if (type == 2) v = (u < 0.5f) ? (4 * u - 1) : (3 - 4 * u);
    else                v = 2 * u - 1;
    int y = 32 - (int)(21 * v);
    if (x > 1) display.drawLine(px, py, x, y, SSD1306_WHITE);
    px = x; py = y;
  }
}

void circuitPos(float s, int &x, int &y) {            // perimetro = 248
  if (s < 88)       { x = 20 + (int)s;          y = 14; }
  else if (s < 124) { x = 108;                  y = 14 + (int)(s - 88); }
  else if (s < 212) { x = 108 - (int)(s - 124); y = 50; }
  else              { x = 20;                   y = 50 - (int)(s - 212); }
}

void drawCircuit(unsigned long now) {
  float t = now / 1000.0f;
  // cables
  display.drawFastHLine(20, 14, 27, SSD1306_WHITE);
  display.drawFastHLine(80, 14, 29, SSD1306_WHITE);
  display.drawFastVLine(108, 14, 13, SSD1306_WHITE);
  display.drawFastVLine(108, 38, 13, SSD1306_WHITE);
  display.drawFastHLine(20, 50, 89, SSD1306_WHITE);
  display.drawFastVLine(20, 14, 14, SSD1306_WHITE);
  display.drawFastVLine(20, 37, 14, SSD1306_WHITE);
  // resistencia
  int px = 46, py = 14;
  for (int i = 1; i <= 8; i++) {
    int nx = 46 + (34 * i) / 8;
    int ny = (i == 8) ? 14 : ((i & 1) ? 8 : 20);
    display.drawLine(px, py, nx, ny, SSD1306_WHITE);
    px = nx; py = ny;
  }
  // bateria
  display.drawFastHLine(13, 28, 15, SSD1306_WHITE);
  display.drawFastHLine(16, 32, 9, SSD1306_WHITE);
  display.drawFastHLine(13, 36, 15, SSD1306_WHITE);
  display.setTextSize(1);
  display.setTextColor(SSD1306_WHITE);
  display.setCursor(2, 22); display.print("+");
  display.setCursor(2, 37); display.print("-");
  // LED con rayos que parpadean
  display.fillTriangle(102, 27, 114, 27, 108, 35, SSD1306_WHITE);
  display.drawFastHLine(102, 37, 13, SSD1306_WHITE);
  if ((now / 250) % 2) {
    display.drawLine(116, 30, 121, 25, SSD1306_WHITE);
    display.drawLine(118, 34, 123, 29, SSD1306_WHITE);
  }
  // electrones
  for (int k = 0; k < 12; k++) {
    float s = fmodf(t * 38.0f + k * (248.0f / 12.0f), 248.0f);
    int x, y;
    circuitPos(s, x, y);
    if (y == 14 && x > 45 && x < 81) continue;
    if (x == 20 && y > 26 && y < 38) continue;
    if (x == 108 && y > 25 && y < 39) continue;
    display.fillRect(x - 1, y - 1, 3, 3, SSD1306_WHITE);
  }
}

// ================== ACCIONES DE LOS OJOS ==================
// ================== ACCIONES DE LOS OJOS ==================
const char* frases[] = {
  "Hola! :)", "Que curioso...", "E = mc^2", "Vamos a jugar?",
  "Mira el cielo hoy", "Somos polvo estelar", "Pienso, luego bip"
};
const int NUM_FRASES = sizeof(frases) / sizeof(frases[0]);

int accion = 0, frase = 0;
unsigned long accionInicio = 0, proximaAccion = 0, sesion = 0;

// Avance suave de 0 a 1 entre los instantes a y b
float suave(long t, long a, long b) {
  float p = constrain((t - a) / (float)(b - a), 0.0f, 1.0f);
  return p * p * (3 - 2 * p);
}

// Ojo grande con pupila. abierto: 0 a 1
void ojoVivo(int cx, int cy, float abierto, float mx, float my) {
  int h = max(3, (int)(30 * abierto));
  int w = 30 + (30 - h) / 6;
  display.fillRoundRect(cx - w / 2, cy - h / 2, w, h, min(10, h / 2), SSD1306_WHITE);
  if (h > 16) {
    int px = cx + (int)(mx * 7), py = cy + (int)(my * 6);
    display.fillCircle(px, py, 6, SSD1306_BLACK);
    display.fillCircle(px + 2, py - 2, 2, SSD1306_WHITE);
  }
}

void ojosFelices(long t) {
  int salto = (int)(fabs(sin(t / 130.0)) * 5);
  for (int cx = 40; cx <= 88; cx += 48) {
    display.fillCircle(cx, 34 - salto, 16, SSD1306_WHITE);
    display.fillCircle(cx, 42 - salto, 18, SSD1306_BLACK);
  }
  for (int i = 0; i < 4; i++) {                      // chispas
    int x = 8 + i * 37, y = 8 + (i % 2) * 44, r = (t / 120 + i) % 4;
    display.drawFastHLine(x - r, y, 2 * r + 1, SSD1306_WHITE);
    display.drawFastVLine(x, y - r, 2 * r + 1, SSD1306_WHITE);
  }
}

void lente(float r) {                                // mascara circular
  for (int y = 0; y < 64; y++) {
    int dy = y - 32;
    int m = (fabs(dy) < r) ? (int)sqrt(r * r - dy * dy) : 0;
    display.drawFastHLine(0, y, 64 - m, SSD1306_BLACK);
    display.drawFastHLine(64 + m, y, 64 - m, SSD1306_BLACK);
  }
  if (r > 2) display.drawCircle(64, 32, (int)r, SSD1306_WHITE);
}

void vistaPlaneta(long t) {
  for (int i = 0; i < 14; i++)
    display.drawPixel((i * 29 + 128 - (t / 60) % 128) % 128, (i * 19) % 64, SSD1306_WHITE);
  float a = t / 600.0;
  int lx = 64 + (int)(26 * cos(a)), ly = 32 + (int)(9 * sin(a));
  if (sin(a) < 0) display.fillCircle(lx, ly, 2, SSD1306_WHITE);   // luna detras
  display.fillCircle(64, 32, 12, SSD1306_WHITE);
  for (int k = -3; k <= 3; k++) display.drawLine(42, 38 + k / 2, 86, 26 + k / 2, SSD1306_WHITE);
  display.drawLine(51, 37, 77, 30, SSD1306_BLACK);
  if (sin(a) >= 0) display.fillCircle(lx, ly, 3, SSD1306_WHITE);  // luna delante
}

void vistaCelulas(long t) {
  float sep = suave(t, 3800, 5800) * 13;             // division celular
  int bx = 64 + (int)(3 * sin(t / 250.0));
  for (int s = -1; s <= 1; s += 2) {
    int x = bx + (int)(s * sep);
    display.drawCircle(x, 32, 13, SSD1306_WHITE);
    display.fillCircle(x + (int)(2 * sin(t / 180.0)), 32, 4, SSD1306_WHITE);
  }
  for (int i = 0; i < 5; i++) {                      // bacterias
    int x = 64 + (int)(24 * cos(t / 700.0 + i * 1.26));
    int y = 32 + (int)(22 * sin(t / 500.0 + i * 1.9));
    display.fillRoundRect(x, y, 6, 3, 1, SSD1306_WHITE);
  }
}

void escenaCiencia(long t, bool telescopio) {
  if (t < 3000) {
    float entra = suave(t, 200, 1000);
    float mira = suave(t, 900, 1600);
    float guino = 1.0f - suave(t, 1700, 2000);
    int cx = 64 - (int)(30 * entra);
    if (telescopio) {
      ojoVivo(cx - 17, 30, guino, mira, -mira);
      ojoVivo(cx + 17, 30, 1, mira, -mira);
      int x = 140 - (int)(72 * entra);
      for (int k = -4; k <= 4; k++)
        display.drawLine(x, 36 + k, x + 50, 12 + k * 2, SSD1306_WHITE);
      display.drawLine(x + 22, 27, x + 8, 63, SSD1306_WHITE);
      display.drawLine(x + 22, 27, x + 36, 63, SSD1306_WHITE);
    } else {
      int baja = (int)(8 * mira);
      ojoVivo(cx - 17, 24 + baja, guino, mira, mira);
      ojoVivo(cx + 17, 24 + baja, 1, mira, mira);
      int x = 140 - (int)(64 * entra);
      for (int k = 0; k < 8; k++) display.drawLine(x + k, 22, x + 20 + k, 44, SSD1306_WHITE);
      display.drawLine(x + 26, 28, x + 38, 44, SSD1306_WHITE);
      display.drawLine(x + 38, 44, x + 30, 58, SSD1306_WHITE);
      display.fillRect(x + 8, 50, 26, 3, SSD1306_WHITE);
      display.fillRoundRect(x + 4, 58, 44, 6, 2, SSD1306_WHITE);
    }
    if (t > 2500) lente(75 * (1 - suave(t, 2500, 3000)));
  } else if (t < 6500) {
    if (telescopio) vistaPlaneta(t);
    else vistaCelulas(t);
    lente(31 * suave(t, 3000, 3600) * (1 - suave(t, 6100, 6500)));
  } else {
    ojosFelices(t);
  }
}

void escenaHablar(long t) {
  const char* f = frases[frase];
  int len = strlen(f);
  int n = min(len, (int)(t / 70));
  bool hablando = n < len;
  int rebote = hablando ? (int)(2 * sin(t / 60.0)) : 0;
  float abierto = ((t % 2200) < 120) ? 0.1f : 1.0f;
  float mx = hablando ? 0.0f : sin(t / 500.0);
  ojoVivo(44, 18 + rebote, abierto, mx, 0.3f);
  ojoVivo(84, 18 + rebote, abierto, mx, 0.3f);
  int alto = (int)(20 * suave(t, 0, 300));
  display.drawRoundRect(0, 62 - alto, 128, alto + 2, 6, SSD1306_WHITE);
  if (alto > 16) {
    display.setCursor(64 - len * 3, 49);
    for (int i = 0; i < n; i++) display.write(f[i]);
  }
}

bool dibujarAccion(unsigned long now) {
  if (sesion != standbyStart) {
    sesion = standbyStart;
    accion = 0;
    proximaAccion = now + 2500;
  }
  if (waking || eyeMood == M_SLEEP) { accion = 0; return false; }
  if (!accion) {
    if (now < proximaAccion || now - standbyStart > 24000) return false;
    accion = random(1, 4);
    frase = random(NUM_FRASES);
    accionInicio = now;
  }
  long t = now - accionInicio;
  if (t > (accion == 3 ? 4000 : 7500)) {
    accion = 0;
    proximaAccion = now + random(3000, 5000);
    return false;
  }
  display.setTextSize(1);
  display.setTextColor(SSD1306_WHITE);
  if (accion == 3) escenaHablar(t);
  else escenaCiencia(t, accion == 1);
  return true;
}

void showStandby(unsigned long now) {
  display.clearDisplay();
  switch (anim) {
    case 0:
      if (!dibujarAccion(now)) {
        idleBehavior(now);
        updateEyes(now);
        drawEyes();
        if (eyeMood == M_SLEEP) drawSleepZ(now);
      }
      break;
    case 1: drawMoonPhases(now); break;
    case 2: drawGalaxy(now); break;
    case 3: drawBlackHole(now); break;
    case 4: drawLissajous(now); break;
    case 5: drawProjectile(now); break;
    case 6: drawSpring(now); break;
    case 7: drawRocket(now); break;
    case 8: drawRobot(now); break;
    case 9: drawRobotArm(now); break;
    case 10: drawGears(now); break;
    case 11: drawScope(now); break;
    case 12: drawCircuit(now); break;
    case 13: drawSatellite(now); break;
  }

  if (now < labelUntil) {
    int len = strlen(animNames[anim]);
    int w = min(124, len * 6 + 4);
    display.fillRect(2, 54, w, 10, SSD1306_BLACK);
    display.setTextSize(1);
    display.setTextColor(SSD1306_WHITE);
    display.setCursor(4, 55);
    display.print(animNames[anim]);
  }
  display.display();
}

void enterStandby() {
  unsigned long now = millis();
  state = S_STANDBY;
  labelUntil = 0;
  standbyStart = now;
  waking = false;
  blinkUntil = 0;
  nextBlink = now + 1500;
  nextLook = now + 800;
  setMood(M_NORMAL);
  moodUntil = now + 2500;
}

void onAnimChange(unsigned long now) {
  labelUntil = now + 1500;
  prefs.putUChar("anim", anim);
  if (anim == 0) {
    standbyStart = now;
    setMood(M_NORMAL);
    moodUntil = now + 2000;
    nextBlink = now + 800;
  }
}

// ╔══════════════════════════════════════════════════════════════╗
// ║  DERIVADAS E INTEGRALES                                      ║
// ╚══════════════════════════════════════════════════════════════╝

//          TABLA DE DERIVADAS E INTEGRALES
const Equation eqs[] = {
  { "x^2", "2x" },
  { "c", "0" },
  { "x", "1" },
  { "e^x", "e^x" },
  { "a^x", "a^x*ln(a)" },
  { "ln(x)", "FRAC{1}{x}" },
  { "log_a(x)", "FRAC{1}{x*ln(a)}" },
  { "sen(x)", "cos(x)" },
  { "cos(x)", "-sen(x)" },
  { "tan(x)", "sec^2(x)" },
  { "cot(x)", "-csc^2(x)" },
  { "sec(x)", "sec(x)*tan(x)" },
  { "csc(x)", "-csc(x)*cot(x)" },
  { "arcsen(x)", "FRAC{1}{sqrt(1-x^2)}" },
  { "arccos(x)", "-FRAC{1}{sqrt(1-x^2)}" },
  { "arctan(x)", "FRAC{1}{1+x^2}" },
  { "u+v", "u' + v'" },
  { "u*v", "u'v + uv'" },
  { "FRAC{u}{v}", "FRAC{u'v-uv'}{v^2}" },
  { "f(g(x))", "f'(g(x))*g'(x)" },
  { "INT x^n dx", "FRAC{x^(n+1)}{n+1} + C" },
  { "INT k dx", "kx + C" },
  { "INT FRAC{1}{x} dx", "ln|x| + C" },
  { "INT e^x dx", "e^x + C" },
  { "INT a^x dx", "FRAC{a^x}{ln(a)} + C" },
  { "INT sen(x) dx", "-cos(x) + C" },
  { "INT cos(x) dx", "sen(x) + C" },
  { "INT sec^2(x) dx", "tan(x) + C" },
  { "INT csc^2(x) dx", "-cot(x) + C" },
  { "INT sec(x)*tan(x) dx", "sec(x) + C" },
  { "INT csc(x)*cot(x) dx", "-csc(x) + C" },
  { "INT FRAC{1}{sqrt(1-x^2)} dx", "arcsen(x) + C" },
  { "INT FRAC{1}{1+x^2} dx", "arctan(x) + C" },
  { "INT u dv", "uv - INT v du" },
  { "INT f(g)*g' dx", "INT f(u) du" },
  { "INT_a^b f(x) dx", "F(b) - F(a)" },
  { "INT_a^x f(t) dt", "f(x)" },
  { "INT (f+g) dx", "INT f dx + INT g dx" },
  { "INT k*f(x) dx", "k INT f(x) dx" },
};
const int NUM_EQ = sizeof(eqs) / sizeof(eqs[0]);
int eqIdx = 0;
bool showingSolution = false;


// Dibuja un signo integral estilizado con primitivas de Adafruit_GFX.
void drawIntegralGlyph(int x, int y) {
  display.drawLine(x + 7, y, x + 3, y, SSD1306_WHITE);
  display.drawLine(x + 3, y, x + 2, y + 3, SSD1306_WHITE);
  display.drawLine(x + 2, y + 3, x + 1, y + 12, SSD1306_WHITE);
  display.drawLine(x + 1, y + 12, x - 1, y + 16, SSD1306_WHITE);
  display.drawLine(x - 1, y + 16, x - 5, y + 17, SSD1306_WHITE);
  display.drawLine(x + 3, y + 2, x + 6, y + 2, SSD1306_WHITE);
}

// Motor matemático compacto: ^ eleva, _ subíndice, FRAC{a}{b} dibuja
// numerador, barra horizontal y denominador; INT dibuja el símbolo integral.
int drawMath(const char* src, int x, int y, int maxWidth) {
  int startX = x;
  int baseY = y;
  display.setTextSize(1);
  while (*src) {
    if (strncmp(src, "INT", 3) == 0) {
      drawIntegralGlyph(x + 5, baseY - 1);
      x += 13; src += 3;
    } else if (strncmp(src, "FRAC{", 5) == 0) {
      src += 5;
      char num[25], den[25];
      int n = 0, d = 0;
      while (*src && *src != '}' && n < 24) num[n++] = *src++;
      num[n] = '\0';
      if (*src == '}') src++;
      if (*src == '{') src++;
      while (*src && *src != '}' && d < 24) den[d++] = *src++;
      den[d] = '\0';
      if (*src == '}') src++;
      int nw = n * 5, dw = d * 5;
      int fw = max(nw, dw) + 4;
      display.setCursor(x + (fw - nw) / 2, baseY - 8);
      display.print(num);
      display.drawLine(x, baseY + 1, x + fw - 1, baseY + 1, SSD1306_WHITE);
      display.setCursor(x + (fw - dw) / 2, baseY + 4);
      display.print(den);
      x += fw + 2;
    } else if (*src == '^' || *src == '_') {
      bool sub = (*src == '_'); src++;
      char exp[12]; int k = 0;
      while (*src && (isalnum((unsigned char)*src) || *src == '-' || *src == '(' || *src == ')') && k < 11)
        exp[k++] = *src++;
      exp[k] = '\0';
      display.setTextSize(1);
      display.setCursor(x, baseY + (sub ? 4 : -4));
      display.print(exp);
      x += k * 5;
    } else {
      char c = *src++;
      display.setCursor(x, baseY);
      display.write((uint8_t)c);
      x += 6;
    }
    if (x - startX > maxWidth) break;
  }
  return x - startX;
}

void showEquation() {
  display.clearDisplay();
  display.setTextColor(SSD1306_WHITE);
  display.setTextSize(1);
  display.setCursor(2, 2);
  display.print(eqIdx + 1);
  display.print("/");
  display.print(NUM_EQ);
  display.drawLine(0, 12, 127, 12, SSD1306_WHITE);

  const char* formula = showingSolution ? eqs[eqIdx].solution : eqs[eqIdx].f;
  // Dos líneas centradas disponibles para expresiones extensas.
  int width = strlen(formula) * 5;
  int x = max(1, (128 - min(width, 126)) / 2);
  int y = showingSolution ? 31 : 31;
  if (strncmp(formula, "INT", 3) == 0 || strstr(formula, "FRAC{") != NULL) y = 29;
  drawMath(formula, x, y, 126);
  display.display();
}

// ╔══════════════════════════════════════════════════════════════╗
// ║  FIN DE PARTIDA Y RECORDS                                    ║
// ╚══════════════════════════════════════════════════════════════╝

//                 FIN DE PARTIDA COMUN
void showGameOver() {
  display.invertDisplay(false);
  display.clearDisplay();

  display.setTextColor(SSD1306_WHITE);
  display.setTextSize(2);
  display.setCursor(13, 6);
  display.print("GAME OVER");

  display.setTextSize(1);
  display.setCursor(37, 28);
  display.print("PUNTOS: ");
  display.print(score);

  if (newRecord) {
    display.setCursor(22, 44);
    display.print("NUEVO RECORD!");
  } else {
    display.setCursor(31, 44);
    display.print("RECORD: ");
    display.print(hi[lastGame]);
  }
  display.display();
}

void endGame(int g) {
  lastGame = g;
  newRecord = score > hi[g];
  if (newRecord) {
    hi[g] = score;
    prefs.putInt(hiKeys[g], score);
  }
  gameOverTime = millis();
  lastActivity = gameOverTime;
  state = S_OVER;
  showGameOver();
}

// ╔══════════════════════════════════════════════════════════════╗
// ║  JUEGO: NAVE ESPACIAL                                        ║
// ╚══════════════════════════════════════════════════════════════╝

//                  JUEGO 1: NAVE ESPACIAL
const int playerX = 13;
int playerY = 32;
const int playerSpeed = 3;
const int Y_MIN = 16, Y_MAX = 58;

Bullet bullets[10];
Enemy enemies[6];
PowerUp powerups[2];
Particle parts[20];
Star stars[20];

unsigned long lastShot = 0;
const unsigned long shotInterval = 200;

unsigned long lastEnemy = 0;
unsigned long enemyInterval = 950;

int level = 1;
bool shield = false;
unsigned long tripleUntil = 0;
unsigned long invulnUntil = 0;
unsigned long bannerUntil = 0;
unsigned long faceUntil = 0;
uint8_t faceType = 0;     // 1 = dolor, 2 = feliz
uint8_t flash = 0;

void initStars() {
  for (int i = 0; i < 20; i++) {
    stars[i].x = random(0, 128);
    stars[i].y = random(13, 64);
    stars[i].spd = random(5, 25) / 10.0;
  }
}

void clearObjects() {
  for (int i = 0; i < 10; i++) bullets[i].active = false;
  for (int i = 0; i < 6; i++) enemies[i].active = false;
  for (int i = 0; i < 2; i++) powerups[i].active = false;
  for (int i = 0; i < 20; i++) parts[i].life = 0;
}

void startShooter() {
  unsigned long now = millis();
  score = 0;
  lives = 3;
  level = 1;
  playerY = 32;
  shield = false;
  tripleUntil = 0;
  invulnUntil = 0;
  flash = 0;
  faceUntil = 0;

  enemyInterval = 950;
  lastShot = 0;
  lastEnemy = now;

  clearObjects();
  initStars();

  state = S_SHOOTER;
  lastActivity = now;
  bannerUntil = now + 1200;
}

void explosion(float x, float y, int n) {
  for (int i = 0; i < 20 && n > 0; i++) {
    if (parts[i].life == 0) {
      parts[i].x = x;
      parts[i].y = y;
      parts[i].vx = random(-30, 31) / 10.0;
      parts[i].vy = random(-30, 31) / 10.0;
      parts[i].life = random(6, 14);
      n--;
    }
  }
}

void updateParticles() {
  for (int i = 0; i < 20; i++) {
    if (parts[i].life == 0) continue;
    parts[i].x += parts[i].vx;
    parts[i].y += parts[i].vy;
    parts[i].life--;
  }
}

void updateStars() {
  for (int i = 0; i < 20; i++) {
    stars[i].x -= stars[i].spd;
    if (stars[i].x < 0) {
      stars[i].x = 127;
      stars[i].y = random(13, 64);
      stars[i].spd = random(5, 25) / 10.0;
    }
  }
}

void createBullet(int8_t vy) {
  for (int i = 0; i < 10; i++) {
    if (!bullets[i].active) {
      bullets[i].x = playerX + 7;
      bullets[i].y = playerY;
      bullets[i].vy = vy;
      bullets[i].active = true;
      return;
    }
  }
}

void createEnemy() {
  for (int i = 0; i < 6; i++) {
    if (!enemies[i].active) {
      Enemy &e = enemies[i];
      e.x = 130;
      e.baseY = random(20, 55);
      e.y = e.baseY;
      e.phase = random(0, 628) / 100.0;
      int r = random(100);
      if (level >= 3 && r < 20)      { e.type = 2; e.hp = 2; }
      else if (level >= 2 && r < 50) { e.type = 1; e.hp = 1; }
      else                           { e.type = 0; e.hp = 1; }
      e.active = true;
      return;
    }
  }
}

void dropPowerUp(float x, float y) {
  if (random(100) >= 14) return;
  for (int i = 0; i < 2; i++) {
    if (!powerups[i].active) {
      powerups[i].x = x;
      powerups[i].y = constrain((int)y, 20, 54);
      int r = random(100);
      powerups[i].kind = (r < 45) ? 'T' : (r < 80) ? 'S' : '+';
      powerups[i].active = true;
      return;
    }
  }
}

float enemySpeed(uint8_t type) {
  float s = min(2.6f, 1.3f + level * 0.15f);
  return (type == 2) ? s * 0.65f : s;
}

void hitPlayer(unsigned long now) {
  if (now < invulnUntil) return;
  if (shield) {
    shield = false;
    invulnUntil = now + 400;
    explosion(playerX + 8, playerY, 8);
    return;
  }
  lives--;
  invulnUntil = now + 1500;
  flash = 3;
  faceType = 1;
  faceUntil = now + 700;
}

void updateBullets() {
  for (int i = 0; i < 10; i++) {
    if (!bullets[i].active) continue;
    bullets[i].x += 4;
    bullets[i].y += bullets[i].vy;
    if (bullets[i].x > 128 || bullets[i].y < 12 || bullets[i].y > 63) {
      bullets[i].active = false;
    }
  }
}

void updateEnemies(unsigned long now) {
  for (int i = 0; i < 6; i++) {
    Enemy &e = enemies[i];
    if (!e.active) continue;

    e.x -= enemySpeed(e.type);
    if (e.type == 1) {
      e.y = e.baseY + sin(e.x * 0.09 + e.phase) * 11;
      e.y = constrain(e.y, 14, 60);
    }

    if (e.x < -4) {
      e.active = false;
      lives--;
      flash = 3;
      faceType = 1;
      faceUntil = now + 700;
      continue;
    }

    if (abs(e.x - playerX) < 9 && abs(e.y - playerY) < 8) {
      e.active = false;
      explosion(e.x, e.y, 8);
      hitPlayer(now);
    }
  }
}

void updatePowerUps(unsigned long now) {
  for (int i = 0; i < 2; i++) {
    PowerUp &p = powerups[i];
    if (!p.active) continue;
    p.x -= 1;
    if (p.x < -6) { p.active = false; continue; }

    if (abs(p.x - playerX) < 9 && abs(p.y - playerY) < 9) {
      p.active = false;
      if (p.kind == 'T') tripleUntil = now + 8000;
      else if (p.kind == 'S') shield = true;
      else lives = min(5, lives + 1);
      score += 5;
      faceType = 2;
      faceUntil = now + 500;
    }
  }
}

void checkCollisions(unsigned long now) {
  for (int i = 0; i < 10; i++) {
    if (!bullets[i].active) continue;

    for (int j = 0; j < 6; j++) {
      Enemy &e = enemies[j];
      if (!e.active) continue;

      if (abs(bullets[i].x + 3 - e.x) < 7 && abs(bullets[i].y - e.y) < 6) {
        bullets[i].active = false;
        e.hp--;

        if (e.hp == 0) {
          e.active = false;
          explosion(e.x, e.y, 10);
          score += (e.type == 2) ? 25 : (e.type == 1) ? 15 : 10;
          dropPowerUp(e.x, e.y);
          faceType = 2;
          faceUntil = now + 500;
        } else {
          explosion(e.x, e.y, 3);
        }
        break;
      }
    }
  }

  int newLevel = score / 150 + 1;
  if (newLevel > level) {
    level = newLevel;
    bannerUntil = now + 1200;
    enemyInterval = max(350, 950 - level * 70);
  }
}

void drawPlayer(unsigned long now) {
  if (now < invulnUntil && ((now / 80) % 2)) return;

  display.fillTriangle(playerX - 5, playerY - 5,
                       playerX - 5, playerY + 5,
                       playerX + 7, playerY, SSD1306_WHITE);
  display.drawPixel(playerX - 7, playerY, SSD1306_WHITE);
  if ((now / 60) % 2) display.drawFastHLine(playerX - 9, playerY, 2, SSD1306_WHITE);

  if (shield) display.drawCircle(playerX + 1, playerY, 10, SSD1306_WHITE);
}

void drawEnemy(int idx) {
  Enemy &e = enemies[idx];
  int x = (int)e.x, y = (int)e.y;
  if (e.type == 0) {
    display.drawRect(x - 3, y - 3, 7, 7, SSD1306_WHITE);
    display.drawPixel(x, y, SSD1306_WHITE);
  } else if (e.type == 1) {
    display.drawLine(x - 4, y, x, y - 4, SSD1306_WHITE);
    display.drawLine(x, y - 4, x + 4, y, SSD1306_WHITE);
    display.drawLine(x + 4, y, x, y + 4, SSD1306_WHITE);
    display.drawLine(x, y + 4, x - 4, y, SSD1306_WHITE);
    display.drawPixel(x, y, SSD1306_WHITE);
  } else {
    display.drawRect(x - 4, y - 4, 9, 9, SSD1306_WHITE);
    if (e.hp == 2) display.fillRect(x - 2, y - 2, 5, 5, SSD1306_WHITE);
    else display.drawRect(x - 2, y - 2, 5, 5, SSD1306_WHITE);
  }
}

void drawMiniFace(unsigned long now) {
  if (now < faceUntil && faceType == 1) {
    display.drawLine(66, 1, 69, 4, SSD1306_WHITE);
    display.drawLine(66, 7, 69, 4, SSD1306_WHITE);
    display.drawLine(79, 1, 76, 4, SSD1306_WHITE);
    display.drawLine(79, 7, 76, 4, SSD1306_WHITE);
  } else if (now < faceUntil && faceType == 2) {
    display.drawLine(66, 6, 68, 2, SSD1306_WHITE);
    display.drawLine(68, 2, 70, 6, SSD1306_WHITE);
    display.drawLine(75, 6, 77, 2, SSD1306_WHITE);
    display.drawLine(77, 2, 79, 6, SSD1306_WHITE);
  } else {
    bool blink = ((now / 1000) % 4 == 3) && (now % 1000 < 120);
    int h = blink ? 1 : 7;
    int y = blink ? 4 : 1;
    display.fillRect(66, y, 4, h, SSD1306_WHITE);
    display.fillRect(75, y, 4, h, SSD1306_WHITE);
  }
}

void drawShooterHUD(unsigned long now) {
  display.setTextSize(1);
  display.setTextColor(SSD1306_WHITE);

  display.setCursor(0, 0);
  display.print(score);

  display.setCursor(44, 0);
  display.print("L");
  display.print(level);

  drawMiniFace(now);

  for (int i = 0; i < lives; i++) {
    display.fillCircle(94 + i * 7, 4, 2, SSD1306_WHITE);
  }

  display.drawFastHLine(0, 10, 128, SSD1306_WHITE);
}

void drawShooter(unsigned long now) {
  display.clearDisplay();

  for (int i = 0; i < 20; i++) display.drawPixel((int)stars[i].x, stars[i].y, SSD1306_WHITE);

  drawShooterHUD(now);
  drawPlayer(now);

  for (int i = 0; i < 10; i++) {
    if (bullets[i].active) display.drawFastHLine(bullets[i].x, bullets[i].y, 6, SSD1306_WHITE);
  }
  for (int i = 0; i < 6; i++) {
    if (enemies[i].active) drawEnemy(i);
  }
  for (int i = 0; i < 2; i++) {
    if (!powerups[i].active) continue;
    int x = (int)powerups[i].x, y = powerups[i].y;
    display.fillCircle(x, y, 6, SSD1306_BLACK);
    display.drawCircle(x, y, 6, SSD1306_WHITE);
    display.setTextColor(SSD1306_WHITE);
    display.setCursor(x - 2, y - 3);
    display.print(powerups[i].kind);
  }
  for (int i = 0; i < 20; i++) {
    if (parts[i].life) display.drawPixel((int)parts[i].x, (int)parts[i].y, SSD1306_WHITE);
  }

  if (now < bannerUntil) {
    display.fillRect(36, 28, 56, 14, SSD1306_BLACK);
    display.drawRect(36, 28, 56, 14, SSD1306_WHITE);
    display.setTextColor(SSD1306_WHITE);
    display.setCursor(42, 31);
    display.print("NIVEL ");
    display.print(level);
  }

  display.invertDisplay(flash > 0);
  if (flash > 0) flash--;

  display.display();
}

void updateShooter(unsigned long now) {
  if (pressed(BTN_UP))   playerY -= playerSpeed;
  if (pressed(BTN_DOWN)) playerY += playerSpeed;

  if (pressed(BTN_FIRE)) {
    if (now - lastShot >= shotInterval) {
      if (now < tripleUntil) {
        createBullet(-1);
        createBullet(0);
        createBullet(1);
      } else {
        createBullet(0);
      }
      lastShot = now;
    }
  }

  playerY = constrain(playerY, Y_MIN, Y_MAX);

  if (now - lastEnemy >= enemyInterval) {
    createEnemy();
    lastEnemy = now;
  }

  updateStars();
  updateBullets();
  updateEnemies(now);
  updatePowerUps(now);
  checkCollisions(now);
  updateParticles();

  if (lives <= 0) {
    endGame(0);
    return;
  }

  drawShooter(now);
}

// ╔══════════════════════════════════════════════════════════════╗
// ║  JUEGO: PONG                                                 ║
// ╚══════════════════════════════════════════════════════════════╝

//                    JUEGO 2: PONG
const int PAD_H = 14;
float bx = 64, by = 32, bvx = 2, bvy = 1;
int pY = 38;
float cY = 38;
float cpuErr = 0;
unsigned long pongServeAt = 0;

void serveBall(unsigned long now) {
  bx = 64;
  by = random(24, 52);
  bvx = -(2.2 + min(score * 0.05f, 1.5f));   // saca hacia el jugador
  bvy = random(-15, 16) / 10.0;
  pongServeAt = now + 700;
}

void startPong() {
  unsigned long now = millis();
  score = 0;
  lives = 3;
  pY = 38;
  cY = 38;
  cpuErr = 0;
  serveBall(now);
  state = S_PONG;
  lastActivity = now;
}

void drawPong() {
  display.clearDisplay();
  display.setTextSize(1);
  display.setTextColor(SSD1306_WHITE);

  display.setCursor(0, 0);
  display.print(score);
  display.setCursor(50, 0);
  display.print("PONG");
  for (int i = 0; i < lives; i++) {
    display.fillCircle(94 + i * 7, 4, 2, SSD1306_WHITE);
  }
  display.drawFastHLine(0, 10, 128, SSD1306_WHITE);

  for (int y = 12; y < 64; y += 6) display.drawFastVLine(64, y, 3, SSD1306_WHITE);

  display.fillRect(3, pY - PAD_H / 2, 3, PAD_H, SSD1306_WHITE);
  display.fillRect(122, (int)cY - PAD_H / 2, 3, PAD_H, SSD1306_WHITE);
  display.fillRect((int)bx - 1, (int)by - 1, 3, 3, SSD1306_WHITE);

  display.display();
}

void updatePong(unsigned long now) {
  if (pressed(BTN_UP))   pY -= 3;
  if (pressed(BTN_DOWN)) pY += 3;
  pY = constrain(pY, 12 + PAD_H / 2, 63 - PAD_H / 2);

  // IA: solo reacciona cuando la bola viene hacia ella
  float spd = min(2.7f, 1.1f + score * 0.06f);
  float target = (bvx > 0) ? (by + cpuErr) : 38;
  if (now >= pongServeAt || bvx > 0) {
    if (cY < target - 2) cY += spd;
    else if (cY > target + 2) cY -= spd;
  }
  cY = constrain(cY, 12 + PAD_H / 2, 63 - PAD_H / 2);

  if (now >= pongServeAt) {
    bx += bvx;
    by += bvy;

    if (by <= 13) { by = 13; bvy = -bvy; }
    if (by >= 62) { by = 62; bvy = -bvy; }

    // pala del jugador
    if (bvx < 0 && bx <= 8 && bx >= 1 && abs(by - pY) <= PAD_H / 2 + 2) {
      bx = 8;
      bvx = -bvx * 1.06;
      if (bvx > 5) bvx = 5;
      bvy += (by - pY) * 0.18;
      bvy = constrain(bvy, -3.5, 3.5);
      cpuErr = random(-10, 11);
    }

    // pala de la IA
    if (bvx > 0 && bx >= 119 && bx <= 127 && abs(by - cY) <= PAD_H / 2 + 2) {
      bx = 119;
      bvx = -bvx;
    }

    if (bx > 128) {        // punto para el jugador
      score++;
      serveBall(now);
    }
    if (bx < 0) {          // punto para la IA
      lives--;
      serveBall(now);
    }
  }

  if (lives <= 0) {
    endGame(1);
    return;
  }

  drawPong();
}

// ╔══════════════════════════════════════════════════════════════╗
// ║  JUEGO: ELECTRON SALTARIN                                    ║
// ╚══════════════════════════════════════════════════════════════╝

//             JUEGO 3: ELECTRON SALTARIN
const int GROUND = 56;
const int RUN_X = 18;
float rY = GROUND, rVy = 0;
bool onGround = true;
Obstacle obs[3];
float runSpeed = 3.0;
float runDist = 0;
float distSince = 0, nextGap = 80;
float groundOff = 0;

void startRunner() {
  unsigned long now = millis();
  score = 0;
  rY = GROUND;
  rVy = 0;
  onGround = true;
  runSpeed = 3.0;
  runDist = 0;
  distSince = 0;
  nextGap = 90;
  groundOff = 0;
  for (int i = 0; i < 3; i++) obs[i].active = false;
  state = S_RUNNER;
  lastActivity = now;
}

void spawnObstacle() {
  for (int i = 0; i < 3; i++) {
    if (!obs[i].active) {
      obs[i].x = 130;
      obs[i].w = random(5, 13);
      obs[i].h = random(8, 19);
      obs[i].active = true;
      return;
    }
  }
}

void drawRunner() {
  display.clearDisplay();
  display.setTextSize(1);
  display.setTextColor(SSD1306_WHITE);

  display.setCursor(0, 0);
  display.print(score);
  display.print("m");
  display.setCursor(76, 0);
  display.print("HI ");
  display.print(max(hi[2], score));
  display.drawFastHLine(0, 10, 128, SSD1306_WHITE);

  // suelo con marcas que se mueven
  display.drawFastHLine(0, GROUND + 1, 128, SSD1306_WHITE);
  for (int i = 0; i < 9; i++) {
    int x = (((i * 16 - (int)groundOff) % 128) + 128) % 128;
    display.drawFastHLine(x, GROUND + 4, 3, SSD1306_WHITE);
  }

  // obstaculos (condensadores)
  for (int i = 0; i < 3; i++) {
    if (!obs[i].active) continue;
    int x = (int)obs[i].x, w = obs[i].w, h = obs[i].h;
    display.fillRect(x, GROUND - h + 1, w, h, SSD1306_WHITE);
    display.drawFastVLine(x + w / 2, GROUND - h + 3, h - 4, SSD1306_BLACK);
  }

  // electron: circulo con signo menos
  int cy = (int)rY - 4;
  display.drawCircle(RUN_X, cy, 4, SSD1306_WHITE);
  display.drawFastHLine(RUN_X - 2, cy, 5, SSD1306_WHITE);

  display.display();
}

void updateRunner(unsigned long now) {
  if (pressed(BTN_FIRE) && onGround) {
    rVy = -6.8;
    onGround = false;
  }
  rVy += 0.72;
  rY += rVy;
  if (rY >= GROUND) { rY = GROUND; rVy = 0; onGround = true; }

  runSpeed = min(6.5f, 3.0f + score / 40.0f);
  runDist += runSpeed;
  groundOff += runSpeed;
  score = (int)(runDist / 12);

  distSince += runSpeed;
  if (distSince >= nextGap) {
    spawnObstacle();
    distSince = 0;
    nextGap = runSpeed * random(24, 36) + random(0, 30);
  }

  for (int i = 0; i < 3; i++) {
    if (!obs[i].active) continue;
    obs[i].x -= runSpeed;
    if (obs[i].x + obs[i].w < 0) { obs[i].active = false; continue; }

    // colision
    if (obs[i].x < RUN_X + 3 && obs[i].x + obs[i].w > RUN_X - 3 &&
        (GROUND - obs[i].h) < rY - 1) {
      endGame(2);
      return;
    }
  }

  drawRunner();
}

// ╔══════════════════════════════════════════════════════════════╗
// ║  EVENTOS HISTORICOS                                          ║
// ╚══════════════════════════════════════════════════════════════╝

//        EVENTOS HISTORICOS (fisica / astronomia)
// Si un dia no tiene evento propio se muestra el mas cercano con su fecha.

const HEvent histEvents[] = {
  { 1,  1, 1801, "Piazzi descubre Ceres, el primer asteroide conocido" },
  { 1,  2, 1959, "Luna 1: primera nave en escapar de la gravedad terrestre" },
  { 1,  4, 1643, "Nace Isaac Newton (calendario gregoriano)" },
  { 1,  7, 1610, "Galileo descubre con su telescopio las lunas de Jupiter" },
  { 1,  8, 1642, "Muere Galileo Galilei" },
  { 1, 10, 1946, "Proyecto Diana: primer eco de radar rebotado en la Luna" },
  { 1, 11, 1787, "Herschel descubre Titania y Oberon, lunas de Urano" },
  { 1, 14, 2005, "La sonda Huygens aterriza en Titan" },
  { 1, 15, 2006, "Stardust regresa con polvo del cometa Wild 2" },
  { 1, 19, 2006, "Despega New Horizons rumbo a Pluton" },
  { 1, 24, 1986, "Voyager 2 sobrevuela Urano" },
  { 1, 27, 1967, "Incendio del Apolo 1" },
  { 1, 28, 1986, "Desastre del transbordador Challenger" },
  { 1, 31, 1958, "Explorer 1: primer satelite de EEUU, descubre los cinturones de Van Allen" },
  { 2,  1, 2003, "Se desintegra el transbordador Columbia" },
  { 2,  3, 1966, "Luna 9: primer alunizaje suave" },
  { 2,  5, 1971, "Apolo 14 aluniza en Fra Mauro" },
  { 2,  7, 1984, "McCandless hace el primer paseo espacial sin cable" },
  { 2, 11, 2016, "LIGO anuncia la primera deteccion de ondas gravitacionales" },
  { 2, 12, 2001, "NEAR Shoemaker aterriza en el asteroide Eros" },
  { 2, 14, 1990, "Voyager 1 fotografia la Tierra: el Pale Blue Dot" },
  { 2, 15, 1564, "Nace Galileo Galilei en Pisa" },
  { 2, 17, 1600, "Giordano Bruno es ejecutado por defender un universo infinito" },
  { 2, 18, 1930, "Clyde Tombaugh descubre Pluton" },
  { 2, 19, 1473, "Nace Nicolas Copernico" },
  { 2, 20, 1962, "John Glenn es el primer estadounidense en orbitar la Tierra" },
  { 2, 23, 1987, "Se observa la supernova SN 1987A en la Nube de Magallanes" },
  { 3,  1, 1966, "Venera 3 es la primera nave en impactar otro planeta: Venus" },
  { 3,  3, 1972, "Pioneer 10 parte hacia Jupiter y el Sistema Solar exterior" },
  { 3,  5, 1979, "Voyager 1 sobrevuela Jupiter" },
  { 3,  6, 2009, "Se lanza el telescopio Kepler para buscar exoplanetas" },
  { 3,  7, 1792, "Nace John Herschel" },
  { 3,  9, 1934, "Nace Yuri Gagarin" },
  { 3, 10, 1977, "Se descubren los anillos de Urano" },
  { 3, 13, 1781, "William Herschel descubre Urano" },
  { 3, 14, 1879, "Nace Albert Einstein en Ulm" },
  { 3, 14, 2018, "Muere Stephen Hawking" },
  { 3, 16, 1926, "Goddard lanza el primer cohete de combustible liquido" },
  { 3, 18, 1965, "Leonov realiza el primer paseo espacial de la historia" },
  { 3, 25, 1655, "Huygens descubre Titan, la luna de Saturno" },
  { 3, 28, 1802, "Olbers descubre el asteroide Palas" },
  { 4,  1, 1960, "TIROS-1: primer satelite meteorologico" },
  { 4, 10, 2019, "Se publica la primera imagen de un agujero negro (M87)" },
  { 4, 12, 1961, "Gagarin es el primer ser humano en el espacio" },
  { 4, 12, 1981, "Primer vuelo del transbordador espacial Columbia" },
  { 4, 13, 1970, "Explosion a bordo del Apolo 13" },
  { 4, 14, 1629, "Nace Christiaan Huygens" },
  { 4, 15, 1707, "Nace Leonhard Euler" },
  { 4, 18, 1955, "Muere Albert Einstein" },
  { 4, 19, 1971, "Salyut 1: primera estacion espacial" },
  { 4, 24, 1990, "El telescopio espacial Hubble es puesto en orbita" },
  { 4, 26, 1920, "Gran Debate Shapley-Curtis sobre el tamano del universo" },
  { 5,  5, 1961, "Alan Shepard, primer estadounidense en el espacio" },
  { 5, 11, 1918, "Nace Richard Feynman" },
  { 5, 14, 1973, "Se lanza la estacion espacial Skylab" },
  { 5, 15, 1618, "Kepler formula su tercera ley del movimiento planetario" },
  { 5, 16, 1960, "Maiman hace funcionar el primer laser" },
  { 5, 24, 1543, "Muere Copernico, al publicarse De Revolutionibus" },
  { 5, 25, 1961, "Kennedy propone llevar un hombre a la Luna antes de 1970" },
  { 5, 29, 1919, "Eddington observa un eclipse y confirma la relatividad general" },
  { 6,  3, 1965, "Ed White: primer paseo espacial de EEUU" },
  { 6,  8, 2004, "Transito de Venus por delante del Sol" },
  { 6, 16, 1963, "Tereshkova es la primera mujer en el espacio" },
  { 6, 18, 1983, "Sally Ride, primera estadounidense en el espacio" },
  { 6, 22, 1633, "Galileo es obligado a abjurar de la teoria heliocentrica" },
  { 6, 30, 1908, "Evento de Tunguska: un objeto estalla sobre Siberia" },
  { 7,  4, 2005, "Deep Impact lanza un proyectil contra el cometa Tempel 1" },
  { 7,  4, 2012, "El CERN anuncia el descubrimiento del boson de Higgs" },
  { 7, 10, 1856, "Nace Nikola Tesla" },
  { 7, 10, 1962, "Telstar: primer satelite de comunicaciones en vivo" },
  { 7, 14, 1965, "Mariner 4 envia las primeras fotos de cerca de Marte" },
  { 7, 14, 2015, "New Horizons sobrevuela Pluton" },
  { 7, 16, 1945, "Trinity: primera prueba de una bomba atomica" },
  { 7, 16, 1969, "Despega el Apolo 11 hacia la Luna" },
  { 7, 20, 1969, "El Apolo 11 aluniza en el Mar de la Tranquilidad" },
  { 7, 20, 1976, "Viking 1 aterriza en Marte" },
  { 7, 21, 1969, "Neil Armstrong pisa la Luna" },
  { 7, 23, 1999, "Se lanza el observatorio de rayos X Chandra" },
  { 7, 29, 1958, "EEUU firma la ley que crea la NASA" },
  { 8,  6, 1945, "Hiroshima: primer uso militar de la fision nuclear" },
  { 8,  6, 2012, "El rover Curiosity aterriza en Marte" },
  { 8,  7, 1959, "Explorer 6 toma la primera foto de la Tierra desde orbita" },
  { 8, 11, 1877, "Asaph Hall descubre Deimos, luna de Marte" },
  { 8, 12, 1960, "Echo 1: primer satelite de comunicaciones pasivo" },
  { 8, 18, 1868, "En un eclipse se descubre el helio en el Sol" },
  { 8, 20, 1977, "Se lanza la Voyager 2" },
  { 8, 24, 2006, "La UAI define planeta y Pluton pasa a planeta enano" },
  { 8, 25, 1989, "Voyager 2 sobrevuela Neptuno" },
  { 8, 28, 1789, "Herschel descubre Encelado, luna de Saturno" },
  { 9,  1, 1979, "Pioneer 11 sobrevuela Saturno por primera vez" },
  { 9,  3, 1976, "Viking 2 aterriza en Marte" },
  { 9,  5, 1977, "Se lanza la Voyager 1" },
  { 9, 10, 2008, "Primer haz de protones en el gran colisionador LHC" },
  { 9, 12, 1962, "Kennedy: Elegimos ir a la Luna" },
  { 9, 13, 1959, "Luna 2: primer objeto humano en llegar a la Luna" },
  { 9, 14, 2015, "LIGO detecta por primera vez ondas gravitacionales" },
  { 9, 15, 2017, "Fin de la mision Cassini: se sumerge en Saturno" },
  { 9, 23, 1846, "Galle observa Neptuno, predicho por Le Verrier" },
  { 10,  1, 1958, "La NASA comienza a operar" },
  { 10,  4, 1957, "Sputnik 1: primer satelite artificial, comienza la era espacial" },
  { 10,  7, 1959, "Luna 3 fotografia la cara oculta de la Luna" },
  { 10,  9, 1604, "Se observa la supernova de Kepler, la ultima visible en la Via Lactea" },
  { 10, 10, 1846, "Lassell descubre Triton, luna de Neptuno" },
  { 10, 11, 1968, "Apolo 7: primera mision tripulada del programa Apolo" },
  { 10, 14, 1947, "Chuck Yeager rompe la barrera del sonido" },
  { 10, 15, 1997, "Se lanza la sonda Cassini hacia Saturno" },
  { 10, 18, 1967, "Venera 4 transmite desde la atmosfera de Venus" },
  { 11,  3, 1957, "Sputnik 2 pone en orbita a la perra Laika" },
  { 11,  5, 2013, "India lanza Mangalyaan rumbo a Marte" },
  { 11,  7, 1867, "Nace Marie Curie" },
  { 11,  8, 1895, "Rontgen descubre los rayos X" },
  { 11, 11, 1572, "Tycho Brahe observa una supernova en Casiopea" },
  { 11, 12, 1980, "Voyager 1 sobrevuela Saturno" },
  { 11, 12, 2014, "Philae aterriza sobre el cometa 67P" },
  { 11, 16, 1974, "Se emite el mensaje de Arecibo hacia el cumulo M13" },
  { 11, 17, 1970, "Lunokhod 1: primer rover en otro mundo" },
  { 11, 20, 1998, "Se lanza Zarya, primer modulo de la ISS" },
  { 11, 25, 1915, "Einstein presenta las ecuaciones de la relatividad general" },
  { 12,  3, 1973, "Pioneer 10 sobrevuela Jupiter" },
  { 12,  4, 1996, "Se lanza Mars Pathfinder con el rover Sojourner" },
  { 12,  7, 1972, "Despega el Apolo 17; toma la foto Blue Marble" },
  { 12, 10, 1901, "Primer Nobel de Fisica: Rontgen" },
  { 12, 11, 1972, "El Apolo 17 aluniza: ultimo alunizaje tripulado" },
  { 12, 12, 1901, "Marconi recibe la primera senal de radio transatlantica" },
  { 12, 14, 1900, "Planck presenta la idea del cuanto de energia" },
  { 12, 15, 1970, "Venera 7: primer aterrizaje suave en Venus" },
  { 12, 17, 1903, "Primer vuelo de los hermanos Wright" },
  { 12, 19, 1972, "Regresa el Apolo 17, fin de las misiones lunares" },
  { 12, 21, 1968, "Despega el Apolo 8, primer viaje tripulado a la Luna" },
  { 12, 24, 1968, "Apolo 8 toma la foto Earthrise desde la orbita lunar" },
  { 12, 25, 2021, "Se lanza el telescopio espacial James Webb" },
  { 12, 27, 1571, "Nace Johannes Kepler" }
};
const int NUM_HIST = sizeof(histEvents) / sizeof(histEvents[0]);

// ╔══════════════════════════════════════════════════════════════╗
// ║  CALENDARIO Y EFEMERIDES                                     ║
// ╚══════════════════════════════════════════════════════════════╝

//        CALENDARIO + EFEMERIDES ASTRONOMICAS
// Lugar de las efemerides: Medellin, Colombia. Cambialo si quieres otro sitio.



const double D2R = PI / 180.0;

const char* monthNames[12] = { "Enero", "Febrero", "Marzo", "Abril", "Mayo", "Junio",
                               "Julio", "Agosto", "Septiembre", "Octubre", "Noviembre", "Diciembre" };
const char* monthAbbr[12]  = { "Ene", "Feb", "Mar", "Abr", "May", "Jun",
                               "Jul", "Ago", "Sep", "Oct", "Nov", "Dic" };
const char* dowAbbr[7]     = { "Dom", "Lun", "Mar", "Mie", "Jue", "Vie", "Sab" };
const char* phaseNames[8]  = { "Luna nueva", "Creciente", "Cuarto crec.", "Gibosa crec.",
                               "Luna llena", "Gibosa meng.", "Cuarto meng.", "Menguante" };
const char* quarterNames[4] = { "Luna nueva", "Cuarto crec.", "Luna llena", "Cuarto meng." };

// ---------- fechas ----------
long daysFromCivil(int y, int m, int d) {          // dias desde 1970-01-01
  y -= (m <= 2);
  long era = (y >= 0 ? y : y - 399) / 400;
  unsigned yoe = (unsigned)(y - era * 400);
  unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return era * 146097L + (long)doe - 719468L;
}

void civilFromDays(long z, int &y, int &m, int &d) {
  z += 719468;
  long era = (z >= 0 ? z : z - 146096) / 146097;
  unsigned doe = (unsigned)(z - era * 146097);
  unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  long yy = (long)yoe + era * 400;
  unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  unsigned mp = (5 * doy + 2) / 153;
  d = (int)(doy - (153 * mp + 2) / 5 + 1);
  m = (int)(mp < 10 ? mp + 3 : mp - 9);
  y = (int)(yy + (m <= 2));
}

int dowOf(long days) { return (int)(((days % 7) + 11) % 7); }   // 0 = domingo

int daysInMonth(int y, int m) {
  static const uint8_t dm[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
  bool leap = (y % 4 == 0 && y % 100 != 0) || (y % 400 == 0);
  return dm[m - 1] + ((m == 2 && leap) ? 1 : 0);
}

// ---------- fecha de "hoy" (sin RTC) ----------
// Por defecto parte de la fecha de compilacion y avanza con el tiempo encendido.
// Con USE_NTP 1 se sincroniza por WiFi al arrancar.
long baseDays = 0;
uint64_t baseMsOfDay = 0, baseMs = 0;

uint64_t nowMs64() { return (uint64_t)(esp_timer_get_time() / 1000); }

void initTodayFromCompile() {
  const char* mon = "JanFebMarAprMayJunJulAugSepOctNovDec";
  char mm[4] = { __DATE__[0], __DATE__[1], __DATE__[2], 0 };
  const char* p = strstr(mon, mm);
  int m = p ? (int)(p - mon) / 3 + 1 : 1;
  int d = atoi(__DATE__ + 4);
  int y = atoi(__DATE__ + 7);
  int hh = atoi(__TIME__), mi = atoi(__TIME__ + 3);
  baseDays = daysFromCivil(y, m, d);
  baseMsOfDay = ((uint64_t)(hh * 60 + mi)) * 60000ULL;
  baseMs = nowMs64();
}

void getToday(int &y, int &m, int &d) {
  uint64_t el = baseMsOfDay + (nowMs64() - baseMs);
  civilFromDays(baseDays + (long)(el / 86400000ULL), y, m, d);
}

#if USE_NTP



void syncTimeNTP() {
  display.clearDisplay();
  display.setTextSize(1);
  display.setTextColor(SSD1306_WHITE);
  display.setCursor(16, 28);
  display.print("Actualizando...");
  display.display();

  unsigned long t0 = millis();
  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  while (WiFi.status() != WL_CONNECTED && millis() - t0 < 7000) delay(100);

  if (WiFi.status() == WL_CONNECTED) {
    configTime((long)(TZ_HOURS * 3600), 0, "pool.ntp.org", "time.nist.gov");
    struct tm t;
    unsigned long used = millis() - t0;
    if (getLocalTime(&t, 10000 - used)) {
      baseDays = daysFromCivil(t.tm_year + 1900, t.tm_mon + 1, t.tm_mday);
      baseMsOfDay = (uint64_t)(t.tm_hour * 3600L + t.tm_min * 60 + t.tm_sec) * 1000ULL;
      baseMs = nowMs64();
    }
  }
  WiFi.disconnect(true);
  WiFi.mode(WIFI_OFF);
}
#endif

// ---------- astronomia ----------
double normDeg(double a) {
  a = fmod(a, 360.0);
  if (a < 0) a += 360.0;
  return a;
}

// Elongacion Luna-Sol en grados (0 = nueva, 180 = llena). Precision ~0.3 grados.
double moonElong(double jd) {
  double T = (jd - 2451545.0) / 36525.0;
  double lm = 218.32 + 481267.881 * T
            + 6.29 * sin(D2R * (135.0 + 477198.87 * T))
            - 1.27 * sin(D2R * (259.3 - 413335.36 * T))
            + 0.66 * sin(D2R * (235.7 + 890534.22 * T))
            + 0.21 * sin(D2R * (269.9 + 954397.74 * T))
            - 0.19 * sin(D2R * (357.5 + 35999.05 * T))
            - 0.11 * sin(D2R * (186.5 + 966404.03 * T));
  double g = 357.528 + 35999.050 * T;
  double ls = 280.460 + 36000.770 * T + 1.915 * sin(D2R * g) + 0.020 * sin(D2R * 2.0 * g);
  return normDeg(lm - ls);
}

// Amanecer y atardecer en minutos locales desde medianoche.
bool sunTimes(int y, int m, int d, int &rise, int &set) {
  int N = (int)(daysFromCivil(y, m, d) - daysFromCivil(y, 1, 1)) + 1;
  double gm = 2.0 * PI / 365.0 * (N - 1);
  double eq = 229.18 * (0.000075 + 0.001868 * cos(gm) - 0.032077 * sin(gm)
                        - 0.014615 * cos(2 * gm) - 0.040849 * sin(2 * gm));
  double dec = 0.006918 - 0.399912 * cos(gm) + 0.070257 * sin(gm) - 0.006758 * cos(2 * gm)
             + 0.000907 * sin(2 * gm) - 0.002697 * cos(3 * gm) + 0.00148 * sin(3 * gm);
  double lat = LAT_DEG * D2R;
  double c = cos(90.833 * D2R) / (cos(lat) * cos(dec)) - tan(lat) * tan(dec);
  if (c > 1.0 || c < -1.0) return false;
  double ha = acos(c) / D2R;
  double r = 720.0 - 4.0 * (LON_DEG + ha) - eq + TZ_HOURS * 60.0;
  double s = 720.0 - 4.0 * (LON_DEG - ha) - eq + TZ_HOURS * 60.0;
  rise = ((int)(r + 0.5) % 1440 + 1440) % 1440;
  set  = ((int)(s + 0.5) % 1440 + 1440) % 1440;
  return true;
}

// ---------- planetas visibles ----------
// Elementos orbitales de baja precision (suficiente para saber si un planeta
// esta en el cielo de la tarde, de la madrugada o toda la noche).
struct PlanetEl { const char* name; double N0, N1, i0, i1, w0, w1, a, e0, e1, M0, M1; };
const PlanetEl planetEls[5] = {
  { "Mercurio", 48.3313, 3.24587e-5, 7.0047,  5.00e-8, 29.1241, 1.01444e-5, 0.387098, 0.205635,  5.59e-10, 168.6562, 4.0923344368 },
  { "Venus",    76.6799, 2.46590e-5, 3.3946,  2.75e-8, 54.8910, 1.38374e-5, 0.723330, 0.006773, -1.302e-9,  48.0052, 1.6021302244 },
  { "Marte",    49.5574, 2.11081e-5, 1.8497, -1.78e-8, 286.5016, 2.92961e-5, 1.523688, 0.093405, 2.516e-9,  18.6021, 0.5240207766 },
  { "Jupiter", 100.4542, 2.76854e-5, 1.3030, -1.557e-7, 273.8777, 1.64505e-5, 5.20256, 0.048498, 4.469e-9,  19.8950, 0.0830853001 },
  { "Saturno", 113.6634, 2.38980e-5, 2.4886, -1.081e-7, 339.3939, 2.97661e-5, 9.55475, 0.055546, -9.499e-9, 316.9670, 0.0334442282 }
};

double solveKepler(double Mdeg, double e) {
  double M = Mdeg * D2R;
  double E = M + e * sin(M) * (1.0 + e * cos(M));
  for (int k = 0; k < 4; k++) E -= (E - e * sin(E) - M) / (1.0 - e * cos(E));
  return E;
}

// Elongacion firmada del planeta respecto al Sol (+ al este: cielo de la tarde)
double planetElong(int p, double jd) {
  double d = jd - 2451543.5;
  // Sol (posicion geocentrica)
  double ws = 282.9404 + 4.70935e-5 * d, es = 0.016709 - 1.151e-9 * d;
  double Es = solveKepler(356.0470 + 0.9856002585 * d, es);
  double xv = cos(Es) - es, yv = sqrt(1.0 - es * es) * sin(Es);
  double rs = sqrt(xv * xv + yv * yv), vs = atan2(yv, xv) / D2R;
  double ls = vs + ws;
  double xs = rs * cos(ls * D2R), ys = rs * sin(ls * D2R);
  // Planeta (heliocentrico -> geocentrico)
  const PlanetEl &P = planetEls[p];
  double N = (P.N0 + P.N1 * d) * D2R, inc = (P.i0 + P.i1 * d) * D2R, w = P.w0 + P.w1 * d;
  double e = P.e0 + P.e1 * d;
  double E = solveKepler(P.M0 + P.M1 * d, e);
  double x = P.a * (cos(E) - e), y = P.a * sqrt(1.0 - e * e) * sin(E);
  double r = sqrt(x * x + y * y), v = atan2(y, x);
  double vw = v + w * D2R;
  double xh = r * (cos(N) * cos(vw) - sin(N) * sin(vw) * cos(inc));
  double yh = r * (sin(N) * cos(vw) + cos(N) * sin(vw) * cos(inc));
  double lp = atan2(yh + ys, xh + xs) / D2R;
  double el = normDeg(lp - ls);
  return (el > 180.0) ? el - 360.0 : el;
}

char planetTxt[128];

void computePlanets(double jd) {
  const char* tarde[5]; const char* alba[5]; const char* noche[5];
  int nt = 0, na = 0, nn = 0;
  for (int p = 0; p < 5; p++) {
    double el = planetElong(p, jd);
    double a = fabs(el);
    if (a < 15.0) continue;                      // pegado al Sol: no se ve
    if (a > 150.0) noche[nn++] = planetEls[p].name;
    else if (el > 0) tarde[nt++] = planetEls[p].name;
    else alba[na++] = planetEls[p].name;
  }
  planetTxt[0] = 0;
  size_t L = 0;
  auto addGroup = [&](const char* title, const char** v, int n) {
    if (n == 0) return;
    L += snprintf(planetTxt + L, sizeof(planetTxt) - L, "%s%s", L ? " " : "", title);
    for (int i = 0; i < n && L < sizeof(planetTxt); i++)
      L += snprintf(planetTxt + L, sizeof(planetTxt) - L, "%s%s", i ? ", " : " ", v[i]);
    if (L < sizeof(planetTxt)) L += snprintf(planetTxt + L, sizeof(planetTxt) - L, ".");
  };
  addGroup("Tarde:", tarde, nt);
  addGroup("Toda la noche:", noche, nn);
  addGroup("Alba:", alba, na);
  if (L == 0) snprintf(planetTxt, sizeof(planetTxt), "Sin planetas visibles");
}

// ---------- eventos astronomicos ----------
// Fechas aproximadas (+-1 dia segun el ano)
const AstroFix astroFix[] = {
  { 1,  3, "Perihelio terrestre" },
  { 1,  4, "Lluvia Cuadrantidas" },
  { 3, 20, "Equinoccio de marzo" },
  { 4, 22, "Lluvia Liridas" },
  { 5,  6, "Lluvia Eta Acuaridas" },
  { 6, 21, "Solsticio de junio" },
  { 7,  5, "Afelio terrestre" },
  { 8, 12, "Lluvia Perseidas" },
  { 9, 22, "Equinoccio de sept." },
  { 10, 21, "Lluvia Orionidas" },
  { 11,  5, "Lluvia Tauridas" },
  { 11, 17, "Lluvia Leonidas" },
  { 12, 14, "Lluvia Geminidas" },
  { 12, 21, "Solsticio de dic." },
  { 12, 22, "Lluvia Ursidas" }
};
const int NUM_ASTRO = sizeof(astroFix) / sizeof(astroFix[0]);

// Fechas segun UTC
const EclipseEv eclipses[] = {
  { 2026, 2, 17, "Eclipse solar anular" },
  { 2026, 3,  3, "Eclipse lunar total" },
  { 2026, 8, 12, "Eclipse solar total" },
  { 2026, 8, 28, "Eclipse lunar parcial" },
  { 2027, 2,  6, "Eclipse solar anular" },
  { 2027, 2, 20, "Eclipse lunar penumb." },
  { 2027, 7, 18, "Eclipse lunar penumb." },
  { 2027, 8,  2, "Eclipse solar total" },
  { 2027, 8, 17, "Eclipse lunar penumb." },
  { 2028, 1, 12, "Eclipse lunar parcial" },
  { 2028, 1, 26, "Eclipse solar anular" },
  { 2028, 7,  6, "Eclipse lunar parcial" },
  { 2028, 7, 22, "Eclipse solar total" },
  { 2028, 12, 31, "Eclipse lunar total" }
};
const int NUM_ECLIPSE = sizeof(eclipses) / sizeof(eclipses[0]);

// ---------- evento historico mas cercano ----------
int doyRef(int m, int d) {
  return (int)(daysFromCivil(2001, m, d) - daysFromCivil(2001, 1, 1));
}

const HEvent* findHist(int m, int d, int y, bool &exact) {
  int target = doyRef(m, d);
  int bestDist = 999, cnt = 0;
  for (int i = 0; i < NUM_HIST; i++) {
    int dist = abs(doyRef(histEvents[i].m, histEvents[i].d) - target);
    if (dist > 182) dist = 365 - dist;
    if (dist < bestDist) { bestDist = dist; cnt = 1; }
    else if (dist == bestDist) cnt++;
  }
  int pick = y % cnt;
  for (int i = 0; i < NUM_HIST; i++) {
    int dist = abs(doyRef(histEvents[i].m, histEvents[i].d) - target);
    if (dist > 182) dist = 365 - dist;
    if (dist == bestDist) {
      if (pick-- == 0) { exact = (bestDist == 0); return &histEvents[i]; }
    }
  }
  exact = false;
  return nullptr;
}

// ---------- datos del dia seleccionado ----------
DayInfo di;

int calY = 2026, calM = 1, calD = 1;
int infoPage = 0;
bool infoDirty = true;

void computeInfo() {
  long days = daysFromCivil(calY, calM, calD);
  double jd0 = days + 2440587.5 - TZ_HOURS / 24.0;      // medianoche local
  double e0 = moonElong(jd0), e1 = moonElong(jd0 + 1.0);

  di.elong = moonElong(jd0 + 0.5);                       // mediodia local
  di.illum = (int)((1.0 - cos(di.elong * D2R)) * 50.0 + 0.5);
  di.age = di.elong / 360.0 * 29.530588;
  di.phaseIdx = ((int)((di.elong + 22.5) / 45.0)) % 8;

  di.phaseEvt[0] = 0;
  int q0 = (int)(e0 / 90.0), q1 = (int)(e1 / 90.0);
  if (q0 != q1) {                                        // cuarto/llena/nueva hoy
    double de = e1 - e0;
    if (de < 0) de += 360.0;
    double d2 = q1 * 90.0 - e0;
    if (d2 < -180.0) d2 += 360.0;
    int mins = (int)(constrain(d2 / de, 0.0, 1.0) * 1440.0);
    if (mins > 1439) mins = 1439;
    snprintf(di.phaseEvt, sizeof(di.phaseEvt), "%s %02d:%02d", quarterNames[q1 % 4], mins / 60, mins % 60);
  }

  di.sunOk = sunTimes(calY, calM, calD, di.rise, di.set);

  di.eclipse = nullptr;
  for (int i = 0; i < NUM_ECLIPSE; i++) {
    if (eclipses[i].y == calY && eclipses[i].m == calM && eclipses[i].d == calD) {
      di.eclipse = eclipses[i].t;
      break;
    }
  }
  di.yearly = nullptr;
  for (int i = 0; i < NUM_ASTRO; i++) {
    if (astroFix[i].m == calM && astroFix[i].d == calD) {
      di.yearly = astroFix[i].t;
      break;
    }
  }

  computePlanets(jd0 + 0.5);
  di.hist = findHist(calM, calD, calY, di.exact);
  di.doy = (int)(days - daysFromCivil(calY, 1, 1)) + 1;
}

// ---------- entrada / navegacion ----------
void goCalendar() {
  int y, m, d;
  getToday(y, m, d);
  calY = y; calM = m; calD = d;
  for (int i = 0; i < 3; i++) armed[i] = false;
  infoPage = 0;
  infoDirty = true;
  state = S_CAL;
  lastActivity = millis();
}

void calMove(int n) {
  long z = daysFromCivil(calY, calM, calD) + n;
  int y, m, d;
  civilFromDays(z, y, m, d);
  if (y < 2000 || y > 2100) return;
  calY = y; calM = m; calD = d;
  infoDirty = true;
}

// 7 dias por paso si se mantiene pulsado mas de 1.5 s
int calStep(int idx, unsigned long now) {
  int pin = (idx == 0) ? BTN_UP : BTN_DOWN;
  return (pressed(pin) && now - holdStart[idx] > 1500) ? 7 : 1;
}

// ---------- dibujo ----------
void showCalendar() {
  display.clearDisplay();

  display.fillRect(0, 0, 128, 9, SSD1306_WHITE);
  display.setTextSize(1);
  display.setTextColor(SSD1306_BLACK);
  char t[24];
  snprintf(t, sizeof(t), "%s %d", monthNames[calM - 1], calY);
  display.setCursor((128 - (int)strlen(t) * 6) / 2, 1);
  display.print(t);

  display.setTextColor(SSD1306_WHITE);
  const char* wd = "DLMXJVS";
  for (int c = 0; c < 7; c++) {
    display.setCursor(2 + c * 18 + 5, 10);
    display.write(wd[c]);
  }

  int first = dowOf(daysFromCivil(calY, calM, 1));
  int nd = daysInMonth(calY, calM);
  int weeks = (first + nd + 6) / 7;
  int pitch = (weeks > 5) ? 7 : 8;
  int ty, tm, td;
  getToday(ty, tm, td);

  for (int d = 1; d <= nd; d++) {
    int idx = first + d - 1;
    int cx = 2 + (idx % 7) * 18;
    int y = 19 + (idx / 7) * pitch;
    bool sel = (d == calD);
    if (sel) display.fillRect(cx, y - 1, 16, pitch + 1, SSD1306_WHITE);
    else if (calY == ty && calM == tm && d == td) display.drawRect(cx, y - 1, 16, pitch + 1, SSD1306_WHITE);
    display.setTextColor(sel ? SSD1306_BLACK : SSD1306_WHITE);
    display.setCursor(cx + (d < 10 ? 5 : 2), y);
    display.print(d);
  }
  display.display();
}

void drawMoon(int cx, int cy, int r, double elong) {
  double k = cos(elong * D2R);                  // 1 = nueva, -1 = llena
  bool waxing = elong < 180.0;
  display.drawCircle(cx, cy, r, SSD1306_WHITE);
  for (int dy = -r; dy <= r; dy++) {
    double half = sqrt((double)(r * r - dy * dy));
    double xa, xb;
    if (waxing) { xa = k * half;  xb = half; }
    else        { xa = -half;     xb = -k * half; }
    int x0 = cx + (int)round(xa), x1 = cx + (int)round(xb);
    if (x1 >= x0) display.drawFastHLine(x0, cy + dy, x1 - x0 + 1, SSD1306_WHITE);
  }
}

void printWrapped(const char* s, int x, int y, int maxChars, int maxLines, int lineH) {
  int len = strlen(s), pos = 0;
  for (int line = 0; line < maxLines && pos < len; line++) {
    while (s[pos] == ' ') pos++;
    int rem = len - pos;
    if (rem <= 0) break;
    int n = rem;
    if (rem > maxChars) {
      n = maxChars;
      for (int k = maxChars; k > 0; k--) {
        if (s[pos + k] == ' ') { n = k; break; }
      }
    }
    display.setCursor(x, y + line * lineH);
    for (int k = 0; k < n; k++) display.write(s[pos + k]);
    pos += n;
  }
}

void showInfo() {
  if (infoDirty) { computeInfo(); infoDirty = false; }

  display.clearDisplay();
  display.fillRect(0, 0, 128, 9, SSD1306_WHITE);
  display.setTextSize(1);
  display.setTextColor(SSD1306_BLACK);
  char hb[24];
  snprintf(hb, sizeof(hb), "%s %d %s %d", dowAbbr[dowOf(daysFromCivil(calY, calM, calD))],
           calD, monthAbbr[calM - 1], calY);
  display.setCursor(1, 1);
  display.print(hb);
  display.setCursor(106, 1);
  display.print(infoPage + 1);
  display.print("/2");
  display.setTextColor(SSD1306_WHITE);

  if (infoPage == 0) {
    drawMoon(17, 24, 11, di.elong);

    display.setCursor(36, 12);
    display.print(phaseNames[di.phaseIdx]);
    display.setCursor(36, 22);
    if (di.sunOk) {
      char sb[40];
      snprintf(sb, sizeof(sb), "Sol %02d:%02d-%02d:%02d",
               di.rise / 60, di.rise % 60, di.set / 60, di.set % 60);
      display.print(sb);
    } else {
      display.print("Sol: sin datos");
    }

    const char* ev = di.eclipse ? di.eclipse : (di.phaseEvt[0] ? di.phaseEvt : di.yearly);
    int y0 = 38, lines = 3;
    if (ev) {
      display.setCursor(0, 38);
      display.print(ev);
      y0 = 47; lines = 2;
    }
    printWrapped(planetTxt, 0, y0, 21, lines, 8);
  } else {
    if (di.hist) {
      char buf[160];
      if (di.exact) snprintf(buf, sizeof(buf), "%d: %s", di.hist->y, di.hist->t);
      else snprintf(buf, sizeof(buf), "%d %s %d: %s", di.hist->d, monthAbbr[di.hist->m - 1],
                    di.hist->y, di.hist->t);
      printWrapped(buf, 0, 12, 21, 6, 8);
    } else {
      display.setCursor(2, 28);
      display.print("Sin evento");
    }
  }
  display.display();
}

// ╔══════════════════════════════════════════════════════════════╗
// ║  SISTEMA SOLAR                                               ║
// ╚══════════════════════════════════════════════════════════════╝

//                    SISTEMA SOLAR
// ARRIBA/ABAJO: retroceder/avanzar dias (mantener: mas rapido)
// FIRE: elegir planeta   FIRE mantenido: volver a hoy
// ARRIBA + ABAJO mantenidos: volver al menu
long solDay = 0, solToday = 0;
int solSel = 2;   // empieza en la Tierra

void startSolarSys() {
  int y, m, d;
  getToday(y, m, d);
  solToday = daysFromCivil(y, m, d);
  solDay = solToday;
  solSel = 2;
  for (int i = 0; i < 3; i++) armed[i] = false;
  state = S_SOLAR;
  lastActivity = millis();
}

void solMove(int n) {
  long z = solDay + n;
  if (z >= daysFromCivil(2000, 1, 1) && z <= daysFromCivil(2100, 12, 31)) solDay = z;
}

// Longitud heliocentrica en radianes. 0=Mercurio 1=Venus 2=Tierra 3=Marte 4=Jupiter 5=Saturno
double solLongitude(int i, double jd) {
  double d = jd - 2451543.5;
  if (i == 2) {   // la Tierra esta opuesta al Sol aparente
    double es = 0.016709 - 1.151e-9 * d;
    double E = solveKepler(356.0470 + 0.9856002585 * d, es);
    double v = atan2(sqrt(1.0 - es * es) * sin(E), cos(E) - es);
    return v + (282.9404 + 4.70935e-5 * d) * D2R + PI;
  }
  const PlanetEl &P = planetEls[i < 2 ? i : i - 1];
  double N = (P.N0 + P.N1 * d) * D2R, inc = (P.i0 + P.i1 * d) * D2R;
  double e = P.e0 + P.e1 * d;
  double E = solveKepler(P.M0 + P.M1 * d, e);
  double vw = atan2(sqrt(1.0 - e * e) * sin(E), cos(E) - e) + (P.w0 + P.w1 * d) * D2R;
  double x = cos(N) * cos(vw) - sin(N) * sin(vw) * cos(inc);
  double y = sin(N) * cos(vw) + cos(N) * sin(vw) * cos(inc);
  return atan2(y, x);
}

void showSolarSys() {
  const char* names[6] = { "Mercurio", "Venus", "Tierra", "Marte", "Jupiter", "Saturno" };
  const int RX[6] = { 11, 19, 28, 38, 49, 60 };
  const int RY[6] = { 7, 11, 15, 20, 25, 30 };
  const int SZ[6] = { 1, 2, 2, 1, 3, 2 };

  if (pressed(BTN_FIRE) && millis() - holdStart[2] > 700) solDay = solToday;

  display.clearDisplay();
  display.fillCircle(64, 32, 3, SSD1306_WHITE);   // Sol
  double jd = solDay + 2440587.5 + 0.5;

  for (int i = 0; i < 6; i++) {
    for (int k = 0; k < 40; k++) {                // orbita punteada
      float a = k * 2 * PI / 40;
      display.drawPixel(64 + (int)(RX[i] * cos(a)), 32 + (int)(RY[i] * sin(a)), SSD1306_WHITE);
    }
    double L = solLongitude(i, jd);
    int x = 64 + (int)round(RX[i] * cos(L));
    int y = 32 - (int)round(RY[i] * sin(L));      // sentido antihorario
    display.fillCircle(x, y, SZ[i], SSD1306_WHITE);
    if (i == 5) display.drawFastHLine(x - 5, y, 11, SSD1306_WHITE);   // anillo
    if (i == solSel) display.drawCircle(x, y, SZ[i] + 3, SSD1306_WHITE);
  }

  int y, m, d;
  civilFromDays(solDay, y, m, d);
  display.setTextSize(1);
  display.setTextColor(SSD1306_WHITE, SSD1306_BLACK);
  display.setCursor(0, 0);
  display.print(d);
  display.print(" ");
  display.print(monthAbbr[m - 1]);
  display.setCursor(104, 0);
  display.print(y);
  display.setCursor(0, 56);
  display.print(names[solSel]);
  if (solDay == solToday) {
    display.setCursor(110, 56);
    display.print("HOY");
  }
  display.display();
}

// ╔══════════════════════════════════════════════════════════════╗
// ║  CLAVE MORSE                                                 ║
// ╚══════════════════════════════════════════════════════════════╝

//                 JUEGO: CLAVE MORSE
// APRENDER:  ARRIBA/ABAJO cambian de letra
// ESCRIBIR:  FIRE es el telegrafo (corto = punto, largo = raya)
// ADIVINAR:  ARRIBA/ABAJO eligen la letra, FIRE confirma
// TEXTO:     FIRE escribe, ABAJO = espacio, ARRIBA = borrar
//            (ARRIBA mantenido 1 s y soltar = borrar todo)
// ARRIBA + ABAJO mantenidos: salir al menu
const char* morseOrder = "ETIANMSURWDKGOHVFLPJBXCYZQ1234567890";   // de facil a dificil
const char* morseCodes[36] = {
  ".-", "-...", "-.-.", "-..", ".", "..-.", "--.", "....", "..", ".---", "-.-", ".-..", "--",
  "-.", "---", ".--.", "--.-", ".-.", "...", "-", "..-", "...-", ".--", "-..-", "-.--", "--..",
  "-----", ".----", "..---", "...--", "....-", ".....", "-....", "--...", "---..", "----."
};
int mMode, mStage, mIdx, mGuess, mScore, mStreak, mLevel, mLen;
char mTyped[7];
bool mPrevU, mPrevD, mPrevF, mOk;
unsigned long mDown, mUp, mResultAt, mLastInput;

const char* morseOf(char c) { return morseCodes[c >= 'A' ? c - 'A' : 26 + c - '0']; }
char morseChar(int i) { return i < 26 ? 'A' + i : '0' + i - 26; }
char mText[64];                        // se conserva al salir del juego
int mTextLen = 0;
bool mBoth;
unsigned long mUpStart;

void morseNext() {
  int prev = mIdx;
  do { mIdx = random(mLevel); } while (mIdx == prev);
  mLen = 0;
  mTyped[0] = 0;
  mGuess = 0;
  mResultAt = 0;
}

void startMorse() {
  mStage = 0; mMode = 0; mIdx = 0;
  mScore = mStreak = 0;
  mLevel = 4;                          // empieza con E T I A
  mPrevU = mPrevD = mPrevF = true;
  mBoth = true;
  mLen = 0; mTyped[0] = 0;
  mDown = 0;
  mResultAt = 0;
  mLastInput = lastActivity = millis();
  state = S_MORSE;
}

void morseSymbols(const char* code, int y) {       // dibuja puntos y rayas grandes
  int w = 0;
  for (const char* p = code; *p; p++) w += (*p == '.') ? 11 : 21;
  int x = 64 - w / 2;
  for (const char* p = code; *p; p++) {
    if (*p == '.') { display.fillCircle(x + 3, y, 3, SSD1306_WHITE); x += 11; }
    else { display.fillRoundRect(x, y - 3, 16, 7, 3, SSD1306_WHITE); x += 21; }
  }
}

void morseAnswer(bool ok, unsigned long now) {
  mOk = ok;
  mResultAt = now;
  if (ok) {
    mScore++;
    mStreak++;
    if (mStreak % 3 == 0 && mLevel < 36) mLevel++;   // letra nueva cada 3 aciertos
  } else mStreak = 0;
}

void updateMorse(unsigned long now) {
  bool u = pressed(BTN_UP), d = pressed(BTN_DOWN), f = pressed(BTN_FIRE);
  bool eu = u && !mPrevU && !d, ed = d && !mPrevD && !u;
  bool fDown = f && !mPrevF, fUp = !f && mPrevF;
  bool relU = !u && mPrevU, relD = !d && mPrevD;       // soltar ARRIBA / ABAJO
  if (u && !mPrevU) mUpStart = now;
  if (u && d) mBoth = true;                            // es para salir: no editar
  mPrevU = u; mPrevD = d; mPrevF = f;
  if (u || d || f) mLastInput = now;
  if (now - mLastInput < 60000) lastActivity = now;   // 1 minuto para pensar

  display.clearDisplay();
  display.setTextColor(SSD1306_WHITE);
  display.setTextSize(1);

  if (mStage == 0) {                                   // elegir modo
    const char* modes[4] = { "APRENDER", "ESCRIBIR", "ADIVINAR", "TEXTO LIBRE" };
    if (eu) mMode = (mMode + 3) % 4;
    if (ed) mMode = (mMode + 1) % 4;
    display.setCursor(31, 2);
    display.print("CLAVE MORSE");
    for (int i = 0; i < 4; i++) {
      display.setCursor(28, 16 + i * 12);
      display.print(i == mMode ? "> " : "  ");
      display.print(modes[i]);
    }
    if (fDown) {
      mStage = 1;
      mIdx = 0;
      if (mMode == 1 || mMode == 2) morseNext();
      mLen = 0; mTyped[0] = 0; mDown = 0;
    }
  } else if (mMode == 0) {                             // aprender
    if (eu) mIdx = (mIdx + 35) % 36;
    if (ed) mIdx = (mIdx + 1) % 36;
    display.setTextSize(3);
    display.setCursor(56, 8);
    display.write(morseChar(mIdx));
    morseSymbols(morseCodes[mIdx], 46);
  } else if (mMode == 3) {                             // texto libre
    if (fDown) mDown = now;
    if (fUp && mDown) {
      if (mLen < 6) mTyped[mLen++] = (now - mDown < 250) ? '.' : '-';
      mTyped[mLen] = 0;
      mDown = 0;
      mUp = now;
    }
    if (mLen && !f && now - mUp > 900) {               // pausa: se forma la letra
      char c = '?';
      for (int i = 0; i < 36; i++)
        if (strcmp(mTyped, morseCodes[i]) == 0) c = morseChar(i);
      if (mTextLen < 63) mText[mTextLen++] = c;
      mLen = 0; mTyped[0] = 0;
    }
    if (relD && !mBoth && mTextLen && mTextLen < 63) mText[mTextLen++] = ' ';
    if (relU && !mBoth) {
      if (now - mUpStart > 1000) mTextLen = 0;
      else if (mTextLen) mTextLen--;
    }
    for (int i = 0; i < mTextLen; i++) {               // 3 lineas de 21
      display.setCursor((i % 21) * 6, (i / 21) * 10);
      display.write(mText[i]);
    }
    if (mTextLen < 63)
      display.drawFastHLine((mTextLen % 21) * 6, (mTextLen / 21) * 10 + 8, 5, SSD1306_WHITE);
    display.drawFastHLine(0, 34, 128, SSD1306_WHITE);
    morseSymbols(mTyped, 46);
    if (f && mDown)
      display.fillRect(39, 58, min(50UL, (now - mDown) / 5), 4, SSD1306_WHITE);
  } else {
    char letter = morseOrder[mIdx];
    display.setCursor(0, 0);
    display.print("PTS ");
    display.print(mScore);
    display.setCursor(80, 0);
    display.print("NIVEL ");
    display.print(mLevel - 3);

    if (mResultAt) {                                   // mostrar resultado
      display.setCursor(mOk ? 43 : 37, 14);
      display.print(mOk ? "CORRECTO" : "ERA ASI:");
      display.setTextSize(2);
      display.setCursor(59, 27);
      display.write(letter);
      morseSymbols(morseOf(letter), 54);
      if (now - mResultAt > 1800) morseNext();
    } else if (mMode == 1) {                           // escribir
      display.setTextSize(3);
      display.setCursor(56, 14);
      display.write(letter);
      if (fDown) mDown = now;
      if (fUp && mDown) {
        if (mLen < 5) mTyped[mLen++] = (now - mDown < 250) ? '.' : '-';
        mTyped[mLen] = 0;
        mDown = 0;
        mUp = now;
      }
      morseSymbols(mTyped, 47);
      if (f && mDown)                                  // barra: al llenarse es raya
        display.fillRect(39, 58, min(50UL, (now - mDown) / 5), 4, SSD1306_WHITE);
      if (mLen && !f && now - mUp > 1000) morseAnswer(strcmp(mTyped, morseOf(letter)) == 0, now);
    } else {                                           // adivinar
      if (eu) mGuess = (mGuess + mLevel - 1) % mLevel;
      if (ed) mGuess = (mGuess + 1) % mLevel;
      morseSymbols(morseOf(letter), 22);
      display.setTextSize(2);
      display.setCursor(35, 40);
      display.print("< ");
      display.write(morseOrder[mGuess]);
      display.print(" >");
      if (fDown) morseAnswer(mGuess == mIdx, now);
    }
  }
  if (!u && !d) mBoth = false;
  display.display();
}

// ╔══════════════════════════════════════════════════════════════╗
// ║  TABLA PERIODICA                                             ║
// ╚══════════════════════════════════════════════════════════════╝

//               JUEGO: TABLA PERIODICA
// APRENDER: ARRIBA/ABAJO recorren (mantener: rapido)
// QUIZ:     ARRIBA/ABAJO eligen, FIRE confirma
// ARRIBA + ABAJO mantenidos: salir al menu
const char* peSym[118] = {
"H","He","Li","Be","B","C","N","O","F","Ne","Na","Mg","Al","Si","P","S","Cl","Ar","K","Ca",
"Sc","Ti","V","Cr","Mn","Fe","Co","Ni","Cu","Zn","Ga","Ge","As","Se","Br","Kr","Rb","Sr","Y","Zr",
"Nb","Mo","Tc","Ru","Rh","Pd","Ag","Cd","In","Sn","Sb","Te","I","Xe","Cs","Ba","La","Ce","Pr","Nd",
"Pm","Sm","Eu","Gd","Tb","Dy","Ho","Er","Tm","Yb","Lu","Hf","Ta","W","Re","Os","Ir","Pt","Au","Hg",
"Tl","Pb","Bi","Po","At","Rn","Fr","Ra","Ac","Th","Pa","U","Np","Pu","Am","Cm","Bk","Cf","Es","Fm",
"Md","No","Lr","Rf","Db","Sg","Bh","Hs","Mt","Ds","Rg","Cn","Nh","Fl","Mc","Lv","Ts","Og" };
const char* peName[118] = {
"Hidrogeno","Helio","Litio","Berilio","Boro","Carbono","Nitrogeno","Oxigeno","Fluor","Neon",
"Sodio","Magnesio","Aluminio","Silicio","Fosforo","Azufre","Cloro","Argon","Potasio","Calcio",
"Escandio","Titanio","Vanadio","Cromo","Manganeso","Hierro","Cobalto","Niquel","Cobre","Zinc",
"Galio","Germanio","Arsenico","Selenio","Bromo","Kripton","Rubidio","Estroncio","Itrio","Circonio",
"Niobio","Molibdeno","Tecnecio","Rutenio","Rodio","Paladio","Plata","Cadmio","Indio","Estano",
"Antimonio","Telurio","Yodo","Xenon","Cesio","Bario","Lantano","Cerio","Praseodimio","Neodimio",
"Prometio","Samario","Europio","Gadolinio","Terbio","Disprosio","Holmio","Erbio","Tulio","Iterbio",
"Lutecio","Hafnio","Tantalo","Wolframio","Renio","Osmio","Iridio","Platino","Oro","Mercurio",
"Talio","Plomo","Bismuto","Polonio","Astato","Radon","Francio","Radio","Actinio","Torio",
"Protactinio","Uranio","Neptunio","Plutonio","Americio","Curio","Berkelio","Californio","Einstenio","Fermio",
"Mendelevio","Nobelio","Lawrencio","Rutherfordio","Dubnio","Seaborgio","Bohrio","Hasio","Meitnerio","Darmstadtio",
"Roentgenio","Copernicio","Nihonio","Flerovio","Moscovio","Livermorio","Teneso","Oganeson" };

int peMode, peStage, peIdx, peSel, peScore, peStreak, peMax, peOpt[3];
bool peU, peD, peF, peOk;
unsigned long peResultAt, peHold, peRep, peLast;

// posicion en la tabla: fila 1-7 (8-9 = lantanidos y actinidos), columna 1-18
void pePos(int z, int &row, int &col) {
  if (z <= 2)        { row = 1; col = (z == 1) ? 1 : 18; }
  else if (z <= 10)  { row = 2; col = (z <= 4) ? z - 2 : z + 8; }
  else if (z <= 18)  { row = 3; col = (z <= 12) ? z - 10 : z; }
  else if (z <= 36)  { row = 4; col = z - 18; }
  else if (z <= 54)  { row = 5; col = z - 36; }
  else if (z <= 56)  { row = 6; col = z - 54; }
  else if (z <= 71)  { row = 8; col = z - 54; }
  else if (z <= 86)  { row = 6; col = z - 68; }
  else if (z <= 88)  { row = 7; col = z - 86; }
  else if (z <= 103) { row = 9; col = z - 86; }
  else               { row = 7; col = z - 100; }
}

const char* peFamily(int z) {
  int r, c;
  pePos(z, r, c);
  if (r == 8) return "Lantanido";
  if (r == 9) return "Actinido";
  if (z == 5 || z == 14 || z == 32 || z == 33 || z == 51 || z == 52) return "Metaloide";
  if (z == 1 || (z >= 6 && z <= 8) || z == 15 || z == 16 || z == 34) return "No metal";
  if (c == 1) return "Alcalino";
  if (c == 2) return "Alcalinoterreo";
  if (c <= 12) return "Transicion";
  if (c == 17) return "Halogeno";
  if (c == 18) return "Gas noble";
  return "Otro metal";
}

void peNext() {
  int prev = peIdx;
  do { peIdx = random(peMax); } while (peIdx == prev);
  int good = random(3);
  for (int i = 0; i < 3; i++) {                 // 3 opciones distintas
    bool repeated;
    do {
      peOpt[i] = (i == good) ? peIdx : random(peMax);
      repeated = (i != good && peOpt[i] == peIdx);
      for (int k = 0; k < i; k++) if (peOpt[k] == peOpt[i]) repeated = true;
    } while (repeated);
  }
  peSel = 0;
  peResultAt = 0;
}

void startTabla() {
  peStage = peMode = peIdx = peScore = peStreak = 0;
  peMax = 20;                                   // empieza con los 20 primeros
  peU = peD = peF = true;
  peResultAt = 0;
  peLast = lastActivity = millis();
  state = S_TABLA;
}

void updateTabla(unsigned long now) {
  bool u = pressed(BTN_UP), d = pressed(BTN_DOWN), f = pressed(BTN_FIRE);
  bool eu = u && !peU && !d, ed = d && !peD && !u, ef = f && !peF;
  if ((u && !peU) || (d && !peD)) peHold = now;
  if (peStage == 1 && peMode == 0 && (u != d) && now - peHold > 500 && now - peRep > 100) {
    eu = u; ed = d; peRep = now;
  }
  peU = u; peD = d; peF = f;
  if (u || d || f) peLast = now;
  if (now - peLast < 60000) lastActivity = now;

  display.clearDisplay();
  display.setTextSize(1);
  display.setTextColor(SSD1306_WHITE);

  if (peStage == 0) {
    const char* modes[3] = { "APRENDER", "SIMBOLO > NOMBRE", "NOMBRE > SIMBOLO" };
    if (eu) peMode = (peMode + 2) % 3;
    if (ed) peMode = (peMode + 1) % 3;
    display.setCursor(19, 2);
    display.print("TABLA PERIODICA");
    for (int i = 0; i < 3; i++) {
      display.setCursor(4, 18 + i * 14);
      display.print(i == peMode ? "> " : "  ");
      display.print(modes[i]);
    }
    if (ef) {
      peStage = 1;
      peIdx = 0;
      if (peMode > 0) peNext();
    }
  } else if (peMode == 0) {                     // aprender
    if (eu) peIdx = (peIdx + 1) % 118;
    if (ed) peIdx = (peIdx + 117) % 118;
    int z = peIdx + 1, row, col;
    display.setTextSize(2);
    display.setCursor(0, 0);
    display.print(peSym[peIdx]);
    display.setTextSize(1);
    display.setCursor(30, 0);
    display.print(peName[peIdx]);
    display.setCursor(30, 9);
    display.print("Z=");
    display.print(z);
    display.setCursor(0, 18);
    display.print(peFamily(z));
    for (int i = 1; i <= 118; i++) {            // mini tabla
      pePos(i, row, col);
      int x = 19 + (col - 1) * 5, y = 27 + (row - 1) * 4 + (row > 7 ? 1 : 0);
      if (i == z) display.fillRect(x - 1, y - 1, 6, 5, SSD1306_WHITE);
      else display.drawFastHLine(x + 1, y + 1, 2, SSD1306_WHITE);
    }
  } else {                                      // quiz
    if (!peResultAt) {
      if (eu) peSel = (peSel + 2) % 3;
      if (ed) peSel = (peSel + 1) % 3;
      if (ef) {
        peOk = (peOpt[peSel] == peIdx);
        peResultAt = now;
        if (peOk) {
          peScore++;
          if (++peStreak % 3 == 0) peMax = min(118, peMax + 2);
        } else peStreak = 0;
      }
    }
    display.setCursor(0, 0);
    display.print("PTS ");
    display.print(peScore);
    display.setCursor(80, 0);
    display.print("1-");
    display.print(peMax);
    display.setCursor(0, 12);
    display.print(peMode == 1 ? peSym[peIdx] : peName[peIdx]);
    if (peResultAt) {
      display.setCursor(0, 28);
      display.print(peOk ? "CORRECTO!" : "Era:");
      display.setCursor(0, 42);
      display.print(peSym[peIdx]);
      display.print(" = ");
      display.print(peName[peIdx]);
      if (now - peResultAt > 1800) peNext();
    } else {
      for (int i = 0; i < 3; i++) {
        display.setCursor(8, 26 + i * 13);
        display.print(i == peSel ? "> " : "  ");
        display.print(peMode == 1 ? peName[peOpt[i]] : peSym[peOpt[i]]);
      }
    }
  }
  display.display();
}

// ╔══════════════════════════════════════════════════════════════╗
// ║  JUEGO: MINI GRAND PRIX                                      ║
// ╚══════════════════════════════════════════════════════════════╝

//              JUEGO 4: MINI GRAND PRIX
// Circuito cerrado en vista cenital: ARRIBA/ABAJO giran,
// FIRE activa turbo. ARRIBA + ABAJO mantenidos: salir.

const float KART_LAP = 3600.0f;
const int KART_MAX = 7;              // rivales
const char* kartModes[4] = { "GRAN PREMIO", "CARRERA", "CONTRARRELOJ", "ELIMINACION" };
const char* kartModeHints[4] = { "6 pistas, puntos", "Una pista", "Tu mejor tiempo", "Sale el ultimo" };
const char* kartCars[3] = { "LIGERO", "EQUILIBRADO", "PESADO" };
const char* kartCarHints[3] = { "Acelera y gira", "De todo un poco", "Veloz y firme" };
const float kartAccel[3] = { 0.055f, 0.04f, 0.03f };
const float kartTop[3]   = { 7.6f, 8.0f, 8.5f };
const float kartTurn[3]  = { 0.085f, 0.07f, 0.058f };
const float kartKeep[3]  = { 0.25f, 0.35f, 0.55f };   // velocidad tras un choque
bool kartOut[KART_MAX], kartRecord, kartEliminated;
int kartMode = 0, kartCar = 1, kartStage, kartLaps, kartRace, kartPoints, kartRivalPts[KART_MAX];
char kartText[20];
const int KART_OBJS = 18;
const int KART_TRACKS = 6;
const char* kartNames[KART_TRACKS] = { "PRADERA", "DESIERTO", "CIUDAD NOCHE", "MONTE NIEVE", "PLAYA", "VOLCAN" };
const char* kartHints[KART_TRACKS] = { "Curvas suaves", "Rectas y arena", "Calle angosta", "Hielo: resbala", "Vaiven costero", "Lava: no salgas" };
const int kartWidth[KART_TRACKS] = { 54, 58, 42, 52, 56, 45 };
// Curvas (+ derecha, - izquierda), 300 unidades cada una
const float kartCurves[KART_TRACKS][12] = {
  { 0, 0, .6f, 1, 0, -.7f, -1, 0, .8f, -.8f, .5f, 0 },          // mixta
  { 0, 0, 0, .5f, .5f, 0, 0, 0, -1.2f, -1.2f, 0, 0 },           // largas rectas
  { 0, 1.1f, -1.1f, 0, 1, 1, -1, 0, -1.1f, 1.1f, -1, 0 },       // chicanas
  { 0, .9f, .9f, .9f, 0, -.6f, .6f, -.6f, -.9f, -.9f, 0, 0 }    // horquillas
  ,{ .4f, .8f, .4f, -.4f, -.8f, -.4f, .4f, .8f, .4f, -.4f, -.8f, -.4f }
  ,{ 0, 1.3f, 0, -1.3f, .7f, .7f, -1, 1, 0, 1.2f, -1.2f, 0 }
};
// Objetos: tipo (0 caja, 1 moneda, 2 obstaculo)
const uint8_t kartObjType[KART_TRACKS][KART_OBJS] = {
  { 1,1,1, 0,0, 2, 1,1, 2, 0,0, 1,1, 2, 0,0, 1, 2 },
  { 0,0, 1,1,1,1, 2,2, 0,0, 2, 1,1,1, 2, 0,0, 2 },
  { 1, 2, 0, 2, 1, 2, 0, 1, 2, 0, 1, 2, 0, 2, 1, 0, 2, 1 },
  { 1,1, 2, 0,0, 1, 2,2, 1,1, 0,0, 2, 1, 0, 2, 1,1 },
  { 1,1,1,1, 0,0, 2, 1,1, 0, 2, 1,1, 0,0, 2, 1,1 },
  { 2, 0, 1, 2, 2, 1, 0, 2, 1, 2, 0, 2, 1, 0, 2, 2, 0, 1 }
};
const int16_t kartObjPos[KART_TRACKS][KART_OBJS] = {
  { 300,380,460,700,700,1050,1350,1430,1650,1900,1900,2250,2330,2650,3000,3000,3250,3450 },
  { 350,350,600,680,760,840,1100,1180,1500,1500,1900,2150,2230,2310,2600,2900,2900,3300 },
  { 250,450,650,850,1050,1250,1450,1650,1850,2050,2250,2450,2650,2850,3000,3150,3300,3450 },
  { 300,380,650,900,900,1200,1500,1620,1800,1880,2100,2100,2400,2600,2850,3050,3250,3330 },
  { 200,300,400,500,800,800,1100,1400,1500,1750,2000,2300,2400,2700,2700,3000,3250,3350 },
  { 300,500,620,850,1000,1150,1350,1550,1750,1950,2150,2350,2500,2700,2900,3100,3250,3400 }
};
const int8_t kartObjLane[KART_TRACKS][KART_OBJS] = {   // en decimas
  { 0,0,0,-5,5,3,-6,-6,-2,-5,5,6,6,-5,-4,4,0,4 },
  { -3,3,7,7,7,7,-4,4,-6,6,0,-7,-7,-7,3,-3,3,0 },
  { 0,-5,5,5,-5,0,-4,4,-5,0,5,4,-4,0,5,0,-5,0 },
  { -5,-5,0,-4,4,6,-3,5,-6,-6,-5,5,0,6,0,-3,4,4 },
  { -6,-2,2,6,-4,4,0,5,5,0,-5,-5,-5,-4,4,2,0,0 },
  { 3,-4,4,0,-5,5,0,4,-4,0,3,-3,5,0,-5,5,0,0 }
};

int kartTrack = 0;
bool kartUpPrev, kartDownPrev;
float kartSlide;
uint8_t kartTaken[KART_OBJS];        // vuelta en la que se recogio
float kartRivalDist[KART_MAX], kartRivalX[KART_MAX], kartRivalStun[KART_MAX];
float kartPos, kartX, kartSpeed, kartBg;
float kartBoost, kartStar, kartHit, kartShell, kartDrift, kartMsgT;
int kartCoins, kartCount, kartPlace, kartPressAt;
bool kartFirePrev, kartRacing;
const char* kartMsg = "";
float kartRoulette, kartDraft, kartFlash, kartTime;
int kartLapNow, kartLean;
unsigned long kartLast, kartStep, kartFinishAt;

void kartSay(const char* s) { kartMsg = s; kartMsgT = 35; }

void drawKartRoad(unsigned long now);
void kartSprite(int x, int y, int w, int lean);

void kartResetRace() {
  kartPos = 0; kartX = 0; kartSpeed = 0; kartBg = 0; kartSlide = 0;
  kartBoost = kartStar = kartHit = kartShell = kartDrift = kartMsgT = 0;
  kartRoulette = kartDraft = kartFlash = kartTime = 0;
  kartCoins = 0; kartCount = 3; kartPressAt = 0;
  kartLapNow = 1; kartLean = 0;
  kartLaps = (kartMode == 3) ? 7 : 3;
  kartRacing = kartRecord = kartEliminated = false;
  kartFirePrev = true;
  kartFinishAt = 0;
  for (int i = 0; i < KART_OBJS; i++) kartTaken[i] = 0;
  for (int i = 0; i < KART_MAX; i++) {
    kartRivalDist[i] = 30.0f * (i + 1);
    kartRivalX[i] = ((i % 3) - 1) * 0.55f;
    kartRivalStun[i] = 0;
    kartOut[i] = (kartMode == 2);
  }
  kartPlace = (kartMode == 2) ? 1 : KART_MAX + 1;
}

void startKart() {
  score = 0;
  kartStage = 0;
  kartRace = kartPoints = 0;
  for (int i = 0; i < KART_MAX; i++) kartRivalPts[i] = 0;
  kartTrack = 0;
  kartResetRace();
  kartUpPrev = kartDownPrev = true;
  state = S_KART;
  kartLast = kartStep = lastActivity = millis();
}

// pantallas de seleccion: 0 modo, 1 kart, 2 pista
void kartMenu(unsigned long now, bool fire) {
  bool up = pressed(BTN_UP), down = pressed(BTN_DOWN);
  int step = 0;
  if (up && !kartUpPrev && !down) step = -1;
  if (down && !kartDownPrev && !up) step = 1;
  kartUpPrev = up; kartDownPrev = down;
  if (kartStage == 0) kartMode = (kartMode + 4 + step) % 4;
  else if (kartStage == 1) kartCar = (kartCar + 3 + step) % 3;
  else kartTrack = (kartTrack + KART_TRACKS + step) % KART_TRACKS;

  const char* title = kartStage == 0 ? "MODO" : kartStage == 1 ? "TU KART" : "PISTA";
  const char* name = kartStage == 0 ? kartModes[kartMode] : kartStage == 1 ? kartCars[kartCar] : kartNames[kartTrack];
  const char* hint = kartStage == 0 ? kartModeHints[kartMode] : kartStage == 1 ? kartCarHints[kartCar] : kartHints[kartTrack];
  display.clearDisplay();
  if (kartStage == 2) drawKartRoad(now);
  if (kartStage == 1) kartSprite(64, 41, 18 + kartCar * 6, 0);
  display.fillRect(0, 0, 128, 21, SSD1306_BLACK);
  display.fillRect(0, 43, 128, 21, SSD1306_BLACK);
  display.setTextSize(1);
  display.setTextColor(SSD1306_WHITE);
  display.setCursor(64 - (int)strlen(title) * 3, 1);
  display.print(title);
  display.setCursor(64 - (int)strlen(name) * 3, 12);
  display.print(name);
  display.setCursor(64 - (int)strlen(hint) * 3, 45);
  display.print(hint);
  display.setCursor(10, 55);
  display.print("ARRIBA/ABAJO  FIRE");
  display.display();

  if (fire && !kartFirePrev) {
    kartStage++;
    if (kartStage == 2 && kartMode == 0) kartStage = 3;   // gran premio: desde la pista 1
    if (kartStage == 3) { kartResetRace(); kartStep = now; }
  }
  kartFirePrev = fire;
}

// fin de una carrera: puntos, tiempos y puntaje
void kartFinish(unsigned long now) {
  const int pts[8] = { 15, 12, 10, 8, 6, 4, 2, 1 };
  kartFinishAt = now;
  kartFlash = 0;
  display.invertDisplay(false);
  if (kartMode == 0) {
    kartPoints += pts[kartPlace - 1];
    for (int i = 0; i < KART_MAX; i++) {
      int rank = (kartPos > kartRivalDist[i]) ? 1 : 0;
      for (int k = 0; k < KART_MAX; k++)
        if (kartRivalDist[k] > kartRivalDist[i]) rank++;
      kartRivalPts[i] += pts[rank];
    }
    score = kartPoints * 100;
  } else if (kartMode == 2) {
    char key[5];
    snprintf(key, sizeof(key), "kt%d", kartTrack);
    unsigned int t = (unsigned int)(kartTime * 10), best = prefs.getUInt(key, 0);
    if (best == 0 || t < best) { prefs.putUInt(key, t); kartRecord = true; }
    score = max(0, 10000 - (int)t * 10);
  } else {
    score = (KART_MAX + 2 - kartPlace) * 700 + kartCoins * 50;
  }
}

void kartResults(unsigned long now) {
  int overall = 1;
  for (int i = 0; i < KART_MAX; i++) if (kartRivalPts[i] > kartPoints) overall++;
  bool champion = (kartMode == 0 && kartRace == KART_TRACKS - 1);
  display.clearDisplay();
  display.setTextColor(SSD1306_WHITE);
  display.setTextSize(2);
  const char* head = kartEliminated ? "FUERA!" : champion ? "FINAL" : "META!";
  display.setCursor(64 - (int)strlen(head) * 6, 4);
  display.print(head);
  display.setTextSize(1);
  display.setCursor(16, 26);
  display.print("PUESTO ");
  display.print(kartPlace);
  display.setCursor(16, 38);
  if (kartMode == 0) {
    display.print("GENERAL ");
    display.print(overall);
    display.print("o  ");
    display.print(kartPoints);
    display.print("pts");
  } else {
    display.print("TIEMPO ");
    display.print(kartTime, 1);
    display.print("s");
  }
  if (kartRecord) {
    display.setCursor(16, 52);
    display.print("MEJOR TIEMPO!");
  }
  display.display();

  if (now - kartFinishAt > 4000) {
    if (kartMode == 0 && !champion) {
      kartRace++;
      kartTrack = kartRace;
      kartResetRace();
      kartStep = now;
    } else endGame(3);
  }
}

float kartCurveAt(float d) {
  float s = fmod(d, KART_LAP) / 300.0f;
  int i = (int)s;
  float f = s - i;
  float c = kartCurves[kartTrack][i % 12];
  if (f > 0.7f) c += (kartCurves[kartTrack][(i + 1) % 12] - c) * (f - 0.7f) / 0.3f;
  return c;
}

// Proyecta un punto a distancia d y carril lane; devuelve la escala (0..1)
float kartProject(float d, float lane, int &sx, int &sy) {
  float p = 60.0f / (d + 60.0f);
  float far = (1 - p) * (1 - p);
  sy = 22 + (int)(41 * p);
  sx = 64 + (int)(kartCurveAt(kartPos + 200) * far * 45 - kartX * p * 54 + lane * (4 + p * kartWidth[kartTrack]));
  return p;
}

void kartSprite(int x, int y, int w, int lean) {
  int h = max(3, w / 2);
  display.fillRect(x - w / 2, y - h, w, h, SSD1306_BLACK);
  display.drawRect(x - w / 2 + 1, y - h, w - 2, h - 1, SSD1306_WHITE);
  display.fillRect(x - w / 2, y - h / 2, max(2, w / 4), h / 2, SSD1306_WHITE);
  display.fillRect(x + w / 2 - max(2, w / 4), y - h / 2, max(2, w / 4), h / 2, SSD1306_WHITE);
  display.fillCircle(x + lean, y - h - w / 8, max(1, w / 6), SSD1306_WHITE);   // casco
}

void drawKartRoad(unsigned long now) {
  int hz = (((int)kartBg % 48) + 48) % 48;
  if (kartTrack == 1) display.fillCircle(108, 14, 4, SSD1306_WHITE);      // sol
  if (kartTrack == 2) display.drawCircle(112, 13, 3, SSD1306_WHITE);      // luna
  for (int x = -hz; x < 128; x += 48) {
    if (kartTrack == 0) {                                   // montanas
      display.drawLine(x, 22, x + 20, 12, SSD1306_WHITE);
      display.drawLine(x + 20, 12, x + 44, 22, SSD1306_WHITE);
    } else if (kartTrack == 1) {                            // dunas y cactus
      display.drawLine(x, 22, x + 14, 18, SSD1306_WHITE);
      display.drawLine(x + 14, 18, x + 30, 22, SSD1306_WHITE);
      display.drawFastVLine(x + 38, 14, 8, SSD1306_WHITE);
      display.drawFastHLine(x + 35, 17, 7, SSD1306_WHITE);
    } else if (kartTrack == 2) {                            // edificios
      display.drawRect(x, 13, 10, 10, SSD1306_WHITE);
      display.drawRect(x + 14, 16, 12, 7, SSD1306_WHITE);
      display.fillRect(x + 30, 11, 8, 12, SSD1306_WHITE);
      display.drawPixel(x + 4, 16, SSD1306_WHITE);
      display.drawPixel(x + 44, 12, SSD1306_WHITE);
    } else if (kartTrack == 4) {                            // palmeras y mar
      display.drawFastVLine(x + 8, 13, 9, SSD1306_WHITE);
      display.drawLine(x + 2, 16, x + 8, 12, SSD1306_WHITE);
      display.drawLine(x + 8, 12, x + 14, 16, SSD1306_WHITE);
      display.drawFastHLine(x + 20, 19, 10, SSD1306_WHITE);
      display.drawFastHLine(x + 34, 17, 8, SSD1306_WHITE);
    } else if (kartTrack == 5) {                            // volcanes
      display.drawLine(x, 22, x + 14, 12, SSD1306_WHITE);
      display.drawFastHLine(x + 14, 12, 8, SSD1306_WHITE);
      display.drawLine(x + 22, 12, x + 36, 22, SSD1306_WHITE);
      display.drawPixel(x + 18 + (int)(now / 120) % 3, 11 - (int)(now / 90) % 4, SSD1306_WHITE);
    } else {                                                // pinos
      display.fillTriangle(x, 22, x + 5, 11, x + 10, 22, SSD1306_WHITE);
      display.drawTriangle(x + 16, 22, x + 28, 13, x + 40, 22, SSD1306_WHITE);
    }
  }
  if (kartTrack == 3)                                       // nieve cayendo
    for (int i = 0; i < 14; i++)
      display.drawPixel((i * 37 + now / 90) % 128, (i * 23 + now / 45) % 64, SSD1306_WHITE);
  display.drawFastHLine(0, 22, 128, SSD1306_WHITE);

  float ahead = kartCurveAt(kartPos + 200);
  for (int y = 24; y < 64; y++) {
    float p = (y - 22) / 41.0f;
    float d = 60.0f / p - 60.0f;
    float w = kartPos + d;
    bool stripe = ((int)(w / 50)) & 1;
    int c = 64 + (int)(ahead * (1 - p) * (1 - p) * 45 - kartX * p * 54);
    int half = 4 + (int)(p * kartWidth[kartTrack]);
    int edge = stripe ? 2 + (int)(p * 4) : 1;
    display.drawFastHLine(c - half - edge, y, edge, SSD1306_WHITE);
    display.drawFastHLine(c + half, y, edge, SSD1306_WHITE);
    if (stripe) display.drawFastHLine(c, y, 1 + (int)(p * 2), SSD1306_WHITE);
    if (fmod(w, KART_LAP) < 35)                      // meta a cuadros
      for (int x = c - half + ((y & 2) ? 4 : 0); x < c + half; x += 8)
        display.drawFastHLine(x, y, 4, SSD1306_WHITE);
  }
}

void drawKart(unsigned long now) {
  display.clearDisplay();
  drawKartRoad(now);
  int sx, sy;
  float lapPos = fmod(kartPos, KART_LAP);
  for (int i = KART_OBJS - 1; i >= 0; i--) {
    float d = fmod(kartObjPos[kartTrack][i] - lapPos + KART_LAP, KART_LAP);
    int lap = (int)((kartPos + d) / KART_LAP) + 1;
    if (d > 500 || kartTaken[i] == lap) continue;
    float p = kartProject(d, kartObjLane[kartTrack][i] / 10.0f, sx, sy);
    int s = 2 + (int)(p * 7);
    if (kartObjType[kartTrack][i] == 0) {                       // caja sorpresa
      display.fillRect(sx - s / 2, sy - s - 2, s + 1, s + 1, SSD1306_BLACK);
      display.drawRect(sx - s / 2, sy - s - 2, s + 1, s + 1, SSD1306_WHITE);
      display.drawPixel(sx, sy - s / 2 - 2, SSD1306_WHITE);
    } else if (kartObjType[kartTrack][i] == 1) {                // moneda
      display.drawCircle(sx, sy - s / 2 - 1, max(1, s / 2), SSD1306_WHITE);
    } else {                                         // platano
      display.fillTriangle(sx - s / 2, sy, sx + s / 2, sy, sx, sy - s, SSD1306_WHITE);
    }
  }
  for (int i = 0; i < KART_MAX; i++) {
    float d = kartRivalDist[i] - kartPos;
    if (kartOut[i] || d < 0 || d > 500) continue;
    float p = kartProject(d, kartRivalX[i], sx, sy);
    int wob = kartRivalStun[i] > 0 ? (int)((now / 60) % 5) - 2 : 0;
    kartSprite(sx + wob, sy, 4 + (i % 3) * 2 + (int)(p * 13), 0);
  }
  if (kartShell > 0) display.fillCircle(64, 30 + (int)kartShell * 2, 2, SSD1306_WHITE);

  // kart del jugador (parpadea con estrella o tras un golpe)
  if (!((kartStar > 0 || kartHit > 0) && ((now / 80) % 2))) kartSprite(64 + kartLean, 63, 16 + kartCar * 4, kartLean);
  if (kartBoost > 0) {
    display.drawLine(58, 63, 50, 60 + (now / 50) % 4, SSD1306_WHITE);
    display.drawLine(70, 63, 78, 60 + (now / 50) % 4, SSD1306_WHITE);
  }
  if (kartDrift > 12)
    for (int i = 0; i < 4; i++)
      display.drawPixel((i < 2 ? 50 : 78) + random(-4, 5), 60 + random(0, 4), SSD1306_WHITE);

  display.setTextSize(1);
  display.setTextColor(SSD1306_WHITE);
  display.setCursor(0, 0);
  display.print("V");
  display.print(min(kartLaps, (int)(kartPos / KART_LAP) + 1));
  display.print("/");
  display.print(kartLaps);
  display.setCursor(30, 0);
  display.print("$");
  display.print(kartCoins);
  display.setCursor(62, 0);
  display.print(kartPlace);
  display.print("o");
  display.drawRect(90, 1, 38, 5, SSD1306_WHITE);     // velocimetro
  display.fillRect(91, 2, min(36, (int)(kartSpeed * 3)), 3, SSD1306_WHITE);

  display.drawFastHLine(0, 8, 128, SSD1306_WHITE);   // progreso de carrera
  for (int i = 0; i < KART_MAX; i++) {
    int x = (int)min(125.0f, kartRivalDist[i] * 125.0f / (KART_LAP * kartLaps));
    if (!kartOut[i]) display.drawFastVLine(x, 7, 3, SSD1306_WHITE);
  }
  display.fillRect((int)min(125.0f, kartPos * 125.0f / (KART_LAP * kartLaps)), 6, 3, 5, SSD1306_WHITE);

  if (kartRoulette > 0) {
    const char* names[4] = { "TURBO", "ESTRELLA", "CAPARAZON", "RAYO" };
    const char* n = names[(now / 90) % 4];
    display.setCursor(64 - (int)strlen(n) * 3, 12);
    display.print(n);
  } else if (kartMsgT > 0) {
    display.setCursor(64 - (int)strlen(kartMsg) * 3, 12);
    display.print(kartMsg);
  }
  if (!kartRacing) {
    display.setTextSize(2);
    display.setCursor(59, 28);
    display.print(kartCount);
  }
  display.invertDisplay(kartFlash > 0);
  display.display();
}

void kartGiveItem() {
  int place = kartPlace;
  int item = random(3);
  if (place >= 3 && random(100) < 30) item = 3;      // rayo si vas atras
  if (item == 0) { kartBoost = 45; kartSay("TURBO!"); }
  else if (item == 1) { kartStar = 150; kartSay("ESTRELLA!"); }
  else if (item == 3) {
    for (int k = 0; k < KART_MAX; k++) kartRivalStun[k] = 75;
    kartFlash = 5; kartSay("RAYO!");
  } else {
    int best = -1;
    for (int k = 0; k < KART_MAX; k++)
      if (!kartOut[k] && kartRivalDist[k] > kartPos && (best < 0 || kartRivalDist[k] < kartRivalDist[best])) best = k;
    if (best >= 0) { kartRivalStun[best] = 60; kartShell = 10; kartSay("CAPARAZON!"); }
    else { kartBoost = 45; kartSay("TURBO!"); }
  }
}

void kartCrash(const char* why) {
  if (kartHit > 0 || kartStar > 0) return;
  kartSpeed *= kartKeep[kartCar];
  kartHit = 45;
  kartBoost = kartDrift = 0;
  kartSay(why);
}

void updateKart(unsigned long now) {
  float dt = constrain((now - kartLast) / 33.0f, 0.4f, 2.0f);
  kartLast = now;
  bool fire = pressed(BTN_FIRE);

  if (kartStage < 3) { kartMenu(now, fire); return; }
  lastActivity = now;
  if (kartFinishAt) { kartResults(now); return; }

  if (!kartRacing) {                                 // semaforo y salida turbo
    if (fire && !kartFirePrev) kartPressAt = kartCount;
    if (!fire) kartPressAt = 0;
    kartFirePrev = fire;
    if (now - kartStep >= 850) {
      kartStep = now;
      if (--kartCount == 0) {
        kartRacing = true;
        if (kartPressAt == 1) { kartBoost = 40; kartSay("SALIDA TURBO!"); }
        else if (kartPressAt > 1) { kartHit = 30; kartSay("MOTOR AHOGADO"); }
        else kartSay("YA!");
      }
    }
    drawKart(now);
    return;
  }

  // temporizadores
  float* timers[5] = { &kartBoost, &kartStar, &kartHit, &kartShell, &kartMsgT };
  for (int i = 0; i < 5; i++) *timers[i] = max(0.0f, *timers[i] - dt);
  for (int i = 0; i < KART_MAX; i++) kartRivalStun[i] = max(0.0f, kartRivalStun[i] - dt);

  kartTime += (dt * 33.0f) / 1000.0f;
  kartFlash = max(0.0f, kartFlash - dt);
  if (kartRoulette > 0) {
    kartRoulette -= dt;
    if (kartRoulette <= 0) kartGiveItem();
  }

  // direccion
  int dir = (pressed(BTN_DOWN) ? 1 : 0) - (pressed(BTN_UP) ? 1 : 0);
  float curve = kartCurveAt(kartPos);
  kartLean = dir * 2;
  float ratio = min(1.0f, kartSpeed / 8.0f);
  float grip = (kartTrack == 3) ? 0.08f : 1.0f;       // hielo: poca adherencia
  kartSlide += (dir - kartSlide) * min(1.0f, grip * dt);
  kartX += (kartSlide * kartTurn[kartCar] * ratio - curve * ratio * 0.04f) * dt;
  kartX = constrain(kartX, -1.4f, 1.4f);
  kartBg += curve * kartSpeed * 0.12f * dt;

  // acelerador
  float top = kartTop[kartCar] + kartCoins * 0.1f;
  if (kartStar > 0) top = 10.5f;
  if (kartBoost > 0) top = 12.0f;
  if (fabs(kartX) > 1.0f && kartStar <= 0 && kartBoost <= 0) top = (kartTrack == 5) ? 2.0f : (kartTrack == 1) ? 2.5f : 3.5f;   // fuera de pista
  float target = (fire || kartBoost > 0) ? top : 0;
  float rate = (kartBoost > 0) ? 0.2f : (target > kartSpeed ? kartAccel[kartCar] : 0.05f);
  kartSpeed += (target - kartSpeed) * rate * dt;
  kartPos += kartSpeed * dt;

  // derrape: girar hacia la curva acelerando carga un mini turbo
  if (fire && fabs(curve) > 0.4f && dir * curve > 0 && ratio > 0.7f) kartDrift += dt;
  else {
    if (kartDrift > 30) { kartBoost = 30; kartSay("MINI TURBO!"); }
    kartDrift = 0;
  }

  // objetos
  float lapPos = fmod(kartPos, KART_LAP);
  for (int i = 0; i < KART_OBJS; i++) {
    float d = fmod(kartObjPos[kartTrack][i] - lapPos + KART_LAP, KART_LAP);
    int lap = (int)((kartPos + d) / KART_LAP) + 1;
    if (d > 30 || kartTaken[i] == lap) continue;
    if (fabs(kartX - kartObjLane[kartTrack][i] / 10.0f) > 0.3f) continue;
    kartTaken[i] = lap;
    if (kartObjType[kartTrack][i] == 1) kartCoins = min(10, kartCoins + 1);
    else if (kartObjType[kartTrack][i] == 2) { const char* obst[6] = { "PLATANO!", "ROCA!", "ACEITE!", "MUNECO!", "CANGREJO!", "LAVA!" }; kartCrash(obst[kartTrack]); }
    else if (kartRoulette <= 0) kartRoulette = 30;
  }

  // rivales
  kartPlace = 1;
  for (int i = 0; i < KART_MAX; i++) {
    if (kartOut[i]) continue;
    float gap = kartRivalDist[i] - kartPos;
    float v = 6.6f + i * 0.2f;
    if (gap > 250) v -= 1.0f;
    if (gap < -250) v += 1.2f;
    if (kartRivalStun[i] > 0) v = 2.0f;
    kartRivalDist[i] += v * dt;
    kartRivalX[i] = sin(kartRivalDist[i] / 260.0f + i * 2.1f) * 0.65f;
    if (fabs(kartRivalDist[i] - kartPos) < 22 && fabs(kartRivalX[i] - kartX) < 0.35f) {
      if (kartStar > 0) kartRivalStun[i] = 60;
      else kartCrash("CHOQUE!");
    }
    if (kartRivalDist[i] > kartPos) kartPlace++;
  }

  bool draft = false;                                // rebufo
  for (int i = 0; i < KART_MAX; i++) {
    float gap = kartRivalDist[i] - kartPos;
    if (!kartOut[i] && gap > 22 && gap < 120 && fabs(kartRivalX[i] - kartX) < 0.25f) draft = true;
  }
  kartDraft = draft ? kartDraft + dt : 0;
  if (kartDraft > 40) { kartBoost = 25; kartDraft = 0; kartSay("REBUFO!"); }

  int lapNow = (int)(kartPos / KART_LAP) + 1;
  if (lapNow > kartLapNow) {
    kartLapNow = lapNow;
    if (kartMode == 3) {                                // eliminacion
      int last = -1;
      for (int i = 0; i < KART_MAX; i++)
        if (!kartOut[i] && (last < 0 || kartRivalDist[i] < kartRivalDist[last])) last = i;
      if (last >= 0 && kartPos < kartRivalDist[last]) kartEliminated = true;
      else if (last >= 0) { kartOut[last] = true; kartSay("RIVAL FUERA!"); }
    } else if (lapNow <= kartLaps) {
      snprintf(kartText, sizeof(kartText), "VUELTA %d", lapNow);
      kartSay(lapNow == kartLaps ? "ULTIMA VUELTA!" : kartText);
    }
  }

  if (kartEliminated || kartPos >= KART_LAP * kartLaps) { kartFinish(now); return; }
  drawKart(now);
}

// ╔══════════════════════════════════════════════════════════════╗
// ║  NOTICIAS DE ASTRONOMIA                                      ║
// ╚══════════════════════════════════════════════════════════════╝

const int NEWS_MAX = 6;
const int NEWS_CHARS = 900;       // texto maximo por noticia
const int NEWS_LINES = 80;
const char* NEWS_URL = "https://www.universetoday.com/rss.xml";
 
String newsTxt[NEWS_MAX];
int newsCount = 0, newsSel = 0;
long newsSlot = 0;                // turno (6am / 6pm) de lo guardado
bool newsOld = false;
String newsErr = "";
unsigned long newsIntento = 0;    // ultimo intento automatico
int newsStart[NEWS_LINES], newsLen[NEWS_LINES], newsTotal = 0, newsTop = 0;
 
void newsMensaje(const char* s) {
  display.clearDisplay();
  display.setTextSize(1);
  display.setTextColor(SSD1306_WHITE);
  display.setCursor(64 - (int)strlen(s) * 3, 28);
  display.print(s);
  display.display();
}
 
// UTF-8 -> caracteres de la pantalla (CP437)
String newsLimpiar(String s) {
  s.replace("&nbsp;", " ");
  s.replace("&amp;", "&");
  s.replace("&quot;", "\"");
  s.replace("&#39;", "'");
  s.replace("\r", " ");
  s.replace("\n", " ");
 
  String o;
  o.reserve(s.length());
  for (unsigned int i = 0; i < s.length(); i++) {
    uint8_t c = s[i];
    if (c < 0x80) { o += (char)c; continue; }
    uint8_t n = s[i + 1];
    if (c == 0xC2) {
      i++;
      if (n == 0xBF) o += (char)0xA8;
      else if (n == 0xA1) o += (char)0xAD;
      else if (n == 0xB0) o += (char)0xF8;
      else if (n == 0xAB || n == 0xBB) o += '"';
      else o += ' ';
    } else if (c == 0xC3) {
      i++;
      switch (n) {
        case 0xA1: o += (char)0xA0; break;
        case 0xA9: o += (char)0x82; break;
        case 0xAD: o += (char)0xA1; break;
        case 0xB3: o += (char)0xA2; break;
        case 0xBA: o += (char)0xA3; break;
        case 0xB1: o += (char)0xA4; break;
        case 0x91: o += (char)0xA5; break;
        case 0xBC: o += (char)0x81; break;
        case 0x89: o += (char)0x90; break;
        case 0x81: o += 'A'; break;
        case 0x8D: o += 'I'; break;
        case 0x93: o += 'O'; break;
        case 0x9A: o += 'U'; break;
        default:   o += ' ';
      }
    } else if (c == 0xE2 && n == 0x80) {
      uint8_t t = s[i + 2];
      i += 2;
      if (t == 0x98 || t == 0x99) o += '\'';
      else if (t == 0x9C || t == 0x9D) o += '"';
      else if (t == 0x93 || t == 0x94) o += '-';
      else if (t == 0xA6) o += "...";
      else o += ' ';
    } else {
      if ((c & 0xF0) == 0xE0) i += 2;
      else if ((c & 0xF8) == 0xF0) i += 3;
      else i += 1;
    }
  }
  o.trim();
  return o;
}
 
// Junta el texto de los parrafos <p> hasta llegar a "fin"
void newsParrafos(WiFiClient* st, String& out, unsigned int minimo, const char* fin) {
  String par;
  bool inP = false;
  int vacios = 0;
  while ((int)out.length() < NEWS_CHARS && vacios < 3) {
    String tok = st->readStringUntil('>');
    if (tok.length() == 0) { vacios++; continue; }
    vacios = 0;
    int lt = tok.lastIndexOf('<');
    String texto = (lt >= 0) ? tok.substring(0, lt) : tok;
    String tag = (lt >= 0) ? tok.substring(lt + 1) : String("");
    if (inP && par.length() < 1500) par += texto;
    if (tag == "p" || tag.startsWith("p ")) {
      inP = true;
      par = "";
    } else if (tag == "/p" && inP) {
      inP = false;
      String limpio = newsLimpiar(par);
      if (limpio.length() > minimo) out += " " + limpio;
    }
    if (tag == fin || (lt < 0 && tok.endsWith(fin))) break;
  }
}
 
bool newsAbrirUrl(WiFiClientSecure& client, HTTPClient& http, const String& url) {
  client.setInsecure();
  http.useHTTP10(true);
  http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);
  http.setTimeout(8000);
  if (!http.begin(client, url)) return false;
  http.setUserAgent("Mozilla/5.0 (ESP32)");
  int code = http.GET();
  if (code != HTTP_CODE_OK) { newsErr = "HTTP " + String(code); http.end(); return false; }
  http.getStreamPtr()->setTimeout(4000);
  return true;
}
 
bool newsDescargar() {
  String cab[NEWS_MAX], resumen[NEWS_MAX], link[NEWS_MAX];
  int n = 0;
  {                                              // 1) lista de noticias
    WiFiClientSecure client;
    HTTPClient http;
    if (!newsAbrirUrl(client, http, NEWS_URL)) return false;
    WiFiClient* st = http.getStreamPtr();
    while (n < NEWS_MAX && st->find("<item>")) {
      if (!st->find("<title><![CDATA[")) break;
      String titulo = st->readStringUntil(']');
      if (!st->find("<link>")) break;
      String url = st->readStringUntil('<');
      if (!st->find("<pubDate>")) break;
      String fecha = st->readStringUntil('<');
      // fuera las notas politicas
      if (titulo.indexOf("Accords") >= 0 || titulo.indexOf("Budget") >= 0 ||
          titulo.indexOf("Congress") >= 0 || titulo.indexOf("Senate") >= 0) continue;
      if (!st->find("<description><![CDATA[")) break;
      if (!st->find("/></p>")) break;            // salta la foto
      cab[n] = fecha.substring(5, 11) + ". " + newsLimpiar(titulo) + ". | ";
      link[n] = url;
      resumen[n] = "";
      newsParrafos(st, resumen[n], 0, "]]");
      n++;
    }
    http.end();
  }
  if (n == 0) return false;
 
  for (int i = 0; i < n; i++) {                  // 2) texto de cada articulo
    String cuerpo = "";
    WiFiClientSecure client;
    HTTPClient http;
    if (newsAbrirUrl(client, http, link[i])) {
      WiFiClient* st = http.getStreamPtr();
      if (st->find("</h1>")) newsParrafos(st, cuerpo, 80, "/article");
      http.end();
    }
    // si el articulo no se pudo leer, queda el resumen
    String texto = cab[i] + (cuerpo.length() > resumen[i].length() ? cuerpo : resumen[i]);
    if ((int)texto.length() > NEWS_CHARS)
      texto = texto.substring(0, texto.lastIndexOf(' ', NEWS_CHARS)) + "...";
    newsTxt[i] = texto;
  }
  newsCount = n;
  return true;
}
 
void newsCargar() {
  newsSlot = prefs.getInt("nslot", 0);
  newsCount = min((int)prefs.getInt("ncnt", 0), NEWS_MAX);
  char key[4] = "n0";
  for (int i = 0; i < newsCount; i++) {
    key[1] = '0' + i;
    newsTxt[i] = prefs.getString(key, "");
  }
}
 
void newsGuardar() {
  char key[4] = "n0";
  for (int i = 0; i < newsCount; i++) {
    key[1] = '0' + i;
    prefs.putString(key, newsTxt[i]);
  }
  prefs.putInt("ncnt", newsCount);
  prefs.putInt("nslot", newsSlot);
}
 
// Cada turno dura 12 h y empieza a las 6:00 o a las 18:00
long newsTurno() {
  uint64_t ms = (uint64_t)baseDays * 86400000ULL + baseMsOfDay + (nowMs64() - baseMs);
  return (long)((ms / 3600000ULL - 6) / 12);
}
 
bool newsRelojOk() { return time(nullptr) > 1700000000; }
 
// Parte la noticia actual en lineas de 21 letras ('|' = salto de linea)
void newsPartir() {
  newsTotal = 0;
  newsTop = 0;
  if (newsCount == 0) return;
  const char* s = newsTxt[newsSel].c_str();
  int len = strlen(s), pos = 0;
  while (pos < len && newsTotal < NEWS_LINES) {
    while (s[pos] == ' ') pos++;
    int n = 0, espacio = 0;
    while (n < 21 && s[pos + n] && s[pos + n] != '|') {
      if (s[pos + n] == ' ') espacio = n;
      n++;
    }
    if (n == 21 && s[pos + n] && s[pos + n] != ' ' && espacio) n = espacio;
    newsStart[newsTotal] = pos;
    newsLen[newsTotal++] = n;
    pos += n;
    if (s[pos] == '|') pos++;
  }
}
 
// Conecta, pone en hora y descarga si empezo un turno nuevo
bool newsActualizar() {
  newsMensaje("Buscando noticias...");
  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  unsigned long t0 = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - t0 < 10000) delay(100);
  newsErr = (WiFi.status() == WL_CONNECTED) ? "SIN HORA" : "SIN WIFI";
 
  bool ok = false;
  if (WiFi.status() == WL_CONNECTED) {
    configTime((long)(TZ_HOURS * 3600), 0, "pool.ntp.org", "time.nist.gov");
    struct tm t;
    newsErr = "NO LEYO EL FEED";
    if (getLocalTime(&t, 8000)) {
      baseDays = daysFromCivil(t.tm_year + 1900, t.tm_mon + 1, t.tm_mday);
      baseMsOfDay = (uint64_t)(t.tm_hour * 3600L + t.tm_min * 60 + t.tm_sec) * 1000ULL;
      baseMs = nowMs64();
      if (newsCount > 0 && newsSlot == newsTurno()) ok = true;
      else if (newsDescargar()) {
        newsSlot = newsTurno();
        newsGuardar();
        ok = true;
      }
    }
  }
  WiFi.disconnect(true);
  WiFi.mode(WIFI_OFF);
  if (!ok) { newsMensaje(newsErr.c_str()); delay(5000); }
  return ok;
}
 
// Descarga sola en standby; si falla, reintenta a los 15 minutos
void newsAutomatico() {
  if (newsIntento && millis() - newsIntento < 900000UL) return;
  if (newsRelojOk() && newsSlot == newsTurno()) return;
  newsCargar();
  if (newsRelojOk() && newsCount > 0 && newsSlot == newsTurno()) return;
  newsIntento = millis();
  newsActualizar();
}
 
void abrirNoticias() {
  newsCargar();
  newsSel = 0;
  newsOld = false;
  if (!(newsRelojOk() && newsCount > 0 && newsSlot == newsTurno()))
    newsOld = !newsActualizar();
  newsPartir();
  state = S_NEWS;
  lastActivity = millis();
}
 
void showNews() {
  display.clearDisplay();
  display.fillRect(0, 0, 128, 9, SSD1306_WHITE);
  display.setTextSize(1);
  display.setTextColor(SSD1306_BLACK);
  display.setCursor(1, 1);
  display.print(newsOld ? "SIN ACTUALIZAR " : "ASTRONOMIA ");
  if (newsCount) {
    display.setCursor(108, 1);
    display.print(newsSel + 1);
    display.print("/");
    display.print(newsCount);
  }
  display.setTextColor(SSD1306_WHITE);
 
  if (newsCount == 0) {
    display.setCursor(0, 24);
    display.print("Sin noticias.");
    display.setCursor(0, 34);
    display.print("Revisa el WiFi.");
  }
  for (int r = 0; r < 6 && newsTop + r < newsTotal; r++) {
    int l = newsTop + r;
    display.setCursor(0, 11 + r * 9 - (r > 0));
    for (int k = 0; k < newsLen[l]; k++) display.write(newsTxt[newsSel][newsStart[l] + k]);
  }
  // barra de avance de la lectura
  if (newsTotal > 6)
    display.drawFastVLine(127, 10 + 44 * newsTop / (newsTotal - 6), 10, SSD1306_WHITE);
  display.display();
}

// ╔══════════════════════════════════════════════════════════════╗
// ║  PROXIMOS LANZAMIENTOS                                       ║
// ╚══════════════════════════════════════════════════════════════╝

const int LCH_MAX = 5;
const char* LCH_URL =
  "https://ll.thespacedevs.com/2.3.0/launches/upcoming/?mode=list&limit=5&hide_recent_previous=true";
 
String lchName[LCH_MAX];
int64_t lchNet[LCH_MAX];          // hora del lanzamiento (segundos UTC)
int lchPrec[LCH_MAX];             // 0-2 = hora conocida; mas = aproximada
int lchCount = 0, lchSel = 0;
int64_t lchSync = 0;              // cuando se descargo
 
void lchCargar() {
  lchSync = prefs.getLong64("lsync", 0);
  lchCount = min((int)prefs.getInt("lcnt", 0), LCH_MAX);
  for (int i = 0; i < lchCount; i++) {
    lchName[i] = prefs.getString(("ln" + String(i)).c_str(), "");
    lchNet[i] = prefs.getLong64(("lt" + String(i)).c_str(), 0);
    lchPrec[i] = prefs.getInt(("lp" + String(i)).c_str(), 99);
  }
}
 
bool lchDescargar() {
  WiFiClientSecure client;
  HTTPClient http;
  if (!newsAbrirUrl(client, http, LCH_URL)) return false;
  WiFiClient* st = http.getStreamPtr();
  int n = 0;
  if (st->find("\"results\"")) {
    while (n < LCH_MAX && st->find("/2.3.0/launches/")) {
      if (!st->find("\"name\":\"")) break;
      String nombre = st->readStringUntil('"');
      if (!st->find("\"net\":\"")) break;
      String f = st->readStringUntil('"');          // 2027-01-05T14:30:00Z
      if (!st->find("\"net_precision\":")) break;
      if (!st->find("\"id\":")) break;
      int prec = st->readStringUntil(',').toInt();
 
      long dia = daysFromCivil(f.substring(0, 4).toInt(), f.substring(5, 7).toInt(),
                               f.substring(8, 10).toInt());
      lchNet[n] = (int64_t)dia * 86400 + f.substring(11, 13).toInt() * 3600
                  + f.substring(14, 16).toInt() * 60 + f.substring(17, 19).toInt();
      lchName[n] = newsLimpiar(nombre);
      lchPrec[n] = prec;
      n++;
    }
  }
  http.end();
  if (n == 0) return false;
 
  lchCount = n;
  lchSync = time(nullptr);
  for (int i = 0; i < n; i++) {
    prefs.putString(("ln" + String(i)).c_str(), lchName[i]);
    prefs.putLong64(("lt" + String(i)).c_str(), lchNet[i]);
    prefs.putInt(("lp" + String(i)).c_str(), lchPrec[i]);
  }
  prefs.putInt("lcnt", n);
  prefs.putLong64("lsync", lchSync);
  return true;
}
 
void abrirLanzamientos() {
  lchCargar();
  lchSel = 0;
 
  // se actualiza si no hay datos o tienen mas de 6 horas
  if (!newsRelojOk() || lchCount == 0 || time(nullptr) - lchSync > 6 * 3600) {
    newsMensaje("Buscando...");
    WiFi.mode(WIFI_STA);
    WiFi.begin(WIFI_SSID, WIFI_PASS);
    WiFi.setTxPower(WIFI_POWER_8_5dBm);
    unsigned long t0 = millis();
    while (WiFi.status() != WL_CONNECTED && millis() - t0 < 10000) delay(100);
 
    bool ok = false;
    if (WiFi.status() == WL_CONNECTED) {
      configTime((long)(TZ_HOURS * 3600), 0, "pool.ntp.org", "time.nist.gov");
      struct tm t;
      if (getLocalTime(&t, 8000)) ok = lchDescargar();
    }
    WiFi.disconnect(true);
    WiFi.mode(WIFI_OFF);
    if (!ok) { newsMensaje("No se actualizo"); delay(2000); }
  }
 
  state = S_LAUNCH;
  lastActivity = millis();
}
 
void showLaunch() {
  display.clearDisplay();
  display.fillRect(0, 0, 128, 9, SSD1306_WHITE);
  display.setTextSize(1);
  display.setTextColor(SSD1306_BLACK);
  display.setCursor(1, 1);
  display.print("LANZAMIENTOS ");
  if (lchCount) {
    display.setCursor(108, 1);
    display.print(lchSel + 1);
    display.print("/");
    display.print(lchCount);
  }
  display.setTextColor(SSD1306_WHITE);
  if (lchCount == 0) {
    display.setCursor(0, 28);
    display.print("Sin datos");
    display.display();
    return;
  }
 
  printWrapped(lchName[lchSel].c_str(), 0, 12, 21, 3, 8);   // cohete | mision
 
  // fecha en hora local
  int64_t local = lchNet[lchSel] + (int64_t)(TZ_HOURS * 3600);
  int y, m, d;
  civilFromDays((long)(local / 86400), y, m, d);
  int hh = (local % 86400) / 3600, mi = (local % 3600) / 60;
 
  char b[32];
  int prec = lchPrec[lchSel];
  if (prec <= 2 && newsRelojOk()) {
    int64_t dif = lchNet[lchSel] - (int64_t)time(nullptr);
    char signo = dif >= 0 ? '-' : '+';
    if (dif < 0) dif = -dif;
    snprintf(b, sizeof(b), "T%c %dd %02d:%02d:%02d", signo, (int)(dif / 86400),
             (int)(dif % 86400 / 3600), (int)(dif % 3600 / 60), (int)(dif % 60));
    display.setCursor(0, 42);
    display.print(b);
    snprintf(b, sizeof(b), "%d %s %02d:%02d", d, monthAbbr[m - 1], hh, mi);
  } else {
    display.setCursor(0, 42);
    display.print("Por confirmar");
    // sin hora exacta se muestra la fecha UTC
    civilFromDays((long)(lchNet[lchSel] / 86400), y, m, d);
    if (prec <= 5) snprintf(b, sizeof(b), "Aprox: %d %s %d", d, monthAbbr[m - 1], y);
    else snprintf(b, sizeof(b), "Aprox: %s %d", monthAbbr[m - 1], y);
  }
  display.setCursor(0, 55);
  display.print(b);
  display.display();
}

// ╔══════════════════════════════════════════════════════════════╗
// ║  MENU: estado                                                ║
// ╚══════════════════════════════════════════════════════════════╝
int menuSel = 0;
int menuTop = 0;
const int MENU_VISIBLE = 4;

void goMenu() {
  state = S_MENU;
  menuSel = 0;
  menuTop = 0;
  lastActivity = millis();
}

// ╔══════════════════════════════════════════════════════════════╗
// ║  REGISTRO CENTRAL DE PANTALLAS                               ║
// ╚══════════════════════════════════════════════════════════════╝

// PARA AGREGAR UNA FUNCION NUEVA (en este mismo archivo):
//   1. Escribe su seccion con  abrirX()  y  dibujarX()
//   2. Agrega S_X al enum AppState (seccion TIPOS DE DATOS)
//   3. Ponla antes de la seccion MENU: estado
//   4. Agrega UNA entrada en la tabla de abajo

void showMenu();
void selectMenu();
void botonesStandby(unsigned long now);

#define REPETIR 1   // mantener ARRIBA/ABAJO repite
#define SALIR   2   // ARRIBA + ABAJO permite salir


void abrirFormulas() {
  eqIdx = 0;
  showingSolution = false;
  state = S_EQUATIONS;
  lastActivity = millis();
  showEquation();
}

void botonesNada(unsigned long) {}

void botonesLanzamientos(unsigned long) {
  if (evUp && lchCount)   lchSel = (lchSel + lchCount - 1) % lchCount;
  if (evDown && lchCount) lchSel = (lchSel + 1) % lchCount;
  if (evFire) enterStandby();
}

void botonesNoticias(unsigned long) {
  if (evUp && newsTop > 0) newsTop--;
  if (evDown && newsTop < newsTotal - 6) newsTop++;
  if (evFire && newsCount) {
    newsSel = (newsSel + 1) % newsCount;
    newsPartir();
  }
}

void botonesMenu(unsigned long);

void botonesFormulas(unsigned long) {
  if (evUp)   { eqIdx = (eqIdx + NUM_EQ - 1) % NUM_EQ; showingSolution = false; }
  if (evDown) { eqIdx = (eqIdx + 1) % NUM_EQ;          showingSolution = false; }
  if (evFire) showingSolution = !showingSolution;
}

void botonesCalendario(unsigned long now) {
  if (evUp)   calMove(-calStep(0, now));
  if (evDown) calMove(calStep(1, now));
  if (evFire) { infoPage = 0; infoDirty = true; state = S_INFO; }
}

void botonesInfo(unsigned long now) {
  if (evUp)   calMove(-calStep(0, now));
  if (evDown) calMove(calStep(1, now));
  if (evFire) {
    if (infoPage == 0) infoPage = 1;
    else state = S_CAL;
  }
}

void botonesSolar(unsigned long now) {
  if (evUp)   solMove(calStep(0, now));
  if (evDown) solMove(-calStep(1, now));
  if (evFire) solSel = (solSel + 1) % 6;
}

void botonesFin(unsigned long now) {
  if (now - gameOverTime >= 2500) goMenu();
}

// El orden de las entradas con nombre es el orden del menu
const Pantalla pantallas[] = {
  { S_SHOOTER, "Nave espacial",     startShooter, botonesNada, updateShooter, idleLimit, SALIR },
  { S_PONG,    "Pong",              startPong,    botonesNada, updatePong,    idleLimit, SALIR },
  { S_RUNNER,  "Electron saltarin", startRunner,  botonesNada, updateRunner,  idleLimit, SALIR },
  { S_KART,    "Mini Grand Prix",   startKart,    botonesNada, updateKart,    idleLimit, SALIR },
  { S_EQUATIONS, "Derivadas e integrales", abrirFormulas, botonesFormulas,
      [](unsigned long) { showEquation(); }, idleLimit, 0 },
  { S_SOLAR,   "Sistema solar",     startSolarSys, botonesSolar,
      [](unsigned long) { showSolarSys(); }, 120000UL, REPETIR | SALIR },
  { S_MORSE,   "Clave Morse",       startMorse,   botonesNada, updateMorse,   idleLimit, SALIR },
  { S_TABLA,   "Tabla periodica",   startTabla,   botonesNada, updateTabla,   idleLimit, SALIR },

  // Pantallas internas
  { S_STANDBY, nullptr, nullptr, botonesStandby, showStandby, 0, 0 },
  { S_MENU,    nullptr, nullptr, botonesMenu,
      [](unsigned long) { showMenu(); }, idleLimit, REPETIR },
  { S_CAL,     nullptr, nullptr, botonesCalendario,
      [](unsigned long) { showCalendar(); }, idleLimit, REPETIR | SALIR },
  { S_INFO,    nullptr, nullptr, botonesInfo,
      [](unsigned long) { showInfo(); }, idleLimit, REPETIR | SALIR },
  { S_NEWS,    nullptr, nullptr, botonesNoticias,
      [](unsigned long) { showNews(); }, 120000UL, REPETIR | SALIR },
  { S_LAUNCH,  nullptr, nullptr, botonesLanzamientos,
      [](unsigned long) { showLaunch(); }, 120000UL, SALIR },
  { S_OVER,    nullptr, nullptr, botonesFin, botonesNada, idleLimit, 0 },
};
const int NUM_PANTALLAS = sizeof(pantallas) / sizeof(pantallas[0]);

// ╔══════════════════════════════════════════════════════════════╗
// ║  MENU Y BOTONES EN REPOSO                                    ║
// ╚══════════════════════════════════════════════════════════════╝

int menuCantidad() {
  int n = 0;
  for (int i = 0; i < NUM_PANTALLAS; i++) if (pantallas[i].menu) n++;
  return n;
}

void showMenu() {
  const int total = menuCantidad();
  display.clearDisplay();
  display.setTextSize(1);
  display.setTextColor(SSD1306_WHITE);
  display.setCursor(3, 2);
  display.print("CENTRO DE JUEGOS");
  display.drawFastHLine(0, 11, 128, SSD1306_WHITE);

  if (menuSel < menuTop) menuTop = menuSel;
  if (menuSel >= menuTop + MENU_VISIBLE) menuTop = menuSel - MENU_VISIBLE + 1;

  for (int row = 0; row < MENU_VISIBLE; row++) {
    int item = menuTop + row;
    if (item >= total) break;
    int y = 14 + row * 12;
    if (item == menuSel) display.fillRoundRect(1, y, 119, 11, 2, SSD1306_WHITE);
    display.setTextColor(item == menuSel ? SSD1306_BLACK : SSD1306_WHITE);
    display.setCursor(5, y + 2);
    // las entradas del menu van primero en la tabla
    display.print(item + 1);
    display.print(". ");
    display.print(pantallas[item].menu);
  }

  display.drawFastVLine(124, 14, 47, SSD1306_WHITE);
  int thumbH = max(7, 47 * MENU_VISIBLE / total);
  int thumbY = 14 + (total > MENU_VISIBLE ? (47 - thumbH) * menuTop / (total - MENU_VISIBLE) : 0);
  display.fillRect(122, thumbY, 5, thumbH, SSD1306_WHITE);
  display.display();
}

void selectMenu() { pantallas[menuSel].abrir(); }

void botonesMenu(unsigned long) {
  const int total = menuCantidad();
  if (evUp)   menuSel = (menuSel + total - 1) % total;
  if (evDown) menuSel = (menuSel + 1) % total;
  if (evFire) selectMenu();
}

// Toque corto = calendario / animacion. Mantener 2 s = noticias / lanzamientos
void botonesStandby(unsigned long now) {
  static bool upArmado = false, dnArmado = false;
  if (!waking && evUp) upArmado = true;
  if (!waking && evDown) dnArmado = true;
  if (evFire || (pressed(BTN_UP) && pressed(BTN_DOWN))) upArmado = dnArmado = false;

  if (upArmado) {
    if (!pressed(BTN_UP)) { upArmado = false; goCalendar(); return; }
    if (now - holdStart[0] >= 2000) { upArmado = false; abrirNoticias(); return; }
  }
  if (dnArmado) {
    if (!pressed(BTN_DOWN)) {
      dnArmado = false;
      anim = (anim + 1) % ANIM_COUNT;
      onAnimChange(now);
    } else if (now - holdStart[1] >= 2000) {
      dnArmado = false;
      abrirLanzamientos();
      return;
    }
  }

  if (evFire && !waking && now - standbyStart > 500) {
    if (anim == 0) {
      waking = true;
      wakeAt = now + 600;
      setMood(M_WIDE);
    } else {
      goMenu();
    }
  }
  if (waking && now >= wakeAt) {
    waking = false;
    goMenu();
  }
}

// ╔══════════════════════════════════════════════════════════════╗
// ║  ARRANQUE                                                    ║
// ╚══════════════════════════════════════════════════════════════╝

void setup() {
  pinMode(BTN_UP, INPUT_PULLUP);
  pinMode(BTN_DOWN, INPUT_PULLUP);
  pinMode(BTN_FIRE, INPUT_PULLUP);

  Wire.begin(PIN_SDA, PIN_SCL);
  Wire.setClock(100000);
  if (!display.begin(SSD1306_SWITCHCAPVCC, OLED_ADDRESS)) {
    while (true) delay(100);
  }
  display.cp437(true);
  display.setRotation(2);
  randomSeed(esp_random());

  prefs.begin("nave", false);
  for (int i = 0; i < NUM_RECORDS; i++) hi[i] = prefs.getInt(hiKeys[i], 0);
  anim = prefs.getUChar("anim", 0);
  if (anim >= ANIM_COUNT) anim = 0;

  initTodayFromCompile();
#if USE_NTP
  syncTimeNTP();
#endif

  display.clearDisplay();
  display.display();
  eH = 3;               // arranca con los ojos cerrados
  enterStandby();
}

// ╔══════════════════════════════════════════════════════════════╗
// ║  BUCLE PRINCIPAL (normalmente no hay que tocarlo)            ║
// ╚══════════════════════════════════════════════════════════════╝

const Pantalla& pantallaActual() {
  for (int i = 0; i < NUM_PANTALLAS; i++)
    if (pantallas[i].id == state) return pantallas[i];
  return pantallas[0];
}

void loop() {
  unsigned long now = millis();
  repeatOn = pantallaActual().opciones & REPETIR;
  pollButtons(now);
  if (state == S_STANDBY && !waking && !anyButtonPressed()) newsAutomatico();

  // ARRIBA + ABAJO ~1 s: volver
  if (pantallaActual().opciones & SALIR) {
    if (pressed(BTN_UP) && pressed(BTN_DOWN)) {
      if (bothSince == 0) bothSince = now;
      else if (now - bothSince > 800) {
        bothSince = 0;
        display.invertDisplay(false);
        if (state == S_CAL || state == S_INFO) enterStandby();
        else goMenu();
      }
    } else {
      bothSince = 0;
    }
  }

  // inactividad
  unsigned long reposo = pantallaActual().reposo;
  if (reposo && now - lastActivity >= reposo) {
    display.invertDisplay(false);
    enterStandby();
  }

  pantallaActual().botones(now);

  if (now - lastFrame < frameInterval) return;
  lastFrame = now;
  pantallaActual().dibujar(now);
}
