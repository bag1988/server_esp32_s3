#include "device_manager.h"
#include "spiffs_setting.h"
#include <ArduinoJson.h>
#include <algorithm>
#include <new>

QueueHandle_t deviceCmdQueue = nullptr;
TaskHandle_t deviceManagerTaskHandle = nullptr;

std::vector<DeviceData> g_devices;
std::vector<GpioPin> g_availableGpio;

// Допустимые выходные пины ESP32-S3 (исключены загрузка/USB/входные)
static const uint8_t GPIO_ALLOWLIST[] = {
    1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21,
    42, 47, 48
};

static bool isGpioAllowed(uint8_t pin)
{
    return std::find(std::begin(GPIO_ALLOWLIST), std::end(GPIO_ALLOWLIST), pin) != std::end(GPIO_ALLOWLIST);
}

extern unsigned long serverWorkTime;
extern float board_temperature;
extern float hysteresisTemp;

static unsigned long lastStatsSaveTime = 0;
static unsigned long lastServerWorkUpdate = 0;
static unsigned long lastGpioControlTime = 0;

static void controlGPIOInternal() {
    unsigned long elapsedTime = millis() - lastGpioControlTime;
    lastGpioControlTime = millis();

    std::vector<uint8_t> gpiosToTurnOn;

    for (auto& device : g_devices) {
        if (device.isDataValid()) {
                float hysteresis = hysteresisTemp;
                if (serverStateMutex && xSemaphoreTake(serverStateMutex, pdMS_TO_TICKS(50)) == pdTRUE) {
                    hysteresis = hysteresisTemp;
                    xSemaphoreGive(serverStateMutex);
                }
            bool wasHeatingActive = device.heatingActive;

            if (!device.heatingActive && device.enabled && 
(device.currentTemperature + hysteresis) < device.targetTemperature) {
                logAndSend("Включаем обогрев для: " + String(device.name.c_str()));
                device.heatingActive = true;
            } else if (device.heatingActive && device.currentTemperature >= device.targetTemperature) {
                logAndSend("Выключаем обогрев для: " + String(device.name.c_str()));
                if (wasHeatingActive) {
                    device.totalHeatingTime += elapsedTime;
                }
                device.heatingActive = false;
            } else if (!device.enabled && device.heatingActive) {
                logAndSend("Устройство выключено. Выключаем обогрев для: " + String(device.name.c_str()));
                device.totalHeatingTime += elapsedTime;
                device.heatingActive = false;
            }

            if (device.heatingActive) {
                device.totalHeatingTime += elapsedTime;
                gpiosToTurnOn.insert(gpiosToTurnOn.end(), device.gpioPins.begin(), device.gpioPins.end());
            }
        } else if (device.isOnline) {
            logAndSend("Устройство: " + String(device.name.c_str()) + " перешло в оффлайн");
            device.totalHeatingTime += elapsedTime;
            device.isOnline = false;
            device.heatingActive = false;
        }
    }

    for (auto& gpio : g_availableGpio) {
        bool shouldTurnOn = false;
        if (gpio.state == STATE_GPIO_AUTO) {
            shouldTurnOn = std::find(gpiosToTurnOn.begin(), gpiosToTurnOn.end(), gpio.pin) != gpiosToTurnOn.end();
        } else {
            shouldTurnOn = gpio.state == STATE_GPIO_ON;
        }

        digitalWrite(gpio.pin, shouldTurnOn ? HIGH : LOW);
        if (shouldTurnOn) {
            gpio.totalHeatingTime += elapsedTime;
        }
    }
}

