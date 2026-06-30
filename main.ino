#define BLYNK_TEMPLATE_ID "TMPL2jCnnmG8U"
#define BLYNK_TEMPLATE_NAME "ESP32"

#include "secrets.h"

#define BLYNK_PRINT Serial

#include <Arduino.h>
#include <WiFi.h>
#include <Wire.h>
#include <LiquidCrystal_I2C.h>
#include <DHT.h>
#include <BlynkSimpleEsp32.h>
#include <esp_eap_client.h>

struct Button
{
    uint8_t pin;
    bool stable;
    bool lastRaw;
    uint32_t tMs;
};

const char *EAP_SSID = "eduroam";

char eapIdentity[64];
char eapPassword[32];

void loadCreds()
{
    strncpy(eapIdentity, SECRET_EAP_IDENTITY, sizeof(eapIdentity) - 1);
    eapIdentity[sizeof(eapIdentity) - 1] = '\0';
    strncpy(eapPassword, SECRET_EAP_PASSWORD, sizeof(eapPassword) - 1);
    eapPassword[sizeof(eapPassword) - 1] = '\0';
}

#define DHT_PIN 18
#define DHT_TYPE DHT22
#define LED1_PIN 2
#define LED2_PIN 15
#define LED_R_PIN 17
#define LED_G_PIN 16
#define LED_B_PIN 4

#define BTN_SCREEN_PIN 26
#define BTN_RESET_PIN 27
#define SW_BLOCK_PIN 34
#define SW_LED1_PIN 32
#define SW_LED2_PIN 35
#define SW_UNIT_PIN 33

#define RGB_COMMON_ANODE false

#define VP_TEMP_C V0
#define VP_HUM V1
#define VP_TEMP_F V2
#define VP_TMIN V3
#define VP_TMAX V4
#define VP_HMIN V5
#define VP_HMAX V6
#define VP_RSSI V7
#define VP_STATE V8
#define VP_SCREEN V9

#define VP_LED1 V10
#define VP_LED2 V11
#define VP_R V12
#define VP_G V13
#define VP_B V14
#define VP_RESET V15
#define VP_NEXT V16
#define VP_UNIT V17
#define VP_BLOCK V18

const uint32_t DHT_READ_MS = 2000;
const uint32_t LCD_AUTO_MS = 3000;
const uint32_t SEND_MS = 1000;
const uint32_t DEBOUNCE_MS = 40;
const uint8_t HISTORY_SIZE = 60;
const uint32_t HISTORY_SLOT_MS = 60000;

DHT dht(DHT_PIN, DHT_TYPE);
LiquidCrystal_I2C lcd(0x27, 16, 2);
BlynkTimer timer;

float curTempC = NAN, curTempF = NAN, curHum = NAN;
float minTempC = NAN, maxTempC = NAN, minHum = NAN, maxHum = NAN;

float histTemp[HISTORY_SIZE];
float histHum[HISTORY_SIZE];
uint8_t histCount = 0;

double accTemp = 0, accHum = 0;
uint32_t accN = 0;
uint32_t lastHistMs = 0;

bool led1On = false, led2On = false;
uint8_t rgbR = 0, rgbG = 0, rgbB = 0;

bool swBlock = false;
bool swLed1 = false;
bool swLed2 = false;
bool swUnit = false;
bool lastSwLed1 = false, lastSwLed2 = false;

bool remoteLocked() { return swBlock; }

uint8_t lcdScreen = 0;
uint8_t lastRenderedScreen = 255;
const uint8_t LCD_SCREENS = 5;
uint32_t lastLcdMs = 0;

int curRssi = 0;

uint32_t lastDhtMs = 0;
uint32_t lastSendMs = 0;

Button btnScreen{BTN_SCREEN_PIN, false, false, 0};
Button btnReset{BTN_RESET_PIN, false, false, 0};

void applyLed1() { digitalWrite(LED1_PIN, led1On ? HIGH : LOW); }
void applyLed2() { digitalWrite(LED2_PIN, led2On ? HIGH : LOW); }
void setLed1(bool s)
{
    led1On = s;
    applyLed1();
}
void setLed2(bool s)
{
    led2On = s;
    applyLed2();
}

void setRgb(uint8_t r, uint8_t g, uint8_t b)
{
    rgbR = r;
    rgbG = g;
    rgbB = b;
#if RGB_COMMON_ANODE
    uint8_t pr = 255 - r, pg = 255 - g, pb = 255 - b;
#else
    uint8_t pr = r, pg = g, pb = b;
#endif
    ledcWrite(LED_R_PIN, pr);
    ledcWrite(LED_G_PIN, pg);
    ledcWrite(LED_B_PIN, pb);
    Serial.printf("[RGB] ledcWrite -> R(pin%d)=%u G(pin%d)=%u B(pin%d)=%u\n",
                  LED_R_PIN, pr, LED_G_PIN, pg, LED_B_PIN, pb);
}

