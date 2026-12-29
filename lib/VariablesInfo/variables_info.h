#ifndef VARIABLES_INFO_H
#define VARIABLES_INFO_H

#include <Arduino.h>

extern SemaphoreHandle_t serverStateMutex;
#include <vector>
#include <string>
#include <AsyncEventSource.h>
#define WEB_SERVER_HOSTNAME "home-server"

// Константы
#define SCROLL_DELAY 300              // Задержка прокрутки текста (мс)
#define CONTROL_DELAY 30000           // Интервал проверки и управления GPIO (мс)
#define WIFI_RECONNECT_DELAY 60000    // Интервал попыток переподключения к WiFi (мс)
#define XIAOMI_SCAN_INTERVAL 20000    // Интервал сканирования датчиков Xiaomi (мс)
#define XIAOMI_SCAN_DURATION 10       // Продолжительность сканирования BLE (секунд)
#define XIAOMI_OFFLINE_TIMEOUT 300000 // 5 минут до перехода в оффлайн

// Структура для хранения учетных данных WiFi
struct WifiCredentials
{
    std::string ssid;
    std::string password;
};

// Функция для форматирования времени работы обогрева
String formatHeatingTime(unsigned long timeInMillis);

void logAndSend(const String& message);

void logAndSendf(const char* format, ...);

// Объединенная структура данных для клиента/датчика
struct DeviceData
{
    std::string name;               // Имя устройства
    std::string macAddress;         // MAC-адрес датчика
    float targetTemperature = 25.0; // Целевая температура
    float currentTemperature = 0.0; // Текущая температура
    float humidity = 0.0;           // Влажность
    uint8_t battery = 0;            // Уровень заряда батареи
    bool enabled = true;            // Включено ли устройство
    bool isOnline = false;          // Находится ли устройство в сети
    unsigned long lastUpdate = 0;   // Время последнего обновления данных
    std::vector<uint8_t> gpioPins;  // Пины GPIO для управления
    bool heatingActive;             // Добавляем поле для отслеживания текущего состояния обогрева
    unsigned long heatingStartTime; // Время последнего включения обогрева
    unsigned long totalHeatingTime; // Общее время работы обогрева в миллисекундах
    uint16_t batteryV = 0;
    // Конструктор по умолчанию
    DeviceData() : name(""),
                   macAddress(""),
                   targetTemperature(25.0),
                   currentTemperature(25.0),
                   humidity(0.0),
                   battery(0),
                   enabled(false),
                   isOnline(false),
                   lastUpdate(0),
                   gpioPins(),
                   heatingActive(false),
                   heatingStartTime(0),
                   totalHeatingTime(0),
                   batteryV(0) {}

    // Конструктор с основными параметрами
    DeviceData(const std::string &_name, const std::string &_mac) : name(_name),
                                                                     macAddress(_mac),
                                                                     targetTemperature(25.0),
                                                                     currentTemperature(25.0),
                                                                     humidity(0.0),
                                                                     battery(0),
                                                                     enabled(false),
                                                                     isOnline(true),
                                                                     lastUpdate(0),
                                                                     gpioPins(),
                                                                     heatingActive(false),
                                                                     heatingStartTime(0),
                                                                     totalHeatingTime(0),
                                                                     batteryV(0) {}

    // Метод для обновления данных датчика
    void updateSensorData(float temp, float hum, uint8_t bat, uint16_t batV)
    {
        currentTemperature = temp;
        humidity = hum;
        battery = bat;
        lastUpdate = millis();
        isOnline = true;
        batteryV = batV;
    }

    // Метод для проверки актуальности данных
    bool isDataValid(unsigned long timeout = XIAOMI_OFFLINE_TIMEOUT) const
    {
        return isOnline && (millis() - lastUpdate < timeout);
    }
};

enum stateGpioPin : uint8_t
{
    STATE_GPIO_AUTO,
    STATE_GPIO_ON,
    STATE_GPIO_OFF
};

struct GpioPin
{
    uint8_t pin;
    uint8_t state; // 0-авто, 1-вкл 2-выкл
    std::string name;
    unsigned long totalHeatingTime; // Общее время работы обогрева в миллисекундах
    GpioPin() : pin(0),
                state(STATE_GPIO_AUTO),
                name(""),
                totalHeatingTime(0) {}
    GpioPin(uint8_t p, uint8_t s, const std::string &n) : pin(p), state(s), name(n), totalHeatingTime(0) {}
};
// Глобальные переменные (объявлены как extern)
extern WifiCredentials wifiCredentials;
extern bool wifiConnected;
extern unsigned long lastWiFiAttemptTime;
// Мьютекс для защиты доступа к общим данным (deprecated, используется device_manager)
extern float board_temperature;
extern unsigned long serverWorkTime;
extern float hysteresisTemp;
extern AsyncEventSource serialEvents; 
extern String wifiConnectingSsid;
extern int wifiConnectAttempt;
extern String initializationStatus;
#endif // VARIABLES_INFO_H
