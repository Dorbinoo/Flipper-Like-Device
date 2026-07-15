/*
 * ============================================================================
 *  XIAO ESP32-S3 RESEARCH MULTI-TOOL
 * ============================================================================
 *  A self-contained, Wi-Fi-served research bench for RF / IR / NFC work on a
 *  Seeed XIAO ESP32-S3 + XIAO Expansion Board. Boots its own access point and
 *  serves a single-page dashboard (web_ui.h) over a live WebSocket -- no cloud,
 *  no app, no internet. Educational / authorized-lab use.
 *
 *  ---- FEATURES ------------------------------------------------------------
 *    Dashboard  live temp / pressure / altitude / Sub-GHz RSSI / uptime / heap
 *               + per-subsystem up/down status
 *
 *    NFC        (PN532, 13.56 MHz, I2C) always-armed IRQ reader -> UID + type
 *               + NDEF Type-4 tag emulation (phone reads a URL record)
 *               + tag writing: NTAG/Ultralight pages, Mifare Classic blocks
 *
 *    Infrared   (HX1838 RX + 2N3904/IR-LED TX driver)
 *               receive + decode -> protocol / value / bits
 *               + replay: decoded, raw-timing, and full A/C state frames
 *               + manual send with a preset code library (NEC remote kit,
 *                 LG / Samsung / Sony TVs; Sceptre = Sony SIRC) + repeat count
 *               + capture-to-preset: save real-remote captures as named codes
 *
 *    Sub-GHz    (CC1101, SPI) live RSSI, RSSI sweep, frequency analyzer
 *               + configurable freq / modulation / data-rate / bandwidth / PA
 *               + fixed-code (RCSwitch) capture + replay  -- carrier-sensed
 *               + raw OOK envelope capture + bit-bang replay -- carrier-sensed
 *               + 8-slot saved-code bank + manual fixed-code send + repeat count
 *
 *    System     I2C bus scan, client count, heap / PSRAM
 *
 *    Wireless   passive WiFi scan (SSID/RSSI/channel/encryption) + passive BLE
 *               scan (address/name/RSSI). Scanning only -- no attacks.
 *    Apps       Snake on the OLED (web d-pad / arrow keys) + PCF8563 RTC clock
 *
 *  ---- CAPABILITY & LIMITS (honest) ----------------------------------------
 *    Does NOT do 125 kHz LF RFID (PN532 is 13.56 MHz only), iButton/1-Wire
 *    (no hardware), rolling-code / encrypted replay (cryptographically futile
 *    for anyone), or Mifare cracking. TX only on ISM bands into gear you own
 *    or are authorized to test.
 *
 *  ---- ARCHITECTURE --------------------------------------------------------
 *    - WebSocket callbacks run in the AsyncTCP task and only set volatile
 *      request flags / small structs; ALL I2C/SPI happens in loop() workers.
 *    - No delay() outside init. Sweep/analyzer are non-blocking; capture uses
 *      carrier-sensing so the radio's edge ISR only attaches on a real signal
 *      (prevents the ambient-noise interrupt storm that modulates the rail).
 *    - Brief blocking only for on-demand TX bursts and the NFC emulation
 *      session (which pumps ws.cleanupClients() so sockets don't rot).
 *
 *  ---- PIN MAP (XIAO board label -> ESP32-S3 GPIO) -------------------------
 *    I2C SDA D4/GPIO5   I2C SCL D5/GPIO6   (OLED 0x3C, RTC 0x51, PN532 0x24,
 *                                           BMP280 0x76/0x77)
 *    PN532 IRQ D1/GPIO2      IR RX D7/GPIO44      IR TX D6/GPIO43
 *    CC1101  SCK D8/GPIO7  MISO D9/GPIO8  MOSI D10/GPIO9  CSN D2/GPIO3  GDO0 D0/GPIO1
 *
 *  ---- IR-LED TX DRIVER (low-side switch on D6/GPIO43) ---------------------
 *    GPIO43 --[470R]--> 2N3904 base ; 10k base->GND pulldown ;
 *    IR-LED anode --[22R]--> 3V3 ; LED cathode --> collector ; emitter --> GND
 *
 *  ---- BUILD ---------------------------------------------------------------
 *    Board  : XIAO_ESP32S3    Tools > USB CDC On Boot: ENABLED
 *    Core   : arduino-esp32 v3.x
 *    AP     : SSID "XIAO-Multitool"  pass "research123"  ->  http://192.168.4.1/
 *    Libraries (Library Manager):
 *      ESP Async WebServer + Async TCP  (both by ESP32Async)
 *      Adafruit BMP280 / Adafruit PN532 / Adafruit SSD1306 (+ Adafruit GFX)
 *      IRremoteESP8266 (>=2.8.6)
 *      SmartRC-CC1101-Driver-Lib (LSatan)
 *      RCSwitch ("rc-switch")
 *      (BLE scanner uses the built-in ESP32 BLE library -- no extra install;
 *       set ENABLE_BLE 0 near the top to compile it out)
 *    Files  : multitool_web.ino + web_ui.h  (same sketch folder)
 * ============================================================================
 */

#include <WiFi.h>
#include <AsyncTCP.h>
#include <ESPAsyncWebServer.h>
#include <Wire.h>
#include <Adafruit_BMP280.h>
#include <Adafruit_PN532.h>
#include <Adafruit_SSD1306.h>
#include <Adafruit_GFX.h>
#include <IRremoteESP8266.h>
#include <IRrecv.h>
#include <IRsend.h>
#include <IRutils.h>
#include <ELECHOUSE_CC1101_SRC_DRV.h>
#include <RCSwitch.h>

// ---- Optional BLE scanner --------------------------------------------------
// WiFi (the access point) and BLE share one 2.4 GHz radio; coexistence can be
// flaky and the BLE stack is memory-heavy. If the device gets unstable or the
// sketch won't fit, set this to 0 to compile BLE out entirely.
#define ENABLE_BLE 1
#if ENABLE_BLE
  #include <BLEDevice.h>
  #include <BLEScan.h>
  #include <BLEAdvertisedDevice.h>
#endif

#include "web_ui.h"

// ---------------------------------------------------------------------------
// Access point
// ---------------------------------------------------------------------------
static const char *AP_SSID = "XIAO-Multitool";
static const char *AP_PASS = "research123";     // >= 8 chars (WPA2). Change me.

// ---------------------------------------------------------------------------
// Pin map (board label -> GPIO)
// ---------------------------------------------------------------------------
static const uint8_t PIN_I2C_SDA   = 5;
static const uint8_t PIN_I2C_SCL   = 6;
static const uint8_t PIN_PN532_IRQ = 2;
static const uint8_t PIN_PN532_RST = 255;
static const uint8_t PIN_IR_RX     = 44;
static const uint8_t PIN_IR_TX     = 43;  // D6 / GPIO43 (U0TXD) -> 470R -> 2N3904 base -> IR LED.
                                           // Shared physical pin with UART0-TX, but Serial runs
                                           // over USB-CDC so UART0 is free for RMT IR use here.
static const uint8_t PIN_CC_SCK    = 7;
static const uint8_t PIN_CC_MISO   = 8;
static const uint8_t PIN_CC_MOSI   = 9;
static const uint8_t PIN_CC_CSN    = 3;
static const uint8_t PIN_CC_GDO0   = 1;

static const uint8_t ADDR_OLED  = 0x3C;
static const uint8_t ADDR_RTC   = 0x51;
static const uint8_t ADDR_PN532 = 0x24;
static const uint8_t ADDR_BMP_A = 0x76;
static const uint8_t ADDR_BMP_B = 0x77;

static const float CC_FREQ_MHZ   = 433.92f;
static const float SEA_LEVEL_HPA = 1013.25f;

// Sub-GHz sweep window (433 ISM)
static const float   SWEEP_START = 433.05f;
static const float   SWEEP_STOP  = 434.79f;
static const uint8_t SWEEP_STEPS = 28;
static const uint32_t SWEEP_DWELL = 8;          // ms between phases (PLL settle)

// Gated fixed-code capture window length
static const uint32_t RF_CAPTURE_MS = 10000;

// NFC emulation session length (blocks loop() while active -- see notes)
static const uint32_t NFC_EMU_SESSION_MS = 15000;

// NDEF record to present when emulating. URI prefix 0x04 = "https://".
static const char   *EMU_URL         = "example.com";
static const uint8_t  EMU_URI_PREFIX = 0x04;

// ---------------------------------------------------------------------------
// Drivers + server
// ---------------------------------------------------------------------------
Adafruit_BMP280  bmp;
Adafruit_PN532   nfc(PIN_PN532_IRQ, PIN_PN532_RST, &Wire);
Adafruit_SSD1306 oled(128, 64, &Wire, -1);
static const uint16_t kIrCaptureBufferSize = 1024;  // enough for most raw remotes
static const uint8_t  kIrTimeoutMs         = 15;
IRrecv           irrecv(PIN_IR_RX, kIrCaptureBufferSize, kIrTimeoutMs, true);
IRsend           irsend(PIN_IR_TX);
decode_results   irRes;
RCSwitch         mySwitch;

AsyncWebServer   server(80);
AsyncWebSocket   ws("/ws");

// ---------------------------------------------------------------------------
// Presence + telemetry
// ---------------------------------------------------------------------------
bool bmpOK=false, nfcOK=false, oledOK=false, ccOK=false;
uint8_t bmpAddr=0;

float tC=0, pHpa=0, altM=0;
int   ccRssi=0; uint8_t ccMarc=0;

// ---- CC1101 runtime configuration (changeable live from the Sub-GHz tab) ---
float   ccFreq   = CC_FREQ_MHZ;   // TX/RX centre frequency (MHz)
uint8_t ccMod    = 2;             // modulation: 0=2-FSK 1=GFSK 2=ASK/OOK 3=4-FSK 4=MSK
float   ccDRate  = 4.8f;          // data rate (kBaud)
float   ccRxBW   = 200.0f;        // RX bandwidth (kHz)
int8_t  ccTxDbm  = 10;            // TX power (dBm): -30,-20,-15,-10,0,5,7,10
uint8_t ccRepeat = 8;             // repeat transmits for replay/raw/manual
volatile bool reqCcApply=false;   // "apply config" flag (SPI happens in worker)

