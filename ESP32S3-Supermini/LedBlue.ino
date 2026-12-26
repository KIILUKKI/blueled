// Libraries: FastLED. Board: ESP32 / ESP32-S3
#include <FastLED.h>
#include <BLEDevice.h>
#include <Preferences.h>

#define LED_PIN     12
#define RC_PIN      11
#define NUM_LEDS    10    // per side (both strips share data)
#define MAX_MA      400   // per strip = 800 mA total
#define SAFE_BRIGHT 100   // 100 % in the app
#define N_FX        24
#define SERVICE_UUID "4fafc201-1fb5-459e-8fcc-c5c9c331914b"
#define CHAR_UUID    "beb5483e-36e1-4688-b7f5-ea07361b26a8"

struct Settings {
  uint8_t on=1, mode=0, r=0, g=190, b=255, r2=0, g2=0, b2=0;
  uint8_t bri=255, spd=5, inten=128, pal=0, autoSec=0, act=3, inv=0;
} s;

CRGB leds[NUM_LEDS], fx[NUM_LEDS];
const CRGBPalette16 pals[] = {RainbowColors_p, OceanColors_p, LavaColors_p, ForestColors_p, PartyColors_p, HeatColors_p};
Preferences prefs;
BLECharacteristic *chr;
QueueHandle_t cmds;
uint32_t changedAt = 0;
struct MyColors { uint8_t n = 0, c[8][3] = {}; } my;   // saved in the car

volatile uint32_t riseUs=0, pulseUs=1500, lastPulseMs=0;
volatile bool newPulse=false;
void IRAM_ATTR rcIsr() {
  if (digitalRead(RC_PIN)) riseUs = micros();
  else if (riseUs) {
    uint32_t w = micros() - riseUs;
    if (w > 800 && w < 2200) { pulseUs = w; newPulse = true; lastPulseMs = millis(); }
  }
}

class CharCB : public BLECharacteristicCallbacks {
  void onWrite(BLECharacteristic *c) override {
    char buf[24] = {0};
    strncpy(buf, c->getValue().c_str(), sizeof(buf) - 1);
    xQueueSend(cmds, buf, 0);
  }
};
class ServerCB : public BLEServerCallbacks {
  void onDisconnect(BLEServer*) override { BLEDevice::startAdvertising(); }
};

void publish() {
  char o[220];
  int len = snprintf(o, sizeof(o), "%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u",
    s.on,s.mode,s.r,s.g,s.b,s.r2,s.g2,s.b2,s.bri,s.spd,s.inten,s.pal,s.autoSec,s.act,s.inv);
  len += snprintf(o+len, sizeof(o)-len, ",%u", my.n);
  for (int i=0;i<my.n;i++) len += snprintf(o+len, sizeof(o)-len, ",%u,%u,%u", my.c[i][0], my.c[i][1], my.c[i][2]);
  chr->setValue(o);
}

bool loadPreset(int n) {
  char key[4]; snprintf(key, sizeof(key), "p%d", n);
  if (prefs.getBytesLength(key) != sizeof(s)) return false;
  uint8_t act = s.act, inv = s.inv;
  prefs.getBytes(key, &s, sizeof(s));
  s.act = act; s.inv = inv; changedAt = millis();
  return true;
}

void setMode(int m) { s.mode = constrain(m, 0, N_FX-1); s.on = 1; changedAt = millis(); }