void resetMinMax()
{
    minTempC = maxTempC = curTempC;
    minHum = maxHum = curHum;
}

void pushHistorySlot(float t, float h)
{
    if (histCount < HISTORY_SIZE)
    {
        histTemp[histCount] = t;
        histHum[histCount] = h;
        histCount++;
    }
    else
    {
        for (uint8_t i = 1; i < HISTORY_SIZE; i++)
        {
            histTemp[i - 1] = histTemp[i];
            histHum[i - 1] = histHum[i];
        }
        histTemp[HISTORY_SIZE - 1] = t;
        histHum[HISTORY_SIZE - 1] = h;
    }
}

void readSensor()
{
    float h = dht.readHumidity();
    float t = dht.readTemperature();
    if (isnan(h) || isnan(t))
    {
        Serial.println("[DHT] Falha de leitura");
        return;
    }
    curTempC = t;
    curTempF = t * 9.0 / 5.0 + 32.0;
    curHum = h;

    if (isnan(minTempC))
        resetMinMax();
    if (t < minTempC)
        minTempC = t;
    if (t > maxTempC)
        maxTempC = t;
    if (h < minHum)
        minHum = h;
    if (h > maxHum)
        maxHum = h;

    accTemp += t;
    accHum += h;
    accN++;
}

enum NetState
{
    NET_INIT,
    NET_CONNECTING,
    NET_CONNECTED,
    NET_RECONNECTING
};
NetState netState = NET_INIT;
uint32_t netStateMs = 0;

const uint32_t WIFI_CONNECT_TIMEOUT_MS = 15000;
const uint32_t WIFI_RETRY_MS = 5000;

void beginWifiConnect()
{
    Serial.printf("[WiFi] Conectando ao %s (WPA2-Enterprise)...\n", EAP_SSID);
    WiFi.disconnect(true);
    WiFi.mode(WIFI_STA);

    esp_eap_client_set_identity((uint8_t *)eapIdentity, strlen(eapIdentity));
    esp_eap_client_set_username((uint8_t *)eapIdentity, strlen(eapIdentity));
    esp_eap_client_set_password((uint8_t *)eapPassword, strlen(eapPassword));
    esp_wifi_sta_enterprise_enable();

    WiFi.begin(EAP_SSID);
}

void netTask()
{
    uint32_t now = millis();
    switch (netState)
    {
    case NET_INIT:
        beginWifiConnect();
        netState = NET_CONNECTING;
        netStateMs = now;
        break;

    case NET_CONNECTING:
        if (WiFi.status() == WL_CONNECTED)
        {
            Serial.print("[WiFi] Conectado. IP: ");
            Serial.println(WiFi.localIP());
            netState = NET_CONNECTED;
            netStateMs = now;
        }
        else if (now - netStateMs >= WIFI_CONNECT_TIMEOUT_MS)
        {
            Serial.println("[WiFi] Timeout ao conectar. Nova tentativa em breve...");
            netState = NET_RECONNECTING;
            netStateMs = now;
        }
        break;

    case NET_CONNECTED:
        if (WiFi.status() != WL_CONNECTED)
        {
            Serial.println("[WiFi] Conexao perdida. Reconectando...");
            netState = NET_RECONNECTING;
            netStateMs = now;
        }
        else
        {
            Blynk.run();
        }
        break;

    case NET_RECONNECTING:
        if (now - netStateMs >= WIFI_RETRY_MS)
        {
            netState = NET_INIT;
        }
        break;
    }
}

const char *netStateStr()
{
    switch (netState)
    {
    case NET_INIT:
        return "Iniciando";
    case NET_CONNECTING:
        return "Conectando";
    case NET_CONNECTED:
        return Blynk.connected() ? "Conectado" : "WiFi OK";
    case NET_RECONNECTING:
        return "Reconectando";
    }
    return "?";
}

void lcdLine(uint8_t row, const String &s)
{
    String t = s;
    while (t.length() < 16)
        t += ' ';
    if (t.length() > 16)
        t = t.substring(0, 16);
    lcd.setCursor(0, row);
    lcd.print(t);
}