// Frequency-analyzer scan list (common Sub-GHz ISM channels, MHz).
const float CC_SCAN_FREQS[] = {
  300.00f, 303.87f, 304.25f, 310.00f, 315.00f, 318.00f, 330.00f, 348.00f,
  387.00f, 390.00f, 418.00f, 433.075f, 433.42f, 433.92f, 434.42f, 434.775f,
  438.90f, 868.35f, 868.95f, 915.00f
};
const uint8_t CC_SCAN_N = sizeof(CC_SCAN_FREQS)/sizeof(CC_SCAN_FREQS[0]);
volatile bool reqAnalyze=false;

// ---- Raw OOK capture/replay (for signals RCSwitch can't decode) -----------
// Captures the raw mark/space envelope on GDO0 via an edge ISR, and replays it
// by bit-banging GDO0 in async TX mode. Complements the RCSwitch fixed-code
// path: RCSwitch decodes known OOK protocols, this reproduces ANY OOK burst.
#define RF_RAW_MAX 512
volatile uint32_t rawBuf[RF_RAW_MAX];
volatile uint16_t rawIdx=0;
volatile uint32_t rawLastEdge=0;
volatile bool     rawCapturing=false;      // ISR-active flag
uint32_t savedRaw[RF_RAW_MAX]; uint16_t savedRawLen=0;
bool rawCaptureActive=false; uint32_t rawCaptureUntil=0;
bool rawArmed=false;                       // carrier-sensing: ISR not attached until signal seen
static const int8_t RAW_RSSI_THRESH = -78; // dBm; only capture above this (kills ambient-noise storm)
volatile bool reqRawCapture=false, reqRawReplay=false;

// ---- WiFi / BLE scanners --------------------------------------------------
volatile bool reqWifiScan=false;
bool wifiScanRunning=false;
#if ENABLE_BLE
volatile bool reqBleScan=false;
bool bleReady=false;
#endif

// ---- Snake (rendered on the OLED, controlled from the web d-pad) ----------
#define SNAKE_CW   32        // grid columns (128px / 4)
#define SNAKE_CH   16        // grid rows    (64px  / 4)
#define SNAKE_CELL 4
#define SNAKE_MAX  200
bool     gameActive=false, snakeDead=false;
uint8_t  snakeX[SNAKE_MAX], snakeY[SNAKE_MAX];
uint16_t snakeLen=0, snakeScore=0;
int8_t   snakeDX=1, snakeDY=0;
uint8_t  foodX=0, foodY=0;
uint32_t tSnake=0;
static const uint32_t SNAKE_TICK_MS=140;
volatile bool reqSnakeStart=false, reqSnakeStop=false;
volatile int8_t reqSnakeDir=-1;      // 0=up 1=down 2=left 3=right

// ---- RTC (PCF8563 @ 0x51, raw I2C -- no library) --------------------------
bool rtcOK=false;
volatile bool reqRtcRead=false;
struct RtcSetReq { volatile bool pending=false; uint8_t hh=0,mm=0,ss=0; } rtcSetReq;
uint32_t nfcCount=0;
char lastUid[24]="--"; uint8_t lastUidLen=0;
char lastIrProto[20]="--"; char lastIrVal[20]="0"; uint16_t lastIrBits=0;

// Replayable copy of the last captured IR frame. Known protocols replay via
// decode_type/value/bits; unrecognized remotes fall back to the raw mark/
// space timing capture (converted once at capture time, not at replay time).
bool          haveIrCode    = false;
decode_type_t lastIrType    = decode_type_t::UNKNOWN;
uint64_t      lastIrValue64 = 0;
uint16_t      lastIrBitsCap = 0;
uint16_t      lastIrRaw[1024];    // enlarged: A/C raw frames far exceed 200 marks
uint16_t      lastIrRawLen  = 0;
// A/C and other long "stateful" protocols carry their payload in a byte array
// (irRes.state[]), not in the 64-bit value. Stash it so replay can reproduce
// the full frame via irsend.send(type, state, nbytes).
uint8_t       lastIrState[kStateSizeMax];
uint16_t      lastIrStateBytes = 0;   // >0 => last capture was a state-array frame

// Sub-GHz captured fixed-code (RCSwitch) -- "last capture" slot
bool     haveRfCode=false;
uint32_t lastRfValue=0;
uint16_t lastRfBits=0;
uint8_t  lastRfProto=1;
uint16_t lastRfPulse=0;

// Sub-GHz saved-code bank -- named slots so you're not limited to only
// ever having the single most recent capture. Fixed-code only, same as
// the rest of the Sub-GHz tooling -- own/authorized gear.
struct RfSavedCode {
  bool     used=false;
  char     label[16]={0};
  uint32_t value=0;
  uint16_t bits=0;
  uint8_t  protocol=1;
  uint16_t pulse=0;
};
static const uint8_t RF_SAVED_MAX = 8;
RfSavedCode rfSaved[RF_SAVED_MAX];

struct RfSaveReq   { volatile bool pending=false; char label[16]={0}; } rfSaveReq;
struct RfManualReq {
  volatile bool pending=false;
  uint8_t  protocol=1;
  uint16_t pulse=0;
  uint16_t bits=0;
  uint32_t value=0;
} rfManualReq;
volatile bool reqRfSendSlot=false; uint8_t rfSendSlotIdx=0;
volatile bool reqRfDelSlot=false;  uint8_t rfDelSlotIdx=0;

// IR manual send -- type a protocol name + hex value + bit count and
// transmit it directly, no capture required.
struct IrManualReq {
  volatile bool pending=false;
  char     proto[16]={0};
  uint64_t value=0;
  uint16_t bits=0;
  uint16_t repeat=0;            // extra protocol repeat frames (0 = send once)
} irManualReq;
// Repeat count for "Replay last" (set from the ir:replay command).
volatile uint16_t irReplayRepeat=0;

// ---------------------------------------------------------------------------
// Cross-task request flags (set in WS callback, serviced in loop)
// ---------------------------------------------------------------------------
volatile bool reqNfcAck=false, reqSweep=false, reqI2cScan=false;
volatile bool reqNfcEmu=false, reqRfReplay=false, reqRfCapture=false;
volatile bool reqIrReplay=false;

struct NfcWriteReq {
  volatile bool pending=false;
  char type=0;                  // 'U' = NTAG/Ultralight page, 'C' = Mifare Classic block
  uint8_t addr=0;               // page (U) or block (C) number
  uint8_t data[16]={0};
  uint8_t dataLen=0;
} nfcWriteReq;

// NFC state machine
enum NfcState { NFC_ARM, NFC_WAIT };
NfcState nfcState = NFC_ARM;

// Ownership lock for the PN532. Only one "session" -- the always-armed
// background reader, a write, or an emulation -- may talk to the chip at a
// time. Without this, the background reader's own InListPassiveTarget
// command collides with write/emulate's commands on the same PN532, which is
// why both were failing every time (not intermittently): nfcWork() ran first
// in loop() and always got one more command in right before the request-
// triggered functions sent theirs.
bool nfcBusy = false;

// Sweep state machine
bool sweepActive=false; uint8_t sweepIdx=0; bool sweepPhaseSet=true;
int8_t sweepRssi[SWEEP_STEPS]; uint32_t tSweep=0;

// Fixed-code capture window
bool rfCaptureActive=false; uint32_t rfCaptureUntil=0;
bool rfCaptureArmed=false;                 // carrier-sensing: RCSwitch RX off until signal seen

// Scheduler
uint32_t tTele=0, tOled=0, tCc=0, tBmp=0;
static const uint32_t TELE_PERIOD=500, OLED_PERIOD=500, CC_PERIOD=400, BMP_PERIOD=2000;

// ===========================================================================
//  WebSocket helpers
// ===========================================================================
void wsSend(const char *json) { ws.textAll(json); }

void pushTelemetry() {
  char buf[520];
  snprintf(buf, sizeof(buf),
    "{\"t\":\"tele\",\"temp\":\"%.2f\",\"pres\":\"%.2f\",\"alt\":\"%.1f\","
    "\"rssi\":%d,\"marc\":\"0x%02X\",\"nfc\":%lu,\"up\":%lu,"
    "\"cli\":%d,\"heap\":%u,\"psram\":%u,\"ap\":\"%s\","
    "\"rfcode\":%d,\"cap\":%d,\"freq\":\"%.3f\",\"mod\":%u,\"rawcap\":%d,\"rawlen\":%u,"
    "\"mods\":{\"bmp\":%d,\"nfc\":%d,\"ir\":1,\"cc\":%d,\"oled\":%d}}",
    tC, pHpa, altM, ccRssi, ccMarc, (unsigned long)nfcCount,
    (unsigned long)(millis()/1000), WiFi.softAPgetStationNum(),
    (unsigned)ESP.getFreeHeap(), (unsigned)ESP.getFreePsram(),
    WiFi.softAPIP().toString().c_str(),
    haveRfCode ? 1 : 0, (rfCaptureActive||rawCaptureActive) ? 1 : 0,
    ccFreq, ccMod, rawCaptureActive ? 1 : 0, savedRawLen,
    bmpOK, nfcOK, ccOK, oledOK);
  wsSend(buf);
}

void pushNfc(const char *uid, uint8_t len, const char *kind) {
  char buf[128];
  snprintf(buf, sizeof(buf),
    "{\"t\":\"nfc\",\"uid\":\"%s\",\"len\":%u,\"kind\":\"%s\",\"count\":%lu}",
    uid, len, kind, (unsigned long)nfcCount);
  wsSend(buf);
}

void pushIr() {
  char buf[160];
  snprintf(buf, sizeof(buf),
    "{\"t\":\"ir\",\"proto\":\"%s\",\"value\":\"%s\",\"bits\":%u,\"ircode\":%d}",
    lastIrProto, lastIrVal, lastIrBits, haveIrCode ? 1 : 0);
  wsSend(buf);
}