void handle(const char *c) {
  int v, r, g, b;
  if (sscanf(c,"C:%d,%d,%d",&r,&g,&b)==3) { s.r=r; s.g=g; s.b=b; s.pal=0; s.on=1;
    if (s.mode==5 || s.mode==7 || s.mode==8) setMode(0); }
  else if (sscanf(c,"D:%d,%d,%d",&r,&g,&b)==3) { s.r2=r; s.g2=g; s.b2=b; }
  else if (sscanf(c,"M:%d",&v)==1) setMode(v);
  else if (sscanf(c,"O:%d",&v)==1) s.on = v != 0;
  else if (sscanf(c,"B:%d",&v)==1) s.bri = constrain(v,10,255);
  else if (sscanf(c,"S:%d",&v)==1) s.spd = constrain(v,1,10);
  else if (sscanf(c,"I:%d",&v)==1) s.inten = constrain(v,0,255);
  else if (sscanf(c,"P:%d",&v)==1) s.pal = constrain(v,0,6);
  else if (sscanf(c,"A:%d",&v)==1) s.autoSec = constrain(v,0,60);
  else if (sscanf(c,"PS:%d",&v)==1) { char k[4]; snprintf(k,sizeof(k),"p%d",constrain(v,0,4)); prefs.putBytes(k,&s,sizeof(s)); }
  else if (sscanf(c,"PL:%d",&v)==1) loadPreset(constrain(v,0,4));
  else if (sscanf(c,"RC_ACT:%d",&v)==1) s.act = constrain(v,0,5);
  else if (sscanf(c,"LA:%d,%d,%d",&r,&g,&b)==3) {
    if (my.n < 8) { my.c[my.n][0]=r; my.c[my.n][1]=g; my.c[my.n][2]=b; my.n++; prefs.putBytes("mc",&my,sizeof(my)); }
  }
  else if (sscanf(c,"LD:%d",&v)==1) {
    if (v >= 0 && v < my.n) { memmove(my.c[v], my.c[v+1], (my.n-v-1)*3); my.n--; prefs.putBytes("mc",&my,sizeof(my)); }
  }
  else if (sscanf(c,"RC_INV:%d",&v)==1) s.inv = v != 0;
  else if (!strcmp(c,"SAVE")) prefs.putBytes("s2",&s,sizeof(s));
}

void buttonAction() {
  static uint8_t color = 0, preset = 4;
  const CRGB list[] = {CRGB(0,190,255), CRGB::Red, CRGB(0,255,0), CRGB(180,0,255), CRGB::White};
  if (s.act == 1) setMode((s.mode + 1) % N_FX);
  else if (s.act == 2) s.on = !s.on;
  else if (s.act == 3) {             // colors, then off
    color = (color + 1) % 6;
    s.on = color < 5;
    if (s.on) { s.r=list[color].r; s.g=list[color].g; s.b=list[color].b; s.pal=0; s.mode=0; changedAt=millis(); }
  } else if (s.act == 4) {
    for (int i=0;i<5;i++) { preset = (preset + 1) % 5; if (loadPreset(preset)) break; }
  }
  else if (s.act == 5 && my.n) {      // my colors, then off
    static uint8_t next = 0;
    if (next > my.n) next = 0;
    s.on = next < my.n;
    if (s.on) { s.r=my.c[next][0]; s.g=my.c[next][1]; s.b=my.c[next][2]; s.pal=0; s.mode=0; changedAt=millis(); }
    next++;
  }
  publish();
}

void rcButton() {
  static int8_t state = -1;
  static uint8_t count = 0;
  if (millis() - lastPulseMs > 200) { state = -1; count = 0; return; }
  if (!newPulse) return;
  newPulse = false;
  uint32_t w = pulseUs;
  bool on  = s.inv ? w < 1300 : w > 1700;
  bool off = s.inv ? w > 1450 : w < 1550;
  int8_t target = on ? 1 : (off ? 0 : state);
  if (target == state) { count = 0; return; }
  if (++count < 3) return;
  bool pressed = state == 0 && target == 1;
  state = target; count = 0;
  if (pressed) buttonAction();
}

CRGB col(uint8_t x) {
  if (s.pal) return ColorFromPalette(pals[s.pal-1], x);
  return CRGB(s.r, s.g, s.b);
}

