#include <Arduino.h>
#include <Wire.h>
#include <LovyanGFX.hpp>
#include <Adafruit_AHTX0.h>
#include <Adafruit_BMP280.h>
#include <math.h>

extern const lgfx::U8g2font Orbitron_12;
extern const lgfx::U8g2font Orbitron_16;
extern const lgfx::U8g2font Orbitron_24;
extern const lgfx::U8g2font Orbitron_32;
// extern const lgfx::U8g2font Orbitron_40;
// extern const lgfx::U8g2font Orbitron_50;
extern const lgfx::U8g2font h_12;

// ==========================================
// 1. LovyanGFX (SSD1306 / I2C) の設定クラス
// ==========================================
class LGFX_SSD1306 : public lgfx::LGFX_Device
{
    lgfx::Panel_SSD1306 _panel_instance;
    lgfx::Bus_I2C _bus_instance;

public:
    LGFX_SSD1306()
    {
        { // I2Cバスの設定
            auto cfg = _bus_instance.config();
            cfg.i2c_port = 0;
            cfg.freq_write = 100000; // 50cmケーブル安定化のため 100kHz
            cfg.freq_read = 100000;
            cfg.pin_sda = 8;     // ESP32-C3 SuperMini SDA
            cfg.pin_scl = 9;     // ESP32-C3 SuperMini SCL
            cfg.i2c_addr = 0x3C; // SSD1306 I2Cアドレス
            _bus_instance.config(cfg);
            _panel_instance.setBus(&_bus_instance);
        }
        { // パネルの設定
            auto cfg = _panel_instance.config();
            cfg.panel_width = 128;
            cfg.panel_height = 64;
            _panel_instance.config(cfg);
        }
        setPanel(&_panel_instance);
    }
};

LGFX_SSD1306 display;
Adafruit_AHTX0 aht;
Adafruit_BMP280 bmp;

// 接続状態フラグ
bool isAhtReady = false;
bool ahtRecoveryPending = false;
bool isBmpReady = false;

// 通信エラーカウント（誤検知防止用カウンター）
uint8_t ahtFailCount = 0;
uint8_t bmpFailCount = 0;
const uint8_t MAX_FAIL_COUNT = 3; // 3回連続で失敗したら「切断」と判定

// 状態管理用定数・変数
const unsigned long DISPLAY_OFF_TIMEOUT = 3 * 3600 * 1000UL; // 3時間 (ミリ秒)
const unsigned long SENSOR_UPDATE_INTERVAL = 2000UL;         // 2秒周期 (ミリ秒)
const float TEMP_CHANGE_THRESHOLD = 0.5;                     // 温度変化閾値 (±0.5℃)
const float HUMI_CHANGE_THRESHOLD = 1.0;                     // 湿度変化閾値 (±1.0%)

unsigned long lastSensorUpdateTime = 0;
unsigned long lastChangeTime = 0;
unsigned long lastRetryTime = 0;
bool isDisplayOn = true;

float lastLoggedTemp = 0.0;
float lastLoggedHumi = 0.0;
float savedHumiForScreenOn = 0.0; // 消灯時の湿度を記録

// 接続状態と測定値の有効性は別に管理する。
float currentTemp = NAN;
float currentHumi = NAN;
float currentPres = NAN;

// I2Cバスフリーズ時のリセット処理
void resetI2CBus()
{
    Wire.end();
    delay(50);
    Wire.begin(8, 9);
    Wire.setTimeOut(100); // タイムアウト100ms
}

// センサーの初期化・再接続試行
void initSensors()
{
    // 1. AHT20 の復旧・初期化
    if (!isAhtReady)
    {
        if (aht.begin(&Wire))
        {
            isAhtReady = true;
            ahtFailCount = 0;
            Serial.println("AHT20 Connected!");
        }
    }

    // 2. BMP280 の復旧・初期化
    if (!isBmpReady)
    {
        // 0x76 を試行、失敗したら 0x77 を試行
        if (bmp.begin(0x76) || bmp.begin(0x77))
        {
            isBmpReady = true;
            bmpFailCount = 0;
            Serial.println("BMP280 Connected!");
        }
    }
}

void setup()
{
    Serial.begin(115200);

    // I2C初期化 & タイムアウト設定
    Wire.begin(8, 9);
    Wire.setTimeOut(100);

    display.init();
    display.setFont(&Orbitron_16);
    display.setRotation(2);
    display.setTextColor(TFT_WHITE, TFT_BLACK);
    display.clear();

    initSensors();
    lastChangeTime = millis();
    lastSensorUpdateTime = millis();
}