void pushSweep() {
  char buf[600]; int n=0;
  int8_t mn=127, mx=-127;
  for (uint8_t i=0;i<SWEEP_STEPS;i++){ if(sweepRssi[i]<mn)mn=sweepRssi[i]; if(sweepRssi[i]>mx)mx=sweepRssi[i]; }
  n += snprintf(buf+n, sizeof(buf)-n, "{\"t\":\"sweep\",\"min\":%d,\"max\":%d,\"rssi\":[", mn, mx);
  for (uint8_t i=0;i<SWEEP_STEPS;i++)
    n += snprintf(buf+n, sizeof(buf)-n, "%s%d", i?",":"", sweepRssi[i]);
  snprintf(buf+n, sizeof(buf)-n, "]}");
  wsSend(buf);
}

// Emulation APDU log line (incoming from reader, or our outgoing reply)
void pushEmu(const uint8_t *buf, uint8_t len, bool incoming) {
  char hex[136]; int n=0;
  for (uint8_t i=0; i<len && n<126; i++) n += snprintf(hex+n, sizeof(hex)-n, "%02X", buf[i]);
  char out[200];
  snprintf(out, sizeof(out), "{\"t\":\"emu\",\"dir\":\"%s\",\"apdu\":\"%s\"}",
           incoming ? "rx" : "tx", hex);
  wsSend(out);
}

void pushRfCode() {
  char buf[128];
  snprintf(buf, sizeof(buf),
    "{\"t\":\"rfcode\",\"value\":\"%lX\",\"bits\":%u,\"proto\":%u}",
    (unsigned long)lastRfValue, lastRfBits, lastRfProto);
  wsSend(buf);
}

// ===========================================================================
//  WebSocket event handler  (AsyncTCP task context: flags/structs only!)
// ===========================================================================
void onWsEvent(AsyncWebSocket *s, AsyncWebSocketClient *c,
               AwsEventType type, void *arg, uint8_t *data, size_t len) {
  if (type == WS_EVT_CONNECT) { pushRfSaved(); return; }
  if (type != WS_EVT_DATA) return;
  AwsFrameInfo *info = (AwsFrameInfo*)arg;
  if (!(info->final && info->index==0 && info->len==len)) return;   // whole text frame
  if (info->opcode != WS_TEXT) return;

  if      (len>=8  && !memcmp(data,"nfc:scan",8))     reqNfcAck    = true;
  else if (len>=7  && !memcmp(data,"nfc:emu",7))      reqNfcEmu    = true;
  else if (len>=8  && !memcmp(data,"rf:sweep",8))     reqSweep     = true;
  else if (len>=10 && !memcmp(data,"rf:capture",10))  reqRfCapture = true;
  else if (len>=9  && !memcmp(data,"rf:replay",9))    reqRfReplay  = true;
  else if (len>=9  && !memcmp(data,"ir:replay",9)) {
    reqIrReplay = true;
    irReplayRepeat = 0;
    if (len > 10 && data[9]==':') {               // "ir:replay:<N>"
      char cbuf[8]; size_t n = len-10 < sizeof(cbuf)-1 ? len-10 : sizeof(cbuf)-1;
      memcpy(cbuf, data+10, n); cbuf[n]=0;
      irReplayRepeat = (uint16_t)atoi(cbuf);
    }
  }
  else if (len>=8  && !memcmp(data,"sys:scan",8))     reqI2cScan   = true;
  else if (len>7   && !memcmp(data,"rf:save:",8)) {
    // Format: "rf:save:<label>"
    size_t n = len-8; if (n > sizeof(rfSaveReq.label)-1) n = sizeof(rfSaveReq.label)-1;
    memcpy(rfSaveReq.label, data+8, n); rfSaveReq.label[n]=0;
    rfSaveReq.pending = true;
  }
  else if (len>12  && !memcmp(data,"rf:sendslot:",12)) {
    char cbuf[8]; size_t n = len-12 < sizeof(cbuf)-1 ? len-12 : sizeof(cbuf)-1;
    memcpy(cbuf, data+12, n); cbuf[n]=0;
    rfSendSlotIdx = (uint8_t)atoi(cbuf);
    reqRfSendSlot = true;
  }
  else if (len>11  && !memcmp(data,"rf:delslot:",11)) {
    char cbuf[8]; size_t n = len-11 < sizeof(cbuf)-1 ? len-11 : sizeof(cbuf)-1;
    memcpy(cbuf, data+11, n); cbuf[n]=0;
    rfDelSlotIdx = (uint8_t)atoi(cbuf);
    reqRfDelSlot = true;
  }
  else if (len>14  && !memcmp(data,"rf:sendmanual:",14)) {
    // Format: "rf:sendmanual:<proto>:<pulse>:<bits>:<hexValue>"
    char cbuf[64]; size_t n = len-14 < sizeof(cbuf)-1 ? len-14 : sizeof(cbuf)-1;
    memcpy(cbuf, data+14, n); cbuf[n]=0;
    char *p = cbuf;
    char *tok1 = strtok(p, ":");    // protocol
    char *tok2 = strtok(NULL, ":"); // pulse
    char *tok3 = strtok(NULL, ":"); // bits
    char *tok4 = strtok(NULL, ":"); // hex value
    if (tok1 && tok2 && tok3 && tok4) {
      rfManualReq.protocol = (uint8_t)atoi(tok1);
      rfManualReq.pulse    = (uint16_t)atoi(tok2);
      rfManualReq.bits     = (uint16_t)atoi(tok3);
      rfManualReq.value    = (uint32_t)strtoul(tok4, NULL, 16);
      rfManualReq.pending  = true;
    }
  }
  else if (len>8   && !memcmp(data,"rf:freq:",8))   { char b[16]; size_t k=len-8;  if(k>15)k=15; memcpy(b,data+8,k);  b[k]=0; ccFreq=atof(b);  reqCcApply=true; }
  else if (len>7   && !memcmp(data,"rf:mod:",7))    { char b[8];  size_t k=len-7;  if(k>7)k=7;   memcpy(b,data+7,k);  b[k]=0; ccMod=(uint8_t)atoi(b); reqCcApply=true; }
  else if (len>9   && !memcmp(data,"rf:drate:",9))  { char b[16]; size_t k=len-9;  if(k>15)k=15; memcpy(b,data+9,k);  b[k]=0; ccDRate=atof(b); reqCcApply=true; }
  else if (len>6   && !memcmp(data,"rf:bw:",6))     { char b[16]; size_t k=len-6;  if(k>15)k=15; memcpy(b,data+6,k);  b[k]=0; ccRxBW=atof(b);  reqCcApply=true; }
  else if (len>11  && !memcmp(data,"rf:txpower:",11)){char b[8];  size_t k=len-11; if(k>7)k=7;   memcpy(b,data+11,k); b[k]=0; ccTxDbm=(int8_t)atoi(b); reqCcApply=true; }
  else if (len>10  && !memcmp(data,"rf:repeat:",10)){ char b[8];  size_t k=len-10; if(k>7)k=7;   memcpy(b,data+10,k); b[k]=0; ccRepeat=(uint8_t)atoi(b); reqCcApply=true; }
  else if (len>=10 && !memcmp(data,"rf:analyze",10))    reqAnalyze    = true;
  else if (len>=13 && !memcmp(data,"rf:rawcapture",13))  reqRawCapture = true;
  else if (len>=12 && !memcmp(data,"rf:rawreplay",12))   reqRawReplay  = true;
  else if (len>=9  && !memcmp(data,"wifi:scan",9))       reqWifiScan   = true;
  else if (len>=8  && !memcmp(data,"ble:scan",8))        {
#if ENABLE_BLE
    reqBleScan = true;
#endif
  }
  else if (len>=11 && !memcmp(data,"snake:start",11))    reqSnakeStart = true;
  else if (len>=10 && !memcmp(data,"snake:stop",10))     reqSnakeStop  = true;
  else if (len>=8  && !memcmp(data,"snake:up",8))        reqSnakeDir   = 0;
  else if (len>=10 && !memcmp(data,"snake:down",10))     reqSnakeDir   = 1;
  else if (len>=10 && !memcmp(data,"snake:left",10))     reqSnakeDir   = 2;
  else if (len>=11 && !memcmp(data,"snake:right",11))    reqSnakeDir   = 3;
  else if (len>=8  && !memcmp(data,"rtc:read",8))        reqRtcRead    = true;
  else if (len>8   && !memcmp(data,"rtc:set:",8)) {      // rtc:set:HH:MM:SS
    char cb[16]; size_t k=len-8; if(k>15)k=15; memcpy(cb,data+8,k); cb[k]=0;
    int h=0,m=0,s=0; if (sscanf(cb,"%d:%d:%d",&h,&m,&s)>=2) {
      rtcSetReq.hh=(uint8_t)h; rtcSetReq.mm=(uint8_t)m; rtcSetReq.ss=(uint8_t)s; rtcSetReq.pending=true;
    }
  }
  else if (len>8   && !memcmp(data,"ir:send:",8)) {
    // Format: "ir:send:<protoName>:<hexValue>:<bits>"
    char cbuf[64]; size_t n = len-8 < sizeof(cbuf)-1 ? len-8 : sizeof(cbuf)-1;
    memcpy(cbuf, data+8, n); cbuf[n]=0;
    char *tok1 = strtok(cbuf, ":");  // protocol name
    char *tok2 = strtok(NULL, ":");  // hex value
    char *tok3 = strtok(NULL, ":");  // bits
    char *tok4 = strtok(NULL, ":");  // optional repeat count
    if (tok1 && tok2 && tok3) {
      strncpy(irManualReq.proto, tok1, sizeof(irManualReq.proto)-1);
      irManualReq.proto[sizeof(irManualReq.proto)-1]=0;
      irManualReq.value = strtoull(tok2, NULL, 16);
      irManualReq.bits   = (uint16_t)atoi(tok3);
      irManualReq.repeat = tok4 ? (uint16_t)atoi(tok4) : 0;
      irManualReq.pending = true;
    }
  }
  else if (len>10  && !memcmp(data,"nfc:write:",10)) {
    // Format: "nfc:write:<U|C>:<addrDecimal>:<hexBytes>"
    char cbuf[100]; size_t n = len < sizeof(cbuf)-1 ? len : sizeof(cbuf)-1;
    memcpy(cbuf, data, n); cbuf[n] = 0;
    char *p = cbuf + 10;
    if (p[0] && p[1]==':') {
      char type = p[0];
      char *rest = p + 2;
      char *colon = strchr(rest, ':');
      if (colon) {
        *colon = 0;
        uint8_t addr = (uint8_t)atoi(rest);
        const char *hex = colon + 1;
        uint8_t dataLen = 0;
        while (hex[dataLen*2] && hex[dataLen*2+1] && dataLen < 16) {
          char b[3] = { hex[dataLen*2], hex[dataLen*2+1], 0 };
          nfcWriteReq.data[dataLen] = (uint8_t)strtol(b, NULL, 16);
          dataLen++;
        }
        nfcWriteReq.type    = type;
        nfcWriteReq.addr    = addr;
        nfcWriteReq.dataLen = dataLen;
        nfcWriteReq.pending = true;
      }
    }
  }
  // "sys:hello" -> nothing; next telemetry tick fills the client in.
}

