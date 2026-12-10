#include <stdio.h>
#include <string.h>
#include <stdbool.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/event_groups.h"

#include "driver/gpio.h"
#include "esp_timer.h"
#include "esp_rom_sys.h"
#include "esp_log.h"

#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_netif.h"

#include "esp_http_client.h"
#include "esp_crt_bundle.h"
#include "nvs_flash.h"

// GPIO PINS
#define TRIG_PIN 5
#define ECHO_PIN 18
#define RELAY_PIN 23

// WIFI DETAILS
#define WIFI_SSID "YOUR_WIFI_NAME"
#define WIFI_PASSWORD "YOUR_WIFI_PASSWORD"

// BLYNK AUTH TOKEN
#define BLYNK_TOKEN "YOUR_BLYNK_AUTH_TOKEN"

// TANK SETTINGS
#define EMPTY_DISTANCE 30.0
#define FULL_DISTANCE 5.0

// PUMP SETTINGS
#define PUMP_ON_LEVEL 25
#define PUMP_OFF_LEVEL 90

#define WIFI_CONNECTED_BIT BIT0

static EventGroupHandle_t wifi_event_group;

float distance = 0;
float water_level = 0;

int pump_status = 0;

bool sensor_valid = false;

static const char *TAG = "SMART_WATER";

// PUMP CONTROL
void pump_control(int state)
{
    pump_status = state;

    // Active LOW relay
    gpio_set_level(
        RELAY_PIN,
        state ? 0 : 1
    );
}

// ULTRASONIC SENSOR
float read_distance(void)
{
    gpio_set_level(TRIG_PIN, 0);
    esp_rom_delay_us(2);

    gpio_set_level(TRIG_PIN, 1);
    esp_rom_delay_us(10);

    gpio_set_level(TRIG_PIN, 0);

    int64_t timeout = esp_timer_get_time() + 30000;

    // Wait for echo signal
    while(gpio_get_level(ECHO_PIN) == 0)
    {
        if(esp_timer_get_time() > timeout)
            return -1;
    }

    int64_t start = esp_timer_get_time();

    timeout = start + 30000;

    // Measure echo pulse
    while(gpio_get_level(ECHO_PIN) == 1)
    {
        if(esp_timer_get_time() > timeout)
            return -1;
    }

    int64_t end = esp_timer_get_time();

    float duration = end - start;

    return (duration * 0.0343) / 2;
}

// WATER LEVEL CALCULATION
float calculate_level(float d)
{
    float level;

    level = ((EMPTY_DISTANCE - d) /
            (EMPTY_DISTANCE - FULL_DISTANCE)) * 100;

    if(level > 100)
        level = 100;

    if(level < 0)
        level = 0;

    return level;
}

// WIFI EVENT HANDLER
void wifi_handler(
    void *arg,
    esp_event_base_t base,
    int32_t id,
    void *data)
{
    if(base == WIFI_EVENT &&
       id == WIFI_EVENT_STA_START)
    {
        esp_wifi_connect();
    }

    else if(base == WIFI_EVENT &&
            id == WIFI_EVENT_STA_DISCONNECTED)
    {
        xEventGroupClearBits(
            wifi_event_group,
            WIFI_CONNECTED_BIT
        );

        esp_wifi_connect();
    }

    else if(base == IP_EVENT &&
            id == IP_EVENT_STA_GOT_IP)
    {
        xEventGroupSetBits(
            wifi_event_group,
            WIFI_CONNECTED_BIT
        );
    }
}

