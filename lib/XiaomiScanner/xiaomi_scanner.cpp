#include "xiaomi_scanner.h"
#include "variables_info.h"
#include "device_manager.h"
#include <algorithm>
#include <spiffs_setting.h>

#ifndef PROVISIONING_KEY
#error "PROVISIONING_KEY is not defined. Set it in platformio.ini."
#endif
static_assert(sizeof(PROVISIONING_KEY) > 1, "PROVISIONING_KEY must not be empty");

// Глобальные переменные
BLEScan *pBLEScan = nullptr;
bool scanningActive = false;
volatile bool scanRequested = false;
bool provisioningUnlocked = false;
BLEServer *pServer = nullptr;
QueueHandle_t bleDataQueue = nullptr; // Очередь для передачи данных BLE
//  Класс для обработки результатов сканирования
class XiaomiAdvertisedDeviceCallbacks : public BLEAdvertisedDeviceCallbacks
{
    void onResult(BLEAdvertisedDevice advertisedDevice)
    {
        // Создаем структуру данных для передачи в очередь
        BLEDeviceData *deviceData = new BLEDeviceData();

        // Копируем строки явно, чтобы избежать висячих указателей от временных объектов
        std::string addrStr = advertisedDevice.getAddress().toString();
        std::string nameStr = advertisedDevice.getName();
        deviceData->address = addrStr;
        deviceData->name = nameStr;

        logAndSend("Обнаружено устройство: " + String(deviceData->address.c_str()));

        if (advertisedDevice.haveServiceData() && advertisedDevice.getServiceDataCount() <= 5)
        {
            deviceData->hasServiceData = true;
            deviceData->serviceDataCount = advertisedDevice.getServiceDataCount();
            for (int i = 0; i < deviceData->serviceDataCount; i++)
            {
                deviceData->serviceData[i] = advertisedDevice.getServiceData(i);
                deviceData->serviceUUID[i] = advertisedDevice.getServiceDataUUID(i);
            }
        }
        else
        {
            logAndSend("Данных нет");
            delete deviceData;
            return;
        }

        // Отправляем данные в очередь
        if (bleDataQueue != nullptr)
        {
            if (xQueueSend(bleDataQueue, &deviceData, 0) != pdTRUE)
            {
                // Очередь заполнена, удаляем данные
                delete deviceData;
            }
        }
    }
};

// BLE +++++++++++++++++++++++++++++++++++
class SetServerSettingCallbacks : public BLECharacteristicCallbacks
{
    void onWrite(BLECharacteristic *pCharacteristic)
    {
        std::string value = pCharacteristic->getValue();

        // Проверяем длину значения перед обработкой
        if (value.length() > 100)
        { // Ограничиваем длину разумным значением
            logAndSend("Получено значение слишком большой длины: " + String(value.length()));
            return;
        }

        if (pCharacteristic->getUUID().toString() == PROVISIONING_KEY_UUID)
        {
            if (value == PROVISIONING_KEY)
            {
                provisioningUnlocked = true;
                logAndSend("Provisioning unlocked");
            }
            else
            {
                logAndSend("Invalid provisioning key");
            }
            return;
        }

        if (!provisioningUnlocked)
        {
            logAndSend("Provisioning locked: write provisioning key first");
            return;
        }

        if (pCharacteristic->getUUID().toString() == SSID_CHARACTERISTIC_UUID)
        {
            wifiCredentials.ssid = value;
            logAndSend("SSID received");
        }
        else if (pCharacteristic->getUUID().toString() == PASSWORD_CHARACTERISTIC_UUID)
        {
            wifiCredentials.password = value;
            logAndSend("WiFi password updated");
        }
        saveWifiCredentialsToFile(); // Save credentials to file
    }
};