// ===========================================================================
//  Module init
// ===========================================================================
void bmpInit() {
  if      (bmp.begin(ADDR_BMP_A)) { bmpOK=true; bmpAddr=ADDR_BMP_A; }
  else if (bmp.begin(ADDR_BMP_B)) { bmpOK=true; bmpAddr=ADDR_BMP_B; }
  if (bmpOK) bmp.setSampling(Adafruit_BMP280::MODE_NORMAL,
                             Adafruit_BMP280::SAMPLING_X2, Adafruit_BMP280::SAMPLING_X16,
                             Adafruit_BMP280::FILTER_X16, Adafruit_BMP280::STANDBY_MS_500);
  Serial.printf("[BMP280] %s\n", bmpOK ? "OK" : "not found");
}

void nfcInit() {
  nfc.begin();
  if (nfc.getFirmwareVersion()) {
    nfc.SAMConfig();
    pinMode(PIN_PN532_IRQ, INPUT_PULLUP);
    nfcOK = true;
  }
  Serial.printf("[PN532] %s\n", nfcOK ? "OK" : "not found (DIP=I2C?)");
}

void ccInit() {
  ELECHOUSE_cc1101.setSpiPin(PIN_CC_SCK, PIN_CC_MISO, PIN_CC_MOSI, PIN_CC_CSN);
  ELECHOUSE_cc1101.setGDO0(PIN_CC_GDO0);
  ELECHOUSE_cc1101.Init();
  if (ELECHOUSE_cc1101.getCC1101()) {
    ELECHOUSE_cc1101.setCCMode(1);          // packet mode: GDO0 quiet, clean RSSI reads
    ELECHOUSE_cc1101.setModulation(ccMod);  // default ASK/OOK
    ELECHOUSE_cc1101.setMHZ(ccFreq);
    ELECHOUSE_cc1101.setDRate(ccDRate);
    ELECHOUSE_cc1101.setRxBW(ccRxBW);
    ELECHOUSE_cc1101.setPA(ccTxDbm);
    ELECHOUSE_cc1101.SetRx();
    ccOK = true;
    // Deliberately NOT calling mySwitch.enableReceive() here. Continuous
    // async-mode receive on GDO0 turned ambient 433 noise into an interrupt
    // interrupt storm on ambient noise. Receive is carrier-sensed in rfCaptureWork.
  }
  Serial.printf("[CC1101] %s\n", ccOK ? "OK" : "SPI check failed");
}

void oledInit() {
  oledOK = oled.begin(SSD1306_SWITCHCAPVCC, ADDR_OLED);
  if (oledOK) { oled.clearDisplay(); oled.setTextColor(SSD1306_WHITE); }
  Serial.printf("[OLED] %s\n", oledOK ? "OK" : "not found");
}

// ===========================================================================
//  Per-loop workers
// ===========================================================================
void bmpWork() {
  if (!bmpOK) return;
  tC   = bmp.readTemperature();
  pHpa = bmp.readPressure()/100.0f;
  altM = bmp.readAltitude(SEA_LEVEL_HPA);
}

void nfcWork() {
  // Yield the chip if a write/emulate session is in progress OR about to
  // start this same tick -- checking the raw request flags (not just
  // nfcBusy) closes the one-tick race where a request arrives on the same
  // loop() iteration nfcWork() would otherwise still get one more command in.
  if (!nfcOK || nfcBusy || reqNfcEmu || nfcWriteReq.pending) return;
  if (reqNfcAck) { reqNfcAck=false; wsSend("{\"t\":\"ack\",\"for\":\"nfc\"}"); nfcState=NFC_ARM; }
  switch (nfcState) {
    case NFC_ARM:
      nfc.startPassiveTargetIDDetection(PN532_MIFARE_ISO14443A);
      nfcState = NFC_WAIT; break;
    case NFC_WAIT:
      if (digitalRead(PIN_PN532_IRQ) == LOW) {
        uint8_t uid[7]={0}, uidLen=0;
        if (nfc.readDetectedPassiveTargetID(uid, &uidLen)) {
          nfcCount++;
          char *p=lastUid; for (uint8_t i=0;i<uidLen && i<7;i++) p+=sprintf(p,"%02X",uid[i]);
          lastUidLen = uidLen;
          const char *kind = (uidLen==4)?"Classic/Ultralight"
                           : (uidLen==7)?"Ultralight/NTAG/DESFire":"unknown";
          Serial.printf("[PN532] UID %s (%uB)\n", lastUid, uidLen);
          pushNfc(lastUid, uidLen, kind);
        }
        nfcState = NFC_ARM;
      }
      break;
  }
}

// On-demand NDEF Type-4 tag emulation. Presents the board as a read-only
// NFC Forum Type-4 tag holding one NDEF URI record, so a phone tapped to the
// antenna reads the URL and pops its tag notification. Blocking "card mode"
// session by design. Reader-dependent (Android most reliable). APDU flow:
// SELECT NDEF app -> SELECT CC (E103) -> READ CC -> SELECT NDEF file (E104)
// -> READ NLEN -> READ NDEF.
void nfcEmuWork() {
  if (!reqNfcEmu) return;
  reqNfcEmu = false;
  if (!nfcOK) { wsSend("{\"t\":\"ack\",\"for\":\"emufail\"}"); return; }
  nfcBusy = true;

  // ---- Build NDEF URI record + file ---------------------------------------
  uint8_t urlLen = strlen(EMU_URL);
  uint8_t ndef[64]; uint8_t ni = 0;
  ndef[ni++] = 0xD1;                       // MB|ME|SR, TNF=well-known
  ndef[ni++] = 0x01;                       // type length
  ndef[ni++] = (uint8_t)(urlLen + 1);      // payload length (prefix + url)
  ndef[ni++] = 0x55;                       // type 'U' (URI)
  ndef[ni++] = EMU_URI_PREFIX;             // URI prefix code
  memcpy(&ndef[ni], EMU_URL, urlLen); ni += urlLen;
  uint8_t ndefLen = ni;

  uint8_t ndefFile[66];
  ndefFile[0] = 0x00; ndefFile[1] = ndefLen;   // NLEN
  memcpy(&ndefFile[2], ndef, ndefLen);
  uint8_t ndefFileLen = ndefLen + 2;

  // Capability Container (read-only NDEF, file id E104)
  static const uint8_t cc[] = {
    0x00,0x0F, 0x20, 0x00,0x3B, 0x00,0x34,
    0x04,0x06, 0xE1,0x04, 0x00,0xFF, 0x00,0xFF
  };
  static const uint8_t OK[]       = {0x90,0x00};
  static const uint8_t NOTFOUND[] = {0x6A,0x82};

  wsSend("{\"t\":\"ack\",\"for\":\"emu\"}");
  nfc.AsTarget();

  enum { SEL_NONE, SEL_CC, SEL_NDEF } selected = SEL_NONE;
  uint32_t t0 = millis();
  while (millis() - t0 < NFC_EMU_SESSION_MS) {
    uint8_t apdu[64] = {0}; uint8_t apduLen = 0;
    if (nfc.getDataTarget(apdu, &apduLen) && apduLen > 0) {
      pushEmu(apdu, apduLen, true);
      const uint8_t *resp = OK; uint8_t respLen = 2;
      uint8_t out[70];

      if (apduLen >= 2 && apdu[0]==0x00 && apdu[1]==0xA4) {         // SELECT
        if (apduLen >= 3 && apdu[2]==0x04) {                        // by AID (NDEF app)
          selected = SEL_NONE; resp = OK; respLen = 2;
        } else if (apduLen >= 7 && apdu[5]==0xE1 && apdu[6]==0x03) {// CC file
          selected = SEL_CC;   resp = OK; respLen = 2;
        } else if (apduLen >= 7 && apdu[5]==0xE1 && apdu[6]==0x04) {// NDEF file
          selected = SEL_NDEF; resp = OK; respLen = 2;
        } else { resp = NOTFOUND; respLen = 2; }
      } else if (apduLen >= 5 && apdu[0]==0x00 && apdu[1]==0xB0) {  // READ BINARY
        uint16_t off = (apdu[2]<<8) | apdu[3];
        uint8_t  le  = apdu[4];
        const uint8_t *src = NULL; uint8_t srcLen = 0;
        if (selected == SEL_CC)   { src = cc;       srcLen = sizeof(cc); }
        if (selected == SEL_NDEF) { src = ndefFile; srcLen = ndefFileLen; }
        if (src && off <= srcLen) {
          uint8_t n = (off + le <= srcLen) ? le : (uint8_t)(srcLen - off);
          if (n > 64) n = 64;
          memcpy(out, src + off, n);
          out[n] = 0x90; out[n+1] = 0x00;
          resp = out; respLen = n + 2;
        } else { resp = NOTFOUND; respLen = 2; }
      }

      nfc.setDataTarget((uint8_t*)resp, respLen);
      pushEmu(resp, respLen, false);
    }
    ws.cleanupClients();
    yield();
  }
  nfcState = NFC_ARM;
  nfcBusy = false;
  wsSend("{\"t\":\"ack\",\"for\":\"emuend\"}");
}