void renderLcd()
{
    char l0[24], l1[24];
    switch (lcdScreen)
    {
    case 0:
        snprintf(l0, sizeof(l0), "Temp: %.1f%cC", isnan(curTempC) ? 0 : curTempC, (char)223);
        snprintf(l1, sizeof(l1), "Umid: %.1f%%", isnan(curHum) ? 0 : curHum);
        break;
    case 1:
        snprintf(l0, sizeof(l0), "Temp: %.1f%cF", isnan(curTempF) ? 0 : curTempF, (char)223);
        snprintf(l1, sizeof(l1), "Umid: %.1f%%", isnan(curHum) ? 0 : curHum);
        break;
    case 2:
        snprintf(l0, sizeof(l0), "Tmin:%.1f%cC", isnan(minTempC) ? 0 : minTempC, (char)223);
        snprintf(l1, sizeof(l1), "Tmax:%.1f%cC", isnan(maxTempC) ? 0 : maxTempC, (char)223);
        break;
    case 3:
        snprintf(l0, sizeof(l0), "Hmin:%.1f%%", isnan(minHum) ? 0 : minHum);
        snprintf(l1, sizeof(l1), "Hmax:%.1f%%", isnan(maxHum) ? 0 : maxHum);
        break;
    case 4:
        snprintf(l0, sizeof(l0), "Net: %s", netStateStr());
        if (Blynk.connected())
            snprintf(l1, sizeof(l1), "RSSI: %ddBm", curRssi);
        else
            snprintf(l1, sizeof(l1), "Aguardando...");
        break;
    default:
        l0[0] = l1[0] = '\0';
        break;
    }
    lcdLine(0, l0);
    lcdLine(1, l1);
    lastRenderedScreen = lcdScreen;
}

void goToScreen(uint8_t s)
{
    lcdScreen = s % LCD_SCREENS;
    lastLcdMs = millis();
    renderLcd();
    if (Blynk.connected())
        Blynk.virtualWrite(VP_SCREEN, lcdScreen);
}

void nextScreen()
{
    goToScreen(lcdScreen + 1);
}

bool pressedEdge(Button &b)
{
    bool pressedRaw = (digitalRead(b.pin) == HIGH);
    uint32_t now = millis();
    if (pressedRaw != b.lastRaw)
    {
        b.lastRaw = pressedRaw;
        b.tMs = now;
    }
    if ((now - b.tMs) > DEBOUNCE_MS && pressedRaw != b.stable)
    {
        b.stable = pressedRaw;
        if (b.stable)
            return true;
    }
    return false;
}

void sendStateToBlynk()
{
    if (!Blynk.connected())
        return;
    char st[48];
    snprintf(st, sizeof(st), "Blq:%d L1:%d L2:%d %cF Tela:%d",
             swBlock, swLed1, swLed2, swUnit ? 'F' : 'C', lcdScreen);
    Blynk.virtualWrite(VP_STATE, st);
    Blynk.virtualWrite(VP_UNIT, swUnit ? 1 : 0);
    Blynk.virtualWrite(VP_BLOCK, swBlock ? 1 : 0);
}

void sendLedsToBlynk()
{
    if (!Blynk.connected())
        return;
    Blynk.virtualWrite(VP_LED1, led1On ? 1 : 0);
    Blynk.virtualWrite(VP_LED2, led2On ? 1 : 0);
}

void readSwitches()
{
    bool nBlock = (digitalRead(SW_BLOCK_PIN) == HIGH);
    bool nLed1 = (digitalRead(SW_LED1_PIN) == HIGH);
    bool nLed2 = (digitalRead(SW_LED2_PIN) == HIGH);
    bool nUnit = (digitalRead(SW_UNIT_PIN) == HIGH);

    bool changed = (nBlock != swBlock) || (nLed1 != swLed1) || (nLed2 != swLed2) || (nUnit != swUnit);
    swBlock = nBlock;
    swLed1 = nLed1;
    swLed2 = nLed2;
    swUnit = nUnit;

    if (swLed1 != lastSwLed1)
    {
        lastSwLed1 = swLed1;
        setLed1(swLed1);
        sendLedsToBlynk();
    }
    if (swLed2 != lastSwLed2)
    {
        lastSwLed2 = swLed2;
        setLed2(swLed2);
        sendLedsToBlynk();
    }

    if (changed)
        sendStateToBlynk();
}

BLYNK_CONNECTED()
{
    Serial.println("[Blynk] Conectado ao servidor");
    Blynk.syncAll();
    sendStateToBlynk();
    Blynk.virtualWrite(VP_SCREEN, lcdScreen);
}

BLYNK_WRITE(VP_LED1)
{
    if (remoteLocked())
    {
        Serial.println("[Blynk] Escrita LED1 IGNORADA (Switch 1 bloqueia remoto)");
        sendLedsToBlynk();
        return;
    }
    setLed1(param.asInt() != 0);
    Serial.printf("[Blynk] LED1=%d\n", led1On);
}

BLYNK_WRITE(VP_LED2)
{
    if (remoteLocked())
    {
        Serial.println("[Blynk] Escrita LED2 IGNORADA (Switch 1 bloqueia remoto)");
        sendLedsToBlynk();
        return;
    }
    setLed2(param.asInt() != 0);
    Serial.printf("[Blynk] LED2=%d\n", led2On);
}

