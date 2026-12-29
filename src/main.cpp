#include <Arduino.h>
#include <WiFi.h>
#include <SPIFFS.h>
#include <BLEDevice.h>
#include "variables_info.h"
#include "lcd_setting.h"
#include "web_server_setting.h"
#include "spiffs_setting.h"
#include "xiaomi_scanner.h"
#include "ota_setting.h"
#include "device_manager.h"
#include <driver/temp_sensor.h>
#include <Adafruit_NeoPixel.h>
#include <ESPmDNS.h>
#include <esp_task_wdt.h>

#define NUM_LEDS 1

Adafruit_NeoPixel pixels(NUM_LEDS, PIN_NEOPIXEL, NEO_GRB + NEO_KHZ800);

WifiCredentials wifiCredentials;
unsigned long serverWorkTime = 0;
float hysteresisTemp = 1.5;
SemaphoreHandle_t serverStateMutex = nullptr;
bool wifiConnected = false;
unsigned long lastWiFiAttemptTime = 0;
float board_temperature = 0.0;
String wifiConnectingSsid = "";
int wifiConnectAttempt = 0;
String initializationStatus = "Starting...";

// Forward declarations
void networkTaskFunction(void* parameter);
void lcdTaskFunction(void* parameter);

void networkFunc()
{
    if (isOtaActive())
    {
        vTaskDelay(20 / portTICK_PERIOD_MS);
        return;
    }

    if (!wifiConnected && (millis() - lastWiFiAttemptTime > WIFI_RECONNECT_DELAY))
    {
        connectWiFi();
        vTaskDelay(20 / portTICK_PERIOD_MS);
    }

    if (wifiConnected)
    {
        handleOTA();
    }

    static unsigned long lastScanTime = 0;
    if (millis() - lastScanTime > XIAOMI_SCAN_INTERVAL)
    {
        lastScanTime = millis();
        requestXiaomiScan();
    }
    vTaskDelay(3000 / portTICK_PERIOD_MS);
}

void createTasksStandart()
{
    xTaskCreate(
        networkTaskFunction,
        "networkTask",
        8192,
        NULL,
        1,
        NULL
    );

    xTaskCreate(
        lcdTaskFunction,
        "lcdTask",
        4096,
        NULL,
        1,
        NULL
    );
}

void networkTaskFunction(void* parameter)
{
    esp_task_wdt_add(nullptr);
    for (;;) {
        esp_task_wdt_reset();
        networkFunc();
    }
}

void lcdTaskFunction(void* parameter)
{
    esp_task_wdt_add(nullptr);
    for (;;) {
        esp_task_wdt_reset();
        handleButtons();
        updateMainScreenLCD();
        vTaskDelay(500 / portTICK_PERIOD_MS);
    }
}

// Настройка
void setup()
{
    Serial.begin(115200);

    if (esp_task_wdt_init(30, true) != ESP_OK) {
        logAndSend("Не удалось инициализировать Task WDT");
    }
    esp_task_wdt_add(nullptr);

    initializationStatus = "System start";
    logAndSend("Запуск системы...");
    pixels.begin();
    pixels.setBrightness(50);
    pixels.show();

    initializationStatus = "PSRAM check";
    if (psramFound())
    {
        logAndSend("PSRAM найдена и инициализирована");
    }
    else
    {
        logAndSend("PSRAM не найдена! Некоторые функции могут работать некорректно");
    }

    initializationStatus = "SPIFFS init";
    if (!SPIFFS.begin(true))
    {
        logAndSend("Ошибка инициализации SPIFFS");
        return;
    }

    initializationStatus = "Load credentials";
    loadWifiCredentialsFromFile();
    loadServerWorkTime();

    initializationStatus = "Device manager";
    initDeviceManager();

    serverStateMutex = xSemaphoreCreateMutex();

    initializationStatus = "LCD init";
    initLCD();

    initializationStatus = "WiFi connect";
    connectWiFi();

    initializationStatus = "Xiaomi scanner";
    setupXiaomiScanner();

    initializationStatus = "Web server";
    initWebServer();

    initializationStatus = "Create tasks";
    createTasksStandart();

    if (wifiConnected)
    {
        initializationStatus = "OTA + MDNS";
        initOTA();
        MDNS.addService("http", "tcp", 80);
        logAndSend("MDNS http service registered");
    }

    initializationStatus = "Temperature sensor";
    temp_sensor_config_t temp_sensor = TSENS_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(temp_sensor_set_config(temp_sensor));
    ESP_ERROR_CHECK(temp_sensor_start());

    updateMainScreenLCD();

    initializationStatus = "Ready";
    logAndSend("Датчик температуры инициализирован");
    logAndSend("Настройка завершена");
    logAndSend("Система готова к работе");
}

void loop()
{
    esp_task_wdt_reset();
    
    if (wifiConnected)
    {
        pixels.setPixelColor(0, pixels.Color(0, 255, 0));
        pixels.show();
        esp_err_t ret = temp_sensor_read_celsius(&board_temperature);
        vTaskDelay(5000 / portTICK_PERIOD_MS);
    }
    else
    {
        pixels.setPixelColor(0, pixels.Color(255, 0, 0));
        pixels.show();
        vTaskDelay(500 / portTICK_PERIOD_MS);
        pixels.clear();
        pixels.show();
        vTaskDelay(500 / portTICK_PERIOD_MS);
    }
}