// On-demand tag write. Re-acquires the tag with a short-timeout read rather
// than trusting whatever was last scanned (which could be stale/removed).
void nfcWriteWork() {
  if (!nfcWriteReq.pending) return;
  nfcWriteReq.pending = false;
  if (!nfcOK) { wsSend("{\"t\":\"nfcwrite\",\"ok\":0,\"msg\":\"PN532 not ready\"}"); return; }
  nfcBusy = true;

  uint8_t uid[7]={0}, uidLen=0;
  bool ok = false;
  char msg[64];

  if (!nfc.readPassiveTargetID(PN532_MIFARE_ISO14443A, uid, &uidLen, 1000)) {
    snprintf(msg, sizeof(msg), "no tag on antenna");
  } else if (nfcWriteReq.type == 'U') {
    uint8_t page[4] = {0,0,0,0};
    for (uint8_t i=0;i<4 && i<nfcWriteReq.dataLen;i++) page[i] = nfcWriteReq.data[i];
    ok = nfc.ntag2xx_WritePage(nfcWriteReq.addr, page) == 1;
    snprintf(msg, sizeof(msg), ok ? "wrote page %u" : "write failed (page %u)", nfcWriteReq.addr);
  } else {
    uint8_t key[6] = {0xFF,0xFF,0xFF,0xFF,0xFF,0xFF};
    uint8_t block[16] = {0};
    for (uint8_t i=0;i<16 && i<nfcWriteReq.dataLen;i++) block[i] = nfcWriteReq.data[i];
    if (nfc.mifareclassic_AuthenticateBlock(uid, uidLen, nfcWriteReq.addr, 0, key)) {
      ok = nfc.mifareclassic_WriteDataBlock(nfcWriteReq.addr, block) == 1;
    }
    snprintf(msg, sizeof(msg), ok ? "wrote block %u" : "auth/write failed (block %u)", nfcWriteReq.addr);
  }

  char out[128];
  snprintf(out, sizeof(out), "{\"t\":\"nfcwrite\",\"ok\":%d,\"msg\":\"%s\"}", ok ? 1 : 0, msg);
  wsSend(out);
  nfcState = NFC_ARM;
  nfcBusy = false;
}

void irWork() {
  if (irrecv.decode(&irRes)) {
    strncpy(lastIrProto, typeToString(irRes.decode_type,false).c_str(), sizeof(lastIrProto)-1);
    lastIrProto[sizeof(lastIrProto)-1]=0;
    snprintf(lastIrVal, sizeof(lastIrVal), "%llX", (unsigned long long)irRes.value);
    lastIrBits = irRes.bits;
    Serial.printf("[IR] %s 0x%s %ub\n", lastIrProto, lastIrVal, lastIrBits);

    // Stash a replayable copy. Known protocols replay cleanly from
    // type/value/bits; unrecognized remotes are captured as raw mark/space
    // timings (converted once here, so replay itself stays cheap and fast).
    lastIrType    = irRes.decode_type;
    lastIrValue64 = irRes.value;
    lastIrBitsCap = irRes.bits;
    lastIrRawLen  = 0;
    lastIrStateBytes = 0;
    if (hasACState(lastIrType)) {
      // Long stateful protocol (most A/C units). Payload is in irRes.state[],
      // a byte array of irRes.bits/8 bytes -- NOT in irRes.value. Copy it whole.
      uint16_t nbytes = irRes.bits / 8;
      if (nbytes > kStateSizeMax) nbytes = kStateSizeMax;
      memcpy(lastIrState, irRes.state, nbytes);
      lastIrStateBytes = nbytes;
    } else if (lastIrType == decode_type_t::UNKNOWN && irRes.rawlen > 1) {
      uint16_t *raw = resultToRawArray(&irRes);
      uint16_t n = irRes.rawlen - 1;
      if (n > (sizeof(lastIrRaw)/sizeof(lastIrRaw[0])))
        n = sizeof(lastIrRaw)/sizeof(lastIrRaw[0]);
      memcpy(lastIrRaw, raw, n * sizeof(uint16_t));
      lastIrRawLen = n;
      delete[] raw;
    }
    haveIrCode = true;

    pushIr();
    irrecv.resume();
  }
}

// Replay the last captured IR frame. Known protocols use IRsend's per-
// protocol encoder (type/value/bits); unrecognized remotes fall back to the
// raw timing capture at a common 38kHz carrier (the vast majority of IR
// remotes use 36-40kHz -- if a specific unrecognized remote doesn't respond,
// its carrier frequency is the first thing to check).
void irReplayWork() {
  if (!reqIrReplay) return;
  reqIrReplay = false;
  if (!haveIrCode) { wsSend("{\"t\":\"ack\",\"for\":\"irreplayfail\"}"); return; }

  if (lastIrStateBytes > 0) {
    irsend.send(lastIrType, lastIrState, lastIrStateBytes);   // A/C: full byte-array state
  } else if (lastIrType != decode_type_t::UNKNOWN) {
    // Repeat uses the protocol's own repeat frame (e.g. NEC ditto) -- mimics a
    // held button and helps stubborn A/C units WITHOUT re-triggering toggles.
    irsend.send(lastIrType, lastIrValue64, lastIrBitsCap, irReplayRepeat);
  } else if (lastIrRawLen > 0) {
    for (uint16_t r=0; r<=irReplayRepeat; r++) {
      irsend.sendRaw(lastIrRaw, lastIrRawLen, 38);
      if (r < irReplayRepeat) delay(40);
    }
  } else {
    wsSend("{\"t\":\"ack\",\"for\":\"irreplayfail\"}");
    return;
  }
  Serial.println(F("[IR] replay sent"));
  wsSend("{\"t\":\"ack\",\"for\":\"irreplay\"}");
}

// Manual IR send: type a protocol name (NEC, SONY, RC5, RC6, SAMSUNG, LG,
// PANASONIC, JVC, SHARP, DENON, WHYNTER, DISH, RCMM, ...), a hex value, and a
// bit count, and transmit directly -- no capture required. Handy for codes
// found in remote-code databases/datasheets rather than sniffed locally.
void irManualSendWork() {
  if (!irManualReq.pending) return;
  irManualReq.pending = false;
  decode_type_t type = strToDecodeType(irManualReq.proto);
  if (type == decode_type_t::UNKNOWN) {
    wsSend("{\"t\":\"ack\",\"for\":\"irsendfail\"}");
    return;
  }
  irsend.send(type, irManualReq.value, irManualReq.bits, irManualReq.repeat);
  Serial.printf("[IR] manual send %s 0x%llX %ub x%u\n", irManualReq.proto,
                (unsigned long long)irManualReq.value, irManualReq.bits, irManualReq.repeat);
  wsSend("{\"t\":\"ack\",\"for\":\"irsend\"}");
}

void ccWork() {
  if (!ccOK || sweepActive || rfCaptureActive) return;   // don't fight sweep/capture
  ccRssi = ELECHOUSE_cc1101.getRssi();
  ccMarc = ELECHOUSE_cc1101.SpiReadStatus(0x35) & 0x1F;
}

// Non-blocking two-phase RSSI sweep.
void sweepWork() {
  if (reqSweep && ccOK && !sweepActive && !rfCaptureActive) {
    reqSweep=false; sweepActive=true; sweepIdx=0; sweepPhaseSet=true; tSweep=millis();
  }
  if (!sweepActive) return;
  if (millis()-tSweep < SWEEP_DWELL) return;
  tSweep = millis();
  float f = SWEEP_START + (SWEEP_STOP-SWEEP_START)*sweepIdx/(SWEEP_STEPS-1);
  if (sweepPhaseSet) {
    ELECHOUSE_cc1101.setMHZ(f);
    ELECHOUSE_cc1101.SetRx();
    sweepPhaseSet = false;
  } else {
    sweepRssi[sweepIdx] = (int8_t)ELECHOUSE_cc1101.getRssi();
    sweepPhaseSet = true;
    if (++sweepIdx >= SWEEP_STEPS) {
      pushSweep();
      sweepActive=false; sweepIdx=0;
      ELECHOUSE_cc1101.setMHZ(ccFreq);
      ELECHOUSE_cc1101.SetRx();
    }
  }
}

// GATED fixed-code capture. Receive (async mode + RCSwitch ISR) is enabled ONLY
// inside a user-triggered, carrier-sensed window -- this prevents the ambient-
// noise interrupt storm. Outside the window nothing is attached to GDO0.
void rfCaptureWork() {
  // Arm on request. RCSwitch RX is deliberately NOT enabled yet -- we carrier-
  // sense first, so ambient 433 noise can't storm the ISR (that was the whine).
  if (reqRfCapture && ccOK && !rfCaptureActive && !sweepActive && !rawCaptureActive) {
    reqRfCapture = false;
    rfCaptureActive = true; rfCaptureArmed = true;
    rfCaptureUntil  = millis() + RF_CAPTURE_MS;
    ELECHOUSE_cc1101.setCCMode(0);              // async serial: GDO0 = raw OOK
    ELECHOUSE_cc1101.setModulation(ccMod);
    ELECHOUSE_cc1101.setMHZ(ccFreq);
    ELECHOUSE_cc1101.SetRx();
    wsSend("{\"t\":\"ack\",\"for\":\"capon\"}");
  }
  if (!rfCaptureActive) return;

  // ARMED: enable RCSwitch RX only once a carrier appears. Remotes repeat their
  // frame ~10x, so catching a later repeat is fine and we skip the noise storm.
  if (rfCaptureArmed) {
    if ((int8_t)ELECHOUSE_cc1101.getRssi() > RAW_RSSI_THRESH) {
      mySwitch.enableReceive(PIN_CC_GDO0);
      rfCaptureArmed = false;
    } else if (millis() >= rfCaptureUntil) {
      ELECHOUSE_cc1101.setCCMode(1);
      ELECHOUSE_cc1101.setMHZ(ccFreq);
      ELECHOUSE_cc1101.SetRx();
      rfCaptureActive = false;
      wsSend("{\"t\":\"ack\",\"for\":\"capoff\"}");
    }
    return;
  }

  // drain anything caught during the window
  if (mySwitch.available()) {
    lastRfValue = mySwitch.getReceivedValue();
    lastRfBits  = mySwitch.getReceivedBitlength();
    lastRfProto = mySwitch.getReceivedProtocol();
    lastRfPulse = mySwitch.getReceivedDelay();
    mySwitch.resetAvailable();
    if (lastRfValue != 0) {
      haveRfCode = true;
      Serial.printf("[RF] code %lX %ub proto %u pulse %uus\n",
                    (unsigned long)lastRfValue, lastRfBits, lastRfProto, lastRfPulse);
      pushRfCode();
      rfCaptureUntil = millis();               // got a code -> close now (less noise on air)
    }
  }

  // close the window
  if (millis() >= rfCaptureUntil) {
    mySwitch.disableReceive();
    ELECHOUSE_cc1101.setCCMode(1);             // back to packet mode / quiet GDO0
    ELECHOUSE_cc1101.setMHZ(ccFreq);
    ELECHOUSE_cc1101.SetRx();
    rfCaptureActive = false;
    wsSend("{\"t\":\"ack\",\"for\":\"capoff\"}");
  }
}