static void handleCmd(const DeviceCmd& cmd, DeviceResponse* response) {
    DeviceResponse resp{};
    resp.success = true;

    switch (cmd.type) {
        case DeviceCmdType::CMD_UPDATE_SENSOR_DATA: {
            auto it = std::find_if(g_devices.begin(), g_devices.end(),
                [&cmd](const DeviceData& d) { return d.macAddress == cmd.macAddress; });
            if (it != g_devices.end()) {
                it->updateSensorData(cmd.temperature, cmd.humidity, cmd.battery, cmd.batteryV);
            } else {
                std::string deviceName = "Xiaomi " + cmd.macAddress.substr(cmd.macAddress.length() - 5);
                DeviceData newDevice(deviceName, cmd.macAddress);
                newDevice.updateSensorData(cmd.temperature, cmd.humidity, cmd.battery, cmd.batteryV);
                g_devices.push_back(newDevice);
                saveClientsToFile(g_devices);
                logAndSend("Найдено новое устройство: " + String(deviceName.c_str()));
            }
            break;
        }
        case DeviceCmdType::CMD_UPDATE_DEVICE_CONFIG: {
            auto it = std::find_if(g_devices.begin(), g_devices.end(),
                [&cmd](const DeviceData& d) { return d.macAddress == cmd.macAddress; });
            if (it != g_devices.end()) {
                if (!cmd.name.empty()) it->name = cmd.name;
                if (cmd.targetTemperature > 0) it->targetTemperature = cmd.targetTemperature;
                it->enabled = cmd.enabled;
                if (!cmd.gpioPins.empty()) {
                    for (uint8_t p : cmd.gpioPins) {
                        if (!isGpioAllowed(p)) {
                            resp.success = false;
                            resp.errorMessage = "GPIO pin not allowed: " + std::to_string(p);
                            break;
                        }
                    }
                    if (resp.success) it->gpioPins = cmd.gpioPins;
                }
            } else {
                resp.success = false;
                resp.errorMessage = "Device not found";
            }
            break;
        }
        case DeviceCmdType::CMD_GET_DEVICES: {
            resp.devices = g_devices;
            break;
        }
        case DeviceCmdType::CMD_GET_DEVICE: {
            auto it = std::find_if(g_devices.begin(), g_devices.end(),
                [&cmd](const DeviceData& d) { return d.macAddress == cmd.macAddress; });
            if (it != g_devices.end()) {
                resp.device = *it;
                resp.deviceFound = true;
            } else {
                resp.deviceFound = false;
            }
            break;
        }
        case DeviceCmdType::CMD_ADD_DEVICE: {
            DeviceData newDevice(cmd.name, cmd.macAddress);
            newDevice.targetTemperature = cmd.targetTemperature;
            newDevice.enabled = cmd.enabled;
            newDevice.gpioPins = cmd.gpioPins;
            g_devices.push_back(newDevice);
            break;
        }
        case DeviceCmdType::CMD_REMOVE_DEVICE: {
            g_devices.erase(
                std::remove_if(g_devices.begin(), g_devices.end(),
                    [&cmd](const DeviceData& d) { return d.macAddress == cmd.macAddress; }),
                g_devices.end()
            );
            break;
        }
        case DeviceCmdType::CMD_SAVE_DEVICES: {
            saveClientsToFile(g_devices);
            break;
        }
        case DeviceCmdType::CMD_LOAD_DEVICES: {
            loadClientsFromFile(g_devices);
            break;
        }
        case DeviceCmdType::CMD_RESET_STATS: {
            for (auto& device : g_devices) {
                if (cmd.resetAll || device.macAddress == cmd.resetDeviceMac) {
                    device.totalHeatingTime = 0;
                    if (device.heatingActive) {
                        device.heatingStartTime = millis();
                    }
                }
            }
            saveClientsToFile(g_devices);
            break;
        }
        case DeviceCmdType::CMD_GET_GPIO_STATS: {
            resp.gpioPins = g_availableGpio;
            break;
        }
        case DeviceCmdType::CMD_RESET_GPIO_STATS: {
            for (auto& gpio : g_availableGpio) {
                gpio.totalHeatingTime = 0;
            }
            saveGpioToFile(g_availableGpio);
            break;
        }
        case DeviceCmdType::CMD_UPDATE_GPIO_CONFIG: {
            if (!isGpioAllowed(cmd.gpioPin)) {
                resp.success = false;
                resp.errorMessage = "GPIO pin not allowed: " + std::to_string(cmd.gpioPin);
                break;
            }
            if (cmd.gpioState > 2) {
                resp.success = false;
                resp.errorMessage = "Invalid GPIO state";
                break;
            }
            auto it = std::find_if(g_availableGpio.begin(), g_availableGpio.end(),
                [&cmd](const GpioPin& g) { return g.pin == cmd.gpioPin; });
            if (it != g_availableGpio.end()) {
                it->state = cmd.gpioState;
                if (!cmd.gpioName.empty()) it->name = cmd.gpioName;
                saveGpioToFile(g_availableGpio);
            } else {
                resp.success = false;
                resp.errorMessage = "GPIO pin not found";
            }
            break;
        }
        case DeviceCmdType::CMD_GET_SERVER_INFO: {
            if (serverStateMutex) xSemaphoreTake(serverStateMutex, pdMS_TO_TICKS(50));
            resp.serverWorkTime = serverWorkTime;
            if (serverStateMutex) xSemaphoreGive(serverStateMutex);
            resp.boardTemperature = board_temperature;
            break;
        }
    }

    if (response) {
        *response = resp;
    }
}