// Инициализация сканера BLE
void setupXiaomiScanner()
{
    // Создаем очередь для передачи данных BLE если она еще не создана
    if (bleDataQueue == nullptr)
    {
        bleDataQueue = xQueueCreate(10, sizeof(BLEDeviceData *));
    }

    BLEDevice::init(SERVER_NAME);
    pBLEScan = BLEDevice::getScan();
    pBLEScan->setAdvertisedDeviceCallbacks(new XiaomiAdvertisedDeviceCallbacks());
    pBLEScan->setActiveScan(false); // Пассивное сканирование потребляет меньше ресурсов
                                    // pBLEScan->setInterval(XIAOMI_SCAN_INTERVAL); // Больше интервал
    // pBLEScan->setWindow(100);                    // Меньше окно сканирования
    // pBLEScan->start(0, false);                   // 0 = бесконечное сканирование

    logAndSend("Сканер датчиков Xiaomi инициализирован");
    logAndSend("Запускаем сервисы редактирования SSID и пароля");
    pServer = BLEDevice::createServer();
    BLEService *pService = pServer->createService(WIFI_SERVICE_UUID);

    // SSID Characteristic
    BLECharacteristic *pSSIDCharacteristic = pService->createCharacteristic(
        SSID_CHARACTERISTIC_UUID,
        BLECharacteristic::PROPERTY_WRITE);
    pSSIDCharacteristic->setValue("SSID");
    // Password Characteristic
    BLECharacteristic *pPasswordCharacteristic = pService->createCharacteristic(
        PASSWORD_CHARACTERISTIC_UUID,
        BLECharacteristic::PROPERTY_WRITE);
    pPasswordCharacteristic->setValue("PASSWORD");
    // Provisioning key Characteristic
    BLECharacteristic *pProvisioningKeyCharacteristic = pService->createCharacteristic(
        PROVISIONING_KEY_UUID,
        BLECharacteristic::PROPERTY_WRITE);
    pProvisioningKeyCharacteristic->setValue("KEY");

    pSSIDCharacteristic->setCallbacks(new SetServerSettingCallbacks());
    pPasswordCharacteristic->setCallbacks(new SetServerSettingCallbacks());
    pProvisioningKeyCharacteristic->setCallbacks(new SetServerSettingCallbacks());

    pService->start();
    BLEAdvertising *pAdvertising = BLEDevice::getAdvertising();
    pAdvertising->addServiceUUID(WIFI_SERVICE_UUID);
    pAdvertising->setScanResponse(true);
    pAdvertising->setMinPreferred(0x06); // functions that help with iPhone connections issue
    pAdvertising->setMaxPreferred(0x12);
    BLEDevice::startAdvertising();
    logAndSend("Сервисы редактирования SSID и пароля запущены");

    // Создаем задачу для обработки данных BLE из очереди
    xTaskCreate([](void *parameter)
                {
                    BLEDeviceData* deviceData;
                    while (true) {
                        // Ждем данные из очереди
                        if (bleDataQueue != nullptr && xQueueReceive(bleDataQueue, &deviceData, portMAX_DELAY) == pdTRUE) {
                            // Проверяем, что данные не нулевые
                            if (deviceData != nullptr) {
                                // Восстанавливаем данные для обработки
                                // Примечание: Из-за ограничений API мы не можем полностью восстановить объект
                                // Поэтому вызываем упрощенную версию обработки
                                processXiaomiAdvertisement(*deviceData);

                                // Освобождаем память
                                delete deviceData;
                            }
                        }
                    } }, "bleDataProcessor", 4096, nullptr, 1, nullptr);

    // Отдельная задача сканирования, чтобы не блокировать networkTask/HTTP
    xTaskCreate([](void *parameter)
                {
                    for (;;) {
                        if (scanRequested) {
                            scanRequested = false;
                            startXiaomiScan();
                        }
                        vTaskDelay(100 / portTICK_PERIOD_MS);
                    } }, "bleScanTask", 2048, nullptr, 1, nullptr);
}

void startScan(uint32_t duration)
{
    BLEScanResults foundDevices = pBLEScan->start(duration, false);
    logAndSend("Очистка резельтатов сканирования");
    pBLEScan->clearResults();
    scanningActive = false;
}

// Запуск сканирования BLE
void startXiaomiScan()
{
    logAndSend("Начало сканирования датчиков Xiaomi...");
    if (scanningActive)
    {
        logAndSend("Сканирования датчиков Xiaomi уже запущено, выход");
        return;
    }
    scanningActive = true;
    startScan(XIAOMI_SCAN_DURATION);
}