// Shared fixed-code TX burst (own/authorized gear only). Briefly blocks for
// the transmit, then returns the radio to quiet RSSI mode -- it does NOT
// re-arm continuous receive (that would storm on ambient noise). Used by replay,
// saved-slot send, and manual send alike so there's one code path to trust.
void rfTransmitCode(uint8_t proto, uint16_t pulse, uint32_t value, uint16_t bits) {
  mySwitch.disableReceive();
  rfCaptureActive = false;

  ELECHOUSE_cc1101.setCCMode(0);
  ELECHOUSE_cc1101.setMHZ(ccFreq);
  ELECHOUSE_cc1101.SetTx();
  mySwitch.enableTransmit(PIN_CC_GDO0);
  mySwitch.setProtocol(proto);
  mySwitch.setPulseLength(pulse);
  mySwitch.setRepeatTransmit(8);
  mySwitch.send(value, bits);
  mySwitch.disableTransmit();

  ELECHOUSE_cc1101.setCCMode(1);
  ELECHOUSE_cc1101.setMHZ(ccFreq);
  ELECHOUSE_cc1101.SetRx();                     // quiet RSSI baseline, no continuous RX
}

// Replay the last captured fixed code.
void rfReplayWork() {
  if (!reqRfReplay) return;
  reqRfReplay = false;
  if (!ccOK || !haveRfCode) { wsSend("{\"t\":\"ack\",\"for\":\"replayfail\"}"); return; }
  rfTransmitCode(lastRfProto, lastRfPulse, lastRfValue, lastRfBits);
  wsSend("{\"t\":\"ack\",\"for\":\"replay\"}");
}

void pushRfSaved() {
  char buf[420]; int n=0;
  n += snprintf(buf+n, sizeof(buf)-n, "{\"t\":\"rfsaved\",\"list\":[");
  bool first=true;
  for (uint8_t i=0;i<RF_SAVED_MAX;i++) {
    if (!rfSaved[i].used) continue;
    n += snprintf(buf+n, sizeof(buf)-n,
      "%s{\"i\":%u,\"label\":\"%s\",\"value\":\"%lX\",\"bits\":%u,\"proto\":%u}",
      first?"":",", i, rfSaved[i].label, (unsigned long)rfSaved[i].value,
      rfSaved[i].bits, rfSaved[i].protocol);
    first=false;
  }
  snprintf(buf+n, sizeof(buf)-n, "]}");
  wsSend(buf);
}

// Save the current "last captured" code into a named bank slot.
void rfSaveWork() {
  if (!rfSaveReq.pending) return;
  rfSaveReq.pending = false;
  if (!haveRfCode) { wsSend("{\"t\":\"ack\",\"for\":\"rfsavefail\"}"); return; }
  int slot=-1;
  for (uint8_t i=0;i<RF_SAVED_MAX;i++) if (!rfSaved[i].used) { slot=i; break; }
  if (slot<0) { wsSend("{\"t\":\"ack\",\"for\":\"rfsavefull\"}"); return; }
  rfSaved[slot].used = true;
  strncpy(rfSaved[slot].label, rfSaveReq.label, sizeof(rfSaved[slot].label)-1);
  rfSaved[slot].label[sizeof(rfSaved[slot].label)-1] = 0;
  if (rfSaved[slot].label[0] == 0) snprintf(rfSaved[slot].label, sizeof(rfSaved[slot].label), "code %u", slot);
  rfSaved[slot].value    = lastRfValue;
  rfSaved[slot].bits     = lastRfBits;
  rfSaved[slot].protocol = lastRfProto;
  rfSaved[slot].pulse    = lastRfPulse;
  pushRfSaved();
}

// Transmit a saved bank slot.
void rfSendSlotWork() {
  if (!reqRfSendSlot) return;
  reqRfSendSlot = false;
  if (!ccOK || rfSendSlotIdx>=RF_SAVED_MAX || !rfSaved[rfSendSlotIdx].used) {
    wsSend("{\"t\":\"ack\",\"for\":\"replayfail\"}"); return;
  }
  RfSavedCode &c = rfSaved[rfSendSlotIdx];
  rfTransmitCode(c.protocol, c.pulse, c.value, c.bits);
  wsSend("{\"t\":\"ack\",\"for\":\"replay\"}");
}

// Delete a saved bank slot.
void rfDelSlotWork() {
  if (!reqRfDelSlot) return;
  reqRfDelSlot = false;
  if (rfDelSlotIdx < RF_SAVED_MAX) rfSaved[rfDelSlotIdx].used = false;
  pushRfSaved();
}

// Manual send: transmit an arbitrary user-entered fixed code (protocol,
// pulse length, bit count, value) with no capture step needed -- useful once
// you already know a device's code from a datasheet, prior capture on other
// gear, etc. Same TX path and "own/authorized gear" caveat as everything
// else in this section.
void rfManualSendWork() {
  if (!rfManualReq.pending) return;
  rfManualReq.pending = false;
  if (!ccOK) { wsSend("{\"t\":\"ack\",\"for\":\"replayfail\"}"); return; }
  rfTransmitCode(rfManualReq.protocol, rfManualReq.pulse, rfManualReq.value, rfManualReq.bits);
  wsSend("{\"t\":\"ack\",\"for\":\"replay\"}");
}


// Long-delay helper (delayMicroseconds is only reliable below ~16 ms).
static inline void usDelay(uint32_t us){
  while (us > 16000){ delayMicroseconds(16000); us -= 16000; }
  if (us) delayMicroseconds(us);
}

// Re-apply the full CC1101 configuration (SPI -- worker context only).
void applyCcConfig() {
  if (!ccOK) return;
  ELECHOUSE_cc1101.setCCMode(1);
  ELECHOUSE_cc1101.setModulation(ccMod);
  ELECHOUSE_cc1101.setMHZ(ccFreq);
  ELECHOUSE_cc1101.setDRate(ccDRate);
  ELECHOUSE_cc1101.setRxBW(ccRxBW);
  ELECHOUSE_cc1101.setPA(ccTxDbm);
  ELECHOUSE_cc1101.SetRx();
}

void ccApplyWork() {
  if (!reqCcApply) return;
  reqCcApply = false;
  applyCcConfig();
  char b[140];
  snprintf(b, sizeof(b),
    "{\"t\":\"cccfg\",\"freq\":\"%.3f\",\"mod\":%u,\"drate\":\"%.2f\",\"bw\":\"%.0f\",\"pa\":%d,\"rep\":%u}",
    ccFreq, ccMod, ccDRate, ccRxBW, ccTxDbm, ccRepeat);
  wsSend(b);
}

// Frequency analyzer: sweep the common ISM channels, report RSSI at each and
// the peak. Brief on-demand blocking scan (~100 ms). Point a transmitter at
// the board and the strongest channel is where it's transmitting.
void rfAnalyzeWork() {
  if (!reqAnalyze) return;
  reqAnalyze = false;
  if (!ccOK || sweepActive || rfCaptureActive || rawCaptureActive) {
    wsSend("{\"t\":\"ack\",\"for\":\"analyzefail\"}"); return;
  }
  int8_t rssis[CC_SCAN_N];
  ELECHOUSE_cc1101.setCCMode(1);
  ELECHOUSE_cc1101.setModulation(ccMod);
  for (uint8_t i=0;i<CC_SCAN_N;i++){
    ELECHOUSE_cc1101.setMHZ(CC_SCAN_FREQS[i]);
    ELECHOUSE_cc1101.SetRx();
    delayMicroseconds(1300);                 // PLL settle
    int8_t best=-127;
    for (uint8_t s=0;s<4;s++){ int8_t r=(int8_t)ELECHOUSE_cc1101.getRssi(); if(r>best)best=r; delayMicroseconds(400); }
    rssis[i]=best;
    yield();
  }
  ELECHOUSE_cc1101.setMHZ(ccFreq);
  ELECHOUSE_cc1101.SetRx();

  char buf[640]; int n=0; int8_t mx=-127; uint8_t peak=0;
  for (uint8_t i=0;i<CC_SCAN_N;i++){ if(rssis[i]>mx){mx=rssis[i];peak=i;} }
  n += snprintf(buf+n,sizeof(buf)-n,"{\"t\":\"analyze\",\"peakF\":\"%.2f\",\"peakR\":%d,\"list\":[",
                CC_SCAN_FREQS[peak], mx);
  for (uint8_t i=0;i<CC_SCAN_N;i++)
    n += snprintf(buf+n,sizeof(buf)-n,"%s{\"f\":\"%.2f\",\"r\":%d}", i?",":"", CC_SCAN_FREQS[i], rssis[i]);
  snprintf(buf+n,sizeof(buf)-n,"]}");
  wsSend(buf);
}