// WIFI INITIALIZATION
void wifi_init(void)
{
    wifi_event_group = xEventGroupCreate();

    ESP_ERROR_CHECK(esp_netif_init());

    ESP_ERROR_CHECK(
        esp_event_loop_create_default()
    );

    esp_netif_create_default_wifi_sta();

    wifi_init_config_t config =
        WIFI_INIT_CONFIG_DEFAULT();

    ESP_ERROR_CHECK(
        esp_wifi_init(&config)
    );

    ESP_ERROR_CHECK(
        esp_event_handler_register(
            WIFI_EVENT,
            ESP_EVENT_ANY_ID,
            wifi_handler,
            NULL
        )
    );

    ESP_ERROR_CHECK(
        esp_event_handler_register(
            IP_EVENT,
            IP_EVENT_STA_GOT_IP,
            wifi_handler,
            NULL
        )
    );

    wifi_config_t wifi = {0};

    snprintf(
        (char *)wifi.sta.ssid,
        sizeof(wifi.sta.ssid),
        "%s",
        WIFI_SSID
    );

    snprintf(
        (char *)wifi.sta.password,
        sizeof(wifi.sta.password),
        "%s",
        WIFI_PASSWORD
    );

    ESP_ERROR_CHECK(
        esp_wifi_set_mode(WIFI_MODE_STA)
    );

    ESP_ERROR_CHECK(
        esp_wifi_set_config(
            WIFI_IF_STA,
            &wifi
        )
    );

    ESP_ERROR_CHECK(esp_wifi_start());

    xEventGroupWaitBits(
        wifi_event_group,
        WIFI_CONNECTED_BIT,
        pdFALSE,
        pdTRUE,
        portMAX_DELAY
    );

    ESP_LOGI(TAG, "WiFi Connected");
}

// SEND DATA TO BLYNK
void send_to_blynk(void)
{
    char url[300];

    snprintf(
        url,
        sizeof(url),
        "https://blynk.cloud/external/api/update"
        "?token=%s&V0=%.1f&V1=%.1f&V2=%d",
        BLYNK_TOKEN,
        water_level,
        distance,
        pump_status
    );

    esp_http_client_config_t config = {
        .url = url,
        .method = HTTP_METHOD_GET,
        .timeout_ms = 10000,
        .crt_bundle_attach = esp_crt_bundle_attach
    };

    esp_http_client_handle_t client =
        esp_http_client_init(&config);

    if(client != NULL)
    {
        esp_err_t result =
            esp_http_client_perform(client);

        if(result == ESP_OK)
        {
            int status =
                esp_http_client_get_status_code(client);

            ESP_LOGI(
                TAG,
                "Blynk HTTP status: %d",
                status
            );
        }
        else
        {
            ESP_LOGE(TAG, "Blynk connection failed");
        }

        esp_http_client_cleanup(client);
    }
}

// MAIN PROGRAM
void app_main(void)
{
    ESP_ERROR_CHECK(nvs_flash_init());

    // GPIO CONFIGURATION
    gpio_set_direction(
        TRIG_PIN,
        GPIO_MODE_OUTPUT
    );

    gpio_set_direction(
        ECHO_PIN,
        GPIO_MODE_INPUT
    );

    gpio_set_direction(
        RELAY_PIN,
        GPIO_MODE_OUTPUT
    );

    gpio_set_level(TRIG_PIN, 0);

    // Pump initially OFF
    pump_control(0);

    // Connect WiFi
    wifi_init();

    while(1)
    {
        distance = read_distance();

        if(distance < 0 ||
           distance > EMPTY_DISTANCE + 5)
        {
            sensor_valid = false;

            pump_control(0);

            ESP_LOGE(TAG, "Sensor Error");
        }
        else
        {
            sensor_valid = true;

            water_level =
                calculate_level(distance);

            printf(
                "Water Level: %.1f%%\n",
                water_level
            );

            // AUTOMATIC PUMP CONTROL
            if(water_level <= PUMP_ON_LEVEL)
            {
                pump_control(1);

                printf("Pump ON\n");
            }

            else if(water_level >= PUMP_OFF_LEVEL)
            {
                pump_control(0);

                printf("Pump OFF\n");
            }

            // SEND DATA TO BLYNK
            send_to_blynk();
        }

        vTaskDelay(
            pdMS_TO_TICKS(5000)
        );
    }
}
