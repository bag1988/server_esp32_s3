#ifndef OTA_SETTING_H
#define OTA_SETTING_H

#include <Arduino.h>

// Настройки OTA
#ifndef OTA_PASSWORD
#error "OTA_PASSWORD is not defined. Set the OTA_PASSWORD environment variable."
#endif
static_assert(sizeof(OTA_PASSWORD) > 1, "OTA_PASSWORD must not be empty");
#define OTA_PORT 8266                       // Порт для OTA (стандартный: 3232)

// Состояния OTA
enum OtaState {
    OTA_STATE_IDLE,           // Ожидание
    OTA_STATE_UPDATING,       // Идет обновление
    OTA_STATE_COMPLETE,       // Обновление завершено
    OTA_STATE_ERROR           // Ошибка обновления
};

// Текущее состояние OTA
extern OtaState otaState;
// Прогресс обновления (0-100%)
extern int otaProgress;
// Сообщение об ошибке
extern String otaErrorMessage;

// Инициализация OTA
bool initOTA();

// Обработка OTA обновлений (вызывать в loop)
void handleOTA();

// Проверка, активен ли режим OTA
bool isOtaActive();

#endif // OTA_SETTING_H