// Edge ISR for raw OOK capture: record inter-edge durations (us) into rawBuf.
void IRAM_ATTR rawIsr() {
  uint32_t now = micros();
  uint32_t d = now - rawLastEdge;
  rawLastEdge = now;
  if (!rawCapturing) return;
  if (rawIdx < RF_RAW_MAX && d < 100000UL) rawBuf[rawIdx++] = d;
}

// Raw OOK capture window: attach the edge ISR, gather the envelope, stop on a
// long idle gap (frame end), buffer-full, or timeout. Mutually exclusive with
// the RCSwitch capture (they share GDO0).
void rfRawCaptureWork() {
  // Arm on request. Carrier-sense FIRST -- the edge ISR is not attached until a
  // real signal appears, so ambient OOK noise can't storm it (the static whine).
  if (reqRawCapture && ccOK && !rawCaptureActive && !rfCaptureActive && !sweepActive) {
    reqRawCapture = false;
    rawCaptureActive = true; rawArmed = true; rawCapturing = false;
    rawCaptureUntil  = millis() + RF_CAPTURE_MS;
    ELECHOUSE_cc1101.setCCMode(0);            // async serial: GDO0 = raw demod
    ELECHOUSE_cc1101.setModulation(ccMod);
    ELECHOUSE_cc1101.setMHZ(ccFreq);
    ELECHOUSE_cc1101.SetRx();
    pinMode(PIN_CC_GDO0, INPUT);
    wsSend("{\"t\":\"ack\",\"for\":\"rawon\"}");
  }
  if (!rawCaptureActive) return;

  // ARMED: attach the edge ISR only once RSSI shows a carrier.
  if (rawArmed) {
    if ((int8_t)ELECHOUSE_cc1101.getRssi() > RAW_RSSI_THRESH) {
      rawIdx = 0; rawLastEdge = micros();
      attachInterrupt(digitalPinToInterrupt(PIN_CC_GDO0), rawIsr, CHANGE);
      rawCapturing = true; rawArmed = false;
    } else if (millis() >= rawCaptureUntil) {
      ELECHOUSE_cc1101.setCCMode(1);
      ELECHOUSE_cc1101.setMHZ(ccFreq);
      ELECHOUSE_cc1101.SetRx();
      rawCaptureActive = false;
      wsSend("{\"t\":\"rawcap\",\"edges\":0}");
    }
    return;
  }

  // CAPTURING: stop on buffer-full, idle gap (frame end), or timeout.
  bool done=false;
  if (rawIdx >= RF_RAW_MAX) done=true;
  if (millis() >= rawCaptureUntil) done=true;
  if (rawIdx > 16 && (micros()-rawLastEdge) > 200000UL) done=true;
  if (done) {
    rawCapturing = false;
    detachInterrupt(digitalPinToInterrupt(PIN_CC_GDO0));
    noInterrupts();
    uint16_t nn = rawIdx; if (nn > RF_RAW_MAX) nn = RF_RAW_MAX;
    for (uint16_t i=0;i<nn;i++) savedRaw[i] = rawBuf[i];
    savedRawLen = nn;
    interrupts();
    ELECHOUSE_cc1101.setCCMode(1);
    ELECHOUSE_cc1101.setMHZ(ccFreq);
    ELECHOUSE_cc1101.SetRx();
    rawCaptureActive = false;
    char b[80]; snprintf(b,sizeof(b),"{\"t\":\"rawcap\",\"edges\":%u}", savedRawLen);
    wsSend(b);
  }
}

// Raw OOK replay: bit-bang the captured envelope on GDO0 in async TX mode,
// ccRepeat times. Own/authorized gear only.
void rfRawReplayWork() {
  if (!reqRawReplay) return;
  reqRawReplay = false;
  if (!ccOK || savedRawLen == 0) { wsSend("{\"t\":\"ack\",\"for\":\"rawreplayfail\"}"); return; }
  mySwitch.disableReceive();
  ELECHOUSE_cc1101.setCCMode(0);
  ELECHOUSE_cc1101.setModulation(ccMod);
  ELECHOUSE_cc1101.setMHZ(ccFreq);
  ELECHOUSE_cc1101.SetTx();
  pinMode(PIN_CC_GDO0, OUTPUT);
  for (uint8_t r=0; r<ccRepeat; r++) {
    bool level = true;                        // envelope starts with a mark
    for (uint16_t i=0;i<savedRawLen;i++){
      digitalWrite(PIN_CC_GDO0, level ? HIGH : LOW);
      uint32_t d = savedRaw[i]; if (d > 100000UL) d = 100000UL;
      usDelay(d);
      level = !level;
    }
    digitalWrite(PIN_CC_GDO0, LOW);
    usDelay(10000);                           // inter-repeat gap
  }
  ELECHOUSE_cc1101.setCCMode(1);
  ELECHOUSE_cc1101.setMHZ(ccFreq);
  ELECHOUSE_cc1101.SetRx();
  wsSend("{\"t\":\"ack\",\"for\":\"rawreplay\"}");
}


// ---- WiFi scanner (async; passive AP list) --------------------------------
void wifiScanWork() {
  if (reqWifiScan && !wifiScanRunning) {
    reqWifiScan = false; wifiScanRunning = true;
    WiFi.scanNetworks(true, true);            // async, include hidden
    wsSend("{\"t\":\"ack\",\"for\":\"wifion\"}");
  }
  if (!wifiScanRunning) return;
  int n = WiFi.scanComplete();
  if (n == WIFI_SCAN_RUNNING) return;
  wifiScanRunning = false;
  if (n < 0) { wsSend("{\"t\":\"wifi\",\"list\":[]}"); return; }
  char buf[1500]; int p=0;
  p += snprintf(buf+p,sizeof(buf)-p,"{\"t\":\"wifi\",\"list\":[");
  for (int i=0;i<n && p<1350;i++){
    String ss = WiFi.SSID(i); ss.replace("\"","'"); if (ss.length()==0) ss = "(hidden)";
    const char* enc;
    switch (WiFi.encryptionType(i)) {
      case WIFI_AUTH_OPEN: enc="open"; break;   case WIFI_AUTH_WEP: enc="WEP"; break;
      case WIFI_AUTH_WPA_PSK: enc="WPA"; break;  case WIFI_AUTH_WPA2_PSK: enc="WPA2"; break;
      case WIFI_AUTH_WPA_WPA2_PSK: enc="WPA/2"; break; case WIFI_AUTH_WPA3_PSK: enc="WPA3"; break;
      default: enc="?";
    }
    p += snprintf(buf+p,sizeof(buf)-p,
      "%s{\"ssid\":\"%s\",\"rssi\":%d,\"ch\":%d,\"enc\":\"%s\",\"bssid\":\"%s\"}",
      i?",":"", ss.c_str(), WiFi.RSSI(i), WiFi.channel(i), enc, WiFi.BSSIDstr(i).c_str());
  }
  snprintf(buf+p,sizeof(buf)-p,"]}");
  wsSend(buf);
  WiFi.scanDelete();
}

// ---- BLE scanner (passive advertisement list) -----------------------------
#if ENABLE_BLE
void bleScanWork() {
  if (!reqBleScan) return;
  reqBleScan = false;
  if (!bleReady) { wsSend("{\"t\":\"ble\",\"list\":[]}"); return; }
  wsSend("{\"t\":\"ack\",\"for\":\"bleon\"}");
  BLEScan* s = BLEDevice::getScan();
  s->setActiveScan(true); s->setInterval(100); s->setWindow(80);
  BLEScanResults* r = s->start(3, false);      // blocks ~3s
  int cnt = r ? r->getCount() : 0;
  char buf[1500]; int p=0;
  p += snprintf(buf+p,sizeof(buf)-p,"{\"t\":\"ble\",\"list\":[");
  for (int i=0;i<cnt && p<1350;i++){
    BLEAdvertisedDevice d = r->getDevice(i);
    String nm = d.getName().c_str(); nm.replace("\"","'"); if (nm.length()==0) nm = "(no name)";
    p += snprintf(buf+p,sizeof(buf)-p,"%s{\"name\":\"%s\",\"addr\":\"%s\",\"rssi\":%d}",
      i?",":"", nm.c_str(), d.getAddress().toString().c_str(), d.getRSSI());
  }
  snprintf(buf+p,sizeof(buf)-p,"]}");
  wsSend(buf);
  s->clearResults();
}
#endif

