#include <web_server_setting.h>
#include <AsyncTCP.h>
#include <ESPAsyncWebServer.h>
#include <variables_info.h>
#include <spiffs_setting.h>
#include "xiaomi_scanner.h"
#include "device_manager.h"
#include <SPIFFS.h>

// Web Server
AsyncWebServer server(80);

#ifndef WEB_USER
#error "WEB_USER is not defined. Set the WEB_USER environment variable."
#endif
#ifndef WEB_PASSWORD
#error "WEB_PASSWORD is not defined. Set the WEB_PASSWORD environment variable."
#endif
static_assert(sizeof(WEB_USER) > 1, "WEB_USER must not be empty");
static_assert(sizeof(WEB_PASSWORD) > 1, "WEB_PASSWORD must not be empty");

#define AUTHED_ON(uri, method, handler) \
    server.on(uri, method, handler).setAuthentication(WEB_USER, WEB_PASSWORD)

// Создаем экземпляр AsyncEventSource
AsyncEventSource serialEvents("/log_events");

void connectWiFi()
{
    wifiConnectingSsid = String(wifiCredentials.ssid.c_str());
    wifiConnectAttempt = 0;
    logAndSend("Connecting to WiFi: " + String(wifiCredentials.ssid.c_str()));
    WiFi.begin(wifiCredentials.ssid.c_str(), wifiCredentials.password.c_str());
    lastWiFiAttemptTime = millis();

    int attempts = 0;
    while (WiFi.status() != WL_CONNECTED && attempts < 10)
    {
        vTaskDelay(1000 / portTICK_PERIOD_MS);
        attempts++;
        wifiConnectAttempt = attempts;
        logAndSend("WiFi attempt " + String(attempts) + "/10 for " + String(wifiCredentials.ssid.c_str()));
    }

    if (WiFi.status() == WL_CONNECTED)
    {
        logAndSend("WiFi connected. Ip: " + String(WiFi.localIP().toString().c_str()));
        wifiConnected = true;
        wifiConnectingSsid = "";
        wifiConnectAttempt = 0;
    }
    else
    {
        logAndSend("Failed to connect to WiFi");
        wifiConnected = false;
    }
}