static void deviceManagerTask(void* parameter) {
    for (;;) {
        DeviceCmd* cmd = nullptr;
        if (xQueueReceive(deviceCmdQueue, &cmd, pdMS_TO_TICKS(1000)) == pdTRUE && cmd != nullptr) {
            DeviceResponse response{};
            handleCmd(*cmd, &response);

            if (cmd->responseQueue != nullptr) {
                DeviceResponse* out = new (std::nothrow) DeviceResponse(response);
                if (out != nullptr) {
                    if (xQueueSend(cmd->responseQueue, &out, pdMS_TO_TICKS(100)) != pdTRUE) {
                        delete out;
                    }
                }
            }
            delete cmd;
        }

        unsigned long currentTime = millis();

        if (lastServerWorkUpdate == 0) {
            lastServerWorkUpdate = currentTime;
            lastStatsSaveTime = currentTime;
        }

        if (serverStateMutex) xSemaphoreTake(serverStateMutex, pdMS_TO_TICKS(50));
        serverWorkTime += currentTime - lastServerWorkUpdate;
        lastServerWorkUpdate = currentTime;
        if (serverStateMutex) xSemaphoreGive(serverStateMutex);

        if (currentTime - lastStatsSaveTime > 300000) {
            logAndSend("Сохранение статистики согласно таймаута");
            saveClientsToFile(g_devices);
            saveGpioToFile(g_availableGpio);
            saveServerSetting();
            lastStatsSaveTime = currentTime;
        }

        if (millis() - lastGpioControlTime > CONTROL_DELAY) {
            controlGPIOInternal();
        }

        vTaskDelay(pdMS_TO_TICKS(200));
    }
}

void initDeviceManager() {
    deviceCmdQueue = xQueueCreate(20, sizeof(DeviceCmd*));
    if (deviceCmdQueue == nullptr) {
        logAndSend("Ошибка: не удалось создать очередь команд устройств");
        return;
    }

    loadClientsFromFile(g_devices);
    loadGpioFromFile(g_availableGpio);

    // Initialize default GPIO pins if empty
    if (g_availableGpio.empty()) {
        g_availableGpio.clear();
        g_availableGpio.emplace_back(GPIO_NUM_1, STATE_GPIO_AUTO, "GPIO 1");
        g_availableGpio.emplace_back(GPIO_NUM_4, STATE_GPIO_AUTO, "GPIO 4");
        g_availableGpio.emplace_back(GPIO_NUM_5, STATE_GPIO_AUTO, "GPIO 5");
        g_availableGpio.emplace_back(GPIO_NUM_6, STATE_GPIO_AUTO, "GPIO 6");
        g_availableGpio.emplace_back(GPIO_NUM_7, STATE_GPIO_AUTO, "GPIO 7");
    }

    for (auto& gpio : g_availableGpio) {
        pinMode(gpio.pin, OUTPUT);
        digitalWrite(gpio.pin, LOW);
    }

    xTaskCreate(
        deviceManagerTask,
        "deviceManager",
        12288,
        nullptr,
        1,
        &deviceManagerTaskHandle
    );

    logAndSend("Device Manager запущен");
}

void sendDeviceCmd(const DeviceCmd& cmd, DeviceResponse* response, TickType_t timeout) {
    if (deviceCmdQueue == nullptr) {
        if (response) {
            response->success = false;
            response->errorMessage = "Device manager not initialized";
        }
        return;
    }

    QueueHandle_t respQueue = nullptr;
    if (response) {
        respQueue = xQueueCreate(1, sizeof(DeviceResponse*));
    }

    DeviceCmd* cmdCopy = new (std::nothrow) DeviceCmd(cmd);
    if (cmdCopy == nullptr) {
        if (respQueue) vQueueDelete(respQueue);
        if (response) {
            response->success = false;
            response->errorMessage = "Out of memory";
        }
        return;
    }
    cmdCopy->responseQueue = respQueue;

    if (xQueueSend(deviceCmdQueue, &cmdCopy, timeout) != pdTRUE) {
        delete cmdCopy;
        if (respQueue) vQueueDelete(respQueue);
        if (response) {
            response->success = false;
            response->errorMessage = "Command queue full";
        }
        return;
    }

    if (respQueue) {
        DeviceResponse* received = nullptr;
        if (xQueueReceive(respQueue, &received, timeout) == pdTRUE && received != nullptr) {
            *response = *received;
            delete received;
            vQueueDelete(respQueue);
        } else if (response) {
            response->success = false;
            response->errorMessage = "Response timeout";
            // Очередь и ответ не удаляем: задача может ещё отправить ответ в них.
        }
    }
}

void sendDeviceCmdAsync(const DeviceCmd& cmd) {
    if (deviceCmdQueue == nullptr) return;

    DeviceCmd* cmdCopy = new (std::nothrow) DeviceCmd(cmd);
    if (cmdCopy == nullptr) return;
    cmdCopy->responseQueue = nullptr;

    if (xQueueSend(deviceCmdQueue, &cmdCopy, 0) != pdTRUE) {
        delete cmdCopy;
    }
}