// ---- Snake ----------------------------------------------------------------
void pushSnake() {
  char b[80]; snprintf(b,sizeof(b),"{\"t\":\"snake\",\"score\":%u,\"dead\":%d}", snakeScore, snakeDead?1:0);
  wsSend(b);
}
void snakeReset() {
  snakeLen=3;
  snakeX[0]=8; snakeY[0]=8; snakeX[1]=7; snakeY[1]=8; snakeX[2]=6; snakeY[2]=8;
  snakeDX=1; snakeDY=0; snakeScore=0; snakeDead=false;
  foodX=random(1,SNAKE_CW-1); foodY=random(1,SNAKE_CH-1);
}
void snakeRender() {
  if (!oledOK) return;
  oled.clearDisplay();
  if (snakeDead) {
    oled.setTextSize(1); oled.setCursor(30,20); oled.print(F("GAME OVER"));
    oled.setCursor(34,36); oled.printf("Score %u", snakeScore);
    oled.display(); return;
  }
  oled.drawRect(0,0,128,64,SSD1306_WHITE);
  oled.fillRect(foodX*SNAKE_CELL, foodY*SNAKE_CELL, SNAKE_CELL, SNAKE_CELL, SSD1306_WHITE);
  for (uint16_t i=0;i<snakeLen;i++)
    oled.fillRect(snakeX[i]*SNAKE_CELL, snakeY[i]*SNAKE_CELL, SNAKE_CELL, SNAKE_CELL, SSD1306_WHITE);
  oled.display();
}
void snakeWork() {
  if (reqSnakeStart){ reqSnakeStart=false; gameActive=true; snakeReset(); tSnake=millis(); snakeRender(); pushSnake(); }
  if (reqSnakeStop){ reqSnakeStop=false; gameActive=false; }
  if (reqSnakeDir>=0){
    int8_t d=reqSnakeDir; reqSnakeDir=-1;               // no 180-degree reversal
    if      (d==0 && snakeDY==0){ snakeDX=0; snakeDY=-1; }
    else if (d==1 && snakeDY==0){ snakeDX=0; snakeDY=1; }
    else if (d==2 && snakeDX==0){ snakeDX=-1; snakeDY=0; }
    else if (d==3 && snakeDX==0){ snakeDX=1; snakeDY=0; }
  }
  if (!gameActive) return;
  if (snakeDead){
    if (millis()-tSnake < 2500) return;                 // hold GAME OVER, then restart
    snakeReset(); tSnake=millis(); snakeRender(); pushSnake(); return;
  }
  if (millis()-tSnake < SNAKE_TICK_MS) return;
  tSnake=millis();
  int nx = snakeX[0]+snakeDX, ny = snakeY[0]+snakeDY;
  if (nx<0||nx>=SNAKE_CW||ny<0||ny>=SNAKE_CH){ snakeDead=true; tSnake=millis(); snakeRender(); pushSnake(); return; }
  for (uint16_t i=0;i<snakeLen;i++) if (snakeX[i]==nx && snakeY[i]==ny){ snakeDead=true; tSnake=millis(); snakeRender(); pushSnake(); return; }
  bool grew = (nx==foodX && ny==foodY);
  if (grew && snakeLen<SNAKE_MAX) snakeLen++;
  for (uint16_t i=snakeLen-1;i>0;i--){ snakeX[i]=snakeX[i-1]; snakeY[i]=snakeY[i-1]; }
  snakeX[0]=nx; snakeY[0]=ny;
  if (grew){ snakeScore++; foodX=random(1,SNAKE_CW-1); foodY=random(1,SNAKE_CH-1); pushSnake(); }
  snakeRender();
}

// ---- RTC (PCF8563) --------------------------------------------------------
static uint8_t bcd2dec(uint8_t v){ return (uint8_t)((v>>4)*10 + (v&0x0F)); }
static uint8_t dec2bcd(uint8_t v){ return (uint8_t)(((v/10)<<4) | (v%10)); }
void rtcWork() {
  if (rtcSetReq.pending) {
    rtcSetReq.pending=false;
    if (rtcOK) {
      Wire.beginTransmission(0x51); Wire.write(0x02);
      Wire.write(dec2bcd(rtcSetReq.ss)); Wire.write(dec2bcd(rtcSetReq.mm)); Wire.write(dec2bcd(rtcSetReq.hh));
      Wire.endTransmission();
    }
    reqRtcRead=true;
  }
  if (reqRtcRead) {
    reqRtcRead=false;
    uint8_t h=0,m=0,s=0;
    if (rtcOK) {
      Wire.beginTransmission(0x51); Wire.write(0x02); Wire.endTransmission(false);
      if (Wire.requestFrom(0x51,3)==3){ s=bcd2dec(Wire.read()&0x7F); m=bcd2dec(Wire.read()&0x7F); h=bcd2dec(Wire.read()&0x3F); }
    }
    char b[64]; snprintf(b,sizeof(b),"{\"t\":\"rtc\",\"ok\":%d,\"h\":%u,\"m\":%u,\"s\":%u}", rtcOK?1:0, h, m, s);
    wsSend(b);
  }
}

void i2cScanWork() {
  if (!reqI2cScan) return;
  reqI2cScan=false;
  char buf[512]; int n=0;
  n += snprintf(buf+n,sizeof(buf)-n,"{\"t\":\"i2c\",\"list\":[");
  bool first=true;
  for (uint8_t a=1;a<127;a++){
    Wire.beginTransmission(a);
    if (Wire.endTransmission()==0){
      const char *nm = (a==ADDR_OLED)?"SSD1306 OLED":(a==ADDR_RTC)?"PCF8563 RTC":
                       (a==ADDR_PN532)?"PN532":(a==ADDR_BMP_A||a==ADDR_BMP_B)?"BMP280":"?";
      n += snprintf(buf+n,sizeof(buf)-n,"%s{\"a\":\"%02X\",\"name\":\"%s\"}",first?"":",",a,nm);
      first=false;
    }
  }
  snprintf(buf+n,sizeof(buf)-n,"]}");
  wsSend(buf);
}

void oledWork() {
  if (!oledOK || gameActive) return;   // Snake owns the display while playing
  oled.clearDisplay(); oled.setTextSize(1);
  oled.setCursor(0,0);  oled.println(F("XIAO Multi-Tool"));
  oled.drawFastHLine(0,10,128,SSD1306_WHITE);
  oled.setCursor(0,14); oled.printf("AP %s", WiFi.softAPIP().toString().c_str());
  oled.setCursor(0,24); oled.printf("Cli %d  Tags %lu", WiFi.softAPgetStationNum(), (unsigned long)nfcCount);
  oled.setCursor(0,36); if (bmpOK) oled.printf("%.1fC  %.0f hPa", tC, pHpa); else oled.print(F("BMP --"));
  oled.setCursor(0,48);
  if (ccOK) oled.printf("RF %d dBm %s", ccRssi, rfCaptureActive?"[cap]":(sweepActive?"[sweep]":""));
  else      oled.print(F("RF --"));
  oled.display();
}

// ===========================================================================
//  setup / loop
// ===========================================================================
void setup() {
  // Claim the IR-TX pin LOW before anything else. GPIO43 is U0TXD and the ROM
  // bootloader idles it HIGH for ~100-300ms at reset; on the low-side driver
  // that briefly turns the IR LED on. This shortens that window to near-zero.
  // irsend.begin() later re-attaches the pin to RMT (which idles low) -- fine.
  pinMode(PIN_IR_TX, OUTPUT);
  digitalWrite(PIN_IR_TX, LOW);

  Serial.begin(115200);
  uint32_t t0=millis(); while(!Serial && millis()-t0<1500){}

  Serial.println(F("\n=== XIAO ESP32-S3 Research Multi-Tool ==="));

  Wire.begin(PIN_I2C_SDA, PIN_I2C_SCL);      // set pins BEFORE any library begin()
  Wire.setClock(100000);

  oledInit(); bmpInit(); nfcInit(); irrecv.enableIRIn(); irsend.begin(); ccInit();

  // RTC presence probe (PCF8563 @ 0x51) + RNG seed for Snake.
  Wire.beginTransmission(0x51); rtcOK = (Wire.endTransmission()==0);
  Serial.printf("[RTC] %s\n", rtcOK ? "OK" : "not found");
  randomSeed(esp_random());

  // ---- Access point (AP+STA so the WiFi scanner can run while AP stays up) --
  WiFi.mode(WIFI_AP_STA);
  WiFi.softAP(AP_SSID, AP_PASS);
  WiFi.setTxPower(WIFI_POWER_19_5dBm);       // max power -- if you see brownout
                                              // resets again, step this back down
                                              // (e.g. WIFI_POWER_11dBm) rather than
                                              // all the way to 8.5dBm.
  Serial.printf("[AP] SSID '%s'  ->  http://%s/\n", AP_SSID, WiFi.softAPIP().toString().c_str());

#if ENABLE_BLE
  // BLE shares the 2.4GHz radio with WiFi; init once here. Set ENABLE_BLE 0 if
  // this destabilizes the device or the sketch won't fit.
  BLEDevice::init("");
  bleReady = true;
  Serial.println(F("[BLE] scanner ready"));
#endif

  // ---- Web server + WebSocket ---------------------------------------------
  ws.onEvent(onWsEvent);
  server.addHandler(&ws);
  server.on("/", HTTP_GET, [](AsyncWebServerRequest *req){
    req->send(200, "text/html", INDEX_HTML);
  });
  server.onNotFound([](AsyncWebServerRequest *req){ req->send(404, "text/plain", "404"); });
  server.begin();

  Serial.println(F("[READY] Join the AP and browse to the IP above.\n"));
}

void loop() {
  const uint32_t now = millis();

  nfcWork();       // event-driven (PN532 IRQ)
  nfcEmuWork();    // on request -- BLOCKS for up to NFC_EMU_SESSION_MS
  nfcWriteWork();  // on request
  irWork();        // event-driven (IR decode)
  irReplayWork();  // on request -- briefly BLOCKS for the TX burst
  irManualSendWork(); // on request -- manual protocol/value/bits send
  sweepWork();     // non-blocking RSSI sweep state machine
  rfCaptureWork(); // carrier-sensed fixed-code capture window
  rfReplayWork();  // on request -- briefly BLOCKS for the TX burst
  rfSaveWork();    // on request -- save last capture into the named bank
  rfSendSlotWork();// on request -- transmit a saved bank slot
  rfDelSlotWork(); // on request -- delete a saved bank slot
  rfManualSendWork(); // on request -- manual protocol/pulse/bits/value send
  ccApplyWork();      // on request -- apply live CC1101 config (freq/mod/bw/...)
  rfAnalyzeWork();    // on request -- frequency analyzer scan
  rfRawCaptureWork(); // gated raw OOK envelope capture (edge ISR)
  rfRawReplayWork();  // on request -- bit-bang raw OOK replay
  wifiScanWork();     // async WiFi AP scan
#if ENABLE_BLE
  bleScanWork();      // on request -- BLE advertisement scan (blocks ~3s)
#endif
  snakeWork();        // Snake game tick + render
  rtcWork();          // RTC read/set
  i2cScanWork();   // on request

  if (now-tBmp  >= BMP_PERIOD)  { tBmp=now;  bmpWork(); }
  if (now-tCc   >= CC_PERIOD)   { tCc=now;   ccWork();  }
  if (now-tTele >= TELE_PERIOD) { tTele=now; pushTelemetry(); }
  if (now-tOled >= OLED_PERIOD) { tOled=now; oledWork();  }

  ws.cleanupClients();
}