// Запрос на сканирование из других задач/обработчиков (неблокирующий)
void requestXiaomiScan()
{
    scanRequested = true;
}

// Обработка рекламного пакета
void processXiaomiAdvertisement(BLEDeviceData &deviceData)
{
    bool isXiaomiDevice = false;
    std::string deviceAddress = deviceData.address;
    bool isCustomFirmware = false;

    // Проверка на кастомную прошивку ATC
    if (deviceData.hasServiceData && deviceData.serviceDataCount > 0)
    {
        logAndSend("Есть сервисные данные");
        for (int i = 0; i < deviceData.serviceDataCount; i++)
        {
            // Проверка на ATC прошивку (UUID: 0x181A или 0xFE95)
            bool isAtc = deviceData.serviceUUID[i].equals(BLEUUID((uint16_t)0x181A)) ||
                         deviceData.serviceUUID[i].equals(BLEUUID("fe95"));
            if (isAtc)
            {
                if (deviceData.serviceData[i].length() >= 15)
                {
                    // Проверка MAC-адреса в данных (для ATC)
                    uint8_t mac[6];
                    for (int j = 0; j < 6; j++)
                    {
                        mac[j] = (uint8_t)deviceData.serviceData[i][5 - j];
                    }

                    // Сравниваем MAC в пакете с MAC устройства
                    BLEAddress packetAddr(mac);
                    BLEAddress deviceAddr(deviceAddress.c_str());
                    bool equalsMac = packetAddr.equals(deviceAddr);

                    if (equalsMac)
                    {
                        isXiaomiDevice = true;
                        isCustomFirmware = true;
                    }
                }
            }
        }
    }

    // Если это устройство Xiaomi, обрабатываем его
    if (isXiaomiDevice)
    {
        // Парсим данные из рекламного пакета
        float temperature = 0.0;
        float humidity = 0;
        uint8_t battery = 0;
        uint16_t batteryV = 0;
        bool dataFound = false;

        // Обработка данных для устройств с кастомной прошивкой ATC
        if (isCustomFirmware && deviceData.hasServiceData)
        {
            for (int i = 0; i < deviceData.serviceDataCount; i++)
            {
                std::string serviceData = deviceData.serviceData[i];
                BLEUUID serviceUUID = deviceData.serviceUUID[i];

                // Проверка на ATC прошивку (UUID: 0x181A или 0xFE95)
                if ((serviceUUID.equals(BLEUUID((uint16_t)0x181A)) || serviceUUID.equals(BLEUUID("fe95"))) && serviceData.length() >= 15)
                {
                    // Формат ATC: байты 10-11 - температура, байт 12 - влажность, байт 13 - батарея

                    int16_t temperatureRaw = 0;
                    int16_t humidityRaw = 0;
                    if (serviceData.size() == 15)
                    {
                        temperatureRaw = (int16_t)((uint8_t)serviceData[7] << 8 | (uint8_t)serviceData[6]);
                        temperature = temperatureRaw / 100.0f;

                        humidityRaw = (int16_t)((uint8_t)serviceData[9] << 8 | (uint8_t)serviceData[8]);
                        humidity = humidityRaw / 100.0f;

                        batteryV = (int16_t)((uint8_t)serviceData[11] << 8 | (uint8_t)serviceData[10]);
                        battery = (uint8_t)serviceData[12];
                    }

                    dataFound = true;

                    break;
                }
            }
        }

        // Если данные найдены, обновляем информацию об устройстве
        if (dataFound)
        {
            DeviceCmd cmd{};
            cmd.type = DeviceCmdType::CMD_UPDATE_SENSOR_DATA;
            cmd.macAddress = deviceAddress;
            cmd.temperature = temperature;
            cmd.humidity = humidity;
            cmd.battery = battery;
            cmd.batteryV = batteryV;
            sendDeviceCmdAsync(cmd);
        }
        else
        {
            logAndSend("Устройство Xiaomi обнаружено, но данные не найдены: " + String(deviceAddress.c_str()));
        }
    }
}