void loop()
{
    unsigned long currentMillis = millis();

    // ===================================================
    // 高速で応答させたいタスク（ボタン監視等）はここに書く
    // ===================================================

    // ---------------------------------------------------
    // 2秒間隔でセンサー読み出し＆画面描画を実行
    // ---------------------------------------------------
    if (currentMillis - lastSensorUpdateTime >= SENSOR_UPDATE_INTERVAL)
    {
        lastSensorUpdateTime = currentMillis; // 前回実行時刻を更新

        // 1. センサー未認識時の定期再試行 (5秒おき)
        if ((!isAhtReady || !isBmpReady) && (currentMillis - lastRetryTime >= 5000))
        {
            lastRetryTime = currentMillis;
            resetI2CBus(); // バスをクリアしてから再認識を試みる
            initSensors();
        }

        bool ahtReadSucceeded = false;

        // 2. AHT20 読み出し (リトライ付き抜け検知)
        if (isAhtReady)
        {
            sensors_event_t humiEvent, tempEvent;
            if (aht.getEvent(&humiEvent, &tempEvent) &&
                isfinite(tempEvent.temperature) && isfinite(humiEvent.relative_humidity))
            {
                currentTemp = tempEvent.temperature;
                currentHumi = humiEvent.relative_humidity;
                ahtReadSucceeded = true;
                ahtFailCount = 0; // 正常取得できたらエラーカウントリセット
            }
            else
            {
                ahtFailCount++;
                if (ahtFailCount >= MAX_FAIL_COUNT)
                {
                    Serial.println("AHT20 Disconnected!");
                    isAhtReady = false;
                    ahtRecoveryPending = true;
                    currentTemp = NAN;
                    currentHumi = NAN;
                }
            }
        }

        // 3. BMP280 読み出し (リトライ付き抜け検知)
        if (isBmpReady)
        {
            float p = bmp.readPressure();
            if (isfinite(p) && p > 0)
            {
                currentPres = p / 100.0F;
                bmpFailCount = 0; // 正常取得できたらエラーカウントリセット
            }
            else
            {
                bmpFailCount++;
                if (bmpFailCount >= MAX_FAIL_COUNT)
                {
                    Serial.println("BMP280 Disconnected!");
                    isBmpReady = false;
                    currentPres = NAN;
                }
            }
        }
        float humDelta = (currentHumi - lastLoggedHumi);
        // 4. 画面・スリープ制御（センサー正常時）
        if (ahtReadSucceeded)
        {
            if (ahtRecoveryPending ||
                abs(currentTemp - lastLoggedTemp) >= TEMP_CHANGE_THRESHOLD ||
                abs(currentHumi - lastLoggedHumi) >= HUMI_CHANGE_THRESHOLD)
            {
                ahtRecoveryPending = false;
                lastLoggedTemp = currentTemp;
                lastLoggedHumi = currentHumi;
                lastChangeTime = currentMillis;
            }

            // 湿度25%以上は常時点灯
            if (currentHumi >= 25.0)
            {
                if (!isDisplayOn)
                {
                    display.wakeup();
                    isDisplayOn = true;
                }
                lastChangeTime = currentMillis;
            }
            else
            {
                // 湿度25%未満の場合
                if (isDisplayOn)
                {
                    // 3時間変化がない場合は画面OFF
                    if (currentMillis - lastChangeTime >= DISPLAY_OFF_TIMEOUT)
                    {
                        display.sleep();
                        display.clear();
                        isDisplayOn = false;
                        savedHumiForScreenOn = currentHumi;
                    }
                }
                else
                {
                    // 消灯時から湿度が±1%以上変化したら画面ON
                    if (abs(currentHumi - savedHumiForScreenOn) >= 1.0)
                    {
                        display.wakeup();
                        isDisplayOn = true;
                        lastChangeTime = currentMillis;
                    }
                }
            }
        }
        else if (!isAhtReady)
        {
            // センサー切断時は確認のため画面を点灯
            if (!isDisplayOn)
            {
                display.wakeup();
                isDisplayOn = true;
            }
        }

        // 5. 画面描画処理
        if (isDisplayOn)
        {
            display.startWrite();
            display.clear();

            if (isAhtReady && isfinite(currentHumi) && isfinite(currentTemp))
            {
                display.setCursor(20, 0);
                display.setFont(&Orbitron_32);
                display.printf("%.1f", currentHumi);

                display.setCursor(110, 16);
                display.setFont(&Orbitron_12);
                display.print("%");

                display.setCursor(20, 28);
                display.setFont(&Orbitron_24);
                display.printf("%.1f", currentTemp);
                display.setCursor(85, 38);
                display.setFont(&h_12);
                display.print("℃");
            }
            else
            {
                display.setFont(&Orbitron_12);
                display.setCursor(0, 0);
                display.println(isAhtReady ? "Sensor\n N/A" : "Sensor\n Disconnected");
            }

            display.setFont(&Orbitron_12);
            display.setCursor(20, 52);
            if (isBmpReady && isfinite(currentPres))
            {
                display.printf("%.1f hPa", currentPres);
            }
            else
            {
                display.setCursor(0, 52);
                display.setFont(&Orbitron_12);
                display.printf("PRS: N/A");
            }
            if (ahtReadSucceeded && isBmpReady && isfinite(currentPres))
            {

                display.setCursor(100, 37);
                display.setFont(&Orbitron_12);
                humDelta = roundf(humDelta * 10.0f) / 10.0f;
                if (humDelta >= 9.0)
                {
                    humDelta = 9.0;
                }
                else if (humDelta <= -9.0)
                {
                    humDelta = -9.0;
                }

                if (humDelta >= 0)
                {
                    display.print("UP");
                    display.setCursor(100, 50);
                    display.printf("%.1f", humDelta);
                }
                else
                {
                    display.print("DW");
                    display.setCursor(100, 50);
                    display.printf("%.1f", -humDelta);
                }
                display.fillRect(5, 4, 10, 22, TFT_WHITE);
                display.fillRect(5, 30, 10, 18, TFT_WHITE);
                display.fillRect(5, 52, 10, 10, TFT_WHITE);
                display.drawRect(98, 35, 30, 29, TFT_WHITE);
            }
            display.endWrite();
        }
    } // End of SENSOR_UPDATE_INTERVAL
}