// web server +++++++++++++++++++++++++++++++++
void initWebServer()
{
    // Add event source handler
    serialEvents.setAuthentication(WEB_USER, WEB_PASSWORD);
    server.addHandler(&serialEvents);

    // Event source connection handlers
    serialEvents.onConnect([](AsyncEventSourceClient *client)
                           {
         logAndSend("Client connected to SSE"); 
         client->send("Connected to ESP32 log stream"); });

// GET /clients (get list of all clients)
    AUTHED_ON("/clients", HTTP_GET, [](AsyncWebServerRequest *request)
              {
        DeviceResponse response;
        DeviceCmd cmd{};
        cmd.type = DeviceCmdType::CMD_GET_DEVICES;
        sendDeviceCmd(cmd, &response);
        
        JsonDocument doc;
        JsonArray devicesArray = doc.to<JsonArray>();

        if (response.success) {
            for (const auto& device : response.devices) {
                JsonObject deviceObj = devicesArray.add<JsonObject>();
                
                deviceObj["name"] = device.name;
                deviceObj["macAddress"] = device.macAddress;
                deviceObj["currentTemperature"] = device.currentTemperature;
                deviceObj["targetTemperature"] = device.targetTemperature;
                deviceObj["enabled"] = device.enabled;
                deviceObj["isOnline"] = device.isOnline;
                deviceObj["heatingActive"] = device.heatingActive;
                deviceObj["humidity"] = device.humidity;
                deviceObj["battery"] = device.battery;
                deviceObj["batteryV"] = device.batteryV;
                deviceObj["lastUpdate"] = device.lastUpdate;
                deviceObj["totalHeatingTime"] = device.totalHeatingTime;
                
                JsonArray pinsArray = deviceObj["gpioPins"].to<JsonArray>();
                for (uint8_t pin : device.gpioPins) {
                    pinsArray.add(pin);
                }
            }
        }
        
        String responseStr;
        serializeJson(doc, responseStr);
        request->send(200, "application/json", responseStr.c_str()); });

AUTHED_ON("/availablegpio", HTTP_GET, [](AsyncWebServerRequest *request)
              {
        DeviceResponse response;
        DeviceCmd cmd{};
        cmd.type = DeviceCmdType::CMD_GET_GPIO_STATS;
        sendDeviceCmd(cmd, &response);
        
        JsonDocument doc;
        JsonArray gpioArray = doc.to<JsonArray>();
        
        if (response.success) {
            for (const auto& gpio : response.gpioPins) {
                JsonObject gpioObj = gpioArray.add<JsonObject>();
                gpioObj["pin"] = gpio.pin;
                gpioObj["state"] = gpio.state;
                gpioObj["name"] = gpio.name;
            }
        }
        
        String responseStr;
        serializeJson(doc, responseStr);
        request->send(200, "application/json", responseStr); });
    AUTHED_ON("/availablegpio", HTTP_POST, [](AsyncWebServerRequest *request)
              {
        if (request->hasParam("availablegpio", true))
        {
            String jsonStr = request->getParam("availablegpio", true)->value();
            
            JsonDocument doc;
            DeserializationError error = deserializeJson(doc, jsonStr);
            
            if (!error) {
                JsonArray gpioArray = doc.as<JsonArray>();
                bool ok = true;
                DeviceResponse resp{};
                for (JsonObject gpioObj : gpioArray) {
                    DeviceCmd cmd{};
                    cmd.type = DeviceCmdType::CMD_UPDATE_GPIO_CONFIG;
                    cmd.gpioPin = gpioObj["pin"].as<uint8_t>();
                    cmd.gpioState = gpioObj["state"].as<uint8_t>();
                    cmd.gpioName = gpioObj["name"].as<const char*>();
                    sendDeviceCmd(cmd, &resp, pdMS_TO_TICKS(1000));
                    if (!resp.success) ok = false;
                }
                if (ok) {
                    request->send(200, "text/plain", "availablegpio updated");
                } else {
                    request->send(500, "text/plain", "Failed to update GPIO config");
                }
            } else {
                request->send(400, "text/plain", "Invalid JSON format");
            }
        } else {
            request->send(400, "text/plain", "availablegpio parameter not found");
        } });
AUTHED_ON("/serverinfo", HTTP_GET, [](AsyncWebServerRequest *request)
              {
        DeviceResponse response;
        DeviceCmd cmd{};
        cmd.type = DeviceCmdType::CMD_GET_SERVER_INFO;
        sendDeviceCmd(cmd, &response);
        
        JsonDocument doc;
        doc["cpu_frequency_mhz"] = ESP.getCpuFreqMHz();
        doc["chip_revision"] = ESP.getChipRevision();
        doc["processor_cores"] = ESP.getChipCores();
        doc["sdk_version"] = ESP.getSdkVersion();
        doc["sram_size_bytes"] = ESP.getHeapSize();
        doc["free_sram_bytes"] = ESP.getFreeHeap();
        doc["flash_size_bytes"] = ESP.getFlashChipSize();
        doc["flash_frequency_mhz"] = ESP.getFlashChipSpeed() / 1000000;
        doc["psram_size_bytes"] = ESP.getPsramSize();
        doc["free_psram_bytes"] = ESP.getFreePsram();
        doc["flash_mode"] = ESP.getFlashChipMode() == FM_QIO ? "QIO" : "DIO";
        doc["chip_id"] = ESP.getEfuseMac();
        doc["millis"] = formatHeatingTime(response.success ? response.serverWorkTime : serverWorkTime);
        doc["board_temperature"] = response.success ? response.boardTemperature : board_temperature;
        
        String payload;
        serializeJson(doc, payload);
        request->send(200, "application/json", payload.c_str()); });
// POST /client/{address} (update info about a client)
    AUTHED_ON("/client", HTTP_POST, [](AsyncWebServerRequest *request)
              {
        if (request->hasParam("address", true))
        {
            String address = request->getParam("address", true)->value();
            
            DeviceCmd cmd{};
            cmd.type = DeviceCmdType::CMD_UPDATE_DEVICE_CONFIG;
            cmd.macAddress = address.c_str();
            bool hasChanges = false;
            
            if (request->hasParam("name", true)) {
                String newName = request->getParam("name", true)->value();
                if (newName.length() == 0 || newName.length() > 64) {
                    request->send(400, "text/plain", "Invalid name");
                    return;
                }
                cmd.name = newName.c_str();
                hasChanges = true;
            }

            bool hasTargetTemperature = false;
            if (request->hasParam("targetTemperature", true)) {
                String tempStr = request->getParam("targetTemperature", true)->value();
                float t = tempStr.toFloat();
                if (t < 0) {
                    request->send(400, "text/plain", "Invalid targetTemperature");
                    return;
                }
                cmd.targetTemperature = t;
                hasChanges = true;
                hasTargetTemperature = true;
            }
            
            if (request->hasParam("enabled", true)) {
                String tempStr = request->getParam("enabled", true)->value();
                cmd.enabled = tempStr == "true";
                hasChanges = true;
            }
            
            if (request->hasParam("gpioPins", true)) {
                String gpioStr = request->getParam("gpioPins", true)->value();
                JsonDocument doc;
                DeserializationError error = deserializeJson(doc, gpioStr);
                
                if (!error && doc.is<JsonArray>()) {
                    JsonArray pinsArray = doc.as<JsonArray>();
                    for (uint8_t pin : pinsArray) {
                        cmd.gpioPins.push_back(pin);
                    }
                    hasChanges = true;
                }
            }
            
            if (hasChanges) {
                DeviceResponse resp{};
                sendDeviceCmd(cmd, &resp, pdMS_TO_TICKS(1000));
                if (resp.success) {
                    logAndSend("Получены изменения по HTTP для устройства: " + address);
                    request->send(200, "text/plain", "Client updated");
                } else {
                    logAndSend("Не удалось применить изменения для устройства: " + address + " (" + String(resp.errorMessage.c_str()) + ")");
                    request->send(500, "text/plain", "Failed to update client");
                }
            } else {
                request->send(400, "text/plain", "No valid parameters");
            }
            return;
        }                
        request->send(404, "text/plain", "Client not found"); });
AUTHED_ON("/client", HTTP_DELETE, [](AsyncWebServerRequest *request)
              {
        if (request->hasParam("address", true))
        {
            String address = request->getParam("address", true)->value();
           
            DeviceCmd cmd{};
            cmd.type = DeviceCmdType::CMD_REMOVE_DEVICE;
            cmd.macAddress = address.c_str();
            DeviceResponse resp{};
            sendDeviceCmd(cmd, &resp, pdMS_TO_TICKS(1000));
            
            logAndSend("Удаляем устройство " + address);
            if (resp.success) {
                request->send(200, "text/plain", "Client remove");
            } else {
                request->send(500, "text/plain", "Failed to remove client");
            }
            return;
        }                
        request->send(404, "text/plain", "Client not found"); });
    // GET /scan (start BLE scan)
    AUTHED_ON("/scan", HTTP_GET, [](AsyncWebServerRequest *request)
              {
                logAndSend("Получен запрос на запуск сканирования устройств");
                requestXiaomiScan();
            request->send(200, "text/plain", "BLE scan requested"); });
    // Добавляем обработчик для получения статистики обогрева
    AUTHED_ON("/heating_stats", HTTP_GET, [](AsyncWebServerRequest *request)
              {
        DeviceResponse response;
        DeviceCmd cmd{};
        cmd.type = DeviceCmdType::CMD_GET_DEVICES;
        sendDeviceCmd(cmd, &response);
        
        JsonDocument doc;
        JsonArray statsArray = doc.to<JsonArray>();
        
        if (response.success) {
            for (const auto& device : response.devices) {
                JsonObject deviceObj = statsArray.add<JsonObject>();
                deviceObj["name"] = device.name;
                deviceObj["macAddress"] = device.macAddress;
                deviceObj["currentTemperature"] = device.currentTemperature;
                deviceObj["targetTemperature"] = device.targetTemperature;
                deviceObj["heatingActive"] = device.heatingActive;            
                deviceObj["totalHeatingTimeMs"] =  device.totalHeatingTime;
                deviceObj["totalHeatingTimeFormatted"] = formatHeatingTime(device.totalHeatingTime);
            }
        }
        
        String responseStr;
        serializeJson(doc, responseStr);
        request->send(200, "application/json", responseStr); });

    // Добавляем обработчик для сброса статистики обогрева
    AUTHED_ON("/reset_stats", HTTP_POST, [](AsyncWebServerRequest *request)
              {
        bool resetAll = true;
        String deviceMac = "";
        
        if (request->hasParam("device", true)) {
            deviceMac = request->getParam("device", true)->value();
            resetAll = false;
        }        
        
        DeviceCmd cmd{};
        cmd.type = DeviceCmdType::CMD_RESET_STATS;
        cmd.resetAll = resetAll;
        cmd.resetDeviceMac = deviceMac.c_str();
        sendDeviceCmdAsync(cmd);
        
        logAndSend("Сброшена статистика");
        request->send(200, "text/plain", "Статистика сброшена"); });

AUTHED_ON("/heating_gpio_stats", HTTP_GET, [](AsyncWebServerRequest *request)
              {
        DeviceResponse response;
        DeviceCmd cmd{};
        cmd.type = DeviceCmdType::CMD_GET_GPIO_STATS;
        sendDeviceCmd(cmd, &response);
        
        JsonDocument doc;
        JsonArray statsArray = doc.to<JsonArray>();
        
        if (response.success) {
            for (const auto& gpio : response.gpioPins) {
                JsonObject gpioObj = statsArray.add<JsonObject>();
                gpioObj["pin"] = gpio.pin;  
                gpioObj["state"] = gpio.state;  
                gpioObj["name"] = gpio.name;            
                gpioObj["totalHeatingTimeFormatted"] = formatHeatingTime(gpio.totalHeatingTime);
            }
        }
        
        String responseStr;
        serializeJson(doc, responseStr);
        request->send(200, "application/json", responseStr); });

    AUTHED_ON("/reset_gpio_stats", HTTP_POST, [](AsyncWebServerRequest *request)
              {                
        DeviceCmd cmd{};
        cmd.type = DeviceCmdType::CMD_RESET_GPIO_STATS;
        sendDeviceCmdAsync(cmd);
        
        logAndSend("Сброшена статистика GPIO");
        request->send(200, "text/plain", "Статистика сброшена"); });

AUTHED_ON("/reset_work_time", HTTP_DELETE, [](AsyncWebServerRequest *request)
              {
        logAndSend("Сброшено время работы, сохраняем результаты");
        if (serverStateMutex && xSemaphoreTake(serverStateMutex, pdMS_TO_TICKS(100)) == pdTRUE) {
            serverWorkTime = 0;
            saveServerSetting();
            xSemaphoreGive(serverStateMutex);
            request->send(200, "text/plain", "Статистика сброшена");
        } else {
            request->send(503, "text/plain", "Server busy");
        } });

AUTHED_ON("/save_hysteresis_temp", HTTP_POST, [](AsyncWebServerRequest *request)
              {
                if (request->hasParam("hysteresis_temp", true)) {
                    float value = request->getParam("hysteresis_temp", true)->value().toFloat();
                    if (serverStateMutex && xSemaphoreTake(serverStateMutex, pdMS_TO_TICKS(100)) == pdTRUE) {
                        hysteresisTemp = value;
                        saveServerSetting();
                        xSemaphoreGive(serverStateMutex);
                        logAndSend("Cохраняем настройки для гистерезиса");
                        request->send(200, "text/plain", "Настройки для гистерезиса сохранены");
                    } else {
                        request->send(503, "text/plain", "Server busy");
                    }
                }
     request->send(404, "text/plain", "Param not found"); });

    AUTHED_ON("/get_hysteresis_temp", HTTP_GET, [](AsyncWebServerRequest *request)
              { float value = hysteresisTemp;
                if (serverStateMutex && xSemaphoreTake(serverStateMutex, pdMS_TO_TICKS(50)) == pdTRUE) {
                    value = hysteresisTemp;
                    xSemaphoreGive(serverStateMutex);
                }
                request->send(200, "application/json", String(value, 1)); });
    
    // Обработчик для корневого пути и /index
    AUTHED_ON("/", HTTP_GET, [](AsyncWebServerRequest *request)
              { request->send(SPIFFS, "/index.html", "text/html"); });

    AUTHED_ON("/index.html", HTTP_GET, [](AsyncWebServerRequest *request)
              { request->send(SPIFFS, "/index.html", "text/html"); });
    AUTHED_ON("/managment_device.html", HTTP_GET, [](AsyncWebServerRequest *request)
              { request->send(SPIFFS, "/managment_device.html", "text/html"); });
    AUTHED_ON("/app.css", HTTP_GET, [](AsyncWebServerRequest *request)
              { request->send(SPIFFS, "/app.css", "text/css"); });
    AUTHED_ON("/gpio_settings.html", HTTP_GET, [](AsyncWebServerRequest *request)
              { request->send(SPIFFS, "/gpio_settings.html", "text/html"); });
    // Добавляем обработчик для страницы статистики обогрева
    AUTHED_ON("/heating_stats.html", HTTP_GET, [](AsyncWebServerRequest *request)
              { request->send(SPIFFS, "/heating_stats.html", "text/html"); });

    // Добавляем обработчик для получения логов в реальном времени через SSE
    AUTHED_ON("/logs.html", HTTP_GET, [](AsyncWebServerRequest *request)
              { request->send(SPIFFS, "/logs.html", "text/html"); });
              
    // Добавляем обработчик для страницы настройки устройств
    AUTHED_ON("/setup_device.html", HTTP_GET, [](AsyncWebServerRequest *request)
              { request->send(SPIFFS, "/setup_device.html", "text/html"); });

    server.begin();
    logAndSend("Web server started");
}