BLYNK_WRITE(VP_R) { setRgb((uint8_t)param.asInt(), rgbG, rgbB); }
BLYNK_WRITE(VP_G) { setRgb(rgbR, (uint8_t)param.asInt(), rgbB); }
BLYNK_WRITE(VP_B) { setRgb(rgbR, rgbG, (uint8_t)param.asInt()); }

BLYNK_WRITE(VP_RESET)
{
    if (param.asInt() != 0)
    {
        resetMinMax();
        renderLcd();
        Serial.println("[Blynk] Reset min/max");
    }
}

BLYNK_WRITE(VP_NEXT)
{
    if (param.asInt() != 0)
    {
        nextScreen();
        Serial.println("[Blynk] Proxima tela LCD");
    }
}

void sendTelemetry()
{
    if (!Blynk.connected())
        return;
    if (!isnan(curTempC))
        Blynk.virtualWrite(VP_TEMP_C, curTempC);
    if (!isnan(curTempF))
        Blynk.virtualWrite(VP_TEMP_F, curTempF);
    if (!isnan(curHum))
        Blynk.virtualWrite(VP_HUM, curHum);
    if (!isnan(minTempC))
        Blynk.virtualWrite(VP_TMIN, minTempC);
    if (!isnan(maxTempC))
        Blynk.virtualWrite(VP_TMAX, maxTempC);
    if (!isnan(minHum))
        Blynk.virtualWrite(VP_HMIN, minHum);
    if (!isnan(maxHum))
        Blynk.virtualWrite(VP_HMAX, maxHum);

    curRssi = WiFi.RSSI();
    Blynk.virtualWrite(VP_RSSI, curRssi);
    if (lcdScreen == 4)
        renderLcd();
}

void setup()
{
    Serial.begin(115200);
    delay(200);
    Serial.println("\n=== ESP32 TEMP MONITOR (Blynk) ===");

    pinMode(LED1_PIN, OUTPUT);
    pinMode(LED2_PIN, OUTPUT);
    digitalWrite(LED1_PIN, LOW);
    digitalWrite(LED2_PIN, LOW);

    bool okR = ledcAttach(LED_R_PIN, 5000, 8);
    bool okG = ledcAttach(LED_G_PIN, 5000, 8);
    bool okB = ledcAttach(LED_B_PIN, 5000, 8);
    Serial.printf("[RGB] ledcAttach R=%d G=%d B=%d (1=ok)\n", okR, okG, okB);
    setRgb(0, 0, 0);

    pinMode(BTN_SCREEN_PIN, INPUT);
    pinMode(BTN_RESET_PIN, INPUT);
    pinMode(SW_LED1_PIN, INPUT);
    pinMode(SW_UNIT_PIN, INPUT);
    pinMode(SW_BLOCK_PIN, INPUT);
    pinMode(SW_LED2_PIN, INPUT);

    Wire.begin();
    Wire.setClock(100000);
    lcd.init();
    lcd.backlight();
    lcd.clear();
    lcd.setCursor(0, 0);
    lcd.print("ESP32 TEMP");
    lcd.setCursor(0, 1);
    lcd.print("Iniciando...");

    dht.begin();

    delay(1500);
    readSensor();
    resetMinMax();

    swLed1 = lastSwLed1 = (digitalRead(SW_LED1_PIN) == HIGH);
    swLed2 = lastSwLed2 = (digitalRead(SW_LED2_PIN) == HIGH);
    setLed1(swLed1);
    setLed2(swLed2);
    swBlock = (digitalRead(SW_BLOCK_PIN) == HIGH);
    swUnit = (digitalRead(SW_UNIT_PIN) == HIGH);

    lcd.clear();
    goToScreen(0);

    loadCreds();
    Blynk.config(BLYNK_AUTH_TOKEN);
    netState = NET_INIT;

    timer.setInterval(SEND_MS, sendTelemetry);

    uint32_t now = millis();
    lastDhtMs = lastSendMs = lastLcdMs = lastHistMs = now;
}

void loop()
{
    netTask();
    timer.run();

    uint32_t now = millis();

    if (pressedEdge(btnScreen))
        nextScreen();
    if (pressedEdge(btnReset))
    {
        resetMinMax();
        renderLcd();
        Serial.println("[PB2] reset min/max");
    }

    readSwitches();

    if (now - lastDhtMs >= DHT_READ_MS)
    {
        lastDhtMs = now;
        readSensor();
        if (lcdScreen <= 3)
            renderLcd();
    }

    if (now - lastHistMs >= HISTORY_SLOT_MS)
    {
        lastHistMs = now;
        if (accN > 0)
        {
            pushHistorySlot(accTemp / accN, accHum / accN);
            accTemp = accHum = 0;
            accN = 0;
        }
    }

    if (now - lastLcdMs >= LCD_AUTO_MS)
    {
        nextScreen();
    }
}