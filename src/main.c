#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/task.h"
#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_system.h"
#include "nvs_flash.h"
#include "lwip/inet.h"
#include "lwip/sockets.h"
#include "ping/ping_sock.h"
#include "driver/gpio.h"

#define WIFI_SSID "WIFI_SSID_HERE" // Note that the esp32c3 typically only supports 2.4GHz WiFi so make sure it's not a 5GHz network =D
#define WIFI_PASS "WIFI_PASSWORD_HERE"

// Replace with the IP of the Modbus device you want to toggle coils for
#define TARGET_IP "192.168.0.168"

#define BUTTON_GPIO 6
#define MODBUS_PORT 502

static const char *TAG = "wifi_modbus";
static EventGroupHandle_t wifi_event_group;
#define WIFI_CONNECTED_BIT BIT0

static void wifi_event_handler(void *arg, esp_event_base_t event_base,
                               int32_t event_id, void *event_data)
{
    if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_START)
    {
        esp_wifi_connect();
    }
    else if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_DISCONNECTED)
    {
        esp_wifi_connect();
        ESP_LOGI(TAG, "Retrying connection to AP...");
    }
    else if (event_base == IP_EVENT && event_id == IP_EVENT_STA_GOT_IP)
    {
        xEventGroupSetBits(wifi_event_group, WIFI_CONNECTED_BIT);
    }
}

static void wifi_init_sta(void)
{
    wifi_event_group = xEventGroupCreate();
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_create_default_wifi_sta();

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));

    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, &wifi_event_handler, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, &wifi_event_handler, NULL));

    wifi_config_t wifi_config = {
        .sta = {
            .ssid = WIFI_SSID,
            .password = WIFI_PASS,
        },
    };
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &wifi_config));
    ESP_ERROR_CHECK(esp_wifi_start());
}

static void modbus_button_toggle_task(void *arg)
{
    // Setup button GPIO
    gpio_config_t io_conf = {
        .pin_bit_mask = 1ULL << BUTTON_GPIO,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .intr_type = GPIO_INTR_DISABLE};
    gpio_config(&io_conf);

    struct sockaddr_in server_addr;
    server_addr.sin_family = AF_INET;
    server_addr.sin_port = htons(MODBUS_PORT);
    inet_pton(AF_INET, TARGET_IP, &server_addr.sin_addr.s_addr);

    int sock = socket(AF_INET, SOCK_STREAM, 0);
    if (sock < 0)
    {
        ESP_LOGE(TAG, "Failed to create socket");
        vTaskDelete(NULL);
        return;
    }

    if (connect(sock, (struct sockaddr *)&server_addr, sizeof(server_addr)) != 0)
    {
        ESP_LOGE(TAG, "Failed to connect to Modbus TCP device");
        close(sock);
        vTaskDelete(NULL);
        return;
    }

    ESP_LOGI(TAG, "Connected to Modbus TCP server");

    uint16_t transaction_id = 0;
    bool last_button = true;

    while (1)
    {
        bool button_state = gpio_get_level(BUTTON_GPIO);

        if (!button_state && last_button)
        {
            // Debounced falling edge detected (button press)
            ESP_LOGI(TAG, "Button pressed");

            // ----- Send Read Coil Request (FC 0x01) -----
            uint8_t read_request[12] = {
                transaction_id >> 8, transaction_id & 0xFF, // Transaction ID
                0x00, 0x00,                                 // Protocol ID
                0x00, 0x06,                                 // Length
                0x01,                                       // Unit ID
                0x01,                                       // Function Code: Read Coils
                0x00, 0x00,                                 // Coil Address: 0
                0x00, 0x01                                  // Quantity of Coils: 1
            };

            if (send(sock, read_request, sizeof(read_request), 0) < 0)
            {
                ESP_LOGE(TAG, "Failed to send read request");
                break;
            }

            uint8_t read_response[12];
            int received = recv(sock, read_response, sizeof(read_response), 0);
            if (received < 9)
            {
                ESP_LOGE(TAG, "Failed to receive read response");
                break;
            }

            bool current_state = read_response[9] & 0x01;
            ESP_LOGI(TAG, "Current coil 0 state: %s", current_state ? "ON" : "OFF");

            // ----- Send Write Single Coil Request (FC 0x05) -----
            bool new_state = !current_state;
            uint8_t write_request[12] = {
                (transaction_id + 1) >> 8, (transaction_id + 1) & 0xFF,
                0x00, 0x00,
                0x00, 0x06,
                0x01,
                0x05,
                0x00, 0x00,
                new_state ? 0xFF : 0x00, 0x00};

            if (send(sock, write_request, sizeof(write_request), 0) < 0)
            {
                ESP_LOGE(TAG, "Failed to send write request");
                break;
            }

            uint8_t write_response[12];
            received = recv(sock, write_response, sizeof(write_response), 0);
            if (received < 12)
            {
                ESP_LOGE(TAG, "Failed to receive write response");
                break;
            }

            ESP_LOGI(TAG, "Toggled coil 0 to: %s", new_state ? "ON" : "OFF");
            transaction_id += 2;
        }

        last_button = button_state;
        vTaskDelay(pdMS_TO_TICKS(50)); // Polling debounce
    }

    close(sock);
    vTaskDelete(NULL);
}

void app_main(void)
{
    ESP_ERROR_CHECK(nvs_flash_init());
    wifi_init_sta();

    xEventGroupWaitBits(wifi_event_group, WIFI_CONNECTED_BIT, false, true, portMAX_DELAY);
    ESP_LOGI(TAG, "Connected to WiFi, starting modbus connection...");

    xTaskCreate(modbus_button_toggle_task, "modbus_button_toggle_task", 4096, NULL, 5, NULL);
}