void render(uint32_t t) {
  const int N = NUM_LEDS;
  CRGB bg(s.r2, s.g2, s.b2);
  uint8_t k = t / 12;
  int step = t / 80;
  int tri = abs((int)(step % (2*N-2)) - (N-1));
  // trail effects keep the previous frame
  if (s.mode==6 || (s.mode>=11 && s.mode<=14) || s.mode==19) fadeToBlackBy(fx, N, 40 + (255 - s.inten)/3);
  else fill_solid(fx, N, bg);

  for (int i=0;i<N;i++) {
    uint8_t x = i * 255 / N;
    switch (s.mode) {
      case 0: fx[i] = col(x); break;
      case 1: fx[i] = blend(bg, col(x), sin8(t/8)); break;
      case 2: if ((step/N)%2 ? i > step%N : i <= step%N) fx[i] = col(x); break;
      case 3: if ((i + N - step%N) % 5 < 2) fx[i] = col(x); break;
      case 4: if ((t/70)%2) fx[i] = col(x); break;
      case 5: fx[i] = CHSV(x + k, 255, 255); break;
      case 7: { bool left = (t/250)%2==0; if ((t/60)%2==0 && (i<N/2)==left) fx[i] = left ? CRGB::Red : CRGB::Blue; } break;
      case 8: fx[i] = HeatColor(inoise8(i*70, t/3)); break;
      case 9: fx[i] = blend(bg, col(x), 50); if (random8() < s.inten/12) fx[i] = CRGB::White; break;
      case 10: if ((i + step) % 3 == 0) fx[i] = col(x); break;
      case 15: fx[i] = blend(bg, col(x + k), beatsin8(s.spd*12, 20, 255)); break;
      case 16: fx[i] = col(sin8(x + k) + k); if (!s.pal) fx[i].nscale8(sin8(x*2 + t/6)); break;
      case 17: fx[i] = blend(bg, col(x), sin8(t/6 + i*97)); break;
      case 18: { uint16_t p = t % 1200; if (p < 120 || (p > 250 && p < 370)) fx[i] = col(x); } break;
      case 20: fx[i] = blend(CRGB(s.r,s.g,s.b), bg, triwave8(x/2 + k)); break;
      case 22: fx[i] = col(inoise8(i*60, t/8)); fx[i].nscale8(qadd8(40, inoise8(i*90+500, t/5))); break;
    }
  }
  switch (s.mode) {
    case 6: fx[tri] = col(tri*25); break;
    case 11: fx[step % N] = col(k); break;
    case 12: if (step % (N*2) < N) fx[step % (N*2)] = col(k); break;
    case 13: if (random8() < s.inten) fx[random8(N)] = s.pal ? col(random8()) : CRGB(CHSV(random8(),220,255)); break;
    case 14: for (int j=0;j<3;j++) fx[beatsin16(s.spd*(j+2),0,N-1)] = col(j*85); break;
    case 19: fx[tri] = col(0); fx[N-1-tri] = col(128); break;
    case 21: { float p = (t % 900) / 900.0f; fx[(int)(4*p*(1-p)*(N-1) + 0.5f)] = col(k); } break;
    case 23: if (random8() < s.inten/10) fill_solid(fx, N, CRGB::White); break;
  }
}

void effects() {
  static uint32_t last=0, t=0, autoAt=0;
  uint32_t now = millis();
  if (now - last < 20) return;
  t += (now - last) * s.spd / 5;
  last = now;
  if (s.autoSec && s.on && now - autoAt > s.autoSec * 1000UL) { autoAt = now; setMode((s.mode+1) % N_FX); publish(); }
  if (s.on) render(t); else fill_solid(fx, NUM_LEDS, CRGB::Black);
  if (now - changedAt < 600) nblend(leds, fx, NUM_LEDS, 30);   // crossfade
  else memcpy(leds, fx, sizeof(fx));
  FastLED.setBrightness(scale8(s.bri, SAFE_BRIGHT));
  FastLED.show();
}

void setup() {
  FastLED.addLeds<WS2812B, LED_PIN, GRB>(leds, NUM_LEDS);
  FastLED.setMaxPowerInVoltsAndMilliamps(5, MAX_MA);
  prefs.begin("driftled");
  if (prefs.getBytesLength("s2") == sizeof(s)) prefs.getBytes("s2", &s, sizeof(s));
  if (prefs.getBytesLength("mc") == sizeof(my)) prefs.getBytes("mc", &my, sizeof(my));
  pinMode(RC_PIN, INPUT_PULLDOWN);
  attachInterrupt(digitalPinToInterrupt(RC_PIN), rcIsr, CHANGE);

  cmds = xQueueCreate(16, 24);
  BLEDevice::init("DriftCar-LED");
  BLEServer *server = BLEDevice::createServer();
  server->setCallbacks(new ServerCB());
  BLEService *svc = server->createService(SERVICE_UUID);
  chr = svc->createCharacteristic(CHAR_UUID, BLECharacteristic::PROPERTY_READ | BLECharacteristic::PROPERTY_WRITE);
  chr->setCallbacks(new CharCB());
  publish();
  svc->start();
  BLEAdvertising *adv = BLEDevice::getAdvertising();
  adv->addServiceUUID(SERVICE_UUID);
  adv->setScanResponse(true);
  BLEDevice::startAdvertising();
}

void loop() {
  char cmd[24];
  while (xQueueReceive(cmds, cmd, 0)) { handle(cmd); publish(); }
  rcButton();
  effects();
  delay(1);
